#ifndef _AUDIO_ROUTE_H_
#define _AUDIO_ROUTE_H_

/* Audio sources and the inputs they plug into.

   A source produces a signal in emulated time: the cassette recorder's
   earphone output today; a host microphone, a WAV player or another
   device's output later. An input is a jack on a device: a sound card's
   line in or microphone, the cassette cable on the parallel port. One
   source goes to one input at a time, and an input takes one source; the
   connection is kept in the machine's configuration ([Audio connections],
   key: the source's id, value: the input's id).

   A source renders its signal for the current sound frame (48 kHz stereo,
   the frame the sound handlers mix), once: every consumer of the frame reads
   the same samples, and reading never moves the source on. A device asks for
   what is plugged into its input when it mixes; an empty jack reads silence.

   Input ids name the place, not the device that has it, so a connection
   survives a change of sound card: "sound.line", "sound.mic" (the sound
   card's line in and microphone), "lpt1.cassette" (the cassette cable on
   parallel port 1; "lpt2.cassette" on port 2...). */

#include <stdint.h>

#define AUDIO_FRAME_MAX (48000 / 10) /* MAXSOUNDBUFLEN */

typedef struct audio_input_t audio_input_t;

typedef struct audio_source_t {
        const char *id;   /* in the configuration: "tape" */
        const char *name; /* for people: "Cassette recorder" */
        /* Fills frames [from, to) of the current sound frame, stereo interleaved:
           buf[2 * from] onwards. */
        void (*render)(int16_t *buf, int from, int to, void *priv);
        /* Optional: the signal now as a logic level (0/1) for an input that
           reads levels (the parallel port cable), or -1 while there is no
           signal. */
        int (*level)(void *priv);
        void *priv;

        /* Kept by the registry. */
        int16_t buffer[AUDIO_FRAME_MAX * 2];
        int pos;
        audio_input_t *input;
} audio_source_t;

struct audio_input_t {
        char id[32];
        char name[64];
        /* The device mixes what comes in into its own output (a sound card's line
           in, through its mixer): the source need not be heard otherwise. */
        int heard;
        audio_source_t *source;
};

/* What a device's ADC records: the input it mixes at 48 kHz, written a sound
   frame at a time, read a sample at a time at the device's rate as it
   samples. The reader runs a frame (and a millisecond) behind the writer, so
   it always finds samples written: what the device records is a sound frame
   late. */
#define AUDIO_CAPTURE_LEN 16384 /* stereo samples, a power of two */

typedef struct audio_capture_t {
        int16_t buf[AUDIO_CAPTURE_LEN * 2];
        int wr, rd;    /* in samples, wrapping */
        uint32_t frac; /* the part of a sample the writer is on, in 1/48000 */
        int margin;    /* how far behind the reader is kept: the last frame, at the device's rate */
} audio_capture_t;

#ifdef __cplusplus
extern "C" {
#endif

/* Forgets every source and input, for a new configuration (sound_reset). */
void audio_route_reset(void);

/* A source and an input appear; each is connected as the configuration says
   once both are there. The registry keeps the pointers: they live until the
   next audio_route_reset(). */
void audio_source_add(audio_source_t *src);
audio_input_t *audio_input_add(const char *id, const char *name, int heard);

/* What comes in through the input in the current sound frame, len frames
   (stereo interleaved); silence if nothing is plugged in. */
const int16_t *audio_input_frame(audio_input_t *in, int len);
/* The source's signal in the current sound frame, as an input would read it
   (for the machine to mix a source no input takes). */
const int16_t *audio_source_frame(audio_source_t *src, int len);
/* The signal now as a level (0/1), or -1 if there is none. */
int audio_input_level(audio_input_t *in);

/* Renders the source up to the present (sound_pos_global): a source calls it
   before its signal changes, so the frame gets each change at its time. */
void audio_source_update(audio_source_t *src);
/* After the sound handlers took the frame: the next frame starts. */
void audio_route_frame_end(void);

/* The input a source is configured to go to ("" for none). The default is
   the cassette cable for the tape, as machines had before. */
const char *audio_connection_get(const char *source_id);
/* The source is to go to an input the machine does not have (the CD drive
   with no sound card, or one with no CD connector): the machine may mix it
   into its output itself. Not so for one disconnected on purpose (""). */
int audio_source_unplaced(audio_source_t *src);
void audio_connection_set(const char *source_id, const char *input_id);

/* Empties the capture. */
void audio_capture_reset(audio_capture_t *c);
/* One sound frame of the device's mixed input (len samples at 48 kHz, stereo
   interleaved), resampled to rate. */
void audio_capture_write(audio_capture_t *c, const int16_t *frame, int len, int rate);
/* The next sample the device records. */
void audio_capture_read(audio_capture_t *c, int16_t *l, int16_t *r);

#ifdef __cplusplus
}
#endif

#endif /* _AUDIO_ROUTE_H_ */

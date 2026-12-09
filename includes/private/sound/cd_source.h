#ifndef _CD_SOURCE_H_
#define _CD_SOURCE_H_

/* A CD drive's analog audio output as an audio source (audio_route.h).

   The drive's audio is read from the host (an image file, a real drive) on
   the CD thread, which pushes it here at 44.1 kHz and keeps a little ahead.
   The source renders it into the sound frames at 48 kHz, applying the
   drive's own volume and channel select (ATAPI mode page 0Eh) as it renders,
   so a change is heard at once. When the drive has given too little, the
   source asks for more (refill) and reads silence for what is still missing.

   One writer (the CD thread) and one reader (the emulation): the ring needs
   no lock. */

#include "audio_route.h"

#define CD_SOURCE_LEN 16384 /* stereo samples, a power of two */

typedef struct cd_source_t {
        audio_source_t src;

        int16_t ring[CD_SOURCE_LEN * 2];
        int wr, rd;    /* in samples, wrapping: wr written by the CD thread, rd by the source */
        uint32_t frac; /* how far the output is between ring samples rd and rd + 1, in 1/48000 */

        int vol[2];  /* the drive's volume per CD channel, 0-255 */
        int chan[2]; /* the outputs each CD channel goes to: bit 0 left, bit 1 right */
        /* Optional: called with the source short of samples, to get the drive to give more. */
        void (*refill)(struct cd_source_t *cd);
        void *priv;

        int underruns; /* frames the drive was late for */
} cd_source_t;

#ifdef __cplusplus
extern "C" {
#endif

/* Sets up the source (id "cdrom" for the first drive): full volume, each
   channel to its own side, empty. Then audio_source_add(&cd->src). */
void cd_source_init(cd_source_t *cd, const char *id, const char *name);
/* The CD thread: frames stereo samples from the drive, and how many the ring holds. */
void cd_source_push(cd_source_t *cd, const int16_t *buf, int frames);
int cd_source_buffered(cd_source_t *cd);
/* Drops what the drive gave and the source has not played (the drive stopped or moved). */
void cd_source_flush(cd_source_t *cd);

#ifdef __cplusplus
}
#endif

#endif /* _CD_SOURCE_H_ */

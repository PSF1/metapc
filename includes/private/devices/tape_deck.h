#ifndef _TAPE_DECK_H_
#define _TAPE_DECK_H_

/* The virtual cassette recorder: one tape deck per machine, holding a tape
   image (TAP, TZX, PZX or WAV) turned into a list of pulses. It plays,
   pauses, rewinds and fast-forwards in emulated time, stops by itself at
   the end of the tape and at the stop marks of TZX/PZX files, and has a
   three-digit turns counter like a real recorder.

   The interfaces that connect it to the machine (the LPT cassette cable)
   move it forward with tape_deck_sample(). The user interface calls the
   transport functions; all of them are thread safe. */

#include <stdint.h>
#include <stddef.h>

/* Tape time unit: ZX Spectrum T-states (3.5 MHz), as in TZX and PZX. */
#define TAPE_RATE 3500000

enum { TAPE_MODE_STOP = 0, TAPE_MODE_PLAY, TAPE_MODE_REWIND, TAPE_MODE_FFWD };

typedef struct tape_status_t {
        int loaded;          /* a tape is in the deck */
        int mode;            /* TAPE_MODE_STOP, TAPE_MODE_PLAY, TAPE_MODE_REWIND, TAPE_MODE_FFWD */
        int paused;          /* the pause key is down */
        int level;           /* signal level now (0/1) */
        uint64_t pos;        /* position in TAPE_RATE ticks */
        uint64_t length;     /* length of the recording in TAPE_RATE ticks */
        int counter;         /* turns counter, 0-999 */
        double reel_turns;   /* turns of the take-up reel since the start of the tape */
        int block, blocks;   /* current block (1-based, 0 before the first) and number of blocks */
        char block_name[64]; /* name of the current block */
        char path[512];      /* tape image */
} tape_status_t;

/* A decoded tape: pulses of a level and a length. */
typedef struct tape_block_t {
        uint64_t pos;
        char name[64];
} tape_block_t;

typedef struct tape_image_t {
        uint32_t *seg; /* bit 31 level, bits 0-30 length in ticks */
        size_t nseg, seg_alloc;
        uint64_t length;
        uint64_t *stops; /* positions where the deck stops by itself (TZX/PZX) */
        size_t nstops, stops_alloc;
        tape_block_t *blocks;
        size_t nblocks, blocks_alloc;
        int level; /* while decoding: current level */
} tape_image_t;

#ifdef __cplusplus
extern "C" {
#endif

/* Decodes an image held in memory. The format comes from the contents
   (TZX, PZX, WAV) or else from the name (.tap). Returns NULL and sets *error
   when it cannot. */
tape_image_t *tape_image_decode(const uint8_t *data, size_t len, const char *name, const char **error);
void tape_image_free(tape_image_t *img);

/* Loads a tape image file into the deck (the deck stops). Returns NULL, or
   the reason it could not. */
const char *tape_deck_load(const char *path);
void tape_deck_eject(void);
/* Puts a decoded image in the deck; the deck owns it from then on. */
void tape_deck_insert(tape_image_t *img, const char *path);

void tape_deck_play(void);
void tape_deck_stop(void);
void tape_deck_pause(void); /* toggles the pause key */
void tape_deck_rewind(void);
void tape_deck_ffwd(void);
void tape_deck_reset_counter(void);

void tape_deck_get_status(tape_status_t *st);
/* The tape image in the deck ("" if none). */
const char *tape_deck_path(void);
/* A tape image the machine configuration names that is not there: the deck stays empty, but the
   configuration keeps naming it until a tape goes in or the deck is emptied. */
void tape_deck_set_missing(const char *path);
/* What the machine configuration names: the tape in the deck, else the missing one ("" if none). */
const char *tape_deck_configured_path(void);

/* Moves the deck forward by ticks of emulated time and returns the signal
   level: what an interface reads. */
int tape_deck_sample(double ticks);

/* Whether the deck is giving a signal: a tape playing, not paused, not at
   its end. Stopped, the earphone output is silent and an interface leaves
   the machine's lines alone. */
int tape_deck_signal(void);

/* Stops the deck and empties it, for a new configuration. */
void tape_deck_reset(void);

#ifdef __cplusplus
}
#endif

#endif /* _TAPE_DECK_H_ */

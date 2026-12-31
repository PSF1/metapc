#ifndef CDROM_RECORDER_H
#define CDROM_RECORDER_H

/* Recordable CD and DVD images: the disc a recorder model burns to.

   A recordable disc is an image and, next to it, a small text file, the image
   name plus ".burn", with the state of the disc: media (CD-R, CD-RW, DVD-R,
   DVD-RW, DVD+R, DVD+RW and the dual layer DVD+R DL and DVD-R DL), capacity, blank / appendable / complete, its
   sessions and tracks and whether a DVD+RW or DVD-RW is formatted. A disc
   ejected half burnt keeps its state there and can be continued.

   The image holds the first track of the disc, when it is data, sector for
   sector (2048 bytes each, LBA 0 first): a disc of one data track is a plain
   .iso any reader loads. Whatever else is burnt (audio, more tracks, more
   sessions) goes to the image name plus ".bin", raw (2352 bytes a sector), and
   the image name plus ".cue" is a CUE sheet of the whole disc, REM SESSION
   lines included, brought up to date every time a session is closed. A disc
   whose image is itself called .cue is a CUE sheet from the start, with all
   its tracks in the .bin file of the same name.

   A CD is written track at once, session at once from a cue sheet, or raw. A
   DVD-R, DVD-RW or DVD+R takes tracks and sessions until it is finalized: its
   image is always one flat file with every sector at its address, those between
   the sessions as zeroes, and once it has several sessions the image name plus
   ".cue" is a sheet with a track for each. So it is on a dual layer disc: the
   sectors of layer 1 follow those of layer 0. In layer jump recording (DVD-R DL)
   what is not written yet reads as zeroes, and there is no sheet. A formatted DVD+RW (or a DVD-RW in restricted
   overwrite) is written anywhere: its image holds the sectors up to the last
   one written, and reads zeroes past it. */

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#include "ide_atapi.h"

#define RECORDER_STATE_SUFFIX ".burn"
#define RECORDER_SHEET_SUFFIX ".cue"
#define RECORDER_DATA_SUFFIX ".bin"
#define RECORDER_SIDE_SUFFIX ".side-b" /* before the extension */

/* Disc sizes, in minutes: 74 (650 MB) and 80 (700 MB) are the usual ones. */
#define RECORDER_MIN_MINUTES 1
#define RECORDER_MAX_MINUTES 99

/* Single layer 4.7 GB DVDs: DVD-R and DVD-RW, DVD+R and DVD+RW. */
#define RECORDER_DVD_MINUS_SECTORS 2298496
#define RECORDER_DVD_PLUS_SECTORS 2295104

/* Dual layer 8.5 GB DVDs. DVD+R DL: two layers up to physical sector 22D7FFh (ECMA-364). DVD-R DL: ECMA-382 leaves the size
   of its layers to the maker of the disc; the usual total is 4171712 (https://en.wikipedia.org/wiki/DVD_recordable). */
#define RECORDER_DVD_PLUS_DL_SECTORS 4173824
#define RECORDER_DVD_MINUS_DL_SECTORS 4171712

/* Sectors a CD of that many minutes holds (start of its last possible lead-out). */
uint32_t recorder_capacity_for_minutes(int minutes);
/* Sectors a blank disc of that media (CD_MEDIA_*) holds; minutes only count for CDs. */
uint32_t recorder_capacity(int media, int minutes);
/* The media named "cd-r", "cd-rw", "dvd-r", "dvd-rw", "dvd+r", "dvd+rw", "dvd+r-dl" or "dvd-r-dl" (CD_MEDIA_*), 0 if none; and
   back. */
int recorder_media_from_name(const char *name);
const char *recorder_media_name(int media);
/* What to call it in front of people: "DVD+R DL (8.5 GB)"; a CD's size is not its own. */
const char *recorder_media_title(int media);

/* Makes a blank disc of media (CD_MEDIA_*): an empty image at path and its state file. Overwrites both, and the
   .bin and .cue files of the disc that was there; fails if files of those names are there and no such disc.
   A blank DVD+RW is unformatted, a blank DVD-RW in sequential recording. Returns 0 on success. */
int recorder_create_blank(const char *path, int media, int minutes);
/* The same, a DVD of two sides (as a DVD-10): two discs, the second one behind the first, in an image of its own with
   ".side-b" before the extension. Each one knows the name of the other, in its state file. */
int recorder_create_blank_sides(const char *path, int media, int minutes);
/* The image of the other side of the disc at path, to flip it: 1 if it has one, and it is there. */
int recorder_other_side(const char *path, char *other, size_t size);
/* Turns an existing image into a rewritable disc that holds it: a complete CD-RW (that can be blanked and burnt
   again), or a formatted DVD+RW when the image is bigger than any CD. A CUE sheet can't be. Returns 0 on success. */
int recorder_make_rewritable(const char *path);
/* 1 if path has a state file next to it, i.e. is a recordable disc. */
int recorder_is_image(const char *path);

/* Loads the disc at path and makes it the drive's backend (atapi). Returns 0 on success. */
int recorder_open(const char *path);
/* Saves the state of the disc loaded, if any, and closes it. */
void recorder_close(void);

extern ATAPI recorder_atapi;

#ifdef __cplusplus
}
#endif

#endif /* CDROM_RECORDER_H */

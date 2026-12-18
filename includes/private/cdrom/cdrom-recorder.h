#ifndef CDROM_RECORDER_H
#define CDROM_RECORDER_H

/* Recordable CD images: the disc a CD-R/RW recorder model burns to.

   A recordable disc is two files: the image, which holds the data track
   sector for sector (2048 bytes each, LBA 0 first, so a closed disc is a
   plain .iso any reader loads), and next to it a small text file, the image
   name plus ".burn", with the state of the disc: media (CD-R or CD-RW),
   capacity, blank / appendable / complete and the state of the track. A
   disc ejected half burnt keeps its state there and can be continued.

   Phase 1 of the recorder: one data track (mode 1, track at once) in one
   session. */

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#include "ide_atapi.h"

#define RECORDER_STATE_SUFFIX ".burn"

/* Disc sizes, in minutes: 74 (650 MB) and 80 (700 MB) are the usual ones. */
#define RECORDER_MIN_MINUTES 1
#define RECORDER_MAX_MINUTES 99

/* Sectors a disc of that many minutes holds (start of its last possible lead-out). */
uint32_t recorder_capacity_for_minutes(int minutes);

/* Makes a blank disc: an empty image at path and its state file. Overwrites both. Returns 0 on success. */
int recorder_create_blank(const char *path, int media, int minutes);
/* Turns an existing image into a complete CD-RW (that can be blanked and burnt again). Returns 0 on success. */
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

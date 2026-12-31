#ifndef CDROM_SECTOR_H
#define CDROM_SECTOR_H

/* Raw CD sectors, 2352 bytes: what a recorder adds to the 2048 bytes of user data the host gives it (sync, header,
   error detection and correction), and the scrambling of data sectors. */

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define CD_SECTOR_RAW 2352

/* Mode 1: sync, header, 2048 bytes of data, EDC and ECC. data may not overlap raw. */
void cd_sector_mode1(uint8_t *raw, uint32_t lba, const uint8_t *data);
/* Mode 2 form 1 (CD-ROM XA): sync, header, subheader (8 bytes, the four twice), 2048 bytes of data, EDC and ECC. */
void cd_sector_mode2_form1(uint8_t *raw, uint32_t lba, const uint8_t *subheader, const uint8_t *data);
/* Mode 2: sync, header and 2336 bytes as they come. */
void cd_sector_mode2(uint8_t *raw, uint32_t lba, const uint8_t *data);
/* Scrambles or descrambles (it is the same) bytes 12-2351 of a data sector, as they are on the disc. */
void cd_sector_scramble(uint8_t *raw);

#ifdef __cplusplus
}
#endif

#endif /* CDROM_SECTOR_H */

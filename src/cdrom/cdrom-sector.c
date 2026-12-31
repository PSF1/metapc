/* Raw CD sectors (see cdrom-sector.h). */

#include <string.h>

#include "cdrom-sector.h"

/* The CRC of the EDC field: x^32 + x^31 + x^16 + x^15 + x^4 + x^3 + x + 1, least significant bit first. */
#define EDC_POLYNOMIAL 0xd8018001u

static uint32_t edc_table[256];
static uint8_t gf_double[256]; /* times alpha in GF(2^8), x^8 + x^4 + x^3 + x^2 + 1 */
static uint8_t gf_solve[256];  /* divided by (1 + alpha) */

static void make_tables(void) {
        int i, j;

        if (edc_table[1])
                return;
        for (i = 0; i < 256; i++) {
                uint32_t r = i;

                gf_double[i] = (i << 1) ^ ((i & 0x80) ? 0x11d : 0);
                gf_solve[i ^ gf_double[i]] = i;
                for (j = 0; j < 8; j++)
                        r = (r >> 1) ^ ((r & 1) ? EDC_POLYNOMIAL : 0);
                edc_table[i] = r;
        }
}

static void put_edc(uint8_t *out, const uint8_t *b, int len) {
        uint32_t edc = 0;

        while (len--)
                edc = (edc >> 8) ^ edc_table[(edc ^ *b++) & 0xff];
        out[0] = edc;
        out[1] = edc >> 8;
        out[2] = edc >> 16;
        out[3] = edc >> 24;
}

/* The two parity bytes of each of count codewords, over the bytes from the header on. Byte n of codeword c is at
   start(c) + n * step, modulo size; its parity goes to parity[c] and parity[c + count]. */
static void put_parity(const uint8_t *b, uint8_t *parity, int count, int len, int start_step, int step, int size) {
        int c, n;

        for (c = 0; c < count; c++) {
                int pos = (c >> 1) * start_step + (c & 1);
                uint8_t sum = 0, weighted = 0;

                for (n = 0; n < len; n++) {
                        sum ^= b[pos];
                        weighted = gf_double[weighted ^ b[pos]];
                        pos += step;
                        if (pos >= size)
                                pos -= size;
                }
                /* p0 + p1 = sum, p0 * alpha + p1 = weighted * alpha */
                parity[c] = gf_solve[gf_double[weighted] ^ sum];
                parity[c + count] = parity[c] ^ sum;
        }
}

/* P parity: 86 columns of 24 bytes; Q: 52 diagonals of 43, over the data and P. */
static void put_ecc(uint8_t *raw) {
        put_parity(&raw[12], &raw[2076], 86, 24, 2, 86, 2064);
        put_parity(&raw[12], &raw[2248], 52, 43, 86, 88, 2236);
}

static uint8_t bcd(int v) { return ((v / 10) << 4) | (v % 10); }

static void put_header(uint8_t *raw, uint32_t lba, int mode) {
        uint32_t f = lba + 150;

        raw[0] = raw[11] = 0;
        memset(&raw[1], 0xff, 10);
        raw[12] = bcd(f / 4500);
        raw[13] = bcd((f / 75) % 60);
        raw[14] = bcd(f % 75);
        raw[15] = mode;
}

void cd_sector_mode1(uint8_t *raw, uint32_t lba, const uint8_t *data) {
        make_tables();
        put_header(raw, lba, 1);
        memcpy(&raw[16], data, 2048);
        put_edc(&raw[2064], raw, 2064);
        memset(&raw[2068], 0, 8);
        put_ecc(raw);
}

void cd_sector_mode2_form1(uint8_t *raw, uint32_t lba, const uint8_t *subheader, const uint8_t *data) {
        make_tables();
        memcpy(&raw[16], subheader, 8);
        memcpy(&raw[24], data, 2048);
        put_edc(&raw[2072], &raw[16], 2056);
        /* The parity leaves the address out: it is worked out with a header of zeroes. */
        memset(&raw[12], 0, 4);
        put_ecc(raw);
        put_header(raw, lba, 2);
}

void cd_sector_mode2(uint8_t *raw, uint32_t lba, const uint8_t *data) {
        memcpy(&raw[16], data, 2336);
        put_header(raw, lba, 2);
}

void cd_sector_scramble(uint8_t *raw) {
        /* A 15-bit shift register, x^15 + x + 1, that starts at 1; its bits go out the lowest first. */
        unsigned int reg = 1;
        int i, bit;

        for (i = 12; i < CD_SECTOR_RAW; i++) {
                for (bit = 0; bit < 8; bit++) {
                        raw[i] ^= (reg & 1) << bit;
                        reg = (reg >> 1) | (((reg ^ (reg >> 1)) & 1) << 14);
                }
        }
}

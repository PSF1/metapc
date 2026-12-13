#ifndef _POST_CARD_H_
#define _POST_CARD_H_

/* The POST card: what a diagnostic card in a slot would see on port 80h, where BIOSes write a
   code for each step of the power-on self test. The emulation thread records the codes, the
   window's POST panel shows them (and what they mean, for the BIOSes it knows). */

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define POST_CARD_PORT 0x80
#define POST_CARD_HISTORY 48

enum {
        POST_BIOS_UNKNOWN = 0,
        POST_BIOS_AMI,
        POST_BIOS_AWARD,
        POST_BIOS_AWARD6,
        POST_BIOS_PHOENIX,
        POST_BIOS_BOCHS,
        POST_BIOS_XT8088,
        POST_BIOS_METAPC_TEST,
        POST_BIOS_COUNT
};

typedef struct {
        uint8_t code;
        uint8_t reset;    /* not a code: the machine was reset here */
        uint32_t repeats; /* further writes of the same code right after it */
        uint64_t time_us; /* emulated time since the last reset */
} post_card_entry_t;

typedef struct {
        uint64_t writes;  /* port 80h writes since the machine started */
        uint32_t resets;  /* resets seen */
        int bios;         /* POST_BIOS_*, found in the system ROM */
        int has_code;     /* a code was written since the last reset */
        uint8_t code;     /* the code the card shows */
        uint64_t code_us; /* when it was first written (since the reset) */
        uint64_t now_us;  /* emulated time since the reset */
        int count;
        post_card_entry_t entries[POST_CARD_HISTORY]; /* oldest first */
} post_card_state_t;

/* Emulation thread. */
void post_card_write(uint8_t val);
/* A reset of the machine: a mark in the history; looks for the BIOS in the system ROM. */
void post_card_reset(const uint8_t *rom, uint32_t size);
/* Microseconds of emulated time; NULL (the default) counts none. */
void post_card_set_clock(uint64_t (*clock)(void));

/* Any thread. */
void post_card_snapshot(post_card_state_t *state);
void post_card_clear(void);

int post_card_detect_bios(const uint8_t *rom, uint32_t size);
const char *post_card_bios_name(int bios);
/* The code's meaning in this BIOS's table; NULL when it has none. */
const char *post_card_describe(int bios, uint8_t code);
/* 1 when the table comes from the BIOS's own source (exact), 0 when it is the usual list of a
   BIOS family (versions and OEMs differ). */
int post_card_table_exact(int bios);

#ifdef __cplusplus
}
#endif

#endif /* _POST_CARD_H_ */

/* The POST card (src/post_card.c): the codes written to port 80h, kept with
   the time each came and how often it repeated, a mark at each reset; the
   BIOS found in the ROM and what its codes mean. The free BIOSes MetaPC
   ships are checked on their own images when the test is given the source
   folder. */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "post_card.h"

static int failures;

#define CHECK(cond, ...)                                                                                                         \
        do {                                                                                                                     \
                if (!(cond)) {                                                                                                   \
                        failures++;                                                                                              \
                        fprintf(stdout, "FAIL %s:%d: ", __FILE__, __LINE__);                                                     \
                        fprintf(stdout, __VA_ARGS__);                                                                            \
                        fprintf(stdout, "\n");                                                                                   \
                }                                                                                                                \
        } while (0)

static uint64_t fake_now;
static uint64_t fake_clock(void) { return fake_now; }

static void test_history(void) {
        post_card_state_t st;
        post_card_set_clock(fake_clock);
        post_card_clear();

        fake_now = 1000;
        post_card_reset(NULL, 0);
        post_card_snapshot(&st);
        CHECK(!st.has_code, "no code right after a reset");
        CHECK(st.count == 1 && st.entries[0].reset, "a reset leaves a mark");
        CHECK(st.bios == POST_BIOS_UNKNOWN, "no ROM, no BIOS");

        fake_now = 1500;
        post_card_write(0x01);
        fake_now = 2000;
        post_card_write(0x02);
        post_card_write(0x02);
        post_card_write(0x02);
        fake_now = 9000;
        post_card_snapshot(&st);
        CHECK(st.has_code && st.code == 0x02, "shows the last code, got %02x", st.code);
        CHECK(st.code_us == 1000, "time of the code since the reset: %llu", (unsigned long long)st.code_us);
        CHECK(st.now_us == 8000, "time now since the reset: %llu", (unsigned long long)st.now_us);
        CHECK(st.writes == 4, "4 writes, got %llu", (unsigned long long)st.writes);
        CHECK(st.count == 3, "reset, 01, 02: got %d entries", st.count);
        CHECK(st.entries[1].code == 0x01 && st.entries[1].time_us == 500, "01 at 500 us");
        CHECK(st.entries[2].code == 0x02 && st.entries[2].repeats == 2, "02 repeated twice, got %u", st.entries[2].repeats);

        /* resets one after the other make one mark */
        post_card_reset(NULL, 0);
        post_card_reset(NULL, 0);
        post_card_snapshot(&st);
        CHECK(st.count == 4 && st.entries[3].reset && st.entries[3].repeats == 1, "two resets, one mark");
        CHECK(!st.has_code, "the display is blank after a reset");
        post_card_write(0x02);
        post_card_snapshot(&st);
        CHECK(st.count == 5 && st.entries[4].code == 0x02, "the same code after a reset is a new entry");

        /* the history keeps the newest */
        for (int i = 0; i < POST_CARD_HISTORY + 10; i++)
                post_card_write((uint8_t)(0x10 + i));
        post_card_snapshot(&st);
        CHECK(st.count == POST_CARD_HISTORY, "history is full: %d", st.count);
        CHECK(st.entries[POST_CARD_HISTORY - 1].code == (uint8_t)(0x10 + POST_CARD_HISTORY + 9), "newest last");

        post_card_clear();
        post_card_snapshot(&st);
        CHECK(st.count == 0 && st.has_code, "clear empties the history, the display stays");
}

static void test_detect(void) {
        static uint8_t rom[0x10000];
        struct {
                const char *text;
                int bios;
        } cases[] = {
                {"Award Modular BIOS v4.51PG, An Energy Star Ally", POST_BIOS_AWARD},
                {"Award Modular BIOS v6.00PG", POST_BIOS_AWARD6},
                {"Phoenix - AwardBIOS v6.00PG", POST_BIOS_AWARD6},
                {"Award Software, Inc.", POST_BIOS_AWARD},
                {"PhoenixBIOS 4.0 Release 6.0", POST_BIOS_PHOENIX},
                {"(C)1985-1995, American Megatrends Inc.", POST_BIOS_AMI},
                {"(c) 2001-2021  The Bochs Project", POST_BIOS_BOCHS},
                {"XT 8088 BIOS, Version 1.0.1", POST_BIOS_XT8088},
                {"MetaPC test BIOS 1.1", POST_BIOS_METAPC_TEST},
                {"IBM 1981", POST_BIOS_UNKNOWN},
        };
        for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
                memset(rom, 0xff, sizeof(rom));
                memcpy(rom + sizeof(rom) - 0x100, cases[i].text, strlen(cases[i].text) + 1);
                /* 4.5x and 4.60 have the extension module too: it is no sign of 6.0 */
                if (!strcmp(cases[i].text, "Award Software, Inc."))
                        memcpy(rom + 0x100, "awardext.rom", 12);
                int got = post_card_detect_bios(rom, sizeof(rom));
                CHECK(got == cases[i].bios, "\"%s\": got %s", cases[i].text, post_card_bios_name(got));
        }
        /* at the very end of the ROM */
        memset(rom, 0, sizeof(rom));
        memcpy(rom + sizeof(rom) - 5, "Award", 5);
        CHECK(post_card_detect_bios(rom, sizeof(rom)) == POST_BIOS_AWARD, "string at the end of the ROM");

        fake_now = 0;
        post_card_reset(rom, sizeof(rom));
        post_card_state_t st;
        post_card_snapshot(&st);
        CHECK(st.bios == POST_BIOS_AWARD, "a reset finds the BIOS");
}

static void test_tables(void) {
        CHECK(post_card_describe(POST_BIOS_UNKNOWN, 0x01) == NULL, "no table for an unknown BIOS");
        CHECK(post_card_describe(POST_BIOS_METAPC_TEST, 0xee) != NULL, "test BIOS failure code");
        CHECK(post_card_describe(POST_BIOS_METAPC_TEST, 0x0d) == NULL, "code the test BIOS doesn't use");
        CHECK(post_card_describe(POST_BIOS_XT8088, 0x00) != NULL, "XT 8088 BIOS boot code 00");
        CHECK(post_card_describe(POST_BIOS_BOCHS, 0x77) != NULL, "Bochs keyboard done");
        CHECK(post_card_describe(POST_BIOS_AWARD, 0xff) != NULL, "Award boot");
        CHECK(post_card_table_exact(POST_BIOS_BOCHS) && !post_card_table_exact(POST_BIOS_AMI), "exact tables");
        CHECK(post_card_describe(-1, 0) == NULL && post_card_describe(POST_BIOS_COUNT, 0) == NULL, "out of range");
        for (int b = 0; b < POST_BIOS_COUNT; b++)
                CHECK(post_card_bios_name(b) && post_card_bios_name(b)[0], "name for %d", b);
}

/* The images in the source tree are found as the BIOS they are. */
static void test_free_bioses(const char *src) {
        struct {
                const char *path;
                int bios;
        } images[] = {
                {"src/testbios/metapc-test-bios.bin", POST_BIOS_METAPC_TEST},
                {"bios/8088_bios/bios-xt.bin", POST_BIOS_XT8088},
                {"bios/bochs/bochs-legacy-2.8-metapc.bin", POST_BIOS_BOCHS},
        };
        for (size_t i = 0; i < sizeof(images) / sizeof(images[0]); i++) {
                char path[1024];
                snprintf(path, sizeof(path), "%s/%s", src, images[i].path);
                FILE *f = fopen(path, "rb");
                CHECK(f != NULL, "can't open %s", path);
                if (!f)
                        continue;
                static uint8_t buf[0x40000];
                uint32_t n = (uint32_t)fread(buf, 1, sizeof(buf), f);
                fclose(f);
                int got = post_card_detect_bios(buf, n);
                CHECK(got == images[i].bios, "%s: got %s", images[i].path, post_card_bios_name(got));
        }
}

int main(int argc, char **argv) {
        test_history();
        test_detect();
        test_tables();
        if (argc > 1)
                test_free_bioses(argv[1]);
        if (failures) {
                printf("%d failure(s)\n", failures);
                return 1;
        }
        printf("POST card: all tests passed\n");
        return 0;
}

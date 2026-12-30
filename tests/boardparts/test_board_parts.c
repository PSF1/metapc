/*The chips a board can have in place of its own (src/models/board_parts.c):
  which one a machine runs with, and the log's warning when its configuration
  names one the board cannot have.*/
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "ibm.h"
#include "model.h"
#include "board_parts.h"

static int failures;
#define CHECK(x)                                                                                                                 \
        do {                                                                                                                     \
                if (!(x)) {                                                                                                      \
                        fprintf(stdout, "%s:%d: %s\n", __FILE__, __LINE__, #x);                                                           \
                        failures++;                                                                                              \
                }                                                                                                                \
        } while (0)

static char *board;
char *model_get_internal_name() { return board; }

static char logged[1024];
static int lines;
void pclog(const char *format, ...) {
        va_list ap;

        va_start(ap, format);
        vsnprintf(logged, sizeof(logged), format, ap);
        va_end(ap);
        lines++;
}

/*The lines logged for a machine with this board and these chips in its
  configuration.*/
static int check(char *model, const char *superio, const char *flash) {
        board = model;
        board_part_set(BOARD_PART_SUPERIO, superio);
        board_part_set(BOARD_PART_FLASH, flash);
        lines = 0;
        logged[0] = 0;
        board_parts_check();
        return lines;
}

int main() {
        /*chips the board can have, its own among them, and none named*/
        CHECK(check("fic_va503p", "", "") == 0);
        CHECK(check("fic_va503p", "fdc37c669", "at29c010a") == 0);
        CHECK(!strcmp(board_part_current(BOARD_PART_SUPERIO), "fdc37c669"));
        CHECK(check("fic_va503p", "w83877tf", "sst39sf010") == 0);
        CHECK(check("p55va", "", "") == 0);

        /*one it cannot have: it runs with its own, and the log says so*/
        CHECK(check("fic_va503p", "um8669f", "") == 1);
        CHECK(strstr(logged, "board_superio") && strstr(logged, "um8669f") && strstr(logged, "fic_va503p"));
        CHECK(!strcmp(board_part_current(BOARD_PART_SUPERIO), "w83877tf"));
        CHECK(check("fic_va503p", "fdc37c669", "w29c020") == 1);
        CHECK(strstr(logged, "board_flash") && strstr(logged, "w29c020"));
        CHECK(check("fic_va503p", "um8669f", "w29c020") == 2);

        /*a board with no choice*/
        CHECK(check("p55va", "um8669f", "") == 1);
        CHECK(strstr(logged, "um8669f") && strstr(logged, "p55va"));

        if (failures) {
                fprintf(stdout, "%d check(s) failed\n", failures);
                return 1;
        }
        fprintf(stdout, "board parts: all checks passed\n");
        return 0;
}

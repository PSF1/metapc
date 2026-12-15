#include <ctype.h>
#include <stdlib.h>
#include <string.h>

#include "ibm.h"
#include "config.h"
#include "board_io.h"

board_io_t board_io = BOARD_IO_ALL_UNKNOWN;

/* Whether name has word in it, case ignored. */
static int has(const char *name, const char *word) {
        size_t n = strlen(word);
        for (; *name; name++) {
                size_t i;
                for (i = 0; i < n && name[i] && tolower((unsigned char)name[i]) == word[i]; i++)
                        ;
                if (i == n)
                        return 1;
        }
        return 0;
}

void board_io_from_trw(const char *const *items, int n, board_io_t *io) {
        int i;

        io->serial = io->parallel = io->gameport = 0;
        io->keyboard = BOARD_IO_UNKNOWN;
        io->ps2_mouse = n ? 0 : BOARD_IO_UNKNOWN;
        for (i = 0; i < n; i++) {
                const char *item = items[i];
                const char *name = item;
                int count = 1;

                /* "2x Serial": the count, then the name. */
                if (isdigit((unsigned char)item[0])) {
                        char *end;
                        long c = strtol(item, &end, 10);
                        if (*end == 'x' && end[1] == ' ') {
                                count = (int)c;
                                name = end + 2;
                        }
                }
                if (has(name, "serial") && !has(name, "ata"))
                        io->serial += count;
                else if (has(name, "parallel"))
                        io->parallel += count;
                else if (has(name, "game") || has(name, "joystick"))
                        io->gameport = 1;
                else if (has(name, "mouse")) {
                        if (has(name, "ps/2"))
                                io->ps2_mouse = 1;
                } else if (has(name, "keyboard"))
                        io->keyboard = has(name, "ps/2") ? BOARD_KEYBOARD_PS2 : BOARD_KEYBOARD_AT;
        }
}

void board_io_load(board_io_t *io) {
        io->serial = config_get_int(CFG_MACHINE, BOARD_IO_SECTION, "serial_ports", BOARD_IO_UNKNOWN);
        io->parallel = config_get_int(CFG_MACHINE, BOARD_IO_SECTION, "parallel_ports", BOARD_IO_UNKNOWN);
        io->gameport = config_get_int(CFG_MACHINE, BOARD_IO_SECTION, "game_port", BOARD_IO_UNKNOWN);
        io->keyboard = config_get_int(CFG_MACHINE, BOARD_IO_SECTION, "keyboard_port", BOARD_IO_UNKNOWN);
        io->ps2_mouse = config_get_int(CFG_MACHINE, BOARD_IO_SECTION, "ps2_mouse_port", BOARD_IO_UNKNOWN);
}

int board_io_keyboard_port(const board_io_t *io, int model_at, int model_ps2) {
        if (io->keyboard != BOARD_IO_UNKNOWN)
                return io->keyboard;
        if (model_ps2)
                return BOARD_KEYBOARD_PS2;
        return model_at ? BOARD_KEYBOARD_AT : BOARD_KEYBOARD_NONE;
}

int board_io_ps2_mouse_port(const board_io_t *io, int model_ps2) {
        if (io->ps2_mouse != BOARD_IO_UNKNOWN)
                return io->ps2_mouse;
        return model_ps2 ? 1 : 0;
}

int board_io_count(int model_count, int real_count) {
        if (real_count == BOARD_IO_UNKNOWN || real_count > model_count)
                return model_count;
        return real_count;
}

int board_io_card_port(int board_count, int k, int max) { return board_count + k < max ? board_count + k : -1; }

int board_io_joystick_migration(int has_key, int had_gameport, int board_gameport, int card_gameport) {
        if (has_key || !had_gameport || board_gameport)
                return BOARD_IO_KEEP;
        return card_gameport ? BOARD_IO_TO_SOUND_CARD : BOARD_IO_ADD_CARD;
}

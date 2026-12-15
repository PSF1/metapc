#ifndef _BOARD_IO_H_
#define _BOARD_IO_H_

/* The ports a real motherboard has: serial ports, parallel ports, a game
   port, its keyboard connector and a PS/2 mouse port. Machines made from a board of The Retro Web keep what its "I/O
   ports" table lists; the emulated board then gives no more than that. The
   ports a board lacks come from a card: a multi-I/O card, a sound card's
   game port. */

#define BOARD_IO_UNKNOWN -1

typedef struct board_io_t {
        int serial;   /* serial ports, or BOARD_IO_UNKNOWN: the emulated board's */
        int parallel; /* parallel ports, or BOARD_IO_UNKNOWN */
        int gameport; /* 1 a game port, 0 none, or BOARD_IO_UNKNOWN */
        int keyboard;  /* BOARD_KEYBOARD_XT, _AT or _PS2, or BOARD_IO_UNKNOWN */
        int ps2_mouse; /* 1 a PS/2 mouse port, 0 none, or BOARD_IO_UNKNOWN */
} board_io_t;

#define BOARD_IO_ALL_UNKNOWN {BOARD_IO_UNKNOWN, BOARD_IO_UNKNOWN, BOARD_IO_UNKNOWN, BOARD_IO_UNKNOWN, BOARD_IO_UNKNOWN}

/* Keyboard connectors: none, the AT's 5-pin DIN, the PS/2 6-pin mini-DIN,
   the XT's 5-pin DIN (another protocol than the AT's), a machine's own
   (PCjr, Tandy 1000, Amstrad, Olivetti M24). */
enum { BOARD_KEYBOARD_NONE, BOARD_KEYBOARD_AT, BOARD_KEYBOARD_PS2, BOARD_KEYBOARD_XT, BOARD_KEYBOARD_OWN };

/* Where the configuration keeps them: the section of the board's data from The Retro Web. */
#define BOARD_IO_SECTION "The Retro Web"

/* The running machine's board. */
extern board_io_t board_io;

/* From The Retro Web's table ("2x Serial", "1x Parallel", "Game port"...): a
   board that lists none has none (they were on a card). Its keyboard
   connector ("AT Keyboard", "PS/2 keyboard", "XT Keyboard") is unknown when not listed; it
   has a PS/2 mouse port only when listed ("PS/2 mouse"). An empty table says
   nothing about either. */
void board_io_from_trw(const char *const *items, int n, board_io_t *io);
/* From the configuration: unknown for machines not made from such a board. */
void board_io_load(board_io_t *io);
/* The keyboard connector the machine has: the real board's when known, else
   the emulated board's (model_keyboard, model_keyboard_port()). */
int board_io_keyboard_port(const board_io_t *io, int model_keyboard);
/* Whether the machine has a PS/2 mouse port: the real board's when known,
   else the emulated board's (MODEL_PS2). Every AT keyboard controller
   MetaPC emulates takes a PS/2 mouse. */
int board_io_ps2_mouse_port(const board_io_t *io, int model_ps2);
/* The ports the emulated board gives when it has model_count of them. */
int board_io_count(int model_count, int real_count);
/* Which of the machine's ports (from 0) a card's port k is, after the board's
   board_count; -1 when the machine has no room for it (max ports). */
int board_io_card_port(int board_count, int k, int max);

/* What to do with the joystick of a machine from before game ports were
   the board's or a card's: has_key, the configuration says where it is;
   had_gameport, the machine had one then (every emulated board's that had
   one wired); board_gameport, the board has its own now; card_gameport, a
   card has one (BOARD_IO_TO_SOUND_CARD: the joystick goes there). */
enum { BOARD_IO_KEEP, BOARD_IO_TO_SOUND_CARD, BOARD_IO_ADD_CARD };
int board_io_joystick_migration(int has_key, int had_gameport, int board_gameport, int card_gameport);

#endif /* _BOARD_IO_H_ */

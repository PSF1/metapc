#ifndef _MODEL_H_
#define _MODEL_H_

#include <pcem/devices.h>
#include <pcem/api.h>

#define MODEL_AT 1
#define MODEL_PS2 2
#define MODEL_AMSTRAD 4
#define MODEL_OLIM24 8
#define MODEL_HAS_IDE 0x10
#define MODEL_MCA 0x20
#define MODEL_PCI 0x40

/*Machine has no integrated graphics*/
#define MODEL_GFX_NONE 0x000
/*Machine has integrated graphics that can not be disabled*/
#define MODEL_GFX_FIXED 0x100
/*Machine has integrated graphics that can be disabled by jumpers or switches*/
#define MODEL_GFX_DISABLE_HW 0x200
/*Machine has integrated graphics that can be disabled through software*/
#define MODEL_GFX_DISABLE_SW 0x300
#define MODEL_GFX_MASK 0x300
/*Not a machine of its own: the hardware of a chipset, for boards found on
  The Retro Web, run with the board's own BIOS. Not in the list of machines,
  and no ROM set.*/
#define MODEL_BOARD_ONLY 0x400

PCEM_API extern MODEL *models[ROM_MAX];

PCEM_API extern int model;

PCEM_API int model_count();
int model_getromset();
int model_getromset_from_model(int model);
int model_getmodel(int romset);
char *model_getname();
char *model_get_internal_name();
int model_get_model_from_internal_name(char *s);
void model_init();
void model_init_builtin();
int model_has_fixed_gfx(int model);
int model_has_optional_gfx(int model);
/* The parallel ports the board has, as its emulation sets them up: how many,
   and each one's address (0 where the BIOS sets it, through the Super I/O or
   a board register). */
int model_lpt_ports(int model, uint16_t *addr, int max);
/* The same for its serial ports. */
int model_serial_ports(int model, uint16_t *addr, int max);
/* Where the board's own game port answers: 200h (200h-207h), 201h (201h only),
   or 0 if it has none (most boards had it on a card). */
uint16_t model_gameport(int model);
/* The emulated board's keyboard connector, BOARD_KEYBOARD_* (board_io.h). */
int model_keyboard_port(int model);
/* Where the emulated board puts a game port when it has one: every board
   did until MetaPC knew which had their own. */
uint16_t model_gameport_wired(int model);

/* The ports the machine's motherboard has: the emulated board's, no more than
   the real board has when it is known (io; NULL when not). */
struct board_io_t;
int machine_lpt_ports(int model, const struct board_io_t *io, uint16_t *addr, int max);
int machine_serial_ports(int model, const struct board_io_t *io, uint16_t *addr, int max);
uint16_t machine_gameport(int model, const struct board_io_t *io);

#endif /* _MODEL_H_ */

#ifndef _BOARD_PARTS_H_
#define _BOARD_PARTS_H_
/*Chips of a board that a machine can swap for another one: the real board a machine
  stands for (one found on The Retro Web) may have a different Super I/O or flash BIOS
  chip than the model that emulates it, and its BIOS only works with its own.*/

enum { BOARD_PART_SUPERIO, BOARD_PART_FLASH, BOARD_PART_KINDS };

typedef struct board_part_t {
        const char *internal_name; /*as in the configuration file, and as The Retro Web's part names contain it*/
        const char *name;
} board_part_t;

/*The chips the model can have of a kind; the first is the model's own. 0 if it has no choice.*/
int board_part_count(const char *model_internal_name, int kind);
const board_part_t *board_part_get(const char *model_internal_name, int kind, int index);
/*The index of the chip with this internal name, or 0 (the model's own) if the model has no such chip.*/
int board_part_find(const char *model_internal_name, int kind, const char *internal_name);

/*The chips the machine uses (internal names; empty for the model's own), from its configuration.*/
extern char board_part_chosen[BOARD_PART_KINDS][32];
void board_part_set(int kind, const char *internal_name);
const char *board_part_config_key(int kind);
/*The chip of a kind the current model runs with: the chosen one if the model offers it, else its own.*/
const char *board_part_current(int kind);
/*Say in the log if the configuration names a chip the current model cannot have: it runs with its own.*/
void board_parts_check();

#endif /* _BOARD_PARTS_H_ */

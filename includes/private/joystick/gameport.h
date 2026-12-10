#ifndef _GAMEPORT_H_
#define _GAMEPORT_H_

#include <pcem/devices.h>

extern device_t gameport_device;
extern device_t gameport_201_device;

extern int joystick_type;

/* A machine's game ports: the motherboard's and the sound card's, each a
   place the joystick can be plugged into. */
#define GAMEPORT_BOARD "board"
#define GAMEPORT_SOUND "sound" /* the sound card's */
#define GAMEPORT_GUS "gus"     /* the Gravis UltraSound's, a card of its own */
#define GAMEPORT_IO "io"       /* the multi-I/O card's */

/* Whether the motherboard has a game port of its own: gameport_device, which
   the boards' init adds, is there only then. */
extern int gameport_board;

/* The game port the joystick is plugged into (a place, as above): the
   configuration's joystick_port. */
extern char joystick_port[16];

/* A game port at base (len 8: 200h-207h, or 1: 201h only), with nothing
   plugged in until gameport_attach_joystick(). */
void *gameport_add(const char *place, uint16_t base, int len);
/* Takes the port out, and the joystick with it if it was there. */
void gameport_remove(void *gameport);
/* Plugs the joystick into its port, or into the first one there is when its
   port is not in the machine. */
void gameport_attach_joystick();
/* Where the joystick is plugged in, "" if nowhere. */
const char *gameport_joystick_place();
/* The machine's game ports, as "board at 200h (joystick), sound at 200h", or "none". */
const char *gameport_description();
/* Game port n, in the order they were added: 0 once there are no more. */
int gameport_get(int n, const char **place, uint16_t *base, int *joystick);
char *joystick_get_name(int joystick);
int joystick_get_from_name(char *s);
int joystick_get_max_joysticks(int joystick);
int joystick_get_axis_count(int joystick);
int joystick_get_button_count(int joystick);
int joystick_get_pov_count(int joystick);
char *joystick_get_axis_name(int joystick, int id);
char *joystick_get_button_name(int joystick, int id);
char *joystick_get_pov_name(int joystick, int id);

void gameport_update_joystick_type();
void joystick_init_builtin();

#endif /* _GAMEPORT_H_ */

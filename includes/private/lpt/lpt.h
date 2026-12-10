#ifndef _LPT_H_
#define _LPT_H_

#include <pcem/devices.h>

/* The parallel ports. Ports are numbered from 0 here: port 0 is the board's
   "Parallel port 1", the connector, whatever LPT number the BIOS gives it
   (the BIOS numbers the ports it finds at POST, in 0:408). Each port has
   its own data and control latches and its own device, and answers at the
   address the board (or its Super I/O, as the BIOS sets it up) gives it. */
#define LPT_PORTS 3

/* The ports PCem boards always had: port 1 at 378h, port 2 at 278h. */
extern void lpt_init();
/* Puts a port at an address (moving it if it was elsewhere), or takes it off the bus. */
void lpt_port_init(int n, uint16_t addr);
void lpt_port_remove(int n);
/* Where a port answers now, 0 if nowhere. */
uint16_t lpt_port_addr(int n);

/* Port 1 and port 2 as the board code has always set them up. */
extern void lpt1_init(uint16_t port);
extern void lpt1_remove();
extern void lpt2_init(uint16_t port);
extern void lpt2_remove();
extern void lpt2_remove_ams();

/* Port 1's registers, for boards that decode its addresses themselves (Amstrad). */
void lpt1_write(uint16_t port, uint8_t val, void *priv);
uint8_t lpt1_read(uint16_t port, void *priv);

/* The device on each port (an internal name, "" for none): the configuration. */
extern char lpt_port_device[LPT_PORTS][16];
void lpt_config_load();
void lpt_config_save();

/* Sets up and closes the devices of every port. */
void lpt_devices_init();
void lpt_devices_close();
/* The port the device being set up is plugged into (in its init), -1 otherwise. */
int lpt_device_port();

/* A device that drives the data lines from outside (as cables that feed a
   signal into a data pin do) gives what a read of the port's data register sees. */
void lpt_set_data_input(int n, uint8_t (*input)(uint8_t latched, void *p), void *p);

/* The cassette cable's audio input on a port: "lpt1.cassette" on port 1. */
void lpt_cassette_input_id(int n, char *id, int len);
/* The port whose cable an input id names, -1 if it names none. */
int lpt_cassette_port(const char *input_id);

char *lpt_device_get_name(int id);
char *lpt_device_get_internal_name(int id);
int lpt_device_has_config(int devId);
lpt_device_t *lpt_get_device(int devId);
int lpt_device_get_from_internal_name(char *s);

void lpt_init_builtin();

#endif /* _LPT_H_ */

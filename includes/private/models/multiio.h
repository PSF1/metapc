#ifndef _MULTIIO_H_
#define _MULTIIO_H_

/* A multi-I/O card: the serial ports, the parallel port and the game port
   that boards without their own had on an ISA card, each behind a jumper.
   Its ports go after the board's own (board_io_card_port). */

extern struct device_t multiio_device;

/* Whether the machine has one (the configuration's "multiio"). */
extern int MULTIIO;

/* The section of its settings, its jumpers. */
#define MULTIIO_SECTION "Multi-I/O card"

/* The ports the running machine's motherboard has: the card's go after them. */
extern int multiio_board_serial, multiio_board_parallel;

/* Whether serial port n (from 0) of the running machine is the card's. */
int multiio_serial_port(int n);
/* The same for parallel port n. */
int multiio_parallel_port(int n);

#endif /* _MULTIIO_H_ */

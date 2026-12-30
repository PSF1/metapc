#ifndef _F82C710_UPC_H_
#define _F82C710_UPC_H_
#include "device.h"

/*Connect the PS/2 mouse to the chip: what is sent to it goes to mouse_write.*/
void upc_set_mouse(void (*mouse_write)(uint8_t val, void *p), void *p);
/*Send a byte to that mouse, if there is one.*/
void upc_mouse_send(uint8_t val);

extern device_t f82c710_upc_device;

#endif /* _F82C710_UPC_H_ */

#include "ibm.h"
#include "io.h"

/*Reads 0: left in, it would hide what the C code's handler of the port reads.*/
static uint8_t read_zero(uint16_t port, void *priv) { return 0; }

int metapc_chipset_start(const char *name) {
        io_sethandler(0x24, 1, read_zero, NULL, NULL, NULL, NULL, NULL, NULL);
        return 1;
}

#include "ibm.h"
#include "device.h"
#include "io.h"

/*Reads 0: left in, it would hide what the C code's handler of the port reads.*/
static uint8_t read_zero(uint16_t port, void *priv) { return 0; }

static void *failing_init() {
        io_sethandler(0x220, 0x20, read_zero, NULL, NULL, NULL, NULL, NULL, NULL);
        return NULL;
}

static device_t failing_device = {"fails", 0, failing_init};

device_t *metapc_card_device(const char *name) { return &failing_device; }

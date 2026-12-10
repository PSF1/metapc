#include "ibm.h"
#include "io.h"

#include "lpt.h"
#include "lpt_dac.h"
#include "lpt_dss.h"
#include "lpt_tape.h"
#include "config.h"

#include <pcem/devices.h>
#include <pcem/defines.h>

#ifdef USE_EXPERIMENTAL_PRINTER
#include "lpt_epsonlx810.h"
#include <pcem/api.h>
#endif

/* The machine's configuration: [Parallel ports] port1 = tape. Machines
   from before had one port with a device: lpt1_device = tape. */
#define PORTS_SECTION "Parallel ports"

char lpt_port_device[LPT_PORTS][16];

PCEM_API extern LPT_DEVICE *lpt_devices[LPT_MAX];

LPT_DEVICE l_none = {"None", "none", NULL};
LPT_DEVICE l_dss = {"Disney Sound Source", "dss", &dss_device};
LPT_DEVICE l_lpt_dac = {"LPT DAC / Covox Speech Thing", "lpt_dac", &lpt_dac_device};
LPT_DEVICE l_lpt_dac_stereo = {"Stereo LPT DAC", "lpt_dac_stereo", &lpt_dac_stereo_device};
LPT_DEVICE l_lpt_tape = {"Cassette interface (tape player)", "tape", &lpt_tape_device};

typedef struct lpt_port_t {
        uint16_t addr; /* 0: not on the bus */
        uint8_t dat, ctrl;
        lpt_device_t *device;
        void *device_p;
        uint8_t (*data_input)(uint8_t latched, void *p);
        void *data_input_p;
} lpt_port_t;

static lpt_port_t ports[LPT_PORTS];
static int device_port = -1;

char *lpt_device_get_name(int id) {
        if (lpt_devices[id] == NULL || strlen(lpt_devices[id]->name) == 0)
                return NULL;
        return lpt_devices[id]->name;
}
char *lpt_device_get_internal_name(int id) {
        if (lpt_devices[id] == NULL || strlen(lpt_devices[id]->internal_name) == 0)
                return NULL;
        return lpt_devices[id]->internal_name;
}

int lpt_device_has_config(int devId) {
        if (lpt_devices[devId] == NULL || !lpt_devices[devId]->device)
                return 0;
        return lpt_devices[devId]->device->config ? 1 : 0;
}

lpt_device_t *lpt_get_device(int devId) {
        if (lpt_devices[devId] == NULL || !lpt_devices[devId]->device)
                return 0;

        return lpt_devices[devId]->device;
}

int lpt_device_get_from_internal_name(char *s) {
        int c = 0;

        while (lpt_devices[c] != NULL && strlen(lpt_devices[c]->internal_name)) {
                if (!strcmp(lpt_devices[c]->internal_name, s))
                        return c;
                c++;
        }

        return 0;
}

/* ---------------------------------------------------------------- devices */

static lpt_device_t *find_device(const char *internal_name) {
        int c;

        if (!internal_name[0])
                return NULL;
        for (c = 0; lpt_devices[c] != NULL && strlen(lpt_devices[c]->internal_name); c++)
                if (!strcmp(lpt_devices[c]->internal_name, internal_name))
                        return lpt_devices[c]->device;
        return NULL;
}

void lpt_devices_init() {
        int n;

        for (n = 0; n < LPT_PORTS; n++) {
                lpt_port_t *p = &ports[n];

                p->device = find_device(lpt_port_device[n]);
                p->device_p = NULL;
                if (p->device) {
                        device_port = n;
                        p->device_p = p->device->init();
                        device_port = -1;
                }
        }
}

void lpt_devices_close() {
        int n;

        for (n = 0; n < LPT_PORTS; n++) {
                lpt_port_t *p = &ports[n];

                if (p->device)
                        p->device->close(p->device_p);
                p->device = NULL;
                p->device_p = NULL;
                p->data_input = NULL;
                p->data_input_p = NULL;
        }
}

int lpt_device_port() { return device_port; }

void lpt_set_data_input(int n, uint8_t (*input)(uint8_t latched, void *p), void *p) {
        if (n < 0 || n >= LPT_PORTS)
                return;
        ports[n].data_input = input;
        ports[n].data_input_p = p;
}

void lpt_cassette_input_id(int n, char *id, int len) { snprintf(id, len, "lpt%d.cassette", n + 1); }

int lpt_cassette_port(const char *input_id) {
        int n;

        for (n = 0; n < LPT_PORTS; n++) {
                char id[32];

                lpt_cassette_input_id(n, id, sizeof(id));
                if (!strcmp(input_id, id))
                        return n;
        }
        return -1;
}

/* ---------------------------------------------------------------- configuration */

void lpt_config_load() {
        int n;

        for (n = 0; n < LPT_PORTS; n++) {
                char key[8];
                char *def = "";
                char *p;

                if (n == 0)
                        def = config_get_string(CFG_MACHINE, NULL, "lpt1_device", "");
                sprintf(key, "port%d", n + 1);
                p = config_get_string(CFG_MACHINE, PORTS_SECTION, key, def ? def : "");
                snprintf(lpt_port_device[n], sizeof(lpt_port_device[n]), "%s", p ? p : "");
        }
}

void lpt_config_save() {
        int n;

        for (n = 0; n < LPT_PORTS; n++) {
                char key[8];

                sprintf(key, "port%d", n + 1);
                config_set_string(CFG_MACHINE, PORTS_SECTION, key, lpt_port_device[n]);
        }
        config_delete(CFG_MACHINE, NULL, "lpt1_device");
}

/* ---------------------------------------------------------------- registers */

static void lpt_write(uint16_t addr, uint8_t val, void *priv) {
        lpt_port_t *p = (lpt_port_t *)priv;

        switch (addr & 3) {
        case 0:
                if (p->device)
                        p->device->write_data(val, p->device_p);
                p->dat = val;
                break;
        case 2:
                if (p->device)
                        p->device->write_ctrl(val, p->device_p);
                p->ctrl = val;
                break;
        }
}

static uint8_t lpt_read(uint16_t addr, void *priv) {
        lpt_port_t *p = (lpt_port_t *)priv;

        switch (addr & 3) {
        case 0:
                if (p->data_input)
                        return p->data_input(p->dat, p->data_input_p);
                return p->dat;
        case 1:
                if (p->device)
                        return p->device->read_status(p->device_p);
                return 0;
        case 2:
                return p->ctrl;
        }
        return 0xff;
}

void lpt1_write(uint16_t port, uint8_t val, void *priv) { lpt_write(port, val, &ports[0]); }
uint8_t lpt1_read(uint16_t port, void *priv) { return lpt_read(port, &ports[0]); }

/* ---------------------------------------------------------------- the bus */

void lpt_port_remove(int n) {
        lpt_port_t *p;

        if (n < 0 || n >= LPT_PORTS)
                return;
        p = &ports[n];
        if (p->addr)
                io_removehandler(p->addr, 0x0003, lpt_read, NULL, NULL, lpt_write, NULL, NULL, p);
        p->addr = 0;
}

void lpt_port_init(int n, uint16_t addr) {
        if (n < 0 || n >= LPT_PORTS)
                return;
        lpt_port_remove(n);
        if (addr) {
                io_sethandler(addr, 0x0003, lpt_read, NULL, NULL, lpt_write, NULL, NULL, &ports[n]);
                ports[n].addr = addr;
        }
}

uint16_t lpt_port_addr(int n) { return (n >= 0 && n < LPT_PORTS) ? ports[n].addr : 0; }

void lpt_init() {
        int n;

        /* The I/O handlers were cleared (io_init): nothing to remove. A new
           machine's latches start at 0. */
        for (n = 0; n < LPT_PORTS; n++) {
                ports[n].addr = 0;
                ports[n].dat = 0;
                ports[n].ctrl = 0;
        }
        lpt_port_init(0, 0x0378);
        lpt_port_init(1, 0x0278);
}

void lpt1_init(uint16_t port) {
        if (port)
                lpt_port_init(0, port);
}
void lpt1_remove() { lpt_port_remove(0); }
void lpt2_init(uint16_t port) {
        if (port)
                lpt_port_init(1, port);
}
void lpt2_remove() { lpt_port_remove(1); }

/* The Amstrad decodes 378h-37Ah itself: port 2's registers there would be in its way. */
void lpt2_remove_ams() { io_removehandler(0x0379, 0x0002, lpt_read, NULL, NULL, lpt_write, NULL, NULL, &ports[1]); }

void lpt_init_builtin() {
        pcem_add_lpt(&l_none);
        pcem_add_lpt(&l_dss);
        pcem_add_lpt(&l_lpt_dac);
        pcem_add_lpt(&l_lpt_dac_stereo);
        pcem_add_lpt(&l_lpt_tape);
}

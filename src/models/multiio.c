#include <stdlib.h>
#include <string.h>

#include "ibm.h"
#include "device.h"
#include "board_io.h"
#include "gameport.h"
#include "lpt.h"
#include "multiio.h"
#include "serial.h"

int MULTIIO = 0;
int multiio_board_serial = 0, multiio_board_parallel = 0;

typedef struct multiio_t {
        int serial[2]; /* the machine's serial port each of the card's is, -1 when off or without room */
        int parallel;  /* the machine's parallel port, or -1 */
        void *gameport;
} multiio_t;

static multiio_t *running = NULL;

int multiio_serial_port(int n) { return running && n >= 0 && (running->serial[0] == n || running->serial[1] == n); }

int multiio_parallel_port(int n) { return running && n >= 0 && running->parallel == n; }

/* COM1 and COM3 on IRQ 4, COM2 and COM4 on IRQ 3. */
static int serial_irq(uint16_t addr) { return (addr == 0x3f8 || addr == 0x3e8) ? 4 : 3; }

static void *multiio_init() {
        multiio_t *m = malloc(sizeof(multiio_t));
        static const char *const serial_keys[2] = {"serial1", "serial2"};
        uint16_t addr;
        int k;
        int on = 0; /* the card's ports go after the board's one after another: the ones turned on */

        memset(m, 0, sizeof(multiio_t));
        for (k = 0; k < 2; k++) {
                addr = device_get_config_int((char *)serial_keys[k]);
                m->serial[k] = addr ? board_io_card_port(multiio_board_serial, on++, SERIAL_PORTS) : -1;
                if (m->serial[k] == 0)
                        serial1_init(addr, serial_irq(addr), 0);
                else if (m->serial[k] == 1)
                        serial2_init(addr, serial_irq(addr), 0);
        }
        addr = device_get_config_int("parallel");
        m->parallel = addr ? board_io_card_port(multiio_board_parallel, 0, LPT_PORTS) : -1;
        if (m->parallel >= 0)
                lpt_port_init(m->parallel, addr);
        if (device_get_config_int("gameport"))
                m->gameport = gameport_add(GAMEPORT_IO, 0x0200, 0x0008);
        running = m;
        return m;
}

static void multiio_close(void *p) {
        multiio_t *m = (multiio_t *)p;
        int k;

        for (k = 0; k < 2; k++) {
                if (m->serial[k] == 0)
                        serial1_remove();
                else if (m->serial[k] == 1)
                        serial2_remove();
        }
        if (m->parallel >= 0)
                lpt_port_remove(m->parallel);
        gameport_remove(m->gameport);
        if (running == m)
                running = NULL;
        free(m);
}

static device_config_t multiio_config[] = {
        {.name = "serial1",
         .description = "Serial port A",
         .type = CONFIG_SELECTION,
         .selection = {{.description = "3F8h (COM1)", .value = 0x3f8},
                       {.description = "2F8h (COM2)", .value = 0x2f8},
                       {.description = "3E8h (COM3)", .value = 0x3e8},
                       {.description = "2E8h (COM4)", .value = 0x2e8},
                       {.description = "Off", .value = 0},
                       {.description = ""}},
         .default_int = 0x3f8},
        {.name = "serial2",
         .description = "Serial port B",
         .type = CONFIG_SELECTION,
         .selection = {{.description = "3F8h (COM1)", .value = 0x3f8},
                       {.description = "2F8h (COM2)", .value = 0x2f8},
                       {.description = "3E8h (COM3)", .value = 0x3e8},
                       {.description = "2E8h (COM4)", .value = 0x2e8},
                       {.description = "Off", .value = 0},
                       {.description = ""}},
         .default_int = 0x2f8},
        {.name = "parallel",
         .description = "Parallel port",
         .type = CONFIG_SELECTION,
         .selection = {{.description = "378h", .value = 0x378},
                       {.description = "278h", .value = 0x278},
                       {.description = "3BCh", .value = 0x3bc},
                       {.description = "Off", .value = 0},
                       {.description = ""}},
         .default_int = 0x378},
        {.name = "gameport", .description = "Game port", .type = CONFIG_BINARY, .default_int = 1},
        {.type = -1}};

device_t multiio_device = {MULTIIO_SECTION, 0, multiio_init, multiio_close, NULL, NULL, NULL, NULL, multiio_config};

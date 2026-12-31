#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ibm.h"
#include "device.h"
#include "io.h"
#include "sound.h"

typedef struct card_t {
        uint8_t calls; /*init 1, speed_changed 10h, force_redraw 40h; read at port 220h*/
} card_t;

static uint8_t card_read(uint16_t port, void *p) { return ((card_t *)p)->calls; }

static void *card_init() {
        card_t *card = malloc(sizeof(card_t));

        card->calls = 1;
        io_sethandler(0x220, 1, card_read, NULL, NULL, NULL, NULL, NULL, card);
        return card;
}
/*The test sees the close in one of MetaPC's variables.*/
static void card_close(void *p) {
        sound_pos_global = ((card_t *)p)->calls;
        free(p);
}
static int card_available() { return 0; }
static void card_speed_changed(void *p) { ((card_t *)p)->calls += 0x10; }
static void card_force_redraw(void *p) { ((card_t *)p)->calls += 0x40; }
static void card_add_status_info(char *s, int max_len, void *p) { snprintf(s, max_len, "hooks"); }

static device_t card = {"another name", 0xff, card_init, card_close, card_available, card_speed_changed, card_force_redraw,
                        card_add_status_info};

device_t *metapc_card_device(const char *name) { return strcmp(name, "cms") ? NULL : &card; }

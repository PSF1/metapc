/* The parallel ports (src/lpt/lpt.c): every port the board has answers at
   its own address with its own latches and its own device; a Super I/O
   moves a port and its device goes with it; a device learns which port it
   is plugged into, so the cassette interface on port 2 reads the tape at
   278h; old configurations with lpt1_device put the device on port 1. */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ibm.h"
#include "io.h"
#include "lpt.h"
#include "audio_route.h"
#include "lpt_tape.h"
#include "config.h"

#include <pcem/devices.h>
#include <pcem/defines.h>

static int failures;

#define CHECK(cond, ...)                                                                                                         \
        do {                                                                                                                     \
                if (!(cond)) {                                                                                                   \
                        failures++;                                                                                              \
                        fprintf(stdout, "FAIL %s:%d: ", __FILE__, __LINE__);                                                     \
                        fprintf(stdout, __VA_ARGS__);                                                                            \
                        fprintf(stdout, "\n");                                                                                   \
                }                                                                                                                \
        } while (0)

/* ---------------------------------------------------------------- what lpt.c and io.c take from the emulator */

int amstrad_latch;
int sound_pos_global;

void pclog(const char *format, ...) {}
void timer_sync_tsc(void) {} /* io.c: no CPU runs here */

/* The configuration: [head] name = value, kept as strings. */
#define CONF_MAX 32
static char conf_head[CONF_MAX][64], conf_key[CONF_MAX][64], conf_val[CONF_MAX][64];
static int conf_used[CONF_MAX];

static int conf_find(const char *head, const char *name) {
        int i;
        for (i = 0; i < CONF_MAX; i++)
                if (conf_used[i] && !strcmp(conf_head[i], head ? head : "") && !strcmp(conf_key[i], name))
                        return i;
        return -1;
}

static void conf_clear(void) { memset(conf_used, 0, sizeof(conf_used)); }

char *config_get_string(int is_global, char *head, char *name, char *def) {
        int i = conf_find(head, name);
        return i < 0 ? def : conf_val[i];
}

void config_set_string(int is_global, char *head, char *name, char *val) {
        int i = conf_find(head, name);
        if (i < 0)
                for (i = 0; i < CONF_MAX && conf_used[i]; i++)
                        ;
        if (i >= CONF_MAX)
                return;
        conf_used[i] = 1;
        snprintf(conf_head[i], sizeof(conf_head[i]), "%s", head ? head : "");
        snprintf(conf_key[i], sizeof(conf_key[i]), "%s", name);
        snprintf(conf_val[i], sizeof(conf_val[i]), "%s", val);
}

int config_get_int(int is_global, char *head, char *name, int def) {
        int i = conf_find(head, name);
        return i < 0 ? def : atoi(conf_val[i]);
}

void config_delete(int is_global, char *head, char *name) {
        int i = conf_find(head, name);
        if (i >= 0)
                conf_used[i] = 0;
}

/* The device list (src/plugin-api/device.c). */
LPT_DEVICE *lpt_devices[LPT_MAX];

void pcem_add_lpt(LPT_DEVICE *lpt) {
        int c = 0;
        while (lpt_devices[c])
                c++;
        lpt_devices[c] = lpt;
}

/* Built-in devices lpt.c lists and this test does not use. */
lpt_device_t dss_device = {"Disney Sound Source"};
lpt_device_t lpt_dac_device = {"LPT DAC / Covox Speech Thing"};
lpt_device_t lpt_dac_stereo_device = {"Stereo LPT DAC"};

/* ---------------------------------------------------------------- a device that tells which port it is on */

typedef struct probe_t {
        int port;
        uint8_t last_data, last_ctrl;
        int writes;
} probe_t;

static probe_t *probes[LPT_PORTS];
static int probe_closed;

static void *probe_init() {
        probe_t *p = calloc(1, sizeof(probe_t));
        p->port = lpt_device_port();
        if (p->port >= 0 && p->port < LPT_PORTS)
                probes[p->port] = p;
        return p;
}

static void probe_close(void *priv) {
        probe_t *p = (probe_t *)priv;
        if (p->port >= 0 && p->port < LPT_PORTS)
                probes[p->port] = NULL;
        probe_closed++;
        free(p);
}

static void probe_write_data(uint8_t val, void *priv) {
        probe_t *p = (probe_t *)priv;
        p->last_data = val;
        p->writes++;
}

static void probe_write_ctrl(uint8_t val, void *priv) { ((probe_t *)priv)->last_ctrl = val; }

/* The status lines say the port: 10h on port 1, 20h on port 2, 30h on port 3. */
static uint8_t probe_read_status(void *priv) { return (uint8_t)((((probe_t *)priv)->port + 1) << 4); }

static lpt_device_t probe_device = {"Probe", 0, probe_init, probe_close, NULL, NULL, NULL, NULL, NULL,
                                    probe_write_data, probe_write_ctrl, probe_read_status};
static LPT_DEVICE l_none = {"None", "none", NULL};
static LPT_DEVICE l_probe = {"Probe", "probe", &probe_device};
static LPT_DEVICE l_tape = {"Cassette interface (tape player)", "tape", &lpt_tape_device};

/* ---------------------------------------------------------------- a tape source with a level the test sets */

static int tape_level_now = -1;
static int tape_level(void *priv) { return tape_level_now; }
static void tape_render(int16_t *buf, int from, int to, void *priv) {}
static audio_source_t tape_src;

/* ---------------------------------------------------------------- tests */

static void fresh(void) {
        lpt_devices_close();
        conf_clear();
        io_init();
        audio_route_reset();
        memset(lpt_port_device, 0, sizeof(lpt_port_device));
        memset(probes, 0, sizeof(probes));
        probe_closed = 0;
}

/* A board as PCem always made them: port 1 at 378h, port 2 at 278h, each with its own latches. */
static void test_two_ports(void) {
        fresh();
        lpt_init();
        CHECK(lpt_port_addr(0) == 0x378, "port 1 at %03X", lpt_port_addr(0));
        CHECK(lpt_port_addr(1) == 0x278, "port 2 at %03X", lpt_port_addr(1));
        CHECK(lpt_port_addr(2) == 0, "port 3 at %03X", lpt_port_addr(2));
        outb(0x378, 0x55);
        outb(0x278, 0xaa);
        outb(0x37a, 0x04);
        outb(0x27a, 0x0c);
        CHECK(inb(0x378) == 0x55, "378h reads %02X", inb(0x378));
        CHECK(inb(0x278) == 0xaa, "278h reads %02X", inb(0x278));
        CHECK(inb(0x37a) == 0x04, "37Ah reads %02X", inb(0x37a));
        CHECK(inb(0x27a) == 0x0c, "27Ah reads %02X", inb(0x27a));
        CHECK(inb(0x3bc) == 0xff, "3BCh answers: %02X", inb(0x3bc));
}

/* A Super I/O that has one port takes port 2 away and puts port 1 where its BIOS says. */
static void test_super_io_moves_port(void) {
        fresh();
        lpt_init();
        lpt1_remove();
        lpt2_remove();
        CHECK(lpt_port_addr(0) == 0 && lpt_port_addr(1) == 0, "ports left at %03X, %03X", lpt_port_addr(0), lpt_port_addr(1));
        CHECK(inb(0x378) == 0xff && inb(0x278) == 0xff, "removed ports answer");
        lpt1_init(0x3bc);
        outb(0x3bc, 0x12);
        CHECK(inb(0x3bc) == 0x12, "3BCh reads %02X", inb(0x3bc));
        CHECK(lpt_port_addr(0) == 0x3bc, "port 1 at %03X", lpt_port_addr(0));
        /* Set again at another address: it moves, it is not mapped twice. */
        lpt1_init(0x378);
        CHECK(inb(0x3bc) == 0xff, "the old address still answers");
        CHECK(inb(0x378) == 0x12, "378h reads %02X", inb(0x378));
        lpt1_init(0x378);
        outb(0x378, 0x34);
        CHECK(inb(0x378) == 0x34, "378h mapped twice reads %02X", inb(0x378));
        lpt_port_remove(0);
        CHECK(inb(0x378) == 0xff, "378h answers after removing a port set twice");
}

/* Each port has its own device instance, which knows its port and follows it when it moves. */
static void test_device_per_port(void) {
        fresh();
        lpt_init();
        strcpy(lpt_port_device[0], "probe");
        strcpy(lpt_port_device[1], "probe");
        lpt_devices_init();
        CHECK(probes[0] && probes[1], "instances: port 1 %p, port 2 %p", (void *)probes[0], (void *)probes[1]);
        if (!probes[0] || !probes[1])
                return;
        CHECK(lpt_device_port() == -1, "a device is being set up after init: %d", lpt_device_port());
        outb(0x378, 0x11);
        outb(0x278, 0x22);
        outb(0x27a, 0x05);
        CHECK(probes[0]->last_data == 0x11 && probes[0]->writes == 1, "port 1's device got %02X (%d writes)", probes[0]->last_data,
              probes[0]->writes);
        CHECK(probes[1]->last_data == 0x22 && probes[1]->writes == 1, "port 2's device got %02X (%d writes)", probes[1]->last_data,
              probes[1]->writes);
        CHECK(probes[1]->last_ctrl == 0x05 && probes[0]->last_ctrl == 0, "control went to %02X / %02X", probes[0]->last_ctrl,
              probes[1]->last_ctrl);
        CHECK(inb(0x379) == 0x10, "379h reads %02X", inb(0x379));
        CHECK(inb(0x279) == 0x20, "279h reads %02X", inb(0x279));

        lpt_port_init(0, 0x3bc);
        outb(0x3bc, 0x33);
        CHECK(probes[0]->last_data == 0x33, "port 1's device after the move got %02X", probes[0]->last_data);
        CHECK(inb(0x3bd) == 0x10, "3BDh reads %02X", inb(0x3bd));

        lpt_devices_close();
        CHECK(probe_closed == 2, "%d devices closed", probe_closed);
        CHECK(inb(0x3bd) == 0x00, "a port without a device reads status %02X", inb(0x3bd));
}

/* A third port, as an ISA multi-I/O card adds. */
static void test_third_port(void) {
        fresh();
        lpt_init();
        strcpy(lpt_port_device[2], "probe");
        lpt_devices_init();
        lpt_port_init(2, 0x3bc);
        outb(0x3bc, 0x44);
        CHECK(probes[2] && probes[2]->last_data == 0x44, "port 3's device did not get the write");
        CHECK(inb(0x3bd) == 0x30, "3BDh reads %02X", inb(0x3bd));
        CHECK(inb(0x378) == 0x00 && inb(0x278) == 0x00, "ports 1 and 2 changed: %02X %02X", inb(0x378), inb(0x278));
}

/* An unknown device name leaves the port empty. */
static void test_unknown_device(void) {
        fresh();
        lpt_init();
        strcpy(lpt_port_device[0], "gone");
        lpt_devices_init();
        CHECK(probes[0] == NULL, "a device was set up");
        outb(0x378, 0x66);
        CHECK(inb(0x378) == 0x66 && inb(0x379) == 0, "the empty port reads %02X %02X", inb(0x378), inb(0x379));
}

/* The configuration: [Parallel ports] port1..port3; an old lpt1_device still goes on port 1. */
static void test_config(void) {
        fresh();
        config_set_string(CFG_MACHINE, NULL, "lpt1_device", "probe");
        lpt_config_load();
        CHECK(!strcmp(lpt_port_device[0], "probe"), "port 1 from lpt1_device: '%s'", lpt_port_device[0]);
        CHECK(!lpt_port_device[1][0] && !lpt_port_device[2][0], "ports 2, 3: '%s' '%s'", lpt_port_device[1], lpt_port_device[2]);

        strcpy(lpt_port_device[1], "tape");
        lpt_config_save();
        CHECK(!strcmp(config_get_string(CFG_MACHINE, "Parallel ports", "port1", ""), "probe"), "port1 saved as '%s'",
              config_get_string(CFG_MACHINE, "Parallel ports", "port1", ""));
        CHECK(!strcmp(config_get_string(CFG_MACHINE, "Parallel ports", "port2", ""), "tape"), "port2 saved as '%s'",
              config_get_string(CFG_MACHINE, "Parallel ports", "port2", ""));
        CHECK(config_get_string(CFG_MACHINE, NULL, "lpt1_device", NULL) == NULL, "lpt1_device kept");

        /* The new keys win over the old one. */
        config_set_string(CFG_MACHINE, NULL, "lpt1_device", "dss");
        config_set_string(CFG_MACHINE, "Parallel ports", "port1", "none");
        memset(lpt_port_device, 0, sizeof(lpt_port_device));
        lpt_config_load();
        CHECK(!strcmp(lpt_port_device[0], "none"), "port 1: '%s'", lpt_port_device[0]);
        CHECK(!strcmp(lpt_port_device[1], "tape"), "port 2: '%s'", lpt_port_device[1]);
}

static void plug_tape(void) {
        memset(&tape_src, 0, sizeof(tape_src));
        tape_src.id = "tape";
        tape_src.name = "Cassette recorder";
        tape_src.render = tape_render;
        tape_src.level = tape_level;
        audio_source_add(&tape_src);
}

/* The cassette interface on port 2 takes the recorder plugged into "lpt2.cassette" and shows it at 278h. */
static void test_tape_on_port_2(void) {
        fresh();
        lpt_init();
        config_set_string(CFG_MACHINE, "Audio connections", "tape", "lpt2.cassette");
        plug_tape();
        strcpy(lpt_port_device[1], "tape");
        lpt_devices_init();
        CHECK(tape_src.input && !strcmp(tape_src.input->id, "lpt2.cassette"), "the recorder is plugged into '%s'",
              tape_src.input ? tape_src.input->id : "(nothing)");
        outb(0x278, 0x00);
        outb(0x378, 0x00);
        tape_level_now = 1;
        CHECK(inb(0x278) == 0x10, "278h with the tape high reads %02X", inb(0x278));
        CHECK(inb(0x378) == 0x00, "378h with the tape high reads %02X", inb(0x378));
        tape_level_now = 0;
        outb(0x278, 0xff);
        CHECK(inb(0x278) == 0xef, "278h with the tape low reads %02X", inb(0x278));
        tape_level_now = -1;
        CHECK(inb(0x278) == 0xff, "278h with the tape stopped reads %02X", inb(0x278));
        lpt_devices_close();
        tape_level_now = 1;
        outb(0x278, 0x00);
        CHECK(inb(0x278) == 0x00, "278h after closing reads %02X", inb(0x278));
        tape_level_now = -1;
}

/* An old machine: lpt1_device = tape and no connection set, so the recorder goes to the cable on port 1. */
static void test_old_tape_config(void) {
        fresh();
        lpt_init();
        config_set_string(CFG_MACHINE, NULL, "lpt1_device", "tape");
        lpt_config_load();
        plug_tape();
        lpt_devices_init();
        CHECK(tape_src.input && !strcmp(tape_src.input->id, "lpt1.cassette"), "the recorder is plugged into '%s'",
              tape_src.input ? tape_src.input->id : "(nothing)");
        outb(0x378, 0x00);
        tape_level_now = 1;
        CHECK(inb(0x378) == 0x10, "378h with the tape high reads %02X", inb(0x378));
        tape_level_now = -1;
}

/* The cable's input on each port, and back. */
static void test_cassette_ids(void) {
        char id[32];
        lpt_cassette_input_id(1, id, sizeof(id));
        CHECK(!strcmp(id, "lpt2.cassette"), "port 2's cable is '%s'", id);
        CHECK(lpt_cassette_port("lpt1.cassette") == 0, "lpt1.cassette on port %d", lpt_cassette_port("lpt1.cassette"));
        CHECK(lpt_cassette_port("lpt3.cassette") == 2, "lpt3.cassette on port %d", lpt_cassette_port("lpt3.cassette"));
        CHECK(lpt_cassette_port("lpt4.cassette") == -1, "lpt4.cassette on a port");
        CHECK(lpt_cassette_port("lpt1.cassettes") == -1, "lpt1.cassettes on a port");
        CHECK(lpt_cassette_port("sound.line") == -1, "sound.line on a port");
        CHECK(lpt_cassette_port("") == -1, "nothing on a port");
}

int main(void) {
        pcem_add_lpt(&l_none);
        pcem_add_lpt(&l_probe);
        pcem_add_lpt(&l_tape);

        test_two_ports();
        test_super_io_moves_port();
        test_device_per_port();
        test_third_port();
        test_unknown_device();
        test_config();
        test_tape_on_port_2();
        test_old_tape_config();
        test_cassette_ids();
        lpt_devices_close();

        if (failures) {
                fprintf(stdout, "%d failures\n", failures);
                return 1;
        }
        fprintf(stdout, "parallel ports: all passed\n");
        return 0;
}

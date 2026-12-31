/*
  intel_board.c - board registers of the Intel Premiere/PCI, Advanced/EV and
  Advanced/ZP, a C chipset plugin for MetaPC (see README.md).

  A copy of src/models/intel.c: it behaves the same, access for access
  (tests/chipset checks the two against each other).

  Original code (PCem, https://pcem-emulator.co.uk/):
    Copyright (C) 2007-2020 Sarah Walker and Contributors
    Copyright (C) 2021-2026 Michael Manley, Sarah Walker and Contributors

  MetaPC changes:
    Copyright (C) 2026 Pedro A. Pelaez

  Licensed under the GNU General Public License, version 2 (see COPYING).

  ---------------------------------------------------------------------------

  The Premiere/PCI (intel_batman)

    73h, 75h  the board's settings: always FFh and DFh; read only
    78h, 79h  a timer that counts down microseconds, 16 bits, low byte at 78h.
              A write to either byte starts it again; it stops at 0. A read
              takes the time of a PIT clock.
    92h       bit 1 the A20 gate, bit 0 resets the CPU when it goes from 0 to
              1; all the bits read back

  The Advanced/EV and Advanced/ZP (intel_endeavor, intel_zappa)

    79h, read only: the switches of the board
      bit 0     switch 6, the CPU's multiplier: 1 3/2, 0 2
      bit 1     Advanced/EV: no power supply that turns itself off
      bit 2     Advanced/EV: sound on the board
      bits 3-4  switches 7 and 8, the bus: 0 50 MHz, 1 60 MHz, 2 66 MHz
      bit 5     switch 5: the BIOS's Setup can be entered
      bit 6     switch 4: keep the CMOS (0 clears it)
      bit 7     switch 3: keep the password (0 clears it)
    Bits 0 and 3-4 are set for the CPU the machine has, bits 7-5 always, and
    bits 2-1 never.
*/
#include "ibm.h"
#include "cpu.h"
#include "io.h"
#include "mem.h"
#include "pit.h"
#include "timer.h"
#include "x86.h"

/* ---- Premiere/PCI ---- */

static uint8_t port_92;

static uint8_t batman_read(uint16_t port, void *priv) {
        switch (port) {
        case 0x73:
                return 0xff;
        case 0x75:
                return 0xdf;
        default:
                return port_92;
        }
}

static void batman_port_92_write(uint16_t port, uint8_t val, void *priv) {
        if ((mem_a20_alt ^ val) & 2) {
                mem_a20_alt = val & 2;
                mem_a20_recalc();
        }
        if ((~port_92 & val) & 1) {
                softresetx86();
                cpu_set_edx();
        }
        port_92 = val;
}

static uint16_t timer_latch;
static pc_timer_t batman_timer;

static void batman_timer_over(void *priv) {}

static void batman_timer_write(uint16_t addr, uint8_t val, void *priv) {
        if (addr & 1)
                timer_latch = (timer_latch & 0xff) | (val << 8);
        else
                timer_latch = (timer_latch & 0xff00) | val;
        timer_set_delay_u64(&batman_timer, timer_latch * TIMER_USEC);
}

static uint8_t batman_timer_read(uint16_t addr, void *priv) {
        uint16_t left;

        cycles -= (int)(PITCONST >> 32);

        left = timer_get_remaining_us(&batman_timer);
        return (addr & 1) ? left >> 8 : left & 0xff;
}

/* ---- Advanced/EV and Advanced/ZP ---- */

static uint8_t switches_read(uint16_t port, void *priv) {
        /*The CPU's speed and that of the PCI bus, half the CPU's bus*/
        static const struct {
                int rspeed, pci_speed;
                uint8_t bits;
        } speeds[] = {{75000000, 25000000, 0x01},         {90000000, 30000000, 0x01 | 0x08}, {100000000, 25000000, 0x00},
                      {100000000, 33333333, 0x01 | 0x10}, {120000000, 30000000, 0x08},       {133333333, 33333333, 0x10}};
        int c;

        for (c = 0; c < (int)(sizeof(speeds) / sizeof(speeds[0])); c++)
                if (cpu_s->rspeed == speeds[c].rspeed && cpu_s->pci_speed == speeds[c].pci_speed)
                        return 0xe0 | speeds[c].bits;
        return 0xe0 | 0x10; /*TODO: how are the overdrive processors configured?*/
}

/*intel_batman_init(), intel_endeavor_init() and intel_zappa_init() of the C
  code.*/
int metapc_chipset_start(const char *name) {
        if (strcmp(name, "intel_batman")) {
                io_sethandler(0x0079, 0x0001, switches_read, NULL, NULL, NULL, NULL, NULL, NULL);
                return 0;
        }
        io_sethandler(0x0073, 0x0001, batman_read, NULL, NULL, NULL, NULL, NULL, NULL);
        io_sethandler(0x0075, 0x0001, batman_read, NULL, NULL, NULL, NULL, NULL, NULL);
        io_sethandler(0x0078, 0x0002, batman_timer_read, NULL, NULL, batman_timer_write, NULL, NULL, NULL);
        io_sethandler(0x0092, 0x0001, batman_read, NULL, NULL, batman_port_92_write, NULL, NULL, NULL);
        port_92 = 0;
        timer_add(&batman_timer, batman_timer_over, NULL, 0);
        return 0;
}

#!/usr/bin/env python3
"""The C chipset plugins on real boots, with no ROM we may not ship.

Each case boots a board whose chipset is a C plugin (plugins/chipset) on the
MetaPC test BIOS (src/testbios) through the MCP server, twice at once: on
the plugin, and on MetaPC's built-in C code for that chipset (the plugin turned
off by a copy of its plugin.ini with enabled = 0 in the machine's own data
folder). The log must say that the plugin set the chipset up, and only in
the first run; the test BIOS must finish without failures on both, with
the same hashes.

Then, with the machine paused, the test drives the chipset's registers
through write_port and read_port as a BIOS does: every register it walks
gets 00h, FFh, 55h, AAh and each bit alone in turn, then its value from
before; some cases also set several registers at once (steps). After each
write it reads the register back, and probes memory through read_memory and
write_memory (low RAM, each 32 KB of C0000h-FFFFFh, the RAM above 1 MB, its
top, the BIOS at the top of the address space, and the chipset's own
areas): what a read gives, and whether a write there lands where reads come
from (shadow RAM, banks, remapping, the A20 gate). Everything read on the
plugin must be what the built-in code gives.

Where the effect is known, the test also checks it outright (shadow RAM of
the BIOS and the option ROM areas, the Super I/O moving a serial port).
The OPTi 82C802G and the Suntac ST62C00x have no built-in code: they get those
checks alone.

A Bochs BIOS case (bios/bochs, free) boots the OPTi 495 AMI 386DX to the
BIOS's "No bootable device", on the plugin and on the built-in code.

  python tests/machine/chipset_machines.py PCEM_EXE [--bios FILE]
         [--work DIR] [--only NAME ...] [--keep] [--plugin DIR]

--plugin DIR runs a copy of a chipset plugin (a folder named as its folder
in plugins/chipset) in place of the installed one, such as one changed on
purpose, to see that the test finds the change.

PCEM_EXE must find its C plugins and their SDK (an installed MetaPC, such
as build/dist/bin/pcem.exe). Exit status 0 when every case passed.
"""
import argparse
import os
import random
import shutil
import sys
import tempfile
import threading

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from cplugin_machines import DEFAULT_BIOS, RESULTS, McpClient, parse_results  # noqa: E402

HERE = os.path.dirname(os.path.abspath(__file__))
BOCHS_BIOS = os.path.join(HERE, "..", "..", "bios", "bochs", "bochs-legacy-2.8-metapc.bin")

# All bits, none, every other one, then each bit alone (a field's value
# of one bit: a serial port's address, a bank's size).
WALK_VALUES = [0x00, 0xFF, 0x55, 0xAA, 0x01, 0x02, 0x04, 0x08, 0x10, 0x20, 0x40, 0x80]

# Bits never written: port 92h bit 0 resets the CPU.
PORT_MASKS = {0x92: 0xFE}


def idx(index_port, data_port, indexes):
    """Registers behind an index port and a data port: (kind, index port, data port, index)."""
    return [("idx", index_port, data_port, i) for i in indexes]


def ports(*ps, width=8):
    return [("port", p, width) for p in ps]


def pci(dev, regs, bus=0, func=0):
    return [("pci", bus, dev, func, r) for r in regs]


def pci2(dev, regs, func=0):
    """The same on a board with PCI configuration mechanism 2 (430LX)."""
    return [("pci2", dev, func, r) for r in regs]


# name: the case. board: the model, its CPU (table, index), memory (KB), video card;
# chipsets: those the log must say the plugin set up; plugin: its folder in plugins/chipset;
# builtin: the chipset has built-in code to compare with; walk: the registers;
# steps: settings of several registers at once ([(register, value)...]), as a
# BIOS makes them, each looked at as a walk's value is;
# preboot: port writes before the BIOS runs; prologue: port writes before the walk
# (unlocking); config: more lines of the machine's configuration (a board's
# Super I/O chip); others: the board's other chips on a plugin of their own,
# in both runs (chipset: plugin); extra_probes: addresses of
# the chipset's own; sense: ports read at each step; check: a function with
# checks of its own.
CASES = []

# The south bridge of a board (and the APICs of the S1564D), on a plugin of its
# own in both runs of the board's other cases (chipset: plugin).
SOUTH_BRIDGES = {**dict.fromkeys(("zappa", "infowaym", "endeavor", "pb570", "430vx", "p55va", "p55tvp4", "p55t2p4", "vs440fx",
                                  "peak6020"),
                                 {"piix": "piix"}),
                 "s1564d": {"piix": "piix", "apic": "apic", "ioapic": "ioapic"},
                 "ga686bx": {"piix4": "piix"},
                 "fic_va503p": {"vt82c586b": "vt82c586b"},
                 "revenge": {"sio": "sio"},
                 "pb520r": {"sio": "sio", "cmd640": "cmd640"}}


def case(name, board, cpu, mem, chipsets, plugin, walk, gfx="cga", builtin=True, prologue=(), extra_probes=(),
         check=None, bus24=False, sense=(), preboot=(), steps=(), config=None, others=None,
         sections=None):
    CASES.append(dict(name=name, board=board, cpu=cpu, mem=mem, chipsets=chipsets, plugin=plugin, walk=walk,
                      gfx=gfx, builtin=builtin, prologue=list(prologue), extra_probes=list(extra_probes),
                      check=check, bus24=bus24, sense=list(sense), preboot=list(preboot), steps=list(steps),
                      config=config or {}, sections=sections or {},
                      others={**{c: p for c, p in SOUTH_BRIDGES.get(board, {}).items() if c not in chipsets},
                              **(others or {})}))


# Ports read at each step where the chipset moves the board's serial ports
# and floppy controller: the serial ports' scratch registers, the
# controller's status.
UART_FDC = [0x3FF, 0x2FF, 0x3EF, 0x2EF, 0x3F4, 0x37A, 0x27A]


# ---- Checks of the effect, where it is known ----

def find_byte(m, base, avoid=(0x00, 0xFF)):
    """An address in the 4 KB at base whose byte is none of avoid, and that byte."""
    data = m.read(base, 4096)
    for i, b in enumerate(data):
        if b not in avoid:
            return base + i, b
    raise RuntimeError(f"no byte other than {avoid} at {base:X}h")


def bios_shadow_copy(m, problems, label, rom_read_ram_write, ram_read_protected, base=0xF0000):
    """A BIOS copying itself into shadow RAM: with reads from the ROM and writes
    to the RAM below it, a write does not show; once reads come from the RAM,
    it does, and a write does not land (write protected). The write is FFh
    where it may reach a flash chip (the read array command, harmless)."""
    rom_read_ram_write()
    addr, b = find_byte(m, base)
    m.write(addr, b ^ 0xFF)
    if m.read(addr)[0] != b:
        problems.append(f"{label}: reads from the ROM, but a write to {addr:X}h shows")
    ram_read_protected()
    got = m.read(addr)[0]
    if got != b ^ 0xFF:
        problems.append(f"{label}: reads from the shadow RAM give {got:02X}h at {addr:X}h, not the {b ^ 0xFF:02X}h"
                        " written to it")
    m.write(addr, 0xFF)
    if m.read(addr)[0] != b ^ 0xFF:
        problems.append(f"{label}: the shadow RAM is write protected, but a write to {addr:X}h landed")


def ram_window(m, problems, label, addr, ram):
    """Reads and writes at addr go to RAM (ram) or not."""
    before = m.read(addr)[0]
    m.write(addr, before ^ 0x5A)
    landed = m.read(addr)[0] == before ^ 0x5A
    if landed:
        m.write(addr, before)
    if landed != ram:
        problems.append(f"{label}: a write to {addr:X}h {'did not land' if ram else 'landed'}")


def opti495_check(m, problems):
    def reg22(v):
        return lambda: m.idx_write(0x22, 0x24, 0x22, v)
    old = m.idx_read(0x22, 0x24, 0x22)
    bios_shadow_copy(m, problems, "OPTi 495 register 22h", reg22(old | 0x80), reg22(old & 0x7F))
    m.idx_write(0x22, 0x24, 0x22, old)


def opti802g_check(m, problems):
    def reg(r, v):
        return lambda: m.idx_write(0x22, 0x24, r, v)
    old22 = m.idx_read(0x22, 0x24, 0x22)
    old23 = m.idx_read(0x22, 0x24, 0x23)
    old26 = m.idx_read(0x22, 0x24, 0x26)
    if old22 != 0xE4:
        problems.append(f"OPTi 82C802G register 22h is {old22:02X}h after reset, not E4h")
    bios_shadow_copy(m, problems, "OPTi 82C802G register 22h", reg(0x22, old22 | 0x80), reg(0x22, old22 & 0x7F))
    m.idx_write(0x22, 0x24, 0x22, old22)
    # C0000h-C3FFFh: shadow RAM (26h bit 0), then write protected (bit 5); D0000h-D3FFFh (23h bit 0)
    m.idx_write(0x22, 0x24, 0x26, 0x01)
    ram_window(m, problems, "OPTi 82C802G 26h=01h, C0000h shadow RAM", 0xC0010, True)
    ram_window(m, problems, "OPTi 82C802G 26h=01h, C4000h no shadow RAM", 0xC4010, False)
    m.idx_write(0x22, 0x24, 0x26, 0x21)
    ram_window(m, problems, "OPTi 82C802G 26h=21h, C0000h write protected", 0xC0010, False)
    m.idx_write(0x22, 0x24, 0x26, old26)
    m.idx_write(0x22, 0x24, 0x23, 0x01)
    m.idx_write(0x22, 0x24, 0x22, old22 & ~0x10)
    ram_window(m, problems, "OPTi 82C802G 23h=01h, D0000h shadow RAM", 0xD0010, True)
    m.idx_write(0x22, 0x24, 0x22, old22 | 0x10)
    ram_window(m, problems, "OPTi 82C802G 22h bit 4, D0000h write protected", 0xD0010, False)
    m.idx_write(0x22, 0x24, 0x22, old22)
    m.idx_write(0x22, 0x24, 0x23, old23)
    # the scratch registers, and port 92h's A20 bit
    m.out(0xE1, 0x3C)
    if m.inp(0xE1) != 0x3C:
        problems.append("OPTi 82C802G scratch register E1h does not keep 3Ch")
    old92 = m.inp(0x92)
    m.out(0x92, (old92 | 0x02) & 0xFE)
    if not m.inp(0x92) & 0x02:
        problems.append("port 92h bit 1 (A20) does not read back set")
    m.write(0x700, 0x11)
    m.write(0x100700, 0x22)
    if m.read(0x700)[0] != 0x11:
        problems.append("with A20 on (port 92h), a write at 100700h reached 700h")
    m.out(0x92, old92 & 0xFE)


def suntac286_check(ems):
    """The RAM past 640 KB of a 2 MB board: 1408 KB of extended memory, or 88 pages of EMS."""
    def check(m, problems):
        label = "Suntac ST62C00x, " + ("EMS" if ems else "extended memory")
        # A new CMOS: an alarm of FFh goes off every second, and the Protek's BIOS then masks
        # the clock's interrupt and waits more than 20 seconds for the floppy drive
        cmos = m.c.tool("read_cmos").split("00000000")[1].split()[:6]
        if [cmos[i] for i in (1, 3, 5)] != ["00"] * 3:
            problems.append(f"{label}: the clock's alarm in a new CMOS is {cmos[5]}:{cmos[3]}:{cmos[1]}, not 00:00:00")
        # The Award BIOS 3.03 of a board with the C008 waits for the keyboard controller to be
        # busy (bit 1 of port 64h) after it sends the self-test, and stops at POST code 03 if not
        m.out(0x64, 0xAA)
        busy = m.inp(0x64)
        m.c.tool("run_for", ms=5)
        done, answer = m.inp(0x64), m.inp(0x60)
        if not busy & 2 or done & 3 != 1 or answer != 0x55:
            problems.append(f"{label}: keyboard controller's self-test: port 64h {busy:02X}h, then {done:02X}h, answer {answer:02X}h")
        if not ems:
            m.out(0xE8, 0x9D)
            if m.inp(0xE8) != 0xFF:
                problems.append(f"{label}: the EMS registers answer")
            for addr in (0x100010, 0x1FFFF0, 0x200010, 0x25FFF0):
                ram_window(m, problems, label, addr, True)
            ram_window(m, problems, label, 0x260010, False)
            return
        ram_window(m, problems, label, 0x100010, False)
        ram_window(m, problems, label, 0x1FFFF0, False)
        ram_window(m, problems, label, 0xD0010, False)
        m.out(0xE8, 0x9D)
        # bit 7: the register is being transferred, then done. Suntac's EMS drivers wait for both
        status = [m.inp(0xE8), m.inp(0xE8)]
        if status != [0x9D, 0x1D]:
            problems.append(f"{label}: R0 reads {status[0]:02X}h {status[1]:02X}h, not 9Dh 1Dh")
        m.out(0xEA, 0xA0)
        m.out(0xEB, 0xD0)
        # a value in each of the 88 pages, through each bank in turn; then all of them read
        for page in range(0x28, 0x80):
            m.out(0xEC + page % 4, page)
            m.write(0xD0123 + page % 4 * 0x4000, page ^ 0x5A)
        wrong = []
        for page in range(0x28, 0x80):
            bank = (page + 1) % 4
            m.out(0xEC + bank, page)
            if m.read(0xD0123 + bank * 0x4000)[0] != page ^ 0x5A:
                wrong.append(f"{page:02X}h")
        if wrong:
            problems.append(f"{label}: pages {', '.join(wrong)} do not keep what was written")
        for bank in range(4):
            m.out(0xEC + bank, 0)
        ram_window(m, problems, label + ", banks let go", 0xD0010, False)
    return check


def triton_check(name):
    """An i430FX, i430HX, i430VX, i440FX or i440BX."""
    def check(m, problems):
        def pam0(v):
            return lambda: m.pci_write(0, 0, 0, 0x59, v)
        old = m.pci_read(0, 0, 0, 0x59)
        # PAM0 bits 5-4: F0000h-FFFFFh, 2 = writes to the RAM, 1 = reads from it
        bios_shadow_copy(m, problems, f"{name} PAM0", pam0((old & 0x0F) | 0x20), pam0((old & 0x0F) | 0x10))
        m.pci_write(0, 0, 0, 0x59, old)
        # PAM1 bits 1-0: C0000h-C3FFFh
        old5a = m.pci_read(0, 0, 0, 0x5A)
        m.pci_write(0, 0, 0, 0x5A, (old5a & 0xF0) | 0x03)
        ram_window(m, problems, f"{name} PAM1=x3h, C0000h RAM", 0xC0010, True)
        m.pci_write(0, 0, 0, 0x5A, old5a & 0xF0)
        ram_window(m, problems, f"{name} PAM1=x0h, C0000h not RAM", 0xC0010, False)
        m.pci_write(0, 0, 0, 0x5A, old5a)
    return check


def i440bx_check(m, problems):
    triton_check("i440BX")(m, problems)
    # PMCR (7Ah) bit 1 turns the AGP side off: another device ID, no bridge
    old = m.pci_read(0, 0, 0, 0x7A)
    for val, device, bridge in [(old | 0x02, 0x92, 0xFF), (old & ~0x02, 0x90, 0x86)]:
        m.pci_write(0, 0, 0, 0x7A, val)
        got = m.pci_read(0, 0, 0, 0x02), m.pci_read(0, 1, 0, 0x00)
        if got != (device, bridge):
            problems.append(f"i440BX 7Ah={val:02X}h: device ID {got[0]:02X}h, bridge {got[1]:02X}h, "
                            f"not {device:02X}h, {bridge:02X}h")
    m.pci_write(0, 0, 0, 0x7A, old)


def mvp3_check(m, problems):
    def reg(r, v):
        return lambda: m.pci_write(0, 0, 0, r, v)
    # 63h bits 5-4: F0000h-FFFFFh, 1 = writes to the RAM, 2 = reads from it
    old = m.pci_read(0, 0, 0, 0x63)
    bios_shadow_copy(m, problems, "MVP3 63h", reg(0x63, (old & 0xCF) | 0x10), reg(0x63, (old & 0xCF) | 0x20))
    # 63h bits 1-0: 1 = the SMRAM at A0000h open
    reg(0x63, (old & 0xFC) | 0x01)()
    ram_window(m, problems, "MVP3 63h=x1h, A0000h RAM", 0xA0010, True)
    reg(0x63, old & 0xFC)()
    ram_window(m, problems, "MVP3 63h=x0h, A0000h not RAM", 0xA0010, False)
    reg(0x63, old)()
    # 61h bits 1-0: C0000h-C3FFFh
    old = m.pci_read(0, 0, 0, 0x61)
    reg(0x61, old | 0x03)()
    ram_window(m, problems, "MVP3 61h=x3h, C0000h RAM", 0xC0010, True)
    reg(0x61, old & 0xFC)()
    ram_window(m, problems, "MVP3 61h=x0h, C0000h not RAM", 0xC0010, False)
    reg(0x61, old)()


def scamp_check(m, problems):
    def reg(r, v):
        return lambda: m.idx_write(0xEC, 0xED, r, v)
    # FEAXS (11h) bits 5-4: F0000h-F7FFFh, 1 = writes to the RAM, 2 = reads from it
    old = m.idx_read(0xEC, 0xED, 0x11)
    bios_shadow_copy(m, problems, "SCAMP 11h", reg(0x11, (old & 0xCF) | 0x10), reg(0x11, (old & 0xCF) | 0x20))
    reg(0x11, old)()
    # CAXS (0Fh) bits 1-0: C0000h-C3FFFh
    old = m.idx_read(0xEC, 0xED, 0x0F)
    reg(0x0F, old | 0x03)()
    ram_window(m, problems, "SCAMP 0Fh=x3h, C0000h RAM", 0xC0010, True)
    reg(0x0F, old & 0xFC)()
    ram_window(m, problems, "SCAMP 0Fh=x0h, C0000h not RAM", 0xC0010, False)
    # EMS page 0, at C0000h, on the RAM at 200000h
    m.idx_write(0xE8, 0xEA, 0x00, 0x200000 >> 14)
    m.out(0xEB, 0x00)
    reg(0x0C, 0x01)()
    reg(0x0B, 0x80)()
    m.write(0x200010, 0x3C)
    m.write(0xC0011, 0xC3)
    got = m.read(0xC0010)[0], m.read(0x200011)[0]
    if got != (0x3C, 0xC3):
        problems.append(f"SCAMP: EMS page 0 on 200000h reads {got[0]:02X}h and writes {got[1]:02X}h, not 3Ch and C3h")
    reg(0x0B, 0x00)()
    reg(0x0C, 0x00)()
    reg(0x0F, old)()
    # RAMMAP (03h) set for 16 MB (9) on the 4 MB (5): the RAM repeats 4 KB up, and not 2 KB up, as a BIOS sees
    # it to find its size
    old = m.idx_read(0xEC, 0xED, 0x03)
    for v, repeats in [((old & 0xF0) | 0x09, True), (old, False)]:
        reg(0x03, v)()
        places = (0x80700, 0x80F00, 0x81700)
        before = [m.read(a)[0] for a in places]
        m.write(0x81700, 0x11)
        m.write(0x80F00, 0x33)
        m.write(0x80700, 0x22)
        if m.read(0x80F00)[0] != 0x33:
            problems.append(f"SCAMP 03h={v:02X}h: the RAM repeats 2 KB up")
        if (m.read(0x81700)[0] == 0x22) != repeats:
            problems.append(f"SCAMP 03h={v:02X}h: the RAM {'does not repeat' if repeats else 'repeats'} 4 KB up")
        for a, b in zip(places, before):
            m.write(a, b)
    # EEh: a write turns the A20 gate off, a read turns it on
    m.out(0xEE, 0x00)
    off = m.inp(0x92) & 0x02
    m.inp(0xEE)
    if off or not m.inp(0x92) & 0x02:
        problems.append("SCAMP: port EEh does not turn the A20 gate off and on")


def acer386sx_check(m, problems):
    def reg(r, v):
        return lambda: m.idx_write(0x22, 0x23, r, v)

    def scratch(p, v, there, what):
        m.out(p, v)
        if (m.inp(p) == v) != there:
            problems.append(f"Acer 386SX: {what}, but {p:X}h {'does not keep' if there else 'keeps'} {v:02X}h")
    # 0Bh bits 5-4: F0000h, writes to the RAM and reads from it; 0Ah the same for E0000h
    old = m.idx_read(0x22, 0x23, 0x0B)
    bios_shadow_copy(m, problems, "Acer 386SX 0Bh", reg(0x0B, 0x20), reg(0x0B, 0x10))
    reg(0x0B, old)()
    old = m.idx_read(0x22, 0x23, 0x0A)
    reg(0x0A, 0x30)()
    ram_window(m, problems, "Acer 386SX 0Ah=30h, E0000h RAM", 0xE0010, True)
    reg(0x0A, 0x00)()
    ram_window(m, problems, "Acer 386SX 0Ah=00h, E0000h not RAM", 0xE0010, False)
    # FFh written to FFh closes the registers, 14h and 09h open them
    reg(0xFF, 0xFF)()
    reg(0x0A, 0x30)()
    if m.inp(0x23) != 0xFF:
        problems.append("Acer 386SX: the registers closed, but 23h still reads")
    ram_window(m, problems, "Acer 386SX: the registers closed, E0000h not RAM", 0xE0010, False)
    m.out(0x23, 0x14)
    m.out(0x23, 0x09)
    got = m.idx_read(0x22, 0x23, 0x0A)
    if got != 0x00:
        problems.append(f"Acer 386SX: the registers open again, but 0Ah reads {got:02X}h, not 00h")
    reg(0x0A, old)()
    # 3F3h: the serial and parallel ports; 37Fh bit 2: the video chip off
    m.out(0x3F3, 0x00)
    scratch(0x3FF, 0x3C, True, "serial port 1 on")
    scratch(0x378, 0x5A, True, "the parallel port at 378h")
    m.out(0x3F3, 0x06)
    scratch(0x3FF, 0xC3, False, "serial port 1 off")
    scratch(0x2FF, 0x69, True, "serial port 2 on")
    scratch(0x278, 0x96, True, "the parallel port at 278h")
    m.out(0x3F3, 0x00)
    m.out(0x37F, 0x04)
    off = m.inp(0x3CC)
    m.out(0x37F, 0x00)
    on = m.inp(0x3CC)
    if off != 0xFF or on == 0xFF:
        problems.append(f"Acer 386SX: 3CCh of the video chip reads {off:02X}h off and {on:02X}h on")


def sis496_check(m, problems):
    def regs(r44, r45):
        def write():
            m.pci_write(0, 5, 0, 0x45, r45)
            m.pci_write(0, 5, 0, 0x44, r44)
        return write
    # 44h bit 6: F0000h-F7FFFh; 45h: 0 read from the ROM and written to the RAM, 3 read from the RAM
    old = m.pci_read(0, 5, 0, 0x44), m.pci_read(0, 5, 0, 0x45)
    bios_shadow_copy(m, problems, "SiS 496/497 44h=F0h", regs(0xF0, 0x00), regs(0xF0, 0x03))
    # bit 0: C0000h-C7FFFh, also when F0h was there before
    regs(0xF1, 0x02)()
    ram_window(m, problems, "SiS 496/497 44h=F1h, C0000h RAM", 0xC0010, True)
    regs(0xF0, 0x02)()
    ram_window(m, problems, "SiS 496/497 44h=F0h, C0000h not RAM", 0xC0010, False)
    regs(*old)()


def dells200_check(m, problems):
    # A5h bit 0: only the first 256 KB of the RAM (the A20 gate of A4h does not show here: read_memory goes
    # past it; test-chipset compares it)
    for v, ram in [(0x01, False), (0x00, True)]:
        m.out(0xA5, v)
        for addr in (0x40010, 0x9F010, 0x100010):
            ram_window(m, problems, f"Dell System 200 A5h={v:02X}h", addr, ram)
        ram_window(m, problems, f"Dell System 200 A5h={v:02X}h", 0x3F010, True)


def intel_batman_check(m, problems):
    label = "Intel Premiere/PCI"
    got = m.inp(0x73), m.inp(0x75)
    if got != (0xFF, 0xDF):
        problems.append(f"{label}: 73h and 75h read {got[0]:02X}h and {got[1]:02X}h, not FFh and DFh")
    # the timer at 78h: 40000 us, 10 ms of them gone, and then all
    m.out(0x78, 40000 & 0xFF)
    m.out(0x79, 40000 >> 8)
    m.c.tool("run_for", ms=10)
    left = m.inp(0x78) | m.inp(0x79) << 8
    if not 28000 <= left <= 31000:
        problems.append(f"{label}: the timer set for 40000 us says {left} after 10 ms")
    m.c.tool("run_for", ms=40)
    left = m.inp(0x78) | m.inp(0x79) << 8
    if left:
        problems.append(f"{label}: the timer set for 40000 us says {left} after 50 ms")
    # port 92h: bit 0 resets the CPU when it goes from 0 to 1
    m.out(0x92, 0x02)
    m.out(0x92, 0x03)
    regs = m.c.tool("read_registers")
    if "F000" not in regs.upper() or "FFF0" not in regs.upper():
        problems.append(f"{label}: after 03h at port 92h the CPU is not at F000:FFF0: {regs}")
    if m.inp(0x92) != 0x03:
        problems.append(f"{label}: port 92h reads {m.inp(0x92):02X}h, not 03h")


def intel_switches_check(want):
    """Port 79h says the CPU's speed."""
    def check(m, problems):
        if m.inp(0x79) != want:
            problems.append(f"Intel board: the switches at 79h read {m.inp(0x79):02X}h, not {want:02X}h")
    return check


def i430lx_check(m, problems):
    def reg(r, v):
        return lambda: m.pci2_write(0, 0, r, v)
    old = m.pci2_read(0, 0, 0x59)
    bios_shadow_copy(m, problems, "i430LX PAM0", reg(0x59, (old & 0x0F) | 0x20), reg(0x59, (old & 0x0F) | 0x10))
    # PAM1 bits 1-0: C0000h-C3FFFh
    old5a = m.pci2_read(0, 0, 0x5A)
    reg(0x5A, (old5a & 0xF0) | 0x03)()
    ram_window(m, problems, "i430LX PAM1=x3h, C0000h RAM", 0xC0010, True)
    reg(0x5A, old5a & 0xF0)()
    ram_window(m, problems, "i430LX PAM1=x0h, C0000h not RAM", 0xC0010, False)
    reg(0x5A, old5a)()
    # SMRAM locked (72h bit 3): bit 5 does not open it
    reg(0x72, 0x08)()
    reg(0x72, 0x20)()
    ram_window(m, problems, "i430LX 72h locked, A0000h not RAM", 0xA0010, False)
    # a hard reset through CF9h: the BIOS read from the ROM, 72h unlocked, the CPU at its start
    reg(0x59, 0x30)()
    m.out(0xCF9, 0x02)
    m.out(0xCF9, 0x06)
    if m.inp(0xCF9) != 0x06:
        problems.append("i430LX: CF9h does not read back 06h")
    if m.pci2_read(0, 0, 0x59) != 0x0F or m.pci2_read(0, 0, 0x72) != 0x00:
        problems.append("i430LX: a hard reset through CF9h does not set 59h to 0Fh and 72h to 00h")
    regs = m.c.tool("read_registers")
    if "F000" not in regs.upper() or "FFF0" not in regs.upper():
        problems.append(f"i430LX: after a hard reset through CF9h the CPU is not at F000:FFF0: {regs}")
    reg(0x72, 0x20)()
    ram_window(m, problems, "i430LX 72h=20h after a reset, A0000h RAM", 0xA0010, True)
    reg(0x72, 0x00)()
    ram_window(m, problems, "i430LX 72h=00h, A0000h not RAM", 0xA0010, False)


# The disk of the south bridges' cases, in the machine's own folder.
IDE_DISK = {"hdd_controller": "ide", "hdc_cylinders": 100, "hdc_heads": 4, "hdc_sectors": 17, "hdc_fn": "disk.img"}


def make_disk(path):
    with open(path, "wb") as f:
        f.write(random.Random(55).getrandbits(100 * 4 * 17 * 512 * 8).to_bytes(100 * 4 * 17 * 512, "little"))


def ide_dma(m, base, lba, sectors, addr, to_ram):
    """A transfer of the first drive through the bus master at base, to or from
    two pieces of the RAM at addr, the first one 6 bytes short of a sector.
    Returns the bus master's and the drive's status (bits 7 and 0: busy, error)."""
    table, size = 0x200000, sectors * 512
    prd = b"".join(v.to_bytes(4, "little") for v in (addr, 506, addr + 506, (size - 506) | 0x80000000))
    m.c.tool("write_memory", address=table, bytes=list(prd))
    m.out(base, 0x00)
    m.out(base + 2, 0x06)
    for i in range(4):
        m.out(base + 4 + i, table >> i * 8 & 0xFF)
    for i, v in enumerate((sectors, lba & 0xFF, lba >> 8 & 0xFF, lba >> 16 & 0xFF, 0xE0, 0xC8 if to_ram else 0xCA)):
        m.out(0x1F2 + i, v)
    m.out(base, 0x09 if to_ram else 0x01)
    m.c.tool("run_for", ms=100)
    status = m.inp(base + 2), m.inp(0x1F7)
    m.out(base, 0x00)
    return status


def ide_dma_check(m, problems, label, dev, turn_on):
    """Sectors read and written through the bus master of function 1 of the
    device: its ports, the RAM, and what the disk has."""
    base = 0xF000
    if m.inp(base + 2) != 0xFF:
        problems.append(f"{label}: something at {base + 2:X}h before the bus master is there")
    for r, v in turn_on + [(0x20, base & 0xFF), (0x21, base >> 8), (0x04, 0x05)]:
        m.pci_write(0, dev, 1, r, v)
    for name, lba, sectors, addr, to_ram in [("read", 1234, 8, 0x210000, True), ("write", 2000, 4, 0x210000, False),
                                             ("read back", 2000, 4, 0x220000, True)]:
        bm, drive = ide_dma(m, base, lba, sectors, addr, to_ram)
        if bm & 0x07 != 0x04 or drive & 0x81:
            problems.append(f"{label}: IDE DMA {name}: bus master status {bm:02X}h, drive status {drive:02X}h")
    with open(m.disk, "rb") as f:
        f.seek(1234 * 512)
        want = f.read(4096)
    if m.read(0x210000, 4096) != want:
        problems.append(f"{label}: IDE DMA: sectors read into the RAM are not the disk's")
    if m.read(0x220000, 2048) != want[:2048]:
        problems.append(f"{label}: IDE DMA: sectors written and read back are not the RAM's")
    # command register bit 0 off: no bus master, no drive
    m.pci_write(0, dev, 1, 0x04, 0x00)
    if (m.inp(base + 2), m.inp(0x1F7)) != (0xFF, 0xFF):
        problems.append(f"{label}: 04h bit 0 clear leaves the bus master or the drive there")


def piix_check(name, pam):
    """pam: what the north bridge's 59h is after a reset of the PCI bus."""
    def check(m, problems):
        def reg(r, v, func=0):
            m.pci_write(0, 7, func, r, v)
        ide_dma_check(m, problems, name, 7, [(0x40, 0x00), (0x41, 0x80), (0x42, 0x00), (0x43, 0x80)])
        # the APM port: what is written, and with A2h bit 7 set, AAh bit 7 (the interrupt itself off, A0h bit 0)
        reg(0xA0, 0x08)
        reg(0xAA, 0x00)
        got = []
        for enable in (0x00, 0x80):
            reg(0xA2, enable)
            m.out(0xB2, 0x35)
            m.out(0xB3, 0xCA)
            got.append((m.inp(0xB2), m.inp(0xB3), m.pci_read(0, 7, 0, 0xAA)))
        reg(0xA2, 0x00)
        if got != [(0x35, 0xCA, 0x00), (0x35, 0xCA, 0x80)]:
            problems.append(f"{name}: the APM ports and AAh give {got}")
        if name == "PIIX4":
            # the power management ports: the timer, at 3.579545 MHz
            reg(0x41, 0x40, 3)
            reg(0x40, 0x00, 3)
            reg(0x04, 0x01, 3)
            before = m.inp(0x4008, 32)
            m.c.tool("run_for", ms=100)
            ticks = (m.inp(0x4008, 32) - before) & 0xFFFFFFFF
            if not 340000 < ticks < 376000:
                problems.append(f"PIIX4: the power management timer counts {ticks} in 100 ms, not 357954")
        # a hard reset through CF9h: the north bridge's too, the CPU at its start
        m.pci_write(0, 0, 0, 0x59, 0x30)
        m.out(0xCF9, 0x02)
        m.out(0xCF9, 0x06)
        if m.inp(0xCF9) != 0x02:
            problems.append(f"{name}: CF9h does not read back 02h")
        if m.pci_read(0, 0, 0, 0x59) != pam:
            problems.append(f"{name}: a hard reset through CF9h leaves the north bridge's 59h at "
                            f"{m.pci_read(0, 0, 0, 0x59):02X}h, not {pam:02X}h")
        regs = m.c.tool("read_registers").upper()
        if "F000" not in regs or "FFF0" not in regs:
            problems.append(f"{name}: after a hard reset through CF9h the CPU is not at F000:FFF0: {regs}")
    return check


def vt82c586b_check(m, problems):
    label = "VT82C586B"
    ide_dma_check(m, problems, label, 7, [(0x40, 0x0B)])
    # the power management ports at 4000h: the timer, at 3.579545 MHz
    m.pci_write(0, 7, 3, 0x49, 0x40)
    m.pci_write(0, 7, 3, 0x41, 0x88)
    before = m.inp(0x4008, 32)
    m.c.tool("run_for", ms=100)
    ticks = (m.inp(0x4008, 32) - before) & 0xFFFFFFFF
    if not 340000 < ticks < 376000:
        problems.append(f"{label}: the power management timer counts {ticks} in 100 ms, not 357954")
    # the command port, with its interrupt (2Ah bit 6) off
    m.out(0x402F, 0x5A)
    got = m.inp(0x402F), m.pci_read(0, 7, 3, 0x47), m.inp(0x4028)
    if got != (0x5A, 0x5A, 0x00):
        problems.append(f"{label}: the command port, 47h and the global status give {got}")
    m.pci_write(0, 7, 3, 0x41, 0x00)
    if m.inp(0x402F) != 0xFF:
        problems.append(f"{label}: 41h bit 7 clear leaves the power management ports there")
    # a CPU reset through 47h
    m.pci_write(0, 7, 0, 0x47, 0x81)
    regs = m.c.tool("read_registers").upper()
    if m.pci_read(0, 7, 0, 0x47) != 0x80 or "F000" not in regs or "FFF0" not in regs:
        problems.append(f"{label}: 47h=81h does not reset the CPU: {regs}")


def sio_check(m, problems):
    """The APM ports keep what is written; with A2h bit 7 set, a write to B2h sets
    AAh bit 7, which only a 0 clears. Last, as the CPU has an interrupt to take."""
    got = []
    for enable, val in ((0x00, 0x35), (0x80, 0x53)):
        m.pci2_write(2, 0, 0xA2, enable)
        m.out(0xB2, val)
        m.out(0xB3, val ^ 0xFF)
        got.append((m.inp(0xB2), m.inp(0xB3), m.pci2_read(2, 0, 0xAA)))
    for val in (0xFF, 0x7F):
        m.pci2_write(2, 0, 0xAA, val)
        got.append(m.pci2_read(2, 0, 0xAA))
    if got != [(0x35, 0xCA, 0x00), (0x53, 0xAC, 0x80), 0x80, 0x00]:
        problems.append(f"SIO: the APM ports and AAh give {got}")


def cmd640_check(m, problems):
    """04h bit 0 turns the IDE channels on: a sector of the disk is read through
    its ports; and off: nothing answers."""
    m.pci2_write(1, 0, 0x04, 0x01)
    for port, val in ((0x1F2, 1), (0x1F3, 1234 & 0xFF), (0x1F4, 1234 >> 8), (0x1F5, 0), (0x1F6, 0xE0), (0x1F7, 0x20)):
        m.out(port, val)
    m.c.tool("run_for", ms=50)
    status = m.inp(0x1F7)
    data = b"".join(m.inp(0x1F0, 16).to_bytes(2, "little") for _ in range(256))
    with open(m.disk, "rb") as f:
        f.seek(1234 * 512)
        if data != f.read(512):
            problems.append(f"CMD640: the sector read (drive status {status:02X}h) is not the disk's")
    m.pci2_write(1, 0, 0x04, 0x00)
    if m.inp(0x1F7) != 0xFF:
        problems.append("CMD640: 04h bit 0 clear leaves the drive there")


def apic_check(m, problems):
    # the version, the APIC on, and an interrupt for APIC ID 0 that waits
    def expect(what, got, want):
        if got != want:
            problems.append(f"local APIC: {what} is {got:08X}h, not {want:08X}h")
    expect("the version", m.apic_read(0x030), 0x00030011)
    m.write(0xFEE000F1, 0x01)
    expect("register F0h", m.apic_read(0x0F0), 0x0000010F)
    m.write(0xFEE00313, 0x00)
    m.write(0xFEE00300, 0x73)
    expect("vector 73h's bit in 230h", m.apic_read(0x230) & 0x00080000, 0x00080000)
    # its timer counts the bus clock, 37.5 MHz for MetaPC's Pentium 75, divided by two
    m.write(0xFEE00382, 0xFF)
    m.c.tool("run_for", ms=100)
    left = m.apic_read(0x390)
    ticks = 0x00FF0000 - left
    if not 1860000 < ticks < 1890000:
        problems.append(f"local APIC: the timer counts {ticks} in 100 ms, not 1875000")


def ioapic_check(m, problems):
    for reg, want in [(0x00, 0x02000000), (0x01, 0x00170011), (0x10, 0x00010000), (0x3F, 0x00000000), (0x40, 0xFFFFFFFF)]:
        got = m.ioapic_read(reg)
        if got != want:
            problems.append(f"I/O APIC: register {reg:02X}h is {got:08X}h, not {want:08X}h")


def um8669f_check(m, problems):
    """The Super I/O moves serial port 1 (logical device 1) to 2E8h as a BIOS's
    Plug and Play setup does: its scratch register (base + 7) answers there."""
    for p, v in [(0x108, 0xAA), (0x108, 0xC1), (0x109, 0x80)]:
        m.out(p, v)
    pnp = [(0x07, 0x01), (0x60, 0x02), (0x61, 0xE8), (0x70, 0x03), (0x30, 0x01)]
    for r, v in pnp:
        m.out(0x279, r)
        m.out(0xA79, v)
    m.out(0x2EF, 0x5A)
    if m.inp(0x2EF) != 0x5A:
        problems.append("UM8669F: serial port 1 moved to 2E8h, but its scratch register (2EFh) does not keep 5Ah")
    m.out(0x3FF, 0xA5)
    if m.inp(0x3FF) == 0xA5:
        problems.append("UM8669F: serial port 1 moved to 2E8h, but 3FFh still keeps what is written")
    for r, v in [(0x07, 0x01), (0x60, 0x03), (0x61, 0xF8), (0x70, 0x04), (0x30, 0x01)]:
        m.out(0x279, r)
        m.out(0xA79, v)
    m.out(0x3FF, 0x3C)
    if m.inp(0x3FF) != 0x3C:
        problems.append("UM8669F: serial port 1 back at 3F8h, but its scratch register (3FFh) does not keep 3Ch")
    m.out(0x108, 0x55)


def fdc37c669_check(port):
    """The Super I/O configured at port moves serial port 1 to 2E8h and back,
    turns the floppy controller on, and takes nothing once AAh is written."""
    def check(m, problems):
        def reg(r, v):
            m.idx_write(port, port + 1, r, v)

        def scratch(p, v, there, what):
            m.out(p, v)
            if (m.inp(p) == v) != there:
                problems.append(f"FDC37C669: {what}, but {p:X}h {'does not keep' if there else 'keeps'} {v:02X}h")
        m.out(port, 0xAA)
        m.out(port, 0x55)
        m.out(port, 0x55)
        reg(0x25, 0x00)
        reg(0x28, 0x33)
        reg(0x24, 0xBA)
        scratch(0x2EF, 0x5A, True, "serial port 1 moved to 2E8h")
        scratch(0x3FF, 0xA5, False, "serial port 1 moved to 2E8h")
        reg(0x28, 0x43)
        reg(0x24, 0xFE)
        scratch(0x3FF, 0x3C, True, "serial port 1 back at 3F8h")
        reg(0x20, 0x00)
        off = m.inp(0x3F4)
        reg(0x20, 0xFC)
        on = m.inp(0x3F4)
        if off != 0xFF or on == 0xFF:
            problems.append(f"FDC37C669: the floppy controller's status is {off:02X}h off and {on:02X}h on")
        m.out(port, 0xAA)
        reg(0x24, 0x00)
        scratch(0x3FF, 0xC3, True, "out of configuration mode, serial port 1 turned off")
    return check


def fdc37c665_check(m, problems):
    """The Super I/O moves serial port 1 to 2E8h and back and the parallel port
    to 278h and back, and takes nothing once AAh is written."""
    def reg(r, v):
        m.idx_write(0x3F0, 0x3F1, r, v)

    def scratch(p, v, there, what):
        m.out(p, v)
        if (m.inp(p) == v) != there:
            problems.append(f"FDC37C665: {what}, but {p:X}h {'does not keep' if there else 'keeps'} {v:02X}h")
    for v in (0xAA, 0x55, 0x55):
        m.out(0x3F0, v)
    if m.idx_read(0x3F0, 0x3F1, 0x0D) != 0x65:
        problems.append(f"FDC37C665: its ID is {m.idx_read(0x3F0, 0x3F1, 0x0D):02X}h, not 65h")
    reg(0x01, 0xBF)
    reg(0x02, 0x9F)
    scratch(0x2EF, 0x5A, True, "serial port 1 moved to 2E8h")
    scratch(0x3FF, 0xA5, False, "serial port 1 moved to 2E8h")
    scratch(0x278, 0x69, True, "the parallel port moved to 278h")
    scratch(0x378, 0x96, False, "the parallel port moved to 278h")
    reg(0x01, 0x9E)
    reg(0x02, 0xDC)
    scratch(0x3FF, 0x3C, True, "serial port 1 back at 3F8h")
    scratch(0x378, 0x5A, True, "the parallel port back at 378h")
    m.out(0x3F0, 0xAA)
    reg(0x02, 0x00)
    scratch(0x3FF, 0xC3, True, "its registers closed, serial port 1 turned off")


def pc87306_check(m, problems):
    """The Super I/O moves serial port 1 to 2E8h and back, the parallel port to
    278h and back and general purpose port 1 to 74h and back, and turns the
    floppy controller off and on."""
    def reg(r, v):
        m.idx_write(0x2E, 0x2F, r, v)

    def scratch(p, v, there, what):
        m.out(p, v)
        if (m.inp(p) == v) != there:
            problems.append(f"PC87306: {what}, but {p:X}h {'does not keep' if there else 'keeps'} {v:02X}h")
    reg(0x1B, 0x00)
    reg(0x00, 0x0F)
    reg(0x01, 0x9A)
    scratch(0x2EF, 0x5A, True, "serial port 1 moved to 2E8h")
    scratch(0x3FF, 0xA5, False, "serial port 1 moved to 2E8h")
    scratch(0x278, 0x69, True, "the parallel port moved to 278h")
    scratch(0x378, 0x96, False, "the parallel port moved to 278h")
    reg(0x01, 0x10)
    scratch(0x3FF, 0x3C, True, "serial port 1 back at 3F8h")
    scratch(0x378, 0x5A, True, "the parallel port back at 378h")
    reg(0x0F, 0x74 >> 2)
    scratch(0x74, 0xA6, True, "general purpose port 1 moved to 74h")
    scratch(0x78, 0x59, False, "general purpose port 1 moved to 74h")
    reg(0x0F, 0x78 >> 2)
    scratch(0x78, 0x35, True, "general purpose port 1 back at 78h")
    reg(0x00, 0x07)
    off = m.inp(0x3F4)
    reg(0x00, 0x0F)
    on = m.inp(0x3F4)
    if off != 0xFF or on == 0xFF:
        problems.append(f"PC87306: the floppy controller's status is {off:02X}h off and {on:02X}h on")


def logical_devices_check(name, index, unlock, fdc, lpt, com1, com2, absent):
    """A Super I/O with logical devices moves serial port 1 to 2E8h and back and
    the parallel port to 278h and back, turns the floppy controller off and on,
    and has no logical device absent. unlock: the port writes that open its
    registers; fdc, lpt, com1, com2: the numbers of its devices."""
    data = index + 1

    def check(m, problems):
        def move(dev, addr, irq):
            for r, v in [(0x30, 0), (0x60, addr >> 8), (0x61, addr & 0xFF), (0x70, irq), (0x30, 1)]:
                m.ldn_write(index, data, dev, r, v)

        def scratch(p, v, there, what):
            m.out(p, v)
            if (m.inp(p) == v) != there:
                problems.append(f"{name}: {what}, but {p:X}h {'does not keep' if there else 'keeps'} {v:02X}h")
        for p, v in unlock:
            m.out(p, v)
        m.ldn_write(index, data, com2, 0x30, 0)
        move(com1, 0x2E8, 3)
        scratch(0x2EF, 0x5A, True, "serial port 1 moved to 2E8h")
        scratch(0x3FF, 0xA5, False, "serial port 1 moved to 2E8h")
        move(com1, 0x3F8, 4)
        scratch(0x3FF, 0x3C, True, "serial port 1 back at 3F8h")
        move(lpt, 0x278, 5)
        scratch(0x278, 0x69, True, "the parallel port moved to 278h")
        scratch(0x378, 0x96, False, "the parallel port moved to 278h")
        move(lpt, 0x378, 7)
        scratch(0x378, 0x5A, True, "the parallel port back at 378h")
        m.ldn_write(index, data, fdc, 0x30, 0)
        off = m.inp(0x3F4)
        m.ldn_write(index, data, fdc, 0x30, 1)
        on = m.inp(0x3F4)
        if off != 0xFF or on == 0xFF:
            problems.append(f"{name}: the floppy controller's status is {off:02X}h off and {on:02X}h on")
        m.ldn_write(index, data, absent, 0x30, 1)
        if m.ldn_read(index, data, absent, 0x30) != 0xFF:
            problems.append(f"{name}: logical device {absent} has a register 30h")
    return check


def w83877_check(chip_id, unlock, index, data, elsewhere):
    """The Super I/O moves serial port 1 to 2E8h and back and the parallel port
    to 278h and back, turns the floppy controller off and on, and moves its
    configuration ports to their other place and back (register 16h).
    unlock: the port writes that open its registers; elsewhere: the index and
    data ports of the other place, and register 16h there and here."""
    def check(m, problems):
        def reg(r, v):
            m.idx_write(index, data, r, v)

        def scratch(p, v, there, what):
            m.out(p, v)
            if (m.inp(p) == v) != there:
                problems.append(f"W83877: {what}, but {p:X}h {'does not keep' if there else 'keeps'} {v:02X}h")

        def ident(ip, dp, what):
            got = m.idx_read(ip, dp, 0x09)
            if got != chip_id:
                problems.append(f"W83877: {what}, but the ID at {ip:X}h/{dp:X}h reads {got:02X}h, not {chip_id:02X}h")
        for p, v in unlock:
            m.out(p, v)
        ident(index, data, "registers open")
        reg(0x25, 0x00)
        reg(0x28, 0x33)
        reg(0x24, 0xBA)
        scratch(0x2EF, 0x5A, True, "serial port 1 moved to 2E8h")
        scratch(0x3FF, 0xA5, False, "serial port 1 moved to 2E8h")
        reg(0x28, 0x43)
        reg(0x24, 0xFE)
        scratch(0x3FF, 0x3C, True, "serial port 1 back at 3F8h")
        reg(0x23, 0x278 >> 2)
        scratch(0x278, 0x69, True, "the parallel port moved to 278h")
        scratch(0x378, 0x96, False, "the parallel port moved to 278h")
        reg(0x23, 0x378 >> 2)
        scratch(0x378, 0x5A, True, "the parallel port back at 378h")
        reg(0x20, 0xFC)
        on = m.inp(0x3F4)
        reg(0x20, 0x00)
        off = m.inp(0x3F4)
        if off != 0xFF or on == 0xFF:
            problems.append(f"W83877: the floppy controller's status is {off:02X}h off and {on:02X}h on")
        ip, dp, there, here = elsewhere
        reg(0x16, there)
        ident(ip, dp, "configuration ports moved")
        if m.inp(data) != 0xFF:
            problems.append(f"W83877: configuration ports moved, but {data:X}h still answers")
        m.idx_write(ip, dp, 0x16, here)
        ident(index, data, "configuration ports back")
        reg(0x20, 0xFC)
    return check


def i82091aa_check(m, problems):
    """The Super I/O moves serial port 1 to 2E8h and back and the parallel port
    to 278h and back, turns the floppy controller off and on, and keeps the
    second register of each serial port apart."""
    def reg(r, v):
        m.idx_write(0x22, 0x23, r, v)

    def scratch(p, v, there, what):
        m.out(p, v)
        if (m.inp(p) == v) != there:
            problems.append(f"82091AA: {what}, but {p:X}h {'does not keep' if there else 'keeps'} {v:02X}h")
    reg(0x40, 0x00)
    reg(0x30, 0x0B)
    scratch(0x2EF, 0x5A, True, "serial port 1 moved to 2E8h")
    scratch(0x3FF, 0xA5, False, "serial port 1 moved to 2E8h")
    reg(0x30, 0x11)
    scratch(0x3FF, 0x3C, True, "serial port 1 back at 3F8h")
    reg(0x20, 0x03)
    scratch(0x278, 0x69, True, "the parallel port moved to 278h")
    scratch(0x378, 0x96, False, "the parallel port moved to 278h")
    reg(0x20, 0x01)
    scratch(0x378, 0x5A, True, "the parallel port back at 378h")
    scratch(0x278, 0x96, False, "the only parallel port back at 378h")
    reg(0x10, 0x00)
    off = m.inp(0x3F4)
    reg(0x10, 0x01)
    on = m.inp(0x3F4)
    if off != 0xFF or on == 0xFF:
        problems.append(f"82091AA: the floppy controller's status is {off:02X}h off and {on:02X}h on")
    reg(0x31, 0x04)
    reg(0x41, 0x11)
    got = m.idx_read(0x22, 0x23, 0x31), m.idx_read(0x22, 0x23, 0x41)
    if got != (0x06, 0x13):
        problems.append(f"82091AA: registers 31h and 41h read {got[0]:02X}h and {got[1]:02X}h, not 06h and 13h")


F82C710_OPEN = [(0x2FA, 0x55), (0x3FA, 0xAA), (0x3FA, 0x36), (0x3FA, 0xE4), (0x2FA, 0x1B)]


def f82c710_check(mouse):
    """The Super I/O, its registers open at 390h, moves serial port 1 to 2E8h and
    back and the parallel port to 378h and 278h, turns the floppy controller
    off and on, and takes nothing once closed. mouse: the board's PS/2 mouse
    is on it, and answers a command."""
    def check(m, problems):
        def reg(r, v):
            m.idx_write(0x390, 0x391, r, v)

        def scratch(p, v, there, what):
            m.out(p, v)
            if (m.inp(p) == v) != there:
                problems.append(f"F82C710: {what}, but {p:X}h {'does not keep' if there else 'keeps'} {v:02X}h")
        reg(0x0F, 0x00)
        for p, v in F82C710_OPEN:
            m.out(p, v)
        reg(0x04, 0x2E8 >> 2)
        reg(0x06, 0x378 >> 2)
        reg(0x00, 0x0C)
        scratch(0x2EF, 0x5A, True, "serial port 1 moved to 2E8h")
        scratch(0x3FF, 0xA5, False, "serial port 1 moved to 2E8h")
        scratch(0x378, 0x69, True, "the parallel port moved to 378h")
        reg(0x04, 0x3F8 >> 2)
        reg(0x06, 0x278 >> 2)
        reg(0x00, 0x0C)
        scratch(0x3FF, 0x3C, True, "serial port 1 back at 3F8h")
        scratch(0x278, 0x96, True, "the parallel port moved to 278h")
        scratch(0x378, 0x5A, False, "the parallel port moved to 278h")
        reg(0x0C, 0x00)
        off = m.inp(0x3F4)
        reg(0x0C, 0xA0)
        on = m.inp(0x3F4)
        if off != 0xFF or on == 0xFF:
            problems.append(f"F82C710: the floppy controller's status is {off:02X}h off and {on:02X}h on")
        reg(0x0D, 0x240 >> 2)
        m.out(0x241, 0x80)
        if m.inp(0x241) != 0x85:
            problems.append(f"F82C710: the mouse port's status is {m.inp(0x241):02X}h, not 85h")
        if mouse:
            m.out(0x240, 0xE6) # scaling 1:1, which the mouse acknowledges
            m.c.tool("run_for", ms=20)
            status, data = m.inp(0x241), m.inp(0x240)
            if not status & 0x02 or data != 0xFA:
                problems.append(f"F82C710: the mouse answers {data:02X}h with status {status:02X}h, not FAh")
        reg(0x0D, 0x00)
        reg(0x0F, 0x00)
        if m.idx_read(0x390, 0x391, 0x04) != 0xFF:
            problems.append("F82C710: its registers closed, but register 04h still reads")
    return check


# ---- The boards ----
# CPU: (table, index) in the board's CPU tables; the first model of each kind

case("neat", "ami286", (0, 0), 4096, ["neat"], "neat", idx(0x22, 0x23, [0x60, 0x61, 0x62, 0x63, 0x64, 0x65, 0x66,
                                                                          0x67, 0x68, 0x69, 0x6a, 0x6b, 0x6c, 0x6d,
                                                                          0x6e, 0x6f]), bus24=True)
# The SCAT after a reset has less than 1 MB of RAM set up, so no shadow RAM:
# as a BIOS does first, the DRAM configuration (4Dh) is set for the 4 MB, 07h.
case("scat", "award286", (0, 0), 4096, ["scat"], "scat",
     idx(0x22, 0x23, [0x01, 0x40, 0x41, 0x44, 0x45, 0x46, 0x48, 0x49, 0x4a, 0x4b, 0x4c, 0x4d, 0x4e, 0x4f])
     + ports(0x92), bus24=True, preboot=[(0x22, 0x4d), (0x23, 0x07)])
# The SCATsx after a reset maps too little RAM for the test BIOS: as a BIOS
# does first, the DRAM configuration (4Dh) is set for the 4 MB, 0Ch.
case("scatsx", "kmxc02", (0, 0), 4096, ["scatsx"], "scat",
     idx(0x22, 0x23, [0x01, 0x40, 0x41, 0x44, 0x45, 0x46, 0x48, 0x49, 0x4a, 0x4b, 0x4c, 0x4d, 0x4e, 0x4f, 0x60,
                      0x61, 0x62, 0x63, 0x64]) + ports(0x92), bus24=True, preboot=[(0x22, 0x4d), (0x23, 0x0c)])
# The SCAMP after a reset has the DRAMs set for 512 KB: as a BIOS does first,
# RAMMAP (03h) is set for the 4 MB, 5, and the slots (SLTPTR, 02h) start at
# FE0000h (the walk puts back what it read, and 00h leaves no RAM). EMS: a page's address (EAh, EBh), and
# steps with it on, RAM and remapped RAM (the 384 KB above the 4 MB).
SCAMP = lambda i: idx(0xec, 0xed, [i])[0]
SCAMP_EMS = lambda page, addr: [(idx(0xe8, 0xea, [page])[0], addr & 0xff), (idx(0xe8, 0xeb, [page])[0], addr >> 8)]
SCAMP_CASE = dict(chipsets=["scamp"], plugin="scamp",
                  walk=idx(0xec, 0xed, list(range(0x00, 0x18))) + idx(0xe8, 0xea, [0x00, 0x05, 0x0b])
                  + idx(0xe8, 0xeb, [0x00, 0x05, 0x0b]) + ports(0x92),
                  bus24=True, preboot=[(0xec, 0x03), (0xed, 0x05), (0xec, 0x02), (0xed, 0xfe)], check=scamp_check,
                  steps=[SCAMP_EMS(page, addr) + [(SCAMP(0x03), rammap), (SCAMP(0x0c), 1 << page & 0xff),
                                                  (SCAMP(0x0b), 0x80 | 1 << page >> 8)]
                         for page in (0, 2, 5, 8) for addr in (0x80, 0x100, 0x117) for rammap in (0x05, 0x15)])
case("scamp", "spc6033p", (0, 0), 4096, **SCAMP_CASE)
case("scamp-sl386sx25", "cbm_sl386sx25", (0, 0), 4096, **SCAMP_CASE)
# The Acer 386SX: the shadow RAM, and the board's ports for its serial,
# parallel and video parts.
case("acer386sx", "acer386", (0, 0), 4096, ["acer386sx"], "acer386sx",
     idx(0x22, 0x23, [0x00, 0x0a, 0x0b, 0x20, 0xc0]) + ports(0x3f3, 0x37f), bus24=True, sense=UART_FDC + [0x3bf, 0x3be, 0x3cc],
     check=acer386sx_check)
# The SiS 496/497, PCI device 5: the shadow RAM and the PCI interrupts; the
# steps, each way of reading and writing the areas of the BIOS and others.
SIS496 = lambda r: pci(5, [r])[0]
case("sis496", "sis496", (0, 0), 8192, ["sis496"], "sis496",
     pci(5, [0x00, 0x04, 0x07, 0x40, 0x44, 0x45, 0xc0, 0xc1, 0xc2, 0xc3]) + ports(0x4d0, 0x4d1), check=sis496_check,
     steps=[[(SIS496(0x45), how), (SIS496(0x44), areas)] for how in range(4) for areas in (0x01, 0x0f, 0xf0, 0xf5, 0xff)])
case("dells200", "dells200", (0, 0), 4096, ["dells200"], "dells200", ports(0xa4, 0xa5, 0xab), bus24=True,
     extra_probes=[0x3f010, 0x40010], check=dells200_check)
# Headland: its control registers (1EDh/1EFh), and on the AMI 386SX the
# registers at 22h/23h (82h: the BIOS's shadow RAM; 87h bit 0 resets the CPU, left out)
case("headland", "ami386", (0, 0), 4096, ["headland"], "headland",
     idx(0x1ed, 0x1ef, [0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07]) + idx(0x22, 0x23, [0x82, 0xc1])
     + ports(0x92), bus24=True)
case("wd76c10", "megapc", (0, 0), 4096, ["wd76c10"], "wd76c10",
     ports(0x2072, 0x2872, 0x5872, 0x6072, width=16) + ports(0x92), bus24=True, sense=UART_FDC)
# ACC 2036: shadow RAM at E0000h/F0000h on (2Ch bits 2, 3), then how it is read
# and written (22h bits 1-0)
ACC2036 = lambda i: idx(0xf2, 0xf3, [i])[0]
case("acc2036", "pb_l300sx", (0, 0), 4096, ["acc2036"], "acc",
     idx(0xf2, 0xf3, [0x20, 0x21, 0x22, 0x23, 0x2b, 0x2c, 0x2d, 0xbb, 0xbc]), bus24=True,
     steps=[[(ACC2036(0x2c), on), (ACC2036(0x22), v)] for on in (0x04, 0x08, 0x0c) for v in range(4)])
case("compaq", "deskpro386", (0, 0), 4096, ["compaq"], "compaq", [],
     extra_probes=[0xFA0000, 0xFA8010, 0xFB0000, 0xFC0000, 0xFE0000, 0xFF8000])
case("opti495", "ami386dx", (0, 3), 4096, ["opti495"], "opti495",
     idx(0x22, 0x24, list(range(0x1e, 0x2f))), check=opti495_check)
case("cs8230", "ecs_386_32", (0, 0), 4096, ["cs8230"], "cs8230",
     idx(0x22, 0x23, [0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x0a, 0x0b, 0x0c, 0x0d, 0x0e, 0x0f, 0x10, 0x13,
                      0x14, 0x28, 0x2a, 0x2b]))
case("ali1429", "ami486", (0, 0), 8192, ["ali1429"], "ali1429",
     idx(0x22, 0x23, [0x03, 0x10, 0x11, 0x12, 0x13, 0x14, 0x15, 0x16, 0x17, 0x18, 0x19, 0x1a, 0x1b, 0x1c, 0x1d,
                      0x1e, 0x1f, 0x20, 0x21]),
     prologue=[(0x22, 0x03), (0x23, 0xc5)])
case("sl82c460", "elx_pc425x", (0, 0), 8192, ["sl82c460"], "sl82c460",
     idx(0xa8, 0xa9, [0x00, 0x17, 0x18, 0x19, 0x1a, 0x1b, 0x1c]))
case("vl82c480", "ibmps1_2133", (0, 0), 8192, ["vl82c480"], "vl82c480",
     idx(0xec, 0xed, [0x00, 0x01, 0x0c, 0x0d, 0x0e, 0x0f, 0x10, 0x11, 0x12, 0x13, 0x19, 0x24, 0x25]) + ports(0x92))
case("pb410a", "pb410a", (0, 0), 8192, ["acc2168", "acc3221"], "acc",
     idx(0xf2, 0xf3, [0x00, 0x01, 0x02, 0x03, 0x04, 0xbb, 0xbc, 0xbe, 0xbf, 0xdb, 0xdc, 0xdd, 0xde, 0xfb, 0xfe, 0xff])
     + ports(0x92, 0x78),
     # ACC 2168 register 02h: shadow RAM at E0000h/F0000h (bits 2, 3), how it is read and written (bits 5-4)
     steps=[[(idx(0xf2, 0xf3, [0x02])[0], v)] for v in range(0, 0x40, 4)])
case("opti802g", "opti802g", (0, 0), 8192, ["opti802g"], "opti802g",
     idx(0x22, 0x24, list(range(0x20, 0x30)) + [0xe0, 0xe2, 0xe3, 0xe8, 0xeb, 0xef]) + ports(0xe1, 0xe2, 0x92),
     builtin=False, check=opti802g_check)
# The Suntac's registers can only be written, and move with R0: nothing to walk
for ems in (0, 1):
    case("suntac286" + ("-ems" if ems else ""), "suntac286", (0, 0), 2048, ["suntac286"], "suntac286", [], builtin=False,
         bus24=True, check=suntac286_check(ems), sections={"Suntac ST62C00x": {"ems": ems}})
case("i430fx", "zappa", (0, 0), 16384, ["i430fx"], "i430fx",
     pci(0, [0x04, 0x0d, 0x4f, 0x50, 0x52, 0x57, 0x59, 0x5a, 0x5b, 0x5c, 0x5d, 0x5e, 0x5f, 0x60, 0x61, 0x62, 0x63,
             0x64, 0x65, 0x72]), check=triton_check("i430FX"), others={"pc87306": "pc87306"})
I430HX_REGS = [0x04, 0x07, 0x0d, 0x4f, 0x50, 0x51, 0x52, 0x56, 0x59, 0x5a, 0x5b, 0x5c, 0x5d, 0x5e, 0x5f, 0x60, 0x63, 0x64,
               0x67, 0x68, 0x72]
for name, board, superio in [("i430hx", "p55t2p4", {"w83877f": "w83877"}),
                             ("i430hx-s1564d", "s1564d", {"fdc37c669_370": "fdc37c669"})]:
    case(name, board, (0, 0), 16384, ["i430hx"], "i430hx", pci(0, I430HX_REGS), check=triton_check("i430HX"),
         extra_probes=[0xA0010, 0xA8010], others=superio)
I430VX_REGS = [0x04, 0x07, 0x0d, 0x4f, 0x50, 0x52, 0x53, 0x56, 0x57, 0x59, 0x5a, 0x5b, 0x5c, 0x5d, 0x5e, 0x5f, 0x60, 0x64,
               0x67, 0x74, 0x78, 0x72]
for name, board, superio in [("i430vx", "430vx", {"um8669f": "um866x"}), ("i430vx-p55va", "p55va", {"fdc37c932fr": "fdc37c932fr"}),
                             ("i430vx-p55tvp4", "p55tvp4", {"w83877f": "w83877"})]:
    case(name, board, (0, 0), 16384, ["i430vx"], "i430vx", pci(0, I430VX_REGS), check=triton_check("i430VX"),
         extra_probes=[0xA0010, 0xA8010], others=superio)
I440FX_REGS = [0x04, 0x07, 0x0d, 0x4f, 0x50, 0x51, 0x53, 0x57, 0x58, 0x59, 0x5a, 0x5b, 0x5c, 0x5d, 0x5e, 0x5f, 0x60, 0x64,
               0x67, 0x71, 0x93, 0x72]
case("i440fx", "vs440fx", (0, 0), 16384, ["i440fx"], "i440fx", pci(0, I440FX_REGS), check=triton_check("i440FX"),
     extra_probes=[0xA0010, 0xA8010], others={"pc87307": "pc87307"})


def peak6020_check(m, problems):
    """The 440FX's checks, and the PIIX3's 128 bytes of CMOS, which the board's BIOS uses."""
    triton_check("i440FX")(m, problems)
    m.idx_write(0x70, 0x71, 0x10, 0x00)
    m.idx_write(0x70, 0x71, 0x50, 0xA5)
    if (m.idx_read(0x70, 0x71, 0x10), m.idx_read(0x70, 0x71, 0x50)) != (0x00, 0xA5):
        problems.append("CMOS: 50h is not a byte of its own")


case("i440fx-peak6020", "peak6020", (0, 0), 16384, ["i440fx"], "i440fx", pci(0, I440FX_REGS), check=peak6020_check,
     extra_probes=[0xA0010, 0xA8010], others={"fdc37c665": "fdc37c665"})
# i440BX: the host bridge with its AGP registers, then the PCI-to-AGP bridge
# (device 1). 7Ah, which turns the AGP side off, is left to i440bx_check.
I440BX_REGS = [0x04, 0x07, 0x0d, 0x12, 0x13, 0x4f, 0x50, 0x51, 0x53, 0x57, 0x58, 0x59, 0x5a, 0x5b, 0x5c, 0x5d, 0x5e, 0x5f, 0x60,
               0x67, 0x73, 0xa4, 0xa8, 0xa9, 0xb0, 0xb4, 0xb8, 0xb9, 0xba, 0xbb, 0x72]
I440BX_BRIDGE_REGS = [0x00, 0x02, 0x04, 0x0e, 0x18, 0x19, 0x1a, 0x1b, 0x1c, 0x1d, 0x20, 0x21, 0x22, 0x23, 0x24, 0x25, 0x26,
                      0x27, 0x3e]
case("i440bx", "ga686bx", (0, 0), 16384, ["i440bx"], "i440bx", pci(0, I440BX_REGS) + pci(1, I440BX_BRIDGE_REGS),
     check=i440bx_check, extra_probes=[0xA0010, 0xA8010], others={"w83977tf": "w83977tf"})
# MVP3: the host bridge with its AGP registers, then the PCI-to-AGP bridge.
MVP3_REGS = [0x04, 0x07, 0x0d, 0x12, 0x13, 0x50, 0x58, 0x5a, 0x5f, 0x60, 0x61, 0x62, 0x64, 0x68, 0x6b, 0x70, 0x78, 0x7e, 0x84,
             0x88, 0x89, 0x8a, 0x8b, 0xa4, 0xa8, 0xac, 0xfd, 0x63]
MVP3_BRIDGE_REGS = [0x00, 0x02, 0x04, 0x07, 0x0e, 0x18, 0x19, 0x1a, 0x1b, 0x1c, 0x1d, 0x20, 0x21, 0x22, 0x23, 0x24, 0x25, 0x26,
                    0x27, 0x3e, 0x40, 0x42]
case("mvp3", "fic_va503p", (0, 0), 16384, ["mvp3"], "mvp3", pci(0, MVP3_REGS) + pci(1, MVP3_BRIDGE_REGS),
     check=mvp3_check, extra_probes=[0xA0010, 0xA8010], others={"w83877tf": "w83877"})
# South bridges, with an IDE disk: the PCI-to-ISA bridge, the IDE controller
# (the ports of both channels in sense, and the bus master's), and the PIIX4's
# power management. The steps turn the IDE channels on, one and both, and the
# PIIX4's ports, and give its trapped ports an address.
PIIX_REGS = (pci(7, [0x04, 0x07, 0x0e, 0x4b, 0x4c, 0x4e, 0x60, 0x61, 0x62, 0x63, 0x69, 0x70, 0x76, 0x78, 0xa0, 0xa2, 0xa3, 0xa8,
                     0xaa, 0xab])
             + pci(7, [0x02, 0x04, 0x07, 0x0d, 0x20, 0x21, 0x22, 0x40, 0x41, 0x42, 0x43], func=1))
PIIX4_PM_REGS = pci(7, [0x02, 0x04, 0x40, 0x41, 0x58, 0x5b, 0x5c, 0x70, 0x71, 0x72, 0x90, 0x91], func=3)
PIIX_IDE = {r: ("pci", 0, 7, 1, r) for r in (0x04, 0x20, 0x21, 0x41, 0x43)}
PIIX_STEPS = [[(PIIX_IDE[0x41], pri), (PIIX_IDE[0x43], sec), (PIIX_IDE[0x21], 0xF0), (PIIX_IDE[0x04], cmd)]
              for pri in (0x00, 0x80) for sec in (0x00, 0x80) for cmd in (0x00, 0x05)]
PIIX4_PM = {r: ("pci", 0, 7, 3, r) for r in (0x04, 0x40, 0x41, 0x70, 0x71, 0x72, 0x90, 0x91)}
PIIX4_STEPS = [[(PIIX4_PM[0x41], 0x40), (PIIX4_PM[0x40], pm), (PIIX4_PM[0x91], 0x42), (PIIX4_PM[0x90], smb),
                (PIIX4_PM[0x71], 0x44), (PIIX4_PM[0x72], dev13), (PIIX4_PM[0x04], 1)]
               for pm, smb, dev13 in [(0x00, 0x00, 0x00), (0x40, 0x10, 0x10), (0x00, 0x10, 0x13)]]
PIIX_SENSE = [0x1F7, 0x177, 0x3F6, 0xF002, 0xF00A, 0xB2, 0xB3, 0xCF9]
for name, board, others in [("piix", "zappa", {"i430fx": "i430fx", "pc87306": "pc87306"}),
                            ("piix-p55t2p4", "p55t2p4", {"i430hx": "i430hx", "w83877f": "w83877"}),
                            ("piix-s1564d", "s1564d", {"i430hx": "i430hx", "fdc37c669_370": "fdc37c669"})]:
    case(name, board, (0, 0), 16384, ["piix"], "piix", PIIX_REGS, check=piix_check("PIIX", 0x0F), sense=PIIX_SENSE,
         steps=PIIX_STEPS, others=others, config=IDE_DISK)
case("piix4", "ga686bx", (0, 0), 16384, ["piix4"], "piix", PIIX_REGS + PIIX4_PM_REGS, check=piix_check("PIIX4", 0x0F),
     sense=PIIX_SENSE + [0x4000, 0x4006, 0x4034, 0x4035, 0x4074, 0x4200, 0x4202, 0x4212, 0x4400, 0x4403, 0x92],
     steps=PIIX_STEPS + PIIX4_STEPS, others={"i440bx": "i440bx", "w83977tf": "w83977tf"}, config=IDE_DISK)
# VT82C586B: its four functions; 47h of the first, which resets the CPU, is
# left to the check.
VIA_STEPS = [[(("pci", 0, 7, 1, 0x40), 0x08 | on), (("pci", 0, 7, 1, 0x21), 0xF0), (("pci", 0, 7, 1, 0x04), cmd)]
             for on in range(4) for cmd in (0x00, 0x05)]
VIA_STEPS += [[(("pci", 0, 7, 3, 0x49), 0x40), (("pci", 0, 7, 3, 0x41), on), (("pci", 0, 7, 2, 0x21), 0x43),
               (("pci", 0, 7, 2, 0x20), 0x20), (("pci", 0, 7, 2, 0x04), cmd)] for on in (0x00, 0x80, 0x88) for cmd in (0, 1)]
case("vt82c586b", "fic_va503p", (0, 0), 16384, ["vt82c586b"], "vt82c586b",
     pci(7, [0x02, 0x04, 0x07, 0x40, 0x48, 0x49, 0x4a, 0x4f, 0x50, 0x54, 0x55, 0x56, 0x57, 0x59, 0x5c, 0x60, 0x6a, 0x70, 0x71])
     + pci(7, [0x02, 0x04, 0x07, 0x09, 0x0d, 0x20, 0x21, 0x3c, 0x40, 0x41, 0x43, 0x4b, 0x50, 0x52, 0x60, 0x61], func=1)
     + pci(7, [0x02, 0x04, 0x07, 0x0d, 0x20, 0x21, 0x3c, 0x41, 0x44, 0xc0, 0xc1], func=2)
     + pci(7, [0x02, 0x04, 0x0d, 0x40, 0x41, 0x42, 0x47, 0x49, 0x50, 0x53], func=3),
     check=vt82c586b_check, sense=[0x1F7, 0x177, 0x3F6, 0xF002, 0xF00A, 0x92, 0x4000, 0x4004, 0x402F, 0x4310, 0x4330, 0x4334],
     steps=VIA_STEPS, others={"mvp3": "mvp3", "w83877tf": "w83877"}, config=IDE_DISK)
for name, board, superio in [("sio", "revenge", "fdc37c665"), ("sio-pb520r", "pb520r", "i82091aa")]:
    case(name, board, (0, 0), 16384, ["sio"], "sio",
         pci2(2, [0x02, 0x04, 0x05, 0x06, 0x07, 0x08, 0x0d, 0x0e, 0x40, 0x4b, 0x4c, 0x4d, 0x4e, 0x54, 0x60, 0x61, 0x62, 0x63,
                  0x80, 0xa0, 0xa2, 0xa8, 0xaa, 0xab]),
         check=sio_check, sense=[0xB2, 0xB3], others={"i430lx": "i430lx", superio: superio})
case("cmd640", "pb520r", (0, 0), 16384, ["cmd640"], "cmd640",
     pci2(1, [0x02, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x3c, 0x3d, 0x50, 0x51, 0x57, 0x59]), check=cmd640_check,
     sense=[0x1F7, 0x177, 0x3F6], others={"i430lx": "i430lx", "i82091aa": "i82091aa"}, config=IDE_DISK)
# The APICs of the S1564D, one on its built-in code at a time. The walk writes a
# byte of a register of the local APIC (the MCP server writes bytes), and probes
# the interrupts that wait (200h-230h) and the priority (0A0h). An interrupt
# is sent with the APIC on (steps). The I/O APIC's registers take 32 bits
# at once, so they are only read (smp_machines.py has a CPU write them).
APIC_WALK = [("apic", r, b) for r, b in [(0x030, 0), (0x080, 0), (0x0B0, 0), (0x0D0, 3), (0x0E0, 3), (0x0F0, 0), (0x0F0, 1), (0x280, 0),
                                         (0x300, 0), (0x310, 3), (0x320, 0), (0x320, 2), (0x350, 0), (0x350, 1), (0x360, 1),
                                         (0x360, 2), (0x370, 2), (0x380, 1), (0x390, 0), (0x3E0, 0)]]
case("apic", "s1564d", (0, 0), 16384, ["apic"], "apic", APIC_WALK, check=apic_check,
     extra_probes=[0xFEE000A0, 0xFEE00204, 0xFEE00220, 0xFEE00230],
     steps=[[(("apic", 0x0F0, 1), 0x01), (("apic", 0x080, 0), tpr), (("apic", 0x310, 3), dest), (("apic", 0x300, 0), vector)]
            for tpr in (0x00, 0x50) for dest in (0x00, 0x01, 0x0F) for vector in (0x05, 0x22, 0x41, 0x73)],
     others={"i430hx": "i430hx", "fdc37c669_370": "fdc37c669"})
case("ioapic", "s1564d", (0, 0), 16384, ["ioapic"], "ioapic", [("ioapic", r) for r in range(0x42)], check=ioapic_check,
     extra_probes=[0xFEC00000, 0xFEC00010, 0xFEC00020], others={"i430hx": "i430hx", "fdc37c669_370": "fdc37c669"})
# i430LX: 72h last, as its bit 3 locks it until a reset (the check opens the
# SMRAM after one).
I430LX_REGS = [0x04, 0x05, 0x0d, 0x4f, 0x50, 0x52, 0x57, 0x59, 0x5a, 0x5b, 0x5c, 0x5d, 0x5e, 0x5f, 0x60, 0x61, 0x62, 0x63,
               0x64, 0x65, 0x72]
for name, board, superio in [("i430lx", "revenge", "fdc37c665"), ("i430lx-pb520r", "pb520r", "i82091aa")]:
    case(name, board, (0, 0), 16384, ["i430lx"], "i430lx", pci2(0, I430LX_REGS), check=i430lx_check,
         extra_probes=[0xA0010, 0xA8010], others={superio: superio})
case("um8669f", "430vx", (0, 0), 16384, ["um8669f"], "um866x",
     [("pnp", d, r) for d in (0, 1, 2, 3) for r in (0x30, 0x60, 0x61, 0x70)],
     prologue=[(0x108, 0xaa), (0x108, 0xc1), (0x109, 0x80)], check=um8669f_check, sense=UART_FDC,
     others={"i430vx": "i430vx"})

# FDC37C669: 01h last, as a value without bit 7 makes 00h-0Fh read-only until
# a reset. The steps give two devices their addresses and IRQs, as a BIOS does.
FDC37C669_REGS = [0x20, 0x23, 0x24, 0x25, 0x28, 0x00, 0x02, 0x03, 0x04, 0x05, 0x0b, 0x0d, 0x0e, 0x1e, 0x01]


def fdc37c669_case(name, board, port, chipset, config=None, others=None):
    def r(i):
        return ("idx", port, port + 1, i)
    case(name, board, (0, 0), 16384, [chipset], "fdc37c669",
         [r(i) for i in FDC37C669_REGS],
         prologue=[(port, 0x55), (port, 0x55), (port, 0x20), (port + 1, 0xfc), (port, 0x24), (port + 1, 0xfe),
                   (port, 0x25), (port + 1, 0xbe), (port, 0x28), (port + 1, 0x43), (port, 0x23), (port + 1, 0xde)],
         check=fdc37c669_check(port), sense=UART_FDC, config=config, others=others)


fdc37c669_case("fdc37c669", "fic_va503p", 0x3f0, "fdc37c669", {"board_superio": "fdc37c669"},
               others={"mvp3": "mvp3"})
fdc37c669_case("fdc37c669_370", "s1564d", 0x370, "fdc37c669_370", others={"i430hx": "i430hx"})

# FDC37C665: the steps, each place of the parallel port and of the serial ports,
# with each pair of addresses for COM3 and COM4.
FDC37C665_CR1, FDC37C665_CR2 = idx(0x3f0, 0x3f1, [0x01, 0x02])
case("fdc37c665", "revenge", (0, 0), 16384, ["fdc37c665"], "fdc37c665", idx(0x3f0, 0x3f1, range(0x10)),
     prologue=[(0x3f0, 0x55), (0x3f0, 0x55), (0x3f0, 0x01), (0x3f1, 0x9e), (0x3f0, 0x02), (0x3f1, 0xdc)],
     steps=[[(FDC37C665_CR1, 0x9c | com34 | n), (FDC37C665_CR2, 0xcc | n << 4 | (n ^ 2))]
            for com34 in (0x00, 0x20, 0x40, 0x60) for n in range(4)],
     check=fdc37c665_check, sense=UART_FDC + [0x3BE, 0x33F, 0x23F, 0x2E7, 0x227, 0x22F],
     others={"i430lx": "i430lx"})

# PC87306: the walk with every device on; the steps, each place of the parallel
# port and the serial ports.
PC87306_FER, PC87306_FAR, PC87306_PNP0 = idx(0x2e, 0x2f, [0x00, 0x01, 0x1b])
case("pc87306", "zappa", (0, 0), 16384, ["pc87306"], "pc87306",
     idx(0x2e, 0x2f, [0x00, 0x01, 0x02, 0x08, 0x0f, 0x12, 0x1b, 0x1c]),
     prologue=[(0x2e, 0x00), (0x2f, 0x0f)], check=pc87306_check, sense=UART_FDC + [0x3BE, 0x74, 0x78, 0x79],
     steps=[[(PC87306_FAR, far), (PC87306_PNP0, pnp0)] for far in (0x10, 0x15, 0x4e, 0x98, 0xda) for pnp0 in (0, 0x20, 0x30)],
     others={"i430fx": "i430fx"})

# Super I/O with logical devices: the prologue gives the serial and parallel
# ports their addresses and turns every device on, as a BIOS does.
def logical_devices_case(name, board, index, unlock, chip_regs, fdc, lpt, com1, com2, absent, others=None):
    data = index + 1
    prologue = list(unlock)
    for dev, addr, irq in [(fdc, 0x3F0, 6), (lpt, 0x378, 7), (com2, 0x2F8, 3), (com1, 0x3F8, 4)]:
        for r, v in [(0x07, dev), (0x60, addr >> 8), (0x61, addr & 0xFF), (0x70, irq), (0x30, 1)]:
            prologue += [(index, r), (data, v)]
    case(name, board, (0, 0), 16384, [name], name,
         idx(index, data, chip_regs)
         + [("ldn", index, data, d, r) for d in (fdc, lpt, com2, com1, absent) for r in (0x30, 0x60, 0x61, 0x70, 0x74)],
         prologue=prologue, sense=UART_FDC, others=others,
         check=logical_devices_check(name.upper(), index, unlock, fdc, lpt, com1, com2, absent))


logical_devices_case("pc87307", "vs440fx", 0x2e, [], [0x20, 0x21, 0x22], fdc=3, lpt=4, com1=6, com2=5, absent=9,
                     others={"i440fx": "i440fx"})
logical_devices_case("w83977tf", "ga686bx", 0x3f0, [(0x3f0, 0x87), (0x3f0, 0x87)], [0x20, 0x21],
                     fdc=0, lpt=1, com1=2, com2=3, absent=11, others={"i440bx": "i440bx"})

# Register 22h also turns its devices on.
logical_devices_case("fdc37c932fr", "p55va", 0x3f0, [(0x3f0, 0x55), (0x3f0, 0x55), (0x3f0, 0x22), (0x3f1, 0x39)],
                     [0x20, 0x21, 0x22, 0x24], fdc=0, lpt=3, com1=4, com2=5, absent=11, others={"i430vx": "i430vx"})

# W83877F (3F0h, opened with 87h twice) and W83877TF (250h, opened with 89h).
# Register 16h moves the configuration ports away from the walk, so only the
# check writes it.
def w83877_case(name, board, chip_id, unlock, index, data, elsewhere, others=None):
    case(name, board, (0, 0), 16384, [name], "w83877",
         idx(index, data, [0x20, 0x23, 0x24, 0x25, 0x28, 0x03, 0x09, 0x0b, 0x0c, 0x0d, 0x26, 0x27, 0x29]),
         prologue=unlock + [w for r, v in [(0x20, 0xfc), (0x23, 0xde), (0x24, 0xfe), (0x25, 0xbe), (0x28, 0x43)]
                            for w in [(index, r), (data, v)]],
         check=w83877_check(chip_id, unlock, index, data, elsewhere), sense=UART_FDC, others=others)


w83877_case("w83877f", "p55t2p4", 0x0A, [(0x3f0, 0x87), (0x3f0, 0x87)], 0x3f0, 0x3f1, (0x251, 0x252, 0x04, 0x05),
            others={"i430hx": "i430hx"})
w83877_case("w83877tf", "fic_va503p", 0x0C, [(0x250, 0x89)], 0x251, 0x252, (0x3f0, 0x3f1, 0x05, 0x04),
            others={"mvp3": "mvp3"})

# 82091AA: the walk with every device on; the steps, each place of the serial
# ports and the parallel port.
AIP_PP, AIP_SA, AIP_SB = idx(0x22, 0x23, [0x20, 0x30, 0x40])
case("i82091aa", "pb520r", (0, 0), 16384, ["i82091aa"], "i82091aa",
     idx(0x22, 0x23, [0x00, 0x01, 0x02, 0x03, 0x10, 0x11, 0x20, 0x21, 0x30, 0x31, 0x40, 0x41, 0x50]),
     prologue=[w for r, v in [(0x10, 0x01), (0x20, 0x01), (0x30, 0x11), (0x40, 0x03)] for w in [(0x22, r), (0x23, v)]],
     steps=[[(AIP_PP, 1 | (n % 4) << 1), (AIP_SA, 0x11 | n << 1), (AIP_SB, 0x01 | (n ^ 1) << 1)] for n in range(8)],
     check=i82091aa_check, sense=UART_FDC + [0x227, 0x22F, 0x23F, 0x33F, 0x3BE], others={"i430lx": "i430lx"})

# F82C710: a register 0 written last (steps) gives the serial and parallel ports
# the addresses of 04h and 06h.
F82C710_ON, F82C710_COM, F82C710_LPT = idx(0x390, 0x391, [0x00, 0x04, 0x06])


def f82c710_case(name, board, mem, mouse=False, config=None, **more):
    case(name, board, (0, 0), mem, ["f82c710"], "f82c710", idx(0x390, 0x391, range(0x0F)),
         prologue=F82C710_OPEN, check=f82c710_check(mouse), sense=UART_FDC + [0x240, 0x241], config=config,
         steps=[[(F82C710_COM, com), (F82C710_LPT, lpt), (F82C710_ON, on)]
                for com, lpt in [(0xBE, 0xDE), (0xBA, 0x9E), (0xFA, 0xEF)] for on in (0x0C, 0x04, 0x08)], **more)


f82c710_case("f82c710-pc5086", "pc5086", 640, mouse=True, config={"mouse": "2-button mouse (PS/2)"})
f82c710_case("f82c710-super286tr", "super286tr", 4096, others={"scat": "scat"}, bus24=True,
             preboot=[(0x22, 0x4d), (0x23, 0x07)])

# The board registers of the Intel boards, next to their chipset: the timer
# and port 92h of the Premiere/PCI and PB520R; the switches the others read at
# 79h, with a CPU of each speed (the first six of the table).
INTEL_BOARDS = {"revenge": "intel_batman", "pb520r": "intel_batman", "endeavor": "intel_endeavor", "pb570": "intel_endeavor",
                "zappa": "intel_zappa", "infowaym": "intel_zappa"}
for c in CASES:
    if c["board"] in INTEL_BOARDS:
        c["others"][INTEL_BOARDS[c["board"]]] = "intel_board"
for name, board, superio in [("intel-batman", "revenge", "fdc37c665"), ("intel-batman-pb520r", "pb520r", "i82091aa")]:
    case(name, board, (0, 0), 16384, ["intel_batman"], "intel_board", ports(0x92, 0x78, 0x79), check=intel_batman_check,
         sense=[0x73, 0x75], others={"i430lx": "i430lx", superio: superio})
for name, board, cpu, switches in [("intel-endeavor", "endeavor", 0, 0xE1), ("intel-endeavor-pb570", "pb570", 1, 0xE9),
                                   ("intel-zappa", "zappa", 2, 0xE0), ("intel-zappa-p100", "zappa", 3, 0xF1),
                                   ("intel-zappa-p120", "zappa", 4, 0xE8), ("intel-zappa-infowaym", "infowaym", 5, 0xF0)]:
    case(name, board, (0, cpu), 16384, [INTEL_BOARDS[board]], "intel_board", [], check=intel_switches_check(switches),
         sense=[0x78, 0x79], others={"i430fx": "i430fx", "pc87306": "pc87306"})

# The free Bochs BIOS on the OPTi 495 board, to its prompt
BOCHS_CASES = ["ami386dx-bochs"]


class Machine:
    def __init__(self, client):
        self.c = client

    def out(self, port, val, width=8):
        if width == 8:
            self.c.tool("write_port", port=port, bytes=[val])
        else:
            self.c.tool("write_port", port=port, values=val, width=width)

    def inp(self, port, width=8):
        return int(self.c.tool("read_port", port=port, width=width).split(":")[1].split()[0], 16)

    def read(self, addr, length=1):
        return bytes.fromhex("".join(self.c.tool("read_memory", address=addr, length=length, format="hex").split()))

    def write(self, addr, val):
        self.c.tool("write_memory", address=addr, bytes=[val])

    def idx_write(self, ip, dp, i, v):
        self.out(ip, i)
        self.out(dp, v)

    def idx_read(self, ip, dp, i):
        self.out(ip, i)
        return self.inp(dp)

    def pci_addr(self, bus, dev, func, reg):
        return 0x80000000 | bus << 16 | dev << 11 | func << 8 | (reg & 0xFC)

    def pci_write(self, bus, dev, func, reg, v):
        self.out(0xCF8, self.pci_addr(bus, dev, func, reg), 32)
        self.out(0xCFC + (reg & 3), v)

    def pci_read(self, bus, dev, func, reg):
        self.out(0xCF8, self.pci_addr(bus, dev, func, reg), 32)
        return self.inp(0xCFC + (reg & 3))

    # mechanism 2: CF8h opens the devices' registers at C000h-CFFFh, and closes them
    def pci2_write(self, dev, func, reg, v):
        self.out(0xCF8, 0x10 | func << 1)
        self.out(0xC000 | dev << 8 | reg, v)
        self.out(0xCF8, 0x00)

    def pci2_read(self, dev, func, reg):
        self.out(0xCF8, 0x10 | func << 1)
        v = self.inp(0xC000 | dev << 8 | reg)
        self.out(0xCF8, 0x00)
        return v

    def pnp_write(self, dev, reg, v):
        self.out(0x279, 0x07)
        self.out(0xA79, dev)
        self.out(0x279, reg)
        self.out(0xA79, v)

    def pnp_read(self, dev, reg):
        self.out(0x279, 0x07)
        self.out(0xA79, dev)
        self.out(0x279, reg)
        return self.inp(0x3E3)

    # a register of a logical device, chosen in register 07h
    def ldn_write(self, ip, dp, dev, reg, v):
        self.idx_write(ip, dp, 0x07, dev)
        self.idx_write(ip, dp, reg, v)

    def ldn_read(self, ip, dp, dev, reg):
        self.idx_write(ip, dp, 0x07, dev)
        return self.idx_read(ip, dp, reg)

    # one byte of a register of the local APIC, all of it read; the bytes are written alone
    def apic_read(self, reg):
        return int.from_bytes(self.read(0xFEE00000 + reg, 4), "little")

    def ioapic_read(self, reg):
        self.write(0xFEC00000, reg)
        return int.from_bytes(self.read(0xFEC00010, 4), "little")

    # a register of a walk
    def reg_read(self, r):
        if r[0] == "apic":
            return self.apic_read(r[1])
        if r[0] == "ioapic":
            return self.ioapic_read(r[1])
        if r[0] == "idx":
            return self.idx_read(r[1], r[2], r[3])
        if r[0] == "port":
            return self.inp(r[1], r[2])
        if r[0] == "pci":
            return self.pci_read(*r[1:])
        if r[0] == "pci2":
            return self.pci2_read(*r[1:])
        if r[0] == "ldn":
            return self.ldn_read(*r[1:])
        return self.pnp_read(r[1], r[2])

    def reg_write(self, r, v):
        if r[0] == "apic":
            if v > 0xFF:  # all of the register, put back
                v = v >> 8 * r[2] & 0xFF
            self.write(0xFEE00000 + r[1] + r[2], v)
        elif r[0] == "ioapic":  # the register at 10h takes 32 bits at once only
            self.write(0xFEC00000, v)
        elif r[0] == "idx":
            self.idx_write(r[1], r[2], r[3], v)
        elif r[0] == "port":
            v &= PORT_MASKS.get(r[1], 0xFFFF)
            self.out(r[1], v if r[2] == 8 else v | v << 8, r[2])
        elif r[0] == "pci":
            self.pci_write(*r[1:], v)
        elif r[0] == "pci2":
            self.pci2_write(*r[1:], v)
        elif r[0] == "ldn":
            self.ldn_write(*r[1:], v)
        else:
            self.pnp_write(r[1], r[2], v)

    def probe(self, addr):
        """What a read at addr gives, and what it gives after a write there
        (FFh, or 00h where it read FFh: a flash chip takes FFh as its read
        array command); a write that shows is undone."""
        before = self.read(addr)[0]
        w = 0x00 if before == 0xFF else 0xFF
        self.write(addr, w)
        after = self.read(addr)[0]
        if after != before:
            self.write(addr, before)
        return before, after


def reg_name(r):
    if r[0] == "apic":
        return f"local APIC {r[1]:03X}h, byte {r[2]}"
    if r[0] == "ioapic":
        return f"I/O APIC {r[1]:02X}h"
    if r[0] == "idx":
        return f"{r[1]:X}h[{r[3]:02X}h]"
    if r[0] == "port":
        return f"port {r[1]:X}h"
    if r[0] == "pci":
        return f"PCI {r[1]}:{r[2]}.{r[3]} {r[4]:02X}h"
    if r[0] == "pci2":
        return f"PCI 0:{r[1]}.{r[2]} {r[3]:02X}h"
    if r[0] == "ldn":
        return f"{r[1]:X}h device {r[3]} [{r[4]:02X}h]"
    return f"PnP device {r[1]} {r[2]:02X}h"


def probes(c):
    kb = c["mem"]
    top = kb * 1024
    p = [0x80010, 0xC0010, 0xC8010, 0xD0010, 0xD8010, 0xE0010, 0xE8010, 0xF0010, 0xF8010, 0x100010, 0x180010,
         top - 0x10]
    if top + 0x10 < (1 << 24):
        p.append(top + 0x10)
    p += [0xFE0010, 0xFF0010] if c["bus24"] else [0xFFFE0010, 0xFFFF0010]
    return p + c["extra_probes"]


def walk(m, c):
    """Everything read while the registers are walked, in order: (what, value)."""
    out = []
    pr = probes(c)

    def snapshot(tag):
        for p in c["sense"]:
            out.append((f"{tag}: port {p:X}h", m.inp(p)))
        for a in pr:
            out.append((f"{tag}: memory {a:X}h (read, after a write)", m.probe(a)))

    for port, val in c["prologue"]:
        m.out(port, val)
    for r in c["walk"]:
        out.append((f"start: {reg_name(r)}", m.reg_read(r)))
    snapshot("start")
    for r in c["walk"]:
        old = m.reg_read(r)
        for v in WALK_VALUES:
            m.reg_write(r, v)
            tag = f"{reg_name(r)} = {v:02X}h"
            out.append((f"{tag}: reads back", m.reg_read(r)))
            snapshot(tag)
        m.reg_write(r, old)
    for step in c["steps"]:
        olds = [(r, m.reg_read(r)) for r, _ in step]
        for r, v in step:
            m.reg_write(r, v)
        tag = ", ".join(f"{reg_name(r)} = {v:02X}h" for r, v in step)
        for r, _ in step:
            out.append((f"{tag}: {reg_name(r)} reads back", m.reg_read(r)))
        snapshot(tag)
        for r, v in reversed(olds):
            m.reg_write(r, v)
    for r in c["walk"]:
        out.append((f"end: {reg_name(r)}", m.reg_read(r)))
    snapshot("end")
    return out


def turn_off(data, plugin):
    folder = os.path.join(data, "plugins", "c", plugin)
    os.makedirs(folder, exist_ok=True)
    with open(os.path.join(folder, "plugin.ini"), "w") as f:
        f.write(f"# Written by the test: the built-in code runs instead.\nname = {plugin}\nkind = chipset\napi = 3\n"
                "enabled = 0\n")


def write_config(path, c, bios, gfx=None):
    table, cpu = c["cpu"]
    keys = {"model": c["board"], "cpu_manufacturer": table, "cpu": cpu, "fpu": "none", "cpu_use_dynarec": 0,
            "gfxcard": gfx or c["gfx"], "sndcard": "none", "mem_size": c["mem"], "hdd_controller": "none",
            "drive_sounds": 0, "disc_a": "", "disc_b": "", "custom_bios": bios, "custom_bios_model": c["board"],
            **c["config"]}
    with open(path, "w") as f:
        for k, v in keys.items():
            f.write(f"{k} = {v}\n")
        for section, keys in c["sections"].items():
            f.write(f"[{section}]\n" + "".join(f"{k} = {v}\n" for k, v in keys.items()))


def chipset_log(data, name):
    path = os.path.join(data, "logs", f"{name}.log")
    text = open(path, errors="replace").read() if os.path.exists(path) else ""
    return [l for l in text.splitlines() if "set up by C plugin" in l
            or (l.startswith("C chipset plugin") and ("could not be loaded" in l or "failed" in l))], path


def check_log(problems, data, run, c, on_plugin):
    lines, path = chipset_log(data, run)
    want = [f"Chipset {ch} set up by C plugin {c['plugin']}" for ch in c["chipsets"]] if on_plugin else []
    want += [f"Chipset {ch} set up by C plugin {plugin}" for ch, plugin in c["others"].items()]
    got = [l for l in lines if "set up by C plugin" in l]
    if sorted(set(got)) != sorted(want):
        problems.append(f"the log says {got or 'no chipset plugin ran'}, want {want or 'none'} (see {path})")
    for l in lines:
        if l.startswith("C chipset plugin"):
            problems.append(f"the log says: {l}")


def run_one(exe, bios, work, c, on_plugin, timeout_ms, plugin_dir=None):
    """One boot of the case on the plugin or the built-in code: (results, walk, problems, screen)."""
    run = c["name"] + ("" if on_plugin else "-builtin")
    data = os.path.join(work, run)
    shutil.rmtree(data, ignore_errors=True)
    os.makedirs(data)
    if not on_plugin:
        turn_off(data, c["plugin"])
    elif plugin_dir and os.path.basename(os.path.normpath(plugin_dir)) == c["plugin"]:
        # a copy in the machine's own plugin folder comes before the installed plugin
        shutil.copytree(plugin_dir, os.path.join(data, "plugins", "c", c["plugin"]))
    cfg = os.path.join(data, f"{run}.cfg")
    write_config(cfg, c, bios)
    if "hdc_fn" in c["config"]:
        make_disk(os.path.join(data, c["config"]["hdc_fn"]))
    log = open(os.path.join(data, "stderr.txt"), "w")
    client = McpClient([exe, "--config", cfg, "--data-dir", data, "--mcp", "--mcp-paused"], log)
    m = Machine(client)
    m.disk = os.path.join(data, "disk.img")
    problems, res, seen, screen = [], None, None, ""
    try:
        client.start()
        client.tool("speed", multiplier="unlimited")
        for port, val in c["preboot"]:
            m.out(port, val)
        ran = 0
        while ran < timeout_ms:
            client.tool("run_for", ms=500)
            ran += 500
            res = parse_results(client.tool("read_memory", address=RESULTS, length=72, format="hex"))
            if res["signature"] == b"MPCT" and res["status"]:
                break
        screen = client.tool("read_text_screen", force=True)
        if res and res["signature"] == b"MPCT" and res["status"]:
            seen = walk(m, c)
            with open(os.path.join(data, "walk.txt"), "w") as f:
                f.writelines(f"{w}: {fmt(v)}\n" for w, v in seen)
            if c["check"] and on_plugin:
                c["check"](m, problems)
    except (RuntimeError, OSError) as e:
        problems.append(str(e))
    finally:
        code = client.close()
        log.close()
    if code != 0:
        problems.append(f"MetaPC did not exit cleanly (exit code {code})")
    check_log(problems, data, run, c, on_plugin)
    if res is None or res["signature"] != b"MPCT":
        problems.append("the test BIOS left no results")
    elif res["status"] == 0:
        problems.append(f"the test BIOS did not finish in {timeout_ms} ms (last POST code {res['post']:02X}h)")
    elif res["status"] != 1:
        problems.append(f"the test BIOS found {res['failures']} failure(s)")
    if problems:
        err = open(os.path.join(data, "stderr.txt"), errors="replace").read().strip()
        if err:
            problems.append("MetaPC's stderr:\n" + err[-3000:])
    return res, seen, problems, screen


def run_case(exe, bios, work, c, timeout_ms, plugin_dir=None):
    problems = []
    # the two machines at once, each in its own MetaPC and folder
    runs = {}
    threads = [threading.Thread(target=lambda on: runs.__setitem__(on, run_one(exe, bios, work, c, on, timeout_ms,
                                                                                 plugin_dir)), args=(on,))
               for on in ([True, False] if c["builtin"] else [True])]
    for t in threads:
        t.start()
    for t in threads:
        t.join()
    res, seen, p, screen = runs[True]
    problems += [f"plugin: {x}" for x in p]
    if res and res["signature"] == b"MPCT":
        print("   plugin: " + ", ".join(f"{h} {v:08X}" for h, v in res["hashes"].items() if v)
              + f"; {len(seen or [])} values read in the walk", flush=True)
    if c["builtin"]:
        ref, ref_seen, p, ref_screen = runs[False]
        problems += [f"built-in: {x}" for x in p]
        if res and ref and res["hashes"] != ref["hashes"]:
            problems.append(f"the test BIOS's hashes differ: plugin {res['hashes']}, built-in {ref['hashes']}")
        if seen is not None and ref_seen is not None:
            diffs = [(w, a, b) for (w, a), (_, b) in zip(seen, ref_seen) if a != b]
            if len(seen) != len(ref_seen):
                problems.append(f"the walks differ in length: {len(seen)} against {len(ref_seen)}")
            for w, a, b in diffs[:20]:
                problems.append(f"{w}: plugin {fmt(a)}, built-in {fmt(b)}")
            if len(diffs) > 20:
                problems.append(f"... and {len(diffs) - 20} more differences")
        screen = screen or ref_screen
    return problems, screen


def fmt(v):
    if isinstance(v, tuple):
        return " ".join(f"{x:02X}h" for x in v)
    return f"{v:02X}h"


def run_bochs(exe, work, on_plugin, timeout_ms):
    """The Bochs BIOS on the AMI 386DX (OPTi 495) to "No bootable device"."""
    c = next(x for x in CASES if x["name"] == "opti495")
    run = "ami386dx-bochs" + ("" if on_plugin else "-builtin")
    data = os.path.join(work, run)
    shutil.rmtree(data, ignore_errors=True)
    os.makedirs(data)
    if not on_plugin:
        turn_off(data, c["plugin"])
    cfg = os.path.join(data, f"{run}.cfg")
    write_config(cfg, c, os.path.abspath(BOCHS_BIOS).replace("\\", "/"), gfx="vga_free")
    log = open(os.path.join(data, "stderr.txt"), "w")
    client = McpClient([exe, "--config", cfg, "--data-dir", data, "--mcp", "--mcp-paused"], log)
    problems, screen = [], ""
    try:
        client.start()
        client.tool("speed", multiplier="unlimited")
        ran = 0
        while ran < timeout_ms and "No bootable device" not in screen:
            client.tool("run_for", ms=500)
            ran += 500
            screen = client.tool("read_text_screen", force=True)
        if "No bootable device" not in screen:
            problems.append(f"no \"No bootable device\" in {timeout_ms} ms")
    except (RuntimeError, OSError) as e:
        problems.append(str(e))
    finally:
        code = client.close()
        log.close()
    if code != 0:
        problems.append(f"MetaPC did not exit cleanly (exit code {code})")
    check_log(problems, data, run, c, on_plugin)
    return [("plugin: " if on_plugin else "built-in: ") + p for p in problems], screen


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("pcem")
    ap.add_argument("--bios", default=DEFAULT_BIOS)
    ap.add_argument("--work", help="folder for the machines' data (default: a temporary one)")
    ap.add_argument("--only", nargs="*", help="cases to run")
    ap.add_argument("--keep", action="store_true", help="keep the work folder")
    ap.add_argument("--plugin", help="a copy of a chipset plugin (a folder named as in plugins/chipset) to run in place"
                    " of the installed one, such as one changed on purpose to see the test fail")
    ap.add_argument("--timeout-ms", type=int, default=60000, help="emulated time each boot gets")
    a = ap.parse_args()

    exe = os.path.abspath(a.pcem)
    bios = os.path.abspath(a.bios).replace("\\", "/")
    work = os.path.abspath(a.work) if a.work else tempfile.mkdtemp(prefix="metapc-chipsets-")
    os.makedirs(work, exist_ok=True)
    names = [c["name"] for c in CASES] + BOCHS_CASES
    wanted = set(a.only) if a.only else set(names)
    unknown = wanted - set(names)
    if unknown:
        ap.error(f"unknown cases {sorted(unknown)}; there are {names}")

    ok = True
    for name in names:
        if name not in wanted:
            continue
        if name in BOCHS_CASES:
            print(f"== {name}: the Bochs BIOS on the AMI 386DX (OPTi 495)", flush=True)
            runs = {}
            threads = [threading.Thread(target=lambda on: runs.__setitem__(on, run_bochs(exe, work, on, a.timeout_ms)),
                                        args=(on,)) for on in (True, False)]
            for t in threads:
                t.start()
            for t in threads:
                t.join()
            problems, screen = runs[True]
            problems += runs[False][0]
        else:
            c = next(x for x in CASES if x["name"] == name)
            print(f"== {name}: {c['board']}, chipset {', '.join(c['chipsets'])} (plugin {c['plugin']})"
                  + ("" if c["builtin"] else ", no built-in code"), flush=True)
            problems, screen = run_case(exe, bios, work, c, a.timeout_ms, a.plugin)
        for p in problems:
            print("   FAIL: " + p)
        if problems:
            ok = False
            print("   screen:\n" + "\n".join("     " + l for l in screen.splitlines()))
        else:
            print("   PASS", flush=True)

    if not a.keep and not a.work and ok:
        shutil.rmtree(work, ignore_errors=True)
    else:
        print(f"machines' data in {work}")
    print("ALL PASSED" if ok else "FAILED")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())

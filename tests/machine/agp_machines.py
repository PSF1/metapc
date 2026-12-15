#!/usr/bin/env python3
"""AGP in whole machines: the boards with an AGP slot, a card in it.

Each case boots the MetaPC test BIOS (no ROM) on a board with an AGP card
in its slot. The test BIOS does not run the card's own BIOS, so the test
gives the card a ROM file of its own making (zeros) and needs none we may
not ship. Once the BIOS is done, the test does what a BIOS and an AGP driver
(Linux's agpgart, testgart.c) do, and checks what the hardware should show:

  - the PCI-to-AGP bridge at bus 0 device 1, the bus behind it once it has
    a number, the card alone on it, the AGP capabilities of the host bridge
    and of the card;
  - the aperture's base as a BAR the size of the aperture;
  - a pattern written through the aperture lands in the scattered RAM pages
    the remapping table (GATT) names, reads back through the aperture, and
    follows the table when the pages are swapped (testgart's unbind and
    rebind); a page with no valid entry reads FFh on the i440BX;
  - the Voodoo3's AGP transfers (agpMoveCMD), from the aperture into its
    frame buffer, in one row and in rows with strides; agpInit0 with no
    requests outstanding;
  - the Voodoo3's command FIFO in AGP memory: a move packet (type 6), a jump
    into AGP memory (JMP AGP), another move, run once the driver bumps the
    write pointer (cmdBump0);
  - the S3 ViRGE/GX2's identity (PCI and CRTC), its capability list (power
    management, then AGP), its 64 KB ROM BAR and its linear frame buffer.

The Voodoo3's registers take 32-bit accesses only: mmio32.bin (mmio32.S)
makes them from inside the machine.

  python tests/machine/agp_machines.py build/dist/bin/pcem.exe
  python tests/machine/agp_machines.py build/dist/bin/pcem.exe --only ga686bx-v3 --keep

It drives MetaPC through the MCP server (see cplugin_machines.py)."""

import argparse
import os
import shutil
import struct
import sys
import tempfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from cplugin_machines import DEFAULT_BIOS, RESULTS, McpClient, parse_results  # noqa: E402

MMIO32 = os.path.join(os.path.dirname(os.path.abspath(__file__)), "mmio32.bin")
PROG = 0x10000                     # where mmio32.bin goes (1000:0000)
TABLE = PROG + 0x100               # its operations
FAILED = PROG + 0xC0
PROG_PTR, PROG_GO = 0x7F0, 0x7F4   # the test BIOS runs a program once done (testbios.S)

REGS = 0xE0000000                  # the card's memBase0: registers
LFB = 0xE2000000                   # memBase1: frame buffer
APERTURE = 0xE8000000
GATT = 0x100000
# the RAM pages the aperture's first pages stand for: scattered, out of order
PAGES = [0x300000, 0x205000, 0x2FF000, 0x3A1000]
CMD = REGS + 0x80000               # AGP transfer and command FIFO registers

# board, CPU table, CPU index, AGP slot (index in the board's slots), host bridge, bridge,
# aperture size register and its value for 4 MB, table base register, table entries need a valid bit
BOARDS = {
    "ga686bx": ("ga686bx", 0, 0, 7, 0x71908086, 0x71918086, 0xB4, 0x3F, 0xB8, True),
    "va503p": ("fic_va503p", 1, 7, 6, 0x05981106, 0x85981106, 0x84, 0xFC, 0x88, False),
}
# configuration name, the ROM it looks for (the test makes one of zeros), PCI ID
CARDS = {
    "v3": ("v3_2000", "voodoo3_2000/2k11sd.rom", 0x0005121A),
    "gx2": ("virge_gx2", "s3virge_gx2/flagpoint.VBI", 0x8A105333),
}
CASES = [("ga686bx-v3", "ga686bx", "v3"), ("va503p-v3", "va503p", "v3"), ("ga686bx-gx2", "ga686bx", "gx2")]


def write_config(path, board, table, cpu, slot, gfx, bios, roms):
    with open(path, "w") as f:
        f.write(f"model = {board}\ncpu_manufacturer = {table}\ncpu = {cpu}\nfpu = builtin\n"
                f"cpu_use_dynarec = 1\ngfxcard = {gfx}\nsndcard = none\nmem_size = 16384\n"
                f"hdd_controller = none\ndrive_sounds = 0\ndisc_a = \ndisc_b = \n"
                f"custom_bios = {bios}\ncustom_bios_model = {board}\nmachine_roms = {roms}\n"
                f"\n[Slots]\nvideo = {slot}\nvideo_bus = agp\n")


class Machine:
    def __init__(self, client):
        self.c = client

    def cfg_addr(self, bus, dev, reg, func=0):
        self.c.tool("write_port", port=0xCF8, values=0x80000000 | bus << 16 | dev << 11 | func << 8 | reg, width=32)

    def cfg_read(self, bus, dev, reg, func=0):
        self.cfg_addr(bus, dev, reg, func)
        return int(self.c.tool("read_port", port=0xCFC, width=32).split(":")[1].split()[0], 16)

    def cfg_write(self, bus, dev, reg, val):
        self.cfg_addr(bus, dev, reg)
        self.c.tool("write_port", port=0xCFC, values=val, width=32)

    def cfg_byte(self, bus, dev, reg):
        return self.cfg_read(bus, dev, reg & ~3) >> (8 * (reg & 3)) & 0xFF

    def memory(self, addr, length):
        out = b""
        while length:
            n = min(length, 65536)
            out += bytes.fromhex(self.c.tool("read_memory", address=addr, length=n, format="hex"))
            addr += n
            length -= n
        return out

    def write(self, addr, data):
        for o in range(0, len(data), 32768):
            self.c.tool("write_memory", address=addr + o, bytes=data[o:o + 32768].hex())

    def dwords(self, addr, *vals):
        self.write(addr, struct.pack(f"<{len(vals)}I", *vals))

    def mmio(self, ops, timeout_ms=4000):
        """Runs (op, address, value, mask) operations through mmio32.bin: the table after them."""
        self.write(PROG, open(MMIO32, "rb").read())
        table = b"".join(struct.pack("<4I", *op) for op in ops) + bytes(16)
        self.write(TABLE, table)
        self.write(PROG_PTR, struct.pack("<HHH", 0, PROG >> 4, 1))
        for _ in range(timeout_ms // 100):
            self.c.tool("run_for", ms=100)
            if self.memory(PROG_GO, 2) == b"\x02\x00":
                break
        else:
            raise RuntimeError("mmio32 did not return")
        back = self.memory(TABLE, 16 * len(ops))
        return [struct.unpack_from("<4I", back, 16 * i) for i in range(len(ops))], self.memory(FAILED, 2) != b"\0\0"


def capability(m, bus, dev, cap_id=2):
    """The offset of a capability, walking the list as a driver does (0: none)."""
    if not (m.cfg_read(bus, dev, 0x04) >> 16) & 0x10:
        return 0
    ptr = m.cfg_byte(bus, dev, 0x34)
    for _ in range(16):
        if not ptr:
            return 0
        if m.cfg_byte(bus, dev, ptr) == cap_id:
            return ptr
        ptr = m.cfg_byte(bus, dev, ptr + 1)
    return 0


def pattern(n, seed):
    return bytes((i * 7 + seed + (i >> 8)) & 0xFF for i in range(n))


def expecter(problems):
    def expect(what, got, want):
        if got != want:
            problems.append(f"{what}: {got:#x}, not {want:#x}" if isinstance(got, int) else f"{what}: {got!r}, not {want!r}")
            return False
        return True
    return expect


def check_agp(m, board, card_id, problems):
    """The bridge, the bus behind it, the aperture and its table: the same with any card."""
    _, _, _, _, host_id, bridge_id, apsize_reg, apsize_4m, table_reg, valid_bit = board
    expect = expecter(problems)

    # --- the bus behind the bridge
    expect("host bridge ID", m.cfg_read(0, 0, 0), host_id)
    expect("bridge ID", m.cfg_read(0, 1, 0), bridge_id)
    expect("bridge class and header", (m.cfg_read(0, 1, 8) >> 8, m.cfg_byte(0, 1, 0x0E) & 0x7F), (0x060400, 1))
    expect("bus 1 before the bridge has a number", m.cfg_read(1, 0, 0), 0xFFFFFFFF)
    m.cfg_write(0, 1, 0x18, 0x00010100)
    expect("the card on bus 1", m.cfg_read(1, 0, 0), card_id)
    expect("device 1 on bus 1", m.cfg_read(1, 1, 0), 0xFFFFFFFF)
    expect("bus 2", m.cfg_read(2, 0, 0), 0xFFFFFFFF)
    if not capability(m, 0, 0):
        problems.append("the host bridge has no AGP capability")
    if not capability(m, 1, 0):
        problems.append("the card has no AGP capability")

    # the bridge's memory window, as a BIOS sets it: E0000000h-E3FFFFFFh
    m.cfg_write(0, 1, 0x20, 0xE3F0E000)
    m.cfg_write(0, 1, 0x04, 0x00000007)

    # --- the aperture
    m.cfg_write(0, 0, apsize_reg & ~3, m.cfg_read(0, 0, apsize_reg & ~3) & ~(0xFF << 8 * (apsize_reg & 3))
                | apsize_4m << 8 * (apsize_reg & 3))
    m.cfg_write(0, 0, 0x10, 0xFFFFFFFF)
    expect("aperture BAR sized", m.cfg_read(0, 0, 0x10), 0xFFC00008)
    m.cfg_write(0, 0, 0x10, APERTURE)
    m.cfg_write(0, 0, table_reg, GATT)
    m.cfg_write(0, 0, 0x04, m.cfg_read(0, 0, 0x04) & 0xFFFF | 0x02)  # i440BX: memory access enable

    # --- the table, and a pattern through the aperture
    m.dwords(GATT, *[p | 1 for p in PAGES])
    data = pattern(4 * 4096, 3)
    m.write(APERTURE, data)
    for i, page in enumerate(PAGES):
        if m.memory(page, 4096) != data[i * 4096:(i + 1) * 4096]:
            problems.append(f"aperture page {i} did not land in RAM {page:#x}")
    if m.memory(APERTURE, len(data)) != data:
        problems.append("the pattern does not read back through the aperture")

    # testgart's unbind and rebind: the pages swap places
    m.dwords(GATT, PAGES[1] | 1, PAGES[0] | 1)
    if m.memory(APERTURE, 4096) != data[4096:8192] or m.memory(APERTURE + 4096, 4096) != data[:4096]:
        problems.append("the aperture did not follow the swapped table entries")
    m.dwords(GATT, PAGES[0] | 1, PAGES[1] | 1)
    if valid_bit:
        m.dwords(GATT + 8, PAGES[2])
        expect("a page with no valid entry", m.memory(APERTURE + 2 * 4096, 4), b"\xff" * 4)
        m.dwords(GATT + 8, PAGES[2] | 1)

    return data


def check_voodoo3(m, data, problems):
    """The Voodoo3's AGP transfers and its command FIFO in AGP memory, from the pattern check_agp left."""
    expect = expecter(problems)
    cap = capability(m, 1, 0)
    if cap and not m.cfg_read(1, 0, cap + 4) & 2:
        problems.append(f"the card's AGP status {m.cfg_read(1, 0, cap + 4):#x} has no 2x")
    m.cfg_write(1, 0, 0x10, REGS)
    m.cfg_write(1, 0, 0x14, LFB)
    m.cfg_write(1, 0, 0x04, 0x00000002)
    expect("card BAR0", m.cfg_read(1, 0, 0x10) & 0xFFFFFFF0, REGS)

    # --- the card's AGP transfers, from the aperture into its frame buffer
    ops = [
        # lfbMemoryConfig, as the card's BIOS sets it: the tiled part of the frame buffer above its end
        (1, REGS + 0x0C, 0x1FFF, 0),
        (1, CMD + 0x00, 5000, 0),                       # agpReqSize: across a page of the aperture
        (1, CMD + 0x04, APERTURE + 100, 0),             # agpHostAddressLow
        (1, CMD + 0x08, 0, 0),                          # agpHostAddressHigh: one row
        (1, CMD + 0x0C, 0x100000, 0),                   # agpGraphicsAddress
        (1, CMD + 0x10, 0, 0),                          # agpGraphicsStride
        (1, CMD + 0x14, 0, 0),                          # agpMoveCMD: linear frame buffer
        # rows of 8 quadwords, 128 quadwords apart in AGP memory, 256 bytes apart in the frame buffer
        (1, CMD + 0x00, 256, 0),
        (1, CMD + 0x04, APERTURE + 0x3000, 0),
        (1, CMD + 0x08, 128 << 14 | 8, 0),
        (1, CMD + 0x0C, 0x110000, 0),
        (1, CMD + 0x10, 256, 0),
        (1, CMD + 0x14, 0, 0),
        (2, REGS + 0x20, 0, 0),                         # agpInit0
        (2, CMD + 0x08, 0, 0),                          # agpHostAddressHigh reads back
    ]
    res, failed = m.mmio(ops)
    expect("agpInit0's outstanding requests", res[13][2] >> 27, 0x1F)
    expect("agpHostAddressHigh", res[14][2], 128 << 14 | 8)
    if m.memory(LFB + 0x100000, 5000) != data[100:5100]:
        problems.append("agpMoveCMD: the one-row move did not reach the frame buffer")
    for row in range(4):
        got = m.memory(LFB + 0x110000 + row * 256, 64)
        if got != data[0x3000 + row * 1024:0x3000 + row * 1024 + 64]:
            problems.append(f"agpMoveCMD: row {row} of the strided move is wrong")
            break

    # --- the command FIFO in AGP memory, in page 3 of the aperture (RAM PAGES[3])
    fifo = APERTURE + 3 * 4096
    words = [
        (64 << 5) | (0 << 3) | 6, APERTURE + 0x10, 0, 0x120000, 0,      # packet 6: 64 bytes
        ((fifo + 0x100) >> 2 & 0x7FFFFF) << 6 | 4 << 3, (fifo + 0x100) >> 25,  # JMP AGP
    ]
    m.dwords(fifo, *words)
    m.dwords(fifo + 0x100, (32 << 5) | 6, APERTURE + 0x1000, 0, 0x130000, 0)  # packet 6: 32 bytes
    count = len(words) + 5
    res, failed = m.mmio([
        (1, CMD + 0x24, 0, 0),                          # cmdBaseSize0: off
        (1, CMD + 0x20, fifo >> 12, 0),                 # cmdBaseAddr0
        (1, CMD + 0x24, 0x100 | 0x200 | 0x400, 0),      # cmdBaseSize0: on, in AGP memory, no hole counting, 4 KB
        (1, CMD + 0x2C, fifo, 0),                       # cmdRdPtrL0
        (1, CMD + 0x44, 0, 0),                          # cmdFifoDepth0
        (1, CMD + 0x28, count, 0),                      # cmdBump0
        (3, CMD + 0x44, 0, 0xFFFFF),                    # until it is all read
        (2, CMD + 0x2C, 0, 0),                          # cmdRdPtrL0
    ])
    if failed:
        problems.append(f"the command FIFO did not run: depth {res[6][3]:#x}")
    expect("read pointer after the FIFO", res[7][2], fifo + 0x100 + 5 * 4)
    m.c.tool("run_for", ms=50)
    if m.memory(LFB + 0x120000, 64) != data[0x10:0x50]:
        problems.append("FIFO packet 6 before the jump did not reach the frame buffer")
    if m.memory(LFB + 0x130000, 32) != data[0x1000:0x1020]:
        problems.append("FIFO packet 6 after JMP AGP did not reach the frame buffer")


def crtc(m, reg, val=None):
    m.c.tool("write_port", port=0x3D4, bytes=[reg])
    if val is not None:
        m.c.tool("write_port", port=0x3D5, bytes=[val])
    return int(m.c.tool("read_port", port=0x3D5).split(":")[1].split()[0], 16)


def check_virge_gx2(m, data, problems):
    """The ViRGE/GX2 (86C357): who it says it is, its capabilities, its ROM and its frame buffer."""
    expect = expecter(problems)
    expect("class", m.cfg_read(1, 0, 0x08) >> 8, 0x030000)
    expect("status: a capability list", (m.cfg_read(1, 0, 0x04) >> 16) & 0x10, 0x10)
    pm = m.cfg_byte(1, 0, 0x34)
    expect("first capability: power management", (pm, m.cfg_byte(1, 0, pm)), (0xDC, 0x01))
    agp = m.cfg_byte(1, 0, pm + 1)
    expect("next capability: AGP 1.0", (agp, m.cfg_byte(1, 0, agp), m.cfg_byte(1, 0, agp + 2)), (0x80, 0x02, 0x10))
    expect("AGP status: 1x, 32 requests", m.cfg_read(1, 0, agp + 4), 0x1F000001)
    expect("AGP: the last capability", m.cfg_byte(1, 0, agp + 1), 0)
    m.cfg_write(1, 0, agp + 8, 0x00000101)
    expect("AGP command: enabled at 1x", m.cfg_read(1, 0, agp + 8), 0x00000101)
    m.cfg_write(1, 0, 0x30, 0xFFFFFFFE)
    expect("ROM BAR: 64 KB", m.cfg_read(1, 0, 0x30), 0xFFFF0000)
    m.cfg_write(1, 0, 0x30, 0)

    # the CRTC's own ID registers, unlocked as S3's BIOS does it
    m.c.tool("write_port", port=0x3C2, bytes=[0x01])  # colour: the CRTC at 3D4h
    crtc(m, 0x38, 0x48)
    crtc(m, 0x39, 0xA5)
    expect("CR2D/CR2E: chip ID", (crtc(m, 0x2D), crtc(m, 0x2E)), (0x8A, 0x10))
    expect("CR30", crtc(m, 0x30), 0xE1)
    expect("CR36: 4 MB", crtc(m, 0x36), 0x3A)

    # the linear frame buffer through BAR0 (64 MB: frame buffer, then registers), in a 256-colour
    # mode as the card's BIOS would set it: all planes written, chain 4, no bit mask
    for port, regs in ((0x3C4, ((0x02, 0x0F), (0x04, 0x0E))),
                       (0x3CE, ((0x01, 0x00), (0x03, 0x00), (0x05, 0x40), (0x06, 0x05), (0x08, 0xFF)))):
        for reg, val in regs:
            m.c.tool("write_port", port=port, bytes=[reg])
            m.c.tool("write_port", port=port + 1, bytes=[val])
    m.cfg_write(1, 0, 0x10, 0xE0000000)
    m.cfg_write(1, 0, 0x04, 0x00000003)
    crtc(m, 0x58, crtc(m, 0x58) | 0x13)  # linear addressing, 4 MB window
    m.write(0xE0000000 + 0x200000, data[:256])
    if m.memory(0xE0000000 + 0x200000, 256) != data[:256]:
        problems.append("the linear frame buffer does not read back what was written")


def run_board(exe, bios, work, case, timeout_ms):
    name, board_name, card_name = case
    board, card = BOARDS[board_name], CARDS[card_name]
    model, table, cpu, slot = board[:4]
    gfx, rom, card_id = card
    data = os.path.join(work, name)
    shutil.rmtree(data, ignore_errors=True)
    roms = os.path.join(data, "roms")
    os.makedirs(os.path.dirname(os.path.join(roms, rom)), exist_ok=True)
    with open(os.path.join(roms, rom), "wb") as f:
        f.write(bytes(65536))
    cfg = os.path.join(data, f"{name}.cfg")
    write_config(cfg, model, table, cpu, slot, gfx, bios, roms.replace("\\", "/"))
    log = open(os.path.join(data, "stderr.txt"), "w")
    client = McpClient([exe, "--config", cfg, "--data-dir", data, "--mcp", "--mcp-paused"], log)
    problems = []
    try:
        client.start()
        client.tool("speed", multiplier="unlimited")
        ran, res = 0, None
        while ran < timeout_ms:
            client.tool("run_for", ms=500)
            ran += 500
            res = parse_results(client.tool("read_memory", address=RESULTS, length=72, format="hex"))
            if res["signature"] == b"MPCT" and res["status"]:
                break
        if not res or res["signature"] != b"MPCT" or not res["status"]:
            problems.append(f"the test BIOS did not finish in {timeout_ms} ms")
        else:
            m = Machine(client)
            pattern_data = check_agp(m, board, card_id, problems)
            {"v3": check_voodoo3, "gx2": check_virge_gx2}[card_name](m, pattern_data, problems)
    except (RuntimeError, OSError) as e:
        problems.append(str(e))
    finally:
        code = client.close()
        log.close()
    if code != 0:
        problems.append(f"MetaPC did not exit cleanly (exit code {code})")
    return problems


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("pcem")
    ap.add_argument("--bios", default=DEFAULT_BIOS)
    ap.add_argument("--work", help="folder for the machines' data (default: a temporary one)")
    ap.add_argument("--only", nargs="*", help="cases to run")
    ap.add_argument("--keep", action="store_true", help="keep the work folder")
    ap.add_argument("--timeout-ms", type=int, default=60000, help="emulated time the test BIOS gets")
    a = ap.parse_args()

    exe = os.path.abspath(a.pcem)
    bios = os.path.abspath(a.bios).replace("\\", "/")
    work = os.path.abspath(a.work) if a.work else tempfile.mkdtemp(prefix="metapc-agp-")
    os.makedirs(work, exist_ok=True)

    ok = True
    for case in CASES:
        if a.only and case[0] not in a.only:
            continue
        print(f"== {case[0]}: {CARDS[case[2]][0]} in the AGP slot of {BOARDS[case[1]][0]}", flush=True)
        problems = run_board(exe, bios, work, case, a.timeout_ms)
        for p in problems:
            print("   FAIL: " + p)
        if problems:
            ok = False
        else:
            print("   PASS")

    if not a.keep and not a.work and ok:
        shutil.rmtree(work, ignore_errors=True)
    else:
        print(f"machines' data in {work}")
    print("ALL PASSED" if ok else "FAILED")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())

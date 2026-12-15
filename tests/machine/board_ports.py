#!/usr/bin/env python3
"""The motherboard's ports and what is plugged into them, in whole machines.

Each machine boots the MetaPC test BIOS (no ROM). Then the test talks to
the ports as a driver would:

- serial-*: the serial mouse on the serial port the configuration plugs it
  into (mouse_port). A mouse driver raises RTS (MCR bit 1) and the mouse
  answers "M"; the other port hears nothing.
- parallel-*: each parallel port of the board keeps what is written to it.
- trw-*, multiio-*: a board of The Retro Web has the ports its table
  lists; the others come from a multi-I/O card, after the board's own.
- migrated-*: machines from before keep their joystick.
- gameport-*: the machine's game ports (the board's, the sound card's) and
  the one the joystick is plugged into (joystick_port), as the MCP status
  tells them: without a joystick on the host every game port reads FFh, so
  reading one tells nothing about where the joystick is.

  python tests/machine/board_ports.py build/dist/bin/pcem.exe
  python tests/machine/board_ports.py build/dist/bin/pcem.exe --only serial-mouse-port2 --keep

It drives MetaPC through the MCP server (see cplugin_machines.py)."""

import argparse
import os
import shutil
import sys
import tempfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from cplugin_machines import DEFAULT_BIOS, McpClient  # noqa: E402

AT386 = ("ami386dx", 0, 3, "cga", 4096)
ZENITH = ("zdsupers", 0, 0, "cga", 640)  # one serial port, at 3F8h
MS_MOUSE = "Microsoft 2-button mouse (serial)"


def write_config(path, board, bios, top=None, sections=None):
    model, table, cpu, gfx, mem = board
    keys = {"model": model, "cpu_manufacturer": table, "cpu": cpu, "fpu": "builtin", "cpu_use_dynarec": 0,
            "gfxcard": gfx, "sndcard": "none", "mem_size": mem, "hdd_controller": "none", "drive_sounds": 0,
            "disc_a": "", "disc_b": "", "custom_bios": bios, "custom_bios_model": model}
    keys.update(top or {})
    with open(path, "w") as f:
        for k, v in keys.items():
            f.write(f"{k} = {v}\n")
        for section, keys in (sections or {}).items():
            f.write(f"\n[{section}]\n" + "".join(f"{k} = {v}\n" for k, v in keys.items()))


class Machine:
    def __init__(self, client):
        self.c = client

    def out(self, port, val):
        self.c.tool("write_port", port=port, bytes=[val])

    def outl(self, port, val):
        self.c.tool("write_port", port=port, values=val, width=32)

    def inp(self, port, width=8):
        return int(self.c.tool("read_port", port=port, width=width).split(":")[1].split()[0], 16)

    def run(self, ms):
        self.c.tool("run_for", ms=ms)


def mouse_answer(m, base):
    """Raises RTS on the UART at base as a mouse driver does; what comes back, as text."""
    m.out(base + 3, 0x02)  # 7 data bits, DLAB off
    m.out(base + 4, 0x00)
    m.run(10)
    m.out(base + 4, 0x03)  # DTR and RTS
    m.run(50)
    got = ""
    for _ in range(8):
        lsr = m.inp(base + 5)
        if lsr == 0xFF or not lsr & 1:  # no UART there, or nothing received
            break
        got += chr(m.inp(base))
    return got


def serial_mouse(on, off):
    def check(m):
        problems = []
        got = mouse_answer(m, on)
        if got != "M":
            problems.append(f"the mouse at {on:03X}h answered {got!r}, not 'M'")
        got = mouse_answer(m, off)
        if got:
            problems.append(f"{off:03X}h answered {got!r}: the mouse is not there")
        return problems
    return check


def parallel(addrs, absent=()):
    def check(m):
        problems = []
        for i, a in enumerate(addrs):
            m.out(a, 0x50 + i)
        for i, a in enumerate(addrs):
            v = m.inp(a)
            if v != 0x50 + i:
                problems.append(f"{a:03X}h reads {v:02X}, not {0x50 + i:02X}")
        for a in absent:
            m.out(a, 0x5A)
            v = m.inp(a)
            if v != 0xFF:
                problems.append(f"{a:03X}h answers ({v:02X}): no port should be there")
        return problems
    return check


def gameports(expected):
    """The MCP status's "Game ports:" line, as gameport_description() writes it."""
    def check(m):
        status = m.c.tool("status")
        line = next((l for l in status.splitlines() if l.startswith("Game ports: ")), None)
        if line is None:
            return [f"the status has no game ports line:\n{status}"]
        got = line[len("Game ports: "):]
        return [] if got == expected else [f"game ports: {got!r}, not {expected!r}"]
    return check


def game_ports_now(m):
    return next(l for l in m.c.tool("status").splitlines() if l.startswith("Game ports: "))[len("Game ports: "):]


def es1371_gameport(m):
    """The AudioPCI's game port is the driver's to turn on (JYSTK_EN, bit 2 of the control register at 00h)
    and to place (JOY_ASEL, bits 25:24: 200h, 208h, 210h, 218h)."""
    from audio_inputs import es1371_pci
    io = es1371_pci(m)
    problems = []
    steps = [(None, "none"),  # off at power up; the FIC VA-503+ has no game port of its own
             (1 << 2, "sound at 200h (joystick)"),
             ((1 << 2) | (1 << 24), "sound at 208h (joystick)"),
             ((1 << 2) | (3 << 24), "sound at 218h (joystick)"),
             (0, "none")]
    for val, expected in steps:
        if val is not None:
            m.outl(io, val)
        got = game_ports_now(m)
        if got != expected:
            problems.append(f"control {val if val is None else hex(val)}: game ports {got!r}, not {expected!r}")
    m.out(io + 3, 0x02)  # the byte with JOY_ASEL alone, as a driver writing bytes does
    m.out(io, 0x04)
    got = game_ports_now(m)
    if got != "sound at 210h (joystick)":
        problems.append(f"byte writes: game ports {got!r}")
    return problems


def es1371_control_dword(m):
    """A 32-bit write to the AudioPCI's control register (00h) lands, as Windows drivers write it; it was
    once dropped. JOY_ASEL (bits 25:24) and the serial interface bits read back."""
    from audio_inputs import es1371_pci
    io = es1371_pci(m)
    problems = []
    for val in (0x03000000, 0x01000000, 0x00000000):
        m.outl(io, val)
        got = m.inp(io, 32)
        if got & 0x03000000 != val:
            problems.append(f"wrote {val:08X} to the control register, it reads {got:08X}")
    return problems


K6 = ("fic_va503p", 1, 7, "cga", 16384)
PS1 = ("ibmps1es", 0, 0, "cga", 1024)
PS2 = ("ibmps2_m30_286", 0, 0, "cga", 1024)
SB16 = {"sndcard": "sb16"}
ON_CARD = {"joystick_port": "sound"}

def trw(serial, parallel, gameport):
    """The section of a machine made from a board of The Retro Web, with the ports its table lists."""
    return {"The Retro Web": {"board": "A board", "model": "ami386dx", "serial_ports": serial,
                              "parallel_ports": parallel, "game_port": gameport}}


def all_of(*checks):
    def check(m):
        problems = []
        for c in checks:
            problems += c(m)
        return problems
    return check


def uart_absent(*bases):
    def check(m):
        return [f"a serial port answers at {b:03X}h" for b in bases if m.inp(b + 5) != 0xFF]
    return check


def uart_present(*bases):
    def check(m):
        return [f"no serial port at {b:03X}h" for b in bases if m.inp(b + 5) == 0xFF]
    return check


MULTIIO = {"multiio": 1}

# name, board, top keys, sections, check
CASES = [
    ("serial-mouse-port1", AT386, {"mouse": MS_MOUSE}, {}, serial_mouse(0x3F8, 0x2F8)),
    ("serial-mouse-port2", AT386, {"mouse": MS_MOUSE, "mouse_port": "serial2"}, {}, serial_mouse(0x2F8, 0x3F8)),
    ("serial-mouse-missing-port", ZENITH, {"mouse": MS_MOUSE, "mouse_port": "serial2"}, {},
     serial_mouse(0x3F8, 0x2F8)),
    ("parallel-2ports", AT386, {}, {}, parallel([0x378, 0x278], absent=[0x3BC])),
    # Game ports: most boards had none of their own; the Tandy 1000s and the PS/1s did.
    ("gameport-ps1", PS1, {}, {}, gameports("board at 201h (joystick)")),
    ("gameport-ps2", PS2, {}, {}, gameports("none")),
    ("gameport-sb16", AT386, {**SB16, **ON_CARD}, {}, gameports("sound at 200h (joystick)")),
    ("gameport-sb16-jumper-off", AT386, {**SB16, **ON_CARD}, {"Sound Blaster 16": {"gameport": 0}}, gameports("none")),
    ("gameport-sbpro", AT386, {"sndcard": "sbprov2", **ON_CARD}, {}, gameports("sound at 200h (joystick)")),
    ("gameport-sb1", AT386, {"sndcard": "sb", **ON_CARD}, {}, gameports("sound at 200h (joystick)")),
    ("gameport-gus", AT386, {"gus": 1, "joystick_port": "gus"}, {}, gameports("gus at 201h (joystick)")),
    ("gameport-sb16-gus", AT386, {**SB16, "gus": 1, "joystick_port": "gus"}, {},
     gameports("sound at 200h, gus at 201h (joystick)")),
    ("gameport-no-card", AT386, ON_CARD, {}, gameports("none")),
    ("es1371-control-dword", K6, {"sndcard": "es1371"}, {}, es1371_control_dword),
    ("gameport-es1371", K6, {"sndcard": "es1371", **ON_CARD}, {}, es1371_gameport),
    # Machines from before: the joystick was on the board's game port.
    ("migrated-joystick", AT386, {"mouse": MS_MOUSE}, {},
     all_of(gameports("io at 200h (joystick)"), serial_mouse(0x3F8, 0x2F8), parallel([0x378, 0x278]))),
    ("migrated-joystick-sb16", AT386, SB16, {}, gameports("sound at 200h (joystick)")),
    # Boards of The Retro Web: the ports their table lists, the others on a multi-I/O card.
    ("trw-no-ports", AT386, {"mouse": MS_MOUSE, "joystick_port": "board"}, trw(0, 0, 0),
     all_of(uart_absent(0x3F8, 0x2F8), parallel([], absent=[0x378, 0x278]), gameports("none"))),
    ("trw-ports-listed", AT386, {"mouse": MS_MOUSE, "joystick_port": "board"}, trw(1, 1, 0),
     all_of(serial_mouse(0x3F8, 0x2F8), uart_absent(0x2F8), parallel([0x378], absent=[0x278]), gameports("none"))),
    ("multiio-card", AT386, {"mouse": MS_MOUSE, "joystick_port": "io", **MULTIIO}, trw(0, 0, 0),
     all_of(serial_mouse(0x3F8, 0x2F8), uart_present(0x2F8), parallel([0x378], absent=[0x278]),
            gameports("io at 200h (joystick)"))),
    ("multiio-jumpers", AT386, {"joystick_port": "io", **MULTIIO},
     {**trw(0, 0, 0), "Multi-I/O card": {"serial1": 0, "parallel": 0x278, "gameport": 0}},
     all_of(uart_absent(0x3F8), uart_present(0x2F8), parallel([0x278], absent=[0x378]), gameports("none"))),
    ("multiio-after-board", AT386, {"joystick_port": "io", **MULTIIO},
     {**trw(1, 1, 0), "Multi-I/O card": {"serial1": 0x2F8, "serial2": 0, "parallel": 0x278}},
     all_of(uart_present(0x3F8, 0x2F8), parallel([0x378, 0x278]), gameports("io at 200h (joystick)"))),
]


def run_case(exe, bios, work, case):
    name, board, top, sections, check = case
    data = os.path.join(work, name)
    shutil.rmtree(data, ignore_errors=True)
    os.makedirs(data)
    cfg = os.path.join(data, f"{name}.cfg")
    write_config(cfg, board, bios, top, sections)
    log = open(os.path.join(data, "stderr.txt"), "w")
    client = McpClient([exe, "--config", cfg, "--data-dir", data, "--mcp", "--mcp-paused"], log)
    problems = []
    try:
        client.start()
        client.tool("speed", multiplier="unlimited")
        m = Machine(client)
        m.run(3000)  # the test BIOS
        problems += check(m)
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
    a = ap.parse_args()

    exe = os.path.abspath(a.pcem)
    bios = os.path.abspath(a.bios).replace("\\", "/")
    work = os.path.abspath(a.work) if a.work else tempfile.mkdtemp(prefix="metapc-ports-")
    os.makedirs(work, exist_ok=True)

    ok = True
    for case in CASES:
        if a.only and case[0] not in a.only:
            continue
        print(f"== {case[0]}", flush=True)
        problems = run_case(exe, bios, work, case)
        for p in problems:
            print("   FAIL: " + p)
        ok = ok and not problems
        if not problems:
            print("   PASS")
    if not a.keep and not a.work:
        shutil.rmtree(work, ignore_errors=True)
    print("ALL PASSED" if ok else "SOME FAILED")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())

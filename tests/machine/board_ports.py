#!/usr/bin/env python3
"""The motherboard's ports and what is plugged into them, in whole machines.

Each machine boots the MetaPC test BIOS (no ROM). Then the test talks to
the ports as a driver would:

- serial-*: the serial mouse on the serial port the configuration plugs it
  into (mouse_port). A mouse driver raises RTS (MCR bit 1) and the mouse
  answers "M"; the other port hears nothing.
- parallel-*: each parallel port of the board keeps what is written to it.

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
    with open(path, "w") as f:
        f.write(f"model = {model}\ncpu_manufacturer = {table}\ncpu = {cpu}\nfpu = builtin\n"
                f"cpu_use_dynarec = 0\ngfxcard = {gfx}\nsndcard = none\nmem_size = {mem}\n"
                f"hdd_controller = none\ndrive_sounds = 0\ndisc_a = \ndisc_b = \n"
                f"custom_bios = {bios}\ncustom_bios_model = {model}\n")
        for k, v in (top or {}).items():
            f.write(f"{k} = {v}\n")
        for section, keys in (sections or {}).items():
            f.write(f"\n[{section}]\n" + "".join(f"{k} = {v}\n" for k, v in keys.items()))


class Machine:
    def __init__(self, client):
        self.c = client

    def out(self, port, val):
        self.c.tool("write_port", port=port, bytes=[val])

    def inp(self, port):
        return int(self.c.tool("read_port", port=port).split(":")[1].split()[0], 16)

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


# name, board, top keys, sections, check
CASES = [
    ("serial-mouse-port1", AT386, {"mouse": MS_MOUSE}, {}, serial_mouse(0x3F8, 0x2F8)),
    ("serial-mouse-port2", AT386, {"mouse": MS_MOUSE, "mouse_port": "serial2"}, {}, serial_mouse(0x2F8, 0x3F8)),
    ("serial-mouse-missing-port", ZENITH, {"mouse": MS_MOUSE, "mouse_port": "serial2"}, {},
     serial_mouse(0x3F8, 0x2F8)),
    ("parallel-2ports", AT386, {}, {}, parallel([0x378, 0x278], absent=[0x3BC])),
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
        client.close()
        log.close()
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

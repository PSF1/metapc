#!/usr/bin/env python3
"""The MCP server's watch_ports and read_port_log, in whole machines.

Each case boots the MetaPC test BIOS (no ROM). Once it is done, a program
of the test's own runs (PROG_PTR / PROG_GO, see src/testbios/testbios.S):
three times round a loop, it writes known values to port 2F0h, 8, 16 and
(on a 386 or later) 32 bits wide, reads the port back, and writes to 2E0h,
which is not watched. The test watches 2F0h-2F3h and checks the log:

- every access, in order, with the CS:IP of its instruction, its direction,
  width and value; the 2E0h write left out;
- the MCP's own read_port of 2F0h left out;
- the numbers in a row and the emulated time going forward;
- on the 8088, whose bus is 8 bits wide, the 16-bit OUT is two 8-bit ones;
  on the others one 16-bit access, though no device answers it at all (a
  port without a 16-bit handler is written a byte at a time inside MetaPC,
  which must not show);
- with a log of 5, the first 5 kept and the rest counted as dropped;
- with the largest log, full, and all of it asked for at once: each answer
  is one a client takes, and the calls together give every access.

The loop runs three times so that the recompilers run it compiled, which
must give the same CS:IP as the interpreter.

  python tests/machine/port_watch.py build/dist/bin/pcem.exe
  python tests/machine/port_watch.py build/dist/bin/pcem.exe --only 486 --keep

It drives MetaPC through the MCP server (see cplugin_machines.py)."""

import argparse
import json
import os
import shutil
import struct
import sys
import tempfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from cplugin_machines import DEFAULT_BIOS, McpClient, XT, AT386, AT486, write_config, turn_off  # noqa: E402

PROG = 0x10000                     # where the program goes (1000:0000)
PROG_PTR, PROG_GO = 0x7F0, 0x7F4   # the test BIOS runs a program once done (testbios.S)
LOOPS = 3
MAX_LOG = 262144                   # MCP_PORTLOG_MAX_SIZE
MAX_ANSWER = 2 * 1024 * 1024       # bytes of one answer (issue #63)

# The program, and the accesses each round of its loop makes: (IP, direction, port, width, value).
# None as the value of an IN: whatever the port reads (read_port tells).
LOOP_START = 0x0003
PROGRAM_8086 = bytes([
    0xB9, LOOPS, 0x00,              # 0000 mov cx, LOOPS (run_case may write another count)
    0xBA, 0xF0, 0x02,               # 0003 mov dx, 2F0h
    0xB0, 0x11,                     # 0006 mov al, 11h
    0xEE,                           # 0008 out dx, al
    0xB0, 0x22,                     # 0009 mov al, 22h
    0xEE,                           # 000B out dx, al
    0xB8, 0x44, 0x33,               # 000C mov ax, 3344h
    0xEF,                           # 000F out dx, ax
    0xEC,                           # 0010 in al, dx
    0xBA, 0xE0, 0x02,               # 0011 mov dx, 2E0h
    0xEE,                           # 0014 out dx, al (not watched)
])
TAIL_386 = bytes([
    0xBA, 0xF0, 0x02,               # 0015 mov dx, 2F0h
    0x66, 0xB8, 0x78, 0x56, 0x34, 0x12,  # 0018 mov eax, 12345678h
    0x66, 0xEF,                     # 001E out dx, eax
])


def program(is386):
    body = PROGRAM_8086 + (TAIL_386 if is386 else b"")
    loop_at = len(body)
    rel = LOOP_START - (loop_at + 2)
    return body + bytes([0xE2, rel & 0xFF, 0xCB])  # loop LOOP_START; retf


def expected_round(bus8, is386):
    acc = [(0x0008, "out", 0x2F0, 8, 0x11), (0x000B, "out", 0x2F0, 8, 0x22)]
    if bus8:
        acc += [(0x000F, "out", 0x2F0, 8, 0x44), (0x000F, "out", 0x2F1, 8, 0x33)]
    else:
        acc += [(0x000F, "out", 0x2F0, 16, 0x3344)]
    acc += [(0x0010, "in", 0x2F0, 8, None)]
    if is386:
        acc += [(0x001E, "out", 0x2F0, 32, 0x12345678)]
    return acc


# name, board, CPU table, CPU index, FPU, dynarec box, 8-bit bus, 386 or later, plugin turned off, log size
CASES = [
    ("8088", XT, 0, 2, "builtin", 1, True, False, None, None),
    ("386", AT386, 0, 3, "387", 1, False, True, None, None),
    ("486", AT486, 0, 10, "builtin", 1, False, True, None, None),
    ("486-builtin", AT486, 0, 10, "builtin", 1, False, True, "486", None),
    ("486-nodynarec", AT486, 0, 10, "builtin", 0, False, True, None, None),
    ("386-small-log", AT386, 0, 3, "387", 1, False, True, None, 5),
    ("486-full-log", AT486, 0, 10, "builtin", 1, False, True, None, MAX_LOG),
]


def memory(client, addr, length):
    return bytes.fromhex(client.tool("read_memory", address=addr, length=length, format="hex"))


def run_case(exe, bios, work, case):
    name, board, table, cpu, fpu, dynarec, bus8, is386, off, log_size = case
    data = os.path.join(work, name)
    shutil.rmtree(data, ignore_errors=True)
    os.makedirs(data)
    cfg = os.path.join(data, f"{name}.cfg")
    write_config(cfg, board, table, cpu, fpu, bios, dynarec)
    if off:
        turn_off(data, off)
    log = open(os.path.join(data, "stderr.txt"), "w")
    client = McpClient([exe, "--config", cfg, "--data-dir", data, "--mcp", "--mcp-paused"], log)
    problems = []
    try:
        client.start()
        client.tool("speed", multiplier="unlimited")
        client.tool("run_for", ms=3000)  # the test BIOS
        loops = 0xFFFF if log_size == MAX_LOG else LOOPS
        code = bytearray(program(is386))
        code[1:3] = struct.pack("<H", loops)
        client.tool("write_memory", address=PROG, bytes=code.hex())
        args = {"ports": ["0x2F0-0x2F3"]}
        if log_size:
            args["log_size"] = log_size
        text = client.tool("watch_ports", **args)
        if not text.startswith("Watching: 02F0-02F3 in/out."):
            problems.append(f"watch_ports said {text!r}")
        reads = int(client.tool("read_port", port=0x2F0).split(":")[1], 16)  # not to be recorded
        client.tool("write_memory", address=PROG_PTR, bytes=struct.pack("<HHH", 0, PROG >> 4, 1).hex())
        for _ in range(100):
            client.tool("run_for", ms=100)
            if memory(client, PROG_GO, 2) == b"\x02\x00":
                break
        else:
            raise RuntimeError("the program did not return")
        want = expected_round(bus8, is386) * loops
        if log_size == MAX_LOG:
            got, found = read_all(client)
            problems += found
        else:
            got = json.loads(client.tool("read_port_log", format="json"))
        problems += check(got, want, reads, log_size)[:10]
        # The log is empty now, and stays so once nothing is watched.
        client.tool("unwatch_ports")
        again = json.loads(client.tool("read_port_log", format="json"))
        if again["accesses"] or again["dropped"] or again["watching"] != "none":
            problems.append(f"after a read and unwatch_ports: {again}")
    except (RuntimeError, OSError, ValueError) as e:
        problems.append(str(e))
    finally:
        code = client.close()
        log.close()
    if code != 0:
        problems.append(f"MetaPC did not exit cleanly (exit code {code})")
    return problems


def read_all(client):
    """The whole log, asking for all of it in each call: (the answers as one, problems)."""
    problems, accesses = [], []
    while True:
        text = client.tool("read_port_log", max=MAX_LOG, format="json")
        size = len(json.dumps(text))
        if size > MAX_ANSWER:
            problems.append(f"an answer of {size} bytes, more than {MAX_ANSWER}")
        got = json.loads(text)
        accesses += got["accesses"]
        if not got["left"] or not got["accesses"]:
            got["accesses"] = accesses
            return got, problems


def check(got, want, reads, log_size):
    problems = []
    acc = got["accesses"]
    kept = want[:log_size] if log_size else want
    dropped = len(want) - len(kept)
    if got["dropped"] != dropped or got["left"] != 0:
        problems.append(f"dropped {got['dropped']}, left {got['left']}: want {dropped} dropped, none left")
    if len(acc) != len(kept):
        problems.append(f"{len(acc)} accesses, want {len(kept)}")
    for i, (a, w) in enumerate(zip(acc, kept)):
        ip, direction, port, width, value = w
        if value is None:
            value = reads
        have = (a["cs"], a["ip"], a["dir"], a["port"], a["width"], a["value"])
        if have != (PROG >> 4, ip, direction, port, width, value):
            problems.append(f"access {i}: {a['cs']:04X}:{a['ip']:04X} {a['dir']} {a['port']:04X} {a['width']}-bit "
                            f"{a['value']:X}, want {PROG >> 4:04X}:{ip:04X} {direction} {port:04X} {width}-bit {value:X}")
    for prev, a in zip(acc, acc[1:]):
        if a["seq"] != prev["seq"] + 1 or a["time_us"] < prev["time_us"]:
            problems.append(f"out of order: #{prev['seq']} at {prev['time_us']} us, then #{a['seq']} at {a['time_us']} us")
            break
    if acc and not 0 < acc[-1]["time_us"] <= got["now_us"]:
        problems.append(f"the last access at {acc[-1]['time_us']} us, now {got['now_us']} us")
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
    work = os.path.abspath(a.work) if a.work else tempfile.mkdtemp(prefix="metapc-portwatch-")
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

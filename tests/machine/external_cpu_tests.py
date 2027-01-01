#!/usr/bin/env python3
"""Two CPU test programs of other people, run on MetaPC's CPUs. Optional: they
are not part of MetaPC, which has no copy of them, and no automatic test runs
them. Get them from their authors:

  corsac-cputest, by Hinoserm (MIT licence): compares the recompiler with the
    interpreter inside the machine. Its disk image, build/cputest.img:
    https://github.com/Hinoserm/corsac-cputest
  test386.asm, by barotto, from PCjs (GPL version 3): 386
    instructions and protected mode, as a BIOS. It is built with NASM, after
    setting OUT_PORT to 0xe9 in src/configuration.asm:
    https://github.com/barotto/test386.asm

  python tests/machine/external_cpu_tests.py build/dist/bin/pcem.exe --cputest cputest.img
  python tests/machine/external_cpu_tests.py build/dist/bin/pcem.exe --test386 test386.bin --only 386 486

Each machine is one of cplugin_machines.py: with corsac-cputest, those with
PCI (pentium, k6...) need the board's own BIOS to have a disk: --roms, MetaPC's ROM folder. A pass of
corsac-cputest takes many minutes. What each one wrote is in the work folder:
of test386.asm, ee.txt, to compare with its test386-EE-reference.txt.

One test of corsac-cputest (code16_limit) runs past the end of a code segment,
which MetaPC does not check, for speed: it would never end. Its copy of the
image in the work folder has that test's offsets replaced by others that do
nothing, if the image has them where the version of October 2026 does."""

import argparse
import array
import os
import re
import shutil
import sys
import tempfile
from concurrent.futures import ThreadPoolExecutor

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
from boot_disks import ANSWERS, BOCHS_BIOS, set_cmos  # noqa: E402
from cplugin_machines import DYNAREC_MACHINES, McpClient  # noqa: E402

# The disk: 31 cylinders, 16 heads, 63 sectors
CYLINDERS, HEADS, SECTORS = 31, 16, 63
LIMIT_TEST = 0x16490  # six entries of five bytes


def word_sum(data):
    return sum(array.array("H", bytes(data))) & 0xFFFF


def prepare_cputest(path, to):
    with open(path, "rb") as f:
        image = bytearray(f.read())
    at = LIMIT_TEST
    if image[at:at + 5] == bytes.fromhex("0201d10000") and image[at + 25:at + 30] == bytes.fromhex("020fa20000"):
        before = word_sum(image)  # which the boot sector checks
        for k in range(6):
            image[at + 5 * k:at + 5 * k + 5] = bytes.fromhex("0466cb9090")
        last = int.from_bytes(image[at + 28:at + 30], "little")
        image[at + 28:at + 30] = ((last + before - word_sum(image)) & 0xFFFF).to_bytes(2, "little")
    else:
        print("This cputest.img is another version: if it stops in code16_limit, that is why.")
    with open(to, "wb") as f:
        f.write(image)
        f.truncate(CYLINDERS * HEADS * SECTORS * 512)


def open_machine(exe, folder, machine, settings):
    _, board, table, cpu, _, fpu, _ = machine
    shutil.rmtree(folder, ignore_errors=True)
    os.makedirs(os.path.join(folder, "nvr"))
    s = {"model": board[0], "cpu_manufacturer": table, "cpu": cpu, "fpu": fpu, "cpu_use_dynarec": 1, "sndcard": "none",
         "drive_sounds": 0, "disc_a": "", "disc_b": "", "drive_a_type": 0, "drive_b_type": 0, "hdd_controller": "none",
         "custom_bios_model": board[0]}
    s.update(settings)
    config = os.path.join(folder, "test.cfg")
    with open(config, "w") as f:
        f.write("".join("%s = %s\n" % x for x in s.items()))
    log = open(os.path.join(folder, "stderr.txt"), "wb")
    return McpClient([exe, "--config", config, "--data-dir", folder, "--mcp", "--mcp-paused"], log), log


def cputest(exe, folder, machine, image, limit_ms, roms):
    own_bios = not machine[1][0].startswith("ami")
    if own_bios and not roms:
        return False, "this board needs --roms"
    disk = (folder + ".img").replace("\\", "/")
    prepare_cputest(image, disk)
    client, log = open_machine(exe, folder, machine, {
        "gfxcard": "vga" if own_bios else "vga_free", "drive_a_type": 5 if own_bios else 0, "mem_size": 16384, "hdd_controller": "ide", "hdc_sectors": SECTORS, "hdc_heads": HEADS,
        "hdc_cylinders": CYLINDERS, "hdc_fn": disk,
        "custom_bios": "" if own_bios else os.path.abspath(BOCHS_BIOS).replace("\\", "/")})
    if own_bios:
        with open(os.path.join(folder, "pcem.cfg"), "w") as f:
            f.write("[Paths]\nroms_paths = %s/\n" % os.path.abspath(roms).replace("\\", "/"))
    lines, screen, still, ran, done, started, keys = [], "", 0, 0, None, False, 0
    try:
        client.start()
        if not own_bios:
            for at, value in zip(range(0x1B, 0x24), (CYLINDERS, 0, HEADS, 0xFF, 0xFF, 0xC8, CYLINDERS, 0, SECTORS)):
                client.tool("write_cmos", offset=at, bytes=[value])
            # 16 MB
            for at, value in ((0x17, 0), (0x18, 0x3C), (0x19, 47), (0x30, 0), (0x31, 0x3C), (0x34, 0), (0x35, 0)):
                client.tool("write_cmos", offset=at, bytes=[value])
            set_cmos(client, 0, 15, True, None)
        client.tool("speed", multiplier="unlimited")
        while ran < limit_ms and still < 240 and not done:
            step = 250 if started else 1000
            client.tool("run_for", ms=step)
            ran += step
            now = client.tool("read_text_screen", force=True)
            still = still + 1 if now == screen else 0
            screen = now
            started = started or "CPUTEST" in screen
            if own_bios and not started and still >= 12:  # stopped at a message
                answers = [answer for text, answer in ANSWERS if text in screen]
                client.tool("send_keys", keys=answers[0] if answers else (["F1"], ["Escape"], ["Enter"])[keys % 3], hold_ms=150)
                keys += 1
                still = 0
            for row in (r.rstrip() for r in screen.splitlines()[1:]):
                if row and row not in lines[-60:]:
                    lines.append(row)
                if row.startswith("DONE"):
                    done = row
    except (RuntimeError, OSError) as e:
        lines.append(str(e))
    finally:
        client.close()
        log.close()
    with open(os.path.join(folder, "screen.txt"), "w", encoding="utf-8") as f:
        f.write("\n".join(lines) + "\n")
    os.remove(disk)
    return bool(done) and "PASS" in done, done or "it did not end: " + (lines[-1] if lines else "nothing on the screen")


def test386(exe, folder, machine, rom):
    client, log = open_machine(exe, folder, machine, {"gfxcard": "cga", "mem_size": 4096,
                                                      "custom_bios": os.path.abspath(rom).replace("\\", "/")})
    posts, out, idle, error = [], bytearray(), 0, ""
    try:
        client.start()
        client.tool("watch_ports", ports=["0x190", "0xe9"], direction="out", log_size=262144)
        client.tool("speed", multiplier="unlimited")
        while "FF" not in posts and idle < 20:
            client.tool("run_for", ms=20)
            idle += 1
            while True:
                found = re.findall(r" out (00E9|0190)\s+8-bit ([0-9A-F]{2})", client.tool("read_port_log", max=10000))
                for port, value in found:
                    idle = 0
                    if port == "0190":
                        posts.append(value)
                    else:
                        out.append(int(value, 16))
                if len(found) < 10000:
                    break
    except (RuntimeError, OSError) as e:
        error = str(e)
    finally:
        client.close()
        log.close()
    with open(os.path.join(folder, "ee.txt"), "wb") as f:
        f.write(out)
    return "FF" in posts, error or "POST codes %s" % " ".join(posts)


def main():
    sys.stdout.reconfigure(errors="replace")
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("exe")
    ap.add_argument("--cputest", help="cputest.img")
    ap.add_argument("--test386", help="test386.bin")
    ap.add_argument("--roms", help="MetaPC's ROM folder, for the boards with PCI")
    ap.add_argument("--only", nargs="*", default=["386", "486"], help="machines (default: 386 486)")
    ap.add_argument("--jobs", type=int, default=2)
    ap.add_argument("--timeout-ms", type=int, default=7200000, help="emulated time for corsac-cputest")
    ap.add_argument("--work", help="folder for the machines (default: a temporary one, kept)")
    a = ap.parse_args()
    if not a.cputest and not a.test386:
        ap.error("--cputest or --test386")
    exe, work = os.path.abspath(a.exe), os.path.abspath(a.work) if a.work else tempfile.mkdtemp(prefix="metapc-external-")
    os.makedirs(work, exist_ok=True)
    machines = [m for m in DYNAREC_MACHINES if m[0] in a.only]
    failed = 0
    with ThreadPoolExecutor(a.jobs) as pool:
        jobs = []
        for m in machines:
            if a.test386:
                jobs.append(("test386 " + m[0], pool.submit(test386, exe, os.path.join(work, "test386-" + m[0]), m, a.test386)))
            if a.cputest:
                jobs.append(("cputest " + m[0], pool.submit(cputest, exe, os.path.join(work, "cputest-" + m[0]), m, a.cputest,
                                                            a.timeout_ms, a.roms)))
        for name, job in jobs:
            good, text = job.result()
            failed += not good
            print("%s: %s, %s" % (name, "PASS" if good else "FAIL", text), flush=True)
    print("The machines' data is in %s" % work)
    return 1 if failed or not jobs else 0


if __name__ == "__main__":
    sys.exit(main())

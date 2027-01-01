#!/usr/bin/env python3
"""The floppy that writes down what a real CPU does (see README.md).

  python tests/chip/chip.py image chip.img
      makes the image: 1.44 MB, for a real floppy or a Gotek
  python tests/chip/chip.py metapc build/dist/bin/pcem.exe build/tests/test-386.exe [--work DIR] [--only NAME...]
      the test of all this: runs the floppy on MetaPC's own CPUs, where what it
      brings back has to be what test-386 gives on the same core"""

import argparse
import os
import shutil
import struct
import subprocess
import sys
import tempfile
from concurrent.futures import ThreadPoolExecutor

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, "..", "machine"))
PROGRAM = os.path.join(HERE, "chip.bin")
SIZE = 1474560
TRACKS = 6  # that the boot sector loads

# name, board, CPU table and number, FPU, for test-386: the CPU's and the FPU's names, and whether
# the floppy says that the PC hung in the integer tests the last time
MACHINES = (("486sx", "ami486", 0, 3, "none", "i486:i486SX/33", "none", False),
            ("486sx-hung", "ami486", 0, 3, "none", "i486:i486SX/33", "none", True),
            ("k6-2", "p55va", 1, 7, "builtin", "K6_S7:K6-2/300 AFR-66", "builtin", False))


def make_image(path):
    with open(PROGRAM, "rb") as f:
        program = f.read()
    if program[2:10] != b"METACHIP" or len(program) > TRACKS * 9216:
        raise SystemExit("chip.bin is not right: run make-chip.sh")
    with open(path, "wb") as f:
        f.write(program + bytes(SIZE - len(program)))


def run(exe, test386, work, machine):
    from cplugin_machines import McpClient

    name, board, table, cpu, fpu, model, model_fpu, hung = machine
    folder = os.path.join(work, name)
    shutil.rmtree(folder, ignore_errors=True)
    os.makedirs(os.path.join(folder, "nvr"))
    image = os.path.join(folder, "chip.img").replace("\\", "/")
    make_image(image)
    if hung:  # chip_status_t: "CHIP", the version, the next track, and group 1 started
        with open(image, "r+b") as f:
            f.seek(7 * 9216)
            f.write(struct.pack("<4sII4I4I", b"CHIP", 1, 8, 0, 0, 0, 0, 1, 8, 0, 0))
    bios = os.path.join(HERE, "..", "..", "bios", "bochs", "bochs-legacy-2.8-metapc.bin")
    settings = {"model": board, "cpu_manufacturer": table, "cpu": cpu, "fpu": fpu, "cpu_use_dynarec": 0, "gfxcard": "vga_free",
                "sndcard": "none", "mem_size": 8192, "hdd_controller": "none", "drive_sounds": 0, "disc_a": image, "disc_b": "",
                "drive_a_type": 5, "drive_b_type": 0, "custom_bios": os.path.abspath(bios).replace("\\", "/"),
                "custom_bios_model": board}
    config = os.path.join(folder, "chip.cfg")
    with open(config, "w") as f:
        f.write("".join("%s = %s\n" % s for s in settings.items()))
    screen = ""
    log = open(os.path.join(folder, "stderr.txt"), "wb")
    client = McpClient([exe, "--config", config, "--data-dir", folder, "--mcp", "--mcp-paused"], log)
    try:
        client.start()
        for at, value in {0x0E: 0, 0x0F: 0, 0x10: 0x40, 0x12: 0, 0x14: 1, 0x38: 0, 0x3D: 1}.items():
            client.tool("write_cmos", offset=at, bytes=[value])
        client.tool("write_cmos", fix_checksum=True)
        client.tool("speed", multiplier="unlimited")
        still, before = 0, ""
        while still < 15 and "ALL DONE" not in screen and "STOPPED" not in screen:
            client.tool("run_for", ms=2000)
            screen = client.tool("read_text_screen", force=True)
            still = still + 1 if screen == before else 0
            before = screen
    except (RuntimeError, OSError) as e:
        screen += "\n" + str(e)
    finally:
        client.close()
        log.close()
    problems = [] if "ALL DONE" in screen else ["it did not get to its end"]
    if hung != ("Integer: it did not end the last time" in screen):
        problems.append("the group that hung")
    text = screen
    commands = [["chip", image, "--core", "interp", "--manufacturer", str(table)]]
    if fpu != "none":
        commands += [["chip-x87", image, os.path.join(folder, "x87.txt")], 
                     ["x87", os.path.join(folder, "x87.txt"), "--core", "interp", "--known", os.path.join(HERE, "known-metapc.txt")]]
    for c in commands:
        r = subprocess.run([test386] + c + ["--cpu", model, "--fpu", model_fpu], capture_output=True, text=True, errors="replace")
        text += "\n$ test-386 %s\n%s%s" % (" ".join(c), r.stdout, r.stderr)
        if r.returncode:
            problems.append("test-386 %s: %d" % (c[0], r.returncode))
    with open(os.path.join(folder, "result.txt"), "w", encoding="utf-8") as f:
        f.write(text)
    return problems, text


def main():
    sys.stdout.reconfigure(errors="replace")
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="what", required=True)
    p = sub.add_parser("image")
    p.add_argument("file")
    p = sub.add_parser("metapc")
    p.add_argument("exe")
    p.add_argument("test386")
    p.add_argument("--work")
    p.add_argument("--only", nargs="*")
    a = ap.parse_args()
    if a.what == "image":
        make_image(a.file)
        print("%s made" % a.file)
        return 0
    work = os.path.abspath(a.work) if a.work else tempfile.mkdtemp(prefix="metapc-chip-")
    failed = 0
    with ThreadPoolExecutor(3) as pool:
        jobs = [(m[0], pool.submit(run, os.path.abspath(a.exe), os.path.abspath(a.test386), work, m))
                for m in MACHINES if not a.only or m[0] in a.only]
        for name, job in jobs:
            problems, text = job.result()
            print("%s: %s" % (name, "FAIL" if problems else "PASS"), flush=True)
            if problems:
                failed += 1
                print("   %s\n%s" % ("; ".join(problems), text[-6000:]), flush=True)
    if not failed and not a.work:
        shutil.rmtree(work, ignore_errors=True)
    print("%d FAILED, in %s" % (failed, work) if failed else "ALL PASSED")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())

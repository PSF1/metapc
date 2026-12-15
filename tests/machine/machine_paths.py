#!/usr/bin/env python3
"""The files of a machine in its configuration, in a whole machine.

A machine's configuration keeps its files (disks, floppies, CD image, BIOS
image, its own ROM folder, tape) relative to the data folder when they are
in it, so the data folder can be moved; a path written before that, to a
data folder that was moved since, is looked for where the file is now.

The machine boots the MetaPC test BIOS (no ROM) from its own folder in the
data folder, named by a relative path; floppy A: is named by an absolute
path to an old place of the data folder (Q:\\old\\.pcem or /old/.pcem). The
test checks that the machine starts, that A: holds the file where it is now,
and that the configuration saved (after a floppy goes into B:) names all of
them relative to the data folder.

  python tests/machine/machine_paths.py build/dist/bin/pcem.exe
  python tests/machine/machine_paths.py build/dist/bin/pcem.exe --work DIR

It drives MetaPC through the MCP server (see cplugin_machines.py)."""

import argparse
import os
import shutil
import sys
import tempfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from cplugin_machines import DEFAULT_BIOS, McpClient  # noqa: E402

FLOPPY_360K = 368640
OLD_DATA = "Q:/old place/.pcem" if os.name == "nt" else "/old place/.pcem"


def read_config(path):
    keys = {}
    with open(path) as f:
        for line in f:
            if line.startswith("["):
                break
            if "=" in line:
                k, v = line.split("=", 1)
                keys[k.strip()] = v.strip()
    return keys


def same_file(a, b):
    return os.path.normcase(os.path.normpath(a)) == os.path.normcase(os.path.normpath(b))


def run(exe, bios, data):
    own = os.path.join(data, "machines", "paths")
    os.makedirs(own)
    shutil.copy(bios, os.path.join(own, "bios.bin"))
    for name in ("a.img", "b.img"):
        with open(os.path.join(own, name), "wb") as f:
            f.write(bytes(FLOPPY_360K))
    cfg = os.path.join(data, "paths.cfg")
    keys = {"model": "ibmxt", "cpu_manufacturer": 0, "cpu": 0, "fpu": "none", "cpu_use_dynarec": 0,
            "gfxcard": "cga", "sndcard": "none", "mem_size": 640, "hdd_controller": "none", "drive_sounds": 0,
            "drive_a_type": 1, "drive_b_type": 1,
            "custom_bios": "machines/paths/bios.bin", "custom_bios_model": "ibmxt",
            "disc_a": OLD_DATA + "/machines/paths/a.img", "disc_b": ""}
    with open(cfg, "w") as f:
        for k, v in keys.items():
            f.write(f"{k} = {v}\n")

    problems = []
    log = open(os.path.join(data, "stderr.txt"), "w")
    client = McpClient([exe, "--config", cfg, "--data-dir", data, "--mcp", "--mcp-paused"], log)
    try:
        client.start()
        client.tool("speed", multiplier="unlimited")
        client.tool("run_for", ms=1000)
        media = client.tool("list_media")
        a = next((l[3:] for l in media.splitlines() if l.startswith("A: ")), "")
        if not same_file(a, os.path.join(own, "a.img")):
            problems.append(f"floppy A: is {a!r}, not the file where the data folder is now")
        client.tool("insert_floppy", drive="B", path=os.path.join(own, "b.img"))
    except (RuntimeError, OSError) as e:
        problems.append(str(e))
    finally:
        code = client.close()
        log.close()
    if code != 0:
        problems.append(f"MetaPC did not exit cleanly (exit code {code})")

    saved = read_config(cfg)
    want = {"custom_bios": "machines/paths/bios.bin", "disc_a": "machines/paths/a.img",
            "disc_b": "machines" + os.sep + "paths" + os.sep + "b.img"}
    for k, v in want.items():
        if saved.get(k, "").replace("\\", "/") != v.replace("\\", "/"):
            problems.append(f"saved {k} = {saved.get(k)!r}, expected {v!r}")
    return problems


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("pcem")
    ap.add_argument("--bios", default=DEFAULT_BIOS)
    ap.add_argument("--work", help="the machine's data folder (default: a temporary one)")
    ap.add_argument("--keep", action="store_true", help="keep the data folder")
    a = ap.parse_args()

    if a.work:
        data = os.path.abspath(a.work)
        shutil.rmtree(data, ignore_errors=True)
        os.makedirs(data)
    else:
        data = tempfile.mkdtemp(prefix="metapc-paths-")
    print("== machine-paths", flush=True)
    problems = run(os.path.abspath(a.pcem), os.path.abspath(a.bios), data)
    for p in problems:
        print("   FAIL: " + p)
    if a.keep or a.work:
        print("   data folder: " + data)
    else:
        shutil.rmtree(data, ignore_errors=True)
    print("ALL PASSED" if not problems else "SOME FAILED")
    return 0 if not problems else 1


if __name__ == "__main__":
    sys.exit(main())

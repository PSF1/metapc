#!/usr/bin/env python3
"""A machine whose BIOS, or whose video card's BIOS, is not there.

MetaPC must say which one is missing, start the machine with another
motherboard or video card for that session, leave the machine's configuration
as it was, and exit with 0. (Driven by an MCP client it does not ask: the
question is written to the standard error, and the answer is to start.)

The only ROM in the data folder is the MetaPC test BIOS, as the AMI 486 clone's
(the other motherboard there is to start with). With no ROM at all, MetaPC must
say so and exit.

  python tests/machine/missing_roms.py build/dist/bin/pcem.exe
  python tests/machine/missing_roms.py build/dist/bin/pcem.exe --work DIR

It drives MetaPC through the MCP server (see cplugin_machines.py)."""

import argparse
import os
import shutil
import sys
import tempfile
from concurrent.futures import ThreadPoolExecutor

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from cplugin_machines import DEFAULT_BIOS, McpClient  # noqa: E402

BIOS = os.path.abspath(DEFAULT_BIOS).replace("\\", "/")
# name, settings, what MetaPC must say, the setting that must stay (None: no ROM at all, MetaPC exits)
CASES = (("motherboard", "model = ami386dx\ngfxcard = cga\n",
          "The BIOS of this machine's motherboard (", "model = ami386dx"),
         ("video card", f"model = ami386dx\ncustom_bios = {BIOS}\ncustom_bios_model = ami386dx\ngfxcard = et4000ax\n",
          "The BIOS of this machine's video card (", "gfxcard = et4000ax"),
         ("both", "model = ami386dx\ngfxcard = et4000ax\n",
          "The BIOS of this machine's video card (", "model = ami386dx"),
         ("no ROMs", "model = ami386dx\ngfxcard = cga\n", "No ROMs present!", None))


def run(exe, work, case):
    name, settings, message, kept = case
    data = os.path.join(work, name.replace(" ", "-"))
    os.makedirs(data)
    cfg = os.path.join(data, "missing.cfg")
    with open(cfg, "w") as f:
        f.write(settings + "cpu_manufacturer = 0\ncpu = 3\nfpu = none\nsndcard = none\nmem_size = 4096\n"
                "hdd_controller = none\ndrive_sounds = 0\ndisc_a = \ndisc_b = \n")
    with open(cfg, "rb") as f:
        before = f.read()
    if kept:
        os.makedirs(os.path.join(data, "roms", "ami486"))
        shutil.copy(BIOS, os.path.join(data, "roms", "ami486", "ami486.bin"))
    problems = []
    log_path = os.path.join(data, "stderr.txt")
    with open(log_path, "wb") as log:
        client = McpClient([exe, "--config", cfg, "--data-dir", data, "--mcp", "--mcp-paused"], log)
        try:
            client.start()
            client.tool("run_for", ms=500)
            client.tool("read_registers")
            if not kept:
                problems.append("the machine started")
        except (RuntimeError, OSError) as e:
            if kept or "exited (code 0)" not in str(e):
                problems.append(str(e))
        finally:
            code = client.close()
    if code != 0:
        problems.append(f"MetaPC did not exit cleanly (exit code {code})")
    with open(log_path, encoding="utf-8", errors="replace") as f:
        said = f.read()
    if message not in said:
        problems.append(f"MetaPC did not say {message!r}...; it said: {said[-600:]!r}")
    with open(cfg, "rb") as f:
        after = f.read()
    if after != before:
        problems.append(f"the machine's configuration changed ({kept!r} {'kept' if (kept or '').encode() in after else 'lost'})")
    return name, problems


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("pcem")
    ap.add_argument("--work", help="folder for the machines (default: a temporary one, deleted if all passes)")
    a = ap.parse_args()
    if a.work:
        work = os.path.abspath(a.work)
        shutil.rmtree(work, ignore_errors=True)
        os.makedirs(work)
    else:
        work = tempfile.mkdtemp(prefix="metapc-missing-")
    failed = 0
    with ThreadPoolExecutor(2) as pool:
        for name, problems in pool.map(lambda case: run(os.path.abspath(a.pcem), work, case), CASES):
            print(f"{name}: {'FAIL' if problems else 'PASS'}", flush=True)
            for p in problems:
                print("   " + p)
            failed += bool(problems)
    if failed:
        print(f"{failed} of {len(CASES)} FAILED; the machines' data in {work}")
        return 1
    if not a.work:
        shutil.rmtree(work, ignore_errors=True)
    print("ALL PASSED")
    return 0


if __name__ == "__main__":
    sys.exit(main())

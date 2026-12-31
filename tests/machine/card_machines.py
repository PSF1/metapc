#!/usr/bin/env python3
"""The C card plugins (plugins/card) in whole machines, with no ROM.

Each case boots a machine with one card on the MetaPC test BIOS (src/testbios)
through the MCP server, twice at once: on the card's plugin, and on MetaPC's
built-in C code (the plugin turned off by a copy of its plugin.ini with
enabled = 0 in the machine's own data folder). The log must say that the card
runs on the plugin, and only in the first run. Then, with the machine paused,
the test programs the card through its ports, as software does, and lets time
go by: the values it reads and the sound the machine sends to its speakers must
be the same on both, sample for sample, and what is known of the card is checked
outright (how software finds it, the pitch and the side of a tone). The machine
is then reset (a power cycle, which closes the card and starts it again) and
all of it is done again.

A third run has a copy of the plugin that does not compile: the card must work on
its built-in code, and the log say why.

  python tests/machine/card_machines.py build/dist/bin/pcem.exe
  python tests/machine/card_machines.py build/dist/bin/pcem.exe --only cms --keep
  python tests/machine/card_machines.py build/dist/bin/pcem.exe --plugin DIR

--plugin DIR runs a copy of a card plugin (a folder named as its folder in
plugins/card) in place of the installed one, such as one changed on purpose, to
see that the test finds the change.

PCEM_EXE must find its C plugins and their SDK (an installed MetaPC). It drives
MetaPC through the MCP server (see cplugin_machines.py). Exit status 0 when every
case passed."""

import argparse
import os
import random
import shutil
import sys
import tempfile
import threading

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from audio_inputs import Machine, analyse  # noqa: E402
from cplugin_machines import DEFAULT_BIOS, RESULTS, McpClient, parse_results  # noqa: E402


def cms_regs(m, chip, *regs):
    """Registers of one of the Game Blaster's two chips: (number, value)..."""
    for reg, val in regs:
        m.out(0x221 + 2 * chip, reg)
        m.out(0x220 + 2 * chip, val)


def cms_session(m, seen, problems):
    """What a program does with the card: seen gets every value read and every sample played."""
    def expect(what, got, want):
        seen.append((what, got))
        if got != want:
            problems.append(f"{what}: {got}, not {want}")

    # how software finds it: 224h reads 7Fh, and 22Ah gives back what 226h was given
    expect("port 224h", m.inp(0x224), 0x7F)
    for v in (0x00, 0x55, 0xAA, 0xC6):
        m.out(0x226, v)
        expect(f"port 22Ah after {v:02X}h", m.inp(0x22A), v)

    def play(what, ms):
        m.run(ms)
        left, right = m.sound(ms)
        seen.append((what, (tuple(left), tuple(right))))
        return left, right

    for chip in (0, 1):
        for r in range(0x20):
            cms_regs(m, chip, (r, 0))
    left, right = play("silence", 50)
    if any(left[-1000:]) or any(right[-1000:]):
        problems.append("the card is not silent with its chips off")
    for chip, side, volume in [(0, "left", 0x0F), (0, "right", 0xF0), (1, "left", 0x0F), (1, "right", 0xF0)]:
        # 7159090 Hz / 512 << octave 4 over (511 - 2): 439 Hz
        cms_regs(m, chip, (0x00, volume), (0x08, 2), (0x10, 0x04), (0x14, 0x01), (0x1C, 0x01))
        m.run(100)  # what played before is still in the buffer being filled
        sound = dict(zip(("left", "right"), play(f"chip {chip + 1}, a tone on the {side}", 200)))
        # the card's output goes from 0 to its volume; 8-bit samples for analyse()
        amp, freq = analyse([v / 8 for v in sound.pop(side)], 48000)
        if amp * 8 < 500 or abs(freq - 439) > 5:
            problems.append(f"chip {chip + 1}, {side}: a wave of {amp * 8:.0f} at {freq:.0f} Hz, not one of 675 at 439 Hz")
        (other, quiet), = sound.items()
        if max(quiet) - min(quiet) > 8:
            problems.append(f"chip {chip + 1}: a tone on the {side} is heard on the {other}")
        cms_regs(m, chip, (0x14, 0), (0x1C, 0))
    # anything a program may write, on both chips
    rng = random.Random(60)
    for chip in (0, 1):
        cms_regs(m, chip, (0x1C, 1), *((v, rng.randrange(256)) for v in range(6)))
    for step in range(40):
        for _ in range(6):
            chip = rng.randrange(2)
            cms_regs(m, chip, (rng.choice([0, 1, 2, 3, 4, 5, 8, 9, 10, 11, 12, 13, 16, 17, 18, 20, 21, 22]),
                               rng.randrange(256)))
            seen.append((f"step {step}, index of chip {chip + 1}", m.inp(0x221 + 2 * chip)))
        play(f"step {step}", 20)


# name, its plugin's folder, the card in the log, board, the configuration's keys, what a program does with it
CASES = [dict(name="cms", plugin="cms", board=("ibmxt", 0, 2, "cga", 640), config={"gameblaster": 1},
              session=cms_session)]


def write_config(path, c, bios):
    model, table, cpu, gfx, mem = c["board"]
    keys = {"model": model, "cpu_manufacturer": table, "cpu": cpu, "fpu": "none", "cpu_use_dynarec": 0,
            "gfxcard": gfx, "sndcard": "none", "mem_size": mem, "hdd_controller": "none", "drive_sounds": 0,
            "disc_a": "", "disc_b": "", "custom_bios": bios, "custom_bios_model": model, **c["config"]}
    with open(path, "w") as f:
        for k, v in keys.items():
            f.write(f"{k} = {v}\n")


def wait_bios(m, timeout_ms):
    # the results of the boot before are gone first
    m.c.tool("write_memory", address=RESULTS, bytes=[0] * 8)
    for _ in range(timeout_ms // 500):
        m.run(500)
        res = parse_results(m.c.tool("read_memory", address=RESULTS, length=72, format="hex"))
        if res["signature"] == b"MPCT" and res["status"]:
            if res["status"] != 1:
                raise RuntimeError(f"the test BIOS found {res['failures']} failure(s)")
            return
    raise RuntimeError(f"the test BIOS did not finish in {timeout_ms} ms")


def run_one(exe, bios, work, c, how, timeout_ms, plugin_dir):
    """One machine, how: "plugin", "builtin" or "broken". Returns what it saw and the problems."""
    run = f"{c['name']}-{how}"
    data = os.path.join(work, run)
    shutil.rmtree(data, ignore_errors=True)
    own = os.path.join(data, "plugins", "c", c["plugin"])
    if how == "plugin":
        os.makedirs(data)
        if plugin_dir and os.path.basename(os.path.normpath(plugin_dir)) == c["plugin"]:
            shutil.copytree(plugin_dir, own)
    else:
        os.makedirs(own)
        with open(os.path.join(own, "plugin.ini"), "w") as f:
            f.write(f"# Written by the test.\nname = {c['plugin']}\nkind = card\napi = 5\nimplements = {c['name']}\n"
                    f"enabled = {int(how == 'broken')}\n")
        with open(os.path.join(own, "card.c"), "w") as f:
            f.write("this is not C\n")
    cfg = os.path.join(data, f"{run}.cfg")
    write_config(cfg, c, bios)
    log = open(os.path.join(data, "stderr.txt"), "w")
    client = McpClient([exe, "--config", cfg, "--data-dir", data, "--mcp", "--mcp-paused"], log)
    m = Machine(client)
    seen, problems = [], []
    try:
        client.start()
        client.tool("speed", multiplier="unlimited")
        for boot in ("first start", "after a reset"):
            wait_bios(m, timeout_ms)
            this_boot = []
            c["session"](m, this_boot, problems)
            seen += [(f"{boot}, {what}", v) for what, v in this_boot]
            if boot == "first start":
                client.tool("reset", kind="hard")
    except (RuntimeError, OSError) as e:
        problems.append(str(e))
    finally:
        code = client.close()
        log.close()
    if code != 0:
        problems.append(f"MetaPC did not exit cleanly (exit code {code})")
    path = os.path.join(data, "logs", f"{run}.log")
    text = open(path, errors="replace").read() if os.path.exists(path) else ""
    ran = text.count(f"Card {c['name']} runs on C plugin {c['plugin']}\n")
    dropped = f"C card plugin {c['plugin']} could not be loaded (see above), card {c['name']} runs on its built-in C code\n" in text
    # each start of the machine starts the card again: at least the first and the one after the reset
    if (how == "plugin") != (ran >= 2) or (how != "plugin" and ran):
        problems.append(f"the log says the card ran on its plugin {ran} times (see {path})")
    if dropped != (how == "broken"):
        problems.append(f"the log {'says' if dropped else 'does not say'} that the plugin could not be loaded (see {path})")
    return seen, problems


def brief(v):
    return f"{len(v[0])} samples" if isinstance(v, tuple) else f"{v:02X}h"


def compare(a, b, name_a, name_b):
    if len(a) != len(b):
        return [f"{len(a)} things seen on the {name_a}, {len(b)} on the {name_b}"]
    problems = []
    for (what, x), (_, y) in zip(a, b):
        if x == y:
            continue
        if isinstance(x, tuple):
            n = next((i for i, (p, q) in enumerate(zip(zip(*x), zip(*y))) if p != q), None)
            detail = (f"sample {n}: {name_a} {x[0][n]}, {x[1][n]}; {name_b} {y[0][n]}, {y[1][n]}" if n is not None
                      else f"{brief(x)} against {brief(y)}")
        else:
            detail = f"{name_a} {brief(x)}, {name_b} {brief(y)}"
        problems.append(f"{what}: {detail}")
    return problems[:10] + ([f"... and {len(problems) - 10} more differences"] if len(problems) > 10 else [])


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("pcem")
    ap.add_argument("--bios", default=DEFAULT_BIOS)
    ap.add_argument("--work", help="folder for the machines' data (default: a temporary one)")
    ap.add_argument("--only", nargs="*", help="cases to run")
    ap.add_argument("--keep", action="store_true", help="keep the work folder")
    ap.add_argument("--plugin", help="a copy of a card plugin (a folder named as in plugins/card) to run in place of the"
                    " installed one")
    ap.add_argument("--timeout-ms", type=int, default=60000, help="emulated time each boot gets")
    a = ap.parse_args()

    exe = os.path.abspath(a.pcem)
    bios = os.path.abspath(a.bios).replace("\\", "/")
    work = os.path.abspath(a.work) if a.work else tempfile.mkdtemp(prefix="metapc-cards-")
    os.makedirs(work, exist_ok=True)
    names = [c["name"] for c in CASES]
    unknown = set(a.only or []) - set(names)
    if unknown:
        ap.error(f"unknown cases {sorted(unknown)}; there are {names}")

    ok = True
    for c in CASES:
        if a.only and c["name"] not in a.only:
            continue
        print(f"== {c['name']}: {c['board'][0]}, plugin {c['plugin']}", flush=True)
        runs = {}
        threads = [threading.Thread(target=lambda how: runs.__setitem__(how, run_one(exe, bios, work, c, how, a.timeout_ms,
                                                                                     a.plugin)), args=(how,))
                   for how in ("plugin", "builtin", "broken")]
        for t in threads:
            t.start()
        for t in threads:
            t.join()
        problems = [f"{how}: {p}" for how, (_, ps) in runs.items() for p in ps]
        problems += compare(runs["plugin"][0], runs["builtin"][0], "plugin", "built-in code")
        problems += compare(runs["broken"][0], runs["builtin"][0], "machine with the broken plugin", "built-in code")
        samples = sum(len(v[0]) for _, v in runs["plugin"][0] if isinstance(v, tuple))
        print(f"   {len(runs['plugin'][0])} things compared, {samples} samples of sound among them")
        for p in problems:
            print("   FAIL: " + p)
        if problems:
            ok = False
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

#!/usr/bin/env python3
"""Runs the ROM probe (--probe-roms) on every machine and checks it against the real ROM files.

For each machine it writes a one-line configuration (model = <name>) and runs
    pcem --config <cfg> --probe-roms <out>
which reports the ROM files the machine needs without having them. Where the machine's ROMs
are installed, it also runs
    pcem --config <cfg> --list-roms <out>
which lists the files the machine really opens, and checks that:
  - every file the machine really opens is one the probe found (MISSED otherwise);
  - one of the probe's variants is what the machine really loaded (NO-VARIANT otherwise);
  - the probe's sizes match the real files (SIZE notes, not failures: some loaders read
    past the end of a shorter file).

Usage (from the repository root):
    python tools/rom_probe/probe_all.py [--exe build/dist/bin/pcem.exe] [--out DIR] [--jobs N] [model ...]
The probe results and report.txt go to DIR (default: build/rom_probe). Exit code 1 if a probe
failed or a check did not pass.
"""
import argparse
import concurrent.futures
import os
import re
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
MODEL_RE = re.compile(r'MODEL\s+(\w+)\s*=\s*\{\s*"((?:[^"\\]|\\.)*)"\s*,\s*(\w+)\s*,\s*"([^"]+)"', re.S)
ADD_RE = re.compile(r"pcem_add_model\s*\(\s*&\s*(\w+)\s*\)")


def machines():
    """(internal name, display name) of every built-in machine, in the order they are added."""
    defs = {}
    order = []
    for path in sorted((ROOT / "src").rglob("*.c")):
        text = path.read_text(encoding="utf-8", errors="replace")
        for m in MODEL_RE.finditer(text):
            defs[m.group(1)] = (m.group(4), m.group(2))
        order += ADD_RE.findall(text)
    seen = set()
    out = []
    for var in order:
        if var in defs and defs[var][0] not in seen:
            seen.add(defs[var][0])
            out.append(defs[var])
    return out


def parse_probe(path):
    p = {"common": set(), "variants": [], "devices": [], "gfx": "card"}
    for line in path.read_text(encoding="utf-8", errors="replace").splitlines():
        f = line.split("\t")
        if not f:
            continue
        if f[0] == "gfx":
            p["gfx"] = f[1]
        elif f[0] == "common":
            p["common"].add(f[1])
        elif f[0] == "variant":
            p["variants"].append({"biosmask": int(f[2], 16), "files": {}})
        elif f[0] == "file":
            n, name, size, role, first, last, need = int(f[1]), f[2], int(f[3]), f[4], f[5], f[6], f[7]
            p["variants"][n]["files"][name] = {"bytes": size, "role": role, "first": first, "last": last,
                                               "optional": need == "optional"}
        elif f[0] == "device":
            p["devices"].append({"name": f[1], "bytes": int(f[2]), "role": f[3], "address": f[4]})
    return p


def parse_list(path):
    files = {}
    for line in path.read_text(encoding="utf-8", errors="replace").splitlines():
        if "\t" in line:
            name, real = line.split("\t", 1)
            files[name.replace("\\", "/")] = real
    return files


def run(exe, args, timeout):
    try:
        r = subprocess.run([str(exe)] + args, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, timeout=timeout)
        return r.returncode
    except subprocess.TimeoutExpired:
        return "timeout"


def check_machine(exe, out_dir, name, timeout):
    cfg = out_dir / f"probe-{name}.cfg"
    probe_out = out_dir / f"{name}.probe"
    list_out = out_dir / f"{name}.list"
    rc = run(exe, ["--config", str(cfg), "--probe-roms", str(probe_out)], timeout)
    if rc != 0 or not probe_out.exists():
        return name, ["FAILED probe (exit %s)" % rc], [], None
    probe = parse_probe(probe_out)
    problems, notes = [], []
    if not probe["variants"]:
        problems.append("NO-VARIANT the probe found no set of files the BIOS loader accepts")

    # The real files, with the same video setup as the probe.
    cfg_real = out_dir / f"real-{name}.cfg"
    cfg_real.write_text(f"model = {name}\n" + ("gfxcard = builtin\n" if probe["gfx"] == "builtin" else ""))
    rc = run(exe, ["--config", str(cfg_real), "--list-roms", str(list_out)], timeout)
    if rc != 0 or not list_out.exists():
        notes.append("list-roms failed (exit %s)" % rc)
        return name, problems, notes, probe
    real = parse_list(list_out)
    universe = set(probe["common"]) | {d["name"] for d in probe["devices"]}
    for v in probe["variants"]:
        universe |= set(v["files"])
    # The flash state a machine saved (flash.bin) is not one of its ROMs: the probe leaves it out.
    own = {n: p for n, p in real.items() if n not in probe["common"] and not n.endswith("flash.bin")}
    if not own:
        notes.append("ROMs not installed: probe not checked against real files")
        return name, problems, notes, probe
    for n in sorted(own):
        if n not in universe:
            problems.append(f"MISSED {n} (opened by the machine, not found by the probe)")
    matched = [i for i, v in enumerate(probe["variants"])
               if all(f in real or v["files"][f]["optional"] for f in v["files"])]
    if not matched:
        problems.append("NO-VARIANT none of the probe's variants matches the files the machine loaded: "
                        + ", ".join(sorted(own)))
    else:
        notes.append(f"loaded variant {matched[0]}")
    sizes = {}
    for v in probe["variants"]:
        for f, info in v["files"].items():
            sizes[f] = max(sizes.get(f, -1), info["bytes"])
    for d in probe["devices"]:
        sizes[d["name"]] = max(sizes.get(d["name"], -1), d["bytes"])
    for n, path in sorted(own.items()):
        if n in sizes and sizes[n] >= 0:
            try:
                size = os.path.getsize(path)
            except OSError:
                continue
            if size != sizes[n]:
                notes.append(f"SIZE {n}: file {size}, loader reads {sizes[n]}")
    return name, problems, notes, probe


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--exe", default=str(ROOT / "build/dist/bin/pcem.exe"))
    ap.add_argument("--out", default=str(ROOT / "build/rom_probe"))
    ap.add_argument("--jobs", type=int, default=max(1, (os.cpu_count() or 2) // 2))
    ap.add_argument("--timeout", type=int, default=120)
    ap.add_argument("models", nargs="*")
    args = ap.parse_args()

    exe = Path(args.exe).resolve()
    out_dir = Path(args.out).resolve()
    out_dir.mkdir(parents=True, exist_ok=True)
    todo = machines()
    if args.models:
        todo = [m for m in todo if m[0] in args.models]
    for name, _ in todo:
        (out_dir / f"probe-{name}.cfg").write_text(f"model = {name}\n")

    results = {}
    with concurrent.futures.ThreadPoolExecutor(args.jobs) as pool:
        futures = [pool.submit(check_machine, exe, out_dir, name, args.timeout) for name, _ in todo]
        for fut in concurrent.futures.as_completed(futures):
            name, problems, notes, probe = fut.result()
            results[name] = (problems, notes, probe)
            print(("FAIL " if problems else "ok   ") + name, flush=True)

    lines = []
    failed = 0
    for name, title in todo:
        problems, notes, probe = results[name]
        failed += bool(problems)
        lines.append(f"{'FAIL' if problems else 'ok'}  {name}  ({title})")
        for p in problems:
            lines.append(f"      {p}")
        for n in notes:
            lines.append(f"      - {n}")
        if probe:
            for i, v in enumerate(probe["variants"]):
                lines.append(f"      variant {i} (BIOS area {v['biosmask'] + 1:#x} bytes):")
                for f, info in v["files"].items():
                    where = f" at {info['first']}-{info['last']}" if info["first"] != "-" else ""
                    lines.append(f"        {f}  {info['bytes']} bytes  {info['role']}{where}"
                                 + ("  optional" if info["optional"] else ""))
            for d in probe["devices"]:
                lines.append(f"      device {d['name']}  {d['bytes']} bytes  {d['role']}  at {d['address']}")
    summary = f"{len(todo)} machines, {failed} with problems"
    (out_dir / "report.txt").write_text(summary + "\n\n" + "\n".join(lines) + "\n", encoding="utf-8")
    print(summary)
    print(f"Report: {out_dir / 'report.txt'}")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())

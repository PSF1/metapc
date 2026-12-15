#!/usr/bin/env python3
"""MetaPC's test coverage per area, from gcovr's JSON summary (tools/coverage.sh).

  python tools/coverage_areas.py SUMMARY.json [--badge BADGE.json]

Prints a Markdown table: lines, functions and branches each area's tests
run. The user interface (wx-ui, sdl2) is reported apart and left out of the
total, since hardly any test reaches it (issue #7). With --badge, the total
of lines is also written as a shields.io endpoint badge (the README's).

Copyright (C) 2026 Pedro A. Pelaez
Licensed under the GNU General Public License, version 2 (see COPYING).
"""
import argparse
import json
import sys

# area, the directories under src/ (and under includes/*/) that belong to it
AREAS = [
    ("CPU cores", ["cpu"]),
    ("Dynarec (generator)", ["codegen"]),
    ("Chipsets and machines", ["models"]),
    ("Memory, I/O, timers", ["memory", "bus", "io.c", "timer.c", "mcr.c", "ppi.c", "rtc.c", "rtc_tc8521.c",
                             "pc.c", "thread.c", "thread-pthread.c", "post_card.c", "flash"]),
    ("Devices (keyboard, mouse, ports, tape)", ["devices", "keyboard", "mouse", "lpt", "joystick", "pzx.c"]),
    ("Video", ["video"]),
    ("Sound", ["sound", "dosbox"]),
    ("Floppy and hard disk, CD", ["floppy", "disc", "fdi2raw.c", "hdd", "ide", "mfm", "scsi", "cdrom"]),
    ("Networking", ["networking"]),
    ("Plugin API, C plugins loader", ["plugin-api", "cplugin"]),
    ("MCP server", ["mcp"]),
]
UI = ("User interface (not in the total)", ["wx-ui", "sdl2"])
KEYS = [("line", "Lines"), ("function", "Functions"), ("branch", "Branches")]


def area_of(path):
    parts = path.replace("\\", "/").split("/")
    if parts[0] == "src" and len(parts) > 1:
        key = parts[1]
    elif parts[0] == "includes" and len(parts) > 2:
        # includes/private/cpu/x.h, includes/public/pcem/x.h
        key = parts[2]
    else:
        key = None
    for name, dirs in AREAS + [UI]:
        if key in dirs:
            return name
    return "Other"


def pct(covered, total):
    return f"{100.0 * covered / total:5.1f}% ({covered}/{total})" if total else "-"


def badge_color(percent):
    for limit, color in ((80, "brightgreen"), (60, "green"), (40, "yellow"), (20, "orange")):
        if percent >= limit:
            return color
    return "red"


def write_badge(path, covered, total):
    percent = 100.0 * covered / total if total else 0.0
    with open(path, "w", encoding="utf-8") as f:
        json.dump({"schemaVersion": 1, "label": "coverage", "message": f"{percent:.1f}%",
                   "color": badge_color(percent), "cacheSeconds": 300}, f)
        f.write("\n")


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("summary")
    ap.add_argument("--badge", help="write the total of lines as a shields.io endpoint badge")
    args = ap.parse_args()
    with open(args.summary, encoding="utf-8") as f:
        summary = json.load(f)
    sums = {}
    for entry in summary["files"]:
        a = sums.setdefault(area_of(entry["filename"]), {k: [0, 0] for k, _ in KEYS})
        for k, _ in KEYS:
            a[k][0] += entry.get(k + "_covered", 0)
            a[k][1] += entry.get(k + "_total", 0)
    order = [n for n, _ in AREAS] + ["Other"]
    total = {k: [0, 0] for k, _ in KEYS}
    print("| Area | " + " | ".join(t for _, t in KEYS) + " |")
    print("|---|" + "---|" * len(KEYS))
    for name in order:
        if name not in sums:
            continue
        a = sums[name]
        for k, _ in KEYS:
            total[k][0] += a[k][0]
            total[k][1] += a[k][1]
        print(f"| {name} | " + " | ".join(pct(*a[k]) for k, _ in KEYS) + " |")
    print("| **Total** | " + " | ".join(pct(*total[k]) for k, _ in KEYS) + " |")
    if UI[0] in sums:
        a = sums[UI[0]]
        print(f"| {UI[0]} | " + " | ".join(pct(*a[k]) for k, _ in KEYS) + " |")
    if args.badge:
        write_badge(args.badge, *total["line"])
    return 0


if __name__ == "__main__":
    sys.exit(main())

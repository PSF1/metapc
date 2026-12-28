#!/usr/bin/env python3
"""Stopping a machine at bad moments: MetaPC must exit with 0, and soon.

start: while its window is still being made. The window that shows the picture
is made by the renderer's thread, and Windows makes it with the help of the
thread of the interface, which is the one that stops the machine. If that one
waits for the renderer without answering it, both wait until a time limit of 10
seconds; then the window goes away under the renderer, and MetaPC ended with a
corrupted heap (exit code C0000374h). Each run stops the machine as soon as it
answers, a little later each time.

dialogs: with a dialog open (the question of closing the machine, a settings
dialog). The interface went away under the dialog, with the same end.

The machines boot the MetaPC test BIOS (no ROM), paused.

  python tests/machine/stop_machine.py build/dist/bin/pcem.exe
  python tests/machine/stop_machine.py build/dist/bin/pcem.exe --only dialogs
  python tests/machine/stop_machine.py build/dist/bin/pcem.exe --runs 40 --jobs 4 --work DIR

It drives MetaPC through the MCP server (see cplugin_machines.py)."""

import argparse
import os
import shutil
import sys
import tempfile
import time
from concurrent.futures import ThreadPoolExecutor

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from cplugin_machines import DEFAULT_BIOS, McpClient  # noqa: E402

STOP_SECONDS = 8  # under the 10 s that the interface waits for the renderer at most


# What opens each dialog (ui_act), and a text to know it by.
DIALOGS = (("close the machine", {"action": "close"}, "Stop emulation?"),
           ("custom resolution", {"action": "menu", "value": "Video > Resolution > Set custom resolution..."}, "dialog (modal)"),
           ("blank disc image", {"action": "menu", "value": "Disc > Create blank disc image..."}, "dialog (modal)"))


def open_dialog(client, act, text):
    for _ in range(100):  # the machine window may still be on its way
        if "window" in client.tool("ui_windows"):
            break
        time.sleep(0.1)
    client.tool("ui_act", **act)
    for _ in range(100):
        tree = client.tool("ui_tree")
        if text in tree:
            return
        time.sleep(0.1)
    raise RuntimeError("the dialog did not open: " + tree)


def run(exe, work, case):
    name, delay, dialog = case
    folder = os.path.join(work, name.replace(" ", "-"))
    os.makedirs(folder, exist_ok=True)
    config = os.path.join(folder, "stop.cfg")
    bios = os.path.abspath(DEFAULT_BIOS).replace("\\", "/")
    with open(config, "w") as f:
        f.write("model = ami386dx\ncpu_manufacturer = 0\ncpu = 3\nfpu = 387\ngfxcard = cga\nsndcard = none\n"
                "mem_size = 4096\nhdd_controller = none\ndrive_sounds = 0\ndisc_a = \ndisc_b = \n"
                f"custom_bios = {bios}\ncustom_bios_model = ami386dx\n")
    with open(os.path.join(folder, "stderr.txt"), "wb") as log:
        client = McpClient([exe, "--config", config, "--data-dir", folder, "--mcp", "--mcp-paused"], log)
        try:
            client.request("initialize", {"protocolVersion": "2025-06-18", "capabilities": {},
                                          "clientInfo": {"name": "stop_machine", "version": "1"}})
            deadline = time.time() + 60
            while "State: paused" not in client.tool("status"):
                if time.time() > deadline:
                    raise RuntimeError("the machine did not start")
                time.sleep(0.002)
            if dialog:
                open_dialog(client, *dialog)
            time.sleep(delay)
            start = time.time()
            code = client.close()
            seconds = time.time() - start
        except (RuntimeError, OSError) as e:
            client.proc.kill()
            return name, 0, str(e)
    problem = ""
    if code != 0:
        problem = "MetaPC hung" if code is None else "exit code %Xh" % (code & 0xFFFFFFFF)
    elif seconds > STOP_SECONDS:
        problem = "it took too long to stop"
    return name, seconds, problem


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("exe")
    ap.add_argument("--only", choices=("start", "dialogs"))
    ap.add_argument("--runs", type=int, default=20, help="stops at the start")
    ap.add_argument("--jobs", type=int, default=2, help="machines at the same time")
    ap.add_argument("--work", help="folder for the machines (default: a temporary one, deleted if all passes)")
    a = ap.parse_args()
    work = os.path.abspath(a.work) if a.work else tempfile.mkdtemp(prefix="metapc-stop-")
    cases = []
    if a.only != "dialogs":
        cases += [("start %d, after %d ms" % (n, n % 10 * 20), n % 10 * 0.02, None) for n in range(a.runs)]
    if a.only != "start":
        cases += [("dialog, " + name, 0, (act, text)) for name, act, text in DIALOGS]
    failed = 0
    with ThreadPoolExecutor(a.jobs) as pool:
        for name, seconds, problem in pool.map(lambda case: run(os.path.abspath(a.exe), work, case), cases):
            print("%s: stopped in %.1f s, %s" % (name, seconds, problem or "PASS"), flush=True)
            failed += bool(problem)
    if failed:
        print(f"{failed} of {len(cases)} FAILED; the machines' data in {work}")
        return 1
    if not a.work:
        shutil.rmtree(work, ignore_errors=True)
    print("ALL PASSED")
    return 0


if __name__ == "__main__":
    sys.exit(main())

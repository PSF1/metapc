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
dialog). The interface went away under the dialog, with the same end. The
message boxes and file dialogs are not MetaPC's but the system's: with one
open over the settings dialog, the stop waited for somebody to answer it.

paging: while the guest has paging on. The builds that are not Release write
what the CPU sees of its memory to rram.dmp when the machine stops. They did it
with the memory already unmapped, and MetaPC crashed reading the page tables
(exit code C0000005h). The dump must follow the guest's page tables.

The machines boot the MetaPC test BIOS (no ROM), paused; that of the paging
case is made here.

  python tests/machine/stop_machine.py build/dist/bin/pcem.exe
  python tests/machine/stop_machine.py build/dist/bin/pcem.exe --only dialogs
  python tests/machine/stop_machine.py build/dist/bin/pcem.exe --runs 40 --jobs 4 --work DIR

It drives MetaPC through the MCP server (see cplugin_machines.py)."""

import argparse
import os
import re
import shutil
import sys
import tempfile
import time
from concurrent.futures import ThreadPoolExecutor

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from cplugin_machines import DEFAULT_BIOS, McpClient  # noqa: E402

HANG_SECONDS = 20  # it is not going to stop
STOP_SECONDS = 8  # under the 10 s that the interface waits for the renderer at most


def menu(value):
    return {"action": "menu", "value": value}


# What opens each dialog of the system, step by step: the window (None: the one on top), the ui_act and a text to wait
# for. The last step does not end while it is open.
STATUS = "MetaPC Machine"
MACHINE_WINDOW = (None, menu("Misc > Machine"), None)
SYSTEM_DIALOGS = (("restart question over the settings", (MACHINE_WINDOW, (STATUS, menu("Configure > Machine"), 'button "OK"'),
                                                         (None, {"action": "click", "target": "OK"}, None))),
                  ("message box", (MACHINE_WINDOW, (STATUS, menu("Misc > Reset confirmation dialogs"), None))),
                  ("file dialog", ((None, menu("Disc > Change drive A:..."), None),)))

# What opens each dialog (ui_act), and a text to know it by.
DIALOGS = (("close the machine", {"action": "close"}, "Stop emulation?"),
           ("custom resolution", {"action": "menu", "value": "Video > Resolution > Set custom resolution..."}, "dialog (modal)"),
           ("blank disc image", {"action": "menu", "value": "Disc > Create blank disc image..."}, "dialog (modal)"))


# A BIOS that turns paging on and stays there. The first 4 MB are at their own
# address, but for the page at 6000h, which is the one at 5000h.
MARK = b"PAGED"
PAGING_CODE = bytes.fromhex(
    "fafc31c08ed88ec0"  # cli; cld; DS = ES = 0
    "bf0020 66b803000000 b90004"  # the page table, at 2000h: 1024 pages, present and writable
    "66ab 660500100000 e2f6"  # 1: stosl; addl $0x1000, %eax; loop 1b
    "66c706182003500000"  # the entry of 6000h: 5003h
    "66c706001003200000"  # the page directory, at 1000h
    "66b800100000 0f22d8"  # CR3
    "0f20c0 660d01000080 0f22c0"  # CR0: PG and PE
    "ebfe")


def paging_bios(path):
    image = bytearray(b"\xff" * 0x10000)
    code = b"".join(b"\xc6\x06" + (0x5000 + n).to_bytes(2, "little") + bytes([c]) for n, c in enumerate(MARK))  # movb
    code = PAGING_CODE[:8] + code + PAGING_CODE[8:]  # once DS is 0
    image[:len(code)] = code
    image[0xFFF0:0xFFF5] = bytes.fromhex("ea000000f0")
    with open(path, "wb") as f:
        f.write(image)


def check_dump(folder):
    """What is wrong with the dump of the paging case, if this build makes one."""
    for where, _, files in os.walk(folder):
        if "rram.dmp" in files:
            with open(os.path.join(where, "rram.dmp"), "rb") as f:
                f.seek(0x6000)
                got = f.read(len(MARK))
            return "" if got == MARK else "rram.dmp has %s at 6000h, not what is mapped there" % got.hex()
    return ""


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


def open_system_dialog(client, steps):
    for step, (title, act, text) in enumerate(steps, 1):
        if title:
            act = {"window": client.window(title), **act}
        for n in range(100):
            try:
                answer = client.tool("ui_act", **act)
                break
            except RuntimeError:  # the machine window may still be on its way
                if n == 99:
                    raise
                time.sleep(0.1)
        if text is None and step < len(steps):
            continue
        if text is None:
            if "still running" not in answer:
                raise RuntimeError("no dialog opened: " + answer)
            time.sleep(0.5)
            return
        for _ in range(100):
            if text in client.tool("ui_tree"):
                break
            time.sleep(0.05)
        else:
            raise RuntimeError(text + " is not there: " + client.tool("ui_tree"))


def run(exe, work, case):
    name, delay, dialog = case
    folder = os.path.join(work, name.replace(" ", "-"))
    os.makedirs(folder, exist_ok=True)
    config = os.path.join(folder, "stop.cfg")
    bios = os.path.abspath(DEFAULT_BIOS).replace("\\", "/")
    if name == "paging":
        bios = os.path.join(folder, "paging.bin").replace("\\", "/")
        paging_bios(bios)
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
            if name.startswith("system"):
                open_system_dialog(client, dialog)
            elif dialog:
                open_dialog(client, *dialog)
            if name == "paging":
                client.tool("run_for", ms=1000)
                registers = client.tool("read_registers")
                cr0 = re.search(r"CR0\W+([0-9A-Fa-f]+)", registers)
                if not cr0 or not int(cr0.group(1), 16) >> 31:
                    raise RuntimeError("the guest did not turn paging on: " + registers)
            time.sleep(delay)
            start = time.time()
            code = client.close(HANG_SECONDS)
            seconds = time.time() - start
        except (RuntimeError, OSError) as e:
            client.proc.kill()
            return name, 0, str(e)
    problem = ""
    if code != 0:
        problem = "MetaPC hung" if code is None else "exit code %Xh" % (code & 0xFFFFFFFF)
    elif seconds > STOP_SECONDS:
        problem = "it took too long to stop"
    elif name == "paging":
        problem = check_dump(folder)
    return name, seconds, problem


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("exe")
    ap.add_argument("--only", choices=("start", "dialogs", "paging"))
    ap.add_argument("--runs", type=int, default=20, help="stops at the start")
    ap.add_argument("--jobs", type=int, default=2, help="machines at the same time")
    ap.add_argument("--work", help="folder for the machines (default: a temporary one, deleted if all passes)")
    a = ap.parse_args()
    work = os.path.abspath(a.work) if a.work else tempfile.mkdtemp(prefix="metapc-stop-")
    cases = []
    if a.only in (None, "start"):
        cases += [("start %d, after %d ms" % (n, n % 10 * 20), n % 10 * 0.02, None) for n in range(a.runs)]
    if a.only in (None, "dialogs"):
        cases += [("dialog, " + name, 0, (act, text)) for name, act, text in DIALOGS]
        cases += [("system dialog, " + name, 0, steps) for name, steps in SYSTEM_DIALOGS]
    if a.only in (None, "paging"):
        cases.append(("paging", 0, None))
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

#!/usr/bin/env python3
"""The slots of a board that plugs into a passive backplane, in the settings dialog.

The NexCom PEAK 6020 has no slots: its backplane has them, as many as the one
chosen. Its settings have a list for the ISA slots and another for the PCI
ones; other boards do not. The machine boots the MetaPC test BIOS (no ROM),
paused, and the test uses its settings dialog as a person would.

- backplane: the lists are there with four slots of each; with 6 ISA and 2 PCI
  the tree shows those, each card keeps its slot among those of its bus, and
  the configuration saved has them. The machine does not restart for it.
- saved: a machine with its slots in the configuration opens with them.
- trw-old: a machine made from The Retro Web before, with the card's connector
  taken for its only slot, a PCI one: it has the backplane's slots.
- trw-old-saved: another such machine, its slots chosen since, when MetaPC no
  longer has the board's page: it keeps them.
- trw-sbc: a board of The Retro Web on an ISA backplane: no list of PCI slots.
- own-slots: a board with slots of its own (ASUS P/I-P55T2P4) has no lists.

  python tests/machine/board_slots.py build/dist/bin/pcem.exe
  python tests/machine/board_slots.py build/dist/bin/pcem.exe --only saved --keep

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
from board_ports import write_config  # noqa: E402
from cplugin_machines import DEFAULT_BIOS, McpClient  # noqa: E402

PEAK = ("peak6020", 0, 0, "cga", 16384)
P55 = ("p55t2p4", 0, 0, "cga", 16384)
DIALOG = 'dialog (modal) "Machine settings"'
# The AudioPCI is a PCI card, the CGA an ISA one. The boards have IDE and their CPUs need the recompiler: with other
# values, or cards not placed yet, OK would ask to restart the machine.
CARDS = {"sndcard": "es1371", "hdd_controller": "ide", "cpu_use_dynarec": 1}
PLACED = {"Slots": {"video": 1, "video_bus": "isa8", "sound": 5, "sound_bus": "pci"}}


def trw(**keys):
    return {"The Retro Web": {"board": "A board", "url": "https://theretroweb.com/motherboards/s/no-such-board-here",
                              "model": "peak6020", **keys}}


def settings(client):
    """Opens the settings dialog on the motherboard; its controls, as ui_tree lists them."""
    for _ in range(100):  # the machine window may still be on its way
        try:
            client.tool("ui_act", action="menu", value="Misc > Machine")
            break
        except RuntimeError:
            time.sleep(0.1)
    status = client.window("MetaPC Machine")  # the one with the menu
    client.tool("ui_act", window=status, action="menu", value="Configure > Machine")
    wait(client, DIALOG)
    return wait(client, 'button "OK"')


def wait(client, text, there=True):
    for _ in range(100):
        tree = client.tool("ui_tree")
        if (text in tree) == there:
            return tree
        time.sleep(0.05)
    raise RuntimeError(("not there: " if there else "still there: ") + text + "\n" + tree)


def slots(tree):
    """The slots of the dialog's tree, with the card in each: [("ISA16", "CGA"), ("PCI", None)...]."""
    found = []
    lines = tree.splitlines()
    for i, line in enumerate(lines):
        m = re.search(r"\b(ISA8|ISA16|PCI|AGP) - Slot (\d+)", line)
        if not m or int(m.group(2)) != len(found) + 1:
            continue
        depth = len(line) - len(line.lstrip())
        card = None
        if i + 1 < len(lines) and len(lines[i + 1]) - len(lines[i + 1].lstrip()) > depth:
            card = lines[i + 1].strip().strip('*"- ')
        found.append((m.group(1), card))
    return found


def buses(tree):
    return [bus for bus, _ in slots(tree)]


def expect(what, got, wanted):
    return [] if got == wanted else [f"{what}: {got!r}, not {wanted!r}"]


def config_slots(cfg):
    keys, section = {}, None
    with open(cfg) as f:
        for line in f:
            if line.startswith("["):
                section = line.strip()
            elif section == "[Slots]" and "=" in line:
                k, v = line.split("=", 1)
                keys[k.strip()] = v.strip()
    return keys


def backplane(client, cfg):
    tree = settings(client)
    problems = expect("slots at first", buses(tree), ["ISA16"] * 4 + ["PCI"] * 4)
    for name in ("ISA slots", "PCI slots"):
        if name not in tree:
            return problems + [f"no {name} in the motherboard's settings:\n{tree}"]
    client.tool("ui_act", action="select", target="ISA slots:", value="6")
    wait(client, "PCI - Slot 10")
    client.tool("ui_act", action="select", target="PCI slots:", value="2")
    tree = wait(client, "PCI - Slot 9", there=False)
    problems += expect("slots chosen", buses(tree), ["ISA16"] * 6 + ["PCI"] * 2)
    where = {card: i + 1 for i, (_, card) in enumerate(slots(tree)) if card}
    problems += expect("slots with a card", sorted(where.values()), [1, 7])
    client.tool("ui_act", action="click", target="OK")
    wait(client, DIALOG, there=False)
    saved = config_slots(cfg)
    problems += expect("slots saved", saved.get("backplane"), ",".join(["isa16"] * 6 + ["pci"] * 2))
    problems += expect("cards saved", (saved.get("video"), saved.get("sound")), ("1", "7"))
    return problems


def opens_with(wanted, lists):
    def check(client, cfg):
        tree = settings(client)
        problems = expect("slots", buses(tree), wanted)
        for name in ("ISA slots", "PCI slots"):
            problems += expect(f"list of {name}", name in tree, name in lists)
        return problems
    return check


BOTH = ("ISA slots", "PCI slots")
CASES = [
    ("backplane", PEAK, PLACED, backplane),
    ("saved", PEAK, {"Slots": {"backplane": "isa16,isa16,pci", "sound": 3}}, opens_with(["ISA16"] * 2 + ["PCI"], BOTH)),
    ("trw-old", PEAK, trw(slot_layout="pci"), opens_with(["ISA16"] * 4 + ["PCI"] * 4, BOTH)),
    ("trw-sbc", PEAK, trw(slot_layout=",".join(["isa16"] * 8), backplane="isa16"), opens_with(["ISA16"] * 8, BOTH[:1])),
    ("trw-old-saved", P55, {**trw(model="p55t2p4", slot_layout="pci"), "Slots": {"backplane": "isa16,pci,pci"}},
     opens_with(["ISA16"] + ["PCI"] * 2, BOTH)),
    ("own-slots", P55, {}, opens_with(["ISA16"] * 3 + ["PCI"] * 4, ())),
]


def run_case(exe, bios, work, case):
    name, board, sections, check = case
    data = os.path.join(work, name)
    shutil.rmtree(data, ignore_errors=True)
    os.makedirs(data)
    cfg = os.path.join(data, f"{name}.cfg")
    write_config(cfg, board, bios, CARDS, sections)
    problems = []
    with open(os.path.join(data, "stderr.txt"), "w") as log:
        client = McpClient([exe, "--config", cfg, "--data-dir", data, "--mcp", "--mcp-paused"], log)
        try:
            client.start()
            problems += check(client, cfg)
        except (RuntimeError, OSError) as e:
            problems.append(str(e))
        finally:
            code = client.close()
    if code != 0:
        problems.append(f"MetaPC did not exit cleanly (exit code {code})")
    return problems


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("pcem")
    ap.add_argument("--bios", default=DEFAULT_BIOS)
    ap.add_argument("--work", help="folder for the machines' data (default: a temporary one)")
    ap.add_argument("--only", nargs="*", help="cases to run")
    ap.add_argument("--keep", action="store_true", help="keep the work folder")
    ap.add_argument("--jobs", type=int, default=2, help="machines at the same time")
    a = ap.parse_args()

    exe = os.path.abspath(a.pcem)
    bios = os.path.abspath(a.bios).replace("\\", "/")
    work = os.path.abspath(a.work) if a.work else tempfile.mkdtemp(prefix="metapc-slots-")
    os.makedirs(work, exist_ok=True)

    cases = [c for c in CASES if not a.only or c[0] in a.only]
    ok = True
    with ThreadPoolExecutor(a.jobs) as pool:
        for case, problems in zip(cases, pool.map(lambda c: run_case(exe, bios, work, c), cases)):
            print(f"== {case[0]}")
            for p in problems:
                print("   FAIL: " + p)
            if not problems:
                print("   PASS", flush=True)
            ok = ok and not problems
    if not a.keep and not a.work:
        shutil.rmtree(work, ignore_errors=True)
    print("ALL PASSED" if ok else "SOME FAILED")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())

#!/usr/bin/env python3
"""Whole machines that boot from a floppy or a hard disk and use it.

Each machine boots the program of boot-disks.S from the disk under test. It
reads the disk through the BIOS (the checksum must be that of the image),
writes a sector and reads it back (the image must have it after the machine
stops), asks the IDE controller itself for the last sector of the disk and for
the one after it, which must end with ERR and "ID not found", and reads a
sector of a CD image by ATAPI.

With the free Bochs BIOS and VGA BIOS it needs no ROM. With --roms, the boards
of BOARDS boot from an IDE disk on their own BIOS, those whose ROMs are in that
folder:

  python tests/machine/boot_disks.py build/dist/bin/pcem.exe
  python tests/machine/boot_disks.py build/dist/bin/pcem.exe --only 1440 ide
  python tests/machine/boot_disks.py build/dist/bin/pcem.exe --roms ~/.pcem/roms --work DIR

It drives MetaPC through the MCP server (see cplugin_machines.py)."""

import argparse
import os
import random
import re
import shutil
import struct
import sys
import tempfile
from concurrent.futures import ThreadPoolExecutor

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
from cplugin_machines import McpClient  # noqa: E402

PROGRAM = os.path.join(HERE, "boot-disks.bin")
BOCHS_BIOS = os.path.join(HERE, "..", "..", "bios", "bochs", "bochs-legacy-2.8-metapc.bin")
PARAMS = 512 + 4  # of the program: spt, heads, cyls, wcyl, idepast, cdport, cddrv, cdlba, count
CD_LBA = 1000
STAGE2_PATTERN = b"".join(struct.pack("<H", (0x5AA5 + 0x0107 * i) & 0xFFFF) for i in range(256))

# Floppies: name, drive type of MetaPC, drive type in the CMOS, cylinders, heads, sectors.
FLOPPIES = (("360", 1, 1, 40, 2, 9), ("1200", 2, 2, 80, 2, 15), ("720", 4, 3, 80, 2, 9), ("1440", 5, 4, 80, 2, 18),
            ("2880", 7, 5, 80, 2, 36), ("360-in-1200", 2, 2, 40, 2, 9), ("720-in-1440", 5, 4, 80, 2, 9))

# Boards with their own BIOS: model, CPU number, and the hard disk type to put
# in the CMOS (2 = 615/4/17), or None if the BIOS finds the disk itself.
# award286 needs an NVRAM file (--nvr) that its Setup has saved. A flash.bin that
# an older MetaPC left in the board's ROM folder counts: if a system wrote the
# resources of other cards to it, the BIOS may turn its floppy controller off.
BOARDS = (("ami386", 0, 2), ("ibmat", 0, 2), ("ami286", 0, 2), ("award286", 0, 2), ("dtk386", 0, 2), ("ami386dx", 0, 2),
          ("mr386dx", 0, 2), ("ami486", 0, 2), ("megapc", 0, 2), ("deskpro386", 0, 2), ("spc6033p", 0, 2),
          ("cbm_sl386sx25", 0, 2), ("acer386", 0, 2), ("dells200", 0, 2),
          ("sis496", 0, None), ("430vx", 0, None), ("zappa", 0, None), ("endeavor", 0, None), ("p55t2p4", 0, None),
          ("p55tvp4", 0, None), ("p55va", 0, None), ("pb570", 0, None), ("fic_va503p", 0, None), ("vs440fx", 0, None),
          ("peak6020", 0, None), ("ga686bx", 0, None), ("s1564d", 0, None),
          ("revenge", 0, None), ("pb520r", 0, None),
          ("infowaym", 0, None))

# KB of base and extended memory the board finds in its 2 MB, if not these
MEMORY = {None: (640, 1024), "ibmat": (640, 1408), "award286": (256, 1024)}

# Boards whose BIOS asks for a diskette for ever if the drive is empty
NO_FLOPPY = ("ami386dx", "ami486")

AMI_DEFAULTS = "AUTO CONFIGURATION WITH BIOS DEFAULTS"

# What to press at the messages and menus of the BIOSes; F1, Esc and Enter in
# turn at others.
ANSWERS = (("Quit Without Saving", ["y", "Enter"]), ("BIOS SETUP UTILITIES", ["Escape"]), ("F10 to Record", ["F10"]),
           ("(1/2)?", ["1", "Enter"]), ("<ESC> to Boot", ["Escape"]), ("F1 to continue", ["F1"]))


def checksum(data):
    s = 0
    for (w,) in struct.iter_unpack("<H", data):
        s = ((s << 1 | s >> 15) + w) & 0xFFFF
    return s


def random_bytes(rnd, n):
    """rnd.randbytes(n), which Python 3.8 (Ubuntu 20.04) does not have"""
    return rnd.getrandbits(n * 8).to_bytes(n, "little")


def make_disk(path, cyls, heads, spt, read_cyls, hard, cd, seed, boot_sig=True):
    rnd = random.Random(seed)
    image = bytearray(random_bytes(rnd, cyls * heads * spt * 512))
    with open(PROGRAM, "rb") as f:
        program = bytearray(f.read())
    total = cyls * heads * spt
    struct.pack_into("<HHHHIHHHH", program, PARAMS, spt, heads, read_cyls, read_cyls - 1, total if hard else 0,
                     0x170 if cd else 0, 0xA0, CD_LBA, 0)
    if hard:
        struct.pack_into("<BBBBBBBBII", program, 446, 0x80, 1, 1, 0, 6, heads - 1, spt | ((cyls - 2) >> 2 & 0xC0),
                         (cyls - 2) & 0xFF, spt, (cyls - 1) * heads * spt - spt)
    else:
        program[446:510] = bytes(64)
    image[:len(program)] = program
    with open(path, "wb") as f:
        f.write(image)
    return image


def make_cd(path):
    data = random_bytes(random.Random(7), 2048)
    with open(path, "wb") as f:
        f.truncate(2048 * (CD_LBA + 500))
        f.seek(16 * 2048)
        f.write(b"\1CD001\1")
        f.seek(CD_LBA * 2048)
        f.write(data)
    return checksum(data)


def set_cmos(client, floppy, hard, bochs, memory):
    """The drives and the memory, and the checksum of 10h-2Dh, over what the
    CMOS has. The Bochs BIOS has its boot order in 38h and 3Dh, where others
    keep settings under a checksum of their own."""
    values = {0x0E: 0, 0x0F: 0, 0x10: floppy << 4, 0x12: hard << 4, 0x14: 0x01 if floppy else 0}
    if bochs:
        values.update({0x38: 0, 0x3D: 0x01 if floppy else 0x02})
    else:
        base, extended = memory
        values.update({0x15: base & 0xFF, 0x16: base >> 8, 0x17: extended & 0xFF, 0x18: extended >> 8,
                       0x30: extended & 0xFF, 0x31: extended >> 8})
    for at, value in values.items():
        client.tool("write_cmos", offset=at, bytes=[value])
    client.tool("write_cmos", fix_checksum=True)


def ami_defaults(client, screen):
    """In the main menu of an AMI Setup: loads the BIOS defaults and writes
    them to the CMOS. A board whose CMOS was never set up needs it to boot."""
    menu = screen[screen.index("STANDARD CMOS SETUP"):screen.index(AMI_DEFAULTS)]
    for key in ["Down"] * menu.count("\n") + ["Enter", "y", "Enter", "Space", "F10", "y", "Enter"]:
        client.tool("send_keys", keys=[key], hold_ms=100)
        client.tool("run_for", ms=500)


def boot(exe, folder, settings, floppy, hard, roms, timeout_ms, nvr=None):
    """Runs a machine to the end of the program. Returns its screen."""
    model = settings["model"]
    os.makedirs(os.path.join(folder, "nvr"), exist_ok=True)
    if roms:
        with open(os.path.join(folder, "pcem.cfg"), "w") as f:
            f.write("[Paths]\nroms_paths = %s/\n" % roms.replace("\\", "/"))
    if nvr:
        shutil.copy(nvr, os.path.join(folder, "nvr", "boot." + ".".join(os.path.basename(nvr).split(".")[-2:])))
    config = os.path.join(folder, "boot.cfg")
    with open(config, "w") as f:
        f.write("".join("%s = %s\n" % s for s in settings.items()))
    log = open(os.path.join(folder, "stderr.txt"), "wb")
    client = McpClient([exe, "--config", config, "--data-dir", folder, "--mcp", "--mcp-paused"], log)
    screen, before, still, keys = "", "", 0, 0
    try:
        client.start()
        if hard is not False:
            set_cmos(client, floppy, hard, not roms, MEMORY.get(model, MEMORY[None]))
        client.tool("speed", multiplier="unlimited")
        ran = 0
        while ran < timeout_ms and "TESTS DONE" not in screen:
            client.tool("run_for", ms=1000)
            ran += 1000
            screen = client.tool("read_text_screen", force=True)
            still = still + 1 if screen == before else 0
            before = screen
            answers = [answer for text, answer in ANSWERS if text in screen]
            if roms and still >= (4 if answers else 12) and "DISK TEST" not in screen:
                # Stopped at a message
                if AMI_DEFAULTS in screen:
                    ami_defaults(client, screen)
                    set_cmos(client, floppy, hard, False, MEMORY.get(model, MEMORY[None])) # Setup clears the drives
                    still = 0
                    continue
                answer = answers[0] if answers else (["F1"], ["Escape"], ["Enter"])[keys % 3]
                client.tool("send_keys", keys=answer, hold_ms=150)
                keys += 1
                still = 0
    except (RuntimeError, OSError) as e:
        screen += "\n" + str(e)
    finally:
        code = client.close()
        log.close()
    if code != 0:
        screen += "\nMetaPC did not exit cleanly (%s)" % code
    return screen


def check(screen, image, path, geometry, read_cyls, hard, cd_sum):
    cyls, heads, spt = geometry
    problems = []
    said = screen[screen.rfind("DISK TEST"):] if "DISK TEST" in screen else "" # and not what the BIOS wrote

    def line(name, want):
        m = re.search(r"\b%s ([0-9A-F ]+)" % name, said)
        got = " ".join(m.group(1).split()) if m else "nothing"
        if got != want:
            problems.append("%s: %s, wanted %s" % (name, got, want))

    if "TESTS DONE" not in screen:
        problems.append("the program did not get to its end")
    if "did not exit cleanly" in screen:
        problems.append("MetaPC did not exit cleanly")
    line("SUM", "%04X 0000" % checksum(image[:read_cyls * heads * spt * 512]))
    line("WRITE", "00 00 0000")
    if hard:
        line("IDE", "50 00 51 10 51 10 51 10")
        line("AGAIN", "00 AA55")
        m = re.search(r"PASTBIOS ([0-9A-F]+)", said)
        if not m or m.group(1) == "00":
            problems.append("the BIOS says it read a cylinder that is not there")
    if cd_sum is not None:
        line("CD", "50 %04X" % cd_sum if "CD 50" in said else "40 %04X" % cd_sum)
    at = ((read_cyls - 1) * heads * spt + 1) * 512
    want = bytearray(image)
    want[at:at + 512] = STAGE2_PATTERN
    with open(path, "rb") as f:
        if f.read() != want:
            problems.append("the image is not as it was with the sector written in it")
    return problems


def run(exe, work, case, roms, nvrs, timeout_ms):
    kind, name = case[0], case[1]
    folder = os.path.join(work, name)
    shutil.rmtree(folder, ignore_errors=True)
    os.makedirs(folder)
    disk = os.path.join(folder, "disk.img").replace("\\", "/")
    s = {"model": "ami386dx", "cpu_manufacturer": 0, "cpu": 3, "fpu": "none", "gfxcard": "vga_free", "sndcard": "none",
         "mem_size": 4096, "hdd_controller": "none", "drive_sounds": 0, "disc_a": "", "disc_b": "", "drive_b_type": 0}
    cd_sum = None
    if kind == "floppy":
        _, _, drive, cmos, cyls, heads, spt = case
        read_cyls, hard = cyls, False
        s.update(disc_a=disk, drive_a_type=drive)
    else:
        cyls, heads, spt = 615, 4, 17
        read_cyls, cmos, hard = 40, 0, True
        s.update({"hdd_controller": "ide", "hdc_sectors": spt, "hdc_heads": heads, "hdc_cylinders": cyls, "hdc_fn": disk,
                  "drive_a_type": 0})
    if kind != "board":
        s.update(custom_bios=os.path.abspath(BOCHS_BIOS).replace("\\", "/"), custom_bios_model="ami386dx")
    if kind == "ide":
        cd = os.path.join(folder, "cd.iso").replace("\\", "/")
        cd_sum = make_cd(cd)
        s.update(cdrom_drive=200, cdrom_channel=2, cdrom_path=cd)
    nvr, disk_type = None, None
    if kind == "board":
        _, _, cpu, disk_type = case
        s.update(model=name, cpu=cpu, gfxcard="vga", mem_size=2048)
        # An empty 1.2 MB drive, or a 1.44 MB one, as each BIOS expects
        cmos = 0 if name in NO_FLOPPY else 2
        s.update(drive_a_type=cmos)
        if disk_type is None:
            # Those that find the disk may use 16 heads and 63 sectors for any
            cyls, heads, spt = 100, 16, 63
            read_cyls = 10
            s.update(mem_size=8192, drive_a_type=5, hdc_sectors=spt, hdc_heads=heads, hdc_cylinders=cyls)
        nvr = nvrs.get(name)
    image = make_disk(disk, cyls, heads, spt, read_cyls, hard, cd_sum is not None, name)
    screen = boot(exe, folder, s, cmos, False if kind == "board" and disk_type is None else disk_type or 0,
                  roms if kind == "board" else None, timeout_ms, nvr)
    with open(os.path.join(folder, "screen.txt"), "w", encoding="utf-8") as f:
        f.write(screen)
    return check(screen, image, disk, (cyls, heads, spt), read_cyls, hard, cd_sum), screen


def main():
    sys.stdout.reconfigure(errors="replace")
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("exe")
    ap.add_argument("--only", nargs="*", help="cases to run")
    ap.add_argument("--roms", help="MetaPC's ROM folder: run the boards of BOARDS instead")
    ap.add_argument("--nvr", help="folder with NVRAM files (NAME.BOARD.nvr) for boards that need theirs set up")
    ap.add_argument("--jobs", type=int, default=4, help="machines at the same time")
    ap.add_argument("--timeout-ms", type=int, default=90000, help="emulated time each machine gets")
    ap.add_argument("--work", help="folder for the machines (default: a temporary one, deleted if all passes)")
    a = ap.parse_args()
    work = os.path.abspath(a.work) if a.work else tempfile.mkdtemp(prefix="metapc-boot-")
    nvrs = {}
    if a.roms:
        cases = [("board",) + b for b in BOARDS]
        for f in sorted(os.listdir(a.nvr)) if a.nvr else ():
            if f.endswith(".nvr"):
                board = f.split(".")[-2] # some have their chipset too: ami386dx_opti495
                nvrs.setdefault(board, os.path.join(a.nvr, f))
                nvrs.setdefault(board.split("_")[0], os.path.join(a.nvr, f))
    else:
        cases = [("floppy",) + f for f in FLOPPIES] + [("ide", "ide")]
    if a.only:
        cases = [c for c in cases if c[1] in a.only]
    roms = os.path.abspath(a.roms) if a.roms else None
    failed = 0
    with ThreadPoolExecutor(a.jobs) as pool:
        jobs = [(c[1], pool.submit(run, os.path.abspath(a.exe), work, c, roms, nvrs, a.timeout_ms)) for c in cases]
        for name, job in jobs:
            problems, screen = job.result()
            print("%s: %s" % (name, "FAIL" if problems else "PASS"), flush=True)
            if problems:
                failed += 1
                print("".join("   %s\n" % p for p in problems) + "".join(
                    "   | %s\n" % row.rstrip() for row in screen.splitlines() if row.strip()), flush=True)
    if failed:
        print("%d of %d FAILED; the machines' data in %s" % (failed, len(cases), work))
        return 1
    if not a.work:
        shutil.rmtree(work, ignore_errors=True)
    print("ALL PASSED")
    return 0


if __name__ == "__main__":
    sys.exit(main())

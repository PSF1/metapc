#!/usr/bin/env python3
"""
Builds tests/cpu186/data from the SingleStepTests suites for the 8086 and the
NEC V20 (https://github.com/SingleStepTests, MIT licence, Daniel Balsom).

There is no suite for the 80186 yet, so the 80186/80188 core (plugins/lua/
186.lua) is tested on the parts of the 8086 and V20 suites that hold for the
80186:

  - from the 8086 suite (captured from an Intel 80C86A), every instruction
    the 80186 runs the same way;
  - from the V20 suite (captured from a NEC V20), the instructions the 80186
    added (PUSHA, POPA, BOUND, PUSH imm, IMUL imm, INS, OUTS, shifts by an
    immediate, ENTER, LEAVE), which the V20 has too.

The tests that do not hold for the 80186 are left out; the reasons are in
SKIP_FILES and in skip_reason() below, and each one comes from Intel's own
list of differences between the 80186 and the 8086 (80186/80188 Hardware
Reference Manual, appendix A) or from a V20 behaviour the V20 suite documents.

For each test file the script keeps the first COUNT tests that hold (by their
index), and writes them back in the same MOO format with:

  - the CYCL (bus cycles) and QUEU (prefetch queue) chunks removed: the
    80186's cycles are not the 8086's or the V20's, and the core's clock
    counts are approximate anyway;
  - an RMSK chunk in the final state with the mask of the flags the suite's
    metadata.json says the instruction leaves undefined;
  - an MMSK chunk (not part of the MOO format; readers skip chunks they do
    not know) in the final state, listing memory bytes whose value is only
    partly defined: the flags an exception pushes on the stack, which hold
    the instruction's undefined flags. Each entry is a uint32 address and a
    uint8 mask of the bits to compare.

Usage:
  make-tests.py SUITE_8086_DIR SUITE_V20_DIR [COUNT]

where the directories hold the suites' binary test files (*.MOO.gz, from
8086/v1_binary and v20/v1_native_binary) and their metadata.json (from
8086/v1 and v20/v1_native).
"""

import gzip
import json
import os
import struct
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
OUT = os.path.join(HERE, "data")

REGS = ["ax", "bx", "cx", "dx", "cs", "ss", "ds", "es", "sp", "bp", "si", "di", "ip", "flags"]
# MOO register order -> index into the x86 encoding order AX CX DX BX SP BP SI DI
X86_REG = {"ax": 0, "cx": 1, "dx": 2, "bx": 3, "sp": 4, "bp": 5, "si": 6, "di": 7}

# 8086 test files left out entirely, and why
SKIP_FILES_8086 = {
    "0F": "POP CS on the 8086, invalid opcode (interrupt 6) on the 80186",
    "F1": "an alias of LOCK on the 8086, invalid opcode on the 80186",
    "FF.7": "an alias of PUSH on the 8086, invalid opcode on the 80186",
    "C0": "RET imm alias on the 8086, shift by an immediate on the 80186 (tested from the V20 suite)",
    "C1": "RET alias on the 8086, shift by an immediate on the 80186 (tested from the V20 suite)",
    "C8": "RETF imm alias on the 8086, ENTER on the 80186 (tested from the V20 suite)",
    "C9": "RETF alias on the 8086, LEAVE on the 80186 (tested from the V20 suite)",
    "D0.6": "SETMO, undocumented on the 8086 and not documented for the 80186",
    "D1.6": "SETMO, undocumented on the 8086 and not documented for the 80186",
    "D2.6": "SETMOC, undocumented on the 8086 and not documented for the 80186",
    "D3.6": "SETMOC, undocumented on the 8086 and not documented for the 80186",
}
for op in range(0x60, 0x70):
    SKIP_FILES_8086["%02X" % op] = "Jcc alias on the 8086, 80186 instruction or invalid opcode on the 80186"

# V20 test files kept: the instructions the 80186 added
KEEP_FILES_V20 = ["60", "61", "62", "68", "69", "6A", "6B", "6C", "6D", "6E", "6F", "C8", "C9"]
KEEP_FILES_V20 += ["C0.%d" % r for r in range(8) if r != 6] + ["C1.%d" % r for r in range(8) if r != 6]

PREFIXES_8086 = {0x26, 0x2E, 0x36, 0x3E, 0xF0, 0xF2, 0xF3}
PREFIXES_V20 = PREFIXES_8086 | {0x64, 0x65}


# ---- MOO reading and writing ----

def chunks(data, pos=0, end=None):
    """Yield (type, payload) for the chunks in data[pos:end]."""
    end = len(data) if end is None else end
    while pos + 8 <= end:
        ctype = data[pos:pos + 4].decode("ascii")
        length = struct.unpack_from("<I", data, pos + 4)[0]
        yield ctype, data[pos + 8:pos + 8 + length]
        pos += 8 + length


def chunk(ctype, payload):
    return ctype.encode("ascii") + struct.pack("<I", len(payload)) + payload


def parse_regs(payload):
    mask = struct.unpack_from("<H", payload, 0)[0]
    regs, pos = {}, 2
    for i, name in enumerate(REGS):
        if mask & (1 << i):
            regs[name] = struct.unpack_from("<H", payload, pos)[0]
            pos += 2
    return regs


def regs_payload(regs):
    mask, values = 0, b""
    for i, name in enumerate(REGS):
        if name in regs:
            mask |= 1 << i
            values += struct.pack("<H", regs[name])
    return struct.pack("<H", mask) + values


def parse_ram(payload):
    count = struct.unpack_from("<I", payload, 0)[0]
    return [struct.unpack_from("<IB", payload, 4 + 5 * i) for i in range(count)]


def ram_payload(entries):
    return struct.pack("<I", len(entries)) + b"".join(struct.pack("<IB", a, v) for a, v in entries)


def parse_state(payload):
    state = {"regs": {}, "ram": []}
    for ctype, p in chunks(payload):
        if ctype == "REGS":
            state["regs"] = parse_regs(p)
        elif ctype == "RAM ":
            state["ram"] = parse_ram(p)
    return state


def read_moo(path):
    data = gzip.open(path, "rb").read()
    header, meta, tests = None, None, []
    for ctype, p in chunks(data):
        if ctype == "MOO ":
            header = p
        elif ctype == "META":
            meta = p
        elif ctype == "TEST":
            test = {"index": struct.unpack_from("<I", p, 0)[0]}
            for sub, sp in chunks(p, 4):
                if sub == "NAME":
                    n = struct.unpack_from("<I", sp, 0)[0]
                    test["name"] = sp[4:4 + n].decode("ascii", "replace")
                elif sub == "BYTS":
                    n = struct.unpack_from("<I", sp, 0)[0]
                    test["bytes"] = sp[4:4 + n]
                elif sub == "INIT":
                    test["init"] = parse_state(sp)
                elif sub == "FINA":
                    test["final"] = parse_state(sp)
                elif sub == "HASH":
                    test["hash"] = sp
            tests.append(test)
    return header, meta, tests


def write_moo(path, header, meta, tests):
    out = b""
    for t in tests:
        name = t["name"].encode("ascii")
        body = struct.pack("<I", t["index"])
        body += chunk("NAME", struct.pack("<I", len(name)) + name)
        body += chunk("BYTS", struct.pack("<I", len(t["bytes"])) + t["bytes"])
        body += chunk("INIT", chunk("REGS", regs_payload(t["init"]["regs"])) + chunk("RAM ", ram_payload(t["init"]["ram"])))
        fina = chunk("REGS", regs_payload(t["final"]["regs"]))
        if t.get("flags_mask", 0xFFFF) != 0xFFFF:
            fina += chunk("RMSK", regs_payload({"flags": t["flags_mask"]}))
        fina += chunk("RAM ", ram_payload(t["final"]["ram"]))
        if t.get("mem_mask"):
            fina += chunk("MMSK", struct.pack("<I", len(t["mem_mask"])) +
                          b"".join(struct.pack("<IB", a, m) for a, m in t["mem_mask"]))
        body += chunk("FINA", fina)
        if "hash" in t:
            body += chunk("HASH", t["hash"])
        out += chunk("TEST", body)
    head = bytearray(header)
    struct.pack_into("<I", head, 4, len(tests))
    data = chunk("MOO ", bytes(head))
    if meta is not None:  # MOO 1.1 files only
        m = bytearray(meta)
        struct.pack_into("<I", m, 15, len(tests))  # META test_ct
        data += chunk("META", bytes(m))
    data += out
    with gzip.GzipFile(path, "wb", mtime=0) as f:
        f.write(data)


# ---- Decoding what a test does ----

def split_prefixes(code, prefixes):
    i = 0
    while i < len(code) and code[i] in prefixes:
        i += 1
    return code[:i], code[i:]


def reg16(regs, r):
    return regs[["ax", "cx", "dx", "bx", "sp", "bp", "si", "di"][r]]


def reg8(regs, r):
    v = reg16(regs, r & 3)
    return v >> 8 if r >= 4 else v & 0xFF


def mem_operand(test, prefixes, rest, word):
    """The value of the ModR/M operand of the instruction (rest starts at the
    opcode), read from the test's initial state."""
    regs = test["init"]["regs"]
    ram = dict(test["init"]["ram"])
    modrm = rest[1]
    mod, rm = modrm >> 6, modrm & 7
    if mod == 3:
        return reg16(regs, rm) if word else reg8(regs, rm)
    disp = 0
    if mod == 0 and rm == 6:
        disp = rest[2] | (rest[3] << 8)
        base, seg = 0, regs["ds"]
    else:
        if mod == 1:
            disp = rest[2] - 256 if rest[2] >= 0x80 else rest[2]
        elif mod == 2:
            disp = rest[2] | (rest[3] << 8)
        base = [regs["bx"] + regs["si"], regs["bx"] + regs["di"], regs["bp"] + regs["si"], regs["bp"] + regs["di"],
                regs["si"], regs["di"], regs["bp"], regs["bx"]][rm]
        seg = regs["ss"] if rm in (2, 3, 6) else regs["ds"]
    for p in prefixes:
        if p in (0x26, 0x2E, 0x36, 0x3E):
            seg = regs[{0x26: "es", 0x2E: "cs", 0x36: "ss", 0x3E: "ds"}[p]]
    off = (base + disp) & 0xFFFF
    a = ((seg << 4) + off) & 0xFFFFF
    v = ram[a]
    if word:
        v |= ram[((seg << 4) + off + 1) & 0xFFFFF] << 8
    return v


def exception_taken(test):
    """Whether the test ends in the divide error handler (interrupt 0)."""
    ram = dict(test["init"]["ram"])
    if not all(a in ram for a in range(4)):
        return False
    final = dict(test["init"]["regs"], **test["final"]["regs"])
    return final["ip"] == ram[0] | (ram[1] << 8) and final["cs"] == ram[2] | (ram[3] << 8)


def segment_wrap(test):
    """Whether the test may access a word at offset FFFFh of a segment: the
    8086 takes its second byte from offset 0, the 80186 from offset 10000h.
    Taken as: the test reads or writes both ends of one of the segments."""
    regs = test["init"]["regs"]
    ram = {a for a, _ in test["init"]["ram"]} | {a for a, _ in test["final"]["ram"]}
    for s in ("cs", "ds", "es", "ss"):
        base = regs[s] << 4
        if ((base + 0xFFFF) & 0xFFFFF) in ram and (base & 0xFFFFF) in ram:
            return True
    return False


def skip_reason(suite, test, opcode_file):
    prefixes_set = PREFIXES_8086 if suite == "8086" else PREFIXES_V20
    prefixes, rest = split_prefixes(test["bytes"], prefixes_set)
    op = rest[0]
    regs = test["init"]["regs"]
    if suite == "v20" and (0x64 in prefixes or 0x65 in prefixes):
        return "REPC/REPNC prefix: V20 only (invalid opcodes on the 80186)"
    if regs["flags"] & 0x0100:
        return "TF set"
    if op in (0xF6, 0xF7) and ((rest[1] >> 3) & 7) >= 4 and (0xF2 in prefixes or 0xF3 in prefixes):
        return "REP prefix on MUL/IMUL/DIV/IDIV: an 8086 microcode quirk"
    if op in (0xD2, 0xD3) and (regs["cx"] & 0xFF) >= 32:
        return "shift count of 32 or more: the 80186 masks it to 5 bits"
    if op in (0xC0, 0xC1) and test["bytes"][-1] >= 32:
        return "shift count of 32 or more: the 80186 masks it to 5 bits"
    if op in (0xEC, 0xED, 0xEE, 0xEF, 0x6C, 0x6D, 0x6E, 0x6F) and regs["dx"] >= 0xFF00:
        return "port in FF00h-FFFFh: the 80186's peripheral control block"
    if op in (0xF6, 0xF7) and ((rest[1] >> 3) & 7) == 7 and exception_taken(test):
        word = op == 0xF7
        d = mem_operand(test, prefixes, rest, word)
        if word:
            n = (regs["dx"] << 16) | regs["ax"]
            n = n - (1 << 32) if n & 0x80000000 else n
            d = d - 0x10000 if d & 0x8000 else d
            lowest = -32768
        else:
            n = regs["ax"] - 0x10000 if regs["ax"] & 0x8000 else regs["ax"]
            d = d - 0x100 if d & 0x80 else d
            lowest = -128
        if d != 0:
            q = abs(n) // abs(d) * (1 if (n < 0) == (d < 0) else -1)
            if q == lowest:
                return "IDIV quotient 80h/8000h: a divide error on the 8086, not on the 80186"
    if segment_wrap(test):
        return "word at offset FFFFh: the 8086 wraps within the segment, the 80186 does not"
    return None


def flags_mask(metadata, opcode_file):
    """The mask of the defined flags, from the suite's metadata.json."""
    parts = opcode_file.split(".")
    entry = metadata["opcodes"].get(parts[0], {})
    if len(parts) > 1:
        entry = entry.get("reg", {}).get(parts[1], {})
    return entry.get("flags-mask", 0xFFFF)


def build(suite, src, files, count, metadata):
    dst = os.path.join(OUT, suite)
    os.makedirs(dst, exist_ok=True)
    total, reasons = 0, {}
    for opcode_file in files:
        path = os.path.join(src, opcode_file + ".MOO.gz")
        header, meta, tests = read_moo(path)
        fmask = flags_mask(metadata, opcode_file)
        kept = []
        for t in tests:
            why = skip_reason(suite, t, opcode_file)
            if why:
                reasons[why] = reasons.get(why, 0) + 1
                continue
            t["flags_mask"] = fmask
            if exception_taken(t) and fmask != 0xFFFF:
                final = dict(t["init"]["regs"], **t["final"]["regs"])
                a = (final["ss"] << 4) + ((final["sp"] + 4) & 0xFFFF)
                t["mem_mask"] = [(a & 0xFFFFF, fmask & 0xFF), ((a + 1) & 0xFFFFF, fmask >> 8)]
            kept.append(t)
            if len(kept) == count:
                break
        write_moo(os.path.join(dst, opcode_file + ".MOO.gz"), header, meta, kept)
        total += len(kept)
    print("%s: %d tests in %d files" % (suite, total, len(files)))
    for why, n in sorted(reasons.items(), key=lambda x: -x[1]):
        print("  skipped %6d: %s" % (n, why))


def main():
    if len(sys.argv) < 3:
        print(__doc__)
        sys.exit(2)
    src8086, srcv20 = sys.argv[1], sys.argv[2]
    count = int(sys.argv[3]) if len(sys.argv) > 3 else 200

    meta8086 = json.load(open(os.path.join(src8086, "metadata.json")))
    files = sorted(f[:-len(".MOO.gz")] for f in os.listdir(src8086) if f.endswith(".MOO.gz"))
    files = [f for f in files if f not in SKIP_FILES_8086]
    build("8086", src8086, files, count, meta8086)

    metav20 = json.load(open(os.path.join(srcv20, "metadata.json")))
    build("v20", srcv20, KEEP_FILES_V20, count, metav20)

    print("left out of the 8086 suite:")
    for f, why in sorted(SKIP_FILES_8086.items()):
        print("  %-5s %s" % (f, why))


if __name__ == "__main__":
    main()

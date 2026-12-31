#!/usr/bin/env python3
"""
Builds tests/singlestep/data/SUITE from a SingleStepTests suite of tests
captured from a real CPU (https://github.com/SingleStepTests, Daniel Balsom):
see README.md for the suites, their versions and their licences.

From each test file it takes COUNT tests, spread evenly over the file (or all
of them, if there are not that many), another COUNT of those past the first
5000, which are written for special cases, and writes them in the same MOO format.
The tests of EXTRA, below, are kept too. Nothing is changed in the tests kept;
what is left out of each is what the tests here do not use:

  - CYCL, the bus cycles (most of the size);
  - QUEU, the prefetch queue;
  - GMET, how the test generator made the test.

The tests in the suite's revocation list (tests its author withdrew) are left
out. A file's masks of undefined flags (RMSK, RM32), whether for the whole
file or for one test, and the exception a test ends in (EXCP) are kept.

The 80386 suite gives the undefined flags of its two-byte opcodes (BSF, BT,
SHLD, IMUL...) only in its table 80386.csv: with it as the last argument, a
file that has no mask gets its instruction's (f_umask).

Usage:
  sample.py SUITE_DIR OUT_DIR COUNT [REVOCATION_LIST [80386.csv]]

SUITE_DIR holds the suite's *.MOO.gz files. The files are someone else's data:
run this with python3 -I, and not from inside SUITE_DIR.
"""

import csv
import gzip
import os
import re
import struct
import sys

DROP = (b"CYCL", b"QUEU", b"GMET")
RANDOM_TESTS = 5000

# Tests to keep whatever COUNT is, by their index in the suite: cases that few of
# them have and that found a bug in MetaPC. By the name of OUT_DIR and the file.
EXTRA = {
    # AAM 0, a divide error
    ("80286", "D4"): (862, 945),
    ("80386", "D4"): (56, 722),
    # a far pointer, or BOUND's limits, whose second half wraps to offset 0
    ("80286", "62"): (3983,),
    ("80286", "C4"): (2751, 3993),
    ("80286", "C5"): (2743, 4115),
    ("80386", "62"): (1725,),
    ("80386", "C4"): (909,),
    ("80386", "C5"): (901,),
    ("80386", "0FB2"): (1890,),
    ("80386", "0FB4"): (1874,),
    ("80386", "0FB5"): (1882,),
    ("80386", "660FB2"): (1261,),
    ("80386", "660FB4"): (1245,),
    ("80386", "660FB5"): (1237,),
}


def chunks(data, pos=0):
    """Yield (type, payload) for the chunks in data from pos on."""
    while pos + 8 <= len(data):
        length = struct.unpack_from("<I", data, pos + 4)[0]
        yield data[pos:pos + 4], data[pos + 8:pos + 8 + length]
        pos += 8 + length


def chunk(ctype, payload):
    return ctype + struct.pack("<I", len(payload)) + payload


def strip(ctype, payload):
    """The chunk without what the tests here do not use."""
    if ctype in (b"INIT", b"FINA"):
        payload = b"".join(chunk(t, p) for t, p in chunks(payload) if t not in DROP)
    return chunk(ctype, payload)


def spread(tests, count):
    """count of the tests, evenly spaced."""
    if len(tests) <= count:
        return tests
    return [tests[i * len(tests) // count] for i in range(count)]


def csv_masks(path):
    """The flag masks of the 80386 suite's table, by opcode ("0FBC", "F7.4")."""
    masks = {}
    with open(path, newline="") as f:
        for row in csv.DictReader(f):
            if row["f_umask"]:
                masks[row["op"] + ("." + row["ex"] if row["ex"] else "")] = int(row["f_umask"], 16)
    return masks


def sample(src, dst, count, revoked, masks):
    with gzip.open(src, "rb") as f:
        data = f.read()
    head, tests = [], []
    for ctype, payload in chunks(data):
        if ctype != b"TEST":
            head.append((ctype, payload))
            continue
        hashes = [p for t, p in chunks(payload, 4) if t == b"HASH"]
        if not any(h.hex() in revoked for h in hashes):
            tests.append(payload)
    if masks and not any(ctype == b"RM32" for ctype, _ in head):
        # the opcode without its size prefixes; register 17 of an RM32 is EFLAGS
        opcode = re.sub("^(67)?(66)?", "", os.path.basename(src).split(".MOO")[0])
        if opcode in masks:
            head.append((b"RM32", struct.pack("<II", 1 << 17, 0xFFFF0000 | masks[opcode])))
    # The 8088 suite's files hold 5000 random tests, and some of them more tests
    # after those, written for one special case each: both kinds are sampled.
    every = tests
    tests = spread(tests[:RANDOM_TESTS], count) + spread(tests[RANDOM_TESTS:], count)

    extra = EXTRA.get((os.path.basename(os.path.dirname(dst)), os.path.basename(dst).split(".MOO")[0]), ())
    index = {struct.unpack_from("<I", t)[0] for t in tests}
    tests += [t for t in every if struct.unpack_from("<I", t)[0] in extra and struct.unpack_from("<I", t)[0] not in index]

    out = b""
    for ctype, payload in head:
        if ctype == b"MOO ":
            payload = payload[:4] + struct.pack("<I", len(tests)) + payload[8:]
        elif ctype == b"META":  # test_ct
            payload = payload[:15] + struct.pack("<I", len(tests)) + payload[19:]
        out += chunk(ctype, payload)
    for t in tests:
        body = b"".join(strip(ct, p) for ct, p in chunks(t, 4) if ct not in DROP)
        out += chunk(b"TEST", t[:4] + body)
    with open(dst, "wb") as raw, gzip.GzipFile(filename="", fileobj=raw, mode="wb", mtime=0) as f:
        f.write(out)
    return len(tests)


def main():
    if len(sys.argv) < 4:
        print(__doc__)
        sys.exit(2)
    src, dst, count = sys.argv[1], sys.argv[2], int(sys.argv[3])
    revoked = set()
    if len(sys.argv) > 4:
        with open(sys.argv[4]) as f:
            revoked = {line.strip().lower() for line in f if line.strip() and line[0] != "#"}
    masks = csv_masks(sys.argv[5]) if len(sys.argv) > 5 else {}
    os.makedirs(dst, exist_ok=True)
    files = sorted(f for f in os.listdir(src) if f.endswith(".MOO.gz"))
    total = sum(sample(os.path.join(src, f), os.path.join(dst, f), count, revoked, masks) for f in files)
    print("%s: %d tests in %d files" % (dst, total, len(files)))


if __name__ == "__main__":
    main()

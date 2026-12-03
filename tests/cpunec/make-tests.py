#!/usr/bin/env python3
"""
Builds tests/cpunec/data from the SingleStepTests suite for the NEC V20
(https://github.com/SingleStepTests/v20, MIT licence, Daniel Balsom), captured
from a real V20, for the V20/V30 core (plugins/lua/nec.lua).

Every opcode file of the suite's native mode is used. For each one the script
keeps the first COUNT tests (by their index), and writes them back in the same
MOO format with:

  - the CYCL (bus cycles) and QUEU (prefetch queue) chunks removed: the core's
    clock counts are approximate (taken from these cycles, see nec.lua), and
    the files are much smaller without them;
  - an RMSK chunk in the final state with the mask of the flags the suite's
    metadata.json says the instruction leaves undefined;
  - an MMSK chunk (not part of the MOO format; readers skip chunks they do not
    know) listing memory bytes whose value is only partly defined: the flags a
    divide error pushes on the stack, which hold the instruction's undefined
    flags. Each entry is a uint32 address and a uint8 mask of the bits to
    compare.

No test is left out for being V20-specific: the core is a V20.

Usage:
  make-tests.py SUITE_V20_DIR [COUNT]

where the directory holds the suite's binary test files (*.MOO.gz, from
v20/v1_native_binary) and its metadata.json (from v20/v1_native).
"""

import importlib.util
import json
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
OUT = os.path.join(HERE, "data", "v20")

# The MOO reading and writing of the 80186 tests' script
_spec = importlib.util.spec_from_file_location("make186", os.path.join(HERE, "..", "cpu186", "make-tests.py"))
make186 = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(make186)


def main():
    if len(sys.argv) < 2:
        print(__doc__)
        sys.exit(2)
    src = sys.argv[1]
    count = int(sys.argv[2]) if len(sys.argv) > 2 else 200
    metadata = json.load(open(os.path.join(src, "metadata.json")))
    files = sorted(f[:-len(".MOO.gz")] for f in os.listdir(src) if f.endswith(".MOO.gz"))
    os.makedirs(OUT, exist_ok=True)
    total = 0
    for opcode_file in files:
        header, meta, tests = make186.read_moo(os.path.join(src, opcode_file + ".MOO.gz"))
        fmask = make186.flags_mask(metadata, opcode_file)
        kept = tests[:count]
        for t in kept:
            t["flags_mask"] = fmask
            if make186.exception_taken(t) and fmask != 0xFFFF:
                final = dict(t["init"]["regs"], **t["final"]["regs"])
                a = (final["ss"] << 4) + ((final["sp"] + 4) & 0xFFFF)
                t["mem_mask"] = [(a & 0xFFFFF, fmask & 0xFF), ((a + 1) & 0xFFFFF, fmask >> 8)]
        make186.write_moo(os.path.join(OUT, opcode_file + ".MOO.gz"), header, meta, kept)
        total += len(kept)
    print("v20: %d tests in %d files" % (total, len(files)))


if __name__ == "__main__":
    main()

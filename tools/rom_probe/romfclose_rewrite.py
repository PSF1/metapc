#!/usr/bin/env python3
"""Routes the closing of every ROM file through romfclose().

The ROM probe (--probe-roms) hands out stand-in files and needs to see how far each one was
read before it is closed. This script finds, function by function, the variables that receive
a romfopen() result and turns their fclose(var) calls into romfclose(var). Files written with
romfopen(..., "wb") (debug dumps) are left alone.

Run it from the repository root after adding code that opens ROM files:
    python tools/rom_probe/romfclose_rewrite.py          (rewrites)
    python tools/rom_probe/romfclose_rewrite.py --check  (exit 1 if something is left to rewrite)
"""
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
SKIP = {ROOT / "src/flash/rom.c"}  # defines romfopen()/romfclose() itself

OPEN_RE = re.compile(r"\b(\w+)\s*=\s*romfopen\s*\(([^;]*)\)\s*;")
DECL_OPEN_RE = re.compile(r"\bFILE\s*\*\s*(\w+)\s*=\s*romfopen\s*\(([^;]*)\)\s*;")


def functions(text):
    """Yields (start, end) spans of top-level brace blocks."""
    depth = 0
    start = None
    i = 0
    in_str = in_chr = in_line = in_block = False
    while i < len(text):
        c = text[i]
        nxt = text[i + 1] if i + 1 < len(text) else ""
        if in_line:
            if c == "\n":
                in_line = False
        elif in_block:
            if c == "*" and nxt == "/":
                in_block = False
                i += 1
        elif in_str:
            if c == "\\":
                i += 1
            elif c == '"':
                in_str = False
        elif in_chr:
            if c == "\\":
                i += 1
            elif c == "'":
                in_chr = False
        elif c == "/" and nxt == "/":
            in_line = True
        elif c == "/" and nxt == "*":
            in_block = True
            i += 1
        elif c == '"':
            in_str = True
        elif c == "'":
            in_chr = True
        elif c == "{":
            if depth == 0:
                start = i
            depth += 1
        elif c == "}":
            depth -= 1
            if depth == 0 and start is not None:
                yield start, i + 1
                start = None
        i += 1


def rom_vars(body):
    names = set()
    for rx in (OPEN_RE, DECL_OPEN_RE):
        for m in rx.finditer(body):
            if '"wb"' in m.group(2) or '"w"' in m.group(2):
                continue
            names.add(m.group(1))
    return names


def rewrite(text):
    out = []
    last = 0
    count = 0
    for start, end in functions(text):
        body = text[start:end]
        names = rom_vars(body)
        if names:
            pat = re.compile(r"(?<![\w.>])fclose\s*\(\s*(" + "|".join(sorted(names)) + r")\s*\)")
            body, n = pat.subn(r"romfclose(\1)", body)
            count += n
        out.append(text[last:start])
        out.append(body)
        last = end
    out.append(text[last:])
    return "".join(out), count


def main():
    check = "--check" in sys.argv
    total = 0
    for path in sorted((ROOT / "src").rglob("*.c")):
        if path in SKIP:
            continue
        text = path.read_bytes().decode("utf-8", errors="surrogateescape")  # keeps CRLF
        if "romfopen" not in text:
            continue
        new, n = rewrite(text)
        if n:
            total += n
            print(f"{path.relative_to(ROOT)}: {n} fclose -> romfclose")
            if not check:
                path.write_bytes(new.encode("utf-8", errors="surrogateescape"))
    if check and total:
        print("ROM files still closed with fclose(): run tools/rom_probe/romfclose_rewrite.py")
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())

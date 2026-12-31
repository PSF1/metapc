# Tests captured from real CPUs

`data/` holds selections of the [SingleStepTests](https://github.com/SingleStepTests) suites by
Daniel Balsom. Each test gives the registers and the memory before one instruction, and what a real
chip left after it. They check that MetaPC's cores do what the chip does, not only that they agree
with each other.

| Directory | Suite, version read | Chip | Tests here | Run on |
|---|---|---|---|---|
| `data/8088` | [8088](https://github.com/SingleStepTests/8088) v3, commit `d9d99b76` | AMD D8088 | 32,311 in 317 files | 8088 and 8086: the C core and `plugins/cpu/808x` |
| `data/80286` | [80286](https://github.com/SingleStepTests/80286) v1.1.0, commit `9cfe9fa1` | Harris N80C286-12, real mode | 32,602 in 326 files | 286: the interpreter, the one core it has |
| `data/80386` | [80386](https://github.com/SingleStepTests/80386) v1.0.0, commit `96d4dca7` | Intel 386EX (KU80C386EX33), real mode | 47,052 in 941 files | 386DX: the interpreter and the dynarec, each in the C core and in `plugins/cpu/386` |

The suite's README says that its core tests give the same registers, memory and exceptions as the
8086 suite, captured from an Intel P80C86A-2: one set serves both chips. The tests of the 80186 and of the
NEC V20 are in [`../cpu186`](../cpu186/README.md) and [`../cpunec`](../cpunec/README.md).

The files of the 8088 and the 80286 are under the MIT licence, and those of the 80386 are in the public
domain, with the suite's software under the MIT licence (the `LICENSE` in each directory).
[`sample.py`](sample.py) made them from the suites' own files: it says what it keeps and what it leaves out.

```
python3 -I tests/singlestep/sample.py path/to/8088/v3/full/core tests/singlestep/data/8088 100 path/to/8088/v3/revocation_list.txt
python3 -I tests/singlestep/sample.py path/to/80286/v1_real_mode tests/singlestep/data/80286 100 path/to/80286/revocation_list.txt
python3 -I tests/singlestep/sample.py path/to/80386/v1_ex_real_mode tests/singlestep/data/80386 50 path/to/80386/revocation_list.txt path/to/80386/80386.csv
```

## What is compared

Every register, and every byte of memory the test lists. The flags a test's instruction leaves
undefined are left out as the suite's own masks say (RMSK and RM32), also in the flags that an
exception pushes on the stack. The 80386 suite has no mask in the files of BT, BTS, BTR, BTC, SHLD, SHRD,
IMUL (0Fh AFh), BSF and BSR: theirs come from its table `80386.csv`. Clock counts are not compared, and are not in the files.

## Running them

```
tests/test-88 ../tests/singlestep/data --core c
tests/test-88 ../tests/singlestep/data --core plugin --cpu 8086 --only 8088/F6 -v
tests/test-386 singlestep 80286 ../tests/singlestep/data --cpu 286:286/12 --core interp \
        --known ../tests/singlestep/known-80286.txt
tests/test-386 singlestep 80386 ../tests/singlestep/data --cpu i386DX:i386DX/33 --core dynarec \
        --known ../tests/singlestep/known-80386.txt --only 80386/0FA --all
```

On the dynarec each test runs three times from the same state: the first is interpreted, the second
compiles the block and the third, recompiled, is the one compared. The summary says how many did run
recompiled. Protected mode is in none of the suites: `test-386 check pmode` covers it, from the manuals.

The runner also takes a suite's original files: put them in a directory with the name of the one
in `data/` (`8088`, `80286`, `80386`), and give the directory above it.

## Known differences

`--known FILE` gives the tests that are known to fail, by file and by the number each test has
in its suite, with the reason for each group. A test that fails and is not listed is an error, and so
is a listed test that passes. `--list-failures` prints the failures as lines for that file.

[`known-80286.txt`](known-80286.txt) and [`known-80386.txt`](known-80386.txt) are those lists. The largest group
in both is one difference: the cores do not raise an exception when a word crosses the end of a segment
in real mode.

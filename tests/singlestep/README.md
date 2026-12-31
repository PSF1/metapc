# Tests captured from real CPUs

`data/` holds selections of the [SingleStepTests](https://github.com/SingleStepTests) suites by
Daniel Balsom. Each test gives the registers and the memory before one instruction, and what a real
chip left after it. They check that MetaPC's cores do what the chip does, not only that they agree
with each other.

| Directory | Suite, version read | Chip | Tests here | Run on |
|---|---|---|---|---|
| `data/8088` | [8088](https://github.com/SingleStepTests/8088) v3, commit `d9d99b76` | AMD D8088 | 32,311 in 317 files | 8088 and 8086: the C core and `plugins/cpu/808x` |

The suite's README says that its core tests give the same registers, memory and exceptions as the
8086 suite, captured from an Intel P80C86A-2: one set serves both chips. The tests of the 80186 and of the
NEC V20 are in [`../cpu186`](../cpu186/README.md) and [`../cpunec`](../cpunec/README.md).

The files are under the MIT licence (the `LICENSE` in each directory).
[`sample.py`](sample.py) made them from the suites' own files: it says what it keeps and what it leaves out.

```
python3 -I tests/singlestep/sample.py path/to/8088/v3/full/core tests/singlestep/data/8088 100 path/to/8088/v3/revocation_list.txt
```

## What is compared

Every register, and every byte of memory the test lists. The flags a test's instruction leaves
undefined are left out as the suite's own masks say (RMSK and RM32), also in the flags that an
exception pushes on the stack. Clock counts are not compared, and are not in the files.

## Running them

```
tests/test-88 ../tests/singlestep/data --core c
tests/test-88 ../tests/singlestep/data --core plugin --cpu 8086 --only 8088/F6 -v
```

The runner also takes a suite's original files: put them in a directory with the name of the one
in `data/` (`8088`), and give the directory above it.

## Known differences

`--known FILE` gives the tests that are known to fail, by file and by the number each test has
in its suite, with the reason for each group. A test that fails and is not listed is an error, and so
is a listed test that passes. `--list-failures` prints the failures as lines for that file.

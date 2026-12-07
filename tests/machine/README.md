# C CPU plugins in emulated machines

`cplugin_machines.py` boots whole machines on the C CPU plugins and on
MetaPC's built-in cores and compares them. It needs no ROM: each machine
boots the MetaPC test BIOS (`src/testbios`) as its custom BIOS and shows its
screen in MetaPC's own font.

```
python tests/machine/cplugin_machines.py build/dist/bin/pcem.exe
python tests/machine/cplugin_machines.py build/dist/bin/pcem.exe --only k6 --keep
```

The executable must be an installed MetaPC (`ninja -C build install`), so it
finds its C plugins, their SDK and TinyCC's files. Each machine runs from a
folder of its own (a temporary one, or `--work DIR`): its configuration,
log, NVR and screen. The script drives it through the MCP server
(`--mcp --mcp-paused`) at unlimited speed, so a window opens for a few
seconds per machine.

GitHub Actions (`.github/workflows/build.yml`) runs it after every build on
Linux (under Xvfb) and Windows, x86-64 and ARM64, and on macOS ARM64, on the
package just made (AppImage, zip), unpacked, not on the build tree: it is the
release check, so a package that cannot start is neither uploaded nor
published. MetaPC gets 2 minutes to answer each request, then it is killed
(a missing library can stop it on a message box). When it fails, the
machines' folders are kept as an artifact.

| Machine | CPU | Core | Compared with |
|---|---|---|---|
| `ref-8088` | IBM XT, 8088/8 | built-in | the BIOS's own expected hashes |
| `ref-k6` | FIC VA-503+, K6-2/300 | built-in dynarec | the same |
| `8088` | IBM XT, 8088/8 | plugin 808x | `ref-8088` |
| `80188` | IBM XT, 80188/8 | plugin 186 | 8086 part: `ref-8088`; 186 part: `ref-k6` |
| `v20` | IBM XT, V20/8 | plugin nec | the same |
| `k6` | FIC VA-503+, K6-2/300 | plugin k6 | `ref-k6`, every part |

The built-in core runs a reference machine because the test puts a
`plugin.ini` with `enabled = 0` in that machine's own plugin folder, which
turns the installed plugin of that name off. The script also checks the log
to confirm the plugin was compiled, or that no plugin was. A machine fails
when its CPU is not the one asked for, the BIOS does not finish, reports a
failure (unexpected interrupts included), or a hash differs.

The first runs found these bugs, all fixed in the built-in cores and in
the plugins' copies:

- `trap`, a local in the 808x plugin, was also the name of one of MetaPC's
  variables (`c-exports.h`), which crashed every machine with an 8088.
- 808x: RCL/RCR word by CL left the wrong CF; IDIV r8 took AX as unsigned;
  IMUL r8 set CF/OF whenever AH was not 0; AAM/AAD set SF/ZF/PF from AX;
  ADC/SBB left the carry in out of AF.
- 386 cores: AAM/AAD set SF/ZF/PF from AX; ADC's AF was wrong when the
  second operand's low nibble was F and a carry came in.

To find where two machines part, compare the BIOS's hash logs (see
`src/testbios/README.md`).

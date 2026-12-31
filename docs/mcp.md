# Driving a Machine through MCP

MetaPC has a built-in [Model Context Protocol](https://modelcontextprotocol.io) server. An MCP client
(Claude Code, or any other) can use it to drive an emulated PC as its user would, and to look inside it.

## Setting it up

### The launcher (recommended)

Configure `pcem --mcp` as a stdio MCP server. For Claude Code:

```
claude mcp add metapc -- "C:\path\to\MetaPC\bin\pcem.exe" --mcp
```

(add `--data-dir <folder>` after `--mcp` if your data folder is not the usual one).

The launcher has no window. Its tools `list_machines` and `start_machine` start one of your machines in its
own process, with its window as usual, and every other tool then acts on that machine. When the client
goes away, a machine it started is stopped cleanly.

`start_machine` takes:
- `paused`: start before the first instruction runs, for runs that must be repeatable;
- `show_on_desktop` (Windows): start the machine through the Task Scheduler in the session of the user
  logged on at the desktop, so its window shows there even when the client runs elsewhere (over SSH).

`attach` drives a machine that is already running with `--mcp-port`, and `detach` lets go of it.

### One machine directly

- `pcem --config machine.cfg --mcp`: the protocol on stdin and stdout. Closing stdin stops the machine.
- `pcem --config machine.cfg --mcp-port N`: on `http://127.0.0.1:N/mcp` (MCP's Streamable HTTP transport,
  answers as JSON). Only local connections, and requests from web pages of other sites are refused.
- `--mcp-paused` with either: start paused.

While driven through MCP, the machine window has an **Agent** panel under the controls: a small pixel-art face
that shows what the agent is doing. It looks at the screen during a screenshot, sticks its tongue out while
typing, follows the mouse, sweats through long waits, gets dizzy on a reset, frowns at errors and falls asleep
when the agent goes quiet. Under it, the last tool called and how many calls there have been.

While driven through MCP, error messages that would open a message box only go to the log and stderr, so
nothing waits for someone to click OK.

## Tools

| Tool | What it does |
|------|--------------|
| `status` | Machine, model, CPU, memory, running or paused, emulated time, speed, video mode, process id |
| `screenshot` | The emulated frame as a PNG image (and optionally saved to a file) |
| `read_text_screen` | The text mode screen as text (code page 437 shown as Unicode), video mode, cursor; `attributes` adds the colours |
| `wait_for_text` | Waits, in emulated time, until a string or regex is on a row of the text screen |
| `send_keys` | Key combinations (`F1`, `Enter`, `Ctrl+Alt+Del`, `Shift+Tab`, `0x..` for a raw key code) and text to type (US layout) |
| `mouse_move` | Moves the mouse by dx, dy (relative), keeping the buttons as they are |
| `mouse_click` | Clicks (left, right, middle; double), after an optional move |
| `mouse_button` | Presses or releases a button, for dragging |
| `mouse_scroll` | Turns the wheel |
| `insert_floppy` / `eject_floppy` | Floppy images in A: and B: |
| `insert_cdrom` / `eject_cdrom` | CD-ROM images; for a recorder, also blank CDs and DVDs (`blank`: `cd-r` ... `dvd+r-dl`), of two sides with `double_sided` |
| `flip_cdrom` | Turns over the double-sided DVD in the drive |
| `list_media` | What is in the drives |
| `pause` / `resume` | Stops and restarts emulated time |
| `run_for` | Runs a number of emulated milliseconds, then pauses |
| `reset` | `hard` (power cycle), `soft` (reset button) or `ctrl_alt_del` |
| `speed` | 1-64 times real time, or `unlimited` |
| `stop` | Shuts the machine down as closing its window does: CMOS, configuration and disk images saved |
| `read_registers` | General registers, EIP, flags, segments with their base and limit, control registers, mode |
| `read_memory` / `write_memory` | Physical memory, as the CPU sees it (`0xF0000`, `F0000h` or `F000:FFF0`) |
| `read_port` / `write_port` | I/O port accesses, as the CPU would make them: 8 bits (`bytes`), or 16 or 32 with `width` (`values`; PCI configuration through 0xCF8/0xCFC needs 32) |
| `watch_ports` | Starts recording the machine's accesses to ports or ranges (`0x60-0x64`, `3F8h-3FFh`), reads, writes or both; `log_size` accesses kept (default 4096) |
| `read_port_log` | The accesses recorded since the last call, oldest first: number, emulated time, CS:IP, in or out, port, width, value; how many were dropped while the log was full; up to `max` in a call (default 1000, 10000 at most), and how many are left for the next one; `format: json` for a program |
| `unwatch_ports` | Stops recording some ports, or all |
| `read_sound` | The machine's output over the last `ms` (up to 2000) of emulated time, as its sound devices mixed it: 48 kHz stereo 16-bit in base64, and the peaks |
| `read_cmos` / `write_cmos` | The 128 bytes of CMOS; `fix_checksum` recomputes the AT checksum (0x10-0x2D, at 0x2E) |
| `log_tail` | The end of the machine's log |
| `ui_windows` | The machine's own windows on the host: its main window, the settings dialog, message boxes, file dialogs, each with an id and whether a dialog blocks it |
| `ui_tree` | The controls of one of those windows (id, kind, label, value, items; the items of its trees); `menus` lists every menu item |
| `ui_act` | Uses a control as a person would: `click`, `select`, `set_text`, `check`, `tree_select`, `menu` (`"System > Hard Reset"`), `close` |
| `ui_screenshot` | A picture of one of those windows |

## Things to know

The guest behaves like a real PC, and some things a person never notices matter to an agent:

- **Emulated time.** Waits and key timings are in emulated time, which only passes while the machine runs.
  With `paused` and `run_for` the same steps give the same result every time.
- **Keys pressed too early.** Many BIOSes and programs empty the keyboard buffer right after printing a
  prompt. A key sent the moment `wait_for_text` sees "Press <F1>" can be lost: run 200-500 ms first.
- **Typing ahead.** DOS shells that reload from disk after each command (FreeDOS's FreeCOM without XMS, for
  one) drop what is typed meanwhile. Wait for the prompt before typing the next command.
- **The mouse is relative.** The emulated mouse sends movements, not positions; how far the pointer goes is
  up to the guest's driver. With the default `step` of 2 mickeys, Windows 95 moved the pointer one pixel per
  mickey; with steps of 3 or more its acceleration doubled the moves. Move, take a screenshot, correct.
- **The text page** read is the one on the screen, also when a program (a Linux console) scrolls by moving the
  CRTC start address. On the built-in video of a few old machines (PCjr, Tandy, PC1512...) it is the BIOS's
  active page.
- **Graphics modes** have no text to read: `read_text_screen` says so; use `screenshot`.
- **Speed.** `speed unlimited` makes boots fast. Set it back to 1 before typing or moving the mouse, so the
  guest sees ordinary timing.
- **Watching ports.** `read_port_log` shows each access as the CPU makes it: a 16-bit `IN` is one access,
  even where MetaPC hands it to a device a byte at a time; an 8088, whose bus is 8 bits wide, makes two.
  CS:IP is the instruction's (its first prefix). The tool's own `read_port` and `write_port` are left out. When
  the log is full the first accesses stay and the later ones are only counted, so read it often or give a
  bigger `log_size`. While no port is watched, the I/O paths cost one test of a pointer more than before.
- **The machine's own windows.** The settings dialog opens from the machine window's `Misc > Machine`
  status window, menu `Configure > Machine`. An action that opens a modal dialog (the settings dialog, a
  confirmation, a file dialog) answers before the dialog closes; list it with `ui_windows` and `ui_tree`.
  Control ids (`c12`, `h1a2b`) last until the window changes: list again after each action. Message boxes and
  file dialogs are Windows' own, with Windows' language on their buttons ("Aceptar", "Cancelar").

## How it works

The server lives in `src/mcp/`. Its threads never touch the machine directly: what reads or changes it is
queued and run by the emulation thread between two 10 ms slices (`mcp-emu.c`), so the CPU and the devices
are never caught halfway. Keys and mouse moves are held for whole slices, like a person's, and enter through
the same paths as the host's keyboard and mouse. The screenshot is the frame the video card drew, before any
colour filter or CRT effect.

The `ui_*` tools (`src/wx-ui/wx-mcp-ui.cc`) run on the interface's thread, as the wxWidgets handlers they
call expect, with a time limit. A dialog of Windows' own (a message box, a file dialog) blocks that thread
while it is open, so those are read and used through Win32 from the server's thread; a message box's text
comes from Windows' accessibility API.

Watched port accesses go through `io_watch_hook` (`src/io.c`), set only while a port is watched; the hook
records into a bounded log (`mcp-portlog.c`) on the emulation thread, and `read_port_log` takes them out
between two slices.

Tests: `ctest -R mcp` checks the JSON, the loopback HTTP and the port access log. `tests/mcp/boot_test.py`
boots a real machine through `--mcp` (on the free Bochs BIOS, or on a machine of yours with its ROMs), and
`tests/machine/port_watch.py` checks `watch_ports` and `read_port_log` on the test BIOS.

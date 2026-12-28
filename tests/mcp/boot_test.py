#!/usr/bin/env python3
"""Boot test through the MCP server: starts a machine with --mcp, waits for
its BIOS text, presses keys and reads the screen back.

Without a configuration it needs no ROM: it makes an AMI 386 machine of its
own, with the free Bochs BIOS MetaPC ships (bios/bochs) and the "VGA (free
BIOS)" card, in a temporary folder, and checks:

- the boot ends on "No bootable device" (the machine has no drives);
- read_text_screen follows the CRTC start address and cursor, also when the
  BIOS data area does not know of them (a Linux console scrolls that way);
- read_cmos and write_cmos: CMOS 3Fh bit 0 is the Bochs BIOS's fast boot,
  which skips its boot menu; the test clears it and reads it back;
- reset (hard): the CMOS keeps the change, so the BIOS offers its menu;
- send_keys: F12 opens the menu ("Select boot device");
- read_text_screen, then stop, and MetaPC exits with 0.

The executable must be an installed MetaPC (ninja -C build install, or a
package), which has the free video BIOS in its bios/video folder.

  python tests/mcp/boot_test.py PCEM_EXE [--work DIR] [--keep]

With a configuration it boots that machine instead (its ROMs are needed),
and the steps come from the options. Use a machine whose disk images you can
lose (the test may write to them), or none:

  python tests/mcp/boot_test.py PCEM_EXE MACHINE.cfg
         [--expect REGEX] [--keys KEY ...] [--then-expect REGEX]
         [--data-dir DIR] [--timeout-ms N]

Example, an AMI 386 with an uninitialised CMOS, which stops at "Press <F1>":

  python tests/mcp/boot_test.py build/dist/bin/pcem.exe ~/.pcem/configs/mcptest.cfg \\
         --expect "Press <F1>" --keys F1 --then-expect "SETUP"

Exit status 0 when every step passed.
"""
import argparse
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
import threading
import time

HERE = os.path.dirname(os.path.abspath(__file__))
BOCHS_BIOS = os.path.join(HERE, "..", "..", "bios", "bochs", "bochs-legacy-2.8-metapc.bin")

# Wall-clock seconds MetaPC gets to answer one request: a package that lacks
# a library can stop it on a message box before it answers anything.
REQUEST_SECONDS = 120


def sample_hung(proc, folder):
    """On macOS, before a MetaPC that hangs is killed: the stacks of all its
    threads, from the system's sample tool, into folder/hang-PID.txt and the
    output (as in tests/machine/cplugin_machines.py). Elsewhere nothing."""
    if sys.platform != "darwin" or proc.poll() is not None:
        return
    path = os.path.join(folder, f"hang-{proc.pid}.txt")
    try:
        r = subprocess.run(["sample", str(proc.pid), "3", "-file", path],
                           capture_output=True, text=True, timeout=60)
    except (OSError, subprocess.TimeoutExpired) as e:
        print(f"sample of the hung MetaPC failed: {e}", flush=True)
        return
    if r.returncode != 0 or not os.path.exists(path):
        print(f"sample of the hung MetaPC failed ({r.returncode}): {r.stderr.strip()}", flush=True)
        return
    with open(path, errors="replace") as f:
        print(f"MetaPC (pid {proc.pid}) hung, the stacks of its threads ({path}):\n{f.read()}", flush=True)


class McpClient:
    def __init__(self, cmd, log=None):
        self.proc = subprocess.Popen(cmd, stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=log)
        self.next_id = 0
        self.timed_out = False
        # The hang dump goes next to the log, if there is one.
        name = getattr(log, "name", None)
        self.folder = os.path.dirname(os.path.abspath(name)) if isinstance(name, str) else tempfile.gettempdir()

    def _kill(self):
        self.timed_out = True
        sample_hung(self.proc, self.folder)
        self.proc.kill()

    def _send(self, msg):
        self.proc.stdin.write((json.dumps(msg) + "\n").encode())
        self.proc.stdin.flush()

    def request(self, method, params=None):
        self.next_id += 1
        msg = {"jsonrpc": "2.0", "id": self.next_id, "method": method}
        if params is not None:
            msg["params"] = params
        watchdog = threading.Timer(REQUEST_SECONDS, self._kill)
        watchdog.start()
        try:
            self._send(msg)
            line = self.proc.stdout.readline()
        except OSError:
            line = b""
        finally:
            watchdog.cancel()
        if not line:
            if self.timed_out:
                raise RuntimeError(f"MetaPC did not answer {method} in {REQUEST_SECONDS} s and was killed")
            raise RuntimeError(f"MetaPC exited (code {self.proc.wait(10)}) during {method}")
        answer = json.loads(line)
        if "error" in answer:
            raise RuntimeError(f"{method}: {answer['error']}")
        return answer["result"]

    def notify(self, method):
        self._send({"jsonrpc": "2.0", "method": method})

    def tool(self, name, **args):
        result = self.request("tools/call", {"name": name, "arguments": args})
        text = "".join(c.get("text", "") for c in result.get("content", []) if c["type"] == "text")
        return not result.get("isError", False), text

    def close(self):
        try:
            self.proc.stdin.close()
        except OSError:
            pass
        try:
            return self.proc.wait(60)
        except subprocess.TimeoutExpired:
            sample_hung(self.proc, self.folder)
            self.proc.kill()
            return None


def write_free_bios_config(path):
    keys = {"model": "ami386dx", "cpu_manufacturer": 0, "cpu": 3, "fpu": "builtin", "cpu_use_dynarec": 0,
            "gfxcard": "vga_free", "sndcard": "none", "mem_size": 4096, "hdd_controller": "none",
            "drive_sounds": 0, "disc_a": "", "disc_b": "",
            "custom_bios": os.path.abspath(BOCHS_BIOS).replace("\\", "/"), "custom_bios_model": "ami386dx"}
    with open(path, "w") as f:
        for k, v in keys.items():
            f.write(f"{k} = {v}\n")


def cmos_byte(dump, offset):
    """The byte at offset in read_cmos's hex dump (lines "00000030  xx xx ...")."""
    for line in dump.splitlines():
        parts = line.split()
        if len(parts) > 16 and int(parts[0], 16) == offset & ~15:
            return int(parts[1 + (offset & 15)], 16)
    return None


class Run:
    def __init__(self, client):
        self.c = client
        self.ok = True

    def step(self, what, passed, text=""):
        print(f"[{'PASS' if passed else 'FAIL'}] {what}")
        if not passed:
            print(text)
            self.ok = False
        return passed

    def start(self):
        init = self.c.request("initialize", {"protocolVersion": "2025-06-18", "capabilities": {},
                                             "clientInfo": {"name": "boot_test", "version": "1"}})
        self.c.notify("notifications/initialized")
        self.step("initialize", init["serverInfo"]["name"] == "metapc", json.dumps(init))
        tools = [t["name"] for t in self.c.request("tools/list")["tools"]]
        self.step("tools/list", {"wait_for_text", "send_keys", "read_text_screen", "stop"} <= set(tools), str(tools))
        # The server answers before the emulation has started: wait until it runs (paused).
        for _ in range(300):
            _, status = self.c.tool("status")
            if "State: paused" in status:
                break
            time.sleep(0.1)
        return self.step("machine started paused", "State: paused" in status, status)

    def expect(self, regex, timeout_ms):
        passed, text = self.c.tool("wait_for_text", text=regex, regex=True, timeout_ms=timeout_ms)
        return self.step(f"screen shows /{regex}/", passed, text)

    def keys(self, keys):
        # Let the BIOS settle: it may flush the keyboard right after printing a prompt.
        self.c.tool("run_for", ms=500)
        self.c.tool("resume")
        passed, text = self.c.tool("send_keys", keys=keys)
        return self.step(f"keys {keys} pressed", passed, text)

    def finish(self):
        passed, text = self.c.tool("read_text_screen")
        if self.step("read_text_screen", passed, text):
            print(text)
        passed, text = self.c.tool("stop")
        self.step("stop", passed, text)


def scrolled_screen_step(run):
    """Shows the video memory from row 25 on, as a console that scrolls by moving the CRTC start address."""
    c = run.c
    c.tool("pause")
    start, cursor = 25 * 80, 25 * 80 + 3 * 80 + 5
    row = [b for ch in b"scrolled by the CRTC" for b in (ch, 7)]
    c.tool("write_memory", address=0xB8000 + start * 2, bytes=row)

    def crtc(start, cursor):
        for index, value in ((0x0C, start >> 8), (0x0D, start & 255), (0x0E, cursor >> 8), (0x0F, cursor & 255)):
            c.tool("write_port", port=0x3D4, bytes=[index])
            c.tool("write_port", port=0x3D5, bytes=[value])
    old = []
    for index in (0x0E, 0x0F):
        c.tool("write_port", port=0x3D4, bytes=[index])
        old.append(int(re.search(r"([0-9A-Fa-f]{2})h?\s*$", c.tool("read_port", port=0x3D5)[1].strip()).group(1), 16))
    crtc(start, cursor)
    _, text = c.tool("read_text_screen")
    lines = text.splitlines()
    run.step("read_text_screen follows the CRTC start address", lines[1].startswith("scrolled by the CRTC"), text)
    run.step("read_text_screen follows the CRTC cursor", "cursor at row 3 column 5 " in lines[0], text)
    crtc(0, old[0] << 8 | old[1])
    c.tool("resume")


def free_bios_steps(run, timeout_ms):
    c = run.c
    c.tool("speed", multiplier="unlimited")
    c.tool("resume")
    if not run.expect("No bootable device", timeout_ms):
        return
    scrolled_screen_step(run)
    passed, dump = c.tool("read_cmos")
    if not run.step("read_cmos", passed and cmos_byte(dump, 0x3F) is not None, dump):
        return
    passed, text = c.tool("write_cmos", offset=0x3F, bytes=[cmos_byte(dump, 0x3F) & ~1])
    run.step("write_cmos 3Fh: fast boot off", passed, text)
    passed, dump = c.tool("read_cmos")
    run.step("read_cmos: 3Fh bit 0 clear", passed and cmos_byte(dump, 0x3F) & 1 == 0, dump)
    passed, text = c.tool("reset", kind="hard")
    run.step("reset (hard)", passed, text)
    # The menu waits ~3 s of emulated time for F12. Slow down before the prompt,
    # not after it: at unlimited speed a slow host (the macOS runner) let those
    # seconds pass between two MCP requests, and the key came too late.
    c.tool("speed", multiplier=1)
    c.tool("resume")
    if run.expect("Press F12 for boot menu", timeout_ms):
        if run.keys(["F12"]):
            run.expect("Select boot device", timeout_ms)


def main():
    if hasattr(sys.stdout, "reconfigure"):
        sys.stdout.reconfigure(encoding="utf-8", errors="replace")  # the screen has box characters
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("pcem")
    ap.add_argument("config", nargs="?", help="a machine of your own (default: one with the free Bochs BIOS)")
    ap.add_argument("--expect", default="BIOS", help="regex on the screen after the boot (default BIOS)")
    ap.add_argument("--keys", nargs="*", default=[], help="keys to press then, such as F1 or Ctrl+Alt+Del")
    ap.add_argument("--then-expect", help="regex on the screen after the keys")
    ap.add_argument("--data-dir", help="with a configuration: MetaPC's data folder")
    ap.add_argument("--work", help="without one: the folder for the machine (default: a temporary one)")
    ap.add_argument("--keep", action="store_true", help="keep the temporary folder")
    ap.add_argument("--timeout-ms", type=int, default=30000, help="emulated time to wait for each text")
    a = ap.parse_args()

    pcem = os.path.abspath(a.pcem)
    work = None
    log = None
    if a.config:
        cmd = [pcem, "--config", os.path.abspath(a.config), "--mcp", "--mcp-paused"]
        if a.data_dir:
            cmd += ["--data-dir", os.path.abspath(a.data_dir)]
    else:
        work = os.path.abspath(a.work) if a.work else tempfile.mkdtemp(prefix="metapc-boot-test-")
        os.makedirs(work, exist_ok=True)
        config = os.path.join(work, "boot-test.cfg")
        write_free_bios_config(config)
        log = open(os.path.join(work, "stderr.txt"), "wb")
        cmd = [pcem, "--config", config, "--data-dir", work, "--mcp", "--mcp-paused"]

    client = McpClient(cmd, log)
    run = Run(client)
    try:
        if run.start():
            if a.config:
                client.tool("resume")
                if run.expect(a.expect, a.timeout_ms) and a.keys:
                    run.keys(a.keys)
                if a.then_expect:
                    run.expect(a.then_expect, a.timeout_ms)
            else:
                free_bios_steps(run, a.timeout_ms)
        run.finish()
    except RuntimeError as e:
        run.step("MCP request", False, str(e))
    finally:
        code = client.close()
        if log:
            log.close()
    run.step("process exited cleanly", code == 0, f"exit code {code}")
    if work and not a.work:
        if run.ok and not a.keep:
            shutil.rmtree(work, ignore_errors=True)
        else:
            print(f"Machine folder kept: {work}")
    return 0 if run.ok else 1


if __name__ == "__main__":
    sys.exit(main())

#!/usr/bin/env python3
"""C CPU plugins in whole emulated machines, with no ROM we may not ship.

Each machine boots the MetaPC test BIOS (src/testbios, MetaPC's own) as its
custom BIOS, through the MCP server, from a data folder of its own: no
ROMs, no NVR, no configuration of the user's. The test BIOS checks the CPU
and leaves hashes of what each part computed at 0000:0600; this compares
the plugins' hashes with those of MetaPC's built-in cores, run on the same
machines (the plugin turned off by a copy of its plugin.ini with
enabled = 0 in the data folder):

  8088 (plugin 808x)   against the built-in 8088 core
  80188 (plugin 186)   8086 part against the 8088, 186 part against the K6-2's
  V20 (plugin nec)     the same
  386 to P6            (plugins 386, 486, cyrix, winchip, pentium, k6, p6,
                       built on plugins/cpu/dynarec) a model of each kind on a
                       board for it, every hash against the same machine on
                       the built-in dynamic recompiler

  python tests/machine/cplugin_machines.py PCEM_EXE [--bios FILE]
         [--work DIR] [--only NAME ...] [--keep]

PCEM_EXE must find its C plugins and their SDK (an installed MetaPC, such as
build/dist/bin/pcem.exe). Exit status 0 when every machine passed.
"""
import argparse
import json
import os
import shutil
import subprocess
import sys
import tempfile
import threading
import time

HERE = os.path.dirname(os.path.abspath(__file__))
DEFAULT_BIOS = os.path.join(HERE, "..", "..", "src", "testbios", "metapc-test-bios.bin")

# The test BIOS's results (see src/testbios/testbios.S).
RESULTS = 0x600
HASHES = [("8086", 20), ("186", 24), ("386", 28), ("FPU", 32), ("MMX", 36), ("3DNow!", 40), ("protected mode", 44)]
CLASSES = {0: "8086", 1: "186", 2: "286", 3: "386+"}

# The CPU plugins: the log names the ones that ran (cores_run()).
CPU_PLUGINS = ["808x", "186", "nec", "386", "486", "cyrix", "winchip", "pentium", "k6", "p6"]

# board, graphics card, memory (KB)
XT = ("ibmxt", "cga", 640)
AT386 = ("ami386dx", "cga", 4096)
AT486 = ("ami486", "cga", 8192)
SS7 = ("fic_va503p", "cga", 16384)
SOCKET8 = ("vs440fx", "cga", 16384)
SLOT1 = ("ga686bx", "cga", 16384)

# name, board, CPU table (index among the board's makers), CPU index, CPU name, FPU, plugin that runs it,
# plugins turned off
# (a reference runs before the machines compared with it)
MACHINES = [("ref-8088", XT, 0, 2, "8088/8", "builtin", None, ["808x"])]
# the 386 to the P6: each against itself on the built-in core (ref-NAME)
DYNAREC_MACHINES = [
    ("386", AT386, 0, 3, "i386DX/33", "387", "386"),
    ("cx486dlc", AT386, 2, 1, "Cx486DLC/33", "387", "cyrix"),
    ("486", AT486, 0, 10, "i486DX2/66", "builtin", "486"),
    ("am486", AT486, 1, 12, "Am486DX4/120", "builtin", "486"),
    ("cx5x86", AT486, 2, 12, "Cx5x86/133", "builtin", "cyrix"),
    ("pentium", SS7, 0, 11, "Pentium MMX 233", "builtin", "pentium"),
    ("k6", SS7, 1, 7, "K6-2/300", "builtin", "k6"),
    ("winchip", SS7, 2, 5, "WinChip 2/240", "builtin", "winchip"),
    ("6x86", SS7, 3, 12, "6x86MX-PR233", "builtin", "cyrix"),
    ("pentiumpro", SOCKET8, 0, 3, "Pentium Pro 200", "builtin", "p6"),
    ("pentium2", SLOT1, 0, 6, "Pentium II/450", "builtin", "p6"),
    ("cyrix3", SLOT1, 1, 0, "Cyrix III/500", "builtin", "winchip"),
]
for _name, _board, _table, _cpu, _cpu_name, _fpu, _plugin in DYNAREC_MACHINES:
    MACHINES.append(("ref-" + _name, _board, _table, _cpu, _cpu_name, _fpu, None, [_plugin]))
    MACHINES.append((_name, _board, _table, _cpu, _cpu_name, _fpu, _plugin, []))
# the "Dynamic recompiler" box off: the plugin still runs the CPU (it only chooses between the
# built-in cores), and gives its reference's hashes
DYNAREC_OFF = {"486-nodynarec"}
MACHINES.append(("486-nodynarec", AT486, 0, 10, "i486DX2/66", "builtin", "486", []))
MACHINES += [
    ("8088", XT, 0, 2, "8088/8", "builtin", "808x", []),
    ("80188", XT, 0, 6, "80188/8", "builtin", "186", []),
    ("v20", XT, 0, 10, "V20/8", "builtin", "nec", []),
]

# which hashes each machine must share with which reference: these all of them, the dynarec
# machines all those their reference has (a CPU without MMX has no MMX hash)
COMPARE = {
    "8088": [("ref-8088", "8086")],
    "80188": [("ref-8088", "8086"), ("ref-k6", "186")],
    "v20": [("ref-8088", "8086"), ("ref-k6", "186")],
}
OPTIONAL_HASHES = set()
for _m in DYNAREC_MACHINES:
    COMPARE[_m[0]] = [("ref-" + _m[0], h) for h, _ in HASHES]
    OPTIONAL_HASHES |= {(_m[0], h) for h in ("FPU", "MMX", "3DNow!")}
COMPARE["486-nodynarec"] = [("ref-486", h) for h, _ in HASHES]
OPTIONAL_HASHES |= {("486-nodynarec", h) for h in ("FPU", "MMX", "3DNow!")}


# Wall-clock seconds MetaPC gets to answer one request. A package that
# lacks a library can stop MetaPC on a message box before it answers
# anything (the beta.5 Windows zips without SDL3.dll): it is killed then.
REQUEST_SECONDS = 120


def sample_hung(proc, folder):
    """On macOS, before a MetaPC that hangs is killed: the stacks of all its
    threads, from the system's sample tool, into folder/hang-PID.txt and the
    output: on the macOS CI MetaPC sometimes does not exit after stop, and
    this shows where it waits. Elsewhere it does nothing."""
    if sys.platform != "darwin" or proc.poll() is not None:
        return
    path = os.path.join(folder, f"hang-{proc.pid}.txt")
    try:
        r = subprocess.run(["sample", str(proc.pid), "3", "-file", path],
                           capture_output=True, text=True, timeout=60)
    except (OSError, subprocess.TimeoutExpired) as e:
        print(f"   sample of the hung MetaPC failed: {e}", flush=True)
        return
    if r.returncode != 0 or not os.path.exists(path):
        print(f"   sample of the hung MetaPC failed ({r.returncode}): {r.stderr.strip()}", flush=True)
        return
    with open(path, errors="replace") as f:
        print(f"   MetaPC (pid {proc.pid}) hung, the stacks of its threads ({path}):\n{f.read()}", flush=True)


class McpClient:
    def __init__(self, cmd, log):
        self.proc = subprocess.Popen(cmd, stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=log)
        self.next_id = 0
        self.timed_out = False
        # The hang dump goes next to the log of this machine.
        name = getattr(log, "name", None)
        self.folder = os.path.dirname(os.path.abspath(name)) if isinstance(name, str) else tempfile.gettempdir()

    def _kill(self):
        self.timed_out = True
        sample_hung(self.proc, self.folder)
        self.proc.kill()

    def request(self, method, params=None):
        self.next_id += 1
        msg = {"jsonrpc": "2.0", "id": self.next_id, "method": method}
        if params is not None:
            msg["params"] = params
        watchdog = threading.Timer(REQUEST_SECONDS, self._kill)
        watchdog.start()
        try:
            self.proc.stdin.write((json.dumps(msg) + "\n").encode())
            self.proc.stdin.flush()
            while True:
                line = self.proc.stdout.readline()
                if not line or line.startswith(b"{"):
                    break
        except OSError:
            line = b""
        finally:
            watchdog.cancel()
        if not line:
            if self.timed_out:
                raise RuntimeError(f"MetaPC did not answer {method} in {REQUEST_SECONDS} s and was killed"
                                   " (stopped on a message box? a library missing from the package?)")
            raise RuntimeError(f"MetaPC exited (code {self.proc.wait(10)}) during {method}")
        answer = json.loads(line)
        if "error" in answer:
            raise RuntimeError(f"{method}: {answer['error']}")
        return answer["result"]

    def tool(self, name, **args):
        result = self.request("tools/call", {"name": name, "arguments": args})
        text = "".join(c.get("text", "") for c in result.get("content", []) if c["type"] == "text")
        if result.get("isError"):
            raise RuntimeError(f"{name}: {text}")
        return text

    def window(self, title):
        """The id of the window with this title, once it is there. The ui_ tools take the active window when none is
        named, and the focus may go to another one at any moment: name the window when there are several."""
        for _ in range(100):
            windows = self.tool("ui_windows")
            for line in windows.splitlines():
                if f' "{title}" ' in line:
                    return line.split()[0]
            time.sleep(0.1)
        raise RuntimeError(f"no window {title}:\n{windows}")

    def start(self):
        self.request("initialize", {"protocolVersion": "2025-06-18", "capabilities": {},
                                    "clientInfo": {"name": "cplugin_machines", "version": "1"}})
        self.proc.stdin.write(b'{"jsonrpc":"2.0","method":"notifications/initialized"}\n')
        self.proc.stdin.flush()
        for _ in range(600):
            status = self.tool("status")
            if "State: paused" in status:
                return status
            time.sleep(0.1)
        raise RuntimeError("the machine did not start:\n" + status)

    def close(self, seconds=60):
        try:
            self.tool("stop")
        except (RuntimeError, OSError):
            pass
        try:
            self.proc.stdin.close()
        except OSError:
            pass
        try:
            return self.proc.wait(seconds)
        except subprocess.TimeoutExpired:
            sample_hung(self.proc, self.folder)
            self.proc.kill()
            return None


def write_config(path, machine, table, cpu, fpu, bios, dynarec=1):
    board, gfx, mem = machine
    with open(path, "w") as f:
        f.write(f"model = {board}\ncpu_manufacturer = {table}\ncpu = {cpu}\nfpu = {fpu}\n"
                f"cpu_use_dynarec = {dynarec}\ngfxcard = {gfx}\nsndcard = none\nmem_size = {mem}\n"
                f"hdd_controller = none\ndrive_sounds = 0\ndisc_a = \ndisc_b = \n"
                f"custom_bios = {bios}\ncustom_bios_model = {board}\n")


def turn_off(data, plugin):
    folder = os.path.join(data, "plugins", "c", plugin)
    os.makedirs(folder, exist_ok=True)
    with open(os.path.join(folder, "plugin.ini"), "w") as f:
        f.write(f"# Written by the test: the built-in core runs instead.\nname = {plugin}\nkind = cpu\napi = 2\nenabled = 0\n")


def cores_run(data, name):
    """The C CPU plugins the machine's log says were compiled, in the order they were."""
    machine_log = os.path.join(data, "logs", f"{name}.log")
    text = open(machine_log, errors="replace").read() if os.path.exists(machine_log) else ""
    ran = []
    for line in text.splitlines():
        for p in CPU_PLUGINS:
            if line.startswith(f"C plugin {p}: ") and "compiled with TinyCC" in line and p not in ran:
                ran.append(p)
    return ran


def parse_results(hexdump):
    b = bytes.fromhex("".join(hexdump.split()))
    word = lambda o: b[o] | b[o + 1] << 8
    dword = lambda o: word(o) | word(o + 2) << 16
    return {
        "signature": b[0:4],
        "status": word(6),
        "class": word(8),
        "failures": word(10),
        "post": word(12),
        "ticks": word(14),
        "unexpected": word(16),
        "hashes": {name: dword(off) for name, off in HASHES},
        "vendor": b[48:60].rstrip(b"\0").decode("ascii", "replace"),
    }


def run_machine(exe, bios, work, case, timeout_ms):
    name, machine, table, cpu, cpu_name, fpu, plugin, off = case
    data = os.path.join(work, name)
    shutil.rmtree(data, ignore_errors=True)
    os.makedirs(data)
    for p in off:
        turn_off(data, p)
    cfg = os.path.join(data, f"{name}.cfg")
    write_config(cfg, machine, table, cpu, fpu, bios, 0 if name in DYNAREC_OFF else 1)
    log = open(os.path.join(data, "stderr.txt"), "w")
    client = McpClient([exe, "--config", cfg, "--data-dir", data, "--mcp", "--mcp-paused"], log)
    problems = []
    res = None
    screen = ""
    try:
        status = client.start()
        if f"CPU: {cpu_name}\n" not in status:
            problems.append(f"the machine has another CPU than {cpu_name}:\n{status}")
            return None, problems, screen
        client.tool("speed", multiplier="unlimited")
        ran = 0
        while ran < timeout_ms:
            client.tool("run_for", ms=500)
            ran += 500
            res = parse_results(client.tool("read_memory", address=RESULTS, length=72, format="hex"))
            if res["signature"] == b"MPCT" and res["status"]:
                break
        screen = client.tool("read_text_screen", force=True)
    except (RuntimeError, OSError) as e:
        problems.append(str(e))
    finally:
        code = client.close()
        log.close()
    if code != 0:
        problems.append(f"MetaPC did not exit cleanly (exit code {code})")

    # which core ran: the plugin compiled, and no other CPU plugin (a chipset plugin may)
    ran = cores_run(data, name)
    if ran != ([plugin] if plugin else []):
        problems.append(f"the C CPU plugins that ran: {ran or 'none'}, want {plugin or 'none'}"
                        f" (see {os.path.join(data, 'logs', name + '.log')})")

    if res is None or res["signature"] != b"MPCT":
        problems.append("the test BIOS left no results")
    elif res["status"] == 0:
        problems.append(f"the test BIOS did not finish in {timeout_ms} ms (last POST code {res['post']:02X}h)")
    elif res["status"] != 1:
        problems.append(f"the test BIOS found {res['failures']} failure(s)")
    if problems:
        err = open(os.path.join(data, "stderr.txt"), errors="replace").read().strip()
        if err:
            problems.append("MetaPC's stderr:\n" + err[-3000:])
    return res, problems, screen


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("pcem")
    ap.add_argument("--bios", default=DEFAULT_BIOS)
    ap.add_argument("--work", help="folder for the machines' data (default: a temporary one)")
    ap.add_argument("--only", nargs="*", help="machines to run (references are added as needed)")
    ap.add_argument("--keep", action="store_true", help="keep the work folder")
    ap.add_argument("--timeout-ms", type=int, default=60000, help="emulated time each machine gets")
    a = ap.parse_args()

    exe = os.path.abspath(a.pcem)
    bios = os.path.abspath(a.bios).replace("\\", "/")
    work = os.path.abspath(a.work) if a.work else tempfile.mkdtemp(prefix="metapc-machines-")
    os.makedirs(work, exist_ok=True)

    wanted = set(a.only) if a.only else {m[0] for m in MACHINES}
    for m in list(wanted):
        for ref, _ in COMPARE.get(m, []):
            wanted.add(ref)

    results = {}
    ok = True
    for case in MACHINES:
        name = case[0]
        if name not in wanted:
            continue
        print(f"== {name}: {case[4]} on {case[1][0]}" + (f", plugin {case[6]}" if case[6] else ", built-in core"),
              flush=True)
        res, problems, screen = run_machine(exe, bios, work, case, a.timeout_ms)
        results[name] = res
        if res and res["signature"] == b"MPCT":
            print(f"   class {CLASSES.get(res['class'], res['class'])}, timer ticks {res['ticks']}, "
                  f"unexpected interrupts {res['unexpected']}" + (f", CPUID {res['vendor']}" if res["vendor"] else ""))
            print("   " + ", ".join(f"{h} {v:08X}" for h, v in res["hashes"].items() if v))
        for ref, h in COMPARE.get(name, []):
            r = results.get(ref)
            if not res or not r:
                problems.append(f"no {h} hash to compare with {ref}")
            elif res["hashes"][h] != r["hashes"][h]:
                problems.append(f"{h} hash {res['hashes'][h]:08X}, {ref} gives {r['hashes'][h]:08X}")
            elif not res["hashes"][h] and (name, h) not in OPTIONAL_HASHES:
                problems.append(f"no {h} hash")
        for p in problems:
            print("   FAIL: " + p)
        if problems:
            ok = False
            print("   screen:\n" + "\n".join("     " + l for l in screen.splitlines()))
        else:
            print("   PASS")

    if not a.keep and not a.work and ok:
        shutil.rmtree(work, ignore_errors=True)
    else:
        print(f"machines' data in {work}")
    print("ALL PASSED" if ok else "FAILED")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())

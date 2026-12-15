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
  K6-2 (plugin k6)     against the built-in dynamic recompiler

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

# name, board, CPU table, CPU index, CPU name, plugin that runs it, plugins turned off
XT = ("ibmxt", 0, "cga", 640)
K6 = ("fic_va503p", 1, "cga", 16384)
MACHINES = [
    ("ref-8088", XT, 2, "8088/8", None, ["808x"]),
    ("ref-k6", K6, 7, "K6-2/300", None, ["k6"]),
    ("8088", XT, 2, "8088/8", "808x", []),
    ("80188", XT, 6, "80188/8", "186", []),
    ("v20", XT, 10, "V20/8", "nec", []),
    ("k6", K6, 7, "K6-2/300", "k6", []),
]
# which hashes each machine must share with which reference
COMPARE = {
    "8088": [("ref-8088", "8086")],
    "80188": [("ref-8088", "8086"), ("ref-k6", "186")],
    "v20": [("ref-8088", "8086"), ("ref-k6", "186")],
    "k6": [("ref-k6", h) for h, _ in HASHES],
}


# Wall-clock seconds MetaPC gets to answer one request. A package that
# lacks a library can stop MetaPC on a message box before it answers
# anything (the beta.5 Windows zips without SDL3.dll): it is killed then.
REQUEST_SECONDS = 120


class McpClient:
    def __init__(self, cmd, log):
        self.proc = subprocess.Popen(cmd, stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=log)
        self.next_id = 0
        self.timed_out = False

    def _kill(self):
        self.timed_out = True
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

    def close(self):
        try:
            self.tool("stop")
        except (RuntimeError, OSError):
            pass
        try:
            self.proc.stdin.close()
        except OSError:
            pass
        try:
            return self.proc.wait(60)
        except subprocess.TimeoutExpired:
            self.proc.kill()
            return None


def write_config(path, machine, cpu, bios):
    board, table, gfx, mem = machine
    with open(path, "w") as f:
        f.write(f"model = {board}\ncpu_manufacturer = {table}\ncpu = {cpu}\nfpu = builtin\n"
                f"cpu_use_dynarec = 1\ngfxcard = {gfx}\nsndcard = none\nmem_size = {mem}\n"
                f"hdd_controller = none\ndrive_sounds = 0\ndisc_a = \ndisc_b = \n"
                f"custom_bios = {bios}\ncustom_bios_model = {board}\n")


def turn_off(data, plugin):
    folder = os.path.join(data, "plugins", "c", plugin)
    os.makedirs(folder, exist_ok=True)
    with open(os.path.join(folder, "plugin.ini"), "w") as f:
        f.write(f"# Written by the test: the built-in core runs instead.\nname = {plugin}\nkind = cpu\napi = 2\nenabled = 0\n")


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
    name, machine, cpu, cpu_name, plugin, off = case
    data = os.path.join(work, name)
    shutil.rmtree(data, ignore_errors=True)
    os.makedirs(data)
    for p in off:
        turn_off(data, p)
    cfg = os.path.join(data, f"{name}.cfg")
    write_config(cfg, machine, cpu, bios)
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

    # which core ran: the plugin compiled, or none did
    machine_log = os.path.join(data, "logs", f"{name}.log")
    text = open(machine_log, errors="replace").read() if os.path.exists(machine_log) else ""
    compiled = f"C plugin {plugin}: " if plugin else None
    if plugin and not any(l.startswith(compiled) and "compiled with TinyCC" in l for l in text.splitlines()):
        problems.append(f"plugin {plugin} did not run (see {machine_log})")
    if not plugin and "compiled with TinyCC" in text:
        problems.append(f"a C plugin ran on the reference machine (see {machine_log})")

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
        print(f"== {name}: {case[3]} on {case[1][0]}" + (f", plugin {case[4]}" if case[4] else ", built-in core"),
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
            elif not res["hashes"][h]:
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

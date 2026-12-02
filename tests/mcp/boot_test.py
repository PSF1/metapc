#!/usr/bin/env python3
"""Boot test through the MCP server: starts a machine with --mcp, waits for
its BIOS text, presses keys and reads the screen back.

It needs the machine's ROMs, so it is not part of ctest. Use a machine whose
disk images you can lose (the test may write to them), or none.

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
import subprocess
import sys
import time


class McpClient:
    def __init__(self, cmd):
        self.proc = subprocess.Popen(cmd, stdin=subprocess.PIPE, stdout=subprocess.PIPE)
        self.next_id = 0

    def request(self, method, params=None):
        self.next_id += 1
        msg = {"jsonrpc": "2.0", "id": self.next_id, "method": method}
        if params is not None:
            msg["params"] = params
        self.proc.stdin.write((json.dumps(msg) + "\n").encode())
        self.proc.stdin.flush()
        line = self.proc.stdout.readline()
        if not line:
            raise RuntimeError("the server closed its output")
        answer = json.loads(line)
        if "error" in answer:
            raise RuntimeError(f"{method}: {answer['error']}")
        return answer["result"]

    def notify(self, method):
        self.proc.stdin.write((json.dumps({"jsonrpc": "2.0", "method": method}) + "\n").encode())
        self.proc.stdin.flush()

    def tool(self, name, **args):
        result = self.request("tools/call", {"name": name, "arguments": args})
        text = "".join(c.get("text", "") for c in result.get("content", []) if c["type"] == "text")
        return not result.get("isError", False), text

    def close(self):
        self.proc.stdin.close()
        return self.proc.wait(60)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("pcem")
    ap.add_argument("config")
    ap.add_argument("--expect", default="BIOS", help="regex on the screen after the boot (default BIOS)")
    ap.add_argument("--keys", nargs="*", default=[], help="keys to press then, such as F1 or Ctrl+Alt+Del")
    ap.add_argument("--then-expect", help="regex on the screen after the keys")
    ap.add_argument("--data-dir")
    ap.add_argument("--timeout-ms", type=int, default=30000, help="emulated time to wait for each text")
    a = ap.parse_args()

    cmd = [a.pcem, "--config", a.config, "--mcp", "--mcp-paused"]
    if a.data_dir:
        cmd += ["--data-dir", a.data_dir]
    client = McpClient(cmd)
    ok = True

    def step(what, passed, text):
        nonlocal ok
        print(f"[{'PASS' if passed else 'FAIL'}] {what}")
        if not passed:
            print(text)
            ok = False
        return passed

    try:
        init = client.request("initialize", {"protocolVersion": "2025-06-18", "capabilities": {},
                                             "clientInfo": {"name": "boot_test", "version": "1"}})
        client.notify("notifications/initialized")
        step("initialize", init["serverInfo"]["name"] == "metapc", json.dumps(init))
        tools = [t["name"] for t in client.request("tools/list")["tools"]]
        step("tools/list", {"wait_for_text", "send_keys", "read_text_screen", "stop"} <= set(tools), str(tools))

        # The server answers before the emulation has started: wait until it runs (paused).

        for _ in range(300):
            _, status = client.tool("status")
            if "State: paused" in status:
                break
            time.sleep(0.1)
        step("machine started paused", "State: paused" in status, status)

        client.tool("resume")
        passed, text = client.tool("wait_for_text", text=a.expect, regex=True, timeout_ms=a.timeout_ms)
        step(f"screen shows /{a.expect}/", passed, text)

        if a.keys:
            # Let the BIOS settle: it may flush the keyboard right after printing a prompt.
            client.tool("run_for", ms=500)
            client.tool("resume")
            passed, text = client.tool("send_keys", keys=a.keys)
            step(f"keys {a.keys} pressed", passed, text)
        if a.then_expect:
            passed, text = client.tool("wait_for_text", text=a.then_expect, regex=True, timeout_ms=a.timeout_ms)
            step(f"then the screen shows /{a.then_expect}/", passed, text)

        passed, text = client.tool("read_text_screen")
        step("read_text_screen", passed, text)
        if passed:
            print(text)
        passed, text = client.tool("stop")
        step("stop", passed, text)
    finally:
        code = client.close()
    step("process exited cleanly", code == 0, f"exit code {code}")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())

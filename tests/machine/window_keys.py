#!/usr/bin/env python3
"""The keys typed in the machine's window, on Windows.

They are the machine's, which gets them as raw input whatever control of the
window has the focus. The window must not use them as a dialog does: Windows
beeps at each letter that is no control's mnemonic, Space presses the button
that has the focus and Tab moves the focus. The keys with Alt (Alt+F4) stay the
window's.

The machine boots the MetaPC test BIOS (no ROM). The test gives the focus to
each kind of control of its window, posts letters to it and counts the beeps:
in the MetaPC it started, it replaces the system call that beeps
(win32u!NtUserMessageBeep) by one that counts, so nothing sounds. Then it
posts Space, Tab and Alt+F4 to the Pause button. The beeps are counted only on
x86-64; on other systems than Windows there is nothing to check.

  python tests/machine/window_keys.py build/dist/bin/pcem.exe
  python tests/machine/window_keys.py build/dist/bin/pcem.exe --work DIR

It drives MetaPC through the MCP server (see cplugin_machines.py)."""

import argparse
import ctypes
import os
import platform
import shutil
import struct
import sys
import tempfile
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from cplugin_machines import DEFAULT_BIOS, McpClient  # noqa: E402

WM_CLOSE, WM_KEYDOWN, WM_KEYUP, WM_SYSKEYDOWN = 0x10, 0x100, 0x101, 0x104
LETTERS = ((0x4A, 0x24), (0x51, 0x10), (0x5A, 0x2C))  # J, Q, Z: virtual key, scan code
KEY_SPACE, KEY_TAB = (0x20, 0x39), (0x09, 0x0F)


def pe_machine(exe):
    with open(exe, "rb") as f:
        head = f.read(4096)
    return struct.unpack_from("<H", head, struct.unpack_from("<I", head, 0x3C)[0] + 4)[0]


class Windows:
    """The windows of another process, and the beeps it makes."""

    def __init__(self, pid):
        from ctypes import wintypes as w
        self.w, self.pid = w, pid
        self.user = u = ctypes.WinDLL("user32", use_last_error=True)
        self.kernel = k = ctypes.WinDLL("kernel32", use_last_error=True)
        self.enum = ctypes.WINFUNCTYPE(w.BOOL, w.HWND, w.LPARAM)
        u.EnumWindows.argtypes = [self.enum, w.LPARAM]
        u.EnumChildWindows.argtypes = [w.HWND, self.enum, w.LPARAM]
        u.PostMessageW.argtypes = [w.HWND, w.UINT, w.WPARAM, w.LPARAM]
        u.SetFocus.argtypes, u.SetFocus.restype = [w.HWND], w.HWND
        u.GetFocus.restype = w.HWND
        k.OpenProcess.restype = w.HANDLE
        k.GetModuleHandleW.argtypes, k.GetModuleHandleW.restype = [w.LPCWSTR], w.HMODULE
        k.GetProcAddress.argtypes, k.GetProcAddress.restype = [w.HMODULE, w.LPCSTR], ctypes.c_void_p
        k.VirtualAllocEx.argtypes = [w.HANDLE, ctypes.c_void_p, ctypes.c_size_t, w.DWORD, w.DWORD]
        k.VirtualAllocEx.restype = ctypes.c_void_p
        k.VirtualProtectEx.argtypes = [w.HANDLE, ctypes.c_void_p, ctypes.c_size_t, w.DWORD, ctypes.c_void_p]
        k.WriteProcessMemory.argtypes = k.ReadProcessMemory.argtypes = [
            w.HANDLE, ctypes.c_void_p, ctypes.c_void_p, ctypes.c_size_t, ctypes.c_void_p]
        k.FlushInstructionCache.argtypes = [w.HANDLE, ctypes.c_void_p, ctypes.c_size_t]
        k.CreateRemoteThread.argtypes = [w.HANDLE, ctypes.c_void_p, ctypes.c_size_t, ctypes.c_void_p,
                                         ctypes.c_void_p, w.DWORD, ctypes.c_void_p]
        k.CreateRemoteThread.restype = w.HANDLE
        k.WaitForSingleObject.argtypes = [w.HANDLE, w.DWORD]
        self.process = self.counter = None

    def class_name(self, hwnd):
        s = ctypes.create_unicode_buffer(80)
        self.user.GetClassNameW(self.w.HWND(hwnd), s, 80)
        return s.value

    def text(self, hwnd):
        s = ctypes.create_unicode_buffer(80)
        self.user.GetWindowTextW(self.w.HWND(hwnd), s, 80)
        return s.value

    def visible(self, parent=None):
        found = []

        def add(hwnd, _):
            pid = self.w.DWORD()
            self.user.GetWindowThreadProcessId(self.w.HWND(hwnd), ctypes.byref(pid))
            if pid.value == self.pid and self.user.IsWindowVisible(self.w.HWND(hwnd)):
                found.append(hwnd)
            return True
        if parent:
            self.user.EnumChildWindows(parent, self.enum(add), 0)
        else:
            self.user.EnumWindows(self.enum(add), 0)
        return found

    def share_focus(self, hwnd):
        thread = self.user.GetWindowThreadProcessId(self.w.HWND(hwnd), None)
        if not self.user.AttachThreadInput(self.kernel.GetCurrentThreadId(), thread, True):
            raise RuntimeError("AttachThreadInput failed")

    def focus(self, hwnd):
        self.user.SetFocus(hwnd)
        time.sleep(0.05)
        return self.user.GetFocus() == hwnd

    def key(self, hwnd, key):
        vk, scan = key
        self.user.PostMessageW(hwnd, WM_KEYDOWN, vk, scan << 16 | 1)
        time.sleep(0.03)
        self.user.PostMessageW(hwnd, WM_KEYUP, vk, ctypes.c_int32(0xC0000001 | scan << 16).value)
        time.sleep(0.03)

    def count_beeps(self):
        """Makes the process count its beeps; system DLLs have the same address in every process."""
        k = self.kernel
        self.process = k.OpenProcess(0x43A, False, self.pid)  # query, create thread, VM operation, read, write
        beep = k.GetProcAddress(k.GetModuleHandleW("win32u.dll"), b"NtUserMessageBeep")
        self.counter = k.VirtualAllocEx(self.process, None, 4096, 0x3000, 4)
        if not self.process or not beep or not self.counter:
            raise RuntimeError("cannot count the beeps")
        # mov rax, counter; lock inc dword [rax]; mov eax, 1; ret
        code = b"\x48\xB8" + struct.pack("<Q", self.counter) + b"\xF0\xFF\x00\xB8\x01\x00\x00\x00\xC3"
        old = self.w.DWORD()
        if not (k.VirtualProtectEx(self.process, beep, len(code), 0x40, ctypes.byref(old))
                and k.WriteProcessMemory(self.process, beep, code, len(code), None)):
            raise RuntimeError("cannot count the beeps: error %d" % ctypes.get_last_error())
        k.VirtualProtectEx(self.process, beep, len(code), old.value, ctypes.byref(old))
        k.FlushInstructionCache(self.process, beep, len(code))
        # A beep of our own proves the counter.
        k.WaitForSingleObject(k.CreateRemoteThread(self.process, None, 0, beep, None, 0, None), 5000)
        if self.beeps() != 1:
            raise RuntimeError("the beep counter does not count")

    def beeps(self):
        n = self.w.DWORD()
        self.kernel.ReadProcessMemory(self.process, self.counter, ctypes.byref(n), 4, None)
        return n.value


def check(client, exe, problems):
    win = Windows(client.proc.pid)
    counting = pe_machine(exe) == 0x8664 and platform.machine() == "AMD64" and sys.maxsize > 1 << 32
    client.tool("resume")
    for _ in range(100):  # the button said Resume until now
        frames = [h for h in win.visible() if any(win.text(c) == "Pause" for c in win.visible(h))]
        if frames:
            break
        time.sleep(0.1)
    if len(frames) != 1:
        raise RuntimeError(f"{len(frames)} windows with a Pause button, expected the machine's")
    frame = frames[0]
    controls = win.visible(frame)
    pause = next(c for c in controls if win.text(c) == "Pause")
    win.share_focus(frame)
    if counting:
        win.count_beeps()
    else:
        print("   the beeps are not counted on this architecture")

    kinds = {}
    for c in [frame] + controls:
        if win.class_name(c) != "Static":
            kinds.setdefault(win.class_name(c), c)
    for need in ("PCemSubWnd", "Button", "ComboBox"):
        if need not in kinds:
            problems.append(f"the window has no {need} to try")
    for name, c in kinds.items():
        if not win.focus(c):
            problems.append(f"{name} did not take the focus")
            continue
        before = win.beeps() if counting else 0
        for letter in LETTERS:
            win.key(c, letter)
        time.sleep(0.2)
        beeps = win.beeps() - before if counting else 0
        print(f"   {name}: {beeps} beeps" if counting else f"   {name}")
        if beeps:
            problems.append(f"{len(LETTERS)} letters typed with the focus on {name} beeped {beeps} times")

    win.focus(pause)
    win.key(pause, KEY_SPACE)
    time.sleep(0.5)
    if "State: running" not in client.tool("status"):
        problems.append("Space pressed the Pause button")
    win.focus(pause)
    win.key(pause, KEY_TAB)
    time.sleep(0.2)
    if win.user.GetFocus() != pause:
        problems.append("Tab moved the focus")

    # The keys with Alt are still the window's: Alt+F4 asks to close it.
    before = set(win.visible())
    win.focus(pause)
    win.user.PostMessageW(pause, WM_SYSKEYDOWN, 0x73, 0x203E0001)
    for _ in range(50):
        if client.proc.poll() is not None or set(win.visible()) != before:
            break
        time.sleep(0.1)
    else:
        problems.append("Alt+F4 did nothing")
    # The question it asks is answered no: closed as with its X.
    for h in set(win.visible()) - before:
        win.user.PostMessageW(h, WM_CLOSE, 0, 0)
    for _ in range(50):
        if set(win.visible()) == before:
            break
        time.sleep(0.1)


def run(exe, bios, data):
    shutil.copy(bios, os.path.join(data, "bios.bin"))
    cfg = os.path.join(data, "keys.cfg")
    keys = {"model": "ibmxt", "cpu_manufacturer": 0, "cpu": 0, "fpu": "none", "cpu_use_dynarec": 0,
            "gfxcard": "cga", "sndcard": "none", "mem_size": 640, "hdd_controller": "none", "drive_sounds": 0,
            "custom_bios": "bios.bin", "custom_bios_model": "ibmxt"}
    with open(cfg, "w") as f:
        for k, v in keys.items():
            f.write(f"{k} = {v}\n")
    problems = []
    log = open(os.path.join(data, "stderr.txt"), "w")
    client = McpClient([exe, "--config", cfg, "--data-dir", data, "--mcp", "--mcp-paused"], log)
    try:
        client.start()
        check(client, exe, problems)
    except (RuntimeError, OSError) as e:
        problems.append(str(e))
    finally:
        code = client.close()
        log.close()
    if code != 0:
        problems.append(f"MetaPC did not exit cleanly (exit code {code})")
    return problems


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("pcem")
    ap.add_argument("--bios", default=DEFAULT_BIOS)
    ap.add_argument("--work", help="the machine's data folder (default: a temporary one)")
    ap.add_argument("--keep", action="store_true", help="keep the data folder")
    a = ap.parse_args()

    print("== window-keys", flush=True)
    if os.name != "nt":
        print("   only on Windows: nothing to check")
        return 0
    if a.work:
        data = os.path.abspath(a.work)
        shutil.rmtree(data, ignore_errors=True)
        os.makedirs(data)
    else:
        data = tempfile.mkdtemp(prefix="metapc-keys-")
    problems = run(os.path.abspath(a.pcem), os.path.abspath(a.bios), data)
    for p in problems:
        print("   FAIL: " + p)
    if a.keep or a.work:
        print("   data folder: " + data)
    else:
        shutil.rmtree(data, ignore_errors=True)
    print("ALL PASSED" if not problems else "SOME FAILED")
    return 0 if not problems else 1


if __name__ == "__main__":
    sys.exit(main())

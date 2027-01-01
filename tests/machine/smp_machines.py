#!/usr/bin/env python3
"""Two processors in a whole machine: the Tyan S1564D (Pentium) and the NexCom PEAK 6020
(Pentium Pro), their local APICs and I/O APIC.

Each case boots the MetaPC test BIOS (no ROM) on a board with one or two
processors. Once the BIOS is done, smp.bin (smp.S) runs on the first CPU and
does what a multiprocessor operating system does at start: it wakes the
second CPU with INIT and STARTUP IPIs, sends interrupts between the CPUs
(physical and logical destinations, lowest priority, all but self, self,
NMI, SMI), routes the PIT through the I/O APIC to the second CPU and runs the
first CPU's APIC timer. The test checks what each CPU saw:

  - CPUID: the APIC bit on both, type 2 (Dual processor) on the second Pentium;
  - the APIC IDs (0, 1) and version (11h, four LVT entries, five on a Pentium
    Pro), the I/O APIC's ID (2) and version (24 inputs);
  - a Pentium Pro's APIC base register: on, and which one is the bootstrap
    processor;
  - the second CPU runs while the first spins, and converts x87 values to
    integers (the host's floating point control is not the CPU's);
  - every interrupt reached the CPU it was meant for, the PPR while one is
    in service, the timer counting down;
  - shared counters both CPUs add to at the same time with locked
    instructions, and inside spinlocks (XCHG; LOCK DEC and LOCK BTS freed
    with a plain MOV), come out exact, also when the memory is not in the
    TLB, or its page has code; no CPU reads another's data behind
    its flag (x86 memory order, which Arm hosts must keep);
  - code one CPU changes while the other has it translated runs as changed;
  - with one processor: no second CPU answers, the first works alone.

The processor runs on its C plugin (plugins/cpu/pentium, p6), which then runs both
CPUs' turns; the -builtin case turns the plugin off (as cplugin_machines.py
does) and runs them on the built-in dynamic recompiler. The local APICs and the
I/O APIC run on their C plugins too (plugins/chipset/apic and ioapic); the
cases named after what is on its built-in C code turn those off, both or one.
The log must say which of them set the chips up.

--plugin DIR runs a copy of one of the two APIC plugins (a folder named as its
folder in plugins/chipset) in place of the installed one, such as one changed on
purpose, to see that the test finds the change.

  python tests/machine/smp_machines.py build/dist/bin/pcem.exe
  python tests/machine/smp_machines.py build/dist/bin/pcem.exe --only s1564d-2 --keep

It drives MetaPC through the MCP server (see cplugin_machines.py)."""

import argparse
import re
import os
import shutil
import struct
import sys
import tempfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from cplugin_machines import DEFAULT_BIOS, RESULTS, McpClient, parse_results, turn_off, cores_run  # noqa: E402
from chipset_machines import turn_off as turn_off_chipset  # noqa: E402

SMP_BIN = os.path.join(os.path.dirname(os.path.abspath(__file__)), "smp.bin")
PROG = 0x10000                     # where smp.bin goes (1000:0000)
OUT = PROG + 0x100                 # its results
MAILBOX = OUT + 0x90               # smp.S's mailbox: 3 = the AP spins at the end, 4 = it halts
PROG_PTR, PROG_GO = 0x7F0, 0x7F4   # the test BIOS runs a program once done (testbios.S)

# name of its device (the section of its settings), CPU and its index in the board's Intel CPUs,
# the version of its local APIC
BOARDS = {"s1564d": ("Tyan S1564D", "Pentium 200", 8, 0x00030011),
          "peak6020": ("NexCom PEAK 6020", "Pentium Pro 200", 3, 0x00040011)}
APICS = ("apic", "ioapic")          # the APICs' plugins
# name, processors, plugin that runs them (None: the built-in core), the APs on their own threads, the
# APICs on their plugins
CASES = [("s1564d-2", 2, "pentium", 0, APICS), ("s1564d-2-threads", 2, "pentium", 1, APICS),
         ("s1564d-1", 1, "pentium", 1, APICS), ("s1564d-2-builtin", 2, None, 1, APICS),
         ("s1564d-2-c-apics", 2, "pentium", 0, ()), ("s1564d-2-threads-c-apics", 2, "pentium", 1, ()),
         ("s1564d-2-threads-c-apic", 2, "pentium", 1, ("ioapic",)),
         ("s1564d-2-threads-c-ioapic", 2, "pentium", 1, ("apic",)),
         ("peak6020-2", 2, "p6", 0, APICS), ("peak6020-2-threads", 2, "p6", 1, APICS),
         ("peak6020-1", 1, "p6", 1, APICS), ("peak6020-2-builtin", 2, None, 1, APICS),
         ("peak6020-2-threads-c-apics", 2, "p6", 1, ())]

FIELDS = ["bsp_id", "bsp_version", "bsp_cpuid_a", "bsp_cpuid_d", "ap_alive", "ap_id", "ap_cpuid_a", "ap_cpuid_d",
          "ap_spin", "spin_seen", "ioapic_id", "ioapic_ver", "timer_cur", "fails", "ap_ppr", "ap_fist"]
LOCK_COUNTERS = ("lock_inc", "xchg_inc", "cas_inc", "dec_inc", "bts_inc")
LOCKS2 = (", TLB dropped", ", page with code")   # smp.S's step 13
LOCK_ROUNDS = 100000               # smp.S's step 11: each CPU's additions to each shared counter
VECTORS = [0x40, 0x41, 0x42, 0x43, 0x44, 0x45, 0x46, 0x47, "NMI"]


def write_config(path, board, cpus, bios, threads):
    device, _, cpu, _ = BOARDS[board]
    with open(path, "w") as f:
        f.write(f"model = {board}\ncpu_manufacturer = 0\ncpu = {cpu}\nfpu = builtin\n"
                f"cpu_use_dynarec = 1\ngfxcard = cga\nsndcard = none\nmem_size = 16384\n"
                f"hdd_controller = none\ndrive_sounds = 0\ndisc_a = \ndisc_b = \n"
                f"custom_bios = {bios}\ncustom_bios_model = {board}\n"
                f"\n[{device}]\ncpus = {cpus}\nthreads = {threads}\n")


def run_program(client, timeout_ms):
    def memory(addr, length):
        return bytes.fromhex(client.tool("read_memory", address=addr, length=length, format="hex"))

    client.tool("write_memory", address=PROG, bytes=open(SMP_BIN, "rb").read().hex())
    client.tool("write_memory", address=PROG_PTR, bytes=struct.pack("<HHH", 0, PROG >> 4, 1).hex())
    for _ in range(timeout_ms // 100):
        client.tool("run_for", ms=100)
        if memory(PROG_GO, 2) == b"\x02\x00":
            break
    else:
        raise RuntimeError("smp.bin did not return")
    raw = memory(OUT, 0xf0)
    out = dict(zip(FIELDS, struct.unpack_from("<16I", raw)))
    out["vectors"] = {v: struct.unpack_from("<2I", raw, 0x40 + 8 * i) for i, v in enumerate(VECTORS)}
    out["esr_init"] = struct.unpack_from("<I", raw, 0x40 + 8 * len(VECTORS))[0]
    out["lock_inc"], out["xchg_inc"], out["cas_inc"] = struct.unpack_from("<3I", raw, 0x94)
    out["mp_bsp"], out["mp_ap"], out["mp_seen_bsp"], out["mp_seen_ap"] = struct.unpack_from("<4I", raw, 0xa0)
    out["dec_inc"], out["bts_inc"] = struct.unpack_from("<2I", raw, 0xb0)
    for i, where in enumerate(LOCKS2):
        for what, n in zip(LOCK_COUNTERS, struct.unpack_from("<5I", raw, 0xb8 + 20 * i)):
            out[what + where] = n
    out["bsp_base"], out["ap_base"], out["ap_smi"], out["ap_smbase"] = struct.unpack_from("<4I", raw, 0xe0)
    return out


def check_activity(client, cpu_name, cpus, problems):
    """The MCP status names the CPUs and, with two, how busy each was: the AP spins at the end of
    smp.bin (busy) until the mailbox says halt (idle)."""
    def activity(cpu):
        client.tool("run_for", ms=1000)
        status = client.tool("status")
        m = re.search(rf"CPU {cpu} busy (\d+)%", status)
        return status, int(m.group(1)) if m else None

    status = client.tool("status")
    if cpus == 1:
        if f"CPU: {cpu_name}\n" not in status or "CPU activity" in status:
            problems.append(f"status with one CPU: {status!r}")
        return
    if f"CPU: 2 x {cpu_name}\n" not in status:
        problems.append(f"status does not name two CPUs: {status!r}")
    if struct.unpack("<I", bytes.fromhex(client.tool("read_memory", address=MAILBOX, length=4, format="hex")))[0] != 3:
        problems.append("smp.bin's mailbox is not where the test looks (MAILBOX)")
        return
    status, busy = activity(1)
    if busy is None or busy < 90:
        problems.append(f"AP spinning: busy {busy}, want 90% or more ({status!r})")
    client.tool("write_memory", address=MAILBOX, bytes="04000000")
    status, busy = activity(1)
    if busy is None or busy > 5:
        problems.append(f"AP halted: busy {busy}, want 5% or less ({status!r})")


def check(r, board, cpus, problems, threads=0):
    def expect(what, got, want):
        if got != want:
            problems.append(f"{what}: {got:#x}, want {want:#x}" if isinstance(got, int) else f"{what}: {got}, want {want}")

    expect("BSP APIC ID", r["bsp_id"] >> 24, 0)
    p6 = board == "peak6020"
    expect("APIC version", r["bsp_version"], BOARDS[board][3])
    expect("BSP's APIC base register", r["bsp_base"], 0xFEE00900 if p6 else 0)
    expect("BSP CPUID APIC bit", r["bsp_cpuid_d"] >> 9 & 1, 1)
    expect("BSP CPUID type", r["bsp_cpuid_a"] >> 12 & 3, 0)
    expect("I/O APIC ID", r["ioapic_id"] >> 24, 2)
    expect("I/O APIC version", r["ioapic_ver"], 0x00170011)
    # an IPI no APIC takes is a send accept error (ESR bit 2): how BIOSes tell an empty socket
    expect("ESR after INIT to APIC ID 1", r["esr_init"], 0 if cpus == 2 else 4)
    if not 0 < r["timer_cur"] <= 100000:
        problems.append(f"BSP timer current count {r['timer_cur']}, want 1-100000")
    v = r["vectors"]

    def took(vec, count, cpu):
        n, who = v[vec]
        name = vec if isinstance(vec, str) else f"vector {vec:02X}h"
        if n < count:
            problems.append(f"{name}: taken {n} times, want at least {count}")
        elif who != cpu:
            problems.append(f"{name}: taken by APIC ID {who}, want {cpu}")

    took(0x43, 3, 0)                       # the BSP's timer
    # the CPUs added to shared counters at the same time: locked instructions must not lose any
    # (dec_inc and bts_inc: spinlocks freed with a plain MOV, which a locked instruction's write
    # must never undo)
    for where in ("",) + LOCKS2:
        for what in LOCK_COUNTERS:
            expect(f"shared counter {what}{where}", r[what + where], LOCK_ROUNDS * cpus)
    # x86 keeps a CPU's stores in order and its loads in order: the other CPU never reads a flag
    # ahead of the data written before it (a host that reorders memory accesses, Arm, fails here)
    expect("BSP reads of the AP's data behind its flag", r["mp_bsp"], 0)
    expect("AP reads of the BSP's data behind its flag", r["mp_ap"], 0)
    if cpus == 2 and threads and min(r["mp_seen_bsp"], r["mp_seen_ap"]) < 100000:
        # taking turns a CPU sees the other's flag change once a turn (some 30000 times): on
        # threads they must have run at the same time for the test to mean anything
        problems.append(f"message passing: the CPUs hardly ran at the same time ({r['mp_seen_bsp']}, "
                        f"{r['mp_seen_ap']} changes seen, want 100000 or more)")
    if cpus == 2:
        print(f"   message passing: the BSP saw {r['mp_seen_bsp']} changes of the AP's flag, the AP {r['mp_seen_ap']}"
              " of the BSP's")
    took(0x47, 1, 0)                       # self IPI
    if cpus == 2:
        expect("waits that gave up (bit = step)", r["fails"], 0)
        expect("AP started", r["ap_alive"], 1)
        expect("AP APIC ID", r["ap_id"] >> 24, 1)
        expect("AP CPUID APIC bit", r["ap_cpuid_d"] >> 9 & 1, 1)
        expect("AP CPUID type (2: Dual processor)", r["ap_cpuid_a"] >> 12 & 3, 0 if p6 else 2)
        expect("AP's APIC base register", r["ap_base"], 0xFEE00800 if p6 else 0)
        expect("AP CPUID family/model", r["ap_cpuid_a"] & 0xfff, r["bsp_cpuid_a"] & 0xfff)
        expect("AP PPR with 40h in service", r["ap_ppr"] & 0xf0, 0x40)
        # the recompiler loads the host's FP control around the conversion: the AP's must be the host's
        expect("AP x87 1.5 to integer", r["ap_fist"], 2)
        if r["spin_seen"] == 0:
            problems.append("the AP did not run while the BSP spun")
        took(0x40, 9, 1)                   # physical destination
        took(0x41, 1, 0)                   # AP -> BSP
        took(0x42, 3, 1)                   # PIT through the I/O APIC
        took(0x44, 1, 1)                   # logical destination
        took(0x45, 1, 1)                   # lowest priority
        took(0x46, 1, 1)                   # all excluding self
        took("NMI", 1, 1)
        expect("SMIs the AP took", r["ap_smi"], 1)
        expect("AP's SMBASE", r["ap_smbase"], 0x30000)
    else:
        expect("AP started", r["ap_alive"], 0)
        for vec in (0x40, 0x41, 0x44, 0x46, "NMI"):
            if v[vec][0]:
                problems.append(f"{vec}: taken with no second CPU")
        # the steps that wait for the AP give up; the BSP's own (7: self, 10: timer) do not
        expect("BSP-only steps that gave up", r["fails"] & (1 << 7 | 1 << 10), 0)
        expect("steps that waited for the AP and gave up", r["fails"] & ~(1 << 7 | 1 << 10), 0xdbb7f)


def run_case(exe, bios, work, case, timeout_ms, plugin_dir=None):
    name, cpus, plugin, threads, apics = case
    board = name.split("-")[0]
    data = os.path.join(work, name)
    shutil.rmtree(data, ignore_errors=True)
    os.makedirs(data)
    if not plugin:
        turn_off(data, "p6" if board == "peak6020" else "pentium")
    for p in APICS:
        if p not in apics:
            turn_off_chipset(data, p)
        elif plugin_dir and os.path.basename(os.path.normpath(plugin_dir)) == p:
            shutil.copytree(plugin_dir, os.path.join(data, "plugins", "c", p))
    cfg = os.path.join(data, f"{name}.cfg")
    write_config(cfg, board, cpus, bios, threads)
    log = open(os.path.join(data, "stderr.txt"), "w")
    client = McpClient([exe, "--config", cfg, "--data-dir", data, "--mcp", "--mcp-paused"], log)
    problems = []
    try:
        client.start()
        client.tool("speed", multiplier="unlimited")
        ran, res = 0, None
        while ran < timeout_ms:
            client.tool("run_for", ms=500)
            ran += 500
            res = parse_results(client.tool("read_memory", address=RESULTS, length=72, format="hex"))
            if res["signature"] == b"MPCT" and res["status"]:
                break
        if not res or res["signature"] != b"MPCT" or not res["status"]:
            problems.append(f"the test BIOS did not finish in {timeout_ms} ms")
        else:
            if res["failures"]:
                problems.append(f"the test BIOS reports {res['failures']} failures")
            r = run_program(client, timeout_ms)
            check(r, board, cpus, problems, threads and plugin)  # the built-in core always takes turns
            check_activity(client, BOARDS[board][1], cpus, problems)
            after = parse_results(client.tool("read_memory", address=RESULTS, length=72, format="hex"))
            if after["unexpected"] != res["unexpected"]:
                problems.append(f"unexpected interrupts during the test: {after['unexpected'] - res['unexpected']}")
    except (RuntimeError, OSError) as e:
        problems.append(str(e))
    finally:
        code = client.close()
        log.close()
    if code != 0:
        problems.append(f"MetaPC did not exit cleanly (exit code {code})")
    machine_log = os.path.join(data, "logs", f"{name}.log")
    text = open(machine_log, errors="replace").read() if os.path.exists(machine_log) else ""
    on_threads = "SMP: the APs run on their own threads" in text
    if on_threads != bool(cpus == 2 and plugin and threads):
        problems.append(f"the APs ran on their own threads: {on_threads}, want {not on_threads}")
    for p in APICS:
        if (f"Chipset {p} set up by C plugin {p}\n" in text) != (p in apics):
            problems.append(f"{p}: the log says the plugin {'did not run' if p in apics else 'ran'}")
    ran = cores_run(data, name)
    if ran != ([plugin] if plugin else []):
        problems.append(f"the C plugins that ran: {ran or 'none'}, want {plugin or 'none'}")
    return problems


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("pcem")
    ap.add_argument("--bios", default=DEFAULT_BIOS)
    ap.add_argument("--work", help="folder for the machines' data (default: a temporary one)")
    ap.add_argument("--only", nargs="*", help="cases to run")
    ap.add_argument("--plugin", help="a copy of the plugin apic or ioapic to run in place of the installed one")
    ap.add_argument("--keep", action="store_true", help="keep the work folder")
    ap.add_argument("--timeout-ms", type=int, default=60000, help="emulated time the test BIOS gets")
    a = ap.parse_args()

    exe = os.path.abspath(a.pcem)
    bios = os.path.abspath(a.bios).replace("\\", "/")
    work = os.path.abspath(a.work) if a.work else tempfile.mkdtemp(prefix="metapc-smp-")
    os.makedirs(work, exist_ok=True)

    ok = True
    for case in CASES:
        if a.only and case[0] not in a.only:
            continue
        device, cpu_name = BOARDS[case[0].split("-")[0]][:2]
        print(f"== {case[0]}: {device}, {case[1]} {cpu_name} on " +
              (f"plugin {case[2]}" if case[2] else "the built-in core") +
              f", APIC plugins: {', '.join(case[4]) or 'none'}", flush=True)
        problems = run_case(exe, bios, work, case, a.timeout_ms, a.plugin)
        for p in problems:
            print("   FAIL: " + p)
        if problems:
            ok = False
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

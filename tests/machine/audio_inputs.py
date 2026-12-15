#!/usr/bin/env python3
"""The cassette recorder through the sound cards' inputs, in whole machines.

Each machine boots the MetaPC test BIOS (no ROM) with one card and the
recorder plugged into one of its inputs ([Audio connections]). The tape is a
WAV made here: a 440 Hz square wave. Once the BIOS is done, the test plays
the tape, programs the card's recording through its ports, as a driver
would (DMA into memory, or the ADC port), and checks what came in: a
440 Hz wave of some size, at the rate the card was given; nothing, if the
recorder is not plugged in.

The drv-* cases run a recording driver in the machine (audio-drivers.S,
assembled into audio-drivers.bin by make-audio-drivers.sh): interrupt
routines, the card's acknowledgement, double buffering, as the drivers of
the time do it. They check every block came, each with its interrupt, none
lost or doubled (the wave goes on unbroken), at the rate the card was given.

  python tests/machine/audio_inputs.py build/dist/bin/pcem.exe
  python tests/machine/audio_inputs.py build/dist/bin/pcem.exe --only wss gus --keep

The cd-* cases put a CD image in the machine (an audio track the test
makes: a 1 kHz sine), play it through ATAPI commands and check the card's
CD connector: the CD heard through the card's CD volume (read_sound, what
the machine sends to its speakers), muted at volume 0, silent when the drive
is disconnected, mixed by the machine itself when no card takes it (and not
when that is turned off), and recorded through the card's CD input.

It drives MetaPC through the MCP server (see cplugin_machines.py)."""

import base64

import argparse
import os
import shutil
import struct
import sys
import tempfile
import wave

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from cplugin_machines import DEFAULT_BIOS, McpClient  # noqa: E402

TONE = 440
BUF = 0x80000  # where the DMA records: 512 KB, free once the test BIOS is done
K6 = ("fic_va503p", 1, 7, "cga", 16384)
PS1 = ("ibmps1_2121", 0, 0, "", 2048)
# The K6 board's parallel port is on a Super I/O chip the test BIOS does not
# set up; this board's is at 378h from power on.
AT386 = ("ami386dx", 0, 3, "cga", 4096)


def make_tape(path, seconds=8, rate=44100):
    half = rate / (2 * TONE)
    with wave.open(path, "wb") as w:
        w.setnchannels(1)
        w.setsampwidth(2)
        w.setframerate(rate)
        w.writeframes(b"".join(struct.pack("<h", 20000 if int(i / half) % 2 else -20000)
                               for i in range(seconds * rate)))


CD_TONE = 1000
CD_SECONDS = 12


def make_cd(folder):
    """An audio CD: one track, a 1 kHz sine (left at full size, right at half), as .bin and .cue."""
    frames = CD_SECONDS * 44100
    import math
    data = bytearray()
    for i in range(frames):
        v = int(20000 * math.sin(2 * math.pi * CD_TONE * i / 44100))
        data += struct.pack("<hh", v, v // 2)
    data += bytes(-len(data) % 2352)
    with open(os.path.join(folder, "tone-cd.bin"), "wb") as f:
        f.write(data)
    cue = os.path.join(folder, "tone-cd.cue")
    with open(cue, "w") as f:
        f.write('FILE "tone-cd.bin" BINARY\n  TRACK 01 AUDIO\n    INDEX 01 00:00:00\n')
    return cue.replace("\\", "/")


def write_config(path, board, bios, tape, plug, sndcard="none", gus=0, lpt="none", devices=None, cd=None,
                 cd_plug=None, cd_direct=None):
    model, table, cpu, gfx, mem = board
    with open(path, "w") as f:
        f.write(f"model = {model}\ncpu_manufacturer = {table}\ncpu = {cpu}\nfpu = builtin\n"
                f"cpu_use_dynarec = 0\ngfxcard = {gfx}\nsndcard = {sndcard}\ngus = {gus}\nmem_size = {mem}\n"
                f"hdd_controller = {'ide' if cd else 'none'}\ndrive_sounds = 0\ndisc_a = \ndisc_b = \n"
                f"custom_bios = {bios}\ncustom_bios_model = {model}\nlpt1_device = {lpt}\n"
                f"tape_image = {tape}\n")
        if cd:
            # the secondary IDE channel's master: ports 170h-177h
            f.write(f"cdrom_drive = 200\ncdrom_channel = 2\ncdrom_path = {cd}\n")
        if cd_direct is not None:
            f.write(f"cdrom_direct_audio = {cd_direct}\n")
        f.write(f"\n[Cassette recorder]\nsound = 0\nvolume = 40\n\n[Audio connections]\ntape = {plug}\n")
        if cd_plug is not None:
            f.write(f"cdrom = {cd_plug}\n")
        for section, keys in (devices or {}).items():
            f.write(f"\n[{section}]\n" + "".join(f"{k} = {v}\n" for k, v in keys.items()))


class Machine:
    def __init__(self, client):
        self.c = client

    def out(self, port, *vals):
        for v in vals:
            self.c.tool("write_port", port=port, bytes=[v])

    def outl(self, port, val):
        self.c.tool("write_port", port=port, values=val, width=32)

    def inp(self, port, width=8):
        return int(self.c.tool("read_port", port=port, width=width).split(":")[1].split()[0], 16)

    def run(self, ms):
        self.c.tool("run_for", ms=ms)

    def dma8(self, ch, addr, length, autoinit=True):
        """An 8-bit channel, device to memory."""
        page = {0: 0x87, 1: 0x83, 2: 0x81, 3: 0x82}[ch]
        self.out(0x0A, 4 | ch)
        self.out(0x0C, 0)
        self.out(0x0B, (0x54 if autoinit else 0x44) | ch)
        self.out(2 * ch, addr & 0xFF, (addr >> 8) & 0xFF)
        self.out(2 * ch + 1, (length - 1) & 0xFF, ((length - 1) >> 8) & 0xFF)
        self.out(page, addr >> 16)
        self.out(0x0A, ch)

    def dma16(self, ch, addr, length):
        """A 16-bit channel (5-7), autoinit, device to memory: addr and length in bytes."""
        c = ch & 3
        page = {1: 0x8B, 2: 0x89, 3: 0x8A}[c]
        words = length // 2
        self.out(0xD4, 4 | c)
        self.out(0xD8, 0)
        self.out(0xD6, 0x54 | c)
        self.out(0xC0 + 4 * c, (addr >> 1) & 0xFF, (addr >> 9) & 0xFF)
        self.out(0xC2 + 4 * c, (words - 1) & 0xFF, ((words - 1) >> 8) & 0xFF)
        self.out(page, (addr >> 16) & 0xFE)
        self.out(0xD4, c)

    def irr(self, irq):
        """The interrupt controller has the IRQ pending (its request register)."""
        port = 0x20 if irq < 8 else 0xA0
        self.out(port, 0x0A)
        return bool(self.inp(port) & (1 << (irq & 7)))

    def outw(self, port, val):
        self.c.tool("write_port", port=port, values=val, width=16)

    def sound(self, ms):
        """What the machine sent to its speakers in the last ms: (left, right) lists of 16-bit samples."""
        text = self.c.tool("read_sound", ms=ms)
        raw = base64.b64decode(text.split("\n", 1)[1])
        vals = struct.unpack(f"<{len(raw) // 2}h", raw)
        return list(vals[0::2]), list(vals[1::2])

    def memory(self, addr, length):
        return bytes.fromhex(self.c.tool("read_memory", address=addr, length=length, format="hex"))


def analyse(samples, rate):
    """Unsigned 8-bit samples: the wave's size (half of peak to peak) and frequency."""
    lo, hi = min(samples), max(samples)
    amp = (hi - lo) / 2
    if amp < 4:
        return amp, 0.0
    mid, hyst = (hi + lo) / 2, amp / 2
    state, edges = samples[0] > mid, []
    for i, s in enumerate(samples):
        if state and s < mid - hyst:
            state = False
            edges.append(i)
        elif not state and s > mid + hyst:
            state = True
            edges.append(i)
    if len(edges) < 3:
        return amp, 0.0
    # from the first edge to the last: what was recorded before the tape came in does not count
    return amp, (len(edges) - 1) / 2 / ((edges[-1] - edges[0]) / rate)


DRIVERS = os.path.join(os.path.dirname(os.path.abspath(__file__)), "audio-drivers.bin")
DRV = 0x10000      # where the driver goes (1000:0000)
DRV_RESULT = 0x30000
DRV_BLOCK = 4096
PROG_PTR, PROG_GO = 0x7F0, 0x7F4  # the test BIOS runs a program once done (testbios.S)
CARD_SB, CARD_WSS, CARD_CS4231, CARD_GUS, CARD_ES1371, CARD_PS1, CARD_SB_DIRECT = range(1, 8)
SBD_DIVISOR = 149  # the timer at 1193182 / 149 = 8008 Hz: 8 interrupts a millisecond


def edges_regular(samples, rate):
    """The square wave's edges come every half period: a block lost, doubled or out of order breaks that."""
    lo, hi = min(samples), max(samples)
    mid, hyst = (hi + lo) / 2, (hi - lo) / 4
    state, last, bad = samples[0] > mid, None, 0
    half = rate / (2 * TONE)
    for i, s in enumerate(samples):
        if (state and s < mid - hyst) or (not state and s > mid + hyst):
            state = not state
            if last is not None and not 0.5 * half <= i - last <= 1.5 * half:
                bad += 1
            last = i
    return bad


def run_driver(m, card, io, irq, dma, rate, blocks, flags=0, timeout=8000):
    """Loads the driver, has the test BIOS call it, waits for it to return: its results."""
    code = open(DRIVERS, "rb").read()
    code = code[:0x10] + struct.pack("<8H", card, io, irq, dma, rate, blocks, flags, timeout) + code[0x20:]
    m.c.tool("write_memory", address=DRV, bytes=code.hex())
    m.c.tool("write_memory", address=PROG_PTR, bytes=struct.pack("<HHH", 0, DRV >> 4, 1).hex())
    for _ in range(timeout // 250 + 8):
        m.run(250)
        if m.memory(PROG_GO, 2) == b"\x02\x00":
            break
    else:
        raise RuntimeError("the driver did not return")
    done, irqs, got, spurious, nbytes, t0, t1, bad = struct.unpack("<4HI3H", m.memory(DRV + 0x30, 18))
    return {"done": done, "irqs": irqs, "blocks": got, "spurious": spurious, "bytes": nbytes,
            "ms": (t1 - t0) & 0xFFFF, "bad": bad}


def driver_case(card, io, irq, dma, rate_setting, rate, blocks=6, flags=0, per_sample=False, setup=None):
    """A recording through the driver: every block, each with its interrupt, in the time the rate gives."""
    def record(m):
        p = []
        port = setup(m) if setup else io
        r = run_driver(m, card, port, irq, dma, rate_setting, blocks, flags)
        print(f"   driver: {r}")
        if r["done"] != 1:
            p.append(f"{r['blocks']} of {blocks} blocks before the time ran out")
        if r["bad"]:
            p.append("the card did not answer as it should (reset)")
        if r["spurious"]:
            p.append(f"{r['spurious']} interrupts the card did not claim")
        want_irqs = blocks * DRV_BLOCK if per_sample else blocks
        if not want_irqs <= r["irqs"] <= want_irqs + (4 if per_sample else 1):
            p.append(f"{r['irqs']} interrupts for {blocks} blocks")
        want_ms = blocks * DRV_BLOCK / rate * 1000  # from the start to the last block's end
        if r["done"] == 1 and not 0.9 * want_ms - 5 <= r["ms"] <= 1.1 * want_ms + 20:
            p.append(f"{r['ms']} ms for {blocks} blocks, expected about {want_ms:.0f}")
        data = m.memory(DRV_RESULT, r["blocks"] * DRV_BLOCK)
        if len(data) > DRV_BLOCK and edges_regular(data, rate):
            p.append("the wave breaks: blocks lost, doubled or out of order")
        return data, rate, p
    return record


def es1371_pci(m):
    """Finds the card and gives it I/O at E000h."""
    dev = None
    for d in range(32):
        m.outl(0xCF8, 0x80000000 | (d << 11))
        if m.inp(0xCFC, 32) & 0xFFFF == 0x1274:
            dev = d
            break
    if dev is None:
        raise RuntimeError("no ES1371 on the PCI bus")
    io = 0xE000
    m.outl(0xCF8, 0x80000000 | (dev << 11) | 0x10)
    m.outl(0xCFC, io | 1)
    m.outl(0xCF8, 0x80000000 | (dev << 11) | 0x04)
    m.outl(0xCFC, 0x0005)
    return io


ES_VF = round(48000 * 32768 / 22050)  # the ADC's sample rate converter for 22050 Hz


# Each card's recording, started once the tape plays: returns (samples, rate).
SB_TC = 211  # time constant: 1000000 / (256 - 211) Hz


def sb_record(m):
    m.out(0x226, 1)
    m.run(10)
    m.out(0x226, 0)
    m.run(10)
    if m.inp(0x22A) != 0xAA:
        raise RuntimeError("the DSP did not reset")
    m.dma8(1, BUF, 0x10000)
    m.out(0x22C, 0x40, SB_TC)          # time constant
    m.out(0x22C, 0x24, 0xFF, 0xFF)     # 8-bit single cycle DMA input, 64 KB
    m.run(1500)
    return m.memory(BUF + 4096, 22000), 1000000 / (256 - SB_TC)


def sbpro_record(m):
    m.out(0x224, 0x0C)
    m.out(0x225, 0x06)  # input: line
    return sb_record(m)


def wss_record(m):
    m.out(0x530, 0x02)  # DMA 1
    m.dma8(1, BUF, 0x10000)
    for index, val in ((0x40, 0x00), (0x41, 0x00), (0x48, 0x07), (0x49, 0x02)):  # line, 22050 Hz mono 8-bit, capture
        m.out(0x534, index)
        m.out(0x535, val)
    m.out(0x534, 0x00)
    m.run(1500)
    return m.memory(BUF + 4096, 22000), 16934400 / 768


def gus_record(m):
    m.out(0x240, 0x00)  # next 2XB write: DMA; line in on
    m.out(0x24B, 0x41)  # DMA 1, record on the same channel
    m.out(0x240, 0x00)
    m.dma8(1, BUF, 0x10000)
    m.out(0x343, 0x48)
    m.out(0x345, 26)    # 9878400 / (16 * 28) Hz
    m.out(0x343, 0x49)
    m.out(0x345, 0x81)  # start, mono, unsigned
    m.run(1500)
    return m.memory(BUF + 4096, 22000), 9878400 / (16 * 28)


def es1371_setup(m):
    """Line in recorded at 22050 Hz mono 8-bit into BUF."""
    io = es1371_pci(m)
    for reg, val in ((0x02, 0x0000), (0x10, 0x0808), (0x1A, 0x0404), (0x1C, 0x0000)):  # line in, recorded at 0 dB
        m.outl(io + 0x14, (reg << 16) | val)
    vf = ES_VF
    for addr, val in ((0x78, 1 << 4), (0x79, (vf >> 5) & 0xFC00), (0x7B, vf & 0x7FFF)):
        m.outl(io + 0x10, (addr << 25) | (1 << 24) | val)
    m.outl(io + 0x0C, 0xD)
    m.outl(io + 0x30, BUF)
    m.outl(io + 0x34, 0x3FFF)  # 64 KB frame
    m.out(io + 0x20, 0x00)     # mono 8-bit
    return io


def es1371_record(m):
    io = es1371_setup(m)
    m.out(io + 0x00, 0x10)     # ADC on
    m.run(1500)
    return m.memory(BUF + 4096, 22000), 48000 * 32768 / round(48000 * 32768 / 22050)


def ps1_record(m):
    m.out(0x203, 45)  # a tick every 45 us: the ADC reads at 22222 Hz
    vals = []
    for _ in range(60):
        m.run(7)
        vals.append(m.inp(0x200))
    return bytes(vals), None


def lpt_reader(port):
    """The cable's default pin, D4, read through a port's data register."""
    def record(m):
        vals = []
        for _ in range(60):
            m.run(7)
            vals.append(0xC0 if m.inp(port) & 0x10 else 0x40)
        return bytes(vals), None
    return record


lpt_record = lpt_reader(0x378)


# The CD drive on the cards' CD connectors.
ATAPI = 0x170  # the secondary IDE channel


def atapi(m, packet):
    """Sends a 12-byte ATAPI packet to the master of the secondary channel; returns the status after it."""
    m.out(ATAPI + 6, 0xA0)
    m.out(ATAPI + 1, 0)
    m.out(ATAPI + 4, 0x00)
    m.out(ATAPI + 5, 0x08)
    m.out(ATAPI + 7, 0xA0)
    m.run(2)
    packet = bytes(packet) + bytes(12 - len(packet))
    for i in range(0, 12, 2):
        m.outw(ATAPI, packet[i] | packet[i + 1] << 8)
    m.run(20)
    st = m.inp(ATAPI + 7)
    while st & 0x08:  # data for the host: read it (a word at a time)
        for _ in range((m.inp(ATAPI + 4) | m.inp(ATAPI + 5) << 8) // 2):
            m.inp(ATAPI, 16)
        m.run(2)
        st = m.inp(ATAPI + 7)
    return st


def cd_play(m):
    """Plays the CD from its start as a driver does: REQUEST SENSE takes the drive's unit attention (the disc
    is new to it), then PLAY AUDIO MSF."""
    for _ in range(4):
        atapi(m, [0x03, 0, 0, 0, 18])
        if not atapi(m, [0x00]) & 0x01:  # TEST UNIT READY: no error once the disc is ready
            break
        m.run(50)
    st = atapi(m, [0x47, 0, 0, 0, 2, 0, CD_SECONDS + 2, 0, 0])  # 00:02:00 to the end
    if st & 0x01:
        raise RuntimeError(f"the drive refused PLAY AUDIO (status {st:02X})")
    m.run(300)


def to8(samples):
    """16-bit samples as unsigned 8-bit, what the analysis takes."""
    return bytes((v >> 8) + 128 for v in samples)


def heard(m, ms=300):
    """The left channel, and the size of each channel's sound: half its peak to peak (the PC speaker at rest
    leaves a constant on the output, which is no sound)."""
    left, right = m.sound(ms)
    return left, (max(left) - min(left)) // 2, (max(right) - min(right)) // 2


def cd_heard_case(loud, quiet, quiet_ratio=None):
    """The CD heard through the card at its CD volume (loud), and not (or quiet_ratio times less, for mixers whose
    lowest volume is no mute: -46 dB on the SB Pro, -62 dB on the SB16) once turned down (quiet)."""
    def record(m):
        p = []
        loud(m)
        cd_play(m)
        left, peak_l, peak_r = heard(m)
        print(f"   CD volume up: peaks {peak_l}/{peak_r}")
        quiet(m)
        m.run(200)
        _, ql, qr = heard(m, 100)
        print(f"   CD volume down: peaks {ql}/{qr}")
        if quiet_ratio is None and max(ql, qr):
            p.append(f"the CD heard at its card's volume 0 (peaks {ql}/{qr})")
        if quiet_ratio is not None and max(ql, qr) * quiet_ratio > max(peak_l, 1):
            p.append(f"the CD barely quieter at its card's lowest volume ({ql} for {peak_l})")
        if peak_l < 2 * max(peak_r, 1) * 0.8 and peak_l > 0:
            p.append(f"left and right are not the CD's (left twice the right): {peak_l}/{peak_r}")
        return to8(left), 48000, p, CD_TONE
    return record


def cd_silent_case(setup=None):
    """The CD playing, and the machine silent."""
    def record(m):
        if setup:
            setup(m)
        cd_play(m)
        left, peak_l, peak_r = heard(m)
        print(f"   peaks {peak_l}/{peak_r}")
        return to8(left), 48000, ([f"the CD heard (peaks {peak_l}/{peak_r})"] if max(peak_l, peak_r) else []), CD_TONE
    return record


def cd_direct_record(m):
    """No card takes the CD: the machine mixes it itself, as it always did."""
    cd_play(m)
    left, peak_l, peak_r = heard(m)
    print(f"   peaks {peak_l}/{peak_r}")
    return to8(left), 48000, [], CD_TONE


def sb16_mixer(m, *pairs):
    for reg, val in pairs:
        m.out(0x224, reg)
        m.out(0x225, val)


def sb16_cd_up(m):
    sb16_mixer(m, (0x30, 0xF8), (0x31, 0xF8), (0x36, 0xF8), (0x37, 0xF8))


def sb16_cd_down(m):
    sb16_mixer(m, (0x36, 0x00), (0x37, 0x00))  # -62 dB


def sb16_cd_switch_off(m):
    sb16_mixer(m, (0x3C, 0x18))  # output switches: line on, CD off, mic off


def sbpro_cd_up(m):
    sb16_mixer(m, (0x22, 0xFF), (0x28, 0xFF))


def sbpro_cd_down(m):
    sb16_mixer(m, (0x28, 0x00))


def es1371_cd(val):
    def f(m):
        io = es1371_pci(m)
        for reg, v in ((0x02, 0x0000), (0x12, val)):
            m.outl(io + 0x14, (reg << 16) | v)
    return f


def cd_record_case(select, record):
    """The CD recorded through the card's CD input: select picks it as the recording source."""
    def rec(m):
        select(m)
        cd_play(m)
        got = record(m)
        return got[0], got[1], list(got[2]) if len(got) > 2 else [], CD_TONE
    return rec


def sb16_select_cd(m):
    sb16_mixer(m, (0x36, 0xF8), (0x37, 0xF8), (0x3D, 0x04), (0x3E, 0x02))  # recording: CD left, CD right


def sbpro_select_cd(m):
    sb16_mixer(m, (0x0C, 0x02))  # input: CD


def sb16_select_mic(m):
    sb16_mixer(m, (0x3D, 0x01), (0x3E, 0x01))  # recording: the microphone only


def es1371_cd_record(m):
    io = es1371_setup(m)
    m.outl(io + 0x14, (0x12 << 16) | 0x0808)  # CD at 0 dB
    m.outl(io + 0x14, (0x1A << 16) | 0x0101)  # record select: CD
    m.out(io + 0x00, 0x10)
    m.run(1500)
    return m.memory(BUF + 4096, 22000), 48000 * 32768 / ES_VF


def cs4231_cd_record(m):
    """The Aztech card's CS4231: its line input (I18/I19, recorded with I0/I1 = 0) is the CD connector."""
    m.out(0x530, 0x02)
    m.dma8(1, BUF, 0x10000)
    for index, val in ((0, 0x00), (1, 0x00), (8, 0x07), (9, 0x02)):
        codec(m, 0x534, index, val)
    m.out(0x534, 0)
    m.run(1500)
    return m.memory(BUF + 4096, 22000), 16934400 / 768


# What drivers lean on besides the samples: the interrupt after a count of
# samples, the end of a DMA block, the formats, 16-bit DMA, the frame in
# memory going round. Each returns (samples, rate, problems).


def expect(problems, what, got, want):
    if bool(got) != want:
        problems.append(f"{what}: {'yes' if got else 'no'}, expected {'yes' if want else 'no'}")


def codec(m, base, index, val):
    m.out(base, 0x40 | index)  # with MCE, as drivers set formats
    m.out(base + 1, val)


def codec_read(m, base, index):
    m.out(base, index)
    return m.inp(base + 1)


def wss_count_record(m):
    """AD1848 mode 1, capture only: the one count register counts captured samples."""
    p = []
    m.out(0x530, 0x0A)  # DMA 1, IRQ 7
    m.dma8(1, BUF, 0x10000)
    for index, val in ((0, 0), (1, 0), (8, 0x07), (15, 2204 & 0xFF), (14, 2204 >> 8), (10, 0x02), (9, 0x02)):
        codec(m, 0x534, index, val)  # line, 22050 Hz mono 8-bit, 2205 samples (100 ms), interrupts, capture
    m.out(0x534, 0)
    m.run(50)
    expect(p, "interrupt after 50 ms", m.inp(0x536) & 1, False)
    m.run(60)
    expect(p, "interrupt after 110 ms (status)", m.inp(0x536) & 1, True)
    expect(p, "interrupt after 110 ms (IRQ 7)", m.irr(7), True)
    m.out(0x536, 0)
    expect(p, "interrupt once acknowledged", m.inp(0x536) & 1, False)
    m.run(100)
    expect(p, "the next one, 100 ms later", m.inp(0x536) & 1, True)
    m.run(1200)
    return m.memory(BUF + 4096, 22000), 16934400 / 768, p


def cs4231_record(m):
    """CS4231 mode 2: capture has its own format (I28) and count (I30/I31), and I24 says which interrupt came."""
    p = []
    m.out(0x530, 0x1A)  # DMA 1, IRQ 10
    m.dma8(1, BUF, 0x10000)
    codec(m, 0x534, 12, 0x40)  # mode 2
    expect(p, "mode 2", codec_read(m, 0x534, 12) & 0x40, True)
    for index, val in ((0, 0x40), (1, 0x40),          # aux 1: the Aztech card's line in
                       (8, 0x47),                     # playback: 16-bit mono, 22050 Hz
                       (28, 0x00),                    # capture: 8-bit mono
                       (15, 0xFF), (14, 0xFF),        # playback count: never reached
                       (31, 2204 & 0xFF), (30, 2204 >> 8),
                       (10, 0x02), (9, 0x02)):
        codec(m, 0x534, index, val)
    m.out(0x534, 0)
    m.run(50)
    expect(p, "interrupt after 50 ms", m.inp(0x536) & 1, False)
    m.run(60)
    expect(p, "interrupt after 110 ms (status)", m.inp(0x536) & 1, True)
    i24 = codec_read(m, 0x534, 24)
    expect(p, "I24 capture interrupt", i24 & 0x20, True)
    expect(p, "I24 playback interrupt", i24 & 0x10, False)
    expect(p, "IRQ 10", m.irr(10), True)
    m.out(0x536, 0)
    expect(p, "I24 once acknowledged", codec_read(m, 0x534, 24) & 0x30, False)
    m.run(1300)
    # 8-bit samples (I28): with I8's 16-bit format the wave would not be there
    return m.memory(BUF + 4096, 22000), 16934400 / 768, p


def gus_tc_record(m):
    """A DMA block of 200 ms that is not autoinit: its end raises the interrupt, 49h bit 6 says sampling."""
    p = []
    m.out(0x240, 0x00)
    m.out(0x24B, 0x41)
    m.out(0x240, 0x00)
    m.dma8(1, BUF, 4410, autoinit=False)
    m.out(0x343, 0x48)
    m.out(0x345, 26)
    m.out(0x343, 0x49)
    m.out(0x345, 0xA1)  # start, mono, unsigned, interrupt at the end
    m.run(100)
    expect(p, "end of DMA after 100 ms", m.inp(0x246) & 0x80, False)
    m.run(150)
    expect(p, "end of DMA after 250 ms (2X6 bit 7)", m.inp(0x246) & 0x80, True)
    m.out(0x343, 0x49)
    expect(p, "sampling's interrupt (49h bit 6)", m.inp(0x345) & 0x40, True)
    expect(p, "2X6 bit 7 once 49h was read", m.inp(0x246) & 0x80, False)
    return m.memory(BUF + 400, 4000), 9878400 / (16 * 28), p


def gus_dma16_record(m):
    """Stereo, on a 16-bit record channel (5): two 8-bit samples a transfer."""
    m.out(0x240, 0x00)
    m.out(0x24B, 0x19)  # playback DMA 1, record DMA 5
    m.out(0x240, 0x00)
    m.dma16(5, BUF, 0x10000)
    m.out(0x343, 0x48)
    m.out(0x345, 26)
    m.out(0x343, 0x49)
    m.out(0x345, 0x87)  # start, stereo, 16-bit channel, unsigned
    m.run(1500)
    data = m.memory(BUF + 4096, 44000)
    p = []
    if data[0::2] != data[1::2]:
        p.append("left and right differ (the tape is mono)")
    return data[0::2], 9878400 / (16 * 28), p


def es1371_count_record(m):
    """The ADC's sample count interrupt, and the frame going round: nothing written past it."""
    p = []
    m.c.tool("write_memory", address=BUF, bytes=" ".join(["55"] * 4096))
    io = es1371_setup(m)
    m.outl(io + 0x34, 0xFF)    # a frame of 256 longwords: 1 KB
    m.c.tool("write_port", port=io + 0x2C, values=2204, width=16)  # 2205 samples between interrupts
    m.out(io + 0x21, 0x04)     # record interrupt on
    m.out(io + 0x00, 0x10)
    m.run(50)
    expect(p, "interrupt after 50 ms", m.inp(io + 0x04) & 1, False)
    m.run(60)
    expect(p, "interrupt after 110 ms", m.inp(io + 0x04) & 1, True)
    expect(p, "interrupt line (status bit 31)", m.inp(io + 0x07) & 0x80, True)
    m.out(io + 0x21, 0x00)
    expect(p, "interrupt once turned off", m.inp(io + 0x04) & 1, False)
    m.run(1000)
    past = m.memory(BUF + 1024, 3072)
    if past != b"\x55" * 3072:
        p.append("the ADC wrote past its frame")
    # the frame is overwritten as it goes round: only ask that the wave is in it
    return m.memory(BUF, 1024), None, p


def ps1_irq_record(m):
    """The ADC's 'data ready' (status bit 4) raises IRQ 7 when enabled; reading the data clears it."""
    p = []
    m.out(0x202, 0x11)  # interrupts on, ADC data ready
    m.out(0x203, 45)
    m.run(10)
    expect(p, "data ready (status bit 4)", m.inp(0x202) & 0x10, True)
    expect(p, "IRQ 7", m.irr(7), True)
    m.inp(0x200)
    expect(p, "data ready once read", m.inp(0x202) & 0x10, False)
    expect(p, "IRQ 7 once read", m.irr(7), False)
    samples, rate = ps1_record(m)
    return samples, rate, p


# name, board, card config, recorder plugged into, recording, the wave should be there
CASES = [
    ("sb16-line", K6, {"sndcard": "sb16"}, "sound.line", sb_record, True),
    ("sbpro-line", K6, {"sndcard": "sbprov2"}, "sound.line", sbpro_record, True),
    ("sb2-mic", K6, {"sndcard": "sb2.0"}, "sound.mic", sb_record, True),
    ("sb16-unplugged", K6, {"sndcard": "sb16"}, "", sb_record, False),
    ("wss-line", K6, {"sndcard": "wss"}, "sound.line", wss_record, True),
    ("gus-line", K6, {"gus": 1}, "sound.line", gus_record, True),
    ("es1371-line", K6, {"sndcard": "es1371"}, "sound.line", es1371_record, True),
    ("ps1-mic", PS1, {}, "sound.mic", ps1_record, True),
    ("lpt-cable", AT386, {"lpt": "tape"}, "lpt1.cassette", lpt_record, True),
    ("lpt2-cable", AT386, {"devices": {"Parallel ports": {"port2": "tape"}}}, "lpt2.cassette", lpt_reader(0x278), True),
    ("lpt2-cable-port1-quiet", AT386, {"devices": {"Parallel ports": {"port2": "tape"}}}, "lpt2.cassette",
     lpt_reader(0x378), False),
    ("wss-count", K6, {"sndcard": "wss"}, "sound.line", wss_count_record, True),
    ("cs4231-mode2", K6, {"sndcard": "azt2316a", "devices": {"Aztech Sound Galaxy Pro 16 AB (Washington)": {"codec": 2}}},
     "sound.line", cs4231_record, True),
    ("gus-dma-end", K6, {"gus": 1}, "sound.line", gus_tc_record, True),
    ("gus-dma16-stereo", K6, {"gus": 1}, "sound.line", gus_dma16_record, True),
    ("es1371-count-frame", K6, {"sndcard": "es1371"}, "sound.line", es1371_count_record, True),
    ("ps1-irq", PS1, {}, "sound.mic", ps1_irq_record, True),
    # the recording driver (audio-drivers.S)
    ("drv-sb16", K6, {"sndcard": "sb16"}, "sound.line",
     driver_case(CARD_SB, 0x220, 7, 1, SB_TC, 1000000 / (256 - SB_TC)), True),
    ("drv-sbpro", K6, {"sndcard": "sbprov2"}, "sound.line",
     driver_case(CARD_SB, 0x220, 7, 1, SB_TC, 1000000 / (256 - SB_TC), flags=0x06), True),
    ("drv-sb2-mic", K6, {"sndcard": "sb2.0"}, "sound.mic",
     driver_case(CARD_SB, 0x220, 7, 1, SB_TC, 1000000 / (256 - SB_TC)), True),
    ("drv-wss", K6, {"sndcard": "wss"}, "sound.line",
     driver_case(CARD_WSS, 0x534, 7, 1, 0x07, 16934400 / 768, flags=0x000A), True),
    ("drv-cs4231", K6, {"sndcard": "azt2316a", "devices": {"Aztech Sound Galaxy Pro 16 AB (Washington)": {"codec": 2}}},
     "sound.line", driver_case(CARD_CS4231, 0x534, 10, 1, 0x07, 16934400 / 768, flags=0x401A), True),
    ("drv-gus", K6, {"gus": 1}, "sound.line",
     driver_case(CARD_GUS, 0x240, 5, 1, 26, 9878400 / (16 * 28), flags=0x0241), True),
    ("drv-es1371", K6, {"sndcard": "es1371"}, "sound.line",
     driver_case(CARD_ES1371, 0, 0xFFFF, 0, (ES_VF >> 5) & 0xFC00, 48000 * 32768 / ES_VF,
                 flags=ES_VF & 0x7FFF, setup=es1371_pci), True),
    ("drv-sb16-direct", K6, {"sndcard": "sb16"}, "sound.line",
     driver_case(CARD_SB_DIRECT, 0x220, 0, 0, SBD_DIVISOR, 1193182 / SBD_DIVISOR, blocks=2, flags=8, per_sample=True),
     True),
    ("drv-sb2-direct", K6, {"sndcard": "sb2.0"}, "sound.mic",
     driver_case(CARD_SB_DIRECT, 0x220, 0, 0, SBD_DIVISOR, 1193182 / SBD_DIVISOR, blocks=2, flags=8, per_sample=True),
     True),
    ("drv-ps1", PS1, {}, "sound.mic",
     driver_case(CARD_PS1, 0x200, 7, 0, 45, 1000000 / 45, blocks=3, per_sample=True), True),
    # a recording selector set to another input records nothing of the tape
    ("sb16-select-mic", K6, {"sndcard": "sb16"}, "sound.line",
     lambda m: (sb16_select_mic(m), sb_record(m))[1], False),
    ("sbpro-select-cd", K6, {"sndcard": "sbprov2"}, "sound.line",
     lambda m: (sbpro_select_cd(m), sb_record(m))[1], False),
    # the CD drive on the cards' CD connectors (cd: the test's CD in the drive)
    ("cd-sb16-heard", K6, {"sndcard": "sb16", "cd": True}, "", cd_heard_case(sb16_cd_up, sb16_cd_down, quiet_ratio=500),
     True),
    ("cd-sb16-switch", K6, {"sndcard": "sb16", "cd": True}, "", cd_heard_case(sb16_cd_up, sb16_cd_switch_off), True),
    ("cd-sbpro-heard", K6, {"sndcard": "sbprov2", "cd": True}, "",
     cd_heard_case(sbpro_cd_up, sbpro_cd_down, quiet_ratio=50), True),
    ("cd-es1371-heard", K6, {"sndcard": "es1371", "cd": True}, "",
     cd_heard_case(es1371_cd(0x0808), es1371_cd(0x8000)), True),
    ("cd-disconnected", K6, {"sndcard": "sb16", "cd": True, "cd_plug": ""}, "", cd_silent_case(sb16_cd_up), False),
    ("cd-no-card", K6, {"cd": True}, "", cd_direct_record, True),
    ("cd-no-card-not-mixed", K6, {"cd": True, "cd_direct": 0}, "", cd_silent_case(), False),
    ("cd-sb16-record", K6, {"sndcard": "sb16", "cd": True}, "", cd_record_case(sb16_select_cd, sb_record), True),
    ("cd-sbpro-record", K6, {"sndcard": "sbprov2", "cd": True}, "", cd_record_case(sbpro_select_cd, sb_record), True),
    ("cd-es1371-record", K6, {"sndcard": "es1371", "cd": True}, "", cd_record_case(lambda m: None, es1371_cd_record),
     True),
    ("cd-cs4231-record", K6, {"sndcard": "azt2316a", "cd": True,
                              "devices": {"Aztech Sound Galaxy Pro 16 AB (Washington)": {"codec": 2}}}, "",
     cd_record_case(lambda m: None, cs4231_cd_record), True),
]


def run_case(exe, bios, work, tape, case):
    name, board, card, plug, record, wave_expected = case
    data = os.path.join(work, name)
    shutil.rmtree(data, ignore_errors=True)
    os.makedirs(data)
    cfg = os.path.join(data, f"{name}.cfg")
    card = dict(card)
    if card.get("cd"):
        card["cd"] = make_cd(data)
    write_config(cfg, board, bios, tape, plug, **card)
    log = open(os.path.join(data, "stderr.txt"), "w")
    client = McpClient([exe, "--config", cfg, "--data-dir", data, "--mcp", "--mcp-paused"], log)
    problems = []
    try:
        client.start()
        client.tool("speed", multiplier="unlimited")  # what counts is emulated time
        m = Machine(client)
        m.run(3000)  # the test BIOS
        client.tool("tape", action="play")
        m.run(500)
        got = record(m)
        samples, rate = got[0], got[1]
        problems += got[2] if len(got) > 2 else []
        tone = got[3] if len(got) > 3 else TONE
        with open(os.path.join(data, "recorded.bin"), "wb") as f:
            f.write(samples)
        if rate:
            amp, freq = analyse(samples, rate)
            print(f"   {len(samples)} samples at {rate:.0f} Hz: size {amp:.0f}, {freq:.1f} Hz")
            if wave_expected and (amp < 20 or abs(freq - tone) > tone * 0.03):
                problems.append(f"expected a {tone} Hz wave")
            if not wave_expected and amp >= 4:
                problems.append("expected silence")
        else:
            lo, hi = min(samples), max(samples)
            print(f"   {len(samples)} reads: {lo:02X} to {hi:02X}")
            if wave_expected and hi - lo < 40:
                problems.append("the input does not follow the tape")
            if not wave_expected and hi != lo:
                problems.append("the input follows the tape")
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
    ap.add_argument("--work", help="folder for the machines' data (default: a temporary one)")
    ap.add_argument("--only", nargs="*", help="cases to run")
    ap.add_argument("--keep", action="store_true", help="keep the work folder")
    a = ap.parse_args()

    exe = os.path.abspath(a.pcem)
    bios = os.path.abspath(a.bios).replace("\\", "/")
    work = os.path.abspath(a.work) if a.work else tempfile.mkdtemp(prefix="metapc-audio-")
    os.makedirs(work, exist_ok=True)
    tape = os.path.join(work, "tone.wav")
    make_tape(tape)

    ok = True
    for case in CASES:
        if a.only and case[0] not in a.only:
            continue
        print(f"== {case[0]}: tape into {case[3] or 'nothing'}", flush=True)
        problems = run_case(exe, bios, work, tape.replace("\\", "/"), case)
        for p in problems:
            print("   FAIL: " + p)
        ok = ok and not problems
        if not problems:
            print("   PASS")

    if not a.keep and not a.work and ok:
        shutil.rmtree(work, ignore_errors=True)
    else:
        print(f"machines' data in {work}")
    print("ALL PASSED" if ok else "FAILED")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())

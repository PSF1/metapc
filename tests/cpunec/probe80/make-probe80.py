#!/usr/bin/env python3
"""Build PROBE80.COM, a DOS program that records how a NEC V20/V30 sets the
flags in its 8080 emulation mode (issue #24: the auxiliary carry and DAA).

    python3 tests/cpunec/probe80/make-probe80.py [OUT.COM]

The program enters the 8080 emulation mode (BRKEM), runs one 8080 instruction
over every input, stores the 8080 flags (PUSH PSW) and, for the one-operand
instructions, A, comes back (RETEM) and writes it all to PROBE80.BIN in the
current directory. Its passes are listed in the file's header, so that
`test-nec probe80 PROBE80.BIN` can compare the file with the 8080's flags and
with the V20's x86 ones without knowing this script.

PROBE80.BIN: "PROBE80" 01, the number of passes (a word), the passes (8 bytes
each: opcode, flags in, first B, number of B values, the two bytes stored for
each result (70 23: MOV M,B; INX H stores A, 00 00 does not), length (a
word)), then the data of every pass in order: for A = 0..255, for each B, A
(when stored) then the flags.

The code is assembled here by hand (8086 for the DOS side, 8080 for the
probe), so that it needs no assembler.

Copyright (C) 2026 Pedro A. Pelaez
Licensed under the GNU General Public License, version 2 (see COPYING).
"""
import struct
import sys

ORG = 0x100
VECTOR = 0x61          # BRKEM vector, saved and restored
BUFFER = 0x8000        # the 8080 code stores the results at 8000-FFFF
NATIVE_SP = 0x7F00
STACK_8080 = 0x7FF0

STORE_A = (0x70, 0x23)  # MOV M,B; INX H (A was popped into B)
NO_A = (0x00, 0x00)     # NOP NOP

ALU = {"ADD": 0x80, "ADC": 0x88, "SUB": 0x90, "SBB": 0x98,
       "ANA": 0xA0, "XRA": 0xA8, "ORA": 0xB0, "CMP": 0xB8}


def passes():
    """(opcode, flags in, first B, B count, store, length)"""
    out = []
    # The two-operand instructions, A op B over every A and B, the flags only.
    # Flags in: bit 1 always set; the carry (bit 0) for ADC/SBB, the
    # auxiliary carry (bit 4) and the carry before the logical ones, to see
    # whether they clear them.
    for name, fins in (("ADD", [0x02]), ("ADC", [0x02, 0x03]), ("SUB", [0x02]),
                       ("SBB", [0x02, 0x03]), ("ANA", [0x13]), ("XRA", [0x13]),
                       ("ORA", [0x13]), ("CMP", [0x02])):
        for fin in fins:
            for b0 in (0x00, 0x80):
                out.append((ALU[name], fin, b0, 0x80, NO_A, 0x8000))
    # INR A, DCR A, DAA: A and the flags, over every A, with the carry and the
    # auxiliary carry in.
    for op, fins in ((0x3C, [0x02, 0x13]), (0x3D, [0x02, 0x13]),
                     (0x27, [0x02, 0x03, 0x12, 0x13])):
        for fin in fins:
            out.append((op, fin, 0x00, 0x01, STORE_A, 0x200))
    return out


class Asm:
    def __init__(self):
        self.items = []

    def b(self, *v):
        self.items.extend(("b", x) for x in v)

    def w(self, v):
        """A word: a number or a label (its address)"""
        self.items.append(("w", v))

    def label(self, name):
        self.items.append(("label", name))

    def jcc(self, cc, target):
        """A conditional jump anywhere: the opposite short jump over a near JMP"""
        self.b(cc ^ 1, 3)
        self.items.append(("near", target))

    def jmp(self, target):
        self.items.append(("near", target))

    def text(self, s):
        self.b(*s.encode("ascii"))

    def build(self):
        size = {"b": 1, "w": 2, "label": 0, "near": 3}
        labels, pc = {}, ORG
        for kind, v in self.items:
            if kind == "label":
                labels[v] = pc
            pc += size[kind]
        out, pc = bytearray(), ORG
        for kind, v in self.items:
            if kind == "b":
                out.append(v)
            elif kind == "w":
                out += struct.pack("<H", labels[v] if isinstance(v, str) else v)
            elif kind == "near":
                out.append(0xE9)
                out += struct.pack("<H", (labels[v] - (pc + 3)) & 0xFFFF)
            pc += size[kind]
        return bytes(out), labels


JNE, JE, JC, JNC, JB = 0x75, 0x74, 0x72, 0x73, 0x72


def build():
    p = passes()
    a = Asm()
    # ---- DOS side (8086) ----
    a.b(0xFC)                                   # CLD
    a.b(0xBC); a.w(NATIVE_SP)                   # MOV SP,7F00
    a.b(0xBA); a.w("msg_title")                 # MOV DX,msg_title
    a.b(0xB4, 0x09, 0xCD, 0x21)                 # MOV AH,9; INT 21h
    # Only a NEC V-series chip runs D6 as XLAT (Intel: SALC, AL = 00 or FF)
    a.b(0xBB); a.w("xtab")                      # MOV BX,xtab
    a.b(0xB0, 0x01)                             # MOV AL,1
    a.b(0xD6)                                   # XLAT (NEC) / SALC (Intel)
    a.b(0x3C, 0xA5)                             # CMP AL,A5h
    a.jcc(JE, "isnec")
    a.b(0xBA); a.w("msg_notnec")
    a.b(0xB4, 0x09, 0xCD, 0x21)
    a.b(0xB8); a.w(0x4C02)                      # exit 2
    a.b(0xCD, 0x21)
    a.label("isnec")
    a.b(0xB8); a.w(0x3500 | VECTOR)             # get the vector: ES:BX
    a.b(0xCD, 0x21)
    a.b(0x89, 0x1E); a.w("oldoff")              # MOV [oldoff],BX
    a.b(0x8C, 0x06); a.w("oldseg")              # MOV [oldseg],ES
    a.b(0xBA); a.w("e_start")                   # MOV DX,e_start
    a.b(0xB8); a.w(0x2500 | VECTOR)             # set the vector: DS:DX
    a.b(0xCD, 0x21)
    a.b(0xBA); a.w("fname")                     # create PROBE80.BIN
    a.b(0x31, 0xC9)                             # XOR CX,CX
    a.b(0xB4, 0x3C, 0xCD, 0x21)
    a.jcc(JC, "ferr")
    a.b(0xA3); a.w("handle")                    # MOV [handle],AX
    a.b(0x89, 0xC3)                             # MOV BX,AX
    a.b(0xBA); a.w("header")                    # write the header
    a.b(0xB9); a.w(10 + 8 * len(p))
    a.b(0xB4, 0x40, 0xCD, 0x21)
    a.jcc(JC, "ferr")
    a.b(0x39, 0xC8)                             # CMP AX,CX
    a.jcc(JNE, "ferr")
    a.b(0xBE); a.w("table")                     # MOV SI,table
    a.label("ploop")
    a.b(0xAC, 0xA2); a.w("p_op")                # LODSB; MOV [p_op],AL
    a.b(0xAC, 0xA2); a.w("p_fin")
    a.b(0xAC, 0xA2); a.w("p_bstart")
    a.b(0xAC, 0xA2); a.w("p_bcount")
    a.b(0xAD, 0xA3); a.w("p_store")             # LODSW; MOV [p_store],AX
    a.b(0xAD, 0x89, 0xC1)                       # LODSW; MOV CX,AX
    a.b(0x56, 0x51)                             # PUSH SI; PUSH CX
    a.b(0x0F, 0xFF, VECTOR)                     # BRKEM: the 8080 code runs
    a.b(0x59)                                   # POP CX
    a.b(0x8B, 0x1E); a.w("handle")              # MOV BX,[handle]
    a.b(0xBA); a.w(BUFFER)                      # MOV DX,8000h
    a.b(0xB4, 0x40, 0xCD, 0x21)                 # write CX bytes
    a.b(0x5E)                                   # POP SI
    a.jcc(JC, "ferr")
    a.b(0x39, 0xC8)                             # CMP AX,CX
    a.jcc(JNE, "ferr")
    a.b(0xB2, ord("."), 0xB4, 0x02, 0xCD, 0x21) # a dot per pass
    a.b(0x81, 0xFE); a.w("table_end")           # CMP SI,table_end
    a.jcc(JB, "ploop")
    a.b(0x8B, 0x1E); a.w("handle")              # close
    a.b(0xB4, 0x3E, 0xCD, 0x21)
    a.jcc(JC, "ferr")
    a.b(0xBA); a.w("msg_done")
    a.b(0xB4, 0x09, 0xCD, 0x21)
    a.b(0xC6, 0x06); a.w("rc"); a.b(0x00)       # MOV BYTE [rc],0
    a.jmp("finish")
    a.label("ferr")
    a.b(0xBA); a.w("msg_ferr")
    a.b(0xB4, 0x09, 0xCD, 0x21)
    a.label("finish")                           # put the vector back
    a.b(0x8B, 0x16); a.w("oldoff")              # MOV DX,[oldoff]
    a.b(0xB8); a.w(0x2500 | VECTOR)
    a.b(0x8E, 0x1E); a.w("oldseg")              # MOV DS,[oldseg]
    a.b(0xCD, 0x21)
    a.b(0x0E, 0x1F)                             # PUSH CS; POP DS
    a.b(0xA0); a.w("rc")                        # MOV AL,[rc]
    a.b(0xB4, 0x4C, 0xCD, 0x21)                 # exit

    # ---- the probe (8080, in emulation mode; DS = CS) ----
    a.label("e_start")
    a.b(0x31); a.w(STACK_8080)                  # LXI SP,7FF0 (BP)
    a.b(0x21); a.w(BUFFER)                      # LXI H,8000
    a.b(0x16, 0x00)                             # MVI D,0: A in
    a.b(0x3A); a.w("p_fin")                     # LDA fin
    a.b(0x5F)                                   # MOV E,A: flags in
    a.label("loop_a")
    a.b(0x3A); a.w("p_bstart")                  # LDA bstart
    a.b(0x32); a.w("opnd")                      # STA opnd
    a.b(0x3A); a.w("p_bcount")                  # LDA bcount
    a.b(0x32); a.w("cnt")                       # STA cnt
    a.label("loop_b")
    a.b(0x3A); a.w("opnd")                      # LDA opnd
    a.b(0x47)                                   # MOV B,A
    a.b(0xD5, 0xF1)                             # PUSH D; POP PSW: A = D, F = E
    a.label("p_op")
    a.b(0x90)                                   # the instruction (patched)
    a.b(0xF5, 0xC1)                             # PUSH PSW; POP B: B = A, C = F
    a.label("p_store")
    a.b(*STORE_A)                               # MOV M,B; INX H (or NOPs)
    a.b(0x71, 0x23)                             # MOV M,C; INX H
    a.b(0x3A); a.w("opnd")                      # opnd + 1
    a.b(0x3C)
    a.b(0x32); a.w("opnd")
    a.b(0x3A); a.w("cnt")                       # cnt - 1
    a.b(0x3D)
    a.b(0x32); a.w("cnt")
    a.b(0xC2); a.w("loop_b")                    # JNZ loop_b
    a.b(0x14)                                   # INR D
    a.b(0xC2); a.w("loop_a")                    # JNZ loop_a
    a.b(0xED, 0xFD)                             # RETEM

    # ---- data ----
    a.label("p_fin"); a.b(0)
    a.label("p_bstart"); a.b(0)
    a.label("p_bcount"); a.b(0)
    a.label("opnd"); a.b(0)
    a.label("cnt"); a.b(0)
    a.label("xtab"); a.b(0x00, 0xA5)
    a.label("oldoff"); a.w(0)
    a.label("oldseg"); a.w(0)
    a.label("handle"); a.w(0)
    a.label("rc"); a.b(1)
    a.label("fname"); a.text("PROBE80.BIN"); a.b(0)
    a.label("msg_title")
    a.text("PROBE80: the flags of a NEC V20/V30 in 8080 emulation mode, to PROBE80.BIN\r\n$")
    a.label("msg_notnec"); a.text("This is not a NEC V20 or V30.\r\n$")
    a.label("msg_ferr"); a.text("\r\nCannot write PROBE80.BIN.\r\n$")
    a.label("msg_done"); a.text("\r\nDone.\r\n$")
    a.label("header")
    a.text("PROBE80"); a.b(0x01)
    a.w(len(p))
    a.label("table")
    for op, fin, b0, cnt, store, length in p:
        a.b(op, fin, b0, cnt, *store)
        a.w(length)
    a.label("table_end")

    code, labels = a.build()
    assert ORG + len(code) < NATIVE_SP - 0x100, "the program reaches its stack"
    return code


if __name__ == "__main__":
    out = sys.argv[1] if len(sys.argv) > 1 else "PROBE80.COM"
    code = build()
    with open(out, "wb") as f:
        f.write(code)
    print("%s: %d bytes" % (out, len(code)))

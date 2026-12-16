/*
  MetaPC test BIOS: a 64 KB system ROM, written for MetaPC (Copyright 2026
  Pedro A. Pelaez, GPL v2), that boots any MetaPC machine as its custom BIOS
  and checks the CPU the machine runs on. It is no PC BIOS: it offers no
  BIOS services and boots no disk. It is for testing CPU cores (the C plugins
  among them) in a whole emulated machine, without ROMs we may not ship.

  What it does, showing each step on a CGA or MDA screen (its own text, no
  video BIOS) and sending a POST code to port 80h:

    - finds the CPU class: 8086/8088, 80186/V20 (runs 186 instructions),
      80286, 386 or later (and CPUID, an FPU, MMX, 3DNow!)
    - the timer: IRQ 0 from the PIT through the PIC, and HLT woken by it
    - 8086 code: arithmetic, logic, shifts, multiply and divide, BCD,
      strings, calls, interrupts, flags, self-modifying code
    - on 186 and later: 186 instructions
    - on 386 and later: 32-bit code in real mode, the FPU, MMX and 3DNow!
      when CPUID says so, and protected mode with paging: exceptions (#DE,
      #UD, #GP, #PF), page mapping and TLB flushes, self-modifying code,
      and the timer interrupt through the IDT
    - each part hashes what it computed (registers, flags, memory); only
      results every CPU of that class defines go in, so the same code gives
      the same hash on every core. The hashes are compared with the ones
      recorded from MetaPC's built-in cores (expect_* below).

  Results, at 0000:0600 (see tests/machine/README.md):
    +0   "MPCT"           +4  version (1)
    +6   status: 0 running, 1 passed, 2 failed
    +8   CPU class: 0 8086, 1 186, 2 286, 3 386+
    +10  failures         +12 last POST code
    +14  timer ticks seen +16 unexpected interrupts
    +20  hash 8086        +24 hash 186         +28 hash 386 real mode
    +32  hash FPU         +36 hash MMX         +40 hash 3DNow!
    +44  hash protected mode
    +48  CPUID vendor (12 bytes) +60 CPUID features (EDX)
    +64  CPUID extended features (EDX)

  Once done it runs programs a test puts in RAM (devices are tested this way,
  with drivers of the test's own, tests/machine/audio_inputs.py): it waits
  with interrupts off for 0000:07F4 (PROG_GO) to be 1, then calls the far
  pointer at 0000:07F0 (PROG_PTR) with DS = SS = 0, interrupts off, and sets
  PROG_GO to 2 when it returns. The program may use the timer: IRQ 0 counts
  R_TICKS at 1 kHz once it unmasks it.

  Assembled with GNU as by make-testbios.sh into metapc-test-bios.bin. The
  image is the 64 KB at F0000h; all code runs from it with CS = F000h, so a
  label is its offset in that segment (and label + F0000h its address).
*/
        .code16
        .arch i8086

/* ---- RAM layout ---- */
        .set RES, 0x600
        .set R_STATUS, RES + 6
        .set R_CLASS, RES + 8
        .set R_FAILS, RES + 10
        .set R_POST, RES + 12
        .set R_TICKS, RES + 14
        .set R_UNEXP, RES + 16
        .set R_H8086, RES + 20
        .set R_H186, RES + 24
        .set R_H386, RES + 28
        .set R_HFPU, RES + 32
        .set R_HMMX, RES + 36
        .set R_H3DN, RES + 40
        .set R_HPM, RES + 44
        .set R_VENDOR, RES + 48
        .set R_FEAT, RES + 60
        .set R_EXTFEAT, RES + 64

        .set V_HLO, 0x700               /* the running hash */
        .set V_HHI, 0x702
        .set V_SEED, 0x704
        .set V_ROW, 0x706               /* screen row */
        .set V_VSEG, 0x708              /* text memory segment */
        .set V_ITER, 0x70a
        .set V_A, 0x70c                 /* operands */
        .set V_B, 0x70e
        .set V_C, 0x710
        .set V_COL, 0x712               /* screen column, in bytes */
        .set V_CHAR, 0x714              /* character for put_char */
        .set V_TMP, 0x720               /* 16 bytes of scratch */
        .set V_FPU, 0x730               /* FPU present */
        .set V_CRTC, 0x732
        .set V_LOGP, 0x734              /* next free byte of the hash log */
        .set V_SAVESP, 0x736            /* real mode SP while in protected mode */
        .set PROG_PTR, 0x7f0            /* a program to run once done: far pointer */
        .set PROG_GO, 0x7f4             /* 1: run it; 2: it returned (cleared at start with the results) */
        .set HASHLOG, 0x6000            /* segment: the first 32767 values hashed */

        .set PM_RECOVER, 0x740          /* protected mode: where a fault resumes */
        .set PM_NDE, 0x744
        .set PM_NUD, 0x748
        .set PM_GPERR, 0x74c
        .set PM_PFERR, 0x750
        .set PM_CR2, 0x754
        .set PM_TICKS, 0x758
        .set PM_H1, 0x75c
        .set PM_H2, 0x760
        .set PM_SEED, 0x764
        .set PM_NEXC, 0x768
        .set PM_NUNEXP, 0x76c

        .set SMC_CODE, 0x4000           /* real mode self-modifying code */
        .set WORKSEG, 0x2000            /* ES for the workloads: 20000h */
        .set GDT, 0x1000
        .set IDT, 0x1800
        .set PAGEDIR, 0x10000
        .set PAGETAB, 0x11000
        .set PM_SMC, 0x5000

        .set TIMER_VECTOR, 0x20         /* the PIC's IRQ 0, moved here */

/* Flags each instruction group defines (the hash takes only those). */
        .set F_ALL, 0x8d5               /* OF SF ZF AF PF CF */
        .set F_LOGIC, 0x8c5             /* AF undefined */
        .set F_SHIFT, 0x0c5             /* count > 1: OF and AF undefined */
        .set F_SHIFT1, 0x8c5            /* count 1: OF defined */
        .set F_CF, 0x001
        .set F_MUL, 0x801
        .set F_DAA, 0x0d5
        .set F_AAA, 0x011
        .set F_AAM, 0x0c4

        .macro POST code
        movb $\code, %al
        outb %al, $0x80
        movb $\code, %ss:R_POST
        movb $\code, %ss:0x5f0         /* kept by a reset: the step a reset came in */
        .endm

        /* hash in a register (any but SP) */
        .macro MIX reg
        push %ax
        mov \reg, %ax
        call mix
        pop %ax
        .endm

        /* hash in the flags given (they are changed) */
        .macro MIXF mask
        push %ax
        pushf
        pop %ax
        and $\mask, %ax
        call mix
        pop %ax
        .endm

        /* bit of AX set when the jump on condition cc after cmp DI, SI is taken */
        .macro JTEST cc, bit
        cmp %di, %si
        j\cc 1f
        jmp 2f
1:      or $\bit, %ax
2:
        .endm

        .text
        .org 0

/* ============================================================ start */
start:
        cli
        cld
        xor %ax, %ax
        mov %ax, %ds
        mov %ax, %ss
        mov $0x7000, %sp
        movb 0x5f0, %al                 /* the last step before a reset, kept at 5F1h */
        movb %al, 0x5f1
        POST 0x01

        /* clear the variables and the results */
        xor %ax, %ax
        mov %ax, %es
        mov $0x600, %di
        mov $0x100, %cx
        rep stosw
        movw $0x504d, RES               /* "MPCT" */
        movw $0x5443, RES + 2
        movw $1, RES + 4

        /* every interrupt vector: unexpected */
        xor %di, %di
        mov $256, %cx
1:      movw $int_unexpected, %es:(%di)
        movw $0xf000, %es:2(%di)
        add $4, %di
        loop 1b
        movw $int_timer, %es:TIMER_VECTOR * 4
        movw $int_test, %es:0x60 * 4

        call video_init
        POST 0x02
        mov $s_title, %si
        call puts_line
        mov $s_title2, %si
        call puts_line
        incw V_ROW

        call cpu_detect
        POST 0x03
        call timer_test
        POST 0x04

        call work_8086
        POST 0x05
        cmpb $1, R_CLASS
        jb 1f
        call work_186
        POST 0x06
1:      cmpb $3, R_CLASS
        jb 2f
        call work_386
        POST 0x07
        call fpu_test
        POST 0x08
        call mmx_test
        POST 0x09
        call amd3dnow_test
        POST 0x0a
        call pm_test
        POST 0x0b
2:
        /* no interrupt may have come but the timer's */
        mov $s_unexp, %si
        call puts
        mov R_UNEXP, %ax
        call print_hex16
        cmpw $0, R_UNEXP
        je 3f
        mov $s_fail, %si
        call puts
        incw R_FAILS
3:      call newline

        incw V_ROW
        cmpw $0, R_FAILS
        jne 4f
        movw $1, R_STATUS
        mov $s_passed, %si
        call puts_line
        POST 0x0c
        jmp 5f
4:      movw $2, R_STATUS
        mov $s_failed, %si
        call puts
        mov R_FAILS, %ax
        call print_hex16
        call newline
        POST 0xee
5:      jmp prog_wait                   /* (4 bytes, as the parts' hashes take code addresses) */
        nop

/* ============================================================ interrupts */
int_unexpected:
        push %ds
        push %ax
        xor %ax, %ax
        mov %ax, %ds
        incw R_UNEXP
        pop %ax
        pop %ds
        iret

int_timer:
        push %ds
        push %ax
        xor %ax, %ax
        mov %ax, %ds
        incw R_TICKS
        movb $0x20, %al
        outb %al, $0x20
        pop %ax
        pop %ds
        iret

/* the test's own software interrupt: AX = AX + BP, rotated */
int_test:
        add %bp, %ax
        rol $1, %ax
        iret

/* ============================================================ hashing */
/* hash = (hash rol 5) xor AX, high word += low word; keeps every register.
   The values go to a log too (HASHLOG), so where two cores part can be
   found: compare the logs of two machines. */
mix:
        push %bx
        push %cx
        push %dx
        push %di
        push %es
        mov %ss:V_LOGP, %di
        cmp $0xfffe, %di
        je 2f
        mov $HASHLOG, %bx
        mov %bx, %es
        mov %ax, %es:(%di)
        add $2, %di
        mov %di, %ss:V_LOGP
2:      pop %es
        pop %di
        mov %ss:V_HLO, %bx
        mov %ss:V_HHI, %dx
        mov $5, %cx
1:      shl $1, %bx
        rcl $1, %dx
        adc $0, %bx
        loop 1b
        xor %ax, %bx
        add %bx, %dx
        mov %bx, %ss:V_HLO
        mov %dx, %ss:V_HHI
        pop %dx
        pop %cx
        pop %bx
        ret

hash_reset:
        movw $0x1234, %ss:V_HLO
        movw $0x5678, %ss:V_HHI
        movw $0xace1, %ss:V_SEED
        ret

/* AX = next pseudo-random number; keeps the other registers */
rand:
        push %dx
        mov %ss:V_SEED, %ax
        mov $0x6255, %dx
        mul %dx
        add $0x3619, %ax
        mov %ax, %ss:V_SEED
        pop %dx
        ret

/* store the hash at SS:DI */
hash_store:
        push %ax
        mov %ss:V_HLO, %ax
        mov %ax, %ss:(%di)
        mov %ss:V_HHI, %ax
        mov %ax, %ss:2(%di)
        pop %ax
        ret

/* ============================================================ screen */
video_init:
        /* text memory: CGA at B800h, else MDA at B000h */
        mov $0xb800, %ax
        mov %ax, %es
        movw $0xaa55, %es:0
        cmpw $0xaa55, %es:0
        je 1f
        mov $0xb000, %ax
        mov %ax, %es
        movw $0xaa55, %es:0
        cmpw $0xaa55, %es:0
        jne 1f
        movw $0x3b4, V_CRTC
        movb $7, 0x449                  /* BIOS data: mode 7 */
        mov $crtc_mda, %si
        jmp 2f
1:      mov $0xb800, %ax
        mov %ax, %es
        movw $0x3d4, V_CRTC
        movb $3, 0x449                  /* mode 3 */
        mov $crtc_cga, %si
2:      mov %es, V_VSEG
        /* 6845 registers 0-15 */
        mov V_CRTC, %dx
        xor %bl, %bl
3:      mov %bl, %al
        outb %al, %dx
        inc %dx
        movb %cs:(%si), %al
        outb %al, %dx
        dec %dx
        inc %si
        inc %bl
        cmp $16, %bl
        jb 3b
        add $5, %dx                     /* 3D9h: colour select */
        xor %al, %al
        outb %al, %dx
        dec %dx                         /* 3D8h / 3B8h: mode control, text 80x25 on */
        movb $0x29, %al
        outb %al, %dx
        /* the rest of the BIOS data area a screen reader looks at */
        movw $80, 0x44a
        movw $4096, 0x44c
        movw $0, 0x44e
        movw $0, 0x450
        movb $0, 0x462
        mov V_CRTC, %ax
        mov %ax, 0x463
        movb $24, 0x484
        /* clear the screen */
        xor %di, %di
        mov $0x0720, %ax
        mov $2000, %cx
        rep stosw
        movw $0, V_ROW
        ret

/* write the string at CS:SI on the current row from column DI/2 on; DI moves on */
puts_at:
        push %ax
        push %es
        mov V_VSEG, %es
        movb $0x07, %ah
1:      movb %cs:(%si), %al
        inc %si
        or %al, %al
        jz 2f
        stosw
        jmp 1b
2:      pop %es
        pop %ax
        ret

/* DI = where the cursor is in text memory */
row_di:
        push %ax
        push %dx
        mov V_ROW, %ax
        mov $160, %dx
        mul %dx
        add V_COL, %ax
        mov %ax, %di
        pop %dx
        pop %ax
        ret

/* write CS:SI at the cursor */
puts:
        push %di
        push %ax
        push %dx
        call row_di
        call puts_at
        mov V_ROW, %ax                  /* the column: DI - row start */
        mov $160, %dx
        mul %dx
        sub %ax, %di
        mov %di, V_COL
        pop %dx
        pop %ax
        pop %di
        ret

newline:
        incw V_ROW
        movw $0, V_COL
        cmpw $25, V_ROW
        jb 1f
        movw $24, V_ROW
1:      ret

puts_line:
        call puts
        jmp newline

/* write AX in hex at the cursor */
print_hex16:
        push %ax
        push %bx
        push %cx
        push %si
        mov %ax, %bx
        mov $4, %cx
1:      push %cx
        mov $4, %cl
        rol %cl, %bx
        pop %cx
        mov %bx, %si
        and $15, %si
        add $hex_digits, %si
        movb %cs:(%si), %al
        movb %al, V_CHAR
        push %cx
        call put_char
        pop %cx
        loop 1b
        pop %si
        pop %cx
        pop %bx
        pop %ax
        ret

/* write the character in V_CHAR */
put_char:
        push %ax
        push %di
        push %es
        call row_di
        mov V_VSEG, %es
        movb V_CHAR, %al
        movb $0x07, %ah
        stosw
        addw $2, V_COL
        pop %es
        pop %di
        pop %ax
        ret

/* write the dword at SS:DI in hex */
print_hex32:
        push %ax
        mov %ss:2(%di), %ax
        call print_hex16
        mov %ss:(%di), %ax
        call print_hex16
        pop %ax
        ret

/* The end of a test that hashed: SI = its name, DI = its hash in the
   results, BX = the hash MetaPC's built-in cores give (0: none known). */
report:
        call puts
        mov $s_hash, %si
        call puts
        call print_hex32
        mov %cs:(%bx), %ax
        or %cs:2(%bx), %ax
        jz 2f
        mov %cs:(%bx), %ax
        cmp %ss:(%di), %ax
        jne 1f
        mov %cs:2(%bx), %ax
        cmp %ss:2(%di), %ax
        jne 1f
        mov $s_ok, %si
        call puts
        jmp newline
1:      incw R_FAILS
        mov $s_want, %si
        call puts
        push %di
        mov %bx, %di
        call print_hex32_cs
        pop %di
        jmp newline
2:      mov $s_unknown, %si
        call puts
        jmp newline

print_hex32_cs:
        push %ax
        mov %cs:2(%di), %ax
        call print_hex16
        mov %cs:(%di), %ax
        call print_hex16
        pop %ax
        ret

/* ============================================================ CPU */
cpu_detect:
        mov $s_cpu, %si
        call puts
        /* 8086 and 186 keep flags bits 12-15 set */
        xor %ax, %ax
        push %ax
        popf
        pushf
        pop %ax
        and $0xf000, %ax
        cmp $0xf000, %ax
        jne 2f
        /* 186 and V20 push an immediate (68h); the 8086 takes 68h for JO,
           here not taken, followed by a NOP */
        mov %sp, %bx
        xor %ax, %ax                    /* OF = 0 */
        .byte 0x68, 0x00, 0x90
        mov %sp, %cx
        cmp %cx, %bx
        je 1f
        pop %ax
        movb $1, R_CLASS
        mov $s_186, %si
        jmp 9f
1:      movb $0, R_CLASS
        mov $s_8086, %si
        jmp 9f
        .arch i286
2:      /* the 286 clears bits 12-14 in real mode, the 386 keeps them */
        mov $0x7000, %ax
        push %ax
        popf
        pushf
        pop %ax
        and $0x7000, %ax
        jnz 3f
        movb $2, R_CLASS
        mov $s_286, %si
        jmp 9f
        .arch i386
3:      movb $3, R_CLASS
        mov $s_386, %si
        call puts
        /* CPUID, if EFLAGS.ID can change */
        pushfl
        pop %eax
        mov %eax, %ecx
        xor $0x200000, %eax
        push %eax
        popfl
        pushfl
        pop %eax
        push %ecx
        popfl
        cmp %eax, %ecx
        je 8f
        .arch i586
        xor %eax, %eax
        cpuid
        mov %ebx, R_VENDOR
        mov %edx, R_VENDOR + 4
        mov %ecx, R_VENDOR + 8
        mov $1, %eax
        cpuid
        mov %edx, R_FEAT
        mov $0x80000000, %eax
        cpuid
        cmp $0x80000001, %eax
        jb 4f
        mov $0x80000001, %eax
        cpuid
        mov %edx, R_EXTFEAT
        .arch i386
4:      mov $s_cpuid, %si
        call puts
        /* the vendor string, 12 characters */
        mov $R_VENDOR, %bx
        mov $12, %cx
5:      movb (%bx), %al
        movb %al, V_CHAR
        call put_char
        inc %bx
        loop 5b
        mov $s_features, %si
        call puts
        mov $R_FEAT, %di
        call print_hex32
        mov $s_slash, %si
        call puts
        mov $R_EXTFEAT, %di
        call print_hex32
8:      call newline
        ret
        .arch i8086
9:      call puts_line
        ret

/* ============================================================ timer */
timer_test:
        mov $s_timer, %si
        call puts
        /* the PIC(s): IRQs from vector 20h (28h on the second), all masked */
        cmpb $2, R_CLASS
        jb 1f
        movb $0x11, %al                 /* AT: two PICs, cascaded */
        outb %al, $0x20
        movb $TIMER_VECTOR, %al
        outb %al, $0x21
        movb $0x04, %al
        outb %al, $0x21
        movb $0x01, %al
        outb %al, $0x21
        movb $0x11, %al
        outb %al, $0xa0
        movb $0x28, %al
        outb %al, $0xa1
        movb $0x02, %al
        outb %al, $0xa1
        movb $0x01, %al
        outb %al, $0xa1
        movb $0xff, %al
        outb %al, $0xa1
        jmp 2f
1:      movb $0x13, %al                 /* XT: one PIC */
        outb %al, $0x20
        movb $TIMER_VECTOR, %al
        outb %al, $0x21
        movb $0x01, %al
        outb %al, $0x21
2:      movb $0xfe, %al                 /* IRQ 0 only */
        outb %al, $0x21
        /* PIT channel 0: rate generator, 1193 counts, 1 kHz */
        movb $0x34, %al
        outb %al, $0x43
        movb $0xa9, %al
        outb %al, $0x40
        movb $0x04, %al
        outb %al, $0x40
        movw $0, R_TICKS
        sti
        /* busy wait for 20 ticks, a bounded number of rounds */
        mov $0x80, %dx
3:      xor %cx, %cx
4:      cmpw $20, R_TICKS
        jae 5f
        loop 4b
        dec %dx
        jnz 3b
        cli
        mov $s_noirq, %si
        call puts_line
        incw R_FAILS
        jmp 7f
        /* HLT: woken by the next tick */
5:      mov R_TICKS, %bx
        hlt
        cli
        cmp R_TICKS, %bx
        jne 6f
        mov $s_nohlt, %si
        call puts_line
        incw R_FAILS
        jmp 7f
6:      mov $s_ok_ticks, %si
        call puts
        mov R_TICKS, %ax
        call print_hex16
        call newline
7:      cli
        movb $0xff, %al
        outb %al, $0x21
        ret

/* ============================================================ 8086 code */
work_8086:
        call hash_reset
        mov $WORKSEG, %ax
        mov %ax, %es
        /* the self-modifying routine: mov ax, imm16; add ax, bx; retf */
        movb $0xb8, SMC_CODE
        movb $0x01, SMC_CODE + 3
        movb $0xd8, SMC_CODE + 4
        movb $0xcb, SMC_CODE + 5
        movw $256, V_ITER

w86_loop:
        call rand
        mov %ax, V_A
        mov %ax, %si
        call rand
        mov %ax, V_B
        mov %ax, %di
        call rand
        mov %ax, V_C
        mov %ax, %bp

        /* add, adc, sub, sbb, cmp, neg, inc, dec */
        mov %si, %ax
        add %di, %ax
        MIXF F_ALL
        call mix
        mov %si, %ax
        add %di, %ax
        adc %bp, %ax
        MIXF F_ALL
        call mix
        mov %si, %ax
        sub %di, %ax
        MIXF F_ALL
        call mix
        mov %si, %ax
        sub %bp, %ax
        sbb %di, %ax
        MIXF F_ALL
        call mix
        cmp %di, %si
        MIXF F_ALL
        mov %si, %ax
        neg %ax
        MIXF F_ALL
        call mix
        mov %di, %ax
        inc %ax
        MIXF F_ALL
        dec %al
        MIXF F_ALL
        call mix
        mov %si, %ax
        mov %di, %cx
        add %cl, %al
        MIXF F_ALL
        sbb %ch, %ah
        MIXF F_ALL
        call mix
        mov %bp, %ax
        cmp $0x8000, %ax
        MIXF F_ALL
        cmpb $0x80, %ah
        MIXF F_ALL

        /* and, or, xor, test, not */
        mov %si, %ax
        and %di, %ax
        MIXF F_LOGIC
        call mix
        or %bp, %ax
        MIXF F_LOGIC
        call mix
        xor %si, %ax
        MIXF F_LOGIC
        call mix
        test %di, %ax
        MIXF F_LOGIC
        not %ax
        call mix
        xorb $0x5a, %al
        MIXF F_LOGIC
        call mix

        /* shifts and rotates by 1 */
        mov %si, %ax
        shl $1, %ax
        MIXF F_SHIFT1
        call mix
        shr $1, %ax
        MIXF F_SHIFT1
        call mix
        sar $1, %ax
        MIXF F_SHIFT1
        call mix
        rol $1, %ax
        MIXF F_CF
        call mix
        rcr $1, %ax
        MIXF F_CF
        call mix
        /* by CL: 1-15 for words, 1-7 for bytes */
        mov %di, %cx
        and $15, %cl
        jnz 1f
        mov $1, %cl
1:      mov %si, %ax
        shl %cl, %ax
        MIXF F_SHIFT
        call mix
        mov %si, %ax
        shr %cl, %ax
        MIXF F_SHIFT
        call mix
        mov %si, %ax
        sar %cl, %ax
        MIXF F_SHIFT
        call mix
        mov %si, %ax
        rol %cl, %ax
        MIXF F_CF
        call mix
        mov %si, %ax
        ror %cl, %ax
        MIXF F_CF
        call mix
        cmp %di, %si
        mov %si, %ax
        rcl %cl, %ax
        MIXF F_CF
        call mix
        cmp %si, %di
        mov %si, %ax
        rcr %cl, %ax
        MIXF F_CF
        call mix
        and $7, %cl
        jnz 2f
        mov $3, %cl
2:      mov %bp, %ax
        shl %cl, %al
        MIXF F_SHIFT
        sar %cl, %ah
        MIXF F_SHIFT
        call mix
        rol %cl, %al
        MIXF F_CF
        call mix

        /* multiply */
        mov %si, %ax
        mul %di
        MIXF F_MUL
        call mix
        MIX %dx
        mov %si, %ax
        imul %bp
        MIXF F_MUL
        call mix
        MIX %dx
        mov %si, %ax
        mov %di, %cx
        mul %cl
        MIXF F_MUL
        call mix
        mov %bp, %ax
        imul %ch
        MIXF F_MUL
        call mix

        /* divide, never overflowing */
        xor %dx, %dx
        mov %si, %ax
        mov %di, %cx
        or $1, %cx
        div %cx
        call mix
        MIX %dx
        mov %si, %ax
        cwd
        mov %di, %cx
        or $0x0101, %cx
        and $0x7fff, %cx
        idiv %cx
        call mix
        MIX %dx
        mov %bp, %ax
        cwd
        neg %cx
        idiv %cx
        call mix
        MIX %dx
        mov %si, %ax
        xor %ah, %ah
        mov %di, %cx
        or $1, %cl
        div %cl
        call mix
        mov %bp, %ax
        cbw
        mov %di, %cx
        or $0x41, %cl
        and $0x7f, %cl
        idiv %cl
        call mix

        /* BCD */
        mov %si, %ax
        and $0x77, %al
        mov %di, %cx
        and $0x77, %cl
        add %cl, %al
        daa
        MIXF F_DAA
        call mix
        mov %si, %ax
        and $0x77, %al
        sub %cl, %al
        das
        MIXF F_DAA
        call mix
        mov %si, %ax
        and $0x0707, %ax
        mov %di, %cx
        and $7, %cl
        add %cl, %al
        aaa
        MIXF F_AAA
        call mix
        mov %si, %ax
        and $0x0707, %ax
        sub %cl, %al
        aas
        MIXF F_AAA
        call mix
        mov %bp, %ax
        aam
        MIXF F_AAM
        call mix
        mov %si, %ax
        aad
        MIXF F_AAM
        call mix

        /* conversions, exchanges, effective addresses */
        mov %si, %ax
        cbw
        call mix
        cwd
        MIX %dx
        mov %si, %ax
        mov %di, %cx
        xchg %ax, %cx
        xchg %cl, %ah
        call mix
        MIX %cx
        mov %si, %bx
        lea 0x1234(%bx, %di), %ax
        call mix
        lea -5(%bp, %si), %ax
        call mix
        lea 0x77(%bp), %ax
        call mix

        /* memory operands, through ES */
        mov %di, %bx
        and $0x0ffe, %bx
        mov %si, %es:(%bx)
        add %bp, %es:(%bx)
        MIXF F_ALL
        incb %es:1(%bx)
        MIXF F_ALL
        mov %es:(%bx), %ax
        call mix
        xor %es:(%bx), %si
        MIX %si
        mov V_A, %si

        /* table lookup */
        mov %si, %ax
        mov $xlat_table, %bx
        xlat %cs:(%bx)
        call mix

        /* calls and interrupts */
        mov %si, %ax
        call sub_near
        call mix
        lcall $0xf000, $sub_far
        call mix
        int $0x60
        call mix

        /* flags through the stack (not TF, not IF) */
        mov %si, %ax
        and $0x0cd5, %ax
        push %ax
        popf
        pushf
        pop %ax
        cld
        and $0x0cd5, %ax
        call mix

        /* conditional jumps */
        xor %ax, %ax
        JTEST o, 0x0001
        JTEST no, 0x0002
        JTEST b, 0x0004
        JTEST ae, 0x0008
        JTEST e, 0x0010
        JTEST ne, 0x0020
        JTEST be, 0x0040
        JTEST a, 0x0080
        JTEST s, 0x0100
        JTEST ns, 0x0200
        JTEST p, 0x0400
        JTEST np, 0x0800
        JTEST l, 0x1000
        JTEST ge, 0x2000
        JTEST le, 0x4000
        JTEST g, 0x8000
        call mix

        /* loops */
        mov %di, %cx
        and $15, %cx
        xor %ax, %ax
        jcxz 2f
1:      add %si, %ax
        loop 1b
2:      call mix

        /* strings */
        push %si
        push %di
        mov V_A, %ax
        mov $0x1000, %di
        mov $32, %cx
        rep stosw
        push %ds
        push %cs
        pop %ds
        mov $string_table, %si
        mov $0x1100, %di
        mov $48, %cx
        rep movsb
        pop %ds
        mov V_B, %bx
        and $31, %bx
        mov V_C, %ax
        movb %ah, %es:0x1100(%bx)
        push %ds
        push %cs
        pop %ds
        mov $string_table, %si
        mov $0x1100, %di
        mov $48, %cx
        repe cmpsb
        pop %ds
        MIXF F_ALL
        MIX %cx
        MIX %si
        MIX %di
        mov $0x1100, %di
        mov V_C, %ax
        mov $48, %cx
        repne scasb
        MIXF F_ALL
        MIX %cx
        MIX %di
        push %ds
        push %es
        pop %ds
        mov $0x1010, %si
        std
        lodsw
        lodsw
        cld
        pop %ds
        call mix
        MIX %si
        mov %es:0x1000, %ax
        call mix
        pop %di
        pop %si

        /* far pointers */
        mov %si, V_TMP
        mov %di, V_TMP + 2
        push %ds
        lds V_TMP, %bx
        mov %ds, %ax
        pop %ds
        call mix
        MIX %bx
        les V_TMP, %bx
        mov %es, %ax
        call mix
        mov $WORKSEG, %ax
        mov %ax, %es

        /* self-modifying code: change the routine, then call it */
        mov %si, SMC_CODE + 1
        mov V_ITER, %ax
        and $1, %al
        movb $0x01, %al                 /* add ax, bx */
        jz 3f
        movb $0x29, %al                 /* sub ax, bx */
3:      movb %al, SMC_CODE + 3
        mov %di, %bx
        lcall $0x0000, $SMC_CODE
        call mix

        decw V_ITER
        jz 4f
        jmp w86_loop
4:
        mov $s_8086code, %si
        mov $R_H8086, %di
        call hash_store
        mov $expect_8086, %bx
        call report
        ret

sub_near:
        rol $1, %ax
        xor %di, %ax
        ret

sub_far:
        add %si, %ax
        ror $1, %ax
        lret

/* ============================================================ 186 code */
        .arch i186
work_186:
        call hash_reset
        movw $64, V_ITER
w186_loop:
        call rand
        mov %ax, %si
        call rand
        mov %ax, %di
        call rand
        mov %ax, %bp

        /* pusha / popa */
        mov %si, %ax
        mov %di, %bx
        mov %bp, %cx
        mov $0x1234, %dx
        push %bp
        pusha
        mov %sp, %bp
        mov 0(%bp), %ax
        call mix
        mov 2(%bp), %ax
        call mix
        mov 4(%bp), %ax
        call mix
        mov 6(%bp), %ax
        call mix
        mov 8(%bp), %ax
        call mix
        mov 10(%bp), %ax
        call mix
        mov 12(%bp), %ax
        call mix
        mov 14(%bp), %ax
        call mix
        xor %ax, %ax
        xor %bx, %bx
        popa
        pop %bp
        call mix
        MIX %bx

        /* imul with an immediate */
        imul $0x1234, %si, %ax
        MIXF F_MUL
        call mix
        imul $-7, %di, %ax
        MIXF F_MUL
        call mix

        /* shifts and rotates by an immediate */
        mov %si, %ax
        shl $5, %ax
        MIXF F_SHIFT
        call mix
        shr $3, %ax
        MIXF F_SHIFT
        call mix
        sar $7, %ax
        MIXF F_SHIFT
        call mix
        rol $4, %ax
        MIXF F_CF
        call mix
        rcr $3, %ax
        MIXF F_CF
        call mix
        shlb $3, %al
        MIXF F_SHIFT
        call mix

        /* push immediate */
        push $0x5678
        pop %ax
        call mix
        push $-3
        pop %ax
        call mix

        /* enter / leave */
        mov %sp, %bx
        enter $8, $0
        mov %bp, %ax
        sub %sp, %ax
        call mix
        leave
        enter $4, $1
        mov %bp, %ax
        sub %sp, %ax
        call mix
        mov (%bp), %ax
        sub %bx, %ax
        call mix
        leave
        cmp %sp, %bx
        MIXF F_ALL

        /* bound, inside the bounds */
        movw $0, V_TMP
        movw $0x7fff, V_TMP + 2
        mov %si, %ax
        and $0x3fff, %ax
        bound %ax, V_TMP
        call mix

        decw V_ITER
        jz 1f
        jmp w186_loop
1:
        mov $s_186code, %si
        mov $R_H186, %di
        call hash_store
        mov $expect_186, %bx
        call report
        ret

/* ============================================================ 386 code */
        .arch i386

/* hash EAX */
mix32:
        call mix
        ror $16, %eax
        call mix
        ror $16, %eax
        ret

rand32:
        call rand
        shl $16, %eax
        call rand
        ret

work_386:
        /* the internal cache on (CR0.CD and NW clear; a 486 starts with them
           set, a 386 has none): MetaPC's recompiler only interprets while
           the cache is off, so this way the 386 and later parts run its
           compiled code too */
        mov %cr0, %eax
        and $0x9fffffff, %eax
        mov %eax, %cr0
        call hash_reset
        mov $WORKSEG, %ax
        mov %ax, %es
        movw $128, V_ITER
w386_loop:
        call rand32
        mov %eax, %esi
        call rand32
        mov %eax, %edi
        call rand32
        mov %eax, %ebp

        mov %esi, %eax
        add %edi, %eax
        MIXF F_ALL
        call mix32
        adc %ebp, %eax
        MIXF F_ALL
        call mix32
        sub %esi, %eax
        sbb %edi, %eax
        MIXF F_ALL
        call mix32
        mov %esi, %eax
        imul %edi, %eax
        MIXF F_MUL
        call mix32
        imul $0x12345, %ebp, %eax
        MIXF F_MUL
        call mix32
        mov %esi, %eax
        mul %edi
        call mix32
        mov %edx, %eax
        call mix32

        /* double shifts, bit scans, bit tests */
        mov %esi, %eax
        shld $7, %edi, %eax
        MIXF F_CF
        call mix32
        mov %edi, %ecx
        and $15, %cl
        jnz 1f
        mov $1, %cl
1:      mov %esi, %eax
        shrd %cl, %ebp, %eax
        MIXF F_CF
        call mix32
        mov %esi, %eax
        or $0x10, %eax
        bsf %eax, %eax
        call mix32
        mov %edi, %eax
        or $0x10, %eax
        bsr %eax, %eax
        call mix32
        mov %esi, %eax
        bt %ecx, %eax
        MIXF F_CF
        bts $5, %eax
        MIXF F_CF
        btr %ecx, %eax
        MIXF F_CF
        btc $30, %eax
        MIXF F_CF
        call mix32

        /* extensions, set on condition */
        movzbl %al, %eax
        call mix32
        movswl %di, %eax
        call mix32
        movsbw %bl, %ax
        call mix
        cmp %edi, %esi
        setl %al
        setb %ah
        call mix
        cmp %ebp, %esi
        setg %al
        seta %ah
        call mix

        /* 32-bit divide, never overflowing */
        mov %esi, %eax
        cdq
        mov %edi, %ecx
        or $0x10001, %ecx
        and $0x7fffffff, %ecx
        idiv %ecx
        call mix32
        mov %edx, %eax
        call mix32
        mov %esi, %eax
        xor %edx, %edx
        mov %ebp, %ecx
        or $1, %ecx
        div %ecx
        call mix32
        mov %edx, %eax
        call mix32

        /* 32-bit addressing, inside the 64 KB segment */
        mov %edi, %ebx
        and $0x3ff, %ebx
        mov %esi, %ecx
        and $0x3ff, %ecx
        mov %ebp, %es:0x100(%ebx, %ecx, 4)
        addl %esi, %es:0x100(%ebx, %ecx, 4)
        MIXF F_ALL
        mov %es:0x100(%ebx, %ecx, 4), %eax
        call mix32
        lea 0x10(%ebx, %ecx, 8), %eax
        call mix32

        /* rotates, 32-bit */
        mov %esi, %eax
        rol $13, %eax
        MIXF F_CF
        call mix32
        mov %edi, %ecx
        and $31, %cl
        jnz 2f
        mov $1, %cl
2:      sar %cl, %eax
        MIXF F_SHIFT
        call mix32

        decw V_ITER
        jz 3f
        jmp w386_loop
3:
        mov $s_386code, %si
        mov $R_H386, %di
        call hash_store
        mov $expect_386, %bx
        call report
        ret

/* ============================================================ FPU */
        .arch .387
fpu_test:
        /* there is an FPU if FNINIT clears the status word */
        movw $0x5a5a, V_TMP
        fninit
        fnstsw V_TMP
        cmpw $0, V_TMP
        je 1f
        mov $s_fpu, %si
        call puts
        mov $s_none, %si
        call puts_line
        ret
1:      movb $1, V_FPU
        call hash_reset
        movw $64, V_ITER
2:      call rand32
        and $0x7fffffff, %eax
        mov %eax, V_TMP
        call rand32
        and $0x0000ffff, %eax
        inc %eax
        mov %eax, V_TMP + 4
        /* a * b, a / b, sqrt a, rounded to integers and exactly */
        fildl V_TMP
        fildl V_TMP + 4
        fmulp
        fistpl V_TMP + 8
        mov V_TMP + 8, %eax
        call mix32
        fildl V_TMP
        fildl V_TMP + 4
        fdivrp
        fstl V_TMP + 8
        mov V_TMP + 8, %eax
        call mix32
        mov V_TMP + 12, %eax
        call mix32
        frndint
        fistpl V_TMP + 8
        mov V_TMP + 8, %eax
        call mix32
        fildl V_TMP
        fsqrt
        fstpl V_TMP + 8
        mov V_TMP + 8, %eax
        call mix32
        mov V_TMP + 12, %eax
        call mix32
        /* compare */
        fildl V_TMP
        fildl V_TMP + 4
        fcompp
        fnstsw %ax
        and $0x4500, %ax
        call mix
        /* rounding down, then up */
        fnstcw V_TMP + 8
        mov V_TMP + 8, %ax
        and $0xf3ff, %ax
        or $0x0400, %ax
        mov %ax, V_TMP + 10
        fldcw V_TMP + 10
        fildl V_TMP
        fidivl V_TMP + 4
        fistpl V_TMP + 12
        mov V_TMP + 12, %eax
        call mix32
        orw $0x0800, V_TMP + 10
        andw $0xfbff, V_TMP + 10
        fldcw V_TMP + 10
        fildl V_TMP
        fchs
        fidivl V_TMP + 4
        fistpl V_TMP + 12
        mov V_TMP + 12, %eax
        call mix32
        fldcw V_TMP + 8
        /* remainder, constants, BCD */
        fildl V_TMP + 4
        fildl V_TMP
        fprem
        fstp %st(1)
        fistpl V_TMP + 12
        mov V_TMP + 12, %eax
        call mix32
        fldpi
        fld1
        faddp
        fstpl V_TMP + 8
        mov V_TMP + 8, %eax
        call mix32
        mov V_TMP + 12, %eax
        call mix32
        fildl V_TMP + 4
        fbstp V_TMP
        mov V_TMP, %eax
        call mix32
        fninit
        decw V_ITER
        jz 3f
        jmp 2b
3:
        mov $s_fpucode, %si
        mov $R_HFPU, %di
        call hash_store
        mov $expect_fpu, %bx
        call report
        ret

/* ============================================================ MMX */
        .arch .mmx
mmx_test:
        testl $0x800000, R_FEAT
        jnz 1f
        ret
1:      call hash_reset
        movw $64, V_ITER
2:      call rand32
        mov %eax, V_TMP
        call rand32
        mov %eax, V_TMP + 4
        call rand32
        mov %eax, V_TMP + 8
        call rand32
        mov %eax, V_TMP + 12
        movq V_TMP, %mm0
        movq V_TMP + 8, %mm1
        movq %mm0, %mm2
        paddw %mm1, %mm2
        movq %mm0, %mm3
        psubusb %mm1, %mm3
        movq %mm0, %mm4
        pmullw %mm1, %mm4
        movq %mm0, %mm5
        pmulhw %mm1, %mm5
        movq %mm0, %mm6
        pcmpgtw %mm1, %mm6
        movq %mm0, %mm7
        packsswb %mm1, %mm7
        pxor %mm2, %mm3
        por %mm4, %mm5
        pand %mm6, %mm7
        punpcklbw %mm1, %mm0
        psllq $7, %mm1
        psrad $3, %mm2
        paddsw %mm3, %mm0
        pmaddwd %mm5, %mm1
        pcmpeqb %mm7, %mm2
        movd %mm0, %eax
        call mix32
        movd %mm1, %eax
        call mix32
        movd %mm2, %eax
        call mix32
        psrlq $32, %mm0
        movd %mm0, %eax
        call mix32
        movq %mm5, V_TMP
        mov V_TMP, %eax
        call mix32
        mov V_TMP + 4, %eax
        call mix32
        movq %mm7, V_TMP
        mov V_TMP, %eax
        call mix32
        mov V_TMP + 4, %eax
        call mix32
        emms
        decw V_ITER
        jz 3f
        jmp 2b
3:
        mov $s_mmxcode, %si
        mov $R_HMMX, %di
        call hash_store
        mov $expect_mmx, %bx
        call report
        ret

/* ============================================================ 3DNow! */
        .arch .3dnow
amd3dnow_test:
        testl $0x80000000, R_EXTFEAT
        jnz 1f
        ret
1:      call hash_reset
        movw $64, V_ITER
2:      call rand32
        and $0xffff, %eax
        mov %eax, V_TMP
        call rand32
        and $0x7fff, %eax
        neg %eax
        mov %eax, V_TMP + 4
        call rand32
        and $0xff, %eax
        inc %eax
        mov %eax, V_TMP + 8
        call rand32
        and $0x3ff, %eax
        mov %eax, V_TMP + 12
        femms
        movq V_TMP, %mm0
        movq V_TMP + 8, %mm1
        pi2fd %mm0, %mm0
        pi2fd %mm1, %mm1
        movq %mm0, %mm2
        pfadd %mm1, %mm2
        movq %mm0, %mm3
        pfmul %mm1, %mm3
        movq %mm0, %mm4
        pfsub %mm1, %mm4
        movq %mm0, %mm5
        pfmax %mm1, %mm5
        movq %mm0, %mm6
        pfcmpge %mm1, %mm6
        pfacc %mm3, %mm2
        movq %mm2, V_TMP
        mov V_TMP, %eax
        call mix32
        mov V_TMP + 4, %eax
        call mix32
        pf2id %mm3, %mm3
        movq %mm3, V_TMP
        mov V_TMP, %eax
        call mix32
        mov V_TMP + 4, %eax
        call mix32
        pf2id %mm4, %mm4
        movd %mm4, %eax
        call mix32
        movd %mm5, %eax
        call mix32
        movd %mm6, %eax
        call mix32
        femms
        decw V_ITER
        jz 3f
        jmp 2b
3:
        mov $s_3dncode, %si
        mov $R_H3DN, %di
        call hash_store
        mov $expect_3dnow, %bx
        call report
        ret

/* ============================================================ protected mode */
        .arch i386
        .set ROMBASE, 0xf0000

        /* a gate in the IDT: vector, handler */
        .macro GATE vec, handler
        movw $\handler, IDT + \vec * 8
        movw $0x08, IDT + \vec * 8 + 2
        movw $0x8e00, IDT + \vec * 8 + 4
        movw $0x000f, IDT + \vec * 8 + 6
        .endm

pm_test:
        cli
        mov %sp, V_SAVESP
        xor %ax, %ax
        mov %ax, %es
        /* the GDT, copied to RAM */
        push %ds
        push %cs
        pop %ds
        mov $gdt_rom, %si
        mov $GDT, %di
        mov $(gdt_rom_end - gdt_rom) / 2, %cx
        rep movsw
        pop %ds
        /* the IDT: every vector unexpected, but those the test uses */
        mov $IDT, %di
        mov $0x30, %cx
1:      movw $pm_unexpected, (%di)
        movw $0x08, 2(%di)
        movw $0x8e00, 4(%di)
        movw $0x000f, 6(%di)
        add $8, %di
        loop 1b
        GATE 0, pm_de
        GATE 6, pm_ud
        GATE 13, pm_gp
        GATE 14, pm_pf
        GATE TIMER_VECTOR, pm_timer
        /* paging: the first 4 MB mapped to themselves, but page 50h, which
           is not present, and page 51h, which shows page 20h */
        mov $PAGEDIR >> 4, %ax
        mov %ax, %es
        xor %di, %di
        xor %eax, %eax
        mov $1024, %cx
        rep stosl
        movl $PAGETAB | 3, %es:0
        mov $PAGETAB >> 4, %ax
        mov %ax, %es
        xor %di, %di
        mov $3, %eax
        mov $1024, %cx
2:      stosl
        add $0x1000, %eax
        loop 2b
        movl $0, %es:0x50 * 4
        movl $0x20003, %es:0x51 * 4
        mov $WORKSEG, %ax
        mov %ax, %es
        /* the IRQ 0 is wanted here too */
        movb $0xfe, %al
        outb %al, $0x21

        lgdtl %cs:gdtr_rom
        mov %cr0, %eax
        or $1, %eax
        mov %eax, %cr0
        ljmpl $0x08, $pm32 + ROMBASE

        .code32
pm32:
        mov $0x10, %ax
        mov %ax, %ds
        mov %ax, %es
        mov %ax, %fs
        mov %ax, %gs
        mov %ax, %ss
        mov $0x8000, %esp
        lidt idtr_rom + ROMBASE
        mov $PAGEDIR, %eax
        mov %eax, %cr3
        mov %cr0, %eax
        or $0x80000000, %eax
        mov %eax, %cr0
        jmp 1f
1:
        movl $0x1234567, PM_H1
        movl $0x89abcdef, PM_H2
        movl $0xbeef, PM_SEED
        xor %eax, %eax
        mov %eax, PM_NDE
        mov %eax, PM_NUD
        mov %eax, PM_GPERR
        mov %eax, PM_PFERR
        mov %eax, PM_CR2
        mov %eax, PM_TICKS
        mov %eax, PM_NEXC
        mov %eax, PM_NUNEXP

        /* the self-modifying routine: mov eax, imm32; ret */
        movb $0xb8, PM_SMC
        movb $0xc3, PM_SMC + 5

        /* integer work on paged memory, 256 rounds */
        mov $256, %ebp
2:      call pm_rand
        mov %eax, %esi
        call pm_rand
        mov %eax, %edi
        mov %esi, %eax
        add %edi, %eax
        call pm_mix
        imul %esi, %eax
        call pm_mix
        rol $7, %eax
        xor %edi, %eax
        call pm_mix
        mov %esi, %ebx
        and $0xfffc, %ebx
        mov %eax, 0x30000(%ebx)
        add %edi, 0x30000(%ebx)
        mov 0x30000(%ebx), %eax
        call pm_mix
        /* the same page through two linear addresses */
        mov %edi, %ebx
        and $0xffc, %ebx
        mov %esi, 0x51000(%ebx)
        mov 0x20000(%ebx), %eax
        call pm_mix
        /* self-modifying code */
        mov %esi, PM_SMC + 1
        mov $PM_SMC, %eax
        call *%eax
        call pm_mix
        dec %ebp
        jnz 2b

        /* strings */
        cld
        mov $0x30000, %esi
        mov $0x34000, %edi
        mov $256, %ecx
        rep movsl
        mov $0x30000, %esi
        mov $0x34000, %edi
        movl $0, 0x34200
        mov $256, %ecx
        repe cmpsl
        mov %ecx, %eax
        call pm_mix

        /* a remapped page: TLB flushed by reloading CR3 */
        movl $0x11111111, 0x20000
        movl $0x22222222, 0x21000
        mov 0x51000, %eax
        call pm_mix
        movl $0x21003, PAGETAB + 0x51 * 4
        mov %cr3, %eax
        mov %eax, %cr3
        mov 0x51000, %eax
        call pm_mix

        /* exceptions */
        movl $pm_after_de + ROMBASE, PM_RECOVER
        xor %ecx, %ecx
        mov $5, %eax
        xor %edx, %edx
        div %ecx
pm_after_de:
        movl $pm_after_ud + ROMBASE, PM_RECOVER
        .byte 0x0f, 0x0b                /* ud2 */
pm_after_ud:
        movl $pm_after_gp + ROMBASE, PM_RECOVER
        mov $0x30, %ax
        mov %ax, %ds
pm_after_gp:
        movl $pm_after_pf + ROMBASE, PM_RECOVER
        mov 0x50123, %eax
pm_after_pf:
        mov PM_CR2, %eax
        call pm_mix
        mov PM_PFERR, %eax
        call pm_mix
        movl $pm_after_pf2 + ROMBASE, PM_RECOVER
        movl $0, 0x50456
pm_after_pf2:
        mov PM_CR2, %eax
        call pm_mix
        mov PM_PFERR, %eax
        call pm_mix
        mov PM_GPERR, %eax
        call pm_mix
        mov PM_NDE, %eax
        call pm_mix
        mov PM_NUD, %eax
        call pm_mix
        mov PM_NEXC, %eax
        call pm_mix

        /* the timer through the IDT: 10 ticks, then HLT */
        sti
        mov $0x10000000, %ecx
3:      cmpl $10, PM_TICKS
        jae 4f
        dec %ecx
        jnz 3b
4:      mov PM_TICKS, %ebx
        cmp $10, %ebx
        jb 5f
        hlt
5:      cli
        movb $0xff, %al
        outb %al, $0x21

        mov PM_H1, %eax
        add PM_H2, %eax
        mov %eax, R_HPM

        /* back to real mode */
        mov %cr0, %eax
        and $0x7fffffff, %eax
        mov %eax, %cr0
        xor %eax, %eax
        mov %eax, %cr3
        ljmp $0x18, $pm16

        .code16
pm16:
        mov $0x20, %ax
        mov %ax, %ds
        mov %ax, %es
        mov %ax, %fs
        mov %ax, %gs
        mov %ax, %ss
        mov %cr0, %eax
        and $0xfffffffe, %eax
        mov %eax, %cr0
        ljmp $0xf000, $pm_real
pm_real:
        xor %ax, %ax
        mov %ax, %ds
        mov %ax, %ss
        mov %ax, %fs
        mov %ax, %gs
        mov V_SAVESP, %sp
        lidtl %cs:idtr_real
        mov $WORKSEG, %ax
        mov %ax, %es

        mov $s_pmcode, %si
        mov $R_HPM, %di
        mov $expect_pm, %bx
        call report
        /* the checks of their own: the exceptions came once each, the timer
           ticked, nothing unexpected */
        mov $s_pmchecks, %si
        call puts
        xor %bx, %bx
        cmpl $1, PM_NDE
        jne 6f
        cmpl $1, PM_NUD
        jne 6f
        cmpl $0x30, PM_GPERR
        jne 6f
        cmpl $0x50456, PM_CR2
        jne 6f
        cmpl $2, PM_PFERR
        jne 6f
        cmpl $10, PM_TICKS
        jb 6f
        cmpl $0, PM_NUNEXP
        jne 6f
        inc %bx
6:      or %bx, %bx
        jnz 7f
        incw R_FAILS
        mov $s_fail, %si
        call puts
        jmp 8f
7:      mov $s_ok_ticks, %si
        call puts
        mov PM_TICKS, %ax
        call print_hex16
8:      call newline
        ret

        .code32
pm_mix:
        push %edx
        mov PM_H1, %edx
        rol $5, %edx
        xor %eax, %edx
        mov %edx, PM_H1
        add %edx, PM_H2
        pop %edx
        ret

pm_rand:
        push %edx
        mov PM_SEED, %eax
        mov $1103515245, %edx
        imul %edx, %eax
        add $12345, %eax
        mov %eax, PM_SEED
        pop %edx
        ret

/* faults resume at PM_RECOVER */
pm_de:
        incl PM_NDE
        incl PM_NEXC
        push %eax
        mov PM_RECOVER, %eax
        mov %eax, 4(%esp)
        pop %eax
        iret

pm_ud:
        incl PM_NUD
        incl PM_NEXC
        push %eax
        mov PM_RECOVER, %eax
        mov %eax, 4(%esp)
        pop %eax
        iret

pm_gp:
        incl PM_NEXC
        push %eax
        mov 4(%esp), %eax
        mov %eax, PM_GPERR
        mov PM_RECOVER, %eax
        mov %eax, 8(%esp)
        pop %eax
        add $4, %esp
        iret

pm_pf:
        incl PM_NEXC
        push %eax
        mov 4(%esp), %eax
        mov %eax, PM_PFERR
        mov %cr2, %eax
        mov %eax, PM_CR2
        mov PM_RECOVER, %eax
        mov %eax, 8(%esp)
        pop %eax
        add $4, %esp
        iret

pm_timer:
        incl PM_TICKS
        push %eax
        movb $0x20, %al
        outb %al, $0x20
        pop %eax
        iret

pm_unexpected:
        incl PM_NUNEXP
        cli
        movb $0xed, %al
        outb %al, $0x80
1:      hlt
        jmp 1b

        .code16

/* ============================================================ data */
        .p2align 3
gdt_rom:
        .quad 0
        .quad 0x00cf9b000000ffff        /* 08h: code, flat, 32-bit */
        .quad 0x00cf93000000ffff        /* 10h: data, flat, 32-bit */
        .quad 0x00009b0f0000ffff        /* 18h: code, base F0000h, 64 KB, 16-bit */
        .quad 0x000093000000ffff        /* 20h: data, base 0, 64 KB, 16-bit */
gdt_rom_end:
gdtr_rom:
        .word gdt_rom_end - gdt_rom - 1
        .long GDT
idtr_rom:
        .word 0x30 * 8 - 1
        .long IDT
idtr_real:
        .word 0x3ff
        .long 0

crtc_cga:
        .byte 0x71, 0x50, 0x5a, 0x0a, 0x1f, 0x06, 0x19, 0x1c, 0x02, 0x07, 0x06, 0x07, 0x00, 0x00, 0x00, 0x00
crtc_mda:
        .byte 0x61, 0x50, 0x52, 0x0f, 0x19, 0x06, 0x19, 0x19, 0x02, 0x0d, 0x0b, 0x0c, 0x00, 0x00, 0x00, 0x00

hex_digits:
        .ascii "0123456789ABCDEF"

xlat_table:
        .byte 0x63, 0x7c, 0x77, 0x7b, 0xf2, 0x6b, 0x6f, 0xc5, 0x30, 0x01, 0x67, 0x2b, 0xfe, 0xd7, 0xab, 0x76
        .byte 0xca, 0x82, 0xc9, 0x7d, 0xfa, 0x59, 0x47, 0xf0, 0xad, 0xd4, 0xa2, 0xaf, 0x9c, 0xa4, 0x72, 0xc0
        .fill 224, 1, 0x5a

string_table:
        .ascii "MetaPC test BIOS: the quick brown fox jumps over"

/* The hashes MetaPC's built-in cores give: the 8086 part from the 8088
   core, the others from the K6-2 dynamic recompiler (0: none recorded). */
        .p2align 2
expect_8086:    .long 0xc366880d
expect_186:     .long 0x7a0a0fb1
expect_386:     .long 0x0090e67b
expect_fpu:     .long 0x089c4c7a
expect_mmx:     .long 0x532a9725
expect_3dnow:   .long 0x4b60d345
expect_pm:      .long 0x4c1ba2eb

s_title:        .asciz "MetaPC test BIOS 1.2"
s_title2:       .asciz "Checks the CPU core of this machine. No PC BIOS: boots nothing."
s_cpu:          .asciz "CPU: "
s_8086:         .asciz "8086/8088"
s_186:          .asciz "80186 class (186 instructions)"
s_286:          .asciz "80286"
s_386:          .asciz "386 or later"
s_cpuid:        .asciz ", CPUID "
s_features:     .asciz " features "
s_slash:        .asciz "/"
s_timer:        .asciz "Timer IRQ 0 and HLT ......... "
s_noirq:        .asciz "FAIL, no timer interrupt"
s_nohlt:        .asciz "FAIL, HLT not woken"
s_ok_ticks:     .asciz "OK, ticks "
s_8086code:     .asciz "8086 instructions ........... "
s_186code:      .asciz "186 instructions ............ "
s_386code:      .asciz "386 instructions ............ "
s_fpu:          .asciz "FPU ......................... "
s_fpucode:      .asciz "FPU ......................... "
s_mmxcode:      .asciz "MMX ......................... "
s_3dncode:      .asciz "3DNow! ...................... "
s_pmcode:       .asciz "Protected mode, paging ...... "
s_pmchecks:     .asciz "Exceptions, IDT timer ....... "
s_unexp:        .asciz "Unexpected interrupts ....... "
s_none:         .asciz "none"
s_hash:         .asciz "hash "
s_ok:           .asciz " OK"
s_unknown:      .asciz " (no reference)"
s_want:         .asciz " FAIL, want "
s_fail:         .asciz " FAIL"
s_passed:       .asciz "ALL TESTS PASSED"
s_failed:       .asciz "TESTS FAILED: "

/* ============================================================ programs
   The test's programs in RAM (see the top). Here at the end, so adding it
   moved no code the parts hash the addresses of. */
prog_wait:
        cli
        cmpw $1, PROG_GO
        jne prog_wait
        xor %ax, %ax
        mov %ax, %ds
        lcall *PROG_PTR
        cli
        xor %ax, %ax
        mov %ax, %ds
        mov %ax, %ss
        mov $0x7000, %sp
        movw $2, PROG_GO
        jmp prog_wait

/* ============================================================ reset */
        .org 0xfff0, 0xff
        ljmp $0xf000, $start
        .ascii "12/09/26"
        .byte 0xff, 0xfc, 0x00

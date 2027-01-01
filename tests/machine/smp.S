/*
  Two Pentiums, their local APICs and the I/O APIC, for tests/machine
  (Copyright 2026, 2027 Pedro A. Pelaez, GPL v2). The MetaPC test BIOS runs this
  once its checks are done (see src/testbios/testbios.S): the test loads it
  at 1000:0000 and asks the BIOS to call it, on the BSP. smp_machines.py
  reads what it found from the table at 1000:0100 (RESULTS below).

  It starts the second CPU as an MP operating system does (INIT, STARTUP,
  STARTUP) at 0900:0000, which jumps here; that CPU (the AP) records who it
  is and waits on HLT with interrupts on. Then the BSP:
    - sends the AP a fixed IPI (physical destination), and has the AP send
      one back;
    - watches a counter the AP increments while the BSP spins (both run);
    - sends a logical-destination IPI (flat model), a lowest-priority one
      (the BSP's TPR higher), one to all but itself, one to itself, an NMI;
    - sends the AP an SMI, whose handler is where a reset puts SMBASE;
    - routes the PIT (IRQ0, I/O APIC input 2) to the AP;
    - runs its own APIC timer, periodic;
    - has both CPUs add 1 to shared counters at the same time, many times
      over: with LOCK INC, around a spinlock taken with XCHG, with a LOCK
      CMPXCHG loop, around a spinlock taken with LOCK DEC and one taken with
      LOCK BTS, both freed with a plain MOV as Linux and Windows NT do (the
      sums must come out exact, and no spinlock lost); then again with the
      TLB dropped before each of those instructions, and again with the
      counters in a page with code in it: a CPU reaches the memory by other
      ways then (step 13); that code, changed by locked instructions, must
      run as changed;
    - has the AP change code the BSP runs, time after time: the BSP must run
      it as changed (step 15);
    - has each CPU publish a counter (data, then a flag) while it reads the
      other's (flag, then data): x86 keeps stores in order and loads in order,
      so the data read is never behind the flag read. A host that reorders
      them (Arm) under the emulated CPUs shows up here.
  Each interrupt handler counts its vector and records the APIC ID of the
  CPU that took it. At the end the AP spins with interrupts off (halts once
  mailbox, at +90h, is 4), the BSP's
  APIC is software-disabled again (the 8259 reaches it as before) and the
  interrupt vectors the test used are put back.

  Both CPUs run in unreal mode with DS = 0 and a 4 GB limit, so the APICs'
  registers (FEE00000h, FEC00000h) are plain addresses; the program's data
  is reached through CS.

  Assembled by make-smp.sh into smp.bin (committed).
*/
        .code16
        .arch i586

        .set APIC, 0xfee00000
        .set IOAPIC, 0xfec00000
        .set TRAMPOLINE, 0x9000         /* STARTUP vector 09h */
        .set WAIT, 4000000              /* spins before a wait gives up */
        .set LOCKS, 0x38000             /* step 11's counters: a page of their own, without code */
        .set LOCKS_TLB, LOCKS + 0x40    /* step 13's, with the TLB dropped (bit 6 set) ... */
        .set LOCKS_CODE, 0x3a000        /* ... and in a page with code, at +800h */
        .set LOCK_ROUNDS, 100000        /* each CPU's additions to each counter */
        .set LITMUS, 0x39000            /* step 12: the BSP's area at +0, the AP's at +80h */
        .set LITMUS_ROUNDS, 1000000
        .set XCODE, 0x3b000             /* step 15: the code the AP changes and the BSP runs */
        .set XCODE_CTL, LITMUS + 0x200  /* +0 the change the BSP asks for, +4 the last one made */
        .set XCODE_ROUNDS, 200

        .text
        .globl _start
_start:
        jmp bsp_main

        .org 0x100
/* ---- results: dwords ---- */
RESULTS:
r_bsp_id:       .long 0         /* +00 BSP APIC ID register */
r_bsp_version:  .long 0         /* +04 BSP APIC version register */
r_bsp_cpuid_a:  .long 0         /* +08 BSP CPUID 1 EAX */
r_bsp_cpuid_d:  .long 0         /* +0C BSP CPUID 1 EDX */
r_ap_alive:     .long 0         /* +10 the AP started (1) */
r_ap_id:        .long 0         /* +14 AP APIC ID register */
r_ap_cpuid_a:   .long 0         /* +18 AP CPUID 1 EAX */
r_ap_cpuid_d:   .long 0         /* +1C AP CPUID 1 EDX */
r_ap_spin:      .long 0         /* +20 the AP's counter while mailbox = 2 */
r_spin_seen:    .long 0         /* +24 counter increments the BSP saw */
r_ioapic_id:    .long 0         /* +28 I/O APIC ID register */
r_ioapic_ver:   .long 0         /* +2C I/O APIC version register */
r_timer_cur:    .long 0         /* +30 BSP timer current count while running */
r_fails:        .long 0         /* +34 waits that gave up (bit n = step n) */
r_ap_ppr:       .long 0         /* +38 AP PPR inside its 0x40 handler */
r_ap_fist:      .long 0         /* +3C the AP's x87 1.5 to integer (round to nearest: 2) */
/* +40: per vector 40h-47h and NMI: count, APIC ID of the last CPU that took it */
counts:
        .fill 18, 4, 0
        .set NVEC, 9
r_esr_init:     .long 0         /* +88 ESR after the INIT to APIC ID 1 (4: no APIC took it) */

one_half:       .float 1.5
mailbox:        .long 0         /* +90 BSP -> AP: 1 = send vector 41h to the BSP, 2 = spin, 3 = stop,
                                           5 = step 11, 6 = step 12, 7 = step 15 */
r_lock_inc:     .long 0         /* +94 step 11: the LOCK INC counter */
r_xchg_inc:     .long 0         /* +98 the counter behind the XCHG spinlock */
r_cas_inc:      .long 0         /* +9C the LOCK CMPXCHG counter */
r_mp_bsp:       .long 0         /* +A0 step 12: data behind the flag, as the BSP read the AP's */
r_mp_ap:        .long 0         /* +A4 the same, as the AP read the BSP's */
r_mp_seen_bsp:  .long 0         /* +A8 changes of the AP's flag the BSP saw */
r_mp_seen_ap:   .long 0         /* +AC changes of the BSP's flag the AP saw */
r_dec_inc:      .long 0         /* +B0 step 11: the counter behind the LOCK DEC spinlock */
r_bts_inc:      .long 0         /* +B4 the counter behind the LOCK BTS spinlock */
r_locks2:       .fill 10, 4, 0  /* +B8 step 13: +94, +98, +9C, +B0 and +B4 again, with the TLB dropped, and
                                   +CC in a page with code */
r_bsp_base:     .long 0         /* +E0 a Pentium Pro's APIC base register (MSR 1Bh), the BSP's */
r_ap_base:      .long 0         /* +E4 and the AP's */
r_ap_smi:       .long 0         /* +E8 SMIs the AP took */
r_ap_smbase:    .long 0         /* +EC its SMBASE, as its SMM state save says */
locks_base:     .long LOCKS     /* where locked_work's counters are */
gdt:    .quad 0
        .quad 0x008f92000000ffff        /* data, base 0, 4 GB, 16-bit */
gdtr:   .word 15
        .long 0                         /* filled in: 10000h + gdt */
saved_ivt:
        .fill NVEC, 4, 0
saved_pic:      .byte 0
        .byte 0

/* ---- helpers ---- */

/* unreal mode: DS = 0, 4 GB limit */
unreal:
        push %eax
        push %bx
        mov $0x10000 + gdt, %eax
        mov %eax, %cs:gdtr + 2
        lgdt %cs:gdtr
        mov %cr0, %eax
        or $1, %al
        mov %eax, %cr0
        jmp 1f
1:      mov $8, %bx
        mov %bx, %ds
        and $0xfe, %al
        mov %eax, %cr0
        jmp 2f
2:      xor %bx, %bx
        mov %bx, %ds
        pop %bx
        pop %eax
        ret

/* EAX = APIC register EBX (offset) */
apic_rd:
        addr32 mov APIC(%ebx), %eax
        ret
/* APIC register EBX (offset) = EAX */
apic_wr:
        addr32 mov %eax, APIC(%ebx)
        ret

/* EAX = the APIC base register (MSR 1Bh) of a Pentium Pro or later, 0 on a Pentium (EAX = its
   CPUID 1 EAX); ECX and EDX are lost */
apic_base:
        shr $8, %eax
        and $0xf, %al
        cmp $6, %al
        mov $0, %eax
        jne 1f
        mov $0x1b, %ecx
        rdmsr
1:      ret

/* waits for the dword at CS:SI to reach EAX or more; on giving up sets bit CL of r_fails */
wait_ge:
        push %edx
        mov $WAIT, %edx
1:      cmp %eax, %cs:(%si)
        jae 2f
        dec %edx
        jnz 1b
        push %eax
        mov $1, %eax
        shl %cl, %eax
        or %eax, %cs:r_fails
        pop %eax
2:      pop %edx
        ret

/* step 11, on each CPU: LOCK_ROUNDS times, 1 added to each counter at LOCKS: +0 with LOCK INC,
   +4 with a plain add inside a spinlock (+8) taken with XCHG, +0Ch with a LOCK CMPXCHG loop,
   +14h with a plain add inside a spinlock (byte +18h, 1 when free) taken with LOCK DEC and
   freed with a plain MOV (Linux 2.x), +1Ch the same inside a spinlock (+20h bit 0, 0 when free)
   taken with LOCK BTS (Windows NT). A lost free would leave the other CPU spinning for ever:
   after WAIT spins it gives up the rest (bit 14 of r_fails). Step 13 does it again at other
   addresses (locks_base). */
/* drops the CPU's TLB (EAX is lost), in the runs whose counters are at an address with bit 6 set */
        .macro DROP_TLB
        test $0x40, %bl
        jz 99f
        mov %cr3, %eax
        mov %eax, %cr3
99:
        .endm

locked_work:
        push %eax
        push %ebx
        push %ecx
        push %edx
        mov %cs:locks_base, %ebx
        cmp $LOCKS_CODE, %ebx
        jne 1f
        mov $100, %ecx                  /* its page's code runs until it is translated */
12:     lcall $LOCKS_CODE >> 4, $0x800
        addr32 loop 12b
1:      mov $LOCK_ROUNDS, %ecx
1:      DROP_TLB
        lock incl (%ebx)
2:      DROP_TLB
        mov $1, %eax
        xchg %eax, 8(%ebx)
        test %eax, %eax
        jnz 2b
        mov 4(%ebx), %eax
        inc %eax
        mov %eax, 4(%ebx)
        movl $0, 8(%ebx)
3:      DROP_TLB
        mov 12(%ebx), %eax
        lea 1(%eax), %edx
        lock cmpxchg %edx, 12(%ebx)
        jne 3b
        mov $WAIT, %edx
4:      DROP_TLB
        lock decb 0x18(%ebx)
        jns 6f
5:      dec %edx
        jz 9f
        cmpb $0, 0x18(%ebx)
        jle 5b
        jmp 4b
6:      mov 0x14(%ebx), %eax
        inc %eax
        mov %eax, 0x14(%ebx)
        movb $1, 0x18(%ebx)
        mov $WAIT, %edx
7:      DROP_TLB
        lock btsl $0, 0x20(%ebx)
        jnc 8f
11:     dec %edx
        jz 9f
        testb $1, 0x20(%ebx)
        jnz 11b
        jmp 7b
8:      mov 0x1c(%ebx), %eax
        inc %eax
        mov %eax, 0x1c(%ebx)
        movb $0, 0x20(%ebx)
        dec %ecx
        jnz 1b
        jmp 10f
9:      orl $1 << 14, %cs:r_fails
10:     pop %edx
        pop %ecx
        pop %ebx
        pop %eax
        ret

/* steps 11 and 13, on the BSP: locked_work on both CPUs at once, the counters at EBX (kept), from
   zero. Bit CL of r_fails: the AP did not finish. */
both_locked:
        cli
        mov %ebx, %cs:locks_base
        xor %eax, %eax
        mov %eax, (%ebx)
        mov %eax, 4(%ebx)
        mov %eax, 8(%ebx)
        mov %eax, 12(%ebx)
        mov %eax, 16(%ebx)
        mov %eax, 0x14(%ebx)
        mov %eax, 0x1c(%ebx)
        mov %eax, 0x20(%ebx)
        movl $1, 0x18(%ebx)
        movl $5, %cs:mailbox
        push %ebx
        mov $0x01000000, %edx
        mov $0x40, %eax
        call send_ipi
        pop %ebx
        call locked_work
        mov $WAIT, %edx                 /* the AP is done */
1:      cmpl $0, 0x10(%ebx)
        jne 2f
        dec %edx
        jnz 1b
        mov $1, %eax
        shl %cl, %eax
        or %eax, %cs:r_fails
2:      movl $0, %cs:mailbox
        ret

/* step 13's counters at EBX, five dwords to CS:DI */
locks2_results:
        .irp offset, 0, 4, 12, 0x14, 0x1c
        mov \offset(%ebx), %eax
        mov %eax, %cs:(%di)
        add $4, %di
        .endr
        ret

/* step 12, on each CPU: ESI = its area's offset in LITMUS (0 or 80h). LITMUS_ROUNDS times, a
   counter written to its data (+0), then its flag (+40h, another cache line); the other CPU's
   flag read, then its data. Counts at its area: +20h the reads whose data was behind the flag
   (x86 never has them), +24h the changes of the other's flag seen; +28h the last flag seen. */
litmus_work:
        pushal
        mov $LITMUS, %ebx
        mov %esi, %edi
        xor $0x80, %edi
        mov $LITMUS_ROUNDS, %ecx
        xor %eax, %eax
1:      inc %eax
        mov %eax, (%ebx,%esi)
        mov %eax, 0x40(%ebx,%esi)
        mov 0x40(%ebx,%edi), %edx
        mov (%ebx,%edi), %ebp
        cmp %edx, %ebp
        jae 2f
        incl 0x20(%ebx,%esi)
2:      cmp 0x28(%ebx,%esi), %edx
        je 3f
        mov %edx, 0x28(%ebx,%esi)
        incl 0x24(%ebx,%esi)
3:      dec %ecx
        jnz 1b
        popal
        ret

/* sends an IPI: EDX = ICR high, EAX = ICR low */
send_ipi:
        push %ebx
        push %eax
        mov %edx, %eax
        mov $0x310, %ebx
        call apic_wr
        pop %eax
        mov $0x300, %ebx
        call apic_wr
        pop %ebx
        ret

/* ---- interrupt handlers: count, record the taker, EOI ---- */
        .macro HANDLER n
handler\n:
        push %eax
        push %ebx
        lock incl %cs:counts + 8 * \n
        mov $0x20, %ebx
        call apic_rd
        shr $24, %eax
        mov %eax, %cs:counts + 8 * \n + 4
        .if \n < 8
        xor %eax, %eax
        mov $0xb0, %ebx
        call apic_wr
        .endif
        pop %ebx
        pop %eax
        iret
        .endm

        HANDLER 0
        HANDLER 1
        HANDLER 2
        HANDLER 3
        HANDLER 4
        HANDLER 5
        HANDLER 6
        HANDLER 7
        HANDLER 8

/* handler 0 with the AP's PPR read inside: the vector in service raises it */
handler0_ppr:
        push %eax
        push %ebx
        mov $0xa0, %ebx
        call apic_rd
        mov %eax, %cs:r_ap_ppr
        pop %ebx
        pop %eax
        jmp handler0

handlers:
        .word handler0_ppr, handler1, handler2, handler3, handler4, handler5, handler6, handler7, handler8
vectors:
        .byte 0x40, 0x41, 0x42, 0x43, 0x44, 0x45, 0x46, 0x47, 0x02
        .byte 0

/* the AP's SMI handler, copied to 38000h */
smi_handler:
        addr32 lock incl %ds:0x10000 + r_ap_smi
        rsm
smi_handler_end:

/* ---- the AP ---- */
ap_entry:
        cli
        mov $0x2000, %ax
        mov %ax, %ss
        mov $0xfff0, %sp
        call unreal
        mov $1, %eax
        cpuid
        mov %eax, %cs:r_ap_cpuid_a
        mov %edx, %cs:r_ap_cpuid_d
        call apic_base
        mov %eax, %cs:r_ap_base
        /* x87 to integer conversions, often enough that the recompiler runs them
           (into the stack segment: a write to this page would throw its code away);
           the cache on first, as an OS does: MetaPC recompiles only with it on */
        mov %cr0, %eax
        and $0x9fffffff, %eax           /* CD and NW off */
        mov %eax, %cr0
        fninit
        mov $200, %cx
5:      flds %cs:one_half
        fistpl %ss:0x100
        loop 5b
        mov %ss:0x100, %eax
        mov %eax, %cs:r_ap_fist
        mov $0x20, %ebx
        call apic_rd
        mov %eax, %cs:r_ap_id
        mov $0xf0, %ebx                 /* SVR: enabled, spurious vector FFh */
        mov $0x1ff, %eax
        call apic_wr
        mov $0xd0, %ebx                 /* LDR: logical ID 02h (flat) */
        mov $0x02000000, %eax
        call apic_wr
        mov $0xe0, %ebx                 /* DFR: flat */
        mov $0xffffffff, %eax
        call apic_wr
        lock incl %cs:r_ap_alive
ap_loop:
        sti
        hlt
        cli
        cmpl $1, %cs:mailbox
        jne 1f
        movl $0, %cs:mailbox
        xor %edx, %edx                  /* to APIC ID 0 */
        mov $0x41, %eax
        call send_ipi
        jmp ap_loop
1:      cmpl $2, %cs:mailbox
        jne 3f
2:      lock incl %cs:r_ap_spin
        cmpl $2, %cs:mailbox
        je 2b
        jmp ap_loop
3:      cmpl $5, %cs:mailbox            /* steps 11 and 13, once each (+10h: done) */
        jne 7f
        mov %cs:locks_base, %ebx
        cmpl $0, 0x10(%ebx)
        jne ap_loop
        call locked_work
        lock incl 0x10(%ebx)
        jmp ap_loop
7:      cmpl $6, %cs:mailbox            /* step 12, once (LITMUS + 100h: done) */
        jne 6f
        addr32 cmpl $0, LITMUS + 0x100
        jne ap_loop
        mov $0x80, %esi
        call litmus_work
        addr32 lock incl LITMUS + 0x100
        jmp ap_loop
6:      cmpl $7, %cs:mailbox            /* step 15: the changes the BSP asks for, until it is over */
        jne 8f
        addr32 mov XCODE_CTL, %eax
        addr32 cmp XCODE_CTL + 4, %eax
        je 6b
        addr32 mov %al, XCODE + 1
        addr32 mov %eax, XCODE_CTL + 4
        jmp 6b
8:      cmpl $3, %cs:mailbox            /* stop: interrupts off, busy until mailbox = 4 (written */
        jne ap_loop                     /* by the test, to see the CPU busy then idle) */
4:      cmpl $3, %cs:mailbox
        je 4b
5:      hlt
        jmp 5b

/* ---- the BSP ---- */
bsp_main:
        cli
        pushal
        push %ds
        push %es
        call unreal

        /* the IVT entries the test uses, saved, then ours */
        xor %di, %di
1:      movzbl %cs:vectors(%di), %ebx
        shl $2, %ebx
        mov (%bx), %eax
        mov %di, %si
        shl $2, %si
        mov %eax, %cs:saved_ivt(%si)
        mov %di, %si
        shl $1, %si
        mov %cs:handlers(%si), %ax
        mov %ax, (%bx)
        movw $0x1000, 2(%bx)
        inc %di
        cmp $NVEC, %di
        jne 1b
        in $0x21, %al
        mov %al, %cs:saved_pic

        /* the BSP */
        mov $0x20, %ebx
        call apic_rd
        mov %eax, %cs:r_bsp_id
        mov $0x30, %ebx
        call apic_rd
        mov %eax, %cs:r_bsp_version
        mov $1, %eax
        cpuid
        mov %eax, %cs:r_bsp_cpuid_a
        mov %edx, %cs:r_bsp_cpuid_d
        call apic_base
        mov %eax, %cs:r_bsp_base
        mov $0x350, %ebx                /* LINT0: ExtINT (the 8259), virtual wire */
        mov $0x700, %eax
        call apic_wr
        mov $0xf0, %ebx                 /* SVR: enabled */
        mov $0x1ff, %eax
        call apic_wr
        mov $0xd0, %ebx                 /* LDR: logical ID 01h */
        mov $0x01000000, %eax
        call apic_wr
        mov $0xe0, %ebx
        mov $0xffffffff, %eax
        call apic_wr

        /* step 0: INIT, STARTUP, STARTUP to APIC ID 1 */
        movb $0xea, TRAMPOLINE          /* jmp far 1000:ap_entry */
        movw $ap_entry, TRAMPOLINE + 1
        movw $0x1000, TRAMPOLINE + 3
        mov $0x280, %ebx                /* ESR: the errors so far, then none */
        xor %eax, %eax
        call apic_wr
        mov $0x01000000, %edx
        mov $0x4500, %eax
        call send_ipi
        mov $0x280, %ebx                /* ESR: a write latches the errors since the last one */
        xor %eax, %eax
        call apic_wr
        call apic_rd
        mov %eax, %cs:r_esr_init
        mov $0x01000000, %edx
        mov $0x4600 + (TRAMPOLINE >> 12), %eax
        call send_ipi
        call send_ipi
        mov $1, %eax
        mov $r_ap_alive, %si
        mov $0, %cl
        call wait_ge

        /* step 1: fixed IPI 40h to the AP (it wakes from HLT) */
        mov $0x01000000, %edx
        mov $0x40, %eax
        call send_ipi
        mov $1, %eax
        mov $counts + 0 * 8, %si
        mov $1, %cl
        call wait_ge

        /* step 2: the AP sends 41h to the BSP */
        movl $1, %cs:mailbox
        mov $0x01000000, %edx
        mov $0x40, %eax
        call send_ipi
        sti
        mov $1, %eax
        mov $counts + 1 * 8, %si
        mov $2, %cl
        call wait_ge
        cli

        /* step 3: both run: the AP's counter goes on while the BSP spins */
        movl $2, %cs:mailbox
        mov $0x01000000, %edx
        mov $0x40, %eax
        call send_ipi
        mov $1000, %eax
        mov $r_ap_spin, %si
        mov $3, %cl
        call wait_ge
        mov %cs:r_ap_spin, %eax
        mov $200000, %ecx
1:      addr32 loop 1b
        mov %cs:r_ap_spin, %edx
        sub %eax, %edx
        mov %edx, %cs:r_spin_seen
        movl $0, %cs:mailbox

        /* step 4: logical destination 02h (the AP), flat model */
        mov $0x02000000, %edx
        mov $0x844, %eax                /* logical, vector 44h */
        call send_ipi
        mov $1, %eax
        mov $counts + 4 * 8, %si
        mov $4, %cl
        call wait_ge

        /* step 5: lowest priority to 03h (both): the BSP's TPR is higher, so the AP */
        mov $0x80, %ebx
        mov $0x30, %eax
        call apic_wr
        mov $0x03000000, %edx
        mov $0x945, %eax                /* lowest priority, logical, vector 45h */
        call send_ipi
        mov $1, %eax
        mov $counts + 5 * 8, %si
        mov $5, %cl
        call wait_ge
        mov $0x80, %ebx
        xor %eax, %eax
        call apic_wr

        /* step 6: all excluding self */
        xor %edx, %edx
        mov $0xc0046, %eax
        call send_ipi
        mov $1, %eax
        mov $counts + 6 * 8, %si
        mov $6, %cl
        call wait_ge

        /* step 7: self */
        xor %edx, %edx
        mov $0x40047, %eax
        call send_ipi
        sti
        mov $1, %eax
        mov $counts + 7 * 8, %si
        mov $7, %cl
        call wait_ge
        cli

        /* step 8: NMI to the AP */
        mov $0x01000000, %edx
        mov $0x400, %eax
        call send_ipi
        mov $1, %eax
        mov $counts + 8 * 8, %si
        mov $8, %cl
        call wait_ge

        /* step 14: SMI to the AP, as a BIOS does to move each CPU's SMBASE: after a reset the handler
           is at 30000h + 8000h (bit 18) */
        mov $smi_handler, %si
        mov $0x38000, %edi
        mov $smi_handler_end - smi_handler, %cx
1:      mov %cs:(%si), %al
        addr32 mov %al, (%edi)
        inc %si
        inc %edi
        loop 1b
        mov $0x01000000, %edx
        mov $0x4200, %eax
        call send_ipi
        mov $1, %eax
        mov $r_ap_smi, %si
        mov $18, %cl
        call wait_ge
        addr32 mov 0x3fef8, %eax
        mov %eax, %cs:r_ap_smbase

        /* step 9: the I/O APIC: its ID and version, then input 2 (IRQ0) to the AP as 42h */
        mov $IOAPIC, %ebx
        addr32 movl $0x00, (%ebx)
        addr32 mov 0x10(%ebx), %eax
        mov %eax, %cs:r_ioapic_id
        addr32 movl $0x01, (%ebx)
        addr32 mov 0x10(%ebx), %eax
        mov %eax, %cs:r_ioapic_ver
        mov $0xff, %al                  /* not to the BSP through the 8259 */
        out %al, $0x21
        addr32 movl $0x15, (%ebx)
        addr32 movl $0x01000000, 0x10(%ebx)
        addr32 movl $0x14, (%ebx)
        addr32 movl $0x42, 0x10(%ebx)   /* fixed, physical, edge, unmasked */
        mov $3, %eax
        mov $counts + 2 * 8, %si
        mov $9, %cl
        call wait_ge
        mov $IOAPIC, %ebx
        addr32 movl $0x14, (%ebx)
        addr32 movl $0x10000, 0x10(%ebx)

        /* step 11: both CPUs add to the shared counters at the same time */
        mov $LOCKS, %ebx
        mov $12, %cl
        call both_locked
        mov (%ebx), %eax
        mov %eax, %cs:r_lock_inc
        mov 4(%ebx), %eax
        mov %eax, %cs:r_xchg_inc
        mov 12(%ebx), %eax
        mov %eax, %cs:r_cas_inc
        mov 0x14(%ebx), %eax
        mov %eax, %cs:r_dec_inc
        mov 0x1c(%ebx), %eax
        mov %eax, %cs:r_bts_inc

        /* step 13: the same with the TLB dropped before each locked instruction, and with the
           counters in a page with code */
        addr32 movl $0xcb00b0, LOCKS_CODE + 0x800 /* mov $0, %al; lret */
        mov $LOCKS_TLB, %ebx
        mov $15, %cl
        mov $r_locks2, %di
        call both_locked
        call locks2_results
        mov $LOCKS_CODE, %ebx
        mov $16, %cl
        call both_locked
        call locks2_results
        /* and that code changed by locked instructions: the new code must run (bit 17) */
        xor %dl, %dl
        mov $1000, %cx
1:      inc %dl
        lock incb 0x801(%ebx)
        lcall $LOCKS_CODE >> 4, $0x800
        cmp %dl, %al
        jne 2f
        inc %dl
        mov %dl, %al
        xchg %al, 0x801(%ebx)
        lcall $LOCKS_CODE >> 4, $0x800
        cmp %dl, %al
        jne 2f
        loop 1b
        jmp 3f
2:      orl $1 << 17, %cs:r_fails
3:

        /* step 15: the AP changes code the BSP has run often enough to be translated: the new code
           must run (bit 19, also when the AP does not answer) */
        xor %eax, %eax
        addr32 mov %eax, XCODE_CTL
        addr32 mov %eax, XCODE_CTL + 4
        addr32 movl $0xcb00b0, XCODE    /* mov $0, %al; lret */
        movl $7, %cs:mailbox
        mov $0x01000000, %edx
        mov $0x40, %eax
        call send_ipi
        xor %ebx, %ebx
1:      mov $20, %cx
2:      lcall $XCODE >> 4, $0
        cmp %bl, %al
        jne 5f
        loop 2b
        inc %ebx
        cmp $XCODE_ROUNDS, %ebx
        ja 6f
        addr32 mov %ebx, XCODE_CTL
        mov $WAIT, %edx
3:      addr32 cmp %ebx, XCODE_CTL + 4
        je 1b
        dec %edx
        jnz 3b
5:      orl $1 << 19, %cs:r_fails
6:      movl $0, %cs:mailbox

        /* step 12: each CPU publishes a counter while it reads the other's */
        cli
        mov $LITMUS, %edi
        mov $0x41, %ecx
        xor %eax, %eax
1:      addr32 mov %eax, (%edi)
        add $4, %edi
        loop 1b
        movl $6, %cs:mailbox
        mov $0x01000000, %edx
        mov $0x40, %eax
        call send_ipi
        xor %esi, %esi
        call litmus_work
        mov $LITMUS + 0x100, %ebx       /* the AP is done */
        mov $WAIT, %edx
1:      cmpl $0, (%ebx)
        jne 2f
        dec %edx
        jnz 1b
        orl $1 << 13, %cs:r_fails
2:      movl $0, %cs:mailbox
        mov $LITMUS, %ebx
        mov 0x20(%ebx), %eax
        mov %eax, %cs:r_mp_bsp
        mov 0xa0(%ebx), %eax
        mov %eax, %cs:r_mp_ap
        mov 0x24(%ebx), %eax
        mov %eax, %cs:r_mp_seen_bsp
        mov 0xa4(%ebx), %eax
        mov %eax, %cs:r_mp_seen_ap

        /* step 10: the BSP's timer, periodic, vector 43h */
        mov $0x3e0, %ebx                /* divide by 1 */
        mov $0xb, %eax
        call apic_wr
        mov $0x320, %ebx
        mov $0x20043, %eax
        call apic_wr
        mov $0x380, %ebx
        mov $100000, %eax
        call apic_wr
        mov $0x390, %ebx
        call apic_rd
        mov %eax, %cs:r_timer_cur
        sti
        mov $3, %eax
        mov $counts + 3 * 8, %si
        mov $10, %cl
        call wait_ge
        cli
        mov $0x320, %ebx
        mov $0x10000, %eax
        call apic_wr
        mov $0x380, %ebx
        xor %eax, %eax
        call apic_wr

        /* the end: the AP waits, the BSP's APIC off, the vectors and the 8259 as they were */
        movl $3, %cs:mailbox
        mov $0x01000000, %edx
        mov $0x40, %eax
        call send_ipi
        mov $9, %eax                    /* taken before its vector is put back */
        mov $counts + 0 * 8, %si
        mov $11, %cl
        call wait_ge
        mov $0xf0, %ebx
        mov $0xff, %eax
        call apic_wr
        mov %cs:saved_pic, %al
        out %al, $0x21
        xor %di, %di
1:      movzbl %cs:vectors(%di), %ebx
        shl $2, %ebx
        mov %di, %si
        shl $2, %si
        mov %cs:saved_ivt(%si), %eax
        mov %eax, (%bx)
        inc %di
        cmp $NVEC, %di
        jne 1b

        pop %es
        pop %ds
        popal
        lret

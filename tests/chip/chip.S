# The start of tests/chip: the boot sector, the way to 32-bit protected mode
# and back for the BIOS, and run_case(), which runs one instruction with every
# register as the case says and keeps what it left. See README.md.
#
# Copyright (C) 2027 Pedro A. Pelaez
# Licensed under the GNU General Public License, version 2 (see COPYING).

        .set    BASE, 0x10000           # where all this runs
        .set    SPT, 18                 # a 1.44 MB floppy
        .set    PROGRAM_TRACKS, 6
        .set    TRACK, 0x8000           # the track being read or written
        .set    STACK16, 0x7c00
        .set    STACK32, 0x4fff0
        .set    CS32, 0x08
        .set    DS32, 0x10
        .set    CS16, 0x18
        .set    DS16, 0x20

        .section .boot, "ax"
        .code16
        .globl  start
start:  jmp     1f
        .ascii  "METACHIP"              # what the tools look for, at 2
1:      cli
        xorw    %ax, %ax
        movw    %ax, %ss
        movw    $STACK16, %sp
        movw    %ax, %ds
        sti
        cld
        movb    %dl, 0x7c00 + (boot_drive - start)
        movw    $0x1000, %ax
        movw    %ax, %es
        xorw    %bx, %bx
        xorw    %si, %si                # the track
2:      movw    $5, %di
3:      movw    %si, %ax
        shrw    $1, %ax
        movb    %al, %ch
        movb    $0, %dh
        adcb    $0, %dh
        movb    0x7c00 + (boot_drive - start), %dl
        movw    $0x0200 + SPT, %ax
        movb    $1, %cl
        int     $0x13
        jnc     4f
        xorw    %ax, %ax
        movb    0x7c00 + (boot_drive - start), %dl
        int     $0x13
        decw    %di
        jnz     3b
        movw    $0x0e45, %ax            # "E": it cannot be read
        xorw    %bx, %bx
        int     $0x10
5:      jmp     5b
4:      addw    $SPT * 512, %bx
        incw    %si
        cmpw    $PROGRAM_TRACKS, %si
        jb      2b
        movb    0x7c00 + (boot_drive - start), %al
        movb    %al, %es:(boot_drive - start)
        ljmp    $0x1000, $(main16 - start)
boot_drive:
        .byte   0
        .org    510
        .word   0xaa55

main16: movw    %cs, %ax
        movw    %ax, %ds
        movw    $3, %ax                 # 80x25 text
        int     $0x10
        cli
        call    enter32
        .code32
        movl    $STACK32, %esp
        movl    $bss_start, %edi
        movl    $bss_end, %ecx
        subl    %edi, %ecx
        xorl    %eax, %eax
        rep stosb
        call    chip_main
6:      jmp     6b

# From real mode, interrupts off: returns to the caller in 32-bit code. The
# return address is an offset in segment 1000h.
        .code16
enter32:
        popw    %dx
        movzwl  %dx, %edx
        addl    $BASE, %edx
        inb     $0x21, %al
        movb    %al, %cs:(pic_masks - start)
        inb     $0xa1, %al
        movb    %al, %cs:(pic_masks - start + 1)
        movb    $0xff, %al
        outb    %al, $0x21
        outb    %al, $0xa1
        lgdtl   %cs:(gdt_ptr - start)
        lidtl   %cs:(idt_ptr - start)
        movl    %cr0, %eax
        orb     $1, %al
        movl    %eax, %cr0
        ljmpl   $CS32, $1f
        .code32
1:      movw    $DS32, %ax
        movw    %ax, %ds
        movw    %ax, %es
        movw    %ax, %ss
        movw    %ax, %fs
        movw    %ax, %gs
        jmp     *%edx

# int bios_track(int write, int track): the 18 sectors of a track, to or from
# TRACK. Returns the BIOS's error, or 0.
        .globl  bios_track
bios_track:
        pushl   %ebp
        pushl   %ebx
        pushl   %esi
        pushl   %edi
        movl    20(%esp), %eax
        movb    %al, bios_write
        movl    24(%esp), %eax
        movb    %al, bios_trk
        movl    %esp, saved_esp32
        ljmp    $CS16, $(1f - start)
        .code16
1:      movw    $DS16, %ax              # limits of 64 KB again
        movw    %ax, %ds
        movw    %ax, %es
        movw    %ax, %ss
        movw    %ax, %fs
        movw    %ax, %gs
        movl    %cr0, %eax
        andb    $0xfe, %al
        movl    %eax, %cr0
        ljmp    $0x1000, $(2f - start)
2:      xorw    %ax, %ax
        movw    %ax, %ss
        movw    $STACK16, %sp
        movw    %ax, %es
        movw    %cs, %ax
        movw    %ax, %ds
        lidtl   ivt_ptr - start
        movb    pic_masks - start, %al
        outb    %al, $0x21
        movb    pic_masks - start + 1, %al
        outb    %al, $0xa1
        sti
        cld
        movw    $5, %di
3:      movb    bios_trk - start, %al
        xorb    %dh, %dh
        shrb    $1, %al
        adcb    $0, %dh
        movb    %al, %ch
        movb    $1, %cl
        movb    boot_drive - start, %dl
        movw    $TRACK, %bx
        movb    bios_write - start, %ah
        addb    $2, %ah
        movb    $SPT, %al
        int     $0x13
        movb    $0, %al
        jnc     4f
        movb    %ah, bios_error - start
        xorw    %ax, %ax
        int     $0x13
        movb    bios_error - start, %al
        decw    %di
        jnz     3b
        orb     $0x80, %al              # never 0
4:      cli
        movb    %al, bios_error - start
        call    enter32
        .code32
        movl    saved_esp32, %esp
        movzbl  bios_error, %eax
        popl    %edi
        popl    %esi
        popl    %ebx
        popl    %ebp
        ret

# These are in the first 64 KB of the program, for the 16-bit code
        .p2align 3
gdt:    .quad   0
        .quad   0x00cf9b000000ffff
        .quad   0x00cf93000000ffff
        .quad   0x00009b010000ffff      # 16 bits, base 10000h
        .quad   0x000093010000ffff
gdt_ptr:
        .word   . - gdt - 1
        .long   gdt
        .globl  idt_ptr
idt_ptr:
        .word   32 * 8 - 1
        .long   idt
ivt_ptr:
        .word   0x3ff
        .long   0
pic_masks:
        .byte   0, 0
bios_write:
        .byte   0
bios_trk:
        .byte   0
bios_error:
        .byte   0
        .p2align 2
saved_esp32:
        .long   0
        .globl  code_ptr
code_ptr:
        .long   0x50000

# ---- One case ----
# void run_case(void): in_regs, in_flags, the code at CODE, which ends with a
# jump to case_end, and in_fpu (1: FRSTOR of fpu_in, 2: MMX registers of mm_in).
# out_vec is the exception it raised, or FFh.
        .text
        .globl  run_case, case_end
run_case:
        pushal
        pushfl
        movl    %esp, saved_esp
        movl    $0xff, out_vec
        cmpl    $1, in_fpu
        jb      2f
        je      1f
        movq    mm_in, %mm0
        movq    mm_in + 8, %mm1
        jmp     2f
1:      frstor  fpu_in
2:      pushl   in_flags
        popfl
        movl    in_regs, %eax
        movl    in_regs + 4, %ecx
        movl    in_regs + 8, %edx
        movl    in_regs + 12, %ebx
        movl    in_regs + 20, %ebp
        movl    in_regs + 24, %esi
        movl    in_regs + 28, %edi
        movl    in_regs + 16, %esp
        jmp     *code_ptr

case_end:
        movl    %eax, out_regs
        movl    %ecx, out_regs + 4
        movl    %edx, out_regs + 8
        movl    %ebx, out_regs + 12
        movl    %esp, out_regs + 16
        movl    %ebp, out_regs + 20
        movl    %esi, out_regs + 24
        movl    %edi, out_regs + 28
        movl    saved_esp, %esp
        pushfl
        popl    out_flags
case_leave:
        cld
        cmpl    $1, in_fpu
        jb      2f
        je      1f
        movq    %mm0, mm_out
        movq    %mm1, mm_out + 8
        emms
        jmp     2f
1:      fnsave  fpu_out
2:      movl    saved_esp, %esp
        popfl
        popal
        ret

# An exception: on the case's own stack
vector_common:
        movl    %eax, out_regs
        movl    %ecx, out_regs + 4
        movl    %edx, out_regs + 8
        movl    %ebx, out_regs + 12
        movl    %ebp, out_regs + 20
        movl    %esi, out_regs + 24
        movl    %edi, out_regs + 28
        movl    out_vec, %ecx
        movl    $0, out_error
        movl    $0x00027d00, %eax       # 8, 10 to 14 and 17 have an error code
        btl     %ecx, %eax
        jnc     1f
        popl    out_error
1:      popl    out_eip
        addl    $4, %esp
        popl    out_flags
        movl    %esp, out_regs + 16
        jmp     case_leave

        .macro  vector n
        .globl  vector_\n
vector_\n:
        movl    $\n, out_vec
        jmp     vector_common
        .p2align 4
        .endm
        .p2align 4
        .globl  vectors
vectors:
        .irp    n, 0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30,31
        vector  \n
        .endr

# ---- Time ----
# unsigned time_case(unsigned loops): the code at CODE, a loop that ends with a
# jump to timed_end, by the PIT's channel 2. ECX counts the loops. The ticks
# of 1193182 Hz; the TSC's in tsc_ticks if use_tsc.
        .globl  time_case, timed_end
time_case:
        pushal
        pushfl
        movl    %esp, saved_esp
        movl    40(%esp), %ecx
        inb     $0x61, %al
        andb    $0xfc, %al
        outb    %al, $0x61              # the gate shut, the speaker off
        movb    $0xb0, %al              # channel 2, mode 0
        outb    %al, $0x43
        movb    $0xff, %al
        outb    %al, $0x42
        outb    %al, $0x42
        movl    %ecx, %esi
        xorl    %edi, %edi
        cmpl    $0, use_tsc
        je      1f
        rdtsc
        movl    %eax, tsc_ticks
1:      movl    %esi, %ecx
        inb     $0x61, %al
        orb     $1, %al
        outb    %al, $0x61
        movl    in_regs, %eax
        movl    in_regs + 8, %edx
        movl    in_regs + 12, %ebx
        movl    in_regs + 20, %ebp
        movl    in_regs + 24, %esi
        movl    in_regs + 28, %edi
        jmp     *code_ptr
timed_end:
        inb     $0x61, %al
        andb    $0xfe, %al
        outb    %al, $0x61
        cmpl    $0, use_tsc
        je      1f
        rdtsc
        subl    tsc_ticks, %eax
        movl    %eax, tsc_ticks
1:      movl    saved_esp, %esp
        xorl    %eax, %eax
        inb     $0x42, %al
        movb    %al, %ah
        inb     $0x42, %al
        xchgb   %al, %ah
        xorl    $0xffff, %eax
        movl    %eax, 32(%esp)          # the EAX of popal
        popfl
        popal
        ret

        .bss
        .p2align 4
        .globl  idt, in_regs, in_flags, in_fpu, mm_in, fpu_in, out_regs, out_flags, out_vec, out_error, out_eip, mm_out, fpu_out
        .globl  use_tsc, tsc_ticks
idt:    .skip   32 * 8
in_regs:
        .skip   32
out_regs:
        .skip   32
mm_in:  .skip   16
mm_out: .skip   16
fpu_in: .skip   108
fpu_out:
        .skip   108
in_flags:
        .skip   4
in_fpu: .skip   4
out_flags:
        .skip   4
out_vec:
        .skip   4
out_error:
        .skip   4
out_eip:
        .skip   4
use_tsc:
        .skip   4
tsc_ticks:
        .skip   4
saved_esp:
        .skip   4

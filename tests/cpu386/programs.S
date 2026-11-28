/*
  Programs for the 386-and-later core tests, in GNU as syntax. They are
  assembled into programs.h by make-programs.sh; the tests load them into
  RAM, so the core runs them as a PC would run code loaded from disk.

  Layout in RAM (all below 1 MB):
    0x7c00  boot: real mode, switches to 32-bit flat protected mode
    0x8000  the workloads, one after the other (entry points in programs.h)
    0x9f000 stack top
    0x100000.. data the workloads read and write (above 1 MB)
    0x200000 the workloads' loop counter
*/
        .code16
        .org 0
boot:
        cli
        lgdtl   %cs:gdtr - boot + 0x7c00
        movl    %cr0, %eax
        orb     $1, %al
        andl    $0x9fffffff, %eax       /* caches on (CD, NW clear): the dynarec runs */
        movl    %eax, %cr0
        ljmpl   $0x08, $pm - boot + 0x7c00
        .code32
pm:
        movw    $0x10, %ax
        movw    %ax, %ds
        movw    %ax, %es
        movw    %ax, %fs
        movw    %ax, %gs
        movw    %ax, %ss
        movl    $0x9f000, %esp
        jmp     *workload_ptr - boot + 0x7c00
        .p2align 3
gdt:
        .quad   0
        .quad   0x00cf9a000000ffff      /* 0x08: code, base 0, 4 GB, 32-bit */
        .quad   0x00cf92000000ffff      /* 0x10: data, base 0, 4 GB, 32-bit */
gdtr:
        .word   gdtr - gdt - 1
        .long   gdt - boot + 0x7c00
        .p2align 2
workload_ptr:
        .long   0                       /* set by the test */
boot_end:

/* ---- Workloads (loaded at 0x8000), each an endless loop ---- */
/* Each workload counts the times round its outer loop here, so the speed of
   two cores can be compared whatever cycle counts they use. */
        .set    COUNTER, 0x200000
        .code32
        .section .work, "ax"
        .org 0

/* Integer code: loads, ALU, stores to another page, a call. */
work_int:
1:      incl    COUNTER
        movl    $0x100000, %esi
        movl    $1024, %ecx
2:      movl    (%esi), %eax
        addl    %eax, %ebx
        xorl    %ebx, %edx
        leal    4(%esi), %esi
        movl    %edx, 0x2000(%esi)
        decl    %ecx
        jnz     2b
        call    3f
        jmp     1b
3:      pushl   %ebx
        movl    %ebx, %eax
        shll    $3, %eax
        subl    %edx, %eax
        popl    %ebx
        ret

/* Branchy code: compares and conditional jumps on data. */
work_branch:
1:      incl    COUNTER
        movl    $0x100000, %esi
        movl    $4096, %ecx
2:      movzbl  (%esi), %eax
        cmpb    $0x80, %al
        jb      3f
        incl    %ebx
        jmp     4f
3:      addl    %eax, %edx
4:      testl   $1, %eax
        jz      5f
        rorl    $1, %edx
5:      incl    %esi
        loop    2b
        jmp     1b

/* String moves: rep movsd, rep stosb, lodsb loops. */
work_string:
1:      incl    COUNTER
        cld
        movl    $0x100000, %esi
        movl    $0x140000, %edi
        movl    $4096, %ecx
        rep movsl
        movl    $0x150000, %edi
        movl    $1000, %ecx
        movb    $0x5a, %al
        rep stosb
        movl    $0x100000, %esi
        movl    $2000, %ecx
2:      lodsb
        addb    %al, %bl
        loop    2b
        jmp     1b
work_end:

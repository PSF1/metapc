/*
  Programs for the 386-and-later core tests, in GNU as syntax. They are
  assembled into programs.h by make-programs.sh; the tests load them into
  RAM, so the core runs them as a PC would run code loaded from disk.

  Layout in RAM (all below 1 MB):
    0x7c00  boot: real mode, switches to 32-bit flat protected mode
    0x2000  the programs of "check blocks" (test_blocks.c)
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

/* ---- "check blocks" (test_blocks.c), loaded at 0x2000: short blocks, one after another ---- */
        .section .blocks, "ax"
        .org 0

/* The test makes something happen on one of the writes to 0xe0000000: EBX says how many blocks
   further the CPU was when it noticed. */
blocks_event:
        sti
blocks_event_no_if:
        movl    $0xe0000000, %esi
1:      movb    %al, (%esi)
        jmp     2f
2:      incl    %ebx
        jmp     3f
3:      jmp     1b
blocks_stop:
        jmp     .

/* Code that writes to the code of a block further on, far from it and near it. */
blocks_smc:
        movl    $5000, %ecx
1:      incl    %eax
        movb    %al, 4f+2-blocks_start+0x2000
        jmp     2f
2:      jmp     4f
        .p2align 8
4:      addl    $0x11, %ebx
        jmp     5f
5:      movb    %al, 6f+2-blocks_start+0x2000
        jmp     6f
6:      addl    $0x11, %edx
        jmp     7f
7:      decl    %ecx
        jnz     1b
        jmp     .

/* The same in another page, and in this one after code of another that stays as it is. */
blocks_smc_pages:
        movl    $3000, %ecx
        movl    $0x20000, %esi
1:      incl    %eax
        movb    %al, 2(%esi)
        call    *%esi
        leal    0x1000(%esi), %edi
        movb    %al, 2f+2-blocks_start+0x2000
        call    *%edi
2:      addl    $0x11, %edx
        movb    %al, 3f+2-blocks_start+0x2000
        call    *%edi
3:      addl    $0x11, %ebx
        decl    %ecx
        jnz     1b
        jmp     .

/* The code of one page at two linear addresses. */
blocks_alias:
        movl    $3000, %ecx
        movl    $0x20000, %esi
1:      call    *%esi
        xorl    $0x80000, %esi
        call    *%esi
        decl    %ecx
        jnz     1b
        jmp     .

/* The code at one linear address in two physical pages, EBP apart, by turns: the page table's entry
   for 0x20000 is at 0x5080. */
blocks_remap:
        movl    $3000, %ecx
1:      xorl    %ebp, 0x5080
        movl    %cr3, %eax
        movl    %eax, %cr3
        jmp     2f
2:      movl    $0x20000, %eax
        addl    0x100(%eax), %edx       /* it is in the TLB */
        call    *%eax
        decl    %ecx
        jnz     1b
        jmp     .

/* Code in a page that is not in the TLB, and in the end not there at all: a page fault. */
blocks_fault:
        movl    $3000, %ecx
        movl    $0x20000, %esi
        movl    %cr3, %eax
1:      movl    %eax, %cr3
        call    *%esi
        decl    %ecx
        jnz     1b
        andl    $~1, 0x5080
        movl    %eax, %cr3
        call    *%esi
        hlt

/* A function called with DS flat and not, which a block takes for granted; and reached through two
   code segments, at the same linear address: it adds up the return addresses' selectors and the
   offsets it runs at. */
blocks_segments:
        movl    $3000, %ecx
        movl    $0x10, %eax             /* flat data */
        movl    $0x18, %edx             /* data, base 0x100 */
        movl    $0x1111, 0x1000
        movl    $0x2222, 0x1100
1:      movl    %eax, %ds
        call    3f
        movl    %edx, %ds
        call    3f
        movl    %eax, %ds
        lcall   $0x08, $4f-blocks_start+0x2000
        lcall   $0x20, $4f-blocks_start+0x2000-0x100    /* code, base 0x100 */
        decl    %ecx
        jnz     1b
        jmp     .
3:      addl    0x1000, %ebx
        ret
4:      call    5f
5:      popl    %edi
        addl    %edi, %ebx
        roll    $1, %ebx
        lret

/* The same bytes as 32-bit code and as 16-bit code (selector 0x28). */
blocks_16bit:
        movl    $3000, %ecx
1:      pushl   $2f-blocks_start+0x2000
        jmp     3f
2:      lcallw  $0x28, $4f-blocks_start+0x2000
        decl    %ecx
        jnz     1b
        jmp     .
3:      movl    $0x00010005, %eax       /* 16-bit: movw $5, %ax; addw %ax, (%bx, %si) */
        addl    %eax, %edi
        ret                             /* 16-bit: retw */
4:      .code16
        call    3b
        lret
        .code32

/* FPU code called with the top of the stack at a different register each time. */
blocks_fpu_top:
        fninit
        movl    $3000, %ecx
1:      fld1
        call    3f
        fld1
        fld1
        call    3f
        call    3f
        testl   $7, %ecx
        jnz     2f
        fninit
2:      decl    %ecx
        jnz     1b
        fninit
        jmp     .
3:      fadd    %st(0), %st
        fld     %st(0)
        jmp     4f
4:      faddp
        fistpl  0x1000
        addl    0x1000, %ebx
        roll    $1, %ebx
        ret

/* A block that goes over the end of a page. */
        .org    0xff0
blocks_pages:
        movl    $3000, %ecx
1:      incl    %eax
        roll    $3, %eax
        addl    %eax, %ebx
        xorl    %ebx, %edx
        leal    0x12345(%edx, %ebx), %ebx
        jmp     2f
2:      incl    %edx
        decl    %ecx
        jnz     1b
        jmp     .
blocks_end:
        .set    blocks_start, blocks_event

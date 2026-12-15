/*
  32-bit memory accesses anywhere in the 4 GB for tests/machine (Copyright
  2026 Pedro A. Pelaez, GPL v2). The MCP server writes memory a byte at a
  time, and some registers take only 32-bit accesses (the Voodoo3's AGP and
  command FIFO registers). The MetaPC test BIOS runs this once its checks
  are done (see src/testbios/testbios.S): the test loads it at 1000:0000,
  fills in the table of operations at 1000:0100 and asks the BIOS to call it.

  Each operation is four doublewords: op, address, value, mask.
    op 0  the end of the table
    op 1  write value to address
    op 2  read address into value
    op 3  read address until (read & mask) == value, at most 1000000 times;
          the last read goes into mask, and FAILED is set if it never came
  It runs in unreal mode: DS gets a 4 GB limit through a flat descriptor
  and goes back to real mode.

  Assembled by make-mmio32.sh into mmio32.bin (committed).
*/
        .code16
        .arch i386

        .set PROG_PHYS, 0x10000
        .set TABLE, 0x100

        .text
        .globl _start
_start:
        pushal
        push %ds
        push %es
        cli
        movw $0, %cs:failed
        lgdt %cs:gdtr
        mov %cr0, %eax
        or $1, %al
        mov %eax, %cr0
        jmp 1f
1:      mov $8, %bx
        mov %bx, %ds
        mov %bx, %es
        and $0xfe, %al
        mov %eax, %cr0
        jmp 2f
2:      xor %bx, %bx
        mov %bx, %ds
        mov %bx, %es

        mov $TABLE, %si
next:   mov %cs:(%si), %eax
        mov %cs:4(%si), %edi
        test %eax, %eax
        jz done
        cmp $1, %eax
        jne 3f
        mov %cs:8(%si), %eax
        addr32 mov %eax, (%edi)
        jmp step
3:      cmp $2, %eax
        jne 4f
        addr32 mov (%edi), %eax
        mov %eax, %cs:8(%si)
        jmp step
4:      mov $1000000, %ecx
5:      addr32 mov (%edi), %eax
        mov %eax, %edx
        and %cs:12(%si), %edx
        cmp %cs:8(%si), %edx
        je 6f
        addr32 loop 5b          /* ECX, not CX */
        movw $1, %cs:failed
6:      mov %eax, %cs:12(%si)
step:   add $16, %si
        jmp next

done:   pop %es
        pop %ds
        popal
        lret

        .org 0xC0
failed: .word 0
        .align 8
gdt:    .quad 0
        .quad 0x00CF92000000FFFF        /* data, base 0, 4 GB */
gdtr:   .word 15
        .long PROG_PHYS + gdt
        .org TABLE

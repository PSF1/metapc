/* What boot_disks.py puts at the start of a floppy or a hard disk: a boot
   sector that loads the 7 sectors after it, and the program in them. It
   reads the whole disk (or its first cylinders) through the BIOS and prints
   a checksum, writes and reads back a sector, and then talks to the
   controllers itself: an IDE disk is asked for its last sector and for the
   one after it, and an ATAPI drive for a sector of its CD. A 286 is enough.

   boot_disks.py fills in the parameters. make-boot-disks.sh builds it. */

        .code16
        .arch i286
        .text
        .globl _start

        .equ STAGE2, 0x8000
        .equ BUFFER, 0x1000             /* segment: a track, up to 63 sectors */

_start: jmp start
        .org 0x3e                       /* over a BPB */
start:  cli
        xorw %ax, %ax
        movw %ax, %ss
        movw $0x7c00, %sp
        movw %ax, %ds
        movw %ax, %es
        sti
        cld
        pushw %dx
        movw $4, %si
1:      movw $0x0207, %ax
        movw $STAGE2, %bx
        movw $0x0002, %cx
        popw %dx
        pushw %dx
        xorb %dh, %dh
        int $0x13
        jnc 2f
        xorw %ax, %ax
        int $0x13
        decw %si
        jnz 1b
        movw $0x0e00+'E', %ax           /* cannot load: E */
        int $0x10
3:      hlt
        jmp 3b
2:      popw %dx
        ljmp $0, $STAGE2

        .org 446
        .byte 0x80, 1, 1, 0, 6, 3, 17, 10
        .long 17, 10000
        .org 510
        .word 0xaa55

/* ---- the program, at STAGE2 */
        .equ P, STAGE2 - 512            /* an address = P + its offset in this file */
s2:     jmp main
        .org 512 + 4
spt:    .word 0
heads:  .word 0
cyls:   .word 0                         /* cylinders to read */
wcyl:   .word 0                         /* cylinder to write to */
idepast: .long 0                        /* sectors of the IDE disk; 0 = no IDE test */
cdport: .word 0                         /* I/O base of the CD drive; 0 = no CD */
cddrv:  .word 0                         /* A0h or B0h */
cdlba:  .word 0
count:  .word 0                         /* sectors per BIOS call; 0 = a track */
drive:  .word 0
cyl:    .word 0
head:   .word 0
sum:    .word 0
errors: .word 0
sect:   .word 0
n:      .word 0

main:   movb %dl, P+drive
        movw $P+m_start, %si
        call puts
        movb P+drive, %al
        call hex8
        call nl

        /* what the BIOS says of the drive */
        movw $P+m_par, %si
        call puts
        movb P+drive, %dl
        movb $8, %ah
        pushw %es
        int $0x13
        popw %es
        pushw %dx
        movw %cx, %ax
        call hex16
        popw %ax
        call hex16
        call nl

        /* read it all */
        movw $P+m_sum, %si
        call puts
        cmpw $0, P+count
        jne rcyl
        movw P+spt, %ax
        movw %ax, P+count
rcyl:   movw P+cyl, %ax
        cmpw P+cyls, %ax
        jae rdone
        movw $0, P+head
rhead:  movw $1, P+sect
rsect:  movw P+spt, %ax                 /* n = min(count, what is left of the track) */
        incw %ax
        subw P+sect, %ax
        cmpw P+count, %ax
        jbe 1f
        movw P+count, %ax
1:      movw %ax, P+n
        movb $2, %ah
        call bios
        jnc 2f
        incw P+errors
2:      movw P+n, %cx
        shlw $8, %cx
        pushw %ds
        movw $BUFFER, %ax
        movw %ax, %ds
        xorw %si, %si
        movw %es:P+sum, %dx
3:      lodsw
        rolw $1, %dx
        addw %ax, %dx
        loop 3b
        popw %ds
        movw %dx, P+sum
        movw P+n, %ax
        addw %ax, P+sect
        movw P+sect, %ax
        cmpw P+spt, %ax
        jbe rsect
        incw P+head
        movw P+head, %ax
        cmpw P+heads, %ax
        jb rhead
        incw P+cyl
        jmp rcyl
rdone:  movw P+sum, %ax
        call hex16
        movw P+errors, %ax
        call hex16
        call nl

        /* write sector 2 of a cylinder, read it back */
        movw $P+m_write, %si
        call puts
        movw P+wcyl, %ax
        movw %ax, P+cyl
        movw $0, P+head
        movw $2, P+sect
        movw $1, P+n
        call pattern
        movb $3, %ah
        call bios
        movb %ah, %al
        call hex8
        pushw %es
        movw $BUFFER, %ax
        movw %ax, %es
        xorw %di, %di
        movw $256, %cx
        xorw %ax, %ax
        rep stosw
        popw %es
        movb $2, %ah
        call bios
        movb %ah, %al
        call hex8
        pushw %es
        movw $BUFFER, %ax
        movw %ax, %es
        xorw %di, %di
        movw $256, %cx
        movw $0x5aa5, %ax
1:      scasw
        jne 2f
        addw $0x0107, %ax
        loop 1b
2:      popw %es
        movw %cx, %ax                   /* 0 = all as written */
        call hex16
        call nl

        movw P+idepast, %ax
        orw P+idepast+2, %ax
        jz noide

        /* a read of a cylinder past the end through the BIOS */
        movw $P+m_bios, %si
        call puts
        movb $8, %ah
        movb P+drive, %dl
        pushw %es
        int $0x13
        popw %es
        movb %cl, %al
        shrb $6, %al
        movb %al, %ah
        movb %ch, %al
        addw $4, %ax                    /* the last one can be the diagnostic one */
        movw %ax, P+cyl
        movb $2, %ah
        call bios1
        movb %ah, %al
        call hex8
        call nl

        /* the drive itself: last sector, the one after it, a write there */
        movw $P+m_ide, %si
        call puts
        movw $0x3f6, %dx
        movb $2, %al
        outb %al, %dx
        subw $1, P+idepast
        sbbw $0, P+idepast+2
        movb $0x20, %al
        call ide
        addw $1, P+idepast
        adcw $0, P+idepast+2
        movb $0x20, %al
        call ide
        movb $0x30, %al
        call ide
        movb $0x40, %al
        call ide
        movw $0x3f6, %dx
        xorb %al, %al
        outb %al, %dx
        call nl

        /* and the BIOS still can use it */
        movw $P+m_again, %si
        call puts
        movw $0, P+cyl
        movw $1, P+sect
        movb $2, %ah
        call bios
        movb %ah, %al
        call hex8
        pushw %ds
        movw $BUFFER, %ax
        movw %ax, %ds
        movw 510, %ax
        popw %ds
        call hex16
        call nl
noide:
        cmpw $0, P+cdport
        je done
        movw $P+m_cd, %si
        call puts
        call cd
        call nl

done:   movw $P+m_done, %si
        call puts
1:      hlt
        jmp 1b

/* INT 13h function AH for n sectors at cyl/head/sect, to BUFFER:0; up to 4
   times, as floppies want. Returns CF and AH. */
bios:   movw $4, %si
bios2:  pushw %ax
        call bios1
        jnc 1f
        movw %ax, %bx
        xorw %ax, %ax
        movb P+drive, %dl
        int $0x13
        popw %ax
        decw %si
        jnz bios2
        movw %bx, %ax
        stc
        ret
1:      popw %bx
        clc
        ret
bios1:  pushw %si
        pushw %es
        movb P+n, %al
        movw P+cyl, %cx
        xchgb %cl, %ch
        shlb $6, %cl
        orb P+sect, %cl
        movb P+head, %dh
        movb P+drive, %dl
        movw $BUFFER, %bx
        movw %bx, %es
        xorw %bx, %bx
        int $0x13
        popw %es
        popw %si
        ret

pattern: pushw %es
        movw $BUFFER, %ax
        movw %ax, %es
        xorw %di, %di
        movw $256, %cx
        movw $0x5aa5, %ax
1:      stosw
        addw $0x0107, %ax
        loop 1b
        popw %es
        ret

/* IDE command AL on one sector at LBA idepast of the first disk, polled.
   Prints its status and error registers. */
ide:    pushw %ax
        movw $0x1f6, %dx
        movb P+idepast+3, %al
        orb $0xe0, %al
        outb %al, %dx
        call idewait
        movw $0x1f2, %dx
        movb $1, %al
        outb %al, %dx
        incw %dx
        movb P+idepast, %al
        outb %al, %dx
        incw %dx
        movb P+idepast+1, %al
        outb %al, %dx
        incw %dx
        movb P+idepast+2, %al
        outb %al, %dx
        movw $0x1f7, %dx
        popw %ax
        outb %al, %dx
        movb %al, %bl
        call idewait
        testb $8, %al
        jz 2f
        movw $0x1f0, %dx
        movw $256, %cx
        cmpb $0x30, %bl
        je 1f
        movw $0xa000, %di               /* read: somewhere free */
        rep insw
        jmp 2f
1:      movw $STAGE2, %si
        rep outsw
2:      call idewait
        call hex8
        movw $0x1f1, %dx
        inb %dx, %al
        call hex8
        movb $' ', %al
        jmp putc

idewait: movw $0x3f6, %dx
        xorw %cx, %cx
        movw $40, %bp
1:      inb %dx, %al
        testb $0x80, %al
        jz 2f
        loop 1b
        decw %bp
        jnz 1b
2:      ret

/* READ(10) of one sector from the CD, up to 5 times (the first says that
   the disc is new); prints its status and the checksum of its data. */
cd:     movw $5, P+n
cdagain: movw P+cdport, %dx
        addw $6, %dx
        movb P+cddrv, %al
        outb %al, %dx
        call cdwait
        movw P+cdport, %dx
        incw %dx
        xorb %al, %al
        outb %al, %dx
        addw $3, %dx                    /* at most 2048 bytes at a time */
        outb %al, %dx
        incw %dx
        movb $8, %al
        outb %al, %dx
        addw $2, %dx
        movb $0xa0, %al
        outb %al, %dx
        call cdwait
        movw P+cdlba, %ax
        movb %ah, P+packet+4
        movb %al, P+packet+5
        movw P+cdport, %dx
        movw $P+packet, %si
        movw $6, %cx
        rep outsw
        call cdwait
        testb $8, %al
        jz cdend
        movw P+cdport, %dx
        movw $1024, %cx
        xorw %bx, %bx
1:      inw %dx, %ax
        rolw $1, %bx
        addw %ax, %bx
        loop 1b
        movw %bx, P+sum
        call cdwait
cdend:  testb $1, %al
        jz 1f
        decw P+n
        jnz cdagain
1:      call hex8
        movw P+sum, %ax
        jmp hex16

cdwait: movw P+cdport, %dx
        addw $7, %dx
        xorw %cx, %cx
        movw $40, %bp
1:      inb %dx, %al
        testb $0x80, %al
        jz 2f
        loop 1b
        decw %bp
        jnz 1b
2:      ret
packet: .byte 0x28, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0

hex16:  pushw %ax
        movb %ah, %al
        call hexb
        popw %ax
hex8:   call hexb
        movb $' ', %al
        jmp putc
hexb:   pushw %ax
        shrb $4, %al
        call hexd
        popw %ax
        andb $15, %al
hexd:   addb $'0', %al
        cmpb $'9', %al
        jbe putc
        addb $7, %al
putc:   pushw %ax
        pushw %bx
        pushw %bp
        movb $0x0e, %ah
        movw $7, %bx
        int $0x10
        popw %bp
        popw %bx
        popw %ax
        ret
nl:     movb $13, %al
        call putc
        movb $10, %al
        jmp putc
1:      call putc
puts:   lodsb
        testb %al, %al
        jnz 1b
        ret

m_start: .asciz "\r\nMETAPC DISK TEST "
m_par:  .asciz "PARAMS "
m_sum:  .asciz "SUM "
m_write: .asciz "WRITE "
m_bios: .asciz "PASTBIOS "
m_ide:  .asciz "IDE "
m_again: .asciz "AGAIN "
m_cd:   .asciz "CD "
m_done: .asciz "TESTS DONE\r\n"

        .org 512 * 8

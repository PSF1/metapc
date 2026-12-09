/*
  Recording drivers for tests/machine/audio_inputs.py (Copyright 2026 Pedro
  A. Pelaez, GPL v2). The MetaPC test BIOS runs this once its checks are
  done (see src/testbios/testbios.S): the test loads it at 1000:0000, fills
  in the parameters and asks the BIOS to call it.

  Each card is driven as a driver of the time drives it: a DMA buffer the
  card fills in blocks (two halves, or one block after another), an
  interrupt at the end of each block, the card's own acknowledgement in the
  interrupt routine, the PIC's end of interrupt, and the block copied out
  while the card fills the other one. The ES1371 is polled (its interrupt is
  a PCI one, and the test BIOS routes none): the same status and
  acknowledgement, from the main loop. The PS/1 card interrupts for every
  sample, which the routine reads from the ADC. The Sound Blaster's direct
  input (DSP 20h) is read a sample at a time from the timer interrupt, the
  timer set to the recording rate, as programs without DMA did.

  What it records goes to RESULT (30000h), a block after another; the test
  checks the wave, the counts and the time it took.

  Assembled by make-audio-drivers.sh into audio-drivers.bin (committed).
*/
        .code16
        .arch i386

        .set PROG_SEG, 0x1000
        .set DMA_PHYS, 0x20000          /* the DMA buffer: two halves of BLOCK */
        .set DMA_SEG, 0x2000
        .set RESULT_SEG, 0x3000         /* what was recorded, up to 128 KB */
        .set BLOCK, 4096
        .set R_TICKS, 0x60e             /* the test BIOS's 1 kHz tick count (segment 0) */
        .set TIMER_VECTOR, 0x20         /* the test BIOS's IRQ 0 vector */

        .set CARD_SB, 1
        .set CARD_WSS, 2
        .set CARD_CS4231, 3
        .set CARD_GUS, 4
        .set CARD_ES1371, 5
        .set CARD_PS1, 6
        .set CARD_SB_DIRECT, 7

        .text
        .org 0
        jmp main

/* ---- parameters, filled in by the test ---- */
        .org 0x10
p_card:         .word 0         /* CARD_* */
p_io:           .word 0         /* the card's base port */
p_irq:          .word 0         /* 0-15, or 0xffff: polled */
p_dma:          .word 0         /* 8-bit DMA channel */
p_rate:         .word 0         /* the card's own rate setting */
p_blocks:       .word 0         /* blocks to record */
p_flags:        .word 0         /* card's own: see each card */
p_timeout:      .word 0         /* ms */

/* ---- results, read by the test ---- */
        .org 0x30
r_done:         .word 0         /* 1: recorded every block; 2: timed out */
r_irqs:         .word 0         /* interrupt routine calls (or polled events) */
r_blocks:       .word 0         /* blocks copied */
r_spurious:     .word 0         /* interrupts the card did not claim */
r_bytes:        .long 0         /* bytes recorded (PS/1) */
r_t0:           .word 0         /* R_TICKS when recording started */
r_t1:           .word 0         /* and when the last block came */
r_bad:          .word 0         /* the card did not answer as it should */

/* ---- variables ---- */
        .org 0x50
v_half:         .word 0         /* the half (or block) the card fills now */
v_oldvec:       .long 0
v_oldmask:      .word 0
v_vector:       .word 0

/* ============================================================ main */
main:
        pushf
        push %ds
        push %es
        pusha
        push %cs
        pop %ds
        cld
        movw $0, r_done
        movw $0, r_irqs
        movw $0, r_blocks
        movw $0, r_spurious
        movl $0, r_bytes
        movw $0, r_bad
        movw $0, v_half

        /* the interrupt routine on the card's IRQ */
        cmpw $0xffff, p_irq
        je 1f
        mov p_irq, %bx
        mov $0x20, %ax
        cmp $8, %bx
        jb 2f
        mov $0x28 - 8, %ax
2:      add %bx, %ax
        mov %ax, v_vector
        shl $2, %ax
        mov %ax, %si
        xor %ax, %ax
        mov %ax, %es
        mov %es:(%si), %eax
        mov %eax, v_oldvec
        movw $isr, %es:(%si)
        movw $PROG_SEG, %es:2(%si)
1:
        /* the PICs' masks, kept; IRQ 0 (the tick count) and the card's open */
        inb $0xa1, %al
        mov %al, %ah
        inb $0x21, %al
        mov %ax, v_oldmask
        mov $0xfffe, %dx
        cmpw $0xffff, p_irq
        je 3f
        mov p_irq, %cx
        mov $0xfffe, %ax
        rol %cl, %ax
        and %ax, %dx
        cmp $8, %cx
        jb 3f
        and $0xfffb, %dx                /* the cascade */
3:      mov %dl, %al
        outb %al, $0x21
        mov %dh, %al
        outb %al, $0xa1

        call card_start
        xor %ax, %ax
        mov %ax, %es
        mov %es:R_TICKS, %ax
        mov %ax, r_t0
        sti

wait:   mov p_blocks, %ax
        cmp %ax, r_blocks
        jae done
        xor %ax, %ax
        mov %ax, %es
        mov %es:R_TICKS, %ax
        sub r_t0, %ax
        cmp p_timeout, %ax
        jae timeout
        cmpw $CARD_ES1371, p_card
        jne wait
        call es1371_poll
        jmp wait

done:   movw $1, r_done
        jmp finish
timeout:
        movw $2, r_done
finish: cli
        call card_stop
        mov v_oldmask, %ax
        outb %al, $0x21
        mov %ah, %al
        outb %al, $0xa1
        cmpw $0xffff, p_irq
        je 1f
        mov v_vector, %si
        shl $2, %si
        xor %ax, %ax
        mov %ax, %es
        mov v_oldvec, %eax
        mov %eax, %es:(%si)
1:      popa
        pop %es
        pop %ds
        popf
        lret

/* ============================================================ interrupts */
isr:
        pusha
        push %ds
        push %es
        push %cs
        pop %ds
        cld
        incw r_irqs
        call card_isr
        movb $0x20, %al
        cmpw $8, p_irq
        jb 1f
        outb %al, $0xa0
1:      outb %al, $0x20
        pop %es
        pop %ds
        popa
        iret

/* The half the card has just filled goes to the next place in RESULT; the card fills the other one now. */
copy_half:
        mov p_blocks, %ax
        cmp %ax, r_blocks
        jae 1f
        push %ds
        mov r_blocks, %ax
        shl $8, %ax                     /* BLOCK / 16 paragraphs a block */
        add $RESULT_SEG, %ax
        mov %ax, %es
        xor %di, %di
        mov v_half, %si
        shl $12, %si                    /* BLOCK bytes a half */
        mov $DMA_SEG, %ax
        mov %ax, %ds
        mov $BLOCK, %cx
        rep movsb
        pop %ds
        incw r_blocks
        xor %ax, %ax
        mov %ax, %es
        mov %es:R_TICKS, %ax
        mov %ax, r_t1
1:      xorw $1, v_half
        ret

/* ---- dispatch ---- */
card_start:
        mov p_card, %bx
        shl $1, %bx
        jmp *%cs:start_table - 2(%bx)
card_isr:
        mov p_card, %bx
        shl $1, %bx
        jmp *%cs:isr_table - 2(%bx)
card_stop:
        mov p_card, %bx
        shl $1, %bx
        jmp *%cs:stop_table - 2(%bx)

start_table:    .word sb_start, wss_start, wss_start, gus_start, es1371_start, ps1_start, sbd_start
isr_table:      .word sb_isr, wss_isr, wss_isr, gus_isr, ret_only, ps1_isr, sbd_isr
stop_table:     .word sb_stop, wss_stop, wss_stop, gus_stop, es1371_stop, ps1_stop, sbd_stop
ret_only:       ret

/* ---- 8-bit DMA, device to memory: AL mode bits (10h autoinit), BX buffer offset in DMA_PHYS, CX length ---- */
dma8_setup:
        push %ax
        mov p_dma, %dx
        mov %dl, %al
        or $4, %al
        outb %al, $0x0a                 /* masked */
        outb %al, $0x0c                 /* flip-flop */
        pop %ax
        or $0x44, %al                   /* single, write to memory */
        or p_dma, %al
        outb %al, $0x0b
        mov p_dma, %dx
        shl $1, %dx                     /* address port: 2 * channel */
        mov %bl, %al
        outb %al, %dx
        mov %bh, %al
        outb %al, %dx
        inc %dx
        dec %cx
        mov %cl, %al
        outb %al, %dx
        mov %ch, %al
        outb %al, %dx
        mov p_dma, %bx
        movb %cs:dma_pages(%bx), %dl
        xor %dh, %dh
        movb $DMA_PHYS >> 16, %al
        outb %al, %dx
        mov p_dma, %ax
        outb %al, $0x0a                 /* unmasked */
        ret
dma_pages:      .byte 0x87, 0x83, 0x81, 0x82

/* ============================================================ Sound Blaster
   p_rate: time constant. p_flags: SB Pro mixer input select (0Ch), 0 none.
   8-bit autoinit DMA input (2Ch), the block size (48h) half the buffer; the
   interrupt is acknowledged by reading 2xEh. */
sb_write:
        push %cx
        mov p_io, %dx
        add $0x0c, %dx
        mov %al, %ah
        mov $0xffff, %cx
1:      inb %dx, %al
        test $0x80, %al
        loopnz 1b
        mov %ah, %al
        outb %al, %dx
        pop %cx
        ret

sb_reset:
        mov p_io, %dx
        add $6, %dx
        mov $1, %al
        outb %al, %dx
        mov $64, %cx
1:      inb %dx, %al
        loop 1b
        xor %al, %al
        outb %al, %dx
        mov p_io, %dx
        add $0x0e, %dx
        mov $0xffff, %cx
2:      inb %dx, %al
        test $0x80, %al
        loopz 2b
        sub $4, %dx
        inb %dx, %al
        cmp $0xaa, %al
        je 3f
        incw r_bad
3:      ret

sb_start:
        call sb_reset
        cmpw $0, p_flags
        je 1f
        mov p_io, %dx
        add $4, %dx
        mov $0x0c, %al
        outb %al, %dx
        inc %dx
        mov p_flags, %ax
        outb %al, %dx
1:      mov $0x40, %al
        call sb_write
        mov p_rate, %ax
        call sb_write
        mov $0x10, %al
        xor %bx, %bx
        mov $2 * BLOCK, %cx
        call dma8_setup
        mov $0x48, %al
        call sb_write
        mov $(BLOCK - 1) & 0xff, %al
        call sb_write
        mov $(BLOCK - 1) >> 8, %al
        call sb_write
        mov $0x2c, %al
        call sb_write
        ret

sb_isr:
        mov p_io, %dx
        add $0x0e, %dx
        inb %dx, %al
        jmp copy_half

sb_stop:
        mov $0xd0, %al
        call sb_write
        call sb_reset
        ret

/* ============================================================ AD1848 / CS4231
   p_io: the codec (base + 4); the WSS configuration port is p_io - 4.
   p_flags: low byte the configuration (DMA, IRQ), high byte I0/I1 (input).
   p_rate: I8. Mode 1 (AD1848): the count in I14/I15, status bit 0 says it
   came. Mode 2 (CS4231): capture's own format (I28) and count (I30/I31),
   I24 bit 5 says capture's count came. Both acknowledged by writing the
   status. */
codec_write:                            /* AH index, AL value */
        mov p_io, %dx
        xchg %al, %ah
        or $0x40, %al
        outb %al, %dx
        inc %dx
        mov %ah, %al
        outb %al, %dx
        ret

wss_start:
        mov p_io, %dx
        sub $4, %dx
        mov p_flags, %ax
        outb %al, %dx
        cmpw $CARD_CS4231, p_card
        jne 1f
        mov $0x0c40, %ax                /* I12: mode 2 */
        call codec_write
        mov $0x1c00, %ax                /* I28: capture 8-bit mono */
        call codec_write
        mov $0x1f00 + ((BLOCK - 1) & 0xff), %ax
        call codec_write
        mov $0x1e00 + ((BLOCK - 1) >> 8), %ax
        call codec_write
        mov p_rate, %al
        and $0x0f, %al
        or $0x40, %al                   /* I8: playback 16-bit, so capture's own format shows */
        mov $0x08, %ah
        call codec_write
        jmp 2f
1:      mov p_rate, %al
        mov $0x08, %ah
        call codec_write
        mov $0x0f00 + ((BLOCK - 1) & 0xff), %ax
        call codec_write
        mov $0x0e00 + ((BLOCK - 1) >> 8), %ax
        call codec_write
2:      mov p_flags, %ax
        mov %ah, %al
        mov $0x00, %ah
        call codec_write
        mov p_flags, %ax
        mov %ah, %al
        mov $0x01, %ah
        call codec_write
        mov $0x0a02, %ax                /* I10: interrupts */
        call codec_write
        mov $0x10, %al
        xor %bx, %bx
        mov $2 * BLOCK, %cx
        call dma8_setup
        mov $0x0902, %ax                /* I9: capture */
        call codec_write
        mov p_io, %dx
        xor %al, %al                    /* MCE off */
        outb %al, %dx
        ret

wss_isr:
        mov p_io, %dx
        cmpw $CARD_CS4231, p_card
        jne 1f
        mov $0x18, %al                  /* I24: whose interrupt */
        outb %al, %dx
        inc %dx
        inb %dx, %al
        dec %dx
        test $0x20, %al
        jnz 2f
        incw r_spurious
        jmp 3f
1:      add $2, %dx
        inb %dx, %al
        sub $2, %dx
        test $0x01, %al
        jnz 2f
        incw r_spurious
        jmp 3f
2:      call copy_half
3:      mov p_io, %dx
        add $2, %dx
        xor %al, %al
        outb %al, %dx                   /* acknowledged */
        ret

wss_stop:
        mov $0x0900, %ax
        call codec_write
        mov p_io, %dx
        xor %al, %al
        outb %al, %dx
        ret

/* ============================================================ Gravis UltraSound
   p_io: 2x0. p_flags: low byte the DMA latch (2xB), high byte the IRQ latch.
   p_rate: register 48h. Sampling into one DMA block at a time, not
   autoinit: at its end the card interrupts (2x6 bit 7, 49h bit 6); the
   routine sets the DMA on the other half and starts sampling again. */
gus_reg:                                /* AH register, AL value: 3x3, 3x5 */
        mov p_io, %dx
        add $0x103, %dx
        xchg %al, %ah
        outb %al, %dx
        add $2, %dx
        mov %ah, %al
        outb %al, %dx
        ret

gus_start:
        mov p_io, %dx
        xor %al, %al                    /* next 2xB: DMA; line in on */
        outb %al, %dx
        add $0x0b, %dx
        mov p_flags, %ax
        outb %al, %dx
        sub $0x0b, %dx
        mov $0x40, %al                  /* next 2xB: IRQ */
        outb %al, %dx
        add $0x0b, %dx
        mov p_flags, %ax
        mov %ah, %al
        outb %al, %dx
        sub $0x0b, %dx
        xor %al, %al                    /* line in on, line out on */
        outb %al, %dx
        mov p_rate, %al
        mov $0x48, %ah
        call gus_reg
gus_next:
        xor %al, %al
        mov v_half, %bx
        shl $12, %bx
        mov $BLOCK, %cx
        call dma8_setup
        mov $0x49a1, %ax                /* start, mono, unsigned, interrupt at the end */
        call gus_reg
        ret

gus_isr:
        mov p_io, %dx
        add $6, %dx
        inb %dx, %al                    /* 2x6: DMA end */
        test $0x80, %al
        jz 1f
        mov $0x49, %al                  /* 49h: it is sampling's, and acknowledged */
        mov p_io, %dx
        add $0x103, %dx
        outb %al, %dx
        add $2, %dx
        inb %dx, %al
        test $0x40, %al
        jz 1f
        call copy_half
        jmp gus_next
1:      incw r_spurious
        ret

gus_stop:
        mov $0x4900, %ax
        call gus_reg
        ret

/* ============================================================ Ensoniq ES1371
   p_io: its I/O (the test gave it one through PCI). p_rate and p_flags:
   the ADC's sample rate converter, registers 79h and 7Bh. The ADC
   writes its frame (the DMA buffer) in a ring; its count interrupt comes
   every BLOCK samples, seen in the status (04h bit 0), acknowledged by
   turning the record interrupt off and on (serial control 21h bit 2). */
es_codec:                               /* AX value, BX register: 14h */
        mov p_io, %dx
        add $0x14, %dx
        push %ax
        mov %bx, %ax
        shl $16, %eax
        pop %ax
        outl %eax, %dx
        ret

es_src:                                 /* AX value, BX SRC address: 10h, with write enable */
        mov p_io, %dx
        add $0x10, %dx
        push %ax
        mov %bx, %ax
        shl $9, %ax
        or $0x100, %ax                  /* bit 24 of the dword: write enable */
        shl $16, %eax
        pop %ax
        outl %eax, %dx
        ret

es1371_start:
        mov $0x0000, %ax                /* master */
        mov $0x02, %bx
        call es_codec
        mov $0x0808, %ax                /* line in, 0 dB */
        mov $0x10, %bx
        call es_codec
        mov $0x0404, %ax                /* record: line */
        mov $0x1a, %bx
        call es_codec
        mov $0x0000, %ax                /* record gain 0 dB */
        mov $0x1c, %bx
        call es_codec
        mov $0x0010, %ax                /* SRC: ADC truncation, n = 1 */
        mov $0x78, %bx
        call es_src
        mov p_rate, %ax
        mov $0x79, %bx
        call es_src
        mov p_flags, %ax
        mov $0x7b, %bx
        call es_src
        mov p_io, %dx
        add $0x0c, %dx
        mov $0x0d, %al                  /* memory page: ADC frame */
        outb %al, %dx
        add $0x30 - 0x0c, %dx
        mov $DMA_PHYS, %eax
        outl %eax, %dx
        add $4, %dx
        mov $(2 * BLOCK / 4) - 1, %eax  /* frame size in longwords - 1 */
        outl %eax, %dx
        mov p_io, %dx
        add $0x2c, %dx
        mov $BLOCK - 1, %ax             /* samples between interrupts - 1 */
        outw %ax, %dx
        mov p_io, %dx
        add $0x20, %dx
        xor %al, %al                    /* record format: mono 8-bit */
        outb %al, %dx
        inc %dx
        mov $0x04, %al                  /* record interrupt on */
        outb %al, %dx
        mov p_io, %dx
        mov $0x10, %al                  /* ADC on */
        outb %al, %dx
        ret

es1371_poll:
        mov p_io, %dx
        add $4, %dx
        inb %dx, %al
        test $0x01, %al
        jz 1f
        incw r_irqs
        mov p_io, %dx
        add $0x21, %dx
        xor %al, %al
        outb %al, %dx
        mov $0x04, %al
        outb %al, %dx
        call copy_half
1:      ret

es1371_stop:
        mov p_io, %dx
        xor %al, %al
        outb %al, %dx
        ret

/* ============================================================ IBM PS/1 audio card
   p_io: 200h. p_rate: the timer (203h), in us. Each tick the ADC has a
   sample: status (202h) bit 4, IRQ 7 with the control's bits 4 and 0; the
   routine reads it (200h), which acknowledges it. */
ps1_start:
        mov p_io, %dx
        add $2, %dx
        mov $0x11, %al
        outb %al, %dx
        inc %dx
        mov p_rate, %ax
        outb %al, %dx
        ret

ps1_isr:
        mov p_io, %dx
        add $2, %dx
        inb %dx, %al
        test $0x10, %al
        jnz 1f
        incw r_spurious
        ret
1:      mov p_io, %dx
        inb %dx, %al
        jmp store_byte

/* ============================================================ Sound Blaster, direct input
   p_irq 0: the timer's interrupt is the routine's. p_rate: the PIT's
   divisor (1193182 / rate). p_flags: interrupts a millisecond, to keep the
   test BIOS's tick count. Each tick: DSP 20h, then the sample from 2xAh. */
sbd_start:
        call sb_reset
        cmpw $0, p_flags
        je 1f
        mov p_io, %dx
        add $4, %dx
        mov $0x0c, %al                  /* SB Pro: input select */
        outb %al, %dx
        inc %dx
        mov p_flags + 1, %al
        outb %al, %dx
1:      movw $0, v_half
        movb $0x34, %al
        outb %al, $0x43
        mov p_rate, %ax
        outb %al, $0x40
        mov %ah, %al
        outb %al, $0x40
        ret

sbd_isr:
        incw v_half                     /* the test BIOS's millisecond count goes on */
        mov v_half, %ax
        cmpb p_flags, %al
        jb 1f
        movw $0, v_half
        xor %ax, %ax
        mov %ax, %es
        incw %es:R_TICKS
1:      mov $0x20, %al
        call sb_write
        mov p_io, %dx
        add $0x0e, %dx
        mov $0x400, %cx
2:      inb %dx, %al
        test $0x80, %al
        loopz 2b
        jnz 3f
        incw r_spurious                 /* no sample came */
        ret
3:      sub $4, %dx
        inb %dx, %al
        jmp store_byte

sbd_stop:
        movb $0x34, %al                 /* the timer back to 1 kHz */
        outb %al, $0x43
        movb $0xa9, %al
        outb %al, $0x40
        movb $0x04, %al
        outb %al, $0x40
        call sb_reset
        ret

/* AL: the next byte of RESULT; a block counted every BLOCK bytes. */
store_byte:
        mov p_blocks, %cx
        cmp %cx, r_blocks
        jae 2f
        mov r_bytes, %ebx               /* the next byte of RESULT */
        mov %ebx, %edi
        shr $4, %ebx
        add $RESULT_SEG, %bx
        mov %bx, %es
        and $0x0f, %di
        movb %al, %es:(%di)
        incl r_bytes
        testw $BLOCK - 1, r_bytes
        jnz 2f
        incw r_blocks
        xor %ax, %ax
        mov %ax, %es
        mov %es:R_TICKS, %ax
        mov %ax, r_t1
2:      ret

ps1_stop:
        mov p_io, %dx
        add $2, %dx
        xor %al, %al
        outb %al, %dx
        inc %dx
        outb %al, %dx
        ret

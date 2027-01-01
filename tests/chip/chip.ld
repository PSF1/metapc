/* chip.bin: what the boot sector loads at 10000h, itself included */
OUTPUT_FORMAT(pei-i386)
SECTIONS
{
        . = 0x10000;
        .text : { *(.boot) *(.text*) *(.rdata*) *(.rodata*) *(.data*) . = ALIGN(512); }
        bss_start = .;
        .bss : { *(.bss*) *(COMMON) }
        bss_end = .;
        /DISCARD/ : { *(.eh_frame*) *(.comment*) *(.note*) *(.drectve*) *(.idata*) *(.reloc*) }
}

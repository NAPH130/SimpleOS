OUTPUT_FORMAT(elf32-i386)
ENTRY(stage2_start)

SECTIONS {
    . = 0x8000;
    .text : {
        *(.text.entry)
        *(.text .text.*)
    }
    .rodata : { *(.rodata .rodata.*) }
    .data : { *(.data .data.*) }
    .bss : {
        __bss_start = .;
        *(.bss .bss.*)
        *(COMMON)
        __bss_end = .;
    }
    /DISCARD/ : { *(.eh_frame*) *(.note*) *(.comment*) }
}

OUTPUT_FORMAT(elf64-x86-64)
ENTRY(ipc_user_main)

SECTIONS {
    . = 0;
    .text : {
        *(.text.entry)
        *(.text .text.*)
        *(.rodata .rodata.*)
    }
    /DISCARD/ : { *(.eh_frame*) *(.note .note.*) *(.got .got.*) }
    ASSERT(SIZEOF(.text) <= 4096, "ipc sync user program exceeds one page")
}

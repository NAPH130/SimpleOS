OUTPUT_FORMAT(elf64-x86-64)
ENTRY(_start)

/* 加载段按页权限划分：只读可执行代码、只读常量和可读写不可执行数据。 */
PHDRS {
    text PT_LOAD FLAGS(5);
    rodata PT_LOAD FLAGS(4);
    data PT_LOAD FLAGS(6);
}

SECTIONS {
    /* SimpleOS 自研 Bootloader 将内核装载到高半区虚拟地址 0xffffffff80000000 起。 */
    . = 0xffffffff80000000;
    __text_start = .;
    .text : { *(.text .text.*) } :text
    __text_end = .;

    /* 加载段按 4 KiB 页对齐分隔，便于 Stage 2 严格按段设置 W^X 页权限。 */
    . = ALIGN(CONSTANT(MAXPAGESIZE));
    __rodata_start = .;
    .rodata : { *(.rodata .rodata.*) } :rodata
    __rodata_end = .;

    . = ALIGN(CONSTANT(MAXPAGESIZE));
    __data_start = .;
    .data : { *(.data .data.*) } :data
    __data_end = .;

    __bss_start = .;
    .bss : { *(.bss .bss.*) *(COMMON) } :data
    __bss_end = .;

    /DISCARD/ : { *(.eh_frame*) *(.note .note.*) *(.got .got.*) }
}

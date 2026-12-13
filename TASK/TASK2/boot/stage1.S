/*
 * SimpleOS Stage 1 Bootloader（512 字节 BIOS MBR 引导扇区）
 * BIOS 上电自检后将磁盘 LBA 0 读取到物理地址 0x7c00 并以 16 位实模式跳入此处，DL=启动盘号。
 * 职责：初始化段寄存器与栈，通过 BIOS INT 13h 扩展读（LBA）把 Stage 2 装入 0x8000 并跳转。
 */
    .code16
    .section .text
    .global _start
_start:
    cli
    ljmp $0x0000, $.Lcanonical
.Lcanonical:
    xorw %ax, %ax
    movw %ax, %ds
    movw %ax, %es
    movw %ax, %ss
    movw $0x7c00, %sp
    sti

    movb %dl, boot_drive

    /* 使用 BIOS INT 13h AH=42h（LBA 扩展读）将 Stage 2 从 LBA 1 读入 0x0000:0x8000。 */
    movw stage2_sectors, %ax
    movw %ax, dap_count

    movw $dap, %si
    movb boot_drive, %dl
    movb $0x42, %ah
    int $0x13
    jc .Ldisk_error

    /* 跳入 Stage 2（0x8000），传入 DL=启动盘号，SI=引导元信息块地址（0x7db0）。 */
    movb boot_drive, %dl
    movw $boot_meta, %si
    ljmp $0x0000, $0x8000

.Ldisk_error:
    movw $err_msg, %si
.Lprint_loop:
    lodsb
    testb %al, %al
    jz .Lhalt
    movb $0x0e, %ah
    xorw %bx, %bx
    int $0x10
    jmp .Lprint_loop
.Lhalt:
    cli
    hlt
    jmp .Lhalt

boot_drive:
    .byte 0

err_msg:
    .asciz "SimpleOS Stage1 disk read error!\r\n"

/* 16 字节 Disk Address Packet（DAP），供 INT 13h AH=42h 使用。 */
    .align 4
dap:
    .byte 16            /* 包大小 */
    .byte 0             /* 保留 */
dap_count:
    .word 0             /* 要读取的扇区数（运行时从 stage2_sectors 填入） */
    .word 0x8000        /* 目标偏移 */
    .word 0x0000        /* 目标段（0x0000:0x8000） */
    .quad 1             /* 起始 LBA = 1（紧接 MBR 之后） */

/* 固定偏移 0x1b0：打包脚本 make-boot-img.py 会把真实扇区数与内核 LBA 写入此处。 */
    .org 0x1b0
boot_meta:
stage2_sectors:
    .word 32            /* Stage 2 占用的 512B 扇区数 */
kernel_lba:
    .long 33            /* kernel.elf 在磁盘中的起始 LBA */
kernel_sectors:
    .long 0             /* kernel.elf 占用的 512B 扇区数 */

/* MBR 主引导记录末尾 2 字节必须为 0x55 0xAA 魔数，BIOS 才会认为该扇区可引导。 */
    .org 0x1fe
    .word 0xaa55

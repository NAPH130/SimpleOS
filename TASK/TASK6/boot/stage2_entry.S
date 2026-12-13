/*
 * SimpleOS 最小内核 Stage 2 汇编入口与模式切换跳板（装载于物理地址 0x8000）
 *
 * 执行流程：
 *   1. [16 位实模式] 开启 A20 地址线（突破 1 MiB 回绕限制）；
 *   2. [16 位实模式] 调用 BIOS INT 15h EAX=0xE820 探测物理内存分布，存入 0x6800；
 *   3. [16 -> 32 位] 加载临时 GDT，置 CR0.PE=1，远跳进入 32 位保护模式；
 *   4. [32 位保护模式] 调用 C 函数 stage2_main()：ATA 读取 kernel.elf、解析 ELF64、建 4 级页表与 BootInfo；
 *   5. [32 -> 64 位] 开启 CR4.PAE、装载 CR3、开启 EFER.LME|NXE、开启 CR0.PG，远跳进入 64 位长模式；
 *   6. [64 位长模式] 切换高半区内核栈，RDI = BootInfo 高半区指针，跳入 kernel _start。
 */
    .section .text.entry, "ax"
    .code16
    .global stage2_start
stage2_start:
    cli
    xorw %ax, %ax
    movw %ax, %ds
    movw %ax, %es
    movw %ax, %ss
    movw $0x7c00, %sp

    /* 保存 Stage 1 传入的引导盘号与内核位置（SI -> [stage2_sectors:2, kernel_lba:4, kernel_sectors:4]）。 */
    movb %dl, saved_boot_drive
    movl 2(%si), %eax
    movl %eax, saved_kernel_lba
    movl 6(%si), %eax
    movl %eax, saved_kernel_sectors

    /* ── 步骤 1：开启 A20 地址线 ── */
    movw $0x2401, %ax
    int $0x15
    inb $0x92, %al
    orb $0x02, %al
    andb $0xfe, %al     /* 清除 bit 0，防止触发快速复位 */
    outb %al, $0x92

    /* ── 步骤 2：BIOS INT 15h E820 探测物理内存地图 ──
     * 0x6800 处存放条目数（uint32_t），0x6810 起存放最多 64 条 24 字节原始 E820 记录。
     */
    movl $0, 0x6800
    xorl %ebx, %ebx
    movw $0x6810, %di
.Le820_loop:
    movl $0xe820, %eax
    movl $24, %ecx
    movl $0x534d4150, %edx   /* 'SMAP' 魔数 */
    movl $1, 20(%di)         /* ACPI 3.0 扩展属性默认有效 */
    int $0x15
    jc .Le820_done
    cmpl $0x534d4150, %eax
    jne .Le820_done
    cmpl $20, %ecx
    jb .Le820_skip
    /* 跳过长度为 0 的无效条目 */
    movl 8(%di), %eax
    orl 12(%di), %eax
    jz .Le820_skip
    incl 0x6800
    addw $24, %di
    cmpl $64, 0x6800
    jae .Le820_done
.Le820_skip:
    testl %ebx, %ebx
    jnz .Le820_loop
.Le820_done:

    /* ── 步骤 3：进入 32 位保护模式 ── */
    cli
    lgdt boot_gdtr
    movl %cr0, %eax
    orl $0x00000001, %eax    /* CR0.PE = 1 */
    movl %eax, %cr0
    ljmp $0x08, $.Lpm32_entry

/* ── 步骤 4：32 位保护模式，调用 C 代码 stage2_main() 装载 ELF64 与建页表 ── */
    .code32
.Lpm32_entry:
    movw $0x10, %ax
    movw %ax, %ds
    movw %ax, %es
    movw %ax, %fs
    movw %ax, %gs
    movw %ax, %ss
    movl $0x7c000, %esp

    /* 清零 Stage 2 的 .bss 段 */
    movl $__bss_start, %edi
    movl $__bss_end, %ecx
    subl %edi, %ecx
    xorl %eax, %eax
    rep stosb

    /* 调用 C 函数：int stage2_main(uint32_t kernel_lba, uint32_t kernel_sectors) */
    pushl saved_kernel_sectors
    pushl saved_kernel_lba
    call stage2_main
    addl $8, %esp
    testl %eax, %eax
    jz .Lpm32_halt

    /* ── 步骤 5：开启 PAE、4 级页表与 64 位长模式（Long Mode + NXE） ── */
    movl %cr4, %eax
    orl $(1 << 5), %eax      /* CR4.PAE = 1 */
    movl %eax, %cr4

    /* 从 BootInfo（0x5000）偏移 24 读取 pml4_phys 的低 32 位载入 CR3 */
    movl 0x5018, %eax
    movl %eax, %cr3

    /* 开启 IA32_EFER.LME (bit 8) 与 IA32_EFER.NXE (bit 11) */
    movl $0xc0000080, %ecx
    rdmsr
    orl $((1 << 8) | (1 << 11)), %eax
    wrmsr

    /* 开启分页 CR0.PG (bit 31) 与写保护 CR0.WP (bit 16) */
    movl %cr0, %eax
    orl $((1 << 31) | (1 << 16)), %eax
    movl %eax, %cr0

    /* 远跳进入 64 位长模式代码段（GDT 第 3 项 0x18，L=1） */
    ljmp $0x18, $.Llm64_entry

.Lpm32_halt:
    cli
    hlt
    jmp .Lpm32_halt

/* ── 步骤 6：64 位长模式，切高半区栈并跳入内核 _start(BootInfo*) ── */
    .code64
.Llm64_entry:
    movw $0x20, %ax
    movw %ax, %ds
    movw %ax, %es
    movw %ax, %fs
    movw %ax, %gs
    movw %ax, %ss

    /* RDI = 高半区 BootInfo 虚拟地址（hhdm_offset + 0x5000） */
    movl $0x5000, %esi
    movq 16(%rsi), %rdi      /* BootInfo.hhdm_offset (偏移 16) */
    addq %rsi, %rdi
    movq 48(%rdi), %rsp      /* BootInfo.kernel_stack_top (偏移 48) */
    movq 56(%rdi), %rax      /* BootInfo.kernel_entry     (偏移 56) */
    jmp *%rax

/* ── Stage 2 数据与临时 GDT ── */
    .section .data
saved_boot_drive:
    .byte 0
    .align 4
saved_kernel_lba:
    .long 0
saved_kernel_sectors:
    .long 0

    .align 16
boot_gdt:
    .quad 0x0000000000000000 /* 0x00: 空描述符 */
    .quad 0x00cf9a000000ffff /* 0x08: 32 位保护模式代码段 */
    .quad 0x00cf92000000ffff /* 0x10: 32 位保护模式数据段 */
    .quad 0x00af9a000000ffff /* 0x18: 64 位长模式代码段 (L=1, D=0) */
    .quad 0x00cf92000000ffff /* 0x20: 64 位长模式数据段 */
boot_gdt_end:

boot_gdtr:
    .word boot_gdt_end - boot_gdt - 1
    .long boot_gdt

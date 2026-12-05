/*
 * SimpleOS 64 位高半区内核统一汇编入口（_start）
 * 由自研 Stage 2 Bootloader 在 64 位长模式下通过高半区栈跳入，RDI = 高半区 SimpleosBootInfo*。
 * 职责：
 *   1. 保存 BootInfo* 到全局指针 simpleos_boot_info；
 *   2. 拆除 Stage 2 留下的低半区临时恒等映射 PML4[0] 并重载 CR3 刷新 TLB，
 *      保证整个低半区（0x0000..0x7fff_ffff_ffff）干净未映射，供缺页测试与用户进程使用；
 *   3. 按 System V AMD64 ABI 对齐栈后调用 kernel_main()。
 */
    .text
    .global _start
    .type _start, @function
_start:
    movq %rdi, simpleos_boot_info(%rip)

    /* 清零 PML4[0]：&PML4[0] = BootInfo->hhdm_offset (偏移 16) + BootInfo->pml4_phys (偏移 24) */
    movq 16(%rdi), %rax
    addq 24(%rdi), %rax
    movq $0, (%rax)
    movq %cr3, %rax
    movq %rax, %cr3

    andq $-16, %rsp
    xorq %rbp, %rbp
    call kernel_main

.Lentry_halt:
    cli
    hlt
    jmp .Lentry_halt
    .size _start, .-_start

    .section .note.GNU-stack,"",@progbits

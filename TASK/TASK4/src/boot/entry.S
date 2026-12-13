/*
 * SimpleOS 最小内核 64 位高半区汇编入口（_start）
 * 由自研 Stage 2 Bootloader 在 64 位长模式下通过高半区栈跳入，RDI = 高半区 SimpleosBootInfo*。
 * 职责：
 *   1. 清零内核 .bss 段（先暂存 BootInfo*，避免覆盖交接指针）；
 *   2. 保存 BootInfo* 到全局指针 simpleos_boot_info；
 *   3. 拆除 Stage 2 留下的低半区临时恒等映射 PML4[0] 并重载 CR3 刷新 TLB；
 *   4. 按 System V AMD64 ABI 对齐栈后调用 kernel_main()。
 */
    .text
    .global _start
    .type _start, @function
_start:
    movq %rdi, %rbx

    /* 显式清零 [__bss_start, __bss_end)，确保未初始化静态数据处于确定零态。 */
    cld
    leaq __bss_start(%rip), %rdi
    leaq __bss_end(%rip), %rcx
    cmpq %rdi, %rcx
    jbe .Lbss_done
    subq %rdi, %rcx
    xorl %eax, %eax
    rep stosb
.Lbss_done:

    movq %rbx, simpleos_boot_info(%rip)

    /* 清零 PML4[0]：&PML4[0] = BootInfo->hhdm_offset (偏移 16) + BootInfo->pml4_phys (偏移 24) */
    movq 16(%rbx), %rax
    addq 24(%rbx), %rax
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

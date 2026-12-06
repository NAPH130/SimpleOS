#include <arch/x86_64/vectors.h>

    .text
    .macro trap_entry entry, vector, has_error_code=0
    .global \entry
    .type \entry, @function
\entry:
    # CPU 已经保存返回现场。部分异常还自带错误码。
    # 这里补齐缺失的错误码，再压入向量号，让所有入口共用 TrapFrame 布局。
    .if \has_error_code == 0
    pushq $0
    .endif
    pushq $\vector
    jmp .Ltrap_common
    .size \entry, .-\entry
    .endm

#define CPU_EXCEPTION(vector, error, name) trap_entry x86_64_exception_ ## vector, vector, error
#include <arch/x86_64/exception_vectors.inc>
#undef CPU_EXCEPTION
    # 8259A PIC 重映射后的 16 路硬件 IRQ（向量 32–47），均无硬件错误码。
    trap_entry x86_64_irq_0,  X86_64_VECTOR_IRQ_BASE + 0
    trap_entry x86_64_irq_1,  X86_64_VECTOR_IRQ_BASE + 1
    trap_entry x86_64_irq_2,  X86_64_VECTOR_IRQ_BASE + 2
    trap_entry x86_64_irq_3,  X86_64_VECTOR_IRQ_BASE + 3
    trap_entry x86_64_irq_4,  X86_64_VECTOR_IRQ_BASE + 4
    trap_entry x86_64_irq_5,  X86_64_VECTOR_IRQ_BASE + 5
    trap_entry x86_64_irq_6,  X86_64_VECTOR_IRQ_BASE + 6
    trap_entry x86_64_irq_7,  X86_64_VECTOR_IRQ_BASE + 7
    trap_entry x86_64_irq_8,  X86_64_VECTOR_IRQ_BASE + 8
    trap_entry x86_64_irq_9,  X86_64_VECTOR_IRQ_BASE + 9
    trap_entry x86_64_irq_10, X86_64_VECTOR_IRQ_BASE + 10
    trap_entry x86_64_irq_11, X86_64_VECTOR_IRQ_BASE + 11
    trap_entry x86_64_irq_12, X86_64_VECTOR_IRQ_BASE + 12
    trap_entry x86_64_irq_13, X86_64_VECTOR_IRQ_BASE + 13
    trap_entry x86_64_irq_14, X86_64_VECTOR_IRQ_BASE + 14
    trap_entry x86_64_irq_15, X86_64_VECTOR_IRQ_BASE + 15
    # INT 0x80 不带硬件错误码，和无错误码异常共用同一份现场布局。
    trap_entry x86_64_syscall_entry, X86_64_VECTOR_SYSCALL

.Ltrap_common:
    # C++ 处理代码可能使用这些寄存器。先保存原值，返回时按反序恢复。
    pushq %rax
    pushq %rcx
    pushq %rdx
    pushq %rbx
    pushq %rbp
    pushq %rsi
    pushq %rdi
    pushq %r8
    pushq %r9
    pushq %r10
    pushq %r11
    pushq %r12
    pushq %r13
    pushq %r14
    pushq %r15

    # System V AMD64 用 rdi 传递第一个参数，这里传入当前 TrapFrame 的地址。
    # rbx 由被调用函数保留，用它记住栈帧位置，便于撤销下面的栈对齐。
    movq %rsp, %rdi
    movq %rsp, %rbx
    # 按调用约定在 call 前对齐到 16 字节，并清除方向标志 DF。
    andq $-16, %rsp
    cld
    call trap_dispatch
    # C++ 可以改写现场中的寄存器槽，例如 RAX 中的系统调用结果。
    movq %rbx, %rsp

    popq %r15
    popq %r14
    popq %r13
    popq %r12
    popq %r11
    popq %r10
    popq %r9
    popq %r8
    popq %rdi
    popq %rsi
    popq %rbp
    popq %rbx
    popq %rdx
    popq %rcx
    popq %rax

    # 向量号和错误码各占 8 字节。跳过它们后，栈顶就是 CPU 保存的 RIP。
    # iretq 从栈上恢复 RIP 和其余返回现场，回到原来的执行流。
    addq $16, %rsp
    iretq

    .section .note.GNU-stack,"",@progbits

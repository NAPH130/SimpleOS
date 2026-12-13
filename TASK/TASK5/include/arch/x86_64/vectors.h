#pragma once

// 汇编入口、IDT 和 C++ 分发共用的向量号。
#define X86_64_VECTOR_BREAKPOINT 3
#define X86_64_VECTOR_INVALID_OPCODE 6
#define X86_64_VECTOR_DOUBLE_FAULT 8
#define X86_64_VECTOR_GENERAL_PROTECTION 13
#define X86_64_VECTOR_PAGE_FAULT 14

// 8259A PIC 重映射后的硬件 IRQ 向量区间（32–47），避开 0–31 号 CPU 异常。
#define X86_64_VECTOR_IRQ_BASE 32
#define X86_64_IRQ_COUNT 16
#define X86_64_VECTOR_IRQ_TIMER 32

// SimpleOS 约定的系统调用入口，向量号与 CPU 异常及硬件 IRQ 范围分开。
#define X86_64_VECTOR_SYSCALL 0x80

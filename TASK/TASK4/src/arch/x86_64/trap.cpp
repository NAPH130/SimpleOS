#include <arch/x86_64/cpu.hpp>
#include <arch/x86_64/gdt.hpp>
#include <arch/x86_64/trap.hpp>
#include <arch/x86_64/vectors.h>
#include <drivers/pic.hpp>
#include <drivers/pit.hpp>
#include <kernel/console.hpp>
#include <kernel/syscall.hpp>
#include <task/process.hpp>
#include <stddef.h>

namespace x86_64 {

// 汇编直接在栈上构造现场，在编译期核对 C++ 看到的关键字段偏移。
static_assert(offsetof(TrapFrame, vector) == 120);
static_assert(offsetof(TrapFrame, error_code) == 128);
static_assert(offsetof(TrapFrame, rip) == 136);
static_assert(sizeof(TrapFrame) == 176);

namespace {

constexpr const char* exception_names[] = {
#define CPU_EXCEPTION(vector, error, name) name,
#include <arch/x86_64/exception_vectors.inc>
#undef CPU_EXCEPTION
};
static_assert(sizeof(exception_names) / sizeof(exception_names[0]) == 32);

[[noreturn]] void handle_fault(const TrapFrame& frame) {
    const auto vector = static_cast<unsigned>(frame.vector);
    const auto error = static_cast<unsigned>(frame.error_code);
    void* const rip = reinterpret_cast<void*>(frame.rip);
    const char* name = exception_names[vector];
    uintptr_t fault_address = 0;

    if (vector == X86_64_VECTOR_PAGE_FAULT) {
        // RIP 定位出错的指令，CR2 记录它试图访问的地址。
        asm volatile("mov %%cr2, %0" : "=r"(fault_address));
        if ((frame.cs & 3) == 3 && task::has_current_process()) {
            kprintf_log(LogLevel::ERROR, "User page fault at %p. Terminating process.\n",
                        reinterpret_cast<void*>(fault_address));
            task::exit_current(task::page_fault_status);
        }
    } else if ((frame.cs & 3) == 3 && task::has_current_process()) {
        // 受管用户进程触发的非法指令、越权特权指令、除零等致命异常仅终止当前进程。
        kprintf_log(LogLevel::ERROR, "User fault %s (vector %u), error=0x%x, RIP=%p. Terminating process.\n",
                    name, vector, error, rip);
        task::exit_current(task::exception_exit_status(vector));
    }

    if ((frame.cs & 3) == 3) {
        kprintf_log(LogLevel::DEBUG, "Ring 3 trap: CS=0x%x, SS=0x%x, RSP=%p, on RSP0 stack=%s.\n",
                    static_cast<unsigned>(frame.cs), static_cast<unsigned>(frame.ss),
                    reinterpret_cast<void*>(frame.rsp),
                    on_ring0_entry_stack(&frame, sizeof(frame)) ? "yes" : "no");
    }

    if (vector == X86_64_VECTOR_PAGE_FAULT) {
        kprintf_log(LogLevel::ERROR, "%s (vector %u), error=0x%x, RIP=%p, CR2=%p. Halting CPU.\n",
                    name, vector, error, rip, reinterpret_cast<void*>(fault_address));
    } else if (vector == X86_64_VECTOR_INVALID_OPCODE) {
        kprintf_log(LogLevel::ERROR, "%s (vector %u), RIP=%p. Halting CPU.\n", name, vector, rip);
    } else {
        kprintf_log(LogLevel::ERROR, "%s (vector %u), error=0x%x, RIP=%p. Halting CPU.\n",
                    name, vector, error, rip);
    }
    halt();
}

uint64_t handled_breakpoints = 0;
bool log_breakpoints = false;

void handle_irq(uint8_t irq) {
    // 若时钟处理触发抢占切换，切换后的任务会恢复 IF=1；因此须先向 PIC 发送 EOI。
    drivers::pic::send_eoi(irq);
    if (irq == 0) {
        drivers::pit::on_irq();
    }
}

}

uint64_t breakpoint_count() {
    return handled_breakpoints;
}

void set_breakpoint_debug_log(bool enabled) {
    log_breakpoints = enabled;
}

extern "C" void trap_dispatch(TrapFrame* frame) {
    if (frame->vector >= X86_64_VECTOR_IRQ_BASE
        && frame->vector < X86_64_VECTOR_IRQ_BASE + X86_64_IRQ_COUNT) {
        handle_irq(static_cast<uint8_t>(frame->vector - X86_64_VECTOR_IRQ_BASE));
        return;
    }

    switch (frame->vector) {
        case X86_64_VECTOR_SYSCALL:
            kernel::syscall::dispatch(*frame);
            return;
        case X86_64_VECTOR_BREAKPOINT:
            ++handled_breakpoints;
            if (log_breakpoints) {
                kprintf_log(LogLevel::DEBUG, "breakpoint handled\n");
            }
            return;
        case X86_64_VECTOR_DOUBLE_FAULT:
            kprintf_log(LogLevel::ERROR, "#DF Double fault (vector 8), error=0x%x, IST=%s. Halting CPU.\n",
                        static_cast<unsigned>(frame->error_code),
                        on_double_fault_stack(frame) ? "yes" : "no");
            halt();
        default:
            if (frame->vector < sizeof(exception_names) / sizeof(exception_names[0])) {
                handle_fault(*frame);
            }
            kprintf_log(LogLevel::ERROR, "Unhandled trap vector %u\n", static_cast<unsigned>(frame->vector));
            break;
    }
    halt();
}

}

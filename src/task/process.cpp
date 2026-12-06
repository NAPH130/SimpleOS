#include <arch/x86_64/context.hpp>
#include <arch/x86_64/cpu.hpp>
#include <arch/x86_64/paging.hpp>
#include <drivers/pic.hpp>
#include <kernel/console.hpp>
#include <kernel/ipc.hpp>
#include <mm/address_space.hpp>
#include <mm/memory.hpp>
#include <task/process.hpp>
#include <task/scheduler.hpp>
#include <new>

namespace task {
namespace {

struct ProcessRun {
    mm::AddressSpace& space;
    uintptr_t previous_cr3;
    x86_64::UserReturnContext context;
};

// 单进程顺序运行记录（由 run_process 持有）；多任务模式下由 scheduler 管理当前进程。
ProcessRun* current_run = nullptr;
uint32_t next_pid = 1;

// 新任务首次通过 switch_to 切入时先落到此函数。
// 此时已处于该任务独立的内核栈和页表下，且 TSS.RSP0 已指向其内核栈顶。
extern "C" [[noreturn]] void task_trampoline() {
    Process* process = scheduled_current();
    if (process == nullptr) {
        kprintf_log(LogLevel::ERROR, "Task trampoline entered without an active process.\n");
        x86_64::halt();
    }

    if (process->kernel_entry != nullptr) {
        if (drivers::pic::is_initialized()) {
            x86_64::enable_interrupts();
        }
        process->kernel_entry(process->kernel_arg);
        exit_current(0);
    }

    uint64_t rflags = x86_64::rflags_reserved1;
    if (drivers::pic::is_initialized()) {
        rflags |= x86_64::rflags_interrupt_enable;
    }
    x86_64::enter_user_mode_with_flags(process->entry, process->user_stack_top, rflags);
}

void initialize_task_stack(Process& process) {
    // 伪造与 switch_to 弹栈顺序一致的初始内核栈：
    // [top - 8]  = 0（占位返回地址，使进入 C++ task_trampoline 时 RSP 满足 8 mod 16）
    // [top - 16] = task_trampoline（由 switch_to 末尾的 ret 弹出）
    // [top - 64 .. top - 24] = r15, r14, r13, r12, rbp, rbx（初值全 0）
    auto* top = reinterpret_cast<uint64_t*>(process.kernel_stack_top);
    top[-1] = 0;
    top[-2] = reinterpret_cast<uintptr_t>(&task_trampoline);
    for (int offset = 3; offset <= 8; ++offset) {
        top[-offset] = 0;
    }
    process.context.rsp = reinterpret_cast<uintptr_t>(top - 8);
}

void free_kernel_stack(Process& process) {
    if (process.kernel_stack_frame == 0) {
        return;
    }
    const uintptr_t base = process.kernel_stack_frame;
    const size_t count = process.stack_page_count;
    process.kernel_stack_frame = 0;
    process.stack_page_count = 0;
    process.kernel_stack_top = 0;
    for (size_t index = 0; index < count; ++index) {
        if (!mm::free_frame(base + index * x86_64::paging::page_size)) {
            kprintf_log(LogLevel::ERROR, "Cannot release a process kernel stack frame.\n");
            x86_64::halt();
        }
    }
}

Process* allocate_process_with_stack(const char* name) {
    uintptr_t stack_frame = 0;
    if (!mm::allocate_contiguous_frames(kernel_stack_pages, stack_frame)) {
        return nullptr;
    }
    void* storage = mm::kmalloc(sizeof(Process));
    if (storage == nullptr) {
        for (size_t index = 0; index < kernel_stack_pages; ++index) {
            (void)mm::free_frame(stack_frame + index * x86_64::paging::page_size);
        }
        return nullptr;
    }

    auto* process = ::new (storage) Process{};
    process->pid = next_pid++;
    process->name = name;
    process->kernel_stack_frame = stack_frame;
    process->stack_page_count = kernel_stack_pages;
    process->kernel_stack_top = reinterpret_cast<uintptr_t>(mm::physical_to_virtual(stack_frame))
        + kernel_stack_pages * x86_64::paging::page_size;
    initialize_task_stack(*process);
    return process;
}

}

Process* create_user_process(const char* name, mm::AddressSpace&& address_space,
                             uintptr_t entry, uintptr_t user_stack_top) {
    if (!address_space.owns_page_table()) {
        return nullptr;
    }
    Process* process = allocate_process_with_stack(name);
    if (process == nullptr) {
        return nullptr;
    }
    process->address_space = static_cast<mm::AddressSpace&&>(address_space);
    process->entry = entry;
    process->user_stack_top = user_stack_top;
    return process;
}

Process* create_kernel_thread(const char* name, KernelThreadEntry entry, void* argument) {
    if (entry == nullptr) {
        return nullptr;
    }
    Process* process = allocate_process_with_stack(name);
    if (process == nullptr) {
        return nullptr;
    }
    process->kernel_entry = entry;
    process->kernel_arg = argument;
    return process;
}

void reclaim_process_resources(Process& process) {
    kernel::ipc::cleanup_process(process);
    if (!process.address_space.destroy()) {
        kprintf_log(LogLevel::ERROR, "Cannot destroy scheduled process address space.\n");
        x86_64::halt();
    }
    free_kernel_stack(process);
}

bool destroy_process(Process* process) {
    if (process == nullptr) {
        return true;
    }
    if (process->state == ProcessState::running || process->state == ProcessState::ready
        || process->state == ProcessState::blocked) {
        return false;
    }
    reclaim_process_resources(*process);
    process->~Process();
    mm::kfree(process);
    return true;
}

Process* current_process() {
    return scheduled_current();
}

bool has_current_process() {
    return scheduled_current() != nullptr || current_run != nullptr;
}

uint32_t current_pid() {
    Process* current = scheduled_current();
    return current != nullptr ? current->pid : 0;
}

mm::AddressSpace* current_address_space() {
    Process* current = scheduled_current();
    if (current != nullptr) {
        return current->address_space.owns_page_table() ? &current->address_space : nullptr;
    }
    return current_run == nullptr ? nullptr : &current_run->space;
}

bool run_process(mm::AddressSpace& space, uintptr_t entry, uintptr_t stack_top, int& status) {
    if (current_run != nullptr || scheduled_current() != nullptr || !space.owns_page_table()
        || space.page_table_root() == x86_64::paging::current_page_table_root()) {
        return false;
    }

    ProcessRun run{space, x86_64::paging::read_cr3(), {}};
    current_run = &run;
    x86_64::paging::write_cr3(space.page_table_root());
    const int result = x86_64::run_user_mode(run.context, entry, stack_top);

    // sys_exit 和用户缺页都回到内核栈。切离进程页表之后才能归还页表根。
    x86_64::paging::write_cr3(run.previous_cr3);
    current_run = nullptr;
    if (!space.destroy()) {
        kprintf_log(LogLevel::ERROR, "Cannot destroy process address space.\n");
        x86_64::halt();
    }
    status = result;
    return true;
}

[[noreturn]] void exit_current(int status) {
    if (scheduled_current() != nullptr) {
        exit_scheduled_current(status);
    }
    if (current_run != nullptr) {
        x86_64::exit_user_mode(current_run->context, status);
    }
    // 仅通过 enter_user_mode 启动的诊断没有保存内核调用现场。
    kprintf_log(LogLevel::INFO, "User program exited with status %d. Halting CPU.\n", status);
    x86_64::halt();
}

}

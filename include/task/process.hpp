#pragma once

#include <arch/x86_64/context.hpp>
#include <mm/address_space.hpp>
#include <stddef.h>
#include <stdint.h>

namespace task {

inline constexpr int page_fault_status = -14;
inline constexpr int divide_error_status = -100;
inline constexpr size_t kernel_stack_pages = 4; // 每个受管任务独立 16 KiB 内核栈。

// 将 CPU 异常向量号转换为非零负退出状态；向量 0（#DE）映射到独立负码避免与正常退出 0 混淆。
constexpr int exception_exit_status(unsigned vector) {
    return vector == 0 ? divide_error_status : -static_cast<int>(vector);
}

enum class ProcessState {
    created,
    ready,
    running,
    blocked,
    exited,
};

using KernelThreadEntry = void (*)(void* argument);

// 进程控制块（PCB）：同时承载用户进程与内核线程的独立内核栈、页表及调度记账。
struct Process {
    uint32_t pid = 0;
    const char* name = nullptr;
    ProcessState state = ProcessState::created;
    int exit_status = 0;

    // 调度策略状态（RR 使用 slice_remaining；MLFQ 额外使用 priority_level 与 level_ticks_used）。
    uint8_t priority_level = 0;
    uint32_t level_ticks_used = 0;
    uint32_t slice_remaining = 0;
    uint64_t total_ticks = 0;
    uint64_t schedule_count = 0;
    uint32_t demotion_count = 0;

    mm::AddressSpace address_space{};
    uintptr_t entry = 0;
    uintptr_t user_stack_top = 0;
    KernelThreadEntry kernel_entry = nullptr;
    void* kernel_arg = nullptr;

    uintptr_t kernel_stack_frame = 0;
    size_t stack_page_count = 0;
    uintptr_t kernel_stack_top = 0;
    x86_64::TaskContext context{};

    Process* next_ready = nullptr;
    Process* next_waiter = nullptr;
    uint8_t ipc_sem_refs[16]{}; // 当前进程持有的用户态内核信号量引用计数，退出时自动清理。
};

// 创建用户进程控制块，接管已装载好的独立 AddressSpace，并为其分配独立内核栈与初始上下文。
// 创建失败时返回 nullptr，address_space 保持原状。
[[nodiscard]] Process* create_user_process(const char* name, mm::AddressSpace&& address_space,
                                           uintptr_t entry, uintptr_t user_stack_top);

// 创建内核线程控制块，共享内核页表并分配独立内核栈。失败返回 nullptr。
[[nodiscard]] Process* create_kernel_thread(const char* name, KernelThreadEntry entry,
                                            void* argument = nullptr);

// 回收进程控制块本身；若仍持有内核栈或页表（例如尚未运行即销毁）会一并释放。
// 不可销毁正在运行或位于就绪队列中的进程。
[[nodiscard]] bool destroy_process(Process* process);

// 释放已退出进程的用户地址空间与独立内核栈，保留 PCB 中的退出状态与统计字段供调用者读取。
void reclaim_process_resources(Process& process);

// 顺序运行单个已装载的用户程序（供早期系统调用单进程自检复用）。退出后回收其自有页表及映射。
[[nodiscard]] bool run_process(mm::AddressSpace& space, uintptr_t entry, uintptr_t stack_top,
                               int& status);

// 返回当前正在运行的进程或单进程运行记录。
Process* current_process();
bool has_current_process();
uint32_t current_pid();

// 仅在用户进程运行期间返回它的地址空间，供系统调用和异常处理使用。
mm::AddressSpace* current_address_space();

// 结束当前用户进程或内核线程并把退出状态交给内核/调度器。直接进入用户态的诊断会停机。
[[noreturn]] void exit_current(int status);

}

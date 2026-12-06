#pragma once

#include <stddef.h>
#include <stdint.h>

namespace mm {
class AddressSpace;
}

namespace task {
struct Process;
}

namespace kernel::ipc {

inline constexpr size_t max_semaphores = 16;
inline constexpr size_t max_shm_segments = 16;
inline constexpr uint32_t invalid_shm_slot = 0xffffffffu;

// 跨进程信号量：按非零 key 打开或创建内核 Semaphore，并登记到当前进程引用表。
[[nodiscard]] intptr_t sem_open(task::Process& proc, uint32_t key, uint32_t initial_count);
[[nodiscard]] intptr_t sem_wait(task::Process& proc, intptr_t sem_id);
[[nodiscard]] intptr_t sem_signal(task::Process& proc, intptr_t sem_id);
[[nodiscard]] intptr_t sem_close(task::Process& proc, intptr_t sem_id);

// 跨进程共享内存：按非零 key 分配或复用同一张 4 KiB 物理页帧并映射到 space。
[[nodiscard]] intptr_t shm_open(mm::AddressSpace& space, uint32_t key, uintptr_t& vaddr);

// 由 AddressSpace 在解除共享区间映射（主动释放或进程退出/崩溃销毁）时调用；
// 引用计数归零时自动将共享物理页帧归还页帧位图。
void shm_release_slot(uint32_t slot_id);

// 进程退出或异常终止时自动清理其持有的全部用户态信号量引用。
void cleanup_process(task::Process& proc);

}

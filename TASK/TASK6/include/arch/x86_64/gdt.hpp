#pragma once

#include <stddef.h>
#include <stdint.h>

namespace x86_64 {

// 安装并启用内核段、用户段和 TSS。初始化 IDT 前必须先准备其引用的代码段。
void initialize_segments();
// 更新 TSS.RSP0，供下一次从 Ring 3 进入 Ring 0 时切换至当前任务的内核栈。
void set_ring0_stack(uintptr_t stack_top);
// 返回启动期预留的默认 Ring 0 入口栈顶，用于恢复无受管任务时的 RSP0。
uintptr_t default_ring0_stack_top();
// 检查现场起点是否位于 #DF 专用的 IST 栈内。
bool on_double_fault_stack(const void* address);
// 检查从 address 开始的整段现场是否位于 RSP0 对应的入口栈内。
bool on_ring0_entry_stack(const void* address, size_t size);

}

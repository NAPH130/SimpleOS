#pragma once

#include <stddef.h>
#include <stdint.h>

namespace user {

// 将 size 个字节写入串口终端，返回实际写入字节数或负错误码。当前终端的 fd 为 1。
[[nodiscard]] intptr_t sys_write(int fd, const void* buffer, size_t size);

// 结束当前用户程序，将退出状态交给内核。
[[noreturn]] void sys_exit(int status);

// 申请页对齐的可读写空间，失败返回 nullptr。sys_free 成功返回 0，失败返回负错误码。
[[nodiscard]] void* sys_alloc(size_t bytes);
[[nodiscard]] intptr_t sys_free(void* address);

// 通过系统调用主动让出 CPU，等待调度器再次调度恢复执行。
void sys_yield();

// 查询当前进程 PID；未在受管进程上下文中运行返回 0。
[[nodiscard]] uint32_t sys_get_pid();

// 查询自定时器初始化以来的全局时钟滴答数。
[[nodiscard]] uint64_t sys_get_ticks();

}

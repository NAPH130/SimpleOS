#pragma once

#include <stdint.h>

namespace abi::syscall {

// int 0x80 使用 RAX 传调用号和返回值，RDI、RSI、RDX 传前三个参数。
inline constexpr uint64_t write = 1;
inline constexpr uint64_t exit = 2;
inline constexpr uint64_t allocate = 3;
inline constexpr uint64_t release = 4;
inline constexpr uint64_t yield = 5;
inline constexpr uint64_t get_pid = 6;
inline constexpr uint64_t get_ticks = 7;
inline constexpr uint64_t sem_open = 8;
inline constexpr uint64_t sem_wait = 9;
inline constexpr uint64_t sem_signal = 10;
inline constexpr uint64_t sem_close = 11;
inline constexpr uint64_t shm_open = 12;
inline constexpr uint64_t read = 13;
inline constexpr int stdin_fd = 0;   // 标准输入（PS/2 键盘 / 串口终端）。
inline constexpr int console_fd = 1; // 标准输出，对应串口与图形终端。

// 返回值使用有符号整数。负值是内核和用户程序共同解释的错误码。
inline constexpr intptr_t permission_denied = -1;
inline constexpr intptr_t bad_file_descriptor = -9;
inline constexpr intptr_t out_of_memory = -12;
inline constexpr intptr_t bad_address = -14;
inline constexpr intptr_t invalid_argument = -22;
inline constexpr intptr_t not_implemented = -38;

}

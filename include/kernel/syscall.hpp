#pragma once

#include <arch/x86_64/trap.hpp>

namespace kernel::syscall {

// 从用户态现场读取请求和参数，成功返回时把结果写回 RAX。
void dispatch(x86_64::TrapFrame& frame);

// 向标准输入缓冲投递字符（供 GUI Shell 在执行用户态进程期间转发按键）或清空缓冲。
void push_stdin_char(char ch);
void clear_stdin();

}

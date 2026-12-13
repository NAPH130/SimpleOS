#pragma once

#include <arch/x86_64/trap.hpp>

namespace kernel::syscall {

// 从用户态现场读取请求和参数，成功返回时把结果写回 RAX。
void dispatch(x86_64::TrapFrame& frame);

}

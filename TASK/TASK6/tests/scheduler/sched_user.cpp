#include <abi/syscall.hpp>
#include <arch/x86_64/paging.hpp>
#include <user/syscall.hpp>
#include <stdint.h>

namespace {

constexpr int fd = abi::syscall::console_fd;

void write_str(const char* text, size_t size) {
    if (user::sys_write(fd, text, size) != static_cast<intptr_t>(size)) {
        user::sys_exit(99);
    }
}

void spin_ticks(uint64_t target_changes) {
    uint64_t last = user::sys_get_ticks();
    uint64_t changes = 0;
    while (changes < target_changes) {
        const uint64_t now = user::sys_get_ticks();
        if (now != last) {
            last = now;
            ++changes;
        }
    }
}

}

// 多个调度自检进程复用同一份位置无关代码，通过各自栈页基址处的标记区分角色。
extern "C" [[noreturn, gnu::section(".text.entry")]] void sched_user_main() {
    constexpr uintptr_t page_size = x86_64::paging::page_size;
    uintptr_t rsp;
    asm volatile("mov %%rsp, %0" : "=r"(rsp));
    const uint64_t role = *reinterpret_cast<const volatile uint64_t*>(rsp & ~(page_size - 1));

    if (user::sys_get_pid() == 0) {
        user::sys_exit(98);
    }

    switch (role) {
        case 0x11: // 协作式任务 A
            write_str("A1\r\n", 4);
            user::sys_yield();
            write_str("A2\r\n", 4);
            user::sys_yield();
            write_str("A3\r\n", 4);
            user::sys_exit(11);
        case 0x12: // 协作式任务 B
            write_str("B1\r\n", 4);
            user::sys_yield();
            write_str("B2\r\n", 4);
            user::sys_yield();
            write_str("B3\r\n", 4);
            user::sys_exit(12);
        case 0x13: // 触发 #UD 的非法指令任务
            write_str("C_UD\r\n", 6);
            asm volatile("ud2" ::: "memory");
            user::sys_exit(97);
        case 0x14: // Ring 3 执行特权指令 cli 触发 #GP
            write_str("D_GP\r\n", 6);
            asm volatile("cli" ::: "memory");
            user::sys_exit(96);
        case 0x21: // 抢占式 RR 纯计算任务 1（不调用 sys_yield）
            spin_ticks(8);
            user::sys_exit(21);
        case 0x22: // 抢占式 RR 纯计算任务 2（不调用 sys_yield）
            spin_ticks(8);
            user::sys_exit(22);
        case 0x31: // MLFQ 长计算任务 1（不调用 sys_yield）
            spin_ticks(12);
            user::sys_exit(31);
        case 0x32: // MLFQ 长计算任务 2（不调用 sys_yield）
            spin_ticks(12);
            user::sys_exit(32);
        case 0x33: // MLFQ 短交互任务（在最高优先级队列快速完成）
            user::sys_yield();
            user::sys_exit(33);
        default:
            user::sys_exit(95);
    }
}

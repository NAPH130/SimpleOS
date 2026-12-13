#include "elf_io.hpp"
#include <stdint.h>
#include <user/syscall.hpp>

namespace {

constexpr uint32_t bank_ipc_key = 1;
constexpr uint64_t rounds_per_proc = 40;
constexpr uint64_t deposit_amount = 10;

struct SharedBank {
    volatile uint64_t ops;
    volatile uint64_t balance;
};

}

extern "C" [[noreturn, gnu::section(".text.entry")]] void _start() {
    const uint32_t pid = user::sys_get_pid();
    elf_io::LineBuilder out{};

    auto* bank = static_cast<SharedBank*>(user::sys_shm_open(bank_ipc_key));
    if (bank == nullptr) {
        user::sys_exit(1);
    }
    const intptr_t sem = user::sys_sem_open(bank_ipc_key, 1);
    if (sem < 0) {
        user::sys_exit(2);
    }

    volatile uint64_t spin = 0;
    for (uint64_t r = 0; r < rounds_per_proc; ++r) {
        if (user::sys_sem_wait(sem) != 0) {
            user::sys_exit(3);
        }
        const uint64_t cur_ops = bank->ops;
        const uint64_t cur_bal = bank->balance;
        // 持锁期间执行少量计算并主动让权，使并发进程在同一优先级下真实碰撞并触发阻塞与唤醒。
        for (uint32_t k = 0; k < 25000; ++k) {
            spin = spin + k;
        }
        user::sys_yield();
        bank->ops = cur_ops + 1;
        bank->balance = cur_bal + deposit_amount;
        if (user::sys_sem_signal(sem) != 0) {
            user::sys_exit(4);
        }
    }

    if (user::sys_sem_wait(sem) != 0) {
        user::sys_exit(5);
    }
    const uint64_t final_ops = bank->ops;
    const uint64_t final_bal = bank->balance;
    if (user::sys_sem_signal(sem) != 0) {
        user::sys_exit(6);
    }

    out.put_str("[SYNC    pid=");
    out.put_uint(pid);
    out.put_str("] shm=");
    out.put_hex(reinterpret_cast<uintptr_t>(bank));
    out.put_str(" sem=");
    out.put_uint(static_cast<uint64_t>(sem));
    out.put_str(" ops=");
    out.put_uint(final_ops);
    out.put_str(" balance=");
    out.put_uint(final_bal);
    out.flush_line();

    if (user::sys_sem_close(sem) != 0 || user::sys_free(bank) != 0) {
        user::sys_exit(7);
    }
    user::sys_exit(0);
}

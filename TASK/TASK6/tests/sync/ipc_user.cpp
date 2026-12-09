#include <abi/syscall.hpp>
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

// 多个 Ring 3 用户进程共享同一物理内存页，并通过内核信号量实现银行存取款并发同步。
extern "C" [[noreturn, gnu::section(".text.entry")]] void ipc_user_main() {
    auto* bank = static_cast<SharedBank*>(user::sys_shm_open(bank_ipc_key));
    if (bank == nullptr) {
        user::sys_exit(1);
    }
    const intptr_t sem = user::sys_sem_open(bank_ipc_key, 1);
    if (sem < 0) {
        user::sys_exit(2);
    }

    for (uint64_t r = 0; r < rounds_per_proc; ++r) {
        if (user::sys_sem_wait(sem) != 0) {
            user::sys_exit(3);
        }
        const uint64_t cur_ops = bank->ops;
        const uint64_t cur_bal = bank->balance;
        // 持锁期间主动让出 CPU，迫使另一个 Ring 3 进程阻塞等待并由信号量唤醒。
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

    if (final_ops == 80 && final_bal == 800) {
        static constexpr char msg[] = "[IPC SYNC] final ops=80 balance=800\r\n";
        (void)user::sys_write(abi::syscall::console_fd, msg, sizeof(msg) - 1);
    }

    if (user::sys_sem_close(sem) != 0 || user::sys_free(bank) != 0) {
        user::sys_exit(7);
    }
    user::sys_exit(0);
}

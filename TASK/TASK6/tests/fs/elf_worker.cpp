#include <abi/syscall.hpp>
#include <user/syscall.hpp>
#include <stdint.h>

namespace {

volatile uint64_t worker_seed = 0x55aa55aa11223344ull;
volatile uint64_t worker_bss[8];

}

extern "C" [[noreturn, gnu::section(".text.entry")]] void _start() {
    if (worker_seed != 0x55aa55aa11223344ull) {
        user::sys_exit(1);
    }
    for (size_t i = 0; i < 8; ++i) {
        if (worker_bss[i] != 0) {
            user::sys_exit(2);
        }
        worker_bss[i] = 100 + i;
    }

    constexpr char msg[] = "ELF worker from FAT32\r\n";
    if (user::sys_write(abi::syscall::console_fd, msg, sizeof(msg) - 1) != sizeof(msg) - 1) {
        user::sys_exit(3);
    }
    user::sys_yield();
    user::sys_exit(88);
}

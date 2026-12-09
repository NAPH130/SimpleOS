#include <abi/syscall.hpp>
#include <user/syscall.hpp>
#include <stdint.h>

namespace {

// 验证 ELF64 .data 初值装载与 .bss 自动清零。
volatile uint64_t data_magic = 0x123456789abcdef0ull;
volatile uint64_t bss_values[16];

}

extern "C" [[noreturn, gnu::section(".text.entry")]] void _start() {
    if (data_magic != 0x123456789abcdef0ull) {
        user::sys_exit(1);
    }
    for (size_t i = 0; i < 16; ++i) {
        if (bss_values[i] != 0) {
            user::sys_exit(2);
        }
        bss_values[i] = i + 1;
    }
    data_magic = 0xfeedfacecafebeefull;

    constexpr char msg[] = "ELF hello from FAT32\r\n";
    if (user::sys_write(abi::syscall::console_fd, msg, sizeof(msg) - 1) != sizeof(msg) - 1) {
        user::sys_exit(3);
    }
    user::sys_yield();

    auto* heap_mem = static_cast<volatile char*>(user::sys_alloc(4096));
    if (heap_mem == nullptr) {
        user::sys_exit(4);
    }
    heap_mem[0] = 'O';
    heap_mem[4095] = 'K';
    if (user::sys_free(const_cast<char*>(heap_mem)) != 0) {
        user::sys_exit(5);
    }
    user::sys_exit(77);
}

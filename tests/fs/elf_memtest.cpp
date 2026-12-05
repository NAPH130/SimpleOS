#include "elf_io.hpp"
#include <stdint.h>
#include <user/syscall.hpp>

namespace {

volatile uint64_t global_tag = 0x2026040812345678ull;

bool fill_and_verify(void* ptr, size_t bytes, uint8_t seed) {
    auto* p = static_cast<volatile uint8_t*>(ptr);
    for (size_t i = 0; i < bytes; ++i) {
        p[i] = static_cast<uint8_t>(seed + (i & 0xffu) + ((i >> 12) * 17u));
    }
    for (size_t i = 0; i < bytes; ++i) {
        const uint8_t expected = static_cast<uint8_t>(seed + (i & 0xffu) + ((i >> 12) * 17u));
        if (p[i] != expected) {
            return false;
        }
    }
    return true;
}

}

extern "C" [[noreturn, gnu::section(".text.entry")]] void _start() {
    const uint32_t pid = user::sys_get_pid();
    elf_io::LineBuilder out{};

    if (global_tag != 0x2026040812345678ull) {
        user::sys_exit(1);
    }

    out.put_str("[MEMTEST pid=");
    out.put_uint(pid);
    out.put_str("] start: &global=");
    out.put_hex(reinterpret_cast<uintptr_t>(&global_tag));
    out.flush_line();

    // 1. 连续申请 3 块（1 页 + 2 页 + 3 页 = 24 KiB）并逐字节写入回读校验。
    void* blk1 = user::sys_alloc(4096);
    void* blk2 = user::sys_alloc(8192);
    void* blk3 = user::sys_alloc(12288);
    if (blk1 == nullptr || blk2 == nullptr || blk3 == nullptr) {
        user::sys_exit(2);
    }
    if (!fill_and_verify(blk1, 4096, 0x11)
        || !fill_and_verify(blk2, 8192, 0x33)
        || !fill_and_verify(blk3, 12288, 0x55)) {
        user::sys_exit(3);
    }

    // 2. 释放中间 8 KiB 块后再申请，验证虚拟地址空洞复用，并检测非法二次释放。
    const uintptr_t old_blk2 = reinterpret_cast<uintptr_t>(blk2);
    if (user::sys_free(blk2) != 0) {
        user::sys_exit(4);
    }
    if (user::sys_free(blk2) >= 0) {
        user::sys_exit(5);
    }

    void* reused = user::sys_alloc(8192);
    if (reused == nullptr || reinterpret_cast<uintptr_t>(reused) != old_blk2) {
        user::sys_exit(6);
    }
    if (!fill_and_verify(reused, 8192, 0x77)) {
        user::sys_exit(7);
    }

    // 3. 归还全部用户堆页，确保进程退出后零物理页帧泄漏。
    if (user::sys_free(blk1) != 0 || user::sys_free(reused) != 0 || user::sys_free(blk3) != 0) {
        user::sys_exit(8);
    }

    out.put_str("[MEMTEST pid=");
    out.put_uint(pid);
    out.put_str("] PASS: 6 pages R/W ok, reuse=");
    out.put_hex(old_blk2);
    out.put_str(", double-free rejected");
    out.flush_line();

    user::sys_exit(0);
}

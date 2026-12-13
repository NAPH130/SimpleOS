#include "elf_io.hpp"
#include <stdint.h>
#include <user/syscall.hpp>

namespace {

constexpr size_t step_bytes = 32768; // 每阶段申请/释放 32 KiB（8 页）
constexpr size_t max_blocks = 5;     // 峰值 160 KiB（40 页）
constexpr uint64_t ticks_per_stage = 50; // 100 Hz 下每阶段 0.5 秒，共 10 阶段 ≈ 5 秒

bool touch_and_verify(void* ptr, size_t bytes, uint8_t tag) {
    auto* p = static_cast<volatile uint8_t*>(ptr);
    for (size_t off = 0; off < bytes; off += 4096) {
        p[off] = tag;
        p[off + 4095] = static_cast<uint8_t>(tag ^ 0x5au);
    }
    for (size_t off = 0; off < bytes; off += 4096) {
        if (p[off] != tag || p[off + 4095] != static_cast<uint8_t>(tag ^ 0x5au)) {
            return false;
        }
    }
    return true;
}

}

extern "C" [[noreturn, gnu::section(".text.entry")]] void _start() {
    const uint32_t pid = user::sys_get_pid();
    const uint64_t start_tick = user::sys_get_ticks();
    elf_io::LineBuilder out{};

    out.put_str("[LONGRUN pid=");
    out.put_uint(pid);
    out.put_str("] start (~5s MLFQ + memory wave test)");
    out.flush_line();

    void* blocks[max_blocks]{};
    size_t held = 0;
    volatile uint64_t checksum = 0x20261205u;

    // 共 10 个阶段（每阶段 0.5s）：前 5 阶段阶梯申请内存，后 5 阶段阶梯释放内存，全程持续计算。
    for (uint64_t stage = 1; stage <= 10; ++stage) {
        if (stage <= max_blocks) {
            void* blk = user::sys_alloc(step_bytes);
            if (blk == nullptr || !touch_and_verify(blk, step_bytes, static_cast<uint8_t>(0x20 + stage))) {
                for (size_t j = 0; j < held; ++j) {
                    (void)user::sys_free(blocks[j]);
                }
                user::sys_exit(1);
            }
            blocks[held++] = blk;
        } else if (held > 0) {
            void* blk = blocks[--held];
            blocks[held] = nullptr;
            if (user::sys_free(blk) != 0) {
                user::sys_exit(2);
            }
        }

        const uint64_t deadline = start_tick + stage * ticks_per_stage;
        while (user::sys_get_ticks() < deadline) {
            for (uint32_t i = 0; i < 4000; ++i) {
                checksum = (checksum * 1103515245ull + 12345ull) ^ (stage + i);
            }
        }

        const uint64_t elapsed_ds = (user::sys_get_ticks() - start_tick) / 10;
        out.put_str("[LONGRUN pid=");
        out.put_uint(pid);
        out.put_str("] ");
        out.put_uint(elapsed_ds / 10);
        out.put_str(".");
        out.put_uint(elapsed_ds % 10);
        out.put_str("s  stage=");
        out.put_uint(stage);
        out.put_str("/10  mem=");
        out.put_uint(held * (step_bytes / 1024));
        out.put_str(" KiB");
        out.flush_line();
    }

    out.put_str("[LONGRUN pid=");
    out.put_uint(pid);
    out.put_str("] DONE checksum=");
    out.put_hex(checksum & 0xffffffffull);
    out.flush_line();

    user::sys_exit(0);
}

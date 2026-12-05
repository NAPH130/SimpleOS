#include "elf_io.hpp"
#include <stdint.h>
#include <user/syscall.hpp>

extern "C" [[noreturn, gnu::section(".text.entry")]] void _start() {
    const uint32_t pid = user::sys_get_pid();
    const uint64_t start_tick = user::sys_get_ticks();
    elf_io::LineBuilder out{};

    out.put_str("[CPUHOG  pid=");
    out.put_uint(pid);
    out.put_str("] start tick=");
    out.put_uint(start_tick);
    out.put_str(" (CPU-bound, no sys_yield)");
    out.flush_line();

    // 纯计算占满多个 100 Hz 时钟滴答，触发 PIT 抢占与 MLFQ 优先级降级。
    volatile uint64_t acc = 0x13579bdfu;
    for (uint64_t stage = 1; stage <= 3; ++stage) {
        const uint64_t target_tick = start_tick + stage * 2;
        uint64_t spins = 0;
        while (user::sys_get_ticks() < target_tick) {
            for (uint32_t i = 0; i < 4000; ++i) {
                acc = (acc * 1103515245ull + 12345ull) ^ (i + stage);
            }
            ++spins;
        }
        out.put_str("[CPUHOG  pid=");
        out.put_uint(pid);
        out.put_str("] stage=");
        out.put_uint(stage);
        out.put_str("/3 tick=");
        out.put_uint(user::sys_get_ticks());
        out.put_str(" spins=");
        out.put_uint(spins);
        out.flush_line();
    }

    out.put_str("[CPUHOG  pid=");
    out.put_uint(pid);
    out.put_str("] DONE checksum=");
    out.put_hex(acc & 0xffffffffull);
    out.flush_line();

    user::sys_exit(0);
}

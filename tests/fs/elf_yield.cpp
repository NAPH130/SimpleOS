#include "elf_io.hpp"
#include <stdint.h>
#include <user/syscall.hpp>

extern "C" [[noreturn, gnu::section(".text.entry")]] void _start() {
    const uint32_t pid = user::sys_get_pid();
    elf_io::LineBuilder out{};

    out.put_str("[YIELD   pid=");
    out.put_uint(pid);
    out.put_str("] start tick=");
    out.put_uint(user::sys_get_ticks());
    out.put_str(" (cooperative, yields each step)");
    out.flush_line();

    for (uint32_t step = 1; step <= 4; ++step) {
        out.put_str("[YIELD   pid=");
        out.put_uint(pid);
        out.put_str("] step=");
        out.put_uint(step);
        out.put_str("/4 tick=");
        out.put_uint(user::sys_get_ticks());
        out.flush_line();
        user::sys_yield();
    }

    out.put_str("[YIELD   pid=");
    out.put_uint(pid);
    out.put_str("] DONE");
    out.flush_line();

    user::sys_exit(0);
}

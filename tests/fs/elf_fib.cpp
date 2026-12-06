#include "elf_io.hpp"
#include <abi/syscall.hpp>
#include <stddef.h>
#include <stdint.h>
#include <user/syscall.hpp>

namespace {

constexpr size_t max_line_len = 32;
constexpr uint64_t max_fib_n = 93; // F(93) = 12200160415121876738，为 uint64_t 最大精确项。

void write_raw(const char* text, size_t len) {
    if (len > 0) {
        (void)user::sys_write(abi::syscall::console_fd, text, len);
    }
}

void write_str(const char* text) {
    size_t len = 0;
    while (text[len] != '\0') {
        ++len;
    }
    write_raw(text, len);
}

bool str_eq(const char* a, const char* b) {
    while (*a != '\0' && *b != '\0') {
        if (*a++ != *b++) {
            return false;
        }
    }
    return *a == '\0' && *b == '\0';
}

size_t read_line(char (&buf)[max_line_len]) {
    size_t len = 0;
    for (;;) {
        char ch = 0;
        const intptr_t got = user::sys_read(abi::syscall::stdin_fd, &ch, 1);
        if (got < 0) {
            user::sys_exit(1);
        }
        if (got == 0) {
            // 无按键时主动让权，保证 GUI 键鼠响应与其他并发进程正常调度。
            user::sys_yield();
            continue;
        }
        if (ch == '\r' || ch == '\n') {
            write_raw("\r\n", 2);
            buf[len] = '\0';
            return len;
        }
        if (ch == '\b' || ch == 0x7f) {
            if (len > 0) {
                --len;
                write_raw("\b \b", 3);
            }
            continue;
        }
        if (static_cast<uint8_t>(ch) >= 0x20 && static_cast<uint8_t>(ch) <= 0x7e
            && len + 1 < max_line_len) {
            buf[len++] = ch;
            write_raw(&ch, 1);
        }
    }
}

uint64_t compute_fib(uint64_t n) {
    if (n <= 1) {
        return n;
    }
    uint64_t a = 0;
    uint64_t b = 1;
    for (uint64_t i = 2; i <= n; ++i) {
        const uint64_t next = a + b;
        a = b;
        b = next;
    }
    return b;
}

}

extern "C" [[noreturn, gnu::section(".text.entry")]] void _start() {
    const uint32_t pid = user::sys_get_pid();
    elf_io::LineBuilder out{};

    out.put_str("[FIB pid=");
    out.put_uint(pid);
    out.put_str("] Fibonacci Calculator (n = 0..93, enter 'q' to exit)");
    out.flush_line();

    char line[max_line_len]{};
    for (;;) {
        write_str("fib> ");
        const size_t raw_len = read_line(line);

        size_t begin = 0;
        while (begin < raw_len && line[begin] == ' ') {
            ++begin;
        }
        size_t end = raw_len;
        while (end > begin && line[end - 1] == ' ') {
            --end;
        }
        line[end] = '\0';
        const char* token = line + begin;

        if (*token == '\0') {
            continue;
        }
        if (str_eq(token, "q") || str_eq(token, "Q")
            || str_eq(token, "quit") || str_eq(token, "exit")) {
            out.put_str("[FIB] Bye.");
            out.flush_line();
            user::sys_exit(0);
        }

        uint64_t n = 0;
        bool valid = true;
        bool overflow = false;
        for (const char* p = token; *p != '\0'; ++p) {
            if (*p < '0' || *p > '9') {
                valid = false;
                break;
            }
            const uint64_t digit = static_cast<uint64_t>(*p - '0');
            if (n > (max_fib_n - digit) / 10) {
                overflow = true;
            } else {
                n = n * 10 + digit;
            }
        }

        if (!valid) {
            out.put_str("[FIB] Invalid input. Enter an integer in 0..93 (or 'q' to exit).");
            out.flush_line();
            continue;
        }
        if (overflow || n > max_fib_n) {
            out.put_str("[FIB] Out of range: max supported n is 93 (uint64_t limit).");
            out.flush_line();
            continue;
        }

        const uint64_t result = compute_fib(n);
        out.put_str("F(");
        out.put_uint(n);
        out.put_str(") = ");
        out.put_uint(result);
        out.flush_line();
    }
}

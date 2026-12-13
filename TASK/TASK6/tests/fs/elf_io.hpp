#pragma once

#include <abi/syscall.hpp>
#include <stddef.h>
#include <stdint.h>
#include <user/syscall.hpp>

namespace elf_io {

// 固定栈上行缓冲，单次 sys_write 原子输出整行，避免并发调度时单行字符交错。
class LineBuilder {
public:
    void put_str(const char* s) {
        if (s == nullptr) {
            return;
        }
        while (*s != '\0' && len_ + 1 < sizeof(buf_)) {
            buf_[len_++] = *s++;
        }
    }

    void put_uint(uint64_t val) {
        char tmp[24]{};
        size_t n = 0;
        do {
            tmp[n++] = static_cast<char>('0' + (val % 10));
            val /= 10;
        } while (val != 0);
        while (n > 0 && len_ + 1 < sizeof(buf_)) {
            buf_[len_++] = tmp[--n];
        }
    }

    void put_hex(uint64_t val) {
        static constexpr char digits[] = "0123456789abcdef";
        char tmp[16]{};
        size_t n = 0;
        do {
            tmp[n++] = digits[val & 0xfu];
            val >>= 4;
        } while (val != 0);
        put_str("0x");
        while (n > 0 && len_ + 1 < sizeof(buf_)) {
            buf_[len_++] = tmp[--n];
        }
    }

    void flush_line() {
        put_str("\r\n");
        if (len_ > 0) {
            (void)user::sys_write(abi::syscall::console_fd, buf_, len_);
        }
        len_ = 0;
    }

private:
    char buf_[160]{};
    size_t len_ = 0;
};

}

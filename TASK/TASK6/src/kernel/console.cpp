#include <kernel/console.hpp>
#include <drivers/serial.hpp>
#include <stdarg.h>
#include <stdint.h>

namespace {

void write_unsigned(uintptr_t value, unsigned base, bool uppercase = false) {
    const char* digits = uppercase ? "0123456789ABCDEF" : "0123456789abcdef";
    // 基数最小时，数字个数不超过整数的位数。在栈上存放逆序数字可供早期内核使用。
    char buffer[sizeof(uintptr_t) * 8];
    unsigned length = 0;
    do {
        buffer[length++] = digits[value % base];
        value /= base;
    } while (value != 0);
    while (length != 0) {
        serial::put(buffer[--length]);
    }
}

void write_signed(int value) {
    // 使用无符号运算取绝对值，避免 -INT_MIN 产生有符号溢出。
    unsigned magnitude = static_cast<unsigned>(value);
    if (value < 0) {
        serial::put('-');
        magnitude = 0u - magnitude;
    }
    write_unsigned(magnitude, 10);
}

void write_format(const char* format, va_list& args) {
    while (*format != '\0') {
        if (*format != '%') {
            serial::put(*format++);
            continue;
        }
        ++format;
        if (*format == '\0') {
            serial::put('%');
            break;
        }
        switch (*format++) {
            case '%': serial::put('%'); break;
            // 可变参数中的 char 会提升为 int，取出后再还原为字符。
            case 'c': serial::put(static_cast<char>(va_arg(args, int))); break;
            case 's': {
                const char* value = va_arg(args, const char*);
                serial::write(value != nullptr ? value : "(null)");
                break;
            }
            case 'd':
            case 'i': write_signed(va_arg(args, int)); break;
            case 'u': write_unsigned(va_arg(args, unsigned), 10); break;
            case 'x': write_unsigned(va_arg(args, unsigned), 16); break;
            case 'X': write_unsigned(va_arg(args, unsigned), 16, true); break;
            case 'p':
                serial::write("0x");
                write_unsigned(reinterpret_cast<uintptr_t>(va_arg(args, void*)), 16);
                break;
            default:
                // 未支持的格式原样输出，不读取额外参数。
                serial::put('%');
                serial::put(*(format - 1));
                break;
        }
    }
}

}

void kprintf(const char* format, ...) {
    if (format == nullptr) {
        return;
    }

    va_list args;
    va_start(args, format);
    write_format(format, args);
    va_end(args);
}

void kprintf_log(LogLevel level, const char* format, ...) {
    if (format == nullptr) {
        return;
    }

    switch (level) {
        case LogLevel::DEBUG:
            serial::write("[\x1b[34mDEBUG");
            break;
        case LogLevel::INFO:
            serial::write("[\x1b[32mINFO");
            break;
        case LogLevel::WARN:
            serial::write("[\x1b[33mWARN");
            break;
        case LogLevel::ERROR:
            serial::write("[\x1b[31mERROR");
            break;
        default:
            return;
    }
    // ANSI 复位放在右方括号前，日志正文使用终端默认颜色。
    serial::write("\x1b[0m] ");

    va_list args;
    va_start(args, format);
    write_format(format, args);
    va_end(args);
}

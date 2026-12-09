#include <arch/x86_64/cpu.hpp>
#include <drivers/serial.hpp>
#include <stdint.h>

namespace {

constexpr uint16_t com1 = 0x3f8; // COM1 UART 的 I/O 端口基址。

void put_raw(char character) {
    // 等待发送保持寄存器为空（LSR bit 5），避免连续输出时丢字。
    while ((x86_64::in8(com1 + 5) & 0x20) == 0) {
        asm volatile("pause");
    }
    x86_64::out8(com1, static_cast<uint8_t>(character));
}

}

void serial::init() {
    x86_64::out8(com1 + 1, 0x00); // 禁用串口中断。
    x86_64::out8(com1 + 3, 0x80); // 打开波特率除数锁存位（DLAB）。
    x86_64::out8(com1 + 0, 0x03); // 除数为 3：38400 baud。
    x86_64::out8(com1 + 1, 0x00); // 除数高字节清零。
    x86_64::out8(com1 + 3, 0x03); // 8 数据位，无校验，1 停止位（关闭 DLAB）。
    x86_64::out8(com1 + 2, 0xc7); // 启用并清空 FIFO。
    x86_64::out8(com1 + 4, 0x0b); // 配置调制解调器控制信号，保持中断关闭。
}

void serial::put(char character) {
    // 内核文本日志在串口终端上用 CRLF 换到下一行行首。
    if (character == '\n') {
        put_raw('\r');
    }
    put_raw(character);
}

void serial::write(const char* text) {
    while (*text != '\0') {
        put(*text++);
    }
}

void serial::write_bytes(const char* buffer, size_t size) {
    // 系统调用传入的是字节数量。按长度发送可以保留中间的零字节。
    for (size_t offset = 0; offset < size; ++offset) {
        put_raw(buffer[offset]);
    }
}

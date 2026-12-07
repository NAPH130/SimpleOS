#pragma once

#include <stdint.h>

namespace x86_64 {

inline void out8(uint16_t port, uint8_t value) {
    asm volatile("outb %0, %1" : : "a"(value), "Nd"(port));
}

inline void out16(uint16_t port, uint16_t value) {
    asm volatile("outw %0, %1" : : "a"(value), "Nd"(port));
}

inline uint8_t in8(uint16_t port) {
    uint8_t value;
    asm volatile("inb %1, %0" : "=a"(value) : "Nd"(port));
    return value;
}

inline void disable_interrupts() {
    asm volatile("cli" ::: "memory");
}

inline void halt_once() {
    asm volatile("hlt" ::: "memory");
}

// 关闭可屏蔽中断并停机；若被不可屏蔽事件唤醒则继续停机。
[[noreturn]] inline void halt() {
    disable_interrupts();
    for (;;) {
        halt_once();
    }
}

// 向 QEMU (i440fx)、Bochs 和 VirtualBox 的 ACPI 电源端口写入关机信号，失败时回退到停机。
[[noreturn]] inline void poweroff() {
    disable_interrupts();
    out16(0x604, 0x2000);
    out16(0xb004, 0x2000);
    out16(0x4004, 0x3400);
    halt();
}

}

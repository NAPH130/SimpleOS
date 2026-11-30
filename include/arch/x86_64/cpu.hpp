#pragma once

#include <stdint.h>

namespace x86_64 {

inline constexpr uint64_t rflags_reserved1 = 1ull << 1;
inline constexpr uint64_t rflags_interrupt_enable = 1ull << 9;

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

inline uint16_t in16(uint16_t port) {
    uint16_t value;
    asm volatile("inw %1, %0" : "=a"(value) : "Nd"(port));
    return value;
}

// 传统 ISA 设备配置间隙使用 0x80 诊断端口产生微秒级 I/O 延迟。
inline void io_wait() {
    out8(0x80, 0);
}

inline uint64_t read_rflags() {
    uint64_t flags;
    asm volatile("pushfq\n\tpopq %0" : "=r"(flags) : : "memory");
    return flags;
}

inline bool interrupts_enabled() {
    return (read_rflags() & rflags_interrupt_enable) != 0;
}

inline void enable_interrupts() {
    asm volatile("sti" ::: "memory");
}

inline void disable_interrupts() {
    asm volatile("cli" ::: "memory");
}

// 允许一次外部中断唤醒 CPU，用于空闲等待或定时器验证循环。
inline void halt_once() {
    asm volatile("hlt" ::: "memory");
}

// 关闭可屏蔽中断，并在 CPU 因其他事件唤醒后继续停机。调用者先输出需要的诊断。
[[noreturn]] inline void halt() {
    disable_interrupts();
    for (;;) {
        halt_once();
    }
}

// 依次向 QEMU (i440fx)、Bochs 和 VirtualBox 的 ACPI 电源端口写入 S5 关机信号；
// 若当前硬件不响应这些端口则回退到安全停机。
[[noreturn]] inline void poweroff() {
    disable_interrupts();
    out16(0x604, 0x2000);
    out16(0xb004, 0x2000);
    out16(0x4004, 0x3400);
    halt();
}

}

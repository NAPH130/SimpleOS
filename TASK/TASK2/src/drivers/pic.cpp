#include <arch/x86_64/cpu.hpp>
#include <arch/x86_64/vectors.h>
#include <drivers/pic.hpp>

namespace drivers::pic {
namespace {

constexpr uint16_t master_command = 0x20;
constexpr uint16_t master_data = 0x21;
constexpr uint16_t slave_command = 0xa0;
constexpr uint16_t slave_data = 0xa1;

constexpr uint8_t icw1_init = 0x10;
constexpr uint8_t icw1_icw4 = 0x01;
constexpr uint8_t icw4_8086 = 0x01;
constexpr uint8_t pic_eoi = 0x20;

bool initialized = false;
uint8_t master_mask = 0xff;
uint8_t slave_mask = 0xff;

}

void init() {
    using x86_64::io_wait;
    using x86_64::out8;

    // ICW1：启动级联初始化序列并声明后续提供 ICW4。
    out8(master_command, icw1_init | icw1_icw4);
    io_wait();
    out8(slave_command, icw1_init | icw1_icw4);
    io_wait();

    // ICW2：设置主片与从片的起始中断向量号，避免与 0–31 号 CPU 异常冲突。
    out8(master_data, X86_64_VECTOR_IRQ_BASE);
    io_wait();
    out8(slave_data, X86_64_VECTOR_IRQ_BASE + 8);
    io_wait();

    // ICW3：主片 IRQ 2 接从片（位掩码 0x04），从片级联标识为 2。
    out8(master_data, 0x04);
    io_wait();
    out8(slave_data, 0x02);
    io_wait();

    // ICW4：使用 8086/88 模式。
    out8(master_data, icw4_8086);
    io_wait();
    out8(slave_data, icw4_8086);
    io_wait();

    // 初始屏蔽全部 16 路 IRQ，只放行已注册驱动的设备中断。
    master_mask = 0xff;
    slave_mask = 0xff;
    out8(master_data, master_mask);
    out8(slave_data, slave_mask);
    initialized = true;
}

void unmask(uint8_t irq) {
    if (!initialized || irq >= X86_64_IRQ_COUNT) {
        return;
    }
    if (irq < 8) {
        master_mask = static_cast<uint8_t>(master_mask & ~(1u << irq));
        x86_64::out8(master_data, master_mask);
    } else {
        // 从片中断经由主片 IRQ 2 转发，放行从片 IRQ 时必须同时解除 IRQ 2 屏蔽。
        master_mask = static_cast<uint8_t>(master_mask & ~(1u << 2));
        slave_mask = static_cast<uint8_t>(slave_mask & ~(1u << (irq - 8)));
        x86_64::out8(master_data, master_mask);
        x86_64::out8(slave_data, slave_mask);
    }
}

void mask(uint8_t irq) {
    if (!initialized || irq >= X86_64_IRQ_COUNT) {
        return;
    }
    if (irq < 8) {
        master_mask = static_cast<uint8_t>(master_mask | (1u << irq));
        x86_64::out8(master_data, master_mask);
    } else {
        slave_mask = static_cast<uint8_t>(slave_mask | (1u << (irq - 8)));
        x86_64::out8(slave_data, slave_mask);
    }
}

void send_eoi(uint8_t irq) {
    if (!initialized || irq >= X86_64_IRQ_COUNT) {
        return;
    }
    if (irq >= 8) {
        x86_64::out8(slave_command, pic_eoi);
    }
    x86_64::out8(master_command, pic_eoi);
}

bool is_initialized() {
    return initialized;
}

}

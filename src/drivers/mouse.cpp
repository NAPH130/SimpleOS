#include <arch/x86_64/cpu.hpp>
#include <drivers/mouse.hpp>
#include <drivers/pic.hpp>
#include <stddef.h>
#include <stdint.h>

namespace drivers::mouse {
namespace {

constexpr uint16_t data_port = 0x60;
constexpr uint16_t status_port = 0x64;
constexpr uint16_t command_port = 0x64;
constexpr uint32_t poll_limit = 100000;
constexpr size_t queue_capacity = 64;

bool ready = false;
int32_t max_x = 1024;
int32_t max_y = 768;
int32_t cur_x = 512;
int32_t cur_y = 384;
bool prev_left = false;
bool prev_right = false;

uint8_t packet[3]{};
uint8_t cycle = 0;

MouseEvent queue[queue_capacity]{};
volatile size_t read_idx = 0;
volatile size_t write_idx = 0;
volatile uint64_t irq_total = 0;

bool wait_input_empty() {
    for (uint32_t i = 0; i < poll_limit; ++i) {
        if ((x86_64::in8(status_port) & 0x02u) == 0) {
            return true;
        }
        asm volatile("pause");
    }
    return false;
}

bool wait_output_full() {
    for (uint32_t i = 0; i < poll_limit; ++i) {
        if ((x86_64::in8(status_port) & 0x01u) != 0) {
            return true;
        }
        asm volatile("pause");
    }
    return false;
}

bool write_mouse_byte(uint8_t value) {
    if (!wait_input_empty()) {
        return false;
    }
    x86_64::out8(command_port, 0xd4); // 告知 8042 下一字节发往辅助设备（鼠标）。
    if (!wait_input_empty()) {
        return false;
    }
    x86_64::out8(data_port, value);
    if (!wait_output_full()) {
        return false;
    }
    return x86_64::in8(data_port) == 0xfau; // ACK
}

void push_event(const MouseEvent& ev) {
    const size_t next = (write_idx + 1) % queue_capacity;
    if (next == read_idx) {
        // 队列满时若是纯移动事件直接更新队尾，确保按键事件不丢失。
        if (!ev.left_pressed && !ev.left_released) {
            const size_t last = (write_idx + queue_capacity - 1) % queue_capacity;
            if (!queue[last].left_pressed && !queue[last].left_released) {
                queue[last] = ev;
            }
        }
        return;
    }
    queue[write_idx] = ev;
    write_idx = next;
}

}

bool init(uint32_t screen_width, uint32_t screen_height) {
    ready = false;
    read_idx = 0;
    write_idx = 0;
    cycle = 0;
    prev_left = false;
    prev_right = false;

    max_x = screen_width > 0 ? static_cast<int32_t>(screen_width) : 1024;
    max_y = screen_height > 0 ? static_cast<int32_t>(screen_height) : 768;
    cur_x = max_x / 2;
    cur_y = max_y / 2;

    // 清空 8042 输出缓冲中可能残留的旧字节，避免污染后续读取的配置字。
    for (int i = 0; i < 16 && (x86_64::in8(status_port) & 0x01u) != 0; ++i) {
        (void)x86_64::in8(data_port);
    }

    // 1. 启用 PS/2 辅助通道（鼠标）。
    if (!wait_input_empty()) {
        return false;
    }
    x86_64::out8(command_port, 0xa8);

    // 2. 读取控制器配置字，开启 IRQ 12（bit 1）与 IRQ 1（bit 0），清除鼠标时钟禁用位（bit 5）。
    if (!wait_input_empty()) {
        return false;
    }
    x86_64::out8(command_port, 0x20);
    if (!wait_output_full()) {
        return false;
    }
    uint8_t config = x86_64::in8(data_port);
    config = static_cast<uint8_t>((config | 0x03u) & ~0x20u);

    if (!wait_input_empty()) {
        return false;
    }
    x86_64::out8(command_port, 0x60);
    if (!wait_input_empty()) {
        return false;
    }
    x86_64::out8(data_port, config);

    // 3. 恢复默认采样参数并开启鼠标数据包上报。
    (void)write_mouse_byte(0xf6);
    if (!write_mouse_byte(0xf4)) {
        return false;
    }

    if (!pic::is_initialized()) {
        pic::init();
    }
    pic::unmask(12);
    ready = true;
    return true;
}

bool is_initialized() {
    return ready;
}

int32_t cursor_x() {
    return cur_x;
}

int32_t cursor_y() {
    return cur_y;
}

void on_irq() {
    const uint8_t status = x86_64::in8(status_port);
    if ((status & 0x21u) != 0x21u) {
        return; // 非辅助设备数据（bit 5=1 且 bit 0=1 才属于鼠标）。
    }
    const uint8_t byte = x86_64::in8(data_port);
    ++irq_total;
    if (!ready) {
        return;
    }

    // 标准 3 字节 PS/2 数据包的首字节 bit 3 恒为 1，用来保证字节流同步。
    if (cycle == 0 && (byte & 0x08u) == 0) {
        return;
    }
    packet[cycle++] = byte;
    if (cycle < 3) {
        return;
    }
    cycle = 0;

    // 丢弃硬件报告 X/Y 溢出的异常数据包。
    if ((packet[0] & 0xc0u) != 0) {
        return;
    }

    const int32_t dx = static_cast<int32_t>(packet[1]) - ((packet[0] & 0x10u) ? 256 : 0);
    const int32_t dy = static_cast<int32_t>(packet[2]) - ((packet[0] & 0x20u) ? 256 : 0);
    cur_x += dx;
    cur_y -= dy; // PS/2 鼠标向上为正，帧缓冲 Y 轴向下为正。
    if (cur_x < 0) cur_x = 0;
    if (cur_y < 0) cur_y = 0;
    if (cur_x >= max_x) cur_x = max_x - 1;
    if (cur_y >= max_y) cur_y = max_y - 1;

    const bool left = (packet[0] & 0x01u) != 0;
    const bool right = (packet[0] & 0x02u) != 0;
    MouseEvent ev{};
    ev.x = cur_x;
    ev.y = cur_y;
    ev.left_down = left;
    ev.right_down = right;
    ev.left_pressed = left && !prev_left;
    ev.left_released = !left && prev_left;
    prev_left = left;
    prev_right = right;

    push_event(ev);
}

uint64_t irq_count() {
    return irq_total;
}

bool try_read_event(MouseEvent& out) {
    const bool had_irqs = x86_64::interrupts_enabled();
    x86_64::disable_interrupts();
    bool got = false;
    if (read_idx != write_idx) {
        out = queue[read_idx];
        read_idx = (read_idx + 1) % queue_capacity;
        got = true;
    }
    if (had_irqs) {
        x86_64::enable_interrupts();
    }
    return got;
}

}

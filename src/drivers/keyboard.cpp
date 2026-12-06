#include <arch/x86_64/cpu.hpp>
#include <drivers/keyboard.hpp>
#include <drivers/pic.hpp>
#include <stddef.h>
#include <stdint.h>

namespace drivers::keyboard {
namespace {

constexpr uint16_t data_port = 0x60;
constexpr uint16_t status_port = 0x64;
constexpr size_t buffer_capacity = 128;

char ring_buffer[buffer_capacity]{};
volatile size_t read_index = 0;
volatile size_t write_index = 0;

bool left_shift = false;
bool right_shift = false;
bool caps_lock = false;
bool extended_prefix = false;

// Set 1 美式键盘扫描码映射表（0x00..0x39）。
constexpr char normal_map[58] = {
    0,   27,  '1', '2', '3', '4', '5', '6', '7', '8', '9', '0', '-', '=', '\b',
    '\t','q', 'w', 'e', 'r', 't', 'y', 'u', 'i', 'o', 'p', '[', ']', '\n', 0,
    'a', 's', 'd', 'f', 'g', 'h', 'j', 'k', 'l', ';', '\'','`', 0,   '\\',
    'z', 'x', 'c', 'v', 'b', 'n', 'm', ',', '.', '/', 0,   '*', 0,   ' ',
};

constexpr char shifted_map[58] = {
    0,   27,  '!', '@', '#', '$', '%', '^', '&', '*', '(', ')', '_', '+', '\b',
    '\t','Q', 'W', 'E', 'R', 'T', 'Y', 'U', 'I', 'O', 'P', '{', '}', '\n', 0,
    'A', 'S', 'D', 'F', 'G', 'H', 'J', 'K', 'L', ':', '"', '~', 0,   '|',
    'Z', 'X', 'C', 'V', 'B', 'N', 'M', '<', '>', '?', 0,   '*', 0,   ' ',
};

void push_char(char ch) {
    const size_t next = (write_index + 1) % buffer_capacity;
    if (next != read_index) {
        ring_buffer[write_index] = ch;
        write_index = next;
    }
}

volatile uint64_t irq_total = 0;

}

void init() {
    read_index = 0;
    write_index = 0;
    left_shift = false;
    right_shift = false;
    caps_lock = false;
    extended_prefix = false;
    irq_total = 0;

    // 清空控制器中可能残留的旧按键字节。
    for (int i = 0; i < 16 && (x86_64::in8(status_port) & 0x01) != 0; ++i) {
        (void)x86_64::in8(data_port);
    }
    if (!pic::is_initialized()) {
        pic::init();
    }
    pic::unmask(1);
}

void on_irq() {
    const uint8_t status = x86_64::in8(status_port);
    if ((status & 0x01u) == 0 || (status & 0x20u) != 0) {
        return; // 输出缓冲为空或属于辅助设备（鼠标）字节，不抢读。
    }
    const uint8_t scancode = x86_64::in8(data_port);
    ++irq_total;
    if (scancode == 0xe0) {
        extended_prefix = true;
        return;
    }
    if (extended_prefix) {
        extended_prefix = false;
        switch (scancode) {
            case 0x1c: push_char('\n'); break; // 小键盘回车（Numpad Enter）
            case 0x35: push_char('/'); break;  // 小键盘斜杠（Numpad /）
            case 0x48: push_char(key_up); break;
            case 0x50: push_char(key_down); break;
            case 0x4b: push_char(key_left); break;
            case 0x4d: push_char(key_right); break;
            case 0x53: push_char(key_delete); break;
            default: break;
        }
        return;
    }
    if (scancode == 0x2a) {
        left_shift = true;
        return;
    }
    if (scancode == 0x36) {
        right_shift = true;
        return;
    }
    if (scancode == 0xaa) {
        left_shift = false;
        return;
    }
    if (scancode == 0xb6) {
        right_shift = false;
        return;
    }
    if (scancode == 0x3a) {
        caps_lock = !caps_lock;
        return;
    }
    if ((scancode & 0x80u) != 0 || scancode >= sizeof(normal_map)) {
        return;
    }

    const bool shift = left_shift || right_shift;
    char ch = shift ? shifted_map[scancode] : normal_map[scancode];
    if (ch >= 'a' && ch <= 'z' && caps_lock) {
        ch = static_cast<char>(ch - 'a' + 'A');
    } else if (ch >= 'A' && ch <= 'Z' && caps_lock) {
        ch = static_cast<char>(ch - 'A' + 'a');
    }
    if (ch != 0) {
        push_char(ch);
    }
}

uint64_t irq_count() {
    return irq_total;
}

bool try_read_char(char& out) {
    const bool had_irqs = x86_64::interrupts_enabled();
    x86_64::disable_interrupts();
    bool got = false;
    if (read_index != write_index) {
        out = ring_buffer[read_index];
        read_index = (read_index + 1) % buffer_capacity;
        got = true;
    }
    if (had_irqs) {
        x86_64::enable_interrupts();
    }
    return got;
}

}

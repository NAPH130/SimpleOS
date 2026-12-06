#pragma once

#include <stdint.h>

namespace drivers::keyboard {

// 扩展按键编码（位于 ASCII 0x00..0x7f 之外），供图形文件管理器与交互终端统一识别。
inline constexpr char key_up = static_cast<char>(0x80);
inline constexpr char key_down = static_cast<char>(0x81);
inline constexpr char key_left = static_cast<char>(0x82);
inline constexpr char key_right = static_cast<char>(0x83);
inline constexpr char key_delete = static_cast<char>(0x84);

// 初始化 PS/2 键盘并放行 8259A PIC 的 IRQ 1。
void init();

// 由 IRQ 1 分发入口调用，读取扫描码并解码写入环形输入缓冲。
void on_irq();

// 返回已接收的 PS/2 键盘 IRQ 次数。
uint64_t irq_count();

// 非阻塞读取一个已解码的字符或扩展键码（支持方向键、Delete、Tab、Esc、Shift、Backspace、Enter）。
bool try_read_char(char& out);

}

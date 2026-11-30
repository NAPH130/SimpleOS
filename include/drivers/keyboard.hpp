#pragma once

namespace drivers::keyboard {

// 初始化 PS/2 键盘并放行 8259A PIC 的 IRQ 1。
void init();

// 由 IRQ 1 分发入口调用，读取扫描码并解码写入环形输入缓冲。
void on_irq();

// 非阻塞读取一个已解码的 ASCII 字符（支持字母、数字、常用符号、Shift、Backspace、Enter）。
bool try_read_char(char& out);

}

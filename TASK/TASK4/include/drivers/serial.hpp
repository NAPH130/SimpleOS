#pragma once

#include <stddef.h>

namespace serial {

// 按 38400 8N1 初始化 COM1，之后才能调用输出函数。
void init();

// 输出单个字符，遇到 '\n' 时自动补发 '\r' 以适配串口终端。
void put(char character);

// 输出以 '\0' 结尾的字符串。
void write(const char* text);

// 按长度发送原始字节，不转换换行，也不在零字节处停止。
void write_bytes(const char* buffer, size_t size);

}

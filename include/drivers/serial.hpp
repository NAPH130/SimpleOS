#pragma once

#include <stddef.h>

namespace serial {

using MirrorSink = void (*)(char character);

// 按 38400 8N1 初始化 COM1，之后才能调用输出函数。
void init();
// 输出单个字符，遇到 '\n' 时自动补发 '\r' 以适配串口终端。
void put(char character);
void write(const char* text);
// 按长度发送原始字节，不转换换行，也不在零字节处停止。
void write_bytes(const char* buffer, size_t size);

// 注册字符镜像回调（如 GUI 图形终端），使所有串口输出同步显示到屏幕。
void set_mirror_sink(MirrorSink sink);

// 非阻塞检查并读取 COM1 串口输入字符。
bool has_input();
bool try_read_char(char& out);

}

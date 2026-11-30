#pragma once

namespace kernel::shell {

// 重置工作目录到 "/" 并同步刷新图形终端标题。
void init();

// 解析并执行单条标准命令行（供交互循环与自动化自检复用）。返回 false 表示收到 halt 命令。
bool execute_line(const char* line);

// 进入交互式用户操作模式，同时监听 PS/2 键盘与 COM1 串口输入，并周期刷新 GUI 监控面板。
[[noreturn]] void run();

}

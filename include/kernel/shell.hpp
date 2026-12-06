#pragma once

namespace kernel::shell {

// 重置工作目录到 "/" 并同步刷新图形桌面文件管理器与终端标题。
void init();

// 查询或切换当前工作目录（供左侧图形文件管理器与右侧 Shell 保持双向同步）。
const char* current_dir();
bool change_dir(const char* path);

// 从图形文件管理器或命令行触发运行一个 ELF64 程序（输出显示在终端）。
void run_elf(const char* path);

// 返回当前是否已有 ELF64 用户进程正在调度循环中运行。
bool has_running_tasks();

// 解析并执行单条标准命令行（供交互循环与自动化自检复用）。返回 false 表示收到 halt 命令。
bool execute_line(const char* line);

// 进入交互式用户操作模式：监听 PS/2 键盘与串口，支持 Tab 切换文件管理器与 Shell 焦点。
[[noreturn]] void run();

}

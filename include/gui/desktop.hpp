#pragma once

#include <boot/boot.hpp>
#include <drivers/mouse.hpp>
#include <stddef.h>
#include <stdint.h>

namespace gui::desktop {

enum class Focus {
    shell,
    debug_tab,
    files,
    file_tab,
};

enum class Control {
    focus_pill,
    fm_open,
    fm_up,
    fm_new_file,
    fm_new_dir,
    fm_delete,
    fm_confirm_yes,
    fm_confirm_no,
    debug_clear,
    tab_edit,
    tab_save,
    tab_cancel,
    tab_run,
    tab_close,
    mon_refresh,
    mon_clear,
};

// 初始化白色三栏桌面：左栏 FAT32 文件管理器，中栏仿浏览器多标签工作区（固定 * Shell / * Debug），右栏常驻任务管理器。
[[nodiscard]] bool init(const boot::FramebufferInfo& fb);

bool is_active();

// 启用软件鼠标指针并处理 PS/2 鼠标移动与左键点击事件。
void enable_mouse_cursor(int32_t x, int32_t y);
void handle_mouse_event(const drivers::mouse::MouseEvent& event);
int32_t mouse_x();
int32_t mouse_y();

// 查询当前已渲染 GUI 控件的中心坐标（用于命中测试验证）。
bool control_center(Control ctrl, int32_t& x, int32_t& y);
bool tab_center(size_t index, int32_t& x, int32_t& y);
bool tab_close_center(size_t index, int32_t& x, int32_t& y);
bool file_row_center(size_t row_index, int32_t& x, int32_t& y);

// 焦点控制（Tab 键或鼠标点击在左侧文件管理器与右侧当前活动标签页之间切换）。
Focus current_focus();
void set_focus(Focus target);
void toggle_focus();

// 标签页状态与操作接口（索引 0 固定为不可关闭的 Shell 标签）。
size_t tab_count();
size_t active_tab_index();
void switch_tab_prev();
void switch_tab_next();
bool close_active_tab();

// 分发非 Shell 焦点（左侧文件管理器或已打开的文件标签页）的键盘事件。
void handle_gui_key(char key);

// 向图形终端写入单个字符（支持 \n、\r、\b 及基础 ANSI 颜色转义序列），适合作为串口镜像回调。
void terminal_put_char(char character);

// 清空图形终端窗口内容并归位光标。
void terminal_clear();

// 仅写入 GUI 固定 * Debug 控制台标签页的调试日志（不写入 COM1 串口或 * Shell 标签页）。
void debug_log(const char* format, ...);
void debug_clear();
size_t debug_log_count();

// 右侧常驻任务管理器：记录进程创建、调度运行采样、退出状态及累计调度统计（零堆分配）。
void task_record_spawn(uint32_t pid, const char* path, uintptr_t cr3);
void task_record_tick(uint32_t pid, uint64_t ticks, uint64_t scheds, uint32_t demotes);
void task_record_exit(uint32_t pid, int status, uint64_t ticks, uint64_t scheds, uint32_t demotes);
void task_record_scheduler_batch(uint64_t switches, uint64_t preemptions, uint64_t boosts);
void task_manager_clear();
size_t task_manager_count();

// 同步当前工作目录并刷新左侧文件列表与已打开的文件标签页。
void set_terminal_cwd(const char* cwd);
void refresh_files();

// 刷新顶部系统状态栏。
void refresh_status();

}

#pragma once

#include <boot/limine.hpp>

namespace gui::desktop {

enum class Focus {
    shell,
    files,
};

// 初始化白色双栏桌面：左侧 FAT32 文件管理器 + 预览/编辑/结构面板，右侧标准交互终端。
[[nodiscard]] bool init(const boot::FramebufferInfo& fb);

bool is_active();

// 焦点控制（Tab 键在右侧 Shell 与左侧文件管理器之间切换）。
Focus current_focus();
void set_focus(Focus target);
void toggle_focus();

// 当焦点位于左侧文件管理器时处理键盘输入（方向键、Enter、Backspace、N/M/E/D、Esc 等）。
void handle_file_manager_key(char key);

// 向图形终端写入单个字符（支持 \n、\r、\b 及基础 ANSI 颜色转义序列），适合作为串口镜像回调。
void terminal_put_char(char character);

// 清空图形终端窗口内容并归位光标。
void terminal_clear();

// 同步当前工作目录并刷新左侧文件列表与预览面板。
void set_terminal_cwd(const char* cwd);
void refresh_files();

// 刷新顶部状态栏与底部/侧边实时状态信息。
void refresh_status();

}

#pragma once

#include <boot/limine.hpp>

namespace gui::desktop {

// 使用 Limine 线性帧缓冲绘制桌面背景、顶部状态栏、左侧监控面板及右侧交互终端窗口。
[[nodiscard]] bool init(const boot::FramebufferInfo& fb);

bool is_active();

// 向图形终端写入单个字符（支持 \n、\r、\b 及基础 ANSI 颜色转义序列），适合作为串口镜像回调。
void terminal_put_char(char character);

// 清空图形终端窗口内容并归位光标。
void terminal_clear();

// 更新图形终端标题栏（例如显示当前工作目录）。
void set_terminal_cwd(const char* cwd);

// 刷新顶部状态栏与左侧监控面板（物理内存使用条、PIT 运行时间、调度统计与 FAT32 卷信息）。
void refresh_status();

}

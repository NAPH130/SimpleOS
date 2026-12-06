#pragma once

#include <stdint.h>

namespace drivers::mouse {

struct MouseEvent {
    int32_t x = 0;
    int32_t y = 0;
    bool left_down = false;
    bool right_down = false;
    bool left_pressed = false;  // 本次事件为左键按下边沿。
    bool left_released = false; // 本次事件为左键释放边沿。
};

// 初始化 8042 PS/2 辅助设备（鼠标），限定屏幕坐标范围 [0, width) x [0, height) 并放行 IRQ 12。
[[nodiscard]] bool init(uint32_t screen_width, uint32_t screen_height);

bool is_initialized();
int32_t cursor_x();
int32_t cursor_y();

// 由 IRQ 12 分发入口调用，组装 3 字节 PS/2 数据包并推入事件队列。
void on_irq();

// 返回已接收的 PS/2 鼠标 IRQ 次数。
uint64_t irq_count();

// 非阻塞读取下一条鼠标移动或按键事件。
bool try_read_event(MouseEvent& out);

}

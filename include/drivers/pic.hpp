#pragma once

#include <stdint.h>

namespace drivers::pic {

// 将主从 8259A PIC 的 IRQ 0–15 重映射到 IDT 向量 32–47，并初始屏蔽全部 IRQ。
// 调用前须保持可屏蔽中断关闭（cli）。
void init();

// 解除或恢复单路 IRQ（0–15）的屏蔽状态。开启从片 IRQ（8–15）时自动放行级联线 IRQ 2。
void unmask(uint8_t irq);
void mask(uint8_t irq);

// 向对应的 8259A 控制器发送中断结束通知（EOI），允许后续中断继续递送。
// 若中断处理可能引发任务切换，必须在切换前发送 EOI。
void send_eoi(uint8_t irq);

// 指示 PIC 是否已完成重映射，用于决定用户态是否可以安全开启 IF=1。
bool is_initialized();

}

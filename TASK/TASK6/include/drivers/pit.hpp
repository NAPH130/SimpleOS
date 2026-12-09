#pragma once

#include <stdint.h>

namespace drivers::pit {

inline constexpr uint32_t base_frequency_hz = 1193182;

// 初始化 8254 PIT 通道 0 为指定频率的周期时钟并放行 IRQ 0。
// 若 PIC 尚未初始化，先自动重映射 PIC。频率超出 16 位分频器范围时返回 false。
[[nodiscard]] bool init(uint32_t frequency_hz);

// 由 IRQ 0 分发入口调用，递增全局滴答计数并通知调度器。
void on_irq();

// 返回自 PIT 初始化以来累计的时钟滴答次数。
uint64_t ticks();

// 返回当前配置的时钟频率（Hz），未初始化时返回 0。
uint32_t frequency_hz();

bool is_initialized();

}

#pragma once

#include <stddef.h>
#include <stdint.h>

namespace drivers::ata {

inline constexpr size_t sector_size = 512;

// 探测并初始化主通道主盘（Primary Master，0x1f0）的 ATA PIO 只读驱动。
// 未检测到标准 ATA 硬盘或响应超时时返回 false。
[[nodiscard]] bool init();

bool is_initialized();
uint32_t sector_count();
const char* model_name();

// 使用 28 位 LBA 的 ATA PIO 模式读取单个 512 字节扇区到 buffer。
[[nodiscard]] bool read_sector(uint32_t lba, void* buffer);

// 使用 28 位 LBA 的 ATA PIO 模式写入单个 512 字节扇区并刷新磁盘缓存。
[[nodiscard]] bool write_sector(uint32_t lba, const void* buffer);

}

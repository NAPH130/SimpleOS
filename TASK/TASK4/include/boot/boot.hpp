#pragma once

#include <boot/boot_info.hpp>

namespace boot {

// 校验自研 Bootloader 传入的 SimpleosBootInfo 魔数、版本与 HHDM 偏移。
bool boot_protocol_valid();

// 返回原始 SimpleosBootInfo 指针；交接数据无效时返回 nullptr。
const SimpleosBootInfo* boot_info();

// 将自研 Bootloader 通过 BIOS E820 探测整理的物理内存地图和 HHDM 偏移交给 mm::initialize()。
[[nodiscard]] bool initialize_physical_memory();

}

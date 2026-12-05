#pragma once

#include <boot/boot_info.hpp>
#include <stdint.h>

namespace boot {

struct FramebufferInfo {
    void* address = nullptr;
    uint64_t width = 0;
    uint64_t height = 0;
    uint64_t pitch = 0;
    uint16_t bpp = 0;
    uint8_t red_shift = 0;
    uint8_t green_shift = 0;
    uint8_t blue_shift = 0;
};

// 校验自研 Bootloader 传入的 SimpleosBootInfo 魔数、版本与关键偏移。
bool boot_protocol_valid();

// 返回原始 SimpleosBootInfo 指针（无效时返回 nullptr），供开机调试日志查看硬件细节。
const SimpleosBootInfo* boot_info();

// 将自研 Bootloader 通过 BIOS E820 探测整理的物理内存地图和 HHDM 偏移交给 mm::initialize()。
[[nodiscard]] bool initialize_physical_memory();

// 获取自研 Bootloader 通过 BIOS VBE 初始化的 32 位线性帧缓冲信息；无可用图形模式时返回 false。
[[nodiscard]] bool get_framebuffer(FramebufferInfo& info);

}

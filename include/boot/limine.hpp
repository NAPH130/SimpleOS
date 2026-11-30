#pragma once

#include <stdint.h>

namespace boot {

struct FramebufferInfo {
    void* address = nullptr;
    uint64_t width = 0;
    uint64_t height = 0;
    uint64_t pitch = 0;
    uint16_t bpp = 0;
    uint8_t red_shift = 16;
    uint8_t green_shift = 8;
    uint8_t blue_shift = 0;
};

// 确认引导器已接受内核声明的 Limine 基础协议版本。
bool limine_base_revision_supported();
// 将 Limine 的可用区间和直接映射偏移交给内存模块。
[[nodiscard]] bool initialize_physical_memory();
// 读取 Limine 提供的首个 32 位线性帧缓冲信息；不可用时返回 false。
[[nodiscard]] bool get_framebuffer(FramebufferInfo& info);

}

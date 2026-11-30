#include <boot/limine.hpp>
#include <mm/memory.hpp>
#include <stdint.h>

namespace {

// 链接脚本把请求及两端的标记放在同一段。Limine 在转入 kernel_main 前填好响应指针。
// 引导器将版本字段置零来确认支持该版本，volatile 保留对此字段的读取。
__attribute__((used, section(".limine_requests_start")))
volatile uint64_t requests_start[] = {
    0xf6b8f4b39de7d1ae, 0xfab91a6940fcb9cf,
    0x785c6ed015d3e316, 0x181e920a7852b9d9
};

__attribute__((used, section(".limine_requests")))
volatile uint64_t base_revision[] = {
    0xf9562b2d5c95a6c8, 0x6a7b384944536bdc, 3
};

struct HhdmResponse {
    uint64_t revision;
    uint64_t offset;
};

struct HhdmRequest {
    uint64_t id[4];
    uint64_t revision;
    const HhdmResponse* response;
};

// 请求直接映射的偏移，供内核通过物理地址读取页表。
[[gnu::used, gnu::section(".limine_requests")]]
volatile HhdmRequest hhdm_request{
    {0xc7b1dd30df4c8b88, 0x0a82e883a194f07b, 0x48dcf1cb8ad2b852, 0x63984e959a98244b},
    0,
    nullptr,
};

struct MemoryMapEntry {
    uint64_t base;
    uint64_t length;
    uint64_t type;
};

// entries 指向指针数组。内存区间可能不连续，遍历时必须逐项取指针。
struct MemoryMapResponse {
    uint64_t revision;
    uint64_t entry_count;
    const MemoryMapEntry* const* entries;
};

struct MemoryMapRequest {
    uint64_t id[4];
    uint64_t revision;
    const MemoryMapResponse* response;
};

[[gnu::used, gnu::section(".limine_requests")]]
volatile MemoryMapRequest memory_map_request{
    {0xc7b1dd30df4c8b88, 0x0a82e883a194f07b, 0x67cf3d9d378a806f, 0xe304acdfc50c3c62},
    0,
    nullptr,
};

struct LimineFramebuffer {
    void* address;
    uint64_t width;
    uint64_t height;
    uint64_t pitch;
    uint16_t bpp;
    uint8_t memory_model;
    uint8_t red_mask_size;
    uint8_t red_mask_shift;
    uint8_t green_mask_size;
    uint8_t green_mask_shift;
    uint8_t blue_mask_size;
    uint8_t blue_mask_shift;
    uint8_t unused[7];
    uint64_t edid_size;
    void* edid;
    uint64_t mode_count;
    void* modes;
};

struct FramebufferResponse {
    uint64_t revision;
    uint64_t framebuffer_count;
    const LimineFramebuffer* const* framebuffers;
};

struct FramebufferRequest {
    uint64_t id[4];
    uint64_t revision;
    const FramebufferResponse* response;
};

// 请求 Limine 线性帧缓冲，供 GUI 图形桌面与内嵌终端渲染。
[[gnu::used, gnu::section(".limine_requests")]]
volatile FramebufferRequest framebuffer_request{
    {0xc7b1dd30df4c8b88, 0x0a82e883a194f07b, 0x9d5827dcd881dd75, 0xa3148604f6fab11b},
    0,
    nullptr,
};

mm::PhysicalRange usable_range(size_t index) {
    constexpr uint64_t usable_memory = 0;
    const auto* entry = memory_map_request.response->entries[index];
    // 引导器、内核镜像和设备等占用的区间在此阶段全部保留。
    if (entry == nullptr || entry->type != usable_memory) {
        return {};
    }
    return {entry->base, entry->length};
}

__attribute__((used, section(".limine_requests_end")))
volatile uint64_t requests_end[] = {
    0xadc0e0531bb10d03, 0x9572709f31764c62
};

}

bool boot::limine_base_revision_supported() {
    return base_revision[2] == 0;
}

bool boot::initialize_physical_memory() {
    const auto* response = memory_map_request.response;
    const auto* direct_map = hhdm_request.response;
    if (response == nullptr || response->entries == nullptr || direct_map == nullptr) {
        return false;
    }
    // 通过按索引读取的回调传递可用区间，内核堆建立前也能扫描两遍。
    return mm::initialize(response->entry_count, usable_range, direct_map->offset);
}

bool boot::get_framebuffer(FramebufferInfo& info) {
    const auto* response = framebuffer_request.response;
    if (response == nullptr || response->framebuffer_count == 0
        || response->framebuffers == nullptr || response->framebuffers[0] == nullptr) {
        return false;
    }
    const auto* fb = response->framebuffers[0];
    if (fb->address == nullptr || fb->bpp != 32 || fb->width < 640 || fb->height < 480) {
        return false;
    }
    info.address = fb->address;
    info.width = fb->width;
    info.height = fb->height;
    info.pitch = fb->pitch;
    info.bpp = fb->bpp;
    info.red_shift = fb->red_mask_shift;
    info.green_shift = fb->green_mask_shift;
    info.blue_shift = fb->blue_mask_shift;
    return true;
}

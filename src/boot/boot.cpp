#include <boot/boot.hpp>
#include <boot/boot_info.hpp>
#include <mm/memory.hpp>
#include <stddef.h>
#include <stdint.h>

// 由 src/boot/entry.S 在 _start 入口处保存自研 Bootloader 传入的 BootInfo 高半区指针。
extern "C" {
const SimpleosBootInfo* simpleos_boot_info = nullptr;
}

namespace {

static_assert(offsetof(SimpleosBootInfo, hhdm_offset) == 16);
static_assert(offsetof(SimpleosBootInfo, pml4_phys) == 24);
static_assert(offsetof(SimpleosBootInfo, kernel_stack_top) == 48);
static_assert(offsetof(SimpleosBootInfo, kernel_entry) == 56);

mm::PhysicalRange usable_range(size_t index) {
    const auto* info = simpleos_boot_info;
    if (info == nullptr || index >= info->memory_region_count) {
        return {};
    }
    const auto& entry = info->memory_regions[index];
    if (entry.type != SIMPLEOS_MEM_USABLE || entry.length == 0) {
        return {};
    }
    return {static_cast<uintptr_t>(entry.base), static_cast<size_t>(entry.length)};
}

}

bool boot::boot_protocol_valid() {
    const auto* info = simpleos_boot_info;
    return info != nullptr
        && info->magic == SIMPLEOS_BOOT_INFO_MAGIC
        && info->version == SIMPLEOS_BOOT_INFO_VERSION
        && info->hhdm_offset == SIMPLEOS_HHDM_OFFSET;
}

const SimpleosBootInfo* boot::boot_info() {
    return boot_protocol_valid() ? simpleos_boot_info : nullptr;
}

bool boot::initialize_physical_memory() {
    if (!boot_protocol_valid()) {
        return false;
    }
    const auto* info = simpleos_boot_info;
    if (info->memory_region_count == 0 || info->memory_region_count > SIMPLEOS_MAX_MEMORY_REGIONS) {
        return false;
    }
    return mm::initialize(info->memory_region_count, usable_range,
                          static_cast<uintptr_t>(info->hhdm_offset));
}

bool boot::get_framebuffer(FramebufferInfo& info) {
    if (!boot_protocol_valid()) {
        return false;
    }
    const auto& fb = simpleos_boot_info->framebuffer;
    if (fb.available == 0 || fb.address == 0 || fb.bpp != 32
        || fb.width < 640 || fb.height < 480) {
        return false;
    }
    info.address = reinterpret_cast<void*>(static_cast<uintptr_t>(fb.address));
    info.width = fb.width;
    info.height = fb.height;
    info.pitch = fb.pitch;
    info.bpp = fb.bpp;
    info.red_shift = fb.red_shift;
    info.green_shift = fb.green_shift;
    info.blue_shift = fb.blue_shift;
    return true;
}

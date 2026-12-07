#include <boot/boot.hpp>
#include <boot/boot_info.hpp>
#include <stddef.h>

// 由 src/boot/entry.S 在 _start 入口处保存自研 Bootloader 传入的 BootInfo 高半区指针。
extern "C" {
const SimpleosBootInfo* simpleos_boot_info = nullptr;
}

namespace {

static_assert(offsetof(SimpleosBootInfo, hhdm_offset) == 16);
static_assert(offsetof(SimpleosBootInfo, pml4_phys) == 24);
static_assert(offsetof(SimpleosBootInfo, kernel_stack_top) == 48);
static_assert(offsetof(SimpleosBootInfo, kernel_entry) == 56);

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

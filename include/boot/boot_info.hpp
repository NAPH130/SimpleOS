#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// 自研 Bootloader 与 64 位内核共用的启动交接协议（C/C++ 与 32/64 位共用固定宽度字段）。
#define SIMPLEOS_BOOT_INFO_MAGIC    0x53494d504c454f53ULL /* "SIMPLEOS" */
#define SIMPLEOS_BOOT_INFO_VERSION  1u
#define SIMPLEOS_HHDM_OFFSET        0xffff800000000000ULL
#define SIMPLEOS_BOOT_INFO_PHYS     0x00005000u
#define SIMPLEOS_MAX_MEMORY_REGIONS 64u
#define SIMPLEOS_MEM_USABLE         1u

struct SimpleosMemoryRegion {
    uint64_t base;
    uint64_t length;
    uint32_t type;
    uint32_t reserved;
};

struct SimpleosFramebuffer {
    uint64_t address;      /* 高半区 HHDM 虚拟地址 */
    uint64_t phys_address; /* 物理显存地址 */
    uint64_t width;
    uint64_t height;
    uint64_t pitch;
    uint16_t bpp;
    uint8_t red_shift;
    uint8_t green_shift;
    uint8_t blue_shift;
    uint8_t available;     /* 1 表示 VBE 32bpp 线性显存初始化成功 */
    uint16_t reserved;
};

struct SimpleosBootInfo {
    uint64_t magic;
    uint32_t version;
    uint32_t memory_region_count;
    uint64_t hhdm_offset;      /* 偏移 16：供 entry.S 清零 PML4[0] */
    uint64_t pml4_phys;        /* 偏移 24：供 entry.S 清零 PML4[0] */
    uint64_t kernel_phys_base;
    uint64_t kernel_phys_end;
    uint64_t kernel_stack_top;
    uint64_t kernel_entry;
    struct SimpleosFramebuffer framebuffer;
    struct SimpleosMemoryRegion memory_regions[SIMPLEOS_MAX_MEMORY_REGIONS];
};

#ifdef __cplusplus
}
#endif

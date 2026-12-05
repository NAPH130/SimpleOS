/*
 * SimpleOS Stage 2 C 加载器（运行在 32 位保护模式，扁平物理内存视图）
 *
 * 职责：
 *   1. 通过 ATA PIO LBA28 从启动盘读取 kernel.elf 到暂存区（0x200000）；
 *   2. 解析 kernel.elf 的 ELF64 文件头与 PT_LOAD 程序头，拷贝到 0x600000+ 并清零 .bss；
 *   3. 构造 4 级 x86_64 页表（0x100000 起）：
 *      - PML4[0]   ：低 16 MiB 临时恒等映射（供切入长模式瞬间使用，进内核 _start 后立即拆除）
 *      - PML4[256] ：高半区直接映射 HHDM（0xffff800000000000 -> 0..4 GiB，覆盖全部 RAM 与 VBE 显存）
 *      - PML4[511] ：高半区内核映射（0xffffffff80000000+，按 4 KiB 页严格应用 W^X 权限）
 *   4. 整理 BIOS E820 内存地图（剔除 [0, kernel_phys_end) 已占用区域并升序去重）和 VBE 显存信息，
 *      填入 0x5000 处的 SimpleosBootInfo 结构体，交接给 64 位内核。
 */
#include <boot/boot_info.hpp>
#include <stddef.h>
#include <stdint.h>

#define PAGE_SIZE            4096u
#define PAGE_MASK            (PAGE_SIZE - 1u)
#define PT_POOL_BASE         0x00100000u
#define PT_POOL_LIMIT        0x00180000u
#define KERNEL_STACK_TOP_PA  0x00200000u
#define ELF_STAGING_BASE     0x00200000u
#define ELF_STAGING_MAX      0x00400000u /* 最多支持 4 MiB 的 kernel.elf */
#define KERNEL_LOAD_BASE     0x00600000u

#define E820_COUNT_ADDR      0x00006800u
#define E820_ENTRIES_ADDR    0x00006810u
#define VBE_MODE_INFO_ADDR   0x00006200u
#define VBE_OK_ADDR          0x00006300u

#define PTE_PRESENT          (1ULL << 0)
#define PTE_WRITABLE         (1ULL << 1)
#define PTE_LARGE_PAGE       (1ULL << 7)
#define PTE_NO_EXECUTE       (1ULL << 63)
#define PTE_ADDR_MASK        0x000ffffffffff000ULL

struct __attribute__((packed)) RawE820Entry {
    uint64_t base;
    uint64_t length;
    uint32_t type;
    uint32_t acpi;
};

struct __attribute__((packed)) VbeModeInfo {
    uint16_t attributes;
    uint8_t window_a;
    uint8_t window_b;
    uint16_t granularity;
    uint16_t window_size;
    uint16_t segment_a;
    uint16_t segment_b;
    uint32_t win_func_ptr;
    uint16_t pitch;
    uint16_t width;
    uint16_t height;
    uint8_t w_char;
    uint8_t y_char;
    uint8_t planes;
    uint8_t bpp;
    uint8_t banks;
    uint8_t memory_model;
    uint8_t bank_size;
    uint8_t image_pages;
    uint8_t reserved0;
    uint8_t red_mask_size;
    uint8_t red_position;
    uint8_t green_mask_size;
    uint8_t green_position;
    uint8_t blue_mask_size;
    uint8_t blue_position;
    uint8_t rsv_mask_size;
    uint8_t rsv_position;
    uint8_t direct_color_attrs;
    uint32_t framebuffer_phys;
};

struct __attribute__((packed)) Elf64Ehdr {
    uint8_t e_ident[16];
    uint16_t e_type;
    uint16_t e_machine;
    uint32_t e_version;
    uint64_t e_entry;
    uint64_t e_phoff;
    uint64_t e_shoff;
    uint32_t e_flags;
    uint16_t e_ehsize;
    uint16_t e_phentsize;
    uint16_t e_phnum;
    uint16_t e_shentsize;
    uint16_t e_shnum;
    uint16_t e_shstrndx;
};

struct __attribute__((packed)) Elf64Phdr {
    uint32_t p_type;
    uint32_t p_flags;
    uint64_t p_offset;
    uint64_t p_vaddr;
    uint64_t p_paddr;
    uint64_t p_filesz;
    uint64_t p_memsz;
    uint64_t p_align;
};

static uint32_t pt_next_phys = PT_POOL_BASE;

static inline void out8(uint16_t port, uint8_t val) {
    __asm__ volatile("outb %0, %1" : : "a"(val), "Nd"(port));
}

static inline uint8_t in8(uint16_t port) {
    uint8_t val;
    __asm__ volatile("inb %1, %0" : "=a"(val) : "Nd"(port));
    return val;
}

static inline uint16_t in16(uint16_t port) {
    uint16_t val;
    __asm__ volatile("inw %1, %0" : "=a"(val) : "Nd"(port));
    return val;
}

static void mem_zero(void* dst, size_t len) {
    uint8_t* p = (uint8_t*)dst;
    for (size_t i = 0; i < len; ++i) {
        p[i] = 0;
    }
}

static void mem_copy(void* dst, const void* src, size_t len) {
    uint8_t* d = (uint8_t*)dst;
    const uint8_t* s = (const uint8_t*)src;
    for (size_t i = 0; i < len; ++i) {
        d[i] = s[i];
    }
}

/* ── 最小串口诊断输出（Stage 2 出错时可直接在 QEMU 串口看到原因） ── */
static void serial_boot_write(const char* s) {
    while (*s != '\0') {
        while ((in8(0x3f8 + 5) & 0x20u) == 0) {}
        out8(0x3f8, (uint8_t)(*s++));
    }
}

/* ── ATA PIO LBA28 读取启动盘（Primary Master, 0x1f0） ── */
static int ata_wait_not_busy(void) {
    for (uint32_t i = 0; i < 1000000u; ++i) {
        if ((in8(0x1f7) & 0x80u) == 0) {
            return 1;
        }
    }
    return 0;
}

static int ata_wait_drq(void) {
    for (uint32_t i = 0; i < 1000000u; ++i) {
        uint8_t st = in8(0x1f7);
        if ((st & 0x80u) != 0) {
            continue;
        }
        if ((st & 0x21u) != 0) {
            return 0;
        }
        if ((st & 0x08u) != 0) {
            return 1;
        }
    }
    return 0;
}

static int ata_read_sectors(uint32_t lba, uint32_t count, uint8_t* dst) {
    out8(0x3f6, 0x02u); /* 禁用 ATA 中断，使用轮询读取 */
    while (count > 0) {
        uint32_t batch = count > 128u ? 128u : count;
        if (!ata_wait_not_busy()) {
            return 0;
        }
        out8(0x1f6, (uint8_t)(0xe0u | ((lba >> 24) & 0x0fu)));
        out8(0x1f2, (uint8_t)batch);
        out8(0x1f3, (uint8_t)(lba & 0xffu));
        out8(0x1f4, (uint8_t)((lba >> 8) & 0xffu));
        out8(0x1f5, (uint8_t)((lba >> 16) & 0xffu));
        out8(0x1f7, 0x20u); /* READ SECTORS */

        for (uint32_t s = 0; s < batch; ++s) {
            (void)in8(0x3f6);
            (void)in8(0x3f6);
            (void)in8(0x3f6);
            (void)in8(0x3f6);
            if (!ata_wait_drq()) {
                return 0;
            }
            uint16_t* words = (uint16_t*)dst;
            for (uint32_t w = 0; w < 256u; ++w) {
                words[w] = in16(0x1f0);
            }
            dst += 512u;
        }
        lba += batch;
        count -= batch;
    }
    return 1;
}

/* ── 4 级页表构造（从 0x100000 顺序切出 4 KiB 页表页） ── */
static uint64_t* alloc_page_table(uint32_t* out_phys) {
    if (pt_next_phys + PAGE_SIZE > PT_POOL_LIMIT) {
        return NULL;
    }
    uint32_t phys = pt_next_phys;
    pt_next_phys += PAGE_SIZE;
    uint64_t* table = (uint64_t*)(uintptr_t)phys;
    mem_zero(table, PAGE_SIZE);
    if (out_phys != NULL) {
        *out_phys = phys;
    }
    return table;
}

static uint64_t* ensure_child_table(uint64_t* parent, size_t idx) {
    if ((parent[idx] & PTE_PRESENT) != 0) {
        return (uint64_t*)(uintptr_t)(uint32_t)(parent[idx] & PTE_ADDR_MASK);
    }
    uint32_t child_phys = 0;
    uint64_t* child = alloc_page_table(&child_phys);
    if (child == NULL) {
        return NULL;
    }
    parent[idx] = (uint64_t)child_phys | PTE_PRESENT | PTE_WRITABLE;
    return child;
}

static int map_4k_page(uint64_t* pml4, uint64_t vaddr, uint32_t paddr, uint64_t flags) {
    size_t i4 = (size_t)((vaddr >> 39) & 0x1ffu);
    size_t i3 = (size_t)((vaddr >> 30) & 0x1ffu);
    size_t i2 = (size_t)((vaddr >> 21) & 0x1ffu);
    size_t i1 = (size_t)((vaddr >> 12) & 0x1ffu);

    uint64_t* pdpt = ensure_child_table(pml4, i4);
    if (pdpt == NULL) return 0;
    uint64_t* pd = ensure_child_table(pdpt, i3);
    if (pd == NULL) return 0;
    uint64_t* pt = ensure_child_table(pd, i2);
    if (pt == NULL) return 0;

    pt[i1] = ((uint64_t)paddr & PTE_ADDR_MASK) | flags | PTE_PRESENT;
    return 1;
}

/* 使用 2 MiB 大页建立整段线性映射（用于临时低地址恒等映射和 4 GiB HHDM 直接映射）。 */
static int map_2m_range(uint64_t* pml4, uint64_t vbase, uint64_t pbase, uint32_t count_2m) {
    for (uint32_t i = 0; i < count_2m; ++i) {
        uint64_t va = vbase + (uint64_t)i * 0x200000ULL;
        uint64_t pa = pbase + (uint64_t)i * 0x200000ULL;
        size_t i4 = (size_t)((va >> 39) & 0x1ffu);
        size_t i3 = (size_t)((va >> 30) & 0x1ffu);
        size_t i2 = (size_t)((va >> 21) & 0x1ffu);
        uint64_t* pdpt = ensure_child_table(pml4, i4);
        if (pdpt == NULL) return 0;
        uint64_t* pd = ensure_child_table(pdpt, i3);
        if (pd == NULL) return 0;
        pd[i2] = (pa & PTE_ADDR_MASK) | PTE_PRESENT | PTE_WRITABLE | PTE_LARGE_PAGE;
    }
    return 1;
}

/* ── 整理 E820 物理内存地图：只保留 type==1 可用 RAM、剔除 [0, reserved_end)、排序去重 ── */
static void build_clean_memory_map(struct SimpleosBootInfo* info, uint64_t reserved_end) {
    uint32_t raw_count = *(volatile uint32_t*)(uintptr_t)E820_COUNT_ADDR;
    const struct RawE820Entry* raw = (const struct RawE820Entry*)(uintptr_t)E820_ENTRIES_ADDR;
    if (raw_count > SIMPLEOS_MAX_MEMORY_REGIONS) {
        raw_count = SIMPLEOS_MAX_MEMORY_REGIONS;
    }

    struct SimpleosMemoryRegion tmp[SIMPLEOS_MAX_MEMORY_REGIONS];
    uint32_t n = 0;

    for (uint32_t i = 0; i < raw_count; ++i) {
        if (raw[i].type != SIMPLEOS_MEM_USABLE || raw[i].length == 0) {
            continue;
        }
        uint64_t base = raw[i].base;
        uint64_t end = base + raw[i].length;
        if (end < base) {
            end = 0xffffffffULL;
        }
        /* 仅管理 4 GiB HHDM 覆盖范围内的可用物理内存，并完全避开低端保留区与内核镜像区。 */
        if (end > 0x100000000ULL) {
            end = 0x100000000ULL;
        }
        if (base < reserved_end) {
            base = reserved_end;
        }
        base = (base + PAGE_MASK) & ~(uint64_t)PAGE_MASK;
        end = end & ~(uint64_t)PAGE_MASK;
        if (end <= base) {
            continue;
        }
        tmp[n].base = base;
        tmp[n].length = end - base;
        tmp[n].type = SIMPLEOS_MEM_USABLE;
        tmp[n].reserved = 0;
        ++n;
    }

    /* 按起始物理地址升序插入排序 */
    for (uint32_t i = 1; i < n; ++i) {
        struct SimpleosMemoryRegion key = tmp[i];
        uint32_t j = i;
        while (j > 0 && tmp[j - 1].base > key.base) {
            tmp[j] = tmp[j - 1];
            --j;
        }
        tmp[j] = key;
    }

    /* 合并重叠或紧邻的可用区间，确保满足物理页帧分配器的升序不重叠前置条件 */
    uint32_t out = 0;
    for (uint32_t i = 0; i < n; ++i) {
        if (out > 0) {
            uint64_t prev_end = info->memory_regions[out - 1].base
                + info->memory_regions[out - 1].length;
            uint64_t cur_end = tmp[i].base + tmp[i].length;
            if (tmp[i].base <= prev_end) {
                if (cur_end > prev_end) {
                    info->memory_regions[out - 1].length =
                        cur_end - info->memory_regions[out - 1].base;
                }
                continue;
            }
        }
        info->memory_regions[out++] = tmp[i];
    }
    info->memory_region_count = out;
}

int stage2_main(uint32_t kernel_lba, uint32_t kernel_sectors) {
    if (kernel_sectors == 0 || kernel_sectors * 512u > ELF_STAGING_MAX) {
        serial_boot_write("[BOOT ERROR] Invalid kernel size.\r\n");
        return 0;
    }

    /* 1. 从启动盘读入完整 kernel.elf 到 0x200000 暂存区 */
    uint8_t* elf_buf = (uint8_t*)(uintptr_t)ELF_STAGING_BASE;
    if (!ata_read_sectors(kernel_lba, kernel_sectors, elf_buf)) {
        serial_boot_write("[BOOT ERROR] ATA read kernel.elf failed.\r\n");
        return 0;
    }

    /* 2. 校验 ELF64 文件头（x86_64 ET_EXEC） */
    const struct Elf64Ehdr* ehdr = (const struct Elf64Ehdr*)elf_buf;
    if (ehdr->e_ident[0] != 0x7fu || ehdr->e_ident[1] != 'E'
        || ehdr->e_ident[2] != 'L' || ehdr->e_ident[3] != 'F'
        || ehdr->e_ident[4] != 2u || ehdr->e_machine != 62u
        || ehdr->e_phentsize != sizeof(struct Elf64Phdr) || ehdr->e_phnum == 0) {
        serial_boot_write("[BOOT ERROR] Invalid ELF64 kernel header.\r\n");
        return 0;
    }

    /* 3. 初始化 4 级页表根 PML4，建立低 16 MiB 恒等映射 + 4 GiB HHDM 直接映射 */
    pt_next_phys = PT_POOL_BASE;
    uint32_t pml4_phys = 0;
    uint64_t* pml4 = alloc_page_table(&pml4_phys);
    if (pml4 == NULL) {
        serial_boot_write("[BOOT ERROR] Page table pool exhausted.\r\n");
        return 0;
    }
    /* 低 16 MiB 恒等映射（8 * 2 MiB），切入 64 位后由内核 _start 立刻清零 PML4[0] 拆除 */
    if (!map_2m_range(pml4, 0, 0, 8u)) {
        return 0;
    }
    /* 高半区 HHDM（0xffff800000000000 -> 0..4 GiB，共 2048 个 2 MiB 大页），覆盖全部 RAM 与 PCI 显存 */
    if (!map_2m_range(pml4, SIMPLEOS_HHDM_OFFSET, 0, 2048u)) {
        return 0;
    }

    /* 4. 逐段装载 kernel.elf 的 PT_LOAD 到物理地址 0x600000+，并按 W^X 映射到高半区虚拟地址 */
    const struct Elf64Phdr* phdrs = (const struct Elf64Phdr*)(elf_buf + (uint32_t)ehdr->e_phoff);
    uint32_t next_kernel_phys = KERNEL_LOAD_BASE;
    for (uint16_t i = 0; i < ehdr->e_phnum; ++i) {
        const struct Elf64Phdr* ph = &phdrs[i];
        if (ph->p_type != 1u || ph->p_memsz == 0) {
            continue;
        }
        uint64_t seg_vstart = ph->p_vaddr & ~(uint64_t)PAGE_MASK;
        uint64_t seg_vend = (ph->p_vaddr + ph->p_memsz + PAGE_MASK) & ~(uint64_t)PAGE_MASK;
        uint32_t seg_pages = (uint32_t)((seg_vend - seg_vstart) / PAGE_SIZE);
        uint32_t seg_pbase = next_kernel_phys;
        next_kernel_phys += seg_pages * PAGE_SIZE;

        /* 先清零整段物理页（使 .bss 自动全 0），再拷入文件中的 p_filesz 字节 */
        mem_zero((void*)(uintptr_t)seg_pbase, seg_pages * PAGE_SIZE);
        uint32_t vaddr_offset = (uint32_t)(ph->p_vaddr - seg_vstart);
        if (ph->p_filesz > 0) {
            mem_copy((uint8_t*)(uintptr_t)seg_pbase + vaddr_offset,
                     elf_buf + (uint32_t)ph->p_offset,
                     (size_t)ph->p_filesz);
        }

        /* 按 ELF 段权限应用页表标志：PF_W(2) -> 可写，无 PF_X(1) -> 禁止执行 NX */
        uint64_t pte_flags = 0;
        if ((ph->p_flags & 2u) != 0) {
            pte_flags |= PTE_WRITABLE;
        }
        if ((ph->p_flags & 1u) == 0) {
            pte_flags |= PTE_NO_EXECUTE;
        }
        for (uint32_t p = 0; p < seg_pages; ++p) {
            if (!map_4k_page(pml4, seg_vstart + (uint64_t)p * PAGE_SIZE,
                             seg_pbase + p * PAGE_SIZE, pte_flags)) {
                serial_boot_write("[BOOT ERROR] Kernel segment mapping failed.\r\n");
                return 0;
            }
        }
    }

    /* 5. 填充 0x5000 处的 SimpleosBootInfo 交接结构体 */
    struct SimpleosBootInfo* info = (struct SimpleosBootInfo*)(uintptr_t)SIMPLEOS_BOOT_INFO_PHYS;
    mem_zero(info, sizeof(*info));
    info->magic = SIMPLEOS_BOOT_INFO_MAGIC;
    info->version = SIMPLEOS_BOOT_INFO_VERSION;
    info->hhdm_offset = SIMPLEOS_HHDM_OFFSET;
    info->pml4_phys = pml4_phys;
    info->kernel_phys_base = KERNEL_LOAD_BASE;
    info->kernel_phys_end = next_kernel_phys;
    info->kernel_stack_top = SIMPLEOS_HHDM_OFFSET + KERNEL_STACK_TOP_PA;
    info->kernel_entry = ehdr->e_entry;

    /* 填入 BIOS VBE 探测到的 32 位线性显存信息 */
    if (*(volatile uint32_t*)(uintptr_t)VBE_OK_ADDR != 0) {
        const struct VbeModeInfo* mode = (const struct VbeModeInfo*)(uintptr_t)VBE_MODE_INFO_ADDR;
        info->framebuffer.phys_address = mode->framebuffer_phys;
        info->framebuffer.address = SIMPLEOS_HHDM_OFFSET + (uint64_t)mode->framebuffer_phys;
        info->framebuffer.width = mode->width;
        info->framebuffer.height = mode->height;
        info->framebuffer.pitch = mode->pitch;
        info->framebuffer.bpp = mode->bpp;
        info->framebuffer.red_shift = mode->red_position;
        info->framebuffer.green_shift = mode->green_position;
        info->framebuffer.blue_shift = mode->blue_position;
        info->framebuffer.available = 1;
    }

    /* 整理 E820 物理内存地图，排除 [0, next_kernel_phys) 全部保留与内核区 */
    build_clean_memory_map(info, next_kernel_phys);
    if (info->memory_region_count == 0) {
        serial_boot_write("[BOOT ERROR] No usable E820 RAM found.\r\n");
        return 0;
    }
    return 1;
}

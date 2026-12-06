#pragma once

#include <stddef.h>
#include <stdint.h>

namespace mm {
class AddressSpace;
}

namespace loader {

struct ElfSegmentInfo {
    uintptr_t vaddr = 0;
    uint64_t offset = 0;
    uint64_t filesz = 0;
    uint64_t memsz = 0;
    uint32_t flags = 0;
};

struct ElfInfo {
    static constexpr size_t max_segments = 8;
    uint16_t type = 0;
    uint16_t machine = 0;
    uintptr_t entry = 0;
    uint64_t phoff = 0;
    uint16_t phnum = 0;
    uint16_t load_segment_count = 0;
    ElfSegmentInfo segments[max_segments]{};
};

// 解析并校验完整 ELF64 映像的文件头与程序头表，返回摘要信息。不修改任何地址空间。
[[nodiscard]] bool inspect_elf(const void* image, size_t image_size, ElfInfo& info);

// 仅基于文件前 header_size 字节（须覆盖 ELF64 头与程序头表）和文件总长 total_file_size 做完整校验，
// 供 GUI 预览标签页在不整文件读入堆内存的前提下解析 ELF64 摘要与各 PT_LOAD 段。
[[nodiscard]] bool inspect_elf_header(const void* header_bytes, size_t header_size,
                                      size_t total_file_size, ElfInfo& info);

// 向串口打印 ELF64 文件头与所有可装载程序头（PT_LOAD）的内部组织结构。
[[nodiscard]] bool dump_elf_info(const char* label, const void* image, size_t image_size);

// 校验 ELF64 可执行文件并将所有 PT_LOAD 段按权限映射到 address_space，自动清零 .bss，
// 通过 entry 返回用户态入口地址。任一步失败时回滚已映射段。
[[nodiscard]] bool load_elf(const void* image, size_t image_size,
                            mm::AddressSpace& address_space, uintptr_t& entry);

}

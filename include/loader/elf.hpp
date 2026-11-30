#pragma once

#include <stddef.h>
#include <stdint.h>

namespace mm {
class AddressSpace;
}

namespace loader {

struct ElfInfo {
    uint16_t type = 0;
    uint16_t machine = 0;
    uintptr_t entry = 0;
    uint64_t phoff = 0;
    uint16_t phnum = 0;
    uint16_t load_segment_count = 0;
};

// 解析并校验 ELF64 文件头与程序头表，返回摘要信息。不修改任何地址空间。
[[nodiscard]] bool inspect_elf(const void* image, size_t image_size, ElfInfo& info);

// 向串口打印 ELF64 文件头与所有可装载程序头（PT_LOAD）的内部组织结构。
[[nodiscard]] bool dump_elf_info(const char* label, const void* image, size_t image_size);

// 校验 ELF64 可执行文件并将所有 PT_LOAD 段按权限映射到 address_space，自动清零 .bss，
// 通过 entry 返回用户态入口地址。任一步失败时回滚已映射段。
[[nodiscard]] bool load_elf(const void* image, size_t image_size,
                            mm::AddressSpace& address_space, uintptr_t& entry);

}

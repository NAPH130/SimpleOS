#include <arch/x86_64/paging.hpp>
#include <gui/desktop.hpp>
#include <kernel/console.hpp>
#include <loader/elf.hpp>
#include <mm/address_space.hpp>
#include <mm/memory.hpp>

namespace loader {
namespace {

struct [[gnu::packed]] Elf64Ehdr {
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

struct [[gnu::packed]] Elf64Phdr {
    uint32_t p_type;
    uint32_t p_flags;
    uint64_t p_offset;
    uint64_t p_vaddr;
    uint64_t p_paddr;
    uint64_t p_filesz;
    uint64_t p_memsz;
    uint64_t p_align;
};

static_assert(sizeof(Elf64Ehdr) == 64);
static_assert(sizeof(Elf64Phdr) == 56);

constexpr uint8_t elf_class_64 = 2;
constexpr uint8_t elf_data_lsb = 1;
constexpr uint8_t elf_version_current = 1;
constexpr uint16_t et_exec = 2;
constexpr uint16_t em_x86_64 = 62;
constexpr uint32_t pt_load = 1;
constexpr uint32_t pf_x = 1;
constexpr uint32_t pf_w = 2;
constexpr uint32_t pf_r = 4;
constexpr size_t max_load_segments = 16;

bool validate_header(const uint8_t* bytes, size_t image_size, const Elf64Ehdr*& ehdr) {
    if (bytes == nullptr || image_size < sizeof(Elf64Ehdr)) {
        return false;
    }
    ehdr = reinterpret_cast<const Elf64Ehdr*>(bytes);
    if (ehdr->e_ident[0] != 0x7fu || ehdr->e_ident[1] != 'E'
        || ehdr->e_ident[2] != 'L' || ehdr->e_ident[3] != 'F') {
        return false;
    }
    if (ehdr->e_ident[4] != elf_class_64 || ehdr->e_ident[5] != elf_data_lsb
        || ehdr->e_ident[6] != elf_version_current) {
        return false;
    }
    if (ehdr->e_type != et_exec || ehdr->e_machine != em_x86_64
        || ehdr->e_phentsize != sizeof(Elf64Phdr) || ehdr->e_phnum == 0) {
        return false;
    }
    const size_t ph_table_bytes = static_cast<size_t>(ehdr->e_phnum) * sizeof(Elf64Phdr);
    if (ehdr->e_phoff > image_size || ph_table_bytes > image_size - ehdr->e_phoff) {
        return false;
    }
    return true;
}

bool copy_to_address_space(const mm::AddressSpace& space, uintptr_t vaddr,
                           const uint8_t* source, size_t size) {
    constexpr size_t page_size = x86_64::paging::page_size;
    size_t copied = 0;
    while (copied < size) {
        const uintptr_t current_vaddr = vaddr + copied;
        const uintptr_t page = current_vaddr & ~(page_size - 1);
        const size_t page_offset = current_vaddr - page;
        const size_t avail = page_size - page_offset;
        const size_t remaining = size - copied;
        const size_t chunk = avail < remaining ? avail : remaining;

        uintptr_t frame = 0;
        if (!space.physical_frame(page, frame)) {
            return false;
        }
        auto* dst = static_cast<uint8_t*>(mm::physical_to_virtual(frame)) + page_offset;
        for (size_t i = 0; i < chunk; ++i) {
            dst[i] = source[copied + i];
        }
        copied += chunk;
    }
    return true;
}

}

bool inspect_elf_header(const void* header_bytes, size_t header_size,
                        size_t total_file_size, ElfInfo& info) {
    const auto* bytes = static_cast<const uint8_t*>(header_bytes);
    const Elf64Ehdr* ehdr = nullptr;
    if (total_file_size < header_size || !validate_header(bytes, header_size, ehdr)) {
        return false;
    }

    const auto* phdrs = reinterpret_cast<const Elf64Phdr*>(bytes + ehdr->e_phoff);
    ElfInfo parsed{};
    for (uint16_t i = 0; i < ehdr->e_phnum; ++i) {
        if (phdrs[i].p_type == pt_load && phdrs[i].p_memsz > 0) {
            if (phdrs[i].p_filesz > phdrs[i].p_memsz
                || phdrs[i].p_offset > total_file_size
                || phdrs[i].p_filesz > total_file_size - phdrs[i].p_offset) {
                return false;
            }
            if (parsed.load_segment_count < ElfInfo::max_segments) {
                auto& seg = parsed.segments[parsed.load_segment_count];
                seg.vaddr = static_cast<uintptr_t>(phdrs[i].p_vaddr);
                seg.offset = phdrs[i].p_offset;
                seg.filesz = phdrs[i].p_filesz;
                seg.memsz = phdrs[i].p_memsz;
                seg.flags = phdrs[i].p_flags;
            }
            ++parsed.load_segment_count;
        }
    }
    if (parsed.load_segment_count == 0) {
        return false;
    }

    parsed.type = ehdr->e_type;
    parsed.machine = ehdr->e_machine;
    parsed.entry = static_cast<uintptr_t>(ehdr->e_entry);
    parsed.phoff = ehdr->e_phoff;
    parsed.phnum = ehdr->e_phnum;
    info = parsed;
    return true;
}

bool inspect_elf(const void* image, size_t image_size, ElfInfo& info) {
    return inspect_elf_header(image, image_size, image_size, info);
}

bool dump_elf_info(const char* label, const void* image, size_t image_size) {
    ElfInfo info{};
    if (!inspect_elf(image, image_size, info)) {
        return false;
    }
    const auto* bytes = static_cast<const uint8_t*>(image);
    const auto* ehdr = reinterpret_cast<const Elf64Ehdr*>(bytes);
    const auto* phdrs = reinterpret_cast<const Elf64Phdr*>(bytes + ehdr->e_phoff);

    kprintf_log(LogLevel::INFO,
                "ELF64 %s: type=%u (ET_EXEC), machine=%u (x86_64), entry=%p, phnum=%u (PT_LOAD=%u)\n",
                label != nullptr ? label : "<image>", info.type, info.machine,
                reinterpret_cast<void*>(info.entry), info.phnum, info.load_segment_count);
    for (uint16_t i = 0; i < ehdr->e_phnum; ++i) {
        if (phdrs[i].p_type != pt_load) {
            continue;
        }
        const uint32_t f = phdrs[i].p_flags;
        kprintf("  PT_LOAD[%u]: vaddr=%p, offset=0x%x, filesz=%u, memsz=%u, flags=%c%c%c\n",
                i, reinterpret_cast<void*>(phdrs[i].p_vaddr),
                static_cast<unsigned>(phdrs[i].p_offset),
                static_cast<unsigned>(phdrs[i].p_filesz),
                static_cast<unsigned>(phdrs[i].p_memsz),
                (f & pf_r) ? 'R' : '-', (f & pf_w) ? 'W' : '-', (f & pf_x) ? 'X' : '-');
    }
    return true;
}

bool load_elf(const void* image, size_t image_size,
              mm::AddressSpace& address_space, uintptr_t& entry) {
    const auto* bytes = static_cast<const uint8_t*>(image);
    const Elf64Ehdr* ehdr = nullptr;
    if (!validate_header(bytes, image_size, ehdr)) {
        return false;
    }

    constexpr size_t page_size = x86_64::paging::page_size;
    constexpr uintptr_t page_mask = page_size - 1;
    const auto* phdrs = reinterpret_cast<const Elf64Phdr*>(bytes + ehdr->e_phoff);

    uintptr_t mapped_bases[max_load_segments]{};
    size_t mapped_count = 0;
    bool entry_in_executable = false;

    auto rollback = [&]() {
        while (mapped_count > 0) {
            (void)address_space.release(mapped_bases[--mapped_count]);
        }
    };

    for (uint16_t i = 0; i < ehdr->e_phnum; ++i) {
        const Elf64Phdr& seg = phdrs[i];
        if (seg.p_type != pt_load || seg.p_memsz == 0) {
            continue;
        }
        if (mapped_count >= max_load_segments || seg.p_filesz > seg.p_memsz
            || seg.p_offset > image_size || seg.p_filesz > image_size - seg.p_offset
            || seg.p_vaddr > UINTPTR_MAX - seg.p_memsz) {
            rollback();
            return false;
        }

        const uintptr_t seg_begin = static_cast<uintptr_t>(seg.p_vaddr) & ~page_mask;
        const uintptr_t raw_end = static_cast<uintptr_t>(seg.p_vaddr + seg.p_memsz);
        if (raw_end > UINTPTR_MAX - page_mask) {
            rollback();
            return false;
        }
        const uintptr_t seg_end = (raw_end + page_mask) & ~page_mask;
        const size_t seg_size = seg_end - seg_begin;

        // 遵循 W^X 原则：不允许同时可写且可执行；可写段启用 NX，代码段保持只读可执行。
        if ((seg.p_flags & (pf_w | pf_x)) == (pf_w | pf_x)) {
            rollback();
            return false;
        }
        const auto access = (seg.p_flags & pf_w) != 0
            ? x86_64::paging::UserPageAccess::read_write
            : x86_64::paging::UserPageAccess::read_execute;

        if (!address_space.map_fixed(seg_begin, seg_size, access)) {
            rollback();
            return false;
        }
        mapped_bases[mapped_count++] = seg_begin;

        // map_user_page 已将所有新页清零，因此 p_memsz > p_filesz 的 .bss 尾段天然全 0。
        if (seg.p_filesz > 0
            && !copy_to_address_space(address_space, static_cast<uintptr_t>(seg.p_vaddr),
                                      bytes + seg.p_offset, static_cast<size_t>(seg.p_filesz))) {
            rollback();
            return false;
        }

        if ((seg.p_flags & pf_x) != 0
            && ehdr->e_entry >= seg.p_vaddr && ehdr->e_entry < seg.p_vaddr + seg.p_memsz) {
            entry_in_executable = true;
        }
    }

    if (mapped_count == 0 || !entry_in_executable) {
        rollback();
        return false;
    }

    entry = static_cast<uintptr_t>(ehdr->e_entry);
    gui::desktop::debug_log("ELF64 load ok: entry=%p segments=%u",
                            reinterpret_cast<void*>(entry), static_cast<unsigned>(mapped_count));
    return true;
}

}

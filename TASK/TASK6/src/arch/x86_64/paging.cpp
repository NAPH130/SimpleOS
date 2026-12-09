#include <arch/x86_64/paging.hpp>
#include <arch/x86_64/cpu.hpp>
#include <kernel/console.hpp>
#include <mm/memory.hpp>

namespace x86_64::paging {
namespace {

constexpr unsigned page_shift = 12;
constexpr unsigned index_bits = 9;
constexpr size_t entries_per_table = page_size / sizeof(uint64_t);
constexpr size_t max_levels = 5;
constexpr uint64_t user_page_flags = page_present | page_user;
constexpr uint64_t large_page = 1ull << 7;
// 位 9/10 由软件使用：位 9 表示数据帧归本页表独占；位 10 表示跨进程共享数据帧（由 IPC 引用计数回收）。
constexpr uint64_t owned_entry = 1ull << 9;
constexpr uint64_t shared_entry = 1ull << 10;
constexpr uint64_t owned_leaf_flags = user_page_flags | owned_entry;
constexpr uint64_t shared_leaf_flags = user_page_flags | shared_entry;
constexpr uint64_t owned_table_flags = user_page_flags | page_writable | owned_entry;

struct PageTable {
    uintptr_t root;       // 顶层页表的物理地址，可与当前 CR3 不同。
    unsigned root_shift;  // 四级页表为 39，五级页表为 48。

    uintptr_t user_limit() const {
        return uintptr_t{1} << (root_shift + index_bits - 1);
    }

    uint64_t* entries(uintptr_t physical_address) const {
        return static_cast<uint64_t*>(mm::physical_to_virtual(physical_address));
    }
};

// 保存当前访问路径，以便撤销叶子表项后从底向顶回收空表。
struct PagePath {
    uint64_t* slots[max_levels];
    size_t depth = 0;
    unsigned shift = 0;

    uint64_t& last() const {
        return *slots[depth - 1];
    }
};

uintptr_t read_cr4() {
    uintptr_t cr4;
    asm volatile("mov %%cr4, %0" : "=r"(cr4));
    return cr4;
}

bool page_table_for(uintptr_t root, uintptr_t cr4, PageTable& table) {
    if (table.entries(root) == nullptr) {
        return false;
    }
    constexpr uintptr_t la57 = 1ull << 12;
    table.root_shift = (cr4 & la57) != 0 ? 48 : 39;

    table.root = root;
    return true;
}

bool is_large_page(uint64_t entry, unsigned shift) {
    return (shift == 21 || shift == 30) && (entry & large_page) != 0;
}

bool user_page_accessible(const PageTable& table, uintptr_t address, bool require_writable) {
    const uint64_t required = user_page_flags | (require_writable ? page_writable : 0);
    uintptr_t physical_table = table.root;
    for (unsigned shift = table.root_shift; ; shift -= index_bits) {
        const uint64_t entry = table.entries(physical_table)[page_index(address, shift)];
        // 每一级都须允许用户访问（写校验时每一级还须具备可写权限）。2 MiB 和 1 GiB 大页提前结束遍历。
        if ((entry & required) != required) {
            return false;
        }
        if (shift == page_shift || is_large_page(entry, shift)) {
            return true;
        }
        physical_table = entry & page_address_mask;
    }
}

bool find_user_path(const PageTable& table, uintptr_t address, PagePath& path) {
    if (address == 0 || address >= table.user_limit() || (address & (page_size - 1)) != 0) {
        return false;
    }

    uintptr_t physical_table = table.root;
    for (unsigned shift = table.root_shift; ; shift -= index_bits) {
        uint64_t& entry = table.entries(physical_table)[page_index(address, shift)];
        path.slots[path.depth++] = &entry;
        path.shift = shift;
        if (entry == 0 || shift == page_shift) {
            return true;
        }
        // 只沿自有的用户分支继续。引导器映射、保留的非零项和大页都不会被覆盖。
        if ((entry & owned_table_flags) != owned_table_flags || is_large_page(entry, shift)) {
            return false;
        }
        physical_table = entry & page_address_mask;
    }
}

bool find_managed_leaf(const PageTable& table, uintptr_t address, PagePath& path) {
    if (!find_user_path(table, address, path) || path.shift != page_shift) {
        return false;
    }
    const uint64_t leaf = path.last();
    return (leaf & owned_leaf_flags) == owned_leaf_flags
        || (leaf & shared_leaf_flags) == shared_leaf_flags;
}

uint64_t data_page_flags() {
    // IA32_EFER.NXE 启用后，表项的第 63 位才能用作禁止执行。
    constexpr uint32_t efer_msr = 0xc0000080;
    constexpr uint32_t nxe = 1u << 11;
    uint32_t low, high;
    asm volatile("rdmsr" : "=a"(low), "=d"(high) : "c"(efer_msr));
    return page_writable | ((low & nxe) != 0 ? page_no_execute : 0);
}

bool table_empty(const uint64_t* entries) {
    for (size_t index = 0; index < entries_per_table; ++index) {
        if (entries[index] != 0) {
            return false;
        }
    }
    return true;
}

void invalidate_page(uintptr_t address) {
    // 内存约束让清除或写入表项发生在失效指令之前。
    asm volatile("invlpg (%0)" : : "r"(address) : "memory");
}

void release_frames(const uintptr_t* frames, size_t count) {
    while (count != 0) {
        if (!mm::free_frame(frames[--count])) {
            // 这里的帧已确认属于本模块。释放失败表示内部所有权记录不一致。
            kprintf_log(LogLevel::ERROR, "Cannot release a frame owned by user paging.\n");
            halt();
        }
    }
}

}

uintptr_t read_cr3() {
    uintptr_t cr3;
    asm volatile("mov %%cr3, %0" : "=r"(cr3) : : "memory");
    return cr3;
}

void write_cr3(uintptr_t value) {
    // 每次显式切换都允许 CPU 清除旧的非全局转换。
    asm volatile("mov %0, %%cr3" : : "r"(value) : "memory");
}

uintptr_t current_page_table_root() {
    return read_cr3() & page_address_mask;
}

bool create_user_page_table(uintptr_t& root) {
    PageTable kernel;
    uintptr_t frame;
    if (!page_table_for(current_page_table_root(), read_cr4(), kernel) || !mm::allocate_frame(frame)) {
        return false;
    }

    auto* entries = kernel.entries(frame);
    const auto* kernel_entries = kernel.entries(kernel.root);
    constexpr size_t half = entries_per_table / 2;
    for (size_t index = 0; index < half; ++index) {
        entries[index] = 0;
    }
    for (size_t index = half; index < entries_per_table; ++index) {
        // 只复制顶层引用，内核高半区的下级页表保持共享。用户权限从顶层禁止。
        entries[index] = kernel_entries[index] & ~page_user;
    }
    root = frame;
    return true;
}

bool destroy_user_page_table(uintptr_t root) {
    PageTable table;
    if (root == current_page_table_root() || !page_table_for(root, read_cr4(), table)) {
        return false;
    }
    const auto* entries = table.entries(root);
    for (size_t index = 0; index < entries_per_table / 2; ++index) {
        if (entries[index] != 0) {
            return false;
        }
    }
    return mm::free_frame(root);
}

bool find_user_range(uintptr_t begin, uintptr_t end, size_t size, uintptr_t& virtual_address) {
    return find_user_range(current_page_table_root(), begin, end, size, virtual_address);
}

bool find_user_range(uintptr_t root, uintptr_t begin, uintptr_t end, size_t size,
                     uintptr_t& virtual_address) {
    PageTable table;
    if (begin == 0 || begin >= end || size == 0 || size > end - begin
        || ((begin | end | size) & (page_size - 1)) != 0
        || !page_table_for(root, read_cr4(), table) || end > table.user_limit()) {
        return false;
    }

    uintptr_t start = begin;
    for (uintptr_t cursor = begin; cursor < end && size <= end - start;) {
        PagePath path;
        const bool available = find_user_path(table, cursor, path) && path.last() == 0;
        // 空表项覆盖的整段都可用。遇到本模块不能修改的分支，也按它的覆盖范围跳过。
        const uintptr_t span = uintptr_t{1} << path.shift;
        cursor = (cursor & ~(span - 1)) + span;
        if (!available) {
            start = cursor;
        } else if (cursor - start >= size) {
            virtual_address = start;
            return true;
        }
    }
    return false;
}

bool user_buffer_accessible(uintptr_t address, size_t size, bool require_writable) {
    if (size == 0) {
        return true;
    }

    const uintptr_t cr4 = read_cr4();
    constexpr uintptr_t smap = 1ull << 21;
    constexpr uintptr_t pke = 1ull << 22;
    PageTable table;
    // 当前内核直接访问用户指针，启用 SMAP 或保护键后需要专门的用户访问路径。
    if ((cr4 & (smap | pke)) != 0 || !page_table_for(current_page_table_root(), cr4, table)) {
        return false;
    }
    const uintptr_t user_limit = table.user_limit();
    // SimpleOS 把用户空间置于低半区。用减法检查区间，避免地址加长度溢出。
    if (address == 0 || address >= user_limit || size > user_limit - address) {
        return false;
    }

    const uintptr_t last_page = (address + size - 1) & ~(page_size - 1);
    for (uintptr_t page = address & ~(page_size - 1); page <= last_page; page += page_size) {
        if (!user_page_accessible(table, page, require_writable)) {
            return false;
        }
    }
    return true;
}

bool user_buffer_readable(uintptr_t address, size_t size) {
    return user_buffer_accessible(address, size, false);
}

bool user_buffer_writable(uintptr_t address, size_t size) {
    return user_buffer_accessible(address, size, true);
}

bool map_user_page(uintptr_t virtual_address, UserPageAccess access, uintptr_t& physical_address) {
    return map_user_page(current_page_table_root(), virtual_address, access, physical_address);
}

bool map_user_page(uintptr_t root, uintptr_t virtual_address, UserPageAccess access,
                   uintptr_t& physical_address) {
    PageTable table;
    PagePath path;
    if (!page_table_for(root, read_cr4(), table) || !find_user_path(table, virtual_address, path)
        || path.last() != 0) {
        return false;
    }

    // 从第一个空表项往下需要一张数据页，以及每个缺失层级的一张页表页。
    // 在发布新分支前先申请全部帧。失败时可以直接归还，现有页表还没有被修改。
    uintptr_t frames[max_levels];
    const size_t needed = 1 + (path.shift - page_shift) / index_bits;
    for (size_t index = 0; index < needed; ++index) {
        if (!mm::allocate_frame(frames[index])) {
            release_frames(frames, index);
            return false;
        }
        auto* contents = table.entries(frames[index]);
        for (size_t word = 0; word < entries_per_table; ++word) {
            contents[word] = 0;
        }
    }

    uint64_t entry = frames[0] | owned_leaf_flags;
    if (access == UserPageAccess::read_write) {
        entry |= data_page_flags();
    }
    // 从叶子向上连接新页表。最终一次写入 path.last()，让整个分支对 CPU 可见。
    for (size_t index = 1; index < needed; ++index) {
        const unsigned shift = page_shift + (index - 1) * index_bits;
        table.entries(frames[index])[page_index(virtual_address, shift)] = entry;
        entry = frames[index] | owned_table_flags;
    }
    path.last() = entry;
    if (root == current_page_table_root()) {
        invalidate_page(virtual_address);
    }
    physical_address = frames[0];
    return true;
}

bool map_user_shared_page(uintptr_t root, uintptr_t virtual_address,
                          uintptr_t physical_frame, UserPageAccess access) {
    if (physical_frame == 0 || (physical_frame & (page_size - 1)) != 0) {
        return false;
    }
    PageTable table;
    PagePath path;
    if (!page_table_for(root, read_cr4(), table) || !find_user_path(table, virtual_address, path)
        || path.last() != 0) {
        return false;
    }

    // 仅分配缺失的中间页表页；叶子直接指向外部共享物理页帧，不改动其已有内容。
    uintptr_t tables[max_levels];
    const size_t needed_tables = (path.shift - page_shift) / index_bits;
    for (size_t index = 0; index < needed_tables; ++index) {
        if (!mm::allocate_frame(tables[index])) {
            release_frames(tables, index);
            return false;
        }
        auto* contents = table.entries(tables[index]);
        for (size_t word = 0; word < entries_per_table; ++word) {
            contents[word] = 0;
        }
    }

    uint64_t entry = physical_frame | shared_leaf_flags;
    if (access == UserPageAccess::read_write) {
        entry |= data_page_flags();
    }
    for (size_t index = 0; index < needed_tables; ++index) {
        const unsigned shift = page_shift + index * index_bits;
        table.entries(tables[index])[page_index(virtual_address, shift)] = entry;
        entry = tables[index] | owned_table_flags;
    }
    path.last() = entry;
    if (root == current_page_table_root()) {
        invalidate_page(virtual_address);
    }
    return true;
}

bool unmap_user_page(uintptr_t virtual_address) {
    return unmap_user_page(current_page_table_root(), virtual_address);
}

bool unmap_user_page(uintptr_t root, uintptr_t virtual_address) {
    PageTable table;
    PagePath path;
    if (!page_table_for(root, read_cr4(), table) || !find_managed_leaf(table, virtual_address, path)) {
        return false;
    }

    uintptr_t frames[max_levels];
    size_t count = 0;
    const uint64_t leaf = path.last();
    if ((leaf & owned_entry) != 0) {
        frames[count++] = leaf & page_address_mask;
    }
    path.last() = 0;
    for (size_t level = path.depth - 1; level != 0; --level) {
        uint64_t& parent = *path.slots[level - 1];
        const uintptr_t child_frame = parent & page_address_mask;
        if (!table_empty(table.entries(child_frame))) {
            break;
        }
        parent = 0;
        frames[count++] = child_frame;
    }

    // 先撤掉叶子和空分支，再让旧转换失效。此后才能把物理帧交给其他调用者。
    if (root == current_page_table_root()) {
        invalidate_page(virtual_address);
    }
    release_frames(frames, count);
    return true;
}

bool user_page_frame(uintptr_t virtual_address, uintptr_t& physical_address) {
    return user_page_frame(current_page_table_root(), virtual_address, physical_address);
}

bool user_page_frame(uintptr_t root, uintptr_t virtual_address, uintptr_t& physical_address) {
    PageTable table;
    PagePath path;
    if (!page_table_for(root, read_cr4(), table) || !find_managed_leaf(table, virtual_address, path)) {
        return false;
    }
    physical_address = path.last() & page_address_mask;
    return true;
}

}

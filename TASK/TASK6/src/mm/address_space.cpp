#include <arch/x86_64/cpu.hpp>
#include <kernel/console.hpp>
#include <kernel/ipc.hpp>
#include <mm/address_space.hpp>
#include <mm/memory.hpp>
#include <new>

namespace mm {
namespace {

namespace paging = x86_64::paging;
constexpr uintptr_t page_mask = paging::page_size - 1;

[[noreturn]] void ownership_error() {
    kprintf_log(LogLevel::ERROR, "Address space ownership is inconsistent.\n");
    x86_64::halt();
}

}

struct AddressSpace::Region {
    uintptr_t base;
    size_t size; // 对齐后的字节数。
    Region* next;
    bool user_allocation;
    uint32_t shm_slot; // kernel::ipc::invalid_shm_slot 表示普通私有页，其余表示共享内存槽号。
};

AddressSpace::AddressSpace(uintptr_t begin, uintptr_t end, uintptr_t root, Mode mode)
    : begin_(begin), end_(end), root_(root), mode_(mode) {}

AddressSpace::AddressSpace(AddressSpace&& other) noexcept
    : begin_(other.begin_), end_(other.end_), root_(other.root_),
      mode_(other.mode_), regions_(other.regions_) {
    other.begin_ = 0;
    other.end_ = 0;
    other.root_ = 0;
    other.mode_ = Mode::invalid;
    other.regions_ = nullptr;
}

AddressSpace& AddressSpace::operator=(AddressSpace&& other) noexcept {
    if (this != &other) {
        if (!destroy()) {
            ownership_error();
        }
        begin_ = other.begin_;
        end_ = other.end_;
        root_ = other.root_;
        mode_ = other.mode_;
        regions_ = other.regions_;
        other.begin_ = 0;
        other.end_ = 0;
        other.root_ = 0;
        other.mode_ = Mode::invalid;
        other.regions_ = nullptr;
    }
    return *this;
}

AddressSpace::~AddressSpace() {
    if (!destroy()) {
        ownership_error();
    }
}

AddressSpace AddressSpace::create_user(uintptr_t begin, uintptr_t end) {
    uintptr_t root = 0;
    const auto mode = paging::create_user_page_table(root) ? Mode::owned : Mode::invalid;
    return AddressSpace(begin, end, root, mode);
}

AddressSpace AddressSpace::borrow_current_for_diagnostics(uintptr_t begin, uintptr_t end) {
    return AddressSpace(begin, end, paging::current_page_table_root(), Mode::borrowed);
}

bool AddressSpace::destroy() {
    if (owns_page_table() && root_ == paging::current_page_table_root()) {
        return false;
    }
    while (regions_ != nullptr) {
        if (!release(regions_->base)) {
            ownership_error();
        }
    }
    if (owns_page_table() && !paging::destroy_user_page_table(root_)) {
        ownership_error();
    }
    mode_ = Mode::invalid;
    root_ = 0;
    return true;
}

bool AddressSpace::allocate(size_t bytes, paging::UserPageAccess access, uintptr_t& virtual_address) {
    return allocate_region(bytes, access, false, virtual_address);
}

bool AddressSpace::map_fixed(uintptr_t virtual_address, size_t bytes, paging::UserPageAccess access) {
    if (mode_ == Mode::invalid || bytes == 0 || bytes > SIZE_MAX - page_mask
        || (virtual_address & page_mask) != 0) {
        return false;
    }
    const size_t size = (bytes + page_mask) & ~page_mask;
    if (virtual_address < begin_ || virtual_address > end_ || size > end_ - virtual_address) {
        return false;
    }
    const uintptr_t end = virtual_address + size;

    // 确认目标固定区间不与已登记区间重叠，再逐页建立映射；中途失败则完整回滚。
    Region** slot = &regions_;
    while (*slot != nullptr && (*slot)->base + (*slot)->size <= virtual_address) {
        slot = &(*slot)->next;
    }
    if (*slot != nullptr && (*slot)->base < end) {
        return false;
    }

    auto* storage = kmalloc(sizeof(Region));
    if (storage == nullptr) {
        return false;
    }
    for (uintptr_t page = virtual_address; page < end; page += paging::page_size) {
        uintptr_t frame;
        if (!paging::map_user_page(root_, page, access, frame)) {
            unmap_range(virtual_address, page);
            kfree(storage);
            return false;
        }
    }
    *slot = ::new (storage) Region{virtual_address, size, *slot, false, kernel::ipc::invalid_shm_slot};
    return true;
}

bool AddressSpace::allocate_user(size_t bytes, uintptr_t& virtual_address) {
    return allocate_region(bytes, paging::UserPageAccess::read_write, true, virtual_address);
}

bool AddressSpace::map_shared_user(uintptr_t physical_frame, uint32_t shm_slot,
                                   uintptr_t& virtual_address) {
    if (mode_ == Mode::invalid || physical_frame == 0 || (physical_frame & page_mask) != 0) {
        return false;
    }
    const size_t size = paging::page_size;

    uintptr_t begin = begin_;
    uintptr_t address = 0;
    Region** slot = &regions_;
    while (*slot != nullptr && !paging::find_user_range(root_, begin, (*slot)->base, size, address)) {
        begin = (*slot)->base + (*slot)->size;
        slot = &(*slot)->next;
    }
    if (*slot == nullptr && !paging::find_user_range(root_, begin, end_, size, address)) {
        return false;
    }

    auto* storage = kmalloc(sizeof(Region));
    if (storage == nullptr) {
        return false;
    }
    if (!paging::map_user_shared_page(root_, address, physical_frame, paging::UserPageAccess::read_write)) {
        kfree(storage);
        return false;
    }

    *slot = ::new (storage) Region{address, size, *slot, true, shm_slot};
    virtual_address = address;
    return true;
}

bool AddressSpace::allocate_region(size_t bytes, paging::UserPageAccess access,
                                   bool user_allocation, uintptr_t& virtual_address) {
    if (mode_ == Mode::invalid || bytes == 0 || bytes > SIZE_MAX - page_mask) {
        return false;
    }
    const size_t size = (bytes + page_mask) & ~page_mask;

    // 已分配区间按虚拟地址排序。只检查区间之间的空隙，页表层会跳过其中的外部映射。
    uintptr_t begin = begin_;
    uintptr_t address;
    Region** slot = &regions_;
    while (*slot != nullptr && !paging::find_user_range(root_, begin, (*slot)->base, size, address)) {
        begin = (*slot)->base + (*slot)->size;
        slot = &(*slot)->next;
    }
    if (*slot == nullptr && !paging::find_user_range(root_, begin, end_, size, address)) {
        return false;
    }

    auto* storage = kmalloc(sizeof(Region));
    if (storage == nullptr) {
        return false;
    }

    // 等整段映射都成功才公布描述符。失败时撤销此前已经建立的页并归还元数据。
    for (uintptr_t page = address; page < address + size; page += paging::page_size) {
        uintptr_t frame;
        if (!paging::map_user_page(root_, page, access, frame)) {
            unmap_range(address, page);
            kfree(storage);
            return false;
        }
    }

    *slot = ::new (storage) Region{address, size, *slot, user_allocation, kernel::ipc::invalid_shm_slot};
    virtual_address = address;
    return true;
}

bool AddressSpace::release(uintptr_t virtual_address) {
    return release_region(virtual_address, false);
}

bool AddressSpace::release_user(uintptr_t virtual_address) {
    return release_region(virtual_address, true);
}

bool AddressSpace::release_region(uintptr_t virtual_address, bool user_only) {
    Region** slot = &regions_;
    while (*slot != nullptr && (*slot)->base < virtual_address) {
        slot = &(*slot)->next;
    }
    if (*slot == nullptr || (*slot)->base != virtual_address
        || (user_only && !(*slot)->user_allocation)) {
        return false;
    }

    Region* record = *slot;
    const uint32_t shm_slot = record->shm_slot;
    unmap_range(record->base, record->base + record->size);
    *slot = record->next;
    kfree(record);
    if (shm_slot != kernel::ipc::invalid_shm_slot) {
        kernel::ipc::shm_release_slot(shm_slot);
    }
    return true;
}

bool AddressSpace::physical_frame(uintptr_t virtual_address, uintptr_t& frame) const {
    return mode_ != Mode::invalid && paging::user_page_frame(root_, virtual_address, frame);
}

void AddressSpace::unmap_range(uintptr_t begin, uintptr_t end) {
    while (end > begin) {
        end -= paging::page_size;
        if (!paging::unmap_user_page(root_, end)) {
            ownership_error();
        }
    }
}

}

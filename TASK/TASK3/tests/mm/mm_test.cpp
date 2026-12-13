#include <arch/x86_64/cpu.hpp>
#include <arch/x86_64/paging.hpp>
#include <arch/x86_64/trap.hpp>
#include <boot/boot.hpp>
#include <drivers/serial.hpp>
#include <kernel/console.hpp>
#include <mm/address_space.hpp>
#include <mm/memory.hpp>
#include <stdint.h>

namespace {

void require_mm(bool condition, const char* message) {
    if (!condition) {
        kprintf_log(LogLevel::ERROR, "%s\n", message);
        x86_64::halt();
    }
}

struct DemoRecord {
    uint32_t id;
    uint32_t magic;
    char pad[56];
};

}

extern "C" [[noreturn]] void kernel_main() {
    // 前置初始化：串口日志、BootInfo 物理内存接管与中断表。
    serial::init();
    require_mm(boot::boot_protocol_valid() && boot::initialize_physical_memory(),
               "Cannot initialize physical memory.");
    x86_64::initialize_traps();

    // ── 第 1 步：查看初始物理内存统计，并通过 HHDM 读写 1 张物理页 ──
    const mm::MemoryStats initial = mm::memory_stats();
    kprintf_log(LogLevel::INFO, "[Step 1] Initial RAM: total=%u frames (%u MiB), used=%u, free=%u\n",
                static_cast<unsigned>(initial.total_frames),
                static_cast<unsigned>((initial.total_frames * 4) / 1024),
                static_cast<unsigned>(initial.used_frames),
                static_cast<unsigned>(initial.free_frames));

    uintptr_t frame_pa = 0;
    require_mm(mm::allocate_frame(frame_pa), "allocate_frame failed.");
    kprintf("  [Frame] allocate_frame() -> PA %p (free_frames: %u -> %u)\n",
            reinterpret_cast<void*>(frame_pa),
            static_cast<unsigned>(initial.free_frames),
            static_cast<unsigned>(mm::memory_stats().free_frames));

    auto* frame_va = static_cast<volatile uint64_t*>(mm::physical_to_virtual(frame_pa));
    require_mm(frame_va != nullptr, "physical_to_virtual failed.");
    kprintf("  [HHDM]  physical_to_virtual(%p) -> VA %p\n",
            reinterpret_cast<void*>(frame_pa),
            const_cast<uint64_t*>(frame_va));

    *frame_va = 0x2026;
    kprintf("  [HHDM]  write 0x%x to VA %p -> read back 0x%x\n",
            static_cast<unsigned>(0x2026),
            const_cast<uint64_t*>(frame_va),
            static_cast<unsigned>(*frame_va));

    require_mm(mm::free_frame(frame_pa), "free_frame failed.");
    kprintf("  [Frame] free_frame(%p) -> free_frames restored to %u\n",
            reinterpret_cast<void*>(frame_pa),
            static_cast<unsigned>(mm::memory_stats().free_frames));

    // ── 第 2 步：从内核堆按字节分配小对象，观察物理页帧的按需消耗 ──
    const size_t before_heap_free = mm::memory_stats().free_frames;
    auto* record = static_cast<DemoRecord*>(mm::kmalloc(sizeof(DemoRecord)));
    require_mm(record != nullptr, "kmalloc failed.");
    record->id = 1;
    record->magic = 0xabcd;
    kprintf_log(LogLevel::INFO, "[Step 2] kmalloc(%uB) -> ptr=%p (free_frames: %u -> %u)\n",
                static_cast<unsigned>(sizeof(DemoRecord)),
                static_cast<void*>(record),
                static_cast<unsigned>(before_heap_free),
                static_cast<unsigned>(mm::memory_stats().free_frames));
    kprintf("  [Heap]  stored DemoRecord {id=%u, magic=0x%x} at %p\n",
            record->id, record->magic, static_cast<void*>(record));

    // ── 第 3 步：创建两个独立地址空间，在相同虚拟地址 0x400000 上切 CR3 隔离读写 ──
    constexpr uintptr_t shared_va = 0x400000;
    const uintptr_t kernel_cr3 = x86_64::paging::read_cr3();
    const size_t before_space_free = mm::memory_stats().free_frames;

    auto space_a = mm::AddressSpace::create_user(0x400000, 0x800000);
    auto space_b = mm::AddressSpace::create_user(0x400000, 0x800000);
    require_mm(space_a.owns_page_table() && space_b.owns_page_table(), "create_user failed.");
    kprintf_log(LogLevel::INFO,
                "[Step 3] kernel_cr3=%p; created Space A (PML4=%p) & Space B (PML4=%p), free_frames: %u -> %u\n",
                reinterpret_cast<void*>(kernel_cr3),
                reinterpret_cast<void*>(space_a.page_table_root()),
                reinterpret_cast<void*>(space_b.page_table_root()),
                static_cast<unsigned>(before_space_free),
                static_cast<unsigned>(mm::memory_stats().free_frames));

    const size_t before_map_free = mm::memory_stats().free_frames;
    require_mm(space_a.map_fixed(shared_va, x86_64::paging::page_size, x86_64::paging::UserPageAccess::read_write),
               "space_a map_fixed failed.");
    require_mm(space_b.map_fixed(shared_va, x86_64::paging::page_size, x86_64::paging::UserPageAccess::read_write),
               "space_b map_fixed failed.");

    uintptr_t pa_a = 0;
    uintptr_t pa_b = 0;
    require_mm(space_a.physical_frame(shared_va, pa_a) && space_b.physical_frame(shared_va, pa_b) && pa_a != pa_b,
               "Expected distinct physical frames for shared_va.");
    kprintf("  [Map]   Space A: VA %p -> PA %p\n", reinterpret_cast<void*>(shared_va), reinterpret_cast<void*>(pa_a));
    kprintf("  [Map]   Space B: VA %p -> PA %p\n", reinterpret_cast<void*>(shared_va), reinterpret_cast<void*>(pa_b));
    kprintf("  [Map]   mapped 2 user pages (+ intermediate tables): free_frames %u -> %u\n",
            static_cast<unsigned>(before_map_free),
            static_cast<unsigned>(mm::memory_stats().free_frames));

    auto* va_ptr = reinterpret_cast<volatile uint64_t*>(shared_va);

    x86_64::paging::write_cr3(space_a.page_table_root());
    *va_ptr = 111;
    kprintf("  [CR3 -> Space A %p] wrote 111 to VA %p\n",
            reinterpret_cast<void*>(space_a.page_table_root()), reinterpret_cast<void*>(shared_va));

    x86_64::paging::write_cr3(space_b.page_table_root());
    *va_ptr = 222;
    kprintf("  [CR3 -> Space B %p] wrote 222 to VA %p\n",
            reinterpret_cast<void*>(space_b.page_table_root()), reinterpret_cast<void*>(shared_va));

    x86_64::paging::write_cr3(space_a.page_table_root());
    const uint64_t val_a = *va_ptr;
    kprintf("  [CR3 -> Space A %p] read VA %p -> %u\n",
            reinterpret_cast<void*>(space_a.page_table_root()),
            reinterpret_cast<void*>(shared_va),
            static_cast<unsigned>(val_a));

    x86_64::paging::write_cr3(space_b.page_table_root());
    const uint64_t val_b = *va_ptr;
    kprintf("  [CR3 -> Space B %p] read VA %p -> %u\n",
            reinterpret_cast<void*>(space_b.page_table_root()),
            reinterpret_cast<void*>(shared_va),
            static_cast<unsigned>(val_b));

    x86_64::paging::write_cr3(kernel_cr3);
    kprintf("  [CR3 -> Kernel  %p] restored kernel CR3\n", reinterpret_cast<void*>(kernel_cr3));

    require_mm(val_a == 111 && val_b == 222, "CR3 isolation check failed.");
    kprintf("  After CR3 switch at VA %p: Space A read=%u, Space B read=%u\n",
            reinterpret_cast<void*>(shared_va),
            static_cast<unsigned>(val_a),
            static_cast<unsigned>(val_b));

    // ── 第 4 步：逐步释放地址空间与堆对象，验证物理页帧 0 泄漏 ──
    const size_t before_free_a = mm::memory_stats().free_frames;
    require_mm(space_a.destroy(), "Space A destroy failed.");
    kprintf("  [Free]  space_a.destroy() -> free_frames: %u -> %u\n",
            static_cast<unsigned>(before_free_a),
            static_cast<unsigned>(mm::memory_stats().free_frames));

    const size_t before_free_b = mm::memory_stats().free_frames;
    require_mm(space_b.destroy(), "Space B destroy failed.");
    kprintf("  [Free]  space_b.destroy() -> free_frames: %u -> %u\n",
            static_cast<unsigned>(before_free_b),
            static_cast<unsigned>(mm::memory_stats().free_frames));

    const size_t before_kfree = mm::memory_stats().free_frames;
    mm::kfree(record);
    kprintf("  [Free]  kfree(record)     -> free_frames: %u -> %u\n",
            static_cast<unsigned>(before_kfree),
            static_cast<unsigned>(mm::memory_stats().free_frames));

    const mm::MemoryStats after = mm::memory_stats();
    require_mm(after.used_frames == initial.used_frames && after.free_frames == initial.free_frames,
               "Physical memory leaked after cleanup.");
    kprintf_log(LogLevel::INFO, "[Step 4] Memory demo passed: free_frames restored %u -> %u (0 leaked).\n",
                static_cast<unsigned>(initial.free_frames),
                static_cast<unsigned>(after.free_frames));
    x86_64::halt();
}

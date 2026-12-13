#include <arch/x86_64/cpu.hpp>
#include <arch/x86_64/paging.hpp>
#include <arch/x86_64/trap.hpp>
#include <boot/boot.hpp>
#include <drivers/pit.hpp>
#include <drivers/serial.hpp>
#include <kernel/console.hpp>
#include <mm/address_space.hpp>
#include <mm/memory.hpp>
#include <stddef.h>
#include <stdint.h>

extern "C" {
extern char __text_start[];
extern char __text_end[];
extern char __rodata_start[];
extern char __rodata_end[];
extern char __data_start[];
extern char __data_end[];
extern char __bss_start[];
extern char __bss_end[];
}

namespace {

constexpr char startup_banner[] = R"( ____  _                 _       ___  ____
/ ___|(_)_ __ ___  _ __ | | ___ / _ \/ ___|
\___ \| | '_ ` _ \| '_ \| |/ _ \ | | \___ \
 ___) | | | | | | | |_) | |  __/ |_| |___) |
|____/|_|_| |_| |_| .__/|_|\___|\___/|____/
                  |_|

)";

[[noreturn]] void fail(const char* message) {
    kprintf_log(LogLevel::ERROR, "%s\n", message);
    x86_64::halt();
}

void verify_physical_frames() {
    uintptr_t frame_a = 0;
    uintptr_t frame_b = 0;
    if (!mm::allocate_frame(frame_a) || !mm::allocate_frame(frame_b)) {
        fail("Physical frame allocation failed.");
    }
    auto* ptr_a = static_cast<volatile uint64_t*>(mm::physical_to_virtual(frame_a));
    auto* ptr_b = static_cast<volatile uint64_t*>(mm::physical_to_virtual(frame_b));
    if (ptr_a == nullptr || ptr_b == nullptr) {
        fail("HHDM physical_to_virtual failed.");
    }
    *ptr_a = 0x1122334455667788ull;
    *ptr_b = 0x8877665544332211ull;
    if (*ptr_a != 0x1122334455667788ull || *ptr_b != 0x8877665544332211ull) {
        fail("Physical frames failed isolation check.");
    }
    if (!mm::free_frame(frame_a) || mm::free_frame(frame_a) || !mm::free_frame(frame_b)) {
        fail("Physical frame free/double-free check failed.");
    }
    kprintf_log(LogLevel::INFO, "[OK] Physical frame allocator & HHDM check passed (frames %p, %p).\n",
                reinterpret_cast<void*>(frame_a), reinterpret_cast<void*>(frame_b));
}

void verify_kernel_heap() {
    void* p1 = mm::kmalloc(128);
    void* p2 = mm::kmalloc(128);
    if (p1 == nullptr || p2 == nullptr
        || reinterpret_cast<uintptr_t>(p1) % alignof(max_align_t) != 0) {
        fail("Kernel heap kmalloc alignment or allocation failed.");
    }
    mm::kfree(p1);
    mm::kfree(p2);

    // 释放两个相邻块后合并，应可从原起点分配更大的连续块。
    void* merged = mm::kmalloc(240);
    if (merged != p1) {
        fail("Kernel heap adjacent block merge failed.");
    }
    mm::kfree(merged);

    // 验证跨多页分配（2 * 4 KiB）及整段归还。
    constexpr size_t multi_bytes = 2 * x86_64::paging::page_size;
    auto* big = static_cast<volatile uint8_t*>(mm::kmalloc(multi_bytes));
    if (big == nullptr) {
        fail("Kernel heap multi-page allocation failed.");
    }
    big[0] = 0x5a;
    big[multi_bytes - 1] = 0xa5;
    if (big[0] != 0x5a || big[multi_bytes - 1] != 0xa5) {
        fail("Kernel heap multi-page read/write failed.");
    }
    mm::kfree(const_cast<uint8_t*>(big));
    kprintf_log(LogLevel::INFO, "[OK] Kernel heap (kmalloc/kfree, merge, multi-page) passed.\n");
}

void verify_paging_and_address_space() {
    using x86_64::paging::UserPageAccess;
    constexpr uintptr_t user_begin = 0x400000;
    constexpr uintptr_t user_end = 0x800000;
    constexpr uintptr_t fixed_va = 0x400000;

    // 构造两个彼此独立的地址空间，映射相同的低半区虚拟地址 0x400000，验证物理隔离与硬件 MMU 翻译。
    auto space_a = mm::AddressSpace::create_user(user_begin, user_end);
    auto space_b = mm::AddressSpace::create_user(user_begin, user_end);
    if (!space_a.owns_page_table() || !space_b.owns_page_table()) {
        fail("Failed to create isolated user page tables.");
    }

    uintptr_t dyn_va = 0;
    if (!space_a.map_fixed(fixed_va, x86_64::paging::page_size, UserPageAccess::read_write)
        || !space_b.map_fixed(fixed_va, x86_64::paging::page_size, UserPageAccess::read_write)
        || !space_a.allocate(2 * x86_64::paging::page_size, UserPageAccess::read_write, dyn_va)) {
        fail("AddressSpace mapping failed.");
    }

    uintptr_t frame_a = 0;
    uintptr_t frame_b = 0;
    if (!space_a.physical_frame(fixed_va, frame_a) || !space_b.physical_frame(fixed_va, frame_b)
        || frame_a == frame_b) {
        fail("Isolated address spaces did not map distinct physical frames.");
    }

    // 通过硬件 CR3 分别切入两个独立页表，直接读写相同虚拟地址 0x400000，验证 MMU 真实地址转换与隔离。
    const uintptr_t kernel_cr3 = x86_64::paging::read_cr3();
    auto* shared_va_ptr = reinterpret_cast<volatile uint64_t*>(fixed_va);

    x86_64::paging::write_cr3(space_a.page_table_root());
    *shared_va_ptr = 0xaaaa111122223333ull;
    x86_64::paging::write_cr3(space_b.page_table_root());
    *shared_va_ptr = 0xbbbb444455556666ull;

    x86_64::paging::write_cr3(space_a.page_table_root());
    const uint64_t read_a = *shared_va_ptr;
    x86_64::paging::write_cr3(space_b.page_table_root());
    const uint64_t read_b = *shared_va_ptr;
    x86_64::paging::write_cr3(kernel_cr3);

    if (read_a != 0xaaaa111122223333ull || read_b != 0xbbbb444455556666ull) {
        fail("CR3 hardware translation isolation check failed.");
    }

    if (!space_a.release(dyn_va) || !space_a.destroy() || !space_b.destroy()) {
        fail("AddressSpace release/destroy failed.");
    }

    kprintf_log(LogLevel::INFO,
                "[OK] Dynamic 4-level paging & AddressSpace isolation passed (VA %p -> PA %p / %p).\n",
                reinterpret_cast<void*>(fixed_va),
                reinterpret_cast<void*>(frame_a),
                reinterpret_cast<void*>(frame_b));
}

}

extern "C" [[noreturn]] void kernel_main() {
    serial::init();
    serial::write(startup_banner);
    kprintf_log(LogLevel::INFO, "COM1 serial console initialized (38400 8N1).\n");

    const SimpleosBootInfo* info = boot::boot_info();
    if (info == nullptr) {
        fail("Invalid SimpleOS BootInfo handoff.");
    }
    kprintf_log(LogLevel::INFO, "SimpleOS bootloader handoff accepted (version=%u).\n",
                static_cast<unsigned>(info->version));

    kprintf("Kernel sections:\n");
    kprintf("  .text   [%p, %p)\n",
            static_cast<void*>(__text_start), static_cast<void*>(__text_end));
    kprintf("  .rodata [%p, %p)\n",
            static_cast<void*>(__rodata_start), static_cast<void*>(__rodata_end));
    kprintf("  .data   [%p, %p)\n",
            static_cast<void*>(__data_start), static_cast<void*>(__data_end));
    kprintf("  .bss    [%p, %p)\n",
            static_cast<void*>(__bss_start), static_cast<void*>(__bss_end));

    // 安装高半区正式 GDT/TSS 与 IDT，验证 int3 断点返回及 100 Hz PIC/PIT 硬件时钟中断。
    x86_64::initialize_traps();
    const uint64_t before_bp = x86_64::breakpoint_count();
    asm volatile("int3" ::: "memory");
    if (x86_64::breakpoint_count() != before_bp + 1) {
        fail("GDT/TSS/IDT #BP self-test failed.");
    }
    kprintf_log(LogLevel::INFO, "[OK] GDT/TSS/IDT loaded and #BP (int3) self-test passed.\n");

    if (!drivers::pit::init(100)) {
        fail("PIC/PIT timer initialization failed.");
    }
    x86_64::enable_interrupts();
    while (drivers::pit::ticks() < 5) {
        x86_64::halt_once();
    }
    x86_64::disable_interrupts();
    kprintf_log(LogLevel::INFO, "[OK] PIC/PIT (100 Hz) hardware IRQ 0 self-test passed (ticks=%u).\n",
                static_cast<unsigned>(drivers::pit::ticks()));

    if (!boot::initialize_physical_memory()) {
        fail("Physical memory initialization failed.");
    }
    const auto stats_before = mm::memory_stats();
    kprintf_log(LogLevel::INFO,
                "[OK] Physical memory initialized: %u frames (%u MiB), used=%u, free=%u.\n",
                static_cast<unsigned>(stats_before.total_frames),
                static_cast<unsigned>((stats_before.total_frames * 4) / 1024),
                static_cast<unsigned>(stats_before.used_frames),
                static_cast<unsigned>(stats_before.free_frames));

    verify_physical_frames();
    verify_kernel_heap();
    verify_paging_and_address_space();

    const auto stats_after = mm::memory_stats();
    if (stats_after.used_frames != stats_before.used_frames) {
        fail("Memory leak detected after memory subsystem self-test.");
    }
    kprintf_log(LogLevel::INFO,
                "[OK] Zero physical frame leak verified (used=%u, free=%u).\n",
                static_cast<unsigned>(stats_after.used_frames),
                static_cast<unsigned>(stats_after.free_frames));

    kprintf_log(LogLevel::INFO, "Kernel + Memory module ready. Halting CPU.\n");
    x86_64::halt();
}

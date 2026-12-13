#include <arch/x86_64/cpu.hpp>
#include <arch/x86_64/paging.hpp>
#include <arch/x86_64/trap.hpp>
#include <boot/boot.hpp>
#include <drivers/serial.hpp>
#include <kernel/console.hpp>
#include <mm/address_space.hpp>
#include <mm/memory.hpp>
#include <stddef.h>
#include <stdint.h>

namespace {

using x86_64::paging::UserPageAccess;
using x86_64::paging::page_size;

unsigned passed_suites = 0;

void check(bool condition, const char* error_message) {
    if (!condition) {
        kprintf_log(LogLevel::ERROR, "[FAIL] %s\n", error_message);
        x86_64::halt();
    }
}

void print_header(unsigned index, const char* title) {
    kprintf("\n--- [Test %u] %s ---\n", index, title);
}

void pass_suite(unsigned index, const char* summary) {
    ++passed_suites;
    kprintf_log(LogLevel::INFO, "[PASS] Test %u: %s\n", index, summary);
}

// Test 1：物理页帧位图分配器 + 连续页分配 + HHDM 读写 + 非法释放拦截
void test_physical_frames() {
    print_header(1, "Physical Frame Bitmap Allocator & HHDM");
    const auto before = mm::memory_stats();

    // 1.1 单页分配与 HHDM 独立存储验证
    uintptr_t f1 = 0;
    uintptr_t f2 = 0;
    check(mm::allocate_frame(f1) && mm::allocate_frame(f2), "Single frame allocation failed.");
    check(f1 < f2 && (f1 % page_size) == 0 && (f2 % page_size) == 0,
          "Allocated frames must be ascending and 4 KiB aligned.");

    auto* v1 = static_cast<volatile uint64_t*>(mm::physical_to_virtual(f1));
    auto* v2 = static_cast<volatile uint64_t*>(mm::physical_to_virtual(f2));
    check(v1 != nullptr && v2 != nullptr, "HHDM physical_to_virtual returned nullptr.");
    *v1 = 0x1122334455667788ull;
    *v2 = 0x99aabbccddeeff00ull;
    check(*v1 == 0x1122334455667788ull && *v2 == 0x99aabbccddeeff00ull,
          "Two physical frames did not store independent data.");
    kprintf("  single frames : PA %p (HHDM %p), PA %p (HHDM %p)\n",
            reinterpret_cast<void*>(f1), const_cast<uint64_t*>(v1),
            reinterpret_cast<void*>(f2), const_cast<uint64_t*>(v2));

    // 1.2 连续多页分配（4 页 = 16 KiB）
    uintptr_t contig = 0;
    constexpr size_t contig_count = 4;
    check(mm::allocate_contiguous_frames(contig_count, contig),
          "Contiguous 4-frame allocation failed.");
    check((contig % page_size) == 0, "Contiguous frames not page-aligned.");
    for (size_t i = 0; i < contig_count; ++i) {
        auto* page = static_cast<volatile uint32_t*>(mm::physical_to_virtual(contig + i * page_size));
        check(page != nullptr, "HHDM mapping failed for contiguous page.");
        page[0] = static_cast<uint32_t>(0x3000u + i);
        page[1023] = static_cast<uint32_t>(0x4000u + i);
    }
    for (size_t i = 0; i < contig_count; ++i) {
        auto* page = static_cast<volatile uint32_t*>(mm::physical_to_virtual(contig + i * page_size));
        check(page[0] == static_cast<uint32_t>(0x3000u + i)
              && page[1023] == static_cast<uint32_t>(0x4000u + i),
              "Contiguous page data corruption detected.");
    }
    kprintf("  contiguous 4  : PA [%p, %p) read/write ok\n",
            reinterpret_cast<void*>(contig),
            reinterpret_cast<void*>(contig + contig_count * page_size));

    // 1.3 非法释放、重复释放与低地址复用验证
    check(!mm::free_frame(f1 + 128), "Unaligned free_frame should fail.");
    check(!mm::free_frame(UINTPTR_MAX & ~(page_size - 1)), "Out-of-range free_frame should fail.");
    check(mm::free_frame(f1), "Freeing f1 failed.");
    check(!mm::free_frame(f1), "Double free_frame should fail.");

    uintptr_t reused = 0;
    check(mm::allocate_frame(reused) && reused == f1, "Re-allocation did not reuse lowest free frame.");
    check(mm::free_frame(reused) && mm::free_frame(f2), "Freeing reused/f2 failed.");
    for (size_t i = 0; i < contig_count; ++i) {
        check(mm::free_frame(contig + i * page_size), "Freeing contiguous frame failed.");
    }

    const auto after = mm::memory_stats();
    check(after.used_frames == before.used_frames, "Physical frame test leaked frames.");
    pass_suite(1, "Single/contiguous frames, HHDM R/W, invalid-free guard & reuse ok.");
}

// Test 2：内核堆 kmalloc/kfree（动态链表实战 + 对齐 + 双向合并 + 跨多页 + 零泄漏）
void test_kernel_heap() {
    print_header(2, "Kernel Heap (kmalloc / kfree)");
    const auto before = mm::memory_stats();

    // 2.1 用 kmalloc 动态构造 16 个节点的链表并校验遍历求和
    struct Node {
        uint32_t id;
        uint32_t value;
        Node* next;
    };
    Node* head = nullptr;
    constexpr uint32_t node_count = 16;
    uint32_t expected_sum = 0;
    for (uint32_t i = 1; i <= node_count; ++i) {
        auto* node = static_cast<Node*>(mm::kmalloc(sizeof(Node)));
        check(node != nullptr, "kmalloc failed for linked-list node.");
        check((reinterpret_cast<uintptr_t>(node) % alignof(max_align_t)) == 0,
              "kmalloc pointer is not max_align_t aligned.");
        node->id = i;
        node->value = i * 100u + 7u;
        node->next = head;
        head = node;
        expected_sum += node->value;
    }

    uint32_t actual_sum = 0;
    uint32_t seen = 0;
    while (head != nullptr) {
        actual_sum += head->value;
        ++seen;
        Node* next = head->next;
        mm::kfree(head);
        head = next;
    }
    check(seen == node_count && actual_sum == expected_sum,
          "Dynamic linked-list traversal sum mismatch.");
    kprintf("  linked list   : %u nodes allocated/verified/freed (sum=%u)\n", seen, actual_sum);

    // 2.2 空闲块拆分与双向合并验证
    void* a = mm::kmalloc(128);
    void* b = mm::kmalloc(128);
    void* c = mm::kmalloc(128);
    check(a != nullptr && b != nullptr && c != nullptr, "Heap block allocation failed.");
    mm::kfree(a);
    mm::kfree(b);
    void* merged = mm::kmalloc(240);
    check(merged == a, "Adjacent free blocks were not merged.");
    kprintf("  block merge   : freed %p + %p -> merged %p (240B)\n", a, b, merged);
    mm::kfree(merged);
    mm::kfree(c);

    // 2.3 跨多页（3 * 4 KiB = 12 KiB）大块读写 + 非法参数拦截
    constexpr size_t big_size = 3 * page_size;
    auto* big = static_cast<volatile uint8_t*>(mm::kmalloc(big_size));
    check(big != nullptr, "Multi-page kmalloc(12 KiB) failed.");
    for (size_t i = 0; i < big_size; ++i) {
        big[i] = static_cast<uint8_t>((i * 13u + 5u) & 0xffu);
    }
    for (size_t i = 0; i < big_size; ++i) {
        check(big[i] == static_cast<uint8_t>((i * 13u + 5u) & 0xffu),
              "Multi-page heap data mismatch.");
    }
    kprintf("  multi-page    : %u bytes at %p full byte-pattern verified\n",
            static_cast<unsigned>(big_size), const_cast<uint8_t*>(big));
    mm::kfree(const_cast<uint8_t*>(big));

    check(mm::kmalloc(0) == nullptr && mm::kmalloc(SIZE_MAX) == nullptr,
          "Invalid kmalloc sizes must return nullptr.");
    mm::kfree(nullptr);

    const auto after = mm::memory_stats();
    check(after.used_frames == before.used_frames,
          "Kernel heap did not return all Arena frames after freeing everything.");
    pass_suite(2, "Dynamic list, alignment, coalescing, 12 KiB multi-page & full reclamation ok.");
}

// Test 3：动态 4 级硬件分页（独立 PML4、W^X 权限检查、页清零、自底向上回收空页表）
void test_dynamic_paging() {
    print_header(3, "Dynamic 4-Level Hardware Paging & W^X Permissions");
    const auto before = mm::memory_stats();

    uintptr_t user_root = 0;
    check(x86_64::paging::create_user_page_table(user_root), "create_user_page_table failed.");

    constexpr uintptr_t code_va = 0x00400000;
    constexpr uintptr_t data_va = 0x00401000;
    constexpr uintptr_t unmapped_va = 0x00402000;
    uintptr_t code_pa = 0;
    uintptr_t data_pa = 0;

    check(x86_64::paging::map_user_page(user_root, code_va, UserPageAccess::read_execute, code_pa),
          "Mapping read_execute page failed.");
    check(x86_64::paging::map_user_page(user_root, data_va, UserPageAccess::read_write, data_pa),
          "Mapping read_write page failed.");
    check(code_pa != data_pa, "Distinct virtual pages mapped to the same physical frame.");

    // 验证新映射页已被清零，且 user_page_frame() 能反查出正确物理帧
    uintptr_t queried_pa = 0;
    check(x86_64::paging::user_page_frame(user_root, data_va, queried_pa) && queried_pa == data_pa,
          "user_page_frame lookup mismatch.");
    auto* data_words = static_cast<const uint64_t*>(mm::physical_to_virtual(data_pa));
    for (size_t i = 0; i < page_size / sizeof(uint64_t); ++i) {
        check(data_words[i] == 0, "Newly mapped user page was not zero-initialized.");
    }

    // 切入新建页表，校验代码页（只读不可写）、数据页（可读写）、未映射页（不可读不可写）
    const uintptr_t kernel_cr3 = x86_64::paging::read_cr3();
    x86_64::paging::write_cr3(user_root);
    const bool code_r = x86_64::paging::user_buffer_readable(code_va, page_size);
    const bool code_w = x86_64::paging::user_buffer_writable(code_va, page_size);
    const bool data_r = x86_64::paging::user_buffer_readable(data_va, page_size);
    const bool data_w = x86_64::paging::user_buffer_writable(data_va, page_size);
    const bool unmap_r = x86_64::paging::user_buffer_readable(unmapped_va, page_size);
    const bool destroy_active = x86_64::paging::destroy_user_page_table(user_root);
    x86_64::paging::write_cr3(kernel_cr3);

    check(code_r && !code_w, "Code page permission must be readable and NOT writable.");
    check(data_r && data_w, "Data page permission must be readable and writable.");
    check(!unmap_r, "Unmapped page must NOT be readable.");
    check(!destroy_active, "Active CR3 page table must not be destroyed.");

    kprintf("  PML4 root     : PA %p\n", reinterpret_cast<void*>(user_root));
    kprintf("  code page     : VA %p -> PA %p (readable=yes, writable=no)\n",
            reinterpret_cast<void*>(code_va), reinterpret_cast<void*>(code_pa));
    kprintf("  data page     : VA %p -> PA %p (readable=yes, writable=yes)\n",
            reinterpret_cast<void*>(data_va), reinterpret_cast<void*>(data_pa));

    check(x86_64::paging::unmap_user_page(user_root, code_va), "Unmapping code page failed.");
    check(x86_64::paging::unmap_user_page(user_root, data_va), "Unmapping data page failed.");
    check(x86_64::paging::destroy_user_page_table(user_root), "destroy_user_page_table failed.");

    const auto after = mm::memory_stats();
    check(after.used_frames == before.used_frames,
          "Dynamic paging leaked data frames or intermediate page table frames.");
    pass_suite(3, "Isolated PML4, zero-init, W^X permission checks & empty-table reclaim ok.");
}

// Test 4：多进程 AddressSpace 实机隔离（相同虚拟地址 0x400000 切 CR3 读写不同物理内存）
void test_address_space_isolation() {
    print_header(4, "AddressSpace Multi-Process Isolation (Real CR3 Switching)");
    const auto before = mm::memory_stats();

    constexpr uintptr_t range_begin = 0x00400000;
    constexpr uintptr_t range_end = 0x00800000;
    constexpr uintptr_t shared_va = 0x00400000;

    auto proc_a = mm::AddressSpace::create_user(range_begin, range_end);
    auto proc_b = mm::AddressSpace::create_user(range_begin, range_end);
    check(proc_a.owns_page_table() && proc_b.owns_page_table(),
          "Failed to create AddressSpace A and B.");

    // 两个地址空间在相同虚拟地址 0x400000 做固定映射，且应拒绝重复重叠映射
    check(proc_a.map_fixed(shared_va, page_size, UserPageAccess::read_write), "Proc A map_fixed failed.");
    check(!proc_a.map_fixed(shared_va, page_size, UserPageAccess::read_write),
          "Overlapping map_fixed should be rejected.");
    check(proc_b.map_fixed(shared_va, page_size, UserPageAccess::read_write), "Proc B map_fixed failed.");

    // 验证动态空隙查找分配与释放复用
    uintptr_t dyn1 = 0;
    uintptr_t dyn2 = 0;
    check(proc_a.allocate(2 * page_size, UserPageAccess::read_write, dyn1), "Proc A allocate 1 failed.");
    check(dyn1 == shared_va + page_size, "Expected first dynamic gap right after fixed mapping.");
    check(!proc_a.release(dyn1 + page_size), "Release at non-start address should fail.");
    check(proc_a.release(dyn1), "Releasing dyn1 failed.");
    check(proc_a.allocate(page_size, UserPageAccess::read_write, dyn2) && dyn2 == dyn1,
          "Released virtual gap was not reused.");

    uintptr_t pa_a = 0;
    uintptr_t pa_b = 0;
    check(proc_a.physical_frame(shared_va, pa_a) && proc_b.physical_frame(shared_va, pa_b) && pa_a != pa_b,
          "Proc A and B must map shared_va to distinct physical frames.");

    // 真实切换硬件 CR3，往相同虚拟地址 0x400000 分别写入不同魔数并交叉回读
    constexpr uint64_t magic_a = 0xaaaa0001cafebabeull;
    constexpr uint64_t magic_b = 0xbbbb0002deadbeefull;
    const uintptr_t kernel_cr3 = x86_64::paging::read_cr3();
    auto* va_ptr = reinterpret_cast<volatile uint64_t*>(shared_va);

    x86_64::paging::write_cr3(proc_a.page_table_root());
    *va_ptr = magic_a;

    x86_64::paging::write_cr3(proc_b.page_table_root());
    *va_ptr = magic_b;

    x86_64::paging::write_cr3(proc_a.page_table_root());
    const uint64_t got_a = *va_ptr;

    x86_64::paging::write_cr3(proc_b.page_table_root());
    const uint64_t got_b = *va_ptr;

    x86_64::paging::write_cr3(kernel_cr3);

    check(got_a == magic_a && got_b == magic_b,
          "Hardware CR3 switch did not isolate Proc A and Proc B at VA 0x400000.");

    kprintf("  Proc A CR3    : %p | VA %p -> PA %p | read=0x%x_%x\n",
            reinterpret_cast<void*>(proc_a.page_table_root()),
            reinterpret_cast<void*>(shared_va), reinterpret_cast<void*>(pa_a),
            static_cast<unsigned>(got_a >> 32), static_cast<unsigned>(got_a & 0xffffffffu));
    kprintf("  Proc B CR3    : %p | VA %p -> PA %p | read=0x%x_%x\n",
            reinterpret_cast<void*>(proc_b.page_table_root()),
            reinterpret_cast<void*>(shared_va), reinterpret_cast<void*>(pa_b),
            static_cast<unsigned>(got_b >> 32), static_cast<unsigned>(got_b & 0xffffffffu));

    check(proc_a.destroy() && proc_b.destroy(), "AddressSpace destroy failed.");
    const auto after = mm::memory_stats();
    check(after.used_frames == before.used_frames, "AddressSpace isolation test leaked frames.");
    pass_suite(4, "Same VA 0x400000 isolated across two CR3s, gap reuse & full destroy ok.");
}

// Test 5：物理页帧耗尽（OOM）时的映射失败回滚，确保无半成品页表泄漏
void test_oom_rollback() {
    print_header(5, "Out-Of-Memory (OOM) Rollback & Zero-Leak Safety");
    const auto before = mm::memory_stats();

    auto space = mm::AddressSpace::create_user(0x00400000, 0x00800000);
    check(space.owns_page_table(), "Failed to create AddressSpace for OOM test.");

    // 利用链表把所有空闲页帧耗尽，再释放 1 帧（建 4 级页表新分支需要 4 帧，仅 1 帧必触发中途失败回滚）
    struct FrameNode {
        uintptr_t frame;
        FrameNode* next;
    };
    uintptr_t tail_list_head = 0;
    size_t drained = 0;
    uintptr_t frame = 0;
    while (mm::allocate_frame(frame)) {
        auto* node = static_cast<FrameNode*>(mm::physical_to_virtual(frame));
        node->frame = frame;
        node->next = tail_list_head == 0
            ? nullptr
            : static_cast<FrameNode*>(mm::physical_to_virtual(tail_list_head));
        tail_list_head = frame;
        ++drained;
    }
    check(drained >= 4, "Expected at least 4 frames available before draining.");

    // 归还 1 帧：够分配 1 个表但不够整条 4 级路径（PDPT + PD + PT + Data）
    auto* pop = static_cast<FrameNode*>(mm::physical_to_virtual(tail_list_head));
    const uintptr_t one_free = pop->frame;
    tail_list_head = pop->next == nullptr
        ? 0
        : pop->next->frame;
    check(mm::free_frame(one_free), "Failed to free 1 frame for OOM rollback probe.");
    check(mm::memory_stats().free_frames == 1, "Expected exactly 1 free frame before OOM probe.");

    uintptr_t failed_va = 0xdeadbeef;
    const bool mapped = space.allocate(page_size, UserPageAccess::read_write, failed_va);
    check(!mapped && failed_va == 0xdeadbeef,
          "OOM allocate should fail without modifying output virtual address.");
    check(mm::memory_stats().free_frames == 1,
          "OOM mapping failure leaked intermediate frames instead of rolling back!");

    // 归还全部暂存页帧并销毁 AddressSpace
    while (tail_list_head != 0) {
        auto* cur = static_cast<FrameNode*>(mm::physical_to_virtual(tail_list_head));
        const uintptr_t cur_frame = cur->frame;
        tail_list_head = cur->next == nullptr ? 0 : cur->next->frame;
        check(mm::free_frame(cur_frame), "Failed to restore drained frame.");
    }
    check(space.destroy(), "Failed to destroy AddressSpace after OOM test.");

    const auto after = mm::memory_stats();
    check(after.used_frames == before.used_frames, "OOM rollback test leaked frames.");
    kprintf("  drained       : %u frames, left 1 free -> allocate failed cleanly, 0 leaked\n",
            static_cast<unsigned>(drained));
    pass_suite(5, "OOM partial-mapping rollback verified with zero frame leak.");
}

}

extern "C" [[noreturn]] void kernel_main() {
    serial::init();
    kprintf("==============================================================\n");
    kprintf("  SimpleOS TASK3 Memory Module Comprehensive Verification\n");
    kprintf("==============================================================\n");

    check(boot::boot_protocol_valid() && boot::initialize_physical_memory(),
          "BootInfo or physical memory initialization failed.");
    x86_64::initialize_traps();

    const auto initial = mm::memory_stats();
    kprintf_log(LogLevel::INFO, "Managed RAM: %u frames (%u MiB), used=%u, free=%u\n",
                static_cast<unsigned>(initial.total_frames),
                static_cast<unsigned>((initial.total_frames * 4) / 1024),
                static_cast<unsigned>(initial.used_frames),
                static_cast<unsigned>(initial.free_frames));

    test_physical_frames();
    test_kernel_heap();
    test_dynamic_paging();
    test_address_space_isolation();
    test_oom_rollback();

    // Test 6：全流程结束后物理页帧零泄漏总审计
    print_header(6, "Final Zero-Leak Audit");
    const auto final_stats = mm::memory_stats();
    kprintf("  initial : used=%u, free=%u / total=%u\n",
            static_cast<unsigned>(initial.used_frames),
            static_cast<unsigned>(initial.free_frames),
            static_cast<unsigned>(initial.total_frames));
    kprintf("  final   : used=%u, free=%u / total=%u\n",
            static_cast<unsigned>(final_stats.used_frames),
            static_cast<unsigned>(final_stats.free_frames),
            static_cast<unsigned>(final_stats.total_frames));
    check(final_stats.used_frames == initial.used_frames
          && final_stats.free_frames == initial.free_frames,
          "Final zero-leak audit failed!");
    pass_suite(6, "All allocated frames, heap arenas & page tables 100% reclaimed.");

    kprintf("\n==============================================================\n");
    kprintf_log(LogLevel::INFO, "ALL %u MEMORY VERIFICATION SUITES PASSED!\n", passed_suites);
    kprintf("==============================================================\n");
    x86_64::halt();
}

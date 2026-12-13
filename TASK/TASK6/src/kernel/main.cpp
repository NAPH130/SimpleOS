#include <arch/x86_64/cpu.hpp>
#include <arch/x86_64/paging.hpp>
#include <arch/x86_64/trap.hpp>
#include <boot/boot.hpp>
#include <drivers/ata.hpp>
#include <drivers/pit.hpp>
#include <drivers/serial.hpp>
#include <fs/fat32.hpp>
#include <fs/vfs.hpp>
#include <kernel/console.hpp>
#include <loader/elf.hpp>
#include <mm/address_space.hpp>
#include <mm/memory.hpp>
#include <sync/primitives.hpp>
#include <task/process.hpp>
#include <task/scheduler.hpp>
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

    void* merged = mm::kmalloc(240);
    if (merged != p1) {
        fail("Kernel heap adjacent block merge failed.");
    }
    mm::kfree(merged);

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

struct ThreadWork {
    uint32_t target_ticks;
    bool yield_between;
    uint32_t observed_pid;
};

void scheduler_probe_thread(void* arg) {
    auto* work = static_cast<ThreadWork*>(arg);
    work->observed_pid = task::current_pid();
    if (work->yield_between) {
        task::yield();
        task::exit_current(0);
    }

    uint64_t last = drivers::pit::ticks();
    uint32_t elapsed = 0;
    while (elapsed < work->target_ticks) {
        const uint64_t now = drivers::pit::ticks();
        if (now != last) {
            last = now;
            ++elapsed;
        }
    }
}

void verify_scheduler() {
    task::SchedulerConfig cfg{};
    cfg.policy = task::Policy::mlfq;
    cfg.mlfq_slices[0] = 1;
    cfg.mlfq_slices[1] = 2;
    cfg.mlfq_slices[2] = 4;
    cfg.mlfq_boost_interval = 10;
    task::initialize_scheduler(cfg);

    ThreadWork w1{6, false, 0};
    ThreadWork w2{6, false, 0};
    ThreadWork w3{0, true, 0};

    task::Process* t1 = task::create_kernel_thread("mlfq_worker1", scheduler_probe_thread, &w1);
    task::Process* t2 = task::create_kernel_thread("mlfq_worker2", scheduler_probe_thread, &w2);
    task::Process* t3 = task::create_kernel_thread("mlfq_short", scheduler_probe_thread, &w3);
    if (t1 == nullptr || t2 == nullptr || t3 == nullptr) {
        fail("Failed to create scheduler test threads.");
    }

    task::enqueue_ready(*t1);
    task::enqueue_ready(*t2);
    task::enqueue_ready(*t3);
    task::run_scheduler();

    const auto sstats = task::scheduler_stats();
    if (t1->state != task::ProcessState::exited || t2->state != task::ProcessState::exited
        || t3->state != task::ProcessState::exited
        || w1.observed_pid != t1->pid || w2.observed_pid != t2->pid || w3.observed_pid != t3->pid
        || sstats.preemptions == 0 || sstats.context_switches < 4) {
        fail("MLFQ scheduler verification failed.");
    }

    const uint64_t switches = sstats.context_switches;
    const uint64_t preemptions = sstats.preemptions;
    const uint64_t boosts = sstats.boost_count;

    if (!task::destroy_process(t1) || !task::destroy_process(t2) || !task::destroy_process(t3)) {
        fail("Failed to destroy scheduler test PCBs.");
    }

    kprintf_log(LogLevel::INFO,
                "[OK] MLFQ preemptive scheduler passed (switches=%u, preempts=%u, boosts=%u).\n",
                static_cast<unsigned>(switches),
                static_cast<unsigned>(preemptions),
                static_cast<unsigned>(boosts));
}

struct SyncBank {
    kernel::sync::Semaphore sem{1};
    kernel::sync::Mutex mutex{};
    volatile int64_t balance = 1000;
    volatile int64_t vault_a = 1000;
    volatile int64_t vault_b = 1000;
    volatile bool invariant_ok = true;
};

struct SyncJob {
    SyncBank* bank = nullptr;
    int64_t delta = 0;
    int rounds = 0;
};

void sync_bank_worker(void* arg) {
    auto* job = static_cast<SyncJob*>(arg);
    for (int i = 0; i < job->rounds; ++i) {
        job->bank->sem.wait();
        const int64_t cur = job->bank->balance;
        task::yield();
        job->bank->balance = cur + job->delta;
        job->bank->sem.signal();
    }

    for (int i = 0; i < job->rounds; ++i) {
        job->bank->mutex.lock();
        const int64_t a = job->bank->vault_a;
        const int64_t b = job->bank->vault_b;
        job->bank->vault_a = a - job->delta;
        task::yield();
        job->bank->vault_b = b + job->delta;
        if (job->bank->vault_a + job->bank->vault_b != 2000) {
            job->bank->invariant_ok = false;
        }
        job->bank->mutex.unlock();
    }
}

void verify_synchronization() {
    kernel::sync::SpinLock spin;
    x86_64::enable_interrupts();
    {
        kernel::sync::SpinLockGuard guard(spin);
        if (!spin.is_locked() || x86_64::interrupts_enabled() || spin.try_lock()) {
            fail("SpinLock guard check failed.");
        }
    }
    if (spin.is_locked() || !x86_64::interrupts_enabled()) {
        fail("SpinLock interrupt restoration failed.");
    }
    x86_64::disable_interrupts();

    task::SchedulerConfig cfg{};
    cfg.policy = task::Policy::round_robin;
    cfg.rr_time_slice = 2;
    task::initialize_scheduler(cfg);

    SyncBank bank{};
    SyncJob dep{&bank, 10, 40};  // +400
    SyncJob wdr{&bank, -5, 40};  // -200
    task::Process* p1 = task::create_kernel_thread("sync_dep", sync_bank_worker, &dep);
    task::Process* p2 = task::create_kernel_thread("sync_wdr", sync_bank_worker, &wdr);
    if (p1 == nullptr || p2 == nullptr) {
        fail("Failed to create synchronization test threads.");
    }

    task::enqueue_ready(*p1);
    task::enqueue_ready(*p2);
    task::run_scheduler();

    if (p1->state != task::ProcessState::exited || p2->state != task::ProcessState::exited
        || bank.balance != 1200 || !bank.invariant_ok
        || bank.vault_a != 800 || bank.vault_b != 1200
        || bank.sem.wait_blocks() == 0 || bank.mutex.contention_blocks() == 0) {
        fail("Synchronization Semaphore/Mutex bank verification failed.");
    }
    const uint64_t sem_blocks = bank.sem.wait_blocks();
    const uint64_t mutex_blocks = bank.mutex.contention_blocks();

    if (!task::destroy_process(p1) || !task::destroy_process(p2)) {
        fail("Failed to destroy synchronization test PCBs.");
    }

    kprintf_log(LogLevel::INFO,
                "[OK] Synchronization (SpinLock, Semaphore, Mutex) passed (balance=%d, blocks=%u/%u).\n",
                static_cast<int>(bank.balance),
                static_cast<unsigned>(sem_blocks),
                static_cast<unsigned>(mutex_blocks));
}

bool bytes_match(const char* a, const char* b, size_t n) {
    for (size_t i = 0; i < n; ++i) {
        if (a[i] != b[i]) {
            return false;
        }
    }
    return true;
}

void verify_filesystem() {
    if (!drivers::ata::init() || !fs::fat32::mount()) {
        fail("ATA disk init or FAT32 volume mount failed.");
    }

    // 1. 验证多级目录读取（/DOCS/NOTE.TXT）。
    size_t note_size = 0;
    char note_buf[64]{};
    size_t read_n = 0;
    constexpr char expected_note[] = "Nested tree file inside /DOCS/NOTE.TXT.\n";
    if (!fs::file_size("/DOCS/NOTE.TXT", note_size)
        || note_size != sizeof(expected_note) - 1
        || !fs::read_file("/DOCS/NOTE.TXT", 0, note_buf, sizeof(note_buf), read_n)
        || read_n != note_size
        || !bytes_match(note_buf, expected_note, note_size)) {
        fail("FAT32 VFS read verification failed.");
    }

    // 2. 验证持久化写入与删除：创建目录 -> 写入文件 -> 回读校验 -> 删除文件与空目录。
    constexpr char payload[] = "SimpleOS TASK6 persistent VFS/FAT32 check.\n";
    constexpr size_t payload_len = sizeof(payload) - 1;
    char rw_buf[64]{};
    size_t rw_size = 0;
    if (!fs::create_directory("/TMP")
        || !fs::write_file("/TMP/POST.TXT", payload, payload_len)
        || !fs::file_size("/TMP/POST.TXT", rw_size) || rw_size != payload_len
        || !fs::read_file("/TMP/POST.TXT", 0, rw_buf, sizeof(rw_buf), read_n)
        || read_n != payload_len || !bytes_match(rw_buf, payload, payload_len)
        || !fs::remove("/TMP/POST.TXT") || !fs::remove("/TMP")) {
        fail("FAT32 VFS write/remove verification failed.");
    }

    // 3. 验证从 FAT32 装载 ELF64 可执行程序并在隔离 Ring 3 进程中运行退出。
    size_t elf_size = 0;
    if (!fs::file_size("/BIN/HELLO.ELF", elf_size) || elf_size <= 64) {
        fail("Cannot query /BIN/HELLO.ELF size.");
    }
    void* elf_image = mm::kmalloc(elf_size);
    if (elf_image == nullptr) {
        fail("Cannot allocate buffer for /BIN/HELLO.ELF.");
    }
    if (!fs::read_file("/BIN/HELLO.ELF", 0, elf_image, elf_size, read_n) || read_n != elf_size) {
        fail("Cannot read /BIN/HELLO.ELF from FAT32.");
    }

    auto space = mm::AddressSpace::create_user(0x400000, 0x800000);
    uintptr_t entry = 0;
    uintptr_t stack_page = 0;
    if (!space.owns_page_table() || !loader::load_elf(elf_image, elf_size, space, entry)
        || !space.allocate(x86_64::paging::page_size,
                           x86_64::paging::UserPageAccess::read_write, stack_page)) {
        fail("Failed to load /BIN/HELLO.ELF into AddressSpace.");
    }
    mm::kfree(elf_image);

    task::SchedulerConfig cfg{};
    cfg.policy = task::Policy::round_robin;
    cfg.rr_time_slice = 2;
    task::initialize_scheduler(cfg);

    task::Process* hello = task::create_user_process(
        "post_hello", static_cast<mm::AddressSpace&&>(space), entry,
        stack_page + x86_64::paging::page_size - sizeof(uint64_t));
    if (hello == nullptr) {
        fail("Failed to create /BIN/HELLO.ELF user process.");
    }
    task::enqueue_ready(*hello);
    task::run_scheduler();
    if (hello->state != task::ProcessState::exited || hello->exit_status != 77
        || !task::destroy_process(hello)) {
        fail("Loaded /BIN/HELLO.ELF process exited with unexpected status.");
    }

    const auto& vol = fs::fat32::volume_info();
    kprintf_log(LogLevel::INFO,
                "[OK] ATA disk & FAT32 '%s' mounted, VFS R/W and ELF64 /BIN/HELLO.ELF passed.\n",
                vol.volume_label);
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
    verify_scheduler();
    verify_synchronization();
    verify_filesystem();

    const auto stats_after = mm::memory_stats();
    if (stats_after.used_frames != stats_before.used_frames) {
        fail("Memory leak detected after sync & fs self-test.");
    }
    kprintf_log(LogLevel::INFO,
                "[OK] Zero physical frame leak verified (used=%u, free=%u).\n",
                static_cast<unsigned>(stats_after.used_frames),
                static_cast<unsigned>(stats_after.free_frames));

    kprintf_log(LogLevel::INFO, "Kernel + Interrupt + Memory + Scheduler + Sync + FS ready. Halting CPU.\n");
    x86_64::halt();
}

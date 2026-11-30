#include "../trap/test_boot.hpp"
#include "../trap/user_pages.hpp"
#include <drivers/ata.hpp>
#include <drivers/pit.hpp>
#include <fs/fat32.hpp>
#include <fs/vfs.hpp>
#include <loader/elf.hpp>
#include <mm/address_space.hpp>
#include <mm/memory.hpp>
#include <task/process.hpp>
#include <task/scheduler.hpp>

namespace {

constexpr size_t probe_count = 48;

void sample_free_frames(uintptr_t (&frames)[probe_count]) {
    for (auto& frame : frames) {
        require_trap_test(mm::allocate_frame(frame), "Cannot sample free frames.");
    }
    for (auto frame : frames) {
        require_trap_test(mm::free_frame(frame), "Cannot return sampled frame.");
    }
}

void verify_reclamation(const uintptr_t (&before)[probe_count]) {
    uintptr_t after[probe_count];
    sample_free_frames(after);
    for (size_t index = 0; index < probe_count; ++index) {
        require_trap_test(before[index] == after[index], "FAT32/ELF test leaked a physical frame.");
    }
}

bool bytes_equal(const char* a, const char* b, size_t n) {
    for (size_t i = 0; i < n; ++i) {
        if (a[i] != b[i]) {
            return false;
        }
    }
    return true;
}

task::Process* spawn_elf_from_fat32(const char* name, const char* path) {
    size_t size = 0;
    require_trap_test(fs::file_size(path, size) && size > 64, "Cannot query ELF file size.");
    void* image = mm::kmalloc(size);
    require_trap_test(image != nullptr, "Cannot allocate ELF read buffer.");
    size_t read_bytes = 0;
    require_trap_test(fs::read_file(path, 0, image, size, read_bytes) && read_bytes == size,
                      "Cannot read ELF file from FAT32.");

    require_trap_test(loader::dump_elf_info(path, image, size), "Invalid ELF64 header.");
    loader::ElfInfo info{};
    require_trap_test(loader::inspect_elf(image, size, info) && info.load_segment_count == 2,
                      "Expected 2 PT_LOAD segments (text + data/bss).");

    auto space = mm::AddressSpace::create_user(user_pages::arena_begin, user_pages::arena_end);
    uintptr_t entry = 0;
    uintptr_t stack_page = 0;
    require_trap_test(space.owns_page_table() && loader::load_elf(image, size, space, entry)
                      && entry == info.entry
                      && space.allocate(x86_64::paging::page_size,
                                        x86_64::paging::UserPageAccess::read_write, stack_page),
                      "Cannot load ELF64 into user AddressSpace.");
    mm::kfree(image);

    task::Process* proc = task::create_user_process(
        name, static_cast<mm::AddressSpace&&>(space), entry,
        stack_page + x86_64::paging::page_size - sizeof(uint64_t));
    require_trap_test(proc != nullptr, "Cannot create ELF user process.");
    return proc;
}

void verify_fat32_files() {
    fs::fat32::dump_volume_info();
    fs::fat32::dump_directory_tree();
    require_trap_test(fs::fat32::dump_file_structure("/README.TXT")
                      && fs::fat32::dump_file_structure("/DOCS/NOTE.TXT")
                      && fs::fat32::dump_file_structure("/BIN/HELLO.ELF"),
                      "Cannot inspect FAT32 file structures.");

    // 验证多簇读取与带 offset 的部分读取。
    size_t readme_size = 0;
    require_trap_test(fs::file_size("/README.TXT", readme_size) && readme_size > 600,
                      "Expected multi-cluster /README.TXT.");
    char* buf = static_cast<char*>(mm::kmalloc(readme_size + 1));
    require_trap_test(buf != nullptr, "Cannot allocate README buffer.");
    size_t n = 0;
    require_trap_test(fs::read_file("/README.TXT", 0, buf, readme_size, n) && n == readme_size,
                      "Cannot read /README.TXT.");
    constexpr char prefix[] = "SimpleOS FAT32 root README.\n";
    constexpr char suffix[] = "END_OF_MULTI_CLUSTER_README\n";
    require_trap_test(bytes_equal(buf, prefix, sizeof(prefix) - 1)
                      && bytes_equal(buf + readme_size - (sizeof(suffix) - 1), suffix, sizeof(suffix) - 1),
                      "Multi-cluster /README.TXT content mismatch.");

    char tail[64]{};
    const size_t tail_offset = readme_size - (sizeof(suffix) - 1);
    require_trap_test(fs::read_file("/README.TXT", tail_offset, tail, sizeof(tail), n)
                      && n == sizeof(suffix) - 1
                      && bytes_equal(tail, suffix, sizeof(suffix) - 1),
                      "Offset read across FAT32 clusters failed.");
    mm::kfree(buf);

    // 验证多级树形子目录文件与不存在路径拒绝。
    size_t note_size = 0;
    require_trap_test(fs::file_size("/docs/note.txt", note_size) && note_size > 0,
                      "Case-insensitive nested lookup failed.");
    char note[64]{};
    require_trap_test(fs::read_file("/DOCS/NOTE.TXT", 0, note, sizeof(note), n) && n == note_size,
                      "Cannot read /DOCS/NOTE.TXT.");
    constexpr char expected_note[] = "Nested tree file inside /DOCS/NOTE.TXT.\n";
    require_trap_test(note_size == sizeof(expected_note) - 1
                      && bytes_equal(note, expected_note, note_size),
                      "Nested /DOCS/NOTE.TXT content mismatch.");

    size_t missing = 0;
    require_trap_test(!fs::file_size("/DOCS/NO_SUCH.TXT", missing)
                      && !fs::file_size("/DOCS", missing),
                      "Invalid or directory path was accepted by file_size.");
}

}

extern "C" [[noreturn]] void kernel_main() {
    initialize_trap_test();
    require_trap_test(boot::initialize_physical_memory(), "Cannot initialize physical memory.");
    require_trap_test(drivers::pit::init(100), "Cannot initialize PIT at 100 Hz.");
    require_trap_test(drivers::ata::init(), "Cannot initialize ATA PIO primary master disk.");
    require_trap_test(fs::fat32::mount(), "Cannot mount FAT32 filesystem from ATA disk.");

    uintptr_t before[probe_count];
    sample_free_frames(before);

    verify_fat32_files();

    // 验证损坏镜像被 ELF64 校验器拒绝。
    const char bogus[64] = "not an elf";
    loader::ElfInfo bad_info{};
    require_trap_test(!loader::inspect_elf(bogus, sizeof(bogus), bad_info),
                      "ELF inspector accepted invalid binary.");

    task::SchedulerConfig config{};
    config.policy = task::Policy::round_robin;
    config.rr_time_slice = 2;
    task::initialize_scheduler(config);

    task::Process* hello = spawn_elf_from_fat32("elf_hello", "/BIN/HELLO.ELF");
    task::Process* worker = spawn_elf_from_fat32("elf_worker", "/BIN/WORKER.ELF");
    task::enqueue_ready(*hello);
    task::enqueue_ready(*worker);
    task::run_scheduler();

    require_trap_test(hello->state == task::ProcessState::exited && hello->exit_status == 77
                      && worker->state == task::ProcessState::exited && worker->exit_status == 88,
                      "Loaded ELF64 processes exited with unexpected status.");
    require_trap_test(task::destroy_process(hello) && task::destroy_process(worker),
                      "Cannot destroy ELF64 process PCBs.");

    verify_reclamation(before);
    kprintf_log(LogLevel::INFO, "FAT32 and ELF64 loader self-test passed.\n");
    x86_64::halt();
}

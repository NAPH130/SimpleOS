#include "../trap/test_boot.hpp"
#include "../trap/user_pages.hpp"
#include <drivers/pit.hpp>
#include <mm/memory.hpp>
#include <task/process.hpp>
#include <task/scheduler.hpp>

extern "C" const uint8_t ipc_user_begin[], ipc_user_end[];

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
        require_trap_test(before[index] == after[index], "IPC sync processes leaked a physical frame.");
    }
}

task::Process* spawn_ipc_worker(const char* name) {
    auto space = mm::AddressSpace::create_user(user_pages::arena_begin, user_pages::arena_end);
    user_pages::ProgramPages pages{};
    require_trap_test(space.owns_page_table()
                      && user_pages::prepare(space, ipc_user_begin, ipc_user_end, pages),
                      "Cannot prepare Ring 3 IPC sync process.");
    task::Process* process = task::create_user_process(
        name, static_cast<mm::AddressSpace&&>(space), pages.entry,
        pages.stack_top() - sizeof(uint64_t));
    require_trap_test(process != nullptr, "Cannot create Ring 3 IPC sync PCB.");
    return process;
}

}

extern "C" [[noreturn]] void kernel_main() {
    initialize_trap_test();
    require_trap_test(boot::initialize_physical_memory(), "Cannot initialize physical memory.");
    require_trap_test(drivers::pit::init(100), "Cannot initialize PIT at 100 Hz.");

    uintptr_t before[probe_count];
    sample_free_frames(before);

    task::SchedulerConfig config{};
    config.policy = task::Policy::round_robin;
    config.rr_time_slice = 2;
    task::initialize_scheduler(config);

    task::Process* p1 = spawn_ipc_worker("ipc_sync_1");
    task::Process* p2 = spawn_ipc_worker("ipc_sync_2");
    task::enqueue_ready(*p1);
    task::enqueue_ready(*p2);

    task::run_scheduler();

    const auto stats = task::scheduler_stats();
    require_trap_test(p1->state == task::ProcessState::exited && p1->exit_status == 0
                      && p2->state == task::ProcessState::exited && p2->exit_status == 0
                      && stats.blocks > 0 && stats.wakeups > 0,
                      "Ring 3 IPC sync processes failed or did not block/wake.");

    require_trap_test(task::destroy_process(p1) && task::destroy_process(p2),
                      "Cannot destroy Ring 3 IPC sync PCBs.");

    verify_reclamation(before);
    kprintf_log(LogLevel::INFO, "Ring 3 cross-process IPC semaphore and shared memory sync passed.\n");
    x86_64::halt();
}

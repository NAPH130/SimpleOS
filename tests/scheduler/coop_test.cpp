#include "../trap/test_boot.hpp"
#include "../trap/user_pages.hpp"
#include <mm/memory.hpp>
#include <task/process.hpp>
#include <task/scheduler.hpp>

extern "C" const uint8_t sched_user_begin[], sched_user_end[];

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
        require_trap_test(before[index] == after[index], "Scheduled processes leaked a physical frame.");
    }
}

task::Process* spawn_role(const char* name, uint64_t role) {
    auto space = mm::AddressSpace::create_user(user_pages::arena_begin, user_pages::arena_end);
    user_pages::ProgramPages pages{};
    require_trap_test(space.owns_page_table()
                      && user_pages::prepare(space, sched_user_begin, sched_user_end, pages),
                      "Cannot prepare cooperative user process.");
    uintptr_t stack_frame = 0;
    require_trap_test(space.physical_frame(pages.stack_page, stack_frame),
                      "Cannot locate user stack frame.");
    *static_cast<uint64_t*>(mm::physical_to_virtual(stack_frame)) = role;

    task::Process* process = task::create_user_process(
        name, static_cast<mm::AddressSpace&&>(space), pages.entry,
        pages.stack_top() - sizeof(uint64_t));
    require_trap_test(process != nullptr, "Cannot create cooperative process PCB.");
    return process;
}

}

extern "C" [[noreturn]] void kernel_main() {
    initialize_trap_test();
    require_trap_test(boot::initialize_physical_memory(), "Cannot initialize physical memory.");

    uintptr_t before[probe_count];
    sample_free_frames(before);

    task::SchedulerConfig config{};
    config.policy = task::Policy::round_robin;
    task::initialize_scheduler(config);

    task::Process* proc_a = spawn_role("coop_a", 0x11);
    task::Process* proc_b = spawn_role("coop_b", 0x12);
    task::Process* proc_c = spawn_role("fault_ud", 0x13);
    task::Process* proc_d = spawn_role("fault_gp", 0x14);

    task::enqueue_ready(*proc_a);
    task::enqueue_ready(*proc_b);
    task::enqueue_ready(*proc_c);
    task::enqueue_ready(*proc_d);

    task::run_scheduler();

    require_trap_test(proc_a->state == task::ProcessState::exited && proc_a->exit_status == 11
                      && proc_a->schedule_count == 3,
                      "Process A did not complete cooperative rounds.");
    require_trap_test(proc_b->state == task::ProcessState::exited && proc_b->exit_status == 12
                      && proc_b->schedule_count == 3,
                      "Process B did not complete cooperative rounds.");
    require_trap_test(proc_c->state == task::ProcessState::exited
                      && proc_c->exit_status == task::exception_exit_status(6),
                      "Process C #UD did not terminate cleanly.");
    require_trap_test(proc_d->state == task::ProcessState::exited
                      && proc_d->exit_status == task::exception_exit_status(13),
                      "Process D #GP did not terminate cleanly.");

    require_trap_test(task::destroy_process(proc_a) && task::destroy_process(proc_b)
                      && task::destroy_process(proc_c) && task::destroy_process(proc_d),
                      "Cannot destroy exited process PCBs.");
    verify_reclamation(before);
    kprintf_log(LogLevel::INFO, "Cooperative scheduling and user fault isolation passed.\n");
    x86_64::halt();
}

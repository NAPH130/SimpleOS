#include "../trap/test_boot.hpp"
#include "../trap/user_pages.hpp"
#include <drivers/pit.hpp>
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
        require_trap_test(before[index] == after[index], "Preemptive tasks leaked a physical frame.");
    }
}

task::Process* spawn_role(const char* name, uint64_t role) {
    auto space = mm::AddressSpace::create_user(user_pages::arena_begin, user_pages::arena_end);
    user_pages::ProgramPages pages{};
    require_trap_test(space.owns_page_table()
                      && user_pages::prepare(space, sched_user_begin, sched_user_end, pages),
                      "Cannot prepare preemptive user process.");
    uintptr_t stack_frame = 0;
    require_trap_test(space.physical_frame(pages.stack_page, stack_frame),
                      "Cannot locate user stack frame.");
    *static_cast<uint64_t*>(mm::physical_to_virtual(stack_frame)) = role;

    task::Process* process = task::create_user_process(
        name, static_cast<mm::AddressSpace&&>(space), pages.entry,
        pages.stack_top() - sizeof(uint64_t));
    require_trap_test(process != nullptr, "Cannot create preemptive process PCB.");
    return process;
}

void verify_preemptive_rr() {
    task::SchedulerConfig config{};
    config.policy = task::Policy::round_robin;
    config.rr_time_slice = 2;
    task::initialize_scheduler(config);

    task::Process* p1 = spawn_role("rr_1", 0x21);
    task::Process* p2 = spawn_role("rr_2", 0x22);
    task::enqueue_ready(*p1);
    task::enqueue_ready(*p2);

    task::run_scheduler();

    const auto stats = task::scheduler_stats();
    // 两个任务均未调用 sys_yield；双方都被多次调度且产生抢占说明 PIT 驱动了时间片轮转。
    require_trap_test(p1->state == task::ProcessState::exited && p1->exit_status == 21
                      && p2->state == task::ProcessState::exited && p2->exit_status == 22,
                      "Preemptive RR processes exited with unexpected status.");
    require_trap_test(p1->schedule_count >= 2 && p2->schedule_count >= 2
                      && p1->total_ticks >= 2 && p2->total_ticks >= 2
                      && stats.preemptions >= 2,
                      "Preemptive RR did not interleave CPU-bound processes.");
    require_trap_test(task::destroy_process(p1) && task::destroy_process(p2),
                      "Cannot destroy RR process PCBs.");
    kprintf_log(LogLevel::INFO, "Preemptive Round-Robin scheduling passed.\n");
}

void verify_mlfq() {
    task::SchedulerConfig config{};
    config.policy = task::Policy::mlfq;
    config.mlfq_slices[0] = 1;
    config.mlfq_slices[1] = 2;
    config.mlfq_slices[2] = 4;
    config.mlfq_boost_interval = 10;
    task::initialize_scheduler(config);

    task::Process* long1 = spawn_role("mlfq_l1", 0x31);
    task::Process* long2 = spawn_role("mlfq_l2", 0x32);
    task::Process* short1 = spawn_role("mlfq_s1", 0x33);
    task::enqueue_ready(*long1);
    task::enqueue_ready(*long2);
    task::enqueue_ready(*short1);

    task::run_scheduler();

    const auto stats = task::scheduler_stats();
    require_trap_test(long1->state == task::ProcessState::exited && long1->exit_status == 31
                      && long2->state == task::ProcessState::exited && long2->exit_status == 32
                      && short1->state == task::ProcessState::exited && short1->exit_status == 33,
                      "MLFQ processes exited with unexpected status.");
    // 长计算任务须经历 Q0 -> Q1 -> Q2 降级，短任务留在 Q0，且全局防饥饿提升至少触发一次。
    require_trap_test(long1->demotion_count >= 2 && long2->demotion_count >= 2
                      && short1->demotion_count == 0
                      && stats.boost_count >= 1
                      && long1->schedule_count >= 4 && long2->schedule_count >= 4,
                      "MLFQ demotion, short-task priority, or priority boost failed.");
    require_trap_test(task::destroy_process(long1) && task::destroy_process(long2)
                      && task::destroy_process(short1),
                      "Cannot destroy MLFQ process PCBs.");
    kprintf_log(LogLevel::INFO, "MLFQ demotion and priority boost passed.\n");
}

}

extern "C" [[noreturn]] void kernel_main() {
    initialize_trap_test();
    require_trap_test(boot::initialize_physical_memory(), "Cannot initialize physical memory.");
    require_trap_test(drivers::pit::init(100), "Cannot initialize PIT at 100 Hz.");

    uintptr_t before[probe_count];
    sample_free_frames(before);

    verify_preemptive_rr();
    verify_mlfq();

    verify_reclamation(before);
    kprintf_log(LogLevel::INFO, "Multi-task physical frame reclamation passed.\n");
    x86_64::halt();
}

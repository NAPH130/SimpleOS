#include <arch/x86_64/context.hpp>
#include <arch/x86_64/cpu.hpp>
#include <arch/x86_64/gdt.hpp>
#include <arch/x86_64/paging.hpp>
#include <gui/desktop.hpp>
#include <kernel/console.hpp>
#include <task/process.hpp>
#include <task/scheduler.hpp>

namespace task {
namespace {

struct ReadyQueue {
    Process* head = nullptr;
    Process* tail = nullptr;

    bool empty() const { return head == nullptr; }

    void push_back(Process& process) {
        process.next_ready = nullptr;
        if (tail == nullptr) {
            head = &process;
            tail = &process;
        } else {
            tail->next_ready = &process;
            tail = &process;
        }
    }

    Process* pop_front() {
        Process* front = head;
        if (front == nullptr) {
            return nullptr;
        }
        head = front->next_ready;
        if (head == nullptr) {
            tail = nullptr;
        }
        front->next_ready = nullptr;
        return front;
    }

    void clear() {
        head = nullptr;
        tail = nullptr;
    }
};

SchedulerConfig active_config{};
SchedulerStats stats{};
ReadyQueue ready_queues[mlfq_level_count]{};

x86_64::TaskContext scheduler_context{};
Process* active_process = nullptr;
bool scheduler_running = false;
uint32_t mlfq_ticks_since_boost = 0;
bool boost_pending = false;

uint32_t sanitized_slice(uint32_t ticks) {
    return ticks == 0 ? 1 : ticks;
}

uint32_t slice_for_process(const Process& process) {
    if (active_config.policy == Policy::round_robin) {
        return sanitized_slice(active_config.rr_time_slice);
    }
    const uint8_t level = process.priority_level < mlfq_level_count
        ? process.priority_level : static_cast<uint8_t>(mlfq_level_count - 1);
    return sanitized_slice(active_config.mlfq_slices[level]);
}

bool has_higher_priority_ready(uint8_t level) {
    for (uint8_t queue = 0; queue < level && queue < mlfq_level_count; ++queue) {
        if (!ready_queues[queue].empty()) {
            return true;
        }
    }
    return false;
}

void push_to_policy_queue(Process& process) {
    process.state = ProcessState::ready;
    if (active_config.policy == Policy::round_robin) {
        process.priority_level = 0;
        if (process.slice_remaining == 0) {
            process.slice_remaining = sanitized_slice(active_config.rr_time_slice);
        }
        ready_queues[0].push_back(process);
        return;
    }

    if (process.priority_level >= mlfq_level_count) {
        process.priority_level = mlfq_level_count - 1;
    }
    if (process.slice_remaining == 0) {
        process.slice_remaining = slice_for_process(process);
    }
    ready_queues[process.priority_level].push_back(process);
}

Process* pick_next_ready() {
    const uint8_t limit = active_config.policy == Policy::round_robin ? 1 : mlfq_level_count;
    for (uint8_t level = 0; level < limit; ++level) {
        if (Process* next = ready_queues[level].pop_front()) {
            return next;
        }
    }
    return nullptr;
}

void boost_all_ready_to_top() {
    const uint32_t top_slice = sanitized_slice(active_config.mlfq_slices[0]);
    for (Process* node = ready_queues[0].head; node != nullptr; node = node->next_ready) {
        node->priority_level = 0;
        node->level_ticks_used = 0;
        node->slice_remaining = top_slice;
    }
    for (uint8_t level = 1; level < mlfq_level_count; ++level) {
        while (Process* moved = ready_queues[level].pop_front()) {
            moved->priority_level = 0;
            moved->level_ticks_used = 0;
            moved->slice_remaining = top_slice;
            ready_queues[0].push_back(*moved);
        }
    }
    ++stats.boost_count;
}

void switch_back_to_scheduler(Process& current) {
    x86_64::switch_to(&current.context, &scheduler_context);
}

}

void initialize_scheduler(const SchedulerConfig& config) {
    active_config = config;
    active_config.rr_time_slice = sanitized_slice(config.rr_time_slice);
    for (uint8_t level = 0; level < mlfq_level_count; ++level) {
        active_config.mlfq_slices[level] = sanitized_slice(config.mlfq_slices[level]);
        ready_queues[level].clear();
    }
    stats = {};
    active_process = nullptr;
    scheduler_running = false;
    mlfq_ticks_since_boost = 0;
    boost_pending = false;
}

Policy scheduler_policy() {
    return active_config.policy;
}

SchedulerStats scheduler_stats() {
    return stats;
}

void enqueue_ready(Process& process) {
    const bool had_interrupts = x86_64::interrupts_enabled();
    x86_64::disable_interrupts();
    if (process.state == ProcessState::created) {
        process.priority_level = 0;
        process.level_ticks_used = 0;
        process.slice_remaining = slice_for_process(process);
    }
    push_to_policy_queue(process);
    if (had_interrupts) {
        x86_64::enable_interrupts();
    }
}

bool step_scheduler() {
    if (scheduler_running) {
        return false;
    }

    const bool had_interrupts = x86_64::interrupts_enabled();
    x86_64::disable_interrupts();

    Process* next = pick_next_ready();
    if (next == nullptr) {
        if (had_interrupts) {
            x86_64::enable_interrupts();
        }
        return false;
    }

    const uintptr_t kernel_cr3 = x86_64::paging::read_cr3();
    const uintptr_t default_rsp0 = x86_64::default_ring0_stack_top();
    scheduler_running = true;

    active_process = next;
    next->state = ProcessState::running;
    ++next->schedule_count;
    ++stats.context_switches;

    // 切入任务前先更新 TSS.RSP0 与页表根，确保该任务在 Ring 3 陷入时使用自己的内核栈。
    x86_64::set_ring0_stack(next->kernel_stack_top);
    const uintptr_t target_cr3 = next->address_space.owns_page_table()
        ? next->address_space.page_table_root() : kernel_cr3;
    if (target_cr3 != kernel_cr3) {
        x86_64::paging::write_cr3(target_cr3);
    }

    x86_64::switch_to(&scheduler_context, &next->context);

    // 已回到调度器自己的内核栈且中断关闭。切回内核页表与默认 RSP0 后再做回收或重排。
    if (x86_64::paging::read_cr3() != kernel_cr3) {
        x86_64::paging::write_cr3(kernel_cr3);
    }
    x86_64::set_ring0_stack(default_rsp0);
    active_process = nullptr;

    if (gui::desktop::is_active()) {
        gui::desktop::task_record_tick(next->pid, next->total_ticks,
                                       next->schedule_count, next->demotion_count);
    }

    if (next->state == ProcessState::exited) {
        reclaim_process_resources(*next);
    } else if (next->state == ProcessState::ready) {
        push_to_policy_queue(*next);
    }

    if (boost_pending) {
        boost_pending = false;
        boost_all_ready_to_top();
    }

    scheduler_running = false;
    if (had_interrupts) {
        x86_64::enable_interrupts();
    }
    return true;
}

void run_scheduler() {
    if (scheduler_running) {
        return;
    }

    const bool had_interrupts = x86_64::interrupts_enabled();
    x86_64::disable_interrupts();
    while (step_scheduler()) {
    }
    if (had_interrupts) {
        x86_64::enable_interrupts();
    }
}

void yield() {
    if (!scheduler_running || active_process == nullptr) {
        return;
    }
    const bool had_interrupts = x86_64::interrupts_enabled();
    x86_64::disable_interrupts();

    Process& current = *active_process;
    current.state = ProcessState::ready;
    if (active_config.policy == Policy::round_robin) {
        current.slice_remaining = sanitized_slice(active_config.rr_time_slice);
    }
    // MLFQ 下主动让权不重置 level_ticks_used，防止通过“卡点 yield”规避降级。
    switch_back_to_scheduler(current);

    if (had_interrupts) {
        x86_64::enable_interrupts();
    }
}

void block_current() {
    if (!scheduler_running || active_process == nullptr) {
        kprintf_log(LogLevel::ERROR, "block_current called outside scheduler.\n");
        x86_64::halt();
    }
    x86_64::disable_interrupts();
    Process& current = *active_process;
    current.state = ProcessState::blocked;
    ++stats.blocks;
    switch_back_to_scheduler(current);
}

void wake_up(Process& process) {
    const bool had_interrupts = x86_64::interrupts_enabled();
    x86_64::disable_interrupts();
    if (process.state == ProcessState::blocked) {
        ++stats.wakeups;
        if (active_config.policy == Policy::round_robin) {
            process.slice_remaining = sanitized_slice(active_config.rr_time_slice);
        } else if (process.slice_remaining == 0) {
            process.slice_remaining = slice_for_process(process);
        }
        push_to_policy_queue(process);
    }
    if (had_interrupts) {
        x86_64::enable_interrupts();
    }
}

void on_timer_tick() {
    if (!scheduler_running || active_process == nullptr) {
        return;
    }

    Process& current = *active_process;
    ++current.total_ticks;

    if (active_config.policy == Policy::round_robin) {
        if (current.slice_remaining > 0) {
            --current.slice_remaining;
        }
        if (current.slice_remaining == 0) {
            current.slice_remaining = sanitized_slice(active_config.rr_time_slice);
            current.state = ProcessState::ready;
            ++stats.preemptions;
            switch_back_to_scheduler(current);
        }
        return;
    }

    // MLFQ：先累计当前层已用 tick，再按需触发全局防饥饿提升或层级降级。
    ++mlfq_ticks_since_boost;
    ++current.level_ticks_used;
    if (current.slice_remaining > 0) {
        --current.slice_remaining;
    }

    if (active_config.mlfq_boost_interval > 0
        && mlfq_ticks_since_boost >= active_config.mlfq_boost_interval) {
        mlfq_ticks_since_boost = 0;
        boost_pending = true;
        current.state = ProcessState::ready;
        ++stats.preemptions;
        switch_back_to_scheduler(current);
        return;
    }

    const uint32_t level_quota = slice_for_process(current);
    if (current.level_ticks_used >= level_quota) {
        if (current.priority_level + 1 < mlfq_level_count) {
            ++current.priority_level;
            ++current.demotion_count;
        }
        current.level_ticks_used = 0;
        current.slice_remaining = slice_for_process(current);
        current.state = ProcessState::ready;
        ++stats.preemptions;
        switch_back_to_scheduler(current);
        return;
    }

    if (current.slice_remaining == 0 || has_higher_priority_ready(current.priority_level)) {
        if (current.slice_remaining == 0) {
            current.slice_remaining = level_quota - current.level_ticks_used;
        }
        current.state = ProcessState::ready;
        ++stats.preemptions;
        switch_back_to_scheduler(current);
    }
}

Process* scheduled_current() {
    return active_process;
}

[[noreturn]] void exit_scheduled_current(int status) {
    x86_64::disable_interrupts();
    Process* current = active_process;
    if (current == nullptr || !scheduler_running) {
        kprintf_log(LogLevel::ERROR, "exit_scheduled_current called outside scheduler.\n");
        x86_64::halt();
    }
    current->exit_status = status;
    current->state = ProcessState::exited;
    switch_back_to_scheduler(*current);
    // 已退出进程不会被调度器重新入队，正常路径不会返回此处。
    x86_64::halt();
}

}

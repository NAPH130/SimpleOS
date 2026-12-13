#include "../trap/test_boot.hpp"
#include <arch/x86_64/cpu.hpp>
#include <drivers/pit.hpp>
#include <mm/memory.hpp>
#include <task/process.hpp>
#include <task/scheduler.hpp>

namespace {

constexpr uint32_t pit_hz = 100;
constexpr uint32_t ms_per_tick = 1000 / pit_hz;
constexpr uint64_t short_target_ticks = 2;
constexpr uint64_t long_target_ticks = 15;
constexpr uint32_t queue_slices[task::mlfq_level_count] = {1, 2, 4};

uint64_t sched_base_tick = 0;
uint32_t dispatch_seq = 0;

struct TaskTiming {
    const char* name = nullptr;
    uint64_t target_ticks = 0;
    uint32_t enqueue_order = 0;
    uint32_t first_order = 0;
    uint64_t start_tick = 0; // 首次被调度执行的相对 tick
    uint64_t end_tick = 0;   // 任务完成退出的相对 tick
};

enum class EventKind {
    start,
    demoted,
    boosted,
    turn,
    done,
};

uint64_t relative_tick() {
    const uint64_t now = drivers::pit::ticks();
    return now >= sched_base_tick ? (now - sched_base_tick) : 0;
}

unsigned digits_of(unsigned value) {
    unsigned count = 1;
    while (value >= 10) {
        value /= 10;
        ++count;
    }
    return count;
}

void print_u_pad(unsigned value, unsigned width) {
    const unsigned len = digits_of(value);
    for (unsigned i = len; i < width; ++i) {
        kprintf(" ");
    }
    kprintf("%u", value);
}

void print_s_pad(const char* text, unsigned width) {
    unsigned len = 0;
    while (text[len] != '\0') {
        ++len;
    }
    kprintf("%s", text);
    for (unsigned i = len; i < width; ++i) {
        kprintf(" ");
    }
}

void print_tick_ms(uint64_t tick) {
    kprintf("t=");
    print_u_pad(static_cast<unsigned>(tick), 2);
    kprintf(" (");
    print_u_pad(static_cast<unsigned>(tick * ms_per_tick), 3);
    kprintf("ms)");
}

// 实时逐步输出当前调度事件（打印整行期间关中断，避免多线程串口字符交错）。
uint32_t print_live(EventKind kind, const task::Process& self, uint8_t prev_level,
                    uint64_t boost_count, bool assign_seq) {
    const bool had_if = x86_64::interrupts_enabled();
    x86_64::disable_interrupts();

    const uint32_t seq = assign_seq ? ++dispatch_seq : 0;
    const uint64_t tick = relative_tick();
    const unsigned level = static_cast<unsigned>(self.priority_level);
    const unsigned quota = static_cast<unsigned>(queue_slices[level]);

    kprintf("  [");
    if (seq != 0) {
        kprintf("#");
        print_u_pad(seq, 2);
    } else {
        kprintf("   ");
    }
    kprintf(" | ");
    print_tick_ms(tick);
    kprintf("] [Q%u] ", level);
    print_s_pad(self.name, 7);
    kprintf(" : ");

    switch (kind) {
        case EventKind::start:
            kprintf("start running (quota=%u tick)\n", quota);
            break;
        case EventKind::demoted:
            kprintf("demoted Q%u -> Q%u (quota=%u ticks, used=%u)\n",
                    static_cast<unsigned>(prev_level),
                    level,
                    quota,
                    static_cast<unsigned>(self.total_ticks));
            break;
        case EventKind::boosted:
            kprintf("boosted -> Q%u (boost #%u, quota=%u tick, used=%u)\n",
                    level,
                    static_cast<unsigned>(boost_count),
                    quota,
                    static_cast<unsigned>(self.total_ticks));
            break;
        case EventKind::turn:
            kprintf("continue in Q%u (quota=%u ticks, used=%u)\n",
                    level,
                    quota,
                    static_cast<unsigned>(self.total_ticks));
            break;
        case EventKind::done:
            kprintf("finish! (total_used=%u ticks, demotions=%u)\n",
                    static_cast<unsigned>(self.total_ticks),
                    static_cast<unsigned>(self.demotion_count));
            break;
    }

    if (had_if) {
        x86_64::enable_interrupts();
    }
    return seq;
}

void print_summary_row(const task::Process& proc, const TaskTiming& timing) {
    kprintf("  ");
    print_s_pad(proc.name, 9);
    kprintf(" ");
    print_u_pad(timing.enqueue_order, 2);
    kprintf("   ");
    print_u_pad(timing.first_order, 2);
    kprintf("    ");
    print_tick_ms(timing.start_tick);
    kprintf("  ");
    print_tick_ms(timing.end_tick);
    kprintf("  ");
    print_u_pad(static_cast<unsigned>(proc.total_ticks), 4);
    kprintf("      ");
    print_u_pad(static_cast<unsigned>(proc.schedule_count), 3);
    kprintf("    ");
    print_u_pad(static_cast<unsigned>(proc.demotion_count), 4);
    kprintf("       Q%u\n", static_cast<unsigned>(proc.priority_level));
}

// 统一任务执行入口：按 target_ticks（短任务 2 ticks，长任务 15 ticks）占用 CPU，
// 实时输出每次被调度切入的事件原因，并记录起止时间。
void timed_task_entry(void* arg) {
    task::Process* self = task::scheduled_current();
    auto* timing = static_cast<TaskTiming*>(arg);
    require_trap_test(self != nullptr && timing != nullptr, "timed_task_entry missing context.");

    timing->start_tick = relative_tick();

    uint64_t last_schedule_seen = 0;
    uint8_t last_level = self->priority_level;
    uint64_t last_boost_seen = task::scheduler_stats().boost_count;

    while (self->total_ticks < timing->target_ticks) {
        if (self->schedule_count != last_schedule_seen) {
            const uint64_t boosts = task::scheduler_stats().boost_count;
            EventKind kind = EventKind::turn;
            if (last_schedule_seen == 0) {
                kind = EventKind::start;
            } else if (boosts > last_boost_seen) {
                kind = EventKind::boosted;
            } else if (self->priority_level > last_level) {
                kind = EventKind::demoted;
            }

            const uint32_t seq = print_live(kind, *self, last_level, boosts, true);
            if (last_schedule_seen == 0) {
                timing->first_order = seq;
            }
            last_schedule_seen = self->schedule_count;
            last_level = self->priority_level;
            last_boost_seen = boosts;
        }
        asm volatile("pause" ::: "memory");
    }

    timing->end_tick = relative_tick();
    (void)print_live(EventKind::done, *self, last_level,
                     task::scheduler_stats().boost_count, false);
}

}

extern "C" [[noreturn]] void kernel_main() {
    // 步骤 1：初始化串口、中断表、物理内存与 100 Hz PIT 定时器（1 tick = 10 ms）。
    initialize_trap_test();
    require_trap_test(boot::initialize_physical_memory(), "Cannot initialize physical memory.");
    require_trap_test(drivers::pit::init(pit_hz), "Cannot initialize PIT at 100 Hz.");

    const mm::MemoryStats initial_mem = mm::memory_stats();
    kprintf_log(LogLevel::INFO, "[Step 1] Console, IDT, PIT (%u Hz, %u ms/tick) and RAM ready (free_frames=%u).\n",
                pit_hz, ms_per_tick, static_cast<unsigned>(initial_mem.free_frames));

    // 步骤 2：配置 MLFQ 策略（Q0=1, Q1=2, Q2=4 ticks，每 12 ticks 全局防饥饿提升）。
    task::SchedulerConfig config{};
    config.policy = task::Policy::mlfq;
    config.mlfq_slices[0] = queue_slices[0];
    config.mlfq_slices[1] = queue_slices[1];
    config.mlfq_slices[2] = queue_slices[2];
    config.mlfq_boost_interval = 12;
    task::initialize_scheduler(config);
    kprintf_log(LogLevel::INFO,
                "[Step 2] MLFQ configured: Q0=%u, Q1=%u, Q2=%u, boost=%u; short=%u ticks, long=%u ticks.\n",
                queue_slices[0], queue_slices[1], queue_slices[2], config.mlfq_boost_interval,
                static_cast<unsigned>(short_target_ticks), static_cast<unsigned>(long_target_ticks));

    // 步骤 3：创建 3 个短任务（2 ticks）+ 3 个长任务（15 ticks），按“2短 2长 1短 1长”顺序入队。
    TaskTiming timings[6]{};
    const char* names[6] = {"short_1", "short_2", "long_1", "long_2", "short_3", "long_3"};
    const uint64_t targets[6] = {
        short_target_ticks, short_target_ticks,
        long_target_ticks, long_target_ticks,
        short_target_ticks, long_target_ticks,
    };

    task::Process* procs[6]{};
    for (int i = 0; i < 6; ++i) {
        timings[i].name = names[i];
        timings[i].target_ticks = targets[i];
        timings[i].enqueue_order = static_cast<uint32_t>(i + 1);
        procs[i] = task::create_kernel_thread(names[i], timed_task_entry, &timings[i]);
        require_trap_test(procs[i] != nullptr, "Failed to create MLFQ demo process.");
        task::enqueue_ready(*procs[i]);
    }
    kprintf_log(LogLevel::INFO, "[Step 3] Enqueue order: short_1, short_2, long_1, long_2, short_3, long_3.\n");

    // 步骤 4：对齐到 100 Hz 时钟边界后启动 MLFQ 调度循环，运行过程中实时逐步打印轨迹。
    kprintf_log(LogLevel::INFO, "[Step 4] MLFQ Execution Trace (100 Hz, 1 tick = 10 ms):\n");
    x86_64::enable_interrupts();
    const uint64_t sync_tick = drivers::pit::ticks();
    while (drivers::pit::ticks() == sync_tick) {
        asm volatile("pause" ::: "memory");
    }
    x86_64::disable_interrupts();
    sched_base_tick = drivers::pit::ticks();
    task::run_scheduler();
    const uint64_t elapsed_ticks = relative_tick();

    // 步骤 5：打印按入队顺序排列的任务汇总表，并校验短任务早完成、长任务多级降级与防饥饿提升。
    const task::SchedulerStats stats = task::scheduler_stats();
    kprintf_log(LogLevel::INFO,
                "[Step 5] Summary (elapsed=%u ticks / %ums, switches=%u, preemptions=%u, boosts=%u):\n",
                static_cast<unsigned>(elapsed_ticks),
                static_cast<unsigned>(elapsed_ticks * ms_per_tick),
                static_cast<unsigned>(stats.context_switches),
                static_cast<unsigned>(stats.preemptions),
                static_cast<unsigned>(stats.boost_count));
    kprintf("  Task      Enq  1st  Start         End           CPU_Ticks  Sched  Demotions  Final_Q\n");
    for (int i = 0; i < 6; ++i) {
        print_summary_row(*procs[i], timings[i]);
    }

    require_trap_test(procs[0]->priority_level <= 1 && procs[1]->priority_level <= 1 && procs[4]->priority_level <= 1,
                      "Short jobs (2 ticks) should finish before reaching Q2.");
    require_trap_test(procs[2]->demotion_count >= 2 && procs[3]->demotion_count >= 2 && procs[5]->demotion_count >= 2,
                      "Long jobs (15 ticks) should experience Q0 -> Q1 -> Q2 demotion.");
    require_trap_test(stats.boost_count >= 1, "MLFQ priority boost did not trigger.");

    // 步骤 6：销毁全部 6 个 PCB，核对物理页帧 0 泄漏。
    for (int i = 0; i < 6; ++i) {
        require_trap_test(task::destroy_process(procs[i]), "Cannot destroy MLFQ demo PCB.");
    }
    const mm::MemoryStats final_mem = mm::memory_stats();
    require_trap_test(final_mem.free_frames == initial_mem.free_frames,
                      "MLFQ demo leaked physical frames.");
    kprintf_log(LogLevel::INFO, "[Step 6] MLFQ demo passed: free_frames restored %u -> %u (0 leaked).\n",
                static_cast<unsigned>(initial_mem.free_frames),
                static_cast<unsigned>(final_mem.free_frames));
    x86_64::halt();
}

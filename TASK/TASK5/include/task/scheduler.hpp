#pragma once

#include <stdint.h>

namespace task {

struct Process;

inline constexpr uint8_t mlfq_level_count = 3;

enum class Policy {
    round_robin,
    mlfq,
};

struct SchedulerConfig {
    Policy policy = Policy::round_robin;
    uint32_t rr_time_slice = 2;                          // RR 每次时间片长度（ticks）。
    uint32_t mlfq_slices[mlfq_level_count] = {1, 2, 4};  // MLFQ 三级队列配额（Q0/Q1/Q2）。
    uint32_t mlfq_boost_interval = 12;                   // MLFQ 全局防饥饿提升周期（ticks），0 禁用。
};

struct SchedulerStats {
    uint64_t context_switches = 0;
    uint64_t preemptions = 0;
    uint64_t boost_count = 0;
    uint64_t blocks = 0;
    uint64_t wakeups = 0;
};

// 按指定策略初始化调度器并清空就绪队列。须在关中断且无正在运行调度循环时调用。
void initialize_scheduler(const SchedulerConfig& config = {});
Policy scheduler_policy();
SchedulerStats scheduler_stats();

// 将新建或就绪的进程加入对应策略队列；进程在排队和运行期间须保持有效。
void enqueue_ready(Process& process);

// 运行一次调度时间片（选中一个就绪任务执行至让权/抢占/阻塞/退出后返回）。
// 若本轮执行了任务返回 true，无就绪任务返回 false；供图形 Shell 在时间片间隙处理键鼠输入。
[[nodiscard]] bool step_scheduler();

// 运行调度循环，直到所有已入队进程全部退出并完成资源回收。
void run_scheduler();

// 当前任务主动让出 CPU（由 sys_yield 或内核线程调用）。
void yield();

// 将当前任务置为阻塞状态并切回调度器。调用方须先在关中断状态下把当前任务挂入等待队列，
// 并在保持 IF=0 的前提下调用本函数，避免丢失唤醒。
void block_current();

// 唤醒处于阻塞状态的任务并放回就绪队列；若任务并非阻塞状态则忽略。
void wake_up(Process& process);

// 由 PIT 时钟中断在发送 EOI 后调用，负责时间片记账、MLFQ 降级/防饥饿提升与抢占。
void on_timer_tick();

// 内部协作接口：供 process.cpp 查询或退出受调度器管理的当前任务。
Process* scheduled_current();
[[noreturn]] void exit_scheduled_current(int status);

}

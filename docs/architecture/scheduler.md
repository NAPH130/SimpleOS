# 任务管理与调度架构

SimpleOS 的多任务子系统由进程控制块（PCB）、汇编上下文切换、8259A PIC/8254 PIT 硬件周期时钟，以及解耦的调度策略（时间片轮转 RR 与 3 级多级反馈队列 MLFQ）组成。每个用户进程拥有独立的 16 KiB 内核栈与独立页表，退出或触发致命异常后由调度器在内核主栈上安全回收全部物理页帧。 [进程接口](../../include/task/process.hpp) · [调度接口](../../include/task/scheduler.hpp)

```mermaid
flowchart TD
    S["run_scheduler()（内核主栈 / 内核 CR3 / IF=0）"] -->|"选出 next，更新 TSS.RSP0 与 CR3"| SW1["switch_to(&scheduler_context, &next->context)"]
    SW1 -->|"首次运行"| T["task_trampoline() → iretq 进入 Ring 3"]
    SW1 -->|"恢复运行"| R["从原内核栈返回 Trap / sys_yield → iretq"]
    T --> U["用户态执行（PIC 初始化后 IF=1）"]
    R --> U
    U -->|"sys_yield / PIT 抢占 / sys_exit / 用户致命异常"| SW2["switch_to(&current->context, &scheduler_context)"]
    SW2 -->|"切回内核 CR3 与默认 RSP0"| C{"返回状态"}
    C -->|"ready"| Q["按 RR 或 MLFQ 策略重入队（含防饥饿提升）"]
    C -->|"blocked"| B["停留在同步等待队列，等待 wake_up() 重新入队"]
    C -->|"exited"| F["回收 AddressSpace 与内核栈页帧"]
    Q --> S
    F --> S
```

## 进程控制块与独立内核栈

`task::Process` 记录进程的 `pid`、状态（`created` / `ready` / `running` / `blocked` / `exited`）、退出状态、调度统计字段（`priority_level`、`level_ticks_used`、`slice_remaining`、`total_ticks`、`schedule_count`、`demotion_count`）、自有的 `mm::AddressSpace`，以及独立内核栈和 `TaskContext`。 [进程实现](../../src/task/process.cpp)

- **独立内核栈与动态 `TSS.RSP0`。** `create_user_process()` 与 `create_kernel_thread()` 为每个任务申请 4 张连续物理页帧（16 KiB）作为独立内核栈。调度器切入任务前调用 `x86_64::set_ring0_stack(next->kernel_stack_top)` 更新 `TSS.RSP0`，使该任务在 Ring 3 触发系统调用、时钟中断或异常时，CPU 自动将 `TrapFrame` 压入该任务自己的内核栈，互不干扰。 [GDT 与 TSS](../../src/arch/x86_64/gdt.cpp)
- **伪造初始栈与 `task_trampoline()`。** 新建任务在栈顶预置占位返回地址 `0`（保证进入 C++ 时 `RSP` 满足 System V AMD64 的 `8 mod 16` 对齐）、`task_trampoline` 入口地址以及 6 个初值为 `0` 的被调用者保存寄存器。首次被 `switch_to()` 选中后，由 `task_trampoline()` 进入内核线程函数或通过 `enter_user_mode_with_flags()` 切入 Ring 3。 [上下文切换汇编](../../src/arch/x86_64/switch_to.S) · [用户态入口汇编](../../src/arch/x86_64/enter_user_mode.S)

## 上下文切换与中心调度循环

`switch_to(TaskContext* current, const TaskContext* next)` 在关中断状态下运行，只需按 System V AMD64 ABI 保存和恢复 `rbx`、`rbp`、`r12`–`r15` 以及栈顶指针 `rsp`，末尾 `ret` 即从目标内核栈继续执行。

调度器采用中心切换（Hub-Switch）模型：任务在 `yield()`、时钟抢占、`block_current()` 或 `exit_current()` 时统一先切换回 `scheduler_context`（运行在引导内核栈和内核页表下），再由 `run_scheduler()` 统一切回内核 `CR3` 与默认 `TSS.RSP0`，并完成重入队、保持阻塞等待或资源回收。这样可以避免任务在自身内核栈和自身页表上释放自己的页表根和栈页帧。`wake_up(Process&)` 供同步原语将阻塞任务放回就绪队列。 [调度实现](../../src/task/scheduler.cpp) · [同步与互斥架构](sync.md)

## 硬件定时器与抢占链路

- **8259A PIC 重映射。** `drivers::pic::init()` 将主从 8259A 的 IRQ 0–15 映射到 IDT 向量 `32–47`，避开 `0–31` 号 CPU 异常，并默认屏蔽全部 IRQ。 [PIC 驱动](../../src/drivers/pic.cpp)
- **8254 PIT 周期时钟。** `drivers::pit::init(frequency_hz)` 配置通道 0 为模式 3 方波发生器并解除 IRQ 0 屏蔽（自检默认 100 Hz，约 10 ms 一次滴答）。 [PIT 驱动](../../src/drivers/pit.cpp)
- **先 EOI 后抢占。** IDT 的 `32–47` 号门均配置为 `DPL=0` 中断门，进入时 CPU 自动清零 `IF`。`trap.cpp` 收到 IRQ 0 后**先发送 PIC EOI 再调用 `pit::on_irq()`**，确保抢占切换后的下一任务在 `iretq` 恢复 `IF=1` 时能够继续接收后续时钟中断。未初始化 PIC 时，用户态保持 `IF=0`，避免未重映射的默认 PIC 触发冲突向量。 [Trap 分发](../../src/arch/x86_64/trap.cpp)

## 调度策略：RR 与 3 级 MLFQ

`initialize_scheduler(config)` 通过 `SchedulerConfig::policy` 切换策略，共享同一套底层切换机制。

| 策略 | 队列结构 | 抢占与重排规则 | 防饥饿 / 防作弊 |
| --- | --- | --- | --- |
| `Policy::round_robin` | 单 FIFO 就绪队列 | 每次分配固定时间片 `rr_time_slice`（默认 2 ticks）；时间片归零或主动 `sys_yield` 后回到队尾。 | 所有就绪任务严格轮转，天然无饥饿。 |
| `Policy::mlfq` | 3 级优先队列 `Q0`/`Q1`/`Q2`（默认配额 `1`/`2`/`4` ticks） | 新任务入 `Q0`；始终优先调度最高非空队列；耗尽当前层累计配额 `level_ticks_used` 后降一级（`Q0 → Q1 → Q2`）。 | ① 每隔 `mlfq_boost_interval`（默认 12 ticks）将全部就绪任务提升回 `Q0` 防止低优饥饿；② 主动 `sys_yield` 不清零 `level_ticks_used`，防止“卡点让权”规避降级。 |

## QEMU 验证

- `make test-timer`：配置 100 Hz PIT 并执行 `sti`/`hlt` 循环，验证 IRQ 0 入口、EOI 与连续 10 次周期中断返回。 [定时器自检](../../tests/scheduler/timer_test.cpp)
- `make test-sched-coop`：运行 4 个独立页表的 Ring 3 进程（两个通过 `sys_yield` 交替输出、一个触发 `#UD`、一个执行特权指令 `cli` 触发 `#GP`），验证协作轮转、用户态致命异常隔离与物理页帧零泄漏。 [协作自检](../../tests/scheduler/coop_test.cpp)
- `make test-sched-preempt`：在 100 Hz PIT 驱动下，先验证两个不含 `sys_yield` 的计算进程被 RR 时间片抢占交替执行，再验证 MLFQ 下双长任务 `Q0 → Q1 → Q2` 降级、短任务保持 `Q0`、全局 Priority Boost 触发及全部物理页帧完整回收。 [抢占与 MLFQ 自检](../../tests/scheduler/preempt_test.cpp)

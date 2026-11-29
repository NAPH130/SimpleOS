# 开发路线与阶段验收

SimpleOS 已完成第 1–4 阶段基线并通过全部 `make -j8 test` 自检（共 13 项 QEMU 镜像自检与 1 项宿主机控制台测试）：Limine BIOS 启动、COM1 串口分级日志、完整 CPU 异常诊断与 `#DF` 应急栈、8259A PIC + 8254 PIT 周期时钟中断、Ring 3 切入与 `int 0x80` 系统调用、4 KiB 物理页帧位图分配器、内核堆、独立 4/5 级动态用户页表，以及支持协作式让权、抢占式 RR 与 3 级 MLFQ（含防饥饿提升）的多任务调度器。 [构建、运行与验证](../guides/getting-started.md) · [内存管理架构](../architecture/memory.md) · [任务管理与调度架构](../architecture/scheduler.md)

## 课程评分对照

按课程评分标准，6 个实验层级各含基本功能（8 分：能运行 4 分 + 文档/报告 3 分 + 随堂提问 1 分）与进阶实现（1 分），另设高端拓展（6 分）。下表对照当前完成度与验证入口。

| 评分层级 | 课程要求要点 | 当前完成度 | 已有实现与进阶亮点 | 验收命令 / 下一步 |
| --- | --- | --- | --- | --- |
| 1. 环境搭建与最小内核 | WSL2 Ubuntu + GCC/Make/QEMU，最小内核启动与输出 | 已完成 | Limine BIOS 启动、COM1 串口驱动、`kprintf`/`kprintf_log` 格式化与 ANSI 分级日志、自动化 QEMU 启动验收脚本。 | `make test-boot` 与宿主机 `console_test` 已通过。如课程硬性要求演示手写 MBR，另行确认。 |
| 2. 引导、中断与系统调用 | 封装中断、`Printf()`、CPU 切换，以及内核外程序调用 System Call | 已完成 | GDT/TSS（动态 `RSP0` + `#DF` `IST1`）、IDT 0–31 异常 + 32–47 硬件 IRQ、8259A PIC + 8254 PIT、Ring 3 切换、`switch_to`、`int 0x80`（7 个系统调用）与全部用户态致命异常隔离退出。 | `make test-ud/gp/pf/de/ss/df/ring3/syscall/timer` 全部通过。 |
| 3. 内存管理 | 区分内核与用户空间并将用户程序拷贝至用户空间运行（基线仅要求可变分区） | 已完成（含分页进阶） | 物理页帧位图分配器（含连续页）、内核堆（拆分/双向合并/空段归还）、独立 4/5 级硬件分页（高半区共享 + NX + 失败回滚）、`AddressSpace` 区间管理与多进程同地址隔离。 | `make test-frames`、`make test-syscall` 与 `make test-sched-*` 均验证页帧零泄漏。 |
| 4. 调度算法 | 建立多个独立用户程序并提供调度 | 已完成（含 MLFQ 进阶） | `Process` PCB 与 16 KiB 独立内核栈、`switch_to` 汇编切换、协作式 `sys_yield`、PIT 抢占式时间片轮转（RR），以及 3 级多级反馈队列（MLFQ，含防作弊记账与防饥饿 Priority Boost）。 | `make test-sched-coop` 与 `make test-sched-preempt` 已通过。 |
| 5. 同步与互斥 | 仿真 P-V 操作，解决银行账户存取款并发锁问题 | 下一阶段（已预留接口） | `include/sync/primitives.hpp` 已预留 `SpinLock`、`Mutex`、`Semaphore` 接口；`ProcessState::blocked` 已在 PCB 中预留。 | 见下方「阶段 5：同步原语与银行并发仿真」。 |
| 6. 文件系统与 ELF64 | 选取文件显示头信息与内部组织结构（FAT32、ELF） | 待实现（已预留接口） | `include/fs/vfs.hpp` 与 `include/loader/elf.hpp` 已预留接口。 | 见下方「阶段 6：FAT32 文件系统与 ELF64 装载」。 |
| 拓展（高端加分） | GUI、安全、SMP/网络、分布式等拓展能力 | 规划中 | 计划优先实现 Limine Framebuffer 图形输出与内核状态监控桌面（或交互式 Shell）。 | 待第 5–6 阶段稳定后推进。 |

## 近期开发计划

### 阶段 5：同步原语与银行并发仿真（下一阶段）

1. **自旋锁与关中断保护。** 实现 `kernel::sync::SpinLock`（原子操作 + 保存/恢复 `IF` 标志），并为物理页帧分配器、内核堆、调度器与串口控制台提供并发安全保护。
2. **调度器阻塞/唤醒与互斥锁、P/V 信号量。** 在调度器中补充阻塞当前任务（`ProcessState::blocked`）与唤醒入队接口，实现带 FIFO 等待队列的 `Mutex` 与 `Semaphore`（`wait()` / `signal()` 对应 P/V 操作）。
3. **银行账户存取款对比仿真。** 编写可复现的并发仿真自检：先在抢占式调度下演示无锁并发存取款导致余额丢失（竞态条件），再演示使用 `Semaphore`（P/V）与 `Mutex` 保护后多任务高频存取款余额严格一致。

### 阶段 6：FAT32 文件系统与 ELF64 装载

1. **FAT32 解析与结构展示。** 接入磁盘/内存镜像读取后端，解析 FAT32 引导扇区（BPB）、FAT 表簇链与根目录项，提供文件列表与头信息/内部组织结构打印，实现 `fs::file_size()` / `fs::read_file()`。
2. **ELF64 解析与装载。** 实现 `loader::load_elf()`，校验 ELF64 魔数与架构字段，输出 ELF Header 与 Program Header 表结构，将各 `PT_LOAD` 段按权限（只读可执行/可读写）映射进目标 `AddressSpace` 并清零 `.bss`。
3. **从文件加载并调度用户程序。** 将独立编译的 ELF64 用户程序放入 FAT32 镜像，内核读取解析后直接创建进程并交给调度器运行。

### 高端拓展方向

基础 6 项验收完成后，优先基于 Limine Framebuffer 实现图形绘制层（位图字体、窗口/状态栏、任务与内存实时监控视图）或简单交互式串口/图形控制台，将已实现的调度（RR/MLFQ 队列与 tick 统计）、内存、同步与文件系统结果直观可视化展示。

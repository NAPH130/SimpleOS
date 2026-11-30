# 开发路线与阶段验收

SimpleOS 已完成第 1–5 阶段基线并通过全部 `make -j8 test` 自检（共 14 项 QEMU 镜像自检与 1 项宿主机控制台测试）：Limine BIOS 启动、COM1 串口分级日志、完整 CPU 异常诊断与 `#DF` 应急栈、8259A PIC + 8254 PIT 周期时钟中断、Ring 3 切入与 `int 0x80` 系统调用、4 KiB 物理页帧位图分配器、内核堆、独立 4/5 级动态用户页表、支持 RR 与 3 级 MLFQ 的多任务调度器，以及 `SpinLock` / `Mutex` / `Semaphore` P-V 同步原语与银行存取款并发仿真。 [构建、运行与验证](../guides/getting-started.md) · [任务管理与调度架构](../architecture/scheduler.md) · [同步与互斥架构](../architecture/sync.md)

## 课程评分对照

按课程评分标准，6 个实验层级各含基本功能（8 分：能运行 4 分 + 文档/报告 3 分 + 随堂提问 1 分）与进阶实现（1 分），另设高端拓展（6 分）。下表对照当前完成度与验证入口。

| 评分层级 | 课程要求要点 | 当前完成度 | 已有实现与进阶亮点 | 验收命令 / 下一步 |
| --- | --- | --- | --- | --- |
| 1. 环境搭建与最小内核 | WSL2 Ubuntu + GCC/Make/QEMU，最小内核启动与输出 | 已完成 | Limine BIOS 启动、COM1 串口驱动、`kprintf`/`kprintf_log` 格式化与 ANSI 分级日志、自动化 QEMU 启动验收脚本。 | `make test-boot` 与宿主机 `console_test` 已通过。如课程硬性要求演示手写 MBR，另行确认。 |
| 2. 引导、中断与系统调用 | 封装中断、`Printf()`、CPU 切换，以及内核外程序调用 System Call | 已完成 | GDT/TSS（动态 `RSP0` + `#DF` `IST1`）、IDT 0–31 异常 + 32–47 硬件 IRQ、8259A PIC + 8254 PIT、Ring 3 切换、`switch_to`、`int 0x80`（7 个系统调用）与全部用户态致命异常隔离退出。 | `make test-ud/gp/pf/de/ss/df/ring3/syscall/timer` 全部通过。 |
| 3. 内存管理 | 区分内核与用户空间并将用户程序拷贝至用户空间运行（基线仅要求可变分区） | 已完成（含分页进阶） | 物理页帧位图分配器（含连续页）、内核堆（拆分/双向合并/空段归还）、独立 4/5 级硬件分页（高半区共享 + NX + 失败回滚）、`AddressSpace` 区间管理与多进程同地址隔离。 | `make test-frames`、`make test-syscall`、`make test-sched-*` 与 `make test-sync` 均验证页帧零泄漏。 |
| 4. 调度算法 | 建立多个独立用户程序并提供调度 | 已完成（含 MLFQ 进阶） | `Process` PCB 与 16 KiB 独立内核栈、`switch_to` 汇编切换、协作式 `sys_yield`、PIT 抢占式时间片轮转（RR）、3 级 MLFQ（含防作弊记账与防饥饿 Priority Boost）与阻塞/唤醒队列。 | `make test-sched-coop` 与 `make test-sched-preempt` 已通过。 |
| 5. 同步与互斥 | 仿真 P-V 操作，解决银行账户存取款并发锁问题 | 已完成（含计数信号量与互斥锁进阶） | `SpinLock`（原子+保存/恢复 `IF`）、阻塞式 `Semaphore`（FIFO 直接移交防饥饿 P/V）、带所有权校验的 `Mutex`，以及无锁银行竞态 vs P/V 银行存取款、`Mutex` 转账守恒与生产者-消费者流水队列仿真。 | `make test-sync` 已通过并验证页帧零泄漏。 |
| 6. 文件系统与 ELF64 | 选取文件显示头信息与内部组织结构（FAT32、ELF） | 下一阶段（已预留接口） | `include/fs/vfs.hpp` 与 `include/loader/elf.hpp` 已预留接口。 | 见下方「阶段 6：FAT32 文件系统与 ELF64 装载」。 |
| 拓展（高端加分） | GUI、安全、SMP/网络、分布式等拓展能力 | 规划中 | 计划优先实现 Limine Framebuffer 图形输出与内核状态监控桌面（或交互式 Shell）。 | 待第 6 阶段稳定后推进。 |

## 近期开发计划

### 阶段 6：FAT32 文件系统与 ELF64 装载（下一阶段）

1. **FAT32 解析与结构展示。** 构建或挂载 FAT32 镜像（如通过 Limine Module 载入内存盘或 ATA PIO 磁盘驱动），解析 FAT32 引导扇区（BPB）、FAT 表簇链与目录项，打印文件头信息与内部组织结构，并实现 `fs::file_size()` / `fs::read_file()`。
2. **ELF64 解析与装载。** 实现 `loader::load_elf()`，校验 ELF64 魔数、架构与程序头表，打印 ELF Header 与各 `PT_LOAD` 段结构，按权限（只读可执行 / 可读写）映射进目标 `AddressSpace` 并清零 `.bss`。
3. **从 FAT32 装载并调度执行真实 ELF64 用户程序。** 将独立编译的 ELF64 用户程序打包进 FAT32 镜像，内核从文件系统读取、解析、装载并交给调度器运行，退出后完整回收物理页帧。

### 高端拓展方向

基础 6 项验收完成后，优先基于 Limine Framebuffer 实现图形绘制层（位图字体、窗口/状态栏、任务与内存实时监控视图）或交互式串口/图形控制台，将调度（RR/MLFQ 队列与统计）、内存、同步与文件系统解析结果直观可视化展示。

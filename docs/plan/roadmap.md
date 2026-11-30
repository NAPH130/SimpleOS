# 开发路线与阶段验收

SimpleOS 已完成全部 **6 个课程基础与进阶阶段**，并通过全部 `make -j8 test` 自动化自检（共 15 项 QEMU 镜像自检与 1 项宿主机控制台测试）：Limine BIOS 启动与串口分级日志、完整 CPU 异常与 8259A PIC/8254 PIT 周期时钟中断、Ring 3 与系统调用、物理页帧位图 + 内核堆 + 4/5 级独立用户页表、协作式/抢占式 RR 与 3 级 MLFQ 调度、`SpinLock`/`Mutex`/`Semaphore` P-V 与银行存取款并发仿真，以及 ATA PIO 磁盘驱动 + FAT32 树形文件系统 + ELF64 解析与装载执行。 [构建、运行与验证](../guides/getting-started.md) · [任务管理与调度架构](../architecture/scheduler.md) · [同步与互斥架构](../architecture/sync.md) · [文件系统与 ELF64](../architecture/fs-elf.md)

## 课程评分对照

按课程评分标准，6 个实验层级各含基本功能（8 分：能运行 4 分 + 文档/报告 3 分 + 随堂提问 1 分）与进阶实现（1 分），另设高端拓展（6 分）。下表对照当前完成度与验证入口。

| 评分层级 | 课程要求要点 | 当前完成度 | 已有实现与进阶亮点 | 验收命令 / 下一步 |
| --- | --- | --- | --- | --- |
| 1. 环境搭建与最小内核 | WSL2 Ubuntu + GCC/Make/QEMU，最小内核启动与输出 | 已完成 | Limine BIOS 启动、COM1 串口驱动、`kprintf`/`kprintf_log` 格式化与 ANSI 分级日志、自动化 QEMU 启动验收脚本。 | `make test-boot` 与宿主机 `console_test` 已通过。如课程硬性要求演示手写 MBR，另行确认。 |
| 2. 引导、中断与系统调用 | 封装中断、`Printf()`、CPU 切换，以及内核外程序调用 System Call | 已完成 | GDT/TSS（动态 `RSP0` + `#DF` `IST1`）、IDT 0–31 异常 + 32–47 硬件 IRQ、8259A PIC + 8254 PIT、Ring 3 切换、`switch_to`、`int 0x80`（7 个系统调用）与全部用户态致命异常隔离退出。 | `make test-ud/gp/pf/de/ss/df/ring3/syscall/timer` 全部通过。 |
| 3. 内存管理 | 区分内核与用户空间并将用户程序拷贝至用户空间运行（基线仅要求可变分区） | 已完成（含分页进阶） | 物理页帧位图分配器（含连续页）、内核堆（拆分/双向合并/空段归还）、独立 4/5 级硬件分页（高半区共享 + NX + 失败回滚）、`AddressSpace` 区间与固定段映射。 | `make test-frames`、`make test-syscall`、`make test-sched-*`、`make test-sync`、`make test-fs` 均验证页帧零泄漏。 |
| 4. 调度算法 | 建立多个独立用户程序并提供调度 | 已完成（含 MLFQ 进阶） | `Process` PCB 与 16 KiB 独立内核栈、`switch_to` 汇编切换、协作式 `sys_yield`、PIT 抢占式时间片轮转（RR）、3 级 MLFQ（含防作弊记账与防饥饿 Priority Boost）与阻塞/唤醒队列。 | `make test-sched-coop` 与 `make test-sched-preempt` 已通过。 |
| 5. 同步与互斥 | 仿真 P-V 操作，解决银行账户存取款并发锁问题 | 已完成（含计数信号量与互斥锁进阶） | `SpinLock`（原子+保存/恢复 `IF`）、阻塞式 `Semaphore`（FIFO 直接移交防饥饿 P/V）、带所有权校验的 `Mutex`，以及无锁银行竞态 vs P/V 银行存取款、`Mutex` 转账守恒与生产者-消费者流水队列仿真。 | `make test-sync` 已通过并验证页帧零泄漏。 |
| 6. 文件系统与 ELF64 | 选取文件显示头信息与内部组织结构（FAT32、ELF） | 已完成（含 ATA 驱动与 ELF 装载进阶） | ATA PIO 主盘只读驱动、标准 FAT32 树形文件系统（BPB 头、目录树遍历、多簇 FAT 链与 VFS 读取）、ELF64 文件头/程序头展示与 W^X `PT_LOAD` 装载并发执行。 | `make test-fs` 已通过并验证页帧零泄漏。 |
| 拓展（高端加分，6 分） | GUI、安全、SMP/网络、分布式等拓展能力 | 下一阶段 | 计划实现 **Limine Framebuffer GUI 图形引擎与内核状态监控桌面**（含交互式串口/键盘输入或主内核综合演示集成）。 | 见下方「高端拓展计划」。 |

## 近期开发计划

### 高端拓展计划（下一阶段）

1. **Limine Framebuffer 图形引擎**：在 `src/boot/limine.cpp` 请求线性帧缓冲，编写基础 2D 绘图与 8×16 点阵字体渲染器，实现标题栏、多窗口面板与日志终端显示。
2. **主内核综合演示与实时监控桌面**：把 `make run` 升级为综合系统演示（保留或单独维护最小启动回归），在图形界面中实时可视化展示内存页帧使用率、RR/MLFQ 调度队列与任务统计、银行 P/V 同步演示结果，以及 FAT32 目录树与 ELF64 装载执行过程。
3. **可选交互式 Shell（PS/2 键盘或串口输入）**：接入 IRQ 1 键盘驱动或串口读取，支持在界面/终端里输入 `ls`、`cat`、`elf`、`run`、`bank`、`sched` 等命令交互演示各个实验模块。

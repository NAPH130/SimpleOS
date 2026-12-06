# 开发路线与阶段验收

SimpleOS 已完成全部 **6 个课程核心与进阶阶段** 以及 **高端拓展（全自研两阶段 x86_64 Bootloader + VBE 32bpp GUI 图形桌面 + PS/2 键鼠 + 标准 POSIX/Linux 交互控制台 + 开机自检 POST）**，并通过全部 `make -j8 test` 自动化自检（共 16 项 QEMU 镜像自检与 1 项宿主机控制台测试）。 [自研 Bootloader](../architecture/bootloader.md) · [构建、运行与验证](../guides/getting-started.md) · [GUI 与标准控制台](../architecture/gui-shell.md)

## 课程评分对照

按课程评分标准，6 个实验层级各含基本功能（8 分：能运行 4 分 + 文档/报告 3 分 + 随堂提问 1 分）与进阶实现（1 分），另设高端拓展（6 分）。下表对照当前完成度与验证入口。

| 评分层级 | 课程要求要点 | 当前完成度 | 已有实现与进阶亮点 | 验收命令 |
| --- | --- | --- | --- | --- |
| 1. 环境搭建与最小内核 | WSL2 Ubuntu + GCC/Make/QEMU，最小内核启动与输出 | 已完成 | 全自研两阶段 BIOS Bootloader（512B MBR + Stage 2 E820/VBE/ELF64/4 级分页）、COM1 串口驱动、`kprintf`/`kprintf_log` 格式化与 ANSI 分级日志、无 `DEBUG` 冗余的开机自检（POST）。 | `make test-boot`、`console_test` |
| 2. 引导、中断与系统调用 | 封装中断、`Printf()`、CPU 切换，以及内核外程序调用 System Call | 已完成 | GDT/TSS（动态 `RSP0` + `#DF` `IST1`）、IDT 0–31 异常 + 32–47 硬件 IRQ、8259A PIC + 8254 PIT + PS/2 键盘 IRQ 1 + PS/2 鼠标 IRQ 12、Ring 3 切换、`switch_to`、`int 0x80`（12 个系统调用，含跨进程信号量与共享内存 IPC）与全部用户态致命异常隔离退出。 | `make test-ud/gp/pf/de/ss/df/ring3/syscall/timer` |
| 3. 内存管理 | 区分内核与用户空间并将用户程序拷贝至用户空间运行（基线仅要求可变分区） | 已完成（含分页进阶） | 物理页帧位图分配器（含连续页与统计）、内核堆（拆分/双向合并/空段归还）、独立 4/5 级硬件分页（高半区共享 + NX + 失败回滚）、`AddressSpace` 区间与固定段映射。 | `make test-frames`、`make test-syscall` |
| 4. 调度算法 | 建立多个独立用户程序并提供调度 | 已完成（含 MLFQ 进阶） | `Process` PCB 与 16 KiB 独立内核栈、`switch_to` 汇编切换、协作式 `sys_yield`、PIT 抢占式时间片轮转（RR）、3 级 MLFQ（含防作弊记账与防饥饿 Priority Boost）与阻塞/唤醒队列。 | `make test-sched-coop`、`make test-sched-preempt` |
| 5. 同步与互斥 | 仿真 P-V 操作，解决银行账户存取款并发锁问题 | 已完成（含跨进程 IPC 进阶） | `SpinLock`（原子+保存/恢复 `IF`）、阻塞式 `Semaphore`（FIFO 直接移交防饥饿 P/V）、带所有权校验的 `Mutex`、内核 IPC 用户态信号量（`sys_sem_*`）与引用计数共享内存（`sys_shm_open`），以及内核银行仿真与用户态 `/BIN/SYNC.ELF` 多进程实机同步验证。 | `make test-sync`、`make test-gui` |
| 6. 文件系统与 ELF64 | 选取文件显示头信息与内部组织结构（FAT32、ELF） | 已完成（含 ATA 读写与 ELF 装载进阶） | ATA PIO 主盘读写驱动、标准 FAT32 树形文件系统（BPB 头、目录树、多簇 FAT 链、文件/目录创建、编辑写入与删除）、ELF64 文件头/程序头展示与 W^X `PT_LOAD` 装载并发执行。 | `make test-fs`、`make test-gui` |
| 拓展（高端加分，6 分） | GUI、安全、SMP/网络、分布式等拓展能力 | 已完成 | 全自研 BIOS Bootloader（无外部依赖）+ VBE 32 位线性帧缓冲 **白色三栏桌面（左栏 FAT32 文件管理器 + 中栏仿浏览器多标签 `* Shell`/`* Debug` + 右栏常驻 Windows 风格任务管理器，含实时 MLFQ CPU/内存折线图、IRQ 监控、进程状态表与刷新/清空）**，配备 **PS/2 鼠标 IRQ 12 驱动与无残影软件光标**、5 个 FAT32 用户态 ELF64 程序（含 5 秒长运行 `LONGRUN.ELF`）及 20 条标准 POSIX/Linux 命令。 | `make test-gui`、`make run-gui`、`make run` |

## 后续可选扩展

- 扩展 FAT32 长文件名（LFN）与子目录递归删除；
- 为用户程序提供交互式标准输入系统调用（`sys_read`）与管道/重定向；
- 扩展鼠标滚轮（IntelliMouse 4 字节包）与多窗口拖拽布局。

# 内核架构概览

SimpleOS 是面向操作系统课程实践的 x86_64 单体内核。当前可以在 QEMU BIOS 环境启动，具备串口控制台、CPU 异常诊断与硬件时钟中断、物理页帧分配、内核堆、独立用户页表、支持时间片轮转（RR）与 3 级多级反馈队列（MLFQ）的多任务抢占式调度器、同步原语与银行并发仿真，以及 ATA PIO 驱动、FAT32 树形文件系统与 ELF64 程序装载器。 [运行与验证](../guides/getting-started.md) · [任务管理与调度架构](scheduler.md) · [文件系统与 ELF64](fs-elf.md)

## 从引导到内核

1. `Makefile` 编译 `SOURCES` 中的 C++ 文件和 `ASM_SOURCES` 中的汇编文件。链接脚本生成 `build/kernel.elf`，指定入口 `kernel_main` 及内核的高半区虚拟地址。 [Makefile](../../Makefile) · [linker.ld](../../linker.ld)
2. QEMU 的 BIOS 加载自研 512 字节 MBR（`boot/stage1.S`）到 `0x7c00`，再由 Stage 2（`boot/stage2_entry.S` + `boot/stage2.c`）完成 A20、BIOS E820 内存探测、VBE 32 位线性显存设置、ELF64 内核装载、4 级高半区分页与 64 位长模式切换，最终跳入 `_start` 拆除临时低地址映射并调用 `kernel_main()`。 [自研 Bootloader](bootloader.md) · [内核启动适配](../../src/boot/boot.cpp)
3. `kernel_main()` 初始化串口与自研 Bootloader 提供的 VBE 线性帧缓冲（若可用则绘制 GUI 桌面并开启双路控制台镜像），依次执行无 `DEBUG` 冗余输出的开机自检（BootInfo 校验、GDT/TSS/IDT 与静默 `#BP` 校验、物理页帧与内核堆探针、PIC/PIT/PS2 键鼠、ATA 从盘与 FAT32 挂载），完成后进入标准交互式 Shell。 [内核入口](../../src/kernel/main.cpp) · [GUI 与标准控制台](gui-shell.md) · [Trap 功能介绍](trap.md) · [内存管理架构](memory.md)

内核使用 freestanding C++17，入口与寄存器现场相关的底层操作用汇编实现。串口由内核直接访问 COM1 I/O 端口，QEMU 把这些输出转发到宿主机终端。 [串口驱动](../../src/drivers/serial.cpp) · [内核控制台](console.md)

## 物理页帧分配

启动时，`boot::initialize_physical_memory()` 将自研 Bootloader 整理的可用区间和高半区直接映射偏移交给 `mm`。区间按物理地址升序提供，空区间和不足一页的两端会被跳过。分配器从最大可用区间的开头留出整页，用来存放描述符和位图，再从可分配范围扣除这些页。 [引导适配](../../src/boot/boot.cpp) · [自研 Bootloader](bootloader.md)

初始化完成后，页表和内核堆统一调用 `mm::physical_to_virtual()`，把已由高半区直接映射覆盖的物理地址转成内核指针。偏移在初始化时保存，后续调用只依赖内存模块。新用户页的实际映射由页表模块建立。 [内存接口](../../include/mm/memory.hpp) · [直接映射实现](../../src/mm/physical_frames.cpp)

每个可分配区间各有一张位图，每个 4 KiB 页帧占一位。`allocate_frame()` 选择物理地址最小的空闲页帧，将该位置为 `1`，并输出物理地址。页帧耗尽时返回 `false`，保留原输出值。`free_frame()` 检查地址对齐、区间归属和当前占用状态，释放成功则清零并返回 `true`。位图的搜索起点会随分配和释放移动。当前由调用方串行访问分配器。 [内存接口](../../include/mm/memory.hpp) · [位图分配实现](../../src/mm/physical_frames.cpp)

`make test-frames` 使用真实的 BIOS E820 内存地图，验证两个页帧能存放彼此独立的数据、无效释放会失败、耗尽后仍可释放并重新分配。用户页映射已复用这套接口来分配数据页和下级页表。完整设计与接口约束见 [内存管理架构](memory.md)。 [页帧自检源码](../../tests/mm/frames_test.cpp) · [动态用户页映射](user-paging.md)

## 内核堆

`kmalloc()` 在页帧分配器初始化后按需申请内存。它返回满足 `max_align_t` 对齐的内核指针。内核堆沿高半区直接映射取连续物理页帧，建立内存段，再把空闲块拆成所需的大小。 `kfree()` 合并相邻空闲块，整段空闲后把页帧归还给分配器。较大的单次申请需要有足够长的连续物理页帧。地址空间的区间记录已经使用内核堆分配。详细块布局与释放策略见 [内存管理架构](memory.md#内核堆kmalloc--kfree)。 [内核堆实现](../../src/mm/kernel_heap.cpp) · [连续页帧分配](../../src/mm/physical_frames.cpp)

## 源码位置与职责

| 目录 | 职责 | 当前进度 |
| --- | --- | --- |
| `boot/`、`src/boot/` | 自研两阶段 BIOS Bootloader 与内核交接适配 | 512B MBR Stage 1、Stage 2（A20/E820/VBE/ELF64/4 级分页/长模式）、`_start` 清理与 `BootInfo` 适配 |
| `src/arch/x86_64/` | 描述符表、异常/IRQ 入口、页表、上下文切换和 CPU 底层操作 | GDT/TSS（动态 `RSP0`）、IDT（异常 + IRQ 0–15 + `int 0x80`）、Ring 3 入口、`switch_to`、4/5 级动态分页和回收 |
| `src/kernel/` | 内核初始化、控制台、系统调用分发与标准交互 Shell | 开机自检（POST）、控制台、7 个系统调用分发与标准 POSIX/Linux 命令交互终端 |
| `src/drivers/` | 串口、中断控制器、定时器、键鼠与磁盘等硬件驱动 | COM1 串口（收发与双路镜像）、8259A PIC、8254 PIT、PS/2 键盘（IRQ 1）、PS/2 鼠标（IRQ 12）、ATA PIO 驱动 |
| `src/gui/` | 帧缓冲图形桌面、文件管理器、多标签终端与任务管理器 | 32 位线性帧缓冲渲染、8×8 点阵字模、软件鼠标光标（Save-Under）、白色三栏桌面（文件管理器 + 固定 `* Shell`/`* Debug` 多标签区 + 右侧常驻 Windows 风格任务管理器） |
| `src/mm/` | 物理内存、内核堆和地址空间 | 物理页帧位图、内核堆与独立用户地址空间（含固定段映射） |
| `src/task/` | 进程管理与调度 | PCB、独立内核栈、协作与抢占式 RR、3 级 MLFQ（含防饥饿提升）、阻塞/唤醒与退出回收 |
| `src/sync/` | 自旋锁、互斥锁和信号量 | `SpinLock`（原子+关中断）、阻塞式 `Mutex`（所有权校验）与 `Semaphore`（P/V FIFO 直接移交） |
| `src/fs/`、`src/loader/` | 文件访问和 ELF64 程序装载 | FAT32 树形文件系统（BPB/目录树/簇链/VFS 读取）与 ELF64 解析装载器（W^X + `.bss` 清零） |
| `src/lib/`、`src/user/` | 内核基础库、用户运行库和应用 | `src/lib/` 预留；`src/user/` 已实现输出、退出、内存、让权与查询类系统调用封装 |

接口头文件按模块位于 `include/`。宿主机测试和异常自检源码在 `tests/`，QEMU 启动验证由 `scripts/test-boot.sh` 执行。新增内核实现时，将对应的 `.cpp` 或 `.S` 文件加入 Makefile 的源码列表。 [开发路线](../plan/roadmap.md)

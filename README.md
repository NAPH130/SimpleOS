# SimpleOS

SimpleOS 是一个面向操作系统课程实践的 x86_64 教学内核，使用 freestanding C++17 和 x86_64 汇编。项目在同一个内核中逐步实现异常与系统调用、内存管理、任务调度等功能。

## 当前状态

当前使用 Limine 在 QEMU BIOS 环境启动，支持**命令行串口模式（`make run`）**与 **GUI 图形监控桌面 + 内嵌交互控制台二合一模式（`make run-gui`）**。开机自动完成无 `DEBUG` 冗余日志的系统自检（POST）后进入标准 POSIX/Linux 交互模式。内核已完成操作系统核心六大模块与高端 GUI 拓展：完整 CPU 异常与 PIC/PIT/PS2 键盘中断、Ring 3 与系统调用、物理页帧位图 + 内核堆 + 4/5 级独立用户页表、RR 与 3 级 MLFQ 抢占式调度、`SpinLock`/`Mutex`/`Semaphore` P-V 同步原语与银行存取款仿真、ATA PIO + FAT32 树形文件系统 + ELF64 装载执行，以及 32 位帧缓冲图形桌面与标准交互 Shell。 [内核架构](docs/architecture/overview.md) · [GUI 与标准控制台](docs/architecture/gui-shell.md) · [QEMU 验收命令](docs/guides/getting-started.md)

## 快速启动

在 x86_64 的 WSL Ubuntu 中安装依赖，然后在仓库根目录运行以下命令。 [依赖安装与验证指南](docs/guides/getting-started.md)

```bash
make run       # 命令行串口模式：开机自检后进入 simpleos:/$ 交互模式
make run-gui   # GUI 图形桌面模式：打开监控桌面与内嵌交互终端（支持 PS/2 键盘）
make -j8 test  # 并行运行全部 16 项 QEMU 自检与宿主机控制台测试
```

首次生成镜像需要联网获取固定版本的 Limine。自检完成后输入 `help` 查看标准命令，输入 `poweroff` / `shutdown` 关闭虚拟机（或 `halt` 停机、`Ctrl+C` 退出 QEMU）。

## 项目目录

```text
src/       项目源码
include/   各模块头文件
tests/     宿主机测试与 QEMU 自检源码
scripts/   QEMU 启动验证脚本
docs/      开发文档与索引
build/     本地生成的镜像、日志及引导器缓存
```

## 开发文档

- 文档目录与维护方式。 [开发文档索引](docs/README.md)
- CPU 异常的触发条件、处理流程和诊断字段。 [Trap 功能介绍](docs/architecture/trap.md)
- 物理页帧位图分配器、HHDM 直接映射与内核堆实现。 [内存管理架构](docs/architecture/memory.md)
- 用户页怎样动态分配、写入页表和回收。 [动态用户页映射](docs/architecture/user-paging.md)
- 多任务 PCB、上下文切换、PIT 定时器与 RR/MLFQ 调度。 [任务管理与调度架构](docs/architecture/scheduler.md)
- 自旋锁、互斥锁、P/V 信号量与银行账户并发仿真。 [同步与互斥架构](docs/architecture/sync.md)
- ATA PIO 磁盘、FAT32 树形文件系统与 ELF64 解析装载。 [文件系统与 ELF64 架构](docs/architecture/fs-elf.md)
- GUI 图形监控桌面、开机自检与标准交互控制台命令。 [GUI 桌面与标准控制台](docs/architecture/gui-shell.md)
- 课程评分对照、阶段目标和模块待办。 [开发路线](docs/plan/roadmap.md) · [Trap 开发计划](docs/plan/trap.md)

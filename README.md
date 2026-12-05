# SimpleOS

SimpleOS 是一个面向操作系统课程实践的 x86_64 教学内核，使用 freestanding C++17 和 x86_64 汇编。项目在同一个内核中逐步实现异常与系统调用、内存管理、任务调度等功能。

## 当前状态

当前由**完全自研的两阶段 BIOS Bootloader（512B MBR + Stage 2 E820/VBE/ELF64/4 级分页）**在 QEMU BIOS 环境直接启动，无需外部引导器依赖。支持**命令行串口模式（`make run`）**与 **白色双栏 GUI 文件管理器 + 仿浏览器多标签交互控制台模式（`make run-gui`，支持 PS/2 键盘与鼠标点击/双击）**。开机自动完成无 `DEBUG` 冗余日志的系统自检（POST）后进入标准 POSIX/Linux 交互模式，左侧支持文件浏览/新建/编辑/删除/双击打开为右侧顶部标签页（`* Shell` 与 `* Debug` 两个标签固定不可关闭，`* Debug` 仅在 GUI 内实时展示内核与 GUI `[DEBUG]` 信息而不污染串口）。 [自研 Bootloader](docs/architecture/bootloader.md) · [内核架构](docs/architecture/overview.md) · [GUI 与标准控制台](docs/architecture/gui-shell.md) · [QEMU 验收命令](docs/guides/getting-started.md)

## 快速启动

在 x86_64 的 WSL Ubuntu 中安装依赖，然后在仓库根目录运行以下命令。 [依赖安装与验证指南](docs/guides/getting-started.md)

```bash
make run       # 命令行串口模式：开机自检后进入 simpleos:/$ 交互模式
make run-gui   # GUI 图形桌面模式：打开白色双栏文件管理器与多标签终端（支持 PS/2 键鼠）
make -j8 test  # 并行运行全部 16 项 QEMU 自检与宿主机控制台测试
```

构建全程无需联网下载外部引导器。自检完成后输入 `help` 查看标准命令，输入 `poweroff` / `shutdown` 关闭虚拟机（或 `halt` 停机、`Ctrl+C` 退出 QEMU）。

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
- 自研 512 字节 MBR 与 Stage 2（E820/VBE/ELF64/4 级分页）启动链路。 [自研 Bootloader 架构](docs/architecture/bootloader.md)
- CPU 异常的触发条件、处理流程和诊断字段。 [Trap 功能介绍](docs/architecture/trap.md)
- 物理页帧位图分配器、HHDM 直接映射与内核堆实现。 [内存管理架构](docs/architecture/memory.md)
- 用户页怎样动态分配、写入页表和回收。 [动态用户页映射](docs/architecture/user-paging.md)
- 多任务 PCB、上下文切换、PIT 定时器与 RR/MLFQ 调度。 [任务管理与调度架构](docs/architecture/scheduler.md)
- 自旋锁、互斥锁、P/V 信号量与银行账户并发仿真。 [同步与互斥架构](docs/architecture/sync.md)
- ATA PIO 磁盘、FAT32 树形文件系统与 ELF64 解析装载。 [文件系统与 ELF64 架构](docs/architecture/fs-elf.md)
- GUI 图形监控桌面、开机自检与标准交互控制台命令。 [GUI 桌面与标准控制台](docs/architecture/gui-shell.md)
- 课程评分对照、阶段目标和模块待办。 [开发路线](docs/plan/roadmap.md) · [Trap 开发计划](docs/plan/trap.md)

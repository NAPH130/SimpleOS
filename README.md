# SimpleOS

SimpleOS 是一个面向操作系统课程实践的 x86_64 教学内核，使用 freestanding C++17 和 x86_64 汇编。项目在同一个内核中逐步实现异常与系统调用、内存管理、任务调度等功能。

## 当前状态

当前使用 Limine 在 QEMU BIOS 环境启动，通过 COM1 串口显示字符画和分级日志。内核已完成操作系统核心六大模块：完整 CPU 异常与 8259A PIC/8254 PIT 周期时钟中断、Ring 3 与系统调用、物理页帧位图 + 内核堆 + 独立 4/5 级用户页表、支持 RR 与 3 级 MLFQ（含防饥饿提升）的多任务抢占式调度、`SpinLock`/`Mutex`/`Semaphore` P-V 同步原语与银行存取款仿真，以及 ATA PIO 磁盘驱动、FAT32 树形文件系统与 ELF64 解析装载执行。 [内核架构](docs/architecture/overview.md) · [任务与调度](docs/architecture/scheduler.md) · [同步与互斥](docs/architecture/sync.md) · [文件系统与 ELF64](docs/architecture/fs-elf.md) · [QEMU 验收命令](docs/guides/getting-started.md)

## 快速启动

在 x86_64 的 WSL Ubuntu 中安装依赖，然后在仓库根目录运行以下命令。 [依赖安装与验证指南](docs/guides/getting-started.md)

```bash
make run       # 构建启动镜像并启动 QEMU
make -j8 test  # 并行运行全部 QEMU 自检与宿主机控制台测试（也可直接 make test）
```

首次生成镜像需要联网获取固定版本的 Limine。看到 `after int3` 表示断点自检已返回。运行 `make run` 时按 `Ctrl+C` 退出 QEMU，再运行测试。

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
- 课程评分对照、阶段目标和模块待办。 [开发路线](docs/plan/roadmap.md) · [Trap 开发计划](docs/plan/trap.md)

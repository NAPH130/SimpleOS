# 构建、运行与验证

当前目标环境是 x86_64 的 WSL Ubuntu。内核使用 GCC 编译 freestanding C++17 和 x86_64 汇编，由完全自研的两阶段 BIOS Bootloader（512 字节 MBR + Stage 2）在 QEMU 的 BIOS 模式下直接加载启动，无需任何外部引导器依赖。

## 安装依赖

```bash
sudo apt update
sudo apt install build-essential git xorriso qemu-system-x86
```

## 启动内核

- **命令行模式**：在仓库根目录执行 `make run`。Make 会构建自研 MBR 引导镜像 `build/simpleos.img` 与可写 FAT32 数据盘 `build/simpleos-disk.img`，以无图形串口模式启动 QEMU。开机自动执行自检（仅输出 `[INFO]`，无 `DEBUG` 日志），完成后进入 `simpleos:/$ ` 交互模式，可直接输入 `help`、`ls`、`touch`、`mkdir`、`rm`、`echo ... > file`、`cat`、`readelf`、`exec`（支持 `exec [--rr|--mlfq] /BIN/CPUHOG.ELF /BIN/YIELD.ELF` 等 1~4 个 ELF64 并发调度实验）、`free`、`ps`、`poweroff` 等标准命令。
- **GUI 图形桌面模式**：执行 `make run-gui` 打开 QEMU 图形窗口，显示白色双栏桌面（左侧 FAT32 图形文件管理器，右侧仿浏览器多标签工作区且 `* Shell` 与 `* Debug` 均固定不可关闭），支持 **PS/2 鼠标点击/双击**与键盘快捷键（按 `Tab` 切换焦点，点击 `* Debug` 或按 `→`/`2` 随时查看全链路内核与 GUI `[DEBUG]` 信息）。

构建全程离线完成，无需下载外部引导器。输入 `poweroff` / `shutdown` 可直接触发 ACPI 关机并退出 QEMU，或按 `Ctrl+C` 强制结束。

```text
[INFO] Starting SimpleOS boot self-test...
[INFO] [OK] SimpleOS bootloader accepted (GUI 1280x800@32bpp).
[INFO] [OK] GDT/TSS/IDT and trap self-test passed.
[INFO] [OK] Physical memory (121 MiB, 31152 frames) and kernel heap ready.
[INFO] [OK] PIC, PIT (100 Hz), PS/2 keyboard/mouse and MLFQ scheduler ready.
[INFO] [OK] ATA disk and FAT32 volume 'SIMPLEOS' mounted.
[INFO] Boot self-test complete. Type 'help' for standard commands.
simpleos:/$ 
```

## 构建和测试命令

| 命令 | 用途 |
| --- | --- |
| `make build` | 编译并链接内核，生成 BIOS 启动镜像。 |
| `make build/kernel.elf` | 只生成内核 ELF，适合先检查编译和链接。此目标无需下载引导器。 |
| `make -j8 test` | 并行运行全部 QEMU 自检，再运行宿主机控制台测试。 |
| `make test-ud` | 只运行 `#UD` 自检，验证第 6 号异常的故障地址和停机路径。 |
| `make test-gp` | 只运行 `#GP` 自检，验证第 13 号异常的故障地址和非零硬件错误码。 |
| `make test-pf` | 核对缺页异常的 `CR2`、`RIP` 和错误码。 |
| `make test-de`、`make test-ss`、`make test-df` | 分别验证除零、栈段和双重故障，`#DF` 日志确认应急栈。 |
| `make test-ring3` | 用动态分配的用户页验证取指、用户栈写入、`#UD` 和内核入口换栈。 |
| `make test-syscall` | 验证独立页表、用户输出、用户内存分配与释放、正常退出与缺页退出后的回收，以及页帧耗尽时创建地址空间和部分建表的失败路径。 |
| `make test-frames` | 验证 4 KiB 页帧分配与耗尽，以及内核堆的对齐、拆分、合并、跨页分配和页帧回收。日志保存在 `build/tests/frames-test.log`。 |
| `make test-timer` | 验证 8259A PIC 重映射、100 Hz 8254 PIT 周期中断、EOI 与 `sti`/`hlt` 唤醒返回。日志保存在 `build/tests/sched-timer.log`。 |
| `make test-sched-coop` | 验证多进程独立页表与独立内核栈、`sys_yield` 协作轮转、用户态 `#UD`/`#GP` 异常隔离退出与页帧零泄漏。日志保存在 `build/tests/sched-coop.log`。 |
| `make test-sched-preempt` | 验证 PIT 驱动的抢占式 RR（无 `sys_yield`）、3 级 MLFQ 降级与 Priority Boost 防饥饿提升，以及物理页帧零泄漏。日志保存在 `build/tests/sched-preempt.log`。 |
| `make test-sync` | 验证 `SpinLock` 中断保存、无锁银行竞态复现、P/V 信号量银行存取款、`Mutex` 转账守恒与所有权保护、计数信号量生产者-消费者及页帧零泄漏。日志保存在 `build/tests/sync-test.log`。 |
| `make test-fs` | 挂载真实 FAT32 虚拟磁盘，验证 ATA PIO 读取、FAT32 BPB/目录树/簇链展示、跨簇读取、ELF64 头与 `PT_LOAD` 解析装载、双 ELF64 进程并发执行及页帧零泄漏。日志保存在 `build/tests/fs-elf.log`。 |
| `make test-gui` | 验证 VBE 线性帧缓冲 GUI 桌面、PS/2 鼠标光标与点击/双击交互、全部标准 Shell 命令执行及物理页帧零泄漏。日志保存在 `build/tests/gui-shell.log`。 |
| `make run-gui` | 以 QEMU 图形窗口模式启动 SimpleOS 白色双栏桌面与仿浏览器多标签终端（支持 PS/2 键鼠与串口输入）。 |
| `make clean` | 删除 `build/`，包括引导器缓存和测试日志。 |

每个 QEMU 自检会在约 15 秒后结束，再检查串口内容。正常启动记录保存在 `build/boot-test.log`，故障自检记录在 `build/tests/trap-<异常名>.log`，例如 `build/tests/trap-pf.log`。 [Makefile](../../Makefile) · [启动测试脚本](../../scripts/test-boot.sh)

内核堆和页帧自检通过后分别输出 `[INFO] Kernel heap self-test passed.` 和 `[INFO] Physical frame allocator self-test passed.`。 [内核堆](../architecture/overview.md#内核堆) · [物理页帧分配](../architecture/overview.md#物理页帧分配)

Ring 3 自检的日志在 `build/tests/trap-ring3.log`。其中 `RSP` 是用户栈顶，`on RSP0 stack=yes` 表示异常现场落在内核入口栈。

```text
[DEBUG] before entering Ring 3, expected RIP=0x400002, RSP=0x401ff8
[DEBUG] Ring 3 trap: CS=0x2b, SS=0x33, RSP=0x401ff8, on RSP0 stack=yes.
[ERROR] #UD Invalid opcode (vector 6), RIP=0x400002. Halting CPU.
```

系统调用自检的日志在 `build/tests/trap-syscall.log`。两个用户程序先各自建立页表，再顺序运行。它们从相同的虚拟栈地址读到各自的值。第一个程序申请并释放跨页内存，然后以 `42` 退出。第二个程序访问未映射的 `0x1000`，由内核结束。自检在每次返回后检查原页表是否恢复，最后核对两次运行释放的页帧。 [动态用户页映射](../architecture/user-paging.md)

```text
[DEBUG] before Ring 3 syscall test
Ring 3 wrote 100%
Ring 3 resumed after sys_write
User memory allocated, released and reused
[INFO] kernel resumed after sys_exit, status=42
Process B read its own stack data
[ERROR] User page fault at 0x1000. Terminating process.
[INFO] Isolated user address spaces reclaimed after exit and fault.
[INFO] Virtual address ranges allocated and reused.
[INFO] User mapping rollback verified.
```

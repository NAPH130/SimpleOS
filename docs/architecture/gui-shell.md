# GUI 图形桌面与标准交互控制台

SimpleOS 在 Limine 提供的 32 位线性帧缓冲之上实现了 **GUI 监控桌面 + 内嵌交互式终端二合一**，并在内核启动时执行无 `DEBUG` 冗余日志的开机自检（POST），自检通过后自动进入用户交互模式。 [桌面接口](../../include/gui/desktop.hpp) · [桌面实现](../../src/gui/desktop.cpp) · [Shell 实现](../../src/kernel/shell.cpp)

## 画面布局与双路输入输出

- **Limine 帧缓冲初始化**：[limine.cpp](../../src/boot/limine.cpp) 通过 `FramebufferRequest` 获取线性帧缓冲基址、分辨率、跨度（`pitch`）与 RGB 通道位移，支持 640×480 及以上的 32 位真彩显示。
- **桌面组件**：
  - **顶部状态栏**：显示 `SimpleOS x86_64 Desktop`、PIT 频率、实时已用/总物理内存及系统运行秒数；
  - **左侧监控卡片**：`System Monitor`（内存占用进度条、空闲页帧数、当前调度策略及切换/抢占计数）与 `Storage / FAT32`（ATA 硬盘型号、FAT32 卷标与簇统计）；
  - **右侧交互终端窗口**：内置 8×8 ASCII 点阵字模（[font8x8.hpp](../../src/gui/font8x8.hpp)），支持自动滚屏、退格擦除、光标指示及 ANSI SGR 彩色序列（`\x1b[31m`–`34m`/`0m`），标题栏同步显示当前工作目录。
- **双路输出镜像**：[serial.cpp](../../src/drivers/serial.cpp) 注册 `serial::set_mirror_sink(gui::desktop::terminal_put_char)`，使内核日志、Shell 提示符、FAT32/ELF 输出以及 Ring 3 用户进程的 `sys_write(1, ...)` 自动同时显示在 COM1 串口和 GUI 终端窗口。
- **双路输入监听**：交互循环通过 `hlt` 低功耗等待中断，同时读取 **PS/2 键盘驱动**（IRQ 1 扫描码，支持 Shift/CapsLock/Backspace/Enter，[keyboard.cpp](../../src/drivers/keyboard.cpp)）和 **COM1 串口输入**，并按 PIT 滴答周期刷新左侧监控面板。

## 开机自检流程（POST）

[main.cpp](../../src/kernel/main.cpp) 开机后依次完成 5 项静默自检并仅输出 `[INFO]` 结果（不输出 `[DEBUG]` 诊断）：
1. Limine 协议版本与帧缓冲初始化；
2. GDT/TSS/IDT 与静默 `#BP`（`int3`）异常返回计数验证；
3. 物理页帧位图与内核堆 `kmalloc`/`kfree` 探针验证；
4. 8259A PIC、100 Hz 8254 PIT、PS/2 键盘（IRQ 1）与 MLFQ 调度器初始化；
5. ATA PIO 主盘探测与 FAT32 卷挂载。

全部完成后打印 `Boot self-test complete. Type 'help' for standard commands.` 并进入 `simpleos:/$ ` 用户交互模式。

## 标准命令参考

| 命令 | 说明 | 对接内核模块 |
| --- | --- | --- |
| `help` | 显示标准命令列表 | `kernel::shell` |
| `clear` | 清空串口与图形终端 | `drivers::serial` + `gui::desktop` |
| `echo <text...>` | 原样输出参数文本 | `kernel::console` |
| `uname [-a]` | 显示内核名、版本与 x86_64 架构 | `kernel::shell` |
| `uptime` | 显示系统运行秒数与 PIT 滴答数 | `drivers::pit` |
| `free` | 显示物理内存总量、已用与空闲（KiB 与 4 KiB 页帧） | `mm::memory_stats()` |
| `ps` | 显示调度策略（RR/MLFQ）、切换、抢占、提升与阻塞统计 | `task::scheduler_stats()` |
| `pwd` / `cd [path]` | 显示或切换当前工作目录（支持 `/`、`.`、`..` 与相对路径） | `fs::fat32::lookup()` |
| `ls [path]` / `tree [path]` | 列出目录项或递归显示 FAT32 树形目录结构 | `fs::fat32` |
| `cat <file>` | 读取并打印文件内容 | `fs::read_file()` |
| `stat <path>` / `df` | 显示文件元数据、FAT 簇链或卷头 BPB 信息 | `fs::fat32` |
| `readelf <file>` | 解析并展示 ELF64 文件头与 `PT_LOAD` 程序头表 | `loader::dump_elf_info()` |
| `exec <file>`（或直接输入 `.ELF` 路径） | 从 FAT32 装载 ELF64 至独立页表，以 Ring 3 运行并打印退出码 | `loader::load_elf()` + `task` |
| `poweroff` / `shutdown` | 通过 ACPI 电源端口（`0x604` 等）关闭虚拟机电源 | `x86_64::poweroff()` |
| `halt` | 停机挂起 CPU | `x86_64::halt()` |

## 运行与验证

- `make run`：命令行串口模式，挂载 `fat32.img`，完成开机自检后进入交互式 Shell；
- `make run-gui`：打开 QEMU 图形窗口显示完整桌面、实时监控卡片与内嵌交互终端，支持 PS/2 键盘与串口双路输入；
- `make test-boot`：验证开机自检全部 `[OK]`、零 `DEBUG`/`ERROR` 输出及进入 `simpleos:/$ ` 提示符；
- `make test-gui`：在真实帧缓冲上自动化验证桌面渲染、`uname`/`free`/`df`/`ls`/`cd`/`pwd`/`cat`/`stat`/`readelf`/`exec`/`ps`/`uptime` 全部标准命令与物理页帧零泄漏。 [GUI 与 Shell 自检](../../tests/gui/gui_shell_test.cpp)

# GUI 图形桌面、文件管理器与标准交互控制台

SimpleOS 在 Limine 提供的 32 位线性帧缓冲之上实现了 **白色双栏桌面（左侧 FAT32 图形文件管理器与预览/编辑器 + 右侧标准交互 Shell）**，并在启动时执行无 `DEBUG` 冗余日志的开机自检（POST），自检完成后自动进入用户操作模式。 [桌面接口](../../include/gui/desktop.hpp) · [桌面实现](../../src/gui/desktop.cpp) · [Shell 实现](../../src/kernel/shell.cpp)

## 白色双栏桌面布局与快捷键

- **顶部状态栏**：显示 `SimpleOS Desktop`、当前键盘焦点徽章（`Focus: FILES` / `Focus: SHELL`，按 **`Tab`** 随时切换）、已挂载 FAT32 卷标、实时物理内存用量与系统运行秒数。
- **左栏（FAT32 图形文件管理器 + 预览/编辑/结构面板）**：
  - **上半区 `Files: <cwd>`**：展示当前目录全部文件与子目录（带 `[DIR ]` / `[ELF ]` / `[FILE]` 彩色标签、字节大小与起始簇），底部带状态反馈与内联输入框。
  - **下半区 `Preview / FAT32 & ELF Inspector`**：自动展示当前选中项的完整路径、字节数、起始簇与 **FAT32 簇链**；选中文本文件显示内容预览（按 `E` 直接进入文本编辑并写回磁盘），选中 `.ELF` 显示 ELF64 头与 `PT_LOAD` 摘要（按 `Enter` 直接装载到右侧终端运行）。
- **右栏（标准交互终端 `Terminal - <cwd>`）**：内置 8×8 ASCII 点阵字模（[font8x8.hpp](../../src/gui/font8x8.hpp)），与 COM1 串口通过 `serial::set_mirror_sink()` 双路镜像输出，支持 ANSI 彩色日志、退格与自动滚屏。文件管理器和 Shell 共享同一工作目录与真实 FAT32 磁盘，**双向实时同步**。

### 左侧文件管理器快捷键（按 `Tab` 切入 `Focus: FILES`）

| 按键 | 功能 |
| --- | --- |
| `↑` / `↓`（或 `k` / `j`） | 上下选择文件或目录 |
| `Enter` | 打开选中目录 / 预览文本文件 / 装载并运行 `.ELF` 程序 |
| `Backspace` | 返回上级目录（`..`） |
| `N` | 在当前目录新建空文件（输入 8.3 文件名回车确认，`Esc` 取消） |
| `M` | 在当前目录新建子目录（输入 8.3 目录名回车确认） |
| `E` | 编辑选中文本文件并按 `Enter` 保存写回 FAT32（`Esc` 取消） |
| `D` / `Delete` | 删除选中文件或空目录（需按 `Y` 确认） |
| `Tab` | 在文件管理器与右侧 Shell 之间切换焦点 |

## 开机自检流程（POST）

[main.cpp](../../src/kernel/main.cpp) 开机依次静默验证并仅输出 `[INFO]` 结果（无 `[DEBUG]` 输出）：
1. Limine 协议版本与 32 位线性帧缓冲初始化；
2. GDT/TSS/IDT 与静默 `#BP`（`int3`）异常返回验证；
3. 物理页帧位图与内核堆 `kmalloc`/`kfree` 探针验证；
4. 8259A PIC、100 Hz 8254 PIT、PS/2 键盘（IRQ 1，含方向键/Delete 扩展码）与 MLFQ 调度器初始化；
5. ATA PIO 主盘探测与 FAT32 卷挂载。

完成后进入 `simpleos:/$ ` 用户操作模式。

## 标准 Shell 命令参考

| 命令 | 说明 | 对接内核模块 |
| --- | --- | --- |
| `help` / `clear` | 显示命令列表 / 清空串口与图形终端 | `kernel::shell` + `gui::desktop` |
| `echo <text> [> file]` | 打印文本，或通过 `>` 重定向写入 FAT32 文件 | `fs::fat32::write_file()` |
| `uname [-a]` / `uptime` | 显示内核架构版本 / PIT 运行秒数与滴答数 | `drivers::pit` |
| `free` / `ps` | 显示物理内存页帧用量 / 调度策略与切换统计 | `mm` + `task` |
| `pwd` / `cd [path]` | 显示或切换当前目录（同步刷新左侧文件管理器） | `fs::fat32::lookup()` |
| `ls [path]` / `tree [path]` | 列出目录内容 / 递归打印 FAT32 目录树 | `fs::fat32` |
| `touch <file>` / `mkdir <dir>` | 在 FAT32 上创建空文件或子目录（同步刷新 GUI） | `fs::fat32` |
| `rm <path>` | 删除文件或空目录并释放 FAT 簇链 | `fs::fat32::remove()` |
| `cat <file>` | 读取并打印文件内容 | `fs::read_file()` |
| `stat <path>` / `df` | 显示目录项与 FAT 簇链 / 卷头 BPB 信息 | `fs::fat32` |
| `readelf <file>` | 解析并展示 ELF64 文件头与 `PT_LOAD` 表 | `loader::dump_elf_info()` |
| `exec <file>`（或直接输入 `.ELF` 路径） | 从 FAT32 装载 ELF64 至独立页表，以 Ring 3 运行 | `loader::load_elf()` + `task` |
| `poweroff` / `shutdown` / `halt` | ACPI S5 关机退出 QEMU / 停机挂起 CPU | `x86_64::poweroff()` |

## 运行与验证

- `make run`：命令行串口模式，挂载可写磁盘 `build/simpleos-disk.img`，自检后进入交互式 Shell；
- `make run-gui`：打开 QEMU 图形窗口，启动白色双栏桌面（文件管理器 + 标准 Shell，支持 PS/2 键盘与串口输入，修改持久化到 `build/simpleos-disk.img`）；
- `make test-boot`：验证开机自检全部 `[OK]`、零 `DEBUG`/`ERROR` 输出及进入 `simpleos:/$ `；
- `make test-gui`：验证帧缓冲渲染、全部标准 Shell 读写命令（含 `mkdir`/`touch`/`echo >`/`rm`/`readelf`/`exec`）、GUI 文件管理器快捷键创建/编辑/打开/删除及物理页帧零泄漏。 [GUI 与 Shell 自检](../../tests/gui/gui_shell_test.cpp)

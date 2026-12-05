# GUI 图形桌面、文件管理器与标准交互控制台

SimpleOS 在自研 Bootloader 通过 BIOS VBE 初始化的 32 位线性帧缓冲之上实现了 **白色双栏桌面（左侧 FAT32 图形文件管理器 + 右侧仿浏览器多标签工作区与标准交互 Shell）**，支持 **PS/2 键盘（IRQ 1）与 PS/2 鼠标（IRQ 12）双输入**，并在启动时执行无 `DEBUG` 冗余日志的开机自检（POST），自检完成后自动进入用户操作模式。 [桌面接口](../../include/gui/desktop.hpp) · [桌面实现](../../src/gui/desktop.cpp) · [PS/2 鼠标驱动](../../src/drivers/mouse.cpp) · [Shell 实现](../../src/kernel/shell.cpp)

## 白色双栏桌面与仿浏览器顶部标签栏

- **顶部状态栏**：显示 `SimpleOS Desktop`、可点击切换焦点的徽章（`Focus: SHELL` / `Focus: DEBUG` / `Focus: FILES` / `Focus: TAB`）、`[Click/Tab:Pane </Tabs]` 提示、FAT32 卷标、实时物理内存用量与系统运行秒数。
- **左栏（FAT32 图形文件管理器 `Files: <cwd>`）**：顶部配备 5 个可点击工具栏按钮（`[Open]`、`[Up]`、`[+File]`、`[+Dir]`、`[Del]`），中间常驻目录列表（带 `[DIR]` / `[ELF]` / `[TXT]` 彩色标签与文件大小，支持鼠标单击选中、双击打开），底部为内联输入与删除确认栏（含可点击 `[Yes]` / `[No]` 按钮）。
- **右栏（仿浏览器多标签工作区）**：
  - **顶部标签栏**：左侧前 2 个标签 **`* Shell`（索引 0）** 与 **`* Debug`（索引 1）均永久固定且不可关闭**（无 `x` 图标，点击或按 `W`/`Esc` 均不可关闭）；从左侧打开的每个文件都会在右侧新增带可点击 `x` 关闭按钮的独立标签页（最多同时打开 5 个文件标签，共 7 个标签；重复打开同一文件自动跳转到已有标签）。
  - **`* Debug` 固定调试控制台页**：独立静态环形缓冲区（128 条，零堆分配），专门以 `[tick] [DEBUG] ...` 格式实时记录开机硬件详情（BootInfo/E820/VBE）、FAT32 创建/写入/删除、ELF64 装载与进程调度退出、以及 GUI 鼠标点击/焦点/标签操作；**仅显示在 GUI `* Debug` 标签页中，不污染 `* Shell` 与 COM1 串口**，顶部配有可点击 `[Clear]` 按钮（快捷键 `C`）。
  - **文件标签窗口**：顶部工具栏提供可点击按钮——文本标签提供 `[Edit]` / `[Close]`（编辑模式下切换为 `[Save]` / `[Cancel]`），`.ELF` 标签提供 `[Run ELF]` / `[Close]`；下方显示路径、FAT32 簇链与正文/ELF64 摘要。
  - **Shell 标签窗口**：内置 8×8 ASCII 点阵字模（[font8x8.hpp](../../src/gui/font8x8.hpp)），与 COM1 串口双路镜像，切换去查看 Debug 或文件标签后再切回仍完整保留终端历史。

## PS/2 鼠标驱动与软件光标渲染

- **8042 PS/2 鼠标驱动（IRQ 12 / 向量 44）**：[mouse.cpp](../../src/drivers/mouse.cpp) 开启 8042 辅助通道（`0xa8`）、配置 IRQ 12 + IRQ 1 使能、下发默认参数（`0xf6`）与上报开启命令（`0xf4`），放行 PIC 级联 IRQ 12；并在 `keyboard::on_irq()` 与 `mouse::on_irq()` 中均通过状态寄存器 bit 5（AUX 标志）严格区分键盘/鼠标字节。
- **3 字节数据包同步与事件队列**：首字节按 bit 3 同步，解码带符号位移（翻转 Y 轴）、截断至帧缓冲分辨率，并在 64 项环形队列中对纯移动事件做队尾合并，防止按键边沿丢失。
- **无残影软件光标**：在帧缓冲绘制 12×16 黑白描边箭头指针，通过底层像素保存/恢复（Save-Under）与嵌套安全的 `CursorHideGuard` 守卫包装所有图形与终端绘制入口，确保移动和刷新均无闪烁残影。

### 鼠标与快捷键操作参考

| 区域 | 鼠标操作 | 键盘快捷键 | 功能 |
| --- | --- | --- | --- |
| 全局 / 顶栏 | 点击 `Focus: ...` 徽章或任意面板 | `Tab` | 在左侧文件管理器与右侧当前活动标签页间切换焦点 |
| 顶部标签栏 | 点击标签 / 点击文件标签 `x` | `←` / `→`、`1–7`、`W`(`Esc`) | 切换标签页 / 关闭文件标签（`* Shell` 与 `* Debug` 均不可关闭） |
| `* Debug` 调试页 | 点击 `[Clear]` | `C` | 清空调试环形缓冲区日志（日志仅限 GUI 显示，不输出到串口） |
| 左侧文件管理器 | 单击行选中 / 双击行打开 | `↑` / `↓`（或 `k`/`j`）、`Enter` | 选择或打开目录与文件 |
| 左侧工具栏 | 点击 `[Open]` `[Up]` `[+File]` `[+Dir]` `[Del]` | `Enter`、`Backspace`、`N`、`M`、`D` | 打开 / 上级 / 新建文件 / 新建目录 / 删除（支持点击 `[Yes]`/`[No]` 确认） |
| 文件标签页 | 点击 `[Edit]` `[Save]` `[Cancel]` `[Run ELF]` `[Close]` | `E`、`Enter`、`Esc`、`R`、`W` | 编辑保存文本 / 运行 `.ELF` / 关闭当前文件标签 |

## 开机自检流程（POST）

[main.cpp](../../src/kernel/main.cpp) 开机依次静默验证并仅输出 `[INFO]` 结果（无 `[DEBUG]` 输出）：
1. 自研 Bootloader `SimpleosBootInfo` 校验与 VBE 32 位线性帧缓冲初始化；
2. GDT/TSS/IDT 与静默 `#BP`（`int3`）异常返回验证；
3. 物理页帧位图与内核堆 `kmalloc`/`kfree` 探针验证；
4. 8259A PIC、100 Hz 8254 PIT、PS/2 键盘（IRQ 1）、PS/2 鼠标（IRQ 12，图形模式下启用软件光标）与 MLFQ 调度器初始化；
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
| `exec [--rr\|--mlfq] <f1> [f2 ...]`（或直接输入 `.ELF` 路径） | 从 FAT32 装载 1~4 个 ELF64 至各自独立页表，以 Ring 3 在 MLFQ/RR 下并发运行并输出调度统计 | `loader::load_elf()` + `task` |
| `poweroff` / `shutdown` / `halt` | ACPI S5 关机退出 QEMU / 停机挂起 CPU | `x86_64::poweroff()` |

## 运行与验证

- `make run`：命令行串口模式，挂载可写磁盘 `build/simpleos-disk.img`，自检后进入交互式 Shell；
- `make run-gui`：打开 QEMU 图形窗口，启动白色双栏桌面（文件管理器 + 仿浏览器多标签 Shell，支持 PS/2 键盘、PS/2 鼠标点击/双击与串口输入，修改持久化到 `build/simpleos-disk.img`）；
- `make test-boot`：验证开机自检全部 `[OK]`（含 PS/2 键鼠与 FAT32）、零 `DEBUG`/`ERROR` 输出及进入 `simpleos:/$ `；
- `make test-gui`：验证帧缓冲渲染、PS/2 鼠标驱动与软件光标、全部标准 Shell 读写命令、固定 `* Shell`/`* Debug` 标签页（含实时 `[DEBUG]` 日志采集、`[Clear]` 清空与串口零泄漏）、GUI 文件管理器键盘与鼠标点击/双击/标签切换/关闭/保存/删除及物理页帧零泄漏。 [GUI 与 Shell 自检](../../tests/gui/gui_shell_test.cpp)

# SimpleOS TASK2 —— 裸机环境与最小化内核

本目录是从 SimpleOS 主项目中拆分出的**最小化 x86_64 教学内核**，保留了自研两阶段 BIOS 引导链路、高半区 ELF64 内核入口、COM1 串口驱动以及 `kprintf` / `kprintf_log` 格式化输出功能，去除了中断/异常、内存分配、进程调度、同步原语、文件系统与图形桌面等后续子系统，可独立构建、运行与测试。

## 目录结构

```text
TASK/TASK2/
├── Makefile                    # 独立构建、QEMU 运行与自动化测试规则
├── linker.ld                   # x86_64 高半区 W^X 链接脚本与段边界符号
├── boot/
│   ├── stage1.S                # 512 字节 BIOS MBR（读取 Stage 2 到 0x8000）
│   ├── stage2_entry.S          # 16 位实模式 -> A20 -> E820 -> 32 位保护模式 -> 64 位长模式
│   ├── stage2.c                # ATA PIO 读取 kernel.elf、解析 ELF64、建立 4 级页表与 BootInfo
│   └── stage2.ld               # Stage 2 链接脚本
├── include/
│   ├── arch/x86_64/cpu.hpp     # 端口 I/O、关中断、halt() 与 poweroff()
│   ├── boot/boot_info.hpp      # Bootloader 与内核交接协议结构
│   ├── boot/boot.hpp           # BootInfo 校验与访问接口
│   ├── drivers/serial.hpp      # COM1 串口驱动接口
│   └── kernel/console.hpp      # kprintf / kprintf_log 控制台输出接口
├── src/
│   ├── boot/entry.S            # 64 位内核入口 _start：清零 .bss、保存 BootInfo*、拆除 PML4[0]
│   ├── boot/boot.cpp           # BootInfo 校验实现
│   ├── drivers/serial.cpp      # COM1 (0x3F8) 38400 8N1 轮询串口驱动
│   ├── kernel/console.cpp      # kprintf / kprintf_log 实现（%s/%c/%d/%i/%u/%x/%X/%p/%%）
│   └── kernel/main.cpp         # 最小内核主函数 kernel_main()
├── scripts/
│   ├── make-boot-img.py        # 打包 Stage 1 + Stage 2 + kernel.elf 为原始启动镜像
│   └── test-boot.sh            # QEMU 自动化启动与串口日志验证脚本
└── tests/
    └── console/console_test.cpp # 宿主机 kprintf / kprintf_log 单元测试
```

## 快速构建与验证

在 `TASK/TASK2` 目录下执行：

```bash
make build         # 编译 Bootloader 与最小内核，生成 build/simpleos-minimal.img
make run           # 在 QEMU 中以无图形串口模式启动最小内核（Ctrl+C 退出）
make test          # 运行宿主机 kprintf 单元测试 + QEMU 启动自动化验证
make clean         # 清理 build/ 构建产物
```

## 启动流程

1. BIOS 加载 LBA 0 的 512 字节 MBR（`boot/stage1.S`）到 `0x7c00`，经 `INT 13h AH=42h` 读取 Stage 2 至 `0x8000`。
2. Stage 2（`boot/stage2_entry.S` + `boot/stage2.c`）开启 A20、通过 `INT 15h E820` 探测可用物理内存、切入 32 位保护模式读取并解析 `kernel.elf`、建立 4 级页表（低 16 MiB 临时恒等映射 + 4 GiB HHDM + 高半区 W^X 内核），最后开启分页切入 64 位长模式并跳入 `_start`。
3. `_start`（`src/boot/entry.S`）清零 `.bss`、保存 `SimpleosBootInfo*`、拆除 `PML4[0]` 刷新 TLB，随后调用 `kernel_main()`。
4. `kernel_main()`（`src/kernel/main.cpp`）初始化 COM1 串口，输出字符画、校验 BootInfo、使用 `kprintf`/`kprintf_log` 打印内核各段虚拟地址范围和 E820 可用内存摘要，最后停机（`cli; hlt`）。

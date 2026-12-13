# SimpleOS TASK2 —— 最小化内核 + 中断与异常模块

本目录是从 SimpleOS 主项目中拆分出的**最小化 x86_64 教学内核**，包含自研两阶段 BIOS Bootloader、高半区 ELF64 入口、COM1 串口与 `kprintf`/`kprintf_log` 控制台，以及完整的**高半区 GDT/TSS、256 项 IDT（0–31 异常 + 32–47 硬件 IRQ）、8259A PIC 与 8254 PIT 周期定时器中断模块**。

## 目录结构

```text
TASK/TASK2/
├── Makefile                        # 独立构建、QEMU 运行与自动化测试规则
├── linker.ld                       # x86_64 高半区 W^X 链接脚本与段边界符号
├── boot/                           # 自研两阶段 BIOS Bootloader（512B MBR + Stage 2）
├── include/
│   ├── arch/x86_64/
│   │   ├── cpu.hpp                 # 端口 I/O、中断开关、halt() 与 poweroff()
│   │   ├── segments.h              # GDT/TSS 选择子与 #DF IST 常量
│   │   ├── vectors.h               # CPU 异常与 8259A PIC IRQ 向量常量
│   │   ├── exception_vectors.inc   # 0–31 号 CPU 异常声明表
│   │   ├── gdt.hpp                 # 高半区 GDT 与 64 位 TSS 接口
│   │   └── trap.hpp                # TrapFrame 栈帧布局与中断初始化/分发接口
│   ├── boot/
│   │   ├── boot_info.hpp           # Bootloader 与内核交接协议结构
│   │   └── boot.hpp                # BootInfo 校验与访问接口
│   ├── drivers/
│   │   ├── serial.hpp              # COM1 串口驱动接口
│   │   ├── pic.hpp                 # 8259A PIC 中断控制器接口
│   │   └── pit.hpp                 # 8254 PIT 周期定时器接口
│   └── kernel/console.hpp          # kprintf / kprintf_log 控制台输出接口
├── src/
│   ├── arch/x86_64/
│   │   ├── gdt.cpp / gdt_load.S    # 高半区正式 GDT、64 位 TSS（RSP0 + #DF IST1）与加载汇编
│   │   ├── idt.cpp                 # IDT 256 项门表配置（0–31 异常 + 32–47 IRQ）
│   │   ├── trap_entry.S            # 统一异常/IRQ 汇编入口与现场保存/恢复（iretq）
│   │   └── trap.cpp                # 异常诊断（#BP/#UD/#PF/#DF 等）与 IRQ 0 分发
│   ├── boot/entry.S / boot.cpp     # 64 位内核入口 _start 与 BootInfo 校验
│   ├── drivers/
│   │   ├── serial.cpp              # COM1 (0x3F8) 38400 8N1 轮询串口驱动
│   │   ├── pic.cpp                 # 主从 8259A 重映射（IRQ 0–15 -> 向量 32–47）与 EOI
│   │   └── pit.cpp                 # 8254 PIT 通道 0 方波周期时钟与滴答计数
│   └── kernel/
│       ├── console.cpp             # kprintf / kprintf_log 实现
│       └── main.cpp                # 最小内核主函数（串口、段布局、GDT/IDT/#BP、PIC/PIT IRQ 0 自检）
├── scripts/
│   ├── make-boot-img.py            # 打包 Stage 1 + Stage 2 + kernel.elf 为启动镜像
│   └── test-boot.sh                # QEMU 自动化验证脚本（boot / ud / pf / df）
└── tests/
    ├── console/console_test.cpp    # 宿主机 kprintf / kprintf_log 单元测试
    └── trap/                       # #UD 非法指令、#PF 缺页（CR2）、#DF 双重故障（IST1）自检
```

## 快速构建与验证

在 `TASK/TASK2` 目录下执行：

```bash
make build         # 编译生成 build/simpleos-minimal.img
make run           # 在 QEMU 中以无图形串口模式启动（Ctrl+C 退出）
make test          # 运行全部 5 项测试：test-console + test-boot + test-ud + test-pf + test-df
make test-ud       # 单独验证 #UD 非法指令异常诊断
make test-pf       # 单独验证 #PF 缺页异常与 CR2 故障地址
make test-df       # 单独验证 #DF 双重故障切换至 TSS IST1 应急栈
make clean         # 清理 build/ 构建产物
```

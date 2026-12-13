# SimpleOS TASK3 —— 最小内核 + 中断模块 + 内存管理模块

本目录在 `TASK/TASK2`（最小内核 + GDT/TSS/IDT/PIC/PIT 中断模块）的基础上，完整集成了 SimpleOS 主项目的**四层内存管理模块**（物理页帧位图分配器、HHDM 直接映射、内核堆 `kmalloc`/`kfree`、动态 4/5 级硬件分页与独立虚拟地址空间 `AddressSpace`），可独立构建、运行与自动化验收。

## 目录结构

```text
TASK/TASK3/
├── Makefile                        # 独立构建、QEMU 运行与自动化测试规则
├── linker.ld                       # x86_64 高半区 W^X 链接脚本与段边界符号
├── boot/                           # 自研两阶段 BIOS Bootloader（512B MBR + Stage 2）
├── include/
│   ├── arch/x86_64/
│   │   ├── cpu.hpp                 # 端口 I/O、中断开关、halt() 与 poweroff()
│   │   ├── segments.h / vectors.h / exception_vectors.inc
│   │   ├── gdt.hpp / trap.hpp      # 高半区 GDT/TSS、TrapFrame 与 IDT 中断分发接口
│   │   └── paging.hpp              # 动态 4/5 级页表分配、映射、回收与 CR3 切换接口
│   ├── boot/
│   │   ├── boot_info.hpp           # Bootloader 交接协议结构
│   │   └── boot.hpp                # BootInfo 校验与 E820 -> mm::initialize() 桥接
│   ├── drivers/
│   │   ├── serial.hpp              # COM1 串口驱动接口
│   │   ├── pic.hpp / pit.hpp       # 8259A PIC 与 8254 PIT 周期定时器接口
│   ├── kernel/console.hpp          # kprintf / kprintf_log 接口
│   └── mm/
│       ├── memory.hpp              # 物理页帧位图分配器、HHDM 与内核堆接口
│       └── address_space.hpp       # 独立虚拟地址空间 AddressSpace 接口
├── src/
│   ├── arch/x86_64/
│   │   ├── gdt.cpp / gdt_load.S    # 高半区 GDT、64 位 TSS（RSP0 + #DF IST1）
│   │   ├── idt.cpp / trap_entry.S / trap.cpp  # 0–31 异常与 32–47 硬件 IRQ 处理
│   │   └── paging.cpp              # 硬件分页创建/映射/撤销/空表回收实现
│   ├── boot/entry.S / boot.cpp     # 64 位内核入口 _start 与物理内存初始化适配
│   ├── drivers/serial.cpp / pic.cpp / pit.cpp
│   ├── kernel/console.cpp / main.cpp
│   └── mm/
│       ├── physical_frames.cpp     # 4 KiB 物理页帧位图分配器（含连续页分配与统计）
│       ├── kernel_heap.cpp         # 对齐内核堆 kmalloc/kfree（拆分、双向合并、空段归还）
│       └── address_space.cpp       # AddressSpace 区间管理（动态查找、固定映射、失败回滚）
├── scripts/
│   ├── make-boot-img.py            # 打包启动磁盘镜像
│   └── test-boot.sh                # QEMU 自动化验证脚本（boot/frames/verify/ud/pf/df）
└── tests/
    ├── console/console_test.cpp    # 宿主机 kprintf 单元测试
    ├── trap/                       # #UD、#PF（CR2）、#DF（IST1）异常自检
    └── mm/
        ├── frames_test.cpp         # 独立 QEMU 镜像：物理页帧耗尽与内核堆压力自检
        └── memory_verify_test.cpp  # 独立 QEMU 镜像：6 组全面内存模块检验程序
```

## 快速构建与验证

在 `TASK/TASK3` 目录下执行：

```bash
make build         # 编译生成 build/simpleos-mm.img
make run           # 在 QEMU 中启动并查看中断 + 内存四层自检输出（Ctrl+C 退出）
make run-verify    # 直接在 QEMU 中运行 6 组内存模块全面检验程序（Ctrl+C 退出）
make test-verify   # 自动运行并验收 6 组内存模块全面检验程序
make -j4 test      # 并行运行全部 7 项测试：console + boot + frames + verify + ud + pf + df
make clean         # 清理 build/ 构建产物
```

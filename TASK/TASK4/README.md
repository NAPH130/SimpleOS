# SimpleOS TASK4 —— 最小内核 + 中断 + 内存管理 + 多任务调度模块

本目录在 `TASK/TASK3`（最小内核 + GDT/TSS/IDT/PIC/PIT 中断 + 四层内存管理）的基础上，完整集成了 SimpleOS 主项目的**多任务进程管理、上下文切换与抢占式调度模块**（包含 `Process` PCB 与 16 KiB 独立内核栈、`switch_to` 汇编上下文切换、Ring 3 切换与 `int 0x80` 系统调用分发、协作式 `yield`、PIT 驱动的抢占式 Round-Robin 以及 3 级 MLFQ 多级反馈队列含防饥饿 Priority Boost），不包含同步、文件系统与 GUI 等后续模块。

## 目录结构

```text
TASK/TASK4/
├── Makefile                        # 独立构建、QEMU 运行与自动化测试规则
├── linker.ld                       # x86_64 高半区 W^X 链接脚本与段边界符号
├── boot/                           # 自研两阶段 BIOS Bootloader（512B MBR + Stage 2）
├── include/
│   ├── abi/syscall.hpp             # 系统调用号（write/exit/allocate/release/yield/get_pid/get_ticks）
│   ├── arch/x86_64/
│   │   ├── context.hpp             # TaskContext、switch_to 与 Ring 3 切换接口
│   │   ├── cpu.hpp / segments.h / vectors.h / exception_vectors.inc
│   │   ├── gdt.hpp / trap.hpp / paging.hpp
│   ├── boot/                       # boot_info.hpp / boot.hpp
│   ├── drivers/                    # serial.hpp / pic.hpp / pit.hpp
│   ├── kernel/                     # console.hpp / syscall.hpp
│   ├── mm/                         # memory.hpp / address_space.hpp
│   ├── task/
│   │   ├── process.hpp             # Process PCB、用户进程与内核线程创建/销毁接口
│   │   └── scheduler.hpp           # RR 与 3 级 MLFQ 调度器接口
│   └── user/syscall.hpp            # 用户态系统调用封装
├── src/
│   ├── arch/x86_64/
│   │   ├── gdt.cpp / gdt_load.S / idt.cpp / trap_entry.S / trap.cpp / paging.cpp
│   │   ├── switch_to.S             # System V ABI 内核任务上下文切换
│   │   └── enter_user_mode.S       # iretq 切入 Ring 3 用户态入口
│   ├── boot/entry.S / boot.cpp
│   ├── drivers/serial.cpp / pic.cpp / pit.cpp
│   ├── kernel/console.cpp / syscall.cpp / main.cpp
│   ├── mm/physical_frames.cpp / kernel_heap.cpp / address_space.cpp
│   ├── task/
│   │   ├── process.cpp             # PCB 管理、16 KiB 独立内核栈与 task_trampoline
│   │   └── scheduler.cpp           # RR / 3 级 MLFQ（防作弊记账 + Priority Boost）调度器
│   └── user/syscall.cpp            # 用户态 int 0x80 系统调用封装实现
├── scripts/
│   ├── make-boot-img.py            # 打包启动磁盘镜像
│   └── test-boot.sh                # QEMU 自动化验证脚本
└── tests/
    ├── console/console_test.cpp    # 宿主机 kprintf 单元测试
    ├── trap/                       # #UD、#PF、#DF 异常自检与 user_pages.hpp
    ├── mm/                         # frames_test.cpp + memory_verify_test.cpp
    └── scheduler/
        ├── sched_user.cpp          # 独立 Ring 3 多进程调度测试用户程序
        ├── coop_test.cpp           # 协作式调度 + 用户态 #UD/#GP 异常隔离退出测试
        └── preempt_test.cpp        # 抢占式 RR 与 3 级 MLFQ 降级/防饥饿提升测试
```

## 快速构建与验证

在 `TASK/TASK4` 目录下执行：

```bash
make build              # 编译生成 build/simpleos-sched.img
make run                # 在 QEMU 中启动内核并查看中断/内存/MLFQ 调度自检（Ctrl+C 退出）
make test-sched-coop    # 验证协作式 yield 轮转、用户态 #UD/#GP 隔离退出与页帧零泄漏
make test-sched-preempt # 验证 PIT 抢占式 RR 与 3 级 MLFQ 降级/Priority Boost 防饥饿提升
make -j4 test           # 并行运行全部 9 项测试（console+boot+frames+verify+ud+pf+df+coop+preempt）
make clean              # 清理 build/ 构建产物
```

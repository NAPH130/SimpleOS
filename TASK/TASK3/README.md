# SimpleOS TASK3 —— 最小内核 + 内存管理模块

本目录在 `TASK/TASK2` 最小化内核的基础上，从 SimpleOS 主项目完整拆分出**内存管理模块**（物理页帧位图分配器、HHDM 直接映射、内核堆 `kmalloc`/`kfree`、动态 4/5 级硬件分页与独立虚拟地址空间 `AddressSpace`），不包含中断/异常、任务调度、同步、文件系统与 GUI 等其他模块，可独立构建、运行与测试。

## 目录结构

```text
TASK/TASK3/
├── Makefile                        # 独立构建、QEMU 运行与自动化测试规则
├── linker.ld                       # x86_64 高半区 W^X 链接脚本与段边界符号
├── boot/                           # 自研两阶段 BIOS Bootloader（512B MBR + Stage 2）
├── include/
│   ├── arch/x86_64/
│   │   ├── cpu.hpp                 # 端口 I/O、关中断、halt() 与 poweroff()
│   │   └── paging.hpp              # 动态 4/5 级页表分配、映射、回收与 CR3 切换接口
│   ├── boot/
│   │   ├── boot_info.hpp           # Bootloader 交接协议结构
│   │   └── boot.hpp                # BootInfo 校验与 E820 -> mm::initialize() 桥接
│   ├── drivers/serial.hpp          # COM1 串口驱动接口
│   ├── kernel/console.hpp          # kprintf / kprintf_log 接口
│   └── mm/
│       ├── memory.hpp              # 物理页帧位图分配器、HHDM 与内核堆接口
│       └── address_space.hpp       # 独立虚拟地址空间 AddressSpace 接口
├── src/
│   ├── arch/x86_64/paging.cpp      # 硬件分页创建/映射/撤销/空表回收实现
│   ├── boot/entry.S                # 64 位内核入口 _start
│   ├── boot/boot.cpp               # BootInfo 校验与物理内存初始化适配
│   ├── drivers/serial.cpp          # COM1 串口驱动实现
│   ├── kernel/console.cpp          # kprintf / kprintf_log 实现
│   ├── kernel/main.cpp             # 启动并逐层验证全部内存管理能力后停机
│   └── mm/
│       ├── physical_frames.cpp     # 4 KiB 物理页帧位图分配器（含连续页分配与统计）
│       ├── kernel_heap.cpp         # 对齐内核堆 kmalloc/kfree（拆分、双向合并、空段归还）
│       └── address_space.cpp       # AddressSpace 区间管理（动态查找、固定映射、失败回滚）
├── scripts/
│   ├── make-boot-img.py            # 打包启动磁盘镜像
│   └── test-boot.sh                # QEMU 自动化验证脚本（支持 boot 与 frames 场景）
└── tests/
    ├── console/console_test.cpp    # 宿主机 kprintf 单元测试
    ├── mm/frames_test.cpp          # 独立 QEMU 镜像：物理页帧耗尽与内核堆压力自检
    └── mm/memory_verify_test.cpp   # 独立 QEMU 镜像：6 组全面内存模块检验程序（含 CR3 隔离与 OOM 回滚）
```

## 快速构建与验证

在 `TASK/TASK3` 目录下执行：

```bash
make build         # 编译生成 build/simpleos-mm.img
make run           # 在 QEMU 中启动内核并查看内存四层自检输出（Ctrl+C 退出）
make run-verify    # 直接在 QEMU 中运行 6 组内存模块全面检验程序（Ctrl+C 退出）
make test-verify   # 自动运行并验收 6 组内存模块全面检验程序
make test          # 运行全部 4 项测试：test-console + test-boot + test-frames + test-verify
make test-frames   # 单独运行物理页帧耗尽与内核堆测试
make clean         # 清理 build/ 构建产物
```

## 内存模块四层架构

1. **物理页帧位图分配器（`src/mm/physical_frames.cpp`）**：接管 Bootloader 清洗后的 E820 可用内存，从最大区间头部划页存放位图（每 4 KiB 页占 1 bit），支持单页分配、连续多页分配、`free_frame()` 合法性校验与 `memory_stats()` 统计，并提供基于 HHDM 的 `physical_to_virtual()`。
2. **内核堆（`src/mm/kernel_heap.cpp`）**：基于连续物理页帧和 HHDM 构建 `Arena` / `Block` 链表，支持 `max_align_t` 对齐分配、空闲块拆分、释放时双向相邻合并，以及整段空闲后把物理页帧全数归还给位图分配器。
3. **动态硬件分页（`src/arch/x86_64/paging.cpp`）**：支持创建高半区共享、低半区清空的独立 `PML4`（`create_user_page_table`）、按 W^X 权限建立单页映射（`map_user_page`，分配失败零泄漏回滚）、撤销映射并自底向上回收空页表页（`unmap_user_page`）以及 `invlpg` / `CR3` 切换。
4. **虚拟地址空间（`src/mm/address_space.cpp`）**：封装独立页表与已映射区间链表，提供自动空隙查找分配（`allocate`）、固定虚拟地址映射（`map_fixed`）、按起点释放（`release`）与 RAII 销毁（`destroy`）。

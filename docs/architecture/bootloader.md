# 自研 x86_64 Bootloader 架构

SimpleOS 不依赖任何外部引导加载器，采用完全自研的两阶段 BIOS Bootloader（512 字节 MBR Stage 1 + 16/32/64 位 Stage 2），直接将内核从 16 位实模式一路引导进入 64 位长模式高半区。 [Stage 1 MBR](../../boot/stage1.S) · [Stage 2 入口汇编](../../boot/stage2_entry.S) · [Stage 2 C 加载器](../../boot/stage2.c) · [交接协议](../../include/boot/boot_info.hpp)

## 两阶段启动流程

```mermaid
flowchart TD
    A["BIOS 上电加载 LBA 0 -> 0x7c00 (16位实模式)"] --> B["Stage 1 MBR (512B, 0x55AA)<br/>INT 13h AH=42h 读 Stage 2 -> 0x8000"]
    B --> C["Stage 2 实模式<br/>开 A20 + INT 15h E820 探测 RAM + VBE 设 32bpp 显存"]
    C --> D["加载临时 GDT + CR0.PE=1<br/>进入 32 位保护模式 (stage2_main)"]
    D --> E["ATA PIO 读 kernel.elf -> 0x200000<br/>解析 ELF64 PT_LOAD 装入 0x600000+ 并清零 .bss"]
    E --> F["构造 4 级页表 (0x100000)<br/>低16MiB恒等 + 4GiB HHDM + 高半区内核 W^X"]
    F --> G["CR4.PAE + CR3 + EFER.LME|NXE + CR0.PG<br/>远跳进入 64 位长模式"]
    G --> H["内核 _start (src/boot/entry.S)<br/>保存 BootInfo* + 拆除 PML4[0] 刷 TLB -> kernel_main()"]
```

## 物理内存布局（无重叠设计）

| 物理地址区间 | 用途 |
| --- | --- |
| `0x00005000 .. 0x00005fff` | `SimpleosBootInfo` 交接结构体（HHDM 虚拟地址 `0xffff800000005000`） |
| `0x00006000 .. 0x00006fff` | 实模式 BIOS VBE 与原始 E820 暂存区 |
| `0x00007c00 .. 0x00007dff` | Stage 1 MBR 512 字节引导扇区（偏移 `0x1b0` 存放打包回填的 `stage2_sectors`/`kernel_lba`/`kernel_sectors`） |
| `0x00008000 .. 0x00017fff` | Stage 2 代码与数据（链接脚本 [stage2.ld](../../boot/stage2.ld)） |
| `0x00100000 .. 0x0017ffff` | 引导阶段构造的 4 级页表池（`PML4` 位于 `0x100000`） |
| `0x00180000 .. 0x001fffff` | 64 位内核初始栈（栈顶 `0xffff800000200000`） |
| `0x00200000 .. 0x005fffff` | `kernel.elf` 磁盘读取暂存缓冲（最高支持 4 MiB） |
| `0x00600000 .. kernel_phys_end` | 已装载的 `kernel.elf` 各 `PT_LOAD` 段（按 4 KiB 对齐并映射到 `0xffffffff80000000+`） |
| `kernel_phys_end .. RAM 顶端` | 经 E820 清洗、升序去重后移交给 `mm::initialize()` 的全部可用物理内存 |

## 磁盘镜像打包与双盘拓扑

- [make-boot-img.py](../../scripts/make-boot-img.py) 将 `stage1.bin`（LBA 0）、`stage2.bin`（LBA 1 起）和 `kernel.elf` 顺序拼装为可启动原始镜像 `build/simpleos.img`，并自动回填 MBR 偏移 `0x1b0` 的扇区元数据。
- QEMU 运行时将引导镜像挂在 **IDE Primary Master（`index=0`, `-boot c`）**，将 FAT32 数据盘挂在 **IDE Primary Slave（`index=1`）**；内核 [ata.cpp](../../src/drivers/ata.cpp) 优先探测 Primary Slave（`0xb0`）以挂载 FAT32 卷。

## 内核交接与低半区清理

1. Stage 2 在 64 位长模式通过 `RDI` 传入高半区虚拟指针 `SimpleosBootInfo*` 并跳入 [entry.S](../../src/boot/entry.S) 的 `_start`。
2. `_start` 将 `RDI` 保存到全局指针 `simpleos_boot_info`，随即清零 `PML4[0]`（拆除临时低 16 MiB 恒等映射）并重载 `CR3` 刷新 TLB，确保低半区彻底未映射（满足 `#PF` 缺页与独立用户地址空间约束）。
3. [boot.cpp](../../src/boot/boot.cpp) 提供 `boot::boot_protocol_valid()`、`boot::initialize_physical_memory()` 与 `boot::get_framebuffer()` 三个标准适配接口供 `kernel_main()` 和全部自检镜像调用。

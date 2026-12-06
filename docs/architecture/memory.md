# 内存管理架构

SimpleOS 的内存管理分为三层：物理页帧位图分配器、基于高半区直接映射的内核堆，以及按进程隔离的虚拟地址空间。内核启动后先接管自研 Bootloader 通过 BIOS E820 探测整理的可用物理内存，再为页表与内核数据结构提供页级和字节级分配。 [自研 Bootloader](bootloader.md) · [内存接口](../../include/mm/memory.hpp) · [动态用户页映射](user-paging.md)

```mermaid
flowchart TD
    A["自研 Bootloader E820 内存地图与 HHDM 偏移"] --> B["物理页帧分配器（4 KiB 位图）"]
    B --> C["内核堆 kmalloc / kfree（连续帧 Arena + 可变块）"]
    B --> D["x86_64 硬件分页（4/5 级页表）"]
    C --> E["AddressSpace 区间描述符"]
    D --> E
    E --> F["用户态 sys_alloc / sys_free 与进程退出回收"]
```

## 物理内存接管与 HHDM 直接映射

启动阶段，`boot::initialize_physical_memory()` 从自研 Bootloader 交接的 `SimpleosBootInfo` 读取经 E820 清洗后的可用内存地图和高半区直接映射偏移（`hhdm_offset`），再通过按索引读取的回调 `usable_range()` 把可用区间交给 `mm::initialize()`。此时内核堆尚未建立，回调机制允许分配器在不依赖动态内存的前提下扫描两遍内存地图。 [引导适配](../../src/boot/boot.cpp) · [物理页帧实现](../../src/mm/physical_frames.cpp)

1. **区间筛选与页对齐。** 仅接管 E820 标记为可用（`type == 1`）且已排除引导器/页表/内核保留区的区间。每个区间起点向上对齐到 4 KiB、终点向下截断，不足整页的区间被忽略。
2. **安全校验。** 检查 `direct_map_offset` 页对齐、区间按物理地址严格递增且不重叠，以及物理地址加直接映射偏移不发生溢出。
3. **元数据自举。** 分配器从容量最大的可用区间开头划出整页，通过直接映射就地构造 `FrameRegion` 描述符数组和各区间位图，随后从该区间的可分配范围中扣除这些元数据页。

初始化完成后，内核统一使用 `mm::physical_to_virtual(physical_address)` 将可用物理地址转换为内核虚拟指针，供页表读写、内核堆与程序装入复用。初始化前或地址溢出时返回 `nullptr`。

## 物理页帧位图分配器

每个可分配物理区间由一个 `FrameRegion` 管理，每张 4 KiB 页帧在位图中占 1 位（`0` 空闲，`1` 已分配），并维护 `first_candidate` 记录当前最小可能空闲下标以减少重复扫描。 [位图分配实现](../../src/mm/physical_frames.cpp)

| 接口 | 行为与约束 | 失败处理 |
| --- | --- | --- |
| `mm::allocate_frame(phys)` | 复用 `allocate_contiguous_frames(1, phys)`，选择物理地址最小的空闲 4 KiB 页帧并置位。 | 返回 `false`，保留原输出值。 |
| `mm::allocate_contiguous_frames(count, phys)` | 在同一 `FrameRegion` 内查找长度为 `count` 的连续空闲段，找到整段后统一置位；若跳过较低地址的零散空闲页，保留 `first_candidate` 指向首个空闲页以便后续单页申请复用。 | `count == 0` 或无足够连续帧时返回 `false`，不修改位图与输出值。 |
| `mm::free_frame(phys)` | 检查页对齐、物理区间归属与占用位；清零对应位，并在释放较低地址页帧时回退 `first_candidate`。 | 未对齐、未托管或重复释放时返回 `false`。 |

当前分配器假定由调用方串行访问；接入多任务和中断并发后需要配合同步原语保护。

## 内核堆（`kmalloc` / `kfree`）

内核堆建立在物理页帧分配器之上，为 `AddressSpace::Region` 等内核变长数据结构提供按字节分配，返回地址满足 `alignof(max_align_t)` 对齐。 [内核堆实现](../../src/mm/kernel_heap.cpp)

- **段与块布局。** 每次扩容调用 `allocate_contiguous_frames()` 申请足够容纳 `sizeof(Arena) + sizeof(Block) + size` 的连续物理页帧，经 `physical_to_virtual()` 形成一段连续虚拟内存 `Arena`。段内按单向链表组织可变大小的 `Block`（块头记录载荷大小、后继指针与占用标志）。
- **首次适配与拆分。** `kmalloc()` 将请求大小向上对齐到 `max_align_t`，按首次适配遍历各段中的空闲块；剩余空间不少于 `sizeof(Block) + alignof(max_align_t)` 时拆分出新空闲块。`size == 0`、长度溢出或物理帧不足时返回 `nullptr`。
- **安全释放、双向合并与归还页帧。** `kfree()` 忽略 `nullptr`，通过遍历段内块链表比对地址（不直接解引用任意指针）定位目标块；释放后合并后继空闲块与前驱空闲块。当整段合并为单一空闲块时，从段链表摘除并逐页调用 `free_frame()` 将物理页帧完整归还。

## 用户地址空间与动态映射

在物理页帧和内核堆之上，`x86_64::paging` 负责 4/5 级页表项维护与 TLB 失效，`mm::AddressSpace` 负责为每个用户进程管理独立页表根和虚拟区间，并向系统调用暴露 `allocate_user()` / `release_user()` 隔离用户堆区与代码/栈区。详细页表遍历、映射回滚和退出回收流程见 [动态用户页映射](user-paging.md)。 [页表实现](../../src/arch/x86_64/paging.cpp) · [地址空间实现](../../src/mm/address_space.cpp)

## 验证

- `make test-frames`：在真实 BIOS E820 内存地图上验证页帧分配顺序、物理独立写入、无效与重复释放拒绝、内核堆对齐/拆分/双向合并/跨页分配与页帧零泄漏归还，以及页帧耗尽后的恢复复用。 [页帧与堆自检源码](../../tests/mm/frames_test.cpp)
- `make test-syscall`：验证双进程独立页表同虚拟地址隔离、`sys_alloc` / `sys_free` 跨页分配与权限边界、映射失败回滚，以及正常退出与用户态 `#PF` 后的物理页帧完整回收。 [系统调用与地址空间自检](../../tests/trap/syscall_test.cpp) · [构建、运行与验证](../guides/getting-started.md)

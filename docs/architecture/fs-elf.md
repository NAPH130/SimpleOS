# 文件系统（FAT32）与 ELF64 装载架构

SimpleOS 通过 **ATA PIO 磁盘驱动 → FAT32 树形文件系统 → ELF64 解析与段装载器** 的完整垂直链路，从虚拟硬盘读取标准 FAT32 镜像，展示卷头信息、树形目录与 FAT 簇链内部结构，解析 ELF64 文件头与程序头表，并将真实编译的 ELF64 用户程序装入独立页表运行。 [ATA 接口](../../include/drivers/ata.hpp) · [FAT32 接口](../../include/fs/fat32.hpp) · [VFS 接口](../../include/fs/vfs.hpp) · [ELF64 接口](../../include/loader/elf.hpp)

```mermaid
flowchart LR
    A["QEMU IDE 主盘 fat32.img"] --> B["ATA PIO 驱动（0x1f0，LBA28 扇区读取）"]
    B --> C["FAT32 树形文件系统（BPB + FAT 簇链 + 目录树）"]
    C --> D["VFS: fs::file_size / read_file / create / write_file / remove"]
    D --> E["ELF64 解析与装载（Elf64Ehdr + PT_LOAD → AddressSpace::map_fixed）"]
    E --> F["调度器运行 Ring 3 用户进程并回收全部页帧"]
```

## ATA PIO 磁盘驱动

`drivers::ata` 访问主通道主盘（Primary Master，I/O 端口 `0x1f0–0x1f7`，控制端口 `0x3f6`），与 QEMU `-cdrom` 使用的副通道光驱互不冲突。 [ATA 实现](../../src/drivers/ata.cpp)

- **初始化探测（`ata::init()`）**：关闭盘端中断（`nIEN=1`），发送 `IDENTIFY (0xec)` 命令，过滤非标准 ATA 设备，提取 28 位总扇区数与硬盘型号。
- **单扇区读写（`ata::read_sector()` / `ata::write_sector()`）**：采用 28 位 LBA 模式分别发送 `READ SECTORS (0x20)` 和 `WRITE SECTORS (0x30)` + `CACHE FLUSH (0xe7)`，带上限轮询等待 `BSY=0` 且 `DRQ=1`，经 `inw`/`outw` 读写 512 字节。

## FAT32 树形文件系统

FAT32 呈现“**外树内链**”两层结构：对外是以 `root_cluster`（通常为簇 `2`）为根的多级树形目录，对内是以 FAT 表串接数据簇的隐式链表；实现按单一职责拆分为卷/簇链、目录、文件读写与调试输出四个子模块。 [内部公共定义](../../src/fs/fat32_internal.hpp) · [卷与簇链](../../src/fs/fat32_volume.cpp) · [目录与路径](../../src/fs/fat32_dir.cpp) · [文件读写与 VFS](../../src/fs/fat32_file.cpp) · [调试展示](../../src/fs/fat32_dump.cpp)

1. **卷头挂载（`fat32::mount()`）**：读取 LBA 0 的 512 字节 BPB（`BootSector`，编译期 `static_assert` 校验尺寸），核对 `0xaa55` 签名、`bytes_per_sector == 512`、2 的幂次 `sectors_per_cluster` 与 `fat_size_32`，计算 `first_fat_lba` 和 `first_data_lba`。
2. **树形路径查找（`fat32::lookup()`）**：按 `/` 切分路径分量（大小写不敏感 8.3 短文件名匹配），从根簇逐级扫描 32 字节目录项（跳过已删除项 `0xe5`、卷标与长文件名项，沿目录自身簇链继续翻页），支持任意层级子目录（如 `/DOCS/NOTE.TXT`、`/BIN/HELLO.ELF`）。
3. **结构展示、VFS 读取与读写管理**：
   - `dump_volume_info()`、`dump_directory_tree()`、`list_entries()` 与 `dump_file_structure()` 分别提供 BPB 头信息、目录树、GUI 文件列表数据与指定文件的 FAT 簇链；
   - `fs::file_size()`、`fs::read_file()`、`fs::create_file()`、`fs::create_directory()`、`fs::write_file()` 与 `fs::remove()` 作为统一 VFS 读写接口屏蔽底层 FAT32 细节，为 ELF64 装载器、GUI 文件管理器和 Shell 的 `cat`/`touch`/`mkdir`/`rm`/`echo >` 提供持久化磁盘访问能力（其中 `create_directory()` 自动写入 `.` 与 `..`，`write_file()` 释放旧簇链、分配新簇链并同步更新 FAT1/FAT2 与目录项，`remove()` 校验空目录、回收簇链并写 `0xe5` 删除标记）。

## ELF64 解析与装载

`loader` 模块解析静态链接的 x86_64 `ET_EXEC` 可执行文件，并将各可装载段映射至目标进程地址空间。 [ELF64 实现](../../src/loader/elf.cpp)

- **头校验与结构打印（`inspect_elf()` / `inspect_elf_header()` / `dump_elf_info()`）**：校验 `0x7f 'E' 'L' 'F'` 魔数、64 位小端、`ET_EXEC`、`EM_X86_64` 与程序头表边界，输出入口地址 `e_entry` 及每个 `PT_LOAD` 段的 `vaddr`、`offset`、`filesz`、`memsz` 与 `R/W/X` 权限；其中 `inspect_elf_header()` 支持仅读入文件头部缓冲区并结合 FAT32 文件总长完成段越界校验，供 GUI `.ELF` 标签页零堆分配预览。
- **按段映射与回滚（`load_elf()`）**：
  - 遵循 **W^X** 原则，拒绝同时可写且可执行的段；可写段映射为 `read_write`（启用 NX），代码段映射为 `read_execute`；
  - 通过 `AddressSpace::map_fixed()` 在 `p_vaddr` 对应的页对齐区间建立固定映射，将 `p_filesz` 字节经物理直接映射逐页拷入；由于新页已由页表层清零，`p_memsz > p_filesz` 的 `.bss` 尾段自动保持全 0；
  - 核对 `e_entry` 落在可执行段内；任一步失败时释放本轮已映射的所有段，避免泄漏。

## 镜像生成与 QEMU 验证

- `scripts/make-fat32.py` 在无额外宿主机工具依赖的前提下，生成严格符合 FAT32 规范（数据簇数 `>= 65525`、含主备 BPB、FSInfo 与双 FAT 表）的 `build/tests/fat32.img`，内含多簇文本 `/README.TXT`、嵌套目录 `/DOCS/NOTE.TXT`，以及 7 个独立链接在 `0x400000` 的 ELF64 用户态可执行程序（均分离 `R-X` 代码段与 `RW-` `.data/.bss` 段）：`/BIN/HELLO.ELF`（基础功能验证）、`/BIN/WORKER.ELF`（轻量协作子任务）、`/BIN/MEMTEST.ELF`（多页动态分配、地址复用与 double-free 校验）、`/BIN/FAULT.ELF`（故意访问 `0x1000` 验证 `#PF` 进程故障隔离与页帧回收）、`/BIN/LONGRUN.ELF`（约 5 秒长时间运行 + 160 KiB 阶梯内存波动，用于实时观察 MLFQ 抢占、降级、Priority Boost 与任务管理器曲线）、`/BIN/SYNC.ELF`（通过 `sys_shm_open` 共享内存与 `sys_sem_open/wait/signal` 内核信号量实现多进程 Ring 3 银行并发同步）与 `/BIN/FIB.ELF`（通过 `sys_read` 读取标准输入，交互式计算 `0..93` 项 64 位精确斐波那契数）。 [镜像生成脚本](../../scripts/make-fat32.py)
- 运行 `make test-fs`：QEMU 同时挂载光盘镜像和 IDE 主盘 `fat32.img`，验证 ATA 探测、FAT32 卷头/目录树/簇链输出、跨簇与带偏移读取、ELF64 结构解析、两个同虚拟地址（`0x400000`）ELF64 程序在调度器下并发执行（含 `.data` 初值校验、`.bss` 全零校验、`sys_yield` 与 `sys_alloc`/`sys_free`）及物理页帧零泄漏。 [FAT32 与 ELF64 自检](../../tests/fs/fs_elf_test.cpp)

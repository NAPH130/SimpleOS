# TASK6 - 文件系统与 ELF64 装载模块 (ATA + VFS + FAT32 + ELF64)

在 `TASK5`（引导 + 中断 + 内存 + 调度 + 同步与跨进程 IPC）的基础上，于独立目录 `TASK/TASK6` 整合 SimpleOS 的存储与文件系统子系统，并保持与 `gui`、`keyboard`、`mouse`、`shell` 等后续模块解耦。

## 包含内容

1. **ATA PIO 块设备驱动（[include/drivers/ata.hpp](include/drivers/ata.hpp) / [src/drivers/ata.cpp](src/drivers/ata.cpp)）**
   - 探测并初始化主通道 IDE 磁盘（支持 Primary Master / Slave 自动探测），提供 28-bit LBA 单扇区 `read_sector` / `write_sector`（带磁盘缓存刷新）。

2. **VFS 抽象与可读写 FAT32 文件系统（[include/fs/vfs.hpp](include/fs/vfs.hpp)、[include/fs/fat32.hpp](include/fs/fat32.hpp)、[src/fs/](src/fs/)）**
   - `fat32_volume.cpp`：挂载校验 FAT32 BPB 卷头，维护双 FAT 表同步分配/回收簇链与扇区级目录操作。
   - `fat32_dir.cpp`：支持大小写不敏感的树形路径逐级解析与 8.3 目录项枚举。
   - `fat32_file.cpp`：提供多簇文件读（支持任意字节偏移 `offset`）、文件/目录创建、覆盖写入、删除与空目录回收，并在 `fs::*` 统一 VFS 接口层使用 `kernel::sync::Mutex`（`vfs_mutex`）串行化并发访问。
   - `fat32_dump.cpp`：输出 FAT32 卷头 BPB、树形目录与文件 FAT 簇链诊断信息。

3. **ELF64 可执行程序校验与装载器（[include/loader/elf.hpp](include/loader/elf.hpp) / [src/loader/elf.cpp](src/loader/elf.cpp)）**
   - 校验 ELF64 头与程序头表（`ET_EXEC` / `EM_x86_64`），按 `W^X` 权限（只读可执行 `.text` 与不可执行可读写 `.data`/`.bss`）通过 `AddressSpace::map_fixed()` 装载至低半区虚拟地址并自动清零 `.bss`，失败时完整回滚已映射区间。

4. **开机自检与专项验证（[src/kernel/main.cpp](src/kernel/main.cpp)、[tests/fs/fs_elf_test.cpp](tests/fs/fs_elf_test.cpp)）**
   - `verify_filesystem()` 在启动阶段挂载 FAT32 数据盘，验证 `/DOCS/NOTE.TXT` 多级目录读取、`/TMP/POST.TXT` 持久创建/写入/回读/删除、以及从 `/BIN/HELLO.ELF` 装载并执行 Ring 3 ELF64 用户进程（退出码 77），最后核验零物理页帧泄漏。
   - `fs_elf_test.cpp` + `scripts/make-fat32.py` 生成标准 FAT32 镜像，验证跨簇读取、大小写不敏感路径解析、非法 ELF64 拒绝、`/BIN/HELLO.ELF` 与 `/BIN/WORKER.ELF` 并发调度与全额物理页帧回收。

## 构建与测试

```sh
# 清理并运行全部 12 项构建与 QEMU/宿主测试
make -C TASK/TASK6 clean && make -C TASK/TASK6 -j4 test

# 单独运行 FAT32 与 ELF64 装载自检
make -C TASK/TASK6 test-fs

# 编译并启动带 FAT32 数据盘的完整内核镜像
make -C TASK/TASK6 run
```

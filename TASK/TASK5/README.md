# TASK5 - 内核与跨进程同步模块 (Synchronization + IPC)

在 `TASK4`（引导 + 中断 + 内存 + 进程调度与系统调用）的基础上，于独立目录 `TASK/TASK5` 完成 SimpleOS 的同步与 IPC 同步子系统，保持与 `gui`、`fs`、`loader`、`ata`、`keyboard`、`mouse`、`shell` 等后续模块解耦。

## 包含内容

1. **内核态同步原语（[include/sync/primitives.hpp](include/sync/primitives.hpp) / [src/sync/primitives.cpp](src/sync/primitives.cpp)）**
   - `SpinLock` & `SpinLockGuard`：基于原子 `test_and_set` 自旋与进入临界区前保存/恢复 `RFLAGS.IF`，防止单核/抢占场景下自旋死锁。
   - `Mutex`：带持有者追踪（`owner()`）与 FIFO 阻塞队列的睡眠互斥锁，通过 `block_current()` / `unblock_process()` 与调度器联动实现直接交接（direct handoff）。
   - `Semaphore`：带计数与 FIFO 等待队列的 P/V 信号量，支持二值互斥与生产者-消费者有界缓冲区同步。

2. **Ring 3 跨进程 IPC 同步与共享内存（[include/kernel/ipc.hpp](include/kernel/ipc.hpp) / [src/kernel/ipc.cpp](src/kernel/ipc.cpp)）**
   - `sem_open` / `sem_wait` / `sem_signal` / `sem_close`：基于 key 查找/创建命名内核信号量槽位，按进程引用计数（`Process::ipc_sem_refs`）并在进程退出或崩溃时自动释放（`kernel::ipc::cleanup_process`）。
   - `shm_open`：创建或复用 4 KiB 共享物理页，并通过 `AddressSpace::map_shared_user()` / `Paging::map_user_shared_page()` 将同一物理页映射到不同进程的 `0x0000004000000000 + key * 4096` 用户虚拟地址，地址空间销毁时按引用计数安全回收。
   - 系统调用 ABI 扩展（[include/abi/syscall.hpp](include/abi/syscall.hpp)、[src/kernel/syscall.cpp](src/kernel/syscall.cpp)、[src/user/syscall.cpp](src/user/syscall.cpp)）：新增 `sem_open (8)`、`sem_wait (9)`、`sem_signal (10)`、`sem_close (11)`、`shm_open (12)`。

3. **开机自检与专项验证（[src/kernel/main.cpp](src/kernel/main.cpp)、[tests/sync/sync_test.cpp](tests/sync/sync_test.cpp)、[tests/sync/ipc_sync_test.cpp](tests/sync/ipc_sync_test.cpp)）**
   - `verify_synchronization()` 在启动阶段自检 `SpinLockGuard`、`Semaphore` 存取款互斥、以及 `Mutex` 账户转账不变量，并校验物理页帧零泄漏。
   - `sync_test.cpp` 完整覆盖无锁竞态复现、P/V 信号量互斥、`Mutex` 所有权与转账守恒、计数信号量生产者-消费者与页帧回收。
   - `ipc_sync_test.cpp` + `ipc_user.cpp` 启动两个 Ring 3 用户进程通过共享内存与跨进程命名信号量并发执行 80 次修改，验证最终结果 `ops=80 balance=800`。

## 构建与测试

```sh
# 清理并运行全部 11 项构建与 QEMU/宿主测试
make -C TASK/TASK5 clean && make -C TASK/TASK5 -j4 test

# 单独运行内核同步自检与 Ring 3 IPC 跨进程同步测试
make -C TASK/TASK5 test-sync
make -C TASK/TASK5 test-ipc-sync

# 编译并交互运行完整镜像
make -C TASK/TASK5 run
```

# 同步与互斥架构

SimpleOS 在多任务调度器之上提供三类内核同步原语：`SpinLock`（自旋锁）、`Mutex`（带所有权校验的阻塞式互斥锁）和 `Semaphore`（阻塞式 P/V 计数信号量）。三者均采用零动态内存分配的侵入式等待链表（`Process::next_waiter`），并通过关中断临界区与直接移交（Direct Handoff）消除丢失唤醒和低优饥饿。 [同步接口](../../include/sync/primitives.hpp) · [同步实现](../../src/sync/primitives.cpp)

```mermaid
flowchart TD
    A["任务调用 Semaphore::wait() / Mutex::lock()"] --> B["保存 IF 并关闭本地中断（cli）"]
    B --> C{"资源可用？"}
    C -->|"是"| D["扣减配额或登记 owner，恢复原 IF"]
    C -->|"否"| E["挂入 FIFO 等待队列（next_waiter）"]
    E --> F["保持 IF=0 调用 task::block_current() 切回调度器"]
    F -.->|"其他任务调用 signal()/unlock() 唤醒并直接移交所有权"| G["恢复原 IF，进入临界区"]
```

## 自旋锁（`SpinLock`）

`SpinLock` 使用编译器原子内建函数（`__atomic_test_and_set` / `__atomic_clear` 配 `ACQUIRE`/`RELEASE` 内存序）竞争锁位，并在自旋循环中执行 `pause` 指令。

- **持锁关中断（防单核自旋死锁）。** `lock()` 先读取并保存当前 `RFLAGS.IF`，再执行 `cli` 关闭本地中断后获取锁；`unlock()` 释放锁后再按保存值决定是否恢复 `sti`。这样即使持锁期间 PIT 定时到点，也不会在单核上被抢占切去执行另一个试图争抢同一把 `SpinLock` 的任务。
- **RAII 封装。** 提供不可拷贝的 `SpinLockGuard`，在构造时加锁、离开作用域时自动解锁。

## 阻塞式 P/V 信号量（`Semaphore`）

`Semaphore(initial_count)` 同时支持二元互斥（`initial_count = 1`）与多资源计数同步（如生产者-消费者有界缓冲区）。

- **防丢失唤醒（Atomic Enqueue-and-Block）。** `wait()` 在 `cli` 保护下检查 `count_`：若为 `0`，在保持 `IF=0` 的状态下将当前任务追加到 FIFO 等待队列并调用 `task::block_current()`，避免在“入队”和“置为阻塞”之间被时钟打断导致唤醒丢失。 [调度阻塞与唤醒](../../src/task/scheduler.cpp)
- **直接移交配额（Direct Handoff）。** `signal()` 发现等待队列非空时，弹出队首任务并调用 `task::wake_up()`，**不递增 `count_`**，而是把配额直接移交给被唤醒的队首任务。这样刚释放锁的任务即使立刻再次调用 `wait()` 也无法插队，保证严格 FIFO 公平性与零饥饿。

## 互斥锁（`Mutex`）

`Mutex` 与 `Semaphore(1)` 共用相同的关中断入队阻塞与直接移交模型，并额外维护 `owner_` 字段：
- 仅允许当前持锁任务执行 `unlock()`，非持锁任务的误解锁会被直接忽略；
- 释放锁时若等待队列非空，直接将 `owner_` 移交给队首等待者再唤醒，保证任意时刻至多一个任务持有临界区所有权。

## 用户态跨进程同步与共享内存（IPC）

为让 Ring 3 独立地址空间中的多个 ELF64 用户进程也能真正共享数据并加锁互斥，[ipc.hpp](../../include/kernel/ipc.hpp) 与 [ipc.cpp](../../src/kernel/ipc.cpp) 通过 `int 0x80` 暴露了 5 个跨进程同步系统调用： [用户态封装](../../src/user/syscall.cpp) · [系统调用分发](../../src/kernel/syscall.cpp)

- **内核托管信号量（`sys_sem_open` / `sys_sem_wait` / `sys_sem_signal` / `sys_sem_close`）**：按非零整数 `key` 创建或附加到内核 `Semaphore`，直接复用内核阻塞等待队列与 Direct Handoff 唤醒；每个进程在 PCB（`Process::ipc_sem_refs`）中记录持有的信号量引用，无论正常退出还是触发 `#PF` 异常被杀，`reclaim_process_resources()` 都会自动归还引用并在计数归零时销毁信号量。
- **跨进程共享内存（`sys_shm_open(key)`）**：按 `key` 分配或复用同一张 4 KiB 物理页帧，通过 `paging::map_user_shared_page()`（软件位 10 标记 `shared_entry`）映射到各进程独立页表的空闲虚拟地址；解除映射或进程退出/崩溃时仅拆表项不直接释放物理页帧，而是递减 IPC 引用计数，待最后一个进程退出归零后才归还物理页帧位图，保证零泄漏。
- **实机验证程序 `/BIN/SYNC.ELF`**：在 Shell 中运行 `exec /BIN/SYNC.ELF /BIN/SYNC.ELF`（可并发 2~4 份），多个独立页表进程共享同一块 4 KiB 共享内存并在持锁期间主动让权，经真实阻塞/唤醒同步后共享余额精确一致，退出后物理页帧零泄漏。 [用户态跨进程同步程序](../../tests/fs/elf_sync.cpp)

## 银行存取款仿真与 QEMU 验证

运行 `make test-sync` 在 100 Hz PIT 抢占调度下依次验证 5 组场景： [同步自检源码](../../tests/sync/sync_test.cpp)

1. **`SpinLock` 原子性与中断恢复**：验证持锁期间 `IF=0`、`try_lock()` 拒绝重入、解锁后恢复 `IF=1`。
2. **无锁银行账户竞态复现**：两个存款任务在无锁状态下执行“读余额 → 让权窗口 → 写回新余额”，稳定复现更新丢失（最终余额显著低于预期 `2200`）。
3. **P/V 信号量保护银行存取款**：4 个并发存取款任务（2 存 2 取，在 MLFQ 下持锁期间承受让权与 PIT 抢占）经 `Semaphore(1)` 的 `wait()`/`signal()` 保护，最终余额严格等于预期 `1500`，且确认发生真实的阻塞与唤醒计数。
4. **`Mutex` 银行转账守恒与非法解锁拒绝**：两个转账任务在扣款与入账之间让权，第三名审计线程尝试非法解锁并核对两账户总额恒为 `2000` 及最终余额精确为 `800 / 1200`。
5. **计数信号量生产者-消费者（银行流水有界队列）**：2 生产 + 2 消费共享 4 槽环形队列，通过 `empty_slots(4)`、`filled_slots(0)` 与 `Mutex` 验证满队列/空队列双向阻塞唤醒、60 条流水总和精确为 `930`，并在全部任务销毁后验证物理页帧零泄漏。

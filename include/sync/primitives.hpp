#pragma once

#include <stdint.h>

namespace task {
struct Process;
}

namespace kernel::sync {

// 自旋锁：使用原子指令竞争锁，持锁期间自动关闭本地中断并在解锁时恢复原 IF 状态，
// 防止单核持锁期间被时钟中断抢占后引发自旋死锁。不可递归加锁。
class SpinLock {
public:
    SpinLock() = default;
    SpinLock(const SpinLock&) = delete;
    SpinLock& operator=(const SpinLock&) = delete;

    void lock();
    [[nodiscard]] bool try_lock();
    void unlock();
    bool is_locked() const;

private:
    volatile uint8_t locked_ = 0;
    bool saved_interrupts_ = false;
};

// 作用域自动加解锁封装。
class SpinLockGuard {
public:
    explicit SpinLockGuard(SpinLock& lock) : lock_(lock) { lock_.lock(); }
    ~SpinLockGuard() { lock_.unlock(); }

    SpinLockGuard(const SpinLockGuard&) = delete;
    SpinLockGuard& operator=(const SpinLockGuard&) = delete;

private:
    SpinLock& lock_;
};

// 阻塞式互斥锁：拿不到锁时将当前任务挂入 FIFO 等待队列并阻塞让出 CPU，
// 同时记录持锁者以防止非持锁任务误释放。须在调度器运行期间使用。
class Mutex {
public:
    Mutex() = default;
    Mutex(const Mutex&) = delete;
    Mutex& operator=(const Mutex&) = delete;

    void lock();
    [[nodiscard]] bool try_lock();
    void unlock();

    bool is_locked() const;
    task::Process* owner() const;
    uint64_t contention_blocks() const;

private:
    bool locked_ = false;
    task::Process* owner_ = nullptr;
    task::Process* wait_head_ = nullptr;
    task::Process* wait_tail_ = nullptr;
    uint64_t contention_blocks_ = 0;
};

// 阻塞式计数信号量（P/V 原语）：采用直接移交配额（Direct Handoff）的 FIFO 唤醒策略，
// 既可用 initial_count=1 作为二元互斥信号量，也可用于有界缓冲区等计数同步场景。
class Semaphore {
public:
    explicit Semaphore(unsigned initial_count);
    Semaphore(const Semaphore&) = delete;
    Semaphore& operator=(const Semaphore&) = delete;

    void wait();                 // P 操作：配额大于 0 则扣减，否则阻塞等待唤醒。
    [[nodiscard]] bool try_wait();
    void signal();               // V 操作：若有等待者则唤醒队首并移交配额，否则递增计数。

    unsigned count() const;
    uint64_t wait_blocks() const;
    uint64_t signal_wakeups() const;

private:
    unsigned count_ = 0;
    task::Process* wait_head_ = nullptr;
    task::Process* wait_tail_ = nullptr;
    uint64_t wait_blocks_ = 0;
    uint64_t signal_wakeups_ = 0;
};

}

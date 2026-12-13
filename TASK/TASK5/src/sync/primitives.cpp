#include <arch/x86_64/cpu.hpp>
#include <kernel/console.hpp>
#include <sync/primitives.hpp>
#include <task/process.hpp>
#include <task/scheduler.hpp>

namespace kernel::sync {
namespace {

void push_waiter(task::Process*& head, task::Process*& tail, task::Process& process) {
    process.next_waiter = nullptr;
    if (tail == nullptr) {
        head = &process;
        tail = &process;
    } else {
        tail->next_waiter = &process;
        tail = &process;
    }
}

task::Process* pop_waiter(task::Process*& head, task::Process*& tail) {
    task::Process* front = head;
    if (front == nullptr) {
        return nullptr;
    }
    head = front->next_waiter;
    if (head == nullptr) {
        tail = nullptr;
    }
    front->next_waiter = nullptr;
    return front;
}

}

void SpinLock::lock() {
    const bool had_interrupts = x86_64::interrupts_enabled();
    x86_64::disable_interrupts();
    while (__atomic_test_and_set(&locked_, __ATOMIC_ACQUIRE)) {
        asm volatile("pause" ::: "memory");
    }
    saved_interrupts_ = had_interrupts;
}

bool SpinLock::try_lock() {
    const bool had_interrupts = x86_64::interrupts_enabled();
    x86_64::disable_interrupts();
    if (!__atomic_test_and_set(&locked_, __ATOMIC_ACQUIRE)) {
        saved_interrupts_ = had_interrupts;
        return true;
    }
    if (had_interrupts) {
        x86_64::enable_interrupts();
    }
    return false;
}

void SpinLock::unlock() {
    const bool restore = saved_interrupts_;
    saved_interrupts_ = false;
    __atomic_clear(&locked_, __ATOMIC_RELEASE);
    if (restore) {
        x86_64::enable_interrupts();
    }
}

bool SpinLock::is_locked() const {
    return __atomic_load_n(&locked_, __ATOMIC_RELAXED) != 0;
}

void Mutex::lock() {
    const bool had_interrupts = x86_64::interrupts_enabled();
    x86_64::disable_interrupts();

    task::Process* current = task::current_process();
    if (!locked_) {
        locked_ = true;
        owner_ = current;
    } else {
        if (current == nullptr) {
            kprintf_log(LogLevel::ERROR, "Mutex contention occurred outside a scheduled task.\n");
            x86_64::halt();
        }
        // 在保持关中断的状态下入队并阻塞，避免 unlock 抢先唤醒导致丢失唤醒。
        push_waiter(wait_head_, wait_tail_, *current);
        ++contention_blocks_;
        task::block_current();
    }

    if (had_interrupts) {
        x86_64::enable_interrupts();
    }
}

bool Mutex::try_lock() {
    const bool had_interrupts = x86_64::interrupts_enabled();
    x86_64::disable_interrupts();

    bool acquired = false;
    if (!locked_) {
        locked_ = true;
        owner_ = task::current_process();
        acquired = true;
    }

    if (had_interrupts) {
        x86_64::enable_interrupts();
    }
    return acquired;
}

void Mutex::unlock() {
    const bool had_interrupts = x86_64::interrupts_enabled();
    x86_64::disable_interrupts();

    task::Process* current = task::current_process();
    if (locked_ && owner_ == current) {
        if (task::Process* waiter = pop_waiter(wait_head_, wait_tail_)) {
            // 直接将锁所有权移交给队首等待者，避免其他刚到任务插队抢锁造成饥饿。
            owner_ = waiter;
            task::wake_up(*waiter);
        } else {
            locked_ = false;
            owner_ = nullptr;
        }
    }

    if (had_interrupts) {
        x86_64::enable_interrupts();
    }
}

bool Mutex::is_locked() const {
    return locked_;
}

task::Process* Mutex::owner() const {
    return owner_;
}

uint64_t Mutex::contention_blocks() const {
    return contention_blocks_;
}

Semaphore::Semaphore(unsigned initial_count) : count_(initial_count) {}

void Semaphore::wait() {
    const bool had_interrupts = x86_64::interrupts_enabled();
    x86_64::disable_interrupts();

    if (count_ > 0) {
        --count_;
    } else {
        task::Process* current = task::current_process();
        if (current == nullptr) {
            kprintf_log(LogLevel::ERROR, "Semaphore::wait blocked outside a scheduled task.\n");
            x86_64::halt();
        }
        // 在关中断保护下入队并阻塞，signal 唤醒时直接移交配额给队首任务。
        push_waiter(wait_head_, wait_tail_, *current);
        ++wait_blocks_;
        task::block_current();
    }

    if (had_interrupts) {
        x86_64::enable_interrupts();
    }
}

bool Semaphore::try_wait() {
    const bool had_interrupts = x86_64::interrupts_enabled();
    x86_64::disable_interrupts();

    bool acquired = false;
    if (count_ > 0) {
        --count_;
        acquired = true;
    }

    if (had_interrupts) {
        x86_64::enable_interrupts();
    }
    return acquired;
}

void Semaphore::signal() {
    const bool had_interrupts = x86_64::interrupts_enabled();
    x86_64::disable_interrupts();

    if (task::Process* waiter = pop_waiter(wait_head_, wait_tail_)) {
        ++signal_wakeups_;
        task::wake_up(*waiter);
    } else {
        ++count_;
    }

    if (had_interrupts) {
        x86_64::enable_interrupts();
    }
}

unsigned Semaphore::count() const {
    return count_;
}

uint64_t Semaphore::wait_blocks() const {
    return wait_blocks_;
}

uint64_t Semaphore::signal_wakeups() const {
    return signal_wakeups_;
}

}

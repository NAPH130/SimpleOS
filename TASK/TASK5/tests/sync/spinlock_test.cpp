#include "../trap/test_boot.hpp"
#include <arch/x86_64/cpu.hpp>
#include <drivers/pic.hpp>
#include <sync/primitives.hpp>

extern "C" [[noreturn]] void kernel_main() {
    // 步骤 1：初始化串口、中断表并屏蔽外部 IRQ，搭建可运行演示程序的最小环境。
    initialize_trap_test();
    drivers::pic::init();
    x86_64::enable_interrupts();
    kprintf_log(LogLevel::INFO, "[Step 1] Console, IDT/PIC initialized, interrupts enabled (IF=%d).\n",
                x86_64::interrupts_enabled() ? 1 : 0);

    // 步骤 2：定义自旋锁与受其保护的共享变量。
    kernel::sync::SpinLock spinlock;
    volatile uint64_t shared_counter = 0;
    kprintf_log(LogLevel::INFO, "[Step 2] SpinLock created (locked=%d, shared_counter=%u).\n",
                spinlock.is_locked() ? 1 : 0, static_cast<unsigned>(shared_counter));

    // 步骤 3：演示手动加锁 lock() 与解锁 unlock() 的基本用法。
    // lock() 会保存当前中断标志并关闭本地中断，随后原子自旋获取锁。
    spinlock.lock();
    kprintf_log(LogLevel::INFO, "[Step 3a] After lock(): locked=%d, IF=%d\n",
                spinlock.is_locked() ? 1 : 0, x86_64::interrupts_enabled() ? 1 : 0);
    shared_counter = shared_counter + 1;
    // unlock() 会释放锁并恢复加锁前的中断状态。
    spinlock.unlock();
    kprintf_log(LogLevel::INFO, "[Step 3b] After unlock(): locked=%d, IF=%d, shared_counter=%u\n",
                spinlock.is_locked() ? 1 : 0, x86_64::interrupts_enabled() ? 1 : 0,
                static_cast<unsigned>(shared_counter));

    // 步骤 4：演示非阻塞尝试加锁 try_lock() 的用法。
    // try_lock() 成功返回 true 并进入临界区，若锁已被占用则立即返回 false 不会自旋等待。
    if (spinlock.try_lock()) {
        kprintf_log(LogLevel::INFO, "[Step 4a] try_lock() succeeded: locked=%d, IF=%d\n",
                    spinlock.is_locked() ? 1 : 0, x86_64::interrupts_enabled() ? 1 : 0);
        shared_counter = shared_counter + 10;
        spinlock.unlock();
        kprintf_log(LogLevel::INFO, "[Step 4b] Released after try_lock(): locked=%d, IF=%d, shared_counter=%u\n",
                    spinlock.is_locked() ? 1 : 0, x86_64::interrupts_enabled() ? 1 : 0,
                    static_cast<unsigned>(shared_counter));
    }

    // 步骤 5：演示使用 RAII 守卫 SpinLockGuard 自动管理加解锁。
    // 进入作用域时构造 SpinLockGuard 自动调用 lock()；离开作用域时析构自动调用 unlock()。
    {
        kernel::sync::SpinLockGuard guard(spinlock);
        kprintf_log(LogLevel::INFO, "[Step 5a] Inside SpinLockGuard scope: locked=%d, IF=%d\n",
                    spinlock.is_locked() ? 1 : 0, x86_64::interrupts_enabled() ? 1 : 0);
        shared_counter = shared_counter + 100;
    }
    kprintf_log(LogLevel::INFO, "[Step 5b] Left SpinLockGuard scope: locked=%d, IF=%d, shared_counter=%u\n",
                spinlock.is_locked() ? 1 : 0, x86_64::interrupts_enabled() ? 1 : 0,
                static_cast<unsigned>(shared_counter));

    // 步骤 6：打印最终结果并停机结束演示。
    x86_64::disable_interrupts();
    kprintf_log(LogLevel::INFO, "SpinLock demo finished: shared_counter=%u\n",
                static_cast<unsigned>(shared_counter));
    x86_64::halt();
}

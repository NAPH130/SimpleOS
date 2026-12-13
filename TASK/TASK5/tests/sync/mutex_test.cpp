#include "../trap/test_boot.hpp"
#include <drivers/pic.hpp>
#include <mm/memory.hpp>
#include <sync/primitives.hpp>
#include <task/process.hpp>
#include <task/scheduler.hpp>

// 定义共享的阻塞式互斥锁与受保护的两个账户变量。
kernel::sync::Mutex mutex;
volatile int64_t account_a = 1000;
volatile int64_t account_b = 1000;

// ── 情况 1：无锁演示线程（故意在读-改-写之间让出 CPU，复现竞态丢更新） ──
void unlocked_a_to_b(void*) {
    for (int i = 0; i < 10; ++i) {
        const int64_t a = account_a;
        kprintf("  [no-lock A->B #%d] read A=%d, yield...\n", i + 1, static_cast<int>(a));
        task::yield(); // 读出旧值后未加锁即切换，另一线程的修改会被覆盖或读取到中间态
        account_a = a - 10;

        const int64_t b = account_b;
        task::yield();
        account_b = b + 10;
        kprintf("  [no-lock A->B #%d] wrote A=%d, B=%d\n",
                i + 1, static_cast<int>(account_a), static_cast<int>(account_b));
    }
}

void unlocked_b_to_a(void*) {
    for (int i = 0; i < 10; ++i) {
        const int64_t b = account_b;
        kprintf("  [no-lock B->A #%d] read B=%d, yield...\n", i + 1, static_cast<int>(b));
        task::yield();
        account_b = b - 5;

        const int64_t a = account_a;
        task::yield();
        account_a = a + 5;
        kprintf("  [no-lock B->A #%d] wrote A=%d, B=%d\n",
                i + 1, static_cast<int>(account_a), static_cast<int>(account_b));
    }
}

// ── 情况 2：有锁演示线程（使用 Mutex 保护临界区，确保结果准确守恒） ──
// 线程 1：演示使用 lock() 与 unlock() 保护双账户转账临界区。
void locked_a_to_b(void*) {
    for (int i = 0; i < 10; ++i) {
        // 步骤 A1：阻塞加锁。若锁正被其他线程持有，当前线程会进入等待队列并让出 CPU。
        mutex.lock();

        // 步骤 A2：安全读写共享变量（中间让权切换也不会被其他线程破坏中间状态）。
        const int64_t a = account_a;
        task::yield();
        account_a = a - 10;

        const int64_t b = account_b;
        task::yield();
        account_b = b + 10;
        kprintf("  [mutex   A->B #%d] A=%d, B=%d (sum=%d)\n",
                i + 1, static_cast<int>(account_a), static_cast<int>(account_b),
                static_cast<int>(account_a + account_b));

        // 步骤 A3：释放互斥锁，并直接唤醒等待队列中的下一个线程。
        mutex.unlock();
    }
}

// 线程 2：演示先用 try_lock() 非阻塞抢锁，失败后再用 lock() 阻塞加锁。
void locked_b_to_a(void*) {
    for (int i = 0; i < 10; ++i) {
        // 步骤 B1：先尝试非阻塞加锁；若抢锁失败，则回退为阻塞等待直到拿到锁。
        if (!mutex.try_lock()) {
            kprintf("  [mutex   B->A #%d] try_lock() busy -> block on lock()\n", i + 1);
            mutex.lock();
        } else {
            kprintf("  [mutex   B->A #%d] try_lock() succeeded\n", i + 1);
        }

        // 步骤 B2：修改共享账户，保证账户总额始终守恒。
        const int64_t b = account_b;
        task::yield();
        account_b = b - 5;

        const int64_t a = account_a;
        task::yield();
        account_a = a + 5;
        kprintf("  [mutex   B->A #%d] A=%d, B=%d (sum=%d)\n",
                i + 1, static_cast<int>(account_a), static_cast<int>(account_b),
                static_cast<int>(account_a + account_b));

        // 步骤 B3：只有持锁者本人调用 unlock() 才会释放锁。
        mutex.unlock();
    }
}

extern "C" [[noreturn]] void kernel_main() {
    // 步骤 1：初始化串口、中断屏蔽与物理内存（用于分配线程内核栈和 PCB）。
    initialize_trap_test();
    drivers::pic::init();
    require_trap_test(boot::initialize_physical_memory(), "Cannot initialize physical memory.");
    kprintf_log(LogLevel::INFO, "[Step 1] Console, IDT/PIC, and physical memory initialized.\n");

    task::SchedulerConfig config{};
    config.policy = task::Policy::round_robin;

    // 步骤 2：【无锁对比】初始化调度器并运行两个不加锁的转账线程。
    // 理论结果应为 account_a=950, account_b=1050，但无锁竞争会导致更新丢失、结果出错。
    account_a = 1000;
    account_b = 1000;
    task::initialize_scheduler(config);
    kprintf_log(LogLevel::INFO, "[Step 2] Running unlocked threads (initial A=1000, B=1000)...\n");

    task::Process* u1 = task::create_kernel_thread("nolock_ab", unlocked_a_to_b, nullptr);
    task::Process* u2 = task::create_kernel_thread("nolock_ba", unlocked_b_to_a, nullptr);
    task::enqueue_ready(*u1);
    task::enqueue_ready(*u2);
    task::run_scheduler();

    (void)task::destroy_process(u1);
    (void)task::destroy_process(u2);
    kprintf_log(LogLevel::INFO, "Mutex demo (no lock): account_a=%d account_b=%d (expected 950 1050)\n",
                static_cast<int>(account_a), static_cast<int>(account_b));

    // 步骤 3：【加锁演示】重置账户初值，重新初始化调度器并运行使用 Mutex 保护的两个线程。
    account_a = 1000;
    account_b = 1000;
    task::initialize_scheduler(config);
    kprintf_log(LogLevel::INFO, "[Step 3] Running Mutex-protected threads (reset A=1000, B=1000)...\n");

    task::Process* l1 = task::create_kernel_thread("lock_ab", locked_a_to_b, nullptr);
    task::Process* l2 = task::create_kernel_thread("lock_ba", locked_b_to_a, nullptr);
    task::enqueue_ready(*l1);
    task::enqueue_ready(*l2);

    // 步骤 4：启动调度器运行加锁线程，直到全部执行完毕并退出。
    task::run_scheduler();

    // 步骤 5：销毁已退出的线程控制块，打印加锁后的准确结果并停机。
    (void)task::destroy_process(l1);
    (void)task::destroy_process(l2);
    kprintf_log(LogLevel::INFO, "Mutex demo (with lock): account_a=%d account_b=%d\n",
                static_cast<int>(account_a), static_cast<int>(account_b));
    x86_64::halt();
}

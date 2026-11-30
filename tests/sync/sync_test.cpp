#include "../trap/test_boot.hpp"
#include <arch/x86_64/cpu.hpp>
#include <drivers/pit.hpp>
#include <mm/memory.hpp>
#include <sync/primitives.hpp>
#include <task/process.hpp>
#include <task/scheduler.hpp>

namespace {

constexpr size_t probe_count = 48;

void sample_free_frames(uintptr_t (&frames)[probe_count]) {
    for (auto& frame : frames) {
        require_trap_test(mm::allocate_frame(frame), "Cannot sample free frames.");
    }
    for (auto frame : frames) {
        require_trap_test(mm::free_frame(frame), "Cannot return sampled frame.");
    }
}

void verify_reclamation(const uintptr_t (&before)[probe_count]) {
    uintptr_t after[probe_count];
    sample_free_frames(after);
    for (size_t index = 0; index < probe_count; ++index) {
        require_trap_test(before[index] == after[index], "Sync tasks leaked a physical frame.");
    }
}

void verify_spinlock() {
    kernel::sync::SpinLock lock;
    x86_64::enable_interrupts();
    require_trap_test(x86_64::interrupts_enabled(), "Expected interrupts enabled before lock.");

    {
        kernel::sync::SpinLockGuard guard(lock);
        require_trap_test(lock.is_locked() && !x86_64::interrupts_enabled(),
                          "SpinLock did not acquire lock or disable interrupts.");
        require_trap_test(!lock.try_lock(), "SpinLock allowed recursive try_lock.");
    }

    require_trap_test(!lock.is_locked() && x86_64::interrupts_enabled(),
                      "SpinLock did not release lock or restore interrupts.");
    x86_64::disable_interrupts();
    kprintf_log(LogLevel::INFO, "SpinLock atomic and interrupt-save self-test passed.\n");
}

struct BankAccount {
    volatile int64_t balance = 0;
    kernel::sync::Semaphore* semaphore = nullptr;
};

struct BankJob {
    BankAccount* account = nullptr;
    int64_t delta = 0;
    int rounds = 0;
};

void bank_worker_unlocked(void* arg) {
    auto* job = static_cast<BankJob*>(arg);
    for (int round = 0; round < job->rounds; ++round) {
        // 经典“读-改-写”临界区：不加锁时切走会造成严重的存款丢失（竞态条件）。
        const int64_t local = job->account->balance;
        task::yield();
        job->account->balance = local + job->delta;
    }
}

void bank_worker_semaphore(void* arg) {
    auto* job = static_cast<BankJob*>(arg);
    for (int round = 0; round < job->rounds; ++round) {
        job->account->semaphore->wait(); // P 操作进入临界区
        const int64_t local = job->account->balance;
        // 持锁期间主动让权并承受 PIT 抢占，迫使其他并发任务触发真实阻塞与唤醒。
        task::yield();
        job->account->balance = local + job->delta;
        job->account->semaphore->signal(); // V 操作离开临界区并唤醒等待者
    }
}

void verify_bank_race_without_lock() {
    task::SchedulerConfig config{};
    config.policy = task::Policy::round_robin;
    config.rr_time_slice = 2;
    task::initialize_scheduler(config);

    BankAccount account{1000, nullptr};
    BankJob deposit_a{&account, 10, 60};
    BankJob deposit_b{&account, 10, 60};
    // 预期总余额应为 1000 + 60*10 + 60*10 = 2200；无锁重叠必然丢更新。
    task::Process* t1 = task::create_kernel_thread("bank_nolock_a", bank_worker_unlocked, &deposit_a);
    task::Process* t2 = task::create_kernel_thread("bank_nolock_b", bank_worker_unlocked, &deposit_b);
    require_trap_test(t1 != nullptr && t2 != nullptr, "Cannot create unlocked bank threads.");

    task::enqueue_ready(*t1);
    task::enqueue_ready(*t2);
    task::run_scheduler();

    require_trap_test(t1->state == task::ProcessState::exited && t2->state == task::ProcessState::exited,
                      "Unlocked bank threads did not exit cleanly.");
    require_trap_test(account.balance < 2200, "Unlocked bank simulation did not reproduce lost updates.");
    require_trap_test(task::destroy_process(t1) && task::destroy_process(t2),
                      "Cannot destroy unlocked bank threads.");
    kprintf_log(LogLevel::INFO, "Bank race condition reproduced without lock.\n");
}

void verify_bank_with_semaphore_pv() {
    task::SchedulerConfig config{};
    config.policy = task::Policy::mlfq;
    task::initialize_scheduler(config);

    kernel::sync::Semaphore bank_sem(1);
    BankAccount account{1000, &bank_sem};
    // 2 个存款任务（+800 × 2）与 2 个取款任务（-550 × 2），预期最终余额 = 1500。
    BankJob dep1{&account, 10, 80};
    BankJob dep2{&account, 10, 80};
    BankJob wdr1{&account, -10, 55};
    BankJob wdr2{&account, -10, 55};

    task::Process* threads[4] = {
        task::create_kernel_thread("bank_dep1", bank_worker_semaphore, &dep1),
        task::create_kernel_thread("bank_dep2", bank_worker_semaphore, &dep2),
        task::create_kernel_thread("bank_wdr1", bank_worker_semaphore, &wdr1),
        task::create_kernel_thread("bank_wdr2", bank_worker_semaphore, &wdr2),
    };
    for (auto* thread : threads) {
        require_trap_test(thread != nullptr, "Cannot create semaphore bank thread.");
        task::enqueue_ready(*thread);
    }

    task::run_scheduler();

    const auto stats = task::scheduler_stats();
    for (auto* thread : threads) {
        require_trap_test(thread->state == task::ProcessState::exited && thread->exit_status == 0,
                          "Semaphore bank thread failed.");
        require_trap_test(task::destroy_process(thread), "Cannot destroy semaphore bank thread.");
    }
    require_trap_test(account.balance == 1500, "Bank balance corrupted under Semaphore P/V.");
    require_trap_test(bank_sem.count() == 1 && bank_sem.wait_blocks() > 0
                      && bank_sem.signal_wakeups() > 0 && stats.blocks > 0 && stats.wakeups > 0,
                      "Semaphore P/V did not exercise real blocking and wakeup.");
    kprintf_log(LogLevel::INFO, "Bank P/V semaphore synchronization passed (balance=1500).\n");
}

struct TransferContext {
    kernel::sync::Mutex mutex{};
    volatile int64_t account_a = 1000;
    volatile int64_t account_b = 1000;
    volatile bool invariant_ok = true;
};

struct TransferJob {
    TransferContext* context = nullptr;
    int64_t a_to_b = 0;
    int rounds = 0;
};

void transfer_worker(void* arg) {
    auto* job = static_cast<TransferJob*>(arg);
    auto* ctx = job->context;
    for (int round = 0; round < job->rounds; ++round) {
        ctx->mutex.lock();
        const int64_t a = ctx->account_a;
        const int64_t b = ctx->account_b;
        ctx->account_a = a - job->a_to_b;
        // 在两笔账户扣款与入账之间故意让权，若无互斥锁保护，外部会读到总额不守恒的中间态。
        task::yield();
        ctx->account_b = b + job->a_to_b;
        ctx->mutex.unlock();
    }
}

void transfer_auditor(void* arg) {
    auto* ctx = static_cast<TransferContext*>(arg);
    for (int round = 0; round < 30; ++round) {
        // 故意尝试在非持锁状态下非法解锁，Mutex 必须忽略该操作以保护持锁者。
        ctx->mutex.unlock();
        ctx->mutex.lock();
        if (ctx->account_a + ctx->account_b != 2000) {
            ctx->invariant_ok = false;
        }
        ctx->mutex.unlock();
        task::yield();
    }
}

void verify_mutex_transfers() {
    task::SchedulerConfig config{};
    config.policy = task::Policy::round_robin;
    config.rr_time_slice = 2;
    task::initialize_scheduler(config);

    TransferContext ctx{};
    TransferJob job1{&ctx, 10, 40};  // A -> B 共 400
    TransferJob job2{&ctx, -5, 40};  // B -> A 共 200
    task::Process* t1 = task::create_kernel_thread("xfer_ab", transfer_worker, &job1);
    task::Process* t2 = task::create_kernel_thread("xfer_ba", transfer_worker, &job2);
    task::Process* t3 = task::create_kernel_thread("xfer_audit", transfer_auditor, &ctx);
    require_trap_test(t1 != nullptr && t2 != nullptr && t3 != nullptr,
                      "Cannot create mutex transfer threads.");

    task::enqueue_ready(*t1);
    task::enqueue_ready(*t2);
    task::enqueue_ready(*t3);
    task::run_scheduler();

    require_trap_test(t1->state == task::ProcessState::exited && t2->state == task::ProcessState::exited
                      && t3->state == task::ProcessState::exited,
                      "Mutex transfer threads did not finish.");
    require_trap_test(ctx.invariant_ok && ctx.account_a == 800 && ctx.account_b == 1200
                      && !ctx.mutex.is_locked() && ctx.mutex.owner() == nullptr
                      && ctx.mutex.contention_blocks() > 0,
                      "Mutex transfer invariant or ownership check failed.");
    require_trap_test(task::destroy_process(t1) && task::destroy_process(t2)
                      && task::destroy_process(t3),
                      "Cannot destroy mutex transfer threads.");
    kprintf_log(LogLevel::INFO, "Mutex ownership and bank transfer invariant passed.\n");
}

struct LedgerQueue {
    static constexpr size_t capacity = 4;
    int64_t slots[capacity]{};
    size_t head = 0;
    size_t tail = 0;
    kernel::sync::Semaphore empty_slots{capacity};
    kernel::sync::Semaphore filled_slots{0};
    kernel::sync::Mutex buffer_mutex{};
    kernel::sync::SpinLock stats_lock{};
    int64_t consumed_count = 0;
    int64_t consumed_sum = 0;
};

void ledger_producer(void* arg) {
    auto* queue = static_cast<LedgerQueue*>(arg);
    for (int64_t item = 1; item <= 30; ++item) {
        queue->empty_slots.wait();
        queue->buffer_mutex.lock();
        queue->slots[queue->tail] = item;
        queue->tail = (queue->tail + 1) % LedgerQueue::capacity;
        queue->buffer_mutex.unlock();
        queue->filled_slots.signal();
    }
}

void ledger_consumer(void* arg) {
    auto* queue = static_cast<LedgerQueue*>(arg);
    for (int round = 0; round < 30; ++round) {
        queue->filled_slots.wait();
        queue->buffer_mutex.lock();
        const int64_t value = queue->slots[queue->head];
        queue->head = (queue->head + 1) % LedgerQueue::capacity;
        queue->buffer_mutex.unlock();
        queue->empty_slots.signal();

        {
            kernel::sync::SpinLockGuard guard(queue->stats_lock);
            ++queue->consumed_count;
            queue->consumed_sum += value;
        }
        task::yield();
    }
}

void verify_counting_semaphore_ledger() {
    task::SchedulerConfig config{};
    config.policy = task::Policy::round_robin;
    config.rr_time_slice = 2;
    task::initialize_scheduler(config);

    LedgerQueue queue{};
    task::Process* p1 = task::create_kernel_thread("prod_1", ledger_producer, &queue);
    task::Process* p2 = task::create_kernel_thread("prod_2", ledger_producer, &queue);
    task::Process* c1 = task::create_kernel_thread("cons_1", ledger_consumer, &queue);
    task::Process* c2 = task::create_kernel_thread("cons_2", ledger_consumer, &queue);
    require_trap_test(p1 != nullptr && p2 != nullptr && c1 != nullptr && c2 != nullptr,
                      "Cannot create producer-consumer threads.");

    task::enqueue_ready(*c1);
    task::enqueue_ready(*p1);
    task::enqueue_ready(*p2);
    task::enqueue_ready(*c2);
    task::run_scheduler();

    require_trap_test(p1->state == task::ProcessState::exited && p2->state == task::ProcessState::exited
                      && c1->state == task::ProcessState::exited && c2->state == task::ProcessState::exited,
                      "Producer-consumer threads did not finish.");
    // 2 个生产者各自写入 1..30（每组和 465），总计 60 条记录，总和 930。
    require_trap_test(queue.consumed_count == 60 && queue.consumed_sum == 930
                      && queue.empty_slots.count() == LedgerQueue::capacity
                      && queue.filled_slots.count() == 0
                      && queue.empty_slots.wait_blocks() > 0
                      && queue.filled_slots.wait_blocks() > 0,
                      "Counting semaphore producer-consumer verification failed.");
    require_trap_test(task::destroy_process(p1) && task::destroy_process(p2)
                      && task::destroy_process(c1) && task::destroy_process(c2),
                      "Cannot destroy producer-consumer threads.");
    kprintf_log(LogLevel::INFO, "Counting semaphore producer-consumer passed.\n");
}

}

extern "C" [[noreturn]] void kernel_main() {
    initialize_trap_test();
    require_trap_test(boot::initialize_physical_memory(), "Cannot initialize physical memory.");
    require_trap_test(drivers::pit::init(100), "Cannot initialize PIT at 100 Hz.");

    uintptr_t before[probe_count];
    sample_free_frames(before);

    verify_spinlock();
    verify_bank_race_without_lock();
    verify_bank_with_semaphore_pv();
    verify_mutex_transfers();
    verify_counting_semaphore_ledger();

    verify_reclamation(before);
    kprintf_log(LogLevel::INFO, "Synchronization self-test frame reclamation passed.\n");
    x86_64::halt();
}

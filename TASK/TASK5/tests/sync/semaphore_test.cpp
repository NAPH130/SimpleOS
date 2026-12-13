#include "../trap/test_boot.hpp"
#include <drivers/pic.hpp>
#include <mm/memory.hpp>
#include <sync/primitives.hpp>
#include <task/process.hpp>
#include <task/scheduler.hpp>

constexpr int max_spots = 2; // 停车场总车位数
constexpr int car_count = 4; // 模拟同时来停车的 4 辆车

struct ParkingLot {
    kernel::sync::Semaphore spots{max_spots}; // 计数信号量：可用空车位数（初始为 2）
    int parked_now = 0;                       // 当前场内停放车辆数
    int peak_parked = 0;                      // 记录出现过的最高同时在场车辆数
};

struct CarRequest {
    ParkingLot* lot = nullptr;
    int car_id = 0;
};

// ── 情况 1：无信号量限流（4 辆车直接开入，导致停车场超载爆满） ──
void car_without_limit(void* arg) {
    auto* req = static_cast<CarRequest*>(arg);
    ParkingLot* lot = req->lot;

    ++lot->parked_now;
    if (lot->parked_now > lot->peak_parked) {
        lot->peak_parked = lot->parked_now;
    }
    kprintf("  [no-limit Car #%d] entered! parked=%d/%d\n",
            req->car_id, lot->parked_now, max_spots);

    // 模拟停车一段时间（让出 CPU 给其他车辆线程执行）。
    task::yield();

    --lot->parked_now;
    kprintf("  [no-limit Car #%d] left!    parked=%d/%d\n",
            req->car_id, lot->parked_now, max_spots);
}

// ── 情况 2：使用计数信号量限流（同时最多 2 辆车在场，多余车辆阻塞排队） ──
void car_with_semaphore(void* arg) {
    auto* req = static_cast<CarRequest*>(arg);
    ParkingLot* lot = req->lot;

    // 步骤 A：P 操作申请 1 个车位（先用 try_wait 检查是否满位；若满则阻塞等待 signal 唤醒）。
    if (!lot->spots.try_wait()) {
        kprintf("  [sem      Car #%d] lot full (0 free), waiting...\n", req->car_id);
        lot->spots.wait();
        kprintf("  [sem      Car #%d] got woken up!\n", req->car_id);
    }

    // 步骤 B：拿到车位进场停车，更新在场计数与峰值。
    ++lot->parked_now;
    if (lot->parked_now > lot->peak_parked) {
        lot->peak_parked = lot->parked_now;
    }
    kprintf("  [sem      Car #%d] entered! parked=%d/%d (free_spots=%u)\n",
            req->car_id, lot->parked_now, max_spots, lot->spots.count());

    // 模拟停车占用车位，主动让权给其他车辆运行。
    task::yield();

    // 步骤 C：离开停车场并执行 V 操作归还 1 个车位（若有排队车辆则直接唤醒队首）。
    --lot->parked_now;
    kprintf("  [sem      Car #%d] leaving, signal()... parked=%d/%d\n",
            req->car_id, lot->parked_now, max_spots);
    lot->spots.signal();
}

extern "C" [[noreturn]] void kernel_main() {
    // 步骤 1：初始化串口、中断表与物理内存，为内核线程调度准备环境。
    initialize_trap_test();
    drivers::pic::init();
    require_trap_test(boot::initialize_physical_memory(), "Cannot initialize physical memory.");
    kprintf_log(LogLevel::INFO, "[Step 1] Console, IDT/PIC, and physical memory initialized.\n");

    // 步骤 2：在主方法中创建停车场对象（含 2 车位信号量），并顺带演示一次 try_wait/signal。
    ParkingLot lot{};
    CarRequest requests[car_count]{};
    for (int i = 0; i < car_count; ++i) {
        requests[i] = CarRequest{&lot, i + 1};
    }

    if (lot.spots.try_wait()) {
        kprintf_log(LogLevel::INFO, "[Step 2] try_wait() took 1 spot (free=%u), now signal() back.\n",
                    lot.spots.count());
        lot.spots.signal();
    }

    task::SchedulerConfig config{};
    config.policy = task::Policy::round_robin;
    const char* car_names[car_count] = {"car1", "car2", "car3", "car4"};
    task::Process* cars[car_count]{};

    // 步骤 3：【无信号量对比】创建 4 个不检查车位配额的车辆线程同时运行，观察超载现象。
    lot.parked_now = 0;
    lot.peak_parked = 0;
    task::initialize_scheduler(config);
    kprintf_log(LogLevel::INFO, "[Step 3] Running 4 cars WITHOUT semaphore (capacity=%d)...\n", max_spots);

    for (int i = 0; i < car_count; ++i) {
        cars[i] = task::create_kernel_thread(car_names[i], car_without_limit, &requests[i]);
        task::enqueue_ready(*cars[i]);
    }
    task::run_scheduler();
    for (int i = 0; i < car_count; ++i) {
        (void)task::destroy_process(cars[i]);
    }
    kprintf_log(LogLevel::INFO, "Semaphore demo (no limit): peak_parked=%d/%d (overflowed!)\n",
                lot.peak_parked, max_spots);

    // 步骤 4：【计数信号量限流】重置统计数据，重新调度 4 辆车运行，验证峰值严格不超过 2。
    lot.parked_now = 0;
    lot.peak_parked = 0;
    task::initialize_scheduler(config);
    kprintf_log(LogLevel::INFO, "[Step 4] Running 4 cars WITH semaphore (capacity=%d)...\n", max_spots);

    for (int i = 0; i < car_count; ++i) {
        cars[i] = task::create_kernel_thread(car_names[i], car_with_semaphore, &requests[i]);
        task::enqueue_ready(*cars[i]);
    }
    task::run_scheduler();
    for (int i = 0; i < car_count; ++i) {
        (void)task::destroy_process(cars[i]);
    }

    // 步骤 5：打印限流后的峰值、剩余空位数、阻塞次数与唤醒次数，并停机结束。
    kprintf_log(LogLevel::INFO,
                "Semaphore demo (with semaphore): peak_parked=%d/%d, free_spots=%u, blocks=%u, wakeups=%u\n",
                lot.peak_parked, max_spots, lot.spots.count(),
                static_cast<unsigned>(lot.spots.wait_blocks()),
                static_cast<unsigned>(lot.spots.signal_wakeups()));
    x86_64::halt();
}

#include "../trap/test_boot.hpp"
#include <arch/x86_64/cpu.hpp>
#include <drivers/pic.hpp>
#include <drivers/pit.hpp>

extern "C" [[noreturn]] void kernel_main() {
    initialize_trap_test();
    require_trap_test(drivers::pit::init(100), "Cannot initialize PIT at 100 Hz.");
    require_trap_test(drivers::pic::is_initialized() && drivers::pit::is_initialized()
                      && drivers::pit::frequency_hz() == 100,
                      "PIC or PIT state was not recorded.");

    // 开启可屏蔽中断并等待 10 次周期时钟中断，验证 IRQ 入口、EOI 与普通内核代码恢复。
    x86_64::enable_interrupts();
    while (drivers::pit::ticks() < 10) {
        x86_64::halt_once();
    }
    x86_64::disable_interrupts();

    require_trap_test(drivers::pit::ticks() >= 10, "PIT ticks did not advance.");
    kprintf_log(LogLevel::INFO, "PIT periodic timer self-test passed.\n");
    x86_64::halt();
}

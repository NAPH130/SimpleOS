#include <arch/x86_64/cpu.hpp>
#include <drivers/pic.hpp>
#include <drivers/pit.hpp>
#include <task/scheduler.hpp>

namespace drivers::pit {
namespace {

constexpr uint16_t channel0_data = 0x40;
constexpr uint16_t command_port = 0x43;
// 通道 0、低字节后高字节访问、模式 3（方波发生器）、二进制计数。
constexpr uint8_t channel0_square_wave = 0x36;

volatile uint64_t tick_count = 0;
uint32_t configured_frequency = 0;
bool initialized = false;

}

bool init(uint32_t frequency_hz) {
    if (frequency_hz == 0) {
        return false;
    }
    const uint32_t divisor = base_frequency_hz / frequency_hz;
    if (divisor == 0 || divisor > 0xffffu) {
        return false;
    }

    if (!pic::is_initialized()) {
        pic::init();
    }

    tick_count = 0;
    configured_frequency = frequency_hz;
    x86_64::out8(command_port, channel0_square_wave);
    x86_64::out8(channel0_data, static_cast<uint8_t>(divisor & 0xffu));
    x86_64::out8(channel0_data, static_cast<uint8_t>((divisor >> 8) & 0xffu));
    initialized = true;
    pic::unmask(0);
    return true;
}

void on_irq() {
    tick_count = tick_count + 1;
    task::on_timer_tick();
}

uint64_t ticks() {
    return tick_count;
}

uint32_t frequency_hz() {
    return configured_frequency;
}

bool is_initialized() {
    return initialized;
}

}

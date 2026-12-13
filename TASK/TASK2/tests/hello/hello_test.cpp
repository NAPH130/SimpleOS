#include <arch/x86_64/cpu.hpp>
#include <boot/boot.hpp>
#include <drivers/serial.hpp>
#include <kernel/console.hpp>

// Stage 1 / Stage 2 引导装载本镜像后，经 src/boot/entry.S 清零 .bss 并跳转到此入口函数。
extern "C" [[noreturn]] void kernel_main() {
    // 步骤 1：初始化 COM1 串口控制器（38400 8N1），准备向控制台输出字符。
    serial::init();

    // 步骤 2：校验 Stage 2 传入的 BootInfo 交接结构，确认引导环境正常。
    if (!boot::boot_protocol_valid()) {
        kprintf_log(LogLevel::ERROR, "Invalid SimpleOS BootInfo handoff.\n");
        x86_64::halt();
    }

    // 步骤 3：向串口控制台打印 Hello World。
    kprintf("Hello World\n");

    // 步骤 4：最小样例执行完成，停机等待。
    x86_64::halt();
}

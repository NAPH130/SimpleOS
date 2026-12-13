#include <arch/x86_64/cpu.hpp>
#include <arch/x86_64/trap.hpp>
#include <boot/boot.hpp>
#include <drivers/pit.hpp>
#include <drivers/serial.hpp>
#include <kernel/console.hpp>
#include <stdint.h>

extern "C" {
extern char __text_start[];
extern char __text_end[];
extern char __rodata_start[];
extern char __rodata_end[];
extern char __data_start[];
extern char __data_end[];
extern char __bss_start[];
extern char __bss_end[];
}

namespace {

constexpr char startup_banner[] = R"( ____  _                 _       ___  ____
/ ___|(_)_ __ ___  _ __ | | ___ / _ \/ ___|
\___ \| | '_ ` _ \| '_ \| |/ _ \ | | \___ \
 ___) | | | | | | | |_) | |  __/ |_| |___) |
|____/|_|_| |_| |_| .__/|_|\___|\___/|____/
                  |_|

)";

uint64_t total_usable_bytes(const SimpleosBootInfo& info) {
    uint64_t total = 0;
    for (uint32_t i = 0; i < info.memory_region_count; ++i) {
        if (info.memory_regions[i].type == SIMPLEOS_MEM_USABLE) {
            total += info.memory_regions[i].length;
        }
    }
    return total;
}

}

// 自研 Stage 2 Bootloader 经 src/boot/entry.S 清零 .bss 并拆除低半区临时映射后跳入此函数。
extern "C" [[noreturn]] void kernel_main() {
    serial::init();
    serial::write(startup_banner);
    kprintf_log(LogLevel::INFO, "COM1 serial console initialized (38400 8N1).\n");

    const SimpleosBootInfo* info = boot::boot_info();
    if (info == nullptr) {
        kprintf_log(LogLevel::ERROR, "Invalid SimpleOS BootInfo handoff.\n");
        x86_64::halt();
    }

    kprintf_log(LogLevel::INFO, "SimpleOS bootloader handoff accepted (version=%u).\n",
                static_cast<unsigned>(info->version));

    // 输出 linker.ld 定义的内核 ELF64 高半区各段边界。
    kprintf("Kernel sections:\n");
    kprintf("  .text   [%p, %p)\n",
            static_cast<void*>(__text_start), static_cast<void*>(__text_end));
    kprintf("  .rodata [%p, %p)\n",
            static_cast<void*>(__rodata_start), static_cast<void*>(__rodata_end));
    kprintf("  .data   [%p, %p)\n",
            static_cast<void*>(__data_start), static_cast<void*>(__data_end));
    kprintf("  .bss    [%p, %p)\n",
            static_cast<void*>(__bss_start), static_cast<void*>(__bss_end));

    const uint64_t usable_mib = total_usable_bytes(*info) / (1024ull * 1024ull);
    kprintf("Boot environment:\n");
    kprintf("  PML4 phys   = %p\n", reinterpret_cast<void*>(static_cast<uintptr_t>(info->pml4_phys)));
    kprintf("  HHDM offset = %p\n", reinterpret_cast<void*>(static_cast<uintptr_t>(info->hhdm_offset)));
    kprintf("  Stack top   = %p\n", reinterpret_cast<void*>(static_cast<uintptr_t>(info->kernel_stack_top)));
    kprintf("  E820 usable = %u region(s), %u MiB\n",
            static_cast<unsigned>(info->memory_region_count),
            static_cast<unsigned>(usable_mib));

    // 安装高半区正式 GDT/TSS 与 IDT，并通过 int3 验证软件断点异常与 iretq 返回路径。
    x86_64::initialize_traps();
    const uint64_t before_bp = x86_64::breakpoint_count();
    asm volatile("int3" ::: "memory");
    if (x86_64::breakpoint_count() != before_bp + 1) {
        kprintf_log(LogLevel::ERROR, "GDT/TSS/IDT #BP self-test failed.\n");
        x86_64::halt();
    }
    kprintf_log(LogLevel::INFO, "[OK] GDT/TSS/IDT loaded and #BP (int3) self-test passed.\n");

    // 初始化 8259A PIC 与 100 Hz 8254 PIT 周期定时器，开中断等待 5 次真实 IRQ 0 滴答。
    if (!drivers::pit::init(100)) {
        kprintf_log(LogLevel::ERROR, "PIC/PIT timer initialization failed.\n");
        x86_64::halt();
    }
    x86_64::enable_interrupts();
    while (drivers::pit::ticks() < 5) {
        x86_64::halt_once();
    }
    x86_64::disable_interrupts();
    kprintf_log(LogLevel::INFO, "[OK] PIC/PIT (100 Hz) hardware IRQ 0 self-test passed (ticks=%u).\n",
                static_cast<unsigned>(drivers::pit::ticks()));

    kprintf_log(LogLevel::INFO, "kprintf check: str=%s, dec=%d, hex=0x%x, pct=100%%\n",
                "ok", -42, 0x2026u);
    kprintf_log(LogLevel::INFO, "Minimal kernel ready. Halting CPU.\n");

    x86_64::halt();
}

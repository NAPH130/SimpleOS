#include <arch/x86_64/cpu.hpp>
#include <boot/boot.hpp>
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

    kprintf_log(LogLevel::INFO, "kprintf check: str=%s, dec=%d, hex=0x%x, pct=100%%\n",
                "ok", -42, 0x2026u);
    kprintf_log(LogLevel::INFO, "Minimal kernel ready. Halting CPU.\n");

    x86_64::halt();
}

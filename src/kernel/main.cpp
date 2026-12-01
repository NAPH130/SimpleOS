#include <arch/x86_64/cpu.hpp>
#include <arch/x86_64/trap.hpp>
#include <boot/limine.hpp>
#include <drivers/ata.hpp>
#include <drivers/keyboard.hpp>
#include <drivers/mouse.hpp>
#include <drivers/pit.hpp>
#include <drivers/serial.hpp>
#include <fs/fat32.hpp>
#include <gui/desktop.hpp>
#include <kernel/console.hpp>
#include <kernel/shell.hpp>
#include <mm/memory.hpp>
#include <task/scheduler.hpp>

namespace {

constexpr char startup_banner[] = R"( ____  _                 _       ___  ____
/ ___|(_)_ __ ___  _ __ | | ___ / _ \/ ___|
\___ \| | '_ ` _ \| '_ \| |/ _ \ | | \___ \
 ___) | | | | | | | |_) | |  __/ |_| |___) |
|____/|_|_| |_| |_| .__/|_|\___|\___/|____/
                  |_|

)";

bool run_memory_post() {
    uintptr_t frame = 0;
    if (!mm::allocate_frame(frame) || !mm::free_frame(frame)) {
        return false;
    }
    void* probe = mm::kmalloc(64);
    if (probe == nullptr) {
        return false;
    }
    mm::kfree(probe);
    return true;
}

}

// Limine 根据 ELF 入口地址进入此函数，C 链接避免 C++ 名字改编。
extern "C" [[noreturn]] void kernel_main() {
    serial::init();

    // 若 Limine 提供了线性帧缓冲，启用 GUI 桌面并将控制台输出双路镜像至图形终端。
    boot::FramebufferInfo fb{};
    const bool has_gui = boot::get_framebuffer(fb) && gui::desktop::init(fb);
    if (has_gui) {
        serial::set_mirror_sink(gui::desktop::terminal_put_char);
    }

    serial::write(startup_banner);
    kprintf_log(LogLevel::INFO, "Starting SimpleOS boot self-test...\n");

    if (!boot::limine_base_revision_supported()) {
        kprintf_log(LogLevel::ERROR, "Unsupported Limine base revision.\n");
        x86_64::halt();
    }
    if (has_gui) {
        kprintf_log(LogLevel::INFO, "[OK] Limine protocol accepted (GUI %ux%u@%ubpp).\n",
                    static_cast<unsigned>(fb.width), static_cast<unsigned>(fb.height), fb.bpp);
    } else {
        kprintf_log(LogLevel::INFO, "[OK] Limine protocol accepted (serial console mode).\n");
    }

    // 静默验证 GDT/TSS/IDT 与 #BP 异常返回路径，不在开机日志打印 DEBUG 信息。
    x86_64::initialize_traps();
    const uint64_t before_bp = x86_64::breakpoint_count();
    asm volatile("int3" ::: "memory");
    if (x86_64::breakpoint_count() != before_bp + 1) {
        kprintf_log(LogLevel::ERROR, "Trap/IDT self-test failed.\n");
        x86_64::halt();
    }
    kprintf_log(LogLevel::INFO, "[OK] GDT/TSS/IDT and trap self-test passed.\n");

    if (!boot::initialize_physical_memory() || !run_memory_post()) {
        kprintf_log(LogLevel::ERROR, "Physical memory and kernel heap self-test failed.\n");
        x86_64::halt();
    }
    const auto mem = mm::memory_stats();
    kprintf_log(LogLevel::INFO, "[OK] Physical memory (%u MiB, %u frames) and kernel heap ready.\n",
                static_cast<unsigned>((mem.total_frames * 4) / 1024),
                static_cast<unsigned>(mem.total_frames));

    task::SchedulerConfig sched_cfg{};
    sched_cfg.policy = task::Policy::mlfq;
    task::initialize_scheduler(sched_cfg);
    if (!drivers::pit::init(100)) {
        kprintf_log(LogLevel::ERROR, "PIT timer initialization failed.\n");
        x86_64::halt();
    }
    drivers::keyboard::init();
    bool has_mouse = false;
    if (has_gui) {
        has_mouse = drivers::mouse::init(static_cast<uint32_t>(fb.width),
                                         static_cast<uint32_t>(fb.height));
        if (has_mouse) {
            gui::desktop::enable_mouse_cursor(drivers::mouse::cursor_x(),
                                              drivers::mouse::cursor_y());
        }
    }
    kprintf_log(LogLevel::INFO, "[OK] PIC, PIT (100 Hz), PS/2 keyboard%s and MLFQ scheduler ready.\n",
                has_mouse ? "/mouse" : "");

    if (drivers::ata::init() && fs::fat32::mount()) {
        const auto& vol = fs::fat32::volume_info();
        kprintf_log(LogLevel::INFO, "[OK] ATA disk and FAT32 volume '%s' mounted.\n",
                    vol.volume_label);
    } else {
        kprintf_log(LogLevel::WARN, "No ATA FAT32 disk detected; storage commands unavailable.\n");
    }

    gui::desktop::refresh_status();
    kprintf_log(LogLevel::INFO, "Boot self-test complete. Type 'help' for standard commands.\n");
    kernel::shell::run();
}

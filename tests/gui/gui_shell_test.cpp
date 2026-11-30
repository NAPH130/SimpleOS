#include "../trap/test_boot.hpp"
#include <arch/x86_64/cpu.hpp>
#include <boot/limine.hpp>
#include <drivers/ata.hpp>
#include <drivers/keyboard.hpp>
#include <drivers/pit.hpp>
#include <drivers/serial.hpp>
#include <fs/fat32.hpp>
#include <gui/desktop.hpp>
#include <kernel/shell.hpp>
#include <mm/memory.hpp>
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
        require_trap_test(before[index] == after[index], "GUI shell commands leaked a physical frame.");
    }
}

}

extern "C" [[noreturn]] void kernel_main() {
    initialize_trap_test();
    require_trap_test(boot::initialize_physical_memory(), "Cannot initialize physical memory.");
    require_trap_test(drivers::pit::init(100), "Cannot initialize PIT.");
    drivers::keyboard::init();
    require_trap_test(drivers::ata::init() && fs::fat32::mount(),
                      "Cannot initialize ATA/FAT32 for GUI shell test.");

    boot::FramebufferInfo fb{};
    require_trap_test(boot::get_framebuffer(fb) && gui::desktop::init(fb) && gui::desktop::is_active(),
                      "Limine linear framebuffer / GUI desktop initialization failed.");
    serial::set_mirror_sink(gui::desktop::terminal_put_char);
    kernel::shell::init();

    uintptr_t before[probe_count];
    sample_free_frames(before);

    x86_64::enable_interrupts();
    const char* commands[] = {
        "uname -a",
        "free",
        "df",
        "pwd",
        "ls",
        "cd /DOCS",
        "pwd",
        "cat NOTE.TXT",
        "cd /BIN",
        "stat HELLO.ELF",
        "readelf HELLO.ELF",
        "exec HELLO.ELF",
        "ps",
        "uptime",
    };
    for (const char* cmd : commands) {
        require_trap_test(kernel::shell::execute_line(cmd), "Unexpected halt during GUI shell test.");
    }
    x86_64::disable_interrupts();

    verify_reclamation(before);
    kprintf_log(LogLevel::INFO, "GUI desktop and standard shell self-test passed.\n");
    x86_64::halt();
}

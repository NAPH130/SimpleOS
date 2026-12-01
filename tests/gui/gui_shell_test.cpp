#include "../trap/test_boot.hpp"
#include <arch/x86_64/cpu.hpp>
#include <boot/limine.hpp>
#include <drivers/ata.hpp>
#include <drivers/keyboard.hpp>
#include <drivers/pit.hpp>
#include <drivers/serial.hpp>
#include <fs/fat32.hpp>
#include <fs/vfs.hpp>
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

bool bytes_equal(const char* a, const char* b, size_t n) {
    for (size_t i = 0; i < n; ++i) {
        if (a[i] != b[i]) {
            return false;
        }
    }
    return true;
}

void send_fm_keys(const char* keys) {
    while (*keys != '\0') {
        gui::desktop::handle_file_manager_key(*keys++);
    }
}

void verify_gui_file_manager_ops() {
    require_trap_test(kernel::shell::change_dir("/"), "Cannot reset cwd to root.");
    gui::desktop::set_focus(gui::desktop::Focus::files);
    require_trap_test(gui::desktop::current_focus() == gui::desktop::Focus::files,
                      "Cannot focus GUI file manager.");

    // 1. 模拟按下 N 输入 GUI.TXT 回车，在 FAT32 根目录创建新文件。
    send_fm_keys("nGUI.TXT\n");
    fs::fat32::EntryInfo info{};
    require_trap_test(fs::fat32::lookup("/GUI.TXT", info) && !info.is_directory && info.file_size == 0,
                      "GUI file manager did not create /GUI.TXT on FAT32.");

    // 2. 模拟按下 E 编辑刚选中的 /GUI.TXT 并回车保存，核对真实写回 ATA 磁盘。
    send_fm_keys("ehello from gui editor\n");
    char buf[64]{};
    size_t got = 0;
    constexpr char expected[] = "hello from gui editor\n";
    require_trap_test(fs::read_file("/GUI.TXT", 0, buf, sizeof(buf), got)
                      && got == sizeof(expected) - 1
                      && bytes_equal(buf, expected, got),
                      "GUI text editor did not persist content to FAT32.");

    // 3. 模拟按下 M 输入 SUB 回车创建子目录，再按 Enter 进入、Backspace 返回。
    send_fm_keys("mSUB\n");
    require_trap_test(fs::fat32::lookup("/SUB", info) && info.is_directory,
                      "GUI file manager did not create /SUB directory.");
    gui::desktop::handle_file_manager_key('\n');
    require_trap_test(bytes_equal(kernel::shell::current_dir(), "/SUB", 5),
                      "GUI Enter did not open selected directory.");
    gui::desktop::handle_file_manager_key('\b');
    require_trap_test(bytes_equal(kernel::shell::current_dir(), "/", 2),
                      "GUI Backspace did not return to parent directory.");

    // 4. 在 GUI 选回并删除 /SUB 与 /GUI.TXT（演示删除交互）。
    require_trap_test(fs::fat32::remove("/SUB"), "Cannot remove /SUB.");
    gui::desktop::refresh_files();
    require_trap_test(fs::fat32::remove("/GUI.TXT"), "Cannot remove /GUI.TXT.");
    gui::desktop::refresh_files();
    require_trap_test(!fs::fat32::lookup("/SUB", info) && !fs::fat32::lookup("/GUI.TXT", info),
                      "Deleted GUI test entries still exist.");

    gui::desktop::set_focus(gui::desktop::Focus::shell);
    kprintf_log(LogLevel::INFO, "GUI file manager create, edit, open, and delete passed.\n");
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
        "mkdir WORK",
        "touch /WORK/A.TXT",
        "echo written by shell > /WORK/A.TXT",
        "cat /WORK/A.TXT",
        "rm /WORK/A.TXT",
        "rm /WORK",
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

    verify_gui_file_manager_ops();
    x86_64::disable_interrupts();

    verify_reclamation(before);
    kprintf_log(LogLevel::INFO, "GUI desktop and standard shell self-test passed.\n");
    x86_64::halt();
}

#include "../trap/test_boot.hpp"
#include <arch/x86_64/cpu.hpp>
#include <boot/boot.hpp>
#include <drivers/ata.hpp>
#include <drivers/keyboard.hpp>
#include <drivers/mouse.hpp>
#include <drivers/pit.hpp>
#include <drivers/serial.hpp>
#include <fs/fat32.hpp>
#include <fs/vfs.hpp>
#include <gui/desktop.hpp>
#include <kernel/shell.hpp>
#include <kernel/syscall.hpp>
#include <loader/elf.hpp>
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

void send_gui_keys(const char* keys) {
    while (*keys != '\0') {
        gui::desktop::handle_gui_key(*keys++);
    }
}

void click_at(int32_t x, int32_t y) {
    drivers::mouse::MouseEvent down{};
    down.x = x;
    down.y = y;
    down.left_down = true;
    down.left_pressed = true;
    gui::desktop::handle_mouse_event(down);
    require_trap_test(gui::desktop::mouse_x() == x && gui::desktop::mouse_y() == y,
                      "GUI software cursor did not track mouse coordinates.");

    drivers::mouse::MouseEvent up{};
    up.x = x;
    up.y = y;
    up.left_released = true;
    gui::desktop::handle_mouse_event(up);
}

void click_control(gui::desktop::Control ctrl, const char* err_msg) {
    int32_t x = 0;
    int32_t y = 0;
    require_trap_test(gui::desktop::control_center(ctrl, x, y), err_msg);
    click_at(x, y);
}

void verify_gui_mouse_ops() {
    require_trap_test(kernel::shell::change_dir("/"), "Cannot reset cwd to root for mouse test.");
    gui::desktop::set_focus(gui::desktop::Focus::shell);

    // 1. 点击顶部焦点徽章在 Shell 与文件管理器之间切换焦点。
    click_control(gui::desktop::Control::focus_pill, "Focus pill rect missing.");
    require_trap_test(gui::desktop::current_focus() == gui::desktop::Focus::files,
                      "Clicking focus pill did not focus file manager.");
    click_control(gui::desktop::Control::focus_pill, "Focus pill rect missing.");
    require_trap_test(gui::desktop::current_focus() == gui::desktop::Focus::shell,
                      "Clicking focus pill did not return focus to shell.");

    // 2. 点击 [+File] 按钮创建 /M.TXT，再点击 [Open] 按钮在仿浏览器标签栏打开。
    click_control(gui::desktop::Control::fm_new_file, "File manager +File button missing.");
    send_gui_keys("M.TXT\n");
    fs::fat32::EntryInfo info{};
    require_trap_test(fs::fat32::lookup("/M.TXT", info) && !info.is_directory,
                      "Clicking +File did not create /M.TXT.");

    click_control(gui::desktop::Control::fm_open, "File manager Open button missing.");
    require_trap_test(gui::desktop::tab_count() == 3 && gui::desktop::active_tab_index() == 2
                      && gui::desktop::current_focus() == gui::desktop::Focus::file_tab,
                      "Clicking Open did not open /M.TXT in tab 2.");

    // 3. 点击文件标签页 [Edit] 输入内容并点击 [Save] 按钮持久化到 FAT32。
    click_control(gui::desktop::Control::tab_edit, "File tab Edit button missing.");
    send_gui_keys("mouse click save");
    click_control(gui::desktop::Control::tab_save, "File tab Save button missing.");
    char buf[64]{};
    size_t got = 0;
    constexpr char expected[] = "mouse click save\n";
    require_trap_test(fs::read_file("/M.TXT", 0, buf, sizeof(buf), got)
                      && got == sizeof(expected) - 1
                      && bytes_equal(buf, expected, got),
                      "Clicking Save did not persist content to FAT32.");

    // 4. 验证固定 * Shell (Tab 0) 与 * Debug (Tab 1) 均无关闭按钮且不可关闭，再直接点击非活动标签 2 的 x 关闭。
    int32_t tx = 0;
    int32_t ty = 0;
    require_trap_test(!gui::desktop::tab_close_center(0, tx, ty)
                      && !gui::desktop::tab_close_center(1, tx, ty),
                      "Pinned Shell/Debug tabs should not expose a close button.");
    require_trap_test(gui::desktop::tab_center(1, tx, ty), "Debug tab rect missing.");
    click_at(tx, ty);
    require_trap_test(gui::desktop::active_tab_index() == 1
                      && gui::desktop::current_focus() == gui::desktop::Focus::debug_tab
                      && !gui::desktop::close_active_tab(),
                      "Pinned Debug tab should stay active and unclosable.");
    require_trap_test(gui::desktop::debug_log_count() > 0,
                      "GUI Debug console did not capture runtime debug events.");
    click_control(gui::desktop::Control::debug_clear, "Debug tab Clear button missing.");
    require_trap_test(gui::desktop::debug_log_count() == 0,
                      "Clicking Debug Clear button did not clear debug log buffer.");

    require_trap_test(gui::desktop::tab_center(0, tx, ty), "Shell tab rect missing.");
    click_at(tx, ty);
    require_trap_test(gui::desktop::active_tab_index() == 0
                      && gui::desktop::current_focus() == gui::desktop::Focus::shell,
                      "Clicking Shell tab did not activate Shell.");

    require_trap_test(gui::desktop::tab_close_center(2, tx, ty), "File tab close 'x' rect missing.");
    click_at(tx, ty);
    require_trap_test(gui::desktop::tab_count() == 2 && gui::desktop::active_tab_index() == 0,
                      "Clicking 'x' on tab 2 did not close file tab.");

    // 5. 在左侧文件列表中定位 /M.TXT，双击打开为标签 2，再点击标签页 [Close] 关闭。
    fs::fat32::EntryInfo entries[32]{};
    size_t entry_count = 0;
    require_trap_test(fs::fat32::list_entries("/", entries, 32, entry_count),
                      "Cannot list root entries for mouse double-click test.");
    size_t m_row = entry_count;
    for (size_t i = 0; i < entry_count; ++i) {
        if (bytes_equal(entries[i].name, "M.TXT", 6)) {
            m_row = i;
            break;
        }
    }
    require_trap_test(m_row < entry_count && gui::desktop::file_row_center(m_row, tx, ty),
                      "Cannot locate /M.TXT row in file manager.");
    click_at(tx, ty);
    click_at(tx, ty);
    require_trap_test(gui::desktop::tab_count() == 3 && gui::desktop::active_tab_index() == 2,
                      "Double-clicking /M.TXT row did not open file tab.");
    click_control(gui::desktop::Control::tab_close, "File tab Close button missing.");
    require_trap_test(gui::desktop::tab_count() == 2 && gui::desktop::active_tab_index() == 0,
                      "Clicking file tab Close button did not close tab.");

    // 6. 单击选中 /M.TXT，点击 [Del] 再点击 [Yes] 确认删除。
    require_trap_test(gui::desktop::file_row_center(m_row, tx, ty), "Cannot locate /M.TXT row.");
    click_at(tx, ty);
    click_control(gui::desktop::Control::fm_delete, "File manager Del button missing.");
    click_control(gui::desktop::Control::fm_confirm_yes, "Delete confirm Yes button missing.");
    require_trap_test(!fs::fat32::lookup("/M.TXT", info),
                      "Clicking Del + Yes did not remove /M.TXT from FAT32.");

    // 7. 验证右侧常驻任务管理器通用控件：清空历史、手动刷新。
    require_trap_test(gui::desktop::task_manager_count() > 0,
                      "Task Manager did not record earlier ELF processes.");
    click_control(gui::desktop::Control::mon_clear, "Task Manager Clear button missing.");
    require_trap_test(gui::desktop::task_manager_count() == 0,
                      "Clicking Task Manager Clear did not reset process history.");
    click_control(gui::desktop::Control::mon_refresh, "Task Manager Refresh button missing.");

    gui::desktop::set_focus(gui::desktop::Focus::shell);
    kprintf_log(LogLevel::INFO, "PS/2 mouse cursor and GUI click interactions passed.\n");
}

void verify_gui_file_manager_ops() {
    require_trap_test(kernel::shell::change_dir("/"), "Cannot reset cwd to root.");
    // 初始存在两个永久固定不可关闭标签：Tab 0 (* Shell) 与 Tab 1 (* Debug)。
    require_trap_test(gui::desktop::tab_count() == 2 && gui::desktop::active_tab_index() == 0
                      && !gui::desktop::close_active_tab(),
                      "Pinned Shell tab should not be closable.");

    gui::desktop::set_focus(gui::desktop::Focus::files);
    require_trap_test(gui::desktop::current_focus() == gui::desktop::Focus::files,
                      "Cannot focus GUI file manager.");

    // 1. 模拟按下 N 输入 GUI.TXT 回车，在 FAT32 根目录创建新文件。
    send_gui_keys("nGUI.TXT\n");
    fs::fat32::EntryInfo info{};
    require_trap_test(fs::fat32::lookup("/GUI.TXT", info) && !info.is_directory && info.file_size == 0,
                      "GUI file manager did not create /GUI.TXT on FAT32.");

    // 2. 按 Enter 在仿浏览器顶部标签栏中打开 /GUI.TXT（Tab 2），并切入该文件窗口标签。
    gui::desktop::handle_gui_key('\n');
    require_trap_test(gui::desktop::tab_count() == 3 && gui::desktop::active_tab_index() == 2
                      && gui::desktop::current_focus() == gui::desktop::Focus::file_tab,
                      "Enter did not open /GUI.TXT in a new browser-style tab.");

    // 3. 在打开的文件标签页中按 E 编辑并保存，验证真实写回 ATA FAT32 磁盘。
    send_gui_keys("ehello from gui editor\n");
    char buf[64]{};
    size_t got = 0;
    constexpr char expected[] = "hello from gui editor\n";
    require_trap_test(fs::read_file("/GUI.TXT", 0, buf, sizeof(buf), got)
                      && got == sizeof(expected) - 1
                      && bytes_equal(buf, expected, got),
                      "GUI file tab editor did not persist content to FAT32.");

    // 4. 验证标签页切换（切到固定 Debug 标签 Tab 1 再切回 /GUI.TXT Tab 2）及按 W 关闭文件标签页。
    gui::desktop::switch_tab_prev();
    require_trap_test(gui::desktop::active_tab_index() == 1
                      && gui::desktop::current_focus() == gui::desktop::Focus::debug_tab
                      && !gui::desktop::close_active_tab(),
                      "Cannot switch to unclosable pinned Debug tab.");
    gui::desktop::switch_tab_next();
    require_trap_test(gui::desktop::active_tab_index() == 2, "Cannot switch back to file tab.");
    gui::desktop::handle_gui_key('w');
    require_trap_test(gui::desktop::tab_count() == 2 && gui::desktop::active_tab_index() == 0
                      && !gui::desktop::close_active_tab(),
                      "Closing file tab did not return to unclosable Shell tab.");

    // 5. 切回文件管理器，创建子目录 /SUB、进入并返回，最后清理临时项。
    gui::desktop::set_focus(gui::desktop::Focus::files);
    send_gui_keys("mSUB\n");
    require_trap_test(fs::fat32::lookup("/SUB", info) && info.is_directory,
                      "GUI file manager did not create /SUB directory.");
    gui::desktop::handle_gui_key('\n');
    require_trap_test(bytes_equal(kernel::shell::current_dir(), "/SUB", 5),
                      "GUI Enter did not open selected directory.");
    gui::desktop::handle_gui_key('\b');
    require_trap_test(bytes_equal(kernel::shell::current_dir(), "/", 2),
                      "GUI Backspace did not return to parent directory.");

    require_trap_test(fs::fat32::remove("/SUB") && fs::fat32::remove("/GUI.TXT"),
                      "Cannot remove GUI test entries.");
    gui::desktop::refresh_files();
    require_trap_test(!fs::fat32::lookup("/SUB", info) && !fs::fat32::lookup("/GUI.TXT", info),
                      "Deleted GUI test entries still exist.");

    gui::desktop::set_focus(gui::desktop::Focus::shell);

    // 验证 GUI ELF 标签页仅读 1024B 头部即可结合文件总长完整解析 /BIN 下全部 7 个 ELF64 程序。
    const char* elf_paths[] = {
        "/BIN/HELLO.ELF", "/BIN/WORKER.ELF", "/BIN/MEMTEST.ELF",
        "/BIN/FAULT.ELF", "/BIN/LONGRUN.ELF", "/BIN/SYNC.ELF", "/BIN/FIB.ELF",
    };
    for (const char* path : elf_paths) {
        fs::fat32::EntryInfo elf_entry{};
        uint8_t hdr[1024]{};
        size_t got = 0;
        loader::ElfInfo parsed{};
        require_trap_test(fs::fat32::lookup(path, elf_entry)
                              && fs::read_file(path, 0, hdr, sizeof(hdr), got)
                              && loader::inspect_elf_header(hdr, got, elf_entry.file_size, parsed)
                              && parsed.entry == 0x400000u && parsed.load_segment_count >= 1,
                          "GUI ELF64 header inspection failed for FAT32 binary.");
    }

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
    require_trap_test(drivers::mouse::init(static_cast<uint32_t>(fb.width),
                                           static_cast<uint32_t>(fb.height)),
                      "PS/2 mouse initialization failed.");
    gui::desktop::enable_mouse_cursor(drivers::mouse::cursor_x(), drivers::mouse::cursor_y());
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
        "exec MEMTEST.ELF",
        "exec HELLO.ELF WORKER.ELF",
        "exec SYNC.ELF SYNC.ELF",
        "ps",
        "uptime",
    };
    for (const char* cmd : commands) {
        require_trap_test(kernel::shell::execute_line(cmd), "Unexpected halt during GUI shell test.");
    }

    // 预注入标准输入序列验证 /BIN/FIB.ELF 的交互读取（sys_read）与 64 位精确斐波那契计算。
    const char* fib_input = "10\n93\nq\n";
    for (const char* p = fib_input; *p != '\0'; ++p) {
        kernel::syscall::push_stdin_char(*p);
    }
    require_trap_test(kernel::shell::execute_line("exec /BIN/FIB.ELF"),
                      "Unexpected halt during FIB.ELF test.");

    verify_gui_file_manager_ops();
    verify_gui_mouse_ops();
    x86_64::disable_interrupts();

    verify_reclamation(before);
    kprintf_log(LogLevel::INFO, "GUI desktop and standard shell self-test passed.\n");
    x86_64::halt();
}

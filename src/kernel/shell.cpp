#include <arch/x86_64/cpu.hpp>
#include <arch/x86_64/paging.hpp>
#include <drivers/ata.hpp>
#include <drivers/keyboard.hpp>
#include <drivers/mouse.hpp>
#include <drivers/pit.hpp>
#include <drivers/serial.hpp>
#include <fs/fat32.hpp>
#include <fs/vfs.hpp>
#include <gui/desktop.hpp>
#include <kernel/console.hpp>
#include <kernel/shell.hpp>
#include <kernel/syscall.hpp>
#include <loader/elf.hpp>
#include <mm/address_space.hpp>
#include <mm/memory.hpp>
#include <task/process.hpp>
#include <task/scheduler.hpp>
#include <stddef.h>
#include <stdint.h>

namespace kernel::shell {
namespace {

constexpr size_t max_path_len = 128;
constexpr size_t max_line_len = 128;
constexpr size_t max_args = 16;
constexpr uintptr_t user_arena_begin = 0x400000;
constexpr uintptr_t user_arena_end = 0x800000;

char cwd[max_path_len] = "/";
bool reset_line_pending = false;

size_t str_len(const char* s) {
    size_t n = 0;
    while (s != nullptr && s[n] != '\0') {
        ++n;
    }
    return n;
}

bool str_eq(const char* a, const char* b) {
    if (a == nullptr || b == nullptr) {
        return false;
    }
    while (*a != '\0' && *b != '\0') {
        if (*a++ != *b++) {
            return false;
        }
    }
    return *a == *b;
}

char to_upper(char c) {
    return (c >= 'a' && c <= 'z') ? static_cast<char>(c - 'a' + 'A') : c;
}

bool ends_with_elf(const char* s) {
    const size_t n = str_len(s);
    if (n < 4) {
        return false;
    }
    return s[n - 4] == '.'
        && to_upper(s[n - 3]) == 'E'
        && to_upper(s[n - 2]) == 'L'
        && to_upper(s[n - 1]) == 'F';
}

bool resolve_path(const char* input, char (&out)[max_path_len]) {
    const char* segments[16]{};
    size_t seg_lens[16]{};
    size_t depth = 0;

    auto feed = [&](const char* path) {
        const char* p = path;
        while (*p != '\0') {
            while (*p == '/') {
                ++p;
            }
            if (*p == '\0') {
                break;
            }
            const char* start = p;
            while (*p != '\0' && *p != '/') {
                ++p;
            }
            const size_t len = static_cast<size_t>(p - start);
            if (len == 1 && start[0] == '.') {
                continue;
            }
            if (len == 2 && start[0] == '.' && start[1] == '.') {
                if (depth > 0) {
                    --depth;
                }
                continue;
            }
            if (depth >= 16) {
                return false;
            }
            segments[depth] = start;
            seg_lens[depth] = len;
            ++depth;
        }
        return true;
    };

    if (input == nullptr || input[0] == '\0') {
        if (!feed(cwd)) {
            return false;
        }
    } else if (input[0] == '/') {
        if (!feed(input)) {
            return false;
        }
    } else {
        if (!feed(cwd) || !feed(input)) {
            return false;
        }
    }

    if (depth == 0) {
        out[0] = '/';
        out[1] = '\0';
        return true;
    }

    size_t pos = 0;
    for (size_t i = 0; i < depth; ++i) {
        if (pos + 1 + seg_lens[i] >= max_path_len) {
            return false;
        }
        out[pos++] = '/';
        for (size_t j = 0; j < seg_lens[i]; ++j) {
            out[pos++] = to_upper(segments[i][j]);
        }
    }
    out[pos] = '\0';
    return true;
}

void print_prompt() {
    kprintf("simpleos:%s$ ", cwd);
}

void cmd_help() {
    kprintf("Available standard commands:\n");
    kprintf("  help                 Show this command list\n");
    kprintf("  clear                Clear terminal screen\n");
    kprintf("  echo <text> [> file] Print text or write text into file\n");
    kprintf("  uname [-a]           Print kernel and architecture info\n");
    kprintf("  uptime               Print system ticks and uptime\n");
    kprintf("  free                 Show physical memory usage\n");
    kprintf("  ps                   Show scheduler policy and task stats\n");
    kprintf("  pwd / cd [path]      Print or change working directory\n");
    kprintf("  ls / tree [path]     List entries or display FAT32 tree\n");
    kprintf("  touch <file>         Create an empty file on FAT32\n");
    kprintf("  mkdir <dir>          Create a directory on FAT32\n");
    kprintf("  rm <path>            Remove a file or empty directory\n");
    kprintf("  cat <file>           Print file contents\n");
    kprintf("  stat <path> / df     Show FAT32 entry/clusters or BPB\n");
    kprintf("  readelf <file>       Display ELF64 header and PT_LOAD\n");
    kprintf("  exec <f1> [f2 ...]   Run 1..4 ELF64 concurrently in Ring 3 (MLFQ)\n");
    kprintf("  poweroff / shutdown  Power off VM (ACPI S5)\n");
    kprintf("  halt                 Halt CPU  (GUI: press Tab for Files)\n");
}

void cmd_clear() {
    serial::write("\x1b[2J\x1b[H");
    gui::desktop::terminal_clear();
}

void cmd_echo(int argc, char* argv[]) {
    // 支持标准重定向语法：echo hello world > FILE.TXT
    int redirect = -1;
    for (int i = 1; i < argc; ++i) {
        if (str_eq(argv[i], ">")) {
            redirect = i;
            break;
        }
    }
    if (redirect >= 1) {
        if (redirect + 1 >= argc) {
            kprintf("echo: missing target file after '>'\n");
            return;
        }
        if (!fs::fat32::is_mounted()) {
            kprintf("echo: no filesystem mounted\n");
            return;
        }
        char target[max_path_len]{};
        if (!resolve_path(argv[redirect + 1], target)) {
            kprintf("echo: invalid target path\n");
            return;
        }
        char payload[256]{};
        size_t pos = 0;
        for (int i = 1; i < redirect; ++i) {
            if (i > 1 && pos + 2 < sizeof(payload)) {
                payload[pos++] = ' ';
            }
            for (const char* s = argv[i]; *s != '\0' && pos + 2 < sizeof(payload); ++s) {
                payload[pos++] = *s;
            }
        }
        payload[pos++] = '\n';
        if (!fs::write_file(target, payload, pos)) {
            kprintf("echo: cannot write %s (use 8.3 name)\n", target);
            return;
        }
        gui::desktop::refresh_files();
        return;
    }

    for (int i = 1; i < argc; ++i) {
        if (i > 1) kprintf(" ");
        kprintf("%s", argv[i]);
    }
    kprintf("\n");
}

void cmd_uname(int argc, char* argv[]) {
    if (argc >= 2 && str_eq(argv[1], "-a")) {
        kprintf("SimpleOS simpleos 0.7.0 x86_64 freestanding-cpp17\n");
    } else {
        kprintf("SimpleOS\n");
    }
}

void cmd_uptime() {
    const uint64_t ticks = drivers::pit::ticks();
    const uint32_t freq = drivers::pit::frequency_hz();
    const uint64_t sec = freq > 0 ? (ticks / freq) : 0;
    const uint64_t cs = freq > 0 ? ((ticks % freq) * 100 / freq) : 0;
    kprintf("up %u.%u%u s (%u ticks @ %u Hz)\n",
            static_cast<unsigned>(sec),
            static_cast<unsigned>(cs / 10),
            static_cast<unsigned>(cs % 10),
            static_cast<unsigned>(ticks),
            freq);
}

void cmd_free() {
    const auto mem = mm::memory_stats();
    kprintf("              total        used        free\n");
    kprintf("Mem (KiB):  %u      %u       %u\n",
            static_cast<unsigned>(mem.total_frames * 4),
            static_cast<unsigned>(mem.used_frames * 4),
            static_cast<unsigned>(mem.free_frames * 4));
    kprintf("Frames   :  %u      %u       %u  (4 KiB/frame)\n",
            static_cast<unsigned>(mem.total_frames),
            static_cast<unsigned>(mem.used_frames),
            static_cast<unsigned>(mem.free_frames));
}

void cmd_ps() {
    const auto stats = task::scheduler_stats();
    kprintf("Scheduler policy : %s\n",
            task::scheduler_policy() == task::Policy::mlfq ? "MLFQ (3-level)" : "Round-Robin");
    kprintf("Context switches : %u\n", static_cast<unsigned>(stats.context_switches));
    kprintf("Preemptions      : %u\n", static_cast<unsigned>(stats.preemptions));
    kprintf("MLFQ boosts      : %u\n", static_cast<unsigned>(stats.boost_count));
    kprintf("Blocks / Wakeups : %u / %u\n",
            static_cast<unsigned>(stats.blocks),
            static_cast<unsigned>(stats.wakeups));
}

void cmd_ls(const char* arg) {
    if (!fs::fat32::is_mounted()) {
        kprintf("ls: no filesystem mounted\n");
        return;
    }
    char target[max_path_len]{};
    if (!resolve_path(arg, target)) {
        kprintf("ls: invalid path\n");
        return;
    }
    if (!fs::fat32::list_directory(target)) {
        kprintf("ls: cannot access %s\n", target);
    }
}

void cmd_tree(const char* arg) {
    if (!fs::fat32::is_mounted()) {
        kprintf("tree: no filesystem mounted\n");
        return;
    }
    char target[max_path_len]{};
    if (!resolve_path(arg, target)) {
        kprintf("tree: invalid path\n");
        return;
    }
    if (!fs::fat32::dump_directory_tree(target)) {
        kprintf("tree: cannot traverse %s\n", target);
    }
}

void cmd_touch(const char* arg) {
    if (arg == nullptr) {
        kprintf("touch: missing file operand\n");
        return;
    }
    if (!fs::fat32::is_mounted()) {
        kprintf("touch: no filesystem mounted\n");
        return;
    }
    char target[max_path_len]{};
    if (!resolve_path(arg, target)) {
        kprintf("touch: invalid path\n");
        return;
    }
    fs::fat32::EntryInfo existing{};
    if (fs::fat32::lookup(target, existing)) {
        return; // 已存在时按 POSIX touch 语义保持不变。
    }
    if (!fs::create_file(target)) {
        kprintf("touch: cannot create %s (use 8.3 name)\n", target);
        return;
    }
    gui::desktop::refresh_files();
}

void cmd_mkdir(const char* arg) {
    if (arg == nullptr) {
        kprintf("mkdir: missing directory operand\n");
        return;
    }
    if (!fs::fat32::is_mounted()) {
        kprintf("mkdir: no filesystem mounted\n");
        return;
    }
    char target[max_path_len]{};
    if (!resolve_path(arg, target)) {
        kprintf("mkdir: invalid path\n");
        return;
    }
    if (!fs::create_directory(target)) {
        kprintf("mkdir: cannot create %s (exists or invalid 8.3 name)\n", target);
        return;
    }
    gui::desktop::refresh_files();
}

void cmd_rm(const char* arg) {
    if (arg == nullptr) {
        kprintf("rm: missing path operand\n");
        return;
    }
    if (!fs::fat32::is_mounted()) {
        kprintf("rm: no filesystem mounted\n");
        return;
    }
    char target[max_path_len]{};
    if (!resolve_path(arg, target)) {
        kprintf("rm: invalid path\n");
        return;
    }
    if (str_eq(target, cwd)) {
        kprintf("rm: cannot remove current working directory\n");
        return;
    }
    if (!fs::remove(target)) {
        kprintf("rm: cannot remove %s (not found or non-empty dir)\n", target);
        return;
    }
    gui::desktop::refresh_files();
}

void cmd_cat(const char* arg) {
    if (arg == nullptr) {
        kprintf("cat: missing file operand\n");
        return;
    }
    if (!fs::fat32::is_mounted()) {
        kprintf("cat: no filesystem mounted\n");
        return;
    }
    char target[max_path_len]{};
    if (!resolve_path(arg, target)) {
        kprintf("cat: invalid path\n");
        return;
    }
    size_t size = 0;
    if (!fs::file_size(target, size)) {
        kprintf("cat: %s: no such file\n", target);
        return;
    }
    char chunk[256]{};
    size_t offset = 0;
    while (offset < size) {
        size_t got = 0;
        if (!fs::read_file(target, offset, chunk, sizeof(chunk), got) || got == 0) {
            kprintf("\ncat: read error\n");
            return;
        }
        for (size_t i = 0; i < got; ++i) {
            serial::put(chunk[i]);
        }
        offset += got;
    }
    if (size > 0 && chunk[(size - 1) % sizeof(chunk)] != '\n') {
        kprintf("\n");
    }
}

void cmd_stat(const char* arg) {
    if (arg == nullptr) {
        kprintf("stat: missing path operand\n");
        return;
    }
    if (!fs::fat32::is_mounted()) {
        kprintf("stat: no filesystem mounted\n");
        return;
    }
    char target[max_path_len]{};
    if (!resolve_path(arg, target)) {
        kprintf("stat: invalid path\n");
        return;
    }
    if (!fs::fat32::dump_file_structure(target)) {
        kprintf("stat: %s: not found\n", target);
    }
}

void cmd_df() {
    if (!fs::fat32::is_mounted()) {
        kprintf("df: no filesystem mounted\n");
        return;
    }
    fs::fat32::dump_volume_info();
}

void cmd_readelf(const char* arg) {
    if (arg == nullptr) {
        kprintf("readelf: missing ELF file operand\n");
        return;
    }
    if (!fs::fat32::is_mounted()) {
        kprintf("readelf: no filesystem mounted\n");
        return;
    }
    char target[max_path_len]{};
    if (!resolve_path(arg, target)) {
        kprintf("readelf: invalid path\n");
        return;
    }
    size_t size = 0;
    if (!fs::file_size(target, size) || size == 0) {
        kprintf("readelf: %s: no such file\n", target);
        return;
    }
    void* image = mm::kmalloc(size);
    if (image == nullptr) {
        kprintf("readelf: out of kernel heap memory\n");
        return;
    }
    size_t got = 0;
    const bool ok = fs::read_file(target, 0, image, size, got) && got == size
        && loader::dump_elf_info(target, image, size);
    mm::kfree(image);
    if (!ok) {
        kprintf("readelf: %s: not a valid ELF64 executable\n", target);
    }
}

bool read_next_char(char& out) {
    return drivers::keyboard::try_read_char(out) || serial::try_read_char(out);
}

}

void init() {
    cwd[0] = '/';
    cwd[1] = '\0';
    gui::desktop::set_terminal_cwd(cwd);
}

const char* current_dir() {
    return cwd;
}

bool change_dir(const char* path) {
    if (!fs::fat32::is_mounted()) {
        return false;
    }
    char target[max_path_len]{};
    if (!resolve_path(path != nullptr ? path : "/", target)) {
        return false;
    }
    fs::fat32::EntryInfo info{};
    if (!fs::fat32::lookup(target, info) || !info.is_directory) {
        return false;
    }
    for (size_t i = 0; i < max_path_len; ++i) {
        cwd[i] = target[i];
        if (target[i] == '\0') {
            break;
        }
    }
    gui::desktop::set_terminal_cwd(cwd);
    gui::desktop::debug_log("Shell cd -> %s", cwd);
    return true;
}

constexpr size_t max_concurrent_exec = 4;
constexpr size_t max_active_tasks = 8;

struct ActiveTaskSlot {
    bool in_use = false;
    bool reaped = false;
    bool inline_exit = false;
    task::Process* proc = nullptr;
    uint32_t pid = 0;
    uintptr_t cr3 = 0;
    int exit_status = 0;
    uint64_t ticks = 0;
    uint64_t scheds = 0;
    uint32_t demotes = 0;
    char path[max_path_len]{};
};

ActiveTaskSlot active_tasks[max_active_tasks]{};
bool exec_loop_running = false;

void pump_gui_events_during_exec() {
    if (!gui::desktop::is_active()) {
        return;
    }
    drivers::mouse::MouseEvent mouse_ev{};
    while (drivers::mouse::try_read_event(mouse_ev)) {
        gui::desktop::handle_mouse_event(mouse_ev);
    }
    char ch = 0;
    while (drivers::keyboard::try_read_char(ch)) {
        if (ch == '\t') {
            gui::desktop::toggle_focus();
            continue;
        }
        if (gui::desktop::current_focus() != gui::desktop::Focus::shell) {
            gui::desktop::handle_gui_key(ch);
        } else if (ch == drivers::keyboard::key_left) {
            gui::desktop::switch_tab_prev();
        } else if (ch == drivers::keyboard::key_right) {
            gui::desktop::switch_tab_next();
        } else if (static_cast<uint8_t>(ch) < 0x80) {
            kernel::syscall::push_stdin_char(ch);
        }
    }
}

void reap_exited_tasks() {
    const auto sched = task::scheduler_stats();
    for (size_t i = 0; i < max_active_tasks; ++i) {
        ActiveTaskSlot& slot = active_tasks[i];
        if (!slot.in_use || slot.reaped || slot.proc == nullptr) {
            continue;
        }
        if (slot.proc->state != task::ProcessState::exited) {
            continue;
        }
        slot.exit_status = slot.proc->exit_status;
        slot.ticks = slot.proc->total_ticks;
        slot.scheds = slot.proc->schedule_count;
        slot.demotes = slot.proc->demotion_count;
        (void)task::destroy_process(slot.proc);
        slot.proc = nullptr;
        slot.reaped = true;

        gui::desktop::debug_log("Process exit: pid=%u status=%d switches=%u preempts=%u",
                                static_cast<unsigned>(slot.pid), slot.exit_status,
                                static_cast<unsigned>(sched.context_switches),
                                static_cast<unsigned>(sched.preemptions));
        gui::desktop::task_record_exit(slot.pid, slot.exit_status,
                                       slot.ticks, slot.scheds, slot.demotes);
        if (slot.inline_exit) {
            kprintf("[process pid=%u exited with status %d]\n",
                    static_cast<unsigned>(slot.pid), slot.exit_status);
            slot = {};
        }
    }
}

ActiveTaskSlot* alloc_task_slot() {
    for (size_t i = 0; i < max_active_tasks; ++i) {
        if (!active_tasks[i].in_use) {
            active_tasks[i] = {};
            active_tasks[i].in_use = true;
            return &active_tasks[i];
        }
    }
    return nullptr;
}

task::Process* load_elf_process(const char* arg, char (&target)[max_path_len]) {
    if (!resolve_path(arg, target)) {
        kprintf("exec: invalid path: %s\n", arg);
        return nullptr;
    }
    size_t size = 0;
    if (!fs::file_size(target, size) || size == 0) {
        kprintf("exec: %s: no such file\n", target);
        return nullptr;
    }
    void* image = mm::kmalloc(size);
    if (image == nullptr) {
        kprintf("exec: out of kernel heap memory\n");
        return nullptr;
    }
    size_t got = 0;
    if (!fs::read_file(target, 0, image, size, got) || got != size) {
        mm::kfree(image);
        kprintf("exec: failed to read %s\n", target);
        return nullptr;
    }

    auto space = mm::AddressSpace::create_user(user_arena_begin, user_arena_end);
    uintptr_t entry = 0;
    uintptr_t stack_page = 0;
    const bool loaded = space.owns_page_table()
        && loader::load_elf(image, size, space, entry)
        && space.allocate(x86_64::paging::page_size,
                          x86_64::paging::UserPageAccess::read_write, stack_page);
    mm::kfree(image);
    if (!loaded) {
        kprintf("exec: %s: invalid ELF64 or out of memory\n", target);
        return nullptr;
    }

    task::Process* proc = task::create_user_process(
        target, static_cast<mm::AddressSpace&&>(space), entry,
        stack_page + x86_64::paging::page_size - sizeof(uint64_t));
    if (proc == nullptr) {
        kprintf("exec: cannot create process for %s\n", target);
        return nullptr;
    }
    return proc;
}

void run_elf_batch(int count, const char* const paths[], bool show_table) {
    if (count <= 0) {
        kprintf("exec: missing ELF executable path\n");
        return;
    }
    if (!fs::fat32::is_mounted()) {
        kprintf("exec: no filesystem mounted\n");
        return;
    }
    if (static_cast<size_t>(count) > max_concurrent_exec) {
        kprintf("exec: at most %u concurrent ELF processes supported\n",
                static_cast<unsigned>(max_concurrent_exec));
        return;
    }

    const bool hot_enqueue = exec_loop_running;
    ActiveTaskSlot* batch[max_concurrent_exec]{};
    for (int i = 0; i < count; ++i) {
        batch[i] = alloc_task_slot();
        if (batch[i] == nullptr) {
            kprintf("exec: too many active processes (max %u)\n",
                    static_cast<unsigned>(max_active_tasks));
            for (int j = 0; j < i; ++j) {
                if (batch[j]->proc != nullptr) {
                    (void)task::destroy_process(batch[j]->proc);
                }
                *batch[j] = {};
            }
            return;
        }
        batch[i]->proc = load_elf_process(paths[i], batch[i]->path);
        if (batch[i]->proc == nullptr) {
            for (int j = 0; j <= i; ++j) {
                if (batch[j]->proc != nullptr) {
                    (void)task::destroy_process(batch[j]->proc);
                }
                *batch[j] = {};
            }
            return;
        }
        batch[i]->pid = batch[i]->proc->pid;
        batch[i]->cr3 = batch[i]->proc->address_space.page_table_root();
        batch[i]->inline_exit = hot_enqueue;
        gui::desktop::debug_log("Process spawn: pid=%u path=%s cr3=%p",
                                static_cast<unsigned>(batch[i]->pid), batch[i]->path,
                                reinterpret_cast<void*>(batch[i]->cr3));
        gui::desktop::task_record_spawn(batch[i]->pid, batch[i]->path, batch[i]->cr3);
    }

    // 若已有 ELF 正在调度中，直接热加入运行中的 MLFQ 就绪队列，实现 GUI 运行时并发启动。
    if (hot_enqueue) {
        for (int i = 0; i < count; ++i) {
            task::enqueue_ready(*batch[i]->proc);
        }
        return;
    }

    if (show_table) {
        kprintf("[exec: launching %d process(es) under MLFQ]\n", count);
        for (int i = 0; i < count; ++i) {
            kprintf("  spawn pid=%u  %s  cr3=%p\n",
                    static_cast<unsigned>(batch[i]->pid), batch[i]->path,
                    reinterpret_cast<void*>(batch[i]->cr3));
        }
    }

    const bool had_irqs = x86_64::interrupts_enabled();
    x86_64::disable_interrupts();
    task::SchedulerConfig cfg{};
    cfg.policy = task::Policy::mlfq;
    task::initialize_scheduler(cfg);
    for (int i = 0; i < count; ++i) {
        task::enqueue_ready(*batch[i]->proc);
    }
    exec_loop_running = true;
    x86_64::enable_interrupts();

    // 每执行完一个 MLFQ 时间片即回到内核泵送键鼠事件，保证运行长任务时 GUI 依然流畅可操作。
    while (task::step_scheduler()) {
        reap_exited_tasks();
        pump_gui_events_during_exec();
    }
    reap_exited_tasks();
    exec_loop_running = false;
    kernel::syscall::clear_stdin();

    if (!had_irqs) {
        x86_64::disable_interrupts();
    }

    const auto sched = task::scheduler_stats();
    gui::desktop::task_record_scheduler_batch(sched.context_switches, sched.preemptions, sched.boost_count);
    if (show_table) {
        kprintf("[sched summary: policy=MLFQ switches=%u preempts=%u boosts=%u blk=%u wk=%u]\n",
                static_cast<unsigned>(sched.context_switches),
                static_cast<unsigned>(sched.preemptions),
                static_cast<unsigned>(sched.boost_count),
                static_cast<unsigned>(sched.blocks),
                static_cast<unsigned>(sched.wakeups));
    }

    for (int i = 0; i < count; ++i) {
        if (show_table) {
            kprintf("  pid=%u  %s  exit=%d  ticks=%u  sched=%u  demotes=%u\n",
                    static_cast<unsigned>(batch[i]->pid), batch[i]->path, batch[i]->exit_status,
                    static_cast<unsigned>(batch[i]->ticks), static_cast<unsigned>(batch[i]->scheds),
                    static_cast<unsigned>(batch[i]->demotes));
        } else {
            kprintf("[process exited with status %d]\n", batch[i]->exit_status);
        }
        *batch[i] = {};
    }
    reset_line_pending = true;
}

bool has_running_tasks() {
    return exec_loop_running;
}

void run_elf(const char* arg) {
    if (arg == nullptr) {
        kprintf("exec: missing ELF executable path\n");
        return;
    }
    const char* single[1] = {arg};
    run_elf_batch(1, single, false);
}

bool execute_line(const char* line) {
    if (line == nullptr) {
        return true;
    }
    char copy[max_line_len]{};
    size_t len = 0;
    while (line[len] != '\0' && len + 1 < max_line_len) {
        copy[len] = line[len];
        ++len;
    }
    copy[len] = '\0';

    char* argv[max_args]{};
    int argc = 0;
    char* p = copy;
    while (*p != '\0' && argc < static_cast<int>(max_args)) {
        while (*p == ' ' || *p == '\t') {
            ++p;
        }
        if (*p == '\0') {
            break;
        }
        argv[argc++] = p;
        while (*p != '\0' && *p != ' ' && *p != '\t') {
            ++p;
        }
        if (*p != '\0') {
            *p++ = '\0';
        }
    }
    if (argc == 0) {
        return true;
    }

    const char* cmd = argv[0];
    gui::desktop::debug_log("Shell cmd: %s (argc=%d)", cmd, argc);
    if (str_eq(cmd, "help")) {
        cmd_help();
    } else if (str_eq(cmd, "clear")) {
        cmd_clear();
    } else if (str_eq(cmd, "echo")) {
        cmd_echo(argc, argv);
    } else if (str_eq(cmd, "uname")) {
        cmd_uname(argc, argv);
    } else if (str_eq(cmd, "uptime")) {
        cmd_uptime();
    } else if (str_eq(cmd, "free")) {
        cmd_free();
    } else if (str_eq(cmd, "ps")) {
        cmd_ps();
    } else if (str_eq(cmd, "pwd")) {
        kprintf("%s\n", cwd);
    } else if (str_eq(cmd, "cd")) {
        const char* arg = argc >= 2 ? argv[1] : "/";
        if (!change_dir(arg)) {
            kprintf("cd: %s: not a directory\n", arg);
        }
    } else if (str_eq(cmd, "ls")) {
        cmd_ls(argc >= 2 ? argv[1] : nullptr);
    } else if (str_eq(cmd, "tree")) {
        cmd_tree(argc >= 2 ? argv[1] : nullptr);
    } else if (str_eq(cmd, "touch")) {
        cmd_touch(argc >= 2 ? argv[1] : nullptr);
    } else if (str_eq(cmd, "mkdir")) {
        cmd_mkdir(argc >= 2 ? argv[1] : nullptr);
    } else if (str_eq(cmd, "rm")) {
        cmd_rm(argc >= 2 ? argv[1] : nullptr);
    } else if (str_eq(cmd, "cat")) {
        cmd_cat(argc >= 2 ? argv[1] : nullptr);
    } else if (str_eq(cmd, "stat")) {
        cmd_stat(argc >= 2 ? argv[1] : nullptr);
    } else if (str_eq(cmd, "df")) {
        cmd_df();
    } else if (str_eq(cmd, "readelf")) {
        cmd_readelf(argc >= 2 ? argv[1] : nullptr);
    } else if (str_eq(cmd, "exec")) {
        const int count = argc - 1;
        run_elf_batch(count, count > 0 ? &argv[1] : nullptr, count > 1);
    } else if (str_eq(cmd, "poweroff") || str_eq(cmd, "shutdown")) {
        kprintf_log(LogLevel::INFO, "Powering off SimpleOS...\n");
        x86_64::poweroff();
    } else if (str_eq(cmd, "halt")) {
        kprintf_log(LogLevel::INFO, "System halting by user request.\n");
        return false;
    } else if (cmd[0] == '/' || ends_with_elf(cmd)) {
        run_elf(cmd);
    } else {
        kprintf("simpleos: %s: command not found (try 'help')\n", cmd);
    }

    gui::desktop::refresh_status();
    return true;
}

[[noreturn]] void run() {
    init();
    x86_64::enable_interrupts();
    print_prompt();

    char line[max_line_len]{};
    size_t length = 0;
    uint64_t last_refresh_tick = drivers::pit::ticks();

    for (;;) {
        if (gui::desktop::is_active()) {
            drivers::mouse::MouseEvent mouse_ev{};
            bool handled_mouse = false;
            while (drivers::mouse::try_read_event(mouse_ev)) {
                gui::desktop::handle_mouse_event(mouse_ev);
                handled_mouse = true;
            }
            if (reset_line_pending) {
                length = 0;
                line[0] = '\0';
                reset_line_pending = false;
            }
            if (handled_mouse) {
                continue;
            }
        }

        if (reset_line_pending) {
            length = 0;
            line[0] = '\0';
            reset_line_pending = false;
        }

        char ch = 0;
        if (!read_next_char(ch)) {
            const uint64_t now = drivers::pit::ticks();
            if (now - last_refresh_tick >= 25) {
                last_refresh_tick = now;
                gui::desktop::refresh_status();
            }
            x86_64::halt_once();
            continue;
        }

        // 图形模式下按 Tab 在左侧文件管理器与右侧活动标签页间切换焦点。
        if (ch == '\t' && gui::desktop::is_active()) {
            gui::desktop::toggle_focus();
            continue;
        }

        // 在 Shell 标签页下按左右方向键也可直接切换到已打开的文件标签页。
        if (gui::desktop::is_active()
            && gui::desktop::current_focus() == gui::desktop::Focus::shell) {
            if (ch == drivers::keyboard::key_left) {
                gui::desktop::switch_tab_prev();
                continue;
            }
            if (ch == drivers::keyboard::key_right) {
                gui::desktop::switch_tab_next();
                continue;
            }
        }

        if (gui::desktop::is_active()
            && gui::desktop::current_focus() != gui::desktop::Focus::shell) {
            gui::desktop::handle_gui_key(ch);
            continue;
        }

        if (ch == '\n' || ch == '\r') {
            kprintf("\n");
            line[length] = '\0';
            if (!execute_line(line)) {
                x86_64::halt();
            }
            length = 0;
            print_prompt();
            continue;
        }

        if (ch == '\b' || ch == 0x7f) {
            if (length > 0) {
                --length;
                serial::write("\b \b");
            }
            continue;
        }

        if (static_cast<uint8_t>(ch) >= 0x20 && static_cast<uint8_t>(ch) <= 0x7e
            && length + 1 < max_line_len) {
            line[length++] = ch;
            serial::put(ch);
        }
    }
}

}

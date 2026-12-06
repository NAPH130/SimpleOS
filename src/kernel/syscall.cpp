#include <abi/syscall.hpp>
#include <arch/x86_64/cpu.hpp>
#include <arch/x86_64/paging.hpp>
#include <drivers/keyboard.hpp>
#include <drivers/pit.hpp>
#include <drivers/serial.hpp>
#include <gui/desktop.hpp>
#include <kernel/ipc.hpp>
#include <kernel/syscall.hpp>
#include <mm/address_space.hpp>
#include <task/process.hpp>
#include <task/scheduler.hpp>

namespace kernel::syscall {
namespace {

constexpr size_t stdin_buffer_capacity = 128;
char stdin_ring[stdin_buffer_capacity]{};
size_t stdin_head = 0;
size_t stdin_tail = 0;
size_t stdin_count = 0;

bool pop_stdin_char(char& out) {
    const bool had_irqs = x86_64::interrupts_enabled();
    x86_64::disable_interrupts();
    bool ok = false;
    if (stdin_count > 0) {
        out = stdin_ring[stdin_head];
        stdin_head = (stdin_head + 1) % stdin_buffer_capacity;
        --stdin_count;
        ok = true;
    }
    if (had_irqs) {
        x86_64::enable_interrupts();
    }
    return ok;
}

bool read_console_char(char& out) {
    if (pop_stdin_char(out)) {
        return true;
    }
    if (serial::try_read_char(out)) {
        return true;
    }
    if (!gui::desktop::is_active() && drivers::keyboard::try_read_char(out)) {
        return true;
    }
    return false;
}

intptr_t read(uint64_t fd, uintptr_t buffer, size_t size) {
    if (fd != abi::syscall::stdin_fd) {
        return abi::syscall::bad_file_descriptor;
    }
    if (size > INTPTR_MAX) {
        return abi::syscall::invalid_argument;
    }
    if (!x86_64::paging::user_buffer_writable(buffer, size)) {
        return abi::syscall::bad_address;
    }
    auto* dst = reinterpret_cast<char*>(buffer);
    size_t received = 0;
    while (received < size) {
        char ch = 0;
        if (!read_console_char(ch)) {
            break;
        }
        dst[received++] = ch;
    }
    return static_cast<intptr_t>(received);
}

intptr_t write(uint64_t fd, uintptr_t buffer, size_t size) {
    if (fd != abi::syscall::console_fd) {
        return abi::syscall::bad_file_descriptor;
    }
    if (size > INTPTR_MAX) {
        return abi::syscall::invalid_argument;
    }
    // 先检查全部页面，再发送数据，以免跨入无效页后发生部分输出。
    if (!x86_64::paging::user_buffer_readable(buffer, size)) {
        return abi::syscall::bad_address;
    }
    // CPU 仍使用当前页表。校验后可直接用原用户虚拟地址读出指定长度的字节。
    serial::write_bytes(reinterpret_cast<const char*>(buffer), size);
    return static_cast<intptr_t>(size);
}

intptr_t allocate(size_t bytes) {
    auto* space = task::current_address_space();
    if (space == nullptr) {
        return abi::syscall::permission_denied;
    }
    if (bytes == 0 || bytes > SIZE_MAX - (x86_64::paging::page_size - 1)) {
        return abi::syscall::invalid_argument;
    }
    uintptr_t address;
    return space->allocate_user(bytes, address)
        ? static_cast<intptr_t>(address) : abi::syscall::out_of_memory;
}

intptr_t release(uintptr_t address) {
    auto* space = task::current_address_space();
    if (space == nullptr) {
        return abi::syscall::permission_denied;
    }
    return space->release_user(address) ? 0 : abi::syscall::invalid_argument;
}

intptr_t sem_open(uint32_t key, uint32_t initial_count) {
    task::Process* proc = task::current_process();
    if (proc == nullptr) {
        return abi::syscall::permission_denied;
    }
    return kernel::ipc::sem_open(*proc, key, initial_count);
}

intptr_t sem_wait(intptr_t sem_id) {
    task::Process* proc = task::current_process();
    if (proc == nullptr) {
        return abi::syscall::permission_denied;
    }
    return kernel::ipc::sem_wait(*proc, sem_id);
}

intptr_t sem_signal(intptr_t sem_id) {
    task::Process* proc = task::current_process();
    if (proc == nullptr) {
        return abi::syscall::permission_denied;
    }
    return kernel::ipc::sem_signal(*proc, sem_id);
}

intptr_t sem_close(intptr_t sem_id) {
    task::Process* proc = task::current_process();
    if (proc == nullptr) {
        return abi::syscall::permission_denied;
    }
    return kernel::ipc::sem_close(*proc, sem_id);
}

intptr_t shm_open(uint32_t key) {
    auto* space = task::current_address_space();
    if (space == nullptr) {
        return abi::syscall::permission_denied;
    }
    uintptr_t vaddr = 0;
    return kernel::ipc::shm_open(*space, key, vaddr);
}

}

void dispatch(x86_64::TrapFrame& frame) {
    // CS 的低两位是进入中断前的特权级，可用来限制系统调用的来源。
    if ((frame.cs & 3) != 3) {
        frame.rax = abi::syscall::permission_denied;
        return;
    }

    switch (frame.rax) {
        case abi::syscall::write:
            // trap_entry.S 恢复 RAX 时会把这里写入的结果交还用户程序。
            frame.rax = write(frame.rdi, frame.rsi, frame.rdx);
            return;
        case abi::syscall::exit:
            task::exit_current(static_cast<int>(frame.rdi));
        case abi::syscall::allocate:
            frame.rax = allocate(frame.rdi);
            return;
        case abi::syscall::release:
            frame.rax = release(frame.rdi);
            return;
        case abi::syscall::yield:
            task::yield();
            frame.rax = 0;
            return;
        case abi::syscall::get_pid:
            frame.rax = task::current_pid();
            return;
        case abi::syscall::get_ticks:
            frame.rax = drivers::pit::ticks();
            return;
        case abi::syscall::sem_open:
            frame.rax = sem_open(static_cast<uint32_t>(frame.rdi), static_cast<uint32_t>(frame.rsi));
            return;
        case abi::syscall::sem_wait:
            frame.rax = sem_wait(static_cast<intptr_t>(frame.rdi));
            return;
        case abi::syscall::sem_signal:
            frame.rax = sem_signal(static_cast<intptr_t>(frame.rdi));
            return;
        case abi::syscall::sem_close:
            frame.rax = sem_close(static_cast<intptr_t>(frame.rdi));
            return;
        case abi::syscall::shm_open:
            frame.rax = shm_open(static_cast<uint32_t>(frame.rdi));
            return;
        case abi::syscall::read:
            frame.rax = read(frame.rdi, frame.rsi, frame.rdx);
            return;
        default:
            frame.rax = abi::syscall::not_implemented;
    }
}

void push_stdin_char(char ch) {
    const bool had_irqs = x86_64::interrupts_enabled();
    x86_64::disable_interrupts();
    if (stdin_count < stdin_buffer_capacity) {
        stdin_ring[stdin_tail] = ch;
        stdin_tail = (stdin_tail + 1) % stdin_buffer_capacity;
        ++stdin_count;
    }
    if (had_irqs) {
        x86_64::enable_interrupts();
    }
}

void clear_stdin() {
    const bool had_irqs = x86_64::interrupts_enabled();
    x86_64::disable_interrupts();
    stdin_head = 0;
    stdin_tail = 0;
    stdin_count = 0;
    if (had_irqs) {
        x86_64::enable_interrupts();
    }
}

}

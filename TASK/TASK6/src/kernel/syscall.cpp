#include <abi/syscall.hpp>
#include <arch/x86_64/paging.hpp>
#include <drivers/pit.hpp>
#include <drivers/serial.hpp>
#include <kernel/ipc.hpp>
#include <kernel/syscall.hpp>
#include <mm/address_space.hpp>
#include <task/process.hpp>
#include <task/scheduler.hpp>

namespace kernel::syscall {
namespace {

intptr_t write(uint64_t fd, uintptr_t buffer, size_t size) {
    if (fd != abi::syscall::console_fd) {
        return abi::syscall::bad_file_descriptor;
    }
    if (size > INTPTR_MAX) {
        return abi::syscall::invalid_argument;
    }
    if (!x86_64::paging::user_buffer_readable(buffer, size)) {
        return abi::syscall::bad_address;
    }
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
    if ((frame.cs & 3) != 3) {
        frame.rax = abi::syscall::permission_denied;
        return;
    }

    switch (frame.rax) {
        case abi::syscall::write:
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
        default:
            frame.rax = abi::syscall::not_implemented;
    }
}

}

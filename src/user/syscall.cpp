#include <abi/syscall.hpp>
#include <arch/x86_64/vectors.h>
#include <user/syscall.hpp>

namespace {

intptr_t syscall0(uintptr_t number) {
    asm volatile("int %1" : "+a"(number) : "i"(X86_64_VECTOR_SYSCALL) : "memory", "cc");
    return static_cast<intptr_t>(number);
}

intptr_t syscall1(uintptr_t number, uintptr_t argument) {
    asm volatile("int %1" : "+a"(number) : "i"(X86_64_VECTOR_SYSCALL), "D"(argument) : "memory", "cc");
    return static_cast<intptr_t>(number);
}

intptr_t syscall2(uintptr_t number, uintptr_t arg1, uintptr_t arg2) {
    asm volatile("int %1" : "+a"(number) : "i"(X86_64_VECTOR_SYSCALL),
                 "D"(arg1), "S"(arg2) : "memory", "cc");
    return static_cast<intptr_t>(number);
}

}

intptr_t user::sys_write(int fd, const void* buffer, size_t size) {
    uintptr_t result = abi::syscall::write;
    // +a 表示 RAX 既传入调用号又接收结果。D、S 和 d 固定三个参数寄存器。
    // 陷入内核后可能读取 buffer，memory 约束保持缓冲区写入发生在调用之前。
    asm volatile("int %1" : "+a"(result) : "i"(X86_64_VECTOR_SYSCALL),
                 "D"(static_cast<uintptr_t>(fd)), "S"(buffer), "d"(size) : "memory", "cc");
    return static_cast<intptr_t>(result);
}

intptr_t user::sys_read(int fd, void* buffer, size_t size) {
    uintptr_t result = abi::syscall::read;
    asm volatile("int %1" : "+a"(result) : "i"(X86_64_VECTOR_SYSCALL),
                 "D"(static_cast<uintptr_t>(fd)), "S"(buffer), "d"(size) : "memory", "cc");
    return static_cast<intptr_t>(result);
}

[[noreturn]] void user::sys_exit(int status) {
    // 正常退出会回到内核启动点。若误返回用户态，立即触发诊断异常。
    asm volatile("int %0\n\tud2" : : "i"(X86_64_VECTOR_SYSCALL),
                 "a"(abi::syscall::exit), "D"(static_cast<uintptr_t>(status)) : "memory", "cc");
    __builtin_unreachable();
}

void* user::sys_alloc(size_t bytes) {
    const intptr_t result = syscall1(abi::syscall::allocate, bytes);
    return result > 0 ? reinterpret_cast<void*>(result) : nullptr;
}

intptr_t user::sys_free(void* address) {
    return syscall1(abi::syscall::release, reinterpret_cast<uintptr_t>(address));
}

void user::sys_yield() {
    (void)syscall0(abi::syscall::yield);
}

uint32_t user::sys_get_pid() {
    const intptr_t result = syscall0(abi::syscall::get_pid);
    return result > 0 ? static_cast<uint32_t>(result) : 0;
}

uint64_t user::sys_get_ticks() {
    const intptr_t result = syscall0(abi::syscall::get_ticks);
    return result > 0 ? static_cast<uint64_t>(result) : 0;
}

intptr_t user::sys_sem_open(uint32_t key, uint32_t initial_count) {
    return syscall2(abi::syscall::sem_open, key, initial_count);
}

intptr_t user::sys_sem_wait(intptr_t sem_id) {
    return syscall1(abi::syscall::sem_wait, static_cast<uintptr_t>(sem_id));
}

intptr_t user::sys_sem_signal(intptr_t sem_id) {
    return syscall1(abi::syscall::sem_signal, static_cast<uintptr_t>(sem_id));
}

intptr_t user::sys_sem_close(intptr_t sem_id) {
    return syscall1(abi::syscall::sem_close, static_cast<uintptr_t>(sem_id));
}

void* user::sys_shm_open(uint32_t key) {
    const intptr_t result = syscall1(abi::syscall::shm_open, key);
    return result > 0 ? reinterpret_cast<void*>(result) : nullptr;
}

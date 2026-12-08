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

}

intptr_t user::sys_write(int fd, const void* buffer, size_t size) {
    uintptr_t result = abi::syscall::write;
    asm volatile("int %1" : "+a"(result) : "i"(X86_64_VECTOR_SYSCALL),
                 "D"(static_cast<uintptr_t>(fd)), "S"(buffer), "d"(size) : "memory", "cc");
    return static_cast<intptr_t>(result);
}

[[noreturn]] void user::sys_exit(int status) {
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

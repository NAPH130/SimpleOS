#include "elf_io.hpp"
#include <stdint.h>
#include <user/syscall.hpp>

extern "C" [[noreturn, gnu::section(".text.entry")]] void _start() {
    const uint32_t pid = user::sys_get_pid();
    elf_io::LineBuilder out{};

    // 先正常申请 1 页并写入（故意不释放），用于验证异常终止时内核会自动回收全部页帧。
    void* page = user::sys_alloc(4096);
    if (page == nullptr) {
        user::sys_exit(1);
    }
    auto* bytes = static_cast<volatile uint8_t*>(page);
    bytes[0] = 'F';
    bytes[4095] = 'P';

    out.put_str("[FAULT   pid=");
    out.put_uint(pid);
    out.put_str("] alloc=");
    out.put_hex(reinterpret_cast<uintptr_t>(page));
    out.put_str(", now reading unmapped 0x1000 (#PF test)...");
    out.flush_line();

    // 故意解引用未映射低地址，触发 Ring 3 #PF 缺页异常，验证内核进程隔离与资源回收。
    auto* bad_ptr = reinterpret_cast<volatile uint64_t*>(0x1000ull);
    const uint64_t unreachable_val = *bad_ptr;
    user::sys_exit(static_cast<int>(unreachable_val & 0xffu) + 10);
}

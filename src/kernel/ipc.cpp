#include <abi/syscall.hpp>
#include <arch/x86_64/cpu.hpp>
#include <arch/x86_64/paging.hpp>
#include <gui/desktop.hpp>
#include <kernel/console.hpp>
#include <kernel/ipc.hpp>
#include <mm/address_space.hpp>
#include <mm/memory.hpp>
#include <sync/primitives.hpp>
#include <task/process.hpp>
#include <new>

namespace kernel::ipc {
namespace {

struct SemSlot {
    bool used = false;
    uint32_t key = 0;
    uint32_t ref_count = 0;
    alignas(sync::Semaphore) uint8_t storage[sizeof(sync::Semaphore)]{};

    sync::Semaphore* sem() {
        return reinterpret_cast<sync::Semaphore*>(storage);
    }
};

struct ShmSlot {
    bool used = false;
    uint32_t key = 0;
    uintptr_t frame = 0;
    uint32_t ref_count = 0;
};

SemSlot sem_table[max_semaphores]{};
ShmSlot shm_table[max_shm_segments]{};

}

intptr_t sem_open(task::Process& proc, uint32_t key, uint32_t initial_count) {
    if (key == 0) {
        return abi::syscall::invalid_argument;
    }

    const bool had_irqs = x86_64::interrupts_enabled();
    x86_64::disable_interrupts();

    size_t free_idx = max_semaphores;
    size_t found = max_semaphores;
    for (size_t i = 0; i < max_semaphores; ++i) {
        if (sem_table[i].used) {
            if (sem_table[i].key == key) {
                found = i;
                break;
            }
        } else if (free_idx == max_semaphores) {
            free_idx = i;
        }
    }

    size_t target = found;
    bool created = false;
    if (target == max_semaphores) {
        if (free_idx == max_semaphores) {
            if (had_irqs) {
                x86_64::enable_interrupts();
            }
            return abi::syscall::out_of_memory;
        }
        target = free_idx;
        sem_table[target].used = true;
        sem_table[target].key = key;
        sem_table[target].ref_count = 0;
        ::new (sem_table[target].storage) sync::Semaphore(initial_count);
        created = true;
    }

    if (proc.ipc_sem_refs[target] == 255) {
        if (created) {
            sem_table[target].sem()->~Semaphore();
            sem_table[target].used = false;
        }
        if (had_irqs) {
            x86_64::enable_interrupts();
        }
        return abi::syscall::out_of_memory;
    }

    ++sem_table[target].ref_count;
    ++proc.ipc_sem_refs[target];

    if (had_irqs) {
        x86_64::enable_interrupts();
    }

    gui::desktop::debug_log("IPC sem_open: pid=%u key=%u -> id=%u (%s, ref=%u)",
                            static_cast<unsigned>(proc.pid), static_cast<unsigned>(key),
                            static_cast<unsigned>(target), created ? "new" : "attach",
                            static_cast<unsigned>(sem_table[target].ref_count));
    return static_cast<intptr_t>(target);
}

intptr_t sem_wait(task::Process& proc, intptr_t sem_id) {
    if (sem_id < 0 || static_cast<size_t>(sem_id) >= max_semaphores) {
        return abi::syscall::invalid_argument;
    }
    const size_t idx = static_cast<size_t>(sem_id);
    if (!sem_table[idx].used || proc.ipc_sem_refs[idx] == 0) {
        return abi::syscall::permission_denied;
    }
    sem_table[idx].sem()->wait();
    return 0;
}

intptr_t sem_signal(task::Process& proc, intptr_t sem_id) {
    if (sem_id < 0 || static_cast<size_t>(sem_id) >= max_semaphores) {
        return abi::syscall::invalid_argument;
    }
    const size_t idx = static_cast<size_t>(sem_id);
    if (!sem_table[idx].used || proc.ipc_sem_refs[idx] == 0) {
        return abi::syscall::permission_denied;
    }
    sem_table[idx].sem()->signal();
    return 0;
}

intptr_t sem_close(task::Process& proc, intptr_t sem_id) {
    if (sem_id < 0 || static_cast<size_t>(sem_id) >= max_semaphores) {
        return abi::syscall::invalid_argument;
    }
    const size_t idx = static_cast<size_t>(sem_id);

    const bool had_irqs = x86_64::interrupts_enabled();
    x86_64::disable_interrupts();

    if (!sem_table[idx].used || proc.ipc_sem_refs[idx] == 0) {
        if (had_irqs) {
            x86_64::enable_interrupts();
        }
        return abi::syscall::invalid_argument;
    }

    --proc.ipc_sem_refs[idx];
    if (sem_table[idx].ref_count > 0) {
        --sem_table[idx].ref_count;
    }
    if (sem_table[idx].ref_count == 0) {
        sem_table[idx].sem()->~Semaphore();
        sem_table[idx].used = false;
        sem_table[idx].key = 0;
    }

    if (had_irqs) {
        x86_64::enable_interrupts();
    }
    return 0;
}

intptr_t shm_open(mm::AddressSpace& space, uint32_t key, uintptr_t& vaddr) {
    if (key == 0) {
        return abi::syscall::invalid_argument;
    }

    const bool had_irqs = x86_64::interrupts_enabled();
    x86_64::disable_interrupts();

    size_t free_idx = max_shm_segments;
    size_t found = max_shm_segments;
    for (size_t i = 0; i < max_shm_segments; ++i) {
        if (shm_table[i].used) {
            if (shm_table[i].key == key) {
                found = i;
                break;
            }
        } else if (free_idx == max_shm_segments) {
            free_idx = i;
        }
    }

    size_t target = found;
    bool created = false;
    if (target == max_shm_segments) {
        if (free_idx == max_shm_segments) {
            if (had_irqs) {
                x86_64::enable_interrupts();
            }
            return abi::syscall::out_of_memory;
        }
        uintptr_t frame = 0;
        if (!mm::allocate_frame(frame)) {
            if (had_irqs) {
                x86_64::enable_interrupts();
            }
            return abi::syscall::out_of_memory;
        }
        auto* bytes = static_cast<uint8_t*>(mm::physical_to_virtual(frame));
        for (size_t b = 0; b < x86_64::paging::page_size; ++b) {
            bytes[b] = 0;
        }
        target = free_idx;
        shm_table[target] = {true, key, frame, 0};
        created = true;
    }

    ++shm_table[target].ref_count;
    const uintptr_t phys_frame = shm_table[target].frame;
    if (had_irqs) {
        x86_64::enable_interrupts();
    }

    if (!space.map_shared_user(phys_frame, static_cast<uint32_t>(target), vaddr)) {
        shm_release_slot(static_cast<uint32_t>(target));
        return abi::syscall::out_of_memory;
    }

    gui::desktop::debug_log("IPC shm_open: key=%u frame=%p vaddr=%p (%s, ref=%u)",
                            static_cast<unsigned>(key), reinterpret_cast<void*>(phys_frame),
                            reinterpret_cast<void*>(vaddr), created ? "new" : "attach",
                            static_cast<unsigned>(shm_table[target].ref_count));
    return static_cast<intptr_t>(vaddr);
}

void shm_release_slot(uint32_t slot_id) {
    if (slot_id >= max_shm_segments) {
        return;
    }
    const bool had_irqs = x86_64::interrupts_enabled();
    x86_64::disable_interrupts();

    ShmSlot& slot = shm_table[slot_id];
    if (slot.used && slot.ref_count > 0) {
        --slot.ref_count;
        if (slot.ref_count == 0) {
            const uintptr_t frame = slot.frame;
            slot = {};
            if (!mm::free_frame(frame)) {
                kprintf_log(LogLevel::ERROR, "Cannot release IPC shared memory frame.\n");
                x86_64::halt();
            }
        }
    }

    if (had_irqs) {
        x86_64::enable_interrupts();
    }
}

void cleanup_process(task::Process& proc) {
    for (size_t i = 0; i < max_semaphores; ++i) {
        while (proc.ipc_sem_refs[i] > 0) {
            (void)sem_close(proc, static_cast<intptr_t>(i));
        }
    }
}

}

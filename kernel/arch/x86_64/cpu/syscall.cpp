#include <arch/x86_64/cpu/syscall.hpp>
#include <arch/x86_64/cpu/gdt.hpp>
#include <arch/x86_64/cpu/isr.hpp>
#include <arch/x86_64/cpu/scheduler.hpp>
#include <arch/x86_64/io.hpp>
#include <condr/syscall.h>
#include <fs/fd.hpp>
#include <nord/errno.hpp>
#include <arch/x86_64/dev/keyboard.hpp>
#include <fs/nvmfs.hpp>
#include <ipc/ipc.hpp>
#include <lib/print.hpp>
#include <mm/address_space.hpp>
#include <mm/heap.hpp>
#include <process/process.hpp>
#include <process/signals.hpp>

extern "C" void syscall_entry();

namespace nord::arch::syscall {

// Syscall IDs, the public ABI version and shared limits come from the single
// source of truth in <condr/syscall.h>. These aliases only give the internal
// buffer names the same values the public header documents.
static constexpr usize MAX_WRITE_SIZE = CONDR_MAX_LEGACY_WRITE;
static constexpr usize MAX_FD_IO = CONDR_MAX_FD_IO;
static constexpr usize MAX_FD_PATH = CONDR_MAX_FD_PATH;
static constexpr usize MAX_READ_CHAR_SIZE = CONDR_MAX_READ_CHAR;
static constexpr usize MAX_SERVICE_NAME = CONDR_MAX_SERVICE_NAME;
static constexpr usize MAX_SPAWN_PATH = CONDR_MAX_SPAWN_PATH;
static constexpr usize MAX_SPAWN_VECTOR = CONDR_MAX_SPAWN_VECTOR;
static constexpr usize MAX_SPAWN_BYTES = CONDR_MAX_SPAWN_BYTES;

struct SpawnCopy {
    char bytes[MAX_SPAWN_BYTES];
    usize used;
    const char* argv[MAX_SPAWN_VECTOR + 1];
    const char* envp[MAX_SPAWN_VECTOR + 1];
};

static bool copy_user_string(mm::address_space::AddressSpace& space, vaddr_t source,
                             char* destination, usize capacity, usize& length) {
    if (!source) return false;
    for (usize i = 0; i < capacity; ++i) {
        char character = 0;
        if (!mm::address_space::copy_from_user(space, &character, source + i, 1))
            return false;
        destination[i] = character;
        if (!character) {
            length = i;
            return true;
        }
    }
    return false;
}

namespace err = nord::errno;

static i64 fd_write_user(Registers* registers, mm::address_space::AddressSpace* space) {
    if (!space) return err::make(err::EFAULT);
    auto* table = scheduler::current_fd_table();
    if (!table) return err::make(err::EBADF);
    if (registers->rdi > 0x7FFFFFFFULL) return err::make(err::EBADF);
    const i32 descriptor = static_cast<i32>(registers->rdi);
    usize count = registers->rdx;
    if (count > MAX_FD_IO) count = MAX_FD_IO;
    char buffer[MAX_FD_IO];
    if (count && !mm::address_space::copy_from_user(*space, buffer, registers->rsi, count))
        return err::make(err::EFAULT);
    return fs::fd::write(table, descriptor, buffer, count);
}

static i64 fd_read_user(Registers* registers, mm::address_space::AddressSpace* space) {
    if (!space) return err::make(err::EFAULT);
    auto* table = scheduler::current_fd_table();
    if (!table) return err::make(err::EBADF);
    if (registers->rdi > 0x7FFFFFFFULL) return err::make(err::EBADF);
    const i32 descriptor = static_cast<i32>(registers->rdi);
    usize count = registers->rdx;
    if (count > MAX_FD_IO) count = MAX_FD_IO;
    // Validate the whole destination, including write permission, before
    // reading. A bad buffer must fail without consuming data or advancing a
    // file offset, and before a blocking stdin read parks the task.
    if (count && !mm::address_space::validate_user_write(
            *space, registers->rsi, count))
        return err::make(err::EFAULT);
    char buffer[MAX_FD_IO];
    const i64 result = fs::fd::read(table, descriptor, buffer, count);
    if (result < 0) return result;
    if (result && !mm::address_space::copy_to_user(*space, registers->rsi,
                                                   buffer, static_cast<usize>(result)))
        return err::make(err::EFAULT);
    return result;
}

static bool copy_user_vector(mm::address_space::AddressSpace& space,
                             vaddr_t user_vector, SpawnCopy& copy,
                             const char* (&vector)[MAX_SPAWN_VECTOR + 1]) {
    if (!user_vector) {
        vector[0] = nullptr;
        return true;
    }
    for (usize count = 0; count <= MAX_SPAWN_VECTOR; ++count) {
        u64 pointer = 0;
        if (!mm::address_space::copy_from_user(
                space, &pointer, user_vector + count * sizeof(u64), sizeof(pointer)))
            return false;
        if (!pointer) {
            vector[count] = nullptr;
            return true;
        }
        if (count == MAX_SPAWN_VECTOR) return false;
        if (copy.used >= MAX_SPAWN_BYTES) return false;
        usize length = 0;
        char* destination = copy.bytes + copy.used;
        if (!copy_user_string(space, pointer, destination,
                              MAX_SPAWN_BYTES - copy.used, length)) return false;
        vector[count] = destination;
        copy.used += length + 1;
    }
    return false;
}

static bool read_service_name(mm::address_space::AddressSpace* space,
                              Registers* registers, char (&name)[MAX_SERVICE_NAME]) {
    const usize size = registers->rsi;
    if (!space || !size || size >= sizeof(name)
        || !mm::address_space::copy_from_user(*space, name, registers->rdi, size)) return false;
    name[size] = '\0';
    return true;
}

void dispatch(Registers* registers) {
    if (registers->rax == SYS_WRITE) {
        auto* space = scheduler::current_address_space();
        // The historical ABI is write(buffer, count) with the buffer in RDI.
        // A descriptor-style write(fd, buffer, count) puts a small descriptor
        // in RDI and a user pointer in RSI; the two forms cannot overlap.
        if (space && registers->rdi < fs::fd::MAX_FDS
            && registers->rsi >= space->user_base
            && registers->rsi < space->user_limit) {
            registers->rax = static_cast<u64>(fd_write_user(registers, space));
            return;
        }
        const usize size = registers->rsi;
        char buffer[MAX_WRITE_SIZE];
        if (!space || size > sizeof(buffer)
            || !mm::address_space::copy_from_user(*space, buffer, registers->rdi, size)) {
            registers->rax = static_cast<u64>(CONDR_SYSCALL_FAILURE);
            return;
        }
        for (usize i = 0; i < size; ++i) kprintf("%c", buffer[i]);
        registers->rax = size;
        return;
    }
    if (registers->rax == SYS_OPEN) {
        auto* space = scheduler::current_address_space();
        auto* table = scheduler::current_fd_table();
        if (!space || !table) {
            registers->rax = static_cast<u64>(err::make(err::EBADF));
            return;
        }
        if (registers->rsi > 0xFFFFFFFFULL || registers->rdx > 0xFFFFFFFFULL) {
            registers->rax = static_cast<u64>(err::make(err::EINVAL));
            return;
        }
        char path[MAX_FD_PATH];
        usize length = 0;
        if (!copy_user_string(*space, registers->rdi, path, sizeof(path), length)) {
            registers->rax = static_cast<u64>(err::make(err::EFAULT));
            return;
        }
        if (!length) {
            registers->rax = static_cast<u64>(err::make(err::ENOENT));
            return;
        }
        const fs::fd::Fd descriptor = fs::fd::open(
            table, path, static_cast<u32>(registers->rsi),
            static_cast<u32>(registers->rdx));
        registers->rax = static_cast<u64>(static_cast<i64>(descriptor));
        return;
    }
    if (registers->rax == SYS_CLOSE) {
        auto* table = scheduler::current_fd_table();
        if (!table || registers->rdi > 0x7FFFFFFFULL) {
            registers->rax = static_cast<u64>(err::make(err::EBADF));
            return;
        }
        registers->rax = static_cast<u64>(fs::fd::close(
            table, static_cast<fs::fd::Fd>(registers->rdi)));
        return;
    }
    if (registers->rax == SYS_READ) {
        auto* space = scheduler::current_address_space();
        registers->rax = static_cast<u64>(fd_read_user(registers, space));
        return;
    }
    if (registers->rax == SYS_FD_WRITE) {
        auto* space = scheduler::current_address_space();
        registers->rax = static_cast<u64>(fd_write_user(registers, space));
        return;
    }
    if (registers->rax == SYS_DUP) {
        auto* table = scheduler::current_fd_table();
        if (!table || registers->rdi > 0x7FFFFFFFULL) {
            registers->rax = static_cast<u64>(err::make(err::EBADF));
            return;
        }
        const fs::fd::Fd descriptor = fs::fd::dup(
            table, static_cast<fs::fd::Fd>(registers->rdi));
        registers->rax = static_cast<u64>(static_cast<i64>(descriptor));
        return;
    }
    if (registers->rax == SYS_KILL) {
        registers->rax = static_cast<u64>(process::signals::kill(
            static_cast<i64>(registers->rdi), static_cast<i64>(registers->rsi)));
        return;
    }
    if (registers->rax == SYS_EXIT) {
        scheduler::mark_current_exited(static_cast<i32>(registers->rdi));
        registers->rax = 0;
        return;
    }
    auto* space = scheduler::current_address_space();
    if (registers->rax == SYS_BRK) {
        vaddr_t result = 0;
        if (!space || !mm::address_space::brk(*space, registers->rdi, result)) {
            registers->rax = static_cast<u64>(CONDR_SYSCALL_FAILURE);
            return;
        }
        registers->rax = result;
        return;
    }
    if (registers->rax == SYS_MMAP) {
        if (!space) {
            registers->rax = static_cast<u64>(CONDR_SYSCALL_FAILURE);
            return;
        }
        // Standard argument order is addr, length, prot, flags. A bare
        // mmap(length) call (length in RDI, zero RSI) is also accepted.
        vaddr_t hint = registers->rdi;
        usize length = registers->rsi;
        if (!length && hint) {
            length = hint;
            hint = 0;
        }
        // prot and flags are 32-bit ABI values; reject instead of silently
        // truncating any unsupported high bits.
        if (registers->rdx > 0xFFFFFFFFULL || registers->r10 > 0xFFFFFFFFULL) {
            registers->rax = static_cast<u64>(CONDR_SYSCALL_FAILURE);
            return;
        }
        vaddr_t result = 0;
        if (!mm::address_space::mmap(*space, hint, length,
                                     static_cast<u32>(registers->rdx),
                                     static_cast<u32>(registers->r10), result)) {
            registers->rax = static_cast<u64>(CONDR_SYSCALL_FAILURE);
            return;
        }
        registers->rax = result;
        return;
    }
    if (registers->rax == SYS_WAIT) {
        const vaddr_t status_out = registers->rsi;
        i32 status = 0;
        // Validate the user pointer before blocking: a bad buffer fails
        // immediately instead of sleeping first.
        if (!space || !status_out
            || !mm::address_space::copy_to_user(*space, status_out, &status, sizeof(status))) {
            registers->rax = static_cast<u64>(CONDR_SYSCALL_FAILURE);
            return;
        }
        u32 child_id = 0;
        if (!scheduler::wait(static_cast<i32>(registers->rdi), status, child_id)) {
            registers->rax = static_cast<u64>(err::make(err::ECHILD));
            return;
        }
        if (!mm::address_space::copy_to_user(*space, status_out, &status, sizeof(status))) {
            registers->rax = static_cast<u64>(CONDR_SYSCALL_FAILURE);
            return;
        }
        registers->rax = child_id;
        return;
    }
    if (registers->rax == SYS_SLEEP_MS) {
        scheduler::sleep_ms(registers->rdi);
        registers->rax = 0;
        return;
    }
    if (registers->rax == SYS_SPAWN) {
        if (!space) {
            registers->rax = static_cast<u64>(CONDR_SYSCALL_FAILURE);
            return;
        }
        auto* copy = static_cast<SpawnCopy*>(mm::heap::kmalloc(sizeof(SpawnCopy)));
        if (!copy) {
            registers->rax = static_cast<u64>(CONDR_SYSCALL_FAILURE);
            return;
        }
        copy->used = 0;
        char path[MAX_SPAWN_PATH];
        usize path_length = 0;
        bool ok = copy_user_string(*space, registers->rdi, path, sizeof(path), path_length)
            && path_length > 0
            && copy_user_vector(*space, registers->rsi, *copy, copy->argv)
            && copy_user_vector(*space, registers->rdx, *copy, copy->envp);
        u32 pid = 0;
        if (ok) ok = process::spawn(path, copy->argv, copy->envp, pid);
        mm::heap::kfree(copy);
        registers->rax = ok ? pid : static_cast<u64>(CONDR_SYSCALL_FAILURE);
        return;
    }
    if (registers->rax == SYS_SERVICE_REGISTER || registers->rax == SYS_SERVICE_CONNECT) {
        char name[MAX_SERVICE_NAME];
        if (!read_service_name(space, registers, name)) {
            registers->rax = static_cast<u64>(CONDR_SYSCALL_FAILURE);
            return;
        }
        ipc::Handle handle;
        ipc::Error error;
        bool success;
        if (registers->rax == SYS_SERVICE_REGISTER) {
            nvmfs::NodeId node_id;
            nvmfs::Error fs_error;
            if (!nvmfs::create(nvmfs::NodeType::service, name, 0, node_id, fs_error)) {
                registers->rax = static_cast<u64>(CONDR_SYSCALL_FAILURE);
                return;
            }
            success = ipc::register_service(scheduler::current_id(), name, node_id, handle, error);
            if (!success) {
                nvmfs::Error cleanup_error;
                nvmfs::erase(node_id, cleanup_error);
            }
        } else {
            success = ipc::connect(scheduler::current_id(), name, handle, error);
        }
        registers->rax = success ? handle : static_cast<u64>(CONDR_SYSCALL_FAILURE);
        return;
    }
    if (registers->rax == SYS_SERVICE_ACCEPT) {
        ipc::Handle handle;
        ipc::Error error;
        registers->rax = ipc::accept(scheduler::current_id(), registers->rdi, handle, error)
            ? handle : static_cast<u64>(err::make(err::EAGAIN));
        return;
    }
    if (registers->rax == SYS_IPC_SEND) {
        const usize size = registers->rdx;
        u8 buffer[64];
        if (!space || size > sizeof(buffer)
            || !mm::address_space::copy_from_user(*space, buffer, registers->rsi, size)) {
            registers->rax = static_cast<u64>(CONDR_SYSCALL_FAILURE);
            return;
        }
        ipc::Error error;
        registers->rax = ipc::send(scheduler::current_id(), registers->rdi,
                                   buffer, size, error)
            ? size : static_cast<u64>(err::make(err::EAGAIN));
        return;
    }
    if (registers->rax == SYS_IPC_RECEIVE) {
        if (!space || registers->rdx < CONDR_MAX_IPC_BYTES) {
            registers->rax = static_cast<u64>(err::make(err::EMSGSIZE));
            return;
        }
        // Validate the whole output range before dequeuing. A later copy
        // failure would otherwise lose the message and violate the ABI.
        if (!mm::address_space::validate_user_write(
                *space, registers->rsi, CONDR_MAX_IPC_BYTES)) {
            registers->rax = static_cast<u64>(CONDR_SYSCALL_FAILURE);
            return;
        }
        ipc::Message message{};
        ipc::Error error;
        if (!ipc::receive_blocking(scheduler::current_id(), registers->rdi,
                                   message, error)) {
            registers->rax = static_cast<u64>(err::make(err::EAGAIN));
            return;
        }
        if (!mm::address_space::copy_to_user(*space, registers->rsi,
                                             message.bytes, message.size)) {
            registers->rax = static_cast<u64>(CONDR_SYSCALL_FAILURE);
            return;
        }
        registers->rax = message.size;
        return;
    }
    if (registers->rax == SYS_READ_CHAR) {
        const usize capacity = registers->rsi;
        char scratch = 0;
        // Validate the user pointer before blocking: a bad buffer fails
        // immediately instead of sleeping first.
        if (!space || capacity < 1 || capacity > MAX_READ_CHAR_SIZE
            || !mm::address_space::copy_to_user(*space, registers->rdi, &scratch, 1)) {
            registers->rax = static_cast<u64>(CONDR_SYSCALL_FAILURE);
            return;
        }
        char character = 0;
        // Returns false (-11) when this task does not hold keyboard focus.
        if (!keyboard::read_char_for_task(scheduler::current_id(), character)) {
            registers->rax = static_cast<u64>(err::make(err::EAGAIN));
            return;
        }
        if (!mm::address_space::copy_to_user(*space, registers->rdi, &character, 1)) {
            registers->rax = static_cast<u64>(CONDR_SYSCALL_FAILURE);
            return;
        }
        registers->rax = 1;
        return;
    }
    if (registers->rax == SYS_KBD_FOCUS) {
        // rdi != 0: take keyboard focus. rdi == 0: return it to the console.
        const u32 id = scheduler::current_id();
        const bool ok = registers->rdi != 0 ? keyboard::request_focus(id)
                                            : keyboard::release_focus(id);
        registers->rax = ok ? 0 : static_cast<u64>(err::make(err::EAGAIN));
        return;
    }
    registers->rax = static_cast<u64>(err::make(err::ENOSYS));
}

static constexpr u32 MSR_EFER = 0xC0000080;
static constexpr u32 MSR_STAR = 0xC0000081;
static constexpr u32 MSR_LSTAR = 0xC0000082;
static constexpr u32 MSR_FMASK = 0xC0000084;
static constexpr u64 EFER_SCE = 1ULL << 0;
static constexpr u64 FMASK_VALUE = 0x0000000000044700ULL;

static bool g_syscall_enabled;

bool init() {
    u32 eax = 0;
    u32 ebx = 0;
    u32 ecx = 0;
    u32 edx = 0;
    cpuid(0x80000000, 0, eax, ebx, ecx, edx);
    if (eax < 0x80000001) return false;
    cpuid(0x80000001, 0, eax, ebx, ecx, edx);
    if (!(edx & (1U << 11))) return false;

    u64 efer = rdmsr(MSR_EFER);
    efer |= EFER_SCE;
    wrmsr(MSR_EFER, efer);
    if (!(rdmsr(MSR_EFER) & EFER_SCE)) return false;

    const u64 star = (static_cast<u64>(gdt::USER_DATA - 8) << 48)
                   | (static_cast<u64>(gdt::KERNEL_CODE) << 32);
    wrmsr(MSR_STAR, star);
    if (rdmsr(MSR_STAR) != star) return false;

    const u64 entry = reinterpret_cast<u64>(&syscall_entry);
    wrmsr(MSR_LSTAR, entry);
    if (rdmsr(MSR_LSTAR) != entry) return false;

    wrmsr(MSR_FMASK, FMASK_VALUE);
    if (rdmsr(MSR_FMASK) != FMASK_VALUE) return false;

    g_syscall_enabled = true;
    return true;
}

bool enabled() { return g_syscall_enabled; }

extern "C" Registers* syscall_entry_dispatch(Registers* registers) {
    isr_entry_probe_check();
    auto* space = scheduler::current_address_space();
    if (space && !user_return_context_valid(*space, *registers)) {
        scheduler::mark_current_exited(128 + 13);
        return scheduler::schedule(registers);
    }
    dispatch(registers);
    return scheduler::schedule(registers);
}

static bool canonical_address(u64 address) {
    const u64 high = address >> 47;
    return high == 0 || high == 0x1FFFFULL;
}

bool user_return_context_valid(const mm::address_space::AddressSpace& space,
                               const Registers& frame) {
    if (frame.cs != gdt::USER_CODE || frame.ss != gdt::USER_DATA) return false;
    if (!canonical_address(frame.rip) || !canonical_address(frame.rsp)) return false;
    if (frame.rip < space.user_base || frame.rip >= space.user_limit) return false;
    if (frame.rsp <= space.user_base || frame.rsp >= space.user_limit) return false;
    return true;
}

void sanitize_user_rflags(Registers& frame) {
    // Never return to Ring 3 with IOPL, NT, VM, RF or AC set. The reserved
    // bit 1 must stay set for architectural RFLAGS compatibility. DF is part
    // of the mask so a user that set it keeps it across every entry path.
    constexpr u64 USER_FLAG_MASK = 0x0000000000000FD7ULL;
    frame.rflags = (frame.rflags & USER_FLAG_MASK) | 0x2;
}

extern "C" u64 syscall_return_check(Registers* frame) {
    if (!frame) return 0;
    auto* space = scheduler::current_address_space();
    if (!space) return 0;
    if (!user_return_context_valid(*space, *frame)) {
        // SYSRETQ and IRETQ would both fault on this frame. Retire the task
        // and return a different frame to the entry stub instead.
        scheduler::mark_current_exited(128 + 13);
        Registers* next = scheduler::schedule(frame);
        asm volatile("mov %0, %%rdx" :: "r"(next) : "rdx");
        return 2;
    }
    sanitize_user_rflags(*frame);
    return 1;
}

}
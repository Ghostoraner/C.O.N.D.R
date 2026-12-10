#pragma once
#include <arch/x86_64/cpu/idt.hpp>
#include <mm/address_space.hpp>

namespace nord::arch::syscall {

// Programs the x86-64 SYSCALL/SYSRET MSRs. Returns false when the CPU does
// not support the instructions or an MSR write did not stick.
bool init();
bool enabled();

// Shared dispatcher used by both int 0x80 and the SYSCALL entry point.
void dispatch(Registers* registers);

// Pure check used by the return path and tests. A valid frame must use the
// user selectors and have canonical RIP/RSP inside this address space.
bool user_return_context_valid(const mm::address_space::AddressSpace& space,
                               const Registers& frame);

// Applies the user-visible RFLAGS policy before returning to Ring 3. Only the
// architecturally safe user flags are preserved (including DF); IOPL, NT, VM,
// RF and AC are cleared and bit 1 is forced on.
void sanitize_user_rflags(Registers& frame);

// Called by syscall_entry.asm after the dispatcher/scheduler.
// 0 = use IRETQ, 1 = use SYSRETQ, 2 = frame replaced (new frame in RDX).
extern "C" u64 syscall_return_check(Registers* frame);

}
#pragma once
#include <arch/x86_64/cpu/idt.hpp>

namespace nord::arch::syscall {

// Programs the x86-64 SYSCALL/SYSRET MSRs. Returns false when the CPU does
// not support the instructions or an MSR write did not stick.
bool init();
bool enabled();

// Shared dispatcher used by both int 0x80 and the SYSCALL entry point.
void dispatch(Registers* registers);

}
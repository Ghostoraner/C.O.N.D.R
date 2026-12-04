#pragma once
#include <nord/types.hpp>

namespace nord::arch::cpu {

constexpr usize MAX_CPUS = 1;

// State touched by the SYSCALL entry/exit path. The layout is mirrored by
// syscall_entry.asm; keep the offsets in sync.
struct PerCpu {
    u64 syscall_user_rsp;
    u64 syscall_stack_top;
    u64 nmi_probe;
};

extern "C" PerCpu g_cpu0;

// Only CPU 0 exists today. Moving to SMP requires selecting the structure
// through a real per-CPU mechanism (for example an MSR-based GS base) and
// duplicating the TSS/IST stacks; these globals must not be shared then.
PerCpu& current();
PerCpu& at(usize index);
usize count();

}

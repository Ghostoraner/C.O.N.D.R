#pragma once
#include <nord/types.hpp>

namespace nord::process::signals {

// Minimal signal set for the first POSIX-like iteration. Only default actions
// are implemented: every supported signal terminates the receiving process.
enum class Signal : u32 {
    interrupt = 2,
    kill      = 9,
    terminate = 15,
};

constexpr u32 SIGINT  = static_cast<u32>(Signal::interrupt);
constexpr u32 SIGKILL = static_cast<u32>(Signal::kill);
constexpr u32 SIGTERM = static_cast<u32>(Signal::terminate);

constexpr u32 bit(u32 number) { return number < 32 ? (1u << number) : 0u; }

bool supported(u32 number);

// Returns the highest-priority pending signal (SIGKILL first, then SIGINT,
// then SIGTERM), or 0 when the mask is empty.
u32 first_pending(u32 pending_mask);

// Sends `signal` to `pid` on behalf of `sender`. A sender id of 0 represents
// the kernel and bypasses the ownership check (used by Ctrl+C).
i64 send(u32 sender, i64 pid, i64 signal);

// Sends a signal on behalf of the calling task.
i64 kill(i64 pid, i64 signal);

// Single foreground process tracked by the shell for Ctrl+C delivery.
void set_foreground(u32 pid);
void clear_foreground(u32 pid);
u32 foreground();
bool interrupt_foreground();

}

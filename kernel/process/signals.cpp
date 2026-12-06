#include <process/signals.hpp>
#include <arch/x86_64/cpu/scheduler.hpp>
#include <nord/errno.hpp>

namespace nord::process::signals {

namespace err = nord::errno;

static u32 g_foreground_pid;

bool supported(u32 number) {
    return number == SIGINT || number == SIGKILL || number == SIGTERM;
}

u32 first_pending(u32 pending_mask) {
    static constexpr u32 PRIORITY[] = {SIGKILL, SIGINT, SIGTERM};
    for (u32 signal : PRIORITY)
        if (pending_mask & bit(signal)) return signal;
    return 0;
}

i64 send(u32 sender, i64 pid, i64 signal) {
    if (signal < 0 || signal > 0x7FFFFFFFLL) return err::make(err::EINVAL);
    const u32 number = static_cast<u32>(signal);
    if (number != 0 && !supported(number)) return err::make(err::EINVAL);

    if (pid <= 0 || pid > 0xFFFFFFFFLL) return err::make(err::ESRCH);
    const u32 target_id = static_cast<u32>(pid);

    arch::scheduler::SignalTarget target{};
    if (!arch::scheduler::signal_target(target_id, target)
        || target.state == arch::scheduler::State::zombie)
        return err::make(err::ESRCH);

    // Without credentials, the ownership model is deliberately conservative:
    // a task may signal itself or one of its direct children. The kernel
    // (sender 0) may target any live process for terminal-generated signals.
    if (sender != 0 && sender != target_id && target.parent != sender)
        return err::make(err::EPERM);

    if (number == 0) return 0;

    if (!arch::scheduler::post_signal(target_id, bit(number)))
        return err::make(err::ESRCH);
    return 0;
}

i64 kill(i64 pid, i64 signal) {
    return send(arch::scheduler::current_id(), pid, signal);
}

void set_foreground(u32 pid) {
    g_foreground_pid = pid;
}

void clear_foreground(u32 pid) {
    if (g_foreground_pid == pid) g_foreground_pid = 0;
}

u32 foreground() {
    return g_foreground_pid;
}

bool interrupt_foreground() {
    const u32 pid = g_foreground_pid;
    if (!pid) return false;
    const i64 result = send(0, static_cast<i64>(pid), SIGINT);
    if (result == err::make(err::ESRCH) && g_foreground_pid == pid)
        g_foreground_pid = 0;
    return result == 0;
}

}

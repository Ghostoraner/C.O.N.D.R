#pragma once

/* Minimal user-space system-call and signal definitions for C.O.N.D.R. */

#define COND_R_SYS_KILL 20

#define SIGINT  2
#define SIGKILL 9
#define SIGTERM 15

static inline long condr_syscall(long number, long a, long b, long c) {
    (void)c;
    long result;
    __asm__ volatile("syscall"
                     : "=a"(result)
                     : "a"(number), "D"(a), "S"(b)
                     : "rcx", "r11", "memory");
    return result;
}

/* Returns 0 on success or a negated errno value. Signal 0 only checks that the
 * process exists and that the caller may signal it. */
static inline int kill(int pid, int signal) {
    return (int)condr_syscall(COND_R_SYS_KILL, pid, signal, 0);
}

#pragma once

/*
 * Public user-space system-call and signal interface for C.O.N.D.R.
 *
 * All numeric constants come from <condr/syscall.h>, the shared kernel/user
 * ABI header. This file only provides thin inline wrappers around the x86_64
 * SYSCALL instruction; it contains no independent ABI definitions.
 *
 * Calling convention: number in RAX, arguments in RDI, RSI, RDX, R10, R8, R9,
 * result in RAX. RCX and R11 are clobbered by the instruction. Errors are
 * negative values whose magnitude is a CONDR_Exxx errno (for example
 * -CONDR_EBADF). The historical syscalls also use CONDR_SYSCALL_FAILURE (-1).
 */

#include <condr/syscall.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Signals are part of the public ABI. */
#define SIGINT  CONDR_SIGINT
#define SIGKILL CONDR_SIGKILL
#define SIGTERM CONDR_SIGTERM

static inline long condr_syscall6(long number,
                                  long argument1, long argument2, long argument3,
                                  long argument4, long argument5, long argument6) {
    register long r10 __asm__("r10") = argument4;
    register long r8 __asm__("r8") = argument5;
    register long r9 __asm__("r9") = argument6;
    long result;
    __asm__ volatile("syscall"
                     : "=a"(result)
                     : "a"(number), "D"(argument1), "S"(argument2), "d"(argument3),
                       "r"(r10), "r"(r8), "r"(r9)
                     : "rcx", "r11", "memory");
    return result;
}

static inline long condr_syscall(long number, long argument1, long argument2,
                                 long argument3) {
    return condr_syscall6(number, argument1, argument2, argument3, 0, 0, 0);
}

/* Legacy console write: write(buffer, count). */
static inline long condr_legacy_write(const void* buffer, unsigned long count) {
    return condr_syscall(SYS_WRITE, (long)buffer, (long)count, 0);
}

/* Descriptor I/O. */
static inline long condr_open(const char* path, unsigned long flags,
                              unsigned long mode) {
    return condr_syscall(SYS_OPEN, (long)path, (long)flags, (long)mode);
}

static inline long condr_close(long descriptor) {
    return condr_syscall(SYS_CLOSE, descriptor, 0, 0);
}

static inline long condr_read(long descriptor, void* buffer, unsigned long count) {
    return condr_syscall(SYS_READ, descriptor, (long)buffer, (long)count);
}

static inline long condr_write(long descriptor, const void* buffer,
                               unsigned long count) {
    return condr_syscall(SYS_FD_WRITE, descriptor, (long)buffer, (long)count);
}

static inline long condr_dup(long descriptor) {
    return condr_syscall(SYS_DUP, descriptor, 0, 0);
}

/* Process management. */
static inline void condr_exit(int status) {
    (void)condr_syscall(SYS_EXIT, status, 0, 0);
    for (;;) { }
}

static inline long condr_spawn(const char* path, const char* const* argv,
                               const char* const* envp) {
    return condr_syscall(SYS_SPAWN, (long)path, (long)argv, (long)envp);
}

static inline long condr_wait(int pid, int* status) {
    return condr_syscall(SYS_WAIT, pid, (long)status, 0);
}

static inline long condr_sleep_ms(unsigned long milliseconds) {
    return condr_syscall(SYS_SLEEP_MS, (long)milliseconds, 0, 0);
}

/* Returns 0 on success or a negated errno value. Signal 0 only checks that the
 * process exists and that the caller may signal it. */
static inline int kill(int pid, int signal) {
    return (int)condr_syscall(SYS_KILL, pid, signal, 0);
}

/* Memory management. */
static inline void* condr_brk(void* requested) {
    return (void*)condr_syscall(SYS_BRK, (long)requested, 0, 0);
}

static inline void* condr_mmap(void* hint, unsigned long length,
                               unsigned long protection, unsigned long flags) {
    return (void*)condr_syscall6(SYS_MMAP, (long)hint, (long)length,
                                 (long)protection, (long)flags, 0, 0);
}

#ifdef __cplusplus
}
#endif

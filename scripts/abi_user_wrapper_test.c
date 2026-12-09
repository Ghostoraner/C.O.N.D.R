/* Compile-time validation of the public user-space wrapper header. */

#include "condr.h"

int condr_user_wrapper_test(void) {
    long (*syscall6)(long, long, long, long, long, long, long) = condr_syscall6;
    long (*legacy_write)(const void*, unsigned long) = condr_legacy_write;
    long (*open_fn)(const char*, unsigned long, unsigned long) = condr_open;
    long (*close_fn)(long) = condr_close;
    long (*read_fn)(long, void*, unsigned long) = condr_read;
    long (*write_fn)(long, const void*, unsigned long) = condr_write;
    long (*dup_fn)(long) = condr_dup;
    void (*exit_fn)(int) = condr_exit;
    long (*spawn_fn)(const char*, const char* const*, const char* const*) = condr_spawn;
    long (*wait_fn)(int, int*) = condr_wait;
    long (*sleep_fn)(unsigned long) = condr_sleep_ms;
    int (*kill_fn)(int, int) = kill;
    void* (*brk_fn)(void*) = condr_brk;
    void* (*mmap_fn)(void*, unsigned long, unsigned long, unsigned long) = condr_mmap;

    if (!syscall6 || !legacy_write || !open_fn || !close_fn || !read_fn
        || !write_fn || !dup_fn || !exit_fn || !spawn_fn || !wait_fn
        || !sleep_fn || !kill_fn || !brk_fn || !mmap_fn) {
        return 1;
    }
    if (SYS_KILL != 20 || CONDR_SIGKILL != 9)
        return 2;
    if (-CONDR_EBADF != -9)
        return 3;
    return 0;
}

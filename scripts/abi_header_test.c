/* Compile-time validation of <condr/syscall.h> in C and C++ mode. */

#include <condr/syscall.h>

#if defined(__cplusplus)
#define ABI_ASSERT(condition, message) static_assert((condition), message)
#else
#define ABI_ASSERT(condition, message) _Static_assert((condition), message)
#endif

ABI_ASSERT(SYSCALL_ABI_VERSION_MAJOR == 1, "unexpected ABI major version");
ABI_ASSERT(SYSCALL_ABI_VERSION_MINOR == 0, "unexpected ABI minor version");
ABI_ASSERT(SYSCALL_ABI_VERSION == ((1 << 16) | 0), "combined version mismatch");

ABI_ASSERT(SYS_EXIT == 2, "SYS_EXIT ID changed");
ABI_ASSERT(SYS_WRITE == 1, "SYS_WRITE ID changed");
ABI_ASSERT(SYS_READ == 17, "SYS_READ ID changed");
ABI_ASSERT(SYS_OPEN == 15, "SYS_OPEN ID changed");
ABI_ASSERT(SYS_CLOSE == 16, "SYS_CLOSE ID changed");
ABI_ASSERT(SYS_FD_WRITE == 18, "SYS_FD_WRITE ID changed");
ABI_ASSERT(SYS_DUP == 19, "SYS_DUP ID changed");
ABI_ASSERT(SYS_KILL == 20, "SYS_KILL ID changed");
ABI_ASSERT(SYS_WAIT == 10, "SYS_WAIT ID changed");
ABI_ASSERT(SYS_SPAWN == 12, "SYS_SPAWN ID changed");
ABI_ASSERT(SYS_BRK == 13, "SYS_BRK ID changed");
ABI_ASSERT(SYS_MMAP == 14, "SYS_MMAP ID changed");

ABI_ASSERT(SYS_ID_LAST_ASSIGNED == 20, "implemented syscall range changed");
ABI_ASSERT(SYS_ID_RESERVED_FIRST == 21, "reserved range changed");

ABI_ASSERT(CONDR_O_RDONLY == 0, "O_RDONLY changed");
ABI_ASSERT(CONDR_O_RDWR == 2, "O_RDWR changed");
ABI_ASSERT(CONDR_O_CREAT == 0x40, "O_CREAT changed");
ABI_ASSERT(CONDR_O_TRUNC == 0x200, "O_TRUNC changed");
ABI_ASSERT(CONDR_PROT_READ == 1, "PROT_READ changed");
ABI_ASSERT(CONDR_PROT_WRITE == 2, "PROT_WRITE changed");
ABI_ASSERT(CONDR_PROT_EXEC == 4, "PROT_EXEC changed");
ABI_ASSERT(CONDR_MAP_PRIVATE == 2, "MAP_PRIVATE changed");
ABI_ASSERT(CONDR_MAP_ANONYMOUS == 0x20, "MAP_ANONYMOUS changed");

ABI_ASSERT(CONDR_SIGINT == 2, "SIGINT changed");
ABI_ASSERT(CONDR_SIGKILL == 9, "SIGKILL changed");
ABI_ASSERT(CONDR_SIGTERM == 15, "SIGTERM changed");

ABI_ASSERT(CONDR_EBADF == 9, "EBADF changed");
ABI_ASSERT(CONDR_EAGAIN == 11, "EAGAIN changed");
ABI_ASSERT(CONDR_EFAULT == 14, "EFAULT changed");
ABI_ASSERT(CONDR_ENOSYS == 38, "ENOSYS changed");
ABI_ASSERT(CONDR_EMSGSIZE == 90, "EMSGSIZE changed");

ABI_ASSERT(CONDR_MAX_FDS == 128, "descriptor limit changed");
ABI_ASSERT(CONDR_MAX_IPC_BYTES == 64, "IPC payload limit changed");

int condr_abi_header_test(void) {
    uint64_t values[] = {
        SYS_WRITE, SYS_EXIT, SYS_SERVICE_REGISTER, SYS_SERVICE_CONNECT,
        SYS_SERVICE_ACCEPT, SYS_IPC_SEND, SYS_IPC_RECEIVE, SYS_READ_CHAR,
        SYS_KBD_FOCUS, SYS_WAIT, SYS_SLEEP_MS, SYS_SPAWN, SYS_BRK, SYS_MMAP,
        SYS_OPEN, SYS_CLOSE, SYS_READ, SYS_FD_WRITE, SYS_DUP, SYS_KILL,
    };
    uint64_t sum = 0;
    unsigned int index;
    for (index = 0; index < sizeof(values) / sizeof(values[0]); ++index)
        sum += values[index];
    return (int)(sum == 210);
}

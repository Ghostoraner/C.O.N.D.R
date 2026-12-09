/*
 * C.O.N.D.R syscall ABI -- shared by the kernel and user-space programs.
 *
 * This header is the single source of truth for syscall numbers, the public
 * ABI version, shared constants and the error convention. It must compile as
 * both C and C++ and must not depend on kernel-only headers.
 *
 * The authoritative human-readable specification lives in docs/USER_MODE.md.
 *
 * ABI stability rules:
 *   - Syscall IDs are permanent. Never renumber or reuse an assigned ID.
 *   - Adding a syscall or a backward-compatible constant bumps MINOR.
 *   - Changing an existing syscall's meaning, arguments or return convention,
 *     or breaking a public structure, bumps MAJOR.
 *   - Obsolete interfaces are marked deprecated before they are removed.
 *
 * Entry points (x86_64):
 *   - Native:  SYSCALL/SYSRET, number in RAX.
 *   - Legacy:  int 0x80, number in RAX. Both paths share one dispatcher.
 *
 * Calling convention (both entry points):
 *   RAX = syscall number (input), result (output)
 *   RDI = argument 1
 *   RSI = argument 2
 *   RDX = argument 3
 *   R10 = argument 4
 *   R8  = argument 5 (reserved; unused by the current ABI)
 *   R9  = argument 6 (reserved; unused by the current ABI)
 *   RCX and R11 are clobbered by the SYSCALL instruction; the kernel restores
 *   them on return. RDI, RSI, RDX, R10, R8, R9 and all other general-purpose
 *   registers are preserved by the kernel.
 *
 * Error convention:
 *   - Newer systems calls (open/close/read/fd write/dup/kill and the
 *     descriptor layer) return a non-negative result or a negated errno:
 *     0 or a positive value on success, -CONDR_Exxx on failure.
 *   - The historical console write, IPC, process, memory and keyboard
 *     syscalls predate that convention. They return a non-negative result on
 *     success, CONDR_SYSCALL_FAILURE (-1) for a generic failure, or one of the
 *     specific negative values documented per syscall in docs/USER_MODE.md.
 *   - A return value in [-4095, -1] is an error. No current syscall returns a
 *     legitimate result in that range.
 */

#ifndef CONDR_SYSCALL_H
#define CONDR_SYSCALL_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ------------------------------------------------------------------------- */
/* ABI version                                                               */
/* ------------------------------------------------------------------------- */

/* Current ABI version. The initial value formalizes the syscall interface as
 * it existed before this header was introduced; no syscall semantics changed
 * when the version was assigned. */
#define SYSCALL_ABI_VERSION_MAJOR 1
#define SYSCALL_ABI_VERSION_MINOR 0

/* Combined version, useful for logging and compatibility checks. */
#define SYSCALL_ABI_VERSION \
    ((SYSCALL_ABI_VERSION_MAJOR << 16) | SYSCALL_ABI_VERSION_MINOR)

/* ------------------------------------------------------------------------- */
/* Syscall IDs                                                               */
/* ------------------------------------------------------------------------- */

/* Every ID below is part of the stable public ABI. IDs 1-20 are implemented.
 * ID 0 is invalid. IDs 21-63 are reserved for future syscalls and must not be
 * assigned a meaning outside an ABI revision. The highest assigned ID is 20. */
#define SYS_INVALID_ID           0

#define SYS_WRITE                1  /* legacy console write or fd write   */
#define SYS_EXIT                 2
#define SYS_SERVICE_REGISTER     3
#define SYS_SERVICE_CONNECT      4
#define SYS_SERVICE_ACCEPT       5
#define SYS_IPC_SEND             6
#define SYS_IPC_RECEIVE          7
#define SYS_READ_CHAR            8
#define SYS_KBD_FOCUS            9
#define SYS_WAIT                 10
#define SYS_SLEEP_MS             11
#define SYS_SPAWN                12
#define SYS_BRK                  13
#define SYS_MMAP                 14
#define SYS_OPEN                 15
#define SYS_CLOSE                16
#define SYS_READ                 17
#define SYS_FD_WRITE             18
#define SYS_DUP                  19
#define SYS_KILL                 20

#define SYS_ID_FIRST             1
#define SYS_ID_LAST_ASSIGNED     20
#define SYS_ID_RESERVED_FIRST    21
#define SYS_ID_RESERVED_LAST     63

/* ------------------------------------------------------------------------- */
/* Shared limits                                                             */
/* ------------------------------------------------------------------------- */

/* Maximum number of descriptors in a per-process table. */
#define CONDR_MAX_FDS            128

/* Descriptor I/O maximum accepted by the dispatcher in one call. Larger
 * counts are clamped, not rejected, for descriptors. */
#define CONDR_MAX_FD_IO          4096

/* Legacy SYS_WRITE console buffer maximum. */
#define CONDR_MAX_LEGACY_WRITE   256

/* Maximum keyboard read capacity accepted by SYS_READ_CHAR. */
#define CONDR_MAX_READ_CHAR      256

/* Maximum descriptor path length accepted by the dispatcher (including NUL).
 * The underlying NVMFS layer further limits names to 47 bytes. */
#define CONDR_MAX_FD_PATH        64

/* Service name limits. */
#define CONDR_MAX_SERVICE_NAME   24

/* Spawn limits. */
#define CONDR_MAX_SPAWN_PATH     64
#define CONDR_MAX_SPAWN_VECTOR   64
#define CONDR_MAX_SPAWN_BYTES    4096

/* IPC message maximum payload size. */
#define CONDR_MAX_IPC_BYTES      64

/* Invalid descriptor value returned by the descriptor layer on some paths. */
#define CONDR_INVALID_FD         (-1)

/* Generic failure used by the historical (pre-errno) syscalls. */
#define CONDR_SYSCALL_FAILURE    (-1)

/* ------------------------------------------------------------------------- */
/* File open flags (SYS_OPEN)                                                */
/* ------------------------------------------------------------------------- */

#define CONDR_O_RDONLY           0x0000
#define CONDR_O_WRONLY           0x0001
#define CONDR_O_RDWR             0x0002
#define CONDR_O_ACCMODE          0x0003
#define CONDR_O_CREAT            0x0040
#define CONDR_O_EXCL             0x0080
#define CONDR_O_TRUNC            0x0200
#define CONDR_O_APPEND           0x0400

#define CONDR_O_ALLOWED \
    (CONDR_O_ACCMODE | CONDR_O_CREAT | CONDR_O_EXCL | CONDR_O_TRUNC | CONDR_O_APPEND)

/* ------------------------------------------------------------------------- */
/* mmap protection and flags (SYS_MMAP)                                      */
/* ------------------------------------------------------------------------- */

#define CONDR_PROT_NONE          0x0
#define CONDR_PROT_READ          0x1
#define CONDR_PROT_WRITE         0x2
#define CONDR_PROT_EXEC          0x4
#define CONDR_PROT_ALLOWED       (CONDR_PROT_READ | CONDR_PROT_WRITE | CONDR_PROT_EXEC)

#define CONDR_MAP_PRIVATE        0x02
#define CONDR_MAP_ANONYMOUS      0x20
#define CONDR_MAP_ALLOWED        (CONDR_MAP_PRIVATE | CONDR_MAP_ANONYMOUS)

/* ------------------------------------------------------------------------- */
/* Signals (SYS_KILL)                                                        */
/* ------------------------------------------------------------------------- */

#define CONDR_SIGINT             2
#define CONDR_SIGKILL            9
#define CONDR_SIGTERM            15

/* ------------------------------------------------------------------------- */
/* Public errno values                                                       */
/* ------------------------------------------------------------------------- */

/* These values form the public error ABI. Syscalls following the errno
 * convention return the negated value (for example -CONDR_EBADF). The kernel
 * derives nord::errno from these definitions. */
#define CONDR_EPERM              1
#define CONDR_ENOENT             2
#define CONDR_ESRCH              3
#define CONDR_EINTR              4
#define CONDR_EIO                5
#define CONDR_ENXIO              6
#define CONDR_E2BIG              7
#define CONDR_ENOEXEC            8
#define CONDR_EBADF              9
#define CONDR_ECHILD             10
#define CONDR_EAGAIN             11
#define CONDR_ENOMEM             12
#define CONDR_EACCES             13
#define CONDR_EFAULT             14
#define CONDR_EBUSY              16
#define CONDR_EEXIST             17
#define CONDR_EXDEV              18
#define CONDR_ENODEV             19
#define CONDR_ENOTDIR            20
#define CONDR_EISDIR             21
#define CONDR_EINVAL             22
#define CONDR_ENFILE             23
#define CONDR_EMFILE             24
#define CONDR_ENOTTY             25
#define CONDR_EFBIG              27
#define CONDR_ENOSPC             28
#define CONDR_ESPIPE             29
#define CONDR_EROFS              30
#define CONDR_EPIPE              32
#define CONDR_ENAMETOOLONG        36
#define CONDR_ENOSYS             38
#define CONDR_EMSGSIZE           90
#define CONDR_ENOTSUP            95

/* ------------------------------------------------------------------------- */
/* Public structures                                                         */
/* ------------------------------------------------------------------------- */

/*
 * The current ABI exchanges no structured objects through syscall arguments.
 * All syscall arguments are scalar values or raw byte buffers; SYS_WAIT
 * writes a 32-bit signed status and SYS_SPAWN reads NULL-terminated arrays of
 * user pointers. If a future syscall introduces a shared structure it must be
 * defined here with fixed-width fields, explicit padding/reserved fields and
 * compile-time layout assertions while staying within the versioning rules.
 */

/* ------------------------------------------------------------------------- */
/* Compile-time ABI assumptions                                              */
/* ------------------------------------------------------------------------- */

#if defined(__cplusplus)
static_assert(sizeof(int64_t) == 8, "C.O.N.D.R ABI requires 64-bit int64_t");
static_assert(sizeof(uint64_t) == 8, "C.O.N.D.R ABI requires 64-bit uint64_t");
static_assert(sizeof(int32_t) == 4, "C.O.N.D.R ABI requires 32-bit int32_t");
static_assert(SYSCALL_ABI_VERSION_MAJOR == 1,
              "update the ABI version constants and documentation together");
#elif defined(__STDC_VERSION__) && __STDC_VERSION__ >= 201112L
_Static_assert(sizeof(int64_t) == 8, "C.O.N.D.R ABI requires 64-bit int64_t");
_Static_assert(sizeof(uint64_t) == 8, "C.O.N.D.R ABI requires 64-bit uint64_t");
_Static_assert(sizeof(int32_t) == 4, "C.O.N.D.R ABI requires 32-bit int32_t");
_Static_assert(SYSCALL_ABI_VERSION_MAJOR == 1,
               "update the ABI version constants and documentation together");
#endif

#ifdef __cplusplus
}
#endif

#endif /* CONDR_SYSCALL_H */

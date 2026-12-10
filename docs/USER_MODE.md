# User Mode and Syscall ABI

This document is the authoritative human-readable specification of the
C.O.N.D.R user-mode syscall ABI. The machine-readable source of truth is
[`include/condr/syscall.h`](../include/condr/syscall.h), which is shared by the
kernel and user-space programs. If this document and the header disagree, the
header and the kernel implementation must be reconciled before release; the
automated check described in [Consistency checks](#consistency-checks) exists to
catch that drift.

C.O.N.D.R runs freestanding ELF64 programs in Ring 3, each in a separate address
space. The kernel clones Limine's PML4 root, selects an unused lower-half PML4
slot for private user pages, and retains shared kernel mappings as
supervisor-only. The TSS supplies each task's kernel stack on privilege change.
Programs can be started from a NVMFS file with `spawn`, which builds a System V
AMD64 initial stack containing `argc`, `argv`, `envp` and an auxiliary vector.

## Overview

- **Supported architecture:** x86_64 only. There is currently no SMP support;
  the kernel runs on CPU 0 with `MAX_CPUS = 1`.
- **Supported entry mechanisms:** the native `SYSCALL`/`SYSRET` instructions and
  the legacy `int 0x80` interrupt gate. Both paths enter one shared dispatcher
  and therefore expose exactly the same syscalls, arguments and results.
- **Shared definitions:** `include/condr/syscall.h` for C and C++,
  `include/condr/syscall.inc` for NASM sources, and `user/condr.h` for
  user-space C wrappers. The NASM mirror is generated from the shared header
  and validated by `scripts/check-abi.py`.
- **User-space entry point:** programs begin at the ELF entry with a System V
  initial stack. The kernel exposes no libc; programs issue syscalls directly.

## ABI version

The current ABI version is **1.0**.

`include/condr/syscall.h` defines the authoritative constants:

```c
#define SYSCALL_ABI_VERSION_MAJOR 1
#define SYSCALL_ABI_VERSION_MINOR 0
#define SYSCALL_ABI_VERSION ((SYSCALL_ABI_VERSION_MAJOR << 16) | SYSCALL_ABI_VERSION_MINOR)
```

Version 1.0 formalizes the syscall interface as it existed before the shared
header was introduced. No syscall was added, removed or renumbered to create
this version. The version reflects the implemented interface, not the kernel's
marketing version.

### Minor version increments

A **minor** increment is required for changes that remain backward compatible:

- adding a new syscall with a previously unassigned ID;
- adding new optional constants or flag bits that older callers do not need;
- adding backward-compatible ABI definitions;
- adding optional fields or capabilities in a way that preserves the layout and
  meaning of existing data.

### Major version increments

A **major** increment is required for incompatible changes:

- changing the meaning of an existing syscall;
- changing an existing syscall's argument layout or calling convention;
- changing the return convention;
- removing or incompatibly changing an existing ABI feature;
- changing a shared structure in a way that breaks existing user programs.

### Compatibility rules

- Never silently change existing syscall semantics.
- Never reuse an assigned syscall ID.
- Never renumber existing syscalls.
- Never change an existing ABI structure without evaluating compatibility.
- Mark obsolete interfaces as deprecated before removing them.
- Document every ABI-breaking change and bump the major version.

## Calling convention

The register assignments below are verified against
`kernel/arch/x86_64/cpu/syscall_entry.asm`, `kernel/arch/x86_64/cpu/isr.cpp`
and `kernel/arch/x86_64/cpu/syscall.cpp`.

| Register | Role |
|---|---|
| `RAX` | Syscall number on entry; result on return |
| `RDI` | Argument 1 |
| `RSI` | Argument 2 |
| `RDX` | Argument 3 |
| `R10` | Argument 4 |
| `R8` | Argument 5 (reserved, not used by the current ABI) |
| `R9` | Argument 6 (reserved, not used by the current ABI) |
| `RCX` | Clobbered by `SYSCALL`; holds user RIP on entry; restored on return |
| `R11` | Clobbered by `SYSCALL`; holds user RFLAGS on entry; restored on return |
| `RBX`, `RBP`, `R12`-`R15` | Preserved by the kernel |
| `RSP` | User stack pointer, saved and restored by the kernel |
| `RFLAGS` | Saved on entry and sanitized on return; the kernel enters C/C++ with `DF` clear and preserves the user's `DF` in the saved frame |

`R8` and `R9` are part of the reserved calling convention for future syscalls.
No current syscall reads them.

### Native `SYSCALL`/`SYSRET`

At boot the kernel verifies CPUID support for `SYSCALL`/`SYSRET`, sets
`EFER.SCE`, programs `MSR_STAR`, `MSR_LSTAR` and `MSR_FMASK`, and verifies each
MSR. The entry stub switches from the user stack to the current task's kernel
stack, builds the same register frame used by the interrupt path, and calls the
shared dispatcher. User `RIP` and `RFLAGS` are recovered from `RCX` and `R11`.
`FMASK` clears `DF` on entry, and the stub also executes `CLD` so every C/C++
entry has the same direction-flag invariant; the saved user `RFLAGS` is not
modified, so the user's `DF` is restored on return.

`SYSCALL` does not switch stacks. The stub therefore saves the user `RSP` into
the per-CPU area before loading the kernel stack. NMI is not masked by `FMASK`,
so the NMI gate uses IST2 with a dedicated 16 KiB stack and never touches the
user stack or the per-CPU scratch area.

Before dispatch, the kernel rejects a frame whose user `CS`/`SS` selectors are
wrong, whose `RIP`/`RSP` are non-canonical, or whose `RIP`/`RSP` are outside the
current address space `[user_base, user_limit)`. The task is retired with status
`128 + 13` instead of returning an invalid frame to Ring 3.

On return the kernel uses `SYSRETQ` only when the saved context still has the
user selectors, a canonical user `RIP`/`RSP` inside the current address space,
and sanitized `RFLAGS`. `RFLAGS` is masked to `0xFD7` and bit 1 is forced on, so
Ring 3 never resumes with `IOPL`, `NT`, `VM`, `RF` or `AC` set. An invalid return
frame retires the task instead of loading it. Otherwise the kernel falls back to
`IRETQ`.

### Legacy `int 0x80`

The legacy path is still enabled (`arch::idt::allow_user(0x80)`) and uses an
interrupt gate. The CPU switches to the TSS kernel stack; the stub pushes the
same register frame as the native path and calls the shared dispatcher. The
common ISR stub executes `CLD` before C/C++ dispatch; the saved user `RFLAGS`
(and therefore the user's `DF`) is restored by `IRETQ`.

Ring 3 frames entering through `int 0x80` receive the same pre-dispatch
validation as native `SYSCALL`: the user selectors, canonical `RIP`/`RSP`, and
address-space membership are checked before the dispatcher runs. An invalid
frame retires the task with status `128 + 13` instead of faulting while
returning to Ring 3. The instruction clobbers `RAX` with the result, but the
kernel preserves every other general-purpose register. The historical behavior,
including syscall 1 writing a buffer directly to the console, is unchanged.

### Stack and transition rules

- `SYSCALL` itself does not require a particular user stack alignment because
  the kernel switches stacks before touching memory. `int 0x80` likewise uses
  the TSS kernel stack.
- The user `RSP` must remain canonical and inside the process address space; an
  invalid saved stack is rejected on return.
- Inputs that are user pointers are only valid for the duration of the call.
  No asynchronous operation retains a user pointer after the syscall returns.
- User/kernel transitions are synchronous; the kernel never delivers signals by
  interrupting arbitrary kernel code. Pending signals are evaluated at safe
  scheduling boundaries before returning to Ring 3.

## Syscall reference

Every implemented syscall is listed below. `Since` is the ABI version in which
the syscall became part of the stable interface. All current syscalls are
available through both `SYSCALL` and `int 0x80`.

| Name | ID | Since | Arguments | Returns | Errors |
|---|---|---|---|---|---|
| `SYS_WRITE` | 1 | 1.0 | `RDI` buffer or descriptor, `RSI` count or buffer, `RDX` count | bytes written | `-1` (legacy), negative errno (descriptor form) |
| `SYS_EXIT` | 2 | 1.0 | `RDI` exit status | does not return to caller | none |
| `SYS_SERVICE_REGISTER` | 3 | 1.0 | `RDI` name, `RSI` length | listener handle | `-1` |
| `SYS_SERVICE_CONNECT` | 4 | 1.0 | `RDI` name, `RSI` length | client handle | `-1` |
| `SYS_SERVICE_ACCEPT` | 5 | 1.0 | `RDI` listener handle | endpoint handle | `-EAGAIN` |
| `SYS_IPC_SEND` | 6 | 1.0 | `RDI` handle, `RSI` data, `RDX` length | bytes sent | `-1`, `-EAGAIN` |
| `SYS_IPC_RECEIVE` | 7 | 1.0 | `RDI` handle, `RSI` buffer, `RDX` capacity | message length | `-1`, `-EAGAIN`, `-EMSGSIZE` |
| `SYS_READ_CHAR` | 8 | 1.0 | `RDI` buffer, `RSI` capacity | `1` | `-1`, `-EAGAIN` |
| `SYS_KBD_FOCUS` | 9 | 1.0 | `RDI` take (`!=0`) or release (`==0`) | `0` | `-EAGAIN` |
| `SYS_WAIT` | 10 | 1.0 | `RDI` pid, `RSI` status pointer | child pid | `-1`, `-ECHILD` |
| `SYS_SLEEP_MS` | 11 | 1.0 | `RDI` milliseconds | `0` | none |
| `SYS_SPAWN` | 12 | 1.0 | `RDI` path, `RSI` argv, `RDX` envp | child pid | `-1` |
| `SYS_BRK` | 13 | 1.0 | `RDI` new break (`0` queries) | new break | `-1` |
| `SYS_MMAP` | 14 | 1.0 | `RDI` hint, `RSI` length, `RDX` prot, `R10` flags | mapping address | `-1` |
| `SYS_OPEN` | 15 | 1.0 | `RDI` path, `RSI` flags, `RDX` mode | descriptor | negative errno |
| `SYS_CLOSE` | 16 | 1.0 | `RDI` descriptor | `0` | `-EBADF` |
| `SYS_READ` | 17 | 1.0 | `RDI` descriptor, `RSI` buffer, `RDX` count | bytes read | negative errno |
| `SYS_FD_WRITE` | 18 | 1.0 | `RDI` descriptor, `RSI` buffer, `RDX` count | bytes written | negative errno |
| `SYS_DUP` | 19 | 1.0 | `RDI` descriptor | new descriptor | negative errno |
| `SYS_KILL` | 20 | 1.0 | `RDI` pid, `RSI` signal | `0` | `-ESRCH`, `-EINVAL`, `-EPERM` |

An unknown syscall number returns `-ENOSYS` (`-38`). ID 0 is invalid. IDs 21-63
are reserved for future minor versions and must not be assigned a meaning
outside an ABI revision.

### `SYS_WRITE` (1)

Historical console write form: `write(buffer, count)` in `RDI`/`RSI`. `count`
must not exceed 256 bytes. The kernel copies the buffer from user space and
writes it to the console. On success the return value is the byte count. An
invalid user pointer or an oversized request returns `-1`.

Descriptor form: `write(fd, buffer, count)` when `RDI` is a small descriptor
(`< 128`) and `RSI` is a user pointer inside the current address space. This
form is dispatched to the same path as `SYS_FD_WRITE`: `count` is clamped to
4096, the buffer is copied from user space and the descriptor layer performs the
write. Errors are the negated errno values documented for `SYS_FD_WRITE`.

The two forms cannot overlap in practice: the historical form puts a pointer in
`RDI`, while the descriptor form puts a small integer there and a pointer in
`RSI`. The historical form is retained for existing programs and test images.

### `SYS_EXIT` (2)

Records the low 32 bits of `RDI` as the task exit status, releases the task's
resources, and leaves a zombie record for its parent to collect with `SYS_WAIT`.
Signals use the same path and produce status `128 + signal`. The syscall does
not return to the caller.

### `SYS_SERVICE_REGISTER` (3)

Registers a service name in NVMFS and IPC. `RDI` points to the name bytes and
`RSI` is the length. The length must be non-zero and less than 24; the name is
copied from user space and NUL-terminated by the kernel. On success the result
is an accept handle. Any validation, NVMFS or IPC failure returns `-1`.

### `SYS_SERVICE_CONNECT` (4)

Connects to a registered service. The name rules match `SYS_SERVICE_REGISTER`.
On success the result is a send/receive handle. A missing or invalid service
returns `-1`.

### `SYS_SERVICE_ACCEPT` (5)

`RDI` is a listener handle returned by `SYS_SERVICE_REGISTER`. On success the
result is a connected endpoint handle. An invalid listener or a failed accept
returns `-EAGAIN` (`-11`).

### `SYS_IPC_SEND` (6)

Sends a message on a connected handle. `RDI` is the handle, `RSI` the user
buffer and `RDX` the length. The length must not exceed 64 bytes. The payload is
copied into kernel memory before it is queued, so the caller may reuse the
buffer immediately after the call returns. On success the result is the number
of bytes sent. An invalid pointer or oversized message returns `-1`; an invalid
handle or a failed send returns `-EAGAIN`.

### `SYS_IPC_RECEIVE` (7)

Receives one message from a connected handle. `RDI` is the handle, `RSI` the
user output buffer and `RDX` the capacity. The capacity must be at least 64;
otherwise the call returns `-EMSGSIZE` (`-90`). The complete 64-byte output
range is validated for write access before the call can block or dequeue a
message; an invalid output pointer returns `-1` and leaves the message queued.
The call blocks until a message is available. An invalid handle returns
`-EAGAIN`. On success the result is the message length and the payload has been
copied to user space.

### `SYS_READ_CHAR` (8)

Reads exactly one keyboard character. `RDI` points to a user buffer and `RSI`
is its capacity, which must be between 1 and 256. The call blocks until a
character is available. The caller must hold keyboard focus. An invalid pointer
or capacity returns `-1`; a caller without focus returns `-EAGAIN`. Arrow keys,
Home/End and Delete events are discarded; only character events are returned.

### `SYS_KBD_FOCUS` (9)

`RDI != 0` requests keyboard focus for the calling task; `RDI == 0` returns focus
to the console. Success returns `0`. A rejected request returns `-EAGAIN`.
Taking focus flushes keys typed earlier for the console, and releasing focus
wakes the console.

### `SYS_WAIT` (10)

Waits for a direct child process. `RDI` is the child pid; a non-positive value
waits for any direct child. `RSI` points to a user `int32_t` status output. The
pointer is validated before blocking, so an invalid pointer returns `-1`
immediately. If no matching child exists, the call returns `-ECHILD` (`-10`).
The call blocks while a matching child exists but has not exited. On success the
result is the child pid and the child was reclaimed. Only direct children are
observable; tasks without a living parent are reclaimed automatically.

### `SYS_SLEEP_MS` (11)

Blocks the caller for at least `RDI` milliseconds and returns `0`. A pending
signal wakes a sleeping task; the task is then retired through the normal signal
path. The syscall has no error return.

### `SYS_SPAWN` (12)

Loads an ELF64 image from a NVMFS file and starts it as a child of the caller.
`RDI` is the path, `RSI` is a NULL-terminated array of user string pointers
(`argv`) and `RDX` is a NULL-terminated array of user string pointers (`envp`).
Either vector may be null. The path is a flat NVMFS node name; a leading `/` is
ignored. The kernel validates and copies every string and builds a System V
AMD64 initial stack with `%rsp` 16-byte aligned. Limits: path under 64 bytes,
at most 64 vector entries per array, and at most 4096 bytes of combined
argument/environment strings. On success the result is the child pid; any
failure returns `-1`.

Initial stack layout:

```text
%rsp -> argc
        argv[0] ... argv[argc-1], NULL
        envp[0] ... envp[envc-1], NULL
        auxv pairs (AT_PAGESZ, AT_ENTRY, AT_EXECFN, ..., AT_NULL)
        argument and environment strings
```

### `SYS_BRK` (13)

Moves the program break. `RDI` is the requested break; `0` queries the current
break without changing it. The exact byte address is retained (no page rounding).
Growing the break only extends the demand-zero range and allocates nothing until
a page is touched. Shrinking unmaps pages that lie entirely above the new break;
the page containing a partially shrunk break stays mapped. A request outside
`[brk_start, brk_limit]`, including overflow, returns `-1` and leaves the break
unchanged. On success the result is the new break.

### `SYS_MMAP` (14)

Creates a demand-paged anonymous mapping. The standard argument order is
`hint, length, prot, flags` in `RDI`, `RSI`, `RDX`, `R10`. A shorthand
`mmap(length)` call with the length in `RDI` and a zero `RSI` is also accepted.
`length` must be non-zero. `prot` accepts `CONDR_PROT_NONE` (0), `CONDR_PROT_READ`
(1), `CONDR_PROT_WRITE` (2) and `CONDR_PROT_EXEC` (4). `flags` must contain
`CONDR_MAP_ANONYMOUS` (0x20) and may contain `CONDR_MAP_PRIVATE` (0x02); other
bits are rejected. The address hint is accepted for ABI compatibility; mappings
are always placed in the private mmap region and `fd`/`offset` are not used.
Unsupported `prot`/flag bits, zero length, or a request outside the process slot
return `-1`. An accepted mapping that has not been touched is zero-filled when
first accessed.

### `SYS_OPEN` (15)

Opens an NVMFS file. `RDI` points to a NUL-terminated path, `RSI` holds the
flags and `RDX` is the mode (currently ignored). Accepted flags are
`CONDR_O_RDONLY` (0), `CONDR_O_WRONLY` (1), `CONDR_O_RDWR` (2),
`CONDR_O_CREAT` (0x40), `CONDR_O_EXCL` (0x80), `CONDR_O_TRUNC` (0x200) and
`CONDR_O_APPEND` (0x400). Unknown bits return `-EINVAL`. NVMFS files are the only
supported object type; directories and other node types are rejected. The path
is limited to 63 bytes by the dispatcher and 47 bytes by NVMFS; an overlong name
returns `-ENAMETOOLONG`. An empty path returns `-ENOENT`.

Possible errors include `-EINVAL`, `-ENOENT`, `-ENAMETOOLONG`, `-EIO`,
`-EEXIST`, `-EISDIR`, `-ENODEV`, `-ENOMEM`, `-EACCES` and `-EMFILE`. On success
the result is a non-negative descriptor.

### `SYS_CLOSE` (16)

Closes descriptor `RDI`. Descriptors are per-process; a descriptor that is not
open, is negative, or does not fit the table returns `-EBADF`. On success the
result is `0`. Closing the last reference to an open-file description releases
it.

### `SYS_READ` (17)

Reads from descriptor `RDI` into the user buffer at `RSI` for `RDX` bytes. The
count is clamped to 4096. The entire destination range is validated for write
access before any file offset advances, any data is consumed, or a blocking
stdin read parks the task. A read-only or `PROT_NONE` page, an unmapped address,
a kernel address, or a range that overflows the user address space returns
`-EFAULT` immediately and leaves the file offset and console input untouched.
Files support partial reads and return `0` at EOF. A descriptor opened
write-only returns `-EBADF`; an invalid descriptor returns `-EBADF`; storage
failures return `-EIO`. Reading descriptor 0 blocks for keyboard input when the
caller holds focus and returns `-EAGAIN` when focus is missing at entry or lost
while blocked.

### `SYS_FD_WRITE` (18)

Writes `RDX` bytes from the user buffer at `RSI` to descriptor `RDI`. The count
is clamped to 4096. An invalid descriptor returns `-EBADF`; a descriptor opened
read-only returns `-EBADF`; an invalid buffer returns `-EFAULT`; storage failures
return `-EIO`. The result is the number of bytes written, which may be a partial
count for files. Descriptors 1 and 2 write to the console.

### `SYS_DUP` (19)

Duplicates descriptor `RDI`. The new descriptor shares the same open-file
description and therefore the same access mode and file offset. An invalid
descriptor returns `-EBADF`; a full descriptor table returns `-EMFILE`. On
success the result is the new descriptor.

### `SYS_KILL` (20)

Sends signal `RSI` to process `RDI`. Supported signals are `CONDR_SIGINT` (2),
`CONDR_SIGKILL` (9) and `CONDR_SIGTERM` (15), all with default terminate
semantics. Repeated posts of a signal that is still pending collapse into one
bit; `SIGKILL` has priority over `SIGINT`, which has priority over `SIGTERM`.
A terminated task exits with status `128 + signal`. Signal 0 performs only the
existence and permission checks.

A caller may signal itself or one of its direct children. Without a credential
model this ownership check is deliberately conservative. A missing or zombie
pid returns `-ESRCH`; an unsupported or out-of-range signal number returns
`-EINVAL`; a live target that is not owned by the caller returns `-EPERM`.
Signals are delivered at scheduling boundaries, never by interrupting arbitrary
kernel code. Posting a signal to a blocked task (keyboard read, `wait`,
`sleep_ms`, IPC receive) makes it runnable and it is retired through the normal
zombie/`wait` path.

## Error handling

- A **successful** call returns a non-negative value: `0`, a byte count, a
  descriptor, a pid, an IPC handle or a memory address.
- A **failed** call returns a negative value. Newer systems calls return the
  negated `CONDR_Exxx` errno value, for example `-CONDR_EBADF` (`-9`).
- The historical console write, IPC, process, memory and keyboard syscalls use
  `CONDR_SYSCALL_FAILURE` (`-1`) for a generic failure and specific negative
  values where documented above (for example `-ECHILD`, `-EAGAIN`,
  `-EMSGSIZE`).
- A return value in `[-4095, -1]` is an error. No current syscall returns a
  legitimate result in that range. Console write fails with `-1`, which is
  distinguishable from its non-negative byte count.
- User-space wrappers return the raw `long` result from `RAX`. `user/condr.h`
  provides `condr_syscall`/`condr_syscall6` and thin typed wrappers; callers
  interpret negative results as errors.

The ABI does not replace this convention with a Linux-like one. Doing so would
be a major ABI change.

## User-space memory rules

- User pointers are validated against the current address space before the
  kernel dereferences them. `copy_from_user` and `copy_to_user` validate every
  page, resolve demand-zero pages with their recorded permissions, enforce
  write access for output buffers and reject kernel, unmapped, read-only or
  `PROT_NONE` destinations. `SYS_READ` and `SYS_IPC_RECEIVE` use the same
  whole-range write validation before consuming input or dequeuing a message.
- A bad user pointer returns an error instead of faulting the kernel. A real
  Ring 3 fault outside a recorded anonymous range terminates the task with
  status `128 + vector` (for example `128 + 14` for a protection fault).
- Input buffers are read synchronously into kernel stack or heap storage. Output
  buffers are written synchronously after validation. Structures and messages
  are copied into kernel memory; the kernel does not retain user pointers after
  the syscall returns.
- The accessible user regions are the ELF image, the initial stack, the demand-
  paged `brk` heap and the anonymous `mmap` region inside the process PML4 slot.
  Kernel mappings are supervisor-only and are never accepted as user buffers.
- Multi-page copies are range-atomic: if any page in the range is missing,
  read-only or overflows the user range, no earlier page is modified. This
  prevents partial copies through invalid buffers.

## Process lifecycle and blocking

A task moves through `ready`, `running`, `blocked` and `zombie` states. `exit`
records the status and leaves a zombie record so the parent can collect it.
`wait` blocks until a matching child becomes a zombie, copies its exit status to
the user buffer, then reclaims the child's PML4, user pages, kernel stack and
task record. When a parent exits, its children are reparented to init; zombie
children are reclaimed immediately even if they were retired by a signal and
never collected with `wait`.

Blocking syscalls park the caller instead of spinning. `ipc_receive` registers
the task on the endpoint queue and is woken by a matching `ipc_send`;
`read_char` is woken by IRQ1; and `sleep_ms` is woken when the PIT passes its
deadline. The scheduler keeps its dynamic task index separate from a
configurable slab cache for task records. Signal delivery wakes a blocked task
and retires it through the same resource-release path used by normal exit.

## File descriptors

Every task owns an independent descriptor table with up to 128 entries. Each
entry points at an open-file description containing the access mode, open flags,
current offset and (for files) the NVMFS node. `dup` copies the pointer and
increments the reference count, so the original and duplicate share one offset.
A descriptor is only released when the last reference is closed.

The initial user process receives descriptors `0` (stdin), `1` (stdout) and `2`
(stderr). They are independent open-file descriptions backed by console
operations, not by direct framebuffer or keyboard calls. `spawn` inherits the
parent's table: every live descriptor is copied into the child and its open-file
description reference count is incremented. A kernel-initiated spawn starts with
a fresh standard table. When a task exits, the scheduler closes all of its
descriptors and releases any open-file descriptions whose last reference is
gone.

Reading descriptor `0` blocks while the caller owns keyboard focus. If the
caller does not own focus when the read starts, or loses focus while waiting,
the read returns `-EAGAIN` instead of blocking forever. Releasing focus, exiting
the task, or reaping it clears its waiter and focus ownership, so other tasks
and the console can continue.

`open` accepts `CONDR_O_RDONLY` (0), `CONDR_O_WRONLY` (1), `CONDR_O_RDWR` (2),
`CONDR_O_CREAT` (0x40), `CONDR_O_EXCL` (0x80), `CONDR_O_TRUNC` (0x200) and
`CONDR_O_APPEND` (0x400). NVMFS files are the only file objects currently
supported; directories and other node types are rejected. Rights are checked
against the NVMFS read/write bits. Reads and writes use
`copy_from_user`/`copy_to_user`, support partial results, return `0` at EOF, and
reject descriptors opened with the wrong access mode.

## User memory layout and protection

Each address space owns a private PML4 slot. The ELF image and the initial stack
occupy the bottom of the slot; above them the kernel reserves a `brk` heap
followed by an anonymous `mmap` region. Both regions are demand-paged: the
kernel records the range and permissions, and the first access to a page raises
`#PF`. The handler decodes the access type (read, write or instruction fetch)
from the error code; it allocates a zero-filled page and retries only a valid
demand fault. A protection fault on a present page, or an NX violation, is never
retried and terminates the task with status `128 + 14`.

`brk` moves the program break within `[brk_start, brk_limit]` and remembers the
exact byte requested; `brk(0)` returns that exact break. `mmap` allocates
anonymous pages only. `PROT_READ`, `PROT_WRITE` and `PROT_EXEC` are honored, and
`PROT_NONE` creates an inaccessible mapping that never materializes a page.
Instruction fetch requires `PROT_EXEC`; when the CPU supports NX,
non-executable mappings are marked NX, so code cannot run from read-only data or
the stack. Without NX, present data pages remain executable because the hardware
cannot enforce the distinction. A read-only mapping rejects writes, and
unsupported `PROT_*` or flag bits are rejected with `-1` instead of being
ignored.

## Compatibility and deprecation

- **Stable IDs:** an assigned syscall ID is permanent. IDs are never reused or
  renumbered, even if a syscall is later deprecated.
- **Adding syscalls:** assign the next unused ID, define it in the shared header,
  document it in this file, and bump the minor ABI version.
- **Changing syscalls:** any change to arguments, return values or semantics
  requires a major version bump unless it is strictly additive and backward
  compatible.
- **Deprecation:** mark an obsolete interface as deprecated in the header and in
  this document. Keep it working for at least the current major version.
- **Structure extension:** use reserved fields and explicit padding; never
  reorder or resize existing fields without a major bump.
- **Older programs:** a program built for an older minor version of the same
  major version must continue to work. A major version transition requires a
  documented migration.
- **Reserved range:** IDs 21-63 are reserved. Using one without an ABI revision
  is a consistency-check failure.

## Examples

The wrappers below come from `user/condr.h`, which includes the shared header.
They use the native `SYSCALL` instruction.

### Basic call and console write

```c
#include "condr.h"

static long write_console(const char* text, unsigned long length) {
    return condr_legacy_write(text, length);
}

int main(void) {
    const char message[] = "hello from Ring 3\n";
    if (write_console(message, sizeof(message) - 1) < 0)
        condr_exit(1);
    condr_exit(0);
}
```

### Writing to stdout

```c
#include "condr.h"

int main(void) {
    const char message[] = "hello\n";
    long written = condr_write(1, message, sizeof(message) - 1);
    condr_exit(written == (long)(sizeof(message) - 1) ? 0 : 1);
}
```

### Reading from stdin

```c
#include "condr.h"

int main(void) {
    char buffer[16];
    long size = condr_read(0, buffer, sizeof(buffer));
    if (size < 0)
        condr_exit(1);
    condr_exit(0);
}
```

### Creating a process and waiting for it

```c
#include "condr.h"

int main(void) {
    const char* argv[] = {"child", 0};
    const char* envp[] = {0};
    long pid = condr_spawn("child", argv, envp);
    if (pid < 0)
        condr_exit(1);

    int status = 0;
    if (condr_wait((int)pid, &status) != pid)
        condr_exit(2);
    condr_exit(status);
}
```

### Sending a signal

```c
#include "condr.h"

int send_term(int pid) {
    return kill(pid, SIGTERM);
}
```

## Consistency checks

The shared ABI is validated automatically:

- `scripts/check-abi.py` checks ABI version constants, syscall-ID uniqueness,
  the frozen baseline IDs, the reserved range, real dispatcher branches (after
  stripping comments), duplicate or raw-number dispatch, documentation IDs and
  the generated NASM mirror.
- `scripts/test-check-abi.py` mutates temporary copies of the header, NASM
  mirror, documentation and dispatcher to prove the checker rejects missing
  branches, duplicate IDs, comment-only names, stale mirrors and wrong doc IDs.
- `scripts/abi_header_test.c` compiles `<condr/syscall.h>` as C11 and C++17 with
  compile-time assertions for the version, IDs, flags, signals and errno values.
- `scripts/abi_user_wrapper_test.c` compiles the public `user/condr.h` wrappers.
- `make abi-check` runs all of the above. `make test` depends on `abi-check`.

The kernel test suite additionally checks the ABI constants at runtime and
exercises the existing syscall, signal, process, descriptor and IPC behavior via
the QEMU integration tests.

## Implementation notes

The demo is assembled from `user/demo.asm`, linked at `0x8000000000`, and
embedded into the kernel image by the Makefile. The ELF loader validates the
x86_64 ELF header and `PT_LOAD` ranges, maps pages into an available user slot,
and applies a load bias when the preferred PML4 slot is occupied.

Service names are indexed in NVMFS, while IPC handles are bound to the owning
task and revoked when it exits. Each `service_connect` creates its own client
endpoint, and each `service_accept` creates a matching server endpoint, so every
connection has a private pair of bounded eight-message queues. Multiple clients
can therefore talk to one service without sharing a channel. The demo connects
to its own `echo` service to exercise the request/reply path.

Keyboard input is delivered at most once per event. Several tasks may wait at
once: each reader registers a waiter node on its own kernel stack before
blocking, so the list has no fixed capacity and a keypress wakes every waiter
losslessly, even if the interrupt arrives between the queue check and the sleep.
Only the task that owns focus consumes events. IPC receive waiters use the same
stack-linked approach per endpoint, so connection queues are not limited to a
fixed number of blocked receivers.

This code is not a security boundary suitable for untrusted software.

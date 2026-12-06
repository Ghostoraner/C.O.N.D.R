# User Mode

C.O.N.D.R. can enter Ring 3 and run freestanding ELF64 programs in separate
address spaces. The kernel clones Limine's PML4 root, selects an unused
lower-half PML4 slot for private user pages, and retains shared kernel mappings
as supervisor-only. The TSS supplies each task's kernel stack on privilege
change. Programs can be started from a NVMFS file with `spawn`, which builds a
System V AMD64 initial stack containing `argc`, `argv`, `envp` and an auxiliary
vector.

## Demo program

The demo is assembled from `user/demo.asm`, linked at `0x8000000000`, and
embedded into the kernel image by the Makefile. The ELF loader validates the
x86_64 ELF header and `PT_LOAD` ranges, maps pages into an available user slot,
and applies a load bias when the preferred PML4 slot is occupied.

After boot, the demo prints `C.O.N.D.R user-mode ELF started` through the
syscall interface and exits. User CPU exceptions terminate that task without
panicking the kernel.

## Syscall ABI

User programs may enter the kernel through either `int 0x80` or the native
`syscall` instruction. Both paths share one dispatcher. The native ABI uses
`RAX` for the syscall number, `RDI`, `RSI`, `RDX`, `R10`, `R8`, `R9` for
arguments, and `RAX` for the result; `RCX` and `R11` are clobbered by the CPU.
Errors are returned as a negated `errno` value (for example `-EBADF` = `-9`).
The legacy `int 0x80` ABI is unchanged, including syscall 1 writing a buffer
directly to the console.

| Number | Operation | Arguments | Result |
|---|---|---|---|
| `1` | `write` | `RDI` user buffer, `RSI` byte count (maximum 256) | bytes written, or `-1` |
| `2` | `exit` | `RDI` exit status | task becomes a zombie, status collected by `wait` |
| `3` | `service_register` | `RDI` name, `RSI` length (1-23) | accept handle |
| `4` | `service_connect` | `RDI` name, `RSI` length | send/receive handle |
| `5` | `service_accept` | `RDI` listener handle | connected endpoint handle, or `-11` |
| `6` | `ipc_send` | `RDI` handle, `RSI` data, `RDX` length (0-64) | bytes sent, or negative error |
| `7` | `ipc_receive` | `RDI` handle, `RSI` output buffer, `RDX` capacity (at least 64) | message length, or `-11` on an invalid handle |
| `8` | `read_char` | `RDI` user buffer pointer, `RSI` capacity (1-256) | `1` byte written, `-1` invalid pointer/capacity, `-11` caller lacks keyboard focus |
| `9` | `kbd_focus` | `RDI != 0` takes focus, `RDI == 0` returns it to the console | `0`, or `-11` if the request was rejected |
| `10` | `wait` | `RDI` child pid (`<= 0` waits for any child), `RSI` user `i32` status output | child pid, `-1` invalid status pointer, `-10` no matching child |
| `11` | `sleep_ms` | `RDI` milliseconds | `0` after the timer wakeup |
| `12` | `spawn` | `RDI` path, `RSI` argv, `RDX` envp (NULL-terminated user arrays) | child pid, or `-1` |
| `13` | `brk` | `RDI` new program break (`0` queries it) | new break, or `-1` |
| `14` | `mmap` | `RDI` address hint, `RSI` length, `RDX` `PROT_*`, `R10` flags | mapping address, or `-1` |
| `15` | `open` | `RDI` path, `RSI` flags, `RDX` mode | descriptor, or negative `errno` |
| `16` | `close` | `RDI` descriptor | `0`, or negative `errno` |
| `17` | `read` | `RDI` descriptor, `RSI` buffer, `RDX` count | bytes read, `0` at EOF, or negative `errno` |
| `18` | `write` | `RDI` descriptor, `RSI` buffer, `RDX` count | bytes written, or negative `errno` |
| `19` | `dup` | `RDI` descriptor | new descriptor sharing the open-file description, or negative `errno` |
| `20` | `kill` | `RDI` pid, `RSI` signal | `0` on success, or `-ESRCH`, `-EINVAL`, `-EPERM` |

Syscall 1 also accepts the descriptor form `write(fd, buffer, count)` when
`RDI` is a small descriptor and `RSI` is a user pointer; the historical
`write(buffer, count)` form remains available for existing programs.

## Signals

The first signal iteration implements `SIGINT` (2), `SIGKILL` (9) and
`SIGTERM` (15) with default terminate semantics. `kill(pid, signal)` posts a
bit into the target task's per-process pending mask; repeated posts of a
signal that is still pending collapse into the same bit. `SIGKILL` has the
highest priority, followed by `SIGINT` and `SIGTERM`, and a terminated task
exits with status `128 + signal`. `kill(pid, 0)` only performs the existence
and permission checks.

Without a credential model the sender may signal itself or one of its direct
children; the kernel may target any live task for terminal-generated signals.
A missing or zombie PID returns `-ESRCH`, an unsupported number returns
`-EINVAL`, and a non-owned target returns `-EPERM`. `user/condr.h` provides
the C declarations for the syscall and signal numbers.

Signals are never delivered by interrupting arbitrary kernel code. The
scheduler evaluates the pending mask at scheduling boundaries, before a saved
frame can return to Ring 3 or resume a blocking syscall. Posting a signal to a
blocked task (keyboard read, `wait`, `sleep_ms`, IPC receive) makes it runnable;
the scheduler then retires it through the normal zombie/`wait` path, so the
address space, descriptors, IPC state and keyboard waiter are released exactly
once. Ctrl+C is decoded in the keyboard IRQ path, never enqueues the character
`c`, and sends `SIGINT` only to the shell's registered foreground PID.

## File descriptors

Every task owns an independent descriptor table. Each entry points at an
open-file description containing the access mode, open flags, current offset
and (for files) the NVMFS node. `dup` copies the pointer and increments the
reference count, so the original and duplicate share one offset. A descriptor
is only released when the last reference is closed.

The initial user process receives descriptors `0` (stdin), `1` (stdout) and
`2` (stderr). They are independent open-file descriptions backed by console
operations, not by direct framebuffer or keyboard calls. `spawn` inherits the
parent's table: every live descriptor is copied into the child and its
open-file description reference count is incremented. A kernel-initiated spawn
starts with a fresh standard table. When a task exits, the scheduler closes all
of its descriptors and releases any open-file descriptions whose last
reference is gone.

Reading descriptor `0` is blocking, not a kernel-wide spin: the caller is
parked on the keyboard waiter list while it owns focus. If the caller does not
own focus when the read starts, or if focus is taken away while it waits, the
read returns `-EAGAIN` instead of blocking forever. Releasing focus, exiting
the task, or reaping it clears its waiter and focus ownership, so other tasks
and the console can continue. The console read path still waits for focus and
is not aborted by focus changes.

`open` accepts `O_RDONLY` (0), `O_WRONLY` (1), `O_RDWR` (2), `O_CREAT` (0x40),
`O_EXCL` (0x80), `O_TRUNC` (0x200) and `O_APPEND` (0x400). NVMFS files are the
only file objects currently supported; directories and other node types are
rejected. Rights are checked against the NVMFS read/write bits. Reads and
writes use `copy_from_user`/`copy_to_user`, support partial results, return `0`
at EOF, and reject descriptors opened with the wrong access mode.

## SYSCALL/SYSRET

At boot the kernel verifies CPUID support for `SYSCALL`/`SYSRET`, sets
`EFER.SCE`, programs `MSR_STAR`, `MSR_LSTAR` and `MSR_FMASK`, and verifies each
MSR. `MSR_FMASK` clears `IF`, `TF`, `DF`, `NT` and `AC` on entry. The entry
stub switches from the user stack to the current task's kernel stack, builds
the same register frame used by the interrupt path, and calls the shared
dispatcher. Before dispatch it rejects a frame whose user CS/SS or canonical
RIP/RSP is outside the current address space, retiring the task with status
`128 + 13`. On return it uses `SYSRETQ` only when the saved context still has
the user CS/SS, a canonical user RIP/RSP inside the current address space, and
sanitized RFLAGS; an invalid return frame retires the task instead of loading
it. The old `int 0x80` gate remains enabled for compatibility.

`FMASK` masks normal interrupts but not NMI. The NMI gate therefore uses IST2
with a dedicated 16 KiB stack, and the entry stub saves the user `RSP` into a
per-CPU structure before switching stacks. `PerCpu` currently describes only
CPU 0 (`MAX_CPUS = 1`); there is no SMP scheduling. Adding SMP requires a real
per-CPU selector (for example an MSR-based GS base), per-CPU TSS/IST stacks,
and per-CPU syscall state. Until then, all syscall entry state is CPU-local by
construction only because the kernel runs on one CPU.

## Spawning programs

`spawn` loads an ELF64 image from a NVMFS file and starts it as a child of the
caller. NVMFS is a flat namespace, so `path` is a node name; a leading `/` is
ignored. `argv` and `envp` are NULL-terminated arrays of user pointers; either
may be null for an empty vector. The kernel validates and copies every string,
maps the ELF segments into a fresh address space, and builds the System V AMD64
initial stack:

```
%rsp -> argc
        argv[0] ... argv[argc-1], NULL
        envp[0] ... envp[envc-1], NULL
        auxv pairs (AT_PAGESZ, AT_ENTRY, AT_EXECFN, ..., AT_NULL)
        argument and environment strings
```

`%rsp` is 16-byte aligned on entry. The returned pid can be collected with
`wait`. The kernel embeds a small `args` program and installs it into NVMFS at
boot; `spawn args alpha beta` prints the argument and environment strings and
exits with `argc` as its status. The console command `spawn PATH [ARGS...]`
waits for the child and prints its exit status.

## User memory

Each address space owns a private PML4 slot. The ELF image and the initial
stack occupy the bottom of the slot; above them the kernel reserves a `brk`
heap followed by an anonymous `mmap` region. Both regions are demand-paged:
the kernel records the range and permissions, and the first access to a page
raises `#PF`. The handler decodes the access type (read, write or instruction fetch)
from the error code; it allocates a zero-filled page and retries only a valid
demand fault. A protection fault on a present page, or an NX violation, is
never retried and terminates the task with status `128 + 14`.

`brk` moves the program break within `[brk_start, brk_limit]` and remembers the
exact byte requested; `brk(0)` returns that exact break. Growing the break only
extends the range and allocates nothing until a page is touched. Shrinking it
unmaps and frees pages that lie entirely above the new break, while the page
containing a partially shrunk break stays mapped. `mmap` allocates anonymous
pages only: `PROT_READ` (`1`), `PROT_WRITE` (`2`) and `PROT_EXEC` (`4`) are
honored, and `PROT_NONE` (`0`) creates an inaccessible mapping that never
materializes a page. Instruction fetch requires `PROT_EXEC`; when the CPU
supports NX, non-executable mappings are marked NX, so code cannot run from
read-only data or the stack. Without NX, present data pages remain executable
because the hardware cannot enforce the distinction. A read-only mapping
rejects writes, and unsupported `PROT_*` or flag bits are rejected with `-1`
instead of being ignored. The
`flags` argument must contain `MAP_ANONYMOUS` (`0x20`) and may contain
`MAP_PRIVATE` (`0x02`); the address hint is accepted for ABI compatibility and
`fd`/`offset` are not used. `mmap(length)` with the length in `RDI` and a zero
`RSI` is also accepted. Both calls return `-1` when the request lies outside the
process slot or violates the checks above.

`copy_from_user` and `copy_to_user` validate every page before touching it,
resolve demand-zero pages through the same fault path, enforce write access for
`copy_to_user`, and reject kernel or unmapped addresses. A bad user pointer
therefore returns an error instead of faulting the kernel. A real Ring 3 fault
outside a recorded anonymous range terminates the task; kernel-mode faults
still panic.

## Process lifecycle

A task moves through `ready`, `running`, `blocked` and `zombie` states. `exit`
records the status and leaves a zombie record so the parent can collect it.
`wait` blocks until a matching child becomes a zombie, copies its exit status to
the user buffer, then reclaims the child's PML4, user pages, kernel stack and
task record. Tasks whose parent is gone are reclaimed automatically at the next
scheduling round. `ps` shows `parent=` and, for zombies, `status=`.

Blocking syscalls park the caller instead of spinning. `ipc_receive` registers
the task on the endpoint queue and is woken by a matching `ipc_send`;
`read_char` is woken by IRQ1; and `sleep_ms` is woken when the PIT advances past
its deadline. The scheduler keeps its dynamic task index separate from a
configurable slab cache for task records (`scheduler::configure` before
`scheduler::init`), so task creation/exit cycles reuse slab objects.

The kernel validates user ranges by walking the current address space before
copying data. Service names are indexed in NVMFS, while IPC handles are bound to
the owning task and revoked when it exits. Each `service_connect` creates its
own client endpoint, and each `service_accept` creates a matching server
endpoint, so every connection has a private pair of bounded eight-message
queues. Multiple clients can therefore talk to one service without sharing a
channel. The demo connects to its own `echo` service to exercise the
request/reply path. There are no file or pathname syscalls; `spawn` accepts a
flat NVMFS node name, and user memory is managed through `brk`/`mmap` only.
This code is not a security boundary suitable for untrusted software.

## Keyboard input

`read_char` (syscall 8) blocks the caller until a typed character is available,
then writes exactly one byte to the user buffer and returns `1`. Arrow keys,
Home/End and Delete events are discarded; only `Key::character` events are
returned. A task must hold keyboard focus (syscall 9) before calling
`read_char`; otherwise it fails immediately with `-11`. Taking focus flushes
keys typed earlier for the console, and releasing focus wakes the console.
Descriptor reads use the same focus rule but return `-EAGAIN` when focus is
missing at entry or lost while the task is blocked; this is what lets a
blocked stdin reader exit cleanly instead of pinning the keyboard.

Several tasks may wait at once: each reader registers a waiter node on its own
kernel stack before blocking, so the list has no fixed capacity and a keypress
wakes every waiter losslessly, even if the interrupt arrives between the queue
check and the sleep. Only the task that owns focus consumes events, and each
event is delivered to exactly one reader. IPC receive waiters use the same
stack-linked approach per endpoint, so connection queues are not limited to a
fixed number of blocked receivers. Events dropped because the ring buffer
overflowed are counted and shown by the `sys` shell command.
bits 64
default rel
global _start

; Exercises the user-space kill ABI: spawn a sleeping child, check existence
; with signal 0, deliver SIGTERM/SIGKILL/SIGINT, and collect 128+signal from
; wait. Finishes with ESRCH and EINVAL checks. Exits 0 on success.

%define SYS_WAIT      10
%define SYS_SLEEP_MS  11
%define SYS_SPAWN     12
%define SYS_EXIT      2
%define SYS_KILL      20

%define SIGINT        2
%define SIGKILL       9
%define SIGTERM       15
%define EINVAL        22
%define ESRCH         3

%macro SPAWN_TARGET 0
    mov rax, SYS_SPAWN
    lea rdi, [target_path]
    xor rsi, rsi
    xor rdx, rdx
    syscall
    test rax, rax
    js .fail
    mov r12, rax
    mov rax, SYS_SLEEP_MS
    mov rdi, 20
    syscall
%endmacro

%macro KILL_CHECK 1
    mov rax, SYS_KILL
    mov rdi, r12
    mov rsi, %1
    syscall
    test rax, rax
    jne .fail
    mov rax, SYS_WAIT
    mov rdi, r12
    lea rsi, [rsp]
    syscall
    cmp rax, r12
    jne .fail
    cmp dword [rsp], 128 + %1
    jne .fail
%endmacro

section .text
_start:
    sub rsp, 64

    SPAWN_TARGET
    mov rax, SYS_KILL
    mov rdi, r12
    xor rsi, rsi
    syscall
    test rax, rax
    jne .fail
    KILL_CHECK SIGTERM

    ; The reaped child must no longer be signalable.
    mov rax, SYS_KILL
    mov rdi, r12
    xor rsi, rsi
    syscall
    cmp rax, -ESRCH
    jne .fail

    SPAWN_TARGET
    KILL_CHECK SIGKILL

    SPAWN_TARGET
    KILL_CHECK SIGINT

    ; Unsupported signal numbers are rejected before PID lookup.
    mov rax, SYS_KILL
    mov rdi, 0xFFFFFFF0
    mov rsi, 123
    syscall
    cmp rax, -EINVAL
    jne .fail

    ; A missing PID reports ESRCH.
    mov rax, SYS_KILL
    mov rdi, 0xFFFFFFF0
    mov rsi, SIGTERM
    syscall
    cmp rax, -ESRCH
    jne .fail

    mov rax, SYS_EXIT
    xor rdi, rdi
    syscall
    jmp $

.fail:
    mov rax, SYS_EXIT
    mov rdi, 1
    syscall
    jmp $

section .rodata
target_path: db "sig-target", 0

section .note.GNU-stack noalloc noexec nowrite progbits

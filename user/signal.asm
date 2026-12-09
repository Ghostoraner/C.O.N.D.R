bits 64
default rel
global _start

%include "condr/syscall.inc"
; Exercises the user-space kill ABI: spawn a sleeping child, check existence
; with signal 0, deliver CONDR_SIGTERM/CONDR_SIGKILL/CONDR_SIGINT, and collect 128+signal from
; wait. Finishes with CONDR_ESRCH and CONDR_EINVAL checks. Exits 0 on success.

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
    KILL_CHECK CONDR_SIGTERM

    ; The reaped child must no longer be signalable.
    mov rax, SYS_KILL
    mov rdi, r12
    xor rsi, rsi
    syscall
    cmp rax, -CONDR_ESRCH
    jne .fail

    SPAWN_TARGET
    KILL_CHECK CONDR_SIGKILL

    SPAWN_TARGET
    KILL_CHECK CONDR_SIGINT

    ; Unsupported signal numbers are rejected before PID lookup.
    mov rax, SYS_KILL
    mov rdi, 0xFFFFFFF0
    mov rsi, 123
    syscall
    cmp rax, -CONDR_EINVAL
    jne .fail

    ; A missing PID reports CONDR_ESRCH.
    mov rax, SYS_KILL
    mov rdi, 0xFFFFFFF0
    mov rsi, CONDR_SIGTERM
    syscall
    cmp rax, -CONDR_ESRCH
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

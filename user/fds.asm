bits 64
default rel
global _start

; Exercises the per-process descriptor table through both entry paths:
;   * int 0x80 for the legacy console write ABI
;   * syscall/sysret for open/close/read/write/dup
; Exits with status 0 on success.

%define SYS_OPEN      15
%define SYS_CLOSE     16
%define SYS_READ      17
%define SYS_WRITE_FD  18
%define SYS_DUP       19
%define SYS_EXIT      2
%define SYS_LEGACY_WRITE 1

%define O_RDWR   2
%define O_CREAT  0x40
%define O_TRUNC  0x200

section .text
_start:
    sub rsp, 64
    mov rax, SYS_LEGACY_WRITE
    lea rdi, [start_message]
    mov rsi, start_message_end - start_message
    int 0x80

    mov rax, SYS_OPEN
    lea rdi, [path]
    mov rsi, O_RDWR | O_CREAT | O_TRUNC
    xor rdx, rdx
    syscall
    test rax, rax
    js .fail
    mov r12, rax

    mov rax, SYS_WRITE_FD
    mov rdi, r12
    lea rsi, [data]
    mov rdx, data_len
    syscall
    cmp rax, data_len
    jne .fail

    mov rax, SYS_DUP
    mov rdi, r12
    syscall
    test rax, rax
    js .fail
    mov r13, rax
    cmp r13, r12
    je .fail

    mov rax, SYS_CLOSE
    mov rdi, r12
    syscall
    test rax, rax
    js .fail

    ; The duplicate must share the write offset, so it is already at EOF.
    mov rax, SYS_READ
    mov rdi, r13
    lea rsi, [rsp]
    mov rdx, data_len
    syscall
    test rax, rax
    jne .fail

    mov rax, SYS_CLOSE
    mov rdi, r13
    syscall
    test rax, rax
    js .fail

    mov rax, SYS_OPEN
    lea rdi, [path]
    xor rsi, rsi
    xor rdx, rdx
    syscall
    test rax, rax
    js .fail
    mov r12, rax

    mov rax, SYS_READ
    mov rdi, r12
    lea rsi, [rsp]
    mov rdx, data_len
    syscall
    cmp rax, data_len
    jne .fail

    lea rsi, [data]
    lea rdi, [rsp]
    mov rcx, data_len
    repe cmpsb
    jne .fail

    ; A second read returns EOF.
    mov rax, SYS_READ
    mov rdi, r12
    lea rsi, [rsp]
    mov rdx, data_len
    syscall
    test rax, rax
    jne .fail

    ; Writing through a read-only descriptor is rejected.
    mov rax, SYS_WRITE_FD
    mov rdi, r12
    lea rsi, [data]
    mov rdx, data_len
    syscall
    test rax, rax
    jns .fail

    mov rax, SYS_CLOSE
    mov rdi, r12
    syscall
    test rax, rax
    js .fail

    ; Invalid descriptors are rejected.
    mov rax, SYS_CLOSE
    mov rdi, 999
    syscall
    test rax, rax
    jns .fail

    mov rax, SYS_READ
    mov rdi, 999
    lea rsi, [rsp]
    mov rdx, 4
    syscall
    test rax, rax
    jns .fail

    mov rax, SYS_READ
    mov rdi, 0x100000000
    lea rsi, [rsp]
    mov rdx, 4
    syscall
    test rax, rax
    jns .fail

    mov rax, SYS_WRITE_FD
    mov rdi, 0x100000000
    lea rsi, [data]
    mov rdx, data_len
    syscall
    test rax, rax
    jns .fail

    mov rax, SYS_OPEN
    lea rdi, [path]
    xor rsi, rsi
    xor rdx, rdx
    syscall
    test rax, rax
    js .fail
    mov r12, rax

    ; Invalid user pointers must fail without faulting the kernel.
    mov rax, SYS_READ
    mov rdi, r12
    mov rsi, 0xFFFF800000000000
    mov rdx, 4
    syscall
    test rax, rax
    jns .fail

    mov rax, SYS_WRITE_FD
    mov rdi, 1
    mov rsi, 0xFFFF800000000000
    mov rdx, 4
    syscall
    test rax, rax
    jns .fail

    mov rax, SYS_CLOSE
    mov rdi, r12
    syscall
    test rax, rax
    js .fail

    ; Standard descriptors are installed and writable.
    mov rax, SYS_WRITE_FD
    mov rdi, 1
    lea rsi, [stdout_message]
    mov rdx, stdout_message_end - stdout_message
    syscall
    cmp rax, stdout_message_end - stdout_message
    jne .fail

    mov rax, SYS_WRITE_FD
    mov rdi, 2
    lea rsi, [stderr_message]
    mov rdx, stderr_message_end - stderr_message
    syscall
    cmp rax, stderr_message_end - stderr_message
    jne .fail

    ; A zero-length stdin read does not block.
    mov rax, SYS_READ
    xor rdi, rdi
    lea rsi, [rsp]
    xor rdx, rdx
    syscall
    test rax, rax
    jne .fail

    ; Leave a descriptor open on purpose. The kernel must close it when the
    ; task exits; the parent test checks that no open-file description leaks.
    mov rax, SYS_OPEN
    lea rdi, [leak_path]
    mov rsi, O_RDWR | O_CREAT | O_TRUNC
    xor rdx, rdx
    syscall
    test rax, rax
    js .fail
    mov r12, rax

    mov rax, SYS_WRITE_FD
    mov rdi, r12
    lea rsi, [leak_data]
    mov rdx, leak_data_len
    syscall
    cmp rax, leak_data_len
    jne .fail

    mov rax, SYS_EXIT
    xor rdi, rdi
    syscall
    jmp $

.fail:
    mov rax, SYS_EXIT
    mov rdi, 1
    int 0x80
    jmp $

section .rodata
path: db "fd-syscall", 0
data: db "fd-syscall-data", 0
data_end:
data_len equ data_end - data - 1
leak_path: db "fd-leak", 0
leak_data: db "fd-leak-data", 0
leak_data_end:
leak_data_len equ leak_data_end - leak_data - 1
start_message: db "C.O.N.D.R fds: start", 10
start_message_end:
stdout_message: db "C.O.N.D.R fds: stdio ok", 10
stdout_message_end:
stderr_message: db "C.O.N.D.R fds: stderr ok", 10
stderr_message_end:

section .note.GNU-stack noalloc noexec nowrite progbits

bits 64
default rel
global _start

%include "condr/syscall.inc"
; Exercises the user-memory validation paths that must fail without consuming
; data, advancing a file offset, or losing an IPC message:
;   1. SYS_READ -> read-only page: -EFAULT, file offset unchanged
;   2. SYS_READ -> PROT_NONE page: -EFAULT, file offset unchanged
;   3. SYS_READ -> unmapped page: -EFAULT, file offset unchanged
;   4. SYS_READ crossing into a read-only page: -EFAULT, no partial write
;   5. SYS_READ -> untouched writable demand page: succeeds and materializes
;   6. stdin SYS_READ -> read-only page: -EFAULT, no data consumed
;   7. SYS_IPC_RECEIVE -> read-only buffer: -1, message still queued
; Exits 0 on success.
section .text
_start:
    cld
    sub rsp, 0x200

    ; Persistent read-only destination page used by cases 1 and 6.
    xor edi, edi
    mov esi, 0x1000
    mov edx, CONDR_PROT_READ
    mov r10d, CONDR_MAP_PRIVATE | CONDR_MAP_ANONYMOUS
    mov eax, SYS_MMAP
    syscall
    test rax, rax
    js fail
    mov rbp, rax

    ; Create a small file and close the write descriptor.
    mov eax, SYS_OPEN
    lea rdi, [path]
    mov esi, CONDR_O_RDWR | CONDR_O_CREAT | CONDR_O_TRUNC
    xor edx, edx
    syscall
    test rax, rax
    js fail
    mov r12, rax
    mov eax, SYS_FD_WRITE
    mov rdi, r12
    lea rsi, [content]
    mov edx, content_len
    syscall
    cmp rax, content_len
    jne fail
    mov eax, SYS_CLOSE
    mov rdi, r12
    syscall
    test rax, rax
    js fail

    ; 1. File read into a read-only mapping fails; offset stays at zero.
    call open_read
    test rax, rax
    js fail
    mov r12, rax
    mov eax, SYS_READ
    mov rdi, r12
    mov rsi, rbp
    mov edx, 8
    syscall
    cmp rax, -CONDR_EFAULT
    jne fail
    mov eax, SYS_READ
    mov rdi, r12
    lea rsi, [rsp]
    mov edx, 1
    syscall
    cmp rax, 1
    jne fail
    cmp byte [rsp], 'A'
    jne fail
    call close_current

    ; 2. PROT_NONE destination fails before reading.
    call open_read
    test rax, rax
    js fail
    mov r12, rax
    xor edi, edi
    mov esi, 0x1000
    xor edx, edx
    mov r10d, CONDR_MAP_PRIVATE | CONDR_MAP_ANONYMOUS
    mov eax, SYS_MMAP
    syscall
    test rax, rax
    js fail
    mov r13, rax
    mov eax, SYS_READ
    mov rdi, r12
    mov rsi, r13
    mov edx, 8
    syscall
    cmp rax, -CONDR_EFAULT
    jne fail
    mov eax, SYS_READ
    mov rdi, r12
    lea rsi, [rsp]
    mov edx, 1
    syscall
    cmp rax, 1
    jne fail
    cmp byte [rsp], 'A'
    jne fail
    call close_current

    ; 3. Unmapped address inside the user address space fails.
    call open_read
    test rax, rax
    js fail
    mov r12, rax
    xor edi, edi
    mov eax, SYS_BRK
    syscall
    test rax, rax
    js fail
    mov r15, rax
    lea rsi, [r15 + 0x100000]
    mov eax, SYS_READ
    mov rdi, r12
    mov edx, 8
    syscall
    cmp rax, -CONDR_EFAULT
    jne fail
    mov eax, SYS_READ
    mov rdi, r12
    lea rsi, [rsp]
    mov edx, 1
    syscall
    cmp rax, 1
    jne fail
    cmp byte [rsp], 'A'
    jne fail
    call close_current

    ; 4. A range that starts writable but crosses into a read-only page must
    ; fail without modifying the writable prefix.
    xor edi, edi
    mov esi, 0x1000
    mov edx, CONDR_PROT_READ | CONDR_PROT_WRITE
    mov r10d, CONDR_MAP_PRIVATE | CONDR_MAP_ANONYMOUS
    mov eax, SYS_MMAP
    syscall
    test rax, rax
    js fail
    mov r13, rax
    xor edi, edi
    mov esi, 0x1000
    mov edx, CONDR_PROT_READ
    mov r10d, CONDR_MAP_PRIVATE | CONDR_MAP_ANONYMOUS
    mov eax, SYS_MMAP
    syscall
    test rax, rax
    js fail
    mov r14, rax
    lea rax, [r13 + 0x1000]
    cmp r14, rax
    jne fail
    mov dword [r13 + 0x1000 - 4], 0x11223344
    call open_read
    test rax, rax
    js fail
    mov r12, rax
    lea rsi, [r13 + 0x1000 - 4]
    mov eax, SYS_READ
    mov rdi, r12
    mov edx, 8
    syscall
    cmp rax, -CONDR_EFAULT
    jne fail
    cmp dword [r13 + 0x1000 - 4], 0x11223344
    jne fail
    call close_current

    ; 5. An untouched writable demand page is materialized by copy_to_user.
    call open_read
    test rax, rax
    js fail
    mov r12, rax
    xor edi, edi
    mov esi, 0x1000
    mov edx, CONDR_PROT_READ | CONDR_PROT_WRITE
    mov r10d, CONDR_MAP_PRIVATE | CONDR_MAP_ANONYMOUS
    mov eax, SYS_MMAP
    syscall
    test rax, rax
    js fail
    mov r13, rax
    mov eax, SYS_READ
    mov rdi, r12
    mov rsi, r13
    mov edx, 8
    syscall
    cmp rax, 8
    jne fail
    mov rdi, r13
    lea rsi, [content]
    mov ecx, 8
    repe cmpsb
    jne fail
    call close_current

    ; 6. A blocking stdin read must reject a read-only destination before it
    ; can consume any console input.
    mov eax, SYS_READ
    xor edi, edi
    mov rsi, rbp
    mov edx, 1
    syscall
    cmp rax, -CONDR_EFAULT
    jne fail

    ; 7. IPC receive validates its destination before dequeuing, so the
    ; rejected receive must leave the message available for the next call.
    mov eax, SYS_SERVICE_REGISTER
    lea rdi, [service_name]
    mov esi, service_len
    syscall
    test rax, rax
    js fail
    mov r12, rax
    mov eax, SYS_SERVICE_CONNECT
    lea rdi, [service_name]
    mov esi, service_len
    syscall
    test rax, rax
    js fail
    mov r13, rax
    mov eax, SYS_SERVICE_ACCEPT
    mov rdi, r12
    syscall
    test rax, rax
    js fail
    mov r14, rax
    mov eax, SYS_IPC_SEND
    mov rdi, r13
    lea rsi, [ipc_payload]
    mov edx, ipc_len
    syscall
    cmp rax, ipc_len
    jne fail
    mov eax, SYS_IPC_RECEIVE
    mov rdi, r14
    mov rsi, rbp
    mov edx, 64
    syscall
    cmp rax, CONDR_SYSCALL_FAILURE
    jne fail
    mov eax, SYS_IPC_RECEIVE
    mov rdi, r14
    lea rsi, [rsp + 0x40]
    mov edx, 64
    syscall
    cmp rax, ipc_len
    jne fail
    lea rdi, [rsp + 0x40]
    lea rsi, [ipc_payload]
    mov ecx, ipc_len
    repe cmpsb
    jne fail

    mov eax, SYS_WRITE
    lea rdi, [ok_message]
    mov esi, ok_message_end - ok_message
    int 0x80
    mov eax, SYS_EXIT
    xor edi, edi
    syscall
    jmp $

fail:
    cld
    mov eax, SYS_WRITE
    lea rdi, [failure]
    mov esi, failure_end - failure
    syscall
    mov eax, SYS_EXIT
    mov edi, 1
    syscall
    jmp $

open_read:
    mov eax, SYS_OPEN
    lea rdi, [path]
    xor esi, esi
    xor edx, edx
    syscall
    ret

close_current:
    mov eax, SYS_CLOSE
    mov rdi, r12
    syscall
    test rax, rax
    js fail
    ret

section .rodata
path: db "/read_guard", 0
content: db "ABCDEFGH"
content_len equ $ - content
service_name: db "/read_guard_svc", 0
service_len equ $ - service_name - 1
ipc_payload: db "condr-ipc-guard"
ipc_len equ $ - ipc_payload
ok_message: db "C.O.N.D.R read_guard: ok", 10
ok_message_end:
failure: db "C.O.N.D.R read_guard: failed", 10
failure_end:

section .note.GNU-stack noalloc noexec nowrite progbits

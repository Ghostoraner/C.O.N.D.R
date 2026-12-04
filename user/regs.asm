bits 64
default rel
global _start

%define SYS_BRK 13
%define SYS_EXIT 2

section .text
_start:
    mov rbx, 0x1111111111111111
    mov rbp, 0x2222222222222222
    mov r12, 0x3333333333333333
    mov r13, 0x4444444444444444
    mov r14, 0x5555555555555555
    mov r15, 0x6666666666666666
    mov r8,  0x7777777777777777
    mov r9,  0x8888888888888888
    mov r10, 0x9999999999999999
    mov rsi, 0xAAAAAAAAAAAAAAAA
    mov rdx, 0xBBBBBBBBBBBBBBBB
    xor rdi, rdi

    mov rax, SYS_BRK
    syscall

    mov rcx, 0x1111111111111111
    cmp rbx, rcx
    jne .fail
    mov rcx, 0x2222222222222222
    cmp rbp, rcx
    jne .fail
    mov rcx, 0x3333333333333333
    cmp r12, rcx
    jne .fail
    mov rcx, 0x4444444444444444
    cmp r13, rcx
    jne .fail
    mov rcx, 0x5555555555555555
    cmp r14, rcx
    jne .fail
    mov rcx, 0x6666666666666666
    cmp r15, rcx
    jne .fail
    mov rcx, 0x7777777777777777
    cmp r8, rcx
    jne .fail
    mov rcx, 0x8888888888888888
    cmp r9, rcx
    jne .fail
    mov rcx, 0x9999999999999999
    cmp r10, rcx
    jne .fail
    mov rcx, 0xAAAAAAAAAAAAAAAA
    cmp rsi, rcx
    jne .fail
    mov rcx, 0xBBBBBBBBBBBBBBBB
    cmp rdx, rcx
    jne .fail
    test rdi, rdi
    jne .fail

    mov rax, SYS_EXIT
    xor rdi, rdi
    int 0x80
    jmp .halt

.fail:
    mov rax, SYS_EXIT
    mov rdi, 1
    int 0x80

.halt:
    jmp .halt

section .note.GNU-stack noalloc noexec nowrite progbits

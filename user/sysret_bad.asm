bits 64
default rel
global _start

%include "condr/syscall.inc"
section .text
_start:
    mov rax, SYS_READ
    xor rdi, rdi
    xor rsi, rsi
    xor rdx, rdx
    mov rsp, 0x0000800000000000
    syscall

    mov rax, SYS_EXIT
    mov rdi, 99
    int 0x80
    jmp $

section .note.GNU-stack noalloc noexec nowrite progbits

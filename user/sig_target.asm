bits 64
default rel
global _start

%include "condr/syscall.inc"
; A foreground/child process used by the signal tests. It parks in sleep_ms
; forever until a signal retires it.

section .text
_start:
.loop:
    mov rax, SYS_SLEEP_MS
    mov rdi, 1000
    syscall
    jmp .loop

section .note.GNU-stack noalloc noexec nowrite progbits

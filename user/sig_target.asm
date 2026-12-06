bits 64
default rel
global _start

; A foreground/child process used by the signal tests. It parks in sleep_ms
; forever until a signal retires it.

%define SYS_SLEEP_MS 11

section .text
_start:
.loop:
    mov rax, SYS_SLEEP_MS
    mov rdi, 1000
    syscall
    jmp .loop

section .note.GNU-stack noalloc noexec nowrite progbits

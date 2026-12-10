bits 64
default rel
global _start

%include "condr/syscall.inc"
; Reaches the legacy int 0x80 dispatcher with a non-canonical user RSP. The
; kernel must validate the saved frame and retire the task with SIGSEGV
; (exit status 128+13=141) instead of faulting while returning to Ring 3.
; If it ever returns, report the failure and exit 1.
section .text
_start:
    cld
    mov r15, rsp
    mov rsp, 0x0000800000000000
    mov rax, SYS_EXIT
    xor rdi, rdi
    int 0x80

    ; The kernel should have retired the task. If execution resumes, restore
    ; a canonical stack before reporting the failure.
    mov rsp, r15
    cld
    mov rax, SYS_WRITE
    lea rdi, [failure]
    mov rsi, failure_end - failure
    syscall
    mov rax, SYS_EXIT
    mov rdi, 1
    syscall
    jmp $

section .rodata
failure: db "C.O.N.D.R int80_bad: survived an invalid frame", 10
failure_end:

section .note.GNU-stack noalloc noexec nowrite progbits

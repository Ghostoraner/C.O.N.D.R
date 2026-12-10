bits 64
default rel
global _start

%include "condr/syscall.inc"
; Verifies that every kernel entry path clears DF for C/C++ code while
; preserving the user's own DF in the saved RFLAGS:
;   * DF set across a legacy int 0x80 write
;   * DF set across a native SYSCALL that blocks in sleep_ms (timer IRQ)
;   * DF set across a legacy int 0x80 sleep (timer IRQ)
; Exits 0 on success.
section .text
_start:
    cld
    std

    mov rax, SYS_WRITE
    lea rdi, [message]
    mov rsi, message_end - message
    int 0x80
    cmp rax, message_end - message
    jne .fail

    ; The kernel must restore the user's DF, not leak its own cleared DF.
    pushfq
    pop rcx
    test rcx, 0x400
    jz .fail

    ; Native SYSCALL blocks, so a timer interrupt is delivered while the user
    ; has DF set. The common ISR entry must clear DF before calling C++.
    mov rax, SYS_SLEEP_MS
    mov rdi, 1
    syscall

    pushfq
    pop rcx
    test rcx, 0x400
    jz .fail

    ; Same check through the legacy interrupt entry path.
    mov rax, SYS_SLEEP_MS
    mov rdi, 1
    int 0x80

    pushfq
    pop rcx
    test rcx, 0x400
    jz .fail

    cld
    mov rax, SYS_EXIT
    xor rdi, rdi
    syscall
    jmp $

.fail:
    cld
    mov rax, SYS_WRITE
    lea rdi, [failure]
    mov rsi, failure_end - failure
    int 0x80
    mov rax, SYS_EXIT
    mov rdi, 1
    syscall
    jmp $

section .rodata
message: db "C.O.N.D.R df: ok", 10
message_end:
failure: db "C.O.N.D.R df: failed", 10
failure_end:

section .note.GNU-stack noalloc noexec nowrite progbits

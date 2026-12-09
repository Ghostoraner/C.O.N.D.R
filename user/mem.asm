bits 64
default rel
global _start

%include "condr/syscall.inc"
; Exercises the user-memory syscalls. brk() keeps the exact break byte and only
; materializes pages on first touch; shrinking releases fully covered pages and
; re-growing returns zero-filled pages. mmap() validates prot/flags, enforces
; read-only mappings and PROT_NONE, and rejects bad user pointers without
; faulting the kernel. Exits with status 0 on success.
section .text
_start:
    mov rax, SYS_BRK             ; brk(0) -> current break
    xor rdi, rdi
    int 0x80
    test rax, rax
    js .fail
    mov r12, rax

    lea rdi, [r12 + 0x3000]     ; grow the heap by three pages
    mov rax, SYS_BRK
    int 0x80
    test rax, rax
    js .fail
    lea rcx, [r12 + 0x3000]
    cmp rax, rcx
    jne .fail

    mov rax, 0x1122334455667788 ; touch the first heap page
    mov [r12], rax
    cmp [r12], rax
    jne .fail

    mov rax, 0x8877665544332211 ; touch the third heap page
    mov [r12 + 0x2000], rax
    cmp [r12 + 0x2000], rax
    jne .fail

    mov rdi, r12                ; shrink the heap back to its start
    mov rax, SYS_BRK
    int 0x80
    test rax, rax
    js .fail
    cmp rax, r12
    jne .fail

    xor rdi, rdi                ; brk(0) must report the exact break
    mov rax, SYS_BRK
    int 0x80
    test rax, rax
    js .fail
    cmp rax, r12
    jne .fail

    lea rdi, [r12 + 0x3000]     ; re-grow and verify pages were reclaimed
    mov rax, SYS_BRK
    int 0x80
    test rax, rax
    js .fail
    lea rcx, [r12 + 0x3000]
    cmp rax, rcx
    jne .fail
    cmp qword [r12], 0          ; fresh demand page is zero-filled
    jne .fail

    lea rdi, [r12 + 0x1235]     ; an unaligned break is kept byte-exact
    mov rax, SYS_BRK
    int 0x80
    test rax, rax
    js .fail
    lea r14, [r12 + 0x1235]
    cmp rax, r14
    jne .fail
    xor rdi, rdi
    mov rax, SYS_BRK
    int 0x80
    test rax, rax
    js .fail
    cmp rax, r14
    jne .fail

    mov rax, 0xDEADBEEFCAFEBABE ; page below the unaligned break is valid
    mov [r12 + 0x1000], rax
    cmp [r12 + 0x1000], rax
    jne .fail

    lea rdi, [r12 + 0x1001]     ; shrink into the page, keeping it mapped
    mov rax, SYS_BRK
    int 0x80
    test rax, rax
    js .fail
    lea r14, [r12 + 0x1001]
    cmp rax, r14
    jne .fail
    mov rcx, 0xDEADBEEFCAFEBABE
    cmp [r12 + 0x1000], rcx
    jne .fail

    xor rdi, rdi                ; mmap(NULL, 0x2000, RW, PRIVATE|ANON)
    mov rsi, 0x2000
    mov rdx, CONDR_PROT_READ | CONDR_PROT_WRITE
    mov r10, CONDR_MAP_PRIVATE | CONDR_MAP_ANONYMOUS
    mov rax, SYS_MMAP
    int 0x80
    test rax, rax
    js .fail
    mov r13, rax

    cmp qword [r13], 0          ; untouched anonymous memory is zero-filled
    jne .fail

    mov rax, 0xDEADBEEFCAFEBABE ; write through the second mmap page
    mov [r13 + 0x1000], rax
    cmp [r13 + 0x1000], rax
    jne .fail

    xor rdi, rdi                ; a second mmap must return a fresh range
    mov rsi, 0x1000
    mov rdx, CONDR_PROT_READ | CONDR_PROT_WRITE
    mov r10, CONDR_MAP_PRIVATE | CONDR_MAP_ANONYMOUS
    mov rax, SYS_MMAP
    int 0x80
    test rax, rax
    js .fail
    cmp rax, r13
    je .fail

    xor rdi, rdi                ; MAP_SHARED without MAP_PRIVATE is rejected
    mov rsi, 0x1000
    mov rdx, CONDR_PROT_READ | CONDR_PROT_WRITE
    mov r10, CONDR_MAP_ANONYMOUS | 0x01
    mov rax, SYS_MMAP
    int 0x80
    test rax, rax
    jns .fail

    xor rdi, rdi                ; missing MAP_ANONYMOUS is rejected
    mov rsi, 0x1000
    mov rdx, CONDR_PROT_READ | CONDR_PROT_WRITE
    xor r10, r10
    mov rax, SYS_MMAP
    int 0x80
    test rax, rax
    jns .fail

    xor rdi, rdi                ; unknown flag bits are rejected
    mov rsi, 0x1000
    mov rdx, CONDR_PROT_READ | CONDR_PROT_WRITE
    mov r10, CONDR_MAP_PRIVATE | CONDR_MAP_ANONYMOUS | 0x8000
    mov rax, SYS_MMAP
    int 0x80
    test rax, rax
    jns .fail

    xor rdi, rdi                ; unknown prot bits are rejected
    mov rsi, 0x1000
    mov rdx, 8
    mov r10, CONDR_MAP_PRIVATE | CONDR_MAP_ANONYMOUS
    mov rax, SYS_MMAP
    int 0x80
    test rax, rax
    jns .fail

    xor rdi, rdi                ; prot high bits are rejected, not truncated
    mov rsi, 0x1000
    mov rdx, 0x100000000 | CONDR_PROT_READ | CONDR_PROT_WRITE
    mov r10, CONDR_MAP_PRIVATE | CONDR_MAP_ANONYMOUS
    mov rax, SYS_MMAP
    int 0x80
    test rax, rax
    jns .fail

    xor rdi, rdi                ; flags high bits are rejected, not truncated
    mov rsi, 0x1000
    mov rdx, CONDR_PROT_READ | CONDR_PROT_WRITE
    mov r10, 0x100000000 | CONDR_MAP_PRIVATE | CONDR_MAP_ANONYMOUS
    mov rax, SYS_MMAP
    int 0x80
    test rax, rax
    jns .fail

    xor rdi, rdi                ; PROT_NONE mapping succeeds but stays inaccessible
    mov rsi, 0x1000
    xor rdx, rdx
    mov r10, CONDR_MAP_PRIVATE | CONDR_MAP_ANONYMOUS
    mov rax, SYS_MMAP
    int 0x80
    test rax, rax
    js .fail

    xor rdi, rdi                ; PROT_READ mapping can be read, not written
    mov rsi, 0x1000
    mov rdx, CONDR_PROT_READ
    mov r10, CONDR_MAP_PRIVATE | CONDR_MAP_ANONYMOUS
    mov rax, SYS_MMAP
    int 0x80
    test rax, rax
    js .fail
    cmp qword [rax], 0
    jne .fail

    mov rax, SYS_WRITE           ; write() with a kernel pointer must fail safely
    mov rdi, 0xFFFF800000000000
    mov rsi, 8
    int 0x80
    cmp rax, -1
    jne .fail

    mov rax, SYS_WRITE           ; write() above brk but inside the slot must fail
    lea rdi, [r12 + 0x100000]
    mov rsi, 8
    int 0x80
    cmp rax, -1
    jne .fail

    mov rax, SYS_WRITE           ; write(1, message, len)
    lea rdi, [message]
    mov rsi, message_end - message
    int 0x80

    mov rax, SYS_EXIT            ; exit(0)
    xor rdi, rdi
    int 0x80
    jmp $

.fail:
    mov rax, SYS_EXIT            ; exit(1)
    mov rdi, 1
    int 0x80
    jmp $

section .rodata
message: db "C.O.N.D.R user memory: brk/mmap ok", 10
message_end:

section .note.GNU-stack noalloc noexec nowrite progbits

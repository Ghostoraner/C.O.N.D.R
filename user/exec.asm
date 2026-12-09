bits 64
default rel
global _start

%include "condr/syscall.inc"
; Real protection tests. Each mode maps one anonymous page and then performs a
; genuine Ring 3 access:
;   exec (default)  PROT_READ|PROT_WRITE|PROT_EXEC, write a tiny stub and call it
;   read            PROT_READ, instruction fetch (must be denied)
;   none            PROT_NONE, instruction fetch (must be denied)
;   write           PROT_READ, materialize by reading, then write (must be denied)
;   prnone          PROT_NONE, read (must be denied)
; Successful execution prints a marker and exits 0; denied accesses fault and
; the kernel terminates the task with status 128 + #PF (142).
section .text
_start:
    mov r12, [rsp]              ; argc
    lea r13, [rsp + 8]          ; argv
    cmp r12, 2
    jb .exec
    mov rax, [r13 + 8]          ; argv[1]
    mov al, [rax]
    cmp al, 'r'
    je .read
    cmp al, 'n'
    je .none
    cmp al, 'w'
    je .write
    cmp al, 'p'
    je .prnone

.exec:
    xor rdi, rdi                ; mmap(NULL, 0x1000, RWX, PRIVATE|ANON)
    mov rsi, 0x1000
    mov rdx, CONDR_PROT_READ | CONDR_PROT_WRITE | CONDR_PROT_EXEC
    mov r10, CONDR_MAP_PRIVATE | CONDR_MAP_ANONYMOUS
    mov rax, SYS_MMAP
    int 0x80
    test rax, rax
    js .fail
    mov r15, rax

    mov dword [r15], 0x00C3C031 ; xor eax, eax; ret
    call r15

    mov rax, SYS_WRITE          ; write(1, exec_message, len)
    lea rdi, [exec_message]
    mov rsi, exec_message_end - exec_message
    int 0x80

    mov rax, SYS_EXIT           ; exit(0)
    xor rdi, rdi
    int 0x80
    jmp $

.read:
    xor rdi, rdi                ; mmap(NULL, 0x1000, PROT_READ, PRIVATE|ANON)
    mov rsi, 0x1000
    mov rdx, CONDR_PROT_READ
    mov r10, CONDR_MAP_PRIVATE | CONDR_MAP_ANONYMOUS
    mov rax, SYS_MMAP
    int 0x80
    test rax, rax
    js .fail
    mov r15, rax

    mov rax, SYS_WRITE          ; write(1, read_message, len)
    lea rdi, [read_message]
    mov rsi, read_message_end - read_message
    int 0x80

    call r15                    ; instruction fetch from a non-executable page
    jmp .fail

.none:
    xor rdi, rdi                ; mmap(NULL, 0x1000, PROT_NONE, PRIVATE|ANON)
    mov rsi, 0x1000
    xor rdx, rdx
    mov r10, CONDR_MAP_PRIVATE | CONDR_MAP_ANONYMOUS
    mov rax, SYS_MMAP
    int 0x80
    test rax, rax
    js .fail
    mov r15, rax

    mov rax, SYS_WRITE          ; write(1, none_message, len)
    lea rdi, [none_message]
    mov rsi, none_message_end - none_message
    int 0x80

    call r15                    ; instruction fetch from PROT_NONE
    jmp .fail

.write:
    xor rdi, rdi                ; mmap(NULL, 0x1000, PROT_READ, PRIVATE|ANON)
    mov rsi, 0x1000
    mov rdx, CONDR_PROT_READ
    mov r10, CONDR_MAP_PRIVATE | CONDR_MAP_ANONYMOUS
    mov rax, SYS_MMAP
    int 0x80
    test rax, rax
    js .fail
    mov r15, rax

    mov cl, [r15]               ; materialize the read-only page

    mov rax, SYS_WRITE          ; write(1, write_message, len)
    lea rdi, [write_message]
    mov rsi, write_message_end - write_message
    int 0x80

    mov byte [r15], 0           ; write through a read-only mapping
    jmp .fail

.prnone:
    xor rdi, rdi                ; mmap(NULL, 0x1000, PROT_NONE, PRIVATE|ANON)
    mov rsi, 0x1000
    xor rdx, rdx
    mov r10, CONDR_MAP_PRIVATE | CONDR_MAP_ANONYMOUS
    mov rax, SYS_MMAP
    int 0x80
    test rax, rax
    js .fail
    mov r15, rax

    mov rax, SYS_WRITE          ; write(1, prnone_message, len)
    lea rdi, [prnone_message]
    mov rsi, prnone_message_end - prnone_message
    int 0x80

    mov cl, [r15]               ; read from PROT_NONE
    jmp .fail

.fail:
    mov rax, SYS_EXIT           ; exit(1)
    mov rdi, 1
    int 0x80
    jmp $

section .rodata
exec_message:   db "C.O.N.D.R user exec: PROT_EXEC ok", 10
exec_message_end:
read_message:   db "C.O.N.D.R user exec: trying PROT_READ", 10
read_message_end:
none_message:   db "C.O.N.D.R user exec: trying PROT_NONE", 10
none_message_end:
write_message:  db "C.O.N.D.R user exec: trying write to PROT_READ", 10
write_message_end:
prnone_message: db "C.O.N.D.R user exec: trying read from PROT_NONE", 10
prnone_message_end:

section .note.GNU-stack noalloc noexec nowrite progbits

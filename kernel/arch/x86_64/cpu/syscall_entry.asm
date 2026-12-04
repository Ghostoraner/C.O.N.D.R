bits 64
section .text

extern syscall_entry_dispatch
extern syscall_return_check
extern g_syscall_stack_top
global syscall_entry

; Register frame offsets, matching nord::arch::Registers.
%define R15      0
%define R14      8
%define R13      16
%define R12      24
%define R11      32
%define R10      40
%define R9       48
%define R8       56
%define RBP      64
%define RDI      72
%define RSI      80
%define RDX      88
%define RCX      96
%define RBX      104
%define RAX      112
%define VECTOR   120
%define ERROR    128
%define RIP      136
%define CS       144
%define RFLAGS   152
%define RSP      160
%define SS       168

; SYSCALL does not switch RSP, so the entry stub must move to the current
; task's kernel stack before touching memory. FMASK clears IF on entry, making
; the global user-RSP scratch safe on this single-CPU kernel.
syscall_entry:
    mov [rel g_syscall_user_rsp], rsp
    mov rsp, [rel g_syscall_stack_top]

    ; Build the same layout as isr_common. The hardware saved the user RIP in
    ; RCX and the user RFLAGS in R11.
    push qword 0x1B             ; SS = USER_DATA
    push qword [rel g_syscall_user_rsp]
    push r11                    ; RFLAGS
    push qword 0x23             ; CS = USER_CODE
    push rcx                    ; RIP
    push qword 0               ; error code
    push qword 0x80            ; vector (shared dispatcher)

    push rax
    push rbx
    push rcx
    push rdx
    push rsi
    push rdi
    push rbp
    push r8
    push r9
    push r10
    push r11
    push r12
    push r13
    push r14
    push r15

    mov rdi, rsp
    call syscall_entry_dispatch
    mov rbx, rax
    mov rdi, rax
    call syscall_return_check
    test eax, eax
    jz .iret

    ; SYSRETQ path. RCX/R11 are part of the syscall ABI and are loaded from
    ; the validated user frame. Load RBX last because it holds the frame base.
    mov rcx, [rbx + RIP]
    mov r11, [rbx + RFLAGS]
    mov rsp, [rbx + RSP]

    mov r15, [rbx + R15]
    mov r14, [rbx + R14]
    mov r13, [rbx + R13]
    mov r12, [rbx + R12]
    mov r10, [rbx + R10]
    mov r9,  [rbx + R9]
    mov r8,  [rbx + R8]
    mov rbp, [rbx + RBP]
    mov rdi, [rbx + RDI]
    mov rsi, [rbx + RSI]
    mov rdx, [rbx + RDX]
    mov rax, [rbx + RAX]
    mov rbx, [rbx + RBX]
    o64 sysret

.iret:
    mov rsp, rbx
    pop r15
    pop r14
    pop r13
    pop r12
    pop r11
    pop r10
    pop r9
    pop r8
    pop rbp
    pop rdi
    pop rsi
    pop rdx
    pop rcx
    pop rbx
    pop rax
    add rsp, 16
    iretq

section .bss
g_syscall_user_rsp:
    resq 1

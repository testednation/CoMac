/*
 * CoMac x64 System V AMD64 <-> Win64 ABI Trampoline (GAS / MinGW-w64)
 * Includes comac_call_sysv_imp() and SEH-safe comac_unwind_exit().
 */
.intel_syntax noprefix
.data
.align 8
g_comac_exit_rsp: .quad 0
g_comac_exit_rbp: .quad 0

.text
.globl comac_enter_macho_main
.def comac_enter_macho_main; .scl 2; .type 32; .endef
.globl comac_call_sysv_imp3
.def comac_call_sysv_imp3; .scl 2; .type 32; .endef
.globl comac_call_sysv_imp_rect
.def comac_call_sysv_imp_rect; .scl 2; .type 32; .endef
.globl comac_unwind_exit
.def comac_unwind_exit; .scl 2; .type 32; .endef

comac_enter_macho_main:
    push rbp
    mov  rbp, rsp
    push rbx
    push rdi
    push rsi
    push r12
    push r13
    push r14
    push r15

    sub  rsp, 184

    movdqa [rsp + 0],   xmm6
    movdqa [rsp + 16],  xmm7
    movdqa [rsp + 32],  xmm8
    movdqa [rsp + 48],  xmm9
    movdqa [rsp + 64],  xmm10
    movdqa [rsp + 80],  xmm11
    movdqa [rsp + 96],  xmm12
    movdqa [rsp + 112], xmm13
    movdqa [rsp + 128], xmm14
    movdqa [rsp + 144], xmm15

    mov  rax, [rip + g_comac_exit_rsp]
    mov  [rsp + 160], rax
    mov  rax, [rip + g_comac_exit_rbp]
    mov  [rsp + 168], rax

    mov  [rip + g_comac_exit_rsp], rsp
    mov  [rip + g_comac_exit_rbp], rbp

    mov  rax, rcx
    mov  edi, edx
    mov  rsi, r8
    mov  rdx, r9
    mov  rcx, [rbp + 48]

    call rax

.Lcomac_exit_epilog_x64:
    mov  rcx, [rsp + 160]
    mov  [rip + g_comac_exit_rsp], rcx
    mov  rcx, [rsp + 168]
    mov  [rip + g_comac_exit_rbp], rcx

    movdqa xmm6,  [rsp + 0]
    movdqa xmm7,  [rsp + 16]
    movdqa xmm8,  [rsp + 32]
    movdqa xmm9,  [rsp + 48]
    movdqa xmm10, [rsp + 64]
    movdqa xmm11, [rsp + 80]
    movdqa xmm12, [rsp + 96]
    movdqa xmm13, [rsp + 112]
    movdqa xmm14, [rsp + 128]
    movdqa xmm15, [rsp + 144]

    add  rsp, 184
    pop  r15
    pop  r14
    pop  r13
    pop  r12
    pop  rsi
    pop  rdi
    pop  rbx
    pop  rbp
    ret

comac_call_sysv_imp3:
    push rbp
    mov  rbp, rsp
    push rbx
    push rdi
    push rsi
    push r12
    push r13
    push r14
    push r15

    sub  rsp, 168

    movdqa [rsp + 0],   xmm6
    movdqa [rsp + 16],  xmm7
    movdqa [rsp + 32],  xmm8
    movdqa [rsp + 48],  xmm9
    movdqa [rsp + 64],  xmm10
    movdqa [rsp + 80],  xmm11
    movdqa [rsp + 96],  xmm12
    movdqa [rsp + 112], xmm13
    movdqa [rsp + 128], xmm14
    movdqa [rsp + 144], xmm15

    mov  rax, rcx
    mov  rdi, rdx
    mov  rsi, r8
    mov  rdx, r9
    mov  rcx, [rbp + 48]
    mov  r8,  [rbp + 56]

    call rax

    movdqa xmm6,  [rsp + 0]
    movdqa xmm7,  [rsp + 16]
    movdqa xmm8,  [rsp + 32]
    movdqa xmm9,  [rsp + 48]
    movdqa xmm10, [rsp + 64]
    movdqa xmm11, [rsp + 80]
    movdqa xmm12, [rsp + 96]
    movdqa xmm13, [rsp + 112]
    movdqa xmm14, [rsp + 128]
    movdqa xmm15, [rsp + 144]

    add  rsp, 168
    pop  r15
    pop  r14
    pop  r13
    pop  r12
    pop  rsi
    pop  rdi
    pop  rbx
    pop  rbp
    ret

/* void *comac_call_sysv_imp_rect(void *imp, void *self, const char *sel, const double rect[4]) */
comac_call_sysv_imp_rect:
    push rbp
    mov  rbp, rsp
    push rbx
    push rdi
    push rsi
    push r12
    push r13
    push r14
    push r15

    sub  rsp, 200

    movdqa [rsp + 32],  xmm6
    movdqa [rsp + 48],  xmm7
    movdqa [rsp + 64],  xmm8
    movdqa [rsp + 80],  xmm9
    movdqa [rsp + 96],  xmm10
    movdqa [rsp + 112], xmm11
    movdqa [rsp + 128], xmm12
    movdqa [rsp + 144], xmm13
    movdqa [rsp + 160], xmm14
    movdqa [rsp + 176], xmm15

    mov  rax, [r9 + 0]
    mov  [rsp + 0], rax
    mov  rax, [r9 + 8]
    mov  [rsp + 8], rax
    mov  rax, [r9 + 16]
    mov  [rsp + 16], rax
    mov  rax, [r9 + 24]
    mov  [rsp + 24], rax

    mov  rax, rcx
    mov  rdi, rdx
    mov  rsi, r8

    call rax

    movdqa xmm6,  [rsp + 32]
    movdqa xmm7,  [rsp + 48]
    movdqa xmm8,  [rsp + 64]
    movdqa xmm9,  [rsp + 80]
    movdqa xmm10, [rsp + 96]
    movdqa xmm11, [rsp + 112]
    movdqa xmm12, [rsp + 128]
    movdqa xmm13, [rsp + 144]
    movdqa xmm14, [rsp + 160]
    movdqa xmm15, [rsp + 176]

    add  rsp, 200
    pop  r15
    pop  r14
    pop  r13
    pop  r12
    pop  rsi
    pop  rdi
    pop  rbx
    pop  rbp
    ret

comac_unwind_exit:
    mov  eax, ecx
    mov  rsp, [rip + g_comac_exit_rsp]
    mov  rbp, [rip + g_comac_exit_rbp]
    jmp  .Lcomac_exit_epilog_x64

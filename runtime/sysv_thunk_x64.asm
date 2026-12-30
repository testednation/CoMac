; =============================================================================
; CoMac x64 System V AMD64 <-> Win64 ABI Trampoline (MASM / ml64.exe)
;
; Provides:
;   - comac_enter_macho_main(entry, argc, argv, envp, apple)
;   - comac_call_sysv_imp(imp, self, sel, a0, a1)  [Win64 -> SysV guest IMP]
;   - comac_unwind_exit(code)                      [SEH-safe non-returning _exit]
; =============================================================================

OPTION CASEMAP:NONE

.DATA
g_comac_exit_rsp QWORD 0
g_comac_exit_rbp QWORD 0

.CODE

PUBLIC comac_enter_macho_main
PUBLIC comac_call_sysv_imp3
PUBLIC comac_call_sysv_imp_extra
PUBLIC comac_call_sysv_imp_rect
PUBLIC comac_unwind_exit

comac_enter_macho_main PROC FRAME
    push rbp
    .pushreg rbp
    mov  rbp, rsp
    .setframe rbp, 0
    push rbx
    .pushreg rbx
    push rdi
    .pushreg rdi
    push rsi
    .pushreg rsi
    push r12
    .pushreg r12
    push r13
    .pushreg r13
    push r14
    .pushreg r14
    push r15
    .pushreg r15

    sub  rsp, 184
    .allocstack 184

    movdqa xmmword ptr [rsp + 0],   xmm6
    .savexmm128 xmm6, 0
    movdqa xmmword ptr [rsp + 16],  xmm7
    .savexmm128 xmm7, 16
    movdqa xmmword ptr [rsp + 32],  xmm8
    .savexmm128 xmm8, 32
    movdqa xmmword ptr [rsp + 48],  xmm9
    .savexmm128 xmm9, 48
    movdqa xmmword ptr [rsp + 64],  xmm10
    .savexmm128 xmm10, 64
    movdqa xmmword ptr [rsp + 80],  xmm11
    .savexmm128 xmm11, 80
    movdqa xmmword ptr [rsp + 96],  xmm12
    .savexmm128 xmm12, 96
    movdqa xmmword ptr [rsp + 112], xmm13
    .savexmm128 xmm13, 112
    movdqa xmmword ptr [rsp + 128], xmm14
    .savexmm128 xmm14, 128
    movdqa xmmword ptr [rsp + 144], xmm15
    .savexmm128 xmm15, 144
    .endprolog

    mov  rax, qword ptr [g_comac_exit_rsp]
    mov  qword ptr [rsp + 160], rax
    mov  rax, qword ptr [g_comac_exit_rbp]
    mov  qword ptr [rsp + 168], rax

    mov  qword ptr [g_comac_exit_rsp], rsp
    mov  qword ptr [g_comac_exit_rbp], rbp

    ; Win64 args: RCX=entry, RDX=argc, R8=argv, R9=envp, [rbp+48]=apple
    ; SysV  args: RDI=argc,  RSI=argv, RDX=envp, RCX=apple
    mov  rax, rcx
    mov  edi, edx
    mov  rsi, r8
    mov  rdx, r9
    mov  rcx, qword ptr [rbp + 48]

    call rax

comac_exit_epilog_x64::
    mov  rcx, qword ptr [rsp + 160]
    mov  qword ptr [g_comac_exit_rsp], rcx
    mov  rcx, qword ptr [rsp + 168]
    mov  qword ptr [g_comac_exit_rbp], rcx

    movdqa xmm6,  xmmword ptr [rsp + 0]
    movdqa xmm7,  xmmword ptr [rsp + 16]
    movdqa xmm8,  xmmword ptr [rsp + 32]
    movdqa xmm9,  xmmword ptr [rsp + 48]
    movdqa xmm10, xmmword ptr [rsp + 64]
    movdqa xmm11, xmmword ptr [rsp + 80]
    movdqa xmm12, xmmword ptr [rsp + 96]
    movdqa xmm13, xmmword ptr [rsp + 112]
    movdqa xmm14, xmmword ptr [rsp + 128]
    movdqa xmm15, xmmword ptr [rsp + 144]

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
comac_enter_macho_main ENDP

; void *comac_call_sysv_imp3(void *imp, void *self, const char *sel, uint64_t a0, uint64_t a1, uint64_t a2)
comac_call_sysv_imp3 PROC FRAME
    push rbp
    .pushreg rbp
    mov  rbp, rsp
    .setframe rbp, 0
    push rbx
    .pushreg rbx
    push rdi
    .pushreg rdi
    push rsi
    .pushreg rsi
    push r12
    .pushreg r12
    push r13
    .pushreg r13
    push r14
    .pushreg r14
    push r15
    .pushreg r15

    sub  rsp, 168
    .allocstack 168

    movdqa xmmword ptr [rsp + 0],   xmm6
    .savexmm128 xmm6, 0
    movdqa xmmword ptr [rsp + 16],  xmm7
    .savexmm128 xmm7, 16
    movdqa xmmword ptr [rsp + 32],  xmm8
    .savexmm128 xmm8, 32
    movdqa xmmword ptr [rsp + 48],  xmm9
    .savexmm128 xmm9, 48
    movdqa xmmword ptr [rsp + 64],  xmm10
    .savexmm128 xmm10, 64
    movdqa xmmword ptr [rsp + 80],  xmm11
    .savexmm128 xmm11, 80
    movdqa xmmword ptr [rsp + 96],  xmm12
    .savexmm128 xmm12, 96
    movdqa xmmword ptr [rsp + 112], xmm13
    .savexmm128 xmm13, 112
    movdqa xmmword ptr [rsp + 128], xmm14
    .savexmm128 xmm14, 128
    movdqa xmmword ptr [rsp + 144], xmm15
    .savexmm128 xmm15, 144
    .endprolog

    ; Win64: RCX=imp, RDX=self, R8=sel, R9=a0, [rbp+48]=a1, [rbp+56]=a2
    ; SysV : RDI=self, RSI=sel, RDX=a0, RCX=a1, R8=a2
    mov  rax, rcx
    mov  rdi, rdx
    mov  rsi, r8
    mov  rdx, r9
    mov  rcx, qword ptr [rbp + 48]
    mov  r8,  qword ptr [rbp + 56]

    call rax

    movdqa xmm6,  xmmword ptr [rsp + 0]
    movdqa xmm7,  xmmword ptr [rsp + 16]
    movdqa xmm8,  xmmword ptr [rsp + 32]
    movdqa xmm9,  xmmword ptr [rsp + 48]
    movdqa xmm10, xmmword ptr [rsp + 64]
    movdqa xmm11, xmmword ptr [rsp + 80]
    movdqa xmm12, xmmword ptr [rsp + 96]
    movdqa xmm13, xmmword ptr [rsp + 112]
    movdqa xmm14, xmmword ptr [rsp + 128]
    movdqa xmm15, xmmword ptr [rsp + 144]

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
comac_call_sysv_imp3 ENDP

; void *comac_call_sysv_imp_extra(void *imp, void *self, const char *sel, uint64_t a0, uint64_t a1, uint64_t a2, void *extra)
comac_call_sysv_imp_extra PROC FRAME
    push rbp
    .pushreg rbp
    mov  rbp, rsp
    .setframe rbp, 0
    push rbx
    .pushreg rbx
    push rdi
    .pushreg rdi
    push rsi
    .pushreg rsi
    push r12
    .pushreg r12
    push r13
    .pushreg r13
    push r14
    .pushreg r14
    push r15
    .pushreg r15

    sub  rsp, 232
    .allocstack 232

    movdqa xmmword ptr [rsp + 64],  xmm6
    .savexmm128 xmm6, 64
    movdqa xmmword ptr [rsp + 80],  xmm7
    .savexmm128 xmm7, 80
    movdqa xmmword ptr [rsp + 96],  xmm8
    .savexmm128 xmm8, 96
    movdqa xmmword ptr [rsp + 112], xmm9
    .savexmm128 xmm9, 112
    movdqa xmmword ptr [rsp + 128], xmm10
    .savexmm128 xmm10, 128
    movdqa xmmword ptr [rsp + 144], xmm11
    .savexmm128 xmm11, 144
    movdqa xmmword ptr [rsp + 160], xmm12
    .savexmm128 xmm12, 160
    movdqa xmmword ptr [rsp + 176], xmm13
    .savexmm128 xmm13, 176
    movdqa xmmword ptr [rsp + 192], xmm14
    .savexmm128 xmm14, 192
    movdqa xmmword ptr [rsp + 208], xmm15
    .savexmm128 xmm15, 208
    .endprolog

    mov  rax, rcx
    mov  rdi, rdx
    mov  rsi, r8
    mov  rdx, r9
    mov  rcx, qword ptr [rbp + 48]
    mov  r8,  qword ptr [rbp + 56]
    mov  r12, qword ptr [rbp + 64]
    xor  r9d, r9d

    test r12, r12
    jz   imp_extra_call_x64
    movsd xmm0, qword ptr [r12 + 0]
    movsd xmm1, qword ptr [r12 + 8]
    movsd xmm2, qword ptr [r12 + 16]
    movsd xmm3, qword ptr [r12 + 24]
    mov   r9,   qword ptr [r12 + 64]
    mov   r10,  qword ptr [r12 + 32]
    test  r10,  r10
    jz    imp_extra_call_x64
    mov   r11, qword ptr [r10 + 0]
    mov   qword ptr [rsp + 0], r11
    mov   r11, qword ptr [r10 + 8]
    mov   qword ptr [rsp + 8], r11
    mov   r11, qword ptr [r10 + 16]
    mov   qword ptr [rsp + 16], r11
    mov   r11, qword ptr [r10 + 24]
    mov   qword ptr [rsp + 24], r11
    mov   r11, qword ptr [r10 + 32]
    mov   qword ptr [rsp + 32], r11
    mov   r11, qword ptr [r10 + 40]
    mov   qword ptr [rsp + 40], r11
    mov   r11, qword ptr [r10 + 48]
    mov   qword ptr [rsp + 48], r11
    mov   r11, qword ptr [r10 + 56]
    mov   qword ptr [rsp + 56], r11

imp_extra_call_x64:
    call rax

    test  r12, r12
    jz    imp_extra_done_x64
    movsd qword ptr [r12 + 40], xmm0
    movsd qword ptr [r12 + 48], xmm1
    mov   qword ptr [r12 + 56], rdx

imp_extra_done_x64:
    movdqa xmm6,  xmmword ptr [rsp + 64]
    movdqa xmm7,  xmmword ptr [rsp + 80]
    movdqa xmm8,  xmmword ptr [rsp + 96]
    movdqa xmm9,  xmmword ptr [rsp + 112]
    movdqa xmm10, xmmword ptr [rsp + 128]
    movdqa xmm11, xmmword ptr [rsp + 144]
    movdqa xmm12, xmmword ptr [rsp + 160]
    movdqa xmm13, xmmword ptr [rsp + 176]
    movdqa xmm14, xmmword ptr [rsp + 192]
    movdqa xmm15, xmmword ptr [rsp + 208]

    add  rsp, 232
    pop  r15
    pop  r14
    pop  r13
    pop  r12
    pop  rsi
    pop  rdi
    pop  rbx
    pop  rbp
    ret
comac_call_sysv_imp_extra ENDP

; void *comac_call_sysv_imp_rect(void *imp, void *self, const char *sel, const double rect[4])
comac_call_sysv_imp_rect PROC FRAME
    push rbp
    .pushreg rbp
    mov  rbp, rsp
    .setframe rbp, 0
    push rbx
    .pushreg rbx
    push rdi
    .pushreg rdi
    push rsi
    .pushreg rsi
    push r12
    .pushreg r12
    push r13
    .pushreg r13
    push r14
    .pushreg r14
    push r15
    .pushreg r15

    sub  rsp, 200
    .allocstack 200

    movdqa xmmword ptr [rsp + 32],  xmm6
    .savexmm128 xmm6, 32
    movdqa xmmword ptr [rsp + 48],  xmm7
    .savexmm128 xmm7, 48
    movdqa xmmword ptr [rsp + 64],  xmm8
    .savexmm128 xmm8, 64
    movdqa xmmword ptr [rsp + 80],  xmm9
    .savexmm128 xmm9, 80
    movdqa xmmword ptr [rsp + 96],  xmm10
    .savexmm128 xmm10, 96
    movdqa xmmword ptr [rsp + 112], xmm11
    .savexmm128 xmm11, 112
    movdqa xmmword ptr [rsp + 128], xmm12
    .savexmm128 xmm12, 128
    movdqa xmmword ptr [rsp + 144], xmm13
    .savexmm128 xmm13, 144
    movdqa xmmword ptr [rsp + 160], xmm14
    .savexmm128 xmm14, 160
    movdqa xmmword ptr [rsp + 176], xmm15
    .savexmm128 xmm15, 176
    .endprolog

    mov  rax, qword ptr [r9 + 0]
    mov  qword ptr [rsp + 0], rax
    mov  rax, qword ptr [r9 + 8]
    mov  qword ptr [rsp + 8], rax
    mov  rax, qword ptr [r9 + 16]
    mov  qword ptr [rsp + 16], rax
    mov  rax, qword ptr [r9 + 24]
    mov  qword ptr [rsp + 24], rax

    mov  rax, rcx
    mov  rdi, rdx
    mov  rsi, r8

    call rax

    movdqa xmm6,  xmmword ptr [rsp + 32]
    movdqa xmm7,  xmmword ptr [rsp + 48]
    movdqa xmm8,  xmmword ptr [rsp + 64]
    movdqa xmm9,  xmmword ptr [rsp + 80]
    movdqa xmm10, xmmword ptr [rsp + 96]
    movdqa xmm11, xmmword ptr [rsp + 112]
    movdqa xmm12, xmmword ptr [rsp + 128]
    movdqa xmm13, xmmword ptr [rsp + 144]
    movdqa xmm14, xmmword ptr [rsp + 160]
    movdqa xmm15, xmmword ptr [rsp + 176]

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
comac_call_sysv_imp_rect ENDP

comac_unwind_exit PROC
    mov  eax, ecx
    mov  rsp, qword ptr [g_comac_exit_rsp]
    mov  rbp, qword ptr [g_comac_exit_rbp]
    jmp  comac_exit_epilog_x64
comac_unwind_exit ENDP

PUBLIC comac_sysv_ceill
comac_sysv_ceill PROC
    sub  rsp, 16
    fld  tbyte ptr [rsp + 24]
    fnstcw word ptr [rsp + 0]
    movzx eax, word ptr [rsp + 0]
    and  eax, 0F3FFh
    or   eax, 0800h
    mov  word ptr [rsp + 4], ax
    fldcw word ptr [rsp + 4]
    frndint
    fldcw word ptr [rsp + 0]
    add  rsp, 16
    ret
comac_sysv_ceill ENDP

PUBLIC comac_sysv_floorl
comac_sysv_floorl PROC
    sub  rsp, 16
    fld  tbyte ptr [rsp + 24]
    fnstcw word ptr [rsp + 0]
    movzx eax, word ptr [rsp + 0]
    and  eax, 0F3FFh
    or   eax, 0400h
    mov  word ptr [rsp + 4], ax
    fldcw word ptr [rsp + 4]
    frndint
    fldcw word ptr [rsp + 0]
    add  rsp, 16
    ret
comac_sysv_floorl ENDP

PUBLIC comac_sysv_fmodl
comac_sysv_fmodl PROC
    fld  tbyte ptr [rsp + 24]
    fld  tbyte ptr [rsp + 8]
fmodl_loop_x64:
    fprem
    fnstsw ax
    test ax, 0400h
    jnz  fmodl_loop_x64
    fstp st(1)
    ret
comac_sysv_fmodl ENDP

END

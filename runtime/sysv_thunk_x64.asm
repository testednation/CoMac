; =============================================================================
; CoMac x64 System V AMD64 <-> Win64 ABI Trampoline (MASM / ml64.exe)
;
; Invokes a macOS x86_64 Mach-O LC_MAIN entry point using the System V AMD64
; calling convention (rdi=argc, rsi=argv, rdx=envp, rcx=apple) from Win64 C,
; and provides SEH-safe comac_unwind_exit() for non-returning Darwin _exit().
; =============================================================================

OPTION CASEMAP:NONE

.DATA
g_comac_exit_rsp QWORD 0
g_comac_exit_rbp QWORD 0

.CODE

PUBLIC comac_enter_macho_main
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

    ; rbp is 16-byte aligned; 7*8 = 56 bytes pushed; 56 + 184 = 240 (16-byte aligned)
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

    ; Save previous exit frame for nested calls (e.g. atexit)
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

comac_unwind_exit PROC
    mov  eax, ecx
    mov  rsp, qword ptr [g_comac_exit_rsp]
    mov  rbp, qword ptr [g_comac_exit_rbp]
    jmp  comac_exit_epilog_x64
comac_unwind_exit ENDP

END

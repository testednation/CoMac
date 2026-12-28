; =============================================================================
; CoMac x64 Ring-0 Position-Independent Passage Page Switcher (MASM / ml64.exe)
;
; Fixes in v0.2.0:
;   - Entire switcher is position-independent (RIP-relative) and copied directly
;     into the executable Passage Page (offset 1024) so CR3 transitions never
;     unmap the running instruction stream.
;   - Pops guest return RIP before saving RSP (eliminates 8-byte/switch stack leak).
;   - Saves & restores Win64 callee-saved XMM6-XMM15 and MXCSR.
;   - Saves guest CR3, GDTR, IDTR, MSRs, RFLAGS, and MXCSR on return to host.
;   - Only passes passage ptr in RCX/RDI on initial COMAC_OP_BOOT_GUEST (never
;     clobbers restored guest RDI on resume).
;   - Uses native 10-byte SGDT/SIDT/LGDT/LIDT operands (not 6-byte fword ptr).
; =============================================================================

OPTION CASEMAP:NONE

; Offsets into comac_passage_page_t (must match include/comac_abi.h v0.2)
OFF_OPERATION           EQU 12
OFF_GUEST_ENTRY_RIP     EQU 40
OFF_SWITCH_COUNT        EQU 128

COMAC_OP_BOOT_GUEST     EQU 1

; State block starts at offset 160 (16-byte aligned!)
; sizeof(comac_cpu_state_x64_t) = 352 bytes -> host=160, guest=512
OFF_HOST_STATE          EQU 160
OFF_GUEST_STATE         EQU 512

; Offsets within comac_cpu_state_x64_t
ST_CR3                  EQU 0
ST_CR0                  EQU 8
ST_CR4                  EQU 16
ST_RSP                  EQU 24
ST_RIP                  EQU 32
ST_RFLAGS               EQU 40
ST_RBX                  EQU 48
ST_RBP                  EQU 56
ST_RDI                  EQU 64
ST_RSI                  EQU 72
ST_R12                  EQU 80
ST_R13                  EQU 88
ST_R14                  EQU 96
ST_R15                  EQU 104
ST_MSR_LSTAR            EQU 112
ST_MSR_STAR             EQU 120
ST_MSR_FMASK            EQU 128
ST_MSR_GS_BASE          EQU 136
ST_MSR_KERNEL_GS        EQU 144
ST_GDTR                 EQU 152
ST_IDTR                 EQU 162
ST_MXCSR                EQU 188
ST_XMM6                 EQU 192

; Model-Specific Register numbers
IA32_STAR               EQU 0C0000081h
IA32_LSTAR              EQU 0C0000082h
IA32_FMASK              EQU 0C0000084h
IA32_GS_BASE            EQU 0C0000101h
IA32_KERNEL_GS_BASE     EQU 0C0000102h

.CODE

SAVE_MSR MACRO msr_num, base_reg, field_off
    mov ecx, msr_num
    rdmsr
    shl rdx, 32
    or  rax, rdx
    mov [base_reg + field_off], rax
ENDM

LOAD_MSR MACRO msr_num, base_reg, field_off
    mov rax, [base_reg + field_off]
    mov rdx, rax
    shr rdx, 32
    mov ecx, msr_num
    wrmsr
ENDM

SAVE_XMM6_15 MACRO base_reg
    stmxcsr dword ptr [base_reg + ST_MXCSR]
    movdqa  xmmword ptr [base_reg + ST_XMM6 + 0],   xmm6
    movdqa  xmmword ptr [base_reg + ST_XMM6 + 16],  xmm7
    movdqa  xmmword ptr [base_reg + ST_XMM6 + 32],  xmm8
    movdqa  xmmword ptr [base_reg + ST_XMM6 + 48],  xmm9
    movdqa  xmmword ptr [base_reg + ST_XMM6 + 64],  xmm10
    movdqa  xmmword ptr [base_reg + ST_XMM6 + 80],  xmm11
    movdqa  xmmword ptr [base_reg + ST_XMM6 + 96],  xmm12
    movdqa  xmmword ptr [base_reg + ST_XMM6 + 112], xmm13
    movdqa  xmmword ptr [base_reg + ST_XMM6 + 128], xmm14
    movdqa  xmmword ptr [base_reg + ST_XMM6 + 144], xmm15
ENDM

LOAD_XMM6_15 MACRO base_reg
    ldmxcsr dword ptr [base_reg + ST_MXCSR]
    movdqa  xmm6,  xmmword ptr [base_reg + ST_XMM6 + 0]
    movdqa  xmm7,  xmmword ptr [base_reg + ST_XMM6 + 16]
    movdqa  xmm8,  xmmword ptr [base_reg + ST_XMM6 + 32]
    movdqa  xmm9,  xmmword ptr [base_reg + ST_XMM6 + 48]
    movdqa  xmm10, xmmword ptr [base_reg + ST_XMM6 + 64]
    movdqa  xmm11, xmmword ptr [base_reg + ST_XMM6 + 80]
    movdqa  xmm12, xmmword ptr [base_reg + ST_XMM6 + 96]
    movdqa  xmm13, xmmword ptr [base_reg + ST_XMM6 + 112]
    movdqa  xmm14, xmmword ptr [base_reg + ST_XMM6 + 128]
    movdqa  xmm15, xmmword ptr [base_reg + ST_XMM6 + 144]
ENDM

PUBLIC comac_passage_code_start_x64
PUBLIC comac_passage_code_end_x64
PUBLIC comac_passage_switch_x64
PUBLIC comac_passage_return_to_host_x64

comac_passage_code_start_x64 LABEL BYTE

; -----------------------------------------------------------------------------
; void comac_passage_switch_x64(comac_passage_page_t *passage /* RCX */)
; -----------------------------------------------------------------------------
comac_passage_switch_x64 PROC
    pushfq
    pop rax
    cli

    mov r10, rcx
    lea r11, [r10 + OFF_HOST_STATE]

    ; Save host GPRs, RFLAGS, and XMM6-XMM15
    mov [r11 + ST_RFLAGS], rax
    mov [r11 + ST_RBX], rbx
    mov [r11 + ST_RBP], rbp
    mov [r11 + ST_RDI], rdi
    mov [r11 + ST_RSI], rsi
    mov [r11 + ST_R12], r12
    mov [r11 + ST_R13], r13
    mov [r11 + ST_R14], r14
    mov [r11 + ST_R15], r15
    mov [r11 + ST_RSP], rsp
    SAVE_XMM6_15 r11

    ; RIP-relative host resume point (valid inside copied Passage Page!)
    lea rax, [host_resume_point]
    mov [r11 + ST_RIP], rax

    ; Save host CR3, CR0, CR4, GDTR, IDTR (ml64 requires fword ptr syntax; CPU writes 10-byte 64-bit DTR)
    mov rax, cr3
    mov [r11 + ST_CR3], rax
    mov rax, cr0
    mov [r11 + ST_CR0], rax
    mov rax, cr4
    mov [r11 + ST_CR4], rax
    sgdt fword ptr [r11 + ST_GDTR]
    sidt fword ptr [r11 + ST_IDTR]

    ; Save host SYSCALL and GS MSRs
    SAVE_MSR IA32_LSTAR,          r11, ST_MSR_LSTAR
    SAVE_MSR IA32_STAR,           r11, ST_MSR_STAR
    SAVE_MSR IA32_FMASK,          r11, ST_MSR_FMASK
    SAVE_MSR IA32_GS_BASE,        r11, ST_MSR_GS_BASE
    SAVE_MSR IA32_KERNEL_GS_BASE, r11, ST_MSR_KERNEL_GS

    inc qword ptr [r10 + OFF_SWITCH_COUNT]

    ; ---- Load cooperative guest state ----
    lea r11, [r10 + OFF_GUEST_STATE]

    mov rax, [r11 + ST_MSR_LSTAR]
    test rax, rax
    jz skip_guest_msrs
    LOAD_MSR IA32_LSTAR,          r11, ST_MSR_LSTAR
    LOAD_MSR IA32_STAR,           r11, ST_MSR_STAR
    LOAD_MSR IA32_FMASK,          r11, ST_MSR_FMASK
    LOAD_MSR IA32_GS_BASE,        r11, ST_MSR_GS_BASE
    LOAD_MSR IA32_KERNEL_GS_BASE, r11, ST_MSR_KERNEL_GS
skip_guest_msrs:

    cmp word ptr [r11 + ST_GDTR], 0
    je skip_guest_gdt
    lgdt fword ptr [r11 + ST_GDTR]
skip_guest_gdt:
    cmp word ptr [r11 + ST_IDTR], 0
    je skip_guest_idt
    lidt fword ptr [r11 + ST_IDTR]
skip_guest_idt:

    mov rax, [r11 + ST_CR3]
    test rax, rax
    jz skip_guest_cr3
    mov cr3, rax
skip_guest_cr3:

    ; Restore guest XMM6-XMM15 if guest MXCSR is initialized
    cmp dword ptr [r11 + ST_MXCSR], 0
    je skip_guest_xmm
    LOAD_XMM6_15 r11
skip_guest_xmm:

    ; Restore guest GPRs & stack
    mov rbx, [r11 + ST_RBX]
    mov rbp, [r11 + ST_RBP]
    mov rdi, [r11 + ST_RDI]
    mov rsi, [r11 + ST_RSI]
    mov r12, [r11 + ST_R12]
    mov r13, [r11 + ST_R13]
    mov r14, [r11 + ST_R14]
    mov r15, [r11 + ST_R15]

    mov rax, [r11 + ST_RSP]
    test rax, rax
    jz keep_stack
    mov rsp, rax
keep_stack:

    ; Only pass passage ptr in RCX/RDI on initial boot (preserve RDI on resume!)
    cmp dword ptr [r10 + OFF_OPERATION], COMAC_OP_BOOT_GUEST
    jne resume_guest
    mov rcx, r10
    mov rdi, r10
    mov rax, [r10 + OFF_GUEST_ENTRY_RIP]
    jmp rax

resume_guest:
    mov rax, [r11 + ST_RFLAGS]
    test rax, rax
    jz skip_guest_rflags
    push rax
    popfq
skip_guest_rflags:
    jmp qword ptr [r11 + ST_RIP]

host_resume_point:
    ret
comac_passage_switch_x64 ENDP

; -----------------------------------------------------------------------------
; void comac_passage_return_to_host_x64(comac_passage_page_t *passage /* RCX */)
; -----------------------------------------------------------------------------
comac_passage_return_to_host_x64 PROC
    pushfq
    pop rax
    cli

    mov r10, rcx
    lea r11, [r10 + OFF_GUEST_STATE]

    ; Save guest RFLAGS, return RIP (popped from stack!), and post-return RSP
    mov [r11 + ST_RFLAGS], rax
    pop rax
    mov [r11 + ST_RIP], rax
    mov [r11 + ST_RSP], rsp

    ; Save guest callee-saved GPRs and XMM6-XMM15
    mov [r11 + ST_RBX], rbx
    mov [r11 + ST_RBP], rbp
    mov [r11 + ST_RDI], rdi
    mov [r11 + ST_RSI], rsi
    mov [r11 + ST_R12], r12
    mov [r11 + ST_R13], r13
    mov [r11 + ST_R14], r14
    mov [r11 + ST_R15], r15
    SAVE_XMM6_15 r11

    ; Save guest architectural tables & MSRs
    mov rax, cr3
    mov [r11 + ST_CR3], rax
    sgdt fword ptr [r11 + ST_GDTR]
    sidt fword ptr [r11 + ST_IDTR]
    SAVE_MSR IA32_LSTAR,          r11, ST_MSR_LSTAR
    SAVE_MSR IA32_STAR,           r11, ST_MSR_STAR
    SAVE_MSR IA32_FMASK,          r11, ST_MSR_FMASK
    SAVE_MSR IA32_GS_BASE,        r11, ST_MSR_GS_BASE
    SAVE_MSR IA32_KERNEL_GS_BASE, r11, ST_MSR_KERNEL_GS

    ; ---- Restore Windows NT Host State ----
    lea r11, [r10 + OFF_HOST_STATE]

    mov rax, [r11 + ST_CR3]
    mov cr3, rax

    lgdt fword ptr [r11 + ST_GDTR]
    lidt fword ptr [r11 + ST_IDTR]

    LOAD_MSR IA32_LSTAR,          r11, ST_MSR_LSTAR
    LOAD_MSR IA32_STAR,           r11, ST_MSR_STAR
    LOAD_MSR IA32_FMASK,          r11, ST_MSR_FMASK
    LOAD_MSR IA32_GS_BASE,        r11, ST_MSR_GS_BASE
    LOAD_MSR IA32_KERNEL_GS_BASE, r11, ST_MSR_KERNEL_GS

    LOAD_XMM6_15 r11

    mov rbx, [r11 + ST_RBX]
    mov rbp, [r11 + ST_RBP]
    mov rdi, [r11 + ST_RDI]
    mov rsi, [r11 + ST_RSI]
    mov r12, [r11 + ST_R12]
    mov r13, [r11 + ST_R13]
    mov r14, [r11 + ST_R14]
    mov r15, [r11 + ST_R15]
    mov rsp, [r11 + ST_RSP]

    mov rax, [r11 + ST_RFLAGS]
    push rax
    popfq

    jmp qword ptr [r11 + ST_RIP]
comac_passage_return_to_host_x64 ENDP

comac_passage_code_end_x64 LABEL BYTE

END

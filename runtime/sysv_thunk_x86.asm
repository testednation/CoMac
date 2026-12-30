; =============================================================================
; CoMac x86 (32-bit) Darwin i386 cdecl Entry Trampoline (MASM / ml.exe)
; Includes comac_call_sysv_imp() and comac_unwind_exit().
; =============================================================================

.686P
.MODEL FLAT, C
OPTION CASEMAP:NONE

.DATA
g_comac_exit_ebp DWORD 0

.CODE

PUBLIC comac_enter_macho_main
PUBLIC comac_call_sysv_imp3
PUBLIC comac_call_sysv_imp_extra
PUBLIC comac_call_sysv_imp_rect
PUBLIC comac_unwind_exit

comac_enter_macho_main PROC
    push ebp
    mov  ebp, esp
    push ebx
    push esi
    push edi
    push dword ptr [g_comac_exit_ebp]
    mov  dword ptr [g_comac_exit_ebp], ebp

    and  esp, -16

    push dword ptr [ebp + 24]   ; apple
    push dword ptr [ebp + 20]   ; envp
    push dword ptr [ebp + 16]   ; argv
    push dword ptr [ebp + 12]   ; argc
    mov  eax, [ebp + 8]         ; entry
    call eax

comac_exit_epilog_x86::
    lea  esp, [ebp - 16]
    pop  dword ptr [g_comac_exit_ebp]
    pop  edi
    pop  esi
    pop  ebx
    pop  ebp
    ret
comac_enter_macho_main ENDP

comac_call_sysv_imp_extra PROC
    jmp  comac_call_sysv_imp3
comac_call_sysv_imp_extra ENDP

comac_call_sysv_imp3 PROC
    push ebp
    mov  ebp, esp
    push ebx
    push esi
    push edi

    and  esp, -16
    sub  esp, 12
    push dword ptr [ebp + 28]   ; a2
    push dword ptr [ebp + 24]   ; a1
    push dword ptr [ebp + 20]   ; a0
    push dword ptr [ebp + 16]   ; sel
    push dword ptr [ebp + 12]   ; self
    mov  eax, [ebp + 8]         ; imp
    call eax

    lea  esp, [ebp - 12]
    pop  edi
    pop  esi
    pop  ebx
    pop  ebp
    ret
comac_call_sysv_imp3 ENDP

comac_call_sysv_imp_rect PROC
    push ebp
    mov  ebp, esp
    push ebx
    push esi
    push edi

    and  esp, -16
    mov  edx, [ebp + 20]        ; rect ptr
    push dword ptr [edx + 28]
    push dword ptr [edx + 24]
    push dword ptr [edx + 20]
    push dword ptr [edx + 16]
    push dword ptr [edx + 12]
    push dword ptr [edx + 8]
    push dword ptr [edx + 4]
    push dword ptr [edx + 0]
    push dword ptr [ebp + 16]   ; sel
    push dword ptr [ebp + 12]   ; self
    mov  eax, [ebp + 8]         ; imp
    call eax

    lea  esp, [ebp - 12]
    pop  edi
    pop  esi
    pop  ebx
    pop  ebp
    ret
comac_call_sysv_imp_rect ENDP

comac_unwind_exit PROC
    mov  eax, [esp + 4]
    mov  ebp, dword ptr [g_comac_exit_ebp]
    jmp  comac_exit_epilog_x86
comac_unwind_exit ENDP

PUBLIC comac_sysv_ceill
comac_sysv_ceill PROC
    sub  esp, 8
    fld  tbyte ptr [esp + 12]
    fnstcw word ptr [esp + 0]
    movzx eax, word ptr [esp + 0]
    and  eax, 0F3FFh
    or   eax, 0800h
    mov  word ptr [esp + 4], ax
    fldcw word ptr [esp + 4]
    frndint
    fldcw word ptr [esp + 0]
    add  esp, 8
    ret
comac_sysv_ceill ENDP

PUBLIC comac_sysv_floorl
comac_sysv_floorl PROC
    sub  esp, 8
    fld  tbyte ptr [esp + 12]
    fnstcw word ptr [esp + 0]
    movzx eax, word ptr [esp + 0]
    and  eax, 0F3FFh
    or   eax, 0400h
    mov  word ptr [esp + 4], ax
    fldcw word ptr [esp + 4]
    frndint
    fldcw word ptr [esp + 0]
    add  esp, 8
    ret
comac_sysv_floorl ENDP

PUBLIC comac_sysv_fmodl
comac_sysv_fmodl PROC
    fld  tbyte ptr [esp + 16]
    fld  tbyte ptr [esp + 4]
fmodl_loop_x86:
    fprem
    fnstsw ax
    test ax, 0400h
    jnz  fmodl_loop_x86
    fstp st(1)
    ret
comac_sysv_fmodl ENDP

END

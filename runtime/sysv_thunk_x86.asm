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
PUBLIC comac_call_sysv_imp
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

comac_call_sysv_imp PROC
    push ebp
    mov  ebp, esp
    push ebx
    push esi
    push edi

    and  esp, -16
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
comac_call_sysv_imp ENDP

comac_unwind_exit PROC
    mov  eax, [esp + 4]
    mov  ebp, dword ptr [g_comac_exit_ebp]
    jmp  comac_exit_epilog_x86
comac_unwind_exit ENDP

END

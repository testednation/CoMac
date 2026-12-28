/*
 * CoMac x86 (32-bit) Darwin i386 cdecl Entry Trampoline (GAS / MinGW-w64)
 * Includes comac_call_sysv_imp() and comac_unwind_exit().
 */
.intel_syntax noprefix
.data
.align 4
g_comac_exit_ebp: .long 0

.text
.globl _comac_enter_macho_main
.def _comac_enter_macho_main; .scl 2; .type 32; .endef
.globl _comac_call_sysv_imp
.def _comac_call_sysv_imp; .scl 2; .type 32; .endef
.globl _comac_unwind_exit
.def _comac_unwind_exit; .scl 2; .type 32; .endef

_comac_enter_macho_main:
    push ebp
    mov  ebp, esp
    push ebx
    push esi
    push edi
    push dword ptr [g_comac_exit_ebp]
    mov  dword ptr [g_comac_exit_ebp], ebp

    and  esp, -16

    push dword ptr [ebp + 24]   /* apple */
    push dword ptr [ebp + 20]   /* envp */
    push dword ptr [ebp + 16]   /* argv */
    push dword ptr [ebp + 12]   /* argc */
    mov  eax, [ebp + 8]         /* entry */
    call eax

.Lcomac_exit_epilog_x86:
    lea  esp, [ebp - 16]
    pop  dword ptr [g_comac_exit_ebp]
    pop  edi
    pop  esi
    pop  ebx
    pop  ebp
    ret

_comac_call_sysv_imp:
    push ebp
    mov  ebp, esp
    push ebx
    push esi
    push edi

    and  esp, -16
    push dword ptr [ebp + 24]   /* a1 */
    push dword ptr [ebp + 20]   /* a0 */
    push dword ptr [ebp + 16]   /* sel */
    push dword ptr [ebp + 12]   /* self */
    mov  eax, [ebp + 8]         /* imp */
    call eax

    lea  esp, [ebp - 12]
    pop  edi
    pop  esi
    pop  ebx
    pop  ebp
    ret

_comac_unwind_exit:
    mov  eax, [esp + 4]
    mov  ebp, dword ptr [g_comac_exit_ebp]
    jmp  .Lcomac_exit_epilog_x86

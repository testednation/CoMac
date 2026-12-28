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
.globl _comac_call_sysv_imp3
.def _comac_call_sysv_imp3; .scl 2; .type 32; .endef
.globl _comac_call_sysv_imp_rect
.def _comac_call_sysv_imp_rect; .scl 2; .type 32; .endef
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

_comac_call_sysv_imp3:
    push ebp
    mov  ebp, esp
    push ebx
    push esi
    push edi

    and  esp, -16
    sub  esp, 12
    push dword ptr [ebp + 28]   /* a2 */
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

_comac_call_sysv_imp_rect:
    push ebp
    mov  ebp, esp
    push ebx
    push esi
    push edi

    and  esp, -16
    mov  edx, [ebp + 20]        /* rect ptr (32 bytes = 8 dwords) */
    push dword ptr [edx + 28]
    push dword ptr [edx + 24]
    push dword ptr [edx + 20]
    push dword ptr [edx + 16]
    push dword ptr [edx + 12]
    push dword ptr [edx + 8]
    push dword ptr [edx + 4]
    push dword ptr [edx + 0]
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

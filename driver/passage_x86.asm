; =============================================================================
; CoMac x86 (32-bit) Ring-0 Position-Independent Passage Page Switcher (MASM)
;
; Fixes in v0.2.0:
;   - Position-independent (PIC via call $+5 / pop) so it executes directly
;     inside the executable Passage Page across CR3 transitions.
;   - Pops guest return EIP before saving ESP (eliminates 8-byte/switch stack leak).
;   - Preserves guest ESI and EDI cleanly on both switch and return.
;   - Saves & restores guest SYSENTER MSRs (0x174/0x175/0x176), CR3, GDTR, IDTR, EFLAGS.
;   - Only pushes passage pointer on initial COMAC_OP_BOOT_GUEST (never on resume).
; =============================================================================

.686P
.MODEL FLAT, C
OPTION CASEMAP:NONE

; Offsets into comac_passage_page_t (must match include/comac_abi.h v0.2)
OFF_OPERATION           EQU 12
OFF_GUEST_ENTRY_RIP     EQU 40
OFF_SWITCH_COUNT        EQU 128

COMAC_OP_BOOT_GUEST     EQU 1

; State block starts at offset 160; sizeof(comac_cpu_state_x86_t) = 80 bytes
OFF_HOST_STATE32        EQU 160
OFF_GUEST_STATE32       EQU 240

; Offsets within comac_cpu_state_x86_t
ST32_CR3                EQU 0
ST32_CR0                EQU 4
ST32_CR4                EQU 8
ST32_ESP                EQU 12
ST32_EIP                EQU 16
ST32_EFLAGS             EQU 20
ST32_EBX                EQU 24
ST32_EBP                EQU 28
ST32_EDI                EQU 32
ST32_ESI                EQU 36
ST32_SYSENTER_CS        EQU 40
ST32_SYSENTER_ESP       EQU 44
ST32_SYSENTER_EIP       EQU 48
ST32_GDTR               EQU 52
ST32_IDTR               EQU 58

IA32_SYSENTER_CS        EQU 174h
IA32_SYSENTER_ESP       EQU 175h
IA32_SYSENTER_EIP       EQU 176h

.CODE

PUBLIC comac_passage_code_start_x86
PUBLIC comac_passage_code_end_x86
PUBLIC comac_passage_switch_x86
PUBLIC comac_passage_return_to_host_x86

comac_passage_code_start_x86 LABEL BYTE

comac_passage_switch_x86 PROC
    mov eax, [esp + 4]          ; eax = passage page pointer
    pushfd
    pop ecx                     ; ecx = host EFLAGS
    cli

    lea edx, [eax + OFF_HOST_STATE32]

    ; Save host EFLAGS and callee-saved GPRs
    mov [edx + ST32_EFLAGS], ecx
    mov [edx + ST32_EBX], ebx
    mov [edx + ST32_EBP], ebp
    mov [edx + ST32_EDI], edi
    mov [edx + ST32_ESI], esi
    mov [edx + ST32_ESP], esp

    ; Compute PIC address of host_resume_point_32 (valid inside copied Passage Page)
    call get_pic_base_32
get_pic_base_32:
    pop ecx
    add ecx, (host_resume_point_32 - get_pic_base_32)
    mov [edx + ST32_EIP], ecx

    ; Save host CR3, CR0, CR4, GDTR, IDTR
    mov ecx, cr3
    mov [edx + ST32_CR3], ecx
    mov ecx, cr0
    mov [edx + ST32_CR0], ecx
    mov ecx, cr4
    mov [edx + ST32_CR4], ecx
    sgdt fword ptr [edx + ST32_GDTR]
    sidt fword ptr [edx + ST32_IDTR]

    ; Preserve passage ptr in ESI, host state in EDI for RDMSR
    mov esi, eax
    mov edi, edx

    mov ecx, IA32_SYSENTER_CS
    rdmsr
    mov [edi + ST32_SYSENTER_CS], eax

    mov ecx, IA32_SYSENTER_ESP
    rdmsr
    mov [edi + ST32_SYSENTER_ESP], eax

    mov ecx, IA32_SYSENTER_EIP
    rdmsr
    mov [edi + ST32_SYSENTER_EIP], eax

    ; Increment 64-bit switch counter
    add dword ptr [esi + OFF_SWITCH_COUNT], 1
    adc dword ptr [esi + OFF_SWITCH_COUNT + 4], 0

    ; ---- Load cooperative guest state ----
    lea edi, [esi + OFF_GUEST_STATE32]

    mov eax, [edi + ST32_SYSENTER_EIP]
    test eax, eax
    jz skip_guest_sysenter_32
    xor edx, edx
    mov ecx, IA32_SYSENTER_CS
    mov eax, [edi + ST32_SYSENTER_CS]
    wrmsr
    mov ecx, IA32_SYSENTER_ESP
    mov eax, [edi + ST32_SYSENTER_ESP]
    wrmsr
    mov ecx, IA32_SYSENTER_EIP
    mov eax, [edi + ST32_SYSENTER_EIP]
    wrmsr
skip_guest_sysenter_32:

    cmp word ptr [edi + ST32_GDTR], 0
    je skip_gdt_32
    lgdt fword ptr [edi + ST32_GDTR]
skip_gdt_32:
    cmp word ptr [edi + ST32_IDTR], 0
    je skip_idt_32
    lidt fword ptr [edi + ST32_IDTR]
skip_idt_32:

    mov eax, [edi + ST32_CR3]
    test eax, eax
    jz skip_cr3_32
    mov cr3, eax
skip_cr3_32:

    mov eax, [edi + ST32_ESP]
    test eax, eax
    jz keep_esp_32
    mov esp, eax
keep_esp_32:

    cmp dword ptr [esi + OFF_OPERATION], COMAC_OP_BOOT_GUEST
    jne resume_guest_32

    ; Initial guest boot: pass passage pointer as cdecl arg
    mov eax, [esi + OFF_GUEST_ENTRY_RIP]
    mov ebx, [edi + ST32_EBX]
    mov ebp, [edi + ST32_EBP]
    push esi
    jmp eax

resume_guest_32:
    mov eax, [edi + ST32_EFLAGS]
    test eax, eax
    jz skip_guest_eflags_32
    push eax
    popfd
skip_guest_eflags_32:
    mov eax, [edi + ST32_EIP]
    mov ebx, [edi + ST32_EBX]
    mov ebp, [edi + ST32_EBP]
    mov esi, [edi + ST32_ESI]
    mov edi, [edi + ST32_EDI]
    jmp eax

host_resume_point_32:
    ret
comac_passage_switch_x86 ENDP

comac_passage_return_to_host_x86 PROC
    pushfd
    pop ecx                     ; ecx = guest EFLAGS
    cli

    mov eax, [esp + 4]          ; eax = passage page pointer
    lea edx, [eax + OFF_GUEST_STATE32]

    ; Save guest callee-saved GPRs BEFORE clobbering ESI/EDI
    mov [edx + ST32_EFLAGS], ecx
    mov [edx + ST32_EBX], ebx
    mov [edx + ST32_EBP], ebp
    mov [edx + ST32_EDI], edi
    mov [edx + ST32_ESI], esi

    ; Pop guest return EIP and save post-return ESP (fixes stack leak!)
    pop ecx
    mov [edx + ST32_EIP], ecx
    mov [edx + ST32_ESP], esp

    ; Save guest CR3, GDTR, IDTR, and SYSENTER MSRs
    mov ecx, cr3
    mov [edx + ST32_CR3], ecx
    sgdt fword ptr [edx + ST32_GDTR]
    sidt fword ptr [edx + ST32_IDTR]

    mov esi, eax
    mov edi, edx

    mov ecx, IA32_SYSENTER_CS
    rdmsr
    mov [edi + ST32_SYSENTER_CS], eax

    mov ecx, IA32_SYSENTER_ESP
    rdmsr
    mov [edi + ST32_SYSENTER_ESP], eax

    mov ecx, IA32_SYSENTER_EIP
    rdmsr
    mov [edi + ST32_SYSENTER_EIP], eax

    ; ---- Restore Windows NT Host State ----
    lea edi, [esi + OFF_HOST_STATE32]

    mov eax, [edi + ST32_CR3]
    mov cr3, eax

    lgdt fword ptr [edi + ST32_GDTR]
    lidt fword ptr [edi + ST32_IDTR]

    xor edx, edx
    mov ecx, IA32_SYSENTER_CS
    mov eax, [edi + ST32_SYSENTER_CS]
    wrmsr

    mov ecx, IA32_SYSENTER_ESP
    mov eax, [edi + ST32_SYSENTER_ESP]
    wrmsr

    mov ecx, IA32_SYSENTER_EIP
    mov eax, [edi + ST32_SYSENTER_EIP]
    wrmsr

    mov ebx, [edi + ST32_EBX]
    mov ebp, [edi + ST32_EBP]
    mov esp, [edi + ST32_ESP]
    mov eax, [edi + ST32_EFLAGS]
    push eax
    popfd

    mov eax, [edi + ST32_EIP]
    mov esi, [edi + ST32_ESI]
    mov edi, [edi + ST32_EDI]
    jmp eax
comac_passage_return_to_host_x86 ENDP

comac_passage_code_end_x86 LABEL BYTE

END

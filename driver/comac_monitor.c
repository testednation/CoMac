/*
 * CoMac Ring-0 Cooperative Monitor (comac.sys)
 *
 * Manages cooperative Darwin/XNU VM instances inside the Windows NT kernel:
 *   - Allocates executable guest RAM & executable Passage Page (with MDL protection)
 *   - Copies position-independent Passage Page switcher into the Passage Page
 *   - Enforces per-handle VM ownership, refcounted lifetime (prevents UAF), and bounds checks
 *   - Supports IOCTL_COMAC_MAP_PASSAGE and IOCTL_COMAC_SUBMIT_EVENT
 */

#include <ntddk.h>
#include "comac_monitor.h"

static comac_vm_t g_vms[COMAC_MAX_VMS];
static KSPIN_LOCK g_vm_lock;

#if defined(_M_AMD64) || defined(_M_X64)
#define COMAC_DRIVER_ARCH_BITS 64u
#else
#define COMAC_DRIVER_ARCH_BITS 32u
#endif

static comac_vm_t *acquire_vm(PFILE_OBJECT caller_file, cm_u32 vm_id) {
    KIRQL irql;
    comac_vm_t *found = NULL;

    KeAcquireSpinLock(&g_vm_lock, &irql);
    for (cm_u32 i = 0; i < COMAC_MAX_VMS; ++i) {
        comac_vm_t *vm = &g_vms[i];
        if (vm->in_use && !vm->destroying && vm->vm_id == vm_id) {
            if (!caller_file || vm->owner_file == caller_file) {
                vm->ref_count++;
                found = vm;
            }
            break;
        }
    }
    KeReleaseSpinLock(&g_vm_lock, irql);
    return found;
}

static void release_vm(comac_vm_t *vm) {
    KIRQL irql;
    if (!vm) return;

    KeAcquireSpinLock(&g_vm_lock, &irql);
    if (vm->ref_count > 0) {
        vm->ref_count--;
    }
    if (vm->destroying && vm->ref_count == 0) {
        KeSetEvent(&vm->destroy_event, IO_NO_INCREMENT, FALSE);
    }
    KeReleaseSpinLock(&g_vm_lock, irql);
}

static void *alloc_exec_contiguous(SIZE_T bytes, PMDL *out_mdl) {
    PHYSICAL_ADDRESS low_addr, high_addr, boundary;
    low_addr.QuadPart = 0;
    high_addr.QuadPart = 0xFFFFFFFFull; /* Keep under 4GB for x86/x64 compatibility */
    boundary.QuadPart = 0;

    void *va = NULL;
    PMDL mdl = NULL;

#if defined(NTDDI_WIN8) && (NTDDI_VERSION >= NTDDI_WIN8)
    va = MmAllocateContiguousNodeMemory(bytes, low_addr, high_addr, boundary,
                                        PAGE_EXECUTE_READWRITE, MM_ANY_NODE_OK);
    if (va) {
        RtlZeroMemory(va, bytes);
        *out_mdl = NULL;
        return va;
    }
#endif

    va = MmAllocateContiguousMemory(bytes, high_addr);
    if (!va) {
        return NULL;
    }
    RtlZeroMemory(va, bytes);

    mdl = IoAllocateMdl(va, (ULONG)bytes, FALSE, FALSE, NULL);
    if (!mdl) {
        MmFreeContiguousMemory(va);
        return NULL;
    }
    MmBuildMdlForNonPagedPool(mdl);
    if (!NT_SUCCESS(MmProtectMdlSystemAddress(mdl, PAGE_EXECUTE_READWRITE))) {
        IoFreeMdl(mdl);
        MmFreeContiguousMemory(va);
        return NULL;
    }

    *out_mdl = mdl;
    return va;
}

static void free_exec_contiguous(void *va, PMDL mdl) {
    if (mdl) {
        IoFreeMdl(mdl);
    }
    if (va) {
        MmFreeContiguousMemory(va);
    }
}

static void destroy_vm_slot(comac_vm_t *vm) {
    KIRQL irql;
    void *ram_va = NULL;
    PMDL ram_mdl = NULL;
    comac_passage_page_t *passage_va = NULL;
    PMDL passage_mdl = NULL;
    PMDL user_mdl = NULL;
    void *user_va = NULL;
    PEPROCESS user_proc = NULL;

    /* Wait for any active IOCTLs holding a reference to finish */
    KeWaitForSingleObject(&vm->destroy_event, Executive, KernelMode, FALSE, NULL);

    KeAcquireSpinLock(&g_vm_lock, &irql);
    ram_va = vm->guest_ram_va;
    ram_mdl = vm->guest_ram_mdl;
    passage_va = vm->passage_va;
    passage_mdl = vm->passage_mdl;
    user_mdl = vm->user_passage_mdl;
    user_va = vm->user_passage_va;
    user_proc = vm->user_passage_proc;
    RtlZeroMemory(vm, sizeof(*vm));
    KeReleaseSpinLock(&g_vm_lock, irql);

    if (user_mdl && user_va && user_proc) {
        KAPC_STATE apc;
        KeStackAttachProcess(user_proc, &apc);
        MmUnmapLockedPages(user_va, user_mdl);
        KeUnstackDetachProcess(&apc);
        IoFreeMdl(user_mdl);
        ObDereferenceObject(user_proc);
    }
    free_exec_contiguous(ram_va, ram_mdl);
    free_exec_contiguous(passage_va, passage_mdl);
}

cm_i32 comac_monitor_init(void) {
    RtlZeroMemory(g_vms, sizeof(g_vms));
    KeInitializeSpinLock(&g_vm_lock);
    return CM_OK;
}

void comac_monitor_shutdown(void) {
    for (cm_u32 i = 0; i < COMAC_MAX_VMS; ++i) {
        KIRQL irql;
        comac_vm_t *vm = NULL;
        KeAcquireSpinLock(&g_vm_lock, &irql);
        if (g_vms[i].in_use && !g_vms[i].destroying) {
            g_vms[i].destroying = 1;
            if (g_vms[i].ref_count == 0) {
                KeSetEvent(&g_vms[i].destroy_event, IO_NO_INCREMENT, FALSE);
            }
            vm = &g_vms[i];
        }
        KeReleaseSpinLock(&g_vm_lock, irql);
        if (vm) {
            destroy_vm_slot(vm);
        }
    }
}

void comac_monitor_cleanup_file(PFILE_OBJECT file_obj) {
    if (!file_obj) return;
    for (cm_u32 i = 0; i < COMAC_MAX_VMS; ++i) {
        KIRQL irql;
        comac_vm_t *vm = NULL;
        KeAcquireSpinLock(&g_vm_lock, &irql);
        if (g_vms[i].in_use && !g_vms[i].destroying && g_vms[i].owner_file == file_obj) {
            g_vms[i].destroying = 1;
            if (g_vms[i].ref_count == 0) {
                KeSetEvent(&g_vms[i].destroy_event, IO_NO_INCREMENT, FALSE);
            }
            vm = &g_vms[i];
        }
        KeReleaseSpinLock(&g_vm_lock, irql);
        if (vm) {
            destroy_vm_slot(vm);
        }
    }
}

void comac_monitor_get_info(comac_driver_info_t *info) {
    KIRQL irql;
    cm_u32 active = 0;
    cm_u64 total_ram = 0;

    KeAcquireSpinLock(&g_vm_lock, &irql);
    for (cm_u32 i = 0; i < COMAC_MAX_VMS; ++i) {
        if (g_vms[i].in_use && !g_vms[i].destroying) {
            active++;
            total_ram += g_vms[i].ram_bytes;
        }
    }
    KeReleaseSpinLock(&g_vm_lock, irql);

    info->abi_version = COMAC_ABI_VERSION;
    info->arch_bits = COMAC_DRIVER_ARCH_BITS;
    info->active_vms = active;
    info->max_vms = COMAC_MAX_VMS;
    info->total_ram_bytes = total_ram;
}

cm_i32 comac_monitor_create_vm(PFILE_OBJECT owner_file, comac_create_vm_req_t *req) {
    void *ram_va = NULL;
    PMDL ram_mdl = NULL;
    comac_passage_page_t *passage_va = NULL;
    PMDL passage_mdl = NULL;
    KIRQL irql;
    cm_i32 slot = -1;

    if (!req || req->ram_bytes < (4u * 1024u * 1024u) || req->ram_bytes > (256ull * 1024ull * 1024ull)) {
        return CM_ERR_INVAL;
    }
    if (req->arch_bits != 0 && req->arch_bits != COMAC_DRIVER_ARCH_BITS) {
        return CM_ERR_INVAL;
    }

    passage_va = (comac_passage_page_t *)alloc_exec_contiguous(CM_PAGE_SIZE, &passage_mdl);
    if (!passage_va) {
        return CM_ERR_NOMEM;
    }

    ram_va = alloc_exec_contiguous((SIZE_T)req->ram_bytes, &ram_mdl);
    if (!ram_va) {
        free_exec_contiguous(passage_va, passage_mdl);
        return CM_ERR_NOMEM;
    }

    /* Copy position-independent Passage Page switcher into the Passage Page */
#if defined(_M_AMD64) || defined(_M_X64)
    SIZE_T code_len = (SIZE_T)(comac_passage_code_end_x64 - comac_passage_code_start_x64);
    const cm_u8 *code_src = comac_passage_code_start_x64;
#else
    SIZE_T code_len = (SIZE_T)(comac_passage_code_end_x86 - comac_passage_code_start_x86);
    const cm_u8 *code_src = comac_passage_code_start_x86;
#endif
    if (code_len > COMAC_PASSAGE_CODE_MAX) {
        free_exec_contiguous(ram_va, ram_mdl);
        free_exec_contiguous(passage_va, passage_mdl);
        return CM_ERR_OVERFLOW;
    }
    RtlCopyMemory(passage_va->trampoline_code, code_src, code_len);

    KeAcquireSpinLock(&g_vm_lock, &irql);
    for (cm_u32 i = 0; i < COMAC_MAX_VMS; ++i) {
        if (!g_vms[i].in_use) {
            slot = (cm_i32)i;
            comac_vm_t *vm = &g_vms[i];
            RtlZeroMemory(vm, sizeof(*vm));
            vm->in_use = 1;
            vm->destroying = 0;
            vm->ref_count = 0;
            KeInitializeEvent(&vm->destroy_event, NotificationEvent, FALSE);
            vm->owner_file = owner_file;
            vm->vm_id = i + 1;
            vm->arch_bits = COMAC_DRIVER_ARCH_BITS;
            vm->ram_bytes = req->ram_bytes;
            vm->guest_ram_va = ram_va;
            vm->guest_ram_pa = (cm_u64)MmGetPhysicalAddress(ram_va).QuadPart;
            vm->guest_ram_mdl = ram_mdl;
            vm->passage_va = passage_va;
            vm->passage_pa = (cm_u64)MmGetPhysicalAddress(passage_va).QuadPart;
            vm->passage_mdl = passage_mdl;

            passage_va->magic = COMAC_PASSAGE_MAGIC;
            passage_va->abi_version = COMAC_ABI_VERSION;
            passage_va->arch = COMAC_DRIVER_ARCH_BITS;
            passage_va->passage_phys_addr = vm->passage_pa;
            passage_va->guest_phys_base = vm->guest_ram_pa;
            passage_va->guest_ram_bytes = req->ram_bytes;
            passage_va->passage_code_offset = COMAC_PASSAGE_CODE_OFFSET;
            passage_va->passage_code_size = (cm_u32)code_len;
            req->out_vm_id = vm->vm_id;
            break;
        }
    }
    KeReleaseSpinLock(&g_vm_lock, irql);

    if (slot < 0) {
        free_exec_contiguous(ram_va, ram_mdl);
        free_exec_contiguous(passage_va, passage_mdl);
        return CM_ERR_BUSY;
    }

    return CM_OK;
}

cm_i32 comac_monitor_destroy_vm(PFILE_OBJECT caller_file, cm_u32 vm_id) {
    KIRQL irql;
    comac_vm_t *vm = NULL;

    KeAcquireSpinLock(&g_vm_lock, &irql);
    for (cm_u32 i = 0; i < COMAC_MAX_VMS; ++i) {
        if (g_vms[i].in_use && !g_vms[i].destroying && g_vms[i].vm_id == vm_id) {
            if (!caller_file || g_vms[i].owner_file == caller_file) {
                g_vms[i].destroying = 1;
                if (g_vms[i].ref_count == 0) {
                    KeSetEvent(&g_vms[i].destroy_event, IO_NO_INCREMENT, FALSE);
                }
                vm = &g_vms[i];
            }
            break;
        }
    }
    KeReleaseSpinLock(&g_vm_lock, irql);

    if (!vm) {
        return CM_ERR_NOENT;
    }

    destroy_vm_slot(vm);
    return CM_OK;
}

cm_i32 comac_monitor_load_kernel(PFILE_OBJECT caller_file, const comac_load_kernel_req_t *req) {
    if (!req || req->image_size == 0 || req->user_image_ptr == 0) {
        return CM_ERR_INVAL;
    }

    comac_vm_t *vm = acquire_vm(caller_file, req->vm_id);
    if (!vm) {
        return CM_ERR_NOENT;
    }

    if (req->image_size > vm->ram_bytes || req->entry_offset >= req->image_size) {
        release_vm(vm);
        return CM_ERR_INVAL;
    }

    cm_i32 rc = CM_OK;
    __try {
        ProbeForRead((PVOID)(ULONG_PTR)req->user_image_ptr, req->image_size, 1);
        RtlCopyMemory(vm->guest_ram_va, (const void *)(ULONG_PTR)req->user_image_ptr, req->image_size);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        rc = CM_ERR_PERM;
    }

    if (rc == CM_OK) {
        vm->passage_va->guest_entry_rip = (cm_u64)(ULONG_PTR)vm->guest_ram_va + req->entry_offset;
        vm->passage_va->operation = COMAC_OP_BOOT_GUEST;
        vm->kernel_loaded = 1;
    }

    release_vm(vm);
    return rc;
}

cm_i32 comac_monitor_run_slice(PFILE_OBJECT caller_file, comac_run_slice_req_t *req) {
    if (!req) {
        return CM_ERR_INVAL;
    }

    comac_vm_t *vm = acquire_vm(caller_file, req->vm_id);
    if (!vm) {
        return CM_ERR_NOENT;
    }
    if (!vm->kernel_loaded || !vm->passage_va) {
        release_vm(vm);
        return CM_ERR_INVAL;
    }

    comac_passage_page_t *passage = vm->passage_va;

    /* Deliver host reply from previous hypercall */
    passage->hc_result = req->in_hc_result;
    passage->hc_out[0] = req->in_hc_out[0];
    passage->hc_out[1] = req->in_hc_out[1];
    if (passage->operation != COMAC_OP_BOOT_GUEST) {
        passage->operation = COMAC_OP_RESUME_GUEST;
    }

    /*
     * Raise IRQL to DISPATCH_LEVEL and invoke the position-independent switcher
     * directly inside the executable Passage Page.
     */
    KIRQL irql;
    KeRaiseIrql(DISPATCH_LEVEL, &irql);

#if defined(_M_AMD64) || defined(_M_X64)
    typedef void (*switch_fn_t)(comac_passage_page_t *);
    switch_fn_t sw = (switch_fn_t)(void *)(passage->trampoline_code);
    sw(passage);
#elif defined(_M_IX86)
    typedef void (__cdecl *switch_fn_t)(comac_passage_page_t *);
    switch_fn_t sw = (switch_fn_t)(void *)(passage->trampoline_code);
    sw(passage);
#endif

    KeLowerIrql(irql);

    req->out_operation = passage->operation;
    req->out_exit_code = passage->guest_exit_code;
    req->out_hc_number = passage->hc_number;
    for (int i = 0; i < 6; ++i) {
        req->out_hc_args[i] = passage->hc_args[i];
    }

    release_vm(vm);
    return CM_OK;
}

cm_i32 comac_monitor_map_passage(PFILE_OBJECT caller_file, comac_map_passage_req_t *req) {
    if (!req) return CM_ERR_INVAL;

    comac_vm_t *vm = acquire_vm(caller_file, req->vm_id);
    if (!vm) return CM_ERR_NOENT;

    if (vm->user_passage_va && vm->user_passage_proc == PsGetCurrentProcess()) {
        req->out_user_va = (cm_u64)(ULONG_PTR)vm->user_passage_va;
        req->out_phys_addr = vm->passage_pa;
        req->out_size = CM_PAGE_SIZE;
        req->out_flags = 0;
        release_vm(vm);
        return CM_OK;
    }
    if (vm->user_passage_va) {
        release_vm(vm);
        return CM_ERR_BUSY;
    }

    PMDL mdl = IoAllocateMdl(vm->passage_va, CM_PAGE_SIZE, FALSE, FALSE, NULL);
    if (!mdl) {
        release_vm(vm);
        return CM_ERR_NOMEM;
    }
    MmBuildMdlForNonPagedPool(mdl);

    void *user_va = NULL;
    __try {
        user_va = MmMapLockedPagesSpecifyCache(mdl, UserMode, MmCached, NULL, FALSE, NormalPagePriority);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        user_va = NULL;
    }

    if (!user_va) {
        IoFreeMdl(mdl);
        release_vm(vm);
        return CM_ERR_NOMEM;
    }

    PEPROCESS proc = PsGetCurrentProcess();
    ObReferenceObject(proc);
    vm->user_passage_mdl = mdl;
    vm->user_passage_va = user_va;
    vm->user_passage_proc = proc;

    req->out_user_va = (cm_u64)(ULONG_PTR)user_va;
    req->out_phys_addr = vm->passage_pa;
    req->out_size = CM_PAGE_SIZE;
    req->out_flags = 0;

    release_vm(vm);
    return CM_OK;
}

cm_i32 comac_monitor_submit_event(PFILE_OBJECT caller_file, const comac_submit_event_req_t *req) {
    if (!req) return CM_ERR_INVAL;

    comac_vm_t *vm = acquire_vm(caller_file, req->vm_id);
    if (!vm) return CM_ERR_NOENT;

    KIRQL irql;
    cm_i32 rc = CM_OK;
    KeAcquireSpinLock(&g_vm_lock, &irql);
    cm_u32 next = (vm->ev_tail + 1u) % COMAC_EVENT_QUEUE_SIZE;
    if (next == vm->ev_head) {
        rc = CM_ERR_OVERFLOW;
    } else {
        vm->events[vm->ev_tail].event_type = req->event_type;
        vm->events[vm->ev_tail].arg0 = req->arg0;
        vm->events[vm->ev_tail].arg1 = req->arg1;
        vm->events[vm->ev_tail].arg2 = req->arg2;
        vm->ev_tail = next;
    }
    KeReleaseSpinLock(&g_vm_lock, irql);

    release_vm(vm);
    return rc;
}

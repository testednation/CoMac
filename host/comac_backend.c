/*
 * CoMac Dual-Mode Host Backend (v0.2.0):
 *   - Ring-0 Driver mode: connects to \\.\CoMacMonitor (comac.sys), creates a VM,
 *     and maps the Passage Page via IOCTL_COMAC_CREATE_VM / MAP_PASSAGE
 *   - Cooperative Harness mode (--sim): runs coXNU in user-mode with W^X page
 *     protections and VEH raw `syscall` / `int 0x80` trap interception
 *
 * Fixes in v0.2.0:
 *   - Overflow-safe QPC nanosecond math + true Unix wall clock via GetSystemTimeAsFileTime
 *   - Cryptographically secure COMAC_HC_GET_RANDOM via dynamic RtlGenRandom (zero extra DLLs)
 *   - Implements COMAC_HC_ALLOC_PAGES / COMAC_HC_FREE_PAGES & host_protect_mem
 *   - Wires real Ring-0 VM create/map/destroy lifecycle when driver is loaded
 */

#include "comac_host.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef BOOLEAN (WINAPI *rtl_gen_random_fn)(PVOID buf, ULONG len);
static rtl_gen_random_fn g_rtl_gen_random = NULL;
static HMODULE           g_advapi32 = NULL;

static int fill_csprng(void *buf, cm_usize len) {
    if (!g_rtl_gen_random) {
        g_advapi32 = LoadLibraryA("advapi32.dll");
        if (g_advapi32) {
            g_rtl_gen_random = (rtl_gen_random_fn)(void *)GetProcAddress(g_advapi32, "SystemFunction036");
        }
    }
    if (g_rtl_gen_random && g_rtl_gen_random(buf, (ULONG)len)) {
        return 0;
    }
    return -1;
}

static void *host_alloc_exec(void *ctx, cm_usize size) {
    (void)ctx;
    return VirtualAlloc(NULL, size, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
}

static void host_free_exec(void *ctx, void *ptr, cm_usize size) {
    (void)ctx; (void)size;
    if (ptr) VirtualFree(ptr, 0, MEM_RELEASE);
}

static cm_i32 host_protect_mem(void *ctx, void *ptr, cm_usize size, cm_u32 vm_prot) {
    (void)ctx;
    if (!ptr || size == 0) return CM_ERR_INVAL;
    DWORD prot = PAGE_NOACCESS;
    int r = (vm_prot & VM_PROT_READ) != 0;
    int w = (vm_prot & VM_PROT_WRITE) != 0;
    int x = (vm_prot & VM_PROT_EXECUTE) != 0;
    if (x && w)      prot = PAGE_EXECUTE_READWRITE;
    else if (x && r) prot = PAGE_EXECUTE_READ;
    else if (x)      prot = PAGE_EXECUTE;
    else if (w)      prot = PAGE_READWRITE;
    else if (r)      prot = PAGE_READONLY;

    DWORD old_prot = 0;
    if (!VirtualProtect(ptr, size, prot, &old_prot)) {
        return CM_ERR_IO;
    }
    if (x) {
        FlushInstructionCache(GetCurrentProcess(), ptr, size);
    }
    return CM_OK;
}

/*
 * Vectored Exception Handler trapping raw Darwin `syscall` (x64: 0F 05) or
 * `int 0x80` (x86: CD 80) executed inside mapped Mach-O image memory.
 */
static LONG CALLBACK comac_syscall_veh(PEXCEPTION_POINTERS ep) {
    if (!g_coxnu || !g_coxnu->active_image || !g_coxnu->active_image->mapped_base) {
        return EXCEPTION_CONTINUE_SEARCH;
    }
    DWORD code = ep->ExceptionRecord->ExceptionCode;
    if (code != EXCEPTION_PRIV_INSTRUCTION &&
        code != EXCEPTION_ILLEGAL_INSTRUCTION &&
        code != EXCEPTION_ACCESS_VIOLATION) {
        return EXCEPTION_CONTINUE_SEARCH;
    }

    const cm_u8 *img_lo = g_coxnu->active_image->mapped_base;
    const cm_u8 *img_hi = img_lo + g_coxnu->active_image->mapped_size;

#if defined(_M_AMD64) || defined(_M_X64) || defined(__x86_64__)
    const cm_u8 *rip = (const cm_u8 *)(cm_usize)ep->ContextRecord->Rip;
    if (rip >= img_lo && rip + 2 <= img_hi && rip[0] == 0x0Fu && rip[1] == 0x05u) {
        cm_u32 num = (cm_u32)ep->ContextRecord->Rax;
        cm_i64 res = coxnu_syscall(g_coxnu, num,
                                   ep->ContextRecord->Rdi,
                                   ep->ContextRecord->Rsi,
                                   ep->ContextRecord->Rdx,
                                   ep->ContextRecord->R10,
                                   ep->ContextRecord->R8,
                                   ep->ContextRecord->R9);
        if (res < 0 && ((num >> DARWIN_SYSCALL_CLASS_SHIFT) == DARWIN_SYSCALL_CLASS_UNIX ||
                        (num >> DARWIN_SYSCALL_CLASS_SHIFT) == 0)) {
            ep->ContextRecord->Rax = (DWORD64)(-res);
            ep->ContextRecord->EFlags |= 0x1u; /* CF = 1 signals Darwin syscall error */
        } else {
            ep->ContextRecord->Rax = (DWORD64)res;
            ep->ContextRecord->EFlags &= ~0x1u;
        }
        ep->ContextRecord->Rip += 2;
        return EXCEPTION_CONTINUE_EXECUTION;
    }
#elif defined(_M_IX86) || defined(__i386__)
    const cm_u8 *eip = (const cm_u8 *)(cm_usize)ep->ContextRecord->Eip;
    if (eip >= img_lo && eip + 2 <= img_hi && eip[0] == 0xCDu && eip[1] == 0x80u) {
        const cm_u32 *sp = (const cm_u32 *)(cm_usize)ep->ContextRecord->Esp;
        cm_u32 num = (cm_u32)ep->ContextRecord->Eax;
        cm_i64 res = coxnu_syscall(g_coxnu, num,
                                   sp[1], sp[2], sp[3], sp[4], sp[5], sp[6]);
        if (res < 0) {
            ep->ContextRecord->Eax = (DWORD)(-res);
            ep->ContextRecord->EFlags |= 0x1u;
        } else {
            ep->ContextRecord->Eax = (DWORD)res;
            ep->ContextRecord->EFlags &= ~0x1u;
        }
        ep->ContextRecord->Eip += 2;
        return EXCEPTION_CONTINUE_EXECUTION;
    }
#endif
    return EXCEPTION_CONTINUE_SEARCH;
}

static cm_i64 host_hypercall(void *ctx, cm_u64 hc_num,
                             cm_u64 a0, cm_u64 a1, cm_u64 a2,
                             cm_u64 a3, cm_u64 a4, cm_u64 a5,
                             cm_u64 *out0, cm_u64 *out1) {
    (void)ctx; (void)a3; (void)a4; (void)a5;
    switch (hc_num) {
        case COMAC_HC_NOP:
            return 0;

        case COMAC_HC_CONSOLE_WRITE: {
            const void *buf = (const void *)(cm_usize)a0;
            cm_u32 len = (cm_u32)a1;
            FILE *stream = (a2 == 2) ? stderr : stdout;
            size_t wrote = fwrite(buf, 1, len, stream);
            fflush(stream);
            return (cm_i64)wrote;
        }

        case COMAC_HC_CONSOLE_READ: {
            void *buf = (void *)(cm_usize)a0;
            cm_u32 len = (cm_u32)a1;
            return (cm_i64)fread(buf, 1, len, stdin);
        }

        case COMAC_HC_GET_TIME_NS: {
            /* Overflow-safe QPC -> nanoseconds */
            LARGE_INTEGER freq, cnt;
            QueryPerformanceFrequency(&freq);
            QueryPerformanceCounter(&cnt);
            cm_u64 f = (cm_u64)freq.QuadPart;
            cm_u64 c = (cm_u64)cnt.QuadPart;
            cm_u64 ns = 0;
            if (f > 0) {
                cm_u64 whole_sec = c / f;
                cm_u64 rem = c % f;
                ns = whole_sec * 1000000000ull + (rem * 1000000000ull) / f;
            }
            /* True Unix epoch wall time from Windows FILETIME */
            if (out0 || out1) {
                FILETIME ft;
                GetSystemTimeAsFileTime(&ft);
                ULARGE_INTEGER ui;
                ui.LowPart = ft.dwLowDateTime;
                ui.HighPart = ft.dwHighDateTime;
                const cm_u64 EPOCH_DIFF = 116444736000000000ull;
                cm_u64 ticks = (ui.QuadPart > EPOCH_DIFF) ? (ui.QuadPart - EPOCH_DIFF) : 0;
                if (out0) *out0 = ticks / 10000000ull;
                if (out1) *out1 = (ticks % 10000000ull) * 100ull;
            }
            return (cm_i64)ns;
        }

        case COMAC_HC_ALLOC_PAGES: {
            cm_u64 pages = a0;
            if (pages == 0 || pages > 65536) return CM_ERR_NOMEM;
            void *p = VirtualAlloc(NULL, (SIZE_T)(pages * CM_PAGE_SIZE),
                                   MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
            return p ? (cm_i64)(cm_usize)p : CM_ERR_NOMEM;
        }

        case COMAC_HC_FREE_PAGES: {
            void *p = (void *)(cm_usize)a0;
            if (p) VirtualFree(p, 0, MEM_RELEASE);
            return 0;
        }

        case COMAC_HC_COFS_REQUEST:
            return comac_cofs_handle((cofs_req_t *)(cm_usize)a0);

        case COMAC_HC_COWIN_REQUEST:
            return comac_cowin_handle((cowin_req_t *)(cm_usize)a0);

        case COMAC_HC_COINPUT_POLL:
            return comac_coinput_poll((coinput_event_t *)(cm_usize)a0, (cm_u32)a1);

        case COMAC_HC_SLEEP_MS:
            Sleep((DWORD)a0);
            return 0;

        case COMAC_HC_EXIT_PROCESS:
            return (cm_i64)a0;

        case COMAC_HC_GET_RANDOM: {
            void *buf = (void *)(cm_usize)a0;
            cm_usize len = (cm_usize)a1;
            if (!buf || len == 0) return CM_ERR_INVAL;
            return (fill_csprng(buf, len) == 0) ? 0 : CM_ERR_IO;
        }

        default:
            return CM_ERR_NOSYS;
    }
}

static void host_yield(void *ctx) {
    (void)ctx;
    SwitchToThread();
}

static void host_panic(void *ctx, const char *msg) {
    (void)ctx;
    fprintf(stderr, "[coXNU PANIC] %s\n", msg ? msg : "(unknown)");
    exit(1);
}

cm_i32 comac_host_init(comac_host_t *host, comac_backend_mode_t mode, int headless) {
    if (!host) return CM_ERR_INVAL;
    memset(host, 0, sizeof(*host));
    host->mode = mode;
    host->headless = headless;
    host->driver_handle = INVALID_HANDLE_VALUE;

    /* Probe Ring-0 comac.sys driver unless forced into --sim */
    if (mode != COMAC_BACKEND_SIM) {
        HANDLE h = CreateFileW(COMAC_DEVICE_PATH_WIN32,
                               GENERIC_READ | GENERIC_WRITE,
                               0, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
        if (h != INVALID_HANDLE_VALUE) {
            DWORD bytes = 0;
            if (DeviceIoControl(h, IOCTL_COMAC_GET_INFO, NULL, 0,
                                &host->driver_info, sizeof(host->driver_info), &bytes, NULL) &&
                host->driver_info.abi_version == COMAC_ABI_VERSION) {
                /* Wire real Ring-0 VM allocation + Passage Page mapping */
                comac_create_vm_req_t cv;
                memset(&cv, 0, sizeof(cv));
                cv.ram_bytes = 16ull * 1024ull * 1024ull;
                cv.arch_bits = (cm_u32)(sizeof(void *) * 8);
                if (DeviceIoControl(h, IOCTL_COMAC_CREATE_VM, &cv, sizeof(cv),
                                    &cv, sizeof(cv), &bytes, NULL) && cv.out_vm_id != 0) {
                    host->driver_handle = h;
                    host->vm_id = cv.out_vm_id;
                    host->using_driver = 1;

                    comac_map_passage_req_t mp;
                    memset(&mp, 0, sizeof(mp));
                    mp.vm_id = host->vm_id;
                    if (DeviceIoControl(h, IOCTL_COMAC_MAP_PASSAGE, &mp, sizeof(mp),
                                        &mp, sizeof(mp), &bytes, NULL)) {
                        host->mapped_passage = (comac_passage_page_t *)(cm_usize)mp.out_user_va;
                    }
                } else {
                    CloseHandle(h);
                }
            } else {
                CloseHandle(h);
            }
        }
    }

    if (mode == COMAC_BACKEND_DRIVER && !host->using_driver) {
        fprintf(stderr, "[CoMac] Ring-0 driver \\\\.\\CoMacMonitor (ABI 0x%08X) is not loaded. "
                        "Install comac.sys or run with --sim.\n", COMAC_ABI_VERSION);
        return CM_ERR_NOENT;
    }

    comac_cofs_init();
    comac_cowin_init(headless);

    host->hal.ctx = host;
    host->hal.hypercall = host_hypercall;
    host->hal.yield = host_yield;
    host->hal.panic = host_panic;

    cm_i32 rc = dyld_init(&host->dyld, host_alloc_exec, host_free_exec, host);
    if (rc != CM_OK) {
        comac_host_shutdown(host);
        return rc;
    }

    rc = coxnu_init(&host->kernel, &host->hal,
                    host_alloc_exec, host_free_exec, host_protect_mem, host,
                    dyld_resolve_symbol, &host->dyld);
    if (rc != CM_OK) {
        comac_host_shutdown(host);
        return rc;
    }
    host->kernel.resolve_raw_sym = dyld_resolve_raw_symbol;
    host->kernel.objc_init = objc_register_macho_image;

    host->veh_handle = AddVectoredExceptionHandler(1, comac_syscall_veh);
    return CM_OK;
}

void comac_host_shutdown(comac_host_t *host) {
    if (!host) return;
    if (host->veh_handle) {
        RemoveVectoredExceptionHandler(host->veh_handle);
        host->veh_handle = NULL;
    }
    coxnu_shutdown(&host->kernel);
    dyld_shutdown(&host->dyld);
    comac_cowin_shutdown();
    comac_cofs_shutdown();
    if (host->driver_handle != INVALID_HANDLE_VALUE) {
        if (host->vm_id != 0) {
            DWORD bytes = 0;
            DeviceIoControl(host->driver_handle, IOCTL_COMAC_DESTROY_VM,
                            &host->vm_id, sizeof(host->vm_id), NULL, 0, &bytes, NULL);
            host->vm_id = 0;
            host->mapped_passage = NULL;
        }
        CloseHandle(host->driver_handle);
        host->driver_handle = INVALID_HANDLE_VALUE;
    }
}

#ifndef COMAC_ABI_H
#define COMAC_ABI_H

#include "comac_types.h"

/*
 * CoMac Cooperative ABI v0.2 (coLinux-style Ring-0 Passage Page + IOCTL + HAL)
 *
 * This ABI is shared between:
 *   1. comac.sys      (Windows Ring-0 cooperative monitor driver, x64 & x86)
 *   2. coXNU          (Cooperative Darwin/XNU guest kernel, replaceable with patched Apple XNU)
 *   3. comac.exe      (Host daemon, CLI runner, cofs/cowin/coinput bridge, and --sim harness)
 */

#define COMAC_VERSION_STR       "1.4.0"
#define COMAC_ABI_VERSION       0x00020000u
#define COMAC_DEVICE_NAME_NT    L"\\Device\\CoMacMonitor"
#define COMAC_SYMLINK_NAME_NT   L"\\DosDevices\\CoMacMonitor"
#define COMAC_DEVICE_PATH_WIN32 L"\\\\.\\CoMacMonitor"

/*
 * Windows IOCTL codes for comac.sys:
 *   METHOD_BUFFERED (0), FILE_READ_ACCESS | FILE_WRITE_ACCESS (0x3 << 14)
 */
#define COMAC_IOCTL_BASE        0x8000u
#define COMAC_IOCTL_ACCESS      (0x3u << 14)
#define COMAC_CTL_CODE(fn)      ((COMAC_IOCTL_BASE << 16) | COMAC_IOCTL_ACCESS | ((fn) << 2))

#define IOCTL_COMAC_GET_INFO        COMAC_CTL_CODE(0x800)
#define IOCTL_COMAC_CREATE_VM       COMAC_CTL_CODE(0x801)
#define IOCTL_COMAC_DESTROY_VM      COMAC_CTL_CODE(0x802)
#define IOCTL_COMAC_LOAD_KERNEL     COMAC_CTL_CODE(0x803)
#define IOCTL_COMAC_RUN_SLICE       COMAC_CTL_CODE(0x804)
#define IOCTL_COMAC_MAP_PASSAGE     COMAC_CTL_CODE(0x805)
#define IOCTL_COMAC_SUBMIT_EVENT    COMAC_CTL_CODE(0x806)

/* Cooperative operations passed across the Passage Page */
typedef enum comac_op {
    COMAC_OP_NONE            = 0,
    COMAC_OP_BOOT_GUEST      = 1,  /* Host -> Guest: initial kernel entry */
    COMAC_OP_RESUME_GUEST    = 2,  /* Host -> Guest: resume after host service */
    COMAC_OP_YIELD_TO_HOST   = 3,  /* Guest -> Host: voluntary timeslice yield */
    COMAC_OP_HOST_INTERRUPT  = 4,  /* Guest -> Host: hardware IRQ arrived, return to NT */
    COMAC_OP_HYPERCALL       = 5,  /* Guest -> Host: synchronous cooperative service call */
    COMAC_OP_GUEST_PANIC     = 6,  /* Guest -> Host: guest kernel panic */
    COMAC_OP_GUEST_EXIT      = 7   /* Guest -> Host: clean shutdown / process exit */
} comac_op_t;

/* Cooperative hypercall numbers (coXNU / patched Apple XNU -> Windows Host) */
typedef enum comac_hypercall {
    COMAC_HC_NOP             = 0,
    COMAC_HC_CONSOLE_WRITE   = 1,  /* arg0=ptr, arg1=len, arg2=stream (1=stdout,2=stderr) */
    COMAC_HC_CONSOLE_READ    = 2,  /* arg0=ptr, arg1=maxlen -> ret=bytes */
    COMAC_HC_GET_TIME_NS     = 3,  /* -> ret=monotonic ns, out0=wall unix sec, out1=wall nsec */
    COMAC_HC_ALLOC_PAGES     = 4,  /* arg0=count -> ret=va */
    COMAC_HC_FREE_PAGES      = 5,  /* arg0=va, arg1=count */
    COMAC_HC_COFS_REQUEST    = 6,  /* arg0=cofs_req_t* */
    COMAC_HC_COWIN_REQUEST   = 7,  /* arg0=cowin_req_t* */
    COMAC_HC_COINPUT_POLL    = 8,  /* arg0=coinput_event_t*, arg1=max_events -> ret=count */
    COMAC_HC_SLEEP_MS        = 9,  /* arg0=ms */
    COMAC_HC_EXIT_PROCESS    = 10, /* arg0=exit_code */
    COMAC_HC_GET_RANDOM      = 11  /* arg0=buf, arg1=len -> ret=0 or err */
} comac_hypercall_t;

CM_PACKED_BEGIN

/* Descriptor table register (GDTR / IDTR) layout for x64 and x86 */
typedef struct comac_dtr64 {
    cm_u16 limit;
    cm_u64 base;
} comac_dtr64_t;

typedef struct comac_dtr32 {
    cm_u16 limit;
    cm_u32 base;
} comac_dtr32_t;

/*
 * Saved host/guest CPU architectural state for x64 Passage Page switch.
 * Size = 352 bytes (multiple of 16; xmm6_15 is at offset 192, 16-byte aligned).
 */
typedef struct comac_cpu_state_x64 {
    cm_u64 cr3;              /* 0 */
    cm_u64 cr0;              /* 8 */
    cm_u64 cr4;              /* 16 */
    cm_u64 rsp;              /* 24 */
    cm_u64 rip;              /* 32 */
    cm_u64 rflags;           /* 40 */
    cm_u64 rbx;              /* 48 */
    cm_u64 rbp;              /* 56 */
    cm_u64 rdi;              /* 64 */
    cm_u64 rsi;              /* 72 */
    cm_u64 r12;              /* 80 */
    cm_u64 r13;              /* 88 */
    cm_u64 r14;              /* 96 */
    cm_u64 r15;              /* 104 */
    cm_u64 msr_lstar;        /* 112: IA32_LSTAR (0xC0000082) */
    cm_u64 msr_star;         /* 120: IA32_STAR  (0xC0000081) */
    cm_u64 msr_fmask;        /* 128: IA32_FMASK (0xC0000084) */
    cm_u64 msr_gs_base;      /* 136: IA32_GS_BASE (0xC0000101) */
    cm_u64 msr_kernel_gs;    /* 144: IA32_KERNEL_GS_BASE (0xC0000102) */
    comac_dtr64_t gdtr;      /* 152 (10 bytes) */
    comac_dtr64_t idtr;      /* 162 (10 bytes) */
    cm_u16 cs;               /* 172 */
    cm_u16 ds;               /* 174 */
    cm_u16 es;               /* 176 */
    cm_u16 fs;               /* 178 */
    cm_u16 gs;               /* 180 */
    cm_u16 ss;               /* 182 */
    cm_u16 tr;               /* 184 */
    cm_u16 pad0;             /* 186 */
    cm_u32 mxcsr;            /* 188 */
    cm_u8  xmm6_15[160];     /* 192..351: Win64 callee-saved XMM6-XMM15 */
} comac_cpu_state_x64_t;

/*
 * Saved host/guest CPU architectural state for x86 (32-bit) Passage Page switch.
 * Size = 80 bytes.
 */
typedef struct comac_cpu_state_x86 {
    cm_u32 cr3;              /* 0 */
    cm_u32 cr0;              /* 4 */
    cm_u32 cr4;              /* 8 */
    cm_u32 esp;              /* 12 */
    cm_u32 eip;              /* 16 */
    cm_u32 eflags;           /* 20 */
    cm_u32 ebx;              /* 24 */
    cm_u32 ebp;              /* 28 */
    cm_u32 edi;              /* 32 */
    cm_u32 esi;              /* 36 */
    cm_u32 msr_sysenter_cs;  /* 40: IA32_SYSENTER_CS  (0x174) */
    cm_u32 msr_sysenter_esp; /* 44: IA32_SYSENTER_ESP (0x175) */
    cm_u32 msr_sysenter_eip; /* 48: IA32_SYSENTER_EIP (0x176) */
    comac_dtr32_t gdtr;      /* 52 (6 bytes) */
    comac_dtr32_t idtr;      /* 58 (6 bytes) */
    cm_u16 cs;               /* 64 */
    cm_u16 ds;               /* 66 */
    cm_u16 es;               /* 68 */
    cm_u16 fs;               /* 70 */
    cm_u16 gs;               /* 72 */
    cm_u16 ss;               /* 74 */
    cm_u16 tr;               /* 76 */
    cm_u16 pad0;             /* 78 */
} comac_cpu_state_x86_t;

#define COMAC_PASSAGE_CODE_OFFSET 1024u
#define COMAC_PASSAGE_CODE_MAX    2048u

/*
 * The Passage Page (4096 bytes, executable and mapped into both host & guest).
 * Offsets are verified by static assertions below and mirrored in passage_x64/x86.asm.
 */
typedef struct comac_passage_page {
    cm_u32 magic;                  /* 0:   'CMAC' = 0x43414D43 */
    cm_u32 abi_version;            /* 4:   COMAC_ABI_VERSION */
    cm_u32 arch;                   /* 8:   64 = x86_64, 32 = x86 */
    cm_u32 operation;              /* 12:  comac_op_t */

    cm_u64 passage_phys_addr;      /* 16:  Physical address of this page */
    cm_u64 guest_phys_base;        /* 24:  Guest RAM base physical address */
    cm_u64 guest_ram_bytes;        /* 32:  Total guest RAM allocated */
    cm_u64 guest_entry_rip;        /* 40:  Guest kernel entry point */

    /* Hypercall / cooperative parameter block */
    cm_u64 hc_number;              /* 48:  comac_hypercall_t */
    cm_u64 hc_args[6];             /* 56:  6 hypercall arguments */
    cm_i64 hc_result;              /* 104: Return value */
    cm_u64 hc_out[2];              /* 112: Secondary output values */

    /* Counters & diagnostics */
    cm_u64 switch_count;           /* 128 */
    cm_u64 last_irq_vector;        /* 136 */
    cm_i32 guest_exit_code;        /* 144 */
    cm_u32 flags;                  /* 148 */
    cm_u32 passage_code_offset;    /* 152: Offset to in-page trampoline (1024) */
    cm_u32 passage_code_size;      /* 156: Size of copied trampoline bytes */

    /* Offset 160 (16-byte aligned): CPU architectural state */
    union {
        struct {
            comac_cpu_state_x64_t host;  /* 160..511 */
            comac_cpu_state_x64_t guest; /* 512..863 */
        } x64;
        struct {
            comac_cpu_state_x86_t host;  /* 160..239 */
            comac_cpu_state_x86_t guest; /* 240..319 */
        } x86;
    } state;

    /* Padding to offset 1024 (864 + 160 = 1024) */
    cm_u8  pad_to_code[160];

    /* Offset 1024..3071: Position-independent passage trampoline copied here */
    cm_u8  trampoline_code[COMAC_PASSAGE_CODE_MAX];

    /* Offset 3072..4095: Reserved for future XNU HAL / event extensions */
    cm_u8  reserved[1024];
} comac_passage_page_t;

CM_PACKED_END

#define COMAC_PASSAGE_MAGIC 0x43414D43u /* 'CMAC' */

#if defined(__STDC_VERSION__) && __STDC_VERSION__ >= 201112L
_Static_assert(sizeof(comac_cpu_state_x64_t) == 352, "comac_cpu_state_x64_t must be 352 bytes");
_Static_assert(sizeof(comac_cpu_state_x86_t) == 80,  "comac_cpu_state_x86_t must be 80 bytes");
_Static_assert(sizeof(comac_passage_page_t) == 4096, "comac_passage_page_t must fit exactly 1 page");
#endif

/* IOCTL payloads */
typedef struct comac_driver_info {
    cm_u32 abi_version;
    cm_u32 arch_bits;        /* 64 or 32 */
    cm_u32 active_vms;
    cm_u32 max_vms;
    cm_u64 total_ram_bytes;
} comac_driver_info_t;

typedef struct comac_create_vm_req {
    cm_u64 ram_bytes;
    cm_u32 arch_bits;
    cm_u32 flags;
    cm_u32 out_vm_id;
    cm_u32 reserved;
} comac_create_vm_req_t;

typedef struct comac_load_kernel_req {
    cm_u32 vm_id;
    cm_u32 image_size;
    cm_u64 entry_offset;
    cm_u64 user_image_ptr;   /* User-mode pointer to kernel image bytes */
} comac_load_kernel_req_t;

typedef struct comac_run_slice_req {
    cm_u32 vm_id;
    cm_u32 max_steps;
    cm_u32 out_operation;    /* comac_op_t returned by guest */
    cm_i32 out_exit_code;
    cm_u64 out_hc_number;
    cm_u64 out_hc_args[6];
    cm_i64 in_hc_result;     /* Host reply to previous hypercall */
    cm_u64 in_hc_out[2];
} comac_run_slice_req_t;

typedef struct comac_map_passage_req {
    cm_u32 vm_id;
    cm_u32 reserved;
    cm_u64 out_user_va;      /* Mapped user-mode pointer to Passage Page */
    cm_u64 out_phys_addr;    /* Physical address of Passage Page */
    cm_u32 out_size;         /* Always CM_PAGE_SIZE (4096) */
    cm_u32 out_flags;
} comac_map_passage_req_t;

typedef struct comac_submit_event_req {
    cm_u32 vm_id;
    cm_u32 event_type;
    cm_u64 arg0;
    cm_u64 arg1;
    cm_u64 arg2;
} comac_submit_event_req_t;

/*
 * Cooperative HAL vtable (used by coXNU and designed for future Apple XNU port).
 * In Ring-0 mode, these invoke the passage page; in --sim mode, they call the
 * host daemon's cooperative handlers directly.
 */
typedef struct comac_hal {
    void *ctx;
    cm_i64 (*hypercall)(void *ctx, cm_u64 hc_num,
                        cm_u64 a0, cm_u64 a1, cm_u64 a2,
                        cm_u64 a3, cm_u64 a4, cm_u64 a5,
                        cm_u64 *out0, cm_u64 *out1);
    void   (*yield)(void *ctx);
    void   (*panic)(void *ctx, const char *msg);
} comac_hal_t;

#endif /* COMAC_ABI_H */

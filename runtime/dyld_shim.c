/*
 * Clean-Room Darwin dyld Symbol Resolver & ABI Trampoline Emitter (v0.2.1)
 *
 * Supports:
 *   - Standard x64 SysV AMD64 -> Win64 trampolines (cached + FlushInstructionCache)
 *   - Dedicated objc_msgSend trampoline capturing SysV stack args (for 32B NSRect-by-value!)
 *   - Dedicated snprintf trampoline capturing XMM0 (for %.10g / %f formatting!)
 *   - Data symbols (___stack_chk_guard, _mach_task_self_) returned directly
 *   - dyld_stub_binder (required by real Clang/ld64.lld Mach-O binaries)
 */

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include "darwin_runtime.h"
#include <string.h>

#define DYLD_KIND_FUNC       0
#define DYLD_KIND_DATA       1
#define DYLD_KIND_OBJC_SEND  2
#define DYLD_KIND_SNPRINTF   3

typedef struct dyld_export {
    const char *name;
    void       *ptr;
    int         kind;
} dyld_export_t;

static const dyld_export_t g_exports[] = {
    /* dyld internal binder */
    { "dyld_stub_binder",         (void *)darwin_dyld_stub_binder,   DYLD_KIND_FUNC },
    { "_dyld_stub_binder",        (void *)darwin_dyld_stub_binder,   DYLD_KIND_FUNC },

    /* libSystem.B.dylib — BSD / POSIX / I/O */
    { "_write",                   (void *)darwin_write,              DYLD_KIND_FUNC },
    { "_read",                    (void *)darwin_read,               DYLD_KIND_FUNC },
    { "_open",                    (void *)darwin_open,               DYLD_KIND_FUNC },
    { "_close",                   (void *)darwin_close,              DYLD_KIND_FUNC },
    { "_lseek",                   (void *)darwin_lseek,              DYLD_KIND_FUNC },
    { "_stat",                    (void *)darwin_stat,               DYLD_KIND_FUNC },
    { "_stat$INODE64",            (void *)darwin_stat,               DYLD_KIND_FUNC },
    { "_lstat",                   (void *)darwin_stat,               DYLD_KIND_FUNC },
    { "_lstat$INODE64",           (void *)darwin_stat,               DYLD_KIND_FUNC },
    { "_fstat",                   (void *)darwin_fstat,              DYLD_KIND_FUNC },
    { "_fstat$INODE64",           (void *)darwin_fstat,              DYLD_KIND_FUNC },
    { "_mkdir",                   (void *)darwin_mkdir,              DYLD_KIND_FUNC },
    { "_rmdir",                   (void *)darwin_rmdir,              DYLD_KIND_FUNC },
    { "_unlink",                  (void *)darwin_unlink,             DYLD_KIND_FUNC },
    { "_rename",                  (void *)darwin_rename,             DYLD_KIND_FUNC },
    { "_ftruncate",               (void *)darwin_ftruncate,          DYLD_KIND_FUNC },
    { "_getcwd",                  (void *)darwin_getcwd,             DYLD_KIND_FUNC },
    { "_chdir",                   (void *)darwin_chdir,              DYLD_KIND_FUNC },
    { "_access",                  (void *)darwin_access,             DYLD_KIND_FUNC },
    { "_dup",                     (void *)darwin_dup,                DYLD_KIND_FUNC },
    { "_dup2",                    (void *)darwin_dup2,               DYLD_KIND_FUNC },
    { "_mmap",                    (void *)darwin_mmap,               DYLD_KIND_FUNC },
    { "_munmap",                  (void *)darwin_munmap,             DYLD_KIND_FUNC },
    { "_mprotect",                (void *)darwin_mprotect,           DYLD_KIND_FUNC },
    { "_gettimeofday",            (void *)darwin_gettimeofday,       DYLD_KIND_FUNC },
    { "_puts",                    (void *)darwin_puts,               DYLD_KIND_FUNC },
    { "_putchar",                 (void *)darwin_putchar,            DYLD_KIND_FUNC },
    { "_printf",                  (void *)darwin_printf,             DYLD_KIND_FUNC },
    { "_snprintf",                (void *)darwin_snprintf_sysv,      DYLD_KIND_SNPRINTF },
    { "___snprintf_chk",          (void *)darwin_snprintf_sysv,      DYLD_KIND_SNPRINTF },
    { "_getpid",                  (void *)darwin_getpid,             DYLD_KIND_FUNC },
    { "_getppid",                 (void *)darwin_getppid,            DYLD_KIND_FUNC },
    { "_getuid",                  (void *)darwin_getuid,             DYLD_KIND_FUNC },
    { "_geteuid",                 (void *)darwin_getuid,             DYLD_KIND_FUNC },
    { "_getgid",                  (void *)darwin_getgid,             DYLD_KIND_FUNC },
    { "_getegid",                 (void *)darwin_getgid,             DYLD_KIND_FUNC },
    { "_sysctl",                  (void *)darwin_sysctl,             DYLD_KIND_FUNC },
    { "_sysctlbyname",            (void *)darwin_sysctlbyname,       DYLD_KIND_FUNC },
    { "_sysctl_kern_ostype",      (void *)darwin_sysctl_kern_ostype, DYLD_KIND_FUNC },
    { "_getentropy",              (void *)darwin_getentropy,         DYLD_KIND_FUNC },
    { "_arc4random",              (void *)darwin_arc4random,         DYLD_KIND_FUNC },
    { "_arc4random_buf",          (void *)darwin_arc4random_buf,     DYLD_KIND_FUNC },
    { "_usleep",                  (void *)darwin_usleep,             DYLD_KIND_FUNC },
    { "_sleep",                   (void *)darwin_sleep,              DYLD_KIND_FUNC },
    { "_exit",                    (void *)darwin_exit,               DYLD_KIND_FUNC },
    { "__exit",                   (void *)darwin_exit,               DYLD_KIND_FUNC },
    { "_abort",                   (void *)darwin_abort,              DYLD_KIND_FUNC },
    { "_atexit",                  (void *)darwin_atexit,             DYLD_KIND_FUNC },
    { "___error",                 (void *)darwin_error,              DYLD_KIND_FUNC },
    { "_getenv",                  (void *)darwin_getenv,             DYLD_KIND_FUNC },

    /* libSystem.B.dylib — memory, strings & numeric conversion */
    { "_malloc",                  (void *)darwin_malloc,             DYLD_KIND_FUNC },
    { "_calloc",                  (void *)darwin_calloc,             DYLD_KIND_FUNC },
    { "_realloc",                 (void *)darwin_realloc,            DYLD_KIND_FUNC },
    { "_free",                    (void *)darwin_free,               DYLD_KIND_FUNC },
    { "_memcpy",                  (void *)darwin_memcpy,             DYLD_KIND_FUNC },
    { "_memmove",                 (void *)darwin_memmove,            DYLD_KIND_FUNC },
    { "_memset",                  (void *)darwin_memset,             DYLD_KIND_FUNC },
    { "_memcmp",                  (void *)darwin_memcmp,             DYLD_KIND_FUNC },
    { "_strlen",                  (void *)darwin_strlen,             DYLD_KIND_FUNC },
    { "_strnlen",                 (void *)darwin_strnlen,            DYLD_KIND_FUNC },
    { "_strcmp",                  (void *)darwin_strcmp,             DYLD_KIND_FUNC },
    { "_strncmp",                 (void *)darwin_strncmp,            DYLD_KIND_FUNC },
    { "_strcpy",                  (void *)darwin_strcpy,             DYLD_KIND_FUNC },
    { "_strncpy",                 (void *)darwin_strncpy,            DYLD_KIND_FUNC },
    { "_strchr",                  (void *)darwin_strchr,             DYLD_KIND_FUNC },
    { "_strstr",                  (void *)darwin_strstr,             DYLD_KIND_FUNC },
    { "_strdup",                  (void *)darwin_strdup,             DYLD_KIND_FUNC },
    { "_atoi",                    (void *)darwin_atoi,               DYLD_KIND_FUNC },
    { "_atof",                    (void *)darwin_atof,               DYLD_KIND_FUNC },
    { "_strtod",                  (void *)darwin_strtod,             DYLD_KIND_FUNC },
    { "___stack_chk_fail",        (void *)darwin_stack_chk_fail,     DYLD_KIND_FUNC },
    { "___stack_chk_guard",       (void *)&darwin_stack_chk_guard,   DYLD_KIND_DATA },

    /* Mach & dyld */
    { "_mach_task_self",          (void *)darwin_mach_task_self,     DYLD_KIND_FUNC },
    { "_mach_task_self_",         (void *)&darwin_mach_task_self_var,DYLD_KIND_DATA },
    { "_mach_reply_port",         (void *)darwin_mach_reply_port,    DYLD_KIND_FUNC },
    { "_mach_absolute_time",      (void *)darwin_mach_absolute_time, DYLD_KIND_FUNC },
    { "_mach_timebase_info",      (void *)darwin_mach_timebase_info, DYLD_KIND_FUNC },
    { "_dlopen",                  (void *)darwin_dlopen,             DYLD_KIND_FUNC },
    { "_dlsym",                   (void *)darwin_dlsym,              DYLD_KIND_FUNC },
    { "_dlclose",                 (void *)darwin_dlclose,            DYLD_KIND_FUNC },

    /* libobjc.A.dylib */
    { "_sel_registerName",        (void *)cm_sel_registerName,       DYLD_KIND_FUNC },
    { "_sel_getName",             (void *)cm_sel_getName,            DYLD_KIND_FUNC },
    { "_objc_getClass",           (void *)cm_objc_getClass,          DYLD_KIND_FUNC },
    { "_objc_allocateClassPair",  (void *)cm_objc_allocateClassPair, DYLD_KIND_FUNC },
    { "_objc_registerClassPair",  (void *)cm_objc_registerClassPair, DYLD_KIND_FUNC },
    { "_class_addMethod",         (void *)cm_class_addMethod,        DYLD_KIND_FUNC },
    { "_objc_msgSend",            (void *)cm_objc_msgSend_ex,        DYLD_KIND_OBJC_SEND },
    { "_objc_msgSend_stret",      (void *)cm_objc_msgSend_ex,        DYLD_KIND_OBJC_SEND },
    { "_objc_msgSend_fpret",      (void *)cm_objc_msgSend_ex,        DYLD_KIND_OBJC_SEND },
    { "_objc_retain",             (void *)cm_objc_retain,            DYLD_KIND_FUNC },
    { "_objc_release",            (void *)cm_objc_release,           DYLD_KIND_FUNC },
    { "_objc_autorelease",        (void *)cm_objc_autorelease,       DYLD_KIND_FUNC },
    { "_objc_autoreleasePoolPush",(void *)cm_objc_autoreleasePoolPush, DYLD_KIND_FUNC },
    { "_objc_autoreleasePoolPop", (void *)cm_objc_autoreleasePoolPop,  DYLD_KIND_FUNC },

    /* CoreGraphics */
    { "_CGContextSetRGBFillColor",   (void *)cm_CGContextSetRGBFillColor,   DYLD_KIND_FUNC },
    { "_CGContextSetRGBStrokeColor", (void *)cm_CGContextSetRGBStrokeColor, DYLD_KIND_FUNC },
    { "_CGContextFillRect",          (void *)cm_CGContextFillRect,          DYLD_KIND_FUNC },
    { "_CGContextStrokeRect",        (void *)cm_CGContextStrokeRect,        DYLD_KIND_FUNC },
    { "_CGContextFillRoundedRect",   (void *)cm_CGContextFillRoundedRect,   DYLD_KIND_FUNC },
    { "_CGContextFillCircle",        (void *)cm_CGContextFillCircle,        DYLD_KIND_FUNC },
    { "_CGContextDrawText",          (void *)cm_CGContextDrawText,          DYLD_KIND_FUNC },
    { "_CGContextDrawTextScaled",    (void *)cm_CGContextDrawTextScaled,    DYLD_KIND_FUNC },

    /* AppKit */
    { "_NSWindow_Create",         (void *)cm_NSWindow_Create,        DYLD_KIND_FUNC },
    { "_NSWindow_SetTitle",       (void *)cm_NSWindow_SetTitle,      DYLD_KIND_FUNC },
    { "_NSWindow_Resize",         (void *)cm_NSWindow_Resize,        DYLD_KIND_FUNC },
    { "_NSWindow_Show",           (void *)cm_NSWindow_Show,          DYLD_KIND_FUNC },
    { "_NSWindow_GetCGContext",   (void *)cm_NSWindow_GetCGContext,  DYLD_KIND_FUNC },
    { "_NSWindow_Flush",          (void *)cm_NSWindow_Flush,         DYLD_KIND_FUNC },
    { "_NSWindow_FlushRect",      (void *)cm_NSWindow_FlushRect,     DYLD_KIND_FUNC },
    { "_NSWindow_Close",          (void *)cm_NSWindow_Close,         DYLD_KIND_FUNC },
    { "_NSApp_PollEvent",         (void *)cm_NSApp_PollEvent,        DYLD_KIND_FUNC },
    { "_NSApp_RunLoopOnce",       (void *)cm_NSApp_RunLoopOnce,      DYLD_KIND_FUNC },
    { "_NSApp_IsHeadless",        (void *)cm_NSApp_IsHeadless,       DYLD_KIND_FUNC },
};

cm_i32 dyld_init(dyld_state_t *ds, coxnu_alloc_exec_fn alloc_exec,
                 coxnu_free_exec_fn free_exec, void *mem_ctx) {
    if (!ds || !alloc_exec || !free_exec) return CM_ERR_INVAL;
    memset(ds, 0, sizeof(*ds));
    ds->alloc_exec = alloc_exec;
    ds->free_exec = free_exec;
    ds->mem_ctx = mem_ctx;
    ds->trampoline_pool_size = CM_PAGE_SIZE * 8u;
    ds->trampoline_pool = (cm_u8 *)alloc_exec(mem_ctx, ds->trampoline_pool_size);
    if (!ds->trampoline_pool) return CM_ERR_NOMEM;
    objc_runtime_init();
    appkit_register_objc_classes();
    return CM_OK;
}

void dyld_shutdown(dyld_state_t *ds) {
    if (ds && ds->trampoline_pool) {
        ds->free_exec(ds->mem_ctx, ds->trampoline_pool, ds->trampoline_pool_size);
        memset(ds, 0, sizeof(*ds));
    }
}

#if defined(_M_AMD64) || defined(_M_X64) || defined(__x86_64__)
static void *emit_sysv_trampoline(dyld_state_t *ds, const char *name, void *win64_target, int kind) {
    for (cm_u32 i = 0; i < ds->cache_count; ++i) {
        if (strcmp(ds->cache[i].name, name) == 0) {
            return ds->cache[i].trampoline;
        }
    }

    const cm_usize stub_size = 64;
    if (ds->trampoline_used + stub_size > ds->trampoline_pool_size) return NULL;
    cm_u8 *p = ds->trampoline_pool + ds->trampoline_used;
    ds->trampoline_used += stub_size;

    cm_u64 addr = (cm_u64)(cm_usize)win64_target;
    cm_usize o = 0;

    if (kind == DYLD_KIND_OBJC_SEND) {
        /* lea r10, [rsp+8]  (SysV caller stack args, e.g. 32B NSRect!) */
        p[o++] = 0x4C; p[o++] = 0x8D; p[o++] = 0x54; p[o++] = 0x24; p[o++] = 0x08;
        /* sub rsp, 56 */
        p[o++] = 0x48; p[o++] = 0x83; p[o++] = 0xEC; p[o++] = 0x38;
        /* mov [rsp+0x20], r8   (Win64 arg5 = SysV r8 = a2) */
        p[o++] = 0x4C; p[o++] = 0x89; p[o++] = 0x44; p[o++] = 0x24; p[o++] = 0x20;
        /* mov [rsp+0x28], r10  (Win64 arg6 = stack_args ptr) */
        p[o++] = 0x4C; p[o++] = 0x89; p[o++] = 0x54; p[o++] = 0x24; p[o++] = 0x28;
    } else if (kind == DYLD_KIND_SNPRINTF) {
        /* sub rsp, 56 */
        p[o++] = 0x48; p[o++] = 0x83; p[o++] = 0xEC; p[o++] = 0x38;
        /* mov [rsp+0x20], r8          (Win64 arg5 = int_a1) */
        p[o++] = 0x4C; p[o++] = 0x89; p[o++] = 0x44; p[o++] = 0x24; p[o++] = 0x20;
        /* movsd [rsp+0x28], xmm0      (Win64 arg6 = double fp0) */
        p[o++] = 0xF2; p[o++] = 0x0F; p[o++] = 0x11; p[o++] = 0x44; p[o++] = 0x24; p[o++] = 0x28;
    } else {
        /* sub rsp, 56 */
        p[o++] = 0x48; p[o++] = 0x83; p[o++] = 0xEC; p[o++] = 0x38;
        /* mov [rsp+0x20], r8  (arg5) */
        p[o++] = 0x4C; p[o++] = 0x89; p[o++] = 0x44; p[o++] = 0x24; p[o++] = 0x20;
        /* mov [rsp+0x28], r9  (arg6) */
        p[o++] = 0x4C; p[o++] = 0x89; p[o++] = 0x4C; p[o++] = 0x24; p[o++] = 0x28;
    }

    /* mov r9, rcx   (arg4) */
    p[o++] = 0x49; p[o++] = 0x89; p[o++] = 0xC9;
    /* mov r8, rdx   (arg3) */
    p[o++] = 0x49; p[o++] = 0x89; p[o++] = 0xD0;
    /* mov rdx, rsi  (arg2) */
    p[o++] = 0x48; p[o++] = 0x89; p[o++] = 0xF2;
    /* mov rcx, rdi  (arg1) */
    p[o++] = 0x48; p[o++] = 0x89; p[o++] = 0xF9;
    /* movabs rax, addr */
    p[o++] = 0x48; p[o++] = 0xB8;
    memcpy(p + o, &addr, 8); o += 8;
    /* call rax */
    p[o++] = 0xFF; p[o++] = 0xD0;
    /* add rsp, 56 */
    p[o++] = 0x48; p[o++] = 0x83; p[o++] = 0xC4; p[o++] = 0x38;
    /* ret */
    p[o++] = 0xC3;

    FlushInstructionCache(GetCurrentProcess(), p, stub_size);

    if (ds->cache_count < DYLD_MAX_TRAMPOLINES) {
        ds->cache[ds->cache_count].name = name;
        ds->cache[ds->cache_count].trampoline = (void *)p;
        ds->cache_count++;
    }
    return (void *)p;
}
#endif

void *dyld_resolve_symbol(void *ctx, const char *dylib_hint, const char *sym_name) {
    (void)dylib_hint;
    dyld_state_t *ds = (dyld_state_t *)ctx;
    if (!ds || !sym_name) return NULL;

    for (cm_usize i = 0; i < CM_ARRAY_LEN(g_exports); ++i) {
        if (strcmp(g_exports[i].name, sym_name) == 0) {
            if (g_exports[i].kind == DYLD_KIND_DATA) {
                return g_exports[i].ptr;
            }
#if defined(_M_AMD64) || defined(_M_X64) || defined(__x86_64__)
            return emit_sysv_trampoline(ds, g_exports[i].name, g_exports[i].ptr, g_exports[i].kind);
#else
            if (g_exports[i].kind == DYLD_KIND_SNPRINTF) {
                return (void *)darwin_snprintf;
            }
            if (g_exports[i].kind == DYLD_KIND_OBJC_SEND) {
                return (void *)cm_objc_msgSend;
            }
            return g_exports[i].ptr;
#endif
        }
    }
    return NULL;
}

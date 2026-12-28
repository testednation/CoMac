/*
 * Clean-Room Darwin dyld Symbol Resolver & ABI Trampoline Emitter (v0.2.0)
 *
 * Fixes & enhancements:
 *   - Caches/deduplicates emitted x64 SysV->Win64 trampolines per symbol
 *   - Calls FlushInstructionCache on emitted trampolines
 *   - Distinguishes data symbols (e.g., ___stack_chk_guard, _mach_task_self_)
 *     from function symbols so data pointers are never wrapped in code stubs
 *   - Exports 75+ libSystem, libobjc, CoreGraphics, and AppKit symbols
 */

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include "darwin_runtime.h"
#include <string.h>

typedef struct dyld_export {
    const char *name;
    void       *ptr;
    int         is_data;
} dyld_export_t;

static const dyld_export_t g_exports[] = {
    /* libSystem.B.dylib — BSD / POSIX / I/O */
    { "_write",                   (void *)darwin_write,              0 },
    { "_read",                    (void *)darwin_read,               0 },
    { "_open",                    (void *)darwin_open,               0 },
    { "_close",                   (void *)darwin_close,              0 },
    { "_lseek",                   (void *)darwin_lseek,              0 },
    { "_stat",                    (void *)darwin_stat,               0 },
    { "_stat$INODE64",            (void *)darwin_stat,               0 },
    { "_lstat",                   (void *)darwin_stat,               0 },
    { "_lstat$INODE64",           (void *)darwin_stat,               0 },
    { "_fstat",                   (void *)darwin_fstat,              0 },
    { "_fstat$INODE64",           (void *)darwin_fstat,              0 },
    { "_mkdir",                   (void *)darwin_mkdir,              0 },
    { "_rmdir",                   (void *)darwin_rmdir,              0 },
    { "_unlink",                  (void *)darwin_unlink,             0 },
    { "_rename",                  (void *)darwin_rename,             0 },
    { "_ftruncate",               (void *)darwin_ftruncate,          0 },
    { "_getcwd",                  (void *)darwin_getcwd,             0 },
    { "_chdir",                   (void *)darwin_chdir,              0 },
    { "_access",                  (void *)darwin_access,             0 },
    { "_dup",                     (void *)darwin_dup,                0 },
    { "_dup2",                    (void *)darwin_dup2,               0 },
    { "_mmap",                    (void *)darwin_mmap,               0 },
    { "_munmap",                  (void *)darwin_munmap,             0 },
    { "_mprotect",                (void *)darwin_mprotect,           0 },
    { "_gettimeofday",            (void *)darwin_gettimeofday,       0 },
    { "_puts",                    (void *)darwin_puts,               0 },
    { "_putchar",                 (void *)darwin_putchar,            0 },
    { "_printf",                  (void *)darwin_printf,             0 },
    { "_snprintf",                (void *)darwin_snprintf,           0 },
    { "_getpid",                  (void *)darwin_getpid,             0 },
    { "_getppid",                 (void *)darwin_getppid,            0 },
    { "_getuid",                  (void *)darwin_getuid,             0 },
    { "_geteuid",                 (void *)darwin_getuid,             0 },
    { "_getgid",                  (void *)darwin_getgid,             0 },
    { "_getegid",                 (void *)darwin_getgid,             0 },
    { "_sysctl",                  (void *)darwin_sysctl,             0 },
    { "_sysctlbyname",            (void *)darwin_sysctlbyname,       0 },
    { "_sysctl_kern_ostype",      (void *)darwin_sysctl_kern_ostype, 0 },
    { "_getentropy",              (void *)darwin_getentropy,         0 },
    { "_arc4random",              (void *)darwin_arc4random,         0 },
    { "_arc4random_buf",          (void *)darwin_arc4random_buf,     0 },
    { "_usleep",                  (void *)darwin_usleep,             0 },
    { "_sleep",                   (void *)darwin_sleep,              0 },
    { "_exit",                    (void *)darwin_exit,               0 },
    { "__exit",                   (void *)darwin_exit,               0 },
    { "_abort",                   (void *)darwin_abort,              0 },
    { "_atexit",                  (void *)darwin_atexit,             0 },
    { "___error",                 (void *)darwin_error,              0 },
    { "_getenv",                  (void *)darwin_getenv,             0 },

    /* libSystem.B.dylib — memory & strings */
    { "_malloc",                  (void *)darwin_malloc,             0 },
    { "_calloc",                  (void *)darwin_calloc,             0 },
    { "_realloc",                 (void *)darwin_realloc,            0 },
    { "_free",                    (void *)darwin_free,               0 },
    { "_memcpy",                  (void *)darwin_memcpy,             0 },
    { "_memmove",                 (void *)darwin_memmove,            0 },
    { "_memset",                  (void *)darwin_memset,             0 },
    { "_memcmp",                  (void *)darwin_memcmp,             0 },
    { "_strlen",                  (void *)darwin_strlen,             0 },
    { "_strnlen",                 (void *)darwin_strnlen,            0 },
    { "_strcmp",                  (void *)darwin_strcmp,             0 },
    { "_strncmp",                 (void *)darwin_strncmp,            0 },
    { "_strcpy",                  (void *)darwin_strcpy,             0 },
    { "_strncpy",                 (void *)darwin_strncpy,            0 },
    { "_strchr",                  (void *)darwin_strchr,             0 },
    { "_strstr",                  (void *)darwin_strstr,             0 },
    { "_strdup",                  (void *)darwin_strdup,             0 },
    { "_atoi",                    (void *)darwin_atoi,               0 },
    { "___stack_chk_fail",        (void *)darwin_stack_chk_fail,     0 },
    { "___stack_chk_guard",       (void *)&darwin_stack_chk_guard,   1 },

    /* Mach & dyld */
    { "_mach_task_self",          (void *)darwin_mach_task_self,     0 },
    { "_mach_task_self_",         (void *)&darwin_mach_task_self_var,1 },
    { "_mach_reply_port",         (void *)darwin_mach_reply_port,    0 },
    { "_mach_absolute_time",      (void *)darwin_mach_absolute_time, 0 },
    { "_mach_timebase_info",      (void *)darwin_mach_timebase_info, 0 },
    { "_dlopen",                  (void *)darwin_dlopen,             0 },
    { "_dlsym",                   (void *)darwin_dlsym,              0 },
    { "_dlclose",                 (void *)darwin_dlclose,            0 },

    /* libobjc.A.dylib */
    { "_sel_registerName",        (void *)cm_sel_registerName,       0 },
    { "_sel_getName",             (void *)cm_sel_getName,            0 },
    { "_objc_getClass",           (void *)cm_objc_getClass,          0 },
    { "_objc_msgSend",            (void *)cm_objc_msgSend,           0 },
    { "_objc_retain",             (void *)cm_objc_retain,            0 },
    { "_objc_release",            (void *)cm_objc_release,           0 },
    { "_objc_autorelease",        (void *)cm_objc_autorelease,       0 },
    { "_objc_autoreleasePoolPush",(void *)cm_objc_autoreleasePoolPush, 0 },
    { "_objc_autoreleasePoolPop", (void *)cm_objc_autoreleasePoolPop,  0 },

    /* CoreGraphics */
    { "_CGContextSetRGBFillColor",   (void *)cm_CGContextSetRGBFillColor,   0 },
    { "_CGContextSetRGBStrokeColor", (void *)cm_CGContextSetRGBStrokeColor, 0 },
    { "_CGContextFillRect",          (void *)cm_CGContextFillRect,          0 },
    { "_CGContextStrokeRect",        (void *)cm_CGContextStrokeRect,        0 },
    { "_CGContextFillRoundedRect",   (void *)cm_CGContextFillRoundedRect,   0 },
    { "_CGContextFillCircle",        (void *)cm_CGContextFillCircle,        0 },
    { "_CGContextDrawText",          (void *)cm_CGContextDrawText,          0 },
    { "_CGContextDrawTextScaled",    (void *)cm_CGContextDrawTextScaled,    0 },

    /* AppKit */
    { "_NSWindow_Create",         (void *)cm_NSWindow_Create,        0 },
    { "_NSWindow_SetTitle",       (void *)cm_NSWindow_SetTitle,      0 },
    { "_NSWindow_Resize",         (void *)cm_NSWindow_Resize,        0 },
    { "_NSWindow_Show",           (void *)cm_NSWindow_Show,          0 },
    { "_NSWindow_GetCGContext",   (void *)cm_NSWindow_GetCGContext,  0 },
    { "_NSWindow_Flush",          (void *)cm_NSWindow_Flush,         0 },
    { "_NSWindow_FlushRect",      (void *)cm_NSWindow_FlushRect,     0 },
    { "_NSWindow_Close",          (void *)cm_NSWindow_Close,         0 },
    { "_NSApp_PollEvent",         (void *)cm_NSApp_PollEvent,        0 },
    { "_NSApp_RunLoopOnce",       (void *)cm_NSApp_RunLoopOnce,      0 },
    { "_NSApp_IsHeadless",        (void *)cm_NSApp_IsHeadless,       0 },
};

cm_i32 dyld_init(dyld_state_t *ds, coxnu_alloc_exec_fn alloc_exec,
                 coxnu_free_exec_fn free_exec, void *mem_ctx) {
    if (!ds || !alloc_exec || !free_exec) return CM_ERR_INVAL;
    memset(ds, 0, sizeof(*ds));
    ds->alloc_exec = alloc_exec;
    ds->free_exec = free_exec;
    ds->mem_ctx = mem_ctx;
    ds->trampoline_pool_size = CM_PAGE_SIZE * 4u;
    ds->trampoline_pool = (cm_u8 *)alloc_exec(mem_ctx, ds->trampoline_pool_size);
    if (!ds->trampoline_pool) return CM_ERR_NOMEM;
    objc_runtime_init();
    return CM_OK;
}

void dyld_shutdown(dyld_state_t *ds) {
    if (ds && ds->trampoline_pool) {
        ds->free_exec(ds->mem_ctx, ds->trampoline_pool, ds->trampoline_pool_size);
        memset(ds, 0, sizeof(*ds));
    }
}

#if defined(_M_AMD64) || defined(_M_X64) || defined(__x86_64__)
static void *emit_sysv_to_win64_trampoline(dyld_state_t *ds, const char *name, void *win64_target) {
    /* Deduplicate trampolines per symbol */
    for (cm_u32 i = 0; i < ds->cache_count; ++i) {
        if (strcmp(ds->cache[i].name, name) == 0) {
            return ds->cache[i].trampoline;
        }
    }

    const cm_usize stub_size = 48; /* 43 bytes emitted + 5 pad */
    if (ds->trampoline_used + stub_size > ds->trampoline_pool_size) return NULL;
    cm_u8 *p = ds->trampoline_pool + ds->trampoline_used;
    ds->trampoline_used += stub_size;

    cm_u64 addr = (cm_u64)(cm_usize)win64_target;
    cm_usize o = 0;

    /* sub rsp, 56 (32 shadow + 16 args5/6 + 8 alignment) */
    p[o++] = 0x48; p[o++] = 0x83; p[o++] = 0xEC; p[o++] = 0x38;
    /* mov [rsp+0x20], r8  (arg5) */
    p[o++] = 0x4C; p[o++] = 0x89; p[o++] = 0x44; p[o++] = 0x24; p[o++] = 0x20;
    /* mov [rsp+0x28], r9  (arg6) */
    p[o++] = 0x4C; p[o++] = 0x89; p[o++] = 0x4C; p[o++] = 0x24; p[o++] = 0x28;
    /* mov r9, rcx         (arg4) */
    p[o++] = 0x49; p[o++] = 0x89; p[o++] = 0xC9;
    /* mov r8, rdx         (arg3) */
    p[o++] = 0x49; p[o++] = 0x89; p[o++] = 0xD0;
    /* mov rdx, rsi        (arg2) */
    p[o++] = 0x48; p[o++] = 0x89; p[o++] = 0xF2;
    /* mov rcx, rdi        (arg1) */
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
            if (g_exports[i].is_data) {
                return g_exports[i].ptr;
            }
#if defined(_M_AMD64) || defined(_M_X64) || defined(__x86_64__)
            return emit_sysv_to_win64_trampoline(ds, g_exports[i].name, g_exports[i].ptr);
#else
            return g_exports[i].ptr;
#endif
        }
    }
    return NULL;
}

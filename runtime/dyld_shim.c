/*
 * Clean-Room Darwin dyld Symbol Resolver & ABI Trampoline Emitter (v0.3.0)
 *
 * Exports 240+ symbols across:
 *   - libSystem.B.dylib (POSIX, VFS, stdio, time, math, pthreads, Mach, random, qsort)
 *   - libobjc.A.dylib   (full ARC + CFConstantString + dynamic _OBJC_CLASS_$_* resolution)
 *   - CoreFoundation    (CFType/CFString/CFNumber/CFData/CFArray/CFDictionary/CFRunLoop/CFPreferences)
 *   - Foundation + GCD  (NSLog, libdispatch queues/semaphores/once/sync/async/after)
 *   - CoreGraphics      (CGBitmapContext, CGColorSpace, CGImage, CGPath, CGRect, CGDisplay)
 *   - QuartzCore        (CACurrentMediaTime, CATransform3D, CALayer)
 *   - AppKit            (NSApplicationMain, Cocoa ObjC widgets, low-level cowin helpers)
 */

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include "darwin_runtime.h"
#include <string.h>

#define DYLD_KIND_FUNC          0
#define DYLD_KIND_DATA          1
#define DYLD_KIND_OBJC_SEND     2
#define DYLD_KIND_SNPRINTF      3
#define DYLD_KIND_CMTIME_1      4
#define DYLD_KIND_CMTIME_2_RET  5
#define DYLD_KIND_CMTIME_2_INT  6
#define DYLD_KIND_CMTIME_SEC    7
#define DYLD_KIND_CGRECT_1      8
#define DYLD_KIND_CGRECT_1_SRET 9
#define DYLD_KIND_CGRECT_2_RET  10
#define DYLD_KIND_CGRECT_2_INT  11
#define DYLD_KIND_CGRECT_DIVIDE 12
#define DYLD_KIND_PTR_FP4       13

typedef struct dyld_export {
    const char *name;
    void       *ptr;
    int         kind;
} dyld_export_t;

static const dyld_export_t g_exports[] = {
    /* dyld internal binder */
    { "dyld_stub_binder",             (void *)darwin_dyld_stub_binder,     DYLD_KIND_FUNC },
    { "_dyld_stub_binder",            (void *)darwin_dyld_stub_binder,     DYLD_KIND_FUNC },

    /* libSystem.B.dylib — BSD / POSIX / VFS / I/O */
    { "_write",                       (void *)darwin_write,                DYLD_KIND_FUNC },
    { "_read",                        (void *)darwin_read,                 DYLD_KIND_FUNC },
    { "_pread",                       (void *)darwin_pread,                DYLD_KIND_FUNC },
    { "_pread$NOCANCEL",              (void *)darwin_pread,                DYLD_KIND_FUNC },
    { "_pwrite",                      (void *)darwin_pwrite,               DYLD_KIND_FUNC },
    { "_pwrite$NOCANCEL",             (void *)darwin_pwrite,               DYLD_KIND_FUNC },
    { "_open",                        (void *)darwin_open,                 DYLD_KIND_FUNC },
    { "_close",                       (void *)darwin_close,                DYLD_KIND_FUNC },
    { "_lseek",                       (void *)darwin_lseek,                DYLD_KIND_FUNC },
    { "_stat",                        (void *)darwin_stat,                 DYLD_KIND_FUNC },
    { "_stat$INODE64",                (void *)darwin_stat,                 DYLD_KIND_FUNC },
    { "_lstat",                       (void *)darwin_stat,                 DYLD_KIND_FUNC },
    { "_lstat$INODE64",               (void *)darwin_stat,                 DYLD_KIND_FUNC },
    { "_fstat",                       (void *)darwin_fstat,                DYLD_KIND_FUNC },
    { "_fstat$INODE64",               (void *)darwin_fstat,                DYLD_KIND_FUNC },
    { "_mkdir",                       (void *)darwin_mkdir,                DYLD_KIND_FUNC },
    { "_rmdir",                       (void *)darwin_rmdir,                DYLD_KIND_FUNC },
    { "_unlink",                      (void *)darwin_unlink,               DYLD_KIND_FUNC },
    { "_rename",                      (void *)darwin_rename,               DYLD_KIND_FUNC },
    { "_ftruncate",                   (void *)darwin_ftruncate,            DYLD_KIND_FUNC },
    { "_getcwd",                      (void *)darwin_getcwd,               DYLD_KIND_FUNC },
    { "_chdir",                       (void *)darwin_chdir,                DYLD_KIND_FUNC },
    { "_access",                      (void *)darwin_access,               DYLD_KIND_FUNC },
    { "_dup",                         (void *)darwin_dup,                  DYLD_KIND_FUNC },
    { "_dup2",                        (void *)darwin_dup2,                 DYLD_KIND_FUNC },
    { "_isatty",                      (void *)darwin_isatty,               DYLD_KIND_FUNC },
    { "_fcntl",                       (void *)darwin_fcntl,                DYLD_KIND_FUNC },
    { "_sysconf",                     (void *)darwin_sysconf,              DYLD_KIND_FUNC },
    { "_opendir",                     (void *)darwin_opendir,              DYLD_KIND_FUNC },
    { "_opendir$INODE64",             (void *)darwin_opendir,              DYLD_KIND_FUNC },
    { "_readdir",                     (void *)darwin_readdir,              DYLD_KIND_FUNC },
    { "_readdir$INODE64",             (void *)darwin_readdir,              DYLD_KIND_FUNC },
    { "_closedir",                    (void *)darwin_closedir,             DYLD_KIND_FUNC },
    { "_realpath",                    (void *)darwin_realpath,             DYLD_KIND_FUNC },
    { "_realpath$DARWIN_EXTSN",       (void *)darwin_realpath,             DYLD_KIND_FUNC },
    { "_mmap",                        (void *)darwin_mmap,                 DYLD_KIND_FUNC },
    { "_munmap",                      (void *)darwin_munmap,               DYLD_KIND_FUNC },
    { "_mprotect",                    (void *)darwin_mprotect,             DYLD_KIND_FUNC },

    /* Time */
    { "_gettimeofday",                (void *)darwin_gettimeofday,         DYLD_KIND_FUNC },
    { "_clock_gettime",               (void *)darwin_clock_gettime,        DYLD_KIND_FUNC },
    { "_nanosleep",                   (void *)darwin_nanosleep,            DYLD_KIND_FUNC },
    { "_time",                        (void *)darwin_time,                 DYLD_KIND_FUNC },
    { "_localtime_r",                 (void *)darwin_localtime_r,          DYLD_KIND_FUNC },
    { "_gmtime_r",                    (void *)darwin_gmtime_r,             DYLD_KIND_FUNC },
    { "_strftime",                    (void *)darwin_strftime,             DYLD_KIND_FUNC },

    /* stdio */
    { "_puts",                        (void *)darwin_puts,                 DYLD_KIND_FUNC },
    { "_putchar",                     (void *)darwin_putchar,              DYLD_KIND_FUNC },
    { "_printf",                      (void *)darwin_printf,               DYLD_KIND_FUNC },
    { "_fprintf",                     (void *)darwin_fprintf,              DYLD_KIND_FUNC },
    { "_sprintf",                     (void *)darwin_sprintf,              DYLD_KIND_FUNC },
    { "___sprintf_chk",               (void *)darwin_sprintf_chk_sysv,     DYLD_KIND_SNPRINTF },
    { "_snprintf",                    (void *)darwin_snprintf_sysv,        DYLD_KIND_SNPRINTF },
    { "___snprintf_chk",              (void *)darwin_snprintf_chk_sysv,    DYLD_KIND_SNPRINTF },
    { "_sscanf",                      (void *)darwin_sscanf,               DYLD_KIND_FUNC },
    { "_fopen",                       (void *)darwin_fopen,                DYLD_KIND_FUNC },
    { "_fclose",                      (void *)darwin_fclose,               DYLD_KIND_FUNC },
    { "_fread",                       (void *)darwin_fread,                DYLD_KIND_FUNC },
    { "_fwrite",                      (void *)darwin_fwrite,               DYLD_KIND_FUNC },
    { "_fseek",                       (void *)darwin_fseek,                DYLD_KIND_FUNC },
    { "_ftell",                       (void *)darwin_ftell,                DYLD_KIND_FUNC },
    { "_fgets",                       (void *)darwin_fgets,                DYLD_KIND_FUNC },
    { "_fputs",                       (void *)darwin_fputs,                DYLD_KIND_FUNC },
    { "_fflush",                      (void *)darwin_fflush,               DYLD_KIND_FUNC },
    { "_feof",                        (void *)darwin_feof,                 DYLD_KIND_FUNC },
    { "_ferror",                      (void *)darwin_ferror,               DYLD_KIND_FUNC },
    { "___stdinp",                    (void *)&darwin_stdinp,              DYLD_KIND_DATA },
    { "___stdoutp",                   (void *)&darwin_stdoutp,             DYLD_KIND_DATA },
    { "___stderrp",                   (void *)&darwin_stderrp,             DYLD_KIND_DATA },

    /* Process / Sysctl / Random / Env */
    { "_getpid",                      (void *)darwin_getpid,               DYLD_KIND_FUNC },
    { "_getppid",                     (void *)darwin_getppid,              DYLD_KIND_FUNC },
    { "_getuid",                      (void *)darwin_getuid,               DYLD_KIND_FUNC },
    { "_geteuid",                     (void *)darwin_getuid,               DYLD_KIND_FUNC },
    { "_getgid",                      (void *)darwin_getgid,               DYLD_KIND_FUNC },
    { "_getegid",                     (void *)darwin_getgid,               DYLD_KIND_FUNC },
    { "_sysctl",                      (void *)darwin_sysctl,               DYLD_KIND_FUNC },
    { "_sysctlbyname",                (void *)darwin_sysctlbyname,         DYLD_KIND_FUNC },
    { "_sysctl_kern_ostype",          (void *)darwin_sysctl_kern_ostype,   DYLD_KIND_FUNC },
    { "_getentropy",                  (void *)darwin_getentropy,           DYLD_KIND_FUNC },
    { "_arc4random",                  (void *)darwin_arc4random,           DYLD_KIND_FUNC },
    { "_arc4random_buf",              (void *)darwin_arc4random_buf,       DYLD_KIND_FUNC },
    { "_arc4random_uniform",          (void *)darwin_arc4random_uniform,   DYLD_KIND_FUNC },
    { "_usleep",                      (void *)darwin_usleep,               DYLD_KIND_FUNC },
    { "_sleep",                       (void *)darwin_sleep,                DYLD_KIND_FUNC },
    { "_exit",                        (void *)darwin_exit,                 DYLD_KIND_FUNC },
    { "__exit",                       (void *)darwin_exit,                 DYLD_KIND_FUNC },
    { "_abort",                       (void *)darwin_abort,                DYLD_KIND_FUNC },
    { "_atexit",                      (void *)darwin_atexit,               DYLD_KIND_FUNC },
    { "___error",                     (void *)darwin_error,                DYLD_KIND_FUNC },
    { "_getenv",                      (void *)darwin_getenv,               DYLD_KIND_FUNC },
    { "_setenv",                      (void *)darwin_setenv,               DYLD_KIND_FUNC },
    { "_unsetenv",                    (void *)darwin_unsetenv,             DYLD_KIND_FUNC },

    /* Memory, strings, sort & numeric conversion */
    { "_malloc",                      (void *)darwin_malloc,               DYLD_KIND_FUNC },
    { "_calloc",                      (void *)darwin_calloc,               DYLD_KIND_FUNC },
    { "_realloc",                     (void *)darwin_realloc,              DYLD_KIND_FUNC },
    { "_free",                        (void *)darwin_free,                 DYLD_KIND_FUNC },
    { "_memcpy",                      (void *)darwin_memcpy,               DYLD_KIND_FUNC },
    { "_memmove",                     (void *)darwin_memmove,              DYLD_KIND_FUNC },
    { "_memset",                      (void *)darwin_memset,               DYLD_KIND_FUNC },
    { "_bzero",                       (void *)darwin_bzero,                DYLD_KIND_FUNC },
    { "___bzero",                     (void *)darwin_bzero,                DYLD_KIND_FUNC },
    { "_memcmp",                      (void *)darwin_memcmp,               DYLD_KIND_FUNC },
    { "_memchr",                      (void *)darwin_memchr,               DYLD_KIND_FUNC },
    { "_strlen",                      (void *)darwin_strlen,               DYLD_KIND_FUNC },
    { "_strnlen",                     (void *)darwin_strnlen,              DYLD_KIND_FUNC },
    { "_strcmp",                      (void *)darwin_strcmp,               DYLD_KIND_FUNC },
    { "_strncmp",                     (void *)darwin_strncmp,              DYLD_KIND_FUNC },
    { "_strcasecmp",                  (void *)darwin_strcasecmp,           DYLD_KIND_FUNC },
    { "_strncasecmp",                 (void *)darwin_strncasecmp,          DYLD_KIND_FUNC },
    { "_strcpy",                      (void *)darwin_strcpy,               DYLD_KIND_FUNC },
    { "_strncpy",                     (void *)darwin_strncpy,              DYLD_KIND_FUNC },
    { "_strcat",                      (void *)darwin_strcat,               DYLD_KIND_FUNC },
    { "_strncat",                     (void *)darwin_strncat,              DYLD_KIND_FUNC },
    { "_strchr",                      (void *)darwin_strchr,               DYLD_KIND_FUNC },
    { "_strrchr",                     (void *)darwin_strrchr,              DYLD_KIND_FUNC },
    { "_strstr",                      (void *)darwin_strstr,               DYLD_KIND_FUNC },
    { "_strdup",                      (void *)darwin_strdup,               DYLD_KIND_FUNC },
    { "_atoi",                        (void *)darwin_atoi,                 DYLD_KIND_FUNC },
    { "_strtol",                      (void *)darwin_strtol,               DYLD_KIND_FUNC },
    { "_strtoll",                     (void *)darwin_strtol,               DYLD_KIND_FUNC },
    { "_strtoul",                     (void *)darwin_strtoul,              DYLD_KIND_FUNC },
    { "_strtoull",                    (void *)darwin_strtoul,              DYLD_KIND_FUNC },
    { "_atof",                        (void *)darwin_atof,                 DYLD_KIND_FUNC },
    { "_strtod",                      (void *)darwin_strtod,               DYLD_KIND_FUNC },
    { "_qsort",                       (void *)darwin_qsort,                DYLD_KIND_FUNC },
    { "_bsearch",                     (void *)darwin_bsearch,              DYLD_KIND_FUNC },
    { "___stack_chk_fail",            (void *)darwin_stack_chk_fail,       DYLD_KIND_FUNC },
    { "___stack_chk_guard",           (void *)&darwin_stack_chk_guard,     DYLD_KIND_DATA },

    /* Math (libm) */
    { "_sin",                         (void *)darwin_sin,                  DYLD_KIND_FUNC },
    { "_cos",                         (void *)darwin_cos,                  DYLD_KIND_FUNC },
    { "_tan",                         (void *)darwin_tan,                  DYLD_KIND_FUNC },
    { "_asin",                        (void *)darwin_asin,                 DYLD_KIND_FUNC },
    { "_acos",                        (void *)darwin_acos,                 DYLD_KIND_FUNC },
    { "_atan",                        (void *)darwin_atan,                 DYLD_KIND_FUNC },
    { "_atan2",                       (void *)darwin_atan2,                DYLD_KIND_FUNC },
    { "_sqrt",                        (void *)darwin_sqrt,                 DYLD_KIND_FUNC },
    { "_pow",                         (void *)darwin_pow,                  DYLD_KIND_FUNC },
    { "_exp",                         (void *)darwin_exp,                  DYLD_KIND_FUNC },
    { "_log",                         (void *)darwin_log,                  DYLD_KIND_FUNC },
    { "_log10",                       (void *)darwin_log10,                DYLD_KIND_FUNC },
    { "_floor",                       (void *)darwin_floor,                DYLD_KIND_FUNC },
    { "_ceil",                        (void *)darwin_ceil,                 DYLD_KIND_FUNC },
    { "_floorf",                      (void *)darwin_floorf,               DYLD_KIND_FUNC },
    { "_ceilf",                       (void *)darwin_ceilf,                DYLD_KIND_FUNC },
    { "_round",                       (void *)darwin_round,                DYLD_KIND_FUNC },
    { "_fabs",                        (void *)darwin_fabs,                 DYLD_KIND_FUNC },
    { "_fmod",                        (void *)darwin_fmod,                 DYLD_KIND_FUNC },
    { "_clearerr",                    (void *)darwin_clearerr,             DYLD_KIND_FUNC },
    { "_getc",                        (void *)darwin_getc,                 DYLD_KIND_FUNC },
    { "___strcat_chk",                (void *)darwin_strcat_chk,           DYLD_KIND_FUNC },
    { "___strncat_chk",               (void *)darwin_strncat_chk,          DYLD_KIND_FUNC },
    { "___vsnprintf_chk",             (void *)darwin_vsnprintf_chk,        DYLD_KIND_FUNC },
    { "__DefaultRuneLocale",          (void *)&darwin_DefaultRuneLocale,   DYLD_KIND_DATA },
    { "___maskrune",                  (void *)darwin_maskrune,             DYLD_KIND_FUNC },
    { "___tolower",                   (void *)darwin_tolower_rune,         DYLD_KIND_FUNC },
    { "___toupper",                   (void *)darwin_toupper_rune,         DYLD_KIND_FUNC },
    { "_getpagesize",                 (void *)darwin_getpagesize,          DYLD_KIND_FUNC },
    { "_getpwuid",                    (void *)darwin_getpwuid,             DYLD_KIND_FUNC },
    { "_getpwnam",                    (void *)darwin_getpwnam,             DYLD_KIND_FUNC },
    { "_getpwuid_r",                  (void *)darwin_getpwuid_r,           DYLD_KIND_FUNC },

    /* Pthreads */
    { "_pthread_create",              (void *)darwin_pthread_create,       DYLD_KIND_FUNC },
    { "_pthread_join",                (void *)darwin_pthread_join,         DYLD_KIND_FUNC },
    { "_pthread_detach",              (void *)darwin_pthread_detach,       DYLD_KIND_FUNC },
    { "_pthread_self",                (void *)darwin_pthread_self,         DYLD_KIND_FUNC },
    { "_pthread_equal",               (void *)darwin_pthread_equal,        DYLD_KIND_FUNC },
    { "_pthread_mutex_init",          (void *)darwin_pthread_mutex_init,   DYLD_KIND_FUNC },
    { "_pthread_mutex_destroy",       (void *)darwin_pthread_mutex_destroy,DYLD_KIND_FUNC },
    { "_pthread_mutex_lock",          (void *)darwin_pthread_mutex_lock,   DYLD_KIND_FUNC },
    { "_pthread_mutex_trylock",       (void *)darwin_pthread_mutex_trylock,DYLD_KIND_FUNC },
    { "_pthread_mutex_unlock",        (void *)darwin_pthread_mutex_unlock, DYLD_KIND_FUNC },
    { "_pthread_mutexattr_init",      (void *)darwin_pthread_mutexattr_init, DYLD_KIND_FUNC },
    { "_pthread_mutexattr_destroy",   (void *)darwin_pthread_mutexattr_destroy, DYLD_KIND_FUNC },
    { "_pthread_mutexattr_settype",   (void *)darwin_pthread_mutexattr_settype, DYLD_KIND_FUNC },
    { "_pthread_rwlock_init",         (void *)darwin_pthread_rwlock_init,  DYLD_KIND_FUNC },
    { "_pthread_rwlock_destroy",      (void *)darwin_pthread_rwlock_destroy, DYLD_KIND_FUNC },
    { "_pthread_rwlock_rdlock",       (void *)darwin_pthread_rwlock_rdlock,DYLD_KIND_FUNC },
    { "_pthread_rwlock_wrlock",       (void *)darwin_pthread_rwlock_wrlock,DYLD_KIND_FUNC },
    { "_pthread_rwlock_unlock",       (void *)darwin_pthread_rwlock_unlock,DYLD_KIND_FUNC },
    { "_pthread_cond_init",           (void *)darwin_pthread_cond_init,    DYLD_KIND_FUNC },
    { "_pthread_cond_destroy",        (void *)darwin_pthread_cond_destroy, DYLD_KIND_FUNC },
    { "_pthread_cond_wait",           (void *)darwin_pthread_cond_wait,    DYLD_KIND_FUNC },
    { "_pthread_cond_signal",         (void *)darwin_pthread_cond_signal,  DYLD_KIND_FUNC },
    { "_pthread_cond_broadcast",      (void *)darwin_pthread_cond_broadcast, DYLD_KIND_FUNC },
    { "_pthread_once",                (void *)darwin_pthread_once,         DYLD_KIND_FUNC },
    { "_pthread_key_create",          (void *)darwin_pthread_key_create,   DYLD_KIND_FUNC },
    { "_pthread_key_delete",          (void *)darwin_pthread_key_delete,   DYLD_KIND_FUNC },
    { "_pthread_getspecific",         (void *)darwin_pthread_getspecific,  DYLD_KIND_FUNC },
    { "_pthread_setspecific",         (void *)darwin_pthread_setspecific,  DYLD_KIND_FUNC },

    /* Mach & dyld */
    { "_mach_task_self",              (void *)darwin_mach_task_self,       DYLD_KIND_FUNC },
    { "_mach_task_self_",             (void *)&darwin_mach_task_self_var,  DYLD_KIND_DATA },
    { "_mach_reply_port",             (void *)darwin_mach_reply_port,      DYLD_KIND_FUNC },
    { "_mach_absolute_time",          (void *)darwin_mach_absolute_time,   DYLD_KIND_FUNC },
    { "_mach_timebase_info",          (void *)darwin_mach_timebase_info,   DYLD_KIND_FUNC },
    { "_dlopen",                      (void *)darwin_dlopen,               DYLD_KIND_FUNC },
    { "_dlsym",                       (void *)darwin_dlsym,                DYLD_KIND_FUNC },
    { "_dlclose",                     (void *)darwin_dlclose,              DYLD_KIND_FUNC },

    /* libobjc.A.dylib + ARC */
    { "_sel_registerName",            (void *)cm_sel_registerName,         DYLD_KIND_FUNC },
    { "_sel_getName",                 (void *)cm_sel_getName,              DYLD_KIND_FUNC },
    { "_objc_getClass",               (void *)cm_objc_getClass,            DYLD_KIND_FUNC },
    { "_objc_lookUpClass",            (void *)cm_objc_lookUpClass,         DYLD_KIND_FUNC },
    { "_object_getClass",             (void *)cm_object_getClass,          DYLD_KIND_FUNC },
    { "_class_getSuperclass",         (void *)cm_class_getSuperclass,      DYLD_KIND_FUNC },
    { "_class_getName",               (void *)cm_class_getName,            DYLD_KIND_FUNC },
    { "_objc_allocateClassPair",      (void *)cm_objc_allocateClassPair,   DYLD_KIND_FUNC },
    { "_objc_registerClassPair",      (void *)cm_objc_registerClassPair,   DYLD_KIND_FUNC },
    { "_class_addMethod",             (void *)cm_class_addMethod,          DYLD_KIND_FUNC },
    { "_class_copyPropertyList",      (void *)cm_class_copyPropertyList,   DYLD_KIND_FUNC },
    { "_property_getName",            (void *)cm_property_getName,         DYLD_KIND_FUNC },
    { "_property_getAttributes",      (void *)cm_property_getAttributes,   DYLD_KIND_FUNC },
    { "_objc_msgSend",                (void *)cm_objc_msgSend_sysv,        DYLD_KIND_OBJC_SEND },
    { "_objc_msgSend_stret",          (void *)cm_objc_msgSend_stret_sysv,  DYLD_KIND_OBJC_SEND },
    { "_objc_msgSend_fpret",          (void *)cm_objc_msgSend_sysv,        DYLD_KIND_OBJC_SEND },
    { "_objc_msgSendSuper2",          (void *)cm_objc_msgSendSuper2_sysv,  DYLD_KIND_OBJC_SEND },
    { "__objc_empty_cache",           (void *)&cm_objc_empty_cache[0],     DYLD_KIND_DATA },
    { "_objc_retain",                 (void *)cm_objc_retain,              DYLD_KIND_FUNC },
    { "_objc_release",                (void *)cm_objc_release,             DYLD_KIND_FUNC },
    { "_objc_autorelease",            (void *)cm_objc_autorelease,         DYLD_KIND_FUNC },
    { "_objc_storeStrong",            (void *)cm_objc_storeStrong,         DYLD_KIND_FUNC },
    { "_objc_retainAutoreleasedReturnValue", (void *)cm_objc_retainAutoreleasedReturnValue, DYLD_KIND_FUNC },
    { "_objc_autoreleaseReturnValue", (void *)cm_objc_autoreleaseReturnValue, DYLD_KIND_FUNC },
    { "_objc_claimAutoreleasedReturnValue",  (void *)cm_objc_retainAutoreleasedReturnValue, DYLD_KIND_FUNC },
    { "_objc_initWeak",               (void *)cm_objc_initWeak,            DYLD_KIND_FUNC },
    { "_objc_destroyWeak",            (void *)cm_objc_destroyWeak,         DYLD_KIND_FUNC },
    { "_objc_loadWeakRetained",       (void *)cm_objc_loadWeakRetained,    DYLD_KIND_FUNC },
    { "_objc_opt_new",                (void *)cm_objc_opt_new,             DYLD_KIND_FUNC },
    { "_objc_opt_class",              (void *)cm_objc_opt_class,           DYLD_KIND_FUNC },
    { "_objc_opt_self",               (void *)cm_objc_opt_self,            DYLD_KIND_FUNC },
    { "_objc_opt_respondsToSelector", (void *)cm_objc_opt_respondsToSelector, DYLD_KIND_FUNC },
    { "_objc_alloc",                  (void *)cm_objc_alloc,               DYLD_KIND_FUNC },
    { "_objc_alloc_init",             (void *)cm_objc_alloc_init,          DYLD_KIND_FUNC },
    { "_objc_allocWithZone",          (void *)cm_objc_alloc,               DYLD_KIND_FUNC },
    { "_objc_autoreleasePoolPush",    (void *)cm_objc_autoreleasePoolPush, DYLD_KIND_FUNC },
    { "_objc_autoreleasePoolPop",     (void *)cm_objc_autoreleasePoolPop,  DYLD_KIND_FUNC },
    { "___CFConstantStringClassReference", (void *)&cm_cf_constant_string_class[0], DYLD_KIND_DATA },

    /* CoreFoundation.framework */
    { "_kCFAllocatorDefault",         (void *)&cm_kCFAllocatorDefault,     DYLD_KIND_DATA },
    { "_kCFAllocatorNull",            (void *)&cm_kCFAllocatorNull,        DYLD_KIND_DATA },
    { "_kCFBooleanTrue",              (void *)&cm_kCFBooleanTrue,          DYLD_KIND_DATA },
    { "_kCFBooleanFalse",             (void *)&cm_kCFBooleanFalse,         DYLD_KIND_DATA },
    { "_kCFNull",                     (void *)&cm_kCFNull,                 DYLD_KIND_DATA },
    { "_kCFTypeDictionaryKeyCallBacks",   (void *)&cm_kCFTypeDictionaryKeyCallBacks[0], DYLD_KIND_DATA },
    { "_kCFTypeDictionaryValueCallBacks", (void *)&cm_kCFTypeDictionaryValueCallBacks[0], DYLD_KIND_DATA },
    { "_kCFRunLoopDefaultMode",       (void *)&cm_kCFRunLoopDefaultMode,   DYLD_KIND_DATA },
    { "_kCFRunLoopCommonModes",       (void *)&cm_kCFRunLoopCommonModes,   DYLD_KIND_DATA },
    { "_CFRetain",                    (void *)cm_CFRetain,                 DYLD_KIND_FUNC },
    { "_CFRelease",                   (void *)cm_CFRelease,                DYLD_KIND_FUNC },
    { "_CFGetRetainCount",            (void *)cm_CFGetRetainCount,         DYLD_KIND_FUNC },
    { "_CFGetTypeID",                 (void *)cm_CFGetTypeID,              DYLD_KIND_FUNC },
    { "_CFEqual",                     (void *)cm_CFEqual,                  DYLD_KIND_FUNC },
    { "_CFHash",                      (void *)cm_CFHash,                   DYLD_KIND_FUNC },
    { "_CFBooleanGetTypeID",          (void *)cm_CFBooleanGetTypeID,       DYLD_KIND_FUNC },
    { "_CFBooleanGetValue",           (void *)cm_CFBooleanGetValue,        DYLD_KIND_FUNC },
    { "_CFStringGetTypeID",           (void *)cm_CFStringGetTypeID,        DYLD_KIND_FUNC },
    { "_CFStringCreateWithCString",   (void *)cm_CFStringCreateWithCString,DYLD_KIND_FUNC },
    { "_CFStringCreateCopy",          (void *)cm_CFStringCreateCopy,       DYLD_KIND_FUNC },
    { "_CFStringGetLength",           (void *)cm_CFStringGetLength,        DYLD_KIND_FUNC },
    { "_CFStringGetCString",          (void *)cm_CFStringGetCString,       DYLD_KIND_FUNC },
    { "_CFStringGetCStringPtr",       (void *)cm_CFStringGetCStringPtr,    DYLD_KIND_FUNC },
    { "_CFStringCompare",             (void *)cm_CFStringCompare,          DYLD_KIND_FUNC },
    { "_CFNumberGetTypeID",           (void *)cm_CFNumberGetTypeID,        DYLD_KIND_FUNC },
    { "_CFNumberCreate",              (void *)cm_CFNumberCreate,           DYLD_KIND_FUNC },
    { "_CFNumberGetValue",            (void *)cm_CFNumberGetValue,         DYLD_KIND_FUNC },
    { "_CFDataGetTypeID",             (void *)cm_CFDataGetTypeID,          DYLD_KIND_FUNC },
    { "_CFDataCreate",                (void *)cm_CFDataCreate,             DYLD_KIND_FUNC },
    { "_CFDataGetBytePtr",            (void *)cm_CFDataGetBytePtr,         DYLD_KIND_FUNC },
    { "_CFDataGetLength",             (void *)cm_CFDataGetLength,          DYLD_KIND_FUNC },
    { "_CFArrayGetTypeID",            (void *)cm_CFArrayGetTypeID,         DYLD_KIND_FUNC },
    { "_CFArrayCreate",               (void *)cm_CFArrayCreate,            DYLD_KIND_FUNC },
    { "_CFArrayCreateMutable",        (void *)cm_CFArrayCreateMutable,     DYLD_KIND_FUNC },
    { "_CFArrayGetCount",             (void *)cm_CFArrayGetCount,          DYLD_KIND_FUNC },
    { "_CFArrayGetValueAtIndex",      (void *)cm_CFArrayGetValueAtIndex,   DYLD_KIND_FUNC },
    { "_CFArrayAppendValue",          (void *)cm_CFArrayAppendValue,       DYLD_KIND_FUNC },
    { "_CFArrayRemoveValueAtIndex",   (void *)cm_CFArrayRemoveValueAtIndex,DYLD_KIND_FUNC },
    { "_CFDictionaryGetTypeID",       (void *)cm_CFDictionaryGetTypeID,    DYLD_KIND_FUNC },
    { "_CFDictionaryCreate",          (void *)cm_CFDictionaryCreate,       DYLD_KIND_FUNC },
    { "_CFDictionaryCreateMutable",   (void *)cm_CFDictionaryCreateMutable,DYLD_KIND_FUNC },
    { "_CFDictionaryGetCount",        (void *)cm_CFDictionaryGetCount,     DYLD_KIND_FUNC },
    { "_CFDictionaryGetValue",        (void *)cm_CFDictionaryGetValue,     DYLD_KIND_FUNC },
    { "_CFDictionaryContainsKey",     (void *)cm_CFDictionaryContainsKey,  DYLD_KIND_FUNC },
    { "_CFDictionarySetValue",        (void *)cm_CFDictionarySetValue,     DYLD_KIND_FUNC },
    { "_CFDictionaryRemoveValue",     (void *)cm_CFDictionaryRemoveValue,  DYLD_KIND_FUNC },
    { "_CFURLCreateWithFileSystemPath", (void *)cm_CFURLCreateWithFileSystemPath, DYLD_KIND_FUNC },
    { "_CFURLGetFileSystemRepresentation", (void *)cm_CFURLGetFileSystemRepresentation, DYLD_KIND_FUNC },
    { "_CFBundleGetMainBundle",       (void *)cm_CFBundleGetMainBundle,    DYLD_KIND_FUNC },
    { "_CFBundleCopyBundleURL",       (void *)cm_CFBundleCopyBundleURL,    DYLD_KIND_FUNC },
    { "_CFBundleGetInfoDictionary",   (void *)cm_CFBundleGetInfoDictionary,DYLD_KIND_FUNC },
    { "_CFPreferencesCopyAppValue",   (void *)cm_CFPreferencesCopyAppValue,DYLD_KIND_FUNC },
    { "_CFPreferencesSetAppValue",    (void *)cm_CFPreferencesSetAppValue, DYLD_KIND_FUNC },
    { "_CFPreferencesAppSynchronize", (void *)cm_CFPreferencesAppSynchronize, DYLD_KIND_FUNC },
    { "_CFAbsoluteTimeGetCurrent",    (void *)cm_CFAbsoluteTimeGetCurrent, DYLD_KIND_FUNC },
    { "_CFRunLoopGetMain",            (void *)cm_CFRunLoopGetMain,         DYLD_KIND_FUNC },
    { "_CFRunLoopGetCurrent",         (void *)cm_CFRunLoopGetCurrent,      DYLD_KIND_FUNC },
    { "_CFRunLoopRun",                (void *)cm_CFRunLoopRun,             DYLD_KIND_FUNC },
    { "_CFRunLoopRunInMode",          (void *)cm_CFRunLoopRunInMode,       DYLD_KIND_FUNC },
    { "_CFRunLoopStop",               (void *)cm_CFRunLoopStop,            DYLD_KIND_FUNC },
    { "_CFRunLoopAddSource",          (void *)cm_CFRunLoopAddSource,       DYLD_KIND_FUNC },
    { "_CFRunLoopRemoveSource",       (void *)cm_CFRunLoopRemoveSource,    DYLD_KIND_FUNC },
    { "_CFRunLoopAddTimer",           (void *)cm_CFRunLoopAddTimer,        DYLD_KIND_FUNC },
    { "_CFRunLoopRemoveTimer",        (void *)cm_CFRunLoopRemoveTimer,     DYLD_KIND_FUNC },
    { "_CFRunLoopTimerCreate",        (void *)cm_CFRunLoopTimerCreate,     DYLD_KIND_FUNC },
    { "_CFRunLoopTimerInvalidate",    (void *)cm_CFRunLoopTimerInvalidate, DYLD_KIND_FUNC },

    /* Foundation & libdispatch (GCD) */
    { "_NSLog",                       (void *)cm_NSLog,                    DYLD_KIND_FUNC },
    { "__dispatch_main_q",            (void *)&cm_dispatch_main_q[0],      DYLD_KIND_DATA },
    { "_dispatch_get_main_queue",     (void *)cm_dispatch_get_main_queue,  DYLD_KIND_FUNC },
    { "_dispatch_get_global_queue",   (void *)cm_dispatch_get_global_queue,DYLD_KIND_FUNC },
    { "_dispatch_queue_create",       (void *)cm_dispatch_queue_create,    DYLD_KIND_FUNC },
    { "_dispatch_sync_f",             (void *)cm_dispatch_sync_f,          DYLD_KIND_FUNC },
    { "_dispatch_async_f",            (void *)cm_dispatch_async_f,         DYLD_KIND_FUNC },
    { "_dispatch_once_f",             (void *)cm_dispatch_once_f,          DYLD_KIND_FUNC },
    { "_dispatch_time",               (void *)cm_dispatch_time,            DYLD_KIND_FUNC },
    { "_dispatch_after_f",            (void *)cm_dispatch_after_f,         DYLD_KIND_FUNC },
    { "_dispatch_semaphore_create",   (void *)cm_dispatch_semaphore_create,DYLD_KIND_FUNC },
    { "_dispatch_semaphore_wait",     (void *)cm_dispatch_semaphore_wait,  DYLD_KIND_FUNC },
    { "_dispatch_semaphore_signal",   (void *)cm_dispatch_semaphore_signal,DYLD_KIND_FUNC },
    { "_dispatch_retain",             (void *)cm_dispatch_retain,          DYLD_KIND_FUNC },
    { "_dispatch_release",            (void *)cm_dispatch_release,         DYLD_KIND_FUNC },

    /* CoreGraphics */
    { "_CGRectZero",                  (void *)&cm_CGRectZero,              DYLD_KIND_DATA },
    { "_CGPointZero",                 (void *)&cm_CGPointZero,             DYLD_KIND_DATA },
    { "_CGSizeZero",                  (void *)&cm_CGSizeZero,              DYLD_KIND_DATA },
    { "_CGContextSetRGBFillColor",    (void *)cm_CGContextSetRGBFillColor_apple, DYLD_KIND_PTR_FP4 },
    { "_CGContextSetRGBStrokeColor",  (void *)cm_CGContextSetRGBStrokeColor_apple, DYLD_KIND_PTR_FP4 },
    { "_CGContextFillRect",           (void *)cm_CGContextFillRect_apple,  DYLD_KIND_CGRECT_1_SRET },
    { "_CGContextStrokeRect",         (void *)cm_CGContextStrokeRect_apple,DYLD_KIND_CGRECT_1_SRET },
    { "_CGContextFillRoundedRect",    (void *)cm_CGContextFillRoundedRect, DYLD_KIND_FUNC },
    { "_CGContextStrokeRoundedRect",  (void *)cm_CGContextStrokeRoundedRect, DYLD_KIND_FUNC },
    { "_CGContextFillCircle",         (void *)cm_CGContextFillCircle,      DYLD_KIND_FUNC },
    { "_CGContextDrawLine",           (void *)cm_CGContextDrawLine,        DYLD_KIND_FUNC },
    { "_CGContextDrawText",           (void *)cm_CGContextDrawText,        DYLD_KIND_FUNC },
    { "_CGContextDrawTextScaled",     (void *)cm_CGContextDrawTextScaled,  DYLD_KIND_FUNC },
    { "_CGColorSpaceCreateDeviceRGB", (void *)cm_CGColorSpaceCreateDeviceRGB, DYLD_KIND_FUNC },
    { "_CGColorSpaceCreateSRGB",      (void *)cm_CGColorSpaceCreateSRGB,   DYLD_KIND_FUNC },
    { "_CGColorSpaceRelease",         (void *)cm_CGColorSpaceRelease,      DYLD_KIND_FUNC },
    { "_CGBitmapContextCreate",       (void *)cm_CGBitmapContextCreate,    DYLD_KIND_FUNC },
    { "_CGBitmapContextGetData",      (void *)cm_CGBitmapContextGetData,   DYLD_KIND_FUNC },
    { "_CGBitmapContextGetWidth",     (void *)cm_CGBitmapContextGetWidth,  DYLD_KIND_FUNC },
    { "_CGBitmapContextGetHeight",    (void *)cm_CGBitmapContextGetHeight, DYLD_KIND_FUNC },
    { "_CGBitmapContextGetBytesPerRow",(void *)cm_CGBitmapContextGetBytesPerRow, DYLD_KIND_FUNC },
    { "_CGBitmapContextCreateImage",  (void *)cm_CGBitmapContextCreateImage, DYLD_KIND_FUNC },
    { "_CGContextRelease",            (void *)cm_CGContextRelease,         DYLD_KIND_FUNC },
    { "_CGContextSaveGState",         (void *)appkit_gfx_save_gstate,      DYLD_KIND_FUNC },
    { "_CGContextRestoreGState",      (void *)appkit_gfx_restore_gstate,   DYLD_KIND_FUNC },
    { "_CGContextSetAlpha",           (void *)cm_CGContextSetAlpha,        DYLD_KIND_PTR_FP4 },
    { "_CGContextSetLineWidth",       (void *)cm_CGContextSetLineWidth,    DYLD_KIND_PTR_FP4 },
    { "_CGImageGetWidth",             (void *)cm_CGImageGetWidth,          DYLD_KIND_FUNC },
    { "_CGImageGetHeight",            (void *)cm_CGImageGetHeight,         DYLD_KIND_FUNC },
    { "_CGImageGetBytesPerRow",       (void *)cm_CGImageGetBytesPerRow,    DYLD_KIND_FUNC },
    { "_CGImageRelease",              (void *)cm_CGImageRelease,           DYLD_KIND_FUNC },
    { "_CGPathCreateMutable",         (void *)cm_CGPathCreateMutable,      DYLD_KIND_FUNC },
    { "_CGPathCreateWithRect",        (void *)cm_CGPathCreateWithRect,     DYLD_KIND_FUNC },
    { "_CGPathCreateWithRoundedRect", (void *)cm_CGPathCreateWithRoundedRect, DYLD_KIND_FUNC },
    { "_CGPathMoveToPoint",           (void *)cm_CGPathMoveToPoint,        DYLD_KIND_FUNC },
    { "_CGPathAddLineToPoint",        (void *)cm_CGPathAddLineToPoint,     DYLD_KIND_FUNC },
    { "_CGPathCloseSubpath",          (void *)cm_CGPathCloseSubpath,       DYLD_KIND_FUNC },
    { "_CGPathRelease",               (void *)cm_CGPathRelease,            DYLD_KIND_FUNC },
    { "_CGRectContainsPoint",         (void *)cm_CGRectContainsPoint,      DYLD_KIND_FUNC },
    { "_CGRectIntersectsRect",        (void *)cm_CGRectIntersectsRect,     DYLD_KIND_CGRECT_2_INT },
    { "_CGRectEqualToRect",           (void *)cm_CGRectEqualToRect,        DYLD_KIND_CGRECT_2_INT },
    { "_CGMainDisplayID",             (void *)cm_CGMainDisplayID,          DYLD_KIND_FUNC },
    { "_CGDisplayPixelsWide",         (void *)cm_CGDisplayPixelsWide,      DYLD_KIND_FUNC },
    { "_CGDisplayPixelsHigh",         (void *)cm_CGDisplayPixelsHigh,      DYLD_KIND_FUNC },

    /* QuartzCore.framework */
    { "_CACurrentMediaTime",          (void *)cm_CACurrentMediaTime,       DYLD_KIND_FUNC },
    { "_CATransform3DIdentity",       (void *)&cm_CATransform3DIdentity,   DYLD_KIND_DATA },
    { "_CATransform3DMakeTranslation",(void *)cm_CATransform3DMakeTranslation, DYLD_KIND_FUNC },
    { "_CATransform3DMakeScale",      (void *)cm_CATransform3DMakeScale,   DYLD_KIND_FUNC },

    /* AppKit.framework */
    { "_NSApplicationMain",           (void *)cm_NSApplicationMain,        DYLD_KIND_FUNC },
    { "_NSRectFill",                  (void *)cm_NSRectFill,               DYLD_KIND_CGRECT_1 },
    { "_NSWindow_Create",             (void *)cm_NSWindow_Create,          DYLD_KIND_FUNC },
    { "_NSWindow_SetTitle",           (void *)cm_NSWindow_SetTitle,        DYLD_KIND_FUNC },
    { "_NSWindow_Resize",             (void *)cm_NSWindow_Resize,          DYLD_KIND_FUNC },
    { "_NSWindow_Show",               (void *)cm_NSWindow_Show,            DYLD_KIND_FUNC },
    { "_NSWindow_GetCGContext",       (void *)cm_NSWindow_GetCGContext,    DYLD_KIND_FUNC },
    { "_NSWindow_Flush",              (void *)cm_NSWindow_Flush,           DYLD_KIND_FUNC },
    { "_NSWindow_FlushRect",          (void *)cm_NSWindow_FlushRect,       DYLD_KIND_FUNC },
    { "_NSWindow_Close",              (void *)cm_NSWindow_Close,           DYLD_KIND_FUNC },
    { "_NSApp_PollEvent",             (void *)cm_NSApp_PollEvent,          DYLD_KIND_FUNC },
    { "_NSApp_RunLoopOnce",           (void *)cm_NSApp_RunLoopOnce,        DYLD_KIND_FUNC },
    { "_NSApp_IsHeadless",            (void *)cm_NSApp_IsHeadless,         DYLD_KIND_FUNC },

    /* dlerror */
    { "_dlerror",                     (void *)darwin_dlerror,              DYLD_KIND_FUNC },

    /* Objective-C Blocks & Block-based GCD */
    { "__NSConcreteStackBlock",       (void *)&cm_ns_concrete_stack_block[0],  DYLD_KIND_DATA },
    { "__NSConcreteGlobalBlock",      (void *)&cm_ns_concrete_global_block[0], DYLD_KIND_DATA },
    { "__NSConcreteMallocBlock",      (void *)&cm_ns_concrete_malloc_block[0], DYLD_KIND_DATA },
    { "__Block_copy",                 (void *)cm_Block_copy,               DYLD_KIND_FUNC },
    { "__Block_release",              (void *)cm_Block_release,            DYLD_KIND_FUNC },
    { "__Block_object_assign",        (void *)cm_Block_object_assign,      DYLD_KIND_FUNC },
    { "__Block_object_dispose",       (void *)cm_Block_object_dispose,     DYLD_KIND_FUNC },
    { "_dispatch_sync",               (void *)cm_dispatch_sync,            DYLD_KIND_FUNC },
    { "_dispatch_async",              (void *)cm_dispatch_async,           DYLD_KIND_FUNC },
    { "_dispatch_once",               (void *)cm_dispatch_once,            DYLD_KIND_FUNC },
    { "_dispatch_after",              (void *)cm_dispatch_after,           DYLD_KIND_FUNC },
    { "_dispatch_apply",              (void *)cm_dispatch_apply,           DYLD_KIND_FUNC },
    { "_dispatch_group_create",       (void *)cm_dispatch_group_create,    DYLD_KIND_FUNC },
    { "_dispatch_group_enter",        (void *)cm_dispatch_group_enter,     DYLD_KIND_FUNC },
    { "_dispatch_group_leave",        (void *)cm_dispatch_group_leave,     DYLD_KIND_FUNC },
    { "_dispatch_group_async",        (void *)cm_dispatch_group_async,     DYLD_KIND_FUNC },
    { "_dispatch_group_wait",         (void *)cm_dispatch_group_wait,      DYLD_KIND_FUNC },
    { "_dispatch_group_notify",       (void *)cm_dispatch_group_notify,    DYLD_KIND_FUNC },

    /* Itanium C++ / libc++.1.dylib / libc++abi.dylib / ObjC exceptions & @synchronized */
    { "__Znwm",                       (void *)cm_cxx_new,                  DYLD_KIND_FUNC },
    { "__Znam",                       (void *)cm_cxx_new,                  DYLD_KIND_FUNC },
    { "__ZnwmRKSt9nothrow_t",         (void *)cm_cxx_new_nothrow,          DYLD_KIND_FUNC },
    { "__ZnamRKSt9nothrow_t",         (void *)cm_cxx_new_nothrow,          DYLD_KIND_FUNC },
    { "__ZdlPv",                      (void *)cm_cxx_delete,               DYLD_KIND_FUNC },
    { "__ZdaPv",                      (void *)cm_cxx_delete,               DYLD_KIND_FUNC },
    { "__ZdlPvm",                     (void *)cm_cxx_delete_sized,         DYLD_KIND_FUNC },
    { "__ZdaPvm",                     (void *)cm_cxx_delete_sized,         DYLD_KIND_FUNC },
    { "___cxa_guard_acquire",         (void *)cm_cxa_guard_acquire,        DYLD_KIND_FUNC },
    { "___cxa_guard_release",         (void *)cm_cxa_guard_release,        DYLD_KIND_FUNC },
    { "___cxa_guard_abort",           (void *)cm_cxa_guard_abort,          DYLD_KIND_FUNC },
    { "___cxa_atexit",                (void *)cm_cxa_atexit,               DYLD_KIND_FUNC },
    { "___cxa_finalize",              (void *)cm_cxa_finalize,             DYLD_KIND_FUNC },
    { "___cxa_pure_virtual",          (void *)cm_cxa_pure_virtual,         DYLD_KIND_FUNC },
    { "___cxa_deleted_virtual",       (void *)cm_cxa_pure_virtual,         DYLD_KIND_FUNC },
    { "___cxa_allocate_exception",    (void *)cm_cxa_allocate_exception,   DYLD_KIND_FUNC },
    { "___cxa_free_exception",        (void *)cm_cxa_free_exception,       DYLD_KIND_FUNC },
    { "___cxa_throw",                 (void *)cm_cxa_throw,                DYLD_KIND_FUNC },
    { "___cxa_begin_catch",           (void *)cm_cxa_begin_catch,          DYLD_KIND_FUNC },
    { "___cxa_end_catch",             (void *)cm_cxa_end_catch,            DYLD_KIND_FUNC },
    { "__Unwind_Resume",              (void *)cm_unwind_resume,            DYLD_KIND_FUNC },
    { "___gxx_personality_v0",        (void *)cm_gxx_personality_v0,       DYLD_KIND_FUNC },
    { "___objc_personality_v0",       (void *)cm_gxx_personality_v0,       DYLD_KIND_FUNC },
    { "__ZSt9terminatev",             (void *)cm_std_terminate,            DYLD_KIND_FUNC },
    { "__ZSt7nothrow",                (void *)&cm_cxx_std_nothrow_obj[0],  DYLD_KIND_DATA },
    { "__ZTVN10__cxxabiv117__class_type_infoE",    (void *)&cm_cxx_vtable_class_type_info[0],     DYLD_KIND_DATA },
    { "__ZTVN10__cxxabiv120__si_class_type_infoE", (void *)&cm_cxx_vtable_si_class_type_info[0],  DYLD_KIND_DATA },
    { "__ZTVN10__cxxabiv121__vmi_class_type_infoE",(void *)&cm_cxx_vtable_vmi_class_type_info[0], DYLD_KIND_DATA },
    { "__ZNSt3__15mutex4lockEv",      (void *)cm_libcxx_mutex_lock,        DYLD_KIND_FUNC },
    { "__ZNSt3__15mutex6unlockEv",    (void *)cm_libcxx_mutex_unlock,      DYLD_KIND_FUNC },
    { "__ZNSt3__15mutexD1Ev",         (void *)cm_libcxx_mutex_dtor,        DYLD_KIND_FUNC },
    { "__ZNSt3__16chrono12steady_clock3nowEv", (void *)cm_libcxx_steady_clock_now, DYLD_KIND_FUNC },
    { "__ZNSt3__112__next_primeEm",   (void *)cm_libcxx_next_prime,        DYLD_KIND_FUNC },
    { "_objc_sync_enter",             (void *)cm_objc_sync_enter,          DYLD_KIND_FUNC },
    { "_objc_sync_exit",              (void *)cm_objc_sync_exit,           DYLD_KIND_FUNC },
    { "_objc_exception_throw",        (void *)cm_objc_exception_throw,     DYLD_KIND_FUNC },
    { "_objc_begin_catch",            (void *)cm_objc_begin_catch,         DYLD_KIND_FUNC },
    { "_objc_end_catch",              (void *)cm_objc_end_catch,           DYLD_KIND_FUNC },

    /* CoreText.framework */
    { "_CTFontCreateWithName",        (void *)cm_CTFontCreateWithName,     DYLD_KIND_FUNC },
    { "_CTFontGetSize",               (void *)cm_CTFontGetSize,            DYLD_KIND_FUNC },
    { "_CTLineCreateWithAttributedString", (void *)cm_CTLineCreateWithAttributedString, DYLD_KIND_FUNC },
    { "_CTLineDraw",                  (void *)cm_CTLineDraw,               DYLD_KIND_FUNC },
    { "_CTLineGetTypographicBounds",  (void *)cm_CTLineGetTypographicBounds, DYLD_KIND_FUNC },

    /* ImageIO.framework */
    { "_CGImageSourceCreateWithData", (void *)cm_CGImageSourceCreateWithData, DYLD_KIND_FUNC },
    { "_CGImageSourceCreateWithURL",  (void *)cm_CGImageSourceCreateWithURL,  DYLD_KIND_FUNC },
    { "_CGImageSourceGetCount",       (void *)cm_CGImageSourceGetCount,       DYLD_KIND_FUNC },
    { "_CGImageSourceCreateImageAtIndex", (void *)cm_CGImageSourceCreateImageAtIndex, DYLD_KIND_FUNC },

    /* Metal.framework */
    { "_MTLCreateSystemDefaultDevice",(void *)cm_MTLCreateSystemDefaultDevice, DYLD_KIND_FUNC },
    { "_MTLCopyAllDevices",           (void *)cm_MTLCopyAllDevices,        DYLD_KIND_FUNC },

    /* OpenGL.framework */
    { "_glViewport",                  (void *)cm_glViewport,               DYLD_KIND_FUNC },
    { "_glClearColor",                (void *)cm_glClearColor,             DYLD_KIND_FUNC },
    { "_glClear",                     (void *)cm_glClear,                  DYLD_KIND_FUNC },
    { "_glMatrixMode",                (void *)cm_glMatrixMode,             DYLD_KIND_FUNC },
    { "_glLoadIdentity",              (void *)cm_glLoadIdentity,           DYLD_KIND_FUNC },
    { "_glTranslatef",                (void *)cm_glTranslatef,             DYLD_KIND_FUNC },
    { "_glScalef",                    (void *)cm_glScalef,                 DYLD_KIND_FUNC },
    { "_glRotatef",                   (void *)cm_glRotatef,                DYLD_KIND_FUNC },
    { "_glColor3f",                   (void *)cm_glColor3f,                DYLD_KIND_FUNC },
    { "_glColor4f",                   (void *)cm_glColor4f,                DYLD_KIND_FUNC },
    { "_glBegin",                     (void *)cm_glBegin,                  DYLD_KIND_FUNC },
    { "_glVertex2f",                  (void *)cm_glVertex2f,               DYLD_KIND_FUNC },
    { "_glVertex3f",                  (void *)cm_glVertex3f,               DYLD_KIND_FUNC },
    { "_glEnd",                       (void *)cm_glEnd,                    DYLD_KIND_FUNC },
    { "_glFlush",                     (void *)cm_glFlush,                  DYLD_KIND_FUNC },
    { "_glFinish",                    (void *)cm_glFlush,                  DYLD_KIND_FUNC },
    { "_glGetString",                 (void *)cm_glGetString,              DYLD_KIND_FUNC },
};

#if defined(_M_AMD64) || defined(_M_X64) || defined(__x86_64__)
#define DYLD_TRAMP_HT_SIZE 32768u
static cm_u32 g_tramp_ht[DYLD_TRAMP_HT_SIZE]; /* stores cache_index + 1, 0 = empty */

static cm_u32 dyld_fnv1a(const char *s) {
    cm_u32 h = 2166136261u;
    while (*s) {
        h ^= (cm_u8)(*s++);
        h *= 16777619u;
    }
    return h;
}
#endif

cm_i32 dyld_init(dyld_state_t *ds, coxnu_alloc_exec_fn alloc_exec,
                 coxnu_free_exec_fn free_exec, void *mem_ctx) {
    if (!ds || !alloc_exec || !free_exec) return CM_ERR_INVAL;
    memset(ds, 0, sizeof(*ds));
#if defined(_M_AMD64) || defined(_M_X64) || defined(__x86_64__)
    memset(g_tramp_ht, 0, sizeof(g_tramp_ht));
#endif
    ds->alloc_exec = alloc_exec;
    ds->free_exec = free_exec;
    ds->mem_ctx = mem_ctx;
    ds->trampoline_pool_size = CM_PAGE_SIZE * 512u; /* 2 MB = 16384 trampolines @ 128B */
    ds->trampoline_pool = (cm_u8 *)alloc_exec(mem_ctx, ds->trampoline_pool_size);
    if (!ds->trampoline_pool) return CM_ERR_NOMEM;

    libsystem_init_streams();
    objc_runtime_init();
    cf_runtime_init();
    foundation_register_objc_classes();
    nib_register_objc_classes();
    cxx_blocks_register_objc_classes();
    swift_register_objc_classes();
    swiftui_register_objc_classes();
    network_security_register_objc_classes();
    quartzcore_register_objc_classes();
    appkit_register_objc_classes();
    appkit_drawing_register_objc_classes();
    media_gpu_register_objc_classes();
    avfoundation_register_objc_classes();
    webkit_coredata_register_objc_classes();
    cocoa_extended_register_objc_classes();
    proapps_register_objc_classes();
    proapps_swift_cxx_init();
    return CM_OK;
}

void dyld_shutdown(dyld_state_t *ds) {
#if defined(_M_AMD64) || defined(_M_X64) || defined(__x86_64__)
    memset(g_tramp_ht, 0, sizeof(g_tramp_ht));
#endif
    if (ds && ds->trampoline_pool) {
        ds->free_exec(ds->mem_ctx, ds->trampoline_pool, ds->trampoline_pool_size);
        memset(ds, 0, sizeof(*ds));
    }
}

#if defined(_M_AMD64) || defined(_M_X64) || defined(__x86_64__)
static void *emit_sysv_trampoline(dyld_state_t *ds, const char *name, void *win64_target, int kind) {
    cm_u32 slot = dyld_fnv1a(name) & (DYLD_TRAMP_HT_SIZE - 1u);
    while (g_tramp_ht[slot] != 0) {
        cm_u32 idx = g_tramp_ht[slot] - 1u;
        if (idx < ds->cache_count && strcmp(ds->cache[idx].name, name) == 0) {
            return ds->cache[idx].trampoline;
        }
        slot = (slot + 1u) & (DYLD_TRAMP_HT_SIZE - 1u);
    }

    const cm_usize stub_size = 128;
    if (ds->trampoline_used + stub_size > ds->trampoline_pool_size) return NULL;
    cm_u8 *p = ds->trampoline_pool + ds->trampoline_used;
    ds->trampoline_used += stub_size;

    cm_u64 addr = (cm_u64)(cm_usize)win64_target;
    cm_usize o = 0;

    if (kind == DYLD_KIND_OBJC_SEND) {
        /* lea r10, [rsp+8]          (SysV caller stack args, e.g. 32B NSRect) */
        p[o++] = 0x4C; p[o++] = 0x8D; p[o++] = 0x54; p[o++] = 0x24; p[o++] = 0x08;
        /* sub rsp, 0x88             (136B -> 16B aligned; extra at [rsp+0x30..0x77]) */
        p[o++] = 0x48; p[o++] = 0x81; p[o++] = 0xEC; p[o++] = 0x88; p[o++] = 0x00; p[o++] = 0x00; p[o++] = 0x00;
        /* movsd [rsp+0x30..0x48], xmm0..xmm3 */
        p[o++] = 0xF2; p[o++] = 0x0F; p[o++] = 0x11; p[o++] = 0x44; p[o++] = 0x24; p[o++] = 0x30;
        p[o++] = 0xF2; p[o++] = 0x0F; p[o++] = 0x11; p[o++] = 0x4C; p[o++] = 0x24; p[o++] = 0x38;
        p[o++] = 0xF2; p[o++] = 0x0F; p[o++] = 0x11; p[o++] = 0x54; p[o++] = 0x24; p[o++] = 0x40;
        p[o++] = 0xF2; p[o++] = 0x0F; p[o++] = 0x11; p[o++] = 0x5C; p[o++] = 0x24; p[o++] = 0x48;
        /* mov [rsp+0x50], r10       (extra.stack_args) */
        p[o++] = 0x4C; p[o++] = 0x89; p[o++] = 0x54; p[o++] = 0x24; p[o++] = 0x50;
        /* mov [rsp+0x70], r9        (extra.in_r9 = SysV 6th int arg) */
        p[o++] = 0x4C; p[o++] = 0x89; p[o++] = 0x4C; p[o++] = 0x24; p[o++] = 0x70;
        /* lea r11, [rsp+0x30]       (&extra) */
        p[o++] = 0x4C; p[o++] = 0x8D; p[o++] = 0x5C; p[o++] = 0x24; p[o++] = 0x30;
        /* mov [rsp+0x20], r8        (Win64 arg5 = SysV r8 = a2) */
        p[o++] = 0x4C; p[o++] = 0x89; p[o++] = 0x44; p[o++] = 0x24; p[o++] = 0x20;
        /* mov [rsp+0x28], r11       (Win64 arg6 = &extra) */
        p[o++] = 0x4C; p[o++] = 0x89; p[o++] = 0x5C; p[o++] = 0x24; p[o++] = 0x28;
        /* mov r9, rcx; mov r8, rdx; mov rdx, rsi; mov rcx, rdi */
        p[o++] = 0x49; p[o++] = 0x89; p[o++] = 0xC9;
        p[o++] = 0x49; p[o++] = 0x89; p[o++] = 0xD0;
        p[o++] = 0x48; p[o++] = 0x89; p[o++] = 0xF2;
        p[o++] = 0x48; p[o++] = 0x89; p[o++] = 0xF9;
        /* movabs rax, addr; call rax */
        p[o++] = 0x48; p[o++] = 0xB8;
        memcpy(p + o, &addr, 8); o += 8;
        p[o++] = 0xFF; p[o++] = 0xD0;
        /* movsd xmm0, [rsp+0x58]; movsd xmm1, [rsp+0x60]; mov rdx, [rsp+0x68] */
        p[o++] = 0xF2; p[o++] = 0x0F; p[o++] = 0x10; p[o++] = 0x44; p[o++] = 0x24; p[o++] = 0x58;
        p[o++] = 0xF2; p[o++] = 0x0F; p[o++] = 0x10; p[o++] = 0x4C; p[o++] = 0x24; p[o++] = 0x60;
        p[o++] = 0x48; p[o++] = 0x8B; p[o++] = 0x54; p[o++] = 0x24; p[o++] = 0x68;
        /* add rsp, 0x88; ret */
        p[o++] = 0x48; p[o++] = 0x81; p[o++] = 0xC4; p[o++] = 0x88; p[o++] = 0x00; p[o++] = 0x00; p[o++] = 0x00;
        p[o++] = 0xC3;
    } else if (kind == DYLD_KIND_SNPRINTF) {
        /* lea r10, [rsp+8]          (SysV caller stack args a3, a4, a5, ...) */
        p[o++] = 0x4C; p[o++] = 0x8D; p[o++] = 0x54; p[o++] = 0x24; p[o++] = 0x08;
        /* sub rsp, 72 (0x48: 32 shadow + 32 stack args + 8 align + 8 ret = 80 mod 16 == 0) */
        p[o++] = 0x48; p[o++] = 0x83; p[o++] = 0xEC; p[o++] = 0x48;
        /* mov [rsp+0x20], r8 (int_a1); mov [rsp+0x28], r9 (int_a2); mov [rsp+0x30], r10 (stack_args); movsd [rsp+0x38], xmm0 (fp0) */
        p[o++] = 0x4C; p[o++] = 0x89; p[o++] = 0x44; p[o++] = 0x24; p[o++] = 0x20;
        p[o++] = 0x4C; p[o++] = 0x89; p[o++] = 0x4C; p[o++] = 0x24; p[o++] = 0x28;
        p[o++] = 0x4C; p[o++] = 0x89; p[o++] = 0x54; p[o++] = 0x24; p[o++] = 0x30;
        p[o++] = 0xF2; p[o++] = 0x0F; p[o++] = 0x11; p[o++] = 0x44; p[o++] = 0x24; p[o++] = 0x38;
        /* mov r9, rcx; mov r8, rdx; mov rdx, rsi; mov rcx, rdi */
        p[o++] = 0x49; p[o++] = 0x89; p[o++] = 0xC9;
        p[o++] = 0x49; p[o++] = 0x89; p[o++] = 0xD0;
        p[o++] = 0x48; p[o++] = 0x89; p[o++] = 0xF2;
        p[o++] = 0x48; p[o++] = 0x89; p[o++] = 0xF9;
        /* movabs rax, addr; call rax; add rsp, 72; ret */
        p[o++] = 0x48; p[o++] = 0xB8;
        memcpy(p + o, &addr, 8); o += 8;
        p[o++] = 0xFF; p[o++] = 0xD0;
        p[o++] = 0x48; p[o++] = 0x83; p[o++] = 0xC4; p[o++] = 0x48;
        p[o++] = 0xC3;
    } else if (kind == DYLD_KIND_CMTIME_1) {
        /* lea rcx, [rsp+8]; sub rsp, 0x28; movabs rax, addr; call rax; add rsp, 0x28; ret */
        p[o++] = 0x48; p[o++] = 0x8D; p[o++] = 0x4C; p[o++] = 0x24; p[o++] = 0x08;
        p[o++] = 0x48; p[o++] = 0x83; p[o++] = 0xEC; p[o++] = 0x28;
        p[o++] = 0x48; p[o++] = 0xB8;
        memcpy(p + o, &addr, 8); o += 8;
        p[o++] = 0xFF; p[o++] = 0xD0;
        p[o++] = 0x48; p[o++] = 0x83; p[o++] = 0xC4; p[o++] = 0x28;
        p[o++] = 0xC3;
    } else if (kind == DYLD_KIND_CMTIME_2_RET) {
        /* mov rcx, rdi; lea rdx, [rsp+8]; lea r8, [rsp+32]; sub rsp, 0x28; call; add rsp, 0x28; ret */
        p[o++] = 0x48; p[o++] = 0x89; p[o++] = 0xF9;
        p[o++] = 0x48; p[o++] = 0x8D; p[o++] = 0x54; p[o++] = 0x24; p[o++] = 0x08;
        p[o++] = 0x4C; p[o++] = 0x8D; p[o++] = 0x44; p[o++] = 0x24; p[o++] = 0x20;
        p[o++] = 0x48; p[o++] = 0x83; p[o++] = 0xEC; p[o++] = 0x28;
        p[o++] = 0x48; p[o++] = 0xB8;
        memcpy(p + o, &addr, 8); o += 8;
        p[o++] = 0xFF; p[o++] = 0xD0;
        p[o++] = 0x48; p[o++] = 0x83; p[o++] = 0xC4; p[o++] = 0x28;
        p[o++] = 0xC3;
    } else if (kind == DYLD_KIND_CMTIME_2_INT) {
        /* lea rcx, [rsp+8]; lea rdx, [rsp+32]; sub rsp, 0x28; call; add rsp, 0x28; ret */
        p[o++] = 0x48; p[o++] = 0x8D; p[o++] = 0x4C; p[o++] = 0x24; p[o++] = 0x08;
        p[o++] = 0x48; p[o++] = 0x8D; p[o++] = 0x54; p[o++] = 0x24; p[o++] = 0x20;
        p[o++] = 0x48; p[o++] = 0x83; p[o++] = 0xEC; p[o++] = 0x28;
        p[o++] = 0x48; p[o++] = 0xB8;
        memcpy(p + o, &addr, 8); o += 8;
        p[o++] = 0xFF; p[o++] = 0xD0;
        p[o++] = 0x48; p[o++] = 0x83; p[o++] = 0xC4; p[o++] = 0x28;
        p[o++] = 0xC3;
    } else if (kind == DYLD_KIND_CMTIME_SEC) {
        /* mov rcx, rdi; movapd xmm1, xmm0; mov r8, rsi; sub rsp, 0x28; call; add rsp, 0x28; ret */
        p[o++] = 0x48; p[o++] = 0x89; p[o++] = 0xF9;
        p[o++] = 0x66; p[o++] = 0x0F; p[o++] = 0x28; p[o++] = 0xC8;
        p[o++] = 0x49; p[o++] = 0x89; p[o++] = 0xF0;
        p[o++] = 0x48; p[o++] = 0x83; p[o++] = 0xEC; p[o++] = 0x28;
        p[o++] = 0x48; p[o++] = 0xB8;
        memcpy(p + o, &addr, 8); o += 8;
        p[o++] = 0xFF; p[o++] = 0xD0;
        p[o++] = 0x48; p[o++] = 0x83; p[o++] = 0xC4; p[o++] = 0x28;
        p[o++] = 0xC3;
    } else if (kind == DYLD_KIND_CGRECT_1) {
        /* lea rcx, [rsp+8]; mov rdx, rdi; sub rsp, 0x28; call; add rsp, 0x28; ret */
        p[o++] = 0x48; p[o++] = 0x8D; p[o++] = 0x4C; p[o++] = 0x24; p[o++] = 0x08;
        p[o++] = 0x48; p[o++] = 0x89; p[o++] = 0xFA;
        p[o++] = 0x48; p[o++] = 0x83; p[o++] = 0xEC; p[o++] = 0x28;
        p[o++] = 0x48; p[o++] = 0xB8;
        memcpy(p + o, &addr, 8); o += 8;
        p[o++] = 0xFF; p[o++] = 0xD0;
        p[o++] = 0x48; p[o++] = 0x83; p[o++] = 0xC4; p[o++] = 0x28;
        p[o++] = 0xC3;
    } else if (kind == DYLD_KIND_CGRECT_1_SRET) {
        /* mov rcx, rdi; lea rdx, [rsp+8]; movapd xmm2, xmm0; movapd xmm3, xmm1; sub rsp, 0x28; call; add rsp, 0x28; ret */
        p[o++] = 0x48; p[o++] = 0x89; p[o++] = 0xF9;
        p[o++] = 0x48; p[o++] = 0x8D; p[o++] = 0x54; p[o++] = 0x24; p[o++] = 0x08;
        p[o++] = 0x66; p[o++] = 0x0F; p[o++] = 0x28; p[o++] = 0xD0;
        p[o++] = 0x66; p[o++] = 0x0F; p[o++] = 0x28; p[o++] = 0xD9;
        p[o++] = 0x48; p[o++] = 0x83; p[o++] = 0xEC; p[o++] = 0x28;
        p[o++] = 0x48; p[o++] = 0xB8;
        memcpy(p + o, &addr, 8); o += 8;
        p[o++] = 0xFF; p[o++] = 0xD0;
        p[o++] = 0x48; p[o++] = 0x83; p[o++] = 0xC4; p[o++] = 0x28;
        p[o++] = 0xC3;
    } else if (kind == DYLD_KIND_CGRECT_2_RET) {
        /* mov rcx, rdi; lea rdx, [rsp+8]; lea r8, [rsp+40]; sub rsp, 0x28; call; add rsp, 0x28; ret */
        p[o++] = 0x48; p[o++] = 0x89; p[o++] = 0xF9;
        p[o++] = 0x48; p[o++] = 0x8D; p[o++] = 0x54; p[o++] = 0x24; p[o++] = 0x08;
        p[o++] = 0x4C; p[o++] = 0x8D; p[o++] = 0x44; p[o++] = 0x24; p[o++] = 0x28;
        p[o++] = 0x48; p[o++] = 0x83; p[o++] = 0xEC; p[o++] = 0x28;
        p[o++] = 0x48; p[o++] = 0xB8;
        memcpy(p + o, &addr, 8); o += 8;
        p[o++] = 0xFF; p[o++] = 0xD0;
        p[o++] = 0x48; p[o++] = 0x83; p[o++] = 0xC4; p[o++] = 0x28;
        p[o++] = 0xC3;
    } else if (kind == DYLD_KIND_CGRECT_2_INT) {
        /* lea rcx, [rsp+8]; lea rdx, [rsp+40]; sub rsp, 0x28; call; add rsp, 0x28; ret */
        p[o++] = 0x48; p[o++] = 0x8D; p[o++] = 0x4C; p[o++] = 0x24; p[o++] = 0x08;
        p[o++] = 0x48; p[o++] = 0x8D; p[o++] = 0x54; p[o++] = 0x24; p[o++] = 0x28;
        p[o++] = 0x48; p[o++] = 0x83; p[o++] = 0xEC; p[o++] = 0x28;
        p[o++] = 0x48; p[o++] = 0xB8;
        memcpy(p + o, &addr, 8); o += 8;
        p[o++] = 0xFF; p[o++] = 0xD0;
        p[o++] = 0x48; p[o++] = 0x83; p[o++] = 0xC4; p[o++] = 0x28;
        p[o++] = 0xC3;
    } else if (kind == DYLD_KIND_CGRECT_DIVIDE) {
        /* lea r10, [rsp+8]; sub rsp, 0x38; mov [rsp+0x20], rdx; movapd xmm3, xmm0; mov r8, rsi; mov rdx, rdi; mov rcx, r10; call; add rsp, 0x38; ret */
        p[o++] = 0x4C; p[o++] = 0x8D; p[o++] = 0x54; p[o++] = 0x24; p[o++] = 0x08;
        p[o++] = 0x48; p[o++] = 0x83; p[o++] = 0xEC; p[o++] = 0x38;
        p[o++] = 0x48; p[o++] = 0x89; p[o++] = 0x54; p[o++] = 0x24; p[o++] = 0x20;
        p[o++] = 0x66; p[o++] = 0x0F; p[o++] = 0x28; p[o++] = 0xD8;
        p[o++] = 0x49; p[o++] = 0x89; p[o++] = 0xF0;
        p[o++] = 0x48; p[o++] = 0x89; p[o++] = 0xFA;
        p[o++] = 0x4C; p[o++] = 0x89; p[o++] = 0xD1;
        p[o++] = 0x48; p[o++] = 0xB8;
        memcpy(p + o, &addr, 8); o += 8;
        p[o++] = 0xFF; p[o++] = 0xD0;
        p[o++] = 0x48; p[o++] = 0x83; p[o++] = 0xC4; p[o++] = 0x38;
        p[o++] = 0xC3;
    } else if (kind == DYLD_KIND_PTR_FP4) {
        /* sub rsp, 0x38; movsd [rsp+0x20], xmm3; movapd xmm3, xmm2; movapd xmm2, xmm1; movapd xmm1, xmm0; mov rcx, rdi; call; add rsp, 0x38; ret */
        p[o++] = 0x48; p[o++] = 0x83; p[o++] = 0xEC; p[o++] = 0x38;
        p[o++] = 0xF2; p[o++] = 0x0F; p[o++] = 0x11; p[o++] = 0x5C; p[o++] = 0x24; p[o++] = 0x20;
        p[o++] = 0x66; p[o++] = 0x0F; p[o++] = 0x28; p[o++] = 0xDA;
        p[o++] = 0x66; p[o++] = 0x0F; p[o++] = 0x28; p[o++] = 0xD1;
        p[o++] = 0x66; p[o++] = 0x0F; p[o++] = 0x28; p[o++] = 0xC8;
        p[o++] = 0x48; p[o++] = 0x89; p[o++] = 0xF9;
        p[o++] = 0x48; p[o++] = 0xB8;
        memcpy(p + o, &addr, 8); o += 8;
        p[o++] = 0xFF; p[o++] = 0xD0;
        p[o++] = 0x48; p[o++] = 0x83; p[o++] = 0xC4; p[o++] = 0x38;
        p[o++] = 0xC3;
    } else {
        /* sub rsp, 56 */
        p[o++] = 0x48; p[o++] = 0x83; p[o++] = 0xEC; p[o++] = 0x38;
        /* mov [rsp+0x20], r8; mov [rsp+0x28], r9 */
        p[o++] = 0x4C; p[o++] = 0x89; p[o++] = 0x44; p[o++] = 0x24; p[o++] = 0x20;
        p[o++] = 0x4C; p[o++] = 0x89; p[o++] = 0x4C; p[o++] = 0x24; p[o++] = 0x28;
        /* mov r9, rcx; mov r8, rdx; mov rdx, rsi; mov rcx, rdi */
        p[o++] = 0x49; p[o++] = 0x89; p[o++] = 0xC9;
        p[o++] = 0x49; p[o++] = 0x89; p[o++] = 0xD0;
        p[o++] = 0x48; p[o++] = 0x89; p[o++] = 0xF2;
        p[o++] = 0x48; p[o++] = 0x89; p[o++] = 0xF9;
        /* movabs rax, addr; call rax; xor edx, edx; add rsp, 56; ret */
        p[o++] = 0x48; p[o++] = 0xB8;
        memcpy(p + o, &addr, 8); o += 8;
        p[o++] = 0xFF; p[o++] = 0xD0;
        p[o++] = 0x31; p[o++] = 0xD2;
        p[o++] = 0x48; p[o++] = 0x83; p[o++] = 0xC4; p[o++] = 0x38;
        p[o++] = 0xC3;
    }

    FlushInstructionCache(GetCurrentProcess(), p, stub_size);

    if (ds->cache_count < DYLD_MAX_TRAMPOLINES) {
        cm_u32 idx = ds->cache_count++;
        ds->cache[idx].name = name;
        ds->cache[idx].trampoline = (void *)p;
        g_tramp_ht[slot] = idx + 1u;
    }
    return (void *)p;
}
#endif

void *dyld_resolve_symbol(void *ctx, const char *dylib_hint, const char *sym_name) {
    (void)dylib_hint;
    dyld_state_t *ds = (dyld_state_t *)ctx;
    if (!ds || !sym_name) return NULL;

    /* Dynamic Objective-C class & metaclass references emitted by Clang (.m files) */
    if (strncmp(sym_name, "_OBJC_CLASS_$_", 14) == 0) {
        return cm_objc_getClass(sym_name + 14);
    }
    if (strncmp(sym_name, "_OBJC_METACLASS_$_", 18) == 0) {
        return cm_objc_getClass(sym_name + 18);
    }

    for (cm_usize i = 0; i < CM_ARRAY_LEN(g_exports); ++i) {
        if (strcmp(g_exports[i].name, sym_name) == 0) {
            if (g_exports[i].kind == DYLD_KIND_DATA) {
                return g_exports[i].ptr;
            }
#if defined(_M_AMD64) || defined(_M_X64) || defined(__x86_64__)
            return emit_sysv_trampoline(ds, g_exports[i].name, g_exports[i].ptr, g_exports[i].kind);
#else
            if (g_exports[i].kind == DYLD_KIND_SNPRINTF) {
                if (g_exports[i].ptr == (void *)darwin_sprintf_chk_sysv) return (void *)darwin_sprintf_chk;
                if (g_exports[i].ptr == (void *)darwin_snprintf_chk_sysv) return (void *)darwin_snprintf_chk;
                return (void *)darwin_snprintf;
            }
            if (g_exports[i].kind == DYLD_KIND_OBJC_SEND) {
                return (void *)cm_objc_msgSend;
            }
            return g_exports[i].ptr;
#endif
        }
    }

    /* Modular subsystem symbol tables: Swift 5, SwiftUI/Combine, Network/Security/AX, AVFoundation, ProApps */
    int sub_kind = 0;
    const char *canon_name = NULL;
    void *sub_ptr = swift_shim_resolve_symbol(sym_name, &sub_kind, &canon_name);
    int from_av = 0;
    if (!sub_ptr) {
        sub_ptr = swiftui_shim_resolve_symbol(sym_name, &sub_kind, &canon_name);
    }
    if (!sub_ptr) {
        sub_ptr = network_security_shim_resolve_symbol(sym_name, &sub_kind, &canon_name);
    }
    if (!sub_ptr) {
        sub_ptr = webkit_coredata_shim_resolve_symbol(sym_name, &sub_kind, &canon_name);
    }
    if (!sub_ptr) {
        sub_ptr = cocoa_extended_shim_resolve_symbol(sym_name, &sub_kind, &canon_name);
    }
    if (!sub_ptr) {
        sub_ptr = avfoundation_shim_resolve_symbol(sym_name, &sub_kind, &canon_name);
        if (sub_ptr) from_av = 1;
    }
    if (!sub_ptr) {
        sub_ptr = proapps_media_shim_resolve_symbol(sym_name, &sub_kind, &canon_name);
    }
    if (!sub_ptr) {
        sub_ptr = proapps_swift_cxx_shim_resolve_symbol(sym_name, &sub_kind, &canon_name);
    }
    if (sub_ptr) {
        (void)from_av;
        if (sub_kind == 1) return sub_ptr;
#if defined(_M_AMD64) || defined(_M_X64) || defined(__x86_64__)
        int tk = DYLD_KIND_FUNC;
        if (from_av) {
            if (sub_kind == 2) tk = DYLD_KIND_CMTIME_1;
            else if (sub_kind == 3) tk = DYLD_KIND_CMTIME_2_RET;
            else if (sub_kind == 4) tk = DYLD_KIND_CMTIME_2_INT;
            else if (sub_kind == 5) tk = DYLD_KIND_CMTIME_SEC;
        } else if (sub_kind >= DYLD_KIND_CGRECT_1 && sub_kind <= DYLD_KIND_PTR_FP4) {
            tk = sub_kind;
        }
        return emit_sysv_trampoline(ds, canon_name ? canon_name : sym_name, sub_ptr, tk);
#else
        return sub_ptr;
#endif
    }

    return NULL;
}

int cm_host_image_contains(cm_u64 addr) {
    /* Executable sections of CoMac's own image only: a guest branch into host data is a bug, not
     * a call. */
    static cm_u64 lo[8], hi[8];
    static int n = -1;
    if (n < 0) {
        n = 0;
        const cm_u8 *base = (const cm_u8 *)GetModuleHandleA(NULL);
        if (!base) return 0;
        const IMAGE_DOS_HEADER *dos = (const IMAGE_DOS_HEADER *)base;
        const IMAGE_NT_HEADERS *nt = (const IMAGE_NT_HEADERS *)(base + dos->e_lfanew);
        const IMAGE_SECTION_HEADER *sec = IMAGE_FIRST_SECTION(nt);
        for (WORD i = 0; i < nt->FileHeader.NumberOfSections && n < 8; ++i) {
            if (sec[i].Characteristics & IMAGE_SCN_MEM_EXECUTE) {
                lo[n] = (cm_u64)(cm_usize)base + sec[i].VirtualAddress;
                hi[n] = lo[n] + sec[i].Misc.VirtualSize;
                n++;
            }
        }
    }
    for (int i = 0; i < n; ++i) {
        if (addr >= lo[i] && addr < hi[i]) return 1;
    }
    return 0;
}

/* ___chkstk_darwin: the arm64 stack probe (size in x15, every register preserved). Guest stacks
 * are committed host allocations, so there is nothing to touch. */
static void arm64_chkstk_darwin(cm_arm64_frame_t *f) {
    (void)f;
}

/* Raw symbol resolver (no x64 SysV trampoline wrapping) for the ARM64 execution engine */
void *dyld_resolve_raw_symbol(void *ctx, const char *dylib_hint, const char *sym_name, int *out_is_data) {
    (void)ctx; (void)dylib_hint;
    if (out_is_data) *out_is_data = 0;
    if (!sym_name) return NULL;

    if (strncmp(sym_name, "_OBJC_CLASS_$_", 14) == 0) {
        if (out_is_data) *out_is_data = 1;
        return cm_objc_getClass(sym_name + 14);
    }
    if (strncmp(sym_name, "_OBJC_METACLASS_$_", 18) == 0) {
        if (out_is_data) *out_is_data = 1;
        return cm_objc_getClass(sym_name + 18);
    }
    if (strncmp(sym_name, "_objc_msgSend$", 14) == 0) {
        return (void *)cm_objc_msgSend_sysv;
    }

    if (strcmp(sym_name, "___chkstk_darwin") == 0) {
        if (out_is_data) *out_is_data = 2;
        return (void *)arm64_chkstk_darwin;
    }

    /* ABI-laid-out Swift runtime for ARM64 guests takes precedence over the x64-era tables */
    {
        int abi_kind = 0;
        void *abi_ptr = swift_abi_resolve_arm64(sym_name, &abi_kind);
        if (abi_ptr) {
            if (out_is_data) *out_is_data = abi_kind;
            return abi_ptr;
        }
    }

    for (cm_usize i = 0; i < CM_ARRAY_LEN(g_exports); ++i) {
        if (strcmp(g_exports[i].name, sym_name) == 0) {
            if (g_exports[i].kind == DYLD_KIND_DATA) {
                if (out_is_data) *out_is_data = 1;
                return g_exports[i].ptr;
            }
            if (g_exports[i].kind == DYLD_KIND_SNPRINTF) {
                if (g_exports[i].ptr == (void *)darwin_sprintf_chk_sysv) return (void *)darwin_sprintf_chk;
                if (g_exports[i].ptr == (void *)darwin_snprintf_chk_sysv) return (void *)darwin_snprintf_chk;
                return (void *)darwin_snprintf;
            }
            return g_exports[i].ptr;
        }
    }

    int sub_kind = 0;
    const char *canon_name = NULL;
    void *sub_ptr = swift_shim_resolve_symbol(sym_name, &sub_kind, &canon_name);
    if (!sub_ptr) sub_ptr = swiftui_shim_resolve_symbol(sym_name, &sub_kind, &canon_name);
    if (!sub_ptr) sub_ptr = network_security_shim_resolve_symbol(sym_name, &sub_kind, &canon_name);
    if (!sub_ptr) sub_ptr = webkit_coredata_shim_resolve_symbol(sym_name, &sub_kind, &canon_name);
    if (!sub_ptr) sub_ptr = cocoa_extended_shim_resolve_symbol(sym_name, &sub_kind, &canon_name);
    if (!sub_ptr) sub_ptr = avfoundation_shim_resolve_symbol(sym_name, &sub_kind, &canon_name);
    if (!sub_ptr) sub_ptr = proapps_media_shim_resolve_symbol(sym_name, &sub_kind, &canon_name);
    if (!sub_ptr) sub_ptr = proapps_swift_cxx_shim_resolve_symbol(sym_name, &sub_kind, &canon_name);
    if (sub_ptr) {
        if (out_is_data) *out_is_data = (sub_kind == 1) ? 1 : 0;
        return sub_ptr;
    }
    return NULL;
}

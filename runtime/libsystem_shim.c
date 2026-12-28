/*
 * Clean-room libSystem.B.dylib shims (v0.2.0)
 * Every POSIX/BSD/Mach call routes through coXNU's syscall dispatcher.
 */

#include "darwin_runtime.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

cm_usize darwin_stack_chk_guard = (cm_usize)0x595E9FBD94FDA766ull;
cm_u32   darwin_mach_task_self_var = 0x103u;

#define MAX_ATEXIT_FNS 32
static void (*g_atexit_fns[MAX_ATEXIT_FNS])(void);
static cm_u32 g_atexit_count = 0;

static cm_i64 set_posix_ret(cm_i64 res) {
    if (res < 0) {
        if (g_coxnu) g_coxnu->last_errno = (cm_i32)(-res);
        return -1;
    }
    return res;
}

cm_i64 darwin_write(cm_i32 fd, const void *buf, cm_usize count) {
    return set_posix_ret(coxnu_syscall(g_coxnu, DARWIN_UNIX_SYSCALL(DARWIN_SYS_write),
                                       (cm_u64)fd, (cm_u64)(cm_usize)buf, (cm_u64)count, 0, 0, 0));
}

cm_i64 darwin_read(cm_i32 fd, void *buf, cm_usize count) {
    return set_posix_ret(coxnu_syscall(g_coxnu, DARWIN_UNIX_SYSCALL(DARWIN_SYS_read),
                                       (cm_u64)fd, (cm_u64)(cm_usize)buf, (cm_u64)count, 0, 0, 0));
}

cm_i32 darwin_open(const char *path, cm_u32 flags, cm_u32 mode) {
    return (cm_i32)set_posix_ret(coxnu_syscall(g_coxnu, DARWIN_UNIX_SYSCALL(DARWIN_SYS_open),
                                               (cm_u64)(cm_usize)path, flags, mode, 0, 0, 0));
}

cm_i32 darwin_close(cm_i32 fd) {
    return (cm_i32)set_posix_ret(coxnu_syscall(g_coxnu, DARWIN_UNIX_SYSCALL(DARWIN_SYS_close),
                                               (cm_u64)fd, 0, 0, 0, 0, 0));
}

cm_i64 darwin_lseek(cm_i32 fd, cm_i64 offset, cm_i32 whence) {
    return set_posix_ret(coxnu_syscall(g_coxnu, DARWIN_UNIX_SYSCALL(DARWIN_SYS_lseek),
                                       (cm_u64)fd, (cm_u64)offset, (cm_u64)whence, 0, 0, 0));
}

cm_i32 darwin_stat(const char *path, darwin_stat64_t *st) {
    return (cm_i32)set_posix_ret(coxnu_syscall(g_coxnu, DARWIN_UNIX_SYSCALL(DARWIN_SYS_stat64),
                                               (cm_u64)(cm_usize)path, (cm_u64)(cm_usize)st, 0, 0, 0, 0));
}

cm_i32 darwin_fstat(cm_i32 fd, darwin_stat64_t *st) {
    return (cm_i32)set_posix_ret(coxnu_syscall(g_coxnu, DARWIN_UNIX_SYSCALL(DARWIN_SYS_fstat64),
                                               (cm_u64)fd, (cm_u64)(cm_usize)st, 0, 0, 0, 0));
}

cm_i32 darwin_mkdir(const char *path, cm_u32 mode) {
    return (cm_i32)set_posix_ret(coxnu_syscall(g_coxnu, DARWIN_UNIX_SYSCALL(DARWIN_SYS_mkdir),
                                               (cm_u64)(cm_usize)path, mode, 0, 0, 0, 0));
}

cm_i32 darwin_rmdir(const char *path) {
    return (cm_i32)set_posix_ret(coxnu_syscall(g_coxnu, DARWIN_UNIX_SYSCALL(DARWIN_SYS_rmdir),
                                               (cm_u64)(cm_usize)path, 0, 0, 0, 0, 0));
}

cm_i32 darwin_unlink(const char *path) {
    return (cm_i32)set_posix_ret(coxnu_syscall(g_coxnu, DARWIN_UNIX_SYSCALL(DARWIN_SYS_unlink),
                                               (cm_u64)(cm_usize)path, 0, 0, 0, 0, 0));
}

cm_i32 darwin_rename(const char *oldpath, const char *newpath) {
    return (cm_i32)set_posix_ret(coxnu_syscall(g_coxnu, DARWIN_UNIX_SYSCALL(DARWIN_SYS_rename),
                                               (cm_u64)(cm_usize)oldpath, (cm_u64)(cm_usize)newpath, 0, 0, 0, 0));
}

cm_i32 darwin_ftruncate(cm_i32 fd, cm_i64 length) {
    return (cm_i32)set_posix_ret(coxnu_syscall(g_coxnu, DARWIN_UNIX_SYSCALL(DARWIN_SYS_ftruncate),
                                               (cm_u64)fd, (cm_u64)length, 0, 0, 0, 0));
}

char *darwin_getcwd(char *buf, cm_usize size) {
    if (!buf || size == 0) return NULL;
    cm_i64 rc = coxnu_syscall(g_coxnu, DARWIN_UNIX_SYSCALL(DARWIN_SYS_getcwd),
                              (cm_u64)(cm_usize)buf, (cm_u64)size, 0, 0, 0, 0);
    return (rc == 0) ? buf : NULL;
}

cm_i32 darwin_chdir(const char *path) {
    return (cm_i32)set_posix_ret(coxnu_syscall(g_coxnu, DARWIN_UNIX_SYSCALL(DARWIN_SYS_chdir),
                                               (cm_u64)(cm_usize)path, 0, 0, 0, 0, 0));
}

cm_i32 darwin_access(const char *path, cm_i32 mode) {
    return (cm_i32)set_posix_ret(coxnu_syscall(g_coxnu, DARWIN_UNIX_SYSCALL(DARWIN_SYS_access),
                                               (cm_u64)(cm_usize)path, (cm_u64)mode, 0, 0, 0, 0));
}

cm_i32 darwin_dup(cm_i32 oldfd) {
    return (cm_i32)set_posix_ret(coxnu_syscall(g_coxnu, DARWIN_UNIX_SYSCALL(DARWIN_SYS_dup),
                                               (cm_u64)oldfd, 0, 0, 0, 0, 0));
}

cm_i32 darwin_dup2(cm_i32 oldfd, cm_i32 newfd) {
    return (cm_i32)set_posix_ret(coxnu_syscall(g_coxnu, DARWIN_UNIX_SYSCALL(DARWIN_SYS_dup2),
                                               (cm_u64)oldfd, (cm_u64)newfd, 0, 0, 0, 0));
}

void *darwin_mmap(void *addr, cm_usize len, cm_i32 prot, cm_i32 flags, cm_i32 fd, cm_i64 off) {
    cm_i64 res = coxnu_syscall(g_coxnu, DARWIN_UNIX_SYSCALL(DARWIN_SYS_mmap),
                               (cm_u64)(cm_usize)addr, (cm_u64)len, (cm_u64)prot,
                               (cm_u64)flags, (cm_u64)fd, (cm_u64)off);
    if (res < 0) return (void *)(cm_isize)-1;
    return (void *)(cm_usize)res;
}

cm_i32 darwin_munmap(void *addr, cm_usize len) {
    return (cm_i32)set_posix_ret(coxnu_syscall(g_coxnu, DARWIN_UNIX_SYSCALL(DARWIN_SYS_munmap),
                                               (cm_u64)(cm_usize)addr, (cm_u64)len, 0, 0, 0, 0));
}

cm_i32 darwin_mprotect(void *addr, cm_usize len, cm_i32 prot) {
    return (cm_i32)set_posix_ret(coxnu_syscall(g_coxnu, DARWIN_UNIX_SYSCALL(DARWIN_SYS_mprotect),
                                               (cm_u64)(cm_usize)addr, (cm_u64)len, (cm_u64)prot, 0, 0, 0));
}

cm_i32 darwin_gettimeofday(darwin_timeval_t *tv, void *tz) {
    return (cm_i32)set_posix_ret(coxnu_syscall(g_coxnu, DARWIN_UNIX_SYSCALL(DARWIN_SYS_gettimeofday),
                                               (cm_u64)(cm_usize)tv, (cm_u64)(cm_usize)tz, 0, 0, 0, 0));
}

cm_i32 darwin_puts(const char *s) {
    if (!s) return -1;
    cm_usize len = strlen(s);
    darwin_write(1, s, len);
    darwin_write(1, "\n", 1);
    return (cm_i32)(len + 1);
}

cm_i32 darwin_putchar(cm_i32 ch) {
    char c = (char)ch;
    return (darwin_write(1, &c, 1) == 1) ? (cm_i32)(unsigned char)c : -1;
}

cm_i32 darwin_printf(const char *fmt, cm_usize a1, cm_usize a2, cm_usize a3, cm_usize a4, cm_usize a5) {
    if (!fmt) return -1;
    char out[2048];
    int n = snprintf(out, sizeof(out), fmt, a1, a2, a3, a4, a5);
    if (n > 0) {
        cm_usize w = ((cm_usize)n < sizeof(out)) ? (cm_usize)n : sizeof(out) - 1;
        darwin_write(1, out, w);
    }
    return n;
}

cm_i32 darwin_snprintf(char *buf, cm_usize size, const char *fmt, cm_usize a1, cm_usize a2, cm_usize a3) {
    if (!buf || !fmt) return -1;
    return snprintf(buf, size, fmt, a1, a2, a3);
}

cm_i32 darwin_snprintf_sysv(char *buf, cm_usize size, const char *fmt, cm_usize int_a0, cm_usize int_a1, double fp0) {
    if (!buf || !fmt) return -1;
    /* Detect floating-point format specifier (%f/%g/%e/%F/%G/%E) */
    for (const char *p = fmt; *p; ++p) {
        if (*p == '%') {
            p++;
            if (*p == '%') continue;
            while (*p && ((*p >= '0' && *p <= '9') || *p == '.' || *p == '-' || *p == '+' || *p == ' ' || *p == '#')) {
                p++;
            }
            if (*p == 'f' || *p == 'g' || *p == 'e' || *p == 'F' || *p == 'G' || *p == 'E') {
                return snprintf(buf, size, fmt, fp0, int_a0);
            }
            break;
        }
    }
    return snprintf(buf, size, fmt, int_a0, int_a1);
}

cm_i32 darwin_getpid(void) {
    return (cm_i32)coxnu_syscall(g_coxnu, DARWIN_UNIX_SYSCALL(DARWIN_SYS_getpid), 0, 0, 0, 0, 0, 0);
}

cm_i32 darwin_getppid(void) {
    return (cm_i32)coxnu_syscall(g_coxnu, DARWIN_UNIX_SYSCALL(DARWIN_SYS_getppid), 0, 0, 0, 0, 0, 0);
}

cm_u32 darwin_getuid(void) {
    return (cm_u32)coxnu_syscall(g_coxnu, DARWIN_UNIX_SYSCALL(DARWIN_SYS_getuid), 0, 0, 0, 0, 0, 0);
}

cm_u32 darwin_getgid(void) {
    return (cm_u32)coxnu_syscall(g_coxnu, DARWIN_UNIX_SYSCALL(DARWIN_SYS_getgid), 0, 0, 0, 0, 0, 0);
}

cm_u32 darwin_mach_task_self(void) {
    return (cm_u32)coxnu_syscall(g_coxnu, DARWIN_MACH_TRAP(DARWIN_MACH_task_self_trap), 0, 0, 0, 0, 0, 0);
}

cm_u32 darwin_mach_reply_port(void) {
    return (cm_u32)coxnu_syscall(g_coxnu, DARWIN_MACH_TRAP(DARWIN_MACH_reply_port), 0, 0, 0, 0, 0, 0);
}

cm_u64 darwin_mach_absolute_time(void) {
    if (!g_coxnu) return 0;
    return (cm_u64)g_coxnu->hal.hypercall(g_coxnu->hal.ctx, COMAC_HC_GET_TIME_NS,
                                          0, 0, 0, 0, 0, 0, NULL, NULL);
}

cm_i32 darwin_mach_timebase_info(cm_u32 *info) {
    return (cm_i32)coxnu_syscall(g_coxnu, DARWIN_MACH_TRAP(DARWIN_MACH_timebase_info_trap),
                                 (cm_u64)(cm_usize)info, 0, 0, 0, 0, 0);
}

cm_i32 darwin_sysctl(const cm_i32 *mib, cm_u32 namelen, void *oldp, cm_usize *oldlenp, void *newp, cm_usize newlen) {
    return (cm_i32)set_posix_ret(coxnu_syscall(g_coxnu, DARWIN_UNIX_SYSCALL(DARWIN_SYS_sysctl),
                                               (cm_u64)(cm_usize)mib, namelen,
                                               (cm_u64)(cm_usize)oldp, (cm_u64)(cm_usize)oldlenp,
                                               (cm_u64)(cm_usize)newp, (cm_u64)newlen));
}

cm_i32 darwin_sysctlbyname(const char *name, void *oldp, cm_usize *oldlenp, void *newp, cm_usize newlen) {
    if (!name) return -1;
    cm_i32 mib[2] = { 0, 0 };
    if (strcmp(name, "kern.ostype") == 0)         { mib[0] = 1; mib[1] = 1; }
    else if (strcmp(name, "kern.osrelease") == 0) { mib[0] = 1; mib[1] = 2; }
    else if (strcmp(name, "kern.version") == 0)   { mib[0] = 1; mib[1] = 4; }
    else if (strcmp(name, "kern.osversion") == 0) { mib[0] = 1; mib[1] = 65; }
    else if (strcmp(name, "hw.machine") == 0)     { mib[0] = 6; mib[1] = 1; }
    else if (strcmp(name, "hw.ncpu") == 0)        { mib[0] = 6; mib[1] = 3; }
    else if (strcmp(name, "hw.pagesize") == 0)    { mib[0] = 6; mib[1] = 7; }
    else if (strcmp(name, "hw.memsize") == 0)     { mib[0] = 6; mib[1] = 24; }
    else return -1;
    return darwin_sysctl(mib, 2, oldp, oldlenp, newp, newlen);
}

cm_i32 darwin_sysctl_kern_ostype(char *buf, cm_usize buflen) {
    cm_i32 mib[2] = { 1, 1 };
    cm_usize len = buflen;
    return darwin_sysctl(mib, 2, buf, &len, NULL, 0);
}

cm_i32 darwin_getentropy(void *buf, cm_usize len) {
    return (cm_i32)set_posix_ret(coxnu_syscall(g_coxnu, DARWIN_UNIX_SYSCALL(DARWIN_SYS_getentropy),
                                               (cm_u64)(cm_usize)buf, (cm_u64)len, 0, 0, 0, 0));
}

cm_u32 darwin_arc4random(void) {
    cm_u32 v = 0;
    darwin_getentropy(&v, sizeof(v));
    return v;
}

void darwin_arc4random_buf(void *buf, cm_usize len) {
    cm_u8 *p = (cm_u8 *)buf;
    while (len > 0) {
        cm_usize chunk = (len > 256) ? 256 : len;
        if (darwin_getentropy(p, chunk) != 0) break;
        p += chunk;
        len -= chunk;
    }
}

cm_i32 darwin_usleep(cm_u32 usec) {
    if (g_coxnu && usec > 0) {
        cm_u32 ms = (usec + 999u) / 1000u;
        g_coxnu->hal.hypercall(g_coxnu->hal.ctx, COMAC_HC_SLEEP_MS, ms, 0, 0, 0, 0, 0, NULL, NULL);
    }
    return 0;
}

cm_u32 darwin_sleep(cm_u32 sec) {
    if (g_coxnu && sec > 0) {
        g_coxnu->hal.hypercall(g_coxnu->hal.ctx, COMAC_HC_SLEEP_MS, (cm_u64)sec * 1000ull, 0, 0, 0, 0, 0, NULL, NULL);
    }
    return 0;
}

cm_i32 darwin_atexit(void (*fn)(void)) {
    if (!fn || g_atexit_count >= MAX_ATEXIT_FNS) return -1;
    g_atexit_fns[g_atexit_count++] = fn;
    return 0;
}

void darwin_exit(cm_i32 code) {
    while (g_atexit_count > 0) {
        void (*fn)(void) = g_atexit_fns[--g_atexit_count];
        if (fn) {
            char *empty_v[1] = { NULL };
            comac_enter_macho_main((void *)fn, 0, empty_v, empty_v, empty_v);
        }
    }
    fflush(stdout);
    fflush(stderr);
    coxnu_syscall(g_coxnu, DARWIN_UNIX_SYSCALL(DARWIN_SYS_exit),
                  (cm_u64)(cm_i64)code, 0, 0, 0, 0, 0);
}

void darwin_abort(void) {
    darwin_exit(134);
}

cm_i32 *darwin_error(void) {
    static cm_i32 fallback_errno = 0;
    return g_coxnu ? &g_coxnu->last_errno : &fallback_errno;
}

const char *darwin_getenv(const char *name) {
    if (!name) return NULL;
    return getenv(name);
}

void *darwin_malloc(cm_usize sz) { return malloc(sz); }
void *darwin_calloc(cm_usize n, cm_usize sz) { return calloc(n, sz); }
void *darwin_realloc(void *ptr, cm_usize sz) { return realloc(ptr, sz); }
void  darwin_free(void *ptr) { free(ptr); }

void *darwin_memcpy(void *dst, const void *src, cm_usize n) { return memcpy(dst, src, n); }
void *darwin_memmove(void *dst, const void *src, cm_usize n) { return memmove(dst, src, n); }
void *darwin_memset(void *dst, cm_i32 c, cm_usize n) { return memset(dst, c, n); }
cm_i32 darwin_memcmp(const void *a, const void *b, cm_usize n) { return memcmp(a, b, n); }

cm_usize darwin_strlen(const char *s) { return s ? strlen(s) : 0; }
cm_usize darwin_strnlen(const char *s, cm_usize maxlen) {
    if (!s) return 0;
    cm_usize n = 0;
    while (n < maxlen && s[n] != '\0') n++;
    return n;
}
cm_i32 darwin_strcmp(const char *a, const char *b) { return strcmp(a, b); }
cm_i32 darwin_strncmp(const char *a, const char *b, cm_usize n) { return strncmp(a, b, n); }
char  *darwin_strcpy(char *dst, const char *src) { return strcpy(dst, src); }
char  *darwin_strncpy(char *dst, const char *src, cm_usize n) { return strncpy(dst, src, n); }
char  *darwin_strchr(const char *s, cm_i32 c) { return strchr(s, c); }
char  *darwin_strstr(const char *haystack, const char *needle) { return strstr(haystack, needle); }
char  *darwin_strdup(const char *s) {
    if (!s) return NULL;
    cm_usize len = strlen(s) + 1;
    char *p = (char *)malloc(len);
    if (p) memcpy(p, s, len);
    return p;
}
cm_i32 darwin_atoi(const char *s) { return s ? atoi(s) : 0; }
double darwin_atof(const char *s) { return s ? atof(s) : 0.0; }
double darwin_strtod(const char *s, char **endptr) { return s ? strtod(s, endptr) : 0.0; }

void *darwin_dlopen(const char *path, cm_i32 mode) {
    (void)path; (void)mode;
    return (void *)(cm_usize)1; /* Pseudo-handle to built-in dyld namespace */
}

void *darwin_dlsym(void *handle, const char *symbol) {
    (void)handle;
    if (!g_coxnu || !g_coxnu->resolve_sym || !symbol) return NULL;
    void *fn = g_coxnu->resolve_sym(g_coxnu->dyld_ctx, NULL, symbol);
    if (!fn && symbol[0] != '_') {
        char buf[256];
        snprintf(buf, sizeof(buf), "_%s", symbol);
        fn = g_coxnu->resolve_sym(g_coxnu->dyld_ctx, NULL, buf);
    }
    return fn;
}

cm_i32 darwin_dlclose(void *handle) {
    (void)handle;
    return 0;
}

void darwin_stack_chk_fail(void) {
    fprintf(stderr, "[CoMac] Stack smashing detected (__stack_chk_fail)\n");
    darwin_abort();
}

void darwin_dyld_stub_binder(void) {
    /* All lazy pointers are eagerly bound at load time by coXNU */
}

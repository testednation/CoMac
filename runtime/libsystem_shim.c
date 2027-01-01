/*
 * Clean-Room libSystem.B.dylib Shims (v0.3.0)
 *
 * Covers:
 *   - BSD/POSIX file, VFS, memory & process syscalls (routed via coXNU)
 *   - stdio (FILE*, fopen/fread/fwrite/fgets/fputs/fseek/ftell/fprintf/sprintf/snprintf/sscanf)
 *   - Time (gettimeofday, clock_gettime, nanosleep, time, localtime_r, gmtime_r, strftime)
 *   - Strings, numeric parsing, environment (setenv/unsetenv), SysV-safe qsort/bsearch
 *   - Math (libm: sin/cos/tan/asin/acos/atan/atan2/sqrt/pow/exp/log/log10/floor/ceil/round/fabs/fmod)
 *   - Pthreads (Win32 CreateThread + CRITICAL_SECTION + CONDITION_VARIABLE + SRWLOCK + TLS)
 */

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include "darwin_runtime.h"
#include <ctype.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

cm_usize darwin_stack_chk_guard = (cm_usize)0x595E9FBD94FDA766ull;
cm_u32   darwin_mach_task_self_var = 0x103u;
void    *darwin_stdinp  = NULL;
void    *darwin_stdoutp = NULL;
void    *darwin_stderrp = NULL;
darwin_rune_locale_t darwin_DefaultRuneLocale;

cm_i32 darwin_maskrune(cm_i32 c, cm_usize mask) {
    if (c < 0 || c >= 256) return 0;
    return (cm_i32)(darwin_DefaultRuneLocale.__runetype[c] & (cm_u32)mask);
}

cm_i32 darwin_tolower_rune(cm_i32 c) {
    if (c < 0 || c >= 256) return c;
    return darwin_DefaultRuneLocale.__maplower[c];
}

cm_i32 darwin_toupper_rune(cm_i32 c) {
    if (c < 0 || c >= 256) return c;
    return darwin_DefaultRuneLocale.__mapupper[c];
}

typedef struct darwin_passwd {
    char   *pw_name;
    char   *pw_passwd;
    cm_u32  pw_uid;
    cm_u32  pw_gid;
    cm_i64  pw_change;
    char   *pw_class;
    char   *pw_gecos;
    char   *pw_dir;
    char   *pw_shell;
    cm_i64  pw_expire;
} darwin_passwd_t;

static darwin_passwd_t g_darwin_pw;
static char            g_darwin_pw_name[64];
static char            g_darwin_pw_dir[512];

static void fill_darwin_pw_strings(const char *name_override, char *out_name, cm_usize ncap,
                                   char *out_dir, cm_usize dcap) {
    const char *u = name_override;
    if (!u || !u[0]) u = getenv("USERNAME");
    if (!u || !u[0]) u = getenv("USER");
    if (!u || !u[0]) u = "user";
    snprintf(out_name, ncap, "%s", u);

    const char *h = getenv("USERPROFILE");
    if (!h || !h[0]) h = getenv("HOME");
    if (!h || !h[0]) h = "C:\\Users\\Public";
    snprintf(out_dir, dcap, "%s", h);
    for (char *p = out_dir; *p; ++p) {
        if (*p == '\\') *p = '/';
    }
}

cm_i32 darwin_getpagesize(void) { return 4096; }

void *darwin_getpwuid(cm_u32 uid) {
    fill_darwin_pw_strings(NULL, g_darwin_pw_name, sizeof(g_darwin_pw_name),
                           g_darwin_pw_dir, sizeof(g_darwin_pw_dir));
    memset(&g_darwin_pw, 0, sizeof(g_darwin_pw));
    g_darwin_pw.pw_name   = g_darwin_pw_name;
    g_darwin_pw.pw_passwd = "*";
    g_darwin_pw.pw_uid    = uid ? uid : 501u;
    g_darwin_pw.pw_gid    = 20u;
    g_darwin_pw.pw_class  = "";
    g_darwin_pw.pw_gecos  = g_darwin_pw_name;
    g_darwin_pw.pw_dir    = g_darwin_pw_dir;
    g_darwin_pw.pw_shell  = "/bin/zsh";
    return &g_darwin_pw;
}

void *darwin_getpwnam(const char *name) {
    fill_darwin_pw_strings(name, g_darwin_pw_name, sizeof(g_darwin_pw_name),
                           g_darwin_pw_dir, sizeof(g_darwin_pw_dir));
    memset(&g_darwin_pw, 0, sizeof(g_darwin_pw));
    g_darwin_pw.pw_name   = g_darwin_pw_name;
    g_darwin_pw.pw_passwd = "*";
    g_darwin_pw.pw_uid    = 501u;
    g_darwin_pw.pw_gid    = 20u;
    g_darwin_pw.pw_class  = "";
    g_darwin_pw.pw_gecos  = g_darwin_pw_name;
    g_darwin_pw.pw_dir    = g_darwin_pw_dir;
    g_darwin_pw.pw_shell  = "/bin/zsh";
    return &g_darwin_pw;
}

cm_i32 darwin_getpwuid_r(cm_u32 uid, void *pwd_in, char *buf, cm_usize bufsize, void **result) {
    if (result) *result = NULL;
    if (!pwd_in || !buf || bufsize < 64u) return 34; /* ERANGE */
    darwin_passwd_t *pw = (darwin_passwd_t *)pwd_in;
    char tmp_name[64], tmp_dir[512];
    fill_darwin_pw_strings(NULL, tmp_name, sizeof(tmp_name), tmp_dir, sizeof(tmp_dir));
    cm_usize nlen = strlen(tmp_name) + 1u;
    cm_usize dlen = strlen(tmp_dir) + 1u;
    const char *sh = "/bin/zsh";
    cm_usize slen = strlen(sh) + 1u;
    if (nlen + dlen + slen + 4u > bufsize) return 34; /* ERANGE */
    char *p = buf;
    memcpy(p, tmp_name, nlen); char *p_name = p; p += nlen;
    memcpy(p, tmp_dir, dlen);  char *p_dir  = p; p += dlen;
    memcpy(p, sh, slen);       char *p_sh   = p; p += slen;
    p[0] = '*'; p[1] = '\0';   char *p_star = p; p += 2;
    p[0] = '\0';               char *p_emp  = p;
    memset(pw, 0, sizeof(*pw));
    pw->pw_name   = p_name;
    pw->pw_passwd = p_star;
    pw->pw_uid    = uid ? uid : 501u;
    pw->pw_gid    = 20u;
    pw->pw_class  = p_emp;
    pw->pw_gecos  = p_name;
    pw->pw_dir    = p_dir;
    pw->pw_shell  = p_sh;
    if (result) *result = pw;
    return 0;
}

void libsystem_init_streams(void) {
    darwin_stdinp  = (void *)stdin;
    darwin_stdoutp = (void *)stdout;
    darwin_stderrp = (void *)stderr;
    memset(&darwin_DefaultRuneLocale, 0, sizeof(darwin_DefaultRuneLocale));
    memcpy(darwin_DefaultRuneLocale.__magic, "RuneMagA", 8);
    snprintf(darwin_DefaultRuneLocale.__encoding, sizeof(darwin_DefaultRuneLocale.__encoding), "NONE");
    darwin_DefaultRuneLocale.__invalid_rune = -3;
    for (int c = 0; c < 256; ++c) {
        cm_u32 m = 0;
        if (isalpha(c))  m |= 0x00000100u; /* _CTYPE_A */
        if (iscntrl(c))  m |= 0x00000200u; /* _CTYPE_C */
        if (isdigit(c))  m |= 0x00000400u; /* _CTYPE_D */
        if (isgraph(c))  m |= 0x00000800u; /* _CTYPE_G */
        if (islower(c))  m |= 0x00001000u; /* _CTYPE_L */
        if (ispunct(c))  m |= 0x00002000u; /* _CTYPE_P */
        if (isspace(c))  m |= 0x00004000u; /* _CTYPE_S */
        if (isupper(c))  m |= 0x00008000u; /* _CTYPE_U */
        if (isxdigit(c)) m |= 0x00010000u; /* _CTYPE_X */
        if (c == ' ' || c == '\t') m |= 0x00020000u; /* _CTYPE_B */
        if (isprint(c))  m |= 0x00040000u; /* _CTYPE_R */
        if (isdigit(c))  m |= (cm_u32)(c - '0');
        else if (c >= 'a' && c <= 'f') m |= (cm_u32)(c - 'a' + 10);
        else if (c >= 'A' && c <= 'F') m |= (cm_u32)(c - 'A' + 10);
        darwin_DefaultRuneLocale.__runetype[c] = m;
        darwin_DefaultRuneLocale.__maplower[c] = isupper(c) ? tolower(c) : c;
        darwin_DefaultRuneLocale.__mapupper[c] = islower(c) ? toupper(c) : c;
    }
}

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

/* ==================== POSIX / BSD / VFS ==================== */

cm_i64 darwin_write(cm_i32 fd, const void *buf, cm_usize count) {
    return set_posix_ret(coxnu_syscall(g_coxnu, DARWIN_UNIX_SYSCALL(DARWIN_SYS_write),
                                       (cm_u64)fd, (cm_u64)(cm_usize)buf, (cm_u64)count, 0, 0, 0));
}

cm_i64 darwin_read(cm_i32 fd, void *buf, cm_usize count) {
    return set_posix_ret(coxnu_syscall(g_coxnu, DARWIN_UNIX_SYSCALL(DARWIN_SYS_read),
                                       (cm_u64)fd, (cm_u64)(cm_usize)buf, (cm_u64)count, 0, 0, 0));
}

cm_i64 darwin_pread(cm_i32 fd, void *buf, cm_usize count, cm_i64 offset) {
    cm_i64 saved = darwin_lseek(fd, 0, 1 /* SEEK_CUR */);
    if (darwin_lseek(fd, offset, 0 /* SEEK_SET */) < 0) return -1;
    cm_i64 n = darwin_read(fd, buf, count);
    if (saved >= 0) darwin_lseek(fd, saved, 0 /* SEEK_SET */);
    return n;
}

cm_i64 darwin_pwrite(cm_i32 fd, const void *buf, cm_usize count, cm_i64 offset) {
    cm_i64 saved = darwin_lseek(fd, 0, 1 /* SEEK_CUR */);
    if (darwin_lseek(fd, offset, 0 /* SEEK_SET */) < 0) return -1;
    cm_i64 n = darwin_write(fd, buf, count);
    if (saved >= 0) darwin_lseek(fd, saved, 0 /* SEEK_SET */);
    return n;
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

cm_i32 darwin_isatty(cm_i32 fd) {
    return (fd >= 0 && fd <= 2) ? 1 : 0;
}

cm_i32 darwin_fcntl(cm_i32 fd, cm_i32 cmd, cm_usize arg) {
    (void)fd; (void)arg;
    /* F_GETFL (3), F_SETFL (4), F_GETFD (1), F_SETFD (2) */
    if (cmd == 1 || cmd == 2 || cmd == 3 || cmd == 4) return 0;
    return 0;
}

cm_i64 darwin_sysconf(cm_i32 name) {
    SYSTEM_INFO si;
    GetSystemInfo(&si);
    switch (name) {
        case 29: return (cm_i64)si.dwPageSize;           /* _SC_PAGESIZE on Darwin */
        case 57: /* _SC_NPROCESSORS_CONF */
        case 58: return (cm_i64)si.dwNumberOfProcessors; /* _SC_NPROCESSORS_ONLN on Darwin */
        case 5:  return 1024;                            /* _SC_OPEN_MAX */
        case 1:  return 262144;                          /* _SC_ARG_MAX */
        default: return 4096;
    }
}

typedef struct darwin_dir_handle {
    HANDLE          hfind;
    WIN32_FIND_DATAA fd;
    int             first;
    darwin_dirent_t ent;
} darwin_dir_handle_t;

static void translate_darwin_to_win_path(const char *path, char *out, cm_usize out_sz) {
    if (!path || !out || out_sz == 0) return;
    if (strncmp(path, "/tmp", 4) == 0 && (path[4] == '\0' || path[4] == '/')) {
        char tmp[MAX_PATH];
        GetTempPathA(sizeof(tmp), tmp);
        cm_usize tl = strlen(tmp);
        while (tl > 0 && (tmp[tl - 1] == '\\' || tmp[tl - 1] == '/')) tmp[--tl] = '\0';
        snprintf(out, out_sz, "%s%s", tmp, path + 4);
    } else if (path[0] == '/' && isalpha((unsigned char)path[1]) && (path[2] == '/' || path[2] == '\0')) {
        snprintf(out, out_sz, "%c:\\%s", (char)toupper((unsigned char)path[1]), path[2] ? path + 3 : "");
    } else {
        snprintf(out, out_sz, "%s", path);
    }
    for (char *p = out; *p; ++p) {
        if (*p == '/') *p = '\\';
    }
}

void *darwin_opendir(const char *path) {
    if (!path) return NULL;
    char wpath[MAX_PATH * 2];
    translate_darwin_to_win_path(path, wpath, sizeof(wpath));
    cm_usize len = strlen(wpath);
    if (len + 3 >= sizeof(wpath)) return NULL;
    if (len > 0 && wpath[len - 1] != '\\') strcat(wpath, "\\");
    strcat(wpath, "*");

    darwin_dir_handle_t *dh = (darwin_dir_handle_t *)calloc(1, sizeof(darwin_dir_handle_t));
    if (!dh) return NULL;
    dh->hfind = FindFirstFileA(wpath, &dh->fd);
    if (dh->hfind == INVALID_HANDLE_VALUE) {
        free(dh);
        if (g_coxnu) g_coxnu->last_errno = DARWIN_ENOENT;
        return NULL;
    }
    dh->first = 1;
    return dh;
}

darwin_dirent_t *darwin_readdir(void *dirp) {
    darwin_dir_handle_t *dh = (darwin_dir_handle_t *)dirp;
    if (!dh) return NULL;
    if (!dh->first) {
        if (!FindNextFileA(dh->hfind, &dh->fd)) return NULL;
    }
    dh->first = 0;
    memset(&dh->ent, 0, sizeof(dh->ent));
    dh->ent.d_ino = 1;
    dh->ent.d_type = (dh->fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) ? 4 : 8;
    snprintf(dh->ent.d_name, sizeof(dh->ent.d_name), "%s", dh->fd.cFileName);
    dh->ent.d_namlen = (cm_u16)strlen(dh->ent.d_name);
    dh->ent.d_reclen = (cm_u16)sizeof(darwin_dirent_t);
    return &dh->ent;
}

cm_i32 darwin_closedir(void *dirp) {
    darwin_dir_handle_t *dh = (darwin_dir_handle_t *)dirp;
    if (!dh) return -1;
    if (dh->hfind != INVALID_HANDLE_VALUE) FindClose(dh->hfind);
    free(dh);
    return 0;
}

char *darwin_realpath(const char *path, char *resolved) {
    if (!path) return NULL;
    char wpath[MAX_PATH * 2];
    translate_darwin_to_win_path(path, wpath, sizeof(wpath));
    char full[MAX_PATH * 2];
    DWORD n = GetFullPathNameA(wpath, sizeof(full), full, NULL);
    if (n == 0 || n >= sizeof(full)) return NULL;
    char *dst = resolved ? resolved : (char *)malloc(MAX_PATH * 2);
    if (!dst) return NULL;
    snprintf(dst, MAX_PATH * 2, "%s", full);
    for (char *p = dst; *p; ++p) {
        if (*p == '\\') *p = '/';
    }
    return dst;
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

/* ==================== Time ==================== */

cm_i32 darwin_gettimeofday(darwin_timeval_t *tv, void *tz) {
    return (cm_i32)set_posix_ret(coxnu_syscall(g_coxnu, DARWIN_UNIX_SYSCALL(DARWIN_SYS_gettimeofday),
                                               (cm_u64)(cm_usize)tv, (cm_u64)(cm_usize)tz, 0, 0, 0, 0));
}

cm_i32 darwin_clock_gettime(cm_i32 clk_id, darwin_timespec_t *ts) {
    if (!ts) return -1;
    if (clk_id == 0) { /* CLOCK_REALTIME */
        darwin_timeval_t tv;
        if (darwin_gettimeofday(&tv, NULL) != 0) return -1;
        ts->tv_sec = tv.tv_sec;
        ts->tv_nsec = (cm_i64)tv.tv_usec * 1000ll;
        return 0;
    }
    /* CLOCK_MONOTONIC / CLOCK_UPTIME_RAW */
    cm_u64 ns = darwin_mach_absolute_time();
    ts->tv_sec = (cm_i64)(ns / 1000000000ull);
    ts->tv_nsec = (cm_i64)(ns % 1000000000ull);
    return 0;
}

cm_i32 darwin_nanosleep(const darwin_timespec_t *req, darwin_timespec_t *rem) {
    if (!req) return -1;
    cm_u64 ms = (cm_u64)(req->tv_sec > 0 ? req->tv_sec : 0) * 1000ull +
                (cm_u64)(req->tv_nsec > 0 ? (req->tv_nsec + 999999ll) / 1000000ll : 0);
    if (ms > 0 && g_coxnu) {
        g_coxnu->hal.hypercall(g_coxnu->hal.ctx, COMAC_HC_SLEEP_MS, ms, 0, 0, 0, 0, 0, NULL, NULL);
    }
    if (rem) { rem->tv_sec = 0; rem->tv_nsec = 0; }
    return 0;
}

cm_i64 darwin_time(cm_i64 *tloc) {
    darwin_timeval_t tv;
    darwin_gettimeofday(&tv, NULL);
    if (tloc) *tloc = tv.tv_sec;
    return tv.tv_sec;
}

void *darwin_localtime_r(const cm_i64 *timer, void *result) {
    if (!timer || !result) return NULL;
    time_t t = (time_t)(*timer);
    struct tm *lt = localtime(&t);
    if (!lt) return NULL;
    memcpy(result, lt, sizeof(struct tm));
    return result;
}

void *darwin_gmtime_r(const cm_i64 *timer, void *result) {
    if (!timer || !result) return NULL;
    time_t t = (time_t)(*timer);
    struct tm *gt = gmtime(&t);
    if (!gt) return NULL;
    memcpy(result, gt, sizeof(struct tm));
    return result;
}

cm_usize darwin_strftime(char *buf, cm_usize maxsize, const char *fmt, const void *tm_ptr) {
    if (!buf || !fmt || !tm_ptr) return 0;
    return strftime(buf, maxsize, fmt, (const struct tm *)tm_ptr);
}

/* ==================== stdio ==================== */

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

cm_i32 darwin_fprintf(void *stream, const char *fmt, cm_usize a1, cm_usize a2, cm_usize a3, cm_usize a4) {
    if (!fmt) return -1;
    FILE *fp = stream ? (FILE *)stream : stdout;
    return fprintf(fp, fmt, a1, a2, a3, a4);
}

static const char *normalize_win_printf_fmt(const char *fmt, char *out, cm_usize out_sz) {
    if (!fmt || !out || out_sz < 4) return fmt;
    cm_usize w = 0;
    for (const char *p = fmt; *p && w + 4 < out_sz; ) {
        if (*p == '%' && p[1] == '%') {
            out[w++] = '%'; out[w++] = '%'; p += 2;
            continue;
        }
        if (*p == '%') {
            out[w++] = *p++;
            /* Copy flags, width, precision */
            while (*p && (*p == '-' || *p == '+' || *p == ' ' || *p == '#' || *p == '0' ||
                          *p == '*' || (*p >= '0' && *p <= '9') || *p == '.') && w + 4 < out_sz) {
                out[w++] = *p++;
            }
            if (p[0] == 'l' && p[1] == 'l') {
                out[w++] = 'I'; out[w++] = '6'; out[w++] = '4';
                p += 2;
            } else if (*p == 'z' || *p == 't' || *p == 'j') {
                if (sizeof(cm_usize) == 8) {
                    out[w++] = 'I'; out[w++] = '6'; out[w++] = '4';
                }
                p++;
            } else if (*p == 'q') {
                out[w++] = 'I'; out[w++] = '6'; out[w++] = '4';
                p++;
            }
            continue;
        }
        out[w++] = *p++;
    }
    out[w] = '\0';
    return out;
}

cm_i32 darwin_sprintf(char *buf, const char *fmt, cm_usize a1, cm_usize a2, cm_usize a3, cm_usize a4) {
    if (!buf || !fmt) return -1;
    char nfmt[512];
    return sprintf(buf, normalize_win_printf_fmt(fmt, nfmt, sizeof(nfmt)), a1, a2, a3, a4);
}

cm_i32 darwin_snprintf(char *buf, cm_usize size, const char *fmt, cm_usize a1, cm_usize a2, cm_usize a3) {
    if (!buf || !fmt) return -1;
    char nfmt[512];
    return snprintf(buf, size, normalize_win_printf_fmt(fmt, nfmt, sizeof(nfmt)), a1, a2, a3);
}

static cm_i32 darwin_snprintf_common(char *buf, cm_usize size, const char *fmt,
                                     const cm_usize *reg_ints, int n_reg_ints,
                                     const cm_usize *stack_args, double fp0) {
    if (!buf || !fmt) return -1;
    char nfmt[512];
    const char *use_fmt = normalize_win_printf_fmt(fmt, nfmt, sizeof(nfmt));
    cm_u64 fp0_bits = 0;
    memcpy(&fp0_bits, &fp0, sizeof(fp0_bits));

    cm_u64 slots[8] = { 0, 0, 0, 0, 0, 0, 0, 0 };
    int first_is_fp = 0;
    int slot_idx = 0;
    int int_idx = 0;
    int fp_idx = 0;

    for (const char *p = fmt; *p && slot_idx < 8; ++p) {
        if (*p != '%') continue;
        p++;
        if (*p == '%') continue;
        /* Flags, width (including *), precision (including .*), length modifiers */
        while (*p && (*p == '-' || *p == '+' || *p == ' ' || *p == '#' || *p == '0' ||
                      *p == '*' || (*p >= '0' && *p <= '9') || *p == '.' ||
                      *p == 'l' || *p == 'h' || *p == 'z' || *p == 't' || *p == 'j' || *p == 'q')) {
            if (*p == '*' && slot_idx < 8) {
                cm_usize v = (int_idx < n_reg_ints) ? reg_ints[int_idx]
                           : (stack_args ? stack_args[int_idx - n_reg_ints] : 0);
                slots[slot_idx++] = (cm_u64)v;
                int_idx++;
            }
            p++;
        }
        if (!*p || slot_idx >= 8) break;
        if (*p == 'f' || *p == 'g' || *p == 'e' || *p == 'F' || *p == 'G' || *p == 'E') {
            if (slot_idx == 0) first_is_fp = 1;
            slots[slot_idx++] = (fp_idx == 0) ? fp0_bits : 0;
            fp_idx++;
        } else {
            cm_usize v = (int_idx < n_reg_ints) ? reg_ints[int_idx]
                       : (stack_args ? stack_args[int_idx - n_reg_ints] : 0);
            slots[slot_idx++] = (cm_u64)v;
            int_idx++;
        }
    }

    if (first_is_fp) {
        return snprintf(buf, size, use_fmt, fp0,
                        slots[1], slots[2], slots[3], slots[4], slots[5], slots[6], slots[7]);
    }
    return snprintf(buf, size, use_fmt,
                    slots[0], slots[1], slots[2], slots[3], slots[4], slots[5], slots[6], slots[7]);
}

cm_i32 darwin_snprintf_sysv(char *buf, cm_usize size, const char *fmt,
                            cm_usize int_a0, cm_usize int_a1, cm_usize int_a2,
                            const cm_usize *stack_args, double fp0) {
    cm_usize regs[3] = { int_a0, int_a1, int_a2 };
    return darwin_snprintf_common(buf, size, fmt, regs, 3, stack_args, fp0);
}

cm_i32 darwin_sprintf_chk_sysv(char *buf, cm_i32 flag, cm_usize objsize, const char *fmt,
                               cm_usize a0, cm_usize a1, const cm_usize *stack_args, double fp0) {
    (void)flag;
    cm_usize regs[2] = { a0, a1 };
    cm_usize cap = (objsize > 0 && objsize < (1u << 26)) ? objsize : 4096u;
    return darwin_snprintf_common(buf, cap, fmt, regs, 2, stack_args, fp0);
}

cm_i32 darwin_snprintf_chk_sysv(char *buf, cm_usize maxlen, cm_i32 flag, cm_usize objsize,
                                const char *fmt, cm_usize a0, const cm_usize *stack_args, double fp0) {
    (void)flag; (void)objsize;
    cm_usize regs[1] = { a0 };
    return darwin_snprintf_common(buf, maxlen, fmt, regs, 1, stack_args, fp0);
}

cm_i32 darwin_sprintf_chk(char *buf, cm_i32 flag, cm_usize objsize, const char *fmt, cm_usize a0, cm_usize a1) {
    (void)flag;
    cm_usize cap = (objsize > 0 && objsize < (1u << 26)) ? objsize : 4096u;
    return darwin_snprintf(buf, cap, fmt, a0, a1, 0);
}

cm_i32 darwin_snprintf_chk(char *buf, cm_usize maxlen, cm_i32 flag, cm_usize objsize, const char *fmt, cm_usize a0) {
    (void)flag; (void)objsize;
    return darwin_snprintf(buf, maxlen, fmt, a0, 0, 0);
}

cm_i32 darwin_sscanf(const char *str, const char *fmt, cm_usize a1, cm_usize a2, cm_usize a3, cm_usize a4) {
    if (!str || !fmt) return -1;
    return sscanf(str, fmt, (void *)a1, (void *)a2, (void *)a3, (void *)a4);
}

void *darwin_fopen(const char *path, const char *mode) {
    if (!path || !mode) return NULL;
    char wpath[MAX_PATH * 2];
    translate_darwin_to_win_path(path, wpath, sizeof(wpath));
    return (void *)fopen(wpath, mode);
}

cm_i32 darwin_fclose(void *fp) { return fp ? fclose((FILE *)fp) : -1; }
cm_usize darwin_fread(void *ptr, cm_usize size, cm_usize nmemb, void *fp) {
    return (ptr && fp) ? fread(ptr, size, nmemb, (FILE *)fp) : 0;
}
cm_usize darwin_fwrite(const void *ptr, cm_usize size, cm_usize nmemb, void *fp) {
    return (ptr && fp) ? fwrite(ptr, size, nmemb, (FILE *)fp) : 0;
}
cm_i32 darwin_fseek(void *fp, cm_i64 off, cm_i32 whence) {
    return fp ? fseek((FILE *)fp, (long)off, whence) : -1;
}
cm_i64 darwin_ftell(void *fp) { return fp ? (cm_i64)ftell((FILE *)fp) : -1; }
char  *darwin_fgets(char *s, cm_i32 size, void *fp) { return (s && fp) ? fgets(s, size, (FILE *)fp) : NULL; }
cm_i32 darwin_fputs(const char *s, void *fp) { return (s && fp) ? fputs(s, (FILE *)fp) : -1; }
cm_i32 darwin_fflush(void *fp) { return fflush((FILE *)fp); }
cm_i32 darwin_feof(void *fp) { return fp ? feof((FILE *)fp) : 1; }
cm_i32 darwin_ferror(void *fp) { return fp ? ferror((FILE *)fp) : 1; }

/* ==================== Process / Mach / Sysctl / Random ==================== */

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
    else if (strcmp(name, "hw.ncpu") == 0 || strcmp(name, "hw.logicalcpu") == 0 || strcmp(name, "hw.physicalcpu") == 0) { mib[0] = 6; mib[1] = 3; }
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

cm_u32 darwin_arc4random_uniform(cm_u32 upper_bound) {
    if (upper_bound < 2) return 0;
    cm_u32 min = (cm_u32)(-(cm_i32)upper_bound) % upper_bound;
    for (;;) {
        cm_u32 r = darwin_arc4random();
        if (r >= min) return r % upper_bound;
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

void darwin_abort(void) { darwin_exit(134); }

cm_i32 *darwin_error(void) {
    static cm_i32 fallback_errno = 0;
    return g_coxnu ? &g_coxnu->last_errno : &fallback_errno;
}

const char *darwin_getenv(const char *name) { return name ? getenv(name) : NULL; }

cm_i32 darwin_setenv(const char *name, const char *value, cm_i32 overwrite) {
    if (!name || !value) return -1;
    if (!overwrite && getenv(name) != NULL) return 0;
    return SetEnvironmentVariableA(name, value) ? 0 : -1;
}

cm_i32 darwin_unsetenv(const char *name) {
    if (!name) return -1;
    return SetEnvironmentVariableA(name, NULL) ? 0 : -1;
}

/* ==================== Memory / Strings / Sort ==================== */

void *darwin_malloc(cm_usize sz) { return malloc(sz); }
void *darwin_calloc(cm_usize n, cm_usize sz) { return calloc(n, sz); }
void *darwin_realloc(void *ptr, cm_usize sz) { return realloc(ptr, sz); }
void  darwin_free(void *ptr) { free(ptr); }

void *darwin_memcpy(void *dst, const void *src, cm_usize n) { return memcpy(dst, src, n); }
void *darwin_memmove(void *dst, const void *src, cm_usize n) { return memmove(dst, src, n); }
void *darwin_memset(void *dst, cm_i32 c, cm_usize n) { return memset(dst, c, n); }
void  darwin_bzero(void *dst, cm_usize n) { if (dst && n) memset(dst, 0, n); }
cm_i32 darwin_memcmp(const void *a, const void *b, cm_usize n) { return memcmp(a, b, n); }
void *darwin_memchr(const void *s, cm_i32 c, cm_usize n) { return memchr(s, c, n); }

cm_usize darwin_strlen(const char *s) { return s ? strlen(s) : 0; }
cm_usize darwin_strnlen(const char *s, cm_usize maxlen) {
    if (!s) return 0;
    cm_usize n = 0;
    while (n < maxlen && s[n] != '\0') n++;
    return n;
}
cm_i32 darwin_strcmp(const char *a, const char *b) { return strcmp(a, b); }
cm_i32 darwin_strncmp(const char *a, const char *b, cm_usize n) { return strncmp(a, b, n); }
cm_i32 darwin_strcasecmp(const char *a, const char *b) {
    while (*a && *b) {
        int ca = tolower((unsigned char)*a++);
        int cb = tolower((unsigned char)*b++);
        if (ca != cb) return ca - cb;
    }
    return tolower((unsigned char)*a) - tolower((unsigned char)*b);
}
cm_i32 darwin_strncasecmp(const char *a, const char *b, cm_usize n) {
    for (cm_usize i = 0; i < n; ++i) {
        int ca = tolower((unsigned char)a[i]);
        int cb = tolower((unsigned char)b[i]);
        if (ca != cb || ca == 0) return ca - cb;
    }
    return 0;
}
char *darwin_strcpy(char *dst, const char *src) { return strcpy(dst, src); }
char *darwin_strncpy(char *dst, const char *src, cm_usize n) { return strncpy(dst, src, n); }
char *darwin_strcat(char *dst, const char *src) { return strcat(dst, src); }
char *darwin_strncat(char *dst, const char *src, cm_usize n) { return strncat(dst, src, n); }
char *darwin_strchr(const char *s, cm_i32 c) { return strchr(s, c); }
char *darwin_strrchr(const char *s, cm_i32 c) { return strrchr(s, c); }
char *darwin_strstr(const char *haystack, const char *needle) { return strstr(haystack, needle); }
char *darwin_strdup(const char *s) {
    if (!s) return NULL;
    cm_usize len = strlen(s) + 1;
    char *p = (char *)malloc(len);
    if (p) memcpy(p, s, len);
    return p;
}
cm_i32 darwin_atoi(const char *s) { return s ? atoi(s) : 0; }
cm_i64 darwin_strtol(const char *s, char **endptr, cm_i32 base) { return s ? (cm_i64)strtoll(s, endptr, base) : 0; }
cm_u64 darwin_strtoul(const char *s, char **endptr, cm_i32 base) { return s ? (cm_u64)strtoull(s, endptr, base) : 0; }
double darwin_atof(const char *s) { return s ? atof(s) : 0.0; }
double darwin_strtod(const char *s, char **endptr) { return s ? strtod(s, endptr) : 0.0; }

static void *g_guest_compar = NULL;
static int host_qsort_trampoline(const void *a, const void *b) {
    if (!g_guest_compar) return 0;
    return (int)(cm_i32)(cm_isize)comac_call_sysv_imp(g_guest_compar, (void *)a, (const char *)b, 0, 0);
}

void darwin_qsort(void *base, cm_usize nmemb, cm_usize size, void *guest_compar) {
    if (!base || !guest_compar || nmemb <= 1) return;
    void *prev = g_guest_compar;
    g_guest_compar = guest_compar;
    qsort(base, nmemb, size, host_qsort_trampoline);
    g_guest_compar = prev;
}

void *darwin_bsearch(const void *key, const void *base, cm_usize nmemb, cm_usize size, void *guest_compar) {
    if (!key || !base || !guest_compar) return NULL;
    void *prev = g_guest_compar;
    g_guest_compar = guest_compar;
    void *res = bsearch(key, base, nmemb, size, host_qsort_trampoline);
    g_guest_compar = prev;
    return res;
}

/* ==================== Math (libm) ==================== */

double darwin_sin(double x) { return sin(x); }
double darwin_cos(double x) { return cos(x); }
double darwin_tan(double x) { return tan(x); }
double darwin_asin(double x) { return asin(x); }
double darwin_acos(double x) { return acos(x); }
double darwin_atan(double x) { return atan(x); }
double darwin_atan2(double y, double x) { return atan2(y, x); }
double darwin_sqrt(double x) { return sqrt(x); }
double darwin_pow(double x, double y) { return pow(x, y); }
double darwin_exp(double x) { return exp(x); }
double darwin_log(double x) { return log(x); }
double darwin_log10(double x) { return log10(x); }
double darwin_floor(double x) { return floor(x); }
double darwin_ceil(double x) { return ceil(x); }
float  darwin_floorf(float x) { return floorf(x); }
float  darwin_ceilf(float x) { return ceilf(x); }
double darwin_round(double x) { return round(x); }
double darwin_fabs(double x) { return fabs(x); }
double darwin_fmod(double x, double y) { return fmod(x, y); }

void darwin_clearerr(void *stream) {
    if (stream) clearerr((FILE *)stream);
}

cm_i32 darwin_getc(void *stream) {
    if (!stream) return EOF;
    return fgetc((FILE *)stream);
}

char *darwin_strcat_chk(char *dst, const char *src, cm_usize dstlen) {
    if (!dst || !src) return dst;
    cm_usize dlen = strlen(dst);
    cm_usize slen = strlen(src);
    if (dstlen != (cm_usize)-1 && dlen + slen + 1u > dstlen) {
        if (dlen < dstlen) {
            cm_usize avail = dstlen - dlen - 1u;
            memcpy(dst + dlen, src, avail);
            dst[dlen + avail] = '\0';
        }
        return dst;
    }
    memcpy(dst + dlen, src, slen + 1u);
    return dst;
}

char *darwin_strncat_chk(char *dst, const char *src, cm_usize n, cm_usize dstlen) {
    if (!dst || !src) return dst;
    cm_usize dlen = strlen(dst);
    cm_usize slen = 0;
    while (slen < n && src[slen]) slen++;
    if (dstlen != (cm_usize)-1 && dlen + slen + 1u > dstlen) {
        if (dlen < dstlen) slen = dstlen - dlen - 1u;
        else return dst;
    }
    memcpy(dst + dlen, src, slen);
    dst[dlen + slen] = '\0';
    return dst;
}

cm_i32 darwin_vsnprintf_chk(char *buf, cm_usize size, cm_i32 flag, cm_usize objsize, const char *fmt, void *ap) {
    (void)flag; (void)objsize;
    if (!fmt) {
        if (buf && size > 0) buf[0] = '\0';
        return 0;
    }
    char nfmt[512];
    const char *use_fmt = normalize_win_printf_fmt(fmt, nfmt, sizeof(nfmt));
#if defined(_M_AMD64) || defined(_M_X64) || defined(__x86_64__)
    typedef struct sysv_va_tag {
        cm_u32 gp_offset;
        cm_u32 fp_offset;
        cm_u8 *overflow_arg_area;
        cm_u8 *reg_save_area;
    } sysv_va_tag_t;

    cm_u64 slots[8] = { 0, 0, 0, 0, 0, 0, 0, 0 };
    double fp0 = 0.0;
    int first_is_fp = 0;
    int slot_idx = 0;

    if (ap) {
        sysv_va_tag_t va;
        memcpy(&va, ap, sizeof(va));
        for (const char *p = fmt; *p && slot_idx < 8; ++p) {
            if (*p != '%') continue;
            p++;
            if (*p == '%') continue;
            while (*p && (*p == '-' || *p == '+' || *p == ' ' || *p == '#' || *p == '0' ||
                          *p == '*' || (*p >= '0' && *p <= '9') || *p == '.' ||
                          *p == 'l' || *p == 'h' || *p == 'z' || *p == 't' || *p == 'j' || *p == 'q')) {
                if (*p == '*' && slot_idx < 8) {
                    cm_u64 v = 0;
                    if (va.gp_offset <= 40u && va.reg_save_area) {
                        memcpy(&v, va.reg_save_area + va.gp_offset, 8);
                        va.gp_offset += 8u;
                    } else if (va.overflow_arg_area) {
                        memcpy(&v, va.overflow_arg_area, 8);
                        va.overflow_arg_area += 8;
                    }
                    slots[slot_idx++] = v;
                }
                p++;
            }
            if (!*p || slot_idx >= 8) break;
            if (*p == 'f' || *p == 'g' || *p == 'e' || *p == 'F' || *p == 'G' || *p == 'E' || *p == 'a' || *p == 'A') {
                double dv = 0.0;
                if (va.fp_offset <= 160u && va.reg_save_area) {
                    memcpy(&dv, va.reg_save_area + va.fp_offset, 8);
                    va.fp_offset += 16u;
                } else if (va.overflow_arg_area) {
                    memcpy(&dv, va.overflow_arg_area, 8);
                    va.overflow_arg_area += 8;
                }
                if (slot_idx == 0) { first_is_fp = 1; fp0 = dv; }
                cm_u64 bits = 0;
                memcpy(&bits, &dv, 8);
                slots[slot_idx++] = bits;
            } else {
                cm_u64 v = 0;
                if (va.gp_offset <= 40u && va.reg_save_area) {
                    memcpy(&v, va.reg_save_area + va.gp_offset, 8);
                    va.gp_offset += 8u;
                } else if (va.overflow_arg_area) {
                    memcpy(&v, va.overflow_arg_area, 8);
                    va.overflow_arg_area += 8;
                }
                slots[slot_idx++] = v;
            }
        }
    }

    if (first_is_fp) {
        return snprintf(buf, size, use_fmt, fp0,
                        slots[1], slots[2], slots[3], slots[4], slots[5], slots[6], slots[7]);
    }
    return snprintf(buf, size, use_fmt,
                    slots[0], slots[1], slots[2], slots[3], slots[4], slots[5], slots[6], slots[7]);
#else
    return vsnprintf(buf, size, use_fmt, (va_list)ap);
#endif
}

/* ==================== Pthreads (Win32 Native) ==================== */

typedef struct darwin_thread_wrap {
    HANDLE handle;
    void  *guest_start_fn;
    void  *arg;
    void  *retval;
    int    detached;
} darwin_thread_wrap_t;

static DWORD WINAPI win32_pthread_entry(LPVOID param) {
    darwin_thread_wrap_t *tw = (darwin_thread_wrap_t *)param;
    if (tw && tw->guest_start_fn) {
        tw->retval = comac_call_sysv_imp(tw->guest_start_fn, tw->arg, NULL, 0, 0);
    }
    if (tw && tw->detached) {
        CloseHandle(tw->handle);
        free(tw);
    }
    return 0;
}

cm_i32 darwin_pthread_create(void **thread_out, const void *attr, void *guest_start_fn, void *arg) {
    (void)attr;
    if (!thread_out || !guest_start_fn) return DARWIN_EINVAL;
    darwin_thread_wrap_t *tw = (darwin_thread_wrap_t *)calloc(1, sizeof(darwin_thread_wrap_t));
    if (!tw) return DARWIN_ENOMEM;
    tw->guest_start_fn = guest_start_fn;
    tw->arg = arg;
    tw->handle = CreateThread(NULL, 0, win32_pthread_entry, tw, 0, NULL);
    if (!tw->handle) {
        free(tw);
        return DARWIN_EAGAIN;
    }
    *thread_out = tw;
    return 0;
}

cm_i32 darwin_pthread_join(void *thread, void **retval) {
    darwin_thread_wrap_t *tw = (darwin_thread_wrap_t *)thread;
    if (!tw) return DARWIN_EINVAL;
    WaitForSingleObject(tw->handle, INFINITE);
    if (retval) *retval = tw->retval;
    CloseHandle(tw->handle);
    free(tw);
    return 0;
}

cm_i32 darwin_pthread_detach(void *thread) {
    darwin_thread_wrap_t *tw = (darwin_thread_wrap_t *)thread;
    if (!tw) return DARWIN_EINVAL;
    tw->detached = 1;
    return 0;
}

void *darwin_pthread_self(void) {
    return (void *)(cm_usize)GetCurrentThreadId();
}

cm_i32 darwin_pthread_equal(void *t1, void *t2) {
    return (t1 == t2) ? 1 : 0;
}

/* Darwin pthread_mutex_t is 64B (x64) / 44B (i386); store CRITICAL_SECTION* at offset 8 */
typedef struct darwin_mutex_slot {
    cm_u64            sig;
    CRITICAL_SECTION *cs;
} darwin_mutex_slot_t;

static CRITICAL_SECTION *ensure_mutex_cs(void *mutex) {
    darwin_mutex_slot_t *slot = (darwin_mutex_slot_t *)mutex;
    if (!slot) return NULL;
    CRITICAL_SECTION *cs = (CRITICAL_SECTION *)InterlockedCompareExchangePointer(
        (volatile PVOID *)&slot->cs, NULL, NULL);
    if (cs) return cs;
    CRITICAL_SECTION *fresh = (CRITICAL_SECTION *)calloc(1, sizeof(CRITICAL_SECTION));
    if (!fresh) return NULL;
    InitializeCriticalSection(fresh);
    CRITICAL_SECTION *prev = (CRITICAL_SECTION *)InterlockedCompareExchangePointer(
        (volatile PVOID *)&slot->cs, fresh, NULL);
    if (prev != NULL) {
        DeleteCriticalSection(fresh);
        free(fresh);
        return prev;
    }
    return fresh;
}

cm_i32 darwin_pthread_mutex_init(void *mutex, const void *attr) {
    (void)attr;
    if (!mutex) return DARWIN_EINVAL;
    darwin_mutex_slot_t *slot = (darwin_mutex_slot_t *)mutex;
    slot->sig = 0x32AAABA7ull;
    slot->cs = NULL;
    return ensure_mutex_cs(mutex) ? 0 : DARWIN_ENOMEM;
}

cm_i32 darwin_pthread_mutex_destroy(void *mutex) {
    darwin_mutex_slot_t *slot = (darwin_mutex_slot_t *)mutex;
    if (!slot) return DARWIN_EINVAL;
    if (slot->cs) {
        DeleteCriticalSection(slot->cs);
        free(slot->cs);
        slot->cs = NULL;
    }
    return 0;
}

cm_i32 darwin_pthread_mutex_lock(void *mutex) {
    CRITICAL_SECTION *cs = ensure_mutex_cs(mutex);
    if (!cs) return DARWIN_EINVAL;
    EnterCriticalSection(cs);
    return 0;
}

cm_i32 darwin_pthread_mutex_trylock(void *mutex) {
    CRITICAL_SECTION *cs = ensure_mutex_cs(mutex);
    if (!cs) return DARWIN_EINVAL;
    return TryEnterCriticalSection(cs) ? 0 : 16; /* EBUSY */
}

cm_i32 darwin_pthread_mutex_unlock(void *mutex) {
    darwin_mutex_slot_t *slot = (darwin_mutex_slot_t *)mutex;
    if (!slot || !slot->cs) return DARWIN_EINVAL;
    LeaveCriticalSection(slot->cs);
    return 0;
}

cm_i32 darwin_pthread_mutexattr_init(void *attr) { (void)attr; return 0; }
cm_i32 darwin_pthread_mutexattr_destroy(void *attr) { (void)attr; return 0; }
cm_i32 darwin_pthread_mutexattr_settype(void *attr, cm_i32 type) { (void)attr; (void)type; return 0; }

typedef struct darwin_rwlock_slot {
    cm_u64  sig;
    SRWLOCK srw;
    int     is_excl;
} darwin_rwlock_slot_t;

cm_i32 darwin_pthread_rwlock_init(void *rwl, const void *attr) {
    (void)attr;
    darwin_rwlock_slot_t *s = (darwin_rwlock_slot_t *)rwl;
    if (!s) return DARWIN_EINVAL;
    s->sig = 0x2DA8B3B4ull;
    InitializeSRWLock(&s->srw);
    s->is_excl = 0;
    return 0;
}
cm_i32 darwin_pthread_rwlock_destroy(void *rwl) { (void)rwl; return 0; }
cm_i32 darwin_pthread_rwlock_rdlock(void *rwl) {
    darwin_rwlock_slot_t *s = (darwin_rwlock_slot_t *)rwl;
    if (!s) return DARWIN_EINVAL;
    AcquireSRWLockShared(&s->srw);
    return 0;
}
cm_i32 darwin_pthread_rwlock_wrlock(void *rwl) {
    darwin_rwlock_slot_t *s = (darwin_rwlock_slot_t *)rwl;
    if (!s) return DARWIN_EINVAL;
    AcquireSRWLockExclusive(&s->srw);
    s->is_excl = 1;
    return 0;
}
cm_i32 darwin_pthread_rwlock_unlock(void *rwl) {
    darwin_rwlock_slot_t *s = (darwin_rwlock_slot_t *)rwl;
    if (!s) return DARWIN_EINVAL;
    if (s->is_excl) { s->is_excl = 0; ReleaseSRWLockExclusive(&s->srw); }
    else            { ReleaseSRWLockShared(&s->srw); }
    return 0;
}

typedef struct darwin_cond_slot {
    cm_u64             sig;
    CONDITION_VARIABLE cv;
} darwin_cond_slot_t;

cm_i32 darwin_pthread_cond_init(void *cond, const void *attr) {
    (void)attr;
    darwin_cond_slot_t *s = (darwin_cond_slot_t *)cond;
    if (!s) return DARWIN_EINVAL;
    s->sig = 0x3CB0B1BBull;
    InitializeConditionVariable(&s->cv);
    return 0;
}
cm_i32 darwin_pthread_cond_destroy(void *cond) { (void)cond; return 0; }
cm_i32 darwin_pthread_cond_wait(void *cond, void *mutex) {
    darwin_cond_slot_t *s = (darwin_cond_slot_t *)cond;
    CRITICAL_SECTION *cs = ensure_mutex_cs(mutex);
    if (!s || !cs) return DARWIN_EINVAL;
    SleepConditionVariableCS(&s->cv, cs, INFINITE);
    return 0;
}
cm_i32 darwin_pthread_cond_signal(void *cond) {
    darwin_cond_slot_t *s = (darwin_cond_slot_t *)cond;
    if (!s) return DARWIN_EINVAL;
    WakeConditionVariable(&s->cv);
    return 0;
}
cm_i32 darwin_pthread_cond_broadcast(void *cond) {
    darwin_cond_slot_t *s = (darwin_cond_slot_t *)cond;
    if (!s) return DARWIN_EINVAL;
    WakeAllConditionVariable(&s->cv);
    return 0;
}

typedef struct darwin_once_slot {
    cm_isize sig;
    LONG     done;
} darwin_once_slot_t;

cm_i32 darwin_pthread_once(void *once_control, void *guest_init_fn) {
    darwin_once_slot_t *o = (darwin_once_slot_t *)once_control;
    if (!o || !guest_init_fn) return DARWIN_EINVAL;
    if (InterlockedCompareExchange(&o->done, 1, 0) == 0) {
        comac_call_sysv_imp(guest_init_fn, NULL, NULL, 0, 0);
    }
    return 0;
}

cm_i32 darwin_pthread_key_create(cm_u32 *key, void *destructor) {
    (void)destructor;
    if (!key) return DARWIN_EINVAL;
    DWORD k = TlsAlloc();
    if (k == TLS_OUT_OF_INDEXES) return DARWIN_EAGAIN;
    *key = (cm_u32)k;
    return 0;
}
cm_i32 darwin_pthread_key_delete(cm_u32 key) { return TlsFree((DWORD)key) ? 0 : DARWIN_EINVAL; }
void  *darwin_pthread_getspecific(cm_u32 key) { return TlsGetValue((DWORD)key); }
cm_i32 darwin_pthread_setspecific(cm_u32 key, const void *val) {
    return TlsSetValue((DWORD)key, (LPVOID)val) ? 0 : DARWIN_EINVAL;
}

/* ==================== dlopen / dlsym / stack protector ==================== */

static char g_dlerror_msg[256] = {0};

void *darwin_dlopen(const char *path, cm_i32 mode) {
    (void)mode;
    g_dlerror_msg[0] = '\0';
    if (!path || !path[0]) return (void *)(cm_usize)1; /* RTLD_DEFAULT handle */
    if (strncmp(path, "/System/Library/", 16) == 0 || strncmp(path, "/usr/lib/", 9) == 0) {
        return (void *)(cm_usize)1; /* Built-in CoMac system framework */
    }
    if (g_coxnu) {
        const char *loader = (g_coxnu->active_image && g_coxnu->active_image->exec_path[0])
                                 ? g_coxnu->active_image->exec_path
                                 : NULL;
        coxnu_image_t *img = coxnu_dlopen(g_coxnu, path, loader);
        if (img) {
            /* Run static initializers for dynamically opened dylib immediately */
            if (!img->inits_run) {
                img->inits_run = 1;
                char *dummy_argv[2] = { "dlopen", NULL };
                char *dummy_env[1]  = { NULL };
                char *dummy_app[1]  = { NULL };
                for (cm_u32 i = 0; i < img->init_func_count; ++i) {
                    if (img->init_funcs[i]) {
                        comac_enter_macho_main(img->init_funcs[i], 1, dummy_argv, dummy_env, dummy_app);
                    }
                }
            }
            return (void *)img;
        }
    }
    snprintf(g_dlerror_msg, sizeof(g_dlerror_msg), "dlopen(%s): image not found", path);
    return NULL;
}

void *darwin_dlsym(void *handle, const char *symbol) {
    if (!g_coxnu || !symbol) return NULL;
    g_dlerror_msg[0] = '\0';
    /* Check specific guest dylib handle first if valid */
    if (handle && handle != (void *)(cm_usize)1 && handle != (void *)(cm_isize)-2 &&
        handle != (void *)(cm_isize)-1) {
        for (cm_u32 i = 0; i < g_coxnu->loaded_image_count; ++i) {
            if (g_coxnu->loaded_images[i] == (coxnu_image_t *)handle) {
                void *p = coxnu_dlsym(g_coxnu, (const coxnu_image_t *)handle, symbol);
                if (p) return p;
                break;
            }
        }
    }
    /* Global guest dylib exports */
    void *gp = coxnu_dlsym(g_coxnu, NULL, symbol);
    if (gp) return gp;

    /* Built-in CoMac Darwin/Cocoa shims */
    if (!g_coxnu->resolve_sym) return NULL;
    void *fn = g_coxnu->resolve_sym(g_coxnu->dyld_ctx, NULL, symbol);
    if (!fn && symbol[0] != '_') {
        char buf[256];
        snprintf(buf, sizeof(buf), "_%s", symbol);
        fn = g_coxnu->resolve_sym(g_coxnu->dyld_ctx, NULL, buf);
    }
    return fn;
}

const char *darwin_dlerror(void) {
    return g_dlerror_msg[0] ? g_dlerror_msg : NULL;
}

cm_i32 darwin_dlclose(void *handle) { (void)handle; return 0; }

void darwin_stack_chk_fail(void) {
    fprintf(stderr, "[CoMac] Stack smashing detected (__stack_chk_fail)\n");
    darwin_abort();
}

void darwin_dyld_stub_binder(void) {
    /* All lazy pointers are eagerly bound at load time by coXNU */
}

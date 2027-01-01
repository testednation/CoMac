#ifndef COMAC_DARWIN_RUNTIME_H
#define COMAC_DARWIN_RUNTIME_H

#include "../kernel/coxnu.h"

/*
 * Clean-Room C11 Darwin Userland Runtime (v0.3.0):
 *   - dyld              (cached x64 SysV->Win64 trampolines, FP/NSRect ObjC ABI bridge,
 *                        dynamic _OBJC_CLASS_$_* / _OBJC_METACLASS_$_* resolution)
 *   - libSystem.B.dylib (POSIX, BSD, Mach, stdio, pthreads, math, time, string, alloc, random)
 *   - libobjc.A.dylib   (interned selectors, dynamic ClassPair, guest IMP callouts,
 *                        Clang @"literal" CFConstantString support, full ARC helpers)
 *   - CoreFoundation    (CFType/CFString/CFNumber/CFData/CFArray/CFDictionary/CFBoolean/
 *                        CFURL/CFBundle/CFPreferences/CFRunLoop)
 *   - Foundation + GCD  (NSString/NSMutableString/NSNumber/NSArray/NSMutableArray/
 *                        NSDictionary/NSMutableDictionary/NSData/NSDate/NSUserDefaults/
 *                        NSNotificationCenter/NSTimer/NSBundle/NSFileManager/NSLog +
 *                        libdispatch queues, sync/async/once/semaphores)
 *   - CoreGraphics      (ARGB32 2D software renderer, 8x8 bitmap font, CGBitmapContext,
 *                        CGColorSpace, CGImage, CGPath, CGRect geometry, CGDisplay)
 *   - QuartzCore        (CACurrentMediaTime, CATransform3D, CALayer)
 *   - AppKit            (NSApplication, NSWindow, NSView, NSButton/Checkbox, NSTextField,
 *                        NSProgressIndicator, NSSlider, NSBox, NSColor, NSFont, NSScreen,
 *                        NSAlert, NSPasteboard/Win32 Clipboard, NSMenu, NSMenuItem,
 *                        NSProcessInfo, NSApplicationMain)
 */

#define DYLD_MAX_TRAMPOLINES 16384

typedef struct dyld_cache_entry {
    const char *name;
    void       *trampoline;
} dyld_cache_entry_t;

typedef struct dyld_state {
    coxnu_alloc_exec_fn alloc_exec;
    coxnu_free_exec_fn  free_exec;
    void               *mem_ctx;
    cm_u8              *trampoline_pool;
    cm_usize            trampoline_pool_size;
    cm_usize            trampoline_used;
    dyld_cache_entry_t  cache[DYLD_MAX_TRAMPOLINES];
    cm_u32              cache_count;
} dyld_state_t;

cm_i32 dyld_init(dyld_state_t *ds, coxnu_alloc_exec_fn alloc_exec,
                 coxnu_free_exec_fn free_exec, void *mem_ctx);
void   dyld_shutdown(dyld_state_t *ds);
void  *dyld_resolve_symbol(void *ctx, const char *dylib_hint, const char *sym_name);
void  *dyld_resolve_raw_symbol(void *ctx, const char *dylib_hint, const char *sym_name, int *out_is_data);

/* ARM64 guest register frame for COXNU_ARM64_ABI_FRAME host functions (out_is_data == 2 from
 * the raw resolver). The host reads arguments and writes results in place; the interpreter copies
 * x0..x8, x20, x21 and d0..d7 back. Used for the Swift calling convention. */
typedef struct cm_arm64_frame {
    cm_u64 x[31];
    cm_u64 sp;
    double d[8];
} cm_arm64_frame_t;
typedef void (*cm_arm64_frame_fn)(cm_arm64_frame_t *f);

/* Swift ABI runtime for ARM64 guests (runtime/swift_abi.c): ABI-laid-out metadata, VWTs and the
 * metadata-instantiation entry points. Returns NULL when the symbol is not one of its own. */
void  *swift_abi_resolve_arm64(const char *sym_name, int *out_kind);

/* Non-zero when addr lies inside CoMac's own executable image (host code reached by a guest
 * through a function pointer stored in host data, e.g. a value-witness entry). */
int    cm_host_image_contains(cm_u64 addr);

/* Architecture-specific Win64 -> SysV guest callout (ObjC IMP / pthread / dispatch / qsort) */
struct objc_call_extra;
extern void *comac_call_sysv_imp3(void *imp, void *self, const char *sel, cm_usize a0, cm_usize a1, cm_usize a2);
extern void *comac_call_sysv_imp_extra(void *imp, void *self, const char *sel, cm_usize a0, cm_usize a1, cm_usize a2, struct objc_call_extra *extra);
extern void  comac_sysv_ceill(void);
extern void  comac_sysv_floorl(void);
extern void  comac_sysv_fmodl(void);
static inline void *comac_call_sysv_imp(void *imp, void *self, const char *sel, cm_usize a0, cm_usize a1) {
    return comac_call_sysv_imp3(imp, self, sel, a0, a1, 0);
}
extern void *comac_call_sysv_imp_rect(void *imp, void *self, const char *sel, const double rect[4]);

/* ==================== libSystem.B.dylib ==================== */
typedef struct darwin_dirent {
    cm_u64 d_ino;
    cm_u64 d_seekoff;
    cm_u16 d_reclen;
    cm_u16 d_namlen;
    cm_u8  d_type;
    char   d_name[256];
} darwin_dirent_t;

cm_i64 darwin_write(cm_i32 fd, const void *buf, cm_usize count);
cm_i64 darwin_read(cm_i32 fd, void *buf, cm_usize count);
cm_i64 darwin_pread(cm_i32 fd, void *buf, cm_usize count, cm_i64 offset);
cm_i64 darwin_pwrite(cm_i32 fd, const void *buf, cm_usize count, cm_i64 offset);
cm_i32 darwin_open(const char *path, cm_u32 flags, cm_u32 mode);
cm_i32 darwin_close(cm_i32 fd);
cm_i64 darwin_lseek(cm_i32 fd, cm_i64 offset, cm_i32 whence);
cm_i32 darwin_stat(const char *path, darwin_stat64_t *st);
cm_i32 darwin_fstat(cm_i32 fd, darwin_stat64_t *st);
cm_i32 darwin_mkdir(const char *path, cm_u32 mode);
cm_i32 darwin_rmdir(const char *path);
cm_i32 darwin_unlink(const char *path);
cm_i32 darwin_rename(const char *oldpath, const char *newpath);
cm_i32 darwin_ftruncate(cm_i32 fd, cm_i64 length);
char  *darwin_getcwd(char *buf, cm_usize size);
cm_i32 darwin_chdir(const char *path);
cm_i32 darwin_access(const char *path, cm_i32 mode);
cm_i32 darwin_dup(cm_i32 oldfd);
cm_i32 darwin_dup2(cm_i32 oldfd, cm_i32 newfd);
cm_i32 darwin_isatty(cm_i32 fd);
cm_i32 darwin_fcntl(cm_i32 fd, cm_i32 cmd, cm_usize arg);
cm_i64 darwin_sysconf(cm_i32 name);
void  *darwin_opendir(const char *path);
darwin_dirent_t *darwin_readdir(void *dirp);
cm_i32 darwin_closedir(void *dirp);
char  *darwin_realpath(const char *path, char *resolved);

void  *darwin_mmap(void *addr, cm_usize len, cm_i32 prot, cm_i32 flags, cm_i32 fd, cm_i64 off);
cm_i32 darwin_munmap(void *addr, cm_usize len);
cm_i32 darwin_mprotect(void *addr, cm_usize len, cm_i32 prot);

cm_i32 darwin_gettimeofday(darwin_timeval_t *tv, void *tz);
cm_i32 darwin_clock_gettime(cm_i32 clk_id, darwin_timespec_t *ts);
cm_i32 darwin_nanosleep(const darwin_timespec_t *req, darwin_timespec_t *rem);
cm_i64 darwin_time(cm_i64 *tloc);
void  *darwin_localtime_r(const cm_i64 *timer, void *result);
void  *darwin_gmtime_r(const cm_i64 *timer, void *result);
cm_usize darwin_strftime(char *buf, cm_usize maxsize, const char *fmt, const void *tm_ptr);

cm_i32 darwin_puts(const char *s);
cm_i32 darwin_putchar(cm_i32 ch);
cm_i32 darwin_printf(const char *fmt, cm_usize a1, cm_usize a2, cm_usize a3, cm_usize a4, cm_usize a5);
cm_i32 darwin_fprintf(void *stream, const char *fmt, cm_usize a1, cm_usize a2, cm_usize a3, cm_usize a4);
cm_i32 darwin_sprintf(char *buf, const char *fmt, cm_usize a1, cm_usize a2, cm_usize a3, cm_usize a4);
cm_i32 darwin_snprintf(char *buf, cm_usize size, const char *fmt, cm_usize a1, cm_usize a2, cm_usize a3);
cm_i32 darwin_snprintf_sysv(char *buf, cm_usize size, const char *fmt, cm_usize int_a0, cm_usize int_a1, cm_usize int_a2, const cm_usize *stack_args, double fp0);
cm_i32 darwin_sprintf_chk_sysv(char *buf, cm_i32 flag, cm_usize objsize, const char *fmt, cm_usize a0, cm_usize a1, const cm_usize *stack_args, double fp0);
cm_i32 darwin_snprintf_chk_sysv(char *buf, cm_usize maxlen, cm_i32 flag, cm_usize objsize, const char *fmt, cm_usize a0, const cm_usize *stack_args, double fp0);
cm_i32 darwin_sprintf_chk(char *buf, cm_i32 flag, cm_usize objsize, const char *fmt, cm_usize a0, cm_usize a1);
cm_i32 darwin_snprintf_chk(char *buf, cm_usize maxlen, cm_i32 flag, cm_usize objsize, const char *fmt, cm_usize a0);
cm_i32 darwin_sscanf(const char *str, const char *fmt, cm_usize a1, cm_usize a2, cm_usize a3, cm_usize a4);
void  *darwin_fopen(const char *path, const char *mode);
cm_i32 darwin_fclose(void *fp);
cm_usize darwin_fread(void *ptr, cm_usize size, cm_usize nmemb, void *fp);
cm_usize darwin_fwrite(const void *ptr, cm_usize size, cm_usize nmemb, void *fp);
cm_i32 darwin_fseek(void *fp, cm_i64 off, cm_i32 whence);
cm_i64 darwin_ftell(void *fp);
char  *darwin_fgets(char *s, cm_i32 size, void *fp);
cm_i32 darwin_fputs(const char *s, void *fp);
cm_i32 darwin_fflush(void *fp);
cm_i32 darwin_feof(void *fp);
cm_i32 darwin_ferror(void *fp);

cm_i32 darwin_getpid(void);
cm_i32 darwin_getppid(void);
cm_u32 darwin_getuid(void);
cm_u32 darwin_getgid(void);
cm_u32 darwin_mach_task_self(void);
cm_u32 darwin_mach_reply_port(void);
cm_u64 darwin_mach_absolute_time(void);
cm_i32 darwin_mach_timebase_info(cm_u32 *info);
cm_i32 darwin_sysctl(const cm_i32 *mib, cm_u32 namelen, void *oldp, cm_usize *oldlenp, void *newp, cm_usize newlen);
cm_i32 darwin_sysctlbyname(const char *name, void *oldp, cm_usize *oldlenp, void *newp, cm_usize newlen);
cm_i32 darwin_sysctl_kern_ostype(char *buf, cm_usize buflen);
cm_i32 darwin_getentropy(void *buf, cm_usize len);
cm_u32 darwin_arc4random(void);
void   darwin_arc4random_buf(void *buf, cm_usize len);
cm_u32 darwin_arc4random_uniform(cm_u32 upper_bound);
cm_i32 darwin_usleep(cm_u32 usec);
cm_u32 darwin_sleep(cm_u32 sec);
void   darwin_exit(cm_i32 code);
void   darwin_abort(void);
cm_i32 darwin_atexit(void (*fn)(void));
cm_i32 *darwin_error(void);
const char *darwin_getenv(const char *name);
cm_i32 darwin_setenv(const char *name, const char *value, cm_i32 overwrite);
cm_i32 darwin_unsetenv(const char *name);

void  *darwin_malloc(cm_usize sz);
void  *darwin_calloc(cm_usize n, cm_usize sz);
void  *darwin_realloc(void *ptr, cm_usize sz);
void   darwin_free(void *ptr);
void  *darwin_memcpy(void *dst, const void *src, cm_usize n);
void  *darwin_memmove(void *dst, const void *src, cm_usize n);
void  *darwin_memset(void *dst, cm_i32 c, cm_usize n);
void   darwin_bzero(void *dst, cm_usize n);
cm_i32 darwin_memcmp(const void *a, const void *b, cm_usize n);
void  *darwin_memchr(const void *s, cm_i32 c, cm_usize n);
cm_usize darwin_strlen(const char *s);
cm_usize darwin_strnlen(const char *s, cm_usize maxlen);
cm_i32 darwin_strcmp(const char *a, const char *b);
cm_i32 darwin_strncmp(const char *a, const char *b, cm_usize n);
cm_i32 darwin_strcasecmp(const char *a, const char *b);
cm_i32 darwin_strncasecmp(const char *a, const char *b, cm_usize n);
char  *darwin_strcpy(char *dst, const char *src);
char  *darwin_strncpy(char *dst, const char *src, cm_usize n);
char  *darwin_strcat(char *dst, const char *src);
char  *darwin_strncat(char *dst, const char *src, cm_usize n);
char  *darwin_strchr(const char *s, cm_i32 c);
char  *darwin_strrchr(const char *s, cm_i32 c);
char  *darwin_strstr(const char *haystack, const char *needle);
char  *darwin_strdup(const char *s);
cm_i32 darwin_atoi(const char *s);
cm_i64 darwin_strtol(const char *s, char **endptr, cm_i32 base);
cm_u64 darwin_strtoul(const char *s, char **endptr, cm_i32 base);
double darwin_atof(const char *s);
double darwin_strtod(const char *s, char **endptr);
void   darwin_qsort(void *base, cm_usize nmemb, cm_usize size, void *guest_compar);
void  *darwin_bsearch(const void *key, const void *base, cm_usize nmemb, cm_usize size, void *guest_compar);

/* Math (libm in libSystem.B.dylib) */
double darwin_sin(double x);
double darwin_cos(double x);
double darwin_tan(double x);
double darwin_asin(double x);
double darwin_acos(double x);
double darwin_atan(double x);
double darwin_atan2(double y, double x);
double darwin_sqrt(double x);
double darwin_pow(double x, double y);
double darwin_exp(double x);
double darwin_log(double x);
double darwin_log10(double x);
double darwin_floor(double x);
double darwin_ceil(double x);
float  darwin_floorf(float x);
float  darwin_ceilf(float x);
double darwin_round(double x);
double darwin_fabs(double x);
double darwin_fmod(double x, double y);
void   darwin_clearerr(void *stream);
cm_i32 darwin_getc(void *stream);
char  *darwin_strcat_chk(char *dst, const char *src, cm_usize dstlen);
char  *darwin_strncat_chk(char *dst, const char *src, cm_usize n, cm_usize dstlen);
cm_i32 darwin_vsnprintf_chk(char *buf, cm_usize size, cm_i32 flag, cm_usize objsize, const char *fmt, void *ap);

/* Pthreads (libSystem.B.dylib backed by native Win32 threads/SRWLocks/TLS) */
cm_i32 darwin_pthread_create(void **thread_out, const void *attr, void *guest_start_fn, void *arg);
cm_i32 darwin_pthread_join(void *thread, void **retval);
cm_i32 darwin_pthread_detach(void *thread);
void  *darwin_pthread_self(void);
cm_i32 darwin_pthread_equal(void *t1, void *t2);
cm_i32 darwin_pthread_mutex_init(void *mutex, const void *attr);
cm_i32 darwin_pthread_mutex_destroy(void *mutex);
cm_i32 darwin_pthread_mutex_lock(void *mutex);
cm_i32 darwin_pthread_mutex_trylock(void *mutex);
cm_i32 darwin_pthread_mutex_unlock(void *mutex);
cm_i32 darwin_pthread_mutexattr_init(void *attr);
cm_i32 darwin_pthread_mutexattr_destroy(void *attr);
cm_i32 darwin_pthread_mutexattr_settype(void *attr, cm_i32 type);
cm_i32 darwin_pthread_rwlock_init(void *rwl, const void *attr);
cm_i32 darwin_pthread_rwlock_destroy(void *rwl);
cm_i32 darwin_pthread_rwlock_rdlock(void *rwl);
cm_i32 darwin_pthread_rwlock_wrlock(void *rwl);
cm_i32 darwin_pthread_rwlock_unlock(void *rwl);
cm_i32 darwin_pthread_cond_init(void *cond, const void *attr);
cm_i32 darwin_pthread_cond_destroy(void *cond);
cm_i32 darwin_pthread_cond_wait(void *cond, void *mutex);
cm_i32 darwin_pthread_cond_signal(void *cond);
cm_i32 darwin_pthread_cond_broadcast(void *cond);
cm_i32 darwin_pthread_once(void *once_control, void *guest_init_fn);
cm_i32 darwin_pthread_key_create(cm_u32 *key, void *destructor);
cm_i32 darwin_pthread_key_delete(cm_u32 key);
void  *darwin_pthread_getspecific(cm_u32 key);
cm_i32 darwin_pthread_setspecific(cm_u32 key, const void *val);

void  *darwin_dlopen(const char *path, cm_i32 mode);
void  *darwin_dlsym(void *handle, const char *symbol);
cm_i32 darwin_dlclose(void *handle);
void   darwin_stack_chk_fail(void);
void   darwin_dyld_stub_binder(void);
void   libsystem_init_streams(void);
extern cm_usize darwin_stack_chk_guard;
extern cm_u32   darwin_mach_task_self_var;
extern void    *darwin_stdinp;
extern void    *darwin_stdoutp;
extern void    *darwin_stderrp;
typedef struct darwin_rune_locale {
    char   __magic[8];
    char   __encoding[32];
    void  *__sgetrune;
    void  *__sputrune;
    cm_i32 __invalid_rune;
    cm_u32 __runetype[256];
    cm_i32 __maplower[256];
    cm_i32 __mapupper[256];
    cm_u64 __ext_reserved[8];
} darwin_rune_locale_t;
extern darwin_rune_locale_t darwin_DefaultRuneLocale;
cm_i32 darwin_maskrune(cm_i32 c, cm_usize mask);
cm_i32 darwin_tolower_rune(cm_i32 c);
cm_i32 darwin_toupper_rune(cm_i32 c);
cm_i32 darwin_getpagesize(void);
void  *darwin_getpwuid(cm_u32 uid);
void  *darwin_getpwnam(const char *name);
cm_i32 darwin_getpwuid_r(cm_u32 uid, void *pwd, char *buf, cm_usize bufsize, void **result);

/* ==================== libobjc.A.dylib ==================== */
typedef void *cm_id;
typedef const char *cm_SEL;
typedef cm_id (*cm_IMP)(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3);

typedef struct objc_call_extra {
    double      fp[4];
    const void *stack_args;
    double      ret_fp;
    double      ret_fp1;
    cm_usize    ret_rdx;
    cm_usize    in_r9;
} objc_call_extra_t;

typedef struct objc_super {
    cm_id receiver;
    cm_id super_class;
} objc_super_t;

/* Clang @"literal" constant NSString/CFString layout */
typedef struct cf_constant_string {
    void       *isa;
    cm_usize    flags;
    const char *data;
    cm_usize    length;
} cf_constant_string_t;

extern cm_usize cm_cf_constant_string_class[4];
extern cm_u64   cm_objc_empty_cache[4];

void   objc_runtime_init(void);
void   objc_register_macho_image(coxnu_image_t *img);
cm_SEL cm_sel_registerName(const char *name);
const char *cm_sel_getName(cm_SEL sel);
cm_id  cm_objc_getClass(const char *name);
cm_id  cm_objc_lookUpClass(const char *name);
cm_id  cm_object_getClass(cm_id obj);
cm_id  cm_class_getSuperclass(cm_id cls);
const char *cm_class_getName(cm_id cls);
cm_i32 cm_objc_registerClass(const char *name);
cm_i32 cm_objc_registerSubclass(const char *name, const char *super_name);
cm_id  cm_objc_allocateClassPair(cm_id superclass, const char *name, cm_usize extra_bytes);
void   cm_objc_registerClassPair(cm_id cls);
cm_i32 cm_class_addMethod(cm_id cls, cm_SEL sel, void *guest_imp, const char *types);
void **cm_class_copyPropertyList(cm_id cls, cm_u32 *out_count);
const char *cm_property_getName(const void *prop);
const char *cm_property_getAttributes(const void *prop);
cm_i32 cm_objc_registerMethod(const char *class_name, const char *sel_name, cm_IMP imp);
cm_id  cm_objc_allocInstance(const char *class_name, cm_usize extra_bytes);
void  *cm_objc_instancePayload(cm_id obj);
const char *cm_objc_className(cm_id obj);
int    cm_objc_isKindOfClassName(cm_id obj, const char *class_name);
int    cm_objc_hasGuestMethod(cm_id obj, const char *sel_name);
void   cm_objc_sendRect(cm_id obj, const char *sel_name, const double rect[4]);
void   cm_objc_get_stats(cm_u32 *out_classes, cm_u32 *out_methods, cm_u32 *out_selectors);
cm_id  cm_objc_findAppDelegateClass(void);
int    cm_objc_isConstantString(cm_id obj);
const char *cm_objc_stringUTF8(cm_id nsstr);
const void *cm_objc_get_stack_args(void);
void       *cm_objc_get_sret_buf(void);
cm_id       cm_objc_msgSend_stret_sysv(cm_id sret_buf, cm_SEL self_as_sel, cm_usize sel_as_a0,
                                       cm_usize a0, cm_usize a1, objc_call_extra_t *extra);
double cm_objc_get_fp_arg(cm_u32 index);
void   cm_objc_set_return_double(double val);
void   cm_objc_set_return_double2(double v0, double v1);
cm_id  cm_objc_retain(cm_id obj);
void   cm_objc_release(cm_id obj);
cm_id  cm_objc_autorelease(cm_id obj);
void   cm_objc_storeStrong(cm_id *location, cm_id obj);
cm_id  cm_objc_retainAutoreleasedReturnValue(cm_id obj);
cm_id  cm_objc_autoreleaseReturnValue(cm_id obj);
cm_id  cm_objc_initWeak(cm_id *location, cm_id val);
void   cm_objc_destroyWeak(cm_id *location);
cm_id  cm_objc_loadWeakRetained(cm_id *location);
cm_id  cm_objc_opt_new(cm_id cls);
cm_id  cm_objc_opt_class(cm_id obj);
cm_id  cm_objc_opt_self(cm_id obj);
cm_i32 cm_objc_opt_respondsToSelector(cm_id obj, cm_SEL sel);
cm_id  cm_objc_alloc(cm_id cls);
cm_id  cm_objc_alloc_init(cm_id cls);
void  *cm_objc_autoreleasePoolPush(void);
void   cm_objc_autoreleasePoolPop(void *pool);
void  *cm_swift_initStaticObject(void *metadata, void *object);
cm_id  cm_objc_msgSend(cm_id self, cm_SEL sel, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3);
cm_id  cm_objc_msgSend_ex(cm_id self, cm_SEL sel, cm_usize a0, cm_usize a1, cm_usize a2, const void *stack_args);
cm_id  cm_objc_msgSend_sysv(cm_id self, cm_SEL sel, cm_usize a0, cm_usize a1, cm_usize a2, objc_call_extra_t *extra);
cm_id  cm_objc_msgSendSuper2(objc_super_t *super_info, cm_SEL sel, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3);
cm_id  cm_objc_msgSendSuper2_sysv(objc_super_t *super_info, cm_SEL sel, cm_usize a0, cm_usize a1, cm_usize a2, objc_call_extra_t *extra);

/* ==================== CoreFoundation.framework ==================== */
typedef const void *cm_CFTypeRef;
typedef cm_usize    cm_CFTypeID;
typedef cm_isize    cm_CFIndex;

extern const void *cm_kCFAllocatorDefault;
extern const void *cm_kCFAllocatorNull;
extern const void *cm_kCFBooleanTrue;
extern const void *cm_kCFBooleanFalse;
extern const void *cm_kCFNull;
extern cm_u64      cm_kCFTypeDictionaryKeyCallBacks[8];
extern cm_u64      cm_kCFTypeDictionaryValueCallBacks[8];
extern const void *cm_kCFRunLoopDefaultMode;
extern const void *cm_kCFRunLoopCommonModes;

void        cf_runtime_init(void);
cm_CFTypeRef cm_CFRetain(cm_CFTypeRef cf);
void        cm_CFRelease(cm_CFTypeRef cf);
cm_CFIndex  cm_CFGetRetainCount(cm_CFTypeRef cf);
cm_CFTypeID cm_CFGetTypeID(cm_CFTypeRef cf);
cm_u8       cm_CFEqual(cm_CFTypeRef cf1, cm_CFTypeRef cf2);
cm_usize    cm_CFHash(cm_CFTypeRef cf);

cm_CFTypeID cm_CFBooleanGetTypeID(void);
cm_u8       cm_CFBooleanGetValue(cm_CFTypeRef b);

cm_CFTypeID cm_CFStringGetTypeID(void);
cm_CFTypeRef cm_CFStringCreateWithCString(const void *alloc, const char *cstr, cm_u32 encoding);
cm_CFTypeRef cm_CFStringCreateCopy(const void *alloc, cm_CFTypeRef str);
cm_CFIndex  cm_CFStringGetLength(cm_CFTypeRef str);
cm_u8       cm_CFStringGetCString(cm_CFTypeRef str, char *buf, cm_CFIndex buf_size, cm_u32 encoding);
const char *cm_CFStringGetCStringPtr(cm_CFTypeRef str, cm_u32 encoding);
cm_CFIndex  cm_CFStringCompare(cm_CFTypeRef s1, cm_CFTypeRef s2, cm_usize options);

cm_CFTypeID cm_CFNumberGetTypeID(void);
cm_CFTypeRef cm_CFNumberCreate(const void *alloc, cm_CFIndex type, const void *value_ptr);
cm_u8       cm_CFNumberGetValue(cm_CFTypeRef num, cm_CFIndex type, void *value_ptr);

cm_CFTypeID cm_CFDataGetTypeID(void);
cm_CFTypeRef cm_CFDataCreate(const void *alloc, const cm_u8 *bytes, cm_CFIndex length);
const cm_u8 *cm_CFDataGetBytePtr(cm_CFTypeRef data);
cm_CFIndex  cm_CFDataGetLength(cm_CFTypeRef data);

cm_CFTypeID cm_CFArrayGetTypeID(void);
cm_CFTypeRef cm_CFArrayCreate(const void *alloc, const void **values, cm_CFIndex count, const void *cbs);
cm_CFTypeRef cm_CFArrayCreateMutable(const void *alloc, cm_CFIndex capacity, const void *cbs);
cm_CFIndex  cm_CFArrayGetCount(cm_CFTypeRef arr);
const void *cm_CFArrayGetValueAtIndex(cm_CFTypeRef arr, cm_CFIndex idx);
void        cm_CFArrayAppendValue(void *arr, const void *val);
void        cm_CFArrayRemoveValueAtIndex(void *arr, cm_CFIndex idx);

cm_CFTypeID cm_CFDictionaryGetTypeID(void);
cm_CFTypeRef cm_CFDictionaryCreate(const void *alloc, const void **keys, const void **values, cm_CFIndex count, const void *kcbs, const void *vcbs);
cm_CFTypeRef cm_CFDictionaryCreateMutable(const void *alloc, cm_CFIndex capacity, const void *kcbs, const void *vcbs);
cm_CFIndex  cm_CFDictionaryGetCount(cm_CFTypeRef dict);
const void *cm_CFDictionaryGetValue(cm_CFTypeRef dict, const void *key);
cm_u8       cm_CFDictionaryContainsKey(cm_CFTypeRef dict, const void *key);
void        cm_CFDictionarySetValue(void *dict, const void *key, const void *val);
void        cm_CFDictionaryRemoveValue(void *dict, const void *key);

cm_CFTypeRef cm_CFURLCreateWithFileSystemPath(const void *alloc, cm_CFTypeRef path, cm_CFIndex style, cm_u8 is_dir);
cm_u8       cm_CFURLGetFileSystemRepresentation(cm_CFTypeRef url, cm_u8 resolve, cm_u8 *buf, cm_CFIndex max_buf);
cm_CFTypeRef cm_CFBundleGetMainBundle(void);
cm_CFTypeRef cm_CFBundleCopyBundleURL(cm_CFTypeRef bundle);
cm_CFTypeRef cm_CFBundleGetInfoDictionary(cm_CFTypeRef bundle);

cm_CFTypeRef cm_CFPreferencesCopyAppValue(cm_CFTypeRef key, cm_CFTypeRef app_id);
void        cm_CFPreferencesSetAppValue(cm_CFTypeRef key, cm_CFTypeRef val, cm_CFTypeRef app_id);
cm_u8       cm_CFPreferencesAppSynchronize(cm_CFTypeRef app_id);

double      cm_CFAbsoluteTimeGetCurrent(void);
void       *cm_CFRunLoopGetMain(void);
void       *cm_CFRunLoopGetCurrent(void);
void        cm_CFRunLoopRun(void);
cm_i32      cm_CFRunLoopRunInMode(cm_CFTypeRef mode, double seconds, cm_u8 return_after_source);
void        cm_CFRunLoopStop(void *rl);
void        cm_CFRunLoopAddSource(void *rl, void *src, cm_CFTypeRef mode);
void        cm_CFRunLoopRemoveSource(void *rl, void *src, cm_CFTypeRef mode);
void        cm_CFRunLoopAddTimer(void *rl, void *timer, cm_CFTypeRef mode);
void        cm_CFRunLoopRemoveTimer(void *rl, void *timer, cm_CFTypeRef mode);
void       *cm_CFRunLoopTimerCreate(const void *alloc, double fire_date, double interval, cm_usize flags, cm_CFIndex order, void *guest_cb, void *ctx);
void        cm_CFRunLoopTimerInvalidate(void *timer);

/* ==================== Foundation.framework & libdispatch ==================== */
void   foundation_register_objc_classes(void);
void   cm_NSLog(cm_id fmt_nsstr, cm_usize a0, cm_usize a1, cm_usize a2);
void   foundation_tick_timers(void);

extern cm_u64 cm_dispatch_main_q[8];
void  *cm_dispatch_get_main_queue(void);
void  *cm_dispatch_get_global_queue(cm_isize identifier, cm_usize flags);
void  *cm_dispatch_queue_create(const char *label, void *attr);
void   cm_dispatch_sync_f(void *queue, void *ctx, void *guest_work);
void   cm_dispatch_async_f(void *queue, void *ctx, void *guest_work);
void   cm_dispatch_once_f(cm_isize *predicate, void *ctx, void *guest_fn);
cm_u64 cm_dispatch_time(cm_u64 when, cm_i64 delta_ns);
void   cm_dispatch_after_f(cm_u64 when, void *queue, void *ctx, void *guest_work);
void  *cm_dispatch_semaphore_create(cm_isize value);
cm_isize cm_dispatch_semaphore_wait(void *dsema, cm_u64 timeout);
cm_isize cm_dispatch_semaphore_signal(void *dsema);
void   cm_dispatch_release(void *obj);
void   cm_dispatch_retain(void *obj);

/* ==================== CoreGraphics ==================== */
typedef struct cg_point { double x, y; } cg_point_t;
typedef struct cg_size  { double width, height; } cg_size_t;
typedef struct cg_rect  { cg_point_t origin; cg_size_t size; } cg_rect_t;

typedef struct cg_context {
    cm_u32  window_id;
    cm_u32 *pixels;
    cm_u32  width;
    cm_u32  height;
    cm_u32  stride_pixels;
    cm_u32  fill_argb;
    cm_u32  stroke_argb;
    double  alpha;
    double  line_width;
    int     owns_pixels;
} cg_context_t;

extern const cg_rect_t  cm_CGRectZero;
extern const cg_point_t cm_CGPointZero;
extern const cg_size_t  cm_CGSizeZero;

void cm_CGContextSetRGBFillColor(cg_context_t *ctx, cm_u32 r8, cm_u32 g8, cm_u32 b8, cm_u32 a8);
void cm_CGContextSetRGBStrokeColor(cg_context_t *ctx, cm_u32 r8, cm_u32 g8, cm_u32 b8, cm_u32 a8);
void cm_CGContextFillRect(cg_context_t *ctx, cm_i32 x, cm_i32 y, cm_u32 w, cm_u32 h);
void cm_CGContextStrokeRect(cg_context_t *ctx, cm_i32 x, cm_i32 y, cm_u32 w, cm_u32 h);
void cm_CGContextFillRoundedRect(cg_context_t *ctx, cm_i32 x, cm_i32 y, cm_u32 w, cm_u32 h, cm_u32 radius);
void cm_CGContextStrokeRoundedRect(cg_context_t *ctx, cm_i32 x, cm_i32 y, cm_u32 w, cm_u32 h, cm_u32 radius);
void cm_CGContextFillCircle(cg_context_t *ctx, cm_i32 cx, cm_i32 cy, cm_i32 radius);
void cm_CGContextDrawLine(cg_context_t *ctx, cm_i32 x0, cm_i32 y0, cm_i32 x1, cm_i32 y1);
void cm_CGContextDrawText(cg_context_t *ctx, cm_i32 x, cm_i32 y, const char *text, cm_u32 argb);
void cm_CGContextDrawTextScaled(cg_context_t *ctx, cm_i32 x, cm_i32 y, const char *text, cm_u32 argb, cm_u32 scale);

/* Standard Apple CoreGraphics C APIs */
void *cm_CGColorSpaceCreateDeviceRGB(void);
void *cm_CGColorSpaceCreateSRGB(void);
void  cm_CGColorSpaceRelease(void *cs);
cg_context_t *cm_CGBitmapContextCreate(void *data, cm_usize width, cm_usize height,
                                       cm_usize bits_per_comp, cm_usize bytes_per_row,
                                       void *colorspace, cm_u32 bitmap_info);
void *cm_CGBitmapContextGetData(cg_context_t *ctx);
cm_usize cm_CGBitmapContextGetWidth(cg_context_t *ctx);
cm_usize cm_CGBitmapContextGetHeight(cg_context_t *ctx);
cm_usize cm_CGBitmapContextGetBytesPerRow(cg_context_t *ctx);
void *cm_CGBitmapContextCreateImage(cg_context_t *ctx);
void  cm_CGContextRelease(cg_context_t *ctx);
void  cm_CGContextSaveGState(cg_context_t *ctx);
void  cm_CGContextRestoreGState(cg_context_t *ctx);
void  cm_CGContextSetAlpha(cg_context_t *ctx, double alpha);
void  cm_CGContextSetLineWidth(cg_context_t *ctx, double width);
cm_usize cm_CGImageGetWidth(void *img);
cm_usize cm_CGImageGetHeight(void *img);
cm_usize cm_CGImageGetBytesPerRow(void *img);
void  cm_CGImageRelease(void *img);
void *cm_CGPathCreateMutable(void);
void *cm_CGPathCreateWithRect(const cg_rect_t *rect, const void *transform);
void *cm_CGPathCreateWithRoundedRect(const cg_rect_t *rect, double cw, double ch, const void *transform);
void  cm_CGPathMoveToPoint(void *path, const void *m, double x, double y);
void  cm_CGPathAddLineToPoint(void *path, const void *m, double x, double y);
void  cm_CGPathCloseSubpath(void *path);
void  cm_CGPathRelease(void *path);
cm_u8 cm_CGRectContainsPoint(cg_rect_t rect, cg_point_t pt);
cm_u8 cm_CGRectIntersectsRect(cg_rect_t r1, cg_rect_t r2);
cm_u8 cm_CGRectEqualToRect(cg_rect_t r1, cg_rect_t r2);
cm_u8 cm_CGRectIsEmpty(cg_rect_t r);
cm_u8 cm_CGRectContainsRect(cg_rect_t r1, cg_rect_t r2);
cg_rect_t cm_CGRectInset(cg_rect_t r, double dx, double dy);
cg_rect_t cm_CGRectIntersection(cg_rect_t a, cg_rect_t b);
void cm_CGRectDivide(cg_rect_t r, cg_rect_t *slice, cg_rect_t *rem, double amount, cm_u32 edge);
cm_u32 cm_CGMainDisplayID(void);
cm_usize cm_CGDisplayPixelsWide(cm_u32 display);
cm_usize cm_CGDisplayPixelsHigh(cm_u32 display);

/* ==================== QuartzCore.framework ==================== */
typedef struct ca_transform3d {
    double m11, m12, m13, m14;
    double m21, m22, m23, m24;
    double m31, m32, m33, m34;
    double m41, m42, m43, m44;
} ca_transform3d_t;

extern const ca_transform3d_t cm_CATransform3DIdentity;

void   quartzcore_register_objc_classes(void);
double cm_CACurrentMediaTime(void);
ca_transform3d_t cm_CATransform3DMakeTranslation(double tx, double ty, double tz);
ca_transform3d_t cm_CATransform3DMakeScale(double sx, double sy, double sz);

/* ==================== AppKit.framework ==================== */
typedef struct ns_window {
    cm_u32       window_id;
    cm_u32       width;
    cm_u32       height;
    cg_context_t cg;
    cm_u32       is_open;
    char         title[COMAC_MAX_TITLE];
} ns_window_t;

void         nib_register_objc_classes(void);
void         cxx_blocks_register_objc_classes(void);
void         media_gpu_register_objc_classes(void);
void         appkit_register_objc_classes(void);
void         appkit_drawing_register_objc_classes(void);
void         appkit_gfx_push(cg_context_t *cg, cm_i32 ox, cm_i32 oy, cm_i32 vh);
void         appkit_gfx_pop(void);
void         appkit_gfx_set_flipped(int flipped);
void         appkit_gfx_set_fill(cm_u32 argb);
void         appkit_gfx_set_stroke(cm_u32 argb);
void         appkit_gfx_set_text_pos(double x, double y);
void         appkit_gfx_get_text_pos(double *out_x, double *out_y);
void         appkit_gfx_translate_ctm(double tx, double ty);
void         appkit_gfx_save_gstate(void);
void         appkit_gfx_restore_gstate(void);
void         appkit_gfx_fill_rect_ns(double x, double y, double w, double h, cm_u32 argb, int use_argb);
void         appkit_gfx_draw_glyphs(cg_context_t *cg, const cm_u16 *glyphs, const double *positions, cm_usize count, double font_size);
void         cm_CGContextSetRGBFillColor_apple(cg_context_t *ctx, double r, double g, double b, double a);
void         cm_CGContextSetRGBStrokeColor_apple(cg_context_t *ctx, double r, double g, double b, double a);
void         cm_CGContextFillRect_apple(cg_context_t *ctx, cg_rect_t rect);
void         cm_CGContextStrokeRect_apple(cg_context_t *ctx, cg_rect_t rect);
void         cm_CGContextClearRect_apple(cg_context_t *ctx, cg_rect_t rect);
void         appkit_render_extended_view(cg_context_t *cg, cm_id view_obj, cm_i32 vx, cm_i32 vy, cm_i32 vw, cm_i32 vh);
int          appkit_render_gpu_view(cg_context_t *cg, cm_id view_obj, cm_i32 vx, cm_i32 vy, cm_i32 vw, cm_i32 vh);
int          appkit_hit_test_extended_view(cm_id view_obj, cm_i32 vx, cm_i32 vy, cm_i32 click_x, cm_i32 click_y);
void         cm_NSRectFill(cg_rect_t rect);
void         cm_NSRectFillList(const cg_rect_t *rects, cm_isize count);
void         cm_NSRectFillListWithColors(const cg_rect_t *rects, cm_id *colors, cm_isize count);
void         cm_NSRectFillListWithColorsUsingOperation(const cg_rect_t *rects, cm_id *colors, cm_isize count, cm_usize op);
void         cm_NSRectFillListWithGrays(const cg_rect_t *rects, const double *grays, cm_isize count);
void         appkit_queue_simulated_click(cm_i32 x, cm_i32 y);
void         appkit_queue_simulated_text(const char *text);
cm_i32       cm_NSApplicationMain(cm_i32 argc, const char **argv);
ns_window_t *cm_NSWindow_Create(const char *title, cm_u32 width, cm_u32 height);
void         cm_NSWindow_SetTitle(ns_window_t *win, const char *title);
cm_i32       cm_NSWindow_Resize(ns_window_t *win, cm_u32 width, cm_u32 height);
void         cm_NSWindow_Show(ns_window_t *win);
cg_context_t *cm_NSWindow_GetCGContext(ns_window_t *win);
void         cm_NSWindow_Flush(ns_window_t *win);
void         cm_NSWindow_FlushRect(ns_window_t *win, cm_u32 x, cm_u32 y, cm_u32 w, cm_u32 h);
void         cm_NSWindow_Close(ns_window_t *win);
cm_i32       cm_NSApp_PollEvent(coinput_event_t *out_ev);
void         cm_NSApp_RunLoopOnce(cm_u32 sleep_ms);
cm_i32       cm_NSApp_IsHeadless(void);

const char  *darwin_dlerror(void);
void         cm_CGContextClear(cg_context_t *ctx, cm_u32 argb);

/* ==================== Blocks, Block-GCD & C++ / Itanium ABI ==================== */
extern cm_usize cm_ns_concrete_stack_block[32];
extern cm_usize cm_ns_concrete_global_block[32];
extern cm_usize cm_ns_concrete_malloc_block[32];
void  *cm_Block_copy(const void *aBlock);
void   cm_Block_release(const void *aBlock);
void   cm_Block_object_assign(void *destArg, const void *object, cm_i32 flags);
void   cm_Block_object_dispose(const void *object, cm_i32 flags);
void   cm_block_invoke_void(void *block);

void   cm_dispatch_sync(void *queue, void *block);
void   cm_dispatch_async(void *queue, void *block);
void   cm_dispatch_once(cm_i64 *predicate, void *block);
void   cm_dispatch_after(cm_u64 when, void *queue, void *block);
void   cm_dispatch_apply(cm_usize iterations, void *queue, void *block);
void  *cm_dispatch_group_create(void);
void   cm_dispatch_group_enter(void *group);
void   cm_dispatch_group_leave(void *group);
void   cm_dispatch_group_async(void *group, void *queue, void *block);
cm_isize cm_dispatch_group_wait(void *group, cm_u64 timeout);
void   cm_dispatch_group_notify(void *group, void *queue, void *block);

extern cm_usize cm_cxx_vtable_class_type_info[8];
extern cm_usize cm_cxx_vtable_si_class_type_info[8];
extern cm_usize cm_cxx_vtable_vmi_class_type_info[8];
extern cm_usize cm_cxx_std_nothrow_obj[2];
void  *cm_cxx_new(cm_usize sz);
void  *cm_cxx_new_nothrow(cm_usize sz, const void *nt);
void   cm_cxx_delete(void *p);
void   cm_cxx_delete_sized(void *p, cm_usize sz);
cm_i32 cm_cxa_guard_acquire(cm_u64 *guard);
void   cm_cxa_guard_release(cm_u64 *guard);
void   cm_cxa_guard_abort(cm_u64 *guard);
cm_i32 cm_cxa_atexit(void *fn, void *arg, void *dso);
void   cm_cxa_finalize(void *dso);
void   cm_cxa_pure_virtual(void);
void  *cm_cxa_allocate_exception(cm_usize thrown_size);
void   cm_cxa_free_exception(void *thrown_obj);
void   cm_cxa_throw(void *thrown_obj, void *tinfo, void *dest);
void  *cm_cxa_begin_catch(void *exc);
void   cm_cxa_end_catch(void);
void   cm_unwind_resume(void *exc);
cm_i32 cm_gxx_personality_v0(cm_i32 ver, cm_i32 act, cm_u64 cls, void *ue, void *ctx);
void   cm_std_terminate(void);
void   cm_libcxx_mutex_lock(void *m);
void   cm_libcxx_mutex_unlock(void *m);
void   cm_libcxx_mutex_dtor(void *m);
cm_i64 cm_libcxx_steady_clock_now(void);
cm_usize cm_libcxx_next_prime(cm_usize n);
cm_i32 cm_objc_sync_enter(cm_id obj);
cm_i32 cm_objc_sync_exit(cm_id obj);
void   cm_objc_exception_throw(cm_id exc);
cm_id  cm_objc_begin_catch(void *exc);
void   cm_objc_end_catch(void);

/* ==================== CoreText, ImageIO, Metal & OpenGL ==================== */
cm_i32        cm_CGContextMeasureTextTrueType(const char *text, int pt_size, int bold);
int           cm_CGContextDrawTextTrueType(cg_context_t *ctx, cm_i32 x, cm_i32 y, const char *text,
                                           cm_u32 argb, const char *font_name, int pt_size, int bold);
void         *cm_CTFontCreateWithName(void *cf_name, double size, const void *matrix);
double        cm_CTFontGetSize(void *font);
void         *cm_CTLineCreateWithAttributedString(void *str_or_attr);
void          cm_CTLineDraw(void *line, cg_context_t *ctx);
double        cm_CTLineGetTypographicBounds(void *line, double *ascent, double *descent, double *leading);

cg_context_t *cm_decode_image_bytes(const cm_u8 *data, cm_usize size);
void         *cm_CGImageSourceCreateWithData(void *data_obj, void *opts);
void         *cm_CGImageSourceCreateWithURL(void *url_or_str, void *opts);
cm_usize      cm_CGImageSourceGetCount(void *src);
void         *cm_CGImageSourceCreateImageAtIndex(void *src, cm_usize idx, void *opts);

cm_id         cm_MTLCreateSystemDefaultDevice(void);
cm_id         cm_MTLCopyAllDevices(void);

void          cm_glViewport(cm_i32 x, cm_i32 y, cm_i32 w, cm_i32 h);
void          cm_glClearColor(float r, float g, float b, float a);
void          cm_glClear(cm_u32 mask);
void          cm_glMatrixMode(cm_u32 mode);
void          cm_glLoadIdentity(void);
void          cm_glTranslatef(float x, float y, float z);
void          cm_glScalef(float x, float y, float z);
void          cm_glRotatef(float deg, float x, float y, float z);
void          cm_glColor3f(float r, float g, float b);
void          cm_glColor4f(float r, float g, float b, float a);
void          cm_glBegin(cm_u32 mode);
void          cm_glVertex2f(float x, float y);
void          cm_glVertex3f(float x, float y, float z);
void          cm_glEnd(void);
void          cm_glFlush(void);
const char   *cm_glGetString(cm_u32 name);

/* ==================== Swift 5 ABI Runtime (swift_shim.c) ==================== */
void         *swift_shim_resolve_symbol(const char *sym_name, int *out_is_data, const char **out_name);
void          swift_register_objc_classes(void);
void         *cm_swift_allocObject(void *metadata, cm_usize required_size, cm_usize align_mask);
void         *cm_swift_retain(void *object);
void          cm_swift_release(void *object);
cm_u8         cm_swift_isUniquelyReferenced_nonNull_native(void *object);
void         *cm_swift_weakInit(void **ref, void *value);
void         *cm_swift_weakLoadStrong(void **ref);
void          cm_swift_weakDestroy(void **ref);
cm_id         cm_swift_string_bridge_to_objc(cm_u64 w0, cm_u64 w1);
cm_isize      cm_swift_string_count(cm_u64 w0, cm_u64 w1);

/* ==================== AVFoundation / CoreMedia / CoreVideo / CoreAudio ==================== */
typedef struct cm_time {
    cm_i64 value;
    cm_i32 timescale;
    cm_u32 flags;
    cm_i64 epoch;
} cm_time_t;

void         *avfoundation_shim_resolve_symbol(const char *sym_name, int *out_is_data, const char **out_name);
void          avfoundation_register_objc_classes(void);
int           appkit_render_av_view(cg_context_t *cg, cm_id view_obj,
                                    cm_i32 vx, cm_i32 vy, cm_i32 vw, cm_i32 vh);
cm_time_t     cm_CMTimeMake(cm_i64 value, cm_i32 timescale);
cm_time_t     cm_CMTimeAdd(cm_time_t a, cm_time_t b);
double        cm_CMTimeGetSeconds(cm_time_t t);
cm_i32        cm_CVPixelBufferCreate(void *alloc, cm_usize width, cm_usize height, cm_u32 pixel_fmt,
                                     void *attrs, void **out_pb);
cm_usize      cm_CVPixelBufferGetWidth(void *pb_ptr);
cm_usize      cm_CVPixelBufferGetHeight(void *pb_ptr);
void         *cm_CVPixelBufferGetBaseAddress(void *pb_ptr);
void          cm_CVPixelBufferRelease(void *pb_ptr);
int           cm_av_media_foundation_available(void);

/* ==================== Direct3D 11 Backend & MSL->HLSL Transpiler ==================== */
cm_usize      cm_msl_to_hlsl(const char *msl_src, char *out_hlsl, cm_usize out_cap);
int           cm_d3d11_init(void);
int           cm_d3d11_is_available(void);
int           cm_d3d11_compute_available(void);
const char   *cm_d3d11_backend_name(void);
void         *cm_d3d11_compile_msl_pipeline(const char *msl_src, const char *vs_name, const char *ps_name,
                                            int *out_custom_compiled);
void         *cm_d3d11_compile_compute_msl(const char *msl_src, const char *fn_name,
                                           int *out_custom_compiled);
int           cm_d3d11_dispatch_compute_u32(void *cs_pso_ptr, const cm_u32 *in_buf, cm_u32 *out_buf,
                                            cm_usize count, const float params[4]);
int           cm_d3d11_render_triangles_ex(cg_context_t *fb, cm_u32 clear_argb,
                                           const float *verts, cm_usize vert_count,
                                           const float uniform_tint[4], const float uniform_params[4],
                                           void *custom_pso_ptr, cg_context_t *src_tex);
int           cm_d3d11_render_triangles_pso(cg_context_t *fb, cm_u32 clear_argb,
                                            const float *verts, cm_usize vert_count,
                                            const float uniform_tint[4], const float uniform_params[4],
                                            void *custom_pso_ptr);
int           cm_d3d11_render_triangles(cg_context_t *fb, cm_u32 clear_argb,
                                        const float *verts, cm_usize vert_count,
                                        const float uniform_tint[4], const float uniform_params[4]);
int           cm_d3d11_swapchain_available(void);
void         *cm_d3d11_swapchain_create(void *hwnd_ptr, cm_u32 width, cm_u32 height);
int           cm_d3d11_swapchain_present_pixels(void *sc_wrap, const cm_u32 *pixels,
                                                cm_u32 width, cm_u32 height, cm_u32 stride_bytes);
void          cm_d3d11_swapchain_destroy(void *sc_wrap);
int           cm_av_source_reader_available(void);

/* ==================== SwiftUI, Combine & Swift Foundation (swiftui_shim.c) ==================== */
void         *swiftui_shim_resolve_symbol(const char *sym_name, int *out_is_data, const char **out_name);
void          swiftui_register_objc_classes(void);
int           appkit_render_swiftui_view(cg_context_t *cg, cm_id view_obj,
                                         cm_i32 vx, cm_i32 vy, cm_i32 vw, cm_i32 vh);
int           appkit_hit_test_swiftui_view(cm_id view_obj, cm_i32 click_x, cm_i32 click_y);

/* ==================== Networking, Security/Keychain, JSON & Desktop Services ==================== */
void         *network_security_shim_resolve_symbol(const char *sym_name, int *out_is_data, const char **out_name);
void          network_security_register_objc_classes(void);
extern const char *cm_kSecAttrService;
extern const char *cm_kSecAttrAccount;
extern const char *cm_kSecValueData;
cm_i32        cm_SecItemAdd(void *attrs_dict, void **result);
cm_i32        cm_SecItemCopyMatching(void *query_dict, void **result);
cm_i32        cm_SecItemDelete(void *query_dict);
cm_i32        cm_SecRandomCopyBytes(void *rnd, cm_usize count, void *bytes);
void         *cm_CMSampleBufferGetImageBuffer(void *sbuf);

/* ==================== WebKit, CoreData, SQLite3 & Foundation Extras (webkit_coredata_shim.c) ==================== */
void         *webkit_coredata_shim_resolve_symbol(const char *sym_name, int *out_is_data, const char **out_name);
void          webkit_coredata_register_objc_classes(void);
int           appkit_render_webkit_view(cg_context_t *cg, cm_id view_obj,
                                        cm_i32 vx, cm_i32 vy, cm_i32 vw, cm_i32 vh);
int           cm_sqlite3_open(const char *filename, void **ppDb);
int           cm_sqlite3_close(void *db);
int           cm_sqlite3_exec(void *db, const char *sql, void *cb, void *arg, char **errmsg);
int           cm_sqlite3_prepare_v2(void *db, const char *zSql, int nByte, void **ppStmt, const char **pzTail);
int           cm_sqlite3_step(void *stmt);
int           cm_sqlite3_finalize(void *stmt);
const char   *cm_sqlite3_column_text(void *stmt, int iCol);
int           cm_sqlite3_column_int(void *stmt, int iCol);
const char   *cm_sqlite3_libversion(void);

/* ==================== Extended Cocoa / AppKit / Foundation (cocoa_extended_shim.c) ==================== */
void         *cocoa_extended_shim_resolve_symbol(const char *sym_name, int *out_is_data, const char **out_name);
void          cocoa_extended_register_objc_classes(void);
int           appkit_render_cocoa_extended_view(cg_context_t *cg, cm_id view_obj,
                                                cm_i32 vx, cm_i32 vy, cm_i32 vw, cm_i32 vh);
int           appkit_hit_test_cocoa_extended_view(cm_id view_obj, cm_i32 vx, cm_i32 vy,
                                                  cm_i32 vw, cm_i32 vh,
                                                  cm_i32 click_x, cm_i32 click_y);
cm_u32        cocoa_extended_status_item_count(void);
void          appkit_render_status_bar_strip(cg_context_t *cg, cm_u32 win_w, cm_u32 bar_h);
void          appkit_render_view_subtree(cg_context_t *cg, cm_id view_obj,
                                         cm_i32 parent_x, cm_i32 parent_y, cm_i32 parent_h);

/* ==================== ProApps / Final Cut Pro macOS 15 Shims (proapps_*_shim.c) ==================== */
void         *proapps_media_shim_resolve_symbol(const char *sym_name, int *out_is_data, const char **out_name);
void          proapps_register_objc_classes(void);
void         *proapps_swift_cxx_shim_resolve_symbol(const char *sym_name, int *out_is_data, const char **out_name);
void          proapps_swift_cxx_init(void);
void         *proapps_swift_default_metadata(void);
void          swift_string_extract_cstr(cm_u64 w0, cm_u64 w1, char *buf, cm_usize cap);
cm_id         cm_plist_parse_file(const char *host_path);
const char   *cm_objc_classImagePath(cm_id cls);
void         *cm_objc_guestClassPtr(cm_id obj_or_cls);
int           cm_objc_setIvarByName(cm_id obj, const char *ivar_name, cm_id val);
void          cm_objc_dump_recent_calls(void);

#endif /* COMAC_DARWIN_RUNTIME_H */

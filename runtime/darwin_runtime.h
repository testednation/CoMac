#ifndef COMAC_DARWIN_RUNTIME_H
#define COMAC_DARWIN_RUNTIME_H

#include "../kernel/coxnu.h"

/*
 * Clean-Room C11 Darwin Userland Runtime (v0.2.1):
 *   - dyld symbol resolver (cached x64 SysV->Win64 trampolines + objc_msgSend/snprintf ABI bridges)
 *   - libSystem.B.dylib (POSIX/BSD/Mach/stdio/string/alloc/math/random APIs)
 *   - libobjc.A.dylib   (interned selectors, dynamic class pairs, guest IMP callouts, NSString, ARC)
 *   - CoreGraphics      (ARGB32 2D software renderer with real 8x8 ASCII bitmap font & alpha blending)
 *   - AppKit            (Full Cocoa NSApplication/NSWindow/NSView/NSButton/NSTextField/NSMenu/NSProcessInfo)
 */

#define DYLD_MAX_TRAMPOLINES 256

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

/* Architecture-specific Win64 -> SysV guest ObjC IMP callout */
extern void *comac_call_sysv_imp(void *imp, void *self, const char *sel, cm_usize a0, cm_usize a1);

/* --- libSystem.B.dylib clean-room exports --- */
cm_i64 darwin_write(cm_i32 fd, const void *buf, cm_usize count);
cm_i64 darwin_read(cm_i32 fd, void *buf, cm_usize count);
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
void  *darwin_mmap(void *addr, cm_usize len, cm_i32 prot, cm_i32 flags, cm_i32 fd, cm_i64 off);
cm_i32 darwin_munmap(void *addr, cm_usize len);
cm_i32 darwin_mprotect(void *addr, cm_usize len, cm_i32 prot);
cm_i32 darwin_gettimeofday(darwin_timeval_t *tv, void *tz);
cm_i32 darwin_puts(const char *s);
cm_i32 darwin_putchar(cm_i32 ch);
cm_i32 darwin_printf(const char *fmt, cm_usize a1, cm_usize a2, cm_usize a3, cm_usize a4, cm_usize a5);
cm_i32 darwin_snprintf(char *buf, cm_usize size, const char *fmt, cm_usize a1, cm_usize a2, cm_usize a3);
cm_i32 darwin_snprintf_sysv(char *buf, cm_usize size, const char *fmt, cm_usize int_a0, cm_usize int_a1, double fp0);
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
cm_i32 darwin_usleep(cm_u32 usec);
cm_u32 darwin_sleep(cm_u32 sec);
void   darwin_exit(cm_i32 code);
void   darwin_abort(void);
cm_i32 darwin_atexit(void (*fn)(void));
cm_i32 *darwin_error(void);
const char *darwin_getenv(const char *name);
void  *darwin_malloc(cm_usize sz);
void  *darwin_calloc(cm_usize n, cm_usize sz);
void  *darwin_realloc(void *ptr, cm_usize sz);
void   darwin_free(void *ptr);
void  *darwin_memcpy(void *dst, const void *src, cm_usize n);
void  *darwin_memmove(void *dst, const void *src, cm_usize n);
void  *darwin_memset(void *dst, cm_i32 c, cm_usize n);
cm_i32 darwin_memcmp(const void *a, const void *b, cm_usize n);
cm_usize darwin_strlen(const char *s);
cm_usize darwin_strnlen(const char *s, cm_usize maxlen);
cm_i32 darwin_strcmp(const char *a, const char *b);
cm_i32 darwin_strncmp(const char *a, const char *b, cm_usize n);
char  *darwin_strcpy(char *dst, const char *src);
char  *darwin_strncpy(char *dst, const char *src, cm_usize n);
char  *darwin_strchr(const char *s, cm_i32 c);
char  *darwin_strstr(const char *haystack, const char *needle);
char  *darwin_strdup(const char *s);
cm_i32 darwin_atoi(const char *s);
double darwin_atof(const char *s);
double darwin_strtod(const char *s, char **endptr);
void  *darwin_dlopen(const char *path, cm_i32 mode);
void  *darwin_dlsym(void *handle, const char *symbol);
cm_i32 darwin_dlclose(void *handle);
void   darwin_stack_chk_fail(void);
void   darwin_dyld_stub_binder(void);
extern cm_usize darwin_stack_chk_guard;
extern cm_u32   darwin_mach_task_self_var;

/* --- Objective-C runtime (libobjc.A.dylib) --- */
typedef void *cm_id;
typedef const char *cm_SEL;
typedef cm_id (*cm_IMP)(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3);

void   objc_runtime_init(void);
cm_SEL cm_sel_registerName(const char *name);
const char *cm_sel_getName(cm_SEL sel);
cm_id  cm_objc_getClass(const char *name);
cm_i32 cm_objc_registerClass(const char *name);
cm_i32 cm_objc_registerSubclass(const char *name, const char *super_name);
cm_id  cm_objc_allocateClassPair(cm_id superclass, const char *name, cm_usize extra_bytes);
void   cm_objc_registerClassPair(cm_id cls);
cm_i32 cm_class_addMethod(cm_id cls, cm_SEL sel, void *guest_imp, const char *types);
cm_i32 cm_objc_registerMethod(const char *class_name, const char *sel_name, cm_IMP imp);
cm_id  cm_objc_allocInstance(const char *class_name, cm_usize extra_bytes);
void  *cm_objc_instancePayload(cm_id obj);
const char *cm_objc_className(cm_id obj);
const void *cm_objc_get_stack_args(void);
cm_id  cm_objc_retain(cm_id obj);
void   cm_objc_release(cm_id obj);
cm_id  cm_objc_autorelease(cm_id obj);
void  *cm_objc_autoreleasePoolPush(void);
void   cm_objc_autoreleasePoolPop(void *pool);
cm_id  cm_objc_msgSend(cm_id self, cm_SEL sel, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3);
cm_id  cm_objc_msgSend_ex(cm_id self, cm_SEL sel, cm_usize a0, cm_usize a1, cm_usize a2, const void *stack_args);

/* --- CoreGraphics (2D ARGB32 Canvas backed by cowin) --- */
typedef struct cg_context {
    cm_u32  window_id;
    cm_u32 *pixels;
    cm_u32  width;
    cm_u32  height;
    cm_u32  stride_pixels;
    cm_u32  fill_argb;
    cm_u32  stroke_argb;
} cg_context_t;

void cm_CGContextSetRGBFillColor(cg_context_t *ctx, cm_u32 r8, cm_u32 g8, cm_u32 b8, cm_u32 a8);
void cm_CGContextSetRGBStrokeColor(cg_context_t *ctx, cm_u32 r8, cm_u32 g8, cm_u32 b8, cm_u32 a8);
void cm_CGContextFillRect(cg_context_t *ctx, cm_i32 x, cm_i32 y, cm_u32 w, cm_u32 h);
void cm_CGContextStrokeRect(cg_context_t *ctx, cm_i32 x, cm_i32 y, cm_u32 w, cm_u32 h);
void cm_CGContextFillRoundedRect(cg_context_t *ctx, cm_i32 x, cm_i32 y, cm_u32 w, cm_u32 h, cm_u32 radius);
void cm_CGContextFillCircle(cg_context_t *ctx, cm_i32 cx, cm_i32 cy, cm_i32 radius);
void cm_CGContextDrawText(cg_context_t *ctx, cm_i32 x, cm_i32 y, const char *text, cm_u32 argb);
void cm_CGContextDrawTextScaled(cg_context_t *ctx, cm_i32 x, cm_i32 y, const char *text, cm_u32 argb, cm_u32 scale);

/* --- AppKit (NSApplication / NSWindow / NSView / NSButton / NSTextField / NSMenu) --- */
typedef struct ns_window {
    cm_u32       window_id;
    cm_u32       width;
    cm_u32       height;
    cg_context_t cg;
    cm_u32       is_open;
    char         title[COMAC_MAX_TITLE];
} ns_window_t;

void         appkit_register_objc_classes(void);
void         appkit_queue_simulated_click(cm_i32 x, cm_i32 y);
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

#endif /* COMAC_DARWIN_RUNTIME_H */

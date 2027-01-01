#ifndef COXNU_H
#define COXNU_H

#include "../include/comac_abi.h"
#include "../include/comac_devices.h"
#include "../include/comac_macho.h"
#include "../include/comac_darwin_syscalls.h"
#include <setjmp.h>

#define COXNU_MAX_FDS          64
#define COXNU_MAX_PORTS        64
#define COXNU_MAX_DYLIBS       128
#define COXNU_MAX_RPATHS       32
#define COXNU_MAX_IMAGES       160
#define COXNU_MAX_MMAPS        128
#define COXNU_MAX_INIT_FUNCS   256
#define COXNU_PORT_MSG_MAX     256

/* Executable memory allocator & protection callbacks */
typedef void *(*coxnu_alloc_exec_fn)(void *ctx, cm_usize size);
typedef void  (*coxnu_free_exec_fn)(void *ctx, void *ptr, cm_usize size);
typedef cm_i32 (*coxnu_protect_mem_fn)(void *ctx, void *ptr, cm_usize size, cm_u32 vm_prot);

/* Dynamic symbol resolver callbacks (implemented by runtime/dyld_shim.c) */
typedef void *(*coxnu_resolve_sym_fn)(void *ctx, const char *dylib_hint, const char *sym_name);
typedef void *(*coxnu_resolve_raw_sym_fn)(void *ctx, const char *dylib_hint, const char *sym_name, int *out_is_data);

#define COXNU_ARM64_IMPORT_BASE   0xFFFF000000000000ull
#define COXNU_ARM64_EXIT_SENTINEL 0xFFFF0000FFFF0000ull

/* Host ABI of an ARM64 import: plain C (x0..x7 -> x0) or the full register frame
 * (cm_arm64_frame_t, see darwin_runtime.h) for Swift-convention calls that use x8/x20/x21
 * or return two registers (MetadataResponse, MetadataDependency, String). */
#define COXNU_ARM64_ABI_C     0u
#define COXNU_ARM64_ABI_FRAME 1u

typedef struct coxnu_arm64_import {
    char   name[256];
    void  *host_fn;
    cm_i64 addend;
    cm_u32 abi;
} coxnu_arm64_import_t;

typedef struct coxnu_mach_port {
    cm_u32 in_use;
    cm_u32 port_name;
    cm_u32 msg_len;
    cm_u8  msg_buf[COXNU_PORT_MSG_MAX];
} coxnu_mach_port_t;

typedef struct coxnu_fd_entry {
    cm_u32 in_use;
    cm_i32 host_fd;    /* -1 for virtual console / devnull / devzero / devurandom */
    cm_u32 kind;       /* 0=console, 1=cofs, 2=devnull, 3=devzero, 4=devurandom */
} coxnu_fd_entry_t;

typedef struct coxnu_mmap_rec {
    cm_u32   in_use;
    void    *base;
    cm_usize size;
} coxnu_mmap_rec_t;

typedef struct coxnu_sym_export {
    char  *name;
    cm_u64 rva;        /* Offset from mapped_base */
} coxnu_sym_export_t;

typedef struct coxnu_image {
    cm_u32    arch_bits;         /* 64 or 32 */
    cm_u32    is_arm64;          /* 1 if Apple Silicon AArch64 Mach-O */
    cm_u32    filetype;          /* MH_EXECUTE / MH_DYLIB / MH_BUNDLE */
    cm_u8    *mapped_base;
    cm_usize  mapped_size;
    cm_u64    vm_base;           /* Lowest mapped segment vmaddr */
    cm_i64    aslr_slide;        /* (mapped_base - vm_base) */
    void     *entry_point;       /* Resolved native/guest entry pointer (NULL for dylibs) */
    cm_u32    dylib_count;
    char      dylibs[COXNU_MAX_DYLIBS][192];
    cm_u32    rpath_count;
    char      rpaths[COXNU_MAX_RPATHS][256];
    cm_u32    bound_symbols;
    cm_u32    rebased_ptrs;
    cm_u32    init_func_count;
    void     *init_funcs[COXNU_MAX_INIT_FUNCS];
    int       inits_run;
    /* Export lookup tables (for MH_DYLIB / MH_BUNDLE guest exports) */
    cm_u8              *export_trie;
    cm_usize            export_trie_sz;
    coxnu_sym_export_t *sym_exports;
    cm_u32              sym_export_count;
    /* ARM64 import bridge table (maps sentinel PC -> raw CoMac host shim) */
    coxnu_arm64_import_t *arm64_imports;
    cm_u32                arm64_import_count;
    cm_u32                arm64_import_cap;
    /* Mach-O Objective-C 2.0 metadata sections (mapped host addresses) */
    void     *objc_classlist;    cm_usize objc_classlist_sz;
    void     *objc_catlist;      cm_usize objc_catlist_sz;
    void     *objc_selrefs;      cm_usize objc_selrefs_sz;
    void     *objc_classrefs;    cm_usize objc_classrefs_sz;
    void     *objc_superrefs;    cm_usize objc_superrefs_sz;
    void     *objc_nlclslist;    cm_usize objc_nlclslist_sz;
    cm_u32    objc_classes_loaded;
    cm_u32    loaded_dep_count;
    char      exec_path[COMAC_MAX_PATH];
} coxnu_image_t;

typedef void (*coxnu_objc_init_fn)(coxnu_image_t *img);

typedef struct coxnu_kernel {
    comac_hal_t              hal;
    coxnu_alloc_exec_fn      alloc_exec;
    coxnu_free_exec_fn       free_exec;
    coxnu_protect_mem_fn     protect_mem;
    void                    *mem_ctx;
    coxnu_resolve_sym_fn     resolve_sym;
    coxnu_resolve_raw_sym_fn resolve_raw_sym;
    void                    *dyld_ctx;
    coxnu_objc_init_fn       objc_init;

    cm_i32               pid;
    cm_i32               ppid;
    cm_u32               uid;
    cm_u32               gid;
    cm_u64               tsd_base;
    cm_i32               exited;
    cm_i32               exit_code;
    cm_i32               exit_jmp_armed;
    jmp_buf              exit_jmp;
    cm_i32               last_errno;

    coxnu_fd_entry_t     fds[COXNU_MAX_FDS];
    coxnu_mach_port_t    ports[COXNU_MAX_PORTS];
    coxnu_mmap_rec_t     mmaps[COXNU_MAX_MMAPS];
    cm_u32               next_port_name;
    const coxnu_image_t *active_image;

    /* Loaded guest dylibs / frameworks registry (recursive LC_LOAD_DYLIB & dlopen) */
    coxnu_image_t       *loaded_images[COXNU_MAX_IMAGES];
    cm_u32               loaded_image_count;
    char                 exec_dir[COMAC_MAX_PATH];
} coxnu_kernel_t;

/* Global active kernel pointer for guest syscalls & runtime shims */
extern coxnu_kernel_t *g_coxnu;

/* Core lifecycle */
cm_i32 coxnu_init(coxnu_kernel_t *k, const comac_hal_t *hal,
                  coxnu_alloc_exec_fn alloc_exec, coxnu_free_exec_fn free_exec,
                  coxnu_protect_mem_fn protect_mem, void *mem_ctx,
                  coxnu_resolve_sym_fn resolve_sym, void *dyld_ctx);
void   coxnu_shutdown(coxnu_kernel_t *k);

/* Darwin syscall dispatcher (BSD 0x2000000, Mach 0x1000000, machdep 0x3000000) */
cm_i64 coxnu_syscall(coxnu_kernel_t *k, cm_u32 num,
                     cm_u64 a0, cm_u64 a1, cm_u64 a2,
                     cm_u64 a3, cm_u64 a4, cm_u64 a5);

/* VFS helpers backed by cofs hypercalls */
cm_i32 coxnu_vfs_open(coxnu_kernel_t *k, const char *path, cm_u32 flags, cm_u32 mode);
cm_i32 coxnu_vfs_close(coxnu_kernel_t *k, cm_i32 fd);
cm_i64 coxnu_vfs_read(coxnu_kernel_t *k, cm_i32 fd, void *buf, cm_u32 len);
cm_i64 coxnu_vfs_write(coxnu_kernel_t *k, cm_i32 fd, const void *buf, cm_u32 len);
cm_i64 coxnu_vfs_lseek(coxnu_kernel_t *k, cm_i32 fd, cm_i64 offset, cm_u32 whence);
cm_i32 coxnu_vfs_stat(coxnu_kernel_t *k, const char *path, cofs_stat_t *st);
cm_i32 coxnu_vfs_fstat(coxnu_kernel_t *k, cm_i32 fd, cofs_stat_t *st);
cm_i32 coxnu_vfs_mkdir(coxnu_kernel_t *k, const char *path, cm_u32 mode);
cm_i32 coxnu_vfs_rmdir(coxnu_kernel_t *k, const char *path);
cm_i32 coxnu_vfs_unlink(coxnu_kernel_t *k, const char *path);
cm_i32 coxnu_vfs_rename(coxnu_kernel_t *k, const char *oldpath, const char *newpath);
cm_i32 coxnu_vfs_ftruncate(coxnu_kernel_t *k, cm_i32 fd, cm_i64 length);
cm_i32 coxnu_vfs_getcwd(coxnu_kernel_t *k, char *buf, cm_u32 size);
cm_i32 coxnu_vfs_chdir(coxnu_kernel_t *k, const char *path);
cm_i32 coxnu_vfs_dup(coxnu_kernel_t *k, cm_i32 oldfd);
cm_i32 coxnu_vfs_dup2(coxnu_kernel_t *k, cm_i32 oldfd, cm_i32 newfd);

/* Mach-O & .app loader, multi-dylib dlopen/dlsym, inspector & recursive dependency auditor */
cm_i32 coxnu_macho_load(coxnu_kernel_t *k, const cm_u8 *file_data, cm_usize file_size,
                        coxnu_image_t *out_img);
cm_i32 coxnu_macho_load_file(coxnu_kernel_t *k, const char *host_path, coxnu_image_t *out_img);
void   coxnu_macho_unload(coxnu_kernel_t *k, coxnu_image_t *img);
void   coxnu_unload_all_dylibs(coxnu_kernel_t *k);
coxnu_image_t *coxnu_dlopen(coxnu_kernel_t *k, const char *dylib_spec, const char *loader_path);
void  *coxnu_dlsym(coxnu_kernel_t *k, const coxnu_image_t *img_or_null, const char *sym_name);
cm_i32 coxnu_macho_inspect(const cm_u8 *file_data, cm_usize file_size, const char *label);
cm_i32 coxnu_macho_audit(coxnu_kernel_t *k, const char *host_path);

/* Apple Silicon (ARM64 / AArch64) Mach-O execution engine (kernel/coxnu_arm64.c) */
cm_u64 coxnu_arm64_register_import(coxnu_image_t *img, const char *sym_name, void *raw_host_fn, cm_i64 addend);
cm_u64 coxnu_arm64_register_import_abi(coxnu_image_t *img, const char *sym_name, void *raw_host_fn,
                                       cm_i64 addend, cm_u32 abi);
/* argc/argv of the running ARM64 guest (CommandLine, _NSGetArgv) */
char **coxnu_arm64_argv(int *out_argc);
cm_i32 coxnu_arm64_exec_image(coxnu_kernel_t *k, const coxnu_image_t *img,
                              int argc, char **argv, char **envp, char **apple);
cm_u64 coxnu_arm64_exec_code(coxnu_kernel_t *k, const cm_u32 *code, cm_usize insn_count,
                             cm_u64 x0, cm_u64 x1, cm_u64 x2, cm_u64 x3);
cm_u64 coxnu_arm64_call_fn(coxnu_kernel_t *k, const coxnu_image_t *img, void *fn,
                           cm_u64 x0, cm_u64 x1, cm_u64 x2, cm_u64 x3, cm_u64 x4, cm_u64 x5,
                           const double *fp_args, int nfp);
/* Call guest ARM64 code with the Swift calling convention: x0..x7 = args[0..7], x20 = swiftself,
 * x8 = indirect result. Returns x0 and stores x0/x1 in out_pair (may be NULL). Re-entrant. */
cm_u64 coxnu_arm64_call_swift(coxnu_kernel_t *k, const coxnu_image_t *img, void *fn,
                              const cm_u64 args[8], cm_u64 x20, cm_u64 x8, cm_u64 out_pair[2]);
void   coxnu_arm64_reset_stats(void);
void   coxnu_arm64_get_stats(cm_u64 *out_steps, cm_u64 *out_imports);

/* Execute a loaded Mach-O image (runs dependency & app __mod_init_func + LC_MAIN) */
cm_i32 coxnu_exec_image(coxnu_kernel_t *k, const coxnu_image_t *img,
                        int argc, char **argv, char **envp);

/* Architecture-specific Darwin ABI entry trampoline (in runtime/sysv_thunk_*) */
extern cm_i32 comac_enter_macho_main(void *entry, int argc, char **argv, char **envp, char **apple);
extern void   comac_unwind_exit(cm_i32 code);

#endif /* COXNU_H */

#ifndef COMAC_DARWIN_SYSCALLS_H
#define COMAC_DARWIN_SYSCALLS_H

#include "comac_types.h"

/*
 * XNU / Darwin Syscall Classes (encoded in upper bits of RAX on x86_64):
 *   Class 1 (0x1000000): Mach traps
 *   Class 2 (0x2000000): BSD/POSIX syscalls
 *   Class 3 (0x3000000): Machine-dependent (machdep) calls
 */

#define DARWIN_SYSCALL_CLASS_SHIFT  24u
#define DARWIN_SYSCALL_CLASS_MASK   (0xFFu << DARWIN_SYSCALL_CLASS_SHIFT)
#define DARWIN_SYSCALL_NUMBER_MASK  0x00FFFFFFu

#define DARWIN_SYSCALL_CLASS_MACH    1u
#define DARWIN_SYSCALL_CLASS_UNIX    2u
#define DARWIN_SYSCALL_CLASS_MDEP    3u

#define DARWIN_UNIX_SYSCALL(n) ((DARWIN_SYSCALL_CLASS_UNIX << DARWIN_SYSCALL_CLASS_SHIFT) | (cm_u32)(n))
#define DARWIN_MACH_TRAP(n)    ((DARWIN_SYSCALL_CLASS_MACH << DARWIN_SYSCALL_CLASS_SHIFT) | (cm_u32)(n))
#define DARWIN_MDEP_SYSCALL(n) ((DARWIN_SYSCALL_CLASS_MDEP << DARWIN_SYSCALL_CLASS_SHIFT) | (cm_u32)(n))

/* BSD / UNIX syscall numbers (matching XNU bsd/kern/syscalls.master) */
#define DARWIN_SYS_exit           1u
#define DARWIN_SYS_fork           2u
#define DARWIN_SYS_read           3u
#define DARWIN_SYS_write          4u
#define DARWIN_SYS_open           5u
#define DARWIN_SYS_close          6u
#define DARWIN_SYS_unlink         10u
#define DARWIN_SYS_chdir          12u
#define DARWIN_SYS_getpid         20u
#define DARWIN_SYS_getuid         24u
#define DARWIN_SYS_geteuid        25u
#define DARWIN_SYS_access         33u
#define DARWIN_SYS_getppid        39u
#define DARWIN_SYS_dup            41u
#define DARWIN_SYS_getegid        43u
#define DARWIN_SYS_getgid         47u
#define DARWIN_SYS_ioctl          54u
#define DARWIN_SYS_munmap         73u
#define DARWIN_SYS_mprotect       74u
#define DARWIN_SYS_dup2           90u
#define DARWIN_SYS_fcntl          92u
#define DARWIN_SYS_gettimeofday   116u
#define DARWIN_SYS_rename         128u
#define DARWIN_SYS_mkdir          136u
#define DARWIN_SYS_rmdir          137u
#define DARWIN_SYS_csops          169u
#define DARWIN_SYS_mmap           197u
#define DARWIN_SYS_lseek          199u
#define DARWIN_SYS_ftruncate      201u
#define DARWIN_SYS_sysctl         202u
#define DARWIN_SYS_issetugid      327u
#define DARWIN_SYS_stat64         338u
#define DARWIN_SYS_fstat64        339u
#define DARWIN_SYS_lstat64        340u
#define DARWIN_SYS_getdirentries64 344u
#define DARWIN_SYS_bsdthread_register 366u
#define DARWIN_SYS_getcwd         304u  /* F_GETPATH / virtual helper */
#define DARWIN_SYS_getentropy     500u

/* Mach trap numbers (positive magnitude; on Darwin x86_64 invoked with class 1) */
#define DARWIN_MACH_reply_port         26u
#define DARWIN_MACH_thread_self_trap   27u
#define DARWIN_MACH_task_self_trap     28u
#define DARWIN_MACH_host_self_trap     29u
#define DARWIN_MACH_msg_trap           31u
#define DARWIN_MACH_timebase_info_trap 89u

/* Machine-dependent traps (class 3) */
#define DARWIN_MDEP_thread_set_tsd_base 3u

/* Darwin errno values (matching XNU bsd/sys/errno.h) */
#define DARWIN_EPERM        1
#define DARWIN_ENOENT       2
#define DARWIN_ESRCH        3
#define DARWIN_EINTR        4
#define DARWIN_EIO          5
#define DARWIN_EBADF        9
#define DARWIN_ECHILD       10
#define DARWIN_ENOMEM       12
#define DARWIN_EACCES       13
#define DARWIN_EFAULT       14
#define DARWIN_EEXIST       17
#define DARWIN_EXDEV        18
#define DARWIN_ENOTDIR      20
#define DARWIN_EISDIR       21
#define DARWIN_EINVAL       22
#define DARWIN_EMFILE       24
#define DARWIN_ENOTTY       25
#define DARWIN_ENOSPC       28
#define DARWIN_ESPIPE       29
#define DARWIN_EROFS        30
#define DARWIN_ERANGE       34
#define DARWIN_EAGAIN       35
#define DARWIN_ENAMETOOLONG 63
#define DARWIN_ENOTEMPTY    66
#define DARWIN_ENOSYS       78

/* Genuine Darwin x86_64 struct timespec / timeval / stat64 (144 bytes) */
typedef struct darwin_timespec {
    cm_i64 tv_sec;
    cm_i64 tv_nsec;
} darwin_timespec_t;

typedef struct darwin_timeval {
    cm_i64 tv_sec;
    cm_i32 tv_usec;
    cm_i32 pad;
} darwin_timeval_t;

typedef struct darwin_stat64 {
    cm_i32            st_dev;
    cm_u16            st_mode;
    cm_u16            st_nlink;
    cm_u64            st_ino;
    cm_u32            st_uid;
    cm_u32            st_gid;
    cm_i32            st_rdev;
    cm_i32            st_pad0;
    darwin_timespec_t st_atimespec;
    darwin_timespec_t st_mtimespec;
    darwin_timespec_t st_ctimespec;
    darwin_timespec_t st_birthtimespec;
    cm_i64            st_size;
    cm_i64            st_blocks;
    cm_i32            st_blksize;
    cm_u32            st_flags;
    cm_u32            st_gen;
    cm_i32            st_lspare;
    cm_i64            st_qspare[2];
} darwin_stat64_t;

#if defined(__STDC_VERSION__) && __STDC_VERSION__ >= 201112L
_Static_assert(sizeof(darwin_stat64_t) == 144, "darwin_stat64_t must match Darwin 144-byte stat64 ABI");
#endif

#endif /* COMAC_DARWIN_SYSCALLS_H */

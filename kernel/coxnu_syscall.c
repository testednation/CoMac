/*
 * coXNU Darwin Syscall & Mach Trap Dispatcher
 *
 * Implements XNU's 3 syscall classes:
 *   - Class 1 (0x1000000): Mach traps (ports, timebase, task/thread/host self)
 *   - Class 2 (0x2000000): BSD/POSIX syscalls (I/O, VFS, mmap, stat64, gettimeofday, sysctl, getentropy)
 *   - Class 3 (0x3000000): Machine-dependent traps (TSD base)
 */

#include "coxnu.h"
#include <string.h>

static void cofs_stat_to_darwin_stat64(const coxnu_kernel_t *k, const cofs_stat_t *src, darwin_stat64_t *dst) {
    memset(dst, 0, sizeof(*dst));
    dst->st_dev = 1;
    dst->st_mode = (cm_u16)(src->mode & 0xFFFFu);
    dst->st_nlink = src->is_dir ? 2u : 1u;
    dst->st_ino = src->ino ? src->ino : 1u;
    dst->st_uid = k->uid;
    dst->st_gid = k->gid;
    dst->st_atimespec.tv_sec = (cm_i64)src->atime_sec;
    dst->st_mtimespec.tv_sec = (cm_i64)src->mtime_sec;
    dst->st_ctimespec.tv_sec = (cm_i64)src->ctime_sec;
    dst->st_birthtimespec.tv_sec = (cm_i64)src->ctime_sec;
    dst->st_size = (cm_i64)src->size;
    dst->st_blksize = 4096;
    dst->st_blocks = (cm_i64)((src->size + 511u) / 512u);
}

static cm_u32 alloc_mach_port(coxnu_kernel_t *k) {
    for (cm_u32 i = 0; i < COXNU_MAX_PORTS; ++i) {
        if (!k->ports[i].in_use) {
            k->ports[i].in_use = 1;
            k->ports[i].port_name = k->next_port_name++;
            k->ports[i].msg_len = 0;
            return k->ports[i].port_name;
        }
    }
    return 0;
}

static cm_i64 handle_mach_trap(coxnu_kernel_t *k, cm_u32 trap,
                               cm_u64 a0, cm_u64 a1, cm_u64 a2) {
    switch (trap) {
        case DARWIN_MACH_task_self_trap:
            return 0x103;
        case DARWIN_MACH_thread_self_trap:
            return 0x203;
        case DARWIN_MACH_host_self_trap:
            return 0x303;
        case DARWIN_MACH_reply_port:
            return (cm_i64)alloc_mach_port(k);
        case DARWIN_MACH_timebase_info_trap: {
            cm_u32 *info = (cm_u32 *)(cm_usize)a0;
            if (!info) return -DARWIN_EINVAL;
            info[0] = 1;
            info[1] = 1; /* 1:1 nanoseconds */
            return 0;
        }
        case DARWIN_MACH_msg_trap: {
            cm_u32 port_name = (cm_u32)a0;
            cm_u8 *buf = (cm_u8 *)(cm_usize)a1;
            cm_u32 len = (cm_u32)a2;
            if (len > COXNU_PORT_MSG_MAX) len = COXNU_PORT_MSG_MAX;
            for (cm_u32 i = 0; i < COXNU_MAX_PORTS; ++i) {
                if (k->ports[i].in_use && k->ports[i].port_name == port_name) {
                    if (buf && len > 0) {
                        memcpy(k->ports[i].msg_buf, buf, len);
                        k->ports[i].msg_len = len;
                    }
                    return 0;
                }
            }
            return -DARWIN_EINVAL;
        }
        default:
            return -DARWIN_ENOSYS;
    }
}

static cm_i64 handle_unix_syscall(coxnu_kernel_t *k, cm_u32 num,
                                  cm_u64 a0, cm_u64 a1, cm_u64 a2,
                                  cm_u64 a3, cm_u64 a4, cm_u64 a5) {
    (void)a4; (void)a5;
    switch (num) {
        case DARWIN_SYS_exit:
            k->exited = 1;
            k->exit_code = (cm_i32)a0;
            k->hal.hypercall(k->hal.ctx, COMAC_HC_EXIT_PROCESS, a0, 0, 0, 0, 0, 0, NULL, NULL);
            if (k->exit_jmp_armed) {
                comac_unwind_exit((cm_i32)a0);
            }
            return 0;

        case DARWIN_SYS_read:
            return coxnu_vfs_read(k, (cm_i32)a0, (void *)(cm_usize)a1, (cm_u32)a2);

        case DARWIN_SYS_write:
            return coxnu_vfs_write(k, (cm_i32)a0, (const void *)(cm_usize)a1, (cm_u32)a2);

        case DARWIN_SYS_open:
            return coxnu_vfs_open(k, (const char *)(cm_usize)a0, (cm_u32)a1, (cm_u32)a2);

        case DARWIN_SYS_close:
            return coxnu_vfs_close(k, (cm_i32)a0);

        case DARWIN_SYS_lseek:
            return coxnu_vfs_lseek(k, (cm_i32)a0, (cm_i64)a1, (cm_u32)a2);

        case DARWIN_SYS_mkdir:
            return coxnu_vfs_mkdir(k, (const char *)(cm_usize)a0, (cm_u32)a1);

        case DARWIN_SYS_rmdir:
            return coxnu_vfs_rmdir(k, (const char *)(cm_usize)a0);

        case DARWIN_SYS_unlink:
            return coxnu_vfs_unlink(k, (const char *)(cm_usize)a0);

        case DARWIN_SYS_rename:
            return coxnu_vfs_rename(k, (const char *)(cm_usize)a0, (const char *)(cm_usize)a1);

        case DARWIN_SYS_ftruncate:
            return coxnu_vfs_ftruncate(k, (cm_i32)a0, (cm_i64)a1);

        case DARWIN_SYS_chdir:
            return coxnu_vfs_chdir(k, (const char *)(cm_usize)a0);

        case DARWIN_SYS_getcwd:
            return coxnu_vfs_getcwd(k, (char *)(cm_usize)a0, (cm_u32)a1);

        case DARWIN_SYS_dup:
            return coxnu_vfs_dup(k, (cm_i32)a0);

        case DARWIN_SYS_dup2:
            return coxnu_vfs_dup2(k, (cm_i32)a0, (cm_i32)a1);

        case DARWIN_SYS_access: {
            cofs_stat_t st;
            return coxnu_vfs_stat(k, (const char *)(cm_usize)a0, &st);
        }

        case DARWIN_SYS_stat64:
        case DARWIN_SYS_lstat64: {
            const char *path = (const char *)(cm_usize)a0;
            darwin_stat64_t *dst = (darwin_stat64_t *)(cm_usize)a1;
            if (!path || !dst) return -DARWIN_EFAULT;
            cofs_stat_t st;
            cm_i32 rc = coxnu_vfs_stat(k, path, &st);
            if (rc < 0) return rc;
            cofs_stat_to_darwin_stat64(k, &st, dst);
            return 0;
        }

        case DARWIN_SYS_fstat64: {
            cm_i32 fd = (cm_i32)a0;
            darwin_stat64_t *dst = (darwin_stat64_t *)(cm_usize)a1;
            if (!dst) return -DARWIN_EFAULT;
            cofs_stat_t st;
            cm_i32 rc = coxnu_vfs_fstat(k, fd, &st);
            if (rc < 0) return rc;
            cofs_stat_to_darwin_stat64(k, &st, dst);
            return 0;
        }

        case DARWIN_SYS_mmap: {
            cm_usize length = (cm_usize)a1;
            cm_u32 prot = (cm_u32)a2;
            if (length == 0) return -DARWIN_EINVAL;
            cm_u64 pages = (cm_u64)((length + CM_PAGE_SIZE - 1u) / CM_PAGE_SIZE);
            cm_i64 addr = k->hal.hypercall(k->hal.ctx, COMAC_HC_ALLOC_PAGES,
                                           pages, prot, 0, 0, 0, 0, NULL, NULL);
            if (addr == 0 || addr < 0) return -DARWIN_ENOMEM;
            void *ptr = (void *)(cm_usize)addr;
            if (k->protect_mem) {
                k->protect_mem(k->mem_ctx, ptr, (cm_usize)(pages * CM_PAGE_SIZE), prot);
            }
            for (cm_u32 i = 0; i < COXNU_MAX_MMAPS; ++i) {
                if (!k->mmaps[i].in_use) {
                    k->mmaps[i].in_use = 1;
                    k->mmaps[i].base = ptr;
                    k->mmaps[i].size = (cm_usize)(pages * CM_PAGE_SIZE);
                    break;
                }
            }
            return addr;
        }

        case DARWIN_SYS_munmap: {
            void *ptr = (void *)(cm_usize)a0;
            cm_usize length = (cm_usize)a1;
            if (!ptr || length == 0) return -DARWIN_EINVAL;
            for (cm_u32 i = 0; i < COXNU_MAX_MMAPS; ++i) {
                if (k->mmaps[i].in_use && k->mmaps[i].base == ptr) {
                    k->mmaps[i].in_use = 0;
                    k->mmaps[i].base = NULL;
                    break;
                }
            }
            cm_u64 pages = (cm_u64)((length + CM_PAGE_SIZE - 1u) / CM_PAGE_SIZE);
            return k->hal.hypercall(k->hal.ctx, COMAC_HC_FREE_PAGES,
                                    (cm_u64)(cm_usize)ptr, pages, 0, 0, 0, 0, NULL, NULL);
        }

        case DARWIN_SYS_mprotect: {
            void *ptr = (void *)(cm_usize)a0;
            cm_usize length = (cm_usize)a1;
            cm_u32 prot = (cm_u32)a2;
            if (!ptr || length == 0) return -DARWIN_EINVAL;
            if (k->protect_mem) {
                return k->protect_mem(k->mem_ctx, ptr, length, prot);
            }
            return 0;
        }

        case DARWIN_SYS_gettimeofday: {
            darwin_timeval_t *tv = (darwin_timeval_t *)(cm_usize)a0;
            if (tv) {
                cm_u64 sec = 0, nsec = 0;
                k->hal.hypercall(k->hal.ctx, COMAC_HC_GET_TIME_NS,
                                 0, 0, 0, 0, 0, 0, &sec, &nsec);
                tv->tv_sec = (cm_i64)sec;
                tv->tv_usec = (cm_i32)(nsec / 1000u);
                tv->pad = 0;
            }
            return 0;
        }

        case DARWIN_SYS_getpid:
            return k->pid;

        case DARWIN_SYS_getppid:
            return k->ppid;

        case DARWIN_SYS_getuid:
        case DARWIN_SYS_geteuid:
            return k->uid;

        case DARWIN_SYS_getgid:
        case DARWIN_SYS_getegid:
            return k->gid;

        case DARWIN_SYS_issetugid:
        case DARWIN_SYS_csops:
        case DARWIN_SYS_bsdthread_register:
            return 0;

        case DARWIN_SYS_fcntl:
            /* Minimal F_GETFD / F_SETFD / F_GETFL */
            if (a1 == 1 || a1 == 2 || a1 == 3 || a1 == 4) return 0;
            return -DARWIN_EINVAL;

        case DARWIN_SYS_ioctl:
            return -DARWIN_ENOTTY;

        case DARWIN_SYS_sysctl: {
            const cm_i32 *mib = (const cm_i32 *)(cm_usize)a0;
            cm_u32 namelen = (cm_u32)a1;
            void *oldp = (void *)(cm_usize)a2;
            cm_usize *oldlenp = (cm_usize *)(cm_usize)a3;
            if (!mib || namelen < 2 || !oldlenp) return -DARWIN_EINVAL;

            /* CTL_KERN (1) string queries */
            const char *str_val = NULL;
            if (mib[0] == 1 && mib[1] == 1) str_val = "Darwin";
            else if (mib[0] == 1 && mib[1] == 2) str_val = "24.0.0-CoMac";
            else if (mib[0] == 1 && mib[1] == 4) str_val = "CoMac coXNU 0.2.1 Cooperative Kernel";
            else if (mib[0] == 1 && mib[1] == 65) str_val = "24A335";
            else if (mib[0] == 6 && mib[1] == 1) {
#if defined(_M_AMD64) || defined(_M_X64) || defined(__x86_64__)
                str_val = "x86_64";
#else
                str_val = "i386";
#endif
            }
            if (str_val) {
                cm_usize vlen = strlen(str_val) + 1;
                if (oldp) {
                    if (*oldlenp < vlen) return -DARWIN_ENOMEM;
                    memcpy(oldp, str_val, vlen);
                }
                *oldlenp = vlen;
                return 0;
            }

            /* CTL_HW (6) integer queries: HW_NCPU=3, HW_PAGESIZE=7, HW_MEMSIZE=24 */
            if (mib[0] == 6 && (mib[1] == 3 || mib[1] == 7)) {
                cm_u32 ival = (mib[1] == 3) ? 4u : CM_PAGE_SIZE;
                if (oldp) {
                    if (*oldlenp < sizeof(cm_u32)) return -DARWIN_ENOMEM;
                    memcpy(oldp, &ival, sizeof(cm_u32));
                }
                *oldlenp = sizeof(cm_u32);
                return 0;
            }
            if (mib[0] == 6 && mib[1] == 24) {
                cm_u64 memsz = 4ull * 1024ull * 1024ull * 1024ull;
                if (oldp) {
                    if (*oldlenp < sizeof(cm_u64)) return -DARWIN_ENOMEM;
                    memcpy(oldp, &memsz, sizeof(cm_u64));
                }
                *oldlenp = sizeof(cm_u64);
                return 0;
            }
            return -DARWIN_ENOENT;
        }

        case DARWIN_SYS_getentropy: {
            cm_u8 *buf = (cm_u8 *)(cm_usize)a0;
            cm_usize len = (cm_usize)a1;
            if (!buf || len > 256) return -DARWIN_EINVAL;
            cm_i64 rrc = k->hal.hypercall(k->hal.ctx, COMAC_HC_GET_RANDOM,
                                          (cm_u64)(cm_usize)buf, (cm_u64)len, 0, 0, 0, 0, NULL, NULL);
            if (rrc == 0) return 0;
            return -DARWIN_EIO;
        }

        default:
            return -DARWIN_ENOSYS;
    }
}

static cm_i64 handle_mdep_syscall(coxnu_kernel_t *k, cm_u32 num, cm_u64 a0) {
    if (num == DARWIN_MDEP_thread_set_tsd_base) {
        k->tsd_base = a0;
        return 0;
    }
    return -DARWIN_ENOSYS;
}

cm_i64 coxnu_syscall(coxnu_kernel_t *k, cm_u32 num,
                     cm_u64 a0, cm_u64 a1, cm_u64 a2,
                     cm_u64 a3, cm_u64 a4, cm_u64 a5) {
    if (!k) return -DARWIN_EINVAL;
    cm_u32 cls = (num & DARWIN_SYSCALL_CLASS_MASK) >> DARWIN_SYSCALL_CLASS_SHIFT;
    cm_u32 idx = (num & DARWIN_SYSCALL_NUMBER_MASK);

    cm_i64 res = -DARWIN_ENOSYS;
    if (cls == 0 || cls == DARWIN_SYSCALL_CLASS_UNIX) {
        res = handle_unix_syscall(k, idx, a0, a1, a2, a3, a4, a5);
    } else if (cls == DARWIN_SYSCALL_CLASS_MACH) {
        res = handle_mach_trap(k, idx, a0, a1, a2);
    } else if (cls == DARWIN_SYSCALL_CLASS_MDEP) {
        res = handle_mdep_syscall(k, idx, a0);
    }

    if (res < 0 && (cls == 0 || cls == DARWIN_SYSCALL_CLASS_UNIX)) {
        k->last_errno = (cm_i32)(-res);
    }
    return res;
}

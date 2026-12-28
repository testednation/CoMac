/*
 * coXNU Darwin VFS Layer
 * Translates Darwin POSIX file operations into CoMac `cofs` cooperative hypercalls.
 *
 * v0.2.0 Fixes:
 *   - Closes host handle if guest FD table is full (prevents HANDLE leak)
 *   - Propagates real Darwin errno values from cofs (instead of collapsing to ENOENT/EIO)
 *   - Adds /dev/zero, /dev/urandom, /dev/random virtual devices
 *   - Implements fstat, rename, rmdir, ftruncate, getcwd, chdir, dup, dup2
 */

#include "coxnu.h"
#include <string.h>

static int cm_streq(const char *a, const char *b) {
    return a && b && strcmp(a, b) == 0;
}

static cm_i32 req_errno(const cofs_req_t *req, cm_i32 fallback) {
    return (req->darwin_errno > 0) ? -req->darwin_errno : -fallback;
}

static cm_i32 alloc_fd(coxnu_kernel_t *k, cm_u32 kind, cm_i32 host_fd) {
    for (cm_i32 i = 3; i < COXNU_MAX_FDS; ++i) {
        if (!k->fds[i].in_use) {
            k->fds[i].in_use = 1;
            k->fds[i].kind = kind;
            k->fds[i].host_fd = host_fd;
            return i;
        }
    }
    return -DARWIN_EMFILE;
}

static void close_host_fd(coxnu_kernel_t *k, cm_i32 host_fd) {
    cofs_req_t req;
    memset(&req, 0, sizeof(req));
    req.op = COFS_OP_CLOSE;
    req.fd = host_fd;
    k->hal.hypercall(k->hal.ctx, COMAC_HC_COFS_REQUEST,
                     (cm_u64)(cm_usize)&req, 0, 0, 0, 0, 0, NULL, NULL);
}

cm_i32 coxnu_vfs_open(coxnu_kernel_t *k, const char *path, cm_u32 flags, cm_u32 mode) {
    if (!k || !path) return -DARWIN_EINVAL;

    if (cm_streq(path, "/dev/null")) {
        return alloc_fd(k, 2, -1);
    }
    if (cm_streq(path, "/dev/zero")) {
        return alloc_fd(k, 3, -1);
    }
    if (cm_streq(path, "/dev/urandom") || cm_streq(path, "/dev/random")) {
        return alloc_fd(k, 4, -1);
    }

    cofs_req_t req;
    memset(&req, 0, sizeof(req));
    req.op = COFS_OP_OPEN;
    req.flags = flags;
    req.mode = mode;
    strncpy(req.path, path, COMAC_MAX_PATH - 1);

    cm_i64 rc = k->hal.hypercall(k->hal.ctx, COMAC_HC_COFS_REQUEST,
                                 (cm_u64)(cm_usize)&req, 0, 0, 0, 0, 0, NULL, NULL);
    if (rc < 0 || req.result < 0) {
        return req_errno(&req, DARWIN_ENOENT);
    }

    cm_i32 gfd = alloc_fd(k, 1, (cm_i32)req.result);
    if (gfd < 0) {
        /* Guest FD table full: close leaked host handle cleanly */
        close_host_fd(k, (cm_i32)req.result);
    }
    return gfd;
}

cm_i32 coxnu_vfs_close(coxnu_kernel_t *k, cm_i32 fd) {
    if (!k || fd < 0 || fd >= COXNU_MAX_FDS || !k->fds[fd].in_use) {
        return -DARWIN_EBADF;
    }
    if (k->fds[fd].kind == 1) {
        /* Only close host_fd if no other guest FD (via dup/dup2) shares it */
        int shared = 0;
        for (cm_i32 i = 0; i < COXNU_MAX_FDS; ++i) {
            if (i != fd && k->fds[i].in_use && k->fds[i].kind == 1 &&
                k->fds[i].host_fd == k->fds[fd].host_fd) {
                shared = 1;
                break;
            }
        }
        if (!shared) {
            close_host_fd(k, k->fds[fd].host_fd);
        }
    }
    k->fds[fd].in_use = 0;
    k->fds[fd].host_fd = -1;
    return 0;
}

cm_i64 coxnu_vfs_read(coxnu_kernel_t *k, cm_i32 fd, void *buf, cm_u32 len) {
    if (!k || !buf || fd < 0 || fd >= COXNU_MAX_FDS || !k->fds[fd].in_use) {
        return -DARWIN_EBADF;
    }
    if (k->fds[fd].kind == 2) {
        return 0; /* /dev/null EOF */
    }
    if (k->fds[fd].kind == 3) {
        memset(buf, 0, len);
        return (cm_i64)len; /* /dev/zero */
    }
    if (k->fds[fd].kind == 4) {
        cm_i64 rrc = k->hal.hypercall(k->hal.ctx, COMAC_HC_GET_RANDOM,
                                      (cm_u64)(cm_usize)buf, len, 0, 0, 0, 0, NULL, NULL);
        return (rrc == 0) ? (cm_i64)len : -DARWIN_EIO;
    }
    if (k->fds[fd].kind == 0) {
        return k->hal.hypercall(k->hal.ctx, COMAC_HC_CONSOLE_READ,
                                (cm_u64)(cm_usize)buf, len, 0, 0, 0, 0, NULL, NULL);
    }

    cofs_req_t req;
    memset(&req, 0, sizeof(req));
    req.op = COFS_OP_READ;
    req.fd = k->fds[fd].host_fd;
    req.length = len;
    req.buf_ptr = (cm_u64)(cm_usize)buf;
    k->hal.hypercall(k->hal.ctx, COMAC_HC_COFS_REQUEST,
                     (cm_u64)(cm_usize)&req, 0, 0, 0, 0, 0, NULL, NULL);
    return (req.result < 0) ? req_errno(&req, DARWIN_EIO) : req.result;
}

cm_i64 coxnu_vfs_write(coxnu_kernel_t *k, cm_i32 fd, const void *buf, cm_u32 len) {
    if (!k || !buf || fd < 0 || fd >= COXNU_MAX_FDS || !k->fds[fd].in_use) {
        return -DARWIN_EBADF;
    }
    if (k->fds[fd].kind == 2 || k->fds[fd].kind == 3 || k->fds[fd].kind == 4) {
        return (cm_i64)len; /* /dev/null, /dev/zero, /dev/urandom sink */
    }
    if (k->fds[fd].kind == 0) {
        return k->hal.hypercall(k->hal.ctx, COMAC_HC_CONSOLE_WRITE,
                                (cm_u64)(cm_usize)buf, len, (cm_u64)k->fds[fd].host_fd, 0, 0, 0, NULL, NULL);
    }

    cofs_req_t req;
    memset(&req, 0, sizeof(req));
    req.op = COFS_OP_WRITE;
    req.fd = k->fds[fd].host_fd;
    req.length = len;
    req.buf_ptr = (cm_u64)(cm_usize)buf;
    k->hal.hypercall(k->hal.ctx, COMAC_HC_COFS_REQUEST,
                     (cm_u64)(cm_usize)&req, 0, 0, 0, 0, 0, NULL, NULL);
    return (req.result < 0) ? req_errno(&req, DARWIN_EIO) : req.result;
}

cm_i64 coxnu_vfs_lseek(coxnu_kernel_t *k, cm_i32 fd, cm_i64 offset, cm_u32 whence) {
    if (!k || fd < 0 || fd >= COXNU_MAX_FDS || !k->fds[fd].in_use) {
        return -DARWIN_EBADF;
    }
    if (k->fds[fd].kind != 1) return -DARWIN_ESPIPE;

    cofs_req_t req;
    memset(&req, 0, sizeof(req));
    req.op = COFS_OP_LSEEK;
    req.fd = k->fds[fd].host_fd;
    req.offset = offset;
    req.whence = whence;
    k->hal.hypercall(k->hal.ctx, COMAC_HC_COFS_REQUEST,
                     (cm_u64)(cm_usize)&req, 0, 0, 0, 0, 0, NULL, NULL);
    return (req.result < 0) ? req_errno(&req, DARWIN_EINVAL) : req.result;
}

cm_i32 coxnu_vfs_stat(coxnu_kernel_t *k, const char *path, cofs_stat_t *st) {
    if (!k || !path || !st) return -DARWIN_EINVAL;

    if (cm_streq(path, "/dev/null") || cm_streq(path, "/dev/zero") ||
        cm_streq(path, "/dev/urandom") || cm_streq(path, "/dev/random")) {
        memset(st, 0, sizeof(*st));
        st->mode = 0020666u;
        return 0;
    }

    cofs_req_t req;
    memset(&req, 0, sizeof(req));
    req.op = COFS_OP_STAT;
    strncpy(req.path, path, COMAC_MAX_PATH - 1);
    k->hal.hypercall(k->hal.ctx, COMAC_HC_COFS_REQUEST,
                     (cm_u64)(cm_usize)&req, 0, 0, 0, 0, 0, NULL, NULL);
    if (req.result < 0) return req_errno(&req, DARWIN_ENOENT);
    *st = req.st;
    return 0;
}

cm_i32 coxnu_vfs_fstat(coxnu_kernel_t *k, cm_i32 fd, cofs_stat_t *st) {
    if (!k || !st || fd < 0 || fd >= COXNU_MAX_FDS || !k->fds[fd].in_use) {
        return -DARWIN_EBADF;
    }
    if (k->fds[fd].kind != 1) {
        memset(st, 0, sizeof(*st));
        st->mode = 0020666u;
        return 0;
    }

    cofs_req_t req;
    memset(&req, 0, sizeof(req));
    req.op = COFS_OP_FSTAT;
    req.fd = k->fds[fd].host_fd;
    k->hal.hypercall(k->hal.ctx, COMAC_HC_COFS_REQUEST,
                     (cm_u64)(cm_usize)&req, 0, 0, 0, 0, 0, NULL, NULL);
    if (req.result < 0) return req_errno(&req, DARWIN_EBADF);
    *st = req.st;
    return 0;
}

cm_i32 coxnu_vfs_mkdir(coxnu_kernel_t *k, const char *path, cm_u32 mode) {
    if (!k || !path) return -DARWIN_EINVAL;
    cofs_req_t req;
    memset(&req, 0, sizeof(req));
    req.op = COFS_OP_MKDIR;
    req.mode = mode;
    strncpy(req.path, path, COMAC_MAX_PATH - 1);
    k->hal.hypercall(k->hal.ctx, COMAC_HC_COFS_REQUEST,
                     (cm_u64)(cm_usize)&req, 0, 0, 0, 0, 0, NULL, NULL);
    return (req.result < 0) ? req_errno(&req, DARWIN_EIO) : 0;
}

cm_i32 coxnu_vfs_rmdir(coxnu_kernel_t *k, const char *path) {
    if (!k || !path) return -DARWIN_EINVAL;
    cofs_req_t req;
    memset(&req, 0, sizeof(req));
    req.op = COFS_OP_RMDIR;
    strncpy(req.path, path, COMAC_MAX_PATH - 1);
    k->hal.hypercall(k->hal.ctx, COMAC_HC_COFS_REQUEST,
                     (cm_u64)(cm_usize)&req, 0, 0, 0, 0, 0, NULL, NULL);
    return (req.result < 0) ? req_errno(&req, DARWIN_ENOENT) : 0;
}

cm_i32 coxnu_vfs_unlink(coxnu_kernel_t *k, const char *path) {
    if (!k || !path) return -DARWIN_EINVAL;
    cofs_req_t req;
    memset(&req, 0, sizeof(req));
    req.op = COFS_OP_UNLINK;
    strncpy(req.path, path, COMAC_MAX_PATH - 1);
    k->hal.hypercall(k->hal.ctx, COMAC_HC_COFS_REQUEST,
                     (cm_u64)(cm_usize)&req, 0, 0, 0, 0, 0, NULL, NULL);
    return (req.result < 0) ? req_errno(&req, DARWIN_ENOENT) : 0;
}

cm_i32 coxnu_vfs_rename(coxnu_kernel_t *k, const char *oldpath, const char *newpath) {
    if (!k || !oldpath || !newpath) return -DARWIN_EINVAL;
    cofs_req_t req;
    memset(&req, 0, sizeof(req));
    req.op = COFS_OP_RENAME;
    strncpy(req.path, oldpath, COMAC_MAX_PATH - 1);
    strncpy(req.path2, newpath, COMAC_MAX_PATH - 1);
    k->hal.hypercall(k->hal.ctx, COMAC_HC_COFS_REQUEST,
                     (cm_u64)(cm_usize)&req, 0, 0, 0, 0, 0, NULL, NULL);
    return (req.result < 0) ? req_errno(&req, DARWIN_EIO) : 0;
}

cm_i32 coxnu_vfs_ftruncate(coxnu_kernel_t *k, cm_i32 fd, cm_i64 length) {
    if (!k || fd < 0 || fd >= COXNU_MAX_FDS || !k->fds[fd].in_use) return -DARWIN_EBADF;
    if (k->fds[fd].kind != 1 || length < 0) return -DARWIN_EINVAL;
    cofs_req_t req;
    memset(&req, 0, sizeof(req));
    req.op = COFS_OP_FTRUNCATE;
    req.fd = k->fds[fd].host_fd;
    req.offset = length;
    k->hal.hypercall(k->hal.ctx, COMAC_HC_COFS_REQUEST,
                     (cm_u64)(cm_usize)&req, 0, 0, 0, 0, 0, NULL, NULL);
    return (req.result < 0) ? req_errno(&req, DARWIN_EIO) : 0;
}

cm_i32 coxnu_vfs_getcwd(coxnu_kernel_t *k, char *buf, cm_u32 size) {
    if (!k || !buf || size == 0) return -DARWIN_EINVAL;
    cofs_req_t req;
    memset(&req, 0, sizeof(req));
    req.op = COFS_OP_GETCWD;
    req.buf_ptr = (cm_u64)(cm_usize)buf;
    req.length = size;
    k->hal.hypercall(k->hal.ctx, COMAC_HC_COFS_REQUEST,
                     (cm_u64)(cm_usize)&req, 0, 0, 0, 0, 0, NULL, NULL);
    return (req.result < 0) ? req_errno(&req, DARWIN_ERANGE) : 0;
}

cm_i32 coxnu_vfs_chdir(coxnu_kernel_t *k, const char *path) {
    if (!k || !path) return -DARWIN_EINVAL;
    cofs_req_t req;
    memset(&req, 0, sizeof(req));
    req.op = COFS_OP_CHDIR;
    strncpy(req.path, path, COMAC_MAX_PATH - 1);
    k->hal.hypercall(k->hal.ctx, COMAC_HC_COFS_REQUEST,
                     (cm_u64)(cm_usize)&req, 0, 0, 0, 0, 0, NULL, NULL);
    return (req.result < 0) ? req_errno(&req, DARWIN_ENOENT) : 0;
}

cm_i32 coxnu_vfs_dup(coxnu_kernel_t *k, cm_i32 oldfd) {
    if (!k || oldfd < 0 || oldfd >= COXNU_MAX_FDS || !k->fds[oldfd].in_use) {
        return -DARWIN_EBADF;
    }
    return alloc_fd(k, k->fds[oldfd].kind, k->fds[oldfd].host_fd);
}

cm_i32 coxnu_vfs_dup2(coxnu_kernel_t *k, cm_i32 oldfd, cm_i32 newfd) {
    if (!k || oldfd < 0 || oldfd >= COXNU_MAX_FDS || !k->fds[oldfd].in_use ||
        newfd < 0 || newfd >= COXNU_MAX_FDS) {
        return -DARWIN_EBADF;
    }
    if (oldfd == newfd) return newfd;
    if (k->fds[newfd].in_use) {
        coxnu_vfs_close(k, newfd);
    }
    k->fds[newfd] = k->fds[oldfd];
    return newfd;
}

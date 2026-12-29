/*
 * coXNU Cooperative Darwin/XNU Kernel Core
 */

#include "coxnu.h"
#include <stdio.h>
#include <string.h>

coxnu_kernel_t *g_coxnu = NULL;

cm_i32 coxnu_init(coxnu_kernel_t *k, const comac_hal_t *hal,
                  coxnu_alloc_exec_fn alloc_exec, coxnu_free_exec_fn free_exec,
                  coxnu_protect_mem_fn protect_mem, void *mem_ctx,
                  coxnu_resolve_sym_fn resolve_sym, void *dyld_ctx) {
    if (!k || !hal || !hal->hypercall || !alloc_exec || !free_exec) {
        return CM_ERR_INVAL;
    }
    memset(k, 0, sizeof(*k));
    k->hal = *hal;
    k->alloc_exec = alloc_exec;
    k->free_exec = free_exec;
    k->protect_mem = protect_mem;
    k->mem_ctx = mem_ctx;
    k->resolve_sym = resolve_sym;
    k->dyld_ctx = dyld_ctx;

    k->pid = 1001;
    k->ppid = 1;
    k->uid = 501;  /* Standard macOS primary user UID */
    k->gid = 20;   /* Standard macOS 'staff' GID */
    k->next_port_name = 0x1003;

    /* Pre-open stdin (0), stdout (1), stderr (2) on cooperative console */
    for (int fd = 0; fd <= 2; ++fd) {
        k->fds[fd].in_use = 1;
        k->fds[fd].kind = 0;
        k->fds[fd].host_fd = fd;
    }

    g_coxnu = k;
    return CM_OK;
}

void coxnu_shutdown(coxnu_kernel_t *k) {
    if (!k) return;
    for (cm_i32 fd = 3; fd < COXNU_MAX_FDS; ++fd) {
        if (k->fds[fd].in_use) {
            coxnu_vfs_close(k, fd);
        }
    }
    for (cm_u32 i = 0; i < COXNU_MAX_MMAPS; ++i) {
        if (k->mmaps[i].in_use && k->mmaps[i].base) {
            k->hal.hypercall(k->hal.ctx, COMAC_HC_FREE_PAGES,
                             (cm_u64)(cm_usize)k->mmaps[i].base,
                             (cm_u64)((k->mmaps[i].size + CM_PAGE_SIZE - 1u) / CM_PAGE_SIZE),
                             0, 0, 0, 0, NULL, NULL);
            k->mmaps[i].in_use = 0;
            k->mmaps[i].base = NULL;
        }
    }
    coxnu_unload_all_dylibs(k);
    if (g_coxnu == k) {
        g_coxnu = NULL;
    }
}

cm_i32 coxnu_exec_image(coxnu_kernel_t *k, const coxnu_image_t *img,
                        int argc, char **argv, char **envp) {
    if (!k || !img || !img->entry_point) return CM_ERR_INVAL;
    k->exited = 0;
    k->exit_code = 0;
    k->active_image = img;

    /* Build Darwin apple[] vector: executable_path=<path> */
    char apple_exec[COMAC_MAX_PATH + 32];
    snprintf(apple_exec, sizeof(apple_exec), "executable_path=%s",
             img->exec_path[0] ? img->exec_path : (argc > 0 && argv[0] ? argv[0] : "comac_guest"));
    char *apple_vec[2] = { apple_exec, NULL };

    cm_i32 rc = 0;
    k->exit_jmp_armed = 1;
    if (img->is_arm64) {
        rc = coxnu_arm64_exec_image(k, img, argc, argv, envp, apple_vec);
        k->exit_jmp_armed = 0;
        k->active_image = NULL;
        return k->exited ? k->exit_code : rc;
    }
    /* Invoke __mod_init_func initializers of dependent guest dylibs first (bottom-up) */
    for (cm_u32 d = 0; d < k->loaded_image_count && !k->exited; ++d) {
        coxnu_image_t *dep = k->loaded_images[d];
        if (!dep || dep->inits_run) continue;
        dep->inits_run = 1;
        for (cm_u32 i = 0; i < dep->init_func_count && !k->exited; ++i) {
            if (dep->init_funcs[i]) {
                comac_enter_macho_main(dep->init_funcs[i], argc, argv, envp, apple_vec);
            }
        }
    }
    /* Invoke main executable __mod_init_func C/C++/ObjC static initializers */
    for (cm_u32 i = 0; i < img->init_func_count && !k->exited; ++i) {
        if (img->init_funcs[i]) {
            comac_enter_macho_main(img->init_funcs[i], argc, argv, envp, apple_vec);
        }
    }
    if (!k->exited) {
        rc = comac_enter_macho_main(img->entry_point, argc, argv, envp, apple_vec);
    }
    k->exit_jmp_armed = 0;
    k->active_image = NULL;

    if (k->exited) {
        return k->exit_code;
    }
    return rc;
}

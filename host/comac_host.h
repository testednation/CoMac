#ifndef COMAC_HOST_H
#define COMAC_HOST_H

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include "../include/comac_abi.h"
#include "../include/comac_devices.h"
#include "../kernel/coxnu.h"
#include "../runtime/darwin_runtime.h"

typedef enum comac_backend_mode {
    COMAC_BACKEND_AUTO   = 0, /* Use Ring-0 comac.sys if loaded, else --sim harness */
    COMAC_BACKEND_DRIVER = 1, /* Require Ring-0 comac.sys */
    COMAC_BACKEND_SIM    = 2  /* Force user-mode cooperative harness */
} comac_backend_mode_t;

typedef struct comac_host {
    comac_backend_mode_t  mode;
    int                   using_driver;
    int                   headless;
    HANDLE                driver_handle;
    cm_u32                vm_id;
    comac_passage_page_t *mapped_passage;
    comac_driver_info_t   driver_info;
    PVOID                 veh_handle;

    comac_hal_t           hal;
    dyld_state_t          dyld;
    coxnu_kernel_t        kernel;
} comac_host_t;

/* Backend lifecycle */
cm_i32 comac_host_init(comac_host_t *host, comac_backend_mode_t mode, int headless);
void   comac_host_shutdown(comac_host_t *host);

/* cofs host filesystem bridge */
void   comac_cofs_init(void);
void   comac_cofs_shutdown(void);
cm_i64 comac_cofs_handle(cofs_req_t *req);

/* cowin + coinput Win32 seamless window bridge */
void   comac_cowin_init(int headless);
void   comac_cowin_shutdown(void);
int    comac_cowin_is_headless(void);
void   comac_cowin_set_auto_screenshot(const char *path);
cm_i32 comac_cowin_save_png(const char *path, const cm_u32 *argb_pixels,
                            cm_u32 width, cm_u32 height, cm_u32 stride_pixels);
cm_i64 comac_cowin_handle(cowin_req_t *req);
cm_i64 comac_coinput_poll(coinput_event_t *out_events, cm_u32 max_events);

#endif /* COMAC_HOST_H */

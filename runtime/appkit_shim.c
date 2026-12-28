/*
 * Clean-Room AppKit Shims (NSApplication, NSWindow, NSEvent) (v0.2.0)
 * Bridges macOS windows to native Windows HWNDs via `cowin` & `coinput` hypercalls.
 */

#include "darwin_runtime.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern int comac_cowin_is_headless(void);

ns_window_t *cm_NSWindow_Create(const char *title, cm_u32 width, cm_u32 height) {
    if (!g_coxnu || width == 0 || height == 0) return NULL;

    cowin_req_t req;
    memset(&req, 0, sizeof(req));
    req.op = COWIN_OP_CREATE;
    req.x = 120;
    req.y = 120;
    req.width = width;
    req.height = height;
    strncpy(req.title, title ? title : "CoMac App", COMAC_MAX_TITLE - 1);

    cm_i64 rc = g_coxnu->hal.hypercall(g_coxnu->hal.ctx, COMAC_HC_COWIN_REQUEST,
                                       (cm_u64)(cm_usize)&req, 0, 0, 0, 0, 0, NULL, NULL);
    if (rc < 0 || req.result < 0 || req.surface_ptr == 0) {
        return NULL;
    }

    ns_window_t *win = (ns_window_t *)calloc(1, sizeof(ns_window_t));
    if (!win) {
        /* Avoid leaking the newly created Win32 HWND/DIB on OOM */
        cowin_req_t dreq;
        memset(&dreq, 0, sizeof(dreq));
        dreq.op = COWIN_OP_DESTROY;
        dreq.window_id = req.window_id;
        g_coxnu->hal.hypercall(g_coxnu->hal.ctx, COMAC_HC_COWIN_REQUEST,
                               (cm_u64)(cm_usize)&dreq, 0, 0, 0, 0, 0, NULL, NULL);
        return NULL;
    }

    win->window_id = req.window_id;
    win->width = width;
    win->height = height;
    win->is_open = 1;
    snprintf(win->title, sizeof(win->title), "%s", req.title);

    win->cg.window_id = req.window_id;
    win->cg.pixels = (cm_u32 *)(cm_usize)req.surface_ptr;
    win->cg.width = width;
    win->cg.height = height;
    win->cg.stride_pixels = req.stride_bytes / 4u;
    win->cg.fill_argb = 0xFFECECECu;
    win->cg.stroke_argb = 0xFF404040u;

    return win;
}

void cm_NSWindow_SetTitle(ns_window_t *win, const char *title) {
    if (!win || !g_coxnu || !title) return;
    cowin_req_t req;
    memset(&req, 0, sizeof(req));
    req.op = COWIN_OP_SET_TITLE;
    req.window_id = win->window_id;
    snprintf(req.title, sizeof(req.title), "%s", title);
    snprintf(win->title, sizeof(win->title), "%s", req.title);
    g_coxnu->hal.hypercall(g_coxnu->hal.ctx, COMAC_HC_COWIN_REQUEST,
                           (cm_u64)(cm_usize)&req, 0, 0, 0, 0, 0, NULL, NULL);
}

cm_i32 cm_NSWindow_Resize(ns_window_t *win, cm_u32 width, cm_u32 height) {
    if (!win || !g_coxnu || width == 0 || height == 0) return CM_ERR_INVAL;
    cowin_req_t req;
    memset(&req, 0, sizeof(req));
    req.op = COWIN_OP_RESIZE;
    req.window_id = win->window_id;
    req.width = width;
    req.height = height;
    cm_i64 rc = g_coxnu->hal.hypercall(g_coxnu->hal.ctx, COMAC_HC_COWIN_REQUEST,
                                       (cm_u64)(cm_usize)&req, 0, 0, 0, 0, 0, NULL, NULL);
    if (rc < 0 || req.result < 0 || req.surface_ptr == 0) {
        return CM_ERR_IO;
    }
    win->width = width;
    win->height = height;
    win->cg.pixels = (cm_u32 *)(cm_usize)req.surface_ptr;
    win->cg.width = width;
    win->cg.height = height;
    win->cg.stride_pixels = req.stride_bytes / 4u;
    return CM_OK;
}

void cm_NSWindow_Show(ns_window_t *win) {
    if (!win || !g_coxnu) return;
    cowin_req_t req;
    memset(&req, 0, sizeof(req));
    req.op = COWIN_OP_SHOW;
    req.window_id = win->window_id;
    req.visible = 1;
    g_coxnu->hal.hypercall(g_coxnu->hal.ctx, COMAC_HC_COWIN_REQUEST,
                           (cm_u64)(cm_usize)&req, 0, 0, 0, 0, 0, NULL, NULL);
}

cg_context_t *cm_NSWindow_GetCGContext(ns_window_t *win) {
    return win ? &win->cg : NULL;
}

void cm_NSWindow_FlushRect(ns_window_t *win, cm_u32 x, cm_u32 y, cm_u32 w, cm_u32 h) {
    if (!win || !g_coxnu) return;
    cowin_req_t req;
    memset(&req, 0, sizeof(req));
    req.op = COWIN_OP_PRESENT;
    req.window_id = win->window_id;
    req.dirty_x = x;
    req.dirty_y = y;
    req.dirty_w = w;
    req.dirty_h = h;
    g_coxnu->hal.hypercall(g_coxnu->hal.ctx, COMAC_HC_COWIN_REQUEST,
                           (cm_u64)(cm_usize)&req, 0, 0, 0, 0, 0, NULL, NULL);
}

void cm_NSWindow_Flush(ns_window_t *win) {
    if (!win) return;
    cm_NSWindow_FlushRect(win, 0, 0, win->width, win->height);
}

void cm_NSWindow_Close(ns_window_t *win) {
    if (!win || !g_coxnu) return;
    cowin_req_t req;
    memset(&req, 0, sizeof(req));
    req.op = COWIN_OP_DESTROY;
    req.window_id = win->window_id;
    g_coxnu->hal.hypercall(g_coxnu->hal.ctx, COMAC_HC_COWIN_REQUEST,
                           (cm_u64)(cm_usize)&req, 0, 0, 0, 0, 0, NULL, NULL);
    win->is_open = 0;
    free(win);
}

cm_i32 cm_NSApp_PollEvent(coinput_event_t *out_ev) {
    if (!g_coxnu || !out_ev) return 0;
    cowin_req_t wreq;
    memset(&wreq, 0, sizeof(wreq));
    wreq.op = COWIN_OP_PUMP_MESSAGES;
    g_coxnu->hal.hypercall(g_coxnu->hal.ctx, COMAC_HC_COWIN_REQUEST,
                           (cm_u64)(cm_usize)&wreq, 0, 0, 0, 0, 0, NULL, NULL);

    return (cm_i32)g_coxnu->hal.hypercall(g_coxnu->hal.ctx, COMAC_HC_COINPUT_POLL,
                                          (cm_u64)(cm_usize)out_ev, 1, 0, 0, 0, 0, NULL, NULL);
}

void cm_NSApp_RunLoopOnce(cm_u32 sleep_ms) {
    if (!g_coxnu) return;
    cowin_req_t wreq;
    memset(&wreq, 0, sizeof(wreq));
    wreq.op = COWIN_OP_PUMP_MESSAGES;
    g_coxnu->hal.hypercall(g_coxnu->hal.ctx, COMAC_HC_COWIN_REQUEST,
                           (cm_u64)(cm_usize)&wreq, 0, 0, 0, 0, 0, NULL, NULL);
    if (sleep_ms > 0) {
        g_coxnu->hal.hypercall(g_coxnu->hal.ctx, COMAC_HC_SLEEP_MS,
                               sleep_ms, 0, 0, 0, 0, 0, NULL, NULL);
    }
}

cm_i32 cm_NSApp_IsHeadless(void) {
    return comac_cowin_is_headless();
}

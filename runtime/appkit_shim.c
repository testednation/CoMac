/*
 * Clean-Room AppKit Shims (NSApplication, NSWindow, NSView, NSButton,
 * NSTextField, NSMenu, NSMenuItem, NSProcessInfo) (v0.2.1)
 *
 * Bridges real macOS Cocoa Objective-C GUI apps to native Windows HWNDs
 * via `cowin` + `coinput` + `CoreGraphics` software rendering.
 */

#include "darwin_runtime.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern int comac_cowin_is_headless(void);

/* ==================== Low-level CoMac C AppKit API (v0.1/v0.2 compat) ==================== */

ns_window_t *cm_NSWindow_Create(const char *title, cm_u32 width, cm_u32 height) {
    if (!g_coxnu || width == 0 || height == 0) return NULL;

    cowin_req_t req;
    memset(&req, 0, sizeof(req));
    req.op = COWIN_OP_CREATE;
    req.x = 120;
    req.y = 120;
    req.width = width;
    req.height = height;
    snprintf(req.title, sizeof(req.title), "%s", title ? title : "CoMac App");

    cm_i64 rc = g_coxnu->hal.hypercall(g_coxnu->hal.ctx, COMAC_HC_COWIN_REQUEST,
                                       (cm_u64)(cm_usize)&req, 0, 0, 0, 0, 0, NULL, NULL);
    if (rc < 0 || req.result < 0 || req.surface_ptr == 0) {
        return NULL;
    }

    ns_window_t *win = (ns_window_t *)calloc(1, sizeof(ns_window_t));
    if (!win) {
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

/* ==================== Full Cocoa Objective-C AppKit Classes ==================== */

#define COCOA_TITLEBAR_H    34
#define COCOA_MAX_SUBVIEWS  48
#define COCOA_MAX_WINDOWS   8
#define COCOA_MAX_CLICKS    32

typedef struct cocoa_rect {
    double x, y, w, h;
} cocoa_rect_t;

typedef struct cocoa_view_data {
    cocoa_rect_t frame;
    cm_id        subviews[COCOA_MAX_SUBVIEWS];
    cm_u32       subview_count;
    cm_id        owner_window;
    char         text[128];
    cm_i32       alignment; /* 0=left, 1=center, 2=right */
    cm_i32       editable;
    cm_id        target;
    cm_SEL       action;
    cm_u32       bg_argb;
} cocoa_view_data_t;

typedef struct cocoa_window_data {
    ns_window_t *native_win;
    cm_id        content_view;
    cm_id        delegate;
    cm_u32       content_w;
    cm_u32       content_h;
    int          visible;
    char         title[128];
} cocoa_window_data_t;

typedef struct cocoa_app_data {
    cm_id  delegate;
    cm_id  main_menu;
    int    running;
    int    terminated;
    cm_id  windows[COCOA_MAX_WINDOWS];
    cm_u32 window_count;
} cocoa_app_data_t;

#if defined(__STDC_VERSION__) && __STDC_VERSION__ >= 201112L
_Static_assert(sizeof(cocoa_view_data_t)   <= 1024, "cocoa_view_data_t exceeds 1024-byte ObjC payload");
_Static_assert(sizeof(cocoa_window_data_t) <= 1024, "cocoa_window_data_t exceeds 1024-byte ObjC payload");
_Static_assert(sizeof(cocoa_app_data_t)    <= 1024, "cocoa_app_data_t exceeds 1024-byte ObjC payload");
#endif

typedef struct sim_click {
    cm_i32 x;
    cm_i32 y;
} sim_click_t;

static cm_id       g_shared_app = NULL;
static cm_id       g_process_info = NULL;
static sim_click_t g_sim_clicks[COCOA_MAX_CLICKS];
static cm_u32      g_sim_click_count = 0;

void appkit_queue_simulated_click(cm_i32 x, cm_i32 y) {
    if (g_sim_click_count < COCOA_MAX_CLICKS) {
        g_sim_clicks[g_sim_click_count].x = x;
        g_sim_clicks[g_sim_click_count].y = y;
        g_sim_click_count++;
    }
}

static const char *nsstr_cstr(cm_id nsstr) {
    if (!nsstr) return "";
    const char *s = (const char *)cm_objc_msgSend(nsstr, cm_sel_registerName("UTF8String"), 0, 0, 0, 0);
    return s ? s : "";
}

static cm_id make_nsstr(const char *s) {
    return cm_objc_msgSend(cm_objc_getClass("NSString"),
                           cm_sel_registerName("stringWithUTF8String:"),
                           (cm_usize)(s ? s : ""), 0, 0, 0);
}

static void cocoa_render_window(cm_id win_obj) {
    cocoa_window_data_t *wd = (cocoa_window_data_t *)cm_objc_instancePayload(win_obj);
    if (!wd || !wd->native_win) return;
    cg_context_t *cg = cm_NSWindow_GetCGContext(wd->native_win);
    if (!cg) return;

    cm_u32 tw = wd->native_win->width;
    cm_u32 th = wd->native_win->height;

    /* 1. Dark macOS Sonoma window background (#1C1C1E) */
    cm_CGContextSetRGBFillColor(cg, 28, 28, 30, 255);
    cm_CGContextFillRect(cg, 0, 0, tw, th);

    /* 2. macOS Titlebar chrome (#2C2C2E) + traffic lights */
    cm_CGContextSetRGBFillColor(cg, 44, 44, 46, 255);
    cm_CGContextFillRect(cg, 0, 0, tw, COCOA_TITLEBAR_H);
    cm_CGContextSetRGBFillColor(cg, 62, 62, 66, 255);
    cm_CGContextFillRect(cg, 0, COCOA_TITLEBAR_H - 1, tw, 1);

    cm_CGContextSetRGBFillColor(cg, 255, 95, 86, 255);
    cm_CGContextFillCircle(cg, 18, 17, 6);
    cm_CGContextSetRGBFillColor(cg, 255, 189, 46, 255);
    cm_CGContextFillCircle(cg, 38, 17, 6);
    cm_CGContextSetRGBFillColor(cg, 39, 201, 63, 255);
    cm_CGContextFillCircle(cg, 58, 17, 6);

    const char *title = wd->title[0] ? wd->title : "CoMac App";
    cm_i32 tlen = (cm_i32)strlen(title) * 8;
    cm_i32 tx = ((cm_i32)tw - tlen) / 2;
    if (tx < 76) tx = 76;
    cm_CGContextDrawTextScaled(cg, tx, 13, title, 0xFFE5E5EAu, 1);

    /* 3. Render content view subviews (flipping Cocoa bottom-left Y to top-down Y) */
    cocoa_view_data_t *cv = (cocoa_view_data_t *)cm_objc_instancePayload(wd->content_view);
    if (!cv) {
        cm_NSWindow_Flush(wd->native_win);
        return;
    }

    for (cm_u32 i = 0; i < cv->subview_count; ++i) {
        cm_id sv = cv->subviews[i];
        cocoa_view_data_t *vd = (cocoa_view_data_t *)cm_objc_instancePayload(sv);
        if (!vd) continue;
        const char *cls = cm_objc_className(sv);

        cm_i32 x = (cm_i32)vd->frame.x;
        cm_i32 w = (cm_i32)vd->frame.w;
        cm_i32 h = (cm_i32)vd->frame.h;
        cm_i32 y = COCOA_TITLEBAR_H + ((cm_i32)wd->content_h - (cm_i32)(vd->frame.y + vd->frame.h));
        if (w <= 0 || h <= 0) continue;

        if (strcmp(cls, "NSTextField") == 0) {
            /* Sleek macOS LCD / text display */
            cm_CGContextSetRGBFillColor(cg, 58, 58, 62, 255);
            cm_CGContextFillRoundedRect(cg, x, y, (cm_u32)w, (cm_u32)h, 8);
            cm_CGContextSetRGBFillColor(cg, 18, 18, 22, 255);
            cm_CGContextFillRoundedRect(cg, x + 1, y + 1, (cm_u32)(w - 2), (cm_u32)(h - 2), 7);

            cm_u32 scale = (h >= 36 && (cm_i32)strlen(vd->text) * 24 <= w - 16) ? 3u :
                           (h >= 24 && (cm_i32)strlen(vd->text) * 16 <= w - 12) ? 2u : 1u;
            cm_i32 text_w = (cm_i32)(strlen(vd->text) * 8u * scale);
            cm_i32 text_h = (cm_i32)(8u * scale);
            cm_i32 txp = x + 10;
            if (vd->alignment == 2) txp = x + w - text_w - 12;
            else if (vd->alignment == 1) txp = x + (w - text_w) / 2;
            if (txp < x + 6) txp = x + 6;
            cm_i32 typ = y + (h - text_h) / 2;
            cm_CGContextDrawTextScaled(cg, txp, typ, vd->text, 0xFFFFFFFFu, scale);
        } else if (strcmp(cls, "NSButton") == 0) {
            /* macOS Calculator / Cocoa button styling */
            const char *lbl = vd->text;
            int is_op = (lbl[0] == '+' || lbl[0] == '-' || lbl[0] == '*' ||
                         lbl[0] == '/' || lbl[0] == '=');
            int is_fn = (strcmp(lbl, "C") == 0 || strcmp(lbl, "AC") == 0 ||
                         strcmp(lbl, "Clear") == 0 || strcmp(lbl, "Reset") == 0);
            if (is_op) {
                cm_CGContextSetRGBFillColor(cg, 255, 159, 10, 255); /* macOS orange */
            } else if (is_fn) {
                cm_CGContextSetRGBFillColor(cg, 10, 132, 255, 255); /* macOS blue */
            } else {
                cm_CGContextSetRGBFillColor(cg, 62, 62, 68, 255);   /* macOS dark button */
            }
            cm_CGContextFillRoundedRect(cg, x, y, (cm_u32)w, (cm_u32)h, 12);

            cm_u32 scale = ((cm_i32)strlen(lbl) <= 2 && h >= 40) ? 2u : 1u;
            cm_i32 text_w = (cm_i32)(strlen(lbl) * 8u * scale);
            cm_i32 text_h = (cm_i32)(8u * scale);
            cm_i32 btx = x + (w - text_w) / 2;
            cm_i32 bty = y + (h - text_h) / 2;
            cm_CGContextDrawTextScaled(cg, btx, bty, lbl, 0xFFFFFFFFu, scale);
        } else {
            /* Generic NSView card */
            cm_u32 bg = vd->bg_argb ? vd->bg_argb : 0xFF28282Du;
            cm_CGContextSetRGBFillColor(cg, (bg >> 16) & 0xFFu, (bg >> 8) & 0xFFu, bg & 0xFFu, 255);
            cm_CGContextFillRoundedRect(cg, x, y, (cm_u32)w, (cm_u32)h, 8);
        }
    }

    cm_NSWindow_Flush(wd->native_win);
}

static void cocoa_rerender_all(void) {
    if (!g_shared_app) return;
    cocoa_app_data_t *ad = (cocoa_app_data_t *)cm_objc_instancePayload(g_shared_app);
    if (!ad) return;
    for (cm_u32 i = 0; i < ad->window_count; ++i) {
        cocoa_window_data_t *wd = (cocoa_window_data_t *)cm_objc_instancePayload(ad->windows[i]);
        if (wd && wd->visible) {
            cocoa_render_window(ad->windows[i]);
        }
    }
}

static void cocoa_dispatch_click(cm_id win_obj, cm_i32 mx, cm_i32 my) {
    cocoa_window_data_t *wd = (cocoa_window_data_t *)cm_objc_instancePayload(win_obj);
    if (!wd) return;
    cocoa_view_data_t *cv = (cocoa_view_data_t *)cm_objc_instancePayload(wd->content_view);
    if (!cv) return;

    for (cm_u32 i = 0; i < cv->subview_count; ++i) {
        cm_id sv = cv->subviews[i];
        cocoa_view_data_t *vd = (cocoa_view_data_t *)cm_objc_instancePayload(sv);
        if (!vd || strcmp(cm_objc_className(sv), "NSButton") != 0) continue;

        cm_i32 x = (cm_i32)vd->frame.x;
        cm_i32 w = (cm_i32)vd->frame.w;
        cm_i32 h = (cm_i32)vd->frame.h;
        cm_i32 y = COCOA_TITLEBAR_H + ((cm_i32)wd->content_h - (cm_i32)(vd->frame.y + vd->frame.h));

        if (mx >= x && mx < x + w && my >= y && my < y + h) {
            if (vd->target && vd->action) {
                cm_objc_msgSend(vd->target, vd->action, (cm_usize)sv, 0, 0, 0);
                cocoa_render_window(win_obj);
            }
            return;
        }
    }
}

/* --- NSProcessInfo IMPs --- */
static cm_id imp_procinfo_shared(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)self; (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    if (!g_process_info) {
        g_process_info = cm_objc_allocInstance("NSProcessInfo", 64);
    }
    return g_process_info;
}

static cm_id imp_procinfo_name(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)self; (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    const char *p = (g_coxnu && g_coxnu->active_image && g_coxnu->active_image->exec_path[0])
                        ? g_coxnu->active_image->exec_path
                        : "CoMacApp";
    const char *base = p;
    for (const char *q = p; *q; ++q) {
        if (*q == '\\' || *q == '/') base = q + 1;
    }
    return make_nsstr(base);
}

/* --- NSApplication IMPs --- */
static cm_id imp_nsapp_shared(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)self; (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    if (!g_shared_app) {
        g_shared_app = cm_objc_allocInstance("NSApplication", sizeof(cocoa_app_data_t));
    }
    return g_shared_app;
}

static cm_id imp_nsapp_setDelegate(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a1; (void)a2; (void)a3;
    cocoa_app_data_t *ad = (cocoa_app_data_t *)cm_objc_instancePayload(self);
    if (ad) ad->delegate = (cm_id)a0;
    return NULL;
}

static cm_id imp_nsapp_setMainMenu(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a1; (void)a2; (void)a3;
    cocoa_app_data_t *ad = (cocoa_app_data_t *)cm_objc_instancePayload(self);
    if (ad) ad->main_menu = (cm_id)a0;
    return NULL;
}

static cm_id imp_nsapp_noop(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)self; (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    return (cm_id)1;
}

static cm_id imp_nsapp_finishLaunching(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    cocoa_app_data_t *ad = (cocoa_app_data_t *)cm_objc_instancePayload(self);
    if (ad && ad->delegate) {
        cm_objc_msgSend(ad->delegate, cm_sel_registerName("applicationDidFinishLaunching:"), 0, 0, 0, 0);
    }
    return NULL;
}

static cm_id imp_nsapp_terminate(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    cocoa_app_data_t *ad = (cocoa_app_data_t *)cm_objc_instancePayload(self);
    if (ad) {
        ad->terminated = 1;
        ad->running = 0;
    }
    return NULL;
}

static cm_id imp_nsapp_run(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    cocoa_app_data_t *ad = (cocoa_app_data_t *)cm_objc_instancePayload(self);
    if (!ad) return NULL;
    ad->running = 1;
    ad->terminated = 0;

    cocoa_rerender_all();

    /* Execute any scripted CLI --click X,Y interactions (works in both headless & interactive!) */
    if (g_sim_click_count > 0 && ad->window_count > 0) {
        for (cm_u32 i = 0; i < g_sim_click_count && !ad->terminated; ++i) {
            cocoa_dispatch_click(ad->windows[0], g_sim_clicks[i].x, g_sim_clicks[i].y);
        }
        g_sim_click_count = 0;
    }

    if (cm_NSApp_IsHeadless()) {
        cocoa_rerender_all();
        ad->running = 0;
        /* Close native windows cleanly on headless exit */
        for (cm_u32 i = 0; i < ad->window_count; ++i) {
            cocoa_window_data_t *wd = (cocoa_window_data_t *)cm_objc_instancePayload(ad->windows[i]);
            if (wd && wd->native_win) {
                cm_NSWindow_Close(wd->native_win);
                wd->native_win = NULL;
            }
        }
        return NULL;
    }

    /* Interactive Win32 event loop */
    while (ad->running && !ad->terminated) {
        coinput_event_t ev;
        while (cm_NSApp_PollEvent(&ev) > 0) {
            cm_id target_win = NULL;
            for (cm_u32 i = 0; i < ad->window_count; ++i) {
                cocoa_window_data_t *wd = (cocoa_window_data_t *)cm_objc_instancePayload(ad->windows[i]);
                if (wd && wd->native_win && wd->native_win->window_id == ev.window_id) {
                    target_win = ad->windows[i];
                    break;
                }
            }
            if (ev.type == COINPUT_MOUSE_DOWN && ev.button == 0 && target_win) {
                cocoa_dispatch_click(target_win, ev.x, ev.y);
            } else if (ev.type == COINPUT_WINDOW_CLOSE ||
                       (ev.type == COINPUT_KEY_DOWN && ev.keycode == 27)) {
                if (target_win) {
                    cocoa_window_data_t *wd = (cocoa_window_data_t *)cm_objc_instancePayload(target_win);
                    if (wd && wd->delegate) {
                        cm_objc_msgSend(wd->delegate, cm_sel_registerName("windowShouldClose:"),
                                        (cm_usize)target_win, 0, 0, 0);
                    }
                }
                ad->terminated = 1;
                ad->running = 0;
                break;
            }
        }
        if (ad->running && !ad->terminated) {
            cm_NSApp_RunLoopOnce(16);
        }
    }

    for (cm_u32 i = 0; i < ad->window_count; ++i) {
        cocoa_window_data_t *wd = (cocoa_window_data_t *)cm_objc_instancePayload(ad->windows[i]);
        if (wd && wd->native_win) {
            cm_NSWindow_Close(wd->native_win);
            wd->native_win = NULL;
        }
    }
    return NULL;
}

/* --- NSWindow IMPs --- */
static cm_id imp_nswin_initWithContentRect(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    cocoa_window_data_t *wd = (cocoa_window_data_t *)cm_objc_instancePayload(self);
    if (!wd) return self;

    double w = 320.0, h = 420.0;
    const double *rect = (const double *)cm_objc_get_stack_args();
    if (rect && rect[2] > 0 && rect[3] > 0) {
        w = rect[2];
        h = rect[3];
    }
    wd->content_w = (cm_u32)w;
    wd->content_h = (cm_u32)h;
    snprintf(wd->title, sizeof(wd->title), "CoMac Window");
    wd->native_win = cm_NSWindow_Create(wd->title, wd->content_w, wd->content_h + COCOA_TITLEBAR_H);

    wd->content_view = cm_objc_allocInstance("NSView", sizeof(cocoa_view_data_t));
    cocoa_view_data_t *cv = (cocoa_view_data_t *)cm_objc_instancePayload(wd->content_view);
    if (cv) {
        cv->frame.x = 0; cv->frame.y = 0; cv->frame.w = w; cv->frame.h = h;
        cv->owner_window = self;
    }

    if (g_shared_app) {
        cocoa_app_data_t *ad = (cocoa_app_data_t *)cm_objc_instancePayload(g_shared_app);
        if (ad && ad->window_count < COCOA_MAX_WINDOWS) {
            ad->windows[ad->window_count++] = self;
        }
    }
    return self;
}

static cm_id imp_nswin_setTitle(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a1; (void)a2; (void)a3;
    cocoa_window_data_t *wd = (cocoa_window_data_t *)cm_objc_instancePayload(self);
    if (!wd) return NULL;
    const char *t = nsstr_cstr((cm_id)a0);
    snprintf(wd->title, sizeof(wd->title), "%s", t);
    if (wd->native_win) cm_NSWindow_SetTitle(wd->native_win, wd->title);
    if (wd->visible) cocoa_render_window(self);
    return NULL;
}

static cm_id imp_nswin_setDelegate(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a1; (void)a2; (void)a3;
    cocoa_window_data_t *wd = (cocoa_window_data_t *)cm_objc_instancePayload(self);
    if (wd) wd->delegate = (cm_id)a0;
    return NULL;
}

static cm_id imp_nswin_contentView(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    cocoa_window_data_t *wd = (cocoa_window_data_t *)cm_objc_instancePayload(self);
    return wd ? wd->content_view : NULL;
}

static cm_id imp_nswin_makeKeyAndOrderFront(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    cocoa_window_data_t *wd = (cocoa_window_data_t *)cm_objc_instancePayload(self);
    if (!wd) return NULL;
    wd->visible = 1;
    if (wd->native_win) {
        cm_NSWindow_Show(wd->native_win);
        cocoa_render_window(self);
    }
    return NULL;
}

/* --- NSView / NSButton / NSTextField IMPs --- */
static cm_id imp_nsview_initWithFrame(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    cocoa_view_data_t *vd = (cocoa_view_data_t *)cm_objc_instancePayload(self);
    const double *rect = (const double *)cm_objc_get_stack_args();
    if (vd && rect) {
        vd->frame.x = rect[0];
        vd->frame.y = rect[1];
        vd->frame.w = rect[2];
        vd->frame.h = rect[3];
    }
    return self;
}

static cm_id imp_nsview_addSubview(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a1; (void)a2; (void)a3;
    cocoa_view_data_t *parent = (cocoa_view_data_t *)cm_objc_instancePayload(self);
    cocoa_view_data_t *child = (cocoa_view_data_t *)cm_objc_instancePayload((cm_id)a0);
    if (parent && child && parent->subview_count < COCOA_MAX_SUBVIEWS) {
        parent->subviews[parent->subview_count++] = (cm_id)a0;
        child->owner_window = parent->owner_window;
    }
    return NULL;
}

static cm_id imp_ctrl_setStringValue(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a1; (void)a2; (void)a3;
    cocoa_view_data_t *vd = (cocoa_view_data_t *)cm_objc_instancePayload(self);
    if (!vd) return NULL;
    snprintf(vd->text, sizeof(vd->text), "%s", nsstr_cstr((cm_id)a0));
    if (vd->owner_window) {
        cocoa_window_data_t *wd = (cocoa_window_data_t *)cm_objc_instancePayload(vd->owner_window);
        if (wd && wd->visible) cocoa_render_window(vd->owner_window);
    }
    return NULL;
}

static cm_id imp_ctrl_getStringValue(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    cocoa_view_data_t *vd = (cocoa_view_data_t *)cm_objc_instancePayload(self);
    return make_nsstr(vd ? vd->text : "");
}

static cm_id imp_ctrl_setAlignment(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a1; (void)a2; (void)a3;
    cocoa_view_data_t *vd = (cocoa_view_data_t *)cm_objc_instancePayload(self);
    if (vd) vd->alignment = (cm_i32)a0;
    return NULL;
}

static cm_id imp_ctrl_setEditable(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a1; (void)a2; (void)a3;
    cocoa_view_data_t *vd = (cocoa_view_data_t *)cm_objc_instancePayload(self);
    if (vd) vd->editable = (cm_i32)a0;
    return NULL;
}

static cm_id imp_btn_setTarget(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a1; (void)a2; (void)a3;
    cocoa_view_data_t *vd = (cocoa_view_data_t *)cm_objc_instancePayload(self);
    if (vd) vd->target = (cm_id)a0;
    return NULL;
}

static cm_id imp_btn_setAction(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a1; (void)a2; (void)a3;
    cocoa_view_data_t *vd = (cocoa_view_data_t *)cm_objc_instancePayload(self);
    if (vd) vd->action = (cm_SEL)a0;
    return NULL;
}

/* --- NSMenu / NSMenuItem IMPs --- */
static cm_id imp_menu_initWithTitle(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    return self;
}

void appkit_register_objc_classes(void) {
    g_shared_app = NULL;
    g_process_info = NULL;

    cm_objc_registerMethod("NSProcessInfo", "processInfo", imp_procinfo_shared);
    cm_objc_registerMethod("NSProcessInfo", "processName", imp_procinfo_name);

    cm_objc_registerMethod("NSApplication", "sharedApplication", imp_nsapp_shared);
    cm_objc_registerMethod("NSApplication", "setActivationPolicy:", imp_nsapp_noop);
    cm_objc_registerMethod("NSApplication", "setDelegate:", imp_nsapp_setDelegate);
    cm_objc_registerMethod("NSApplication", "setMainMenu:", imp_nsapp_setMainMenu);
    cm_objc_registerMethod("NSApplication", "finishLaunching", imp_nsapp_finishLaunching);
    cm_objc_registerMethod("NSApplication", "activateIgnoringOtherApps:", imp_nsapp_noop);
    cm_objc_registerMethod("NSApplication", "run", imp_nsapp_run);
    cm_objc_registerMethod("NSApplication", "terminate:", imp_nsapp_terminate);

    cm_objc_registerMethod("NSWindow", "initWithContentRect:styleMask:backing:defer:", imp_nswin_initWithContentRect);
    cm_objc_registerMethod("NSWindow", "setTitle:", imp_nswin_setTitle);
    cm_objc_registerMethod("NSWindow", "setReleasedWhenClosed:", imp_nsapp_noop);
    cm_objc_registerMethod("NSWindow", "setDelegate:", imp_nswin_setDelegate);
    cm_objc_registerMethod("NSWindow", "contentView", imp_nswin_contentView);
    cm_objc_registerMethod("NSWindow", "makeKeyAndOrderFront:", imp_nswin_makeKeyAndOrderFront);

    cm_objc_registerMethod("NSView", "initWithFrame:", imp_nsview_initWithFrame);
    cm_objc_registerMethod("NSView", "addSubview:", imp_nsview_addSubview);

    cm_objc_registerMethod("NSTextField", "setStringValue:", imp_ctrl_setStringValue);
    cm_objc_registerMethod("NSTextField", "stringValue", imp_ctrl_getStringValue);
    cm_objc_registerMethod("NSTextField", "setAlignment:", imp_ctrl_setAlignment);
    cm_objc_registerMethod("NSTextField", "setEditable:", imp_ctrl_setEditable);
    cm_objc_registerMethod("NSTextField", "setBezeled:", imp_nsapp_noop);
    cm_objc_registerMethod("NSTextField", "setDrawsBackground:", imp_nsapp_noop);

    cm_objc_registerMethod("NSButton", "setTitle:", imp_ctrl_setStringValue);
    cm_objc_registerMethod("NSButton", "title", imp_ctrl_getStringValue);
    cm_objc_registerMethod("NSButton", "setTarget:", imp_btn_setTarget);
    cm_objc_registerMethod("NSButton", "setAction:", imp_btn_setAction);
    cm_objc_registerMethod("NSButton", "setBezelStyle:", imp_nsapp_noop);

    cm_objc_registerMethod("NSMenu", "addItem:", imp_nsapp_noop);
    cm_objc_registerMethod("NSMenuItem", "initWithTitle:action:keyEquivalent:", imp_menu_initWithTitle);
    cm_objc_registerMethod("NSMenuItem", "setSubmenu:", imp_nsapp_noop);
}

/*
 * Clean-Room AppKit.framework Shims (v0.3.0)
 *
 * Bridges real macOS Cocoa Objective-C GUI apps to native Windows HWNDs
 * via `cowin` + `coinput` + `CoreGraphics` software rendering.
 *
 * Classes supported:
 *   - NSApplication, NSApplicationMain
 *   - NSWindow, NSView, NSControl
 *   - NSButton (push buttons, bezel colors, checkboxes/toggles with state)
 *   - NSTextField (labels, editable text input, colors, fonts, alignment)
 *   - NSProgressIndicator (determinate macOS progress bars)
 *   - NSSlider (interactive macOS track + knob with click-to-set & target/action)
 *   - NSBox (grouped macOS section cards with recursive subviews)
 *   - NSColor, NSFont, NSScreen, NSAlert
 *   - NSPasteboard (bridged to real Windows Win32 Clipboard!)
 *   - NSMenu, NSMenuItem, NSProcessInfo
 */

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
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
    if (rc < 0 || req.result < 0 || req.surface_ptr == 0) return NULL;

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
    win->cg.alpha = 1.0;
    win->cg.line_width = 1.0;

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
    if (rc < 0 || req.result < 0 || req.surface_ptr == 0) return CM_ERR_IO;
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

cg_context_t *cm_NSWindow_GetCGContext(ns_window_t *win) { return win ? &win->cg : NULL; }

void cm_NSWindow_FlushRect(ns_window_t *win, cm_u32 x, cm_u32 y, cm_u32 w, cm_u32 h) {
    if (!win || !g_coxnu) return;
    cowin_req_t req;
    memset(&req, 0, sizeof(req));
    req.op = COWIN_OP_PRESENT;
    req.window_id = win->window_id;
    req.dirty_x = x; req.dirty_y = y; req.dirty_w = w; req.dirty_h = h;
    g_coxnu->hal.hypercall(g_coxnu->hal.ctx, COMAC_HC_COWIN_REQUEST,
                           (cm_u64)(cm_usize)&req, 0, 0, 0, 0, 0, NULL, NULL);
}

void cm_NSWindow_Flush(ns_window_t *win) {
    if (win) cm_NSWindow_FlushRect(win, 0, 0, win->width, win->height);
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

cm_i32 cm_NSApp_IsHeadless(void) { return comac_cowin_is_headless(); }

/* ==================== Full Cocoa Objective-C AppKit Classes ==================== */

#define COCOA_TITLEBAR_H    34
#define COCOA_MAX_SUBVIEWS  48
#define COCOA_MAX_WINDOWS   8
#define COCOA_MAX_CLICKS    32

typedef struct cocoa_rect { double x, y, w, h; } cocoa_rect_t;

typedef struct cocoa_view_data {
    cocoa_rect_t frame;
    cm_id        subviews[COCOA_MAX_SUBVIEWS];
    cm_u32       subview_count;
    cm_id        owner_window;
    cm_id        layer;
    char         text[128];
    cm_i32       alignment;    /* 0=left, 1=center, 2=right */
    cm_i32       editable;
    cm_i32       bezeled;
    cm_i32       draws_bg;
    cm_i32       button_type;  /* 0=push, 3=switch/checkbox, 2=pushOnOff */
    cm_i32       state;        /* 0=off, 1=on */
    cm_i32       hidden;
    cm_id        target;
    cm_SEL       action;
    cm_u32       bg_argb;
    cm_u32       fg_argb;
    cm_u32       bezel_argb;
    double       font_size;
    double       min_val;
    double       max_val;
    double       cur_val;
    double       corner_radius;
    cm_id        superview;
    cm_usize     autoresizing_mask;
    int          suppress_frame_notifs;
    int          in_frame_notif;
    char        *long_text;
    cm_usize     long_text_len;
    cm_id        text_storage;
} cocoa_view_data_t;

typedef struct cocoa_window_data {
    ns_window_t *native_win;
    cm_id        content_view;
    cm_id        focused_view;
    cm_id        delegate;
    cm_u32       content_w;
    cm_u32       content_h;
    int          visible;
    cm_u32       bg_argb;
    cm_u32       bottom_border_h;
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

typedef struct cocoa_color_data { cm_u32 argb; } cocoa_color_data_t;
typedef struct cocoa_font_data  { double size; int bold; char name[48]; } cocoa_font_data_t;
typedef struct cocoa_alert_data { char message[128]; char info[256]; char buttons[4][48]; cm_u32 btn_count; } cocoa_alert_data_t;

#if defined(__STDC_VERSION__) && __STDC_VERSION__ >= 201112L
_Static_assert(sizeof(cocoa_view_data_t)   <= 1024, "cocoa_view_data_t exceeds 1024-byte ObjC payload");
_Static_assert(sizeof(cocoa_window_data_t) <= 1024, "cocoa_window_data_t exceeds 1024-byte ObjC payload");
_Static_assert(sizeof(cocoa_app_data_t)    <= 1024, "cocoa_app_data_t exceeds 1024-byte ObjC payload");
#endif

typedef struct sim_click { cm_i32 x; cm_i32 y; } sim_click_t;

static cm_id       g_shared_app = NULL;
static cm_id       g_process_info = NULL;
static cm_id       g_main_screen = NULL;
static cm_id       g_general_pb = NULL;
static sim_click_t g_sim_clicks[COCOA_MAX_CLICKS];
static cm_u32      g_sim_click_count = 0;
static char        g_sim_text[256] = {0};

void appkit_queue_simulated_click(cm_i32 x, cm_i32 y) {
    if (g_sim_click_count < COCOA_MAX_CLICKS) {
        g_sim_clicks[g_sim_click_count].x = x;
        g_sim_clicks[g_sim_click_count].y = y;
        g_sim_click_count++;
    }
}

void appkit_queue_simulated_text(const char *text) {
    if (text) snprintf(g_sim_text, sizeof(g_sim_text), "%s", text);
}

static const char *nsstr_cstr(cm_id nsstr) { return cm_objc_stringUTF8(nsstr); }

static cm_id make_nsstr(const char *s) {
    return cm_objc_msgSend(cm_objc_getClass("NSString"),
                           cm_sel_registerName("stringWithUTF8String:"),
                           (cm_usize)(s ? s : ""), 0, 0, 0);
}

static cm_id make_nscolor(cm_u32 argb) {
    cm_id c = cm_objc_allocInstance("NSColor", sizeof(cocoa_color_data_t));
    cocoa_color_data_t *cd = (cocoa_color_data_t *)cm_objc_instancePayload(c);
    if (cd) cd->argb = argb;
    return c;
}

static cm_u32 color_argb(cm_id color_obj, cm_u32 fallback) {
    if (!color_obj) return fallback;
    const cocoa_color_data_t *cd = (const cocoa_color_data_t *)cm_objc_instancePayload(color_obj);
    return cd ? cd->argb : fallback;
}

static void cocoa_render_view_tree_ex(cg_context_t *cg, cm_id view_obj,
                                      cm_i32 parent_x, cm_i32 parent_y, cm_i32 parent_h, int parent_flipped) {
    cocoa_view_data_t *vd = (cocoa_view_data_t *)cm_objc_instancePayload(view_obj);
    if (!vd || vd->hidden) return;

    cm_i32 vx = parent_x + (cm_i32)vd->frame.x;
    cm_i32 vw = (cm_i32)vd->frame.w;
    cm_i32 vh = (cm_i32)vd->frame.h;
    cm_i32 vy = parent_flipped
        ? (parent_y + (cm_i32)vd->frame.y)
        : (parent_y + (parent_h - (cm_i32)(vd->frame.y + vd->frame.h)));
    int self_flipped = (cm_objc_hasGuestMethod(view_obj, "isFlipped") &&
                        cm_objc_msgSend(view_obj, cm_sel_registerName("isFlipped"), 0, 0, 0, 0) != NULL) ? 1 : 0;
    if (getenv("COMAC_VIEW_DUMP") != NULL) {
        fprintf(stderr, "  [view] %s frame=(%.1f,%.1f,%.1f,%.1f) -> win=(%d,%d,%d,%d) selfFlip=%d parFlip=%d subs=%u\n",
                cm_objc_className(view_obj), vd->frame.x, vd->frame.y, vd->frame.w, vd->frame.h,
                vx, vy, vw, vh, self_flipped, parent_flipped, (unsigned)vd->subview_count);
    }

    if (cm_objc_isKindOfClassName(view_obj, "NSBox")) {
        cm_u32 fill = vd->bg_argb ? vd->bg_argb : 0xFF23252Bu;
        cm_CGContextSetRGBFillColor(cg, (fill >> 16) & 0xFF, (fill >> 8) & 0xFF, fill & 0xFF, (fill >> 24) & 0xFF);
        cm_CGContextFillRoundedRect(cg, vx, vy, (cm_u32)vw, (cm_u32)vh, vd->corner_radius > 0 ? (cm_u32)vd->corner_radius : 10);
        cm_CGContextSetRGBStrokeColor(cg, 0x3C, 0x40, 0x4C, 0xFF);
        cm_CGContextStrokeRoundedRect(cg, vx, vy, (cm_u32)vw, (cm_u32)vh, vd->corner_radius > 0 ? (cm_u32)vd->corner_radius : 10);
        if (vd->text[0]) {
            cm_CGContextDrawTextScaled(cg, vx + 12, vy + 8, vd->text, 0xFFB8C0D0u, 1);
        }
    } else if (cm_objc_isKindOfClassName(view_obj, "NSButton")) {
        if (vd->button_type == 3) {
            /* macOS Switch / Checkbox */
            cm_i32 box_sz = 18;
            cm_i32 by = vy + (vh - box_sz) / 2;
            if (vd->state) {
                cm_CGContextSetRGBFillColor(cg, 0x0A, 0x84, 0xFF, 0xFF);
                cm_CGContextFillRoundedRect(cg, vx, by, (cm_u32)box_sz, (cm_u32)box_sz, 4);
                /* Crisp white checkmark */
                cm_CGContextSetRGBStrokeColor(cg, 0xFF, 0xFF, 0xFF, 0xFF);
                cm_CGContextDrawLine(cg, vx + 4, by + 9, vx + 7, by + 13);
                cm_CGContextDrawLine(cg, vx + 7, by + 13, vx + 14, by + 5);
                cm_CGContextDrawLine(cg, vx + 4, by + 10, vx + 7, by + 14);
                cm_CGContextDrawLine(cg, vx + 7, by + 14, vx + 14, by + 6);
            } else {
                cm_CGContextSetRGBFillColor(cg, 0x2C, 0x2E, 0x36, 0xFF);
                cm_CGContextFillRoundedRect(cg, vx, by, (cm_u32)box_sz, (cm_u32)box_sz, 4);
                cm_CGContextSetRGBStrokeColor(cg, 0x62, 0x66, 0x72, 0xFF);
                cm_CGContextStrokeRoundedRect(cg, vx, by, (cm_u32)box_sz, (cm_u32)box_sz, 4);
            }
            cm_u32 fg = vd->fg_argb ? vd->fg_argb : 0xFFEAECEFu;
            cm_CGContextDrawTextScaled(cg, vx + box_sz + 8, vy + (vh - 8) / 2, vd->text, fg, 1);
        } else {
            /* Styled macOS Push Button */
            cm_u32 col = vd->bezel_argb;
            if (!col) {
                if (vd->text[0] && (strcmp(vd->text, "+") == 0 || strcmp(vd->text, "-") == 0 ||
                                    strcmp(vd->text, "*") == 0 || strcmp(vd->text, "/") == 0 ||
                                    strcmp(vd->text, "=") == 0 || strcmp(vd->text, "+1") == 0 ||
                                    strcmp(vd->text, "-1") == 0 || strcmp(vd->text, "+10") == 0)) {
                    col = 0xFFFF9F0Au; /* macOS vibrant orange */
                } else if (strcmp(vd->text, "Reset") == 0 || strcmp(vd->text, "Copy") == 0 ||
                           strcmp(vd->text, "Apply") == 0 || strcmp(vd->text, "OK") == 0) {
                    col = 0xFF0A84FFu; /* macOS accent blue */
                } else {
                    col = 0xFF42444Cu; /* macOS dark graphite */
                }
            }
            cm_CGContextSetRGBFillColor(cg, (col >> 16) & 0xFF, (col >> 8) & 0xFF, col & 0xFF, (col >> 24) & 0xFF);
            cm_CGContextFillRoundedRect(cg, vx, vy, (cm_u32)vw, (cm_u32)vh, 10);

            cm_usize tlen = strlen(vd->text);
            cm_u32 scale = (tlen <= 2 && vw >= 48 && vh >= 36) ? 2 : 1;
            cm_i32 tw_px = (cm_i32)(tlen * 8u * scale);
            cm_i32 th_px = (cm_i32)(8u * scale);
            cm_i32 tx = vx + (vw - tw_px) / 2;
            cm_i32 ty = vy + (vh - th_px) / 2;
            cm_u32 fg = vd->fg_argb ? vd->fg_argb : 0xFFFFFFFFu;
            cm_CGContextDrawTextScaled(cg, tx, ty, vd->text, fg, scale);
        }
    } else if (cm_objc_isKindOfClassName(view_obj, "NSTextField")) {
        if (vd->draws_bg || vd->bezeled || vd->bg_argb) {
            cm_u32 bg = vd->bg_argb ? vd->bg_argb : 0xFF141519u;
            cm_CGContextSetRGBFillColor(cg, (bg >> 16) & 0xFF, (bg >> 8) & 0xFF, bg & 0xFF, (bg >> 24) & 0xFF);
            cm_CGContextFillRoundedRect(cg, vx, vy, (cm_u32)vw, (cm_u32)vh, 8);
            cm_CGContextSetRGBStrokeColor(cg, 0x3D, 0x41, 0x4D, 0xFF);
            cm_CGContextStrokeRoundedRect(cg, vx, vy, (cm_u32)vw, (cm_u32)vh, 8);
        }
        cm_usize tlen = strlen(vd->text);
        cm_u32 scale = (vd->font_size >= 20.0 || (vh >= 36 && tlen <= 14)) ? 3 :
                       (vd->font_size >= 14.0 || (vh >= 28 && tlen <= 20)) ? 2 : 1;
        while (scale > 1 && (cm_i32)(tlen * 8u * scale) > vw - 16) scale--;
        cm_i32 tw_px = (cm_i32)(tlen * 8u * scale);
        cm_i32 th_px = (cm_i32)(8u * scale);
        cm_i32 tx = vx + 10;
        if (vd->alignment == 1) tx = vx + (vw - tw_px) / 2;
        else if (vd->alignment == 2) tx = vx + vw - tw_px - 10;
        if (tx < vx + 4) tx = vx + 4;
        cm_i32 ty = vy + (vh - th_px) / 2;
        cm_u32 fg = vd->fg_argb ? vd->fg_argb : 0xFFFFFFFFu;
        cm_CGContextDrawTextScaled(cg, tx, ty, vd->text, fg, scale);
    } else if (cm_objc_isKindOfClassName(view_obj, "NSProgressIndicator")) {
        cm_i32 bar_h = (vh > 14) ? 12 : (vh > 4 ? vh : 10);
        cm_i32 by = vy + (vh - bar_h) / 2;
        cm_CGContextSetRGBFillColor(cg, 0x2C, 0x2E, 0x36, 0xFF);
        cm_CGContextFillRoundedRect(cg, vx, by, (cm_u32)vw, (cm_u32)bar_h, (cm_u32)(bar_h / 2));
        double span = (vd->max_val > vd->min_val) ? (vd->max_val - vd->min_val) : 100.0;
        double frac = (vd->cur_val - vd->min_val) / span;
        if (frac < 0.0) frac = 0.0;
        if (frac > 1.0) frac = 1.0;
        cm_u32 fw = (cm_u32)((double)vw * frac);
        if (fw >= 4) {
            cm_CGContextSetRGBFillColor(cg, 0x0A, 0x84, 0xFF, 0xFF);
            cm_CGContextFillRoundedRect(cg, vx, by, fw, (cm_u32)bar_h, (cm_u32)(bar_h / 2));
        }
    } else if (cm_objc_isKindOfClassName(view_obj, "NSSlider")) {
        cm_i32 track_h = 6;
        cm_i32 ty = vy + (vh - track_h) / 2;
        cm_CGContextSetRGBFillColor(cg, 0x34, 0x36, 0x40, 0xFF);
        cm_CGContextFillRoundedRect(cg, vx, ty, (cm_u32)vw, (cm_u32)track_h, 3);
        double span = (vd->max_val > vd->min_val) ? (vd->max_val - vd->min_val) : 100.0;
        double frac = (vd->cur_val - vd->min_val) / span;
        if (frac < 0.0) frac = 0.0;
        if (frac > 1.0) frac = 1.0;
        cm_i32 kx = vx + (cm_i32)((double)(vw - 16) * frac) + 8;
        if (kx > vx + 3) {
            cm_CGContextSetRGBFillColor(cg, 0x0A, 0x84, 0xFF, 0xFF);
            cm_CGContextFillRoundedRect(cg, vx, ty, (cm_u32)(kx - vx), (cm_u32)track_h, 3);
        }
        /* macOS circular slider thumb */
        cm_CGContextSetRGBFillColor(cg, 0xF2, 0xF4, 0xF8, 0xFF);
        cm_CGContextFillCircle(cg, kx, vy + vh / 2, 9);
    } else if (cm_objc_isKindOfClassName(view_obj, "NSScroller")) {
        cm_CGContextSetRGBFillColor(cg, 0xF2, 0xF3, 0xF5, 0xFF);
        cm_CGContextFillRect(cg, vx, vy, (cm_u32)vw, (cm_u32)vh);
        cm_CGContextSetRGBFillColor(cg, 0xD2, 0xD6, 0xDD, 0xFF);
        cm_CGContextFillRect(cg, vx, vy, 1, (cm_u32)vh);
        if (vw >= 8 && vh >= 32) {
            double prop = (vd->cur_val > 0.05 && vd->cur_val <= 1.0) ? vd->cur_val : 0.25;
            cm_u32 th_px = (cm_u32)((double)(vh - 8) * prop);
            if (th_px < 28) th_px = 28;
            if (th_px > (cm_u32)(vh - 8)) th_px = (cm_u32)(vh - 8);
            cm_CGContextSetRGBFillColor(cg, 0xB4, 0xB9, 0xC2, 0xFF);
            cm_CGContextFillRoundedRect(cg, vx + 3, vy + 4, (cm_u32)(vw - 6), th_px, (cm_u32)((vw - 6) / 2));
        }
    } else if (cm_objc_isKindOfClassName(view_obj, "NSTextView")) {
        cm_u32 bg = vd->bg_argb ? vd->bg_argb : 0xFF1A1E26u;
        cm_u32 fg = vd->fg_argb ? vd->fg_argb : 0xFFE6EDF3u;
        cm_CGContextSetRGBFillColor(cg, (bg >> 16) & 0xFF, (bg >> 8) & 0xFF, bg & 0xFF, (bg >> 24) & 0xFF);
        cm_CGContextFillRect(cg, vx, vy, (cm_u32)vw, (cm_u32)vh);
        const char *txt = (vd->long_text && vd->long_text[0]) ? vd->long_text : vd->text;
        if (txt && txt[0]) {
            cm_i32 font_sz = (vd->font_size >= 9.0 && vd->font_size <= 28.0) ? (cm_i32)vd->font_size : 13;
            cm_i32 line_h = font_sz + 6;
            cm_i32 char_w = (font_sz * 6) / 10;
            if (char_w < 6) char_w = 6;
            cm_i32 max_cols = (vw - 24) / char_w;
            if (max_cols < 12) max_cols = 12;
            if (max_cols > 160) max_cols = 160;
            cm_i32 cy = vy + 12;
            cm_i32 max_y = vy + vh - line_h;
            const char *p = txt;
            while (*p && cy < max_y) {
                char line[180];
                cm_i32 col = 0;
                int is_hdr = (*p == '#');
                int is_quote = (*p == '>');
                const char *line_start = p;
                const char *last_sp_p = NULL;
                cm_i32 last_sp_col = 0;
                while (*p && *p != '\n' && *p != '\r' && col < max_cols) {
                    if (*p == ' ') { last_sp_p = p; last_sp_col = col; }
                    if (*p == '\t') {
                        int sp = 4 - (col & 3);
                        while (sp-- > 0 && col < max_cols) line[col++] = ' ';
                    } else if ((unsigned char)*p >= 0x20u && (unsigned char)*p < 0x7Fu) {
                        line[col++] = *p;
                    } else if ((unsigned char)*p >= 0xC0u) {
                        /* Map smart quotes/dashes cleanly to ASCII for crisp GDI rendering */
                        if ((unsigned char)p[0] == 0xE2 && (unsigned char)p[1] == 0x80) {
                            if ((unsigned char)p[2] == 0x99 || (unsigned char)p[2] == 0x98) line[col++] = '\'';
                            else if ((unsigned char)p[2] == 0x9C || (unsigned char)p[2] == 0x9D) line[col++] = '"';
                            else if ((unsigned char)p[2] == 0x93 || (unsigned char)p[2] == 0x94) line[col++] = '-';
                            p += 2;
                        }
                    }
                    p++;
                }
                if (*p && *p != '\n' && *p != '\r' && last_sp_p && last_sp_col > 8 && p > line_start) {
                    col = last_sp_col;
                    p = last_sp_p + 1;
                }
                line[col] = '\0';
                if (col > 0) {
                    cm_u32 lcol = is_hdr ? 0xFF79C0FFu : (is_quote ? 0xFF9FB4CCu : fg);
                    cm_CGContextDrawTextTrueType(cg, vx + 14, cy, line, lcol,
                                                 "Consolas", font_sz, is_hdr ? 1 : 0);
                }
                cy += line_h;
                if (*p == '\r') p++;
                if (*p == '\n') p++;
            }
        }
    }

    int handled_gpu = appkit_render_gpu_view(cg, view_obj, vx, vy, vw, vh);
    if (!handled_gpu) {
        if (cm_objc_isKindOfClassName(view_obj, "NSImageView") ||
            cm_objc_isKindOfClassName(view_obj, "NSScrollView") ||
            cm_objc_isKindOfClassName(view_obj, "NSTableView")) {
            appkit_render_extended_view(cg, view_obj, vx, vy, vw, vh);
        } else if (vd->bg_argb &&
                   !cm_objc_isKindOfClassName(view_obj, "NSButton") &&
                   !cm_objc_isKindOfClassName(view_obj, "NSTextField") &&
                   !cm_objc_isKindOfClassName(view_obj, "NSBox") &&
                   !cm_objc_isKindOfClassName(view_obj, "NSProgressIndicator") &&
                   !cm_objc_isKindOfClassName(view_obj, "NSSlider")) {
            cm_CGContextSetRGBFillColor(cg, (vd->bg_argb >> 16) & 0xFF, (vd->bg_argb >> 8) & 0xFF,
                                        vd->bg_argb & 0xFF, (vd->bg_argb >> 24) & 0xFF);
            cm_CGContextFillRect(cg, vx, vy, (cm_u32)vw, (cm_u32)vh);
        }

        /* Invoke guest Objective-C custom -drawRect: if overridden on this NSView subclass! */
        if (cm_objc_hasGuestMethod(view_obj, "drawRect:")) {
            double local_rect[4] = { 0.0, 0.0, (double)vw, (double)vh };
            appkit_gfx_push(cg, vx, vy, vh);
            appkit_gfx_set_flipped(self_flipped);
            cm_objc_sendRect(view_obj, "drawRect:", local_rect);
            appkit_gfx_pop();
        }
    }

    for (cm_u32 i = 0; i < vd->subview_count; ++i) {
        cocoa_render_view_tree_ex(cg, vd->subviews[i], vx, vy, vh, self_flipped);
    }
}

static void cocoa_render_view_tree(cg_context_t *cg, cm_id view_obj,
                                   cm_i32 parent_x, cm_i32 parent_y, cm_i32 parent_h) {
    cocoa_render_view_tree_ex(cg, view_obj, parent_x, parent_y, parent_h, 0);
}

void appkit_render_view_subtree(cg_context_t *cg, cm_id view_obj,
                                cm_i32 parent_x, cm_i32 parent_y, cm_i32 parent_h) {
    cocoa_render_view_tree(cg, view_obj, parent_x, parent_y, parent_h);
}

static void cocoa_render_window(cm_id win_obj) {
    cocoa_window_data_t *wd = (cocoa_window_data_t *)cm_objc_instancePayload(win_obj);
    if (!wd || !wd->native_win) return;
    cg_context_t *cg = cm_NSWindow_GetCGContext(wd->native_win);
    if (!cg) return;

    cm_u32 tw = wd->native_win->width;
    cm_u32 th = wd->native_win->height;

    /* macOS dark window background */
    cm_u32 wbg = wd->bg_argb ? wd->bg_argb : 0xFF1C1D21u;
    cm_CGContextSetRGBFillColor(cg, (wbg >> 16) & 0xFF, (wbg >> 8) & 0xFF, wbg & 0xFF, 0xFF);
    cm_CGContextFillRect(cg, 0, 0, tw, th);

    /* macOS Titlebar with traffic lights */
    cm_CGContextSetRGBFillColor(cg, 0x2A, 0x2B, 0x30, 0xFF);
    cm_CGContextFillRect(cg, 0, 0, tw, COCOA_TITLEBAR_H);
    cm_CGContextSetRGBFillColor(cg, 0x3A, 0x3C, 0x44, 0xFF);
    cm_CGContextFillRect(cg, 0, COCOA_TITLEBAR_H - 1, tw, 1);

    cm_CGContextSetRGBFillColor(cg, 0xFF, 0x5F, 0x56, 0xFF);
    cm_CGContextFillCircle(cg, 18, 17, 6);
    cm_CGContextSetRGBFillColor(cg, 0xFF, 0xBD, 0x2E, 0xFF);
    cm_CGContextFillCircle(cg, 38, 17, 6);
    cm_CGContextSetRGBFillColor(cg, 0x27, 0xC9, 0x3F, 0xFF);
    cm_CGContextFillCircle(cg, 58, 17, 6);

    if (wd->title[0]) {
        cm_i32 tlen = (cm_i32)strlen(wd->title);
        cm_i32 tx = ((cm_i32)tw - tlen * 8) / 2;
        if (tx < 76) tx = 76;
        cm_CGContextDrawTextScaled(cg, tx, 13, wd->title, 0xFFE6E8ECu, 1);
    }

    if (cocoa_extended_status_item_count() > 0) {
        appkit_render_status_bar_strip(cg, tw, COCOA_TITLEBAR_H);
    }

    if (wd->bottom_border_h > 0 && wd->bottom_border_h < th) {
        cm_i32 by = (cm_i32)(th - wd->bottom_border_h);
        cm_CGContextSetRGBFillColor(cg, 0xE6, 0xE8, 0xEC, 0xFF);
        cm_CGContextFillRect(cg, 0, by, tw, wd->bottom_border_h);
        cm_CGContextSetRGBFillColor(cg, 0xBE, 0xC2, 0xCA, 0xFF);
        cm_CGContextFillRect(cg, 0, by, tw, 1);
    }

    if (wd->content_view) {
        cocoa_view_data_t *cv = (cocoa_view_data_t *)cm_objc_instancePayload(wd->content_view);
        if (cv) {
            for (cm_u32 i = 0; i < cv->subview_count; ++i) {
                cocoa_render_view_tree(cg, cv->subviews[i], 0, COCOA_TITLEBAR_H, (cm_i32)wd->content_h);
            }
        }
    }

    cm_NSWindow_Flush(wd->native_win);
}

static void cocoa_rerender_all(void) {
    if (!g_shared_app) return;
    cocoa_app_data_t *ad = (cocoa_app_data_t *)cm_objc_instancePayload(g_shared_app);
    if (!ad) return;
    for (cm_u32 i = 0; i < ad->window_count; ++i) {
        cocoa_render_window(ad->windows[i]);
    }
}

static int cocoa_hit_test_tree(cm_id win_obj, cocoa_window_data_t *wd, cm_id view_obj,
                               cm_i32 parent_x, cm_i32 parent_y, cm_i32 parent_h,
                               cm_i32 click_x, cm_i32 click_y) {
    cocoa_view_data_t *vd = (cocoa_view_data_t *)cm_objc_instancePayload(view_obj);
    if (!vd || vd->hidden) return 0;
    cm_i32 vx = parent_x + (cm_i32)vd->frame.x;
    cm_i32 vw = (cm_i32)vd->frame.w;
    cm_i32 vh = (cm_i32)vd->frame.h;
    cm_i32 vy = parent_y + (parent_h - (cm_i32)(vd->frame.y + vd->frame.h));

    /* Check children in reverse z-order first */
    for (cm_i32 i = (cm_i32)vd->subview_count - 1; i >= 0; --i) {
        if (cocoa_hit_test_tree(win_obj, wd, vd->subviews[i], vx, vy, vh, click_x, click_y)) {
            return 1;
        }
    }

    if (click_x < vx || click_x >= vx + vw || click_y < vy || click_y >= vy + vh) return 0;

    if (cm_objc_isKindOfClassName(view_obj, "NSButton")) {
        if (vd->button_type == 3 || vd->button_type == 2) {
            vd->state = vd->state ? 0 : 1;
        }
        if (vd->target && vd->action) {
            cm_objc_msgSend(vd->target, vd->action, (cm_usize)view_obj, 0, 0, 0);
        }
        cocoa_render_window(win_obj);
        return 1;
    } else if (cm_objc_isKindOfClassName(view_obj, "NSSlider")) {
        double frac = (vw > 0) ? ((double)(click_x - vx) / (double)vw) : 0.0;
        if (frac < 0.0) frac = 0.0;
        if (frac > 1.0) frac = 1.0;
        double span = (vd->max_val > vd->min_val) ? (vd->max_val - vd->min_val) : 100.0;
        vd->cur_val = vd->min_val + frac * span;
        if (vd->target && vd->action) {
            cm_objc_msgSend(vd->target, vd->action, (cm_usize)view_obj, 0, 0, 0);
        }
        cocoa_render_window(win_obj);
        return 1;
    } else if (cm_objc_isKindOfClassName(view_obj, "NSTextField") && vd->editable) {
        wd->focused_view = view_obj;
        cocoa_render_window(win_obj);
        return 1;
    } else if (appkit_hit_test_extended_view(view_obj, vx, vy, click_x, click_y) ||
               appkit_hit_test_swiftui_view(view_obj, click_x, click_y) ||
               appkit_hit_test_cocoa_extended_view(view_obj, vx, vy, vw, vh, click_x, click_y)) {
        cocoa_render_window(win_obj);
        return 1;
    }
    return 0;
}

static void cocoa_dispatch_click(cm_id win_obj, cm_i32 click_x, cm_i32 click_y) {
    cocoa_window_data_t *wd = (cocoa_window_data_t *)cm_objc_instancePayload(win_obj);
    if (!wd || !wd->content_view) return;
    /* Red traffic light closes window */
    if (click_x >= 10 && click_x <= 26 && click_y >= 9 && click_y <= 25) {
        if (g_shared_app) {
            cocoa_app_data_t *ad = (cocoa_app_data_t *)cm_objc_instancePayload(g_shared_app);
            if (ad) { ad->terminated = 1; ad->running = 0; }
        }
        return;
    }
    cocoa_view_data_t *cv = (cocoa_view_data_t *)cm_objc_instancePayload(wd->content_view);
    if (!cv) return;
    for (cm_i32 i = (cm_i32)cv->subview_count - 1; i >= 0; --i) {
        if (cocoa_hit_test_tree(win_obj, wd, cv->subviews[i], 0, COCOA_TITLEBAR_H,
                                (cm_i32)wd->content_h, click_x, click_y)) {
            return;
        }
    }
}

static void cocoa_dispatch_char(cm_id win_obj, char ch) {
    cocoa_window_data_t *wd = (cocoa_window_data_t *)cm_objc_instancePayload(win_obj);
    if (!wd || !wd->focused_view) return;
    cocoa_view_data_t *vd = (cocoa_view_data_t *)cm_objc_instancePayload(wd->focused_view);
    if (!vd || !vd->editable) return;
    cm_usize len = strlen(vd->text);
    if (ch == '\b' || ch == 127) {
        if (len > 0) vd->text[len - 1] = '\0';
    } else if ((unsigned char)ch >= 32 && (unsigned char)ch <= 126 && len + 1 < sizeof(vd->text)) {
        vd->text[len] = ch;
        vd->text[len + 1] = '\0';
    }
    if (vd->target && vd->action && (ch == '\r' || ch == '\n')) {
        cm_objc_msgSend(vd->target, vd->action, (cm_usize)wd->focused_view, 0, 0, 0);
    }
    cocoa_render_window(win_obj);
}

/* ==================== NSProcessInfo / NSApplication / NSWindow IMPs ==================== */

static cm_id imp_procinfo_shared(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)self; (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    if (!g_process_info) g_process_info = cm_objc_allocInstance("NSProcessInfo", 16);
    return g_process_info;
}
static cm_id imp_procinfo_name(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)self; (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    return make_nsstr("CoMacApp");
}
extern cm_id cm_NSApp_global;

static cm_id imp_nsapp_shared(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    if (!g_shared_app) {
        const char *cname = cm_objc_className(self);
        if (!cname || !cname[0]) cname = "NSApplication";
        g_shared_app = cm_objc_allocInstance(cname, sizeof(cocoa_app_data_t));
    }
    cm_NSApp_global = g_shared_app;
    return g_shared_app;
}
static cm_id imp_nsapp_noop(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)self; (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    return NULL;
}
static cm_id imp_ret_yes(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)self; (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    return (cm_id)1;
}
static cm_id imp_nsapp_setDelegate(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a1; (void)a2; (void)a3;
    cocoa_app_data_t *ad = (cocoa_app_data_t *)cm_objc_instancePayload(self);
    if (ad) ad->delegate = (cm_id)a0;
    return NULL;
}
static cm_id imp_nsapp_delegate(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    cocoa_app_data_t *ad = (cocoa_app_data_t *)cm_objc_instancePayload(self);
    return ad ? ad->delegate : NULL;
}
static cm_id imp_nsapp_setMainMenu(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a1; (void)a2; (void)a3;
    cocoa_app_data_t *ad = (cocoa_app_data_t *)cm_objc_instancePayload(self);
    if (ad) ad->main_menu = (cm_id)a0;
    return NULL;
}
static cm_id imp_nsapp_mainMenu(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    cocoa_app_data_t *ad = (cocoa_app_data_t *)cm_objc_instancePayload(self);
    return ad ? ad->main_menu : NULL;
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
    if (ad) { ad->terminated = 1; ad->running = 0; }
    return NULL;
}

static cm_id imp_nsapp_run(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    cocoa_app_data_t *ad = (cocoa_app_data_t *)cm_objc_instancePayload(self);
    if (!ad) return NULL;
    ad->running = 1;
    ad->terminated = 0;

    if (ad->delegate && ad->window_count == 0) {
        cm_objc_msgSend(ad->delegate, cm_sel_registerName("applicationDidFinishLaunching:"), 0, 0, 0, 0);
    }
    cocoa_rerender_all();

    /* Execute scripted CLI --click X,Y and --type TEXT automation */
    if (ad->window_count > 0) {
        for (cm_u32 i = 0; i < g_sim_click_count && !ad->terminated; ++i) {
            cocoa_dispatch_click(ad->windows[0], g_sim_clicks[i].x, g_sim_clicks[i].y);
        }
        g_sim_click_count = 0;
        if (g_sim_text[0] && !ad->terminated) {
            for (const char *p = g_sim_text; *p; ++p) {
                cocoa_dispatch_char(ad->windows[0], *p);
            }
            g_sim_text[0] = '\0';
        }
    }

    if (cm_NSApp_IsHeadless()) {
        foundation_tick_timers();
        cocoa_rerender_all();
        ad->running = 0;
        for (cm_u32 i = 0; i < ad->window_count; ++i) {
            cocoa_window_data_t *wd = (cocoa_window_data_t *)cm_objc_instancePayload(ad->windows[i]);
            if (wd && wd->native_win) {
                cm_NSWindow_Close(wd->native_win);
                wd->native_win = NULL;
            }
        }
        return NULL;
    }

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
            } else if (ev.type == COINPUT_CHAR && target_win) {
                if (ev.keycode >= 32 && ev.keycode <= 126) {
                    cocoa_dispatch_char(target_win, (char)ev.keycode);
                }
            } else if (ev.type == COINPUT_KEY_DOWN && target_win && ev.keycode != 27) {
                if (ev.keycode == 8) cocoa_dispatch_char(target_win, '\b');
                else if (ev.keycode == 13) cocoa_dispatch_char(target_win, '\r');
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
        foundation_tick_timers();
        if (ad->running && !ad->terminated) cm_NSApp_RunLoopOnce(16);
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

typedef struct cocoa_wc_data {
    cm_id window;
    cm_id document;
    cm_id owner;
    int   nib_loaded;
    char  nib_name[128];
} cocoa_wc_data_t;

typedef struct cocoa_doc_data {
    cm_id window_controllers; /* NSMutableArray */
    cm_id file_url;
    char  display_name[128];
} cocoa_doc_data_t;

static cm_id g_shared_doc_ctrl = NULL;
static cm_id g_doc_ctrl_docs   = NULL;

static cm_id imp_wc_initNibOwner(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a2; (void)a3;
    cocoa_wc_data_t *wc = (cocoa_wc_data_t *)cm_objc_instancePayload(self);
    if (!wc) return self;
    const char *nn = cm_objc_stringUTF8((cm_id)a0);
    if (nn) snprintf(wc->nib_name, sizeof(wc->nib_name), "%s", nn);
    wc->owner = (cm_id)a1 ? (cm_id)a1 : self;
    wc->nib_loaded = 0;
    return self;
}
static cm_id imp_wc_setWindow(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a1; (void)a2; (void)a3;
    cocoa_wc_data_t *wc = (cocoa_wc_data_t *)cm_objc_instancePayload(self);
    if (wc) wc->window = (cm_id)a0;
    return NULL;
}
static cm_id imp_wc_loadWindow(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    cocoa_wc_data_t *wc = (cocoa_wc_data_t *)cm_objc_instancePayload(self);
    if (!wc || wc->window || wc->nib_loaded || !wc->nib_name[0]) return NULL;
    wc->nib_loaded = 1;
    cm_id mb = cm_objc_msgSend(cm_objc_getClass("NSBundle"), cm_sel_registerName("mainBundle"), 0, 0, 0, 0);
    cm_id nn = cm_objc_msgSend(cm_objc_getClass("NSString"), cm_sel_registerName("stringWithUTF8String:"),
                               (cm_usize)wc->nib_name, 0, 0, 0);
    cm_id top = NULL;
    cm_objc_msgSend(mb, cm_sel_registerName("loadNibNamed:owner:topLevelObjects:"),
                    (cm_usize)nn, (cm_usize)(wc->owner ? wc->owner : self), (cm_usize)&top, 0);
    /* Find instantiated NSWindow in topLevelObjects if owner didn't set wc->window */
    if (!wc->window && top) {
        cm_usize cnt = (cm_usize)cm_objc_msgSend(top, cm_sel_registerName("count"), 0, 0, 0, 0);
        for (cm_usize i = 0; i < cnt; ++i) {
            cm_id item = cm_objc_msgSend(top, cm_sel_registerName("objectAtIndex:"), i, 0, 0, 0);
            if (item && cm_objc_isKindOfClassName(item, "NSWindow")) {
                wc->window = item;
                break;
            }
        }
    }
    if (wc->document) {
        cm_objc_msgSend(wc->document, cm_sel_registerName("windowControllerDidLoadNib:"), (cm_usize)self, 0, 0, 0);
    }
    cm_objc_msgSend(self, cm_sel_registerName("windowDidLoad"), 0, 0, 0, 0);
    return NULL;
}
static cm_id imp_wc_window(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    cocoa_wc_data_t *wc = (cocoa_wc_data_t *)cm_objc_instancePayload(self);
    if (!wc) return NULL;
    if (!wc->window && !wc->nib_loaded && wc->nib_name[0]) imp_wc_loadWindow(self, NULL, 0, 0, 0, 0);
    return wc->window;
}
static cm_id imp_wc_setDoc(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a1; (void)a2; (void)a3;
    cocoa_wc_data_t *wc = (cocoa_wc_data_t *)cm_objc_instancePayload(self);
    if (wc) wc->document = (cm_id)a0;
    return NULL;
}
static cm_id imp_wc_doc(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    cocoa_wc_data_t *wc = (cocoa_wc_data_t *)cm_objc_instancePayload(self);
    return wc ? wc->document : NULL;
}
static cm_id imp_wc_showWindow(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    cm_id w = imp_wc_window(self, NULL, 0, 0, 0, 0);
    cocoa_wc_data_t *wc = (cocoa_wc_data_t *)cm_objc_instancePayload(self);
    if (w && wc && wc->document) {
        cm_id dname = cm_objc_msgSend(wc->document, cm_sel_registerName("displayName"), 0, 0, 0, 0);
        if (dname) {
            cm_id wt = cm_objc_hasGuestMethod(self, "windowTitleForDocumentDisplayName:")
                ? cm_objc_msgSend(self, cm_sel_registerName("windowTitleForDocumentDisplayName:"), (cm_usize)dname, 0, 0, 0)
                : dname;
            const char *wts = wt ? cm_objc_stringUTF8(wt) : NULL;
            if (!wts || !wts[0]) wt = dname;
            if (wt) cm_objc_msgSend(w, cm_sel_registerName("setTitle:"), (cm_usize)wt, 0, 0, 0);
        }
    }
    if (w) cm_objc_msgSend(w, cm_sel_registerName("makeKeyAndOrderFront:"), 0, 0, 0, 0);
    return NULL;
}

static cocoa_doc_data_t *doc_data_get(cm_id self) {
    cocoa_doc_data_t *dd = (cocoa_doc_data_t *)cm_objc_instancePayload(self);
    if (!dd) return NULL;
    if (!dd->window_controllers) {
        dd->window_controllers = cm_objc_msgSend(cm_objc_getClass("NSMutableArray"),
                                                 cm_sel_registerName("array"), 0, 0, 0, 0);
    }
    if (!dd->display_name[0]) snprintf(dd->display_name, sizeof(dd->display_name), "Untitled");
    return dd;
}
static cm_id imp_doc_addWC(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a1; (void)a2; (void)a3;
    cocoa_doc_data_t *dd = doc_data_get(self);
    if (dd && a0) {
        cm_objc_msgSend(dd->window_controllers, cm_sel_registerName("addObject:"), a0, 0, 0, 0);
        cm_objc_msgSend((cm_id)a0, cm_sel_registerName("setDocument:"), (cm_usize)self, 0, 0, 0);
    }
    return NULL;
}
static cm_id imp_doc_wcs(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    cocoa_doc_data_t *dd = doc_data_get(self);
    return dd ? dd->window_controllers : NULL;
}
static cm_id imp_doc_makeWCs(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    cm_id nib = cm_objc_msgSend(self, cm_sel_registerName("windowNibName"), 0, 0, 0, 0);
    if (!nib) return NULL;
    cm_id wc = cm_objc_allocInstance("NSWindowController", sizeof(cocoa_wc_data_t));
    wc = cm_objc_msgSend(wc, cm_sel_registerName("initWithWindowNibName:owner:"), (cm_usize)nib, (cm_usize)self, 0, 0);
    imp_doc_addWC(self, NULL, (cm_usize)wc, 0, 0, 0);
    return NULL;
}
static cm_id imp_doc_showWindows(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    cocoa_doc_data_t *dd = doc_data_get(self);
    if (!dd || !dd->window_controllers) return NULL;
    cm_usize cnt = (cm_usize)cm_objc_msgSend(dd->window_controllers, cm_sel_registerName("count"), 0, 0, 0, 0);
    for (cm_usize i = 0; i < cnt; ++i) {
        cm_id wc = cm_objc_msgSend(dd->window_controllers, cm_sel_registerName("objectAtIndex:"), i, 0, 0, 0);
        if (wc) cm_objc_msgSend(wc, cm_sel_registerName("showWindow:"), (cm_usize)self, 0, 0, 0);
    }
    return NULL;
}
static cm_id imp_doc_displayName(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    cocoa_doc_data_t *dd = doc_data_get(self);
    return cm_objc_msgSend(cm_objc_getClass("NSString"), cm_sel_registerName("stringWithUTF8String:"),
                           (cm_usize)(dd ? dd->display_name : "Untitled"), 0, 0, 0);
}
static cm_id imp_doc_fileURL(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    cocoa_doc_data_t *dd = doc_data_get(self);
    return dd ? dd->file_url : NULL;
}
static cm_id imp_doc_setFileURL(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a1; (void)a2; (void)a3;
    cocoa_doc_data_t *dd = doc_data_get(self);
    if (dd) {
        dd->file_url = (cm_id)a0;
        if (a0) {
            cm_id p = cm_objc_msgSend((cm_id)a0, cm_sel_registerName("path"), 0, 0, 0, 0);
            const char *ps = p ? cm_objc_stringUTF8(p) : NULL;
            if (ps && ps[0]) {
                const char *bn = strrchr(ps, '/');
                const char *bs = strrchr(ps, '\\');
                if (bs && (!bn || bs > bn)) bn = bs;
                snprintf(dd->display_name, sizeof(dd->display_name), "%s", bn ? (bn + 1) : ps);
            }
        }
    }
    return NULL;
}
static cm_id imp_doc_winForSheet(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    cocoa_doc_data_t *dd = doc_data_get(self);
    if (!dd || !dd->window_controllers) return NULL;
    cm_usize cnt = (cm_usize)cm_objc_msgSend(dd->window_controllers, cm_sel_registerName("count"), 0, 0, 0, 0);
    if (cnt == 0) return NULL;
    cm_id wc = cm_objc_msgSend(dd->window_controllers, cm_sel_registerName("objectAtIndex:"), 0, 0, 0, 0);
    return wc ? cm_objc_msgSend(wc, cm_sel_registerName("window"), 0, 0, 0, 0) : NULL;
}
static cm_id imp_doc_readFromURL(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a3;
    cm_id url = (cm_id)a0;
    if (!url) return (cm_id)0;
    cm_id pstr = cm_objc_msgSend(url, cm_sel_registerName("path"), 0, 0, 0, 0);
    const char *path = pstr ? cm_objc_stringUTF8(pstr) : cm_objc_stringUTF8(url);
    if (!path || !path[0]) return (cm_id)0;
    void *fp = darwin_fopen(path, "rb");
    if (!fp) return (cm_id)0;
    darwin_fseek(fp, 0, 2);
    cm_i64 sz = darwin_ftell(fp);
    darwin_fseek(fp, 0, 0);
    if (sz < 0) { darwin_fclose(fp); return (cm_id)0; }
    cm_usize ulen = (cm_usize)sz;
    cm_u8 *buf = (cm_u8 *)malloc(ulen ? ulen : 1u);
    if (!buf) { darwin_fclose(fp); return (cm_id)0; }
    cm_usize rd = ulen ? darwin_fread(buf, 1, ulen, fp) : 0;
    darwin_fclose(fp);
    cm_id nsdata = cm_objc_msgSend(cm_objc_getClass("NSData"), cm_sel_registerName("dataWithBytes:length:"),
                                   (cm_usize)buf, rd, 0, 0);
    free(buf);
    cm_SEL sel = cm_sel_registerName("readFromData:ofType:error:");
    if (cm_objc_msgSend(self, cm_sel_registerName("respondsToSelector:"), (cm_usize)sel, 0, 0, 0)) {
        return cm_objc_msgSend(self, sel, (cm_usize)nsdata, a1, a2, 0);
    }
    return (cm_id)1;
}

static cm_id imp_textview_setString(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a1; (void)a2; (void)a3;
    cocoa_view_data_t *vd = (cocoa_view_data_t *)cm_objc_instancePayload(self);
    if (!vd) return NULL;
    const char *s = a0 ? cm_objc_stringUTF8((cm_id)a0) : "";
    if (!s) s = "";
    cm_usize len = strlen(s);
    free(vd->long_text);
    vd->long_text = (char *)malloc(len + 1u);
    if (vd->long_text) {
        memcpy(vd->long_text, s, len + 1u);
        vd->long_text_len = len;
    } else {
        vd->long_text_len = 0;
    }
    snprintf(vd->text, sizeof(vd->text), "%s", s);
    return NULL;
}
static cm_id imp_textview_string(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    cocoa_view_data_t *vd = (cocoa_view_data_t *)cm_objc_instancePayload(self);
    if (!vd) return make_nsstr("");
    return make_nsstr((vd->long_text && vd->long_text[0]) ? vd->long_text : vd->text);
}
static cm_id imp_textview_textStorage(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    cocoa_view_data_t *vd = (cocoa_view_data_t *)cm_objc_instancePayload(self);
    if (!vd) return NULL;
    if (!vd->text_storage) {
        cm_id ts = cm_objc_allocInstance("NSTextStorage", sizeof(cm_id));
        cm_id *owner_slot = (cm_id *)cm_objc_instancePayload(ts);
        if (owner_slot) *owner_slot = self;
        vd->text_storage = ts;
    }
    return vd->text_storage;
}
static cm_id imp_textview_enclosingScrollView(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    cm_id cur = self;
    for (int depth = 0; cur && depth < 8; ++depth) {
        cocoa_view_data_t *vd = (cocoa_view_data_t *)cm_objc_instancePayload(cur);
        if (!vd || !vd->superview) break;
        cur = vd->superview;
        if (cm_objc_isKindOfClassName(cur, "NSScrollView")) return cur;
    }
    return NULL;
}
static cm_id imp_ts_string(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    cm_id *owner_slot = (cm_id *)cm_objc_instancePayload(self);
    if (owner_slot && *owner_slot) {
        return imp_textview_string(*owner_slot, NULL, 0, 0, 0, 0);
    }
    return make_nsstr("");
}
static cm_id imp_ts_length(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    cm_id s = imp_ts_string(self, _cmd, a0, a1, a2, a3);
    const char *cs = s ? cm_objc_stringUTF8(s) : "";
    return (cm_id)(cs ? strlen(cs) : 0);
}

static cm_id imp_dc_shared(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    if (!g_shared_doc_ctrl) {
        const char *cn = cm_objc_className(self);
        g_shared_doc_ctrl = cm_objc_allocInstance(cn && cn[0] ? cn : "NSDocumentController", 32);
        g_doc_ctrl_docs = cm_objc_msgSend(cm_objc_getClass("NSMutableArray"), cm_sel_registerName("array"), 0, 0, 0, 0);
    }
    return g_shared_doc_ctrl;
}
static cm_id imp_dc_docs(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)self; (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    if (!g_doc_ctrl_docs) {
        g_doc_ctrl_docs = cm_objc_msgSend(cm_objc_getClass("NSMutableArray"), cm_sel_registerName("array"), 0, 0, 0, 0);
    }
    return g_doc_ctrl_docs;
}
static cm_id imp_dc_currentDoc(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    cm_id arr = imp_dc_docs(self, _cmd, a0, a1, a2, a3);
    if (!arr) return NULL;
    cm_usize cnt = (cm_usize)cm_objc_msgSend(arr, cm_sel_registerName("count"), 0, 0, 0, 0);
    return cnt ? cm_objc_msgSend(arr, cm_sel_registerName("objectAtIndex:"), cnt - 1, 0, 0, 0) : NULL;
}
static cm_id imp_dc_openUntitled(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a1; (void)a2; (void)a3;
    cm_id mb = cm_objc_msgSend(cm_objc_getClass("NSBundle"), cm_sel_registerName("mainBundle"), 0, 0, 0, 0);
    cm_id kdt = cm_objc_msgSend(cm_objc_getClass("NSString"), cm_sel_registerName("stringWithUTF8String:"),
                                (cm_usize)"CFBundleDocumentTypes", 0, 0, 0);
    cm_id dtypes = mb ? cm_objc_msgSend(mb, cm_sel_registerName("objectForInfoDictionaryKey:"), (cm_usize)kdt, 0, 0, 0) : NULL;
    const char *doc_cls_name = NULL;
    if (dtypes && cm_objc_isKindOfClassName(dtypes, "NSArray")) {
        cm_usize cnt = (cm_usize)cm_objc_msgSend(dtypes, cm_sel_registerName("count"), 0, 0, 0, 0);
        cm_id kcls = cm_objc_msgSend(cm_objc_getClass("NSString"), cm_sel_registerName("stringWithUTF8String:"),
                                     (cm_usize)"NSDocumentClass", 0, 0, 0);
        for (cm_usize i = 0; i < cnt && !doc_cls_name; ++i) {
            cm_id d = cm_objc_msgSend(dtypes, cm_sel_registerName("objectAtIndex:"), i, 0, 0, 0);
            if (d) {
                cm_id cn = cm_objc_msgSend(d, cm_sel_registerName("objectForKey:"), (cm_usize)kcls, 0, 0, 0);
                if (cn) {
                    const char *s = cm_objc_stringUTF8(cn);
                    if (s && s[0]) doc_cls_name = s;
                }
            }
        }
    }
    if (!doc_cls_name) return NULL;
    cm_id dcls = cm_objc_getClass(doc_cls_name);
    if (!dcls) return NULL;
    cm_id doc = cm_objc_allocInstance(doc_cls_name, sizeof(cocoa_doc_data_t));
    doc = cm_objc_msgSend(doc, cm_sel_registerName("init"), 0, 0, 0, 0);
    if (!doc) return NULL;
    cm_id arr = imp_dc_docs(self, NULL, 0, 0, 0, 0);
    if (arr) cm_objc_msgSend(arr, cm_sel_registerName("addObject:"), (cm_usize)doc, 0, 0, 0);
    cm_objc_msgSend(doc, cm_sel_registerName("makeWindowControllers"), 0, 0, 0, 0);
    if (a0) cm_objc_msgSend(doc, cm_sel_registerName("showWindows"), 0, 0, 0, 0);
    return doc;
}

static cm_id imp_dc_openURL(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a2; (void)a3;
    cm_id mb = cm_objc_msgSend(cm_objc_getClass("NSBundle"), cm_sel_registerName("mainBundle"), 0, 0, 0, 0);
    cm_id kdt = make_nsstr("CFBundleDocumentTypes");
    cm_id dtypes = mb ? cm_objc_msgSend(mb, cm_sel_registerName("objectForInfoDictionaryKey:"), (cm_usize)kdt, 0, 0, 0) : NULL;
    const char *doc_cls_name = NULL;
    if (dtypes && cm_objc_isKindOfClassName(dtypes, "NSArray")) {
        cm_usize cnt = (cm_usize)cm_objc_msgSend(dtypes, cm_sel_registerName("count"), 0, 0, 0, 0);
        cm_id kcls = make_nsstr("NSDocumentClass");
        for (cm_usize i = 0; i < cnt && !doc_cls_name; ++i) {
            cm_id d = cm_objc_msgSend(dtypes, cm_sel_registerName("objectAtIndex:"), i, 0, 0, 0);
            if (d) {
                cm_id cn = cm_objc_msgSend(d, cm_sel_registerName("objectForKey:"), (cm_usize)kcls, 0, 0, 0);
                if (cn) {
                    const char *s = cm_objc_stringUTF8(cn);
                    if (s && s[0]) doc_cls_name = s;
                }
            }
        }
    }
    if (!doc_cls_name || !cm_objc_getClass(doc_cls_name) || !a0) return NULL;
    cm_id doc = cm_objc_allocInstance(doc_cls_name, sizeof(cocoa_doc_data_t));
    doc = cm_objc_msgSend(doc, cm_sel_registerName("init"), 0, 0, 0, 0);
    if (!doc) return NULL;
    cm_objc_msgSend(doc, cm_sel_registerName("setFileURL:"), a0, 0, 0, 0);
    cm_id err = NULL;
    cm_id type_str = make_nsstr("public.data");
    cm_objc_msgSend(doc, cm_sel_registerName("readFromURL:ofType:error:"),
                    a0, (cm_usize)type_str, (cm_usize)&err, 0);
    cm_id arr = imp_dc_docs(self, NULL, 0, 0, 0, 0);
    if (arr) cm_objc_msgSend(arr, cm_sel_registerName("addObject:"), (cm_usize)doc, 0, 0, 0);
    cm_objc_msgSend(doc, cm_sel_registerName("makeWindowControllers"), 0, 0, 0, 0);
    if (a1) cm_objc_msgSend(doc, cm_sel_registerName("showWindows"), 0, 0, 0, 0);
    return doc;
}

cm_i32 cm_NSApplicationMain(cm_i32 argc, const char **argv) {
    cm_id mb = cm_objc_msgSend(cm_objc_getClass("NSBundle"), cm_sel_registerName("mainBundle"), 0, 0, 0, 0);
    cm_id app_cls = cm_objc_getClass("NSApplication");
    if (mb) {
        cm_id kpc = cm_objc_msgSend(cm_objc_getClass("NSString"), cm_sel_registerName("stringWithUTF8String:"),
                                    (cm_usize)"NSPrincipalClass", 0, 0, 0);
        cm_id pcv = cm_objc_msgSend(mb, cm_sel_registerName("objectForInfoDictionaryKey:"), (cm_usize)kpc, 0, 0, 0);
        if (pcv) {
            const char *pcs = cm_objc_stringUTF8(pcv);
            if (pcs && pcs[0]) {
                cm_id c = cm_objc_getClass(pcs);
                if (c) app_cls = c;
            }
        }
    }
    cm_id app = cm_objc_msgSend(app_cls, cm_sel_registerName("sharedApplication"), 0, 0, 0, 0);
    cocoa_app_data_t *ad = (cocoa_app_data_t *)cm_objc_instancePayload(app);

    /* Load NSMainNibFile from Info.plist if present */
    if (mb && app) {
        cm_id knib = cm_objc_msgSend(cm_objc_getClass("NSString"), cm_sel_registerName("stringWithUTF8String:"),
                                     (cm_usize)"NSMainNibFile", 0, 0, 0);
        cm_id nibv = cm_objc_msgSend(mb, cm_sel_registerName("objectForInfoDictionaryKey:"), (cm_usize)knib, 0, 0, 0);
        if (nibv) {
            const char *ns = cm_objc_stringUTF8(nibv);
            if (ns && ns[0]) {
                cm_objc_msgSend(mb, cm_sel_registerName("loadNibNamed:owner:topLevelObjects:"),
                                (cm_usize)nibv, (cm_usize)app, 0, 0);
            }
        }
    }
    if (ad && !ad->delegate) {
        cm_id del_cls = cm_objc_findAppDelegateClass();
        if (del_cls) {
            cm_id del = cm_objc_msgSend(del_cls, cm_sel_registerName("alloc"), 0, 0, 0, 0);
            del = cm_objc_msgSend(del, cm_sel_registerName("init"), 0, 0, 0, 0);
            if (del) ad->delegate = del;
        }
    }
    if (ad && ad->delegate) {
        cm_objc_msgSend(ad->delegate, cm_sel_registerName("applicationWillFinishLaunching:"), 0, 0, 0, 0);
    }
    /* For document-based apps (Info.plist CFBundleDocumentTypes), open CLI file or untitled document */
    if (ad && ad->window_count == 0) {
        cm_id dc = cm_objc_msgSend(cm_objc_getClass("NSDocumentController"),
                                   cm_sel_registerName("sharedDocumentController"), 0, 0, 0, 0);
        if (dc) {
            if (argc >= 2 && argv && argv[1] && argv[1][0] && argv[1][0] != '-') {
                cm_id path_s = make_nsstr(argv[1]);
                cm_id url = cm_objc_msgSend(cm_objc_getClass("NSURL"),
                                            cm_sel_registerName("fileURLWithPath:"), (cm_usize)path_s, 0, 0, 0);
                imp_dc_openURL(dc, NULL, (cm_usize)url, 1, 0, 0);
            } else {
                cm_objc_msgSend(dc, cm_sel_registerName("openUntitledDocumentAndDisplay:error:"), 1, 0, 0, 0);
            }
        }
    }
    cm_objc_msgSend(app, cm_sel_registerName("run"), 0, 0, 0, 0);
    return 0;
}

static cm_id imp_nswin_initWithContentRect(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    cocoa_window_data_t *wd = (cocoa_window_data_t *)cm_objc_instancePayload(self);
    if (!wd) return self;
    double w = 360.0, h = 420.0;
    const double *rect = (const double *)cm_objc_get_stack_args();
    if (rect && rect[2] > 0 && rect[3] > 0) { w = rect[2]; h = rect[3]; }
    wd->content_w = (cm_u32)w;
    wd->content_h = (cm_u32)h;
    snprintf(wd->title, sizeof(wd->title), "CoMac Window");
    wd->native_win = cm_NSWindow_Create(wd->title, wd->content_w, wd->content_h + COCOA_TITLEBAR_H);

    wd->content_view = cm_objc_allocInstance("NSView", sizeof(cocoa_view_data_t));
    cocoa_view_data_t *cv = (cocoa_view_data_t *)cm_objc_instancePayload(wd->content_view);
    if (cv) { cv->frame.x = 0; cv->frame.y = 0; cv->frame.w = w; cv->frame.h = h; cv->owner_window = self; }

    if (!g_shared_app) g_shared_app = cm_objc_allocInstance("NSApplication", sizeof(cocoa_app_data_t));
    cocoa_app_data_t *ad = (cocoa_app_data_t *)cm_objc_instancePayload(g_shared_app);
    if (ad && ad->window_count < COCOA_MAX_WINDOWS) ad->windows[ad->window_count++] = cm_objc_retain(self);
    return self;
}

static cm_id imp_nswin_setTitle(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a1; (void)a2; (void)a3;
    cocoa_window_data_t *wd = (cocoa_window_data_t *)cm_objc_instancePayload(self);
    if (!wd) return NULL;
    snprintf(wd->title, sizeof(wd->title), "%s", nsstr_cstr((cm_id)a0));
    if (wd->native_win) cm_NSWindow_SetTitle(wd->native_win, wd->title);
    if (wd->visible) cocoa_render_window(self);
    return NULL;
}
static cm_id imp_nswin_setBgColor(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a1; (void)a2; (void)a3;
    cocoa_window_data_t *wd = (cocoa_window_data_t *)cm_objc_instancePayload(self);
    if (wd) wd->bg_argb = color_argb((cm_id)a0, 0xFF1C1D21u);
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
    if (wd->native_win) { cm_NSWindow_Show(wd->native_win); cocoa_render_window(self); }
    return NULL;
}

/* ==================== NSView / Controls / Progress / Slider / Box ==================== */

static void propagate_owner_window(cm_id view_obj, cm_id owner_win) {
    cocoa_view_data_t *vd = (cocoa_view_data_t *)cm_objc_instancePayload(view_obj);
    if (!vd) return;
    vd->owner_window = owner_win;
    for (cm_u32 i = 0; i < vd->subview_count; ++i) {
        propagate_owner_window(vd->subviews[i], owner_win);
    }
}

static void nsview_post_frame_changed(cm_id self, cocoa_view_data_t *vd) {
    if (!vd || vd->suppress_frame_notifs || vd->in_frame_notif) return;
    vd->in_frame_notif = 1;
    cm_id nc = cm_objc_msgSend(cm_objc_getClass("NSNotificationCenter"),
                               cm_sel_registerName("defaultCenter"), 0, 0, 0, 0);
    if (nc) {
        cm_id nm = make_nsstr("NSViewFrameDidChangeNotification");
        cm_objc_msgSend(nc, cm_sel_registerName("postNotificationName:object:"),
                        (cm_usize)nm, (cm_usize)self, 0, 0);
    }
    vd->in_frame_notif = 0;
}

static cm_id imp_nsview_initWithFrame(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    cocoa_view_data_t *vd = (cocoa_view_data_t *)cm_objc_instancePayload(self);
    const double *rect = (const double *)cm_objc_get_stack_args();
    if (vd) {
        if (rect) { vd->frame.x = rect[0]; vd->frame.y = rect[1]; vd->frame.w = rect[2]; vd->frame.h = rect[3]; }
        vd->min_val = 0.0;
        vd->max_val = 100.0;
        vd->draws_bg = 1;
        vd->bezeled = 1;
        vd->suppress_frame_notifs = 0;
    }
    return self;
}
static cm_id imp_nsview_setFrame(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    cocoa_view_data_t *vd = (cocoa_view_data_t *)cm_objc_instancePayload(self);
    const double *rect = (const double *)cm_objc_get_stack_args();
    if (vd && rect) {
        int orig_changed = (vd->frame.x != rect[0] || vd->frame.y != rect[1]);
        int size_changed = (vd->frame.w != rect[2] || vd->frame.h != rect[3]);
        vd->frame.x = rect[0];
        vd->frame.y = rect[1];
        if (cm_objc_hasGuestMethod(self, "setFrameSize:")) {
            objc_call_extra_t extra;
            memset(&extra, 0, sizeof(extra));
            extra.fp[0] = rect[2];
            extra.fp[1] = rect[3];
            cm_objc_msgSend_sysv(self, cm_sel_registerName("setFrameSize:"), 0, 0, 0, &extra);
            if (orig_changed && !size_changed) nsview_post_frame_changed(self, vd);
        } else {
            vd->frame.w = rect[2];
            vd->frame.h = rect[3];
            if (orig_changed || size_changed) nsview_post_frame_changed(self, vd);
        }
    }
    return NULL;
}
static cm_id imp_nsview_frame(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    cocoa_view_data_t *vd = (cocoa_view_data_t *)cm_objc_instancePayload(self);
    double *out = (double *)cm_objc_get_sret_buf();
    if (out) {
        if (vd) { out[0] = vd->frame.x; out[1] = vd->frame.y; out[2] = vd->frame.w; out[3] = vd->frame.h; }
        else    { out[0] = 0; out[1] = 0; out[2] = 860.0; out[3] = 560.0; }
    }
    return (cm_id)out;
}
static cm_id imp_nsview_bounds(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    cocoa_view_data_t *vd = (cocoa_view_data_t *)cm_objc_instancePayload(self);
    double *out = (double *)cm_objc_get_sret_buf();
    if (out) {
        out[0] = 0.0; out[1] = 0.0;
        if (vd) { out[2] = vd->frame.w; out[3] = vd->frame.h; }
        else    { out[2] = 0.0; out[3] = 0.0; }
    }
    return (cm_id)out;
}
static cm_id imp_nsview_setFrameSize(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    cocoa_view_data_t *vd = (cocoa_view_data_t *)cm_objc_instancePayload(self);
    if (vd) {
        double w = cm_objc_get_fp_arg(0), h = cm_objc_get_fp_arg(1);
        if (w >= 0 && h >= 0) {
            int changed = (vd->frame.w != w || vd->frame.h != h);
            vd->frame.w = w; vd->frame.h = h;
            if (changed) nsview_post_frame_changed(self, vd);
        }
    }
    return NULL;
}
static cm_id imp_nsview_setPostsFrameNotifs(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a1; (void)a2; (void)a3;
    cocoa_view_data_t *vd = (cocoa_view_data_t *)cm_objc_instancePayload(self);
    if (vd) vd->suppress_frame_notifs = a0 ? 0 : 1;
    return NULL;
}
static cm_id imp_ctrl_sizeToFit(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    cocoa_view_data_t *vd = (cocoa_view_data_t *)cm_objc_instancePayload(self);
    if (vd) {
        double fh = (vd->font_size >= 6.0 && vd->font_size <= 72.0) ? (vd->font_size + 6.0) : 18.0;
        if (vd->frame.h < fh) vd->frame.h = fh;
        if (vd->frame.w < 280.0) vd->frame.w = 280.0;
    }
    return NULL;
}
static cm_id imp_nsview_setFrameOrigin(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    cocoa_view_data_t *vd = (cocoa_view_data_t *)cm_objc_instancePayload(self);
    if (vd) {
        vd->frame.x = cm_objc_get_fp_arg(0);
        vd->frame.y = cm_objc_get_fp_arg(1);
    }
    return NULL;
}
static cm_id imp_nsview_window(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    cocoa_view_data_t *vd = (cocoa_view_data_t *)cm_objc_instancePayload(self);
    return vd ? vd->owner_window : NULL;
}
static cm_id imp_nsview_superview(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    cocoa_view_data_t *vd = (cocoa_view_data_t *)cm_objc_instancePayload(self);
    return vd ? vd->superview : NULL;
}
static cm_id imp_nsview_removeFromSuperview(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    cocoa_view_data_t *vd = (cocoa_view_data_t *)cm_objc_instancePayload(self);
    if (vd && vd->superview) {
        cocoa_view_data_t *p = (cocoa_view_data_t *)cm_objc_instancePayload(vd->superview);
        if (p) {
            cm_u32 w = 0;
            for (cm_u32 i = 0; i < p->subview_count; ++i) {
                if (p->subviews[i] != self) p->subviews[w++] = p->subviews[i];
            }
            p->subview_count = w;
        }
        vd->superview = NULL;
    }
    return NULL;
}
static cm_id imp_nswin_frame(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    cocoa_window_data_t *wd = (cocoa_window_data_t *)cm_objc_instancePayload(self);
    double *out = (double *)cm_objc_get_sret_buf();
    if (out) {
        out[0] = 60.0; out[1] = 60.0;
        out[2] = wd ? (double)wd->content_w : 860.0;
        out[3] = wd ? (double)(wd->content_h + COCOA_TITLEBAR_H) : 588.0;
    }
    return (cm_id)out;
}
static cm_id imp_nswin_rectPassThrough(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)self; (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    const double *in = (const double *)cm_objc_get_stack_args();
    double *out = (double *)cm_objc_get_sret_buf();
    if (out) {
        if (in) { out[0] = in[0]; out[1] = in[1]; out[2] = in[2]; out[3] = in[3]; }
        else    { out[0] = 60.0; out[1] = 60.0; out[2] = 860.0; out[3] = 560.0; }
    }
    return (cm_id)out;
}
static cm_id imp_nswin_title(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    cocoa_window_data_t *wd = (cocoa_window_data_t *)cm_objc_instancePayload(self);
    return cm_objc_msgSend(cm_objc_getClass("NSString"), cm_sel_registerName("stringWithUTF8String:"),
                           (cm_usize)(wd ? wd->title : "Window"), 0, 0, 0);
}

static cm_id imp_nsview_addSubview(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a1; (void)a2; (void)a3;
    cocoa_view_data_t *parent = (cocoa_view_data_t *)cm_objc_instancePayload(self);
    cocoa_view_data_t *child = (cocoa_view_data_t *)cm_objc_instancePayload((cm_id)a0);
    if (parent && child && parent->subview_count < COCOA_MAX_SUBVIEWS) {
        parent->subviews[parent->subview_count++] = cm_objc_retain((cm_id)a0);
        child->superview = self;
        if (parent->owner_window) propagate_owner_window((cm_id)a0, parent->owner_window);
    }
    return NULL;
}

static cm_id imp_nsview_subviews(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    cocoa_view_data_t *vd = (cocoa_view_data_t *)cm_objc_instancePayload(self);
    cm_id arr = cm_objc_msgSend(cm_objc_getClass("NSMutableArray"), cm_sel_registerName("array"), 0, 0, 0, 0);
    if (vd && arr) {
        for (cm_u32 i = 0; i < vd->subview_count; ++i) {
            cm_objc_msgSend(arr, cm_sel_registerName("addObject:"), (cm_usize)vd->subviews[i], 0, 0, 0);
        }
    }
    return arr;
}

static cm_id imp_nsview_layer(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    cocoa_view_data_t *vd = (cocoa_view_data_t *)cm_objc_instancePayload(self);
    if (!vd) return NULL;
    if (!vd->layer) vd->layer = cm_objc_msgSend(cm_objc_getClass("CALayer"), cm_sel_registerName("layer"), 0, 0, 0, 0);
    return vd->layer;
}

static cm_id imp_nsview_setHidden(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a1; (void)a2; (void)a3;
    cocoa_view_data_t *vd = (cocoa_view_data_t *)cm_objc_instancePayload(self);
    if (vd) vd->hidden = a0 ? 1 : 0;
    return NULL;
}

static cm_id imp_nsview_setNeedsDisplay(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a1; (void)a2; (void)a3;
    cocoa_app_data_t *ad = g_shared_app ? (cocoa_app_data_t *)cm_objc_instancePayload(g_shared_app) : NULL;
    cocoa_view_data_t *vd = (cocoa_view_data_t *)cm_objc_instancePayload(self);
    if (a0 && ad && ad->running && vd && vd->owner_window) cocoa_render_window(vd->owner_window);
    return NULL;
}

static cm_id imp_nsview_setAutoresizingMask(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a1; (void)a2; (void)a3;
    cocoa_view_data_t *vd = (cocoa_view_data_t *)cm_objc_instancePayload(self);
    if (vd) vd->autoresizing_mask = a0;
    return NULL;
}

static cm_id imp_nsview_autoresizingMask(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    cocoa_view_data_t *vd = (cocoa_view_data_t *)cm_objc_instancePayload(self);
    return (cm_id)(vd ? vd->autoresizing_mask : 0u);
}

static cm_id imp_scroller_width(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)self; (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    cm_objc_set_return_double(15.0);
    return NULL;
}

static cm_id imp_nsview_convertSize2(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)self; (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    cm_objc_set_return_double2(cm_objc_get_fp_arg(0), cm_objc_get_fp_arg(1));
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
    if (vd) vd->editable = a0 ? 1 : 0;
    return NULL;
}
static cm_id imp_ctrl_setBezeled(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a1; (void)a2; (void)a3;
    cocoa_view_data_t *vd = (cocoa_view_data_t *)cm_objc_instancePayload(self);
    if (vd) vd->bezeled = a0 ? 1 : 0;
    return NULL;
}
static cm_id imp_ctrl_setDrawsBg(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a1; (void)a2; (void)a3;
    cocoa_view_data_t *vd = (cocoa_view_data_t *)cm_objc_instancePayload(self);
    if (vd) vd->draws_bg = a0 ? 1 : 0;
    return NULL;
}
static cm_id imp_ctrl_setTextColor(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a1; (void)a2; (void)a3;
    cocoa_view_data_t *vd = (cocoa_view_data_t *)cm_objc_instancePayload(self);
    if (vd) vd->fg_argb = color_argb((cm_id)a0, 0xFFFFFFFFu);
    return NULL;
}
static cm_id imp_ctrl_setBgColor(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a1; (void)a2; (void)a3;
    cocoa_view_data_t *vd = (cocoa_view_data_t *)cm_objc_instancePayload(self);
    if (vd) vd->bg_argb = color_argb((cm_id)a0, 0);
    return NULL;
}
static cm_id imp_ctrl_setFont(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a1; (void)a2; (void)a3;
    cocoa_view_data_t *vd = (cocoa_view_data_t *)cm_objc_instancePayload(self);
    cocoa_font_data_t *fd = (cocoa_font_data_t *)cm_objc_instancePayload((cm_id)a0);
    if (vd && fd) vd->font_size = fd->size;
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
static cm_id imp_btn_setButtonType(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a1; (void)a2; (void)a3;
    cocoa_view_data_t *vd = (cocoa_view_data_t *)cm_objc_instancePayload(self);
    if (vd) vd->button_type = (cm_i32)a0;
    return NULL;
}
static cm_id imp_btn_setState(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a1; (void)a2; (void)a3;
    cocoa_view_data_t *vd = (cocoa_view_data_t *)cm_objc_instancePayload(self);
    if (vd) vd->state = a0 ? 1 : 0;
    return NULL;
}
static cm_id imp_btn_state(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    cocoa_view_data_t *vd = (cocoa_view_data_t *)cm_objc_instancePayload(self);
    return (cm_id)(cm_isize)(vd ? vd->state : 0);
}
static cm_id imp_btn_setBezelColor(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a1; (void)a2; (void)a3;
    cocoa_view_data_t *vd = (cocoa_view_data_t *)cm_objc_instancePayload(self);
    if (vd) vd->bezel_argb = color_argb((cm_id)a0, 0xFF0A84FFu);
    return NULL;
}

/* Numeric value controls (NSProgressIndicator / NSSlider) */
static cm_id imp_val_setMin(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    cocoa_view_data_t *vd = (cocoa_view_data_t *)cm_objc_instancePayload(self);
    if (vd) vd->min_val = cm_objc_get_fp_arg(0);
    return NULL;
}
static cm_id imp_val_setMax(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    cocoa_view_data_t *vd = (cocoa_view_data_t *)cm_objc_instancePayload(self);
    if (vd) vd->max_val = cm_objc_get_fp_arg(0);
    return NULL;
}
static cm_id imp_val_setDouble(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    cocoa_view_data_t *vd = (cocoa_view_data_t *)cm_objc_instancePayload(self);
    if (vd) {
        vd->cur_val = cm_objc_get_fp_arg(0);
        if (vd->owner_window) {
            cocoa_window_data_t *wd = (cocoa_window_data_t *)cm_objc_instancePayload(vd->owner_window);
            if (wd && wd->visible) cocoa_render_window(vd->owner_window);
        }
    }
    return NULL;
}
static cm_id imp_val_getDouble(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    cocoa_view_data_t *vd = (cocoa_view_data_t *)cm_objc_instancePayload(self);
    cm_objc_set_return_double(vd ? vd->cur_val : 0.0);
    return NULL;
}
static cm_id imp_val_getInt(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    cocoa_view_data_t *vd = (cocoa_view_data_t *)cm_objc_instancePayload(self);
    return (cm_id)(cm_isize)(vd ? (cm_i64)vd->cur_val : 0);
}
static cm_id imp_val_incBy(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    cocoa_view_data_t *vd = (cocoa_view_data_t *)cm_objc_instancePayload(self);
    if (vd) vd->cur_val += cm_objc_get_fp_arg(0);
    return NULL;
}
static cm_id imp_box_setCornerRadius(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    cocoa_view_data_t *vd = (cocoa_view_data_t *)cm_objc_instancePayload(self);
    if (vd) vd->corner_radius = cm_objc_get_fp_arg(0);
    return NULL;
}
static cm_id imp_box_contentView(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    return self;
}

/* ==================== NSColor / NSFont / NSScreen / NSAlert / NSPasteboard ==================== */

static cm_id imp_color_rgba(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)self; (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    double r = cm_objc_get_fp_arg(0), g = cm_objc_get_fp_arg(1), b = cm_objc_get_fp_arg(2), a = cm_objc_get_fp_arg(3);
    r = (r < 0.0) ? 0.0 : ((r > 1.0) ? 1.0 : r);
    g = (g < 0.0) ? 0.0 : ((g > 1.0) ? 1.0 : g);
    b = (b < 0.0) ? 0.0 : ((b > 1.0) ? 1.0 : b);
    a = (a < 0.0) ? 0.0 : ((a > 1.0) ? 1.0 : a);
    cm_u32 argb = ((cm_u32)(a * 255.0) << 24) | ((cm_u32)(r * 255.0) << 16) |
                  ((cm_u32)(g * 255.0) << 8)  | (cm_u32)(b * 255.0);
    return make_nscolor(argb);
}
static cm_id imp_color_black(cm_id s, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3)  { (void)s;(void)c;(void)a0;(void)a1;(void)a2;(void)a3; return make_nscolor(0xFF000000u); }
static cm_id imp_color_white(cm_id s, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3)  { (void)s;(void)c;(void)a0;(void)a1;(void)a2;(void)a3; return make_nscolor(0xFFFFFFFFu); }
static cm_id imp_color_red(cm_id s, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3)    { (void)s;(void)c;(void)a0;(void)a1;(void)a2;(void)a3; return make_nscolor(0xFFFF453Au); }
static cm_id imp_color_green(cm_id s, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3)  { (void)s;(void)c;(void)a0;(void)a1;(void)a2;(void)a3; return make_nscolor(0xFF30D158u); }
static cm_id imp_color_blue(cm_id s, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3)   { (void)s;(void)c;(void)a0;(void)a1;(void)a2;(void)a3; return make_nscolor(0xFF0A84FFu); }
static cm_id imp_color_orange(cm_id s, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) { (void)s;(void)c;(void)a0;(void)a1;(void)a2;(void)a3; return make_nscolor(0xFFFF9F0Au); }
static cm_id imp_color_yellow(cm_id s, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) { (void)s;(void)c;(void)a0;(void)a1;(void)a2;(void)a3; return make_nscolor(0xFFFFD60Au); }
static cm_id imp_color_gray(cm_id s, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3)   { (void)s;(void)c;(void)a0;(void)a1;(void)a2;(void)a3; return make_nscolor(0xFF8E8E93u); }
static cm_id imp_color_dark(cm_id s, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3)   { (void)s;(void)c;(void)a0;(void)a1;(void)a2;(void)a3; return make_nscolor(0xFF2C2C2Eu); }
static cm_id imp_color_darkText(cm_id s, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) { (void)s;(void)c;(void)a0;(void)a1;(void)a2;(void)a3; return make_nscolor(0xFF1A1D24u); }
static cm_id imp_color_slateText(cm_id s, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3){ (void)s;(void)c;(void)a0;(void)a1;(void)a2;(void)a3; return make_nscolor(0xFF4A5262u); }
static cm_id imp_color_clear(cm_id s, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3)  { (void)s;(void)c;(void)a0;(void)a1;(void)a2;(void)a3; return make_nscolor(0x00000000u); }
static cm_id imp_color_cg(cm_id s, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3)     { (void)c;(void)a0;(void)a1;(void)a2;(void)a3; return s; }
static cm_id imp_color_setFill(cm_id s, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3)   { (void)c;(void)a0;(void)a1;(void)a2;(void)a3; appkit_gfx_set_fill(color_argb(s, 0xFFFFFFFFu)); return NULL; }
static cm_id imp_color_setStroke(cm_id s, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) { (void)c;(void)a0;(void)a1;(void)a2;(void)a3; appkit_gfx_set_stroke(color_argb(s, 0xFFFFFFFFu)); return NULL; }
static cm_id imp_color_set(cm_id s, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3)       { (void)c;(void)a0;(void)a1;(void)a2;(void)a3; cm_u32 col = color_argb(s, 0xFFFFFFFFu); appkit_gfx_set_fill(col); appkit_gfx_set_stroke(col); return NULL; }

static cm_id imp_font_sys(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)self; (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    cm_id f = cm_objc_allocInstance("NSFont", sizeof(cocoa_font_data_t));
    cocoa_font_data_t *fd = (cocoa_font_data_t *)cm_objc_instancePayload(f);
    if (fd) {
        double sz = cm_objc_get_fp_arg(0);
        fd->size = (sz > 0.0) ? sz : 13.0;
        fd->bold = (strstr(cm_sel_getName(_cmd), "bold") != NULL);
        snprintf(fd->name, sizeof(fd->name), "SanFrancisco");
    }
    return f;
}
static cm_id imp_font_ptSize(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    cocoa_font_data_t *fd = (cocoa_font_data_t *)cm_objc_instancePayload(self);
    cm_objc_set_return_double(fd ? fd->size : 13.0);
    return NULL;
}
static cm_id imp_font_maxAdvancement(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    cocoa_font_data_t *fd = (cocoa_font_data_t *)cm_objc_instancePayload(self);
    double sz = (fd && fd->size > 0.0) ? fd->size : 12.0;
    cm_objc_set_return_double2(sz * 0.62, 0.0);
    return NULL;
}
static cm_id imp_font_ascender(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    cocoa_font_data_t *fd = (cocoa_font_data_t *)cm_objc_instancePayload(self);
    double sz = (fd && fd->size > 0.0) ? fd->size : 12.0;
    cm_objc_set_return_double(sz * 0.85);
    return NULL;
}
static cm_id imp_font_descender(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    cocoa_font_data_t *fd = (cocoa_font_data_t *)cm_objc_instancePayload(self);
    double sz = (fd && fd->size > 0.0) ? fd->size : 12.0;
    cm_objc_set_return_double(-sz * 0.20);
    return NULL;
}
static cm_id imp_font_leading(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    cocoa_font_data_t *fd = (cocoa_font_data_t *)cm_objc_instancePayload(self);
    double sz = (fd && fd->size > 0.0) ? fd->size : 12.0;
    cm_objc_set_return_double(sz * 0.15);
    return NULL;
}
static cm_id imp_font_name(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    cocoa_font_data_t *fd = (cocoa_font_data_t *)cm_objc_instancePayload(self);
    return make_nsstr((fd && fd->name[0]) ? fd->name : "Menlo");
}
static cm_id imp_lm_defaultLineHeight(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)self; (void)_cmd; (void)a1; (void)a2; (void)a3;
    double sz = 12.0;
    if (a0) {
        cocoa_font_data_t *fd = (cocoa_font_data_t *)cm_objc_instancePayload((cm_id)a0);
        if (fd && fd->size > 0.0) sz = fd->size;
    }
    cm_objc_set_return_double(sz * 1.35);
    return NULL;
}
static cm_id imp_color_lightGray(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)self; (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    return make_nscolor(0xFFCCCCCCu);
}
static cm_id imp_color_whiteAlpha(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)self; (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    double w = cm_objc_get_fp_arg(0);
    double a = cm_objc_get_fp_arg(1);
    if (w < 0.0) w = 0.0;
    if (w > 1.0) w = 1.0;
    if (a <= 0.0) a = 1.0;
    if (a > 1.0) a = 1.0;
    cm_u32 c = (cm_u32)(w * 255.0 + 0.5);
    cm_u32 al = (cm_u32)(a * 255.0 + 0.5);
    return make_nscolor((al << 24) | (c << 16) | (c << 8) | c);
}
static cm_id imp_color_selBg(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)self; (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    return make_nscolor(0xFF2E6BD8u);
}
static cm_id imp_color_altBg(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)self; (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    cm_id arr = cm_objc_msgSend(cm_objc_getClass("NSMutableArray"), cm_sel_registerName("array"), 0, 0, 0, 0);
    cm_objc_msgSend(arr, cm_sel_registerName("addObject:"), (cm_usize)make_nscolor(0xFFFFFFFFu), 0, 0, 0);
    cm_objc_msgSend(arr, cm_sel_registerName("addObject:"), (cm_usize)make_nscolor(0xFFF3F5FAu), 0, 0, 0);
    return arr;
}
static cm_id imp_wc_initNib(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    return imp_wc_initNibOwner(self, _cmd, a0, (cm_usize)self, a2, a3);
}

static cm_id imp_screen_main(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)self; (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    if (!g_main_screen) g_main_screen = cm_objc_allocInstance("NSScreen", 32);
    return g_main_screen;
}
static cm_id imp_screen_screens(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)self; (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    cm_id scr = imp_screen_main(self, _cmd, 0, 0, 0, 0);
    return cm_objc_msgSend(cm_objc_getClass("NSArray"), cm_sel_registerName("arrayWithObject:"), (cm_usize)scr, 0, 0, 0);
}

static cm_id imp_alert_setMsg(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a1; (void)a2; (void)a3;
    cocoa_alert_data_t *ad = (cocoa_alert_data_t *)cm_objc_instancePayload(self);
    if (ad) snprintf(ad->message, sizeof(ad->message), "%s", nsstr_cstr((cm_id)a0));
    return NULL;
}
static cm_id imp_alert_setInfo(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a1; (void)a2; (void)a3;
    cocoa_alert_data_t *ad = (cocoa_alert_data_t *)cm_objc_instancePayload(self);
    if (ad) snprintf(ad->info, sizeof(ad->info), "%s", nsstr_cstr((cm_id)a0));
    return NULL;
}
static cm_id imp_alert_addBtn(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a1; (void)a2; (void)a3;
    cocoa_alert_data_t *ad = (cocoa_alert_data_t *)cm_objc_instancePayload(self);
    if (ad && ad->btn_count < 4) snprintf(ad->buttons[ad->btn_count++], 48, "%s", nsstr_cstr((cm_id)a0));
    return NULL;
}
static cm_id imp_alert_runModal(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    cocoa_alert_data_t *ad = (cocoa_alert_data_t *)cm_objc_instancePayload(self);
    if (!ad) return (cm_id)1000;
    if (cm_NSApp_IsHeadless()) {
        fprintf(stderr, "[NSAlert] %s: %s\n", ad->message, ad->info);
        return (cm_id)1000; /* NSAlertFirstButtonReturn */
    }
    MessageBoxA(NULL, ad->info[0] ? ad->info : ad->message, ad->message[0] ? ad->message : "CoMac Alert", MB_OK);
    return (cm_id)1000;
}

/* NSPasteboard bridged to Win32 Clipboard with headless in-memory fallback */
static char g_pb_fallback[4096] = {0};

static cm_id imp_pb_general(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)self; (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    if (!g_general_pb) g_general_pb = cm_objc_allocInstance("NSPasteboard", 16);
    return g_general_pb;
}
static cm_id imp_pb_clear(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)self; (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    g_pb_fallback[0] = '\0';
    if (!cm_NSApp_IsHeadless() && OpenClipboard(NULL)) { EmptyClipboard(); CloseClipboard(); }
    return (cm_id)1;
}
static cm_id imp_pb_setString(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)self; (void)_cmd; (void)a1; (void)a2; (void)a3;
    const char *s = nsstr_cstr((cm_id)a0);
    snprintf(g_pb_fallback, sizeof(g_pb_fallback), "%s", s);
    if (!cm_NSApp_IsHeadless() && OpenClipboard(NULL)) {
        EmptyClipboard();
        cm_usize len = strlen(s) + 1;
        HGLOBAL hmem = GlobalAlloc(GMEM_MOVEABLE, len);
        if (hmem) {
            void *p = GlobalLock(hmem);
            if (p) { memcpy(p, s, len); GlobalUnlock(hmem); SetClipboardData(CF_TEXT, hmem); }
        }
        CloseClipboard();
    }
    return (cm_id)1;
}
static cm_id imp_pb_getString(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)self; (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    if (!cm_NSApp_IsHeadless() && OpenClipboard(NULL)) {
        HANDLE h = GetClipboardData(CF_TEXT);
        if (h) {
            const char *p = (const char *)GlobalLock(h);
            if (p) {
                cm_id res = make_nsstr(p);
                GlobalUnlock(h);
                CloseClipboard();
                return res;
            }
        }
        CloseClipboard();
    }
    return make_nsstr(g_pb_fallback);
}

static cm_id imp_menu_initWithTitle(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    return self;
}

static cm_id imp_wc_titleForName(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)self; (void)_cmd; (void)a1; (void)a2; (void)a3;
    return a0 ? (cm_id)a0 : make_nsstr("Untitled");
}

static cm_id imp_nswin_setContentBorder(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a1; (void)a2; (void)a3;
    cocoa_window_data_t *wd = (cocoa_window_data_t *)cm_objc_instancePayload(self);
    double thick = cm_objc_get_fp_arg(0);
    if (wd && a0 == 1u /* NSMinYEdge */ && thick >= 0.0 && thick <= 128.0) {
        wd->bottom_border_h = (cm_u32)thick;
    }
    return NULL;
}

static cm_id imp_scroller_setKnobProp(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    cocoa_view_data_t *vd = (cocoa_view_data_t *)cm_objc_instancePayload(self);
    if (vd) vd->cur_val = cm_objc_get_fp_arg(0);
    return NULL;
}

void appkit_register_objc_classes(void) {
    g_shared_app = NULL;
    g_process_info = NULL;
    g_main_screen = NULL;
    g_general_pb = NULL;
    g_shared_doc_ctrl = NULL;
    g_doc_ctrl_docs = NULL;

    cm_objc_registerSubclass("NSWindowController", "NSObject");
    cm_objc_registerSubclass("NSDocument", "NSObject");
    cm_objc_registerSubclass("NSDocumentController", "NSObject");

    cm_objc_registerMethod("NSWindowController", "initWithWindowNibName:", imp_wc_initNib);
    cm_objc_registerMethod("NSWindowController", "initWithWindowNibName:owner:", imp_wc_initNibOwner);
    cm_objc_registerMethod("NSWindowController", "setWindow:", imp_wc_setWindow);
    cm_objc_registerMethod("NSWindowController", "window", imp_wc_window);
    cm_objc_registerMethod("NSWindowController", "loadWindow", imp_wc_loadWindow);
    cm_objc_registerMethod("NSWindowController", "setDocument:", imp_wc_setDoc);
    cm_objc_registerMethod("NSWindowController", "document", imp_wc_doc);
    cm_objc_registerMethod("NSWindowController", "showWindow:", imp_wc_showWindow);
    cm_objc_registerMethod("NSWindowController", "windowTitleForDocumentDisplayName:", imp_wc_titleForName);
    cm_objc_registerMethod("NSWindowController", "windowDidLoad", imp_nsapp_noop);
    cm_objc_registerMethod("NSWindowController", "setShouldCascadeWindows:", imp_nsapp_noop);

    cm_objc_registerMethod("NSDocument", "addWindowController:", imp_doc_addWC);
    cm_objc_registerMethod("NSDocument", "windowControllers", imp_doc_wcs);
    cm_objc_registerMethod("NSDocument", "makeWindowControllers", imp_doc_makeWCs);
    cm_objc_registerMethod("NSDocument", "showWindows", imp_doc_showWindows);
    cm_objc_registerMethod("NSDocument", "displayName", imp_doc_displayName);
    cm_objc_registerMethod("NSDocument", "fileURL", imp_doc_fileURL);
    cm_objc_registerMethod("NSDocument", "setFileURL:", imp_doc_setFileURL);
    cm_objc_registerMethod("NSDocument", "windowForSheet", imp_doc_winForSheet);
    cm_objc_registerMethod("NSDocument", "readFromURL:ofType:error:", imp_doc_readFromURL);
    cm_objc_registerMethod("NSDocument", "windowControllerDidLoadNib:", imp_nsapp_noop);

    cm_objc_registerMethod("NSTextView", "setString:", imp_textview_setString);
    cm_objc_registerMethod("NSTextView", "string", imp_textview_string);
    cm_objc_registerMethod("NSTextView", "textStorage", imp_textview_textStorage);
    cm_objc_registerMethod("NSTextView", "setFont:", imp_ctrl_setFont);
    cm_objc_registerMethod("NSTextView", "setTextColor:", imp_ctrl_setTextColor);
    cm_objc_registerMethod("NSTextView", "setBackgroundColor:", imp_ctrl_setBgColor);
    cm_objc_registerMethod("NSTextView", "setDrawsBackground:", imp_ctrl_setDrawsBg);
    cm_objc_registerMethod("NSTextView", "setEditable:", imp_ctrl_setEditable);
    cm_objc_registerMethod("NSTextView", "setSelectable:", imp_nsapp_noop);
    cm_objc_registerMethod("NSTextView", "setTextContainerInset:", imp_nsapp_noop);
    cm_objc_registerMethod("NSTextView", "setInsertionPointColor:", imp_nsapp_noop);
    cm_objc_registerMethod("NSTextView", "setSelectedTextAttributes:", imp_nsapp_noop);
    cm_objc_registerMethod("NSView", "enclosingScrollView", imp_textview_enclosingScrollView);
    cm_objc_registerMethod("NSTextStorage", "string", imp_ts_string);
    cm_objc_registerMethod("NSTextStorage", "length", imp_ts_length);
    cm_objc_registerMethod("NSTextStorage", "beginEditing", imp_nsapp_noop);
    cm_objc_registerMethod("NSTextStorage", "endEditing", imp_nsapp_noop);
    cm_objc_registerMethod("NSTextStorage", "addAttributes:range:", imp_nsapp_noop);
    cm_objc_registerMethod("NSTextStorage", "setAttributes:range:", imp_nsapp_noop);
    cm_objc_registerMethod("NSTextStorage", "removeAttribute:range:", imp_nsapp_noop);

    cm_objc_registerMethod("NSDocumentController", "sharedDocumentController", imp_dc_shared);
    cm_objc_registerMethod("NSDocumentController", "documents", imp_dc_docs);
    cm_objc_registerMethod("NSDocumentController", "currentDocument", imp_dc_currentDoc);
    cm_objc_registerMethod("NSDocumentController", "openUntitledDocumentAndDisplay:error:", imp_dc_openUntitled);

    cm_objc_registerMethod("NSProcessInfo", "processInfo", imp_procinfo_shared);
    cm_objc_registerMethod("NSProcessInfo", "processName", imp_procinfo_name);

    cm_objc_registerMethod("NSApplication", "sharedApplication", imp_nsapp_shared);
    cm_objc_registerMethod("NSApplication", "setActivationPolicy:", imp_nsapp_noop);
    cm_objc_registerMethod("NSApplication", "setDelegate:", imp_nsapp_setDelegate);
    cm_objc_registerMethod("NSApplication", "delegate", imp_nsapp_delegate);
    cm_objc_registerMethod("NSApplication", "setMainMenu:", imp_nsapp_setMainMenu);
    cm_objc_registerMethod("NSApplication", "mainMenu", imp_nsapp_mainMenu);
    cm_objc_registerMethod("NSApplication", "finishLaunching", imp_nsapp_finishLaunching);
    cm_objc_registerMethod("NSApplication", "activateIgnoringOtherApps:", imp_nsapp_noop);
    cm_objc_registerMethod("NSApplication", "run", imp_nsapp_run);
    cm_objc_registerMethod("NSApplication", "terminate:", imp_nsapp_terminate);

    cm_objc_registerMethod("NSWindow", "initWithContentRect:styleMask:backing:defer:", imp_nswin_initWithContentRect);
    cm_objc_registerMethod("NSWindow", "setTitle:", imp_nswin_setTitle);
    cm_objc_registerMethod("NSWindow", "title", imp_nswin_title);
    cm_objc_registerMethod("NSWindow", "frame", imp_nswin_frame);
    cm_objc_registerMethod("NSWindow", "contentRectForFrameRect:", imp_nswin_rectPassThrough);
    cm_objc_registerMethod("NSWindow", "frameRectForContentRect:", imp_nswin_rectPassThrough);
    cm_objc_registerMethod("NSWindow", "setFrame:display:", imp_nsapp_noop);
    cm_objc_registerMethod("NSWindow", "setFrame:display:animate:", imp_nsapp_noop);
    cm_objc_registerMethod("NSWindow", "setBackgroundColor:", imp_nswin_setBgColor);
    cm_objc_registerMethod("NSWindow", "setContentBorderThickness:forEdge:", imp_nswin_setContentBorder);
    cm_objc_registerMethod("NSWindow", "setAutorecalculatesContentBorderThickness:forEdge:", imp_nsapp_noop);
    cm_objc_registerMethod("NSWindow", "setReleasedWhenClosed:", imp_nsapp_noop);
    cm_objc_registerMethod("NSWindow", "setDelegate:", imp_nswin_setDelegate);
    cm_objc_registerMethod("NSWindow", "contentView", imp_nswin_contentView);
    cm_objc_registerMethod("NSWindow", "center", imp_nsapp_noop);
    cm_objc_registerMethod("NSWindow", "makeFirstResponder:", imp_nsapp_noop);
    cm_objc_registerMethod("NSWindow", "firstResponder", imp_nsapp_noop);
    cm_objc_registerMethod("NSWindow", "isKeyWindow", imp_ret_yes);
    cm_objc_registerMethod("NSWindow", "isMainWindow", imp_ret_yes);
    cm_objc_registerMethod("NSWindow", "makeKeyAndOrderFront:", imp_nswin_makeKeyAndOrderFront);

    cm_objc_registerMethod("NSView", "initWithFrame:", imp_nsview_initWithFrame);
    cm_objc_registerMethod("NSView", "setFrame:", imp_nsview_setFrame);
    cm_objc_registerMethod("NSView", "frame", imp_nsview_frame);
    cm_objc_registerMethod("NSView", "bounds", imp_nsview_bounds);
    cm_objc_registerMethod("NSView", "setBounds:", imp_nsapp_noop);
    cm_objc_registerMethod("NSView", "setFrameSize:", imp_nsview_setFrameSize);
    cm_objc_registerMethod("NSView", "setFrameOrigin:", imp_nsview_setFrameOrigin);
    cm_objc_registerMethod("NSView", "window", imp_nsview_window);
    cm_objc_registerMethod("NSView", "superview", imp_nsview_superview);
    cm_objc_registerMethod("NSView", "removeFromSuperview", imp_nsview_removeFromSuperview);
    cm_objc_registerMethod("NSView", "setAutoresizingMask:", imp_nsview_setAutoresizingMask);
    cm_objc_registerMethod("NSView", "autoresizingMask", imp_nsview_autoresizingMask);
    cm_objc_registerMethod("NSView", "setPostsFrameChangedNotifications:", imp_nsview_setPostsFrameNotifs);
    cm_objc_registerMethod("NSView", "addSubview:", imp_nsview_addSubview);
    cm_objc_registerMethod("NSView", "subviews", imp_nsview_subviews);
    cm_objc_registerMethod("NSView", "setWantsLayer:", imp_nsapp_noop);
    cm_objc_registerMethod("NSView", "layer", imp_nsview_layer);
    cm_objc_registerMethod("NSView", "setHidden:", imp_nsview_setHidden);
    cm_objc_registerMethod("NSView", "setClipsToBounds:", imp_nsapp_noop);
    cm_objc_registerMethod("NSView", "setNeedsDisplay:", imp_nsview_setNeedsDisplay);
    cm_objc_registerMethod("NSView", "setNeedsDisplayInRect:", imp_nsapp_noop);
    cm_objc_registerMethod("NSView", "convertSize:toView:", imp_nsview_convertSize2);
    cm_objc_registerMethod("NSView", "convertSize:fromView:", imp_nsview_convertSize2);
    cm_objc_registerMethod("NSView", "convertPoint:toView:", imp_nsview_convertSize2);
    cm_objc_registerMethod("NSView", "convertPoint:fromView:", imp_nsview_convertSize2);

    cm_objc_registerSubclass("NSScroller", "NSControl");
    cm_objc_registerMethod("NSScroller", "scrollerWidthForControlSize:scrollerStyle:", imp_scroller_width);
    cm_objc_registerMethod("NSScroller", "scrollerWidthForControlSize:", imp_scroller_width);
    cm_objc_registerMethod("NSScroller", "scrollerWidth", imp_scroller_width);
    cm_objc_registerMethod("NSScroller", "setKnobProportion:", imp_scroller_setKnobProp);
    cm_objc_registerMethod("NSScroller", "setEnabled:", imp_nsapp_noop);

    cm_objc_registerMethod("NSControl", "setTarget:", imp_btn_setTarget);
    cm_objc_registerMethod("NSControl", "setAction:", imp_btn_setAction);
    cm_objc_registerMethod("NSControl", "setStringValue:", imp_ctrl_setStringValue);
    cm_objc_registerMethod("NSControl", "stringValue", imp_ctrl_getStringValue);
    cm_objc_registerMethod("NSControl", "setAlignment:", imp_ctrl_setAlignment);
    cm_objc_registerMethod("NSControl", "setFont:", imp_ctrl_setFont);
    cm_objc_registerMethod("NSControl", "sizeToFit", imp_ctrl_sizeToFit);
    cm_objc_registerMethod("NSControl", "setDoubleValue:", imp_val_setDouble);
    cm_objc_registerMethod("NSControl", "doubleValue", imp_val_getDouble);
    cm_objc_registerMethod("NSControl", "intValue", imp_val_getInt);
    cm_objc_registerMethod("NSControl", "integerValue", imp_val_getInt);

    cm_objc_registerMethod("NSTextField", "setEditable:", imp_ctrl_setEditable);
    cm_objc_registerMethod("NSTextField", "setSelectable:", imp_nsapp_noop);
    cm_objc_registerMethod("NSTextField", "setBezeled:", imp_ctrl_setBezeled);
    cm_objc_registerMethod("NSTextField", "setDrawsBackground:", imp_ctrl_setDrawsBg);
    cm_objc_registerMethod("NSTextField", "setTextColor:", imp_ctrl_setTextColor);
    cm_objc_registerMethod("NSTextField", "setBackgroundColor:", imp_ctrl_setBgColor);

    cm_objc_registerMethod("NSButton", "setTitle:", imp_ctrl_setStringValue);
    cm_objc_registerMethod("NSButton", "title", imp_ctrl_getStringValue);
    cm_objc_registerMethod("NSButton", "setBezelStyle:", imp_nsapp_noop);
    cm_objc_registerMethod("NSButton", "setButtonType:", imp_btn_setButtonType);
    cm_objc_registerMethod("NSButton", "setState:", imp_btn_setState);
    cm_objc_registerMethod("NSButton", "state", imp_btn_state);
    cm_objc_registerMethod("NSButton", "setBezelColor:", imp_btn_setBezelColor);

    cm_objc_registerMethod("NSProgressIndicator", "setMinValue:", imp_val_setMin);
    cm_objc_registerMethod("NSProgressIndicator", "setMaxValue:", imp_val_setMax);
    cm_objc_registerMethod("NSProgressIndicator", "setDoubleValue:", imp_val_setDouble);
    cm_objc_registerMethod("NSProgressIndicator", "doubleValue", imp_val_getDouble);
    cm_objc_registerMethod("NSProgressIndicator", "incrementBy:", imp_val_incBy);
    cm_objc_registerMethod("NSProgressIndicator", "setIndeterminate:", imp_nsapp_noop);
    cm_objc_registerMethod("NSProgressIndicator", "setStyle:", imp_nsapp_noop);
    cm_objc_registerMethod("NSProgressIndicator", "startAnimation:", imp_nsapp_noop);
    cm_objc_registerMethod("NSProgressIndicator", "stopAnimation:", imp_nsapp_noop);

    cm_objc_registerMethod("NSSlider", "setMinValue:", imp_val_setMin);
    cm_objc_registerMethod("NSSlider", "setMaxValue:", imp_val_setMax);
    cm_objc_registerMethod("NSSlider", "setContinuous:", imp_nsapp_noop);

    cm_objc_registerMethod("NSBox", "setTitle:", imp_ctrl_setStringValue);
    cm_objc_registerMethod("NSBox", "setBoxType:", imp_nsapp_noop);
    cm_objc_registerMethod("NSBox", "setBorderType:", imp_nsapp_noop);
    cm_objc_registerMethod("NSBox", "setCornerRadius:", imp_box_setCornerRadius);
    cm_objc_registerMethod("NSBox", "setFillColor:", imp_ctrl_setBgColor);
    cm_objc_registerMethod("NSBox", "contentView", imp_box_contentView);

    cm_objc_registerMethod("NSColor", "colorWithRed:green:blue:alpha:", imp_color_rgba);
    cm_objc_registerMethod("NSColor", "colorWithSRGBRed:green:blue:alpha:", imp_color_rgba);
    cm_objc_registerMethod("NSColor", "colorWithCalibratedRed:green:blue:alpha:", imp_color_rgba);
    cm_objc_registerMethod("NSColor", "colorWithWhite:alpha:", imp_color_whiteAlpha);
    cm_objc_registerMethod("NSColor", "colorWithCalibratedWhite:alpha:", imp_color_whiteAlpha);
    cm_objc_registerMethod("NSColor", "colorWithDeviceWhite:alpha:", imp_color_whiteAlpha);
    cm_objc_registerMethod("NSColor", "blackColor", imp_color_black);
    cm_objc_registerMethod("NSColor", "whiteColor", imp_color_white);
    cm_objc_registerMethod("NSColor", "labelColor", imp_color_darkText);
    cm_objc_registerMethod("NSColor", "controlTextColor", imp_color_darkText);
    cm_objc_registerMethod("NSColor", "textColor", imp_color_darkText);
    cm_objc_registerMethod("NSColor", "secondaryLabelColor", imp_color_slateText);
    cm_objc_registerMethod("NSColor", "lightGrayColor", imp_color_lightGray);
    cm_objc_registerMethod("NSColor", "gridColor", imp_color_gray);
    cm_objc_registerMethod("NSColor", "separatorColor", imp_color_gray);
    cm_objc_registerMethod("NSColor", "textBackgroundColor", imp_color_dark);
    cm_objc_registerMethod("NSColor", "selectedTextBackgroundColor", imp_color_selBg);
    cm_objc_registerMethod("NSColor", "secondarySelectedControlColor", imp_color_selBg);
    cm_objc_registerMethod("NSColor", "alternatingContentBackgroundColors", imp_color_altBg);
    cm_objc_registerMethod("NSColor", "redColor", imp_color_red);
    cm_objc_registerMethod("NSColor", "systemRedColor", imp_color_red);
    cm_objc_registerMethod("NSColor", "greenColor", imp_color_green);
    cm_objc_registerMethod("NSColor", "systemGreenColor", imp_color_green);
    cm_objc_registerMethod("NSColor", "blueColor", imp_color_blue);
    cm_objc_registerMethod("NSColor", "systemBlueColor", imp_color_blue);
    cm_objc_registerMethod("NSColor", "orangeColor", imp_color_orange);
    cm_objc_registerMethod("NSColor", "systemOrangeColor", imp_color_orange);
    cm_objc_registerMethod("NSColor", "yellowColor", imp_color_yellow);
    cm_objc_registerMethod("NSColor", "grayColor", imp_color_gray);
    cm_objc_registerMethod("NSColor", "systemGrayColor", imp_color_gray);
    cm_objc_registerMethod("NSColor", "darkGrayColor", imp_color_dark);
    cm_objc_registerMethod("NSColor", "windowBackgroundColor", imp_color_dark);
    cm_objc_registerMethod("NSColor", "controlBackgroundColor", imp_color_dark);
    cm_objc_registerMethod("NSColor", "clearColor", imp_color_clear);
    cm_objc_registerMethod("NSColor", "CGColor", imp_color_cg);
    cm_objc_registerMethod("NSColor", "setFill", imp_color_setFill);
    cm_objc_registerMethod("NSColor", "setStroke", imp_color_setStroke);
    cm_objc_registerMethod("NSColor", "set", imp_color_set);

    cm_objc_registerMethod("NSFont", "systemFontOfSize:", imp_font_sys);
    cm_objc_registerMethod("NSFont", "labelFontOfSize:", imp_font_sys);
    cm_objc_registerMethod("NSFont", "boldSystemFontOfSize:", imp_font_sys);
    cm_objc_registerMethod("NSFont", "userFixedPitchFontOfSize:", imp_font_sys);
    cm_objc_registerMethod("NSFont", "monospacedSystemFontOfSize:weight:", imp_font_sys);
    cm_objc_registerMethod("NSFont", "fontWithName:size:", imp_font_sys);
    cm_objc_registerMethod("NSFont", "pointSize", imp_font_ptSize);
    cm_objc_registerMethod("NSFont", "maximumAdvancement", imp_font_maxAdvancement);
    cm_objc_registerMethod("NSFont", "ascender", imp_font_ascender);
    cm_objc_registerMethod("NSFont", "descender", imp_font_descender);
    cm_objc_registerMethod("NSFont", "leading", imp_font_leading);
    cm_objc_registerMethod("NSFont", "fontName", imp_font_name);
    cm_objc_registerMethod("NSFont", "set", imp_nsapp_noop);

    cm_objc_registerSubclass("NSLayoutManager", "NSObject");
    cm_objc_registerMethod("NSLayoutManager", "defaultLineHeightForFont:", imp_lm_defaultLineHeight);

    cm_objc_registerMethod("NSScreen", "mainScreen", imp_screen_main);
    cm_objc_registerMethod("NSScreen", "screens", imp_screen_screens);

    cm_objc_registerMethod("NSAlert", "setMessageText:", imp_alert_setMsg);
    cm_objc_registerMethod("NSAlert", "setInformativeText:", imp_alert_setInfo);
    cm_objc_registerMethod("NSAlert", "addButtonWithTitle:", imp_alert_addBtn);
    cm_objc_registerMethod("NSAlert", "runModal", imp_alert_runModal);

    cm_objc_registerMethod("NSPasteboard", "generalPasteboard", imp_pb_general);
    cm_objc_registerMethod("NSPasteboard", "clearContents", imp_pb_clear);
    cm_objc_registerMethod("NSPasteboard", "setString:forType:", imp_pb_setString);
    cm_objc_registerMethod("NSPasteboard", "stringForType:", imp_pb_getString);

    cm_objc_registerMethod("NSMenu", "addItem:", imp_nsapp_noop);
    cm_objc_registerMethod("NSMenuItem", "initWithTitle:action:keyEquivalent:", imp_menu_initWithTitle);
    cm_objc_registerMethod("NSMenuItem", "setSubmenu:", imp_nsapp_noop);
}

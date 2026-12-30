/*
 * Clean-Room AppKit Drawing, Vector, Image, ScrollView, TableView & Panels (v0.4.0)
 *
 * Implements:
 *   - NSGraphicsContext + NSColor setFill/setStroke/set + NSRectFill
 *   - NSBezierPath (rects, rounded rects, ovals/circles, moveToPoint/lineToPoint, fill/stroke)
 *   - NSImage (offscreen ARGB32 buffers, lockFocus/unlockFocus, drawInRect:, BMP loader)
 *   - NSImageView, NSScrollView (clipped doc view + macOS scrollbar)
 *   - NSTableView + NSTableColumn (headers, alternating rows, live dataSource, selection)
 *   - NSOpenPanel & NSSavePanel (dynamic comdlg32.dll via LoadLibraryA -> zero extra PE deps!)
 */

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include "darwin_runtime.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ==================== Active Graphics Context Stack ==================== */

typedef struct gfx_state {
    cg_context_t *cg;
    cm_i32        ox;
    cm_i32        oy;
    cm_i32        vh;
    cm_u32        fill_argb;
    cm_u32        stroke_argb;
    int           flipped;
    double        ctm_tx;
    double        ctm_ty;
    double        text_x;
    double        text_y;
    cm_u32        gstate_depth;
    double        saved_tx[8];
    double        saved_ty[8];
    cm_u32        saved_fill[8];
    cm_u32        saved_stroke[8];
} gfx_state_t;

static gfx_state_t g_gfx_stack[8];
static cm_u32      g_gfx_depth = 0;
static cm_id       g_gfx_ctx_obj = NULL;

void appkit_gfx_push(cg_context_t *cg, cm_i32 ox, cm_i32 oy, cm_i32 vh) {
    if (g_gfx_depth < 8) {
        gfx_state_t *s = &g_gfx_stack[g_gfx_depth++];
        memset(s, 0, sizeof(*s));
        s->cg = cg;
        s->ox = ox;
        s->oy = oy;
        s->vh = vh;
        s->fill_argb = cg ? cg->fill_argb : 0xFF1E1E1Eu;
        s->stroke_argb = cg ? cg->stroke_argb : 0xFF1E1E1Eu;
        s->flipped = 0;
    }
}

void appkit_gfx_pop(void) {
    if (g_gfx_depth > 0) g_gfx_depth--;
}

void appkit_gfx_set_flipped(int flipped) {
    if (g_gfx_depth > 0) g_gfx_stack[g_gfx_depth - 1].flipped = flipped ? 1 : 0;
}

static gfx_state_t *gfx_cur(void) {
    return (g_gfx_depth > 0) ? &g_gfx_stack[g_gfx_depth - 1] : NULL;
}

void appkit_gfx_set_fill(cm_u32 argb) {
    gfx_state_t *s = gfx_cur();
    if (!s) return;
    s->fill_argb = argb;
    if (s->cg) {
        cm_CGContextSetRGBFillColor(s->cg, (argb >> 16) & 0xFF, (argb >> 8) & 0xFF,
                                    argb & 0xFF, (argb >> 24) & 0xFF);
    }
}

void appkit_gfx_set_stroke(cm_u32 argb) {
    gfx_state_t *s = gfx_cur();
    if (!s) return;
    s->stroke_argb = argb;
    if (s->cg) {
        cm_CGContextSetRGBStrokeColor(s->cg, (argb >> 16) & 0xFF, (argb >> 8) & 0xFF,
                                      argb & 0xFF, (argb >> 24) & 0xFF);
    }
}

void appkit_gfx_set_text_pos(double x, double y) {
    gfx_state_t *s = gfx_cur();
    if (s) { s->text_x = x; s->text_y = y; }
}

void appkit_gfx_get_text_pos(double *out_x, double *out_y) {
    gfx_state_t *s = gfx_cur();
    if (out_x) *out_x = s ? s->text_x : 0.0;
    if (out_y) *out_y = s ? s->text_y : 0.0;
}

void appkit_gfx_translate_ctm(double tx, double ty) {
    gfx_state_t *s = gfx_cur();
    if (s) { s->ctm_tx += tx; s->ctm_ty += ty; }
}

void appkit_gfx_save_gstate(void) {
    gfx_state_t *s = gfx_cur();
    if (s && s->gstate_depth < 8u) {
        cm_u32 d = s->gstate_depth++;
        s->saved_tx[d] = s->ctm_tx;
        s->saved_ty[d] = s->ctm_ty;
        s->saved_fill[d] = s->fill_argb;
        s->saved_stroke[d] = s->stroke_argb;
    }
}

void appkit_gfx_restore_gstate(void) {
    gfx_state_t *s = gfx_cur();
    if (s && s->gstate_depth > 0u) {
        cm_u32 d = --s->gstate_depth;
        s->ctm_tx = s->saved_tx[d];
        s->ctm_ty = s->saved_ty[d];
        appkit_gfx_set_fill(s->saved_fill[d]);
        appkit_gfx_set_stroke(s->saved_stroke[d]);
    }
}

static cm_i32 gfx_x(const gfx_state_t *s, double x) { return s->ox + (cm_i32)(x + s->ctm_tx); }
static cm_i32 gfx_y_top(const gfx_state_t *s, double y, double h) {
    double ty = y + s->ctm_ty;
    if (s->flipped) return s->oy + (cm_i32)ty;
    return s->oy + (s->vh - (cm_i32)(ty + h));
}
static cm_i32 gfx_pt_y(const gfx_state_t *s, double y) {
    double ty = y + s->ctm_ty;
    if (s->flipped) return s->oy + (cm_i32)ty;
    return s->oy + (s->vh - (cm_i32)ty);
}

void appkit_gfx_fill_rect_ns(double x, double y, double w, double h, cm_u32 argb, int use_argb) {
    gfx_state_t *s = gfx_cur();
    if (!s || !s->cg || w <= 0.0 || h <= 0.0) return;
    if (use_argb) {
        cm_CGContextSetRGBFillColor(s->cg, (argb >> 16) & 0xFFu, (argb >> 8) & 0xFFu,
                                    argb & 0xFFu, (argb >> 24) & 0xFFu);
    }
    cm_CGContextFillRect(s->cg, gfx_x(s, x), gfx_y_top(s, y, h), (cm_u32)w, (cm_u32)h);
}

static cm_u32 cg_clamp_u8(double v) {
    if (v <= 0.0) return 0u;
    if (v >= 1.0) return 255u;
    return (cm_u32)(v * 255.0 + 0.5);
}

void cm_CGContextSetRGBFillColor_apple(cg_context_t *ctx, double r, double g, double b, double a) {
    cm_u32 r8 = cg_clamp_u8(r), g8 = cg_clamp_u8(g), b8 = cg_clamp_u8(b), a8 = cg_clamp_u8(a);
    cm_u32 argb = (a8 << 24) | (r8 << 16) | (g8 << 8) | b8;
    if (ctx) cm_CGContextSetRGBFillColor(ctx, r8, g8, b8, a8);
    appkit_gfx_set_fill(argb);
}

void cm_CGContextSetRGBStrokeColor_apple(cg_context_t *ctx, double r, double g, double b, double a) {
    cm_u32 r8 = cg_clamp_u8(r), g8 = cg_clamp_u8(g), b8 = cg_clamp_u8(b), a8 = cg_clamp_u8(a);
    cm_u32 argb = (a8 << 24) | (r8 << 16) | (g8 << 8) | b8;
    if (ctx) cm_CGContextSetRGBStrokeColor(ctx, r8, g8, b8, a8);
    appkit_gfx_set_stroke(argb);
}

void cm_CGContextFillRect_apple(cg_context_t *ctx, cg_rect_t rect) {
    (void)ctx;
    appkit_gfx_fill_rect_ns(rect.origin.x, rect.origin.y, rect.size.width, rect.size.height, 0, 0);
}

void cm_CGContextStrokeRect_apple(cg_context_t *ctx, cg_rect_t rect) {
    gfx_state_t *s = gfx_cur();
    cg_context_t *target = ctx ? ctx : (s ? s->cg : NULL);
    if (!target || rect.size.width <= 0.0 || rect.size.height <= 0.0) return;
    if (s) {
        cm_CGContextStrokeRect(target, gfx_x(s, rect.origin.x), gfx_y_top(s, rect.origin.y, rect.size.height),
                               (cm_u32)rect.size.width, (cm_u32)rect.size.height);
    } else {
        cm_CGContextStrokeRect(target, (cm_i32)rect.origin.x, (cm_i32)rect.origin.y,
                               (cm_u32)rect.size.width, (cm_u32)rect.size.height);
    }
}

void cm_CGContextClearRect_apple(cg_context_t *ctx, cg_rect_t rect) {
    (void)ctx;
    appkit_gfx_fill_rect_ns(rect.origin.x, rect.origin.y, rect.size.width, rect.size.height, 0xFFFFFFFFu, 1);
}

void appkit_gfx_draw_glyphs(cg_context_t *cg, const cm_u16 *glyphs, const double *positions,
                            cm_usize count, double font_size) {
    gfx_state_t *s = gfx_cur();
    cg_context_t *target = cg ? cg : (s ? s->cg : NULL);
    if (!target || !glyphs || !positions || count == 0) return;
    cm_u32 col = target->fill_argb ? target->fill_argb : 0xFF1E1E1Eu;
    int px_size = (font_size >= 6.0 && font_size <= 96.0) ? (int)font_size : 12;
    if (count > 4096u) count = 4096u;
    for (cm_usize i = 0; i < count; ++i) {
        cm_u16 g = glyphs[i];
        char ch[2];
        ch[0] = (g >= 0x20u && g < 0x7Fu) ? (char)g : '.';
        ch[1] = '\0';
        if (ch[0] == ' ') continue;
        double px = positions[i * 2] + (s ? s->ctm_tx : 0.0);
        double py = positions[i * 2 + 1] + (s ? s->ctm_ty : 0.0);
        cm_i32 dx = s ? (s->ox + (cm_i32)px) : (cm_i32)px;
        cm_i32 dy = s ? (s->flipped ? (s->oy + (cm_i32)py - px_size) : (s->oy + s->vh - (cm_i32)py - px_size))
                      : (cm_i32)py;
        if (!cm_CGContextDrawTextTrueType(target, dx, dy, ch, col, "Consolas", px_size, 0)) {
            cm_CGContextDrawText(target, dx, dy, ch, col);
        }
    }
}

void cm_NSRectFill(cg_rect_t rect) {
    appkit_gfx_fill_rect_ns(rect.origin.x, rect.origin.y, rect.size.width, rect.size.height, 0, 0);
}

void cm_NSRectFillList(const cg_rect_t *rects, cm_isize count) {
    if (!rects || count <= 0) return;
    for (cm_isize i = 0; i < count && i < 4096; ++i) {
        appkit_gfx_fill_rect_ns(rects[i].origin.x, rects[i].origin.y,
                                rects[i].size.width, rects[i].size.height, 0, 0);
    }
}

void cm_NSRectFillListWithColors(const cg_rect_t *rects, cm_id *colors, cm_isize count) {
    if (!rects || count <= 0) return;
    for (cm_isize i = 0; i < count && i < 4096; ++i) {
        if (colors && colors[i]) {
            cm_objc_msgSend(colors[i], cm_sel_registerName("setFill"), 0, 0, 0, 0);
        }
        appkit_gfx_fill_rect_ns(rects[i].origin.x, rects[i].origin.y,
                                rects[i].size.width, rects[i].size.height, 0, 0);
    }
}

void cm_NSRectFillListWithColorsUsingOperation(const cg_rect_t *rects, cm_id *colors, cm_isize count, cm_usize op) {
    (void)op;
    cm_NSRectFillListWithColors(rects, colors, count);
}

void cm_NSRectFillListWithGrays(const cg_rect_t *rects, const double *grays, cm_isize count) {
    if (!rects || count <= 0) return;
    for (cm_isize i = 0; i < count && i < 4096; ++i) {
        double gv = (grays ? grays[i] : 0.9);
        if (gv < 0.0) gv = 0.0;
        if (gv > 1.0) gv = 1.0;
        cm_u32 c = (cm_u32)(gv * 255.0);
        cm_u32 argb = 0xFF000000u | (c << 16) | (c << 8) | c;
        appkit_gfx_fill_rect_ns(rects[i].origin.x, rects[i].origin.y,
                                rects[i].size.width, rects[i].size.height, argb, 1);
    }
}

static cm_id make_nsstr(const char *s) {
    return cm_objc_msgSend(cm_objc_getClass("NSString"),
                           cm_sel_registerName("stringWithUTF8String:"),
                           (cm_usize)(s ? s : ""), 0, 0, 0);
}

/* ==================== NSGraphicsContext ==================== */

static cm_id imp_gc_current(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)self; (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    if (!g_gfx_ctx_obj) g_gfx_ctx_obj = cm_objc_allocInstance("NSGraphicsContext", 16);
    return g_gfx_ctx_obj;
}
static cm_id imp_gc_cgctx(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)self; (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    gfx_state_t *s = gfx_cur();
    return s ? (cm_id)s->cg : NULL;
}

/* ==================== NSBezierPath ==================== */

enum { BP_SHAPE_POLY = 0, BP_SHAPE_RECT = 1, BP_SHAPE_ROUNDED = 2, BP_SHAPE_OVAL = 3 };

typedef struct bezier_data {
    int    shape;
    double rx, ry, rw, rh;
    double corner_r;
    double line_width;
    cm_u32 pt_count;
    double px[32];
    double py[32];
    int    closed;
} bezier_data_t;

#if defined(__STDC_VERSION__) && __STDC_VERSION__ >= 201112L
_Static_assert(sizeof(bezier_data_t) <= 1024, "bezier_data_t exceeds 1024-byte ObjC payload");
#endif

static cm_id make_bezier(int shape, const double *rect, double radius) {
    cm_id o = cm_objc_allocInstance("NSBezierPath", sizeof(bezier_data_t));
    bezier_data_t *b = (bezier_data_t *)cm_objc_instancePayload(o);
    if (b) {
        b->shape = shape;
        b->line_width = 1.0;
        b->corner_r = radius;
        if (rect) { b->rx = rect[0]; b->ry = rect[1]; b->rw = rect[2]; b->rh = rect[3]; }
    }
    return o;
}

static cm_id imp_bp_new(cm_id s, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)s; (void)c; (void)a0; (void)a1; (void)a2; (void)a3;
    return make_bezier(BP_SHAPE_POLY, NULL, 0.0);
}
static cm_id imp_bp_withRect(cm_id s, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)s; (void)c; (void)a0; (void)a1; (void)a2; (void)a3;
    return make_bezier(BP_SHAPE_RECT, (const double *)cm_objc_get_stack_args(), 0.0);
}
static cm_id imp_bp_withRounded(cm_id s, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)s; (void)c; (void)a0; (void)a1; (void)a2; (void)a3;
    return make_bezier(BP_SHAPE_ROUNDED, (const double *)cm_objc_get_stack_args(), cm_objc_get_fp_arg(0));
}
static cm_id imp_bp_withOval(cm_id s, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)s; (void)c; (void)a0; (void)a1; (void)a2; (void)a3;
    return make_bezier(BP_SHAPE_OVAL, (const double *)cm_objc_get_stack_args(), 0.0);
}
static cm_id imp_bp_classFillRect(cm_id s, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)s; (void)c; (void)a0; (void)a1; (void)a2; (void)a3;
    const double *r = (const double *)cm_objc_get_stack_args();
    gfx_state_t *g = gfx_cur();
    if (r && g && g->cg && r[2] > 0 && r[3] > 0) {
        cm_CGContextFillRect(g->cg, gfx_x(g, r[0]), gfx_y_top(g, r[1], r[3]), (cm_u32)r[2], (cm_u32)r[3]);
    }
    return NULL;
}
static cm_id imp_bp_classStrokeRect(cm_id s, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)s; (void)c; (void)a0; (void)a1; (void)a2; (void)a3;
    const double *r = (const double *)cm_objc_get_stack_args();
    gfx_state_t *g = gfx_cur();
    if (r && g && g->cg && r[2] > 0 && r[3] > 0) {
        cm_CGContextStrokeRect(g->cg, gfx_x(g, r[0]), gfx_y_top(g, r[1], r[3]), (cm_u32)r[2], (cm_u32)r[3]);
    }
    return NULL;
}
static cm_id imp_bp_moveOrLine(cm_id self, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)c; (void)a0; (void)a1; (void)a2; (void)a3;
    bezier_data_t *b = (bezier_data_t *)cm_objc_instancePayload(self);
    if (b && b->pt_count < 32) {
        /* On x86_64 SysV ABI, 16-byte NSPoint {double x, y} is passed in XMM0, XMM1! */
        b->px[b->pt_count] = cm_objc_get_fp_arg(0);
        b->py[b->pt_count] = cm_objc_get_fp_arg(1);
        b->pt_count++;
    }
    return NULL;
}
static cm_id imp_bp_close(cm_id self, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)c; (void)a0; (void)a1; (void)a2; (void)a3;
    bezier_data_t *b = (bezier_data_t *)cm_objc_instancePayload(self);
    if (b) b->closed = 1;
    return NULL;
}
static cm_id imp_bp_setLineWidth(cm_id self, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)c; (void)a0; (void)a1; (void)a2; (void)a3;
    bezier_data_t *b = (bezier_data_t *)cm_objc_instancePayload(self);
    if (b) b->line_width = cm_objc_get_fp_arg(0);
    return NULL;
}

static void fill_ellipse(cg_context_t *cg, cm_i32 cx, cm_i32 cy, cm_i32 rx, cm_i32 ry) {
    if (!cg || rx <= 0 || ry <= 0) return;
    if (rx == ry) { cm_CGContextFillCircle(cg, cx, cy, rx); return; }
    double rxf = (double)rx, ryf = (double)ry;
    for (cm_i32 dy = -ry; dy <= ry; ++dy) {
        double yn = (double)dy / ryf;
        double span = rxf * sqrt(1.0 - yn * yn);
        cm_i32 w = (cm_i32)(span * 2.0);
        if (w > 0) cm_CGContextFillRect(cg, cx - (cm_i32)span, cy + dy, (cm_u32)w, 1);
    }
}

static cm_id imp_bp_fill(cm_id self, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)c; (void)a0; (void)a1; (void)a2; (void)a3;
    bezier_data_t *b = (bezier_data_t *)cm_objc_instancePayload(self);
    gfx_state_t *g = gfx_cur();
    if (!b || !g || !g->cg) return NULL;
    if (b->shape == BP_SHAPE_RECT && b->rw > 0 && b->rh > 0) {
        cm_CGContextFillRect(g->cg, gfx_x(g, b->rx), gfx_y_top(g, b->ry, b->rh), (cm_u32)b->rw, (cm_u32)b->rh);
    } else if (b->shape == BP_SHAPE_ROUNDED && b->rw > 0 && b->rh > 0) {
        cm_CGContextFillRoundedRect(g->cg, gfx_x(g, b->rx), gfx_y_top(g, b->ry, b->rh),
                                    (cm_u32)b->rw, (cm_u32)b->rh, (cm_u32)b->corner_r);
    } else if (b->shape == BP_SHAPE_OVAL && b->rw > 0 && b->rh > 0) {
        cm_i32 cx = gfx_x(g, b->rx + b->rw * 0.5);
        cm_i32 cy = gfx_y_top(g, b->ry, b->rh) + (cm_i32)(b->rh * 0.5);
        fill_ellipse(g->cg, cx, cy, (cm_i32)(b->rw * 0.5), (cm_i32)(b->rh * 0.5));
    }
    return NULL;
}

static cm_id imp_bp_stroke(cm_id self, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)c; (void)a0; (void)a1; (void)a2; (void)a3;
    bezier_data_t *b = (bezier_data_t *)cm_objc_instancePayload(self);
    gfx_state_t *g = gfx_cur();
    if (!b || !g || !g->cg) return NULL;
    if (b->shape == BP_SHAPE_RECT && b->rw > 0 && b->rh > 0) {
        cm_CGContextStrokeRect(g->cg, gfx_x(g, b->rx), gfx_y_top(g, b->ry, b->rh), (cm_u32)b->rw, (cm_u32)b->rh);
    } else if (b->shape == BP_SHAPE_ROUNDED && b->rw > 0 && b->rh > 0) {
        cm_CGContextStrokeRoundedRect(g->cg, gfx_x(g, b->rx), gfx_y_top(g, b->ry, b->rh),
                                      (cm_u32)b->rw, (cm_u32)b->rh, (cm_u32)b->corner_r);
    } else if (b->shape == BP_SHAPE_POLY && b->pt_count >= 2) {
        int thick = (b->line_width >= 2.0) ? 1 : 0;
        for (cm_u32 i = 0; i + 1 < b->pt_count; ++i) {
            cm_i32 x0 = gfx_x(g, b->px[i]), y0 = gfx_pt_y(g, b->py[i]);
            cm_i32 x1 = gfx_x(g, b->px[i + 1]), y1 = gfx_pt_y(g, b->py[i + 1]);
            cm_CGContextDrawLine(g->cg, x0, y0, x1, y1);
            if (thick) { cm_CGContextDrawLine(g->cg, x0, y0 + 1, x1, y1 + 1); cm_CGContextDrawLine(g->cg, x0 + 1, y0, x1 + 1, y1); }
        }
        if (b->closed && b->pt_count >= 3) {
            cm_CGContextDrawLine(g->cg, gfx_x(g, b->px[b->pt_count - 1]), gfx_pt_y(g, b->py[b->pt_count - 1]),
                                 gfx_x(g, b->px[0]), gfx_pt_y(g, b->py[0]));
        }
    }
    return NULL;
}

/* ==================== NSImage & NSImageView ==================== */

typedef struct ns_image_data {
    cg_context_t *ctx;
    cm_u32        width;
    cm_u32        height;
} ns_image_data_t;

static void blit_image_to_cg(cg_context_t *dst, const ns_image_data_t *im,
                             cm_i32 dx, cm_i32 dy, cm_u32 dw, cm_u32 dh) {
    if (!dst || !dst->pixels || !im || !im->ctx || !im->ctx->pixels || dw == 0 || dh == 0) return;
    for (cm_u32 y = 0; y < dh; ++y) {
        cm_i32 ty = dy + (cm_i32)y;
        if (ty < 0 || (cm_u32)ty >= dst->height) continue;
        cm_u32 sy = (cm_u32)((cm_u64)y * im->height / dh);
        for (cm_u32 x = 0; x < dw; ++x) {
            cm_i32 tx = dx + (cm_i32)x;
            if (tx < 0 || (cm_u32)tx >= dst->width) continue;
            cm_u32 sx = (cm_u32)((cm_u64)x * im->width / dw);
            cm_u32 px = im->ctx->pixels[(cm_usize)sy * im->ctx->stride_pixels + sx];
            cm_u32 a = (px >> 24) & 0xFFu;
            if (a == 0) continue;
            cm_u32 *out = &dst->pixels[(cm_usize)ty * dst->stride_pixels + (cm_usize)tx];
            if (a == 255u) { *out = px; }
            else {
                cm_u32 bg = *out, inv = 255u - a;
                cm_u32 r = (((px >> 16) & 0xFFu) * a + ((bg >> 16) & 0xFFu) * inv) / 255u;
                cm_u32 g = (((px >> 8) & 0xFFu) * a + ((bg >> 8) & 0xFFu) * inv) / 255u;
                cm_u32 b = ((px & 0xFFu) * a + (bg & 0xFFu) * inv) / 255u;
                *out = 0xFF000000u | (r << 16) | (g << 8) | b;
            }
        }
    }
}

static cm_id imp_img_initSize(cm_id self, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)c; (void)a0; (void)a1; (void)a2; (void)a3;
    ns_image_data_t *im = (ns_image_data_t *)cm_objc_instancePayload(self);
    double w = cm_objc_get_fp_arg(0), h = cm_objc_get_fp_arg(1);
    if (w <= 0) w = 64.0;
    if (h <= 0) h = 64.0;
    if (im) {
        im->width = (cm_u32)w;
        im->height = (cm_u32)h;
        im->ctx = cm_CGBitmapContextCreate(NULL, im->width, im->height, 8, im->width * 4u, NULL, 0);
    }
    return self;
}

static cm_id imp_img_lockFocus(cm_id self, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)c; (void)a0; (void)a1; (void)a2; (void)a3;
    ns_image_data_t *im = (ns_image_data_t *)cm_objc_instancePayload(self);
    if (im && im->ctx) appkit_gfx_push(im->ctx, 0, 0, (cm_i32)im->height);
    return NULL;
}
static cm_id imp_img_unlockFocus(cm_id self, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)self; (void)c; (void)a0; (void)a1; (void)a2; (void)a3;
    appkit_gfx_pop();
    return NULL;
}
static cm_id imp_img_drawInRect(cm_id self, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)c; (void)a0; (void)a1; (void)a2; (void)a3;
    ns_image_data_t *im = (ns_image_data_t *)cm_objc_instancePayload(self);
    const double *r = (const double *)cm_objc_get_stack_args();
    gfx_state_t *g = gfx_cur();
    if (im && r && g && g->cg && r[2] > 0 && r[3] > 0) {
        blit_image_to_cg(g->cg, im, gfx_x(g, r[0]), gfx_y_top(g, r[1], r[3]), (cm_u32)r[2], (cm_u32)r[3]);
    }
    return NULL;
}

/* Extended view side-table keyed by view object pointer (keeps cocoa_view_data_t compact!) */
#define EXT_MAX_VIEWS 64
#define TBL_MAX_COLS  8

typedef struct ext_view_rec {
    cm_id  view;
    cm_id  image;         /* NSImageView */
    cm_id  doc_view;      /* NSScrollView */
    cm_id  data_source;   /* NSTableView */
    cm_id  delegate;      /* NSTableView */
    cm_id  cols[TBL_MAX_COLS];
    cm_u32 col_count;
    cm_i32 selected_row;
} ext_view_rec_t;

static ext_view_rec_t g_ext_views[EXT_MAX_VIEWS];
static cm_u32         g_ext_view_count = 0;

static ext_view_rec_t *ext_get(cm_id v, int create) {
    if (!v) return NULL;
    for (cm_u32 i = 0; i < g_ext_view_count; ++i) {
        if (g_ext_views[i].view == v) return &g_ext_views[i];
    }
    if (!create || g_ext_view_count >= EXT_MAX_VIEWS) return NULL;
    ext_view_rec_t *r = &g_ext_views[g_ext_view_count++];
    memset(r, 0, sizeof(*r));
    r->view = v;
    r->selected_row = -1;
    return r;
}

static cm_id imp_imgv_setImage(cm_id self, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)c; (void)a1; (void)a2; (void)a3;
    ext_view_rec_t *r = ext_get(self, 1);
    if (r) {
        cm_objc_retain((cm_id)a0);
        if (r->image) cm_objc_release(r->image);
        r->image = (cm_id)a0;
    }
    return NULL;
}
static cm_id imp_imgv_image(cm_id self, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)c; (void)a0; (void)a1; (void)a2; (void)a3;
    ext_view_rec_t *r = ext_get(self, 0);
    return r ? r->image : NULL;
}

/* ==================== NSScrollView & NSTableView ==================== */

static cm_id imp_sv_setDocView(cm_id self, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)c; (void)a1; (void)a2; (void)a3;
    ext_view_rec_t *r = ext_get(self, 1);
    if (r) {
        cm_objc_retain((cm_id)a0);
        if (r->doc_view) cm_objc_release(r->doc_view);
        r->doc_view = (cm_id)a0;
    }
    if (a0) cm_objc_msgSend(self, cm_sel_registerName("addSubview:"), a0, 0, 0, 0);
    return NULL;
}
static cm_id imp_sv_docView(cm_id self, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)c; (void)a0; (void)a1; (void)a2; (void)a3;
    ext_view_rec_t *r = ext_get(self, 0);
    return r ? r->doc_view : NULL;
}

typedef struct tbl_col_data {
    char   ident[64];
    char   title[64];
    double width;
} tbl_col_data_t;

static cm_id imp_tcol_init(cm_id self, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)c; (void)a1; (void)a2; (void)a3;
    tbl_col_data_t *d = (tbl_col_data_t *)cm_objc_instancePayload(self);
    if (d) {
        snprintf(d->ident, sizeof(d->ident), "%s", cm_objc_stringUTF8((cm_id)a0));
        snprintf(d->title, sizeof(d->title), "%s", d->ident);
        d->width = 120.0;
    }
    return self;
}
static cm_id imp_tcol_ident(cm_id self, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)c; (void)a0; (void)a1; (void)a2; (void)a3;
    tbl_col_data_t *d = (tbl_col_data_t *)cm_objc_instancePayload(self);
    return make_nsstr(d ? d->ident : "");
}
static cm_id imp_tcol_setTitle(cm_id self, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)c; (void)a1; (void)a2; (void)a3;
    tbl_col_data_t *d = (tbl_col_data_t *)cm_objc_instancePayload(self);
    if (d) snprintf(d->title, sizeof(d->title), "%s", cm_objc_stringUTF8((cm_id)a0));
    return NULL;
}
static cm_id imp_tcol_setWidth(cm_id self, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)c; (void)a0; (void)a1; (void)a2; (void)a3;
    tbl_col_data_t *d = (tbl_col_data_t *)cm_objc_instancePayload(self);
    if (d) d->width = cm_objc_get_fp_arg(0);
    return NULL;
}

static cm_id imp_tv_addCol(cm_id self, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)c; (void)a1; (void)a2; (void)a3;
    ext_view_rec_t *r = ext_get(self, 1);
    if (r && a0 && r->col_count < TBL_MAX_COLS) r->cols[r->col_count++] = cm_objc_retain((cm_id)a0);
    return NULL;
}
static cm_id imp_tv_setDS(cm_id self, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)c; (void)a1; (void)a2; (void)a3;
    ext_view_rec_t *r = ext_get(self, 1);
    if (r) r->data_source = (cm_id)a0;
    return NULL;
}
static cm_id imp_tv_setDel(cm_id self, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)c; (void)a1; (void)a2; (void)a3;
    ext_view_rec_t *r = ext_get(self, 1);
    if (r) r->delegate = (cm_id)a0;
    return NULL;
}
static cm_id imp_tv_selRow(cm_id self, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)c; (void)a0; (void)a1; (void)a2; (void)a3;
    ext_view_rec_t *r = ext_get(self, 0);
    return (cm_id)(cm_isize)(r ? r->selected_row : -1);
}

void appkit_render_extended_view(cg_context_t *cg, cm_id view_obj,
                                 cm_i32 vx, cm_i32 vy, cm_i32 vw, cm_i32 vh) {
    if (!cg || !view_obj || vw <= 0 || vh <= 0) return;

    if (cm_objc_isKindOfClassName(view_obj, "NSImageView")) {
        ext_view_rec_t *r = ext_get(view_obj, 0);
        if (r && r->image) {
            ns_image_data_t *im = (ns_image_data_t *)cm_objc_instancePayload(r->image);
            blit_image_to_cg(cg, im, vx, vy, (cm_u32)vw, (cm_u32)vh);
        }
    } else if (cm_objc_isKindOfClassName(view_obj, "NSScrollView")) {
        cm_CGContextSetRGBFillColor(cg, 0x18, 0x1A, 0x20, 0xFF);
        cm_CGContextFillRoundedRect(cg, vx, vy, (cm_u32)vw, (cm_u32)vh, 6);
        cm_CGContextSetRGBStrokeColor(cg, 0x38, 0x3C, 0x48, 0xFF);
        cm_CGContextStrokeRoundedRect(cg, vx, vy, (cm_u32)vw, (cm_u32)vh, 6);
        /* macOS vertical scrollbar track + thumb */
        if (vw > 14 && vh > 24) {
            cm_CGContextSetRGBFillColor(cg, 0x2A, 0x2D, 0x35, 0xFF);
            cm_CGContextFillRoundedRect(cg, vx + vw - 9, vy + 4, 6, (cm_u32)(vh - 8), 3);
            cm_CGContextSetRGBFillColor(cg, 0x5A, 0x60, 0x6E, 0xFF);
            cm_CGContextFillRoundedRect(cg, vx + vw - 9, vy + 6, 6, (cm_u32)((vh - 12) / 2), 3);
        }
    } else if (cm_objc_isKindOfClassName(view_obj, "NSTableView")) {
        ext_view_rec_t *r = ext_get(view_obj, 0);
        cm_CGContextSetRGBFillColor(cg, 0x18, 0x1A, 0x20, 0xFF);
        cm_CGContextFillRoundedRect(cg, vx, vy, (cm_u32)vw, (cm_u32)vh, 6);
        cm_CGContextSetRGBStrokeColor(cg, 0x3A, 0x3E, 0x4A, 0xFF);
        cm_CGContextStrokeRoundedRect(cg, vx, vy, (cm_u32)vw, (cm_u32)vh, 6);

        const cm_i32 hdr_h = 24;
        const cm_i32 row_h = 22;
        cm_CGContextSetRGBFillColor(cg, 0x28, 0x2B, 0x33, 0xFF);
        cm_CGContextFillRect(cg, vx + 1, vy + 1, (cm_u32)(vw - 2), (cm_u32)hdr_h);

        cm_u32 ncols = (r && r->col_count > 0) ? r->col_count : 1;
        cm_i32 col_x = vx + 8;
        for (cm_u32 c = 0; c < ncols; ++c) {
            const char *title = "Item";
            cm_i32 cw = (vw - 16) / (cm_i32)ncols;
            if (r && c < r->col_count) {
                tbl_col_data_t *cd = (tbl_col_data_t *)cm_objc_instancePayload(r->cols[c]);
                if (cd) { title = cd->title; if (cd->width > 20) cw = (cm_i32)cd->width; }
            }
            cm_CGContextDrawTextScaled(cg, col_x, vy + 8, title, 0xFFB8C2D2u, 1);
            col_x += cw;
        }

        cm_i32 nrows = 0;
        if (r && r->data_source) {
            nrows = (cm_i32)(cm_isize)cm_objc_msgSend(r->data_source,
                cm_sel_registerName("numberOfRowsInTableView:"), (cm_usize)view_obj, 0, 0, 0);
        }
        if (nrows < 0) nrows = 0;
        if (nrows > 32) nrows = 32;

        for (cm_i32 row = 0; row < nrows; ++row) {
            cm_i32 ry = vy + hdr_h + row * row_h;
            if (ry + row_h > vy + vh - 2) break;
            if (r && row == r->selected_row) {
                cm_CGContextSetRGBFillColor(cg, 0x0A, 0x84, 0xFF, 0xFF);
            } else if (row & 1) {
                cm_CGContextSetRGBFillColor(cg, 0x20, 0x22, 0x2A, 0xFF);
            } else {
                cm_CGContextSetRGBFillColor(cg, 0x1A, 0x1C, 0x22, 0xFF);
            }
            cm_CGContextFillRect(cg, vx + 1, ry, (cm_u32)(vw - 2), (cm_u32)row_h);

            col_x = vx + 8;
            for (cm_u32 c = 0; c < ncols; ++c) {
                cm_i32 cw = (vw - 16) / (cm_i32)ncols;
                cm_id col_obj = (r && c < r->col_count) ? r->cols[c] : NULL;
                if (col_obj) {
                    tbl_col_data_t *cd = (tbl_col_data_t *)cm_objc_instancePayload(col_obj);
                    if (cd && cd->width > 20) cw = (cm_i32)cd->width;
                }
                cm_id cell = cm_objc_msgSend(r->data_source,
                    cm_sel_registerName("tableView:objectValueForTableColumn:row:"),
                    (cm_usize)view_obj, (cm_usize)col_obj, (cm_usize)row, 0);
                const char *txt = cell ? cm_objc_stringUTF8(cell) : "";
                cm_CGContextDrawTextScaled(cg, col_x, ry + 7, txt, 0xFFF0F2F6u, 1);
                col_x += cw;
            }
        }
    }
}

int appkit_hit_test_extended_view(cm_id view_obj, cm_i32 vx, cm_i32 vy, cm_i32 click_x, cm_i32 click_y) {
    (void)vx; (void)click_x;
    if (!cm_objc_isKindOfClassName(view_obj, "NSTableView")) return 0;
    ext_view_rec_t *r = ext_get(view_obj, 1);
    if (!r) return 0;
    cm_i32 rel_y = click_y - (vy + 24);
    if (rel_y < 0) return 0;
    cm_i32 row = rel_y / 22;
    r->selected_row = row;
    if (r->delegate) {
        cm_objc_msgSend(r->delegate, cm_sel_registerName("tableViewSelectionDidChange:"), (cm_usize)view_obj, 0, 0, 0);
    }
    return 1;
}

/* ==================== NSOpenPanel & NSSavePanel (Dynamic comdlg32.dll) ==================== */

typedef struct panel_data {
    int  is_save;
    char title[128];
    char path[512];
} panel_data_t;

typedef BOOL (WINAPI *pfn_GetOpenSaveFileNameA)(void *);

static cm_id imp_panel_open(cm_id s, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)s; (void)c; (void)a0; (void)a1; (void)a2; (void)a3;
    cm_id p = cm_objc_allocInstance("NSOpenPanel", sizeof(panel_data_t));
    panel_data_t *pd = (panel_data_t *)cm_objc_instancePayload(p);
    if (pd) { pd->is_save = 0; snprintf(pd->path, sizeof(pd->path), "/tmp/comac_open.txt"); }
    return p;
}
static cm_id imp_panel_save(cm_id s, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)s; (void)c; (void)a0; (void)a1; (void)a2; (void)a3;
    cm_id p = cm_objc_allocInstance("NSSavePanel", sizeof(panel_data_t));
    panel_data_t *pd = (panel_data_t *)cm_objc_instancePayload(p);
    if (pd) { pd->is_save = 1; snprintf(pd->path, sizeof(pd->path), "/tmp/comac_save.txt"); }
    return p;
}
static cm_id imp_panel_setTitle(cm_id self, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)c; (void)a1; (void)a2; (void)a3;
    panel_data_t *pd = (panel_data_t *)cm_objc_instancePayload(self);
    if (pd) snprintf(pd->title, sizeof(pd->title), "%s", cm_objc_stringUTF8((cm_id)a0));
    return NULL;
}
static cm_id imp_panel_setName(cm_id self, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)c; (void)a1; (void)a2; (void)a3;
    panel_data_t *pd = (panel_data_t *)cm_objc_instancePayload(self);
    if (pd) snprintf(pd->path, sizeof(pd->path), "/tmp/%s", cm_objc_stringUTF8((cm_id)a0));
    return NULL;
}
static cm_id imp_panel_runModal(cm_id self, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)c; (void)a0; (void)a1; (void)a2; (void)a3;
    panel_data_t *pd = (panel_data_t *)cm_objc_instancePayload(self);
    if (!pd) return (cm_id)0;
    if (cm_NSApp_IsHeadless()) return (cm_id)1; /* NSModalResponseOK */
    HMODULE hcomdlg = LoadLibraryA("comdlg32.dll");
    if (!hcomdlg) return (cm_id)1;
    pfn_GetOpenSaveFileNameA fn = (pfn_GetOpenSaveFileNameA)(void *)GetProcAddress(
        hcomdlg, pd->is_save ? "GetSaveFileNameA" : "GetOpenFileNameA");
    if (!fn) { FreeLibrary(hcomdlg); return (cm_id)1; }
    /* Minimal Win32 OPENFILENAMEA layout (zero header dependency!) */
    struct {
        DWORD lStructSize; HWND hwndOwner; HINSTANCE hInstance;
        const char *lpstrFilter; char *lpstrCustomFilter; DWORD nMaxCustFilter; DWORD nFilterIndex;
        char *lpstrFile; DWORD nMaxFile; char *lpstrFileTitle; DWORD nMaxFileTitle;
        const char *lpstrInitialDir; const char *lpstrTitle; DWORD Flags;
        WORD nFileOffset; WORD nFileExtension; const char *lpstrDefExt;
        LPARAM lCustData; void *lpfnHook; const char *lpTemplateName;
        void *pvReserved; DWORD dwReserved; DWORD FlagsEx;
    } ofn;
    memset(&ofn, 0, sizeof(ofn));
    char filebuf[MAX_PATH] = {0};
    ofn.lStructSize = (DWORD)sizeof(ofn);
    ofn.lpstrFilter = "All Files\0*.*\0";
    ofn.lpstrFile = filebuf;
    ofn.nMaxFile = sizeof(filebuf);
    ofn.lpstrTitle = pd->title[0] ? pd->title : (pd->is_save ? "Save File" : "Open File");
    BOOL ok = fn(&ofn);
    FreeLibrary(hcomdlg);
    if (ok && filebuf[0]) {
        snprintf(pd->path, sizeof(pd->path), "%s", filebuf);
        return (cm_id)1;
    }
    return (cm_id)0;
}
static cm_id imp_panel_filename(cm_id self, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)c; (void)a0; (void)a1; (void)a2; (void)a3;
    panel_data_t *pd = (panel_data_t *)cm_objc_instancePayload(self);
    return make_nsstr(pd ? pd->path : "");
}
static cm_id imp_panel_noop(cm_id s, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)s; (void)c; (void)a0; (void)a1; (void)a2; (void)a3;
    return NULL;
}

static cm_id imp_img_initData(cm_id self, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)c; (void)a1; (void)a2; (void)a3;
    ns_image_data_t *im = (ns_image_data_t *)cm_objc_instancePayload(self);
    cm_id nsdata = (cm_id)a0;
    if (!im || !nsdata) return NULL;
    const cm_u8 *bytes = (const cm_u8 *)cm_objc_msgSend(nsdata, cm_sel_registerName("bytes"), 0, 0, 0, 0);
    cm_usize len = (cm_usize)cm_objc_msgSend(nsdata, cm_sel_registerName("length"), 0, 0, 0, 0);
    cg_context_t *ctx = cm_decode_image_bytes(bytes, len);
    if (!ctx) return NULL;
    im->ctx = ctx; im->width = ctx->width; im->height = ctx->height;
    return self;
}

static cm_id imp_img_initFile(cm_id self, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)c; (void)a1; (void)a2; (void)a3;
    ns_image_data_t *im = (ns_image_data_t *)cm_objc_instancePayload(self);
    const char *path = cm_objc_stringUTF8((cm_id)a0);
    if (!im || !path || !path[0]) return NULL;
    void *fp = darwin_fopen(path, "rb");
    if (!fp) return NULL;
    darwin_fseek(fp, 0, 2);
    cm_i64 sz = darwin_ftell(fp);
    darwin_fseek(fp, 0, 0);
    if (sz <= 0 || sz > 32 * 1024 * 1024) { darwin_fclose(fp); return NULL; }
    cm_u8 *buf = (cm_u8 *)malloc((cm_usize)sz);
    if (!buf) { darwin_fclose(fp); return NULL; }
    cm_usize got = darwin_fread(buf, 1, (cm_usize)sz, fp);
    darwin_fclose(fp);
    cg_context_t *ctx = cm_decode_image_bytes(buf, got);
    free(buf);
    if (!ctx) return NULL;
    im->ctx = ctx; im->width = ctx->width; im->height = ctx->height;
    return self;
}

typedef struct pstyle_data {
    double min_line_h;
    double max_line_h;
    cm_isize alignment;
} pstyle_data_t;

static cm_id imp_pstyle_default(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)self; (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    return cm_objc_allocInstance("NSParagraphStyle", sizeof(pstyle_data_t));
}
static cm_id imp_pstyle_copy(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    cm_id o = cm_objc_allocInstance("NSMutableParagraphStyle", sizeof(pstyle_data_t));
    pstyle_data_t *src = (pstyle_data_t *)cm_objc_instancePayload(self);
    pstyle_data_t *dst = (pstyle_data_t *)cm_objc_instancePayload(o);
    if (src && dst) *dst = *src;
    return o;
}
static cm_id imp_pstyle_setAlign(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a1; (void)a2; (void)a3;
    pstyle_data_t *ps = (pstyle_data_t *)cm_objc_instancePayload(self);
    if (ps) ps->alignment = (cm_isize)a0;
    return NULL;
}
static cm_id imp_pstyle_setMinLH(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    pstyle_data_t *ps = (pstyle_data_t *)cm_objc_instancePayload(self);
    if (ps) ps->min_line_h = cm_objc_get_fp_arg(0);
    return NULL;
}
static cm_id imp_pstyle_setMaxLH(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    pstyle_data_t *ps = (pstyle_data_t *)cm_objc_instancePayload(self);
    if (ps) ps->max_line_h = cm_objc_get_fp_arg(0);
    return NULL;
}

static cm_id imp_nsstr_drawInRect(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a1; (void)a2; (void)a3;
    gfx_state_t *s = gfx_cur();
    if (!s || !s->cg) return NULL;
    const char *text = cm_objc_stringUTF8(self);
    if (!text || !text[0]) return NULL;
    const double *rect = (const double *)cm_objc_get_stack_args();
    double rx = rect ? rect[0] : 0.0;
    double ry = rect ? rect[1] : 0.0;
    double rw = rect ? rect[2] : 0.0;
    cm_u32 col = 0xFF222222u;
    int px_sz = 12;
    double line_h = 0.0;
    cm_isize align = 0;
    if (a0) {
        cm_id fg = cm_objc_msgSend((cm_id)a0, cm_sel_registerName("objectForKey:"),
                                   (cm_usize)make_nsstr("NSColor"), 0, 0, 0);
        if (!fg) fg = cm_objc_msgSend((cm_id)a0, cm_sel_registerName("objectForKey:"),
                                      (cm_usize)make_nsstr("NSForegroundColorAttributeName"), 0, 0, 0);
        if (fg) {
            const cm_u32 *cp = (const cm_u32 *)cm_objc_instancePayload(fg);
            if (cp && *cp) col = *cp;
        }
        cm_id fnt = cm_objc_msgSend((cm_id)a0, cm_sel_registerName("objectForKey:"),
                                    (cm_usize)make_nsstr("NSFont"), 0, 0, 0);
        if (!fnt) fnt = cm_objc_msgSend((cm_id)a0, cm_sel_registerName("objectForKey:"),
                                        (cm_usize)make_nsstr("NSFontAttributeName"), 0, 0, 0);
        if (fnt) {
            const double *fp = (const double *)cm_objc_instancePayload(fnt);
            if (fp && *fp >= 6.0 && *fp <= 72.0) px_sz = (int)(*fp);
        }
        cm_id pso = cm_objc_msgSend((cm_id)a0, cm_sel_registerName("objectForKey:"),
                                    (cm_usize)make_nsstr("NSParagraphStyle"), 0, 0, 0);
        if (!pso) pso = cm_objc_msgSend((cm_id)a0, cm_sel_registerName("objectForKey:"),
                                        (cm_usize)make_nsstr("NSParagraphStyleAttributeName"), 0, 0, 0);
        if (pso) {
            const pstyle_data_t *ps = (const pstyle_data_t *)cm_objc_instancePayload(pso);
            if (ps) {
                if (ps->min_line_h >= 6.0 && ps->min_line_h <= 96.0) line_h = ps->min_line_h;
                else if (ps->max_line_h >= 6.0 && ps->max_line_h <= 96.0) line_h = ps->max_line_h;
                align = ps->alignment;
            }
        }
    }
    if (line_h < 6.0) line_h = (double)px_sz * 1.45;
    const char *p = text;
    int line_idx = 0;
    while (*p && line_idx < 256) {
        const char *nl = strchr(p, '\n');
        cm_usize len = nl ? (cm_usize)(nl - p) : strlen(p);
        char line[256];
        if (len >= sizeof(line)) len = sizeof(line) - 1;
        memcpy(line, p, len);
        line[len] = '\0';
        if (len > 0) {
            cm_i32 dx = s->ox + (cm_i32)rx + 4;
            if (align == 1 && rw > 12.0) {
                cm_i32 tw = (cm_i32)((double)len * (double)px_sz * 0.60);
                dx = s->ox + (cm_i32)(rx + rw) - tw - 6;
                if (dx < s->ox + (cm_i32)rx + 2) dx = s->ox + (cm_i32)rx + 2;
            }
            cm_i32 dy = s->flipped
                ? (s->oy + (cm_i32)(ry + (double)line_idx * line_h + (line_h - (double)px_sz) * 0.45))
                : (s->oy + (s->vh - (cm_i32)ry) - (cm_i32)((double)(line_idx + 1) * line_h));
            if (!cm_CGContextDrawTextTrueType(s->cg, dx, dy, line, col, "Consolas", px_sz, 0)) {
                cm_CGContextDrawText(s->cg, dx, dy, line, col);
            }
        }
        line_idx++;
        if (!nl) break;
        p = nl + 1;
    }
    return NULL;
}

static cm_id imp_nsstr_drawAtPoint(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a1; (void)a2; (void)a3;
    gfx_state_t *s = gfx_cur();
    if (!s || !s->cg) return NULL;
    const char *text = cm_objc_stringUTF8(self);
    if (!text || !text[0]) return NULL;
    double px = cm_objc_get_fp_arg(0);
    double py = cm_objc_get_fp_arg(1);
    cm_u32 col = 0xFF222222u;
    int px_sz = 12;
    if (a0) {
        cm_id fg = cm_objc_msgSend((cm_id)a0, cm_sel_registerName("objectForKey:"),
                                   (cm_usize)make_nsstr("NSColor"), 0, 0, 0);
        if (fg) {
            const cm_u32 *cp = (const cm_u32 *)cm_objc_instancePayload(fg);
            if (cp && *cp) col = *cp;
        }
    }
    cm_i32 dx = s->ox + (cm_i32)px;
    cm_i32 dy = s->flipped ? (s->oy + (cm_i32)py) : (s->oy + s->vh - (cm_i32)py - px_sz);
    if (!cm_CGContextDrawTextTrueType(s->cg, dx, dy, text, col, "Consolas", px_sz, 0)) {
        cm_CGContextDrawText(s->cg, dx, dy, text, col);
    }
    return NULL;
}

void appkit_drawing_register_objc_classes(void) {
    g_gfx_depth = 0;
    g_gfx_ctx_obj = NULL;
    g_ext_view_count = 0;

    cm_objc_registerClass("NSParagraphStyle");
    cm_objc_registerSubclass("NSMutableParagraphStyle", "NSParagraphStyle");

    cm_objc_registerMethod("NSGraphicsContext", "currentContext", imp_gc_current);
    cm_objc_registerMethod("NSGraphicsContext", "CGContext", imp_gc_cgctx);
    cm_objc_registerMethod("NSGraphicsContext", "graphicsPort", imp_gc_cgctx);

    cm_objc_registerMethod("NSBezierPath", "bezierPath", imp_bp_new);
    cm_objc_registerMethod("NSBezierPath", "bezierPathWithRect:", imp_bp_withRect);
    cm_objc_registerMethod("NSBezierPath", "bezierPathWithRoundedRect:xRadius:yRadius:", imp_bp_withRounded);
    cm_objc_registerMethod("NSBezierPath", "bezierPathWithOvalInRect:", imp_bp_withOval);
    cm_objc_registerMethod("NSBezierPath", "fillRect:", imp_bp_classFillRect);
    cm_objc_registerMethod("NSBezierPath", "strokeRect:", imp_bp_classStrokeRect);
    cm_objc_registerMethod("NSBezierPath", "moveToPoint:", imp_bp_moveOrLine);
    cm_objc_registerMethod("NSBezierPath", "lineToPoint:", imp_bp_moveOrLine);
    cm_objc_registerMethod("NSBezierPath", "closePath", imp_bp_close);
    cm_objc_registerMethod("NSBezierPath", "setLineWidth:", imp_bp_setLineWidth);
    cm_objc_registerMethod("NSBezierPath", "fill", imp_bp_fill);
    cm_objc_registerMethod("NSBezierPath", "stroke", imp_bp_stroke);

    cm_objc_registerMethod("NSImage", "initWithSize:", imp_img_initSize);
    cm_objc_registerMethod("NSImage", "initWithData:", imp_img_initData);
    cm_objc_registerMethod("NSImage", "initWithContentsOfFile:", imp_img_initFile);
    cm_objc_registerMethod("NSImage", "lockFocus", imp_img_lockFocus);
    cm_objc_registerMethod("NSImage", "unlockFocus", imp_img_unlockFocus);
    cm_objc_registerMethod("NSImage", "drawInRect:", imp_img_drawInRect);

    cm_objc_registerMethod("NSImageView", "setImage:", imp_imgv_setImage);
    cm_objc_registerMethod("NSImageView", "image", imp_imgv_image);

    cm_objc_registerMethod("NSScrollView", "setDocumentView:", imp_sv_setDocView);
    cm_objc_registerMethod("NSScrollView", "documentView", imp_sv_docView);
    cm_objc_registerMethod("NSScrollView", "setHasVerticalScroller:", imp_panel_noop);
    cm_objc_registerMethod("NSScrollView", "setHasHorizontalScroller:", imp_panel_noop);
    cm_objc_registerMethod("NSScrollView", "setDrawsBackground:", imp_panel_noop);

    cm_objc_registerMethod("NSTableColumn", "initWithIdentifier:", imp_tcol_init);
    cm_objc_registerMethod("NSTableColumn", "identifier", imp_tcol_ident);
    cm_objc_registerMethod("NSTableColumn", "setTitle:", imp_tcol_setTitle);
    cm_objc_registerMethod("NSTableColumn", "setWidth:", imp_tcol_setWidth);

    cm_objc_registerMethod("NSTableView", "addTableColumn:", imp_tv_addCol);
    cm_objc_registerMethod("NSTableView", "setDataSource:", imp_tv_setDS);
    cm_objc_registerMethod("NSTableView", "setDelegate:", imp_tv_setDel);
    cm_objc_registerMethod("NSTableView", "reloadData", imp_panel_noop);
    cm_objc_registerMethod("NSTableView", "selectedRow", imp_tv_selRow);

    cm_objc_registerMethod("NSOpenPanel", "openPanel", imp_panel_open);
    cm_objc_registerMethod("NSOpenPanel", "setTitle:", imp_panel_setTitle);
    cm_objc_registerMethod("NSOpenPanel", "setCanChooseFiles:", imp_panel_noop);
    cm_objc_registerMethod("NSOpenPanel", "setCanChooseDirectories:", imp_panel_noop);
    cm_objc_registerMethod("NSOpenPanel", "setAllowsMultipleSelection:", imp_panel_noop);
    cm_objc_registerMethod("NSOpenPanel", "runModal", imp_panel_runModal);
    cm_objc_registerMethod("NSOpenPanel", "filename", imp_panel_filename);
    cm_objc_registerMethod("NSOpenPanel", "URL", imp_panel_filename);

    cm_objc_registerMethod("NSSavePanel", "savePanel", imp_panel_save);
    cm_objc_registerMethod("NSSavePanel", "setTitle:", imp_panel_setTitle);
    cm_objc_registerMethod("NSSavePanel", "setNameFieldStringValue:", imp_panel_setName);
    cm_objc_registerMethod("NSSavePanel", "runModal", imp_panel_runModal);
    cm_objc_registerMethod("NSSavePanel", "filename", imp_panel_filename);
    cm_objc_registerMethod("NSSavePanel", "URL", imp_panel_filename);

    cm_objc_registerMethod("NSString", "drawInRect:withAttributes:", imp_nsstr_drawInRect);
    cm_objc_registerMethod("NSString", "drawWithRect:options:attributes:", imp_nsstr_drawInRect);
    cm_objc_registerMethod("NSString", "drawAtPoint:withAttributes:", imp_nsstr_drawAtPoint);
    cm_objc_registerMethod("NSParagraphStyle", "defaultParagraphStyle", imp_pstyle_default);
    cm_objc_registerMethod("NSParagraphStyle", "mutableCopy", imp_pstyle_copy);
    cm_objc_registerMethod("NSParagraphStyle", "mutableCopyWithZone:", imp_pstyle_copy);
    cm_objc_registerMethod("NSParagraphStyle", "copy", imp_pstyle_copy);
    cm_objc_registerMethod("NSParagraphStyle", "copyWithZone:", imp_pstyle_copy);
    cm_objc_registerMethod("NSParagraphStyle", "setAlignment:", imp_pstyle_setAlign);
    cm_objc_registerMethod("NSParagraphStyle", "setMinimumLineHeight:", imp_pstyle_setMinLH);
    cm_objc_registerMethod("NSParagraphStyle", "setMaximumLineHeight:", imp_pstyle_setMaxLH);
    cm_objc_registerMethod("NSParagraphStyle", "setLineBreakMode:", imp_panel_noop);
    cm_objc_registerMethod("NSMutableParagraphStyle", "setAlignment:", imp_pstyle_setAlign);
    cm_objc_registerMethod("NSMutableParagraphStyle", "setMinimumLineHeight:", imp_pstyle_setMinLH);
    cm_objc_registerMethod("NSMutableParagraphStyle", "setMaximumLineHeight:", imp_pstyle_setMaxLH);
    cm_objc_registerMethod("NSMutableParagraphStyle", "setLineBreakMode:", imp_panel_noop);
}

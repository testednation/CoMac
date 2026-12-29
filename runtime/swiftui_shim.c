/*
 * Clean-Room SwiftUI, Combine & Swift Foundation Runtime Shim (v0.7.0)
 *
 * Provides:
 *   - Declarative SwiftUI layout engine & NSHostingView / NSHostingController
 *     (VStack, HStack, Text, Button, Badge, ProgressView, Divider, Card)
 *     rendered with UTF-16 anti-aliased TrueType & live button hit-testing
 *   - Combine reactive subjects (CombineSubject / AnyCancellable / ObservableObject)
 *   - 110+ explicit SwiftUI, Combine, and Swift Foundation mangled ABI symbols
 *     matching real macOS 13-15 Swift/SwiftUI binaries
 */

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include "darwin_runtime.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ==================== 1. Declarative SwiftUI Node Tree & NSHostingView ==================== */

typedef enum sui_kind {
    SUI_VSTACK = 1,
    SUI_HSTACK = 2,
    SUI_TEXT   = 3,
    SUI_BUTTON = 4,
    SUI_BADGE  = 5,
    SUI_PROGRESS = 6,
    SUI_DIVIDER = 7,
    SUI_CARD   = 8
} sui_kind_t;

#define SUI_MAX_CHILDREN 16

typedef struct sui_node {
    sui_kind_t       kind;
    char             text[192];
    int              font_size;
    int              bold;
    cm_u32           color_argb;
    cm_u32           bg_argb;
    double           value;       /* progress 0.0..1.0 */
    cm_id            target;
    cm_SEL           action;
    cm_i32           hit_x, hit_y, hit_w, hit_h; /* updated on render for live click hit-test */
    struct sui_node *children[SUI_MAX_CHILDREN];
    cm_u32           child_count;
} sui_node_t;

static sui_node_t *sui_alloc_node(sui_kind_t k) {
    sui_node_t *n = (sui_node_t *)calloc(1, sizeof(sui_node_t));
    if (n) {
        n->kind = k;
        n->font_size = 13;
        n->color_argb = 0xFFEAF0F8u;
        n->bg_argb = 0xFF1F2634u;
    }
    return n;
}

static void sui_add_child(sui_node_t *parent, sui_node_t *child) {
    if (!parent || !child || parent->child_count >= SUI_MAX_CHILDREN) return;
    parent->children[parent->child_count++] = child;
}

static void sui_fill_rounded(cg_context_t *cg, cm_i32 x, cm_i32 y, cm_i32 w, cm_i32 h, cm_u32 argb) {
    if (!cg || w <= 2 || h <= 2) return;
    cm_CGContextSetRGBFillColor(cg, (argb >> 16) & 0xFFu, (argb >> 8) & 0xFFu, argb & 0xFFu, (argb >> 24) & 0xFFu);
    cm_CGContextFillRect(cg, x + 2, y, (cm_u32)(w - 4), (cm_u32)h);
    cm_CGContextFillRect(cg, x, y + 2, (cm_u32)w, (cm_u32)(h - 4));
    cm_CGContextFillRect(cg, x + 1, y + 1, (cm_u32)(w - 2), (cm_u32)(h - 2));
}

static cm_i32 sui_measure_height(const sui_node_t *n) {
    if (!n) return 0;
    switch (n->kind) {
        case SUI_TEXT:     return n->font_size + 10;
        case SUI_BUTTON:   return 30;
        case SUI_BADGE:    return 24;
        case SUI_PROGRESS: return 16;
        case SUI_DIVIDER:  return 8;
        case SUI_HSTACK: {
            cm_i32 mx = 24;
            for (cm_u32 i = 0; i < n->child_count; ++i) {
                cm_i32 ch = sui_measure_height(n->children[i]);
                if (ch > mx) mx = ch;
            }
            return mx + 6;
        }
        case SUI_CARD:
        case SUI_VSTACK: {
            cm_i32 sum = (n->kind == SUI_CARD) ? 16 : 4;
            for (cm_u32 i = 0; i < n->child_count; ++i) {
                sum += sui_measure_height(n->children[i]) + 4;
            }
            return sum;
        }
    }
    return 24;
}

static void sui_render_node(cg_context_t *cg, sui_node_t *n, cm_i32 x, cm_i32 y, cm_i32 w, cm_i32 h) {
    if (!cg || !n || w <= 0 || h <= 0) return;
    n->hit_x = x; n->hit_y = y; n->hit_w = w; n->hit_h = h;

    switch (n->kind) {
        case SUI_CARD: {
            sui_fill_rounded(cg, x, y, w, h, n->bg_argb);
            cm_CGContextSetRGBStrokeColor(cg, 0x36, 0x42, 0x58, 0xFF);
            cm_CGContextStrokeRect(cg, x + 1, y + 1, (cm_u32)(w - 2), (cm_u32)(h - 2));
            cm_i32 cy = y + 8;
            for (cm_u32 i = 0; i < n->child_count; ++i) {
                cm_i32 ch = sui_measure_height(n->children[i]);
                sui_render_node(cg, n->children[i], x + 10, cy, w - 20, ch);
                cy += ch + 4;
            }
            break;
        }
        case SUI_VSTACK: {
            cm_i32 cy = y + 2;
            for (cm_u32 i = 0; i < n->child_count; ++i) {
                cm_i32 ch = sui_measure_height(n->children[i]);
                sui_render_node(cg, n->children[i], x, cy, w, ch);
                cy += ch + 4;
            }
            break;
        }
        case SUI_HSTACK: {
            if (n->child_count == 0) break;
            cm_i32 gap = 8;
            cm_i32 cw = (w - gap * (cm_i32)(n->child_count - 1)) / (cm_i32)n->child_count;
            if (cw < 20) cw = 20;
            cm_i32 cx = x;
            for (cm_u32 i = 0; i < n->child_count; ++i) {
                sui_render_node(cg, n->children[i], cx, y + 2, cw, h - 4);
                cx += cw + gap;
            }
            break;
        }
        case SUI_TEXT: {
            cm_CGContextDrawTextTrueType(cg, x + 2, y + 3, n->text, n->color_argb,
                                         "Segoe UI", n->font_size, n->bold);
            break;
        }
        case SUI_BADGE: {
            sui_fill_rounded(cg, x, y, w, h, n->bg_argb);
            cm_CGContextDrawTextTrueType(cg, x + 8, y + 4, n->text, n->color_argb,
                                         "Segoe UI", 12, 1);
            break;
        }
        case SUI_BUTTON: {
            sui_fill_rounded(cg, x, y, w, h, n->bg_argb ? n->bg_argb : 0xFF2B6CF0u);
            cm_i32 tw = cm_CGContextMeasureTextTrueType(n->text, 12, 1);
            cm_i32 tx = x + ((w > tw) ? (w - tw) / 2 : 6);
            cm_CGContextDrawTextTrueType(cg, tx, y + 7, n->text, 0xFFFFFFFFu, "Segoe UI", 12, 1);
            break;
        }
        case SUI_PROGRESS: {
            cm_i32 py = y + 4;
            sui_fill_rounded(cg, x, py, w, 8, 0xFF232B3Cu);
            double v = n->value;
            if (v < 0.0) v = 0.0;
            if (v > 1.0) v = 1.0;
            cm_i32 fw = (cm_i32)((double)w * v);
            if (fw >= 4) sui_fill_rounded(cg, x, py, fw, 8, n->color_argb ? n->color_argb : 0xFF34C759u);
            break;
        }
        case SUI_DIVIDER: {
            cm_CGContextSetRGBFillColor(cg, 0x34, 0x3E, 0x52, 0xFF);
            cm_CGContextFillRect(cg, x, y + 3, (cm_u32)w, 1);
            break;
        }
    }
}

static int sui_hit_test_node(sui_node_t *n, cm_i32 px, cm_i32 py) {
    if (!n) return 0;
    if (n->kind == SUI_BUTTON &&
        px >= n->hit_x && px < n->hit_x + n->hit_w &&
        py >= n->hit_y && py < n->hit_y + n->hit_h) {
        if (n->target && n->action) {
            cm_objc_msgSend(n->target, n->action, (cm_usize)n, 0, 0, 0);
            return 1;
        }
    }
    for (cm_u32 i = 0; i < n->child_count; ++i) {
        if (sui_hit_test_node(n->children[i], px, py)) return 1;
    }
    return 0;
}

typedef struct hosting_view_rec {
    cm_id       view;
    sui_node_t *root;
} hosting_view_rec_t;

static hosting_view_rec_t g_hosting_views[16];
static cm_u32             g_hosting_count = 0;

static hosting_view_rec_t *hosting_get(cm_id v, int create) {
    for (cm_u32 i = 0; i < g_hosting_count; ++i) {
        if (g_hosting_views[i].view == v) return &g_hosting_views[i];
    }
    if (!create || g_hosting_count >= 16) return NULL;
    hosting_view_rec_t *r = &g_hosting_views[g_hosting_count++];
    r->view = v;
    r->root = NULL;
    return r;
}

int appkit_render_swiftui_view(cg_context_t *cg, cm_id view_obj,
                               cm_i32 vx, cm_i32 vy, cm_i32 vw, cm_i32 vh) {
    if (!cg || !view_obj || vw <= 0 || vh <= 0) return 0;
    if (!cm_objc_isKindOfClassName(view_obj, "NSHostingView")) return 0;
    hosting_view_rec_t *r = hosting_get(view_obj, 0);
    cm_CGContextSetRGBFillColor(cg, 0x15, 0x1A, 0x24, 0xFF);
    cm_CGContextFillRect(cg, vx, vy, (cm_u32)vw, (cm_u32)vh);
    if (r && r->root) {
        sui_render_node(cg, r->root, vx + 8, vy + 8, vw - 16, vh - 16);
    } else {
        cm_CGContextDrawTextTrueType(cg, vx + 12, vy + 12, "SwiftUI NSHostingView", 0xFF98A6BEu, "Segoe UI", 12, 0);
    }
    cm_CGContextSetRGBStrokeColor(cg, 0x32, 0x3D, 0x52, 0xFF);
    cm_CGContextStrokeRect(cg, vx, vy, (cm_u32)vw, (cm_u32)vh);
    return 1;
}

int appkit_hit_test_swiftui_view(cm_id view_obj, cm_i32 click_x, cm_i32 click_y) {
    if (!view_obj || !cm_objc_isKindOfClassName(view_obj, "NSHostingView")) return 0;
    hosting_view_rec_t *r = hosting_get(view_obj, 0);
    if (!r || !r->root) return 0;
    return sui_hit_test_node(r->root, click_x, click_y);
}

/* ObjC SUIView & NSHostingView / NSHostingController IMPs */
typedef struct sui_obj_payload {
    sui_node_t *node;
} sui_obj_payload_t;

static cm_id wrap_sui_node(sui_node_t *n) {
    cm_id o = cm_objc_allocInstance("SUIView", sizeof(sui_obj_payload_t));
    sui_obj_payload_t *p = (sui_obj_payload_t *)cm_objc_instancePayload(o);
    if (p) p->node = n;
    return o;
}

static sui_node_t *unwrap_sui_node(cm_id o) {
    if (!o) return NULL;
    sui_obj_payload_t *p = (sui_obj_payload_t *)cm_objc_instancePayload(o);
    return p ? p->node : NULL;
}

static cm_id imp_sui_vstack(cm_id s, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)s; (void)c; (void)a0; (void)a1; (void)a2; (void)a3;
    return wrap_sui_node(sui_alloc_node(SUI_VSTACK));
}
static cm_id imp_sui_hstack(cm_id s, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)s; (void)c; (void)a0; (void)a1; (void)a2; (void)a3;
    return wrap_sui_node(sui_alloc_node(SUI_HSTACK));
}
static cm_id imp_sui_card(cm_id s, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)s; (void)c; (void)a1; (void)a2; (void)a3;
    sui_node_t *n = sui_alloc_node(SUI_CARD);
    if (n && a0) n->bg_argb = (cm_u32)a0;
    return wrap_sui_node(n);
}
static cm_id imp_sui_text(cm_id s, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)s; (void)c; (void)a3;
    sui_node_t *n = sui_alloc_node(SUI_TEXT);
    if (n) {
        const char *cs = cm_objc_stringUTF8((cm_id)a0);
        snprintf(n->text, sizeof(n->text), "%s", cs ? cs : "");
        if (a1 > 0 && a1 <= 48) n->font_size = (int)a1;
        n->bold = (a2 != 0);
    }
    return wrap_sui_node(n);
}
static cm_id imp_sui_badge(cm_id s, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)s; (void)c; (void)a2; (void)a3;
    sui_node_t *n = sui_alloc_node(SUI_BADGE);
    if (n) {
        const char *cs = cm_objc_stringUTF8((cm_id)a0);
        snprintf(n->text, sizeof(n->text), "%s", cs ? cs : "");
        n->bg_argb = a1 ? (cm_u32)a1 : 0xFF1F5E3Bu;
        n->color_argb = 0xFFFFFFFFu;
    }
    return wrap_sui_node(n);
}
static cm_id imp_sui_button(cm_id s, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)s; (void)c; (void)a3;
    sui_node_t *n = sui_alloc_node(SUI_BUTTON);
    if (n) {
        const char *cs = cm_objc_stringUTF8((cm_id)a0);
        snprintf(n->text, sizeof(n->text), "%s", cs ? cs : "Button");
        n->target = (cm_id)a1;
        n->action = (cm_SEL)a2;
        n->bg_argb = 0xFF2B6CF0u;
    }
    return wrap_sui_node(n);
}
static cm_id imp_sui_progress(cm_id s, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)s; (void)c; (void)a1; (void)a2; (void)a3;
    sui_node_t *n = sui_alloc_node(SUI_PROGRESS);
    if (n) { n->value = (double)a0 / 100.0; n->color_argb = 0xFF34C759u; }
    return wrap_sui_node(n);
}
static cm_id imp_sui_divider(cm_id s, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)s; (void)c; (void)a0; (void)a1; (void)a2; (void)a3;
    return wrap_sui_node(sui_alloc_node(SUI_DIVIDER));
}
static cm_id imp_sui_addChild(cm_id s, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)c; (void)a1; (void)a2; (void)a3;
    sui_add_child(unwrap_sui_node(s), unwrap_sui_node((cm_id)a0));
    return s;
}
static cm_id imp_sui_setText(cm_id s, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)c; (void)a1; (void)a2; (void)a3;
    sui_node_t *n = unwrap_sui_node(s);
    if (n) {
        const char *cs = cm_objc_stringUTF8((cm_id)a0);
        snprintf(n->text, sizeof(n->text), "%s", cs ? cs : "");
    }
    return NULL;
}
static cm_id imp_sui_setPercent(cm_id s, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)c; (void)a1; (void)a2; (void)a3;
    sui_node_t *n = unwrap_sui_node(s);
    if (n) n->value = (double)a0 / 100.0;
    return NULL;
}

static cm_id imp_hostv_setRoot(cm_id s, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)c; (void)a1; (void)a2; (void)a3;
    hosting_view_rec_t *r = hosting_get(s, 1);
    if (r) r->root = unwrap_sui_node((cm_id)a0);
    return NULL;
}
static cm_id imp_hostv_initRoot(cm_id s, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    imp_hostv_setRoot(s, c, a0, a1, a2, a3);
    return s;
}

/* ==================== 2. Combine Subject & AnyCancellable ==================== */

typedef struct combine_sub_data {
    cm_id  value;
    cm_id  observers[8];
    cm_SEL sels[8];
    cm_u32 count;
} combine_sub_data_t;

static cm_id imp_comb_alloc(cm_id s, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)s; (void)c; (void)a0; (void)a1; (void)a2; (void)a3;
    return cm_objc_allocInstance("CombineSubject", sizeof(combine_sub_data_t));
}
static cm_id imp_comb_sink(cm_id s, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)c; (void)a2; (void)a3;
    combine_sub_data_t *d = (combine_sub_data_t *)cm_objc_instancePayload(s);
    if (d && d->count < 8) {
        d->observers[d->count] = (cm_id)a0;
        d->sels[d->count] = (cm_SEL)a1;
        d->count++;
    }
    return cm_objc_allocInstance("AnyCancellable", 16);
}
static cm_id imp_comb_send(cm_id s, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)c; (void)a1; (void)a2; (void)a3;
    combine_sub_data_t *d = (combine_sub_data_t *)cm_objc_instancePayload(s);
    if (!d) return NULL;
    d->value = (cm_id)a0;
    for (cm_u32 i = 0; i < d->count; ++i) {
        if (d->observers[i] && d->sels[i]) {
            cm_objc_msgSend(d->observers[i], d->sels[i], a0, 0, 0, 0);
        }
    }
    return NULL;
}
static cm_id imp_comb_value(cm_id s, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)c; (void)a0; (void)a1; (void)a2; (void)a3;
    combine_sub_data_t *d = (combine_sub_data_t *)cm_objc_instancePayload(s);
    return d ? d->value : NULL;
}
static cm_id imp_comb_noop(cm_id s, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)s; (void)c; (void)a0; (void)a1; (void)a2; (void)a3;
    return NULL;
}

/* ==================== 3. Explicit SwiftUI / Combine / Swift Foundation Mangled Symbols ==================== */

typedef struct sui_meta_stub {
    void     *vwt;
    cm_usize  kind;
    const char *name;
    cm_usize  size;
} sui_meta_stub_t;

static sui_meta_stub_t g_sui_meta_generic = { NULL, 0x200, "SwiftUI.View", 16 };
static cm_usize        g_sui_proto_desc[16];
static cm_usize        g_sui_witness_tbl[16];

typedef struct sui_meta_resp { void *value; cm_usize state; } sui_meta_resp_t;
static sui_meta_resp_t sui_ma_generic(cm_usize req) {
    (void)req; sui_meta_resp_t r = { &g_sui_meta_generic, 0 }; return r;
}
static void *sui_fn_noop_ptr(void *a0, void *a1, void *a2, void *a3) {
    (void)a1; (void)a2; (void)a3; return a0;
}
static cm_usize sui_fn_zero(void *a0, void *a1) { (void)a0; (void)a1; return 0; }

typedef struct sui_export {
    const char *name;
    void       *ptr;
    int         is_data;
} sui_export_t;

static const sui_export_t g_swiftui_exports[] = {
    /* Swift Foundation ($s10Foundation...) */
    { "_$s10Foundation11JSONDecoderCMa",                                              (void *)sui_ma_generic, 0 },
    { "_$s10Foundation11JSONDecoderCACycfc",                                          (void *)sui_fn_noop_ptr, 0 },
    { "_$s10Foundation11JSONDecoderC6decode_4fromxxm_AA4DataVtKSeRzlFTj",             (void *)sui_fn_noop_ptr, 0 },
    { "_$s10Foundation11JSONEncoderCMa",                                              (void *)sui_ma_generic, 0 },
    { "_$s10Foundation11JSONEncoderCACycfc",                                          (void *)sui_fn_noop_ptr, 0 },
    { "_$s10Foundation11JSONEncoderC6encodeyAA4DataVxKSERzlFTj",                      (void *)sui_fn_noop_ptr, 0 },
    { "_$s10Foundation11JSONEncoderC16outputFormattingAC06OutputD0VvsTj",              (void *)sui_fn_zero, 0 },
    { "_$s10Foundation11JSONEncoderC16OutputFormattingVMa",                           (void *)sui_ma_generic, 0 },
    { "_$s10Foundation11JSONEncoderC16OutputFormattingVMn",                           (void *)&g_sui_meta_generic, 1 },
    { "_$s10Foundation11JSONEncoderC16OutputFormattingV10sortedKeysAEvgZ",            (void *)sui_fn_zero, 0 },
    { "_$s10Foundation11JSONEncoderC16OutputFormattingV13prettyPrintedAEvgZ",         (void *)sui_fn_zero, 0 },
    { "_$s10Foundation11JSONEncoderC16OutputFormattingVs10SetAlgebraAAMc",            (void *)g_sui_witness_tbl, 1 },
    { "_$s10Foundation12CharacterSetVMa",                                             (void *)sui_ma_generic, 0 },
    { "_$s10Foundation12CharacterSetV22whitespacesAndNewlinesACvgZ",                  (void *)sui_fn_zero, 0 },
    { "_$s10Foundation12NotificationV36_unconditionallyBridgeFromObjectiveCyACSo14NSNotificationCSgFZ", (void *)sui_fn_noop_ptr, 0 },
    { "_$s10Foundation12NotificationV6objectypSgvg",                                  (void *)sui_fn_zero, 0 },
    { "_$s10Foundation12NotificationV8userInfoSDys11AnyHashableVypGSgvg",             (void *)sui_fn_zero, 0 },
    { "_$s10Foundation12URLQueryItemVMa",                                             (void *)sui_ma_generic, 0 },
    { "_$s10Foundation12URLQueryItemV4nameSSvg",                                      (void *)sui_fn_zero, 0 },
    { "_$s10Foundation12URLQueryItemV5valueSSSgvg",                                   (void *)sui_fn_zero, 0 },
    { "_$s10Foundation13URLComponentsVMa",                                            (void *)sui_ma_generic, 0 },
    { "_$s10Foundation13URLComponentsVMn",                                            (void *)&g_sui_meta_generic, 1 },
    { "_$s10Foundation13URLComponentsV10queryItemsSayAA12URLQueryItemVGSgvg",         (void *)sui_fn_zero, 0 },
    { "_$s10Foundation13URLComponentsV3url23resolvingAgainstBaseURLACSgAA0G0Vh_SbtcfC",(void *)sui_fn_noop_ptr, 0 },
    { "_$s10Foundation13URLComponentsV4hostSSSgvg",                                   (void *)sui_fn_zero, 0 },
    { "_$s10Foundation13URLComponentsV4pathSSvg",                                     (void *)sui_fn_zero, 0 },
    { "_$s10Foundation13__DataStorageC6_bytesSvSgvg",                                 (void *)sui_fn_zero, 0 },
    { "_$s10Foundation13__DataStorageC7_lengthSivg",                                  (void *)sui_fn_zero, 0 },
    { "_$s10Foundation13__DataStorageC7_offsetSivg",                                  (void *)sui_fn_zero, 0 },
    { "_$s10Foundation17NSLocalizedString_9tableName6bundle5value7commentS2S_SSSgSo8NSBundleCS2StF", (void *)sui_fn_noop_ptr, 0 },
    { "_$s10Foundation21NSKeyValueObservationCMn",                                    (void *)&g_sui_meta_generic, 1 },
    { "_$s10Foundation22_convertNSErrorToErrorys0E0_pSo0C0CSgF",                      (void *)sui_fn_noop_ptr, 0 },
    { "_$s10Foundation24FloatingPointFormatStyleVMn",                                 (void *)&g_sui_meta_generic, 1 },
    { "_$s10Foundation24FloatingPointFormatStyleV6localeACyxGAA6LocaleV_tcfC",        (void *)sui_fn_noop_ptr, 0 },
    { "_$s10Foundation24FloatingPointFormatStyleVyxGAA09ParseabledE0AAMc",            (void *)g_sui_witness_tbl, 1 },
    { "_$s10Foundation24NSKeyValueObservedChangeVMn",                                 (void *)&g_sui_meta_generic, 1 },
    { "_$s10Foundation24NSKeyValueObservedChangeV03newC0xSgvg",                       (void *)sui_fn_zero, 0 },
    { "_$s10Foundation24NSKeyValueObservedChangeV03oldC0xSgvg",                       (void *)sui_fn_zero, 0 },
    { "_$s10Foundation27_KeyValueCodingAndObservingPAAE7observe_7options13changeHandlerAA05NSKeyC11ObservationCs0B4PathCyxqd__G_So0kcF7OptionsVyx_AA0kC14ObservedChangeVyqd__GtctlF", (void *)sui_fn_noop_ptr, 0 },
    /* Swift Foundation.URL / Data / Date / UUID / Locale (v0.8.0) */
    { "_$s10Foundation3URLV19_bridgeToObjectiveCSo5NSURLCyF",                          (void *)sui_fn_noop_ptr, 0 },
    { "_$s10Foundation3URLV22appendingPathComponent_11isDirectoryACSS_SbtF",          (void *)sui_fn_noop_ptr, 0 },
    { "_$s10Foundation3URLV22appendingPathComponentyACSSF",                           (void *)sui_fn_noop_ptr, 0 },
    { "_$s10Foundation3URLV24checkResourceIsReachableSbyKF",                          (void *)sui_fn_zero, 0 },
    { "_$s10Foundation3URLV36_unconditionallyBridgeFromObjectiveCyACSo5NSURLCSgFZ",    (void *)sui_fn_noop_ptr, 0 },
    { "_$s10Foundation3URLV4pathSSvg",                                                (void *)sui_fn_zero, 0 },
    { "_$s10Foundation3URLV6stringACSgSSh_tcfC",                                      (void *)sui_fn_noop_ptr, 0 },
    { "_$s10Foundation3URLVMn",                                                       (void *)&g_sui_meta_generic, 1 },
    { "_$s10Foundation3URLVs23CustomStringConvertibleAAMc",                           (void *)g_sui_witness_tbl, 1 },
    { "_$s10Foundation4DataV15_RepresentationO6append10contentsOfySW_tF",             (void *)sui_fn_zero, 0 },
    { "_$s10Foundation4DataV19_bridgeToObjectiveCSo6NSDataCyF",                       (void *)sui_fn_noop_ptr, 0 },
    { "_$s10Foundation4DataV36_unconditionallyBridgeFromObjectiveCyACSo6NSDataCSgFZ",  (void *)sui_fn_noop_ptr, 0 },
    { "_$s10Foundation4DataVMn",                                                      (void *)&g_sui_meta_generic, 1 },
    { "_$s10Foundation4DateV026timeIntervalSinceReferenceB0Sdvg",                     (void *)sui_fn_zero, 0 },
    { "_$s10Foundation4DateV026timeIntervalSinceReferenceB0SdvgZ",                    (void *)sui_fn_zero, 0 },
    { "_$s10Foundation4DateV13distantFutureACvgZ",                                    (void *)sui_fn_zero, 0 },
    { "_$s10Foundation4DateV19_bridgeToObjectiveCSo6NSDateCyF",                       (void *)sui_fn_noop_ptr, 0 },
    { "_$s10Foundation4DateV21timeIntervalSince1970ACSd_tcfC",                        (void *)sui_fn_noop_ptr, 0 },
    { "_$s10Foundation4DateV21timeIntervalSince1970Sdvg",                             (void *)sui_fn_zero, 0 },
    { "_$s10Foundation4DateV36_unconditionallyBridgeFromObjectiveCyACSo6NSDateCSgFZ",  (void *)sui_fn_noop_ptr, 0 },
    { "_$s10Foundation4DateVACycfC",                                                  (void *)sui_fn_noop_ptr, 0 },
    { "_$s10Foundation4DateVMn",                                                      (void *)&g_sui_meta_generic, 1 },
    { "_$s10Foundation4UUIDV2eeoiySbAC_ACtFZ",                                        (void *)sui_fn_zero, 0 },
    { "_$s10Foundation4UUIDVACycfC",                                                  (void *)sui_fn_noop_ptr, 0 },
    { "_$s10Foundation4UUIDVMa",                                                      (void *)sui_ma_generic, 0 },
    { "_$s10Foundation4UUIDVMn",                                                      (void *)&g_sui_meta_generic, 1 },
    { "_$s10Foundation4UUIDVSQAAMc",                                                  (void *)g_sui_witness_tbl, 1 },
    { "_$s10Foundation6LocaleV19autoupdatingCurrentACvgZ",                            (void *)sui_fn_zero, 0 },
    { "_$s10Foundation6LocaleV7currentACvgZ",                                        (void *)sui_fn_zero, 0 },
    { "_$s10Foundation6LocaleV8LanguageV18characterDirectionSo08NSLocalecE0Vvg",       (void *)sui_fn_zero, 0 },
    { "_$s10Foundation6LocaleV8LanguageVMa",                                          (void *)sui_ma_generic, 0 },
    { "_$s10Foundation6LocaleV8languageAC8LanguageVvg",                               (void *)sui_fn_zero, 0 },
    { "_$s10Foundation6LocaleVMa",                                                    (void *)sui_ma_generic, 0 },

    /* Combine ($s7Combine... + Foundation Combine publishers) */
    { "_$s7Combine10PublishersO9ReceiveOnVMn",                                        (void *)&g_sui_meta_generic, 1 },
    { "_$s7Combine10PublishersO9ReceiveOnVy_xq_GAA9PublisherAAMc",                    (void *)g_sui_witness_tbl, 1 },
    { "_$s7Combine14AnyCancellableCMa",                                               (void *)sui_ma_generic, 0 },
    { "_$s7Combine14AnyCancellableCMn",                                               (void *)&g_sui_meta_generic, 1 },
    { "_$s7Combine14AnyCancellableCSHAAMc",                                           (void *)g_sui_witness_tbl, 1 },
    { "_$s7Combine14AnyCancellableCSQAAMc",                                           (void *)g_sui_witness_tbl, 1 },
    { "_$s7Combine14AnyCancellableC5store2inyShyACGz_tF",                             (void *)sui_fn_zero, 0 },
    { "_$s7Combine16ObservableObjectMp",                                              (void *)g_sui_proto_desc, 1 },
    { "_$s7Combine16ObservableObjectP0C19WillChangePublisherAC_AA0F0Tn",              (void *)g_sui_proto_desc, 1 },
    { "_$s7Combine16ObservableObjectP16objectWillChange0ceF9PublisherQzvgTq",         (void *)sui_fn_noop_ptr, 0 },
    { "_$s7Combine16ObservableObjectPA2A0bC9PublisherC0c10WillChangeD0RtzrlE06objecteF0AEvg", (void *)sui_fn_noop_ptr, 0 },
    { "_$s7Combine25ObservableObjectPublisherCMn",                                    (void *)&g_sui_meta_generic, 1 },
    { "_$s7Combine25ObservableObjectPublisherCAA0D0AAWP",                              (void *)g_sui_witness_tbl, 1 },
    { "_$s7Combine9PublisherPAAE7receive2on7optionsAA10PublishersO9ReceiveOnVy_xqd__Gqd___16SchedulerOptionsQyd__SgtAA0I0Rd__lF", (void *)sui_fn_noop_ptr, 0 },
    { "_$s7Combine9PublisherPAAs5NeverO7FailureRtzrlE4sink12receiveValueAA14AnyCancellableCy6OutputQzc_tF", (void *)sui_fn_noop_ptr, 0 },
    { "_$sSo20NSNotificationCenterC10FoundationE9PublisherVMa",                         (void *)sui_ma_generic, 0 },
    { "_$sSo20NSNotificationCenterC10FoundationE9PublisherVMn",                         (void *)&g_sui_meta_generic, 1 },
    { "_$sSo20NSNotificationCenterC10FoundationE9PublisherV7CombineAdCMc",              (void *)g_sui_witness_tbl, 1 },
    { "_$sSo9NSRunLoopC10FoundationE16SchedulerOptionsVMa",                            (void *)sui_ma_generic, 0 },
    { "_$sSo9NSRunLoopC10FoundationE16SchedulerOptionsVMn",                            (void *)&g_sui_meta_generic, 1 },
    { "_$sSo9NSRunLoopC7Combine9Scheduler10FoundationMc",                             (void *)g_sui_witness_tbl, 1 },

    /* SwiftUI ($s7SwiftUI...) — Core Views, Layouts, Modifiers & Hosting */
    { "_$s7SwiftUI4ViewMp",                                                           (void *)g_sui_proto_desc, 1 },
    { "_$ss5NeverO7SwiftUI4ViewACMc",                                                 (void *)g_sui_witness_tbl, 1 },
    { "_$sSi7SwiftUI18_FormatSpecifiableAAMc",                                        (void *)g_sui_witness_tbl, 1 },
    { "_$s7SwiftUI13NSHostingViewCMn",                                                (void *)&g_sui_meta_generic, 1 },
    { "_$s7SwiftUI13_VStackLayoutVMn",                                                (void *)&g_sui_meta_generic, 1 },
    { "_$s7SwiftUI13_HStackLayoutVMn",                                                (void *)&g_sui_meta_generic, 1 },
    { "_$s7SwiftUI13_ZStackLayoutVMn",                                                (void *)&g_sui_meta_generic, 1 },
    { "_$s7SwiftUI10GridLayoutVMn",                                                   (void *)&g_sui_meta_generic, 1 },
    { "_$s7SwiftUI10ScrollViewVMn",                                                   (void *)&g_sui_meta_generic, 1 },
    { "_$s7SwiftUI10ScrollViewVyxGAA0D0AAMc",                                         (void *)g_sui_witness_tbl, 1 },
    { "_$s7SwiftUI10_ShapeViewVMn",                                                   (void *)&g_sui_meta_generic, 1 },
    { "_$s7SwiftUI11ColorSchemeOMa",                                                  (void *)sui_ma_generic, 0 },
    { "_$s7SwiftUI11ColorSchemeOMn",                                                  (void *)&g_sui_meta_generic, 1 },
    { "_$s7SwiftUI11ControlSizeOMa",                                                  (void *)sui_ma_generic, 0 },
    { "_$s7SwiftUI11ControlSizeOMn",                                                  (void *)&g_sui_meta_generic, 1 },
    { "_$s7SwiftUI11EnvironmentVMn",                                                  (void *)&g_sui_meta_generic, 1 },
    { "_$s7SwiftUI11EnvironmentV7ContentOMa",                                         (void *)sui_ma_generic, 0 },
    { "_$s7SwiftUI11EnvironmentV7ContentOMn",                                         (void *)&g_sui_meta_generic, 1 },
    { "_$s7SwiftUI11_ClipEffectVMn",                                                  (void *)&g_sui_meta_generic, 1 },
    { "_$s7SwiftUI11_ClipEffectVyxGAA12ViewModifierAAMc",                             (void *)g_sui_witness_tbl, 1 },
    { "_$s7SwiftUI12_FrameLayoutVMn",                                                 (void *)&g_sui_meta_generic, 1 },
    { "_$s7SwiftUI12_FrameLayoutVN",                                                  (void *)&g_sui_meta_generic, 1 },
    { "_$s7SwiftUI12_FrameLayoutVAA12ViewModifierAAMc",                               (void *)g_sui_witness_tbl, 1 },
    { "_$s7SwiftUI13TextAlignmentOMn",                                                (void *)&g_sui_meta_generic, 1 },
    { "_$s7SwiftUI13_ShadowEffectVMn",                                                (void *)&g_sui_meta_generic, 1 },
    { "_$s7SwiftUI13_StrokedShapeVMn",                                                (void *)&g_sui_meta_generic, 1 },
    { "_$s7SwiftUI13_VariadicViewO4TreeVMn",                                          (void *)&g_sui_meta_generic, 1 },
    { "_$s7SwiftUI14LinearGradientVMn",                                               (void *)&g_sui_meta_generic, 1 },
    { "_$s7SwiftUI14MoveTransitionVMa",                                               (void *)sui_ma_generic, 0 },
    { "_$s7SwiftUI14MoveTransitionVMn",                                               (void *)&g_sui_meta_generic, 1 },
    { "_$s7SwiftUI14MoveTransitionVAA0D0AAMc",                                        (void *)g_sui_witness_tbl, 1 },
    { "_$s7SwiftUI14ObservedObjectVMn",                                               (void *)&g_sui_meta_generic, 1 },
    { "_$s7SwiftUI14SubmitTriggersVMa",                                               (void *)sui_ma_generic, 0 },
    { "_$s7SwiftUI14_PaddingLayoutVMn",                                               (void *)&g_sui_meta_generic, 1 },
    { "_$s7SwiftUI14_PaddingLayoutVN",                                                (void *)&g_sui_meta_generic, 1 },
    { "_$s7SwiftUI14_PaddingLayoutVAA12ViewModifierAAMc",                             (void *)g_sui_witness_tbl, 1 },
    { "_$s7SwiftUI15MenuPickerStyleVMa",                                              (void *)sui_ma_generic, 0 },
    { "_$s7SwiftUI15MenuPickerStyleVMn",                                              (void *)&g_sui_meta_generic, 1 },
    { "_$s7SwiftUI15ModifiedContentVMa",                                              (void *)sui_ma_generic, 0 },
    { "_$s7SwiftUI15ModifiedContentVMn",                                              (void *)&g_sui_meta_generic, 1 },
    { "_$s7SwiftUI15ModifiedContentVyxq_GAA4ViewA2aERzAA0E8ModifierR_rlMc",           (void *)g_sui_witness_tbl, 1 },
    { "_$s7SwiftUI15StrokeShapeViewVMn",                                              (void *)&g_sui_meta_generic, 1 },
    { "_$s7SwiftUI15_RotationEffectVMn",                                              (void *)&g_sui_meta_generic, 1 },
    { "_$s7SwiftUI16GroupedFormStyleVMa",                                             (void *)sui_ma_generic, 0 },
    { "_$s7SwiftUI16GroupedFormStyleVMn",                                             (void *)&g_sui_meta_generic, 1 },
    { "_$s7SwiftUI16GroupedFormStyleVAA0dE0AAMc",                                     (void *)g_sui_witness_tbl, 1 },
    { "_$s7SwiftUI16PlainButtonStyleVMa",                                             (void *)sui_ma_generic, 0 },
    { "_$s7SwiftUI16PlainButtonStyleVMn",                                             (void *)&g_sui_meta_generic, 1 },
    { "_$s7SwiftUI16PlainButtonStyleVAA09PrimitivedE0AAMc",                           (void *)g_sui_witness_tbl, 1 },
    { "_$s7SwiftUI16RoundedRectangleVMa",                                             (void *)sui_ma_generic, 0 },
    { "_$s7SwiftUI16RoundedRectangleVMn",                                             (void *)&g_sui_meta_generic, 1 },
    { "_$s7SwiftUI16RoundedRectangleV6_InsetVMa",                                     (void *)sui_ma_generic, 0 },
    { "_$s7SwiftUI16RoundedRectangleV6_InsetVMn",                                     (void *)&g_sui_meta_generic, 1 },
    { "_$s7SwiftUI16SubscriptionViewVMn",                                             (void *)&g_sui_meta_generic, 1 },
    { "_$s7SwiftUI16SubscriptionViewVyxGAA0D0AAMc",                                   (void *)g_sui_witness_tbl, 1 },
    { "_$s7SwiftUI16TagValueTraitKeyVMa",                                             (void *)sui_ma_generic, 0 },
    { "_$s7SwiftUI16TagValueTraitKeyVMn",                                             (void *)&g_sui_meta_generic, 1 },
    { "_$s7SwiftUI16TagValueTraitKeyVyxGAA05_VieweF0AAMc",                            (void *)g_sui_witness_tbl, 1 },
    { "_$s7SwiftUI16_FixedSizeLayoutVMn",                                             (void *)&g_sui_meta_generic, 1 },
    { "_$s7SwiftUI16_FlexFrameLayoutVMn",                                            (void *)&g_sui_meta_generic, 1 },
    { "_$s7SwiftUI16_FlexFrameLayoutVN",                                             (void *)&g_sui_meta_generic, 1 },
    { "_$s7SwiftUI16_FlexFrameLayoutVAA12ViewModifierAAMc",                           (void *)g_sui_witness_tbl, 1 },
    { "_$s7SwiftUI16_OverlayModifierVMn",                                             (void *)&g_sui_meta_generic, 1 },
    { "_$s7SwiftUI16_OverlayModifierVyxGAA04ViewD0AAMc",                              (void *)g_sui_witness_tbl, 1 },
    { "_$s7SwiftUI17EnvironmentValuesVMa",                                            (void *)sui_ma_generic, 0 },
    { "_$s7SwiftUI17EnvironmentValuesVMn",                                            (void *)&g_sui_meta_generic, 1 },
    { "_$s7SwiftUI17OpacityTransitionVMa",                                            (void *)sui_ma_generic, 0 },
    { "_$s7SwiftUI17OpacityTransitionVAA0D0AAMc",                                     (void *)g_sui_witness_tbl, 1 },
};

void *swiftui_shim_resolve_symbol(const char *sym_name, int *out_is_data, const char **out_name) {
    if (!sym_name) return NULL;
    for (cm_usize i = 0; i < CM_ARRAY_LEN(g_swiftui_exports); ++i) {
        if (strcmp(g_swiftui_exports[i].name, sym_name) == 0) {
            if (out_is_data) *out_is_data = g_swiftui_exports[i].is_data;
            if (out_name) *out_name = g_swiftui_exports[i].name;
            return g_swiftui_exports[i].ptr;
        }
    }
    return NULL;
}

void swiftui_register_objc_classes(void) {
    g_hosting_count = 0;
    cm_objc_registerSubclass("NSHostingView", "NSView");
    cm_objc_registerSubclass("NSHostingController", "NSObject");
    cm_objc_registerSubclass("SUIView", "NSObject");
    cm_objc_registerSubclass("CombineSubject", "NSObject");
    cm_objc_registerSubclass("AnyCancellable", "NSObject");

    cm_objc_registerMethod("NSHostingView", "initWithRootView:", imp_hostv_initRoot);
    cm_objc_registerMethod("NSHostingView", "setRootView:", imp_hostv_setRoot);

    cm_objc_registerMethod("SUIView", "vstack", imp_sui_vstack);
    cm_objc_registerMethod("SUIView", "hstack", imp_sui_hstack);
    cm_objc_registerMethod("SUIView", "cardWithColor:", imp_sui_card);
    cm_objc_registerMethod("SUIView", "text:size:bold:", imp_sui_text);
    cm_objc_registerMethod("SUIView", "badge:color:", imp_sui_badge);
    cm_objc_registerMethod("SUIView", "button:target:action:", imp_sui_button);
    cm_objc_registerMethod("SUIView", "progressPercent:", imp_sui_progress);
    cm_objc_registerMethod("SUIView", "divider", imp_sui_divider);
    cm_objc_registerMethod("SUIView", "addChild:", imp_sui_addChild);
    cm_objc_registerMethod("SUIView", "setText:", imp_sui_setText);
    cm_objc_registerMethod("SUIView", "setPercent:", imp_sui_setPercent);

    cm_objc_registerMethod("CombineSubject", "alloc", imp_comb_alloc);
    cm_objc_registerMethod("CombineSubject", "sinkTarget:action:", imp_comb_sink);
    cm_objc_registerMethod("CombineSubject", "send:", imp_comb_send);
    cm_objc_registerMethod("CombineSubject", "value", imp_comb_value);
    cm_objc_registerMethod("AnyCancellable", "cancel", imp_comb_noop);
}

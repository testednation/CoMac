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

static void *sui_ma_generic(cm_usize req) {
    (void)req;
    return proapps_swift_default_metadata();
}
static void *sui_fn_noop_ptr(void *a0, void *a1, void *a2, void *a3) {
    (void)a1; (void)a2; (void)a3; return a0;
}
typedef struct sui_swift_dict_storage {
    void     *metadata;
    cm_u64    refcount;
    cm_isize  count;
    cm_isize  capacity;
    cm_u8     scale;
    cm_u8     reserved_scale;
    cm_u16    extra;
    cm_u32    age;
    cm_isize  seed;
    void     *raw_keys;
    void     *raw_values;
    cm_u64    bitmap[16];
} sui_swift_dict_storage_t;

static void *sui_swift_dict_alloc(cm_isize cap) {
    if (cap < 4) cap = 4;
    if (cap > 65536) cap = 65536;
    cm_u8 scale = 3;
    cm_usize buckets = 8;
    while (buckets < (cm_usize)cap * 2u && scale < 16) {
        scale++;
        buckets <<= 1;
    }
    cm_usize bmp_words = (buckets + 63u) / 64u;
    if (bmp_words < 16u) bmp_words = 16u;
    cm_usize total = sizeof(sui_swift_dict_storage_t) + bmp_words * sizeof(cm_u64);
    sui_swift_dict_storage_t *st = (sui_swift_dict_storage_t *)calloc(1, total);
    if (!st) return NULL;
    st->metadata   = proapps_swift_default_metadata();
    st->refcount   = 1u;
    st->count      = 0;
    st->capacity   = (cm_isize)(buckets - 1u);
    st->scale      = scale;
    st->seed       = 0x5A17C0DE;
    st->raw_keys   = calloc(buckets, 64u);
    st->raw_values = calloc(buckets, 64u);
    return st;
}
static void *sui_swift_dict_copy(void *orig) {
    return ((cm_usize)orig >= 0x10000u) ? orig : sui_swift_dict_alloc(8);
}
static void *sui_swift_dict_resize(void *orig, cm_isize cap, cm_usize move) {
    (void)orig; (void)move;
    return sui_swift_dict_alloc(cap);
}
static void *sui_swift_dict_convert(void *cocoa, cm_isize cap) {
    (void)cocoa;
    return sui_swift_dict_alloc(cap);
}
static void *sui_swift_array_alloc(cm_isize min_cap) {
    cm_usize cap = (min_cap > 4 && min_cap < 65536) ? (cm_usize)min_cap : 16u;
    cm_usize *buf = (cm_usize *)calloc(1, 32u + cap * 64u);
    if (!buf) return NULL;
    buf[0] = (cm_usize)proapps_swift_default_metadata();
    buf[1] = 1u;
    buf[2] = 0u;
    buf[3] = cap << 1;
    return buf;
}
static cm_usize sui_fn_zero(void *a0, void *a1) { (void)a0; (void)a1; return 0; }

static cm_usize sui_string_compare_with_smol_check(cm_u64 a0, cm_u64 a1, cm_u64 b0, cm_u64 b1, cm_usize expecting) {
    char sa[1024], sb[1024];
    swift_string_extract_cstr(a0, a1, sa, sizeof(sa));
    swift_string_extract_cstr(b0, b1, sb, sizeof(sb));
    int cmp = strcmp(sa, sb);
    if (expecting == 0) return (cmp == 0) ? 1u : 0u;
    if (expecting == 1) return (cmp < 0) ? 1u : 0u;
    return (cmp > 0) ? 1u : 0u;
}

static void sui_string_hash_into(cm_u64 *hasher, cm_u64 w0, cm_u64 w1) {
    if (!hasher || (cm_usize)hasher < 0x10000u) return;
    char s[1024];
    swift_string_extract_cstr(w0, w1, s, sizeof(s));
    cm_u64 h = (*hasher) ? *hasher : 1469598103934665603ULL;
    for (cm_usize i = 0; s[i]; ++i) {
        h ^= (cm_u8)s[i];
        h *= 1099511628211ULL;
    }
    *hasher = h;
}

static cm_isize sui_hasher_hash_u64(cm_isize seed, cm_u64 val) {
    cm_u64 h = ((cm_u64)seed ^ 1469598103934665603ULL) ^ val;
    h *= 1099511628211ULL;
    h ^= (h >> 33);
    return (cm_isize)h;
}

static cm_isize sui_hasher_hash_bytes(cm_isize seed, cm_u64 bytes, cm_isize count) {
    cm_u64 h = ((cm_u64)seed ^ 1469598103934665603ULL) ^ bytes ^ (cm_u64)count;
    h *= 1099511628211ULL;
    h ^= (h >> 33);
    return (cm_isize)h;
}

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
    /* v0.9.0 Extended SwiftUI, Observation, Dispatch, UTType, CFObject & Swift Stdlib Bridges */
    { "_$s11Observation0A9RegistrarV12withMutation2of7keyPath_q0_x_s03KeyG0Cyxq_Gq0_yKXEtKAA10ObservableRzr1_lF", (void *)sui_fn_noop_ptr, 0 },
    { "_$s11Observation0A9RegistrarV6access_7keyPathyx_s03KeyE0Cyxq_GtAA10ObservableRzr0_lF", (void *)sui_fn_noop_ptr, 0 },
    { "_$s11Observation0A9RegistrarV6didSet_7keyPathyx_s03KeyF0Cyxq_GtAA10ObservableRzr0_lF", (void *)sui_fn_noop_ptr, 0 },
    { "_$s11Observation0A9RegistrarV7willSet_7keyPathyx_s03KeyF0Cyxq_GtAA10ObservableRzr0_lF", (void *)sui_fn_noop_ptr, 0 },
    { "_$s11Observation0A9RegistrarVACycfC", (void *)sui_fn_noop_ptr, 0 },
    { "_$s11Observation0A9RegistrarVMa", (void *)sui_ma_generic, 0 },
    { "_$s11Observation0A9RegistrarVMn", (void *)&g_sui_meta_generic, 1 },
    { "_$s11Observation10ObservableMp", (void *)g_sui_proto_desc, 1 },
    { "_$s14CoreFoundation9_CFObjectMp", (void *)g_sui_proto_desc, 1 },
    { "_$s14CoreFoundation9_CFObjectPAAE2eeoiySbx_xtFZ", (void *)sui_fn_noop_ptr, 0 },
    { "_$s14CoreFoundation9_CFObjectPAAE4hash4intoys6HasherVz_tF", (void *)sui_fn_noop_ptr, 0 },
    { "_$s14CoreFoundation9_CFObjectPAAE9hashValueSivg", (void *)sui_fn_zero, 0 },
    { "_$s14CoreFoundation9_CFObjectPSHTb", (void *)g_sui_proto_desc, 1 },
    { "_$s22UniformTypeIdentifiers6UTTypeV4jsonACvgZ", (void *)sui_fn_zero, 0 },
    { "_$s22UniformTypeIdentifiers6UTTypeVMa", (void *)sui_ma_generic, 0 },
    { "_$s22UniformTypeIdentifiers6UTTypeVMn", (void *)&g_sui_meta_generic, 1 },
    { "_$s7SwiftUI10EdgeInsetsV4_allAC12CoreGraphics7CGFloatV_tcfC", (void *)sui_fn_noop_ptr, 0 },
    { "_$s7SwiftUI10ScrollViewV_15showsIndicators7contentACyxGAA4AxisO3SetV_SbxyXEtcfC", (void *)sui_fn_noop_ptr, 0 },
    { "_$s7SwiftUI10TransitionPAAE8combined4withQrqd___tAaBRd__lF", (void *)sui_fn_noop_ptr, 0 },
    { "_$s7SwiftUI10TransitionPAAE8combined4withQrqd___tAaBRd__lFQOMQ", (void *)g_sui_witness_tbl, 1 },
    { "_$s7SwiftUI11ColorSchemeO2eeoiySbAC_ACtFZ", (void *)sui_fn_noop_ptr, 0 },
    { "_$s7SwiftUI11ColorSchemeO4darkyA2CmFWC", (void *)sui_fn_noop_ptr, 0 },
    { "_$s7SwiftUI11ControlSizeO5largeyA2CmFWC", (void *)sui_fn_noop_ptr, 0 },
    { "_$s7SwiftUI11StrokeStyleV9lineWidth0E3Cap0E4Join10miterLimit4dash0K5PhaseAC12CoreGraphics7CGFloatV_So06CGLineG0VSo0pH0VALSayALGALtcfC", (void *)sui_fn_noop_ptr, 0 },
    { "_$s7SwiftUI12_FrameLayoutV5width6height9alignmentAC12CoreGraphics7CGFloatVSg_AjA9AlignmentVtcfC", (void *)sui_fn_noop_ptr, 0 },
    { "_$s7SwiftUI13AnyTransitionVyACxcAA0D0RzlufC", (void *)sui_fn_noop_ptr, 0 },
    { "_$s7SwiftUI13GeometryProxyV4sizeSo6CGSizeVvg", (void *)sui_fn_zero, 0 },
    { "_$s7SwiftUI13NSHostingViewC04rootD0ACyxGx_tcfc", (void *)sui_fn_noop_ptr, 0 },
    { "_$s7SwiftUI13withAnimationyxAA0D0VSg_xyKXEtKlF", (void *)sui_fn_noop_ptr, 0 },
    { "_$s7SwiftUI14LinearGradientV8gradient10startPoint03endG0AcA0D0V_AA04UnitG0VAJtcfC", (void *)sui_fn_noop_ptr, 0 },
    { "_$s7SwiftUI14MoveTransitionV4edgeAcA4EdgeO_tcfC", (void *)sui_fn_noop_ptr, 0 },
    { "_$s7SwiftUI14ObservedObjectV12wrappedValueACyxGx_tcfC", (void *)sui_fn_noop_ptr, 0 },
    { "_$s7SwiftUI14SubmitTriggersV4textACvgZ", (void *)sui_fn_zero, 0 },
    { "_$s7SwiftUI15MenuPickerStyleVAA0dE0AAWP", (void *)g_sui_witness_tbl, 1 },
    { "_$s7SwiftUI15MenuPickerStyleVACycfC", (void *)sui_fn_noop_ptr, 0 },
    { "_$s7SwiftUI16PlainButtonStyleVACycfC", (void *)sui_fn_noop_ptr, 0 },
    { "_$s7SwiftUI16SubscriptionViewVyxq_GAA0D0AAMc", (void *)g_sui_witness_tbl, 1 },
    { "_$s7SwiftUI16_FlexFrameLayoutV8minWidth05idealG003maxG00F6Height0hJ00iJ09alignmentAC12CoreGraphics7CGFloatVSg_A5nA9AlignmentVtcfC", (void *)sui_fn_noop_ptr, 0 },
    { "_$s7SwiftUI17EnvironmentValuesV11colorSchemeAA05ColorF0Ovg", (void *)sui_fn_zero, 0 },
    { "_$s7SwiftUI17EnvironmentValuesV11colorSchemeAA05ColorF0OvpMV", (void *)g_sui_witness_tbl, 1 },
    { "_$s7SwiftUI17EnvironmentValuesV11colorSchemeAA05ColorF0Ovs", (void *)sui_fn_zero, 0 },
    { "_$s7SwiftUI17EnvironmentValuesV11controlSizeAA07ControlF0Ovg", (void *)sui_fn_zero, 0 },
    { "_$s7SwiftUI17EnvironmentValuesV11controlSizeAA07ControlF0OvpMV", (void *)g_sui_witness_tbl, 1 },
    { "_$s7SwiftUI17EnvironmentValuesV11controlSizeAA07ControlF0Ovs", (void *)sui_fn_zero, 0 },
    { "_$s7SwiftUI17EnvironmentValuesV15foregroundColorAA0F0VSgvg", (void *)sui_fn_zero, 0 },
    { "_$s7SwiftUI17EnvironmentValuesV15foregroundColorAA0F0VSgvpMV", (void *)g_sui_witness_tbl, 1 },
    { "_$s7SwiftUI17EnvironmentValuesV15foregroundColorAA0F0VSgvs", (void *)sui_fn_zero, 0 },
    { "_$s7SwiftUI17EnvironmentValuesV22multilineTextAlignmentAA0fG0Ovg", (void *)sui_fn_zero, 0 },
    { "_$s7SwiftUI17EnvironmentValuesV22multilineTextAlignmentAA0fG0OvpMV", (void *)g_sui_witness_tbl, 1 },
    { "_$s7SwiftUI17EnvironmentValuesV22multilineTextAlignmentAA0fG0Ovs", (void *)sui_fn_zero, 0 },
    { "_$s7SwiftUI17EnvironmentValuesV4fontAA4FontVSgvg", (void *)sui_fn_zero, 0 },
    { "_$s7SwiftUI17EnvironmentValuesV4fontAA4FontVSgvpMV", (void *)g_sui_witness_tbl, 1 },
    { "_$s7SwiftUI17EnvironmentValuesV4fontAA4FontVSgvs", (void *)sui_fn_zero, 0 },
    { "_$s7SwiftUI17EnvironmentValuesV9isEnabledSbvg", (void *)sui_fn_zero, 0 },
    { "_$s7SwiftUI17EnvironmentValuesV9isEnabledSbvpMV", (void *)g_sui_witness_tbl, 1 },
    { "_$s7SwiftUI17EnvironmentValuesV9isEnabledSbvs", (void *)sui_fn_zero, 0 },
    { "_$s7SwiftUI17EnvironmentValuesV9lineLimitSiSgvg", (void *)sui_fn_zero, 0 },
    { "_$s7SwiftUI17EnvironmentValuesV9lineLimitSiSgvpMV", (void *)g_sui_witness_tbl, 1 },
    { "_$s7SwiftUI17EnvironmentValuesV9lineLimitSiSgvs", (void *)sui_fn_zero, 0 },
    { "_$s7SwiftUI17EnvironmentValuesVACycfC", (void *)sui_fn_noop_ptr, 0 },
    { "_$s7SwiftUI17OpacityTransitionVACycfC", (void *)sui_fn_noop_ptr, 0 },
    { "_$s7SwiftUI17OpacityTransitionVMn", (void *)&g_sui_meta_generic, 1 },
    { "_$s7SwiftUI17SwitchToggleStyleVAA0dE0AAMc", (void *)g_sui_witness_tbl, 1 },
    { "_$s7SwiftUI17SwitchToggleStyleVACycfC", (void *)sui_fn_noop_ptr, 0 },
    { "_$s7SwiftUI17SwitchToggleStyleVMa", (void *)sui_ma_generic, 0 },
    { "_$s7SwiftUI17SwitchToggleStyleVMn", (void *)&g_sui_meta_generic, 1 },
    { "_$s7SwiftUI17VerticalAlignmentV17firstTextBaselineACvgZ", (void *)sui_fn_zero, 0 },
    { "_$s7SwiftUI17VerticalAlignmentV3topACvgZ", (void *)sui_fn_zero, 0 },
    { "_$s7SwiftUI17VerticalAlignmentV6centerACvgZ", (void *)sui_fn_zero, 0 },
    { "_$s7SwiftUI18LocalizedStringKeyV0D13InterpolationV06appendF0_9specifieryx_SStAA18_FormatSpecifiableRzlF", (void *)sui_fn_noop_ptr, 0 },
    { "_$s7SwiftUI18LocalizedStringKeyV0D13InterpolationV13appendLiteralyySSF", (void *)sui_fn_noop_ptr, 0 },
    { "_$s7SwiftUI18LocalizedStringKeyV0D13InterpolationV15literalCapacity18interpolationCountAESi_SitcfC", (void *)sui_fn_noop_ptr, 0 },
    { "_$s7SwiftUI18LocalizedStringKeyV0D13InterpolationVMa", (void *)sui_ma_generic, 0 },
    { "_$s7SwiftUI18LocalizedStringKeyV13stringLiteralACSS_tcfC", (void *)sui_fn_noop_ptr, 0 },
    { "_$s7SwiftUI18LocalizedStringKeyV19stringInterpolationA2C0dG0V_tcfC", (void *)sui_fn_noop_ptr, 0 },
    { "_$s7SwiftUI18LocalizedStringKeyVMn", (void *)&g_sui_meta_generic, 1 },
    { "_$s7SwiftUI18RoundedCornerStyleO10continuousyA2CmFWC", (void *)sui_fn_noop_ptr, 0 },
    { "_$s7SwiftUI18RoundedCornerStyleOMa", (void *)sui_ma_generic, 0 },
    { "_$s7SwiftUI18TransitionTraitKeyVMn", (void *)&g_sui_meta_generic, 1 },
    { "_$s7SwiftUI18_AnimationModifierVMn", (void *)&g_sui_meta_generic, 1 },
    { "_$s7SwiftUI18_AnimationModifierVyxGAA04ViewD0AAMc", (void *)g_sui_witness_tbl, 1 },
    { "_$s7SwiftUI18_AspectRatioLayoutVMn", (void *)&g_sui_meta_generic, 1 },
    { "_$s7SwiftUI18_OpacityShapeStyleVMn", (void *)&g_sui_meta_generic, 1 },
    { "_$s7SwiftUI19BorderedButtonStyleVAA09PrimitivedE0AAMc", (void *)g_sui_witness_tbl, 1 },
    { "_$s7SwiftUI19BorderedButtonStyleVACycfC", (void *)sui_fn_noop_ptr, 0 },
    { "_$s7SwiftUI19BorderedButtonStyleVMa", (void *)sui_ma_generic, 0 },
    { "_$s7SwiftUI19BorderedButtonStyleVMn", (void *)&g_sui_meta_generic, 1 },
    { "_$s7SwiftUI19CheckboxToggleStyleVAA0dE0AAMc", (void *)g_sui_witness_tbl, 1 },
    { "_$s7SwiftUI19CheckboxToggleStyleVACycfC", (void *)sui_fn_noop_ptr, 0 },
    { "_$s7SwiftUI19CheckboxToggleStyleVMa", (void *)sui_ma_generic, 0 },
    { "_$s7SwiftUI19CheckboxToggleStyleVMn", (void *)&g_sui_meta_generic, 1 },
    { "_$s7SwiftUI19HorizontalAlignmentV6centerACvgZ", (void *)sui_fn_zero, 0 },
    { "_$s7SwiftUI19HorizontalAlignmentV7leadingACvgZ", (void *)sui_fn_zero, 0 },
    { "_$s7SwiftUI19NSHostingControllerC13sizingOptionsAA0c6SizingF0VvsTj", (void *)sui_fn_zero, 0 },
    { "_$s7SwiftUI19NSHostingControllerC8rootViewACyxGx_tcfc", (void *)sui_fn_noop_ptr, 0 },
    { "_$s7SwiftUI19NSHostingControllerCMn", (void *)&g_sui_meta_generic, 1 },
    { "_$s7SwiftUI19NSViewRepresentableMp", (void *)g_sui_proto_desc, 1 },
    { "_$s7SwiftUI19NSViewRepresentableP04makeC07context0C4TypeQzAA0cD7ContextVyxG_tFTq", (void *)sui_fn_noop_ptr, 0 },
    { "_$s7SwiftUI19NSViewRepresentableP06updateC0_7contexty0C4TypeQz_AA0cD7ContextVyxGtFTq", (void *)sui_fn_noop_ptr, 0 },
    { "_$s7SwiftUI19NSViewRepresentableP09dismantleC0_11coordinatory0C4TypeQz_11CoordinatorQztFZTq", (void *)sui_fn_noop_ptr, 0 },
    { "_$s7SwiftUI19NSViewRepresentableP12sizeThatFits_6nsView7contextSo6CGSizeVSgAA08ProposedI4SizeV_0C4TypeQzAA0cD7ContextVyxGtFTq", (void *)sui_fn_noop_ptr, 0 },
    { "_$s7SwiftUI19NSViewRepresentableP14_layoutOptionsyAA013_PlatformViewd6LayoutF0V0C4TypeQzFZTq", (void *)sui_fn_noop_ptr, 0 },
    { "_$s7SwiftUI19NSViewRepresentableP15makeCoordinator0F0QzyFTq", (void *)sui_fn_noop_ptr, 0 },
    { "_$s7SwiftUI19NSViewRepresentableP19_identifiedViewTree2inAA011_IdentifiedfG0O0C4TypeQz_tFTq", (void *)sui_fn_noop_ptr, 0 },
    { "_$s7SwiftUI19NSViewRepresentableP21_overrideLayoutTraits_3foryAA01_fG0Vz_0C4TypeQztFTq", (void *)sui_fn_noop_ptr, 0 },
    { "_$s7SwiftUI19NSViewRepresentableP21_overrideSizeThatFits_2in6nsViewySo6CGSizeVz_AA09_ProposedF0V0C4TypeQztFTq", (void *)sui_fn_noop_ptr, 0 },
    { "_$s7SwiftUI19NSViewRepresentableP24_modifyBridgedViewInputsyyAA01_gH0VzFZTq", (void *)sui_fn_noop_ptr, 0 },
    { "_$s7SwiftUI19NSViewRepresentableP35_invalidatesSizeOnConstraintChangesSbvgZTq", (void *)sui_fn_noop_ptr, 0 },
    { "_$s7SwiftUI19NSViewRepresentablePAA4ViewTb", (void *)g_sui_proto_desc, 1 },
    { "_$s7SwiftUI19NSViewRepresentablePAAE12sizeThatFits_6nsView7contextSo6CGSizeVSgAA08ProposedI4SizeV_0C4TypeQzAA0cD7ContextVyxGtF", (void *)sui_fn_noop_ptr, 0 },
    { "_$s7SwiftUI19NSViewRepresentablePAAE13_makeViewList4view6inputsAA01_fG7OutputsVAA11_GraphValueVyxG_AA01_fG6InputsVtFZ", (void *)sui_fn_noop_ptr, 0 },
    { "_$s7SwiftUI19NSViewRepresentablePAAE14_layoutOptionsyAA013_PlatformViewd6LayoutF0V0C4TypeQzFZ", (void *)sui_fn_noop_ptr, 0 },
    { "_$s7SwiftUI19NSViewRepresentablePAAE19_identifiedViewTree2inAA011_IdentifiedfG0O0C4TypeQz_tF", (void *)sui_fn_noop_ptr, 0 },
    { "_$s7SwiftUI19NSViewRepresentablePAAE21_overrideLayoutTraits_3foryAA01_fG0Vz_0C4TypeQztF", (void *)sui_fn_noop_ptr, 0 },
    { "_$s7SwiftUI19NSViewRepresentablePAAE21_overrideSizeThatFits_2in6nsViewySo6CGSizeVz_AA09_ProposedF0V0C4TypeQztF", (void *)sui_fn_noop_ptr, 0 },
    { "_$s7SwiftUI19NSViewRepresentablePAAE24_modifyBridgedViewInputsyyAA01_gH0VzFZ", (void *)sui_fn_noop_ptr, 0 },
    { "_$s7SwiftUI19NSViewRepresentablePAAE35_invalidatesSizeOnConstraintChangesSbvgZ", (void *)sui_fn_zero, 0 },
    { "_$s7SwiftUI19NSViewRepresentablePAAE4bodys5NeverOvg", (void *)sui_fn_zero, 0 },
    { "_$s7SwiftUI19NSViewRepresentablePAAE9_makeView4view6inputsAA01_F7OutputsVAA11_GraphValueVyxG_AA01_F6InputsVtFZ", (void *)sui_fn_noop_ptr, 0 },
    { "_$s7SwiftUI19_BackgroundModifierVMn", (void *)&g_sui_meta_generic, 1 },
    { "_$s7SwiftUI19_BackgroundModifierVyxGAA04ViewD0AAMc", (void *)g_sui_witness_tbl, 1 },
    { "_$s7SwiftUI19_GridAnchorModifierVAA04ViewE0AAMc", (void *)g_sui_witness_tbl, 1 },
    { "_$s7SwiftUI19_GridAnchorModifierVMn", (void *)&g_sui_meta_generic, 1 },
    { "_$s7SwiftUI19_GridAnchorModifierVN", (void *)&g_sui_meta_generic, 1 },
    { "_$s7SwiftUI20ScrollBounceBehaviorV11basedOnSizeACvgZ", (void *)sui_fn_zero, 0 },
    { "_$s7SwiftUI20ScrollBounceBehaviorVMa", (void *)sui_ma_generic, 0 },
    { "_$s7SwiftUI21StrokeBorderShapeViewVMn", (void *)&g_sui_meta_generic, 1 },
    { "_$s7SwiftUI21_ContentShapeModifierVMn", (void *)&g_sui_meta_generic, 1 },
    { "_$s7SwiftUI21_ContentShapeModifierVyxGAA04ViewE0AAMc", (void *)g_sui_witness_tbl, 1 },
    { "_$s7SwiftUI21_TraitWritingModifierVMa", (void *)sui_ma_generic, 0 },
    { "_$s7SwiftUI21_TraitWritingModifierVMn", (void *)&g_sui_meta_generic, 1 },
    { "_$s7SwiftUI21_TraitWritingModifierVyxGAA04ViewE0AAMc", (void *)g_sui_witness_tbl, 1 },
    { "_$s7SwiftUI22HierarchicalShapeStyleV7primaryACvgZ", (void *)sui_fn_zero, 0 },
    { "_$s7SwiftUI22HierarchicalShapeStyleV9secondaryACvgZ", (void *)sui_fn_zero, 0 },
    { "_$s7SwiftUI22HierarchicalShapeStyleVAA0dE0AAMc", (void *)g_sui_witness_tbl, 1 },
    { "_$s7SwiftUI22HierarchicalShapeStyleVMn", (void *)&g_sui_meta_generic, 1 },
    { "_$s7SwiftUI22HierarchicalShapeStyleVN", (void *)&g_sui_meta_generic, 1 },
    { "_$s7SwiftUI22NSHostingSizingOptionsV7maxSizeACvgZ", (void *)sui_fn_zero, 0 },
    { "_$s7SwiftUI22NSHostingSizingOptionsV7minSizeACvgZ", (void *)sui_fn_zero, 0 },
    { "_$s7SwiftUI22NSHostingSizingOptionsVMa", (void *)sui_ma_generic, 0 },
    { "_$s7SwiftUI22NSHostingSizingOptionsVMn", (void *)&g_sui_meta_generic, 1 },
    { "_$s7SwiftUI22NSHostingSizingOptionsVs10SetAlgebraAAMc", (void *)g_sui_witness_tbl, 1 },
    { "_$s7SwiftUI23PopoverAttachmentAnchorO4rectyAcA0E0V6SourceVySo6CGRectV_GcACmFWC", (void *)sui_fn_noop_ptr, 0 },
    { "_$s7SwiftUI23PopoverAttachmentAnchorOMa", (void *)sui_ma_generic, 0 },
    { "_$s7SwiftUI23_GeometryActionModifierVMn", (void *)&g_sui_meta_generic, 1 },
    { "_$s7SwiftUI24_BackgroundStyleModifierVMn", (void *)&g_sui_meta_generic, 1 },
    { "_$s7SwiftUI24_BackgroundStyleModifierVyxGAA04ViewE0AAMc", (void *)g_sui_witness_tbl, 1 },
    { "_$s7SwiftUI24_TagTraitWritingModifierVMa", (void *)sui_ma_generic, 0 },
    { "_$s7SwiftUI24_TagTraitWritingModifierVMn", (void *)&g_sui_meta_generic, 1 },
    { "_$s7SwiftUI24_TagTraitWritingModifierVyxGAA04ViewF0AAMc", (void *)g_sui_witness_tbl, 1 },
    { "_$s7SwiftUI25_AppearanceActionModifierVAA04ViewE0AAMc", (void *)g_sui_witness_tbl, 1 },
    { "_$s7SwiftUI25_AppearanceActionModifierVMn", (void *)&g_sui_meta_generic, 1 },
    { "_$s7SwiftUI25_AppearanceActionModifierVN", (void *)&g_sui_meta_generic, 1 },
    { "_$s7SwiftUI26AccessibilityChildBehaviorV6ignoreACvgZ", (void *)sui_fn_zero, 0 },
    { "_$s7SwiftUI26AccessibilityChildBehaviorVMa", (void *)sui_ma_generic, 0 },
    { "_$s7SwiftUI27RoundedBorderTextFieldStyleVAA0efG0AAMc", (void *)g_sui_witness_tbl, 1 },
    { "_$s7SwiftUI27RoundedBorderTextFieldStyleVACycfC", (void *)sui_fn_noop_ptr, 0 },
    { "_$s7SwiftUI27RoundedBorderTextFieldStyleVMa", (void *)sui_ma_generic, 0 },
    { "_$s7SwiftUI27RoundedBorderTextFieldStyleVMn", (void *)&g_sui_meta_generic, 1 },
    { "_$s7SwiftUI28BorderedProminentButtonStyleVAA09PrimitiveeF0AAMc", (void *)g_sui_witness_tbl, 1 },
    { "_$s7SwiftUI28BorderedProminentButtonStyleVACycfC", (void *)sui_fn_noop_ptr, 0 },
    { "_$s7SwiftUI28BorderedProminentButtonStyleVMa", (void *)sui_ma_generic, 0 },
    { "_$s7SwiftUI28BorderedProminentButtonStyleVMn", (void *)&g_sui_meta_generic, 1 },
    { "_$s7SwiftUI30_EnvironmentKeyWritingModifierVMn", (void *)&g_sui_meta_generic, 1 },
    { "_$s7SwiftUI30_EnvironmentKeyWritingModifierVyxGAA04ViewF0AAMc", (void *)g_sui_witness_tbl, 1 },
    { "_$s7SwiftUI31AccessibilityAttachmentModifierVAA04ViewE0AAMc", (void *)g_sui_witness_tbl, 1 },
    { "_$s7SwiftUI31AccessibilityAttachmentModifierVMa", (void *)sui_ma_generic, 0 },
    { "_$s7SwiftUI31AccessibilityAttachmentModifierVMn", (void *)&g_sui_meta_generic, 1 },
    { "_$s7SwiftUI32_EnvironmentKeyTransformModifierVMn", (void *)&g_sui_meta_generic, 1 },
    { "_$s7SwiftUI32_EnvironmentKeyTransformModifierVyxGAA04ViewF0AAMc", (void *)g_sui_witness_tbl, 1 },
    { "_$s7SwiftUI3LogO013runtimeIssuesC0So9OS_os_logCvgZ", (void *)sui_fn_zero, 0 },
    { "_$s7SwiftUI4AxisO3SetV8rawValueAEs4Int8V_tcfC", (void *)sui_fn_noop_ptr, 0 },
    { "_$s7SwiftUI4AxisO3SetV8verticalAEvgZ", (void *)sui_fn_zero, 0 },
    { "_$s7SwiftUI4EdgeO3SetV10horizontalAEvgZ", (void *)sui_fn_zero, 0 },
    { "_$s7SwiftUI4EdgeO3SetV3allAEvgZ", (void *)sui_fn_zero, 0 },
    { "_$s7SwiftUI4EdgeO3SetV3topAEvgZ", (void *)sui_fn_zero, 0 },
    { "_$s7SwiftUI4EdgeO3SetV6bottomAEvgZ", (void *)sui_fn_zero, 0 },
    { "_$s7SwiftUI4EdgeO3SetV7leadingAEvgZ", (void *)sui_fn_zero, 0 },
    { "_$s7SwiftUI4EdgeO3SetV8rawValueAEs4Int8V_tcfC", (void *)sui_fn_noop_ptr, 0 },
    { "_$s7SwiftUI4EdgeO3SetV8verticalAEvgZ", (void *)sui_fn_zero, 0 },
    { "_$s7SwiftUI4EdgeO3SetVyAeCcfC", (void *)sui_fn_noop_ptr, 0 },
    { "_$s7SwiftUI4FontV10largeTitleACvgZ", (void *)sui_fn_zero, 0 },
    { "_$s7SwiftUI4FontV11subheadlineACvgZ", (void *)sui_fn_zero, 0 },
    { "_$s7SwiftUI4FontV4bodyACvgZ", (void *)sui_fn_zero, 0 },
    { "_$s7SwiftUI4FontV6DesignOMa", (void *)sui_ma_generic, 0 },
    { "_$s7SwiftUI4FontV6DesignOMn", (void *)&g_sui_meta_generic, 1 },
    { "_$s7SwiftUI4FontV6WeightV6mediumAEvgZ", (void *)sui_fn_zero, 0 },
    { "_$s7SwiftUI4FontV6WeightV7regularAEvgZ", (void *)sui_fn_zero, 0 },
    { "_$s7SwiftUI4FontV6WeightV8semiboldAEvgZ", (void *)sui_fn_zero, 0 },
    { "_$s7SwiftUI4FontV6system4size6weight6designAC12CoreGraphics7CGFloatV_AC6WeightVSgAC6DesignOSgtFZ", (void *)sui_fn_noop_ptr, 0 },
    { "_$s7SwiftUI4FontV6title2ACvgZ", (void *)sui_fn_zero, 0 },
    { "_$s7SwiftUI4FontV7calloutACvgZ", (void *)sui_fn_zero, 0 },
    { "_$s7SwiftUI4FontV7captionACvgZ", (void *)sui_fn_zero, 0 },
    { "_$s7SwiftUI4FontV8headlineACvgZ", (void *)sui_fn_zero, 0 },
    { "_$s7SwiftUI4FontVMn", (void *)&g_sui_meta_generic, 1 },
    { "_$s7SwiftUI4FormV7contentACyxGxyXE_tcfC", (void *)sui_fn_noop_ptr, 0 },
    { "_$s7SwiftUI4FormVMn", (void *)&g_sui_meta_generic, 1 },
    { "_$s7SwiftUI4FormVyxGAA4ViewAAMc", (void *)g_sui_witness_tbl, 1 },
    { "_$s7SwiftUI4GridVMn", (void *)&g_sui_meta_generic, 1 },
    { "_$s7SwiftUI4GridVyxGAA4ViewAAMc", (void *)g_sui_witness_tbl, 1 },
    { "_$s7SwiftUI4TextV15foregroundColoryAcA0E0VSgF", (void *)sui_fn_noop_ptr, 0 },
    { "_$s7SwiftUI4TextV15foregroundStyleyACxAA05ShapeE0RzlF", (void *)sui_fn_noop_ptr, 0 },
    { "_$s7SwiftUI4TextV15monospacedDigitACyF", (void *)sui_fn_noop_ptr, 0 },
    { "_$s7SwiftUI4TextV4boldACyF", (void *)sui_fn_noop_ptr, 0 },
    { "_$s7SwiftUI4TextV4fontyAcA4FontVSgF", (void *)sui_fn_noop_ptr, 0 },
    { "_$s7SwiftUI4TextVAA4ViewAAMc", (void *)g_sui_witness_tbl, 1 },
    { "_$s7SwiftUI4TextVMn", (void *)&g_sui_meta_generic, 1 },
    { "_$s7SwiftUI4TextVN", (void *)&g_sui_meta_generic, 1 },
    { "_$s7SwiftUI4TextV_9tableName6bundle7commentAcA18LocalizedStringKeyV_SSSgSo8NSBundleCSgs06StaticI0VSgtcfC", (void *)sui_fn_noop_ptr, 0 },
    { "_$s7SwiftUI4TextVyACxcSyRzlufC", (void *)sui_fn_noop_ptr, 0 },
    { "_$s7SwiftUI4ViewP05_makeC04view6inputsAA01_C7OutputsVAA11_GraphValueVyxG_AA01_C6InputsVtFZTq", (void *)sui_fn_noop_ptr, 0 },
    { "_$s7SwiftUI4ViewP05_makeC4List4view6inputsAA01_cE7OutputsVAA11_GraphValueVyxG_AA01_cE6InputsVtFZTq", (void *)sui_fn_noop_ptr, 0 },
    { "_$s7SwiftUI4ViewP14_viewListCount6inputsSiSgAA01_ceF6InputsV_tFZTq", (void *)sui_fn_noop_ptr, 0 },
    { "_$s7SwiftUI4ViewP4BodyAC_AaBTn", (void *)g_sui_proto_desc, 1 },
    { "_$s7SwiftUI4ViewP4body4BodyQzvgTq", (void *)sui_fn_noop_ptr, 0 },
    { "_$s7SwiftUI4ViewPAAE05_makeC04view6inputsAA01_C7OutputsVAA11_GraphValueVyxG_AA01_C6InputsVtFZ", (void *)sui_fn_noop_ptr, 0 },
    { "_$s7SwiftUI4ViewPAAE05_makeC4List4view6inputsAA01_cE7OutputsVAA11_GraphValueVyxG_AA01_cE6InputsVtFZ", (void *)sui_fn_noop_ptr, 0 },
    { "_$s7SwiftUI4ViewPAAE10transitionyQrAA13AnyTransitionVF", (void *)sui_fn_noop_ptr, 0 },
    { "_$s7SwiftUI4ViewPAAE11buttonStyleyQrqd__AA015PrimitiveButtonE0Rd__lF", (void *)sui_fn_noop_ptr, 0 },
    { "_$s7SwiftUI4ViewPAAE11buttonStyleyQrqd__AA015PrimitiveButtonE0Rd__lFQOMQ", (void *)g_sui_witness_tbl, 1 },
    { "_$s7SwiftUI4ViewPAAE11pickerStyleyQrqd__AA06PickerE0Rd__lF", (void *)sui_fn_noop_ptr, 0 },
    { "_$s7SwiftUI4ViewPAAE11pickerStyleyQrqd__AA06PickerE0Rd__lFQOMQ", (void *)g_sui_witness_tbl, 1 },
    { "_$s7SwiftUI4ViewPAAE11popoverCore11isPresented16attachmentAnchor10arrowEdges0F10Detachable7contentQrAA7BindingVySbG_AA017PopoverAttachmentI0OAA4EdgeO3SetVSgSbqd__yctAaBRd__lF", (void *)sui_fn_noop_ptr, 0 },
    { "_$s7SwiftUI4ViewPAAE11popoverCore11isPresented16attachmentAnchor10arrowEdges0F10Detachable7contentQrAA7BindingVySbG_AA017PopoverAttachmentI0OAA4EdgeO3SetVSgSbqd__yctAaBRd__lFQOMQ", (void *)g_sui_witness_tbl, 1 },
    { "_$s7SwiftUI4ViewPAAE11toggleStyleyQrqd__AA06ToggleE0Rd__lF", (void *)sui_fn_noop_ptr, 0 },
    { "_$s7SwiftUI4ViewPAAE11toggleStyleyQrqd__AA06ToggleE0Rd__lFQOMQ", (void *)g_sui_witness_tbl, 1 },
    { "_$s7SwiftUI4ViewPAAE12contentShape_6eoFillQrqd___SbtAA0E0Rd__lF", (void *)sui_fn_noop_ptr, 0 },
    { "_$s7SwiftUI4ViewPAAE12labelsHiddenQryF", (void *)sui_fn_noop_ptr, 0 },
    { "_$s7SwiftUI4ViewPAAE12labelsHiddenQryFQOMQ", (void *)g_sui_witness_tbl, 1 },
    { "_$s7SwiftUI4ViewPAAE14_viewListCount6inputsSiSgAA01_ceF6InputsV_tFZ", (void *)sui_fn_noop_ptr, 0 },
    { "_$s7SwiftUI4ViewPAAE14textFieldStyleyQrqd__AA04TexteF0Rd__lF", (void *)sui_fn_noop_ptr, 0 },
    { "_$s7SwiftUI4ViewPAAE14textFieldStyleyQrqd__AA04TexteF0Rd__lFQOMQ", (void *)g_sui_witness_tbl, 1 },
    { "_$s7SwiftUI4ViewPAAE15foregroundColoryQrAA0E0VSgF", (void *)sui_fn_noop_ptr, 0 },
    { "_$s7SwiftUI4ViewPAAE18accessibilityLabelyAA15ModifiedContentVyxAA31AccessibilityAttachmentModifierVGAA18LocalizedStringKeyVF", (void *)sui_fn_noop_ptr, 0 },
    { "_$s7SwiftUI4ViewPAAE20accessibilityElement8childrenQrAA26AccessibilityChildBehaviorV_tF", (void *)sui_fn_noop_ptr, 0 },
    { "_$s7SwiftUI4ViewPAAE20accessibilityElement8childrenQrAA26AccessibilityChildBehaviorV_tFQOMQ", (void *)g_sui_witness_tbl, 1 },
    { "_$s7SwiftUI4ViewPAAE20scrollBounceBehavior_4axesQrAA06ScrolleF0V_AA4AxisO3SetVtF", (void *)sui_fn_noop_ptr, 0 },
    { "_$s7SwiftUI4ViewPAAE20scrollBounceBehavior_4axesQrAA06ScrolleF0V_AA4AxisO3SetVtFQOMQ", (void *)g_sui_witness_tbl, 1 },
    { "_$s7SwiftUI4ViewPAAE23accessibilityIdentifieryAA15ModifiedContentVyxAA31AccessibilityAttachmentModifierVGSSF", (void *)sui_fn_noop_ptr, 0 },
    { "_$s7SwiftUI4ViewPAAE4helpyQrqd__SyRd__lF", (void *)sui_fn_noop_ptr, 0 },
    { "_$s7SwiftUI4ViewPAAE4helpyQrqd__SyRd__lFQOMQ", (void *)g_sui_witness_tbl, 1 },
    { "_$s7SwiftUI4ViewPAAE7clipped11antialiasedQrSb_tF", (void *)sui_fn_noop_ptr, 0 },
    { "_$s7SwiftUI4ViewPAAE7paddingyQrAA4EdgeO3SetV_12CoreGraphics7CGFloatVSgtF", (void *)sui_fn_noop_ptr, 0 },
    { "_$s7SwiftUI4ViewPAAE7popover11isPresented16attachmentAnchor9arrowEdge7contentQrAA7BindingVySbG_AA017PopoverAttachmentH0OAA0J0Oqd__yctAaBRd__lF", (void *)sui_fn_noop_ptr, 0 },
    { "_$s7SwiftUI4ViewPAAE7popover11isPresented16attachmentAnchor9arrowEdge7contentQrAA7BindingVySbG_AA017PopoverAttachmentH0OAA0J0Oqd__yctAaBRd__lFQOMQ", (void *)g_sui_witness_tbl, 1 },
    { "_$s7SwiftUI4ViewPAAE8onChange2of7initial_Qrqd___Sbyqd___qd__tctSQRd__lF", (void *)sui_fn_noop_ptr, 0 },
    { "_$s7SwiftUI4ViewPAAE8onChange2of7initial_Qrqd___Sbyqd___qd__tctSQRd__lFQOMQ", (void *)g_sui_witness_tbl, 1 },
    { "_$s7SwiftUI4ViewPAAE8onSubmit2of_QrAA0E8TriggersV_yyctF", (void *)sui_fn_noop_ptr, 0 },
    { "_$s7SwiftUI4ViewPAAE8onSubmit2of_QrAA0E8TriggersV_yyctFQOMQ", (void *)g_sui_witness_tbl, 1 },
    { "_$s7SwiftUI4ViewPAAE9formStyleyQrqd__AA04FormE0Rd__lF", (void *)sui_fn_noop_ptr, 0 },
    { "_$s7SwiftUI4ViewPAAE9formStyleyQrqd__AA04FormE0Rd__lFQOMQ", (void *)g_sui_witness_tbl, 1 },
    { "_$s7SwiftUI5ColorV02nsC0ACSo7NSColorC_tcfC", (void *)sui_fn_noop_ptr, 0 },
    { "_$s7SwiftUI5ColorV06accentC0ACvgZ", (void *)sui_fn_zero, 0 },
    { "_$s7SwiftUI5ColorV13RGBColorSpaceO4sRGByA2EmFWC", (void *)sui_fn_noop_ptr, 0 },
    { "_$s7SwiftUI5ColorV13RGBColorSpaceOMa", (void *)sui_ma_generic, 0 },
    { "_$s7SwiftUI5ColorV4blueACvgZ", (void *)sui_fn_zero, 0 },
    { "_$s7SwiftUI5ColorV5blackACvgZ", (void *)sui_fn_zero, 0 },
    { "_$s7SwiftUI5ColorV5greenACvgZ", (void *)sui_fn_zero, 0 },
    { "_$s7SwiftUI5ColorV7opacityyACSdF", (void *)sui_fn_noop_ptr, 0 },
    { "_$s7SwiftUI5ColorV7primaryACvgZ", (void *)sui_fn_zero, 0 },
    { "_$s7SwiftUI5ColorV9secondaryACvgZ", (void *)sui_fn_zero, 0 },
    { "_$s7SwiftUI5ColorVMn", (void *)&g_sui_meta_generic, 1 },
    { "_$s7SwiftUI5ColorV_3red5green4blue7opacityA2C13RGBColorSpaceO_S4dtcfC", (void *)sui_fn_noop_ptr, 0 },
    { "_$s7SwiftUI5ColorVyACSo7NSColorCcfC", (void *)sui_fn_noop_ptr, 0 },
    { "_$s7SwiftUI5GroupVMn", (void *)&g_sui_meta_generic, 1 },
    { "_$s7SwiftUI5ImageV02nsC0ACSo7NSImageC_tcfC", (void *)sui_fn_noop_ptr, 0 },
    { "_$s7SwiftUI5ImageV10systemNameACSS_tcfC", (void *)sui_fn_noop_ptr, 0 },
    { "_$s7SwiftUI5ImageV12ResizingModeO7stretchyA2EmFWC", (void *)sui_fn_noop_ptr, 0 },
    { "_$s7SwiftUI5ImageV12ResizingModeOMa", (void *)sui_ma_generic, 0 },
    { "_$s7SwiftUI5ImageV13renderingModeyA2C017TemplateRenderingE0OSgF", (void *)sui_fn_noop_ptr, 0 },
    { "_$s7SwiftUI5ImageV21TemplateRenderingModeO8templateyA2EmFWC", (void *)sui_fn_noop_ptr, 0 },
    { "_$s7SwiftUI5ImageV21TemplateRenderingModeOMa", (void *)sui_ma_generic, 0 },
    { "_$s7SwiftUI5ImageV21TemplateRenderingModeOMn", (void *)&g_sui_meta_generic, 1 },
    { "_$s7SwiftUI5ImageV9resizable9capInsets12resizingModeAcA04EdgeF0V_AC08ResizingH0OtF", (void *)sui_fn_noop_ptr, 0 },
    { "_$s7SwiftUI5ImageVAA4ViewAAMc", (void *)g_sui_witness_tbl, 1 },
    { "_$s7SwiftUI5ImageVMn", (void *)&g_sui_meta_generic, 1 },
    { "_$s7SwiftUI5ImageVN", (void *)&g_sui_meta_generic, 1 },
    { "_$s7SwiftUI5ImageV_6bundleACSS_So8NSBundleCSgtcfC", (void *)sui_fn_noop_ptr, 0 },
    { "_$s7SwiftUI5LabelV5title4iconACyxq_GxyXE_q_yXEtcfC", (void *)sui_fn_noop_ptr, 0 },
    { "_$s7SwiftUI5LabelVA2A4TextVRszAA5ImageVRs_rlE_06systemE0ACyAeGGAA18LocalizedStringKeyV_SStcfC", (void *)sui_fn_noop_ptr, 0 },
    { "_$s7SwiftUI5LabelVA2A4TextVRszAA5ImageVRs_rlE_06systemE0ACyAeGGqd___SStcSyRd__lufC", (void *)sui_fn_noop_ptr, 0 },
    { "_$s7SwiftUI5LabelVMn", (void *)&g_sui_meta_generic, 1 },
    { "_$s7SwiftUI5LabelVyxq_GAA4ViewAAMc", (void *)g_sui_witness_tbl, 1 },
    { "_$s7SwiftUI5StateV12wrappedValuexvg", (void *)sui_fn_zero, 0 },
    { "_$s7SwiftUI5StateV12wrappedValuexvs", (void *)sui_fn_zero, 0 },
    { "_$s7SwiftUI5StateVMn", (void *)&g_sui_meta_generic, 1 },
    { "_$s7SwiftUI6AnchorV6SourceVAASo6CGRectVRszlE6boundsAEyAG_GvgZ", (void *)sui_fn_zero, 0 },
    { "_$s7SwiftUI6ButtonV6action5labelACyxGyyc_xyXEtcfC", (void *)sui_fn_noop_ptr, 0 },
    { "_$s7SwiftUI6ButtonVA2A4TextVRszrlE_6actionACyAEGAA18LocalizedStringKeyV_yyctcfC", (void *)sui_fn_noop_ptr, 0 },
    { "_$s7SwiftUI6ButtonVMa", (void *)sui_ma_generic, 0 },
    { "_$s7SwiftUI6ButtonVMn", (void *)&g_sui_meta_generic, 1 },
    { "_$s7SwiftUI6ButtonVyxGAA4ViewAAMc", (void *)g_sui_witness_tbl, 1 },
    { "_$s7SwiftUI6CircleVMn", (void *)&g_sui_meta_generic, 1 },
    { "_$s7SwiftUI6HStackV9alignment7spacing7contentACyxGAA17VerticalAlignmentV_12CoreGraphics7CGFloatVSgxyXEtcfC", (void *)sui_fn_noop_ptr, 0 },
    { "_$s7SwiftUI6HStackVMa", (void *)sui_ma_generic, 0 },
    { "_$s7SwiftUI6HStackVMn", (void *)&g_sui_meta_generic, 1 },
    { "_$s7SwiftUI6HStackVyxGAA4ViewAAMc", (void *)g_sui_witness_tbl, 1 },
    { "_$s7SwiftUI6PickerVA2A4TextVRszrlE_9selection7contentACyAEq_q0_GAA18LocalizedStringKeyV_AA7BindingVyq_Gq0_yXEtcfC", (void *)sui_fn_noop_ptr, 0 },
    { "_$s7SwiftUI6PickerVMn", (void *)&g_sui_meta_generic, 1 },
    { "_$s7SwiftUI6PickerVyxq_q0_GAA4ViewAAMc", (void *)g_sui_witness_tbl, 1 },
    { "_$s7SwiftUI6SliderVA2A9EmptyViewVRszAERs_rlE5value2in16onEditingChangedACyA2EGAA7BindingVyqd__G_SNyqd__GySbctcSBRd__SB6StrideRpd__lufC", (void *)sui_fn_noop_ptr, 0 },
    { "_$s7SwiftUI6SliderVMn", (void *)&g_sui_meta_generic, 1 },
    { "_$s7SwiftUI6SpacerVMn", (void *)&g_sui_meta_generic, 1 },
    { "_$s7SwiftUI6SpacerVN", (void *)&g_sui_meta_generic, 1 },
    { "_$s7SwiftUI6ToggleVA2A4TextVRszrlE_4isOnACyAEGAA18LocalizedStringKeyV_AA7BindingVySbGtcfC", (void *)sui_fn_noop_ptr, 0 },
    { "_$s7SwiftUI6ToggleVA2A4TextVRszrlE_4isOnACyAEGqd___AA7BindingVySbGtcSyRd__lufC", (void *)sui_fn_noop_ptr, 0 },
    { "_$s7SwiftUI6ToggleVMn", (void *)&g_sui_meta_generic, 1 },
    { "_$s7SwiftUI6ToggleVyxGAA4ViewAAMc", (void *)g_sui_witness_tbl, 1 },
    { "_$s7SwiftUI6VStackV9alignment7spacing7contentACyxGAA19HorizontalAlignmentV_12CoreGraphics7CGFloatVSgxyXEtcfC", (void *)sui_fn_noop_ptr, 0 },
    { "_$s7SwiftUI6VStackVMa", (void *)sui_ma_generic, 0 },
    { "_$s7SwiftUI6VStackVMn", (void *)&g_sui_meta_generic, 1 },
    { "_$s7SwiftUI6VStackVyxGAA4ViewAAMc", (void *)g_sui_witness_tbl, 1 },
    { "_$s7SwiftUI6ZStackVMn", (void *)&g_sui_meta_generic, 1 },
    { "_$s7SwiftUI6ZStackVyxGAA4ViewAAMc", (void *)g_sui_witness_tbl, 1 },
    { "_$s7SwiftUI7AnyViewVMn", (void *)&g_sui_meta_generic, 1 },
    { "_$s7SwiftUI7AnyViewVyACxcAA0D0RzlufC", (void *)sui_fn_noop_ptr, 0 },
    { "_$s7SwiftUI7BindingV13dynamicMemberACyqd__Gs15WritableKeyPathCyxqd__G_tcluig", (void *)sui_fn_noop_ptr, 0 },
    { "_$s7SwiftUI7BindingV3get3setACyxGxyc_yxctcfC", (void *)sui_fn_noop_ptr, 0 },
    { "_$s7SwiftUI7BindingVMn", (void *)&g_sui_meta_generic, 1 },
    { "_$s7SwiftUI7CapsuleVMn", (void *)&g_sui_meta_generic, 1 },
    { "_$s7SwiftUI7DividerVACycfC", (void *)sui_fn_noop_ptr, 0 },
    { "_$s7SwiftUI7DividerVMa", (void *)sui_ma_generic, 0 },
    { "_$s7SwiftUI7DividerVMn", (void *)&g_sui_meta_generic, 1 },
    { "_$s7SwiftUI7ForEachV7contentyq0_7ElementQzcvs", (void *)sui_fn_zero, 0 },
    { "_$s7SwiftUI7ForEachVA2A4ViewR0_rlE_2id7contentACyxq_q0_Gx_s7KeyPathCy7ElementQzq_Gq0_AKctcfC", (void *)sui_fn_noop_ptr, 0 },
    { "_$s7SwiftUI7ForEachVAA7Element_2IDQZRs_AA4ViewR0_s12IdentifiableADRpzrlE_7contentACyxq_q0_Gx_q0_AIctcfC", (void *)sui_fn_noop_ptr, 0 },
    { "_$s7SwiftUI7ForEachVAA7Element_2IDQZRs_s12IdentifiableADRpzrlE6create_7contentACyxq_q0_Gx_q0_AHctFZ", (void *)sui_fn_noop_ptr, 0 },
    { "_$s7SwiftUI7ForEachVAAE6create_2id7contentACyxq_q0_Gx_s7KeyPathCy7ElementQzq_Gq0_AKctFZ", (void *)sui_fn_noop_ptr, 0 },
    { "_$s7SwiftUI7ForEachVAASnySiGRszSiRs_AA4ViewR0_rlE_7contentACyADSiq0_GAD_q0_SictcfC", (void *)sui_fn_noop_ptr, 0 },
    { "_$s7SwiftUI7ForEachVAASnySiGRszSiRs_rlE6create_7contentACyADSiq0_GAD_q0_SictFZ", (void *)sui_fn_noop_ptr, 0 },
    { "_$s7SwiftUI7ForEachVMn", (void *)&g_sui_meta_generic, 1 },
    { "_$s7SwiftUI7ForEachVyxq_q0_GAA4ViewA2aER0_rlMc", (void *)g_sui_witness_tbl, 1 },
    { "_$s7SwiftUI7GridRowVMn", (void *)&g_sui_meta_generic, 1 },
    { "_$s7SwiftUI7SectionV6create10isExpanded7content6header6footerACyxq_q0_GAA7BindingVySbGSg_q_xq0_tFZ", (void *)sui_fn_noop_ptr, 0 },
    { "_$s7SwiftUI7SectionVMn", (void *)&g_sui_meta_generic, 1 },
    { "_$s7SwiftUI7SectionVyxq_q0_GAA4ViewA2aERzAaER_AaER0_rlMc", (void *)g_sui_witness_tbl, 1 },
    { "_$s7SwiftUI8BindableV12wrappedValuexvg", (void *)sui_fn_zero, 0 },
    { "_$s7SwiftUI8BindableVAARlzC11Observation10ObservableRzlE12wrappedValueACyxGx_tcfC", (void *)sui_fn_noop_ptr, 0 },
    { "_$s7SwiftUI8BindableVMa", (void *)sui_ma_generic, 0 },
    { "_$s7SwiftUI8BindableVMn", (void *)&g_sui_meta_generic, 1 },
    { "_$s7SwiftUI8GradientV6colorsACSayAA5ColorVG_tcfC", (void *)sui_fn_noop_ptr, 0 },
    { "_$s7SwiftUI8MaterialV7regularACvgZ", (void *)sui_fn_zero, 0 },
    { "_$s7SwiftUI8MaterialVMn", (void *)&g_sui_meta_generic, 1 },
    { "_$s7SwiftUI9AlignmentV3topACvgZ", (void *)sui_fn_zero, 0 },
    { "_$s7SwiftUI9AlignmentV6centerACvgZ", (void *)sui_fn_zero, 0 },
    { "_$s7SwiftUI9AlignmentV7leadingACvgZ", (void *)sui_fn_zero, 0 },
    { "_$s7SwiftUI9AlignmentV8trailingACvgZ", (void *)sui_fn_zero, 0 },
    { "_$s7SwiftUI9AnimationV9easeInOut8durationACSd_tFZ", (void *)sui_fn_noop_ptr, 0 },
    { "_$s7SwiftUI9EmptyViewVAA0D0AAMc", (void *)g_sui_witness_tbl, 1 },
    { "_$s7SwiftUI9EmptyViewVMn", (void *)&g_sui_meta_generic, 1 },
    { "_$s7SwiftUI9EmptyViewVN", (void *)&g_sui_meta_generic, 1 },
    { "_$s7SwiftUI9FormStylePA2A07GroupedcD0VRszrlE7groupedAEvgZ", (void *)sui_fn_zero, 0 },
    { "_$s7SwiftUI9LazyStateV12wrappedValueACyxGxyXA_tcfC", (void *)sui_fn_noop_ptr, 0 },
    { "_$s7SwiftUI9LazyStateV12wrappedValuexvg", (void *)sui_fn_zero, 0 },
    { "_$s7SwiftUI9LazyStateV12wrappedValuexvs", (void *)sui_fn_zero, 0 },
    { "_$s7SwiftUI9LazyStateV14projectedValueAA7BindingVyxGvg", (void *)sui_fn_zero, 0 },
    { "_$s7SwiftUI9LazyStateV7StorageOMn", (void *)&g_sui_meta_generic, 1 },
    { "_$s7SwiftUI9LazyStateVMa", (void *)sui_ma_generic, 0 },
    { "_$s7SwiftUI9LazyStateVMn", (void *)&g_sui_meta_generic, 1 },
    { "_$s7SwiftUI9RectangleVAA5ShapeAAMc", (void *)g_sui_witness_tbl, 1 },
    { "_$s7SwiftUI9RectangleVMn", (void *)&g_sui_meta_generic, 1 },
    { "_$s7SwiftUI9RectangleVN", (void *)&g_sui_meta_generic, 1 },
    { "_$s7SwiftUI9TextFieldVA2A0C0VRszrlE_5value6format6promptACyAEGAA18LocalizedStringKeyV_AA7BindingVy11FormatInputQyd__Gqd__AESgtc10Foundation09ParseableL5StyleRd__SS0L6OutputRtd__lufC", (void *)sui_fn_noop_ptr, 0 },
    { "_$s7SwiftUI9TextFieldVA2A0C0VRszrlE_5value9formatter16onEditingChanged0G6CommitACyAEGAA18LocalizedStringKeyV_AA7BindingVyqd__GSo11NSFormatterCySbcyyctclufC", (void *)sui_fn_noop_ptr, 0 },
    { "_$s7SwiftUI9TextFieldVMn", (void *)&g_sui_meta_generic, 1 },
    { "_$s7SwiftUI9TextFieldVyxGAA4ViewAAMc", (void *)g_sui_witness_tbl, 1 },
    { "_$s7SwiftUI9TupleViewVMa", (void *)sui_ma_generic, 0 },
    { "_$s7SwiftUI9TupleViewVMn", (void *)&g_sui_meta_generic, 1 },
    { "_$s7SwiftUI9TupleViewVyACyxGxcfC", (void *)sui_fn_noop_ptr, 0 },
    { "_$s7SwiftUI9TupleViewVyxGAA0D0AAMc", (void *)g_sui_witness_tbl, 1 },
    { "_$s7SwiftUI9UnitPointV11topTrailingACvgZ", (void *)sui_fn_zero, 0 },
    { "_$s7SwiftUI9UnitPointV13bottomLeadingACvgZ", (void *)sui_fn_zero, 0 },
    { "_$s7SwiftUI9UnitPointV6centerACvgZ", (void *)sui_fn_zero, 0 },
    { "_$s8Dispatch0A12TimeIntervalO12millisecondsyACSicACmFWC", (void *)sui_fn_noop_ptr, 0 },
    { "_$s8Dispatch0A12TimeIntervalOMn", (void *)&g_sui_meta_generic, 1 },
    { "_$s8Dispatch0A13WorkItemFlagsVMn", (void *)&g_sui_meta_generic, 1 },
    { "_$s8Dispatch0A13WorkItemFlagsVs10SetAlgebraAAMc", (void *)g_sui_witness_tbl, 1 },
    { "_$s8Dispatch0A3QoSV0B6SClassO13userInitiatedyA2EmFWC", (void *)sui_fn_noop_ptr, 0 },
    { "_$s8Dispatch0A3QoSV0B6SClassO7utilityyA2EmFWC", (void *)sui_fn_noop_ptr, 0 },
    { "_$s8Dispatch0A3QoSV11unspecifiedACvgZ", (void *)sui_fn_zero, 0 },
    { "_$s8Dispatch0A3QoSV13userInitiatedACvgZ", (void *)sui_fn_zero, 0 },
    { "_$s8Dispatch0A3QoSV15userInteractiveACvgZ", (void *)sui_fn_zero, 0 },
    { "_$s8Dispatch0A3QoSV7utilityACvgZ", (void *)sui_fn_zero, 0 },
    { "_$s8Dispatch0A8WorkItemC5flags5blockAcA0abC5FlagsV_yyXBtcfc", (void *)sui_fn_noop_ptr, 0 },
    { "_$s8Dispatch0A8WorkItemC6cancelyyFTj", (void *)sui_fn_noop_ptr, 0 },
    { "_$s8Dispatch0A8WorkItemCMn", (void *)&g_sui_meta_generic, 1 },
    { "_$s8Dispatch1poiyAA0A4TimeVAD_AA0aB8IntervalOtF", (void *)sui_fn_noop_ptr, 0 },
    { "_$sSD10FoundationE34_conditionallyBridgeFromObjectiveC_6resultSbSo12NSDictionaryC_SDyxq_GSgztFZ", (void *)sui_fn_noop_ptr, 0 },
    { "_$sSD10FoundationE36_unconditionallyBridgeFromObjectiveCySDyxq_GSo12NSDictionaryCSgFZ", (void *)sui_fn_noop_ptr, 0 },
    { "_$sSE6encode2toys7Encoder_p_tKFTq", (void *)sui_fn_noop_ptr, 0 },
    { "_$sSH13_rawHashValue4seedS2i_tFTj", (void *)sui_fn_noop_ptr, 0 },
    { "_$sSH13_rawHashValue4seedS2i_tFTq", (void *)sui_fn_noop_ptr, 0 },
    { "_$sSH4hash4intoys6HasherVz_tFTj", (void *)sui_fn_noop_ptr, 0 },
    { "_$sSH4hash4intoys6HasherVz_tFTq", (void *)sui_fn_noop_ptr, 0 },
    { "_$sSH9hashValueSivgTq", (void *)sui_fn_noop_ptr, 0 },
    { "_$sSQ2eeoiySbx_xtFZTj", (void *)sui_fn_noop_ptr, 0 },
    { "_$sSQ2eeoiySbx_xtFZTq", (void *)sui_fn_noop_ptr, 0 },
    { "_$sSS10FoundationE10contentsOf8encodingSSAA3URLVh_SSAAE8EncodingVtKcfC", (void *)sui_fn_noop_ptr, 0 },
    { "_$sSS10FoundationE17LocalizationValueV13stringLiteralACSS_tcfC", (void *)sui_fn_noop_ptr, 0 },
    { "_$sSS10FoundationE17LocalizationValueV19StringInterpolationV06appendE0_9specifieryx_SStAA18_FormatSpecifiableRzlF", (void *)sui_fn_noop_ptr, 0 },
    { "_$sSS10FoundationE17LocalizationValueV19StringInterpolationV06appendE0yySSF", (void *)sui_fn_noop_ptr, 0 },
    { "_$sSS10FoundationE17LocalizationValueV19StringInterpolationV13appendLiteralyySSF", (void *)sui_fn_noop_ptr, 0 },
    { "_$sSS10FoundationE17LocalizationValueV19StringInterpolationV15literalCapacity18interpolationCountAESi_SitcfC", (void *)sui_fn_noop_ptr, 0 },
    { "_$sSS10FoundationE17LocalizationValueV19StringInterpolationVMa", (void *)sui_ma_generic, 0 },
    { "_$sSS10FoundationE17LocalizationValueV19stringInterpolationA2C06StringE0V_tcfC", (void *)sui_fn_noop_ptr, 0 },
    { "_$sSS10FoundationE17LocalizationValueVMa", (void *)sui_ma_generic, 0 },
    { "_$sSS10FoundationE26_forceBridgeFromObjectiveC_6resultySo8NSStringC_SSSgztFZ", (void *)sui_fn_noop_ptr, 0 },
    { "_$sSS10FoundationE34_conditionallyBridgeFromObjectiveC_6resultSbSo8NSStringC_SSSgztFZ", (void *)sui_fn_noop_ptr, 0 },
    { "_$sSS10FoundationE4data8encodingSSSgAA4DataVh_SSAAE8EncodingVtcfC", (void *)sui_fn_noop_ptr, 0 },
    { "_$sSS10FoundationE8EncodingV4utf8ACvgZ", (void *)sui_fn_zero, 0 },
    { "_$sSS10FoundationE8EncodingVMa", (void *)sui_ma_generic, 0 },
    { "_$sSS10FoundationE9localized12defaultValue5table6bundle6locale7commentSSs12StaticStringV_SSAAE012LocalizationD0VSSSgSo8NSBundleCSgAA6LocaleVAISgtcfC", (void *)sui_fn_noop_ptr, 0 },
    { "_$sSS10FoundationE9localized5table6bundle6locale7commentS2SAAE17LocalizationValueV_SSSgSo8NSBundleCSgAA6LocaleVs12StaticStringVSgtcfC", (void *)sui_fn_noop_ptr, 0 },
    { "_$sSe4fromxs7Decoder_p_tKcfCTq", (void *)sui_fn_noop_ptr, 0 },
    /* v1.0.0 Swift Stdlib, Value Witness Tables, Empty Singletons, Force-Loads & Darwin/OS Overlays */
    { "_$s10NSViewType7SwiftUI0A13RepresentablePTl", (void *)g_sui_witness_tbl, 1 },
    { "_$s10ObjectiveC8SelectorV2eeoiySbAC_ACtFZ", (void *)sui_fn_noop_ptr, 0 },
    { "_$s11Coordinator7SwiftUI19NSViewRepresentablePTl", (void *)g_sui_witness_tbl, 1 },
    { "_$s12CoreGraphics7CGFloatV10FoundationE10truncatingACSo8NSNumberCh_tcfC", (void *)sui_fn_noop_ptr, 0 },
    { "_$s15_ObjectiveCTypes01_A11CBridgeablePTl", (void *)g_sui_witness_tbl, 1 },
    { "_$s19ArrayLiteralElements013ExpressibleByaB0PTl", (void *)g_sui_witness_tbl, 1 },
    { "_$s25ObjectWillChangePublisher7Combine010ObservableA0PTl", (void *)g_sui_witness_tbl, 1 },
    { "_$s2IDs12IdentifiablePTl", (void *)g_sui_witness_tbl, 1 },
    { "_$s2os0A4_log_3dso0B0__ySo0a1_B7_type_ta_SVSo03OS_a1_B0Cs12StaticStringVs7CVarArg_pdtF", (void *)sui_fn_noop_ptr, 0 },
    { "_$s4Body7SwiftUI4ViewPTl", (void *)g_sui_witness_tbl, 1 },
    { "_$s6Darwin4openys5Int32VSPys4Int8VG_ADs6UInt16VtF", (void *)sui_fn_noop_ptr, 0 },
    { "_$s6Darwin7S_IRUSRs6UInt16Vvg", (void *)sui_fn_zero, 0 },
    { "_$s6Darwin7S_IWUSRs6UInt16Vvg", (void *)sui_fn_zero, 0 },
    { "_$s7Elements10SetAlgebraPTl", (void *)g_sui_witness_tbl, 1 },
    { "_$s8AllCasess12CaseIterablePTl", (void *)g_sui_witness_tbl, 1 },
    { "_$s8RawValueSYTl", (void *)g_sui_witness_tbl, 1 },
    { "_$sBOWV", (void *)g_sui_witness_tbl, 1 },
    { "_$sBbWV", (void *)g_sui_witness_tbl, 1 },
    { "_$sBi32_WV", (void *)g_sui_witness_tbl, 1 },
    { "_$sBi64_WV", (void *)g_sui_witness_tbl, 1 },
    { "_$sBoWV", (void *)g_sui_witness_tbl, 1 },
    { "_$sSJ10lowercasedSSyF", (void *)sui_fn_noop_ptr, 0 },
    { "_$sSJ13_isLowercasedSbvg", (void *)sui_fn_zero, 0 },
    { "_$sSJ13_isUppercasedSbvg", (void *)sui_fn_zero, 0 },
    { "_$sSKsSS7ElementRtzrlE6joined9separatorS2S_tF", (void *)sui_fn_noop_ptr, 0 },
    { "_$sSS10describingSSx_tclufC", (void *)sui_fn_noop_ptr, 0 },
    { "_$sSS11utf8CStrings15ContiguousArrayVys4Int8VGvg", (void *)sui_fn_zero, 0 },
    { "_$sSS14_fromSubstringySSSshFZ", (void *)sui_fn_noop_ptr, 0 },
    { "_$sSS17UnicodeScalarViewV13_foreignIndex5afterSS0E0VAF_tF", (void *)sui_fn_noop_ptr, 0 },
    { "_$sSS18_uncheckedFromUTF8ySSSRys5UInt8VGFZ", (void *)sui_fn_noop_ptr, 0 },
    { "_$sSS4hash4intoys6HasherVz_tF", (void *)sui_string_hash_into, 0 },
    { "_$sSS5index5afterSS5IndexVAD_tF", (void *)sui_fn_noop_ptr, 0 },
    { "_$sSS5index_8offsetBy07limitedC0SS5IndexVSgAE_SiAEtF", (void *)sui_fn_noop_ptr, 0 },
    { "_$sSS6appendyySSF", (void *)sui_fn_noop_ptr, 0 },
    { "_$sSS8IteratorV4nextSJSgyF", (void *)sui_fn_noop_ptr, 0 },
    { "_$sSS8UTF8ViewV13_foreignCountSiyF", (void *)sui_fn_noop_ptr, 0 },
    { "_$sSS8UTF8ViewV13_foreignIndex5afterSS0D0VAF_tF", (void *)sui_fn_noop_ptr, 0 },
    { "_$sSS8UTF8ViewV13_foreignIndex_8offsetBySS0D0VAF_SitF", (void *)sui_fn_noop_ptr, 0 },
    { "_$sSS8UTF8ViewV17_foreignSubscript8positions5UInt8VSS5IndexV_tF", (void *)sui_fn_noop_ptr, 0 },
    { "_$sSS9UTF16ViewV5index_8offsetBySS5IndexVAF_SitF", (void *)sui_fn_noop_ptr, 0 },
    { "_$sSSSEsWP", (void *)sui_fn_noop_ptr, 0 },
    { "_$sSSSHsWP", (void *)sui_fn_noop_ptr, 0 },
    { "_$sSSSTsWP", (void *)sui_fn_noop_ptr, 0 },
    { "_$sSSSesWP", (void *)sui_fn_noop_ptr, 0 },
    { "_$sSSs25LosslessStringConvertiblesWP", (void *)sui_fn_noop_ptr, 0 },
    { "_$sSSySJSS5IndexVcig", (void *)sui_fn_noop_ptr, 0 },
    { "_$sSSySSxcs25LosslessStringConvertibleRzSTRzSJ7ElementSTRtzlufC", (void *)sui_fn_noop_ptr, 0 },
    { "_$sSSySsSnySS5IndexVGcig", (void *)sui_fn_noop_ptr, 0 },
    { "_$sSY8rawValue03RawB0QzvgTj", (void *)sui_fn_noop_ptr, 0 },
    { "_$sSY8rawValue03RawB0QzvgTq", (void *)sui_fn_noop_ptr, 0 },
    { "_$sSY8rawValuexSg03RawB0Qz_tcfCTj", (void *)sui_fn_noop_ptr, 0 },
    { "_$sSY8rawValuexSg03RawB0Qz_tcfCTq", (void *)sui_fn_noop_ptr, 0 },
    { "_$sSYsSERzSi8RawValueSYRtzrlE6encode2toys7Encoder_p_tKF", (void *)sui_fn_noop_ptr, 0 },
    { "_$sSYsSeRzSi8RawValueSYRtzrlE4fromxs7Decoder_p_tKcfC", (void *)sui_fn_noop_ptr, 0 },
    { "_$sSa034_makeUniqueAndReserveCapacityIfNotB0yyFyXl_Ts5", (void *)sui_fn_noop_ptr, 0 },
    { "_$sSa10FoundationE34_conditionallyBridgeFromObjectiveC_6resultSbSo7NSArrayC_SayxGSgztFZ", (void *)sui_fn_noop_ptr, 0 },
    { "_$sSa10FoundationE36_unconditionallyBridgeFromObjectiveCySayxGSo7NSArrayCSgFZ", (void *)sui_fn_noop_ptr, 0 },
    { "_$sSa16_createNewBuffer14bufferIsUnique15minimumCapacity13growForAppendySb_SiSbtFyXl_Ts5", (void *)sui_fn_noop_ptr, 0 },
    { "_$sSa28_allocateBufferUninitialized15minimumCapacitys06_ArrayB0VyxGSi_tFZ", (void *)sui_fn_noop_ptr, 0 },
    { "_$sSa37_appendElementAssumeUniqueAndCapacity_03newB0ySi_xntFyXl_Ts5", (void *)sui_fn_noop_ptr, 0 },
    { "_$sSb10FoundationE19_bridgeToObjectiveCSo8NSNumberCyF", (void *)sui_fn_noop_ptr, 0 },
    { "_$sSbSQsWP", (void *)sui_fn_noop_ptr, 0 },
    { "_$sScA15unownedExecutorScevgTj", (void *)sui_fn_noop_ptr, 0 },
    { "_$sScM6sharedScMvgZ", (void *)sui_fn_zero, 0 },
    { "_$sScMScAsMc", (void *)g_sui_witness_tbl, 1 },
    { "_$sScP13userInitiatedScPvgZ", (void *)sui_fn_zero, 0 },
    { "_$sScP8rawValues5UInt8Vvg", (void *)sui_fn_zero, 0 },
    { "_$sScT6cancelyyF", (void *)sui_fn_noop_ptr, 0 },
    { "_$sScTss5NeverORs_rlE5valuexvg", (void *)sui_fn_zero, 0 },
    { "_$sScTss5NeverORs_rlE5valuexvgTu", (void *)sui_fn_noop_ptr, 0 },
    { "_$sScTss5NeverORszABRs_rlE11isCancelledSbvgZ", (void *)sui_fn_zero, 0 },
    { "_$sScTss5NeverORszABRs_rlE5sleep11nanosecondsys6UInt64V_tYaKFZ", (void *)sui_fn_noop_ptr, 0 },
    { "_$sScTss5NeverORszABRs_rlE5sleep11nanosecondsys6UInt64V_tYaKFZTu", (void *)sui_fn_noop_ptr, 0 },
    { "_$sSd11descriptionSSvg", (void *)sui_fn_zero, 0 },
    { "_$sSh15minimumCapacityShyxGSi_tcfC", (void *)sui_fn_noop_ptr, 0 },
    { "_$sSi10Foundation18_FormatSpecifiableAAWP", (void *)sui_fn_noop_ptr, 0 },
    { "_$sSi10FoundationE19_bridgeToObjectiveCSo8NSNumberCyF", (void *)sui_fn_noop_ptr, 0 },
    { "_$sSiSHsWP", (void *)sui_fn_noop_ptr, 0 },
    { "_$sSiSQsWP", (void *)sui_fn_noop_ptr, 0 },
    { "_$sSiSxsWP", (void *)sui_fn_noop_ptr, 0 },
    { "_$sSnyxGSksSxRzSZ6StrideRpzrlMc", (void *)g_sui_witness_tbl, 1 },
    { "_$sSo12CGContextRefa12CoreGraphicsE4draw_2in8byTilingySo07CGImageB0a_So6CGRectVSbtF", (void *)sui_fn_noop_ptr, 0 },
    { "_$sSo13os_log_type_ta0A0E5faultABvgZ", (void *)sui_fn_zero, 0 },
    { "_$sSo13os_log_type_ta0A0E7defaultABvgZ", (void *)sui_fn_zero, 0 },
    { "_$sSo16CAFrameRateRangeV10QuartzCoreE7minimum7maximum9preferredABSf_S2fSgtcfC", (void *)sui_fn_noop_ptr, 0 },
    { "_$sSo16CGMutablePathRefa12CoreGraphicsE03addB0_9transformySo06CGPathC0a_So17CGAffineTransformVtF", (void *)sui_fn_noop_ptr, 0 },
    { "_$sSo16CGMutablePathRefa12CoreGraphicsE7addRect_9transformySo6CGRectV_So17CGAffineTransformVtF", (void *)sui_fn_noop_ptr, 0 },
    { "_$sSo17OS_dispatch_queueC8DispatchE10AttributesV10concurrentAEvgZ", (void *)sui_fn_zero, 0 },
    { "_$sSo17OS_dispatch_queueC8DispatchE10AttributesVMa", (void *)sui_ma_generic, 0 },
    { "_$sSo17OS_dispatch_queueC8DispatchE10AttributesVMn", (void *)&g_sui_meta_generic, 1 },
    { "_$sSo17OS_dispatch_queueC8DispatchE10AttributesVs10SetAlgebraACMc", (void *)g_sui_witness_tbl, 1 },
    { "_$sSo17OS_dispatch_queueC8DispatchE10asyncAfter8deadline3qos5flags7executeyAC0D4TimeV_AC0D3QoSVAC0D13WorkItemFlagsVyyXBtF", (void *)sui_fn_noop_ptr, 0 },
    { "_$sSo17OS_dispatch_queueC8DispatchE10asyncAfter8deadline7executeyAC0D4TimeV_AC0D8WorkItemCtF", (void *)sui_fn_noop_ptr, 0 },
    { "_$sSo17OS_dispatch_queueC8DispatchE20AutoreleaseFrequencyO7inherityA2EmFWC", (void *)sui_fn_noop_ptr, 0 },
    { "_$sSo17OS_dispatch_queueC8DispatchE20AutoreleaseFrequencyOMa", (void *)sui_ma_generic, 0 },
    { "_$sSo17OS_dispatch_queueC8DispatchE4mainABvgZ", (void *)sui_fn_zero, 0 },
    { "_$sSo17OS_dispatch_queueC8DispatchE5async5group3qos5flags7executeySo0a1_b1_F0CSg_AC0D3QoSVAC0D13WorkItemFlagsVyyXBtF", (void *)sui_fn_noop_ptr, 0 },
    { "_$sSo17OS_dispatch_queueC8DispatchE5label3qos10attributes20autoreleaseFrequency6targetABSS_AC0D3QoSVAbCE10AttributesVAbCE011AutoreleaseI0OABSgtcfC", (void *)sui_fn_noop_ptr, 0 },
    { "_$sSo17OS_dispatch_queueC8DispatchE6global3qosAbC0D3QoSV0G6SClassO_tFZ", (void *)sui_fn_noop_ptr, 0 },
    { "_$sSo18OS_dispatch_sourceC8DispatchE19MemoryPressureEventV7warningAEvgZ", (void *)sui_fn_zero, 0 },
    { "_$sSo18OS_dispatch_sourceC8DispatchE19MemoryPressureEventV8criticalAEvgZ", (void *)sui_fn_zero, 0 },
    { "_$sSo18OS_dispatch_sourceC8DispatchE19MemoryPressureEventVMa", (void *)sui_ma_generic, 0 },
    { "_$sSo18OS_dispatch_sourceC8DispatchE19MemoryPressureEventVMn", (void *)&g_sui_meta_generic, 1 },
    { "_$sSo18OS_dispatch_sourceC8DispatchE19MemoryPressureEventVs10SetAlgebraACMc", (void *)g_sui_witness_tbl, 1 },
    { "_$sSo18OS_dispatch_sourceC8DispatchE24makeMemoryPressureSource9eventMask5queueSo0a1_b1_C15_memorypressure_pAbCE0fG5EventV_So0a1_b1_K0CSgtFZ", (void *)sui_fn_noop_ptr, 0 },
    { "_$sSo18OS_dispatch_sourceP8DispatchE15setEventHandler3qos5flags7handleryAC0D3QoSV_AC0D13WorkItemFlagsVyyXBSgtF", (void *)sui_fn_noop_ptr, 0 },
    { "_$sSo18OS_dispatch_sourceP8DispatchE6cancelyyF", (void *)sui_fn_noop_ptr, 0 },
    { "_$sSo18OS_dispatch_sourceP8DispatchE6resumeyyF", (void *)sui_fn_noop_ptr, 0 },
    { "_$sSo20NSNotificationCenterC10FoundationE9publisher3for6objectAbCE9PublisherVSo0A4Namea_yXlSgtF", (void *)sui_fn_noop_ptr, 0 },
    { "_$sSo21OS_dispatch_semaphoreC8DispatchE4waityyF", (void *)sui_fn_noop_ptr, 0 },
    { "_$sSo21OS_dispatch_semaphoreC8DispatchE6signalSiyF", (void *)sui_fn_noop_ptr, 0 },
    { "_$sSo6CGRectV12CoreGraphicsE16debugDescriptionSSvg", (void *)sui_fn_zero, 0 },
    { "_$sSo6CGRectV12CoreGraphicsE24dictionaryRepresentationABSgSo15CFDictionaryRefa_tcfC", (void *)sui_fn_noop_ptr, 0 },
    { "_$sSo6CGRectV6AppKitE4fill5usingySo22NSCompositingOperationV_tF", (void *)sui_fn_noop_ptr, 0 },
    { "_$sSo6CGSizeV12CoreGraphicsE16debugDescriptionSSvg", (void *)sui_fn_zero, 0 },
    { "_$sSo7CGPointV12CoreGraphicsE16debugDescriptionSSvg", (void *)sui_fn_zero, 0 },
    { "_$sSo7NSImageC6AppKitE24imageLiteralResourceNameABSS_tcfC", (void *)sui_fn_noop_ptr, 0 },
    { "_$sSo7NSSoundC6AppKitE4beepyyFZ", (void *)sui_fn_noop_ptr, 0 },
    { "_$sSo8NSNumberC10FoundationE14integerLiteralABSi_tcfC", (void *)sui_fn_noop_ptr, 0 },
    { "_$sSo8NSObjectC10Foundation27_KeyValueCodingAndObservingACWP", (void *)sui_fn_noop_ptr, 0 },
    { "_$sSo8NSObjectC10ObjectiveCE13_rawHashValue4seedS2i_tF", (void *)sui_fn_noop_ptr, 0 },
    { "_$sSo8NSObjectC10ObjectiveCE2eeoiySbAB_ABtFZ", (void *)sui_fn_noop_ptr, 0 },
    { "_$sSo9OS_os_logC0B0E7defaultABvgZ", (void *)sui_fn_zero, 0 },
    { "_$sSs8UTF8ViewV8distance4from2toSiSS5IndexV_AGtF", (void *)sui_fn_noop_ptr, 0 },
    { "_$sSy10FoundationE18trimmingCharacters2inSSAA12CharacterSetV_tF", (void *)sui_fn_noop_ptr, 0 },
    { "_$sSy10FoundationE20replacingOccurrences2of4with7options5rangeSSqd___qd_0_So22NSStringCompareOptionsVSnySS5IndexVGSgtSyRd__SyRd_0_r0_lF", (void *)sui_fn_noop_ptr, 0 },
    { "_$sSy10FoundationE24localizedStandardCompareySo18NSComparisonResultVqd__SyRd__lF", (void *)sui_fn_noop_ptr, 0 },
    { "_$sSy10FoundationE31localizedCaseInsensitiveCompareySo18NSComparisonResultVqd__SyRd__lF", (void *)sui_fn_noop_ptr, 0 },
    { "_$sSy10FoundationE4data5using20allowLossyConversionAA4DataVSgSSAAE8EncodingV_SbtF", (void *)sui_fn_noop_ptr, 0 },
    { "_$sSy10FoundationE5write2to10atomically8encodingyAA3URLV_SbSSAAE8EncodingVtKF", (void *)sui_fn_noop_ptr, 0 },
    { "_$ss018_bridgeAnyObjectToB0yypyXlSgF", (void *)sui_fn_noop_ptr, 0 },
    { "_$ss042_stdlib_isOSVersionAtLeastOrVariantVersiondE0yBi1_Bw_BwBwBwBwBwtF", (void *)sui_fn_noop_ptr, 0 },
    { "_$ss10SetAlgebraP10isDisjoint4withSbx_tFTq", (void *)sui_fn_noop_ptr, 0 },
    { "_$ss10SetAlgebraP10isSuperset2ofSbx_tFTq", (void *)sui_fn_noop_ptr, 0 },
    { "_$ss10SetAlgebraP11subtractingyxxFTq", (void *)sui_fn_noop_ptr, 0 },
    { "_$ss10SetAlgebraP12intersectionyxxFTq", (void *)sui_fn_noop_ptr, 0 },
    { "_$ss10SetAlgebraP16formIntersectionyyxFTq", (void *)sui_fn_noop_ptr, 0 },
    { "_$ss10SetAlgebraP19symmetricDifferenceyxxnFTq", (void *)sui_fn_noop_ptr, 0 },
    { "_$ss10SetAlgebraP23formSymmetricDifferenceyyxnFTq", (void *)sui_fn_noop_ptr, 0 },
    { "_$ss10SetAlgebraP5unionyxxnFTq", (void *)sui_fn_noop_ptr, 0 },
    { "_$ss10SetAlgebraP6insertySb8inserted_7ElementQz17memberAfterInserttAFnFTq", (void *)sui_fn_noop_ptr, 0 },
    { "_$ss10SetAlgebraP6removey7ElementQzSgAEFTq", (void *)sui_fn_noop_ptr, 0 },
    { "_$ss10SetAlgebraP6update4with7ElementQzSgAFn_tFTq", (void *)sui_fn_noop_ptr, 0 },
    { "_$ss10SetAlgebraP7isEmptySbvgTq", (void *)sui_fn_noop_ptr, 0 },
    { "_$ss10SetAlgebraP8containsySb7ElementQzFTq", (void *)sui_fn_noop_ptr, 0 },
    { "_$ss10SetAlgebraP8isSubset2ofSbx_tFTq", (void *)sui_fn_noop_ptr, 0 },
    { "_$ss10SetAlgebraP8subtractyyxFTq", (void *)sui_fn_noop_ptr, 0 },
    { "_$ss10SetAlgebraP9formUnionyyxnFTq", (void *)sui_fn_noop_ptr, 0 },
    { "_$ss10SetAlgebraPSQTb", (void *)sui_fn_noop_ptr, 0 },
    { "_$ss10SetAlgebraPs25ExpressibleByArrayLiteralTb", (void *)sui_fn_noop_ptr, 0 },
    { "_$ss10SetAlgebraPsEyxqd__ncSTRd__7ElementQyd__ACRtzlufC", (void *)sui_fn_noop_ptr, 0 },
    { "_$ss10SetAlgebraPxycfCTq", (void *)sui_fn_noop_ptr, 0 },
    { "_$ss10SetAlgebraPyxqd__ncSTRd__7ElementQyd__ACRtzlufCTj", (void *)sui_fn_noop_ptr, 0 },
    { "_$ss10SetAlgebraPyxqd__ncSTRd__7ElementQyd__ACRtzlufCTq", (void *)sui_fn_noop_ptr, 0 },
    { "_$ss10_HashTableV11startBucketAB0D0Vvg", (void *)sui_fn_zero, 0 },
    { "_$ss10_HashTableV12previousHole6beforeAB6BucketVAF_tF", (void *)sui_fn_noop_ptr, 0 },
    { "_$ss10_HashTableV8nextHole9atOrAfterAB6BucketVAF_tF", (void *)sui_fn_noop_ptr, 0 },
    { "_$ss10__CocoaSetV12makeIteratorAB0D0CyF", (void *)sui_fn_noop_ptr, 0 },
    { "_$ss10__CocoaSetV5countSivg", (void *)sui_fn_zero, 0 },
    { "_$ss10__CocoaSetV6member3foryXlSgyXl_tF", (void *)sui_fn_noop_ptr, 0 },
    { "_$ss10__CocoaSetV7isEqual2toSbAB_tF", (void *)sui_fn_noop_ptr, 0 },
    { "_$ss10__CocoaSetV8IteratorC4nextyXlSgyF", (void *)sui_fn_noop_ptr, 0 },
    { "_$ss10__CocoaSetV8containsySbyXlF", (void *)sui_fn_noop_ptr, 0 },
    { "_$ss11AnyHashableV13_rawHashValue4seedS2i_tF", (void *)sui_fn_noop_ptr, 0 },
    { "_$ss11AnyHashableV2eeoiySbAB_ABtFZ", (void *)sui_fn_noop_ptr, 0 },
    { "_$ss11AnyHashableVSHsWP", (void *)sui_fn_noop_ptr, 0 },
    { "_$ss11AnyHashableVyABxcSHRzlufC", (void *)sui_fn_noop_ptr, 0 },
    { "_$ss11CommandLineO10unsafeArgvSpySpys4Int8VGSgGvgZ", (void *)sui_fn_zero, 0 },
    { "_$ss11CommandLineO4argcs5Int32VvgZ", (void *)sui_fn_zero, 0 },
    { "_$ss11_SetStorageC4copy8originalAByxGs05__RawaB0C_tFZ", (void *)sui_swift_dict_copy, 0 },
    { "_$ss11_SetStorageC6resize8original8capacity4moveAByxGs05__RawaB0C_SiSbtFZ", (void *)sui_swift_dict_resize, 0 },
    { "_$ss11_SetStorageC7convert_8capacityAByxGs07__CocoaA0V_SitFZ", (void *)sui_swift_dict_convert, 0 },
    { "_$ss11_SetStorageC8allocate8capacityAByxGSi_tFZ", (void *)sui_swift_dict_alloc, 0 },
    { "_$ss11_StringGutsV18foreignScalarAlignySS5IndexVAEF", (void *)sui_fn_noop_ptr, 0 },
    { "_$ss11_StringGutsV27foreignErrorCorrectedScalar10startingAts7UnicodeO0F0V_Si12scalarLengthtSS5IndexV_tF", (void *)sui_fn_noop_ptr, 0 },
    { "_$ss11_StringGutsV4growyySiF", (void *)sui_fn_noop_ptr, 0 },
    { "_$ss11_StringGutsV8copyUTF84intoSiSgSrys5UInt8VG_tF", (void *)sui_fn_noop_ptr, 0 },
    { "_$ss12CaseIterableP8AllCasesAB_SlTn", (void *)sui_fn_noop_ptr, 0 },
    { "_$ss12CaseIterableP8allCases03AllD0QzvgZTq", (void *)sui_fn_noop_ptr, 0 },
    { "_$ss12IdentifiableP2IDAB_SHTn", (void *)sui_fn_noop_ptr, 0 },
    { "_$ss12IdentifiableP2id2IDQzvgTq", (void *)sui_fn_noop_ptr, 0 },
    { "_$ss12_ArrayBufferV19_getElementSlowPathyyXlSiFyXl_Ts5", (void *)sui_fn_noop_ptr, 0 },
    { "_$ss12_ArrayBufferV20_consumeAndCreateNew14bufferIsUnique15minimumCapacity13growForAppendAByxGSb_SiSbtFyXl_Ts5", (void *)sui_fn_noop_ptr, 0 },
    { "_$ss13_StringObjectV10sharedUTF8SRys5UInt8VGvg", (void *)sui_fn_zero, 0 },
    { "_$ss15ContiguousArrayV034_makeUniqueAndReserveCapacityIfNotD0yyFyXl_Ts5", (void *)sui_fn_noop_ptr, 0 },
    { "_$ss15ContiguousArrayV12_endMutationyyFyXl_Ts5", (void *)sui_fn_noop_ptr, 0 },
    { "_$ss15ContiguousArrayV15reserveCapacityyySiFyXl_Ts5", (void *)sui_fn_noop_ptr, 0 },
    { "_$ss15ContiguousArrayV28_allocateBufferUninitialized15minimumCapacitys01_abD0VyxGSi_tFZ", (void *)sui_swift_array_alloc, 0 },
    { "_$ss15ContiguousArrayV36_reserveCapacityAssumingUniqueBuffer8oldCountySi_tFyXl_Ts5", (void *)sui_fn_noop_ptr, 0 },
    { "_$ss15ContiguousArrayV37_appendElementAssumeUniqueAndCapacity_03newD0ySi_xntFyXl_Ts5", (void *)sui_fn_noop_ptr, 0 },
    { "_$ss15_print_unlockedyyx_q_zts16TextOutputStreamR_r0_lF", (void *)sui_fn_noop_ptr, 0 },
    { "_$ss17__CocoaDictionaryV12makeIteratorAB0D0CyF", (void *)sui_fn_noop_ptr, 0 },
    { "_$ss17__CocoaDictionaryV5countSivg", (void *)sui_fn_zero, 0 },
    { "_$ss17__CocoaDictionaryV6lookupyyXlSgyXlF", (void *)sui_fn_zero, 0 },
    { "_$ss17__CocoaDictionaryV8IteratorC4nextyXl3key_yXl5valuetSgyF", (void *)sui_fn_zero, 0 },
    { "_$ss17_assertionFailure__4file4line5flagss5NeverOs12StaticStringV_SSAHSus6UInt32VtF", (void *)sui_fn_noop_ptr, 0 },
    { "_$ss17_bridgeCocoaArrayySayxGyXllF", (void *)sui_fn_noop_ptr, 0 },
    { "_$ss18_CocoaArrayWrapperV8endIndexSivg", (void *)sui_fn_zero, 0 },
    { "_$ss18_DictionaryStorageC4copy8originalAByxq_Gs05__RawaB0C_tFZ", (void *)sui_swift_dict_copy, 0 },
    { "_$ss18_DictionaryStorageC6resize8original8capacity4moveAByxq_Gs05__RawaB0C_SiSbtFZ", (void *)sui_swift_dict_resize, 0 },
    { "_$ss18_DictionaryStorageC7convert_8capacityAByxq_Gs07__CocoaA0V_SitFZ", (void *)sui_swift_dict_convert, 0 },
    { "_$ss18_DictionaryStorageC8allocate8capacityAByxq_GSi_tFZ", (void *)sui_swift_dict_alloc, 0 },
    { "_$ss20_SwiftNewtypeWrapperPSYTb", (void *)sui_fn_noop_ptr, 0 },
    { "_$ss20_SwiftNewtypeWrapperPs35_HasCustomAnyHashableRepresentationTb", (void *)sui_fn_noop_ptr, 0 },
    { "_$ss20_SwiftNewtypeWrapperPsSHRzSH8RawValueSYRpzrlE20_toCustomAnyHashables0hI0VSgyF", (void *)sui_fn_noop_ptr, 0 },
    { "_$ss21_ObjectiveCBridgeableP016_forceBridgeFromA1C_6resulty01_A5CTypeQz_xSgztFZTq", (void *)sui_fn_noop_ptr, 0 },
    { "_$ss21_ObjectiveCBridgeableP024_conditionallyBridgeFromA1C_6resultSb01_A5CTypeQz_xSgztFZTq", (void *)sui_fn_noop_ptr, 0 },
    { "_$ss21_ObjectiveCBridgeableP026_unconditionallyBridgeFromA1Cyx01_A5CTypeQzSgFZTq", (void *)sui_fn_noop_ptr, 0 },
    { "_$ss21_ObjectiveCBridgeableP09_bridgeToA1C01_A5CTypeQzyFTq", (void *)sui_fn_noop_ptr, 0 },
    { "_$ss22KeyedDecodingContainerV15decodeIfPresent_6forKeySSSgSSm_xtKF", (void *)sui_fn_noop_ptr, 0 },
    { "_$ss22KeyedDecodingContainerV15decodeIfPresent_6forKeySbSgSbm_xtKF", (void *)sui_fn_noop_ptr, 0 },
    { "_$ss22KeyedDecodingContainerV15decodeIfPresent_6forKeySdSgSdm_xtKF", (void *)sui_fn_noop_ptr, 0 },
    { "_$ss22KeyedDecodingContainerV15decodeIfPresent_6forKeySfSgSfm_xtKF", (void *)sui_fn_noop_ptr, 0 },
    { "_$ss22KeyedDecodingContainerV15decodeIfPresent_6forKeySiSgSim_xtKF", (void *)sui_fn_noop_ptr, 0 },
    { "_$ss22KeyedDecodingContainerV15decodeIfPresent_6forKeyqd__Sgqd__m_xtKSeRd__lF", (void *)sui_fn_noop_ptr, 0 },
    { "_$ss22KeyedDecodingContainerV6decode_6forKeyS2Sm_xtKF", (void *)sui_fn_noop_ptr, 0 },
    { "_$ss22KeyedDecodingContainerV6decode_6forKeyS2im_xtKF", (void *)sui_fn_noop_ptr, 0 },
    { "_$ss22KeyedDecodingContainerV6decode_6forKeyS2um_xtKF", (void *)sui_fn_noop_ptr, 0 },
    { "_$ss22KeyedDecodingContainerV6decode_6forKeyqd__qd__m_xtKSeRd__lF", (void *)sui_fn_noop_ptr, 0 },
    { "_$ss22KeyedDecodingContainerVMn", (void *)&g_sui_meta_generic, 1 },
    { "_$ss22KeyedEncodingContainerV15encodeIfPresent_6forKeyySSSg_xtKF", (void *)sui_fn_noop_ptr, 0 },
    { "_$ss22KeyedEncodingContainerV15encodeIfPresent_6forKeyySbSg_xtKF", (void *)sui_fn_noop_ptr, 0 },
    { "_$ss22KeyedEncodingContainerV15encodeIfPresent_6forKeyySdSg_xtKF", (void *)sui_fn_noop_ptr, 0 },
    { "_$ss22KeyedEncodingContainerV15encodeIfPresent_6forKeyySfSg_xtKF", (void *)sui_fn_noop_ptr, 0 },
    { "_$ss22KeyedEncodingContainerV15encodeIfPresent_6forKeyySiSg_xtKF", (void *)sui_fn_noop_ptr, 0 },
    { "_$ss22KeyedEncodingContainerV15encodeIfPresent_6forKeyyqd__Sg_xtKSERd__lF", (void *)sui_fn_noop_ptr, 0 },
    { "_$ss22KeyedEncodingContainerV6encode_6forKeyySS_xtKF", (void *)sui_fn_noop_ptr, 0 },
    { "_$ss22KeyedEncodingContainerV6encode_6forKeyySi_xtKF", (void *)sui_fn_noop_ptr, 0 },
    { "_$ss22KeyedEncodingContainerV6encode_6forKeyySu_xtKF", (void *)sui_fn_noop_ptr, 0 },
    { "_$ss22KeyedEncodingContainerV6encode_6forKeyyqd___xtKSERd__lF", (void *)sui_fn_noop_ptr, 0 },
    { "_$ss22KeyedEncodingContainerVMn", (void *)&g_sui_meta_generic, 1 },
    { "_$ss22_ContiguousArrayBufferV20_consumeAndCreateNew14bufferIsUnique15minimumCapacity13growForAppendAByxGSb_SiSbtFyXl_Ts5", (void *)sui_fn_noop_ptr, 0 },
    { "_$ss22_minimumMergeRunLengthyS2iF", (void *)sui_fn_noop_ptr, 0 },
    { "_$ss23CustomStringConvertibleP11descriptionSSvgTj", (void *)sui_fn_noop_ptr, 0 },
    { "_$ss23CustomStringConvertibleP11descriptionSSvgTq", (void *)sui_fn_noop_ptr, 0 },
    { "_$ss25ExpressibleByArrayLiteralP05arrayD0x0cD7ElementQzd_tcfCTq", (void *)sui_fn_noop_ptr, 0 },
    { "_$ss26DefaultStringInterpolationVs16TextOutputStreamsWP", (void *)sui_fn_noop_ptr, 0 },
    { "_$ss26_stdlib_isOSVersionAtLeastyBi1_Bw_BwBwtF", (void *)sui_fn_noop_ptr, 0 },
    { "_$ss27_stringCompareWithSmolCheck__9expectingSbs11_StringGutsV_ADs01_G16ComparisonResultOtF", (void *)sui_string_compare_with_smol_check, 0 },
    { "_$ss28CustomDebugStringConvertibleP16debugDescriptionSSvgTq", (void *)sui_fn_noop_ptr, 0 },
    { "_$ss28__ContiguousArrayStorageBaseC17staticElementTypeypXpvgTj", (void *)sui_fn_noop_ptr, 0 },
    { "_$ss35_HasCustomAnyHashableRepresentationP03_tobcD0s0cD0VSgyFTq", (void *)sui_fn_noop_ptr, 0 },
    { "_$ss38_bridgeAnythingNonVerbatimToObjectiveCyyXlxnlF", (void *)sui_fn_noop_ptr, 0 },
    { "_$ss50ELEMENT_TYPE_OF_SET_VIOLATES_HASHABLE_REQUIREMENTSys5NeverOypXpF", (void *)sui_fn_noop_ptr, 0 },
    { "_$ss53KEY_TYPE_OF_DICTIONARY_VIOLATES_HASHABLE_REQUIREMENTSys5NeverOypXpF", (void *)sui_fn_noop_ptr, 0 },
    { "_$ss5ErrorP10FoundationE20localizedDescriptionSSvg", (void *)sui_fn_zero, 0 },
    { "_$ss5ErrorWS", (void *)sui_fn_noop_ptr, 0 },
    { "_$ss5Int32V10FoundationE10truncatingABSo8NSNumberCh_tcfC", (void *)sui_fn_noop_ptr, 0 },
    { "_$ss5Int32VSHsWP", (void *)sui_fn_noop_ptr, 0 },
    { "_$ss5Int32Vs23CustomStringConvertiblesWP", (void *)sui_fn_noop_ptr, 0 },
    { "_$ss5NeverOs5ErrorsWP", (void *)sui_fn_noop_ptr, 0 },
    { "_$ss6HasherV5_hash4seed5bytes5countS2i_s6UInt64VSitFZ", (void *)sui_hasher_hash_bytes, 0 },
    { "_$ss6HasherV5_hash4seed_S2i_s6UInt64VtFZ", (void *)sui_hasher_hash_u64, 0 },
    { "_$ss6HasherV5_seedABSi_tcfC", (void *)sui_fn_noop_ptr, 0 },
    { "_$ss6HasherV8_combineyySuF", (void *)sui_fn_noop_ptr, 0 },
    { "_$ss6HasherV8_combineyys5UInt8VF", (void *)sui_fn_noop_ptr, 0 },
    { "_$ss6HasherV8_combineyys6UInt32VF", (void *)sui_fn_noop_ptr, 0 },
    { "_$ss6HasherV8_combineyys6UInt64VF", (void *)sui_fn_noop_ptr, 0 },
    { "_$ss6HasherV9_finalizeSiyF", (void *)sui_fn_noop_ptr, 0 },
    { "_$ss6UInt32V10FoundationE10truncatingABSo8NSNumberCh_tcfC", (void *)sui_fn_noop_ptr, 0 },
    { "_$ss6UInt32VSHsWP", (void *)sui_fn_noop_ptr, 0 },
    { "_$ss6UInt32Vs23CustomStringConvertiblesWP", (void *)sui_fn_noop_ptr, 0 },
    { "_$ss7DecoderP9container7keyedBys22KeyedDecodingContainerVyqd__Gqd__m_tKs9CodingKeyRd__lFTj", (void *)sui_fn_noop_ptr, 0 },
    { "_$ss7EncoderP9container7keyedBys22KeyedEncodingContainerVyqd__Gqd__m_ts9CodingKeyRd__lFTj", (void *)sui_fn_noop_ptr, 0 },
    { "_$ss7UnicodeO6ScalarV10PropertiesV11isUppercaseSbvg", (void *)sui_fn_zero, 0 },
    { "_$ss7UnicodeO6ScalarV10PropertiesV7isCasedSbvg", (void *)sui_fn_zero, 0 },
    { "_$ss7UnicodeO6ScalarV10PropertiesVMa", (void *)sui_ma_generic, 0 },
    { "_$ss7UnicodeO6ScalarV10propertiesAD10PropertiesVvg", (void *)sui_fn_zero, 0 },
    { "_$ss9CodingKeyMp", (void *)g_sui_witness_tbl, 1 },
    { "_$ss9CodingKeyP11stringValueSSvgTq", (void *)sui_fn_noop_ptr, 0 },
    { "_$ss9CodingKeyP11stringValuexSgSS_tcfCTq", (void *)sui_fn_noop_ptr, 0 },
    { "_$ss9CodingKeyP8intValueSiSgvgTq", (void *)sui_fn_noop_ptr, 0 },
    { "_$ss9CodingKeyP8intValuexSgSi_tcfCTq", (void *)sui_fn_noop_ptr, 0 },
    { "_$ss9CodingKeyPs23CustomStringConvertibleTb", (void *)sui_fn_noop_ptr, 0 },
    { "_$ss9CodingKeyPs28CustomDebugStringConvertibleTb", (void *)sui_fn_noop_ptr, 0 },
    { "_$ss9CodingKeyPsE11descriptionSSvg", (void *)sui_fn_zero, 0 },
    { "_$ss9CodingKeyPsE16debugDescriptionSSvg", (void *)sui_fn_zero, 0 },
    { "_$ss9OptionSetMp", (void *)g_sui_witness_tbl, 1 },
    { "_$ss9OptionSetP8rawValuex03RawD0Qz_tcfCTq", (void *)sui_fn_noop_ptr, 0 },
    { "_$ss9OptionSetPSYTb", (void *)sui_fn_noop_ptr, 0 },
    { "_$ss9OptionSetPs0B7AlgebraTb", (void *)sui_fn_noop_ptr, 0 },
    { "_$ss9_typeName_9qualifiedSSypXp_SbtF", (void *)sui_fn_noop_ptr, 0 },
    { "_$sxSgSEsSERzlMc", (void *)g_sui_witness_tbl, 1 },
    { "_$sxSgSHsSHRzlMc", (void *)g_sui_witness_tbl, 1 },
    { "_$sytWV", (void *)g_sui_witness_tbl, 1 },
    { "_$syycWV", (void *)g_sui_witness_tbl, 1 },
    { "__swiftEmptyArrayStorage", (void *)g_sui_witness_tbl, 1 },
    { "__swiftEmptyDictionarySingleton", (void *)g_sui_witness_tbl, 1 },
    { "__swiftEmptySetSingleton", (void *)g_sui_witness_tbl, 1 },
    { "__swift_FORCE_LOAD_$_swiftAVFoundation", (void *)&g_sui_meta_generic, 1 },
    { "__swift_FORCE_LOAD_$_swiftCoreAudio", (void *)&g_sui_meta_generic, 1 },
    { "__swift_FORCE_LOAD_$_swiftCoreFoundation", (void *)&g_sui_meta_generic, 1 },
    { "__swift_FORCE_LOAD_$_swiftCoreImage", (void *)&g_sui_meta_generic, 1 },
    { "__swift_FORCE_LOAD_$_swiftCoreMIDI", (void *)&g_sui_meta_generic, 1 },
    { "__swift_FORCE_LOAD_$_swiftDispatch", (void *)&g_sui_meta_generic, 1 },
    { "__swift_FORCE_LOAD_$_swiftFoundation", (void *)&g_sui_meta_generic, 1 },
    { "__swift_FORCE_LOAD_$_swiftIOKit", (void *)&g_sui_meta_generic, 1 },
    { "__swift_FORCE_LOAD_$_swiftMetal", (void *)&g_sui_meta_generic, 1 },
    { "__swift_FORCE_LOAD_$_swiftOSLog", (void *)&g_sui_meta_generic, 1 },
    { "__swift_FORCE_LOAD_$_swiftObjectiveC", (void *)&g_sui_meta_generic, 1 },
    { "__swift_FORCE_LOAD_$_swiftQuartzCore", (void *)&g_sui_meta_generic, 1 },
    { "__swift_FORCE_LOAD_$_swiftSpatial", (void *)&g_sui_meta_generic, 1 },
    { "__swift_FORCE_LOAD_$_swiftUniformTypeIdentifiers", (void *)&g_sui_meta_generic, 1 },
    { "__swift_FORCE_LOAD_$_swiftXPC", (void *)&g_sui_meta_generic, 1 },
    { "__swift_FORCE_LOAD_$_swift_Builtin_float", (void *)&g_sui_meta_generic, 1 },
    { "__swift_FORCE_LOAD_$_swiftos", (void *)&g_sui_meta_generic, 1 },
    { "__swift_FORCE_LOAD_$_swiftsimd", (void *)&g_sui_meta_generic, 1 },
    { "__swift_stdlib_reportUnimplementedInitializer", (void *)sui_fn_noop_ptr, 0 },
};

#if defined(_M_AMD64) || defined(_M_X64) || defined(__x86_64__)
static cm_u8 *g_sui_hasher_stubs = NULL;
static void *sui_get_sysv_hasher_stub(const char *sym_name) {
    if (!g_sui_hasher_stubs) {
        g_sui_hasher_stubs = (cm_u8 *)VirtualAlloc(NULL, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
        if (g_sui_hasher_stubs) {
            /* +0: Hasher._seed(seed: rdi) -> indirect out [rax] = rdi */
            static const cm_u8 s_seed[] = {
                0x48, 0x89, 0x38,                               /* mov [rax], rdi */
                0xC3                                            /* ret */
            };
            /* +32: Hasher._finalize() with swiftself r13 -> rax = [r13] */
            static const cm_u8 s_fin[] = {
                0x49, 0x8B, 0x45, 0x00,                         /* mov rax, [r13] */
                0xC3                                            /* ret */
            };
            /* +64: Hasher._combine(rdi) with swiftself r13 -> [r13] = ([r13] ^ rdi) * 0x01000193 */
            static const cm_u8 s_comb[] = {
                0x49, 0x8B, 0x45, 0x00,                         /* mov rax, [r13] */
                0x48, 0x31, 0xF8,                               /* xor rax, rdi */
                0x48, 0x69, 0xC0, 0x93, 0x01, 0x00, 0x01,       /* imul rax, rax, 0x01000193 */
                0x49, 0x89, 0x45, 0x00,                         /* mov [r13], rax */
                0xC3                                            /* ret */
            };
            memcpy(g_sui_hasher_stubs + 0,  s_seed, sizeof(s_seed));
            memcpy(g_sui_hasher_stubs + 32, s_fin,  sizeof(s_fin));
            memcpy(g_sui_hasher_stubs + 64, s_comb, sizeof(s_comb));
        }
    }
    if (!g_sui_hasher_stubs) return NULL;
    if (strcmp(sym_name, "_$ss6HasherV5_seedABSi_tcfC") == 0) return g_sui_hasher_stubs + 0;
    if (strcmp(sym_name, "_$ss6HasherV9_finalizeSiyF") == 0) return g_sui_hasher_stubs + 32;
    if (strcmp(sym_name, "_$ss6HasherV8_combineyySuF") == 0 ||
        strcmp(sym_name, "_$ss6HasherV8_combineyys5UInt8VF") == 0 ||
        strcmp(sym_name, "_$ss6HasherV8_combineyys6UInt32VF") == 0 ||
        strcmp(sym_name, "_$ss6HasherV8_combineyys6UInt64VF") == 0)
        return g_sui_hasher_stubs + 64;
    return NULL;
}
#endif

void *swiftui_shim_resolve_symbol(const char *sym_name, int *out_is_data, const char **out_name) {
    if (!sym_name) return NULL;
#if defined(_M_AMD64) || defined(_M_X64) || defined(__x86_64__)
    {
        void *stub = sui_get_sysv_hasher_stub(sym_name);
        if (stub) {
            if (out_is_data) *out_is_data = 1; /* raw SysV x64 code: bind directly */
            if (out_name)    *out_name    = sym_name;
            return stub;
        }
    }
#endif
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

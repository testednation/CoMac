/*
 * CoMac - Swift ABI runtime for ARM64 guests (clean-room)
 *
 * The x64-era tables in swift_shim.c put a CoMac-private record behind every metadata pointer and
 * answer every instantiation request with one shared default metadata. Apple Silicon Swift code
 * reads metadata itself (kind at +0, value witness table at -8, class InstanceSize at +48, field
 * offset vectors ...), so ARM64 guests get this file instead: metadata and value witness tables in
 * the layout the Swift 5 ABI documents (docs/ABI/TypeMetadata.rst, docs/ABI/Mangling.rst in the
 * Swift repository) and the metadata-instantiation entry points that fill them in.
 *
 * Only symbols listed in g_abi_syms are answered; everything else falls through to the older
 * tables, so x64 guests are unaffected. Host functions reached by the guest:
 *   - value witnesses: plain C functions (x0..x7 -> x0) through the interpreter's host call-through;
 *   - runtime entry points: COXNU_ARM64_ABI_FRAME functions reading and writing guest registers.
 *
 * What is not done yet (each logged when reached): generic metadata instantiation
 * (swift_getGenericMetadata), resilient-superclass class patterns, ObjC registration of classes
 * completed here, generic arguments in mangled names, refcounting of bridge/unknown objects
 * inside value witnesses (they are copied without retain: a leak, never a double free).
 */
#include <windows.h>
#include "darwin_runtime.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define GP(a)   ((cm_u8 *)(cm_usize)(a))
#define GA(p)   ((cm_u64)(cm_usize)(p))

/* ------------------------------------------------------------------------------------------ */
/* ABI structures                                                                              */
/* ------------------------------------------------------------------------------------------ */

/* Value witness table (64-bit guest): 8 witnesses, then the TypeLayout {size, stride, flags, xi}. */
typedef struct abi_vwt {
    cm_u64 fn[8];
    cm_u64 size;
    cm_u64 stride;
    cm_u32 flags;
    cm_u32 xi;
} abi_vwt_t;

#define VW_INIT_BUFFER   0
#define VW_DESTROY       1
#define VW_INIT_COPY     2
#define VW_ASSIGN_COPY   3
#define VW_INIT_TAKE     4
#define VW_ASSIGN_TAKE   5
#define VW_GET_TAG       6
#define VW_STORE_TAG     7

#define VWF_ALIGN_MASK        0x000000FFu
#define VWF_NON_POD           0x00010000u
#define VWF_NON_INLINE        0x00020000u
#define VWF_NON_BITWISE_TAKE  0x00100000u

#define MK_STRUCT      0x200u
#define MK_ENUM        0x201u
#define MK_OPTIONAL    0x202u
#define MK_TUPLE       0x301u
#define MK_EXISTENTIAL 0x303u

/* Pointer-like extra inhabitants: index i is stored as the value i. The claimed count follows
 * Swift's cap (0x7FFFFFFF); values below 4096 are read as inhabitants, because host heap
 * addresses on Windows can lie below 2 GB while no inhabitant index the compiler emits is that
 * large. */
#define XI_PTR_COUNT    0x7FFFFFFFu
#define XI_PTR_READ_MAX 4096u

typedef cm_usize (*abi_fn4_t)(cm_usize, cm_usize, cm_usize, cm_usize);

static const abi_vwt_t *meta_vwt(cm_u64 meta) {
    return meta ? (const abi_vwt_t *)(cm_usize)(*(const cm_u64 *)GP(meta - 8u)) : NULL;
}

/* ------------------------------------------------------------------------------------------ */
/* Guest image lookup and calls                                                                */
/* ------------------------------------------------------------------------------------------ */

static const coxnu_image_t *abi_image_for(cm_u64 addr) {
    coxnu_kernel_t *k = g_coxnu;
    if (!k) return NULL;
    const coxnu_image_t *a = k->active_image;
    if (a && addr >= GA(a->mapped_base) && addr < GA(a->mapped_base) + a->mapped_size) return a;
    for (cm_u32 i = 0; i < k->loaded_image_count; ++i) {
        const coxnu_image_t *m = k->loaded_images[i];
        if (m && addr >= GA(m->mapped_base) && addr < GA(m->mapped_base) + m->mapped_size) return m;
    }
    return a;
}

/* Call a function pointer found in metadata: host witness or guest code. Returns x0; x1 in *x1. */
static cm_u64 abi_call(cm_u64 fn, cm_u64 a0, cm_u64 a1, cm_u64 a2, cm_u64 a3, cm_u64 *x1) {
    if (!fn) return 0;
    if (cm_host_image_contains(fn)) {
        abi_fn4_t h = (abi_fn4_t)(cm_usize)fn;
        if (x1) *x1 = 0;
        return (cm_u64)h((cm_usize)a0, (cm_usize)a1, (cm_usize)a2, (cm_usize)a3);
    }
    cm_u64 args[8] = { a0, a1, a2, a3, 0, 0, 0, 0 };
    cm_u64 pair[2] = { 0, 0 };
    cm_u64 r = coxnu_arm64_call_swift(g_coxnu, abi_image_for(fn), (void *)(cm_usize)fn, args, 0, 0, pair);
    if (x1) *x1 = pair[1];
    return r;
}

static const cm_u8 *rel32(const void *field) {
    cm_i32 off;
    memcpy(&off, field, 4);
    return off ? (const cm_u8 *)field + off : NULL;
}

static cm_u32 rd32(const void *p) { cm_u32 v; memcpy(&v, p, 4); return v; }

/* ------------------------------------------------------------------------------------------ */
/* Single-payload enum tags (shared by the host witnesses and the *Generic entry points)       */
/* ------------------------------------------------------------------------------------------ */

static cm_u32 tag_bytes_for(cm_u64 size, cm_u32 empty_cases) {
    if (empty_cases == 0) return 0;
    cm_u32 num_tags;
    if (size >= 4) {
        num_tags = 2;
    } else {
        cm_u32 bits = (cm_u32)size * 8u;
        cm_u32 cases_per_tag = 1u << bits;
        num_tags = 1u + (empty_cases + cases_per_tag - 1u) / cases_per_tag;
    }
    return num_tags <= 1 ? 0 : num_tags < 256 ? 1 : num_tags < 65536 ? 2 : 4;
}

static cm_u32 load_n(const cm_u8 *p, cm_u32 n) {
    cm_u32 v = 0;
    memcpy(&v, p, n > 4 ? 4 : n);
    return v;
}

static void store_n(cm_u8 *p, cm_u32 v, cm_u32 n) {
    memcpy(p, &v, n > 4 ? 4 : n);
}

typedef cm_u32 (*xi_get_fn)(const void *ctx, cm_u8 *value, cm_u32 xi);
typedef void   (*xi_store_fn)(const void *ctx, cm_u8 *value, cm_u32 which, cm_u32 xi);

static cm_u32 sp_get_tag(cm_u8 *v, cm_u32 empty, cm_u64 size, cm_u32 xi, xi_get_fn get, const void *ctx) {
    if (empty == 0) return 0;
    if (empty > xi) {
        cm_u32 ntb = tag_bytes_for(size, empty - xi);
        if (ntb) {
            cm_u32 extra = load_n(v + size, ntb);
            if (extra) {
                cm_u32 from_extra = size >= 4 ? 0 : (extra - 1u) << ((cm_u32)size * 8u);
                cm_u32 from_value = size ? load_n(v, (cm_u32)size) : 0;
                return (from_extra | from_value) + xi + 1u;
            }
        }
    }
    if (xi > 0 && get) return get(ctx, v, xi);
    return 0;
}

static void sp_store_tag(cm_u8 *v, cm_u32 which, cm_u32 empty, cm_u64 size, cm_u32 xi,
                         xi_store_fn store, const void *ctx) {
    cm_u32 ntb = empty > xi ? tag_bytes_for(size, empty - xi) : 0;
    if (which <= xi) {
        if (ntb) store_n(v + size, 0, ntb);
        if (which == 0) return;
        if (store) store(ctx, v, which, xi);
        return;
    }
    cm_u32 npi = which - 1u - xi;
    cm_u32 extra, payload_index;
    if (size >= 4) {
        extra = 1;
        payload_index = npi;
    } else {
        cm_u32 bits = (cm_u32)size * 8u;
        extra = 1u + (npi >> bits);
        payload_index = bits ? (npi & ((1u << bits) - 1u)) : 0;
    }
    if (size) {
        memset(v, 0, (size_t)size);
        store_n(v, payload_index, (cm_u32)size);
    }
    if (ntb) store_n(v + size, extra, ntb);
}

/* Built-in extra-inhabitant encodings */
static cm_u32 xi_ptr_get(const void *ctx, cm_u8 *v, cm_u32 xi) {
    cm_u32 word = *(const cm_u32 *)ctx;
    cm_u64 w;
    memcpy(&w, v + word * 8u, 8);
    if (w < XI_PTR_READ_MAX && w < xi) return (cm_u32)w + 1u;
    return 0;
}
static void xi_ptr_store(const void *ctx, cm_u8 *v, cm_u32 which, cm_u32 xi) {
    (void)xi;
    cm_u32 word = *(const cm_u32 *)ctx;
    cm_u64 w = (cm_u64)(which - 1u);
    memcpy(v + word * 8u, &w, 8);
}
static cm_u32 xi_bool_get(const void *ctx, cm_u8 *v, cm_u32 xi) {
    (void)ctx;
    return (v[0] >= 2u && (cm_u32)(v[0] - 2u) < xi) ? (cm_u32)(v[0] - 2u) + 1u : 0;
}
static void xi_bool_store(const void *ctx, cm_u8 *v, cm_u32 which, cm_u32 xi) {
    (void)ctx; (void)xi;
    v[0] = (cm_u8)(which - 1u + 2u);
}

/* ------------------------------------------------------------------------------------------ */
/* Host value witnesses: (dest, src, self) -> dest, (obj, self), tag (value, n, self)         */
/* ------------------------------------------------------------------------------------------ */

static cm_u64 self_size(cm_usize self) { const abi_vwt_t *w = meta_vwt(self); return w ? w->size : 0; }
static cm_u32 self_xi(cm_usize self)   { const abi_vwt_t *w = meta_vwt(self); return w ? w->xi : 0; }

/* POD */
static cm_usize w_pod_copy(cm_usize d, cm_usize s, cm_usize self, cm_usize u) {
    (void)u;
    if (d != s) memmove((void *)d, (const void *)s, (size_t)self_size(self));
    return d;
}
static cm_usize w_noop(cm_usize o, cm_usize self, cm_usize a, cm_usize b) {
    (void)o; (void)self; (void)a; (void)b;
    return 0;
}
static cm_usize w_pod_gettag(cm_usize v, cm_usize n, cm_usize self, cm_usize u) {
    (void)u;
    return sp_get_tag((cm_u8 *)v, (cm_u32)n, self_size(self), 0, NULL, NULL);
}
static cm_usize w_pod_storetag(cm_usize v, cm_usize which, cm_usize n, cm_usize self) {
    sp_store_tag((cm_u8 *)v, (cm_u32)which, (cm_u32)n, self_size(self), 0, NULL, NULL);
    return 0;
}
/* Bool: 254 extra inhabitants (2..255) */
static cm_usize w_bool_gettag(cm_usize v, cm_usize n, cm_usize self, cm_usize u) {
    (void)u;
    return sp_get_tag((cm_u8 *)v, (cm_u32)n, 1, self_xi(self), xi_bool_get, NULL);
}
static cm_usize w_bool_storetag(cm_usize v, cm_usize which, cm_usize n, cm_usize self) {
    sp_store_tag((cm_u8 *)v, (cm_u32)which, (cm_u32)n, 1, self_xi(self), xi_bool_store, NULL);
    return 0;
}

/* Pointer-word extra inhabitants at word 0, 1 or 3 */
static const cm_u32 g_w0 = 0, g_w1 = 1, g_w3 = 3;
#define DEF_PTR_TAG(W)                                                                            \
    static cm_usize w_ptr##W##_gettag(cm_usize v, cm_usize n, cm_usize self, cm_usize u) {          \
        (void)u;                                                                                  \
        return sp_get_tag((cm_u8 *)v, (cm_u32)n, self_size(self), self_xi(self), xi_ptr_get, &g_w##W); \
    }                                                                                             \
    static cm_usize w_ptr##W##_storetag(cm_usize v, cm_usize which, cm_usize n, cm_usize self) {    \
        sp_store_tag((cm_u8 *)v, (cm_u32)which, (cm_u32)n, self_size(self), self_xi(self),        \
                     xi_ptr_store, &g_w##W);                                                      \
        return 0;                                                                                 \
    }
DEF_PTR_TAG(0)
DEF_PTR_TAG(1)
DEF_PTR_TAG(3)

/* Native Swift object reference (Builtin.NativeObject) */
static cm_usize w_native_copy(cm_usize d, cm_usize s, cm_usize self, cm_usize u) {
    (void)self; (void)u;
    void *o = *(void **)s;
    cm_swift_retain(o);
    *(void **)d = o;
    return d;
}
static cm_usize w_native_assign_copy(cm_usize d, cm_usize s, cm_usize self, cm_usize u) {
    (void)self; (void)u;
    void *o = *(void **)s;
    void *old = *(void **)d;
    cm_swift_retain(o);
    *(void **)d = o;
    cm_swift_release(old);
    return d;
}
static cm_usize w_native_destroy(cm_usize o, cm_usize self, cm_usize a, cm_usize b) {
    (void)self; (void)a; (void)b;
    cm_swift_release(*(void **)o);
    return 0;
}
static cm_usize w_native_assign_take(cm_usize d, cm_usize s, cm_usize self, cm_usize u) {
    (void)self; (void)u;
    void *old = *(void **)d;
    *(void **)d = *(void **)s;
    cm_swift_release(old);
    return d;
}

/* Thick function: {fn, context}, the context is a native object */
static cm_usize w_thick_copy(cm_usize d, cm_usize s, cm_usize self, cm_usize u) {
    (void)self; (void)u;
    memmove((void *)d, (const void *)s, 16);
    cm_swift_retain(((void **)d)[1]);
    return d;
}
static cm_usize w_thick_destroy(cm_usize o, cm_usize self, cm_usize a, cm_usize b) {
    (void)self; (void)a; (void)b;
    cm_swift_release(((void **)o)[1]);
    return 0;
}
static cm_usize w_thick_assign_copy(cm_usize d, cm_usize s, cm_usize self, cm_usize u) {
    void *old = ((void **)d)[1];
    w_thick_copy(d, s, self, u);
    cm_swift_release(old);
    return d;
}
static cm_usize w_thick_assign_take(cm_usize d, cm_usize s, cm_usize self, cm_usize u) {
    (void)self; (void)u;
    void *old = ((void **)d)[1];
    memmove((void *)d, (const void *)s, 16);
    cm_swift_release(old);
    return d;
}

/* Opaque existential (Any, and the box inside AnyHashable): 3-word buffer + metadata at word 3 */
static cm_usize w_any_copy(cm_usize d, cm_usize s, cm_usize self, cm_usize u) {
    (void)u;
    cm_u64 *src = (cm_u64 *)s, *dst = (cm_u64 *)d;
    cm_u64 meta = src[3];
    size_t total = (size_t)self_size(self);
    if (!meta) { memmove(dst, src, total); return d; }
    const abi_vwt_t *w = meta_vwt(meta);
    memmove(dst + 3, src + 3, total - 24u);
    if (!w || (w->flags & VWF_NON_INLINE)) {
        dst[0] = src[0];
        cm_swift_retain((void *)(cm_usize)src[0]);
    } else {
        abi_call(w->fn[VW_INIT_COPY], GA(dst), GA(src), meta, 0, NULL);
    }
    return d;
}
static cm_usize w_any_destroy(cm_usize o, cm_usize self, cm_usize a, cm_usize b) {
    (void)self; (void)a; (void)b;
    cm_u64 *v = (cm_u64 *)o;
    cm_u64 meta = v[3];
    if (!meta) return 0;
    const abi_vwt_t *w = meta_vwt(meta);
    if (!w || (w->flags & VWF_NON_INLINE)) cm_swift_release((void *)(cm_usize)v[0]);
    else abi_call(w->fn[VW_DESTROY], GA(v), meta, 0, 0, NULL);
    return 0;
}
static cm_usize w_any_assign_copy(cm_usize d, cm_usize s, cm_usize self, cm_usize u) {
    if (d == s) return d;
    w_any_destroy(d, self, 0, 0);
    return w_any_copy(d, s, self, u);
}
static cm_usize w_any_assign_take(cm_usize d, cm_usize s, cm_usize self, cm_usize u) {
    (void)u;
    if (d == s) return d;
    w_any_destroy(d, self, 0, 0);
    memmove((void *)d, (const void *)s, (size_t)self_size(self));
    return d;
}

/* ------------------------------------------------------------------------------------------ */
/* Built-in types                                                                              */
/* ------------------------------------------------------------------------------------------ */

enum { WC_POD, WC_BOOL, WC_NATIVE, WC_UNKNOWN, WC_STRING, WC_ANY, WC_THICK };

typedef struct abi_builtin {
    const char *sym;        /* exported symbol (Mach-O spelling, leading underscore) */
    const char *name;       /* type name for the synthetic descriptor, NULL for none */
    const char *module;
    cm_u32      kind;       /* metadata kind, 0 for a value-witness-table-only export */
    cm_u32      size;
    cm_u32      align_mask;
    cm_u32      wclass;
    cm_u32      xi;
    cm_u32      word2_lo;   /* existential flags */
} abi_builtin_t;

/* Sizes and extra inhabitants of the 64-bit Apple platforms' standard library types. */
static const abi_builtin_t g_builtins[] = {
    /* value witness tables only */
    { "_$sBOWV",     NULL, NULL, 0, 8, 7, WC_UNKNOWN, XI_PTR_COUNT, 0 },
    { "_$sBbWV",     NULL, NULL, 0, 8, 7, WC_UNKNOWN, XI_PTR_COUNT, 0 },
    { "_$sBi32_WV",  NULL, NULL, 0, 4, 3, WC_POD, 0, 0 },
    { "_$sBi64_WV",  NULL, NULL, 0, 8, 7, WC_POD, 0, 0 },
    { "_$sBi8_WV",   NULL, NULL, 0, 1, 0, WC_POD, 0, 0 },
    { "_$sBoWV",     NULL, NULL, 0, 8, 7, WC_NATIVE, XI_PTR_COUNT, 0 },
    { "_$sytWV",     NULL, NULL, 0, 0, 0, WC_POD, 0, 0 },
    { "_$syycWV",    NULL, NULL, 0, 16, 7, WC_THICK, XI_PTR_COUNT, 0 },
    /* standard library structs */
    { "_$sSiN",      "Int",     "Swift", MK_STRUCT, 8, 7, WC_POD, 0, 0 },
    { "_$sSuN",      "UInt",    "Swift", MK_STRUCT, 8, 7, WC_POD, 0, 0 },
    { "_$sSbN",      "Bool",    "Swift", MK_STRUCT, 1, 0, WC_BOOL, 254, 0 },
    { "_$sSdN",      "Double",  "Swift", MK_STRUCT, 8, 7, WC_POD, 0, 0 },
    { "_$sSfN",      "Float",   "Swift", MK_STRUCT, 4, 3, WC_POD, 0, 0 },
    { "_$ss4Int8VN", "Int8",    "Swift", MK_STRUCT, 1, 0, WC_POD, 0, 0 },
    { "_$ss5Int16VN","Int16",   "Swift", MK_STRUCT, 2, 1, WC_POD, 0, 0 },
    { "_$ss5Int32VN","Int32",   "Swift", MK_STRUCT, 4, 3, WC_POD, 0, 0 },
    { "_$ss5Int64VN","Int64",   "Swift", MK_STRUCT, 8, 7, WC_POD, 0, 0 },
    { "_$ss5UInt8VN","UInt8",   "Swift", MK_STRUCT, 1, 0, WC_POD, 0, 0 },
    { "_$ss6UInt16VN","UInt16", "Swift", MK_STRUCT, 2, 1, WC_POD, 0, 0 },
    { "_$ss6UInt32VN","UInt32", "Swift", MK_STRUCT, 4, 3, WC_POD, 0, 0 },
    { "_$ss6UInt64VN","UInt64", "Swift", MK_STRUCT, 8, 7, WC_POD, 0, 0 },
    { "_$s12CoreGraphics7CGFloatVN", "CGFloat", "CoreGraphics", MK_STRUCT, 8, 7, WC_POD, 0, 0 },
    /* Foundation.URL (macOS 14 overlay): struct URL { var _url: NSURL } */
    { "_$s10Foundation3URLVN", "URL", "Foundation", MK_STRUCT, 8, 7, WC_UNKNOWN, XI_PTR_COUNT, 0 },
    /* Foundation.UUID: struct { var uuid: uuid_t } (16 x UInt8, byte aligned) */
    { "_$s10Foundation4UUIDVN", "UUID", "Foundation", MK_STRUCT, 16, 0, WC_POD, 0, 0 },
    /* Foundation.Notification: {name: NSNotification.Name, object: Any?, userInfo: [AnyHashable: Any]?} */
    { "_$s10Foundation12NotificationVN", "Notification", "Foundation", MK_STRUCT, 48, 7, WC_UNKNOWN,
      XI_PTR_COUNT, 0 },
    /* String and the types that wrap one String (its object word carries the inhabitants) */
    { "_$sSSN",      "String",    "Swift", MK_STRUCT, 16, 7, WC_STRING, XI_PTR_COUNT, 0 },
    { "_$sSJN",      "Character", "Swift", MK_STRUCT, 16, 7, WC_STRING, XI_PTR_COUNT, 0 },
    { "_$ss11_StringGutsVN", "_StringGuts", "Swift", MK_STRUCT, 16, 7, WC_STRING, XI_PTR_COUNT, 0 },
    { "_$ss26DefaultStringInterpolationVN", "DefaultStringInterpolation", "Swift", MK_STRUCT, 16, 7,
      WC_STRING, XI_PTR_COUNT, 0 },
    { "_$sSS8UTF8ViewVN", "UTF8View", "Swift", MK_STRUCT, 16, 7, WC_STRING, XI_PTR_COUNT, 0 },
    { "_$sSS17UnicodeScalarViewVN", "UnicodeScalarView", "Swift", MK_STRUCT, 16, 7, WC_STRING,
      XI_PTR_COUNT, 0 },
    /* Substring = {String base, Index start, Index end} */
    { "_$sSsN",      "Substring", "Swift", MK_STRUCT, 32, 7, WC_STRING, XI_PTR_COUNT, 0 },
    { "_$sSs8UTF8ViewVN", "UTF8View", "Swift", MK_STRUCT, 32, 7, WC_STRING, XI_PTR_COUNT, 0 },
    /* AnyHashable = {opaque existential box (32) + witness table} */
    { "_$ss11AnyHashableVN", "AnyHashable", "Swift", MK_STRUCT, 40, 7, WC_ANY, XI_PTR_COUNT, 0 },
    /* _Concurrency.TaskPriority: struct { rawValue: UInt8 } */
    { "_$sScPN",     "TaskPriority", "Swift", MK_STRUCT, 1, 0, WC_POD, 0, 0 },
    /* Never: an enum without cases */
    { "_$ss5NeverON", "Never",  "Swift", MK_ENUM, 0, 0, WC_POD, 0, 0 },
    /* structural types */
    { "_$sytN",      NULL, NULL, MK_TUPLE, 0, 0, WC_POD, 0, 0 },
    { "_$sypN",      NULL, NULL, MK_EXISTENTIAL, 32, 7, WC_ANY, XI_PTR_COUNT, 0x80000000u },
    { "_$syXlN",     NULL, NULL, MK_EXISTENTIAL, 8, 7, WC_UNKNOWN, XI_PTR_COUNT, 0x00000000u },
};
#define N_BUILTINS CM_ARRAY_LEN(g_builtins)

typedef struct abi_meta_rec {
    cm_u64 vwt;
    cm_u64 w[4];   /* the metadata pointer is &w[0] */
} abi_meta_rec_t;

static abi_vwt_t      g_vwts[N_BUILTINS];
static abi_meta_rec_t g_metas[N_BUILTINS];

/* Synthetic context descriptors: module and nominal type descriptors with relative pointers */
static cm_u32 g_desc_pool[1024];
static cm_u32 g_desc_used;

static void put_rel32(cm_u32 *field, const void *target) {
    cm_i32 v = target ? (cm_i32)((const cm_u8 *)target - (const cm_u8 *)field) : 0;
    memcpy(field, &v, 4);
}

static cm_u32 *desc_alloc(cm_u32 words) {
    if (g_desc_used + words > CM_ARRAY_LEN(g_desc_pool)) return NULL;
    cm_u32 *p = &g_desc_pool[g_desc_used];
    g_desc_used += words;
    return p;
}

static const cm_u32 *module_desc(const char *module) {
    static const char *names[4];
    static const cm_u32 *descs[4];
    for (int i = 0; i < 4; ++i) {
        if (names[i] && strcmp(names[i], module) == 0) return descs[i];
    }
    for (int i = 0; i < 4; ++i) {
        if (!names[i]) {
            cm_u32 *d = desc_alloc(3);
            if (!d) return NULL;
            d[0] = 0;                 /* kind 0: module */
            d[1] = 0;
            put_rel32(&d[2], module);
            names[i] = module;
            descs[i] = d;
            return d;
        }
    }
    return NULL;
}

/* Struct (kind 17) or enum (kind 18) descriptor without fields. */
static const cm_u32 *nominal_desc(const char *module, const char *name, int is_enum, int generic_params) {
    cm_u32 words = 7u + (generic_params ? 3u : 0u);
    cm_u32 *d = desc_alloc(words);
    if (!d) return NULL;
    memset(d, 0, words * 4u);
    d[0] = (is_enum ? 18u : 17u) | 0x40u | (generic_params ? 0x80u : 0u);
    put_rel32(&d[1], module_desc(module));
    put_rel32(&d[2], name);
    /* d[3] access function, d[4] fields: none */
    if (is_enum) { d[5] = 1u; d[6] = 1u; }  /* Optional shape; Never overrides below */
    if (generic_params) {
        /* GenericContextDescriptorHeader {numParams, numRequirements, numKeyArguments, flags} */
        cm_u16 hdr[4] = { (cm_u16)generic_params, 0, (cm_u16)generic_params, 0 };
        memcpy(&d[7], hdr, 8);
        cm_u8 params[4] = { 0x80, 0x80, 0x80, 0x80 };    /* key type parameters */
        memcpy(&d[9], params, 4);
    }
    return d;
}

static const cm_u32 *g_optional_desc;
static const cm_u32 *g_published_desc;

static void vwt_fill(abi_vwt_t *v, cm_u32 wclass, cm_u64 size, cm_u32 align_mask, cm_u32 xi) {
    memset(v, 0, sizeof(*v));
    v->size = size;
    v->stride = size ? ((size + align_mask) & ~(cm_u64)align_mask) : 1u;
    v->xi = xi;
    v->flags = align_mask;
    switch (wclass) {
    case WC_POD:
    case WC_BOOL:
        v->fn[VW_INIT_BUFFER] = GA(&w_pod_copy);
        v->fn[VW_DESTROY]     = GA(&w_noop);
        v->fn[VW_INIT_COPY]   = GA(&w_pod_copy);
        v->fn[VW_ASSIGN_COPY] = GA(&w_pod_copy);
        v->fn[VW_INIT_TAKE]   = GA(&w_pod_copy);
        v->fn[VW_ASSIGN_TAKE] = GA(&w_pod_copy);
        v->fn[VW_GET_TAG]     = wclass == WC_BOOL ? GA(&w_bool_gettag) : GA(&w_pod_gettag);
        v->fn[VW_STORE_TAG]   = wclass == WC_BOOL ? GA(&w_bool_storetag) : GA(&w_pod_storetag);
        break;
    case WC_NATIVE:
        v->flags |= VWF_NON_POD;
        v->fn[VW_INIT_BUFFER] = GA(&w_native_copy);
        v->fn[VW_DESTROY]     = GA(&w_native_destroy);
        v->fn[VW_INIT_COPY]   = GA(&w_native_copy);
        v->fn[VW_ASSIGN_COPY] = GA(&w_native_assign_copy);
        v->fn[VW_INIT_TAKE]   = GA(&w_pod_copy);
        v->fn[VW_ASSIGN_TAKE] = GA(&w_native_assign_take);
        v->fn[VW_GET_TAG]     = GA(&w_ptr0_gettag);
        v->fn[VW_STORE_TAG]   = GA(&w_ptr0_storetag);
        break;
    case WC_UNKNOWN:
    case WC_STRING:
        /* Refcounted, but the object may be ObjC, tagged or a bridge object: copied without a
         * retain (see the file header). */
        v->flags |= VWF_NON_POD;
        v->fn[VW_INIT_BUFFER] = GA(&w_pod_copy);
        v->fn[VW_DESTROY]     = GA(&w_noop);
        v->fn[VW_INIT_COPY]   = GA(&w_pod_copy);
        v->fn[VW_ASSIGN_COPY] = GA(&w_pod_copy);
        v->fn[VW_INIT_TAKE]   = GA(&w_pod_copy);
        v->fn[VW_ASSIGN_TAKE] = GA(&w_pod_copy);
        v->fn[VW_GET_TAG]     = wclass == WC_STRING ? GA(&w_ptr1_gettag) : GA(&w_ptr0_gettag);
        v->fn[VW_STORE_TAG]   = wclass == WC_STRING ? GA(&w_ptr1_storetag) : GA(&w_ptr0_storetag);
        break;
    case WC_ANY:
        v->flags |= VWF_NON_POD;
        v->fn[VW_INIT_BUFFER] = GA(&w_any_copy);
        v->fn[VW_DESTROY]     = GA(&w_any_destroy);
        v->fn[VW_INIT_COPY]   = GA(&w_any_copy);
        v->fn[VW_ASSIGN_COPY] = GA(&w_any_assign_copy);
        v->fn[VW_INIT_TAKE]   = GA(&w_pod_copy);
        v->fn[VW_ASSIGN_TAKE] = GA(&w_any_assign_take);
        v->fn[VW_GET_TAG]     = GA(&w_ptr3_gettag);
        v->fn[VW_STORE_TAG]   = GA(&w_ptr3_storetag);
        break;
    case WC_THICK:
        v->flags |= VWF_NON_POD;
        v->fn[VW_INIT_BUFFER] = GA(&w_thick_copy);
        v->fn[VW_DESTROY]     = GA(&w_thick_destroy);
        v->fn[VW_INIT_COPY]   = GA(&w_thick_copy);
        v->fn[VW_ASSIGN_COPY] = GA(&w_thick_assign_copy);
        v->fn[VW_INIT_TAKE]   = GA(&w_pod_copy);
        v->fn[VW_ASSIGN_TAKE] = GA(&w_thick_assign_take);
        v->fn[VW_GET_TAG]     = GA(&w_ptr0_gettag);
        v->fn[VW_STORE_TAG]   = GA(&w_ptr0_storetag);
        break;
    default:
        break;
    }
    if (size > 24u || align_mask > 7u) v->flags |= VWF_NON_INLINE;
}

static int g_abi_ready;

static void abi_init(void) {
    if (g_abi_ready) return;
    g_abi_ready = 1;
    for (cm_usize i = 0; i < N_BUILTINS; ++i) {
        const abi_builtin_t *b = &g_builtins[i];
        vwt_fill(&g_vwts[i], b->wclass, b->size, b->align_mask, b->xi);
        abi_meta_rec_t *m = &g_metas[i];
        memset(m, 0, sizeof(*m));
        m->vwt = GA(&g_vwts[i]);
        m->w[0] = b->kind;
        if (b->kind == MK_STRUCT || b->kind == MK_ENUM) {
            const cm_u32 *d = nominal_desc(b->module, b->name, b->kind == MK_ENUM, 0);
            if (d && b->kind == MK_ENUM) { ((cm_u32 *)d)[5] = 0; ((cm_u32 *)d)[6] = 0; }
            m->w[1] = GA(d);
        } else if (b->kind == MK_EXISTENTIAL) {
            m->w[1] = (cm_u64)b->word2_lo;   /* flags; numProtocols (high half) = 0 */
        }
        /* MK_TUPLE: numElements 0, labels NULL */
    }
    g_optional_desc = nominal_desc("Swift", "Optional", 1, 1);
    g_published_desc = nominal_desc("Combine", "Published", 0, 1);
}

static cm_u64 builtin_meta(const char *sym) {
    abi_init();
    for (cm_usize i = 0; i < N_BUILTINS; ++i) {
        if (g_builtins[i].kind && strcmp(g_builtins[i].sym, sym) == 0) return GA(&g_metas[i].w[0]);
    }
    return 0;
}

/* ------------------------------------------------------------------------------------------ */
/* Optional<T>                                                                                 */
/* ------------------------------------------------------------------------------------------ */

typedef struct abi_opt_rec {
    abi_vwt_t      vwt;
    abi_meta_rec_t meta;   /* w[0] kind, w[1] description, w[2] T */
} abi_opt_rec_t;

#define ABI_MAX_OPTIONALS 512
static abi_opt_rec_t *g_opts[ABI_MAX_OPTIONALS];
static cm_u32         g_opt_count;

static cm_u64 opt_payload(cm_usize self) { return ((const cm_u64 *)self)[2]; }

static cm_u32 opt_xi_get(const void *ctx, cm_u8 *v, cm_u32 xi) {
    (void)xi;
    cm_u64 t = *(const cm_u64 *)ctx;
    const abi_vwt_t *tw = meta_vwt(t);
    cm_u32 tag = (cm_u32)abi_call(tw->fn[VW_GET_TAG], GA(v), tw->xi, t, 0, NULL);
    return tag >= 2u ? tag - 1u : 0;
}
static void opt_xi_store(const void *ctx, cm_u8 *v, cm_u32 which, cm_u32 xi) {
    (void)xi;
    cm_u64 t = *(const cm_u64 *)ctx;
    const abi_vwt_t *tw = meta_vwt(t);
    abi_call(tw->fn[VW_STORE_TAG], GA(v), which + 1u, tw->xi, t, NULL);
}

/* The payload's tag with one empty case: 0 = some, 1 = none */
static cm_u32 opt_case(cm_usize v, cm_usize self) {
    cm_u64 t = opt_payload(self);
    const abi_vwt_t *tw = meta_vwt(t);
    if (tw->xi >= 1u) return (cm_u32)abi_call(tw->fn[VW_GET_TAG], GA(v), 1, t, 0, NULL);
    return sp_get_tag((cm_u8 *)v, 1, tw->size, 0, NULL, NULL) ? 1u : 0u;
}

static cm_usize w_opt_copy(cm_usize d, cm_usize s, cm_usize self, cm_usize u) {
    (void)u;
    cm_u64 t = opt_payload(self);
    const abi_vwt_t *tw = meta_vwt(t);
    const abi_vwt_t *ow = meta_vwt(self);
    if (opt_case(s, self) == 0) {
        abi_call(tw->fn[VW_INIT_COPY], d, s, t, 0, NULL);
        if (ow->size > tw->size) memset((cm_u8 *)d + tw->size, 0, (size_t)(ow->size - tw->size));
    } else {
        memmove((void *)d, (const void *)s, (size_t)ow->size);
    }
    return d;
}
static cm_usize w_opt_destroy(cm_usize o, cm_usize self, cm_usize a, cm_usize b) {
    (void)a; (void)b;
    cm_u64 t = opt_payload(self);
    if (opt_case(o, self) == 0) abi_call(meta_vwt(t)->fn[VW_DESTROY], o, t, 0, 0, NULL);
    return 0;
}
static cm_usize w_opt_take(cm_usize d, cm_usize s, cm_usize self, cm_usize u) {
    (void)u;
    cm_u64 t = opt_payload(self);
    const abi_vwt_t *tw = meta_vwt(t);
    const abi_vwt_t *ow = meta_vwt(self);
    if (!(tw->flags & VWF_NON_BITWISE_TAKE) || opt_case(s, self) != 0) {
        memmove((void *)d, (const void *)s, (size_t)ow->size);
    } else {
        abi_call(tw->fn[VW_INIT_TAKE], d, s, t, 0, NULL);
        if (ow->size > tw->size) memset((cm_u8 *)d + tw->size, 0, (size_t)(ow->size - tw->size));
    }
    return d;
}
static cm_usize w_opt_assign_copy(cm_usize d, cm_usize s, cm_usize self, cm_usize u) {
    if (d == s) return d;
    w_opt_destroy(d, self, 0, 0);
    return w_opt_copy(d, s, self, u);
}
static cm_usize w_opt_assign_take(cm_usize d, cm_usize s, cm_usize self, cm_usize u) {
    if (d == s) return d;
    w_opt_destroy(d, self, 0, 0);
    return w_opt_take(d, s, self, u);
}
static cm_usize w_opt_gettag(cm_usize v, cm_usize n, cm_usize self, cm_usize u) {
    (void)u;
    cm_u64 t = opt_payload(self);
    const abi_vwt_t *ow = meta_vwt(self);
    return sp_get_tag((cm_u8 *)v, (cm_u32)n, ow->size, ow->xi, opt_xi_get, &t);
}
static cm_usize w_opt_storetag(cm_usize v, cm_usize which, cm_usize n, cm_usize self) {
    cm_u64 t = opt_payload(self);
    const abi_vwt_t *ow = meta_vwt(self);
    sp_store_tag((cm_u8 *)v, (cm_u32)which, (cm_u32)n, ow->size, ow->xi, opt_xi_store, &t);
    return 0;
}

static cm_u64 optional_meta(cm_u64 t) {
    if (!t) return 0;
    abi_init();
    for (cm_u32 i = 0; i < g_opt_count; ++i) {
        if (g_opts[i]->meta.w[2] == t) return GA(&g_opts[i]->meta.w[0]);
    }
    const abi_vwt_t *tw = meta_vwt(t);
    if (!tw || g_opt_count >= ABI_MAX_OPTIONALS) {
        fprintf(stderr, "[CoMac SwiftABI] Optional<%p>: no value witness table or cache full\n",
                (void *)(cm_usize)t);
        return 0;
    }
    abi_opt_rec_t *r = (abi_opt_rec_t *)calloc(1, sizeof(*r));
    if (!r) return 0;
    cm_u32 align = tw->flags & VWF_ALIGN_MASK;
    abi_vwt_t *v = &r->vwt;
    if (tw->xi >= 1u) {
        v->size = tw->size;
        v->xi = tw->xi - 1u;
    } else {
        v->size = tw->size + tag_bytes_for(tw->size, 1);
        v->xi = 0;
    }
    v->stride = v->size ? ((v->size + align) & ~(cm_u64)align) : 1u;
    v->flags = tw->flags & (VWF_ALIGN_MASK | VWF_NON_POD | VWF_NON_BITWISE_TAKE);
    if (v->size > 24u || align > 7u || (v->flags & VWF_NON_BITWISE_TAKE)) v->flags |= VWF_NON_INLINE;
    v->fn[VW_INIT_BUFFER] = GA(&w_opt_copy);
    v->fn[VW_DESTROY]     = GA(&w_opt_destroy);
    v->fn[VW_INIT_COPY]   = GA(&w_opt_copy);
    v->fn[VW_ASSIGN_COPY] = GA(&w_opt_assign_copy);
    v->fn[VW_INIT_TAKE]   = GA(&w_opt_take);
    v->fn[VW_ASSIGN_TAKE] = GA(&w_opt_assign_take);
    v->fn[VW_GET_TAG]     = GA(&w_opt_gettag);
    v->fn[VW_STORE_TAG]   = GA(&w_opt_storetag);
    r->meta.vwt = GA(v);
    r->meta.w[0] = MK_OPTIONAL;
    r->meta.w[1] = GA(g_optional_desc);
    r->meta.w[2] = t;
    g_opts[g_opt_count++] = r;
    return GA(&r->meta.w[0]);
}

/* ------------------------------------------------------------------------------------------ */
/* Combine.Published<Value>                                                                    */
/* ------------------------------------------------------------------------------------------ */

/* Combine is a resilient library: clients size Published<Value> from its metadata and touch it
 * only through Combine's entry points and value witnesses, so its representation is CoMac's:
 * one native box {HeapObject, Value metadata, pad, Value @+32}. */
#define PUB_VALUE_OFF 32u

typedef struct abi_g1_rec {
    abi_vwt_t      vwt;
    abi_meta_rec_t meta;   /* w[0] kind, w[1] description, w[2] argument */
} abi_g1_rec_t;

#define ABI_MAX_G1 512
static abi_g1_rec_t *g_g1[ABI_MAX_G1];
static cm_u32        g_g1_count;

static cm_u64 published_meta(cm_u64 t) {
    if (!t) return 0;
    abi_init();
    for (cm_u32 i = 0; i < g_g1_count; ++i) {
        if (g_g1[i]->meta.w[1] == GA(g_published_desc) && g_g1[i]->meta.w[2] == t)
            return GA(&g_g1[i]->meta.w[0]);
    }
    if (g_g1_count >= ABI_MAX_G1) return 0;
    abi_g1_rec_t *r = (abi_g1_rec_t *)calloc(1, sizeof(*r));
    if (!r) return 0;
    vwt_fill(&r->vwt, WC_NATIVE, 8, 7, XI_PTR_COUNT);
    r->meta.vwt = GA(&r->vwt);
    r->meta.w[0] = MK_STRUCT;
    r->meta.w[1] = GA(g_published_desc);
    r->meta.w[2] = t;
    g_g1[g_g1_count++] = r;
    return GA(&r->meta.w[0]);
}

/* $s7Combine9PublishedVMa: (request, Value) -> (metadata, state) */
static void f_Published_Ma(cm_arm64_frame_t *f) {
    f->x[0] = published_meta(f->x[1]);
    f->x[1] = 0;
}

/* Published.init(initialValue:): x8 indirect result, x0 -> owned Value, x1 Value metadata */
static void f_Published_init(cm_arm64_frame_t *f) {
    cm_u64 t = f->x[1];
    const abi_vwt_t *tw = meta_vwt(t);
    cm_u64 *out = (cm_u64 *)GP(f->x[8]);
    if (!tw || !out) {
        fprintf(stderr, "[CoMac SwiftABI] Published.init: no Value metadata or result buffer\n");
        return;
    }
    cm_u8 *box = (cm_u8 *)cm_swift_allocObject(NULL, (cm_usize)(PUB_VALUE_OFF + tw->size), 15);
    if (!box) return;
    *(cm_u64 *)(box + 16) = t;
    abi_call(tw->fn[VW_INIT_TAKE], GA(box + PUB_VALUE_OFF), f->x[0], t, 0, NULL);
    *out = GA(box);
}

/* ------------------------------------------------------------------------------------------ */
/* Protocol existentials (P, P?)                                                               */
/* ------------------------------------------------------------------------------------------ */

typedef struct abi_exist_rec {
    abi_vwt_t vwt;
    cm_u64    vwt_ptr;
    cm_u64    kind;
    cm_u32    flags;
    cm_u32    num_protocols;
    cm_u64    protocol;
} abi_exist_rec_t;

#define ABI_MAX_EXIST 256
static abi_exist_rec_t *g_exist[ABI_MAX_EXIST];
static cm_u32           g_exist_count;

/* Existential of one Swift protocol. ProtocolContextDescriptorFlags bit 0 (flags bit 16) set
 * means the protocol is not class-constrained. */
static cm_u64 protocol_existential_meta(const cm_u8 *proto) {
    if (!proto) return 0;
    for (cm_u32 i = 0; i < g_exist_count; ++i) {
        if (g_exist[i]->protocol == GA(proto)) return GA(&g_exist[i]->kind);
    }
    if (g_exist_count >= ABI_MAX_EXIST) return 0;
    abi_exist_rec_t *r = (abi_exist_rec_t *)calloc(1, sizeof(*r));
    if (!r) return 0;
    int opaque = (rd32(proto) >> 16) & 1u;
    if (opaque) vwt_fill(&r->vwt, WC_ANY, 40, 7, XI_PTR_COUNT);        /* buffer, type, witness */
    else        vwt_fill(&r->vwt, WC_UNKNOWN, 16, 7, XI_PTR_COUNT);    /* object, witness */
    r->vwt_ptr = GA(&r->vwt);
    r->kind = MK_EXISTENTIAL;
    r->flags = 1u | (opaque ? 0x80000000u : 0u);    /* one witness table */
    r->num_protocols = 1;
    r->protocol = GA(proto);
    g_exist[g_exist_count++] = r;
    return GA(&r->kind);
}

/* ------------------------------------------------------------------------------------------ */
/* Context descriptors                                                                         */
/* ------------------------------------------------------------------------------------------ */

#define CTX_KIND(f)     ((f) & 0x1Fu)
#define CTX_GENERIC(f)  (((f) & 0x80u) != 0)
#define CTX_KFLAGS(f)   ((f) >> 16)
#define KIND_CLASS  16u
#define KIND_STRUCT 17u
#define KIND_ENUM   18u

static const char *desc_name(const cm_u8 *desc) {
    const cm_u8 *n = desc ? rel32(desc + 8) : NULL;
    return n ? (const char *)n : "?";
}

/* Metadata for a non-generic nominal type through its access function (request: complete). */
static cm_u64 desc_access_meta(const cm_u8 *desc) {
    if (!desc) return 0;
    /* One of the runtime's own descriptors (a nominal type descriptor exported as `...Mn`) */
    if (desc >= (const cm_u8 *)g_desc_pool && desc < (const cm_u8 *)(g_desc_pool + CM_ARRAY_LEN(g_desc_pool))) {
        for (cm_usize i = 0; i < N_BUILTINS; ++i) {
            if (g_metas[i].w[1] == GA(desc) && (g_builtins[i].kind == MK_STRUCT || g_builtins[i].kind == MK_ENUM))
                return GA(&g_metas[i].w[0]);
        }
        fprintf(stderr, "[CoMac SwiftABI] %s: runtime descriptor without direct metadata\n", desc_name(desc));
        return 0;
    }
    cm_u32 flags = rd32(desc);
    cm_u32 kind = CTX_KIND(flags);
    if (kind < KIND_CLASS || kind > KIND_ENUM) return 0;
    if (CTX_GENERIC(flags)) {
        fprintf(stderr, "[CoMac SwiftABI] Generic type %s needs generic arguments: not supported yet\n",
                desc_name(desc));
        return 0;
    }
    const cm_u8 *fn = rel32(desc + 12);
    if (!fn) return 0;
    return abi_call(GA(fn), 0, 0, 0, 0, NULL);
}

/* ------------------------------------------------------------------------------------------ */
/* swift_getSingletonMetadata                                                                  */
/* ------------------------------------------------------------------------------------------ */

typedef struct abi_singleton {
    cm_u64 desc;
    cm_u64 incomplete;
    int    state;      /* 1 in progress, 2 complete */
} abi_singleton_t;

#define ABI_MAX_SINGLETONS 1024
static abi_singleton_t g_singletons[ABI_MAX_SINGLETONS];
static cm_u32          g_singleton_count;

static abi_singleton_t *singleton_slot(cm_u64 desc) {
    for (cm_u32 i = 0; i < g_singleton_count; ++i) {
        if (g_singletons[i].desc == desc) return &g_singletons[i];
    }
    if (g_singleton_count >= ABI_MAX_SINGLETONS) return NULL;
    abi_singleton_t *s = &g_singletons[g_singleton_count++];
    memset(s, 0, sizeof(*s));
    s->desc = desc;
    return s;
}

/* Trailing SingletonMetadataInitialization of a non-generic type descriptor, or NULL. */
static const cm_u8 *singleton_init_of(const cm_u8 *desc) {
    cm_u32 flags = rd32(desc);
    cm_u32 kind = CTX_KIND(flags);
    cm_u32 kflags = CTX_KFLAGS(flags);
    if (CTX_GENERIC(flags) || (kflags & 3u) != 1u) return NULL;
    if (kind == KIND_CLASS) {
        const cm_u8 *p = desc + 44;
        if (kflags & 0x2000u) p += 4;   /* resilient superclass reference */
        return p;
    }
    if (kind == KIND_STRUCT || kind == KIND_ENUM) return desc + 28;
    return NULL;
}

static void f_getSingletonMetadata(cm_arm64_frame_t *f) {
    const cm_u8 *desc = GP(f->x[1]);
    f->x[0] = 0;
    f->x[1] = 0;
    if (!desc) return;
    const cm_u8 *init = singleton_init_of(desc);
    if (!init) {
        fprintf(stderr, "[CoMac SwiftABI] getSingletonMetadata: %s has no singleton initialization (flags 0x%X)\n",
                desc_name(desc), rd32(desc));
        return;
    }
    cm_u64 *cache = (cm_u64 *)rel32(init);
    cm_u64 incomplete = GA(rel32(init + 4));
    const cm_u8 *completion = rel32(init + 8);
    if (cache && cache[0]) { f->x[0] = cache[0]; return; }

    abi_singleton_t *s = singleton_slot(GA(desc));
    if (s && s->state == 1) {
        /* Recursive request while the completion function runs: hand out the metadata being
         * completed, as the real runtime does for a non-blocking request. */
        f->x[0] = incomplete;
        return;
    }
    if (CTX_KIND(rd32(desc)) == KIND_CLASS && (CTX_KFLAGS(rd32(desc)) & 0x2000u)) {
        fprintf(stderr, "[CoMac SwiftABI] %s: resilient-superclass metadata pattern not supported yet\n",
                desc_name(desc));
        return;
    }
    if (s) { s->state = 1; s->incomplete = incomplete; }
    if (completion) {
        cm_u8 *ctx = (cm_u8 *)calloc(1, 64);
        for (int round = 0; round < 8; ++round) {
            cm_u64 dep_state = 0;
            cm_u64 dep = abi_call(GA(completion), incomplete, GA(ctx), 0, 0, &dep_state);
            if (!dep) break;
            fprintf(stderr, "[CoMac SwiftABI] %s: completion waits on metadata %p (state 0x%llX), retrying\n",
                    desc_name(desc), (void *)(cm_usize)dep, (unsigned long long)dep_state);
        }
        free(ctx);
    }
    if (cache) cache[0] = incomplete;
    if (s) s->state = 2;
    f->x[0] = incomplete;
}

/* ------------------------------------------------------------------------------------------ */
/* Field layout: swift_initClassMetadata2 / swift_updateClassMetadata2 / swift_initStructMetadata */
/* ------------------------------------------------------------------------------------------ */

/* Constant ivar offsets and read-only class data live in __TEXT / __DATA_CONST: leave them. */
static int abi_writable(const void *p) {
    MEMORY_BASIC_INFORMATION mbi;
    if (!VirtualQuery(p, &mbi, sizeof(mbi))) return 0;
    if (mbi.State != MEM_COMMIT) return 0;
    return (mbi.Protect & (PAGE_READWRITE | PAGE_WRITECOPY | PAGE_EXECUTE_READWRITE |
                           PAGE_EXECUTE_WRITECOPY)) != 0;
}

static void write_u32_if_needed(cm_u8 *p, cm_u32 v, const char *what) {
    if (rd32(p) == v) return;
    if (abi_writable(p)) {
        memcpy(p, &v, 4);
    } else {
        fprintf(stderr, "[CoMac SwiftABI] read-only %s at %p holds %u, computed %u\n",
                what, (void *)p, rd32(p), v);
    }
}

/* TypeLayout {size, stride, flags, xi} */
typedef struct abi_type_layout {
    cm_u64 size;
    cm_u64 stride;
    cm_u32 flags;
    cm_u32 xi;
} abi_type_layout_t;

static void class_layout(cm_arm64_frame_t *f) {
    cm_u8 *self = GP(f->x[0]);
    cm_u64 num_fields = f->x[2];
    const cm_u64 *types = (const cm_u64 *)GP(f->x[3]);
    cm_u64 *offsets = (cm_u64 *)GP(f->x[4]);
    f->x[0] = 0;
    f->x[1] = 0;
    if (!self) return;

    /* Start after the superclass's instance: class_ro_t.instanceStart, which the compiler sets to
     * the superclass's size (8 below NSObject, 16 below a Swift root). */
    cm_u64 data = *(cm_u64 *)(self + 32) & ~(cm_u64)7u;
    cm_u8 *ro = data ? GP(data) : NULL;
    cm_u64 off = ro ? rd32(ro + 4) : 16u;
    cm_u32 class_align = 7u;
    for (cm_u64 i = 0; i < num_fields; ++i) {
        const abi_type_layout_t *tl = types ? (const abi_type_layout_t *)GP(types[i]) : NULL;
        cm_u64 sz = tl ? tl->size : 8u;
        cm_u32 am = tl ? (tl->flags & VWF_ALIGN_MASK) : 7u;
        off = (off + am) & ~(cm_u64)am;
        if (offsets) offsets[i] = off;
        off += sz;
        if (am > class_align) class_align = am;
    }
    *(cm_u32 *)(self + 48) = (cm_u32)off;
    *(cm_u16 *)(self + 52) = (cm_u16)class_align;
    if (ro) {
        write_u32_if_needed(ro + 8, (cm_u32)off, "class_ro instanceSize");
        /* ivar_list_t at ro+0x30: keep the ObjC ivar offset globals in step */
        cm_u64 ivars = *(cm_u64 *)(ro + 0x30);
        if (ivars && offsets) {
            cm_u32 entsize = rd32(GP(ivars));
            cm_u32 count = rd32(GP(ivars) + 4);
            if (count == num_fields && entsize >= 8u) {
                for (cm_u32 i = 0; i < count; ++i) {
                    cm_u64 op = *(cm_u64 *)(GP(ivars) + 8u + (cm_usize)i * entsize);
                    if (op) write_u32_if_needed(GP(op), (cm_u32)offsets[i], "ivar offset");
                }
            }
        }
    }
    if (g_coxnu && getenv("COMAC_ARM64_TRACE")) {
        const cm_u8 *d = GP(*(cm_u64 *)(self + 64));
        fprintf(stderr, "[CoMac SwiftABI] class %s: %llu fields, instance size %llu\n",
                desc_name(d), (unsigned long long)num_fields, (unsigned long long)off);
    }
}

static void f_initClassMetadata2(cm_arm64_frame_t *f)   { class_layout(f); }
static void f_updateClassMetadata2(cm_arm64_frame_t *f) { class_layout(f); }

static void f_initStructMetadata(cm_arm64_frame_t *f) {
    cm_u8 *self = GP(f->x[0]);
    cm_u64 num_fields = f->x[2];
    const cm_u64 *types = (const cm_u64 *)GP(f->x[3]);
    cm_u32 *offsets = (cm_u32 *)GP(f->x[4]);
    if (!self) return;
    cm_u64 off = 0;
    cm_u32 am_max = 0, xi = 0;
    int pod = 1, bitwise = 1, inl = 1;
    for (cm_u64 i = 0; i < num_fields; ++i) {
        const abi_type_layout_t *tl = types ? (const abi_type_layout_t *)GP(types[i]) : NULL;
        if (!tl) continue;
        cm_u32 am = tl->flags & VWF_ALIGN_MASK;
        off = (off + am) & ~(cm_u64)am;
        if (offsets) offsets[i] = (cm_u32)off;
        off += tl->size;
        if (am > am_max) am_max = am;
        if (tl->flags & VWF_NON_POD) pod = 0;
        if (tl->flags & VWF_NON_BITWISE_TAKE) bitwise = 0;
        if (tl->flags & VWF_NON_INLINE) inl = 0;
        if (tl->xi > xi) xi = tl->xi;
    }
    abi_vwt_t *v = (abi_vwt_t *)GP(*(cm_u64 *)(self - 8));
    if (!v) return;
    v->size = off;
    v->stride = off ? ((off + am_max) & ~(cm_u64)am_max) : 1u;
    cm_u32 fl = am_max;
    if (!pod) fl |= VWF_NON_POD;
    if (!bitwise) fl |= VWF_NON_BITWISE_TAKE;
    if (!inl || off > 24u || am_max > 7u || !bitwise) fl |= VWF_NON_INLINE;
    v->flags = fl;
    v->xi = xi;
}

/* ------------------------------------------------------------------------------------------ */
/* Enum tag entry points with a payload-provided extra-inhabitant callback                     */
/* ------------------------------------------------------------------------------------------ */

typedef struct { cm_u64 fn; cm_u64 payload; } cb_ctx_t;

static cm_u32 cb_xi_get(const void *ctx, cm_u8 *v, cm_u32 xi) {
    const cb_ctx_t *c = (const cb_ctx_t *)ctx;
    return (cm_u32)abi_call(c->fn, GA(v), xi, c->payload, 0, NULL);
}
static void cb_xi_store(const void *ctx, cm_u8 *v, cm_u32 which, cm_u32 xi) {
    const cb_ctx_t *c = (const cb_ctx_t *)ctx;
    abi_call(c->fn, GA(v), which, xi, c->payload, NULL);
}

/* (value, emptyCases, payloadType, getExtraInhabitantTag) -> tag */
static void f_getEnumTagSinglePayloadGeneric(cm_arm64_frame_t *f) {
    const abi_vwt_t *pw = meta_vwt(f->x[2]);
    cb_ctx_t c = { f->x[3], f->x[2] };
    f->x[0] = pw ? sp_get_tag(GP(f->x[0]), (cm_u32)f->x[1], pw->size, pw->xi, cb_xi_get, &c) : 0;
}

/* (value, whichCase, emptyCases, payloadType, storeExtraInhabitantTag) */
static void f_storeEnumTagSinglePayloadGeneric(cm_arm64_frame_t *f) {
    const abi_vwt_t *pw = meta_vwt(f->x[3]);
    cb_ctx_t c = { f->x[4], f->x[3] };
    if (pw) sp_store_tag(GP(f->x[0]), (cm_u32)f->x[1], (cm_u32)f->x[2], pw->size, pw->xi, cb_xi_store, &c);
}

/* ------------------------------------------------------------------------------------------ */
/* Metadata state, Optional accessor                                                           */
/* ------------------------------------------------------------------------------------------ */

/* (request, metadata) -> (metadata, state complete) */
static void f_checkMetadataState(cm_arm64_frame_t *f) {
    f->x[0] = f->x[1];
    f->x[1] = 0;
}

/* Metadata accessors of imported nominal types provided above: (request) -> (metadata, state) */
#define DEF_ACCESSOR(fname, msym)                                                                 \
    static void fname(cm_arm64_frame_t *f) {                                                      \
        f->x[0] = builtin_meta(msym);                                                             \
        f->x[1] = 0;                                                                              \
    }
DEF_ACCESSOR(f_URL_Ma, "_$s10Foundation3URLVN")
DEF_ACCESSOR(f_UUID_Ma, "_$s10Foundation4UUIDVN")
DEF_ACCESSOR(f_Notification_Ma, "_$s10Foundation12NotificationVN")

/* Notification._unconditionallyBridgeFromObjectiveC(NSNotification?) -> Notification
 * x0 = NSNotification (or nil), x8 = 48-byte result {name, object: Any?, userInfo}. The object is
 * boxed as AnyObject inside the Any; userInfo is not bridged yet (nil, logged when present). */
static void f_Notification_bridgeFromObjC(cm_arm64_frame_t *f) {
    cm_u64 *out = (cm_u64 *)GP(f->x[8]);
    cm_id n = (cm_id)(cm_usize)f->x[0];
    if (!out) return;
    memset(out, 0, 48);
    if (!n) return;
    cm_id name = cm_objc_msgSend(n, cm_sel_registerName("name"), 0, 0, 0, 0);
    cm_id obj  = cm_objc_msgSend(n, cm_sel_registerName("object"), 0, 0, 0, 0);
    cm_id info = cm_objc_msgSend(n, cm_sel_registerName("userInfo"), 0, 0, 0, 0);
    out[0] = GA(name);
    if (obj) {
        out[1] = GA(obj);
        out[4] = builtin_meta("_$syXlN");
    }
    if (info) fprintf(stderr, "[CoMac SwiftABI] Notification bridge: userInfo not bridged yet\n");
}

/* ------------------------------------------------------------------------------------------ */
/* String and Array values built by the runtime                                                */
/* ------------------------------------------------------------------------------------------ */

/* Swift 5 String on 64-bit targets: small strings (up to 15 UTF-8 bytes) inline with the
 * discriminator 0xE0|n (ASCII) or 0xA0|n; longer ones as an immortal native string:
 * countAndFlags = isASCII(63) | isNFC(62) | isTailAllocated(60) | count, object =
 * 0x8000000000000000 | (UTF-8 address - 32). The UTF-8 buffer is never freed. */
static void abi_make_string(const char *src, cm_usize len, cm_u64 out[2]) {
    int ascii = 1;
    for (cm_usize i = 0; i < len; ++i) {
        if ((cm_u8)src[i] >= 0x80u) { ascii = 0; break; }
    }
    if (len <= 15) {
        cm_u8 raw[16];
        memset(raw, 0, sizeof(raw));
        memcpy(raw, src, len);
        raw[15] = (cm_u8)((ascii ? 0xE0u : 0xA0u) | (cm_u8)len);
        memcpy(&out[0], raw, 8);
        memcpy(&out[1], raw + 8, 8);
        return;
    }
    char *buf = (char *)malloc(len + 1);
    if (!buf) { out[0] = 0; out[1] = 0xE000000000000000ull; return; }
    memcpy(buf, src, len);
    buf[len] = 0;
    out[0] = (ascii ? 0xD000000000000000ull : 0x1000000000000000ull) | (cm_u64)len;
    out[1] = 0x8000000000000000ull | (GA(buf) - 32u);
}

/* Immortal Array storage: {isa, refcounts, count, capacityAndFlags (capacity << 1), elements}.
 * The isa is CoMac's native-object metadata, not _ContiguousArrayStorage<Element>: enough for
 * element access and ARC, not for dynamic casts of the storage object. */
static cm_u64 abi_make_array(const void *elems, cm_usize count, cm_usize stride) {
    cm_u8 *st = (cm_u8 *)calloc(1, 32u + count * stride);
    if (!st) return 0;
    cm_swift_initStaticObject(NULL, st);
    *(cm_u64 *)(st + 16) = count;
    *(cm_u64 *)(st + 24) = (cm_u64)count << 1;
    if (count) memcpy(st + 32, elems, count * stride);
    return GA(st);
}

/* CommandLine.arguments getter -> [String] */
static void f_CommandLine_arguments(cm_arm64_frame_t *f) {
    static cm_u64 cached;
    if (!cached) {
        int argc = 0;
        char **argv = coxnu_arm64_argv(&argc);
        cm_u64 *strs = (cm_u64 *)calloc((cm_usize)(argc > 0 ? argc : 1), 16);
        for (int i = 0; strs && i < argc; ++i) {
            const char *a = argv && argv[i] ? argv[i] : "";
            abi_make_string(a, strlen(a), &strs[i * 2]);
        }
        cached = abi_make_array(strs, strs ? (cm_usize)argc : 0, 16);
        free(strs);
    }
    f->x[0] = cached;
}

/* String.append(_:) : x0:x1 = other, x20 = &self (Swift's mutating self). The result is a new
 * immortal string; the old buffers are not released. Embedded NUL bytes are not preserved yet. */
static void f_String_append(cm_arm64_frame_t *f) {
    cm_u64 *self = (cm_u64 *)GP(f->x[20]);
    if (!self) return;
    const cm_usize cap = 65536u;
    char *a = (char *)malloc(cap), *b = (char *)malloc(cap);
    if (a && b) {
        swift_string_extract_cstr(self[0], self[1], a, cap);
        swift_string_extract_cstr(f->x[0], f->x[1], b, cap);
        cm_usize la = strlen(a), lb = strlen(b);
        if (la + lb >= cap) lb = cap - 1u - la;
        memcpy(a + la, b, lb);
        a[la + lb] = 0;
        cm_u64 r[2];
        abi_make_string(a, la + lb, r);
        self[0] = r[0];
        self[1] = r[1];
    }
    free(a);
    free(b);
}

/* swift_once(token, fn, context): Darwin's swift_once is dispatch_once on a word-sized
 * predicate that ends as ~0. The initializer is guest code, so it runs in the interpreter. */
static void f_swift_once(cm_arm64_frame_t *f) {
    volatile cm_i64 *tok = (volatile cm_i64 *)GP(f->x[0]);
    cm_u64 fn = f->x[1], ctx = f->x[2];
    if (!tok || *tok == -1) return;
    if (*tok == 1) {
        fprintf(stderr, "[CoMac SwiftABI] swift_once: recursive initialization of token %p\n", (void *)tok);
        return;
    }
    *tok = 1;
    abi_call(fn, ctx, 0, 0, 0, NULL);
    *tok = -1;
}

/* $sSqMa: Optional<T> metadata accessor (request, T) -> (metadata, state) */
static void f_optionalAccessor(cm_arm64_frame_t *f) {
    f->x[0] = optional_meta(f->x[1]);
    f->x[1] = 0;
}

/* ------------------------------------------------------------------------------------------ */
/* Mangled type names                                                                          */
/* ------------------------------------------------------------------------------------------ */

static const struct { const char *mangled; const char *sym; } g_std_subst[] = {
    { "SS", "_$sSSN" }, { "SJ", "_$sSJN" }, { "Sb", "_$sSbN" }, { "Sd", "_$sSdN" },
    { "Sf", "_$sSfN" }, { "Si", "_$sSiN" }, { "Ss", "_$sSsN" }, { "Su", "_$sSuN" },
    { "yp", "_$sypN" }, { "yt", "_$sytN" }, { "ScP", "_$sScPN" },
};

static void log_mangled(const char *why, const cm_u8 *s, cm_u64 len) {
    fprintf(stderr, "[CoMac SwiftABI] getTypeByMangledName: %s in \"", why);
    for (cm_u64 i = 0; i < len && i < 96; ++i) {
        if (s[i] >= 0x20 && s[i] < 0x7F) fputc(s[i], stderr);
        else fprintf(stderr, "\\x%02X", s[i]);
    }
    fprintf(stderr, "\"\n");
}

/* A type mangling built from symbolic references, standard types and the Sg / Xl suffixes. */
static cm_u64 demangle_type(const cm_u8 *s, cm_u64 len) {
    cm_u64 stack[8];
    int is_proto[8] = { 0 };
    int sp = 0;
    cm_u64 i = 0;
    while (i < len) {
        cm_u8 c = s[i];
        if (c == 0x01 || c == 0x02) {
            if (i + 5 > len) break;
            const cm_u8 *t = rel32(s + i + 1);
            if (c == 0x02 && t) t = GP(*(const cm_u64 *)t);
            if (sp >= 8) return 0;
            if (t && CTX_KIND(rd32(t)) == 3u) {          /* protocol descriptor */
                is_proto[sp] = 1;
                stack[sp++] = GA(t);
                i += 5;
                continue;
            }
            cm_u64 m = desc_access_meta(t);
            if (!m) { log_mangled("symbolic reference not resolved", s, len); return 0; }
            is_proto[sp] = 0;
            stack[sp++] = m;
            i += 5;
            continue;
        }
        if (i + 1 < len && c == '_' && s[i + 1] == 'p') {
            if (sp < 1 || !is_proto[sp - 1]) { log_mangled("_p without a protocol", s, len); return 0; }
            stack[sp - 1] = protocol_existential_meta(GP(stack[sp - 1]));
            is_proto[sp - 1] = 0;
            if (!stack[sp - 1]) return 0;
            i += 2;
            continue;
        }
        if (c >= 0x01 && c <= 0x1F) { log_mangled("unsupported symbolic reference kind", s, len); return 0; }
        if (i + 1 < len && c == 'S' && s[i + 1] == 'g') {
            if (sp < 1) { log_mangled("Sg without operand", s, len); return 0; }
            stack[sp - 1] = optional_meta(stack[sp - 1]);
            if (!stack[sp - 1]) return 0;
            i += 2;
            continue;
        }
        if (i + 2 < len && c == 'y' && s[i + 1] == 'X' && s[i + 2] == 'l') {
            if (sp >= 8) return 0;
            is_proto[sp] = 0;
            stack[sp++] = builtin_meta("_$syXlN");
            i += 3;
            continue;
        }
        int matched = 0;
        for (cm_usize k = 0; k < CM_ARRAY_LEN(g_std_subst); ++k) {
            cm_usize ml = strlen(g_std_subst[k].mangled);
            if (i + ml <= len && memcmp(s + i, g_std_subst[k].mangled, ml) == 0) {
                if (sp >= 8) return 0;
                is_proto[sp] = 0;
                stack[sp++] = builtin_meta(g_std_subst[k].sym);
                i += ml;
                matched = 1;
                break;
            }
        }
        if (!matched) { log_mangled("unsupported mangling", s, len); return 0; }
    }
    if (sp != 1 || is_proto[0]) { log_mangled("not a single type", s, len); return 0; }
    return stack[0];
}

/* (name, length, context, genericArgs) -> metadata */
static void f_getTypeByMangledNameInContext(cm_arm64_frame_t *f) {
    const cm_u8 *s = GP(f->x[0]);
    cm_u64 len = f->x[1];
    cm_u64 m = s ? demangle_type(s, len) : 0;
    if (m && getenv("COMAC_ARM64_TRACE")) {
        fprintf(stderr, "[CoMac SwiftABI] getTypeByMangledName -> %p (kind 0x%llX)\n",
                (void *)(cm_usize)m, (unsigned long long)*(const cm_u64 *)GP(m));
    }
    f->x[0] = m;
    f->x[1] = 0;
}

/* (request, name, length, context, genericArgs) -> (metadata, state) */
static void f_getTypeByMangledNameInContextInMetadataState2(cm_arm64_frame_t *f) {
    f->x[0] = f->x[1];
    f->x[1] = f->x[2];
    f_getTypeByMangledNameInContext(f);
}

/* ------------------------------------------------------------------------------------------ */
/* Symbol table                                                                                */
/* ------------------------------------------------------------------------------------------ */

static const struct { const char *name; cm_arm64_frame_fn fn; } g_abi_fns[] = {
    { "_$s10Foundation12NotificationV36_unconditionallyBridgeFromObjectiveCyACSo14NSNotificationCSgFZ",
      f_Notification_bridgeFromObjC },
    { "_$s10Foundation12NotificationVMa",          f_Notification_Ma },
    { "_$s10Foundation3URLVMa",                    f_URL_Ma },
    { "_$s10Foundation4UUIDVMa",                   f_UUID_Ma },
    { "_$s7Combine9PublishedV12initialValueACyxGx_tcfC", f_Published_init },
    { "_$s7Combine9PublishedVMa",                  f_Published_Ma },
    { "_$sSS6appendyySSF",                         f_String_append },
    { "_$sSqMa",                                   f_optionalAccessor },
    { "_$ss11CommandLineO9argumentsSaySSGvgZ",     f_CommandLine_arguments },
    { "_swift_checkMetadataState",                 f_checkMetadataState },
    { "_swift_getEnumTagSinglePayloadGeneric",     f_getEnumTagSinglePayloadGeneric },
    { "_swift_once",                               f_swift_once },
    { "_swift_getSingletonMetadata",               f_getSingletonMetadata },
    { "_swift_getTypeByMangledNameInContext",      f_getTypeByMangledNameInContext },
    { "_swift_getTypeByMangledNameInContext2",     f_getTypeByMangledNameInContext },
    { "_swift_getTypeByMangledNameInContextInMetadataState2", f_getTypeByMangledNameInContextInMetadataState2 },
    { "_swift_initClassMetadata2",                 f_initClassMetadata2 },
    { "_swift_initStructMetadata",                 f_initStructMetadata },
    { "_swift_storeEnumTagSinglePayloadGeneric",   f_storeEnumTagSinglePayloadGeneric },
    { "_swift_updateClassMetadata2",               f_updateClassMetadata2 },
};

void *swift_abi_resolve_arm64(const char *sym_name, int *out_kind) {
    if (out_kind) *out_kind = 0;
    if (!sym_name || sym_name[0] != '_') return NULL;
    abi_init();
    for (cm_usize i = 0; i < CM_ARRAY_LEN(g_abi_fns); ++i) {
        if (strcmp(g_abi_fns[i].name, sym_name) == 0) {
            if (out_kind) *out_kind = 2;
            return (void *)(cm_usize)GA(g_abi_fns[i].fn);
        }
    }
    for (cm_usize i = 0; i < N_BUILTINS; ++i) {
        if (strcmp(g_builtins[i].sym, sym_name) == 0) {
            if (out_kind) *out_kind = 1;
            return g_builtins[i].kind ? (void *)&g_metas[i].w[0] : (void *)&g_vwts[i];
        }
    }
    /* Nominal type descriptors: `<type>Mn` for a built-in exported as `<type>N` */
    cm_usize nl = strlen(sym_name);
    if (nl > 4 && sym_name[nl - 2] == 'M' && sym_name[nl - 1] == 'n') {
        for (cm_usize i = 0; i < N_BUILTINS; ++i) {
            const abi_builtin_t *b = &g_builtins[i];
            cm_usize bl = strlen(b->sym);
            if ((b->kind == MK_STRUCT || b->kind == MK_ENUM) && bl == nl - 1 &&
                memcmp(b->sym, sym_name, bl - 1) == 0) {
                if (out_kind) *out_kind = 1;
                return (void *)(cm_usize)g_metas[i].w[1];
            }
        }
        if (strcmp(sym_name, "_$sSqMn") == 0) {
            if (out_kind) *out_kind = 1;
            return (void *)g_optional_desc;
        }
        if (strcmp(sym_name, "_$s7Combine9PublishedVMn") == 0) {
            if (out_kind) *out_kind = 1;
            return (void *)g_published_desc;
        }
    }
    return NULL;
}

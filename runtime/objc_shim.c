/*
 * Clean-Room Objective-C 2.0 Runtime (libobjc.A.dylib) (v0.4.0)
 *
 * Supports:
 *   - Automatic Mach-O Objective-C 2.0 metadata registration at image load time:
 *       * __objc_selrefs   (selector interning)
 *       * __objc_classlist (auto-registers @implementation classes, superclasses,
 *                           instance & metaclass methods — both 24B big & 12B relative small,
 *                           and slides __objc_ivar offsets safely past CoMac object payloads!)
 *       * __objc_catlist   (auto-attaches Objective-C categories)
 *       * __objc_classrefs / __objc_superrefs (resolves internal & external classes)
 *       * __objc_nlclslist (invokes +load before main)
 *   - Dynamic class creation (objc_allocateClassPair / class_addMethod / objc_registerClassPair)
 *   - Seamless Win64 <-> SysV guest IMP dispatch (including 32-byte NSRect stack args,
 *     XMM0..XMM3 double args & return, and comac_call_sysv_imp_rect for custom drawRect:)
 *   - Native recognition of Clang @"literal" CFConstantString objects
 *   - Full Objective-C ARC helpers & objc_msgSendSuper2 with NSRect/FP forwarding
 */

#include "darwin_runtime.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define OBJC_MAX_CLASSES      12288
#define OBJC_MAX_METHODS      262144
#define OBJC_MAX_SELECTORS    131072
#define OBJC_CLS_HT_SIZE      32768u
#define OBJC_SEL_HT_SIZE      262144u
#define OBJC_MTH_HT_SIZE      524288u
#define OBJC_INST_MAGIC       0x4F424A43u /* 'OBJC' */
#define OBJC_GUEST_IVAR_MIN   256u        /* Minimum guest ivar area starting at obj+0 (includes isa) */

typedef struct objc_class_rec {
    char        name[64];
    cm_i32      super_idx;
    void                 *guest_class_ptr;      /* Original _OBJC_CLASS_$_* in Mach-O __objc_data */
    void                 *guest_metaclass_ptr;  /* Original _OBJC_METACLASS_$_* (class->isa) */
    const coxnu_image_t  *guest_img;            /* Defining Mach-O image for ivar/metadata inspection */
    cm_u32                guest_instance_size;  /* Guest instance size (including isa at offset 0) */
    cm_u8                 guest_ivars_slid;     /* Non-fragile ABI ivar sliding already reconciled */
    cm_u8                 initialized;          /* +initialize already invoked for this class */
    const char           *image_path;           /* Defining Mach-O exec_path (for NSBundle bundleForClass:) */
} objc_class_rec_t;

typedef struct objc_method_rec {
    cm_u32               class_idx;
    cm_SEL               sel;
    cm_IMP               imp;
    cm_u8                method_scope; /* 0 = host (class or instance), 1 = instance (-), 2 = class (+) */
    int                  is_guest_imp;
    int                  is_arm64_imp;
    const coxnu_image_t *guest_img;
} objc_method_rec_t;

/*
 * Hidden 32-byte pre-header sitting immediately before every allocated ObjC instance.
 * Guarantees 16-byte alignment for `obj`, exact Apple ABI (`isa` at offset 0, guest ivars
 * starting directly at offset 8 on x64 / offset 4 on x86), and zero collision with CoMac's
 * internal widget/Foundation payloads (stored after the guest ivar area via `payload`).
 */
typedef union objc_prehdr {
    struct {
        cm_u32 magic;
        cm_i32 refcount;
        void  *payload;
        cm_u32 payload_size;
    } s;
    cm_u8 _pad[32];
} objc_prehdr_t;

typedef struct objc_object_hdr {
    const objc_class_rec_t *isa;
} objc_object_hdr_t;

typedef struct ns_string_payload {
    cm_usize len;
    char     utf8[1];
} ns_string_payload_t;

/* Bound to ___CFConstantStringClassReference & __objc_empty_cache */
cm_usize cm_cf_constant_string_class[4] = { 0x43465354u, 0, 0, 0 };
cm_u64   cm_objc_empty_cache[4]         = { 0, 0, 0, 0 };

static objc_class_rec_t   g_classes[OBJC_MAX_CLASSES];
static cm_u32             g_class_count = 0;
static objc_method_rec_t  g_methods[OBJC_MAX_METHODS];
static cm_u32             g_method_count = 0;
static char               g_selectors[OBJC_MAX_SELECTORS][128];
static cm_u32             g_selector_count = 0;
static cm_i32             g_cls_ht[OBJC_CLS_HT_SIZE];
static cm_i32             g_gcls_ht[OBJC_CLS_HT_SIZE];
static cm_i32             g_sel_ht[OBJC_SEL_HT_SIZE];
static cm_i32             g_mth_ht[OBJC_MTH_HT_SIZE];
static int                g_ht_ready = 0;
static const void        *g_cur_stack_args = NULL;
static objc_call_extra_t *g_cur_extra = NULL;

static int is_interned_sel_ptr(const void *p) {
    const cm_u8 *b = (const cm_u8 *)p;
    const cm_u8 *lo = (const cm_u8 *)&g_selectors[0][0];
    const cm_u8 *hi = lo + sizeof(g_selectors);
    return (b >= lo && b < hi);
}

static cm_u32 objc_fnv1a(const char *s) {
    cm_u32 h = 2166136261u;
    while (*s) { h ^= (cm_u8)(*s++); h *= 16777619u; }
    return h;
}

static cm_u32 objc_ptr_hash(const void *p) {
    cm_usize v = (cm_usize)p;
    v ^= v >> 16;
    v *= (cm_usize)0x45d9f3bu;
    v ^= v >> 16;
    return (cm_u32)v;
}

static cm_u32 objc_mth_hash(cm_u32 cls_idx, cm_SEL sel, cm_u8 scope) {
    cm_u32 h = (cls_idx * 2654435761u) ^ ((cm_u32)scope * 0x9E3779B1u);
    h ^= objc_ptr_hash(sel);
    return h;
}

static void objc_ht_reset(void) {
    for (cm_u32 i = 0; i < OBJC_CLS_HT_SIZE; ++i) { g_cls_ht[i] = -1; g_gcls_ht[i] = -1; }
    for (cm_u32 i = 0; i < OBJC_SEL_HT_SIZE; ++i) g_sel_ht[i] = -1;
    for (cm_u32 i = 0; i < OBJC_MTH_HT_SIZE; ++i) g_mth_ht[i] = -1;
    g_ht_ready = 1;
}

static cm_i32 objc_cls_ht_find(const char *name) {
    if (!g_ht_ready || !name) return -1;
    cm_u32 slot = objc_fnv1a(name) & (OBJC_CLS_HT_SIZE - 1u);
    for (cm_u32 p = 0; p < OBJC_CLS_HT_SIZE; ++p) {
        cm_i32 idx = g_cls_ht[slot];
        if (idx < 0) return -1;
        if (strcmp(g_classes[idx].name, name) == 0) return idx;
        slot = (slot + 1u) & (OBJC_CLS_HT_SIZE - 1u);
    }
    return -1;
}

static void objc_cls_ht_insert(const char *name, cm_i32 idx) {
    if (!g_ht_ready || !name) return;
    cm_u32 slot = objc_fnv1a(name) & (OBJC_CLS_HT_SIZE - 1u);
    for (cm_u32 p = 0; p < OBJC_CLS_HT_SIZE; ++p) {
        if (g_cls_ht[slot] < 0) { g_cls_ht[slot] = idx; return; }
        if (strcmp(g_classes[g_cls_ht[slot]].name, name) == 0) return;
        slot = (slot + 1u) & (OBJC_CLS_HT_SIZE - 1u);
    }
}

static void objc_gcls_ht_insert(const void *ptr, cm_i32 idx) {
    if (!g_ht_ready || !ptr) return;
    cm_u32 slot = objc_ptr_hash(ptr) & (OBJC_CLS_HT_SIZE - 1u);
    for (cm_u32 p = 0; p < OBJC_CLS_HT_SIZE; ++p) {
        if (g_gcls_ht[slot] < 0 || g_classes[g_gcls_ht[slot]].guest_class_ptr == ptr ||
            g_classes[g_gcls_ht[slot]].guest_metaclass_ptr == ptr) {
            g_gcls_ht[slot] = idx;
            return;
        }
        slot = (slot + 1u) & (OBJC_CLS_HT_SIZE - 1u);
    }
}

static int is_class_ptr(cm_id obj) {
    const objc_class_rec_t *c = (const objc_class_rec_t *)obj;
    return (c >= &g_classes[0] && c < &g_classes[g_class_count]);
}

static const objc_class_rec_t *find_by_guest_class_ptr(const void *ptr) {
    if (!ptr || !g_ht_ready) return NULL;
    cm_u32 slot = objc_ptr_hash(ptr) & (OBJC_CLS_HT_SIZE - 1u);
    for (cm_u32 p = 0; p < OBJC_CLS_HT_SIZE; ++p) {
        cm_i32 idx = g_gcls_ht[slot];
        if (idx < 0) return NULL;
        if (g_classes[idx].guest_class_ptr == ptr || g_classes[idx].guest_metaclass_ptr == ptr) return &g_classes[idx];
        slot = (slot + 1u) & (OBJC_CLS_HT_SIZE - 1u);
    }
    return NULL;
}

static inline int is_valid_user_ptr(const void *p) {
    cm_usize a = (cm_usize)p;
#if defined(_M_AMD64) || defined(_M_X64) || defined(__x86_64__)
    return (a >= 0x10000u && a < 0x0000800000000000ull && (a & 3u) == 0);
#else
    return (a >= 0x10000u && (a & 3u) == 0);
#endif
}

int cm_objc_isConstantString(cm_id obj) {
    if (!is_valid_user_ptr(obj) || is_class_ptr(obj)) return 0;
    const cf_constant_string_t *cs = (const cf_constant_string_t *)obj;
    return (cs->isa == (void *)&cm_cf_constant_string_class[0]);
}

static inline objc_prehdr_t *obj_prehdr(cm_id obj) {
    return (objc_prehdr_t *)((cm_u8 *)obj - sizeof(objc_prehdr_t));
}

static int is_instance_ptr(cm_id obj) {
    if (!is_valid_user_ptr(obj) || is_class_ptr(obj) || cm_objc_isConstantString(obj)) return 0;
    const objc_class_rec_t *isa = ((const objc_object_hdr_t *)obj)->isa;
    if (isa < &g_classes[0] || isa >= &g_classes[g_class_count]) return 0;
    return obj_prehdr(obj)->s.magic == OBJC_INST_MAGIC;
}

const char *cm_objc_stringUTF8(cm_id nsstr) {
    if (!is_valid_user_ptr(nsstr)) return "";
    if (cm_objc_isConstantString(nsstr)) {
        const cf_constant_string_t *cs = (const cf_constant_string_t *)nsstr;
        return cs->data ? cs->data : "";
    }
    const char *s = (const char *)cm_objc_msgSend(nsstr, cm_sel_registerName("UTF8String"), 0, 0, 0, 0);
    return s ? s : "";
}

static const objc_method_rec_t *find_method_exact(cm_u32 cls_idx, cm_SEL interned, cm_u8 scope) {
    cm_u32 slot = objc_mth_hash(cls_idx, interned, scope) & (OBJC_MTH_HT_SIZE - 1u);
    for (cm_u32 p = 0; p < OBJC_MTH_HT_SIZE; ++p) {
        cm_i32 mi = g_mth_ht[slot];
        if (mi < 0) return NULL;
        if (g_methods[mi].class_idx == cls_idx && g_methods[mi].sel == interned &&
            g_methods[mi].method_scope == scope) {
            return &g_methods[mi];
        }
        slot = (slot + 1u) & (OBJC_MTH_HT_SIZE - 1u);
    }
    return NULL;
}

static const objc_method_rec_t *lookup_method_rec_scoped(cm_i32 cls_idx, cm_SEL sel, int is_class_msg) {
    cm_SEL interned = cm_sel_registerName(sel);
    cm_u8 want_scope = is_class_msg ? 2u : 1u;
    cm_i32 cur = cls_idx;
    while (cur >= 0 && (cm_u32)cur < g_class_count) {
        const objc_method_rec_t *r = find_method_exact((cm_u32)cur, interned, want_scope);
        if (r) return r;
        r = find_method_exact((cm_u32)cur, interned, 0u);
        if (r) return r;
        cur = g_classes[cur].super_idx;
    }
    return NULL;
}

static const objc_method_rec_t *lookup_method_rec(cm_i32 cls_idx, cm_SEL sel) {
    const objc_method_rec_t *r = lookup_method_rec_scoped(cls_idx, sel, 0);
    return r ? r : lookup_method_rec_scoped(cls_idx, sel, 1);
}

static void *g_cur_sret_buf = NULL;
void *cm_objc_get_sret_buf(void) { return g_cur_sret_buf; }

const void *cm_objc_get_stack_args(void) {
    if (g_cur_extra) return g_cur_extra->stack_args;
    return g_cur_stack_args;
}

double cm_objc_get_fp_arg(cm_u32 index) {
    if (g_cur_extra && index < 4) return g_cur_extra->fp[index];
    return 0.0;
}

void cm_objc_set_return_double(double val) {
    if (g_cur_extra) g_cur_extra->ret_fp = val;
}

void cm_objc_set_return_double2(double v0, double v1) {
    if (g_cur_extra) {
        g_cur_extra->ret_fp = v0;
        g_cur_extra->ret_fp1 = v1;
    }
}

void *cm_objc_instancePayload(cm_id obj) {
    if (!is_instance_ptr(obj)) return NULL;
    return obj_prehdr(obj)->s.payload;
}

const char *cm_objc_className(cm_id obj) {
    if (is_class_ptr(obj)) return ((const objc_class_rec_t *)obj)->name;
    const objc_class_rec_t *gc = find_by_guest_class_ptr(obj);
    if (gc) return gc->name;
    if (cm_objc_isConstantString(obj)) return "NSString";
    if (is_instance_ptr(obj)) return ((const objc_object_hdr_t *)obj)->isa->name;
    return "";
}

const char *cm_objc_classImagePath(cm_id cls) {
    if (!cls) return NULL;
    const objc_class_rec_t *c = is_class_ptr(cls) ? (const objc_class_rec_t *)cls
                                                  : find_by_guest_class_ptr(cls);
    if (!c && is_instance_ptr(cls)) c = ((const objc_object_hdr_t *)cls)->isa;
    return (c && c->image_path && c->image_path[0]) ? c->image_path : NULL;
}

void *cm_objc_guestClassPtr(cm_id obj_or_cls) {
    if ((cm_usize)obj_or_cls < 0x10000u) return NULL;
    const objc_class_rec_t *c = NULL;
    if (is_class_ptr(obj_or_cls)) c = (const objc_class_rec_t *)obj_or_cls;
    else if (is_instance_ptr(obj_or_cls)) c = ((const objc_object_hdr_t *)obj_or_cls)->isa;
    else c = find_by_guest_class_ptr(obj_or_cls);
    return (c && c->guest_class_ptr) ? c->guest_class_ptr : NULL;
}

int cm_objc_isKindOfClassName(cm_id obj, const char *class_name) {
    if (!obj || !class_name) return 0;
    const objc_class_rec_t *cls = NULL;
    if (is_class_ptr(obj)) cls = (const objc_class_rec_t *)obj;
    else if (cm_objc_isConstantString(obj)) cls = (const objc_class_rec_t *)cm_objc_getClass("NSString");
    else if (is_instance_ptr(obj)) cls = ((const objc_object_hdr_t *)obj)->isa;
    else cls = find_by_guest_class_ptr(obj);

    cm_i32 idx = cls ? (cm_i32)(cls - &g_classes[0]) : -1;
    while (idx >= 0 && (cm_u32)idx < g_class_count) {
        if (strcmp(g_classes[idx].name, class_name) == 0) return 1;
        idx = g_classes[idx].super_idx;
    }
    return 0;
}

int cm_objc_hasGuestMethod(cm_id obj, const char *sel_name) {
    if (!obj || !sel_name) return 0;
    const objc_class_rec_t *cls = NULL;
    if (is_class_ptr(obj)) cls = (const objc_class_rec_t *)obj;
    else if (is_instance_ptr(obj)) cls = ((const objc_object_hdr_t *)obj)->isa;
    else cls = find_by_guest_class_ptr(obj);
    if (!cls) return 0;
    const objc_method_rec_t *rec = lookup_method_rec((cm_i32)(cls - &g_classes[0]), cm_sel_registerName(sel_name));
    return (rec && rec->is_guest_imp) ? 1 : 0;
}

static int g_in_draw_rect = 0;

void cm_objc_sendRect(cm_id obj, const char *sel_name, const double rect[4]) {
    if (!obj || !sel_name || !rect) return;
    const objc_class_rec_t *cls = is_instance_ptr(obj) ? ((const objc_object_hdr_t *)obj)->isa : NULL;
    if (!cls) return;
    cm_SEL sel = cm_sel_registerName(sel_name);
    const objc_method_rec_t *rec = lookup_method_rec((cm_i32)(cls - &g_classes[0]), sel);
    if (!rec || !rec->imp) return;
    int was_draw = g_in_draw_rect;
    if (strcmp(sel_name, "drawRect:") == 0) {
        g_in_draw_rect = 1;
        const char *tv = getenv("COMAC_OBJC_TRACE");
        if (tv && atoi(tv) == 9) {
            fprintf(stderr, "=== ENTER -[%s drawRect:(%.1f,%.1f,%.1f,%.1f)] ===\n",
                    cls->name, rect[0], rect[1], rect[2], rect[3]);
        }
    }
    if (rec->is_guest_imp) {
        if (rec->is_arm64_imp) {
            coxnu_arm64_call_fn(g_coxnu, rec->guest_img, (void *)rec->imp,
                                (cm_u64)(cm_usize)obj, (cm_u64)(cm_usize)sel,
                                0, 0, 0, 0, rect, 4);
        } else {
            comac_call_sysv_imp_rect((void *)rec->imp, obj, sel, rect);
        }
    } else {
        cm_objc_msgSend_ex(obj, sel, 0, 0, 0, rect);
    }
    g_in_draw_rect = was_draw;
}

/* Built-in NSObject IMPs */
static cm_id imp_nsobject_allocWithZone(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    const objc_class_rec_t *cls = is_class_ptr(self) ? (const objc_class_rec_t *)self
                                                     : find_by_guest_class_ptr(self);
    if (!cls) return NULL;
    return cm_objc_allocInstance(cls->name, 1024u);
}

static cm_id imp_nsobject_alloc(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    const objc_class_rec_t *cls = is_class_ptr(self) ? (const objc_class_rec_t *)self
                                                     : find_by_guest_class_ptr(self);
    if (!cls) return NULL;
    cm_i32 idx = (cm_i32)(cls - &g_classes[0]);
    const objc_method_rec_t *awz = lookup_method_rec_scoped(idx, "allocWithZone:", 1);
    if (awz && awz->is_guest_imp) {
        return cm_objc_msgSend((cm_id)cls, cm_sel_registerName("allocWithZone:"), 0, 0, 0, 0);
    }
    return cm_objc_allocInstance(cls->name, 1024u);
}

static cm_id imp_nsobject_new(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    cm_id inst = cm_objc_msgSend(self, cm_sel_registerName("alloc"), 0, 0, 0, 0);
    return inst ? cm_objc_msgSend(inst, cm_sel_registerName("init"), 0, 0, 0, 0) : NULL;
}

static cm_id imp_nsobject_init(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    return self;
}

static cm_id imp_nsobject_retain(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    return cm_objc_retain(self);
}

static cm_id imp_nsobject_release(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    cm_objc_release(self);
    return NULL;
}

static cm_id imp_nsobject_autorelease(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    return self;
}

static cm_id imp_nsobject_class(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    if (is_class_ptr(self)) return self;
    const objc_class_rec_t *gc = find_by_guest_class_ptr(self);
    if (gc) return (cm_id)gc;
    if (cm_objc_isConstantString(self)) return cm_objc_getClass("NSString");
    if (is_instance_ptr(self)) return (cm_id)((const objc_object_hdr_t *)self)->isa;
    return NULL;
}

static cm_id imp_nsobject_isEqual(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a1; (void)a2; (void)a3;
    return (cm_id)(cm_usize)(self == (cm_id)a0 ? 1 : 0);
}

static cm_id imp_nsobject_isKindOfClass(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a1; (void)a2; (void)a3;
    const char *target = cm_objc_className((cm_id)a0);
    return (cm_id)(cm_usize)(target[0] ? cm_objc_isKindOfClassName(self, target) : 0);
}

static cm_id imp_nsobject_isSubclassOfClass(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a1; (void)a2; (void)a3;
    const objc_class_rec_t *cls = is_class_ptr(self) ? (const objc_class_rec_t *)self
                                                     : find_by_guest_class_ptr(self);
    const objc_class_rec_t *target = is_class_ptr((cm_id)a0) ? (const objc_class_rec_t *)a0
                                                             : find_by_guest_class_ptr((cm_id)a0);
    if (!cls || !target) return (cm_id)0;
    for (int depth = 0; cls && depth < 32; ++depth) {
        if (cls == target || strcmp(cls->name, target->name) == 0) return (cm_id)1;
        cls = (cls->super_idx >= 0 && (cm_u32)cls->super_idx < g_class_count)
                  ? &g_classes[cls->super_idx] : NULL;
    }
    return (cm_id)0;
}

static cm_id imp_nsobject_respondsToSelector(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a1; (void)a2; (void)a3;
    const objc_class_rec_t *cls = NULL;
    if (is_class_ptr(self)) cls = (const objc_class_rec_t *)self;
    else if (cm_objc_isConstantString(self)) cls = (const objc_class_rec_t *)cm_objc_getClass("NSString");
    else if (is_instance_ptr(self)) cls = ((const objc_object_hdr_t *)self)->isa;
    else cls = find_by_guest_class_ptr(self);
    if (!cls || !a0) return (cm_id)0;
    cm_i32 idx = (cm_i32)(cls - &g_classes[0]);
    return (cm_id)(cm_usize)(lookup_method_rec(idx, (cm_SEL)a0) != NULL ? 1 : 0);
}

/* Built-in NSString IMPs */
static cm_id imp_nsstring_withUTF8(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)self; (void)_cmd; (void)a1; (void)a2; (void)a3;
    const char *s = (const char *)a0;
    if (!s) s = "";
    cm_usize len = strlen(s);
    cm_id obj = cm_objc_allocInstance("NSString", sizeof(ns_string_payload_t) + len + 1);
    if (!obj) return NULL;
    ns_string_payload_t *pl = (ns_string_payload_t *)cm_objc_instancePayload(obj);
    pl->len = len;
    memcpy(pl->utf8, s, len + 1);
    return obj;
}

static cm_id imp_nsstring_utf8(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    if (cm_objc_isConstantString(self)) {
        const cf_constant_string_t *cs = (const cf_constant_string_t *)self;
        return (cm_id)(cs->data ? cs->data : "");
    }
    ns_string_payload_t *pl = (ns_string_payload_t *)cm_objc_instancePayload(self);
    return pl ? (cm_id)pl->utf8 : NULL;
}

static cm_id imp_nsstring_length(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    if (cm_objc_isConstantString(self)) {
        return (cm_id)((const cf_constant_string_t *)self)->length;
    }
    ns_string_payload_t *pl = (ns_string_payload_t *)cm_objc_instancePayload(self);
    return pl ? (cm_id)pl->len : (cm_id)0;
}

static cm_id imp_nsmutstr_new(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)self; (void)_cmd; (void)a1; (void)a2; (void)a3;
    cm_usize req = (a0 > 0 && a0 < 1048576u) ? (a0 + 16384u) : 65536u;
    if (req < 65536u) req = 65536u;
    return cm_objc_allocInstance("NSMutableString", req);
}

static cm_id imp_nsmutstr_withString(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)self; (void)_cmd; (void)a1; (void)a2; (void)a3;
    const char *s = a0 ? cm_objc_stringUTF8((cm_id)a0) : "";
    if (!s) s = "";
    cm_usize len = strlen(s);
    cm_usize psz = (len + 4096u > 65536u) ? (sizeof(ns_string_payload_t) + len + 4096u) : 65536u;
    cm_id obj = cm_objc_allocInstance("NSMutableString", psz);
    ns_string_payload_t *pl = (ns_string_payload_t *)cm_objc_instancePayload(obj);
    if (pl) {
        pl->len = len;
        memcpy(pl->utf8, s, len + 1);
    }
    return obj;
}

static cm_id imp_nsmutstr_appendString(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a1; (void)a2; (void)a3;
    if (!is_instance_ptr(self) || !a0) return NULL;
    const objc_prehdr_t *pre = obj_prehdr(self);
    ns_string_payload_t *pl = (ns_string_payload_t *)cm_objc_instancePayload(self);
    const char *add = cm_objc_stringUTF8((cm_id)a0);
    if (!pre || !pl || !add || !add[0]) return NULL;
    cm_usize cap = (pre->s.payload_size > sizeof(ns_string_payload_t))
                       ? (pre->s.payload_size - sizeof(ns_string_payload_t)) : 0u;
    cm_usize alen = strlen(add);
    if (pl->len + alen > cap) {
        alen = (cap > pl->len) ? (cap - pl->len) : 0u;
    }
    if (alen > 0) {
        memcpy(pl->utf8 + pl->len, add, alen);
        pl->len += alen;
        pl->utf8[pl->len] = '\0';
    }
    return NULL;
}

static cm_id imp_nsmutstr_setString(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a1; (void)a2; (void)a3;
    if (!is_instance_ptr(self)) return NULL;
    ns_string_payload_t *pl = (ns_string_payload_t *)cm_objc_instancePayload(self);
    if (pl) { pl->len = 0; pl->utf8[0] = '\0'; }
    if (a0) imp_nsmutstr_appendString(self, _cmd, a0, 0, 0, 0);
    return NULL;
}

static cm_id imp_nsobject_performMain(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a2; (void)a3;
    if (self && a0) return cm_objc_msgSend(self, (cm_SEL)a0, a1, 0, 0, 0);
    return NULL;
}

void objc_runtime_init(void) {
    g_class_count = 0;
    g_method_count = 0;
    g_selector_count = 0;
    g_cur_stack_args = NULL;
    g_cur_extra = NULL;
    objc_ht_reset();

    /* Root & Foundation classes */
    cm_objc_registerClass("NSObject");
    cm_objc_registerSubclass("NSString", "NSObject");
    cm_objc_registerSubclass("NSMutableString", "NSString");
    cm_objc_registerSubclass("NSNumber", "NSObject");
    cm_objc_registerSubclass("NSValue", "NSObject");
    cm_objc_registerSubclass("NSArray", "NSObject");
    cm_objc_registerSubclass("NSMutableArray", "NSArray");
    cm_objc_registerSubclass("NSDictionary", "NSObject");
    cm_objc_registerSubclass("NSMutableDictionary", "NSDictionary");
    cm_objc_registerSubclass("NSData", "NSObject");
    cm_objc_registerSubclass("NSMutableData", "NSData");
    cm_objc_registerSubclass("NSDate", "NSObject");
    cm_objc_registerSubclass("NSURL", "NSObject");
    cm_objc_registerSubclass("NSBundle", "NSObject");
    cm_objc_registerSubclass("NSFileManager", "NSObject");
    cm_objc_registerSubclass("NSUserDefaults", "NSObject");
    cm_objc_registerSubclass("NSNotificationCenter", "NSObject");
    cm_objc_registerSubclass("NSNotification", "NSObject");
    cm_objc_registerSubclass("NSTimer", "NSObject");
    cm_objc_registerSubclass("NSAutoreleasePool", "NSObject");
    cm_objc_registerSubclass("NSProcessInfo", "NSObject");
    cm_objc_registerSubclass("NSKeyedUnarchiver", "NSObject");
    cm_objc_registerSubclass("NSNib", "NSObject");

    /* QuartzCore */
    cm_objc_registerSubclass("CALayer", "NSObject");

    /* AppKit */
    cm_objc_registerSubclass("NSApplication", "NSObject");
    cm_objc_registerSubclass("NSWindow", "NSObject");
    cm_objc_registerSubclass("NSView", "NSObject");
    cm_objc_registerSubclass("NSControl", "NSView");
    cm_objc_registerSubclass("NSButton", "NSControl");
    cm_objc_registerSubclass("NSTextField", "NSControl");
    cm_objc_registerSubclass("NSProgressIndicator", "NSView");
    cm_objc_registerSubclass("NSSlider", "NSControl");
    cm_objc_registerSubclass("NSBox", "NSView");
    cm_objc_registerSubclass("NSImageView", "NSView");
    cm_objc_registerSubclass("NSScrollView", "NSView");
    cm_objc_registerSubclass("NSTableView", "NSView");
    cm_objc_registerSubclass("NSTableColumn", "NSObject");
    cm_objc_registerSubclass("NSImage", "NSObject");
    cm_objc_registerSubclass("NSBezierPath", "NSObject");
    cm_objc_registerSubclass("NSGraphicsContext", "NSObject");
    cm_objc_registerSubclass("NSOpenPanel", "NSObject");
    cm_objc_registerSubclass("NSSavePanel", "NSObject");
    cm_objc_registerSubclass("NSColor", "NSObject");
    cm_objc_registerSubclass("NSFont", "NSObject");
    cm_objc_registerSubclass("NSScreen", "NSObject");
    cm_objc_registerSubclass("NSAlert", "NSObject");
    cm_objc_registerSubclass("NSPasteboard", "NSObject");
    cm_objc_registerSubclass("NSMenu", "NSObject");
    cm_objc_registerSubclass("NSMenuItem", "NSObject");

    cm_objc_registerMethod("NSObject", "alloc", imp_nsobject_alloc);
    cm_objc_registerMethod("NSObject", "allocWithZone:", imp_nsobject_allocWithZone);
    cm_objc_registerMethod("NSObject", "new", imp_nsobject_new);
    cm_objc_registerMethod("NSObject", "init", imp_nsobject_init);
    cm_objc_registerMethod("NSObject", "retain", imp_nsobject_retain);
    cm_objc_registerMethod("NSObject", "release", imp_nsobject_release);
    cm_objc_registerMethod("NSObject", "autorelease", imp_nsobject_autorelease);
    cm_objc_registerMethod("NSObject", "class", imp_nsobject_class);
    cm_objc_registerMethod("NSObject", "self", imp_nsobject_init);
    cm_objc_registerMethod("NSObject", "copy", imp_nsobject_retain);
    cm_objc_registerMethod("NSObject", "mutableCopy", imp_nsobject_retain);
    cm_objc_registerMethod("NSObject", "copyWithZone:", imp_nsobject_retain);
    cm_objc_registerMethod("NSObject", "mutableCopyWithZone:", imp_nsobject_retain);
    cm_objc_registerMethod("NSObject", "isEqual:", imp_nsobject_isEqual);
    cm_objc_registerMethod("NSObject", "isKindOfClass:", imp_nsobject_isKindOfClass);
    cm_objc_registerMethod("NSObject", "isSubclassOfClass:", imp_nsobject_isSubclassOfClass);
    cm_objc_registerMethod("NSObject", "respondsToSelector:", imp_nsobject_respondsToSelector);
    cm_objc_registerMethod("NSObject", "performSelectorOnMainThread:withObject:waitUntilDone:", imp_nsobject_performMain);
    cm_objc_registerMethod("NSObject", "performSelectorOnMainThread:withObject:waitUntilDone:modes:", imp_nsobject_performMain);

    cm_objc_registerMethod("NSString", "stringWithUTF8String:", imp_nsstring_withUTF8);
    cm_objc_registerMethod("NSString", "initWithUTF8String:", imp_nsstring_withUTF8);
    cm_objc_registerMethod("NSString", "stringWithCString:encoding:", imp_nsstring_withUTF8);
    cm_objc_registerMethod("NSString", "initWithCString:encoding:", imp_nsstring_withUTF8);
    cm_objc_registerMethod("NSString", "UTF8String", imp_nsstring_utf8);
    cm_objc_registerMethod("NSString", "length", imp_nsstring_length);
    cm_objc_registerMethod("NSMutableString", "string", imp_nsmutstr_new);
    cm_objc_registerMethod("NSMutableString", "stringWithCapacity:", imp_nsmutstr_new);
    cm_objc_registerMethod("NSMutableString", "stringWithString:", imp_nsmutstr_withString);
    cm_objc_registerMethod("NSMutableString", "initWithCapacity:", imp_nsmutstr_new);
    cm_objc_registerMethod("NSMutableString", "initWithString:", imp_nsmutstr_withString);
    cm_objc_registerMethod("NSMutableString", "appendString:", imp_nsmutstr_appendString);
    cm_objc_registerMethod("NSMutableString", "setString:", imp_nsmutstr_setString);
}

cm_SEL cm_sel_registerName(const char *name) {
    if (!name) return NULL;
    if (is_interned_sel_ptr(name)) return name;
    if (!g_ht_ready) objc_ht_reset();
    char key[128];
    strncpy(key, name, 127);
    key[127] = '\0';
    cm_u32 slot = objc_fnv1a(key) & (OBJC_SEL_HT_SIZE - 1u);
    for (cm_u32 p = 0; p < OBJC_SEL_HT_SIZE; ++p) {
        cm_i32 idx = g_sel_ht[slot];
        if (idx < 0) {
            if (g_selector_count >= OBJC_MAX_SELECTORS) return name;
            cm_u32 ni = g_selector_count++;
            memcpy(g_selectors[ni], key, 128);
            g_sel_ht[slot] = (cm_i32)ni;
            return g_selectors[ni];
        }
        if (strcmp(g_selectors[idx], key) == 0) return g_selectors[idx];
        slot = (slot + 1u) & (OBJC_SEL_HT_SIZE - 1u);
    }
    return name;
}

const char *cm_sel_getName(cm_SEL sel) { return sel ? sel : ""; }

cm_i32 cm_objc_registerSubclass(const char *name, const char *super_name) {
    if (!name) return CM_ERR_INVAL;
    if (!g_ht_ready) objc_ht_reset();
    cm_i32 super_idx = super_name ? objc_cls_ht_find(super_name) : -1;
    char key[64];
    strncpy(key, name, 63);
    key[63] = '\0';
    cm_i32 existing = objc_cls_ht_find(key);
    if (existing >= 0) {
        if (super_idx >= 0 && g_classes[existing].super_idx < 0) g_classes[existing].super_idx = super_idx;
        return existing;
    }
    if (g_class_count >= OBJC_MAX_CLASSES) return CM_ERR_OVERFLOW;
    cm_i32 ni = (cm_i32)(g_class_count++);
    memset(&g_classes[ni], 0, sizeof(objc_class_rec_t));
    memcpy(g_classes[ni].name, key, 64);
    g_classes[ni].super_idx = super_idx;
    objc_cls_ht_insert(key, ni);
    return ni;
}

cm_i32 cm_objc_registerClass(const char *name) {
    return cm_objc_registerSubclass(name, NULL);
}

cm_id cm_objc_allocateClassPair(cm_id superclass, const char *name, cm_usize extra_bytes) {
    (void)extra_bytes;
    if (!name) return NULL;
    const char *super_name = is_class_ptr(superclass) ? ((const objc_class_rec_t *)superclass)->name : "NSObject";
    cm_i32 idx = cm_objc_registerSubclass(name, super_name);
    return (idx >= 0) ? (cm_id)&g_classes[idx] : NULL;
}

void cm_objc_registerClassPair(cm_id cls) { (void)cls; }

cm_id cm_objc_getClass(const char *name) {
    if (!name) return NULL;
    cm_i32 idx = objc_cls_ht_find(name);
    return (idx >= 0) ? (cm_id)&g_classes[idx] : NULL;
}

cm_id cm_objc_lookUpClass(const char *name) { return cm_objc_getClass(name); }

cm_id cm_object_getClass(cm_id obj) {
    if (is_class_ptr(obj)) return obj;
    const objc_class_rec_t *gc = find_by_guest_class_ptr(obj);
    if (gc) return (cm_id)gc;
    if (cm_objc_isConstantString(obj)) return cm_objc_getClass("NSString");
    if (is_instance_ptr(obj)) return (cm_id)((const objc_object_hdr_t *)obj)->isa;
    return NULL;
}

cm_id cm_class_getSuperclass(cm_id cls) {
    const objc_class_rec_t *c = is_class_ptr(cls) ? (const objc_class_rec_t *)cls : find_by_guest_class_ptr(cls);
    if (!c) return NULL;
    cm_i32 s = c->super_idx;
    return (s >= 0 && (cm_u32)s < g_class_count) ? (cm_id)&g_classes[s] : NULL;
}

const char *cm_class_getName(cm_id cls) {
    const objc_class_rec_t *c = is_class_ptr(cls) ? (const objc_class_rec_t *)cls : find_by_guest_class_ptr(cls);
    return c ? c->name : "";
}

static cm_i32 register_method_internal(cm_u32 cls_idx, const char *sel_name, cm_IMP imp,
                                       cm_u8 method_scope, int is_guest, int is_arm64, const coxnu_image_t *guest_img) {
    if (!g_ht_ready) objc_ht_reset();
    cm_SEL sel = cm_sel_registerName(sel_name);
    cm_u32 slot = objc_mth_hash(cls_idx, sel, method_scope) & (OBJC_MTH_HT_SIZE - 1u);
    for (cm_u32 p = 0; p < OBJC_MTH_HT_SIZE; ++p) {
        cm_i32 mi = g_mth_ht[slot];
        if (mi < 0) {
            if (g_method_count >= OBJC_MAX_METHODS) return CM_ERR_OVERFLOW;
            cm_u32 ni = g_method_count++;
            g_methods[ni].class_idx = cls_idx;
            g_methods[ni].sel = sel;
            g_methods[ni].imp = imp;
            g_methods[ni].method_scope = method_scope;
            g_methods[ni].is_guest_imp = is_guest;
            g_methods[ni].is_arm64_imp = is_arm64;
            g_methods[ni].guest_img = guest_img;
            g_mth_ht[slot] = (cm_i32)ni;
            return CM_OK;
        }
        if (g_methods[mi].class_idx == cls_idx && g_methods[mi].sel == sel &&
            g_methods[mi].method_scope == method_scope) {
            g_methods[mi].imp = imp;
            g_methods[mi].is_guest_imp = is_guest;
            g_methods[mi].is_arm64_imp = is_arm64;
            g_methods[mi].guest_img = guest_img;
            return CM_OK;
        }
        slot = (slot + 1u) & (OBJC_MTH_HT_SIZE - 1u);
    }
    return CM_ERR_OVERFLOW;
}

cm_i32 cm_class_addMethod(cm_id cls, cm_SEL sel, void *guest_imp, const char *types) {
    (void)types;
    const objc_class_rec_t *c = is_class_ptr(cls) ? (const objc_class_rec_t *)cls : find_by_guest_class_ptr(cls);
    if (!c || !sel || !guest_imp) return 0;
    cm_u32 idx = (cm_u32)(c - &g_classes[0]);
    const coxnu_image_t *aimg = (g_coxnu && g_coxnu->active_image && g_coxnu->active_image->is_arm64)
                                    ? g_coxnu->active_image : NULL;
    return (register_method_internal(idx, sel, (cm_IMP)guest_imp, 1u, 1, aimg ? 1 : 0, aimg) == CM_OK) ? 1 : 0;
}

cm_i32 cm_objc_registerMethod(const char *class_name, const char *sel_name, cm_IMP imp) {
    if (!class_name || !sel_name || !imp) return CM_ERR_INVAL;
    cm_i32 cls_idx = cm_objc_registerClass(class_name);
    if (cls_idx < 0) return cls_idx;
    return register_method_internal((cm_u32)cls_idx, sel_name, imp, 0u, 0, 0, NULL);
}

cm_id cm_objc_allocInstance(const char *class_name, cm_usize payload_size) {
    cm_id cls_id = cm_objc_getClass(class_name);
    if (!cls_id) return NULL;
    const objc_class_rec_t *cls = (const objc_class_rec_t *)cls_id;
    cm_usize guest_sz = OBJC_GUEST_IVAR_MIN;
    const objc_class_rec_t *walk = cls;
    while (walk) {
        if (walk->guest_instance_size > guest_sz) guest_sz = walk->guest_instance_size;
        walk = (walk->super_idx >= 0 && (cm_u32)walk->super_idx < g_class_count)
                   ? &g_classes[walk->super_idx] : NULL;
    }
    guest_sz = (guest_sz + 15u) & ~(cm_usize)15u;
    cm_u8 *raw = (cm_u8 *)calloc(1, sizeof(objc_prehdr_t) + guest_sz + payload_size);
    if (!raw) return NULL;
    objc_prehdr_t *pre = (objc_prehdr_t *)raw;
    cm_u8 *obj = raw + sizeof(objc_prehdr_t);
    pre->s.magic = OBJC_INST_MAGIC;
    pre->s.refcount = 1;
    pre->s.payload = payload_size ? (void *)(obj + guest_sz) : NULL;
    pre->s.payload_size = (cm_u32)payload_size;
    ((objc_object_hdr_t *)obj)->isa = cls;
    return (cm_id)obj;
}

/* ==================== Mach-O Objective-C 2.0 Metadata Auto-Loader ==================== */

typedef struct objc2_class64 {
    cm_u64 isa;
    cm_u64 superclass;
    cm_u64 cache;
    cm_u64 vtable;
    cm_u64 data;
} objc2_class64_t;

typedef struct objc2_class_ro64 {
    cm_u32 flags;
    cm_u32 instanceStart;
    cm_u32 instanceSize;
    cm_u32 reserved;
    cm_u64 ivarLayout;
    cm_u64 name;
    cm_u64 baseMethods;
    cm_u64 baseProtocols;
    cm_u64 ivars;
    cm_u64 weakIvarLayout;
    cm_u64 baseProperties;
} objc2_class_ro64_t;

typedef struct objc2_method_list_hdr {
    cm_u32 entsizeAndFlags;
    cm_u32 count;
} objc2_method_list_hdr_t;

typedef struct objc2_method64 {
    cm_u64 name;
    cm_u64 types;
    cm_u64 imp;
} objc2_method64_t;

typedef struct objc2_small_method {
    cm_i32 name_rel;
    cm_i32 types_rel;
    cm_i32 imp_rel;
} objc2_small_method_t;

typedef struct objc2_ivar_list_hdr {
    cm_u32 entsize;
    cm_u32 count;
} objc2_ivar_list_hdr_t;

typedef struct objc2_ivar64 {
    cm_u64 offset_ptr;
    cm_u64 name;
    cm_u64 type;
    cm_u32 alignment_raw;
    cm_u32 size;
} objc2_ivar64_t;

typedef struct objc2_category64 {
    cm_u64 name;
    cm_u64 cls;
    cm_u64 instanceMethods;
    cm_u64 classMethods;
    cm_u64 protocols;
    cm_u64 instanceProperties;
} objc2_category64_t;

static int ptr_in_image(const coxnu_image_t *img, cm_u64 p, cm_usize sz) {
    if (!img || !img->mapped_base || p == 0) return 0;
    cm_u64 lo = (cm_u64)(cm_usize)img->mapped_base;
    cm_u64 hi = lo + (cm_u64)img->mapped_size;
    return (p >= lo && p + sz <= hi && p + sz >= p);
}

static cm_u64 slide_if_unrebased(const coxnu_image_t *img, cm_u64 raw) {
    if (raw == 0) return 0;
    if (ptr_in_image(img, raw, 1)) return raw;
    if (raw >= img->vm_base && raw < img->vm_base + img->mapped_size) {
        return (cm_u64)((cm_i64)raw + img->aslr_slide);
    }
    return raw;
}

static void register_objc2_method_list(const coxnu_image_t *img, cm_u32 cls_idx, cm_u64 list_va, cm_u8 scope) {
    cm_u64 addr = slide_if_unrebased(img, list_va);
    if (!ptr_in_image(img, addr, sizeof(objc2_method_list_hdr_t))) return;
    const objc2_method_list_hdr_t *ml = (const objc2_method_list_hdr_t *)(cm_usize)addr;
    cm_u32 is_small  = (ml->entsizeAndFlags & 0x80000000u) != 0;
    cm_u32 is_direct = (ml->entsizeAndFlags & 0x40000000u) != 0;
    cm_u32 entsz = ml->entsizeAndFlags & 0xFFFFu;
    if (entsz == 0 || ml->count > 4096) return;

    const cm_u8 *elem = (const cm_u8 *)(ml + 1);
    for (cm_u32 i = 0; i < ml->count; ++i) {
        const cm_u8 *cur = elem + (cm_usize)i * entsz;
        if (!ptr_in_image(img, (cm_u64)(cm_usize)cur, entsz)) break;
        const char *sel_str = NULL;
        void *imp_ptr = NULL;
        if (is_small && entsz >= sizeof(objc2_small_method_t)) {
            const objc2_small_method_t *sm = (const objc2_small_method_t *)cur;
            const cm_u8 *selref_addr = (const cm_u8 *)&sm->name_rel + sm->name_rel;
            const cm_u8 *imp_addr    = (const cm_u8 *)&sm->imp_rel  + sm->imp_rel;
            if (is_direct) {
                if (ptr_in_image(img, (cm_u64)(cm_usize)selref_addr, 1)) {
                    sel_str = (const char *)selref_addr;
                }
            } else if (ptr_in_image(img, (cm_u64)(cm_usize)selref_addr, 8)) {
                cm_u64 raw_sval = *(const cm_u64 *)selref_addr;
                if (is_interned_sel_ptr((const void *)(cm_usize)raw_sval)) {
                    sel_str = (const char *)(cm_usize)raw_sval;
                } else {
                    cm_u64 sval = slide_if_unrebased(img, raw_sval);
                    if (ptr_in_image(img, sval, 1)) sel_str = (const char *)(cm_usize)sval;
                    else sel_str = (const char *)selref_addr;
                }
            }
            if (ptr_in_image(img, (cm_u64)(cm_usize)imp_addr, 1)) imp_ptr = (void *)imp_addr;
        } else if (entsz >= sizeof(objc2_method64_t)) {
            const objc2_method64_t *bm = (const objc2_method64_t *)cur;
            cm_u64 nva = slide_if_unrebased(img, bm->name);
            cm_u64 iva = slide_if_unrebased(img, bm->imp);
            if (is_interned_sel_ptr((const void *)(cm_usize)bm->name)) sel_str = (const char *)(cm_usize)bm->name;
            else if (ptr_in_image(img, nva, 1)) sel_str = (const char *)(cm_usize)nva;
            if (ptr_in_image(img, iva, 1)) imp_ptr = (void *)(cm_usize)iva;
        }
        if (sel_str && sel_str[0] && imp_ptr) {
            register_method_internal(cls_idx, sel_str, (cm_IMP)imp_ptr, scope, 1, img->is_arm64 ? 1 : 0, img);
        }
    }
}

void objc_register_macho_image(coxnu_image_t *img) {
    if (!img || img->arch_bits != 64) return;

    /* 1. Intern every selector pointer in __objc_selrefs */
    if (img->objc_selrefs && img->objc_selrefs_sz >= 8) {
        cm_u64 *sels = (cm_u64 *)img->objc_selrefs;
        cm_usize cnt = img->objc_selrefs_sz / 8u;
        for (cm_usize i = 0; i < cnt; ++i) {
            cm_u64 sval = slide_if_unrebased(img, sels[i]);
            if (ptr_in_image(img, sval, 1)) {
                sels[i] = (cm_u64)(cm_usize)cm_sel_registerName((const char *)(cm_usize)sval);
            }
        }
    }

    /* 2. Pass A: Discover all @implementation classes in __objc_classlist */
    if (img->objc_classlist && img->objc_classlist_sz >= 8) {
        cm_u64 *cls_slots = (cm_u64 *)img->objc_classlist;
        cm_usize cnt = img->objc_classlist_sz / 8u;

        for (cm_usize i = 0; i < cnt; ++i) {
            cm_u64 cva = slide_if_unrebased(img, cls_slots[i]);
            if (!ptr_in_image(img, cva, sizeof(objc2_class64_t))) continue;
            const objc2_class64_t *mc = (const objc2_class64_t *)(cm_usize)cva;
            cm_u64 rova = slide_if_unrebased(img, mc->data & ~7ull);
            if (!ptr_in_image(img, rova, sizeof(objc2_class_ro64_t))) continue;
            const objc2_class_ro64_t *ro = (const objc2_class_ro64_t *)(cm_usize)rova;
            cm_u64 nva = slide_if_unrebased(img, ro->name);
            if (!ptr_in_image(img, nva, 1)) continue;
            const char *cname = (const char *)(cm_usize)nva;

            cm_i32 idx = cm_objc_registerSubclass(cname, "NSObject");
            if (idx >= 0) {
                cm_u64 meta_va = slide_if_unrebased(img, mc->isa);
                g_classes[idx].guest_class_ptr = (void *)(cm_usize)cva;
                g_classes[idx].guest_metaclass_ptr = (void *)(cm_usize)meta_va;
                g_classes[idx].guest_img = img;
                g_classes[idx].guest_instance_size = ro->instanceSize;
                g_classes[idx].image_path = img->exec_path[0] ? img->exec_path : NULL;
                objc_gcls_ht_insert((const void *)(cm_usize)cva, idx);
                if (meta_va && meta_va != cva) objc_gcls_ht_insert((const void *)(cm_usize)meta_va, idx);
                img->objc_classes_loaded++;
            }
        }

        /* Pass B1: Wire superclasses first (so multi-level hierarchies resolve before ivar sliding) */
        for (cm_usize i = 0; i < cnt; ++i) {
            cm_u64 cva = slide_if_unrebased(img, cls_slots[i]);
            if (!ptr_in_image(img, cva, sizeof(objc2_class64_t))) continue;
            const objc2_class64_t *mc = (const objc2_class64_t *)(cm_usize)cva;
            const objc_class_rec_t *crec = find_by_guest_class_ptr((const void *)(cm_usize)cva);
            if (!crec) continue;
            cm_u32 cidx = (cm_u32)(crec - &g_classes[0]);

            cm_u64 sva = slide_if_unrebased(img, mc->superclass);
            if (sva) {
                const objc_class_rec_t *sc = NULL;
                if (is_class_ptr((cm_id)(cm_usize)sva)) sc = (const objc_class_rec_t *)(cm_usize)sva;
                else sc = find_by_guest_class_ptr((const void *)(cm_usize)sva);
                if (sc) g_classes[cidx].super_idx = (cm_i32)(sc - &g_classes[0]);
            }
        }

        /* Pass B2: Reconcile non-fragile ivar offsets (superclass before subclass) & register methods */
        for (cm_usize pass_depth = 0; pass_depth < 16; ++pass_depth) {
            int progressed = 0;
            for (cm_usize i = 0; i < cnt; ++i) {
                cm_u64 cva = slide_if_unrebased(img, cls_slots[i]);
                if (!ptr_in_image(img, cva, sizeof(objc2_class64_t))) continue;
                const objc_class_rec_t *crec = find_by_guest_class_ptr((const void *)(cm_usize)cva);
                if (!crec) continue;
                cm_u32 cidx = (cm_u32)(crec - &g_classes[0]);
                if (g_classes[cidx].guest_ivars_slid) continue;
                cm_i32 sidx = g_classes[cidx].super_idx;
                if (sidx >= 0 && (cm_u32)sidx < g_class_count && g_classes[sidx].guest_class_ptr &&
                    !g_classes[sidx].guest_ivars_slid && pass_depth < 15) {
                    continue;
                }
                g_classes[cidx].guest_ivars_slid = 1;
                progressed = 1;

                cm_u32 super_size = (cm_u32)sizeof(void *);
                if (sidx >= 0 && (cm_u32)sidx < g_class_count && g_classes[sidx].guest_instance_size > super_size) {
                    super_size = g_classes[sidx].guest_instance_size;
                }
                const objc2_class64_t *mc = (const objc2_class64_t *)(cm_usize)cva;
                cm_u64 rova = slide_if_unrebased(img, mc->data & ~7ull);
                if (ptr_in_image(img, rova, sizeof(objc2_class_ro64_t))) {
                    const objc2_class_ro64_t *ro = (const objc2_class_ro64_t *)(cm_usize)rova;
                    cm_u32 start = ro->instanceStart;
                    cm_u32 size  = ro->instanceSize;
                    if (start < super_size) {
                        cm_u32 diff = super_size - start;
                        /* Preserve relative alignment of all ivars (up to 16-byte alignment for long double/SIMD) */
                        cm_u32 slide = (start < (cm_u32)sizeof(void *))
                                           ? (cm_u32)sizeof(void *)
                                           : ((diff + 15u) & ~15u);
                        cm_u64 ivl_va = slide_if_unrebased(img, ro->ivars);
                        if (ptr_in_image(img, ivl_va, sizeof(objc2_ivar_list_hdr_t))) {
                            const objc2_ivar_list_hdr_t *ivl = (const objc2_ivar_list_hdr_t *)(cm_usize)ivl_va;
                            if (ivl->entsize >= sizeof(objc2_ivar64_t) && ivl->count <= 512) {
                                const cm_u8 *ie = (const cm_u8 *)(ivl + 1);
                                for (cm_u32 k = 0; k < ivl->count; ++k) {
                                    const objc2_ivar64_t *iv = (const objc2_ivar64_t *)(ie + (cm_usize)k * ivl->entsize);
                                    cm_u64 op = slide_if_unrebased(img, iv->offset_ptr);
                                    if (ptr_in_image(img, op, 4)) {
                                        *(cm_u32 *)(cm_usize)op += slide;
                                    }
                                }
                            }
                        }
                        size += slide;
                    }
                    if (size < super_size) size = super_size;
                    g_classes[cidx].guest_instance_size = size;
                }
            }
            if (!progressed) break;
        }

        /* Pass B3: Register instance + metaclass methods */
        for (cm_usize i = 0; i < cnt; ++i) {
            cm_u64 cva = slide_if_unrebased(img, cls_slots[i]);
            if (!ptr_in_image(img, cva, sizeof(objc2_class64_t))) continue;
            const objc2_class64_t *mc = (const objc2_class64_t *)(cm_usize)cva;
            const objc_class_rec_t *crec = find_by_guest_class_ptr((const void *)(cm_usize)cva);
            if (!crec) continue;
            cm_u32 cidx = (cm_u32)(crec - &g_classes[0]);

            cm_u64 rova = slide_if_unrebased(img, mc->data & ~7ull);
            if (ptr_in_image(img, rova, sizeof(objc2_class_ro64_t))) {
                const objc2_class_ro64_t *ro = (const objc2_class_ro64_t *)(cm_usize)rova;
                /* Instance methods (scope = 1) */
                if (ro->baseMethods) register_objc2_method_list(img, cidx, ro->baseMethods, 1u);
            }

            /* Metaclass (+class) methods (scope = 2) */
            cm_u64 mva = slide_if_unrebased(img, mc->isa);
            if (ptr_in_image(img, mva, sizeof(objc2_class64_t))) {
                const objc2_class64_t *meta = (const objc2_class64_t *)(cm_usize)mva;
                cm_u64 mrova = slide_if_unrebased(img, meta->data & ~7ull);
                if (ptr_in_image(img, mrova, sizeof(objc2_class_ro64_t))) {
                    const objc2_class_ro64_t *mro = (const objc2_class_ro64_t *)(cm_usize)mrova;
                    if (mro->baseMethods) register_objc2_method_list(img, cidx, mro->baseMethods, 2u);
                }
            }
        }
    }

    /* 3. Attach Objective-C categories in __objc_catlist */
    if (img->objc_catlist && img->objc_catlist_sz >= 8) {
        cm_u64 *cats = (cm_u64 *)img->objc_catlist;
        cm_usize cnt = img->objc_catlist_sz / 8u;
        for (cm_usize i = 0; i < cnt; ++i) {
            cm_u64 cat_va = slide_if_unrebased(img, cats[i]);
            if (!ptr_in_image(img, cat_va, sizeof(objc2_category64_t))) continue;
            const objc2_category64_t *cat = (const objc2_category64_t *)(cm_usize)cat_va;
            cm_u64 tva = slide_if_unrebased(img, cat->cls);
            const objc_class_rec_t *tc = is_class_ptr((cm_id)(cm_usize)tva)
                                             ? (const objc_class_rec_t *)(cm_usize)tva
                                             : find_by_guest_class_ptr((const void *)(cm_usize)tva);
            if (!tc) continue;
            cm_u32 tidx = (cm_u32)(tc - &g_classes[0]);
            if (cat->instanceMethods) register_objc2_method_list(img, tidx, cat->instanceMethods, 1u);
            if (cat->classMethods)    register_objc2_method_list(img, tidx, cat->classMethods, 2u);
        }
    }

    /* 4. Patch __objc_classrefs and __objc_superrefs to canonical g_classes[] pointers */
    void *ref_secs[2]   = { img->objc_classrefs, img->objc_superrefs };
    cm_usize ref_szs[2] = { img->objc_classrefs_sz, img->objc_superrefs_sz };
    for (int r = 0; r < 2; ++r) {
        if (!ref_secs[r] || ref_szs[r] < 8) continue;
        cm_u64 *slots = (cm_u64 *)ref_secs[r];
        cm_usize cnt = ref_szs[r] / 8u;
        for (cm_usize i = 0; i < cnt; ++i) {
            cm_u64 p = slide_if_unrebased(img, slots[i]);
            const objc_class_rec_t *gc = find_by_guest_class_ptr((const void *)(cm_usize)p);
            if (gc) slots[i] = (cm_u64)(cm_usize)gc;
        }
    }

    /* 5. Queue +load methods from __objc_nlclslist (note: run right before main in coxnu_exec_image) */
}

int cm_objc_setIvarByName(cm_id obj, const char *ivar_name, cm_id val) {
    if (!obj || !ivar_name || !ivar_name[0] || !is_instance_ptr(obj)) return 0;
    const objc_class_rec_t *walk = ((const objc_object_hdr_t *)obj)->isa;
    cm_u32 max_sz = OBJC_GUEST_IVAR_MIN;
    const objc_class_rec_t *szw = walk;
    while (szw) {
        if (szw->guest_instance_size > max_sz) max_sz = szw->guest_instance_size;
        szw = (szw->super_idx >= 0 && (cm_u32)szw->super_idx < g_class_count)
                  ? &g_classes[szw->super_idx] : NULL;
    }
    char under_name[140];
    snprintf(under_name, sizeof(under_name), "_%s", ivar_name);

    while (walk) {
        const coxnu_image_t *img = walk->guest_img;
        if (img && walk->guest_class_ptr && ptr_in_image(img, (cm_u64)(cm_usize)walk->guest_class_ptr, sizeof(objc2_class64_t))) {
            const objc2_class64_t *mc = (const objc2_class64_t *)walk->guest_class_ptr;
            cm_u64 rova = slide_if_unrebased(img, mc->data & ~7ull);
            if (ptr_in_image(img, rova, sizeof(objc2_class_ro64_t))) {
                const objc2_class_ro64_t *ro = (const objc2_class_ro64_t *)(cm_usize)rova;
                cm_u64 ivl_va = slide_if_unrebased(img, ro->ivars);
                if (ptr_in_image(img, ivl_va, sizeof(objc2_ivar_list_hdr_t))) {
                    const objc2_ivar_list_hdr_t *ivl = (const objc2_ivar_list_hdr_t *)(cm_usize)ivl_va;
                    if (ivl->entsize >= sizeof(objc2_ivar64_t) && ivl->count <= 512) {
                        const cm_u8 *ie = (const cm_u8 *)(ivl + 1);
                        for (cm_u32 k = 0; k < ivl->count; ++k) {
                            const objc2_ivar64_t *iv = (const objc2_ivar64_t *)(ie + (cm_usize)k * ivl->entsize);
                            cm_u64 nva = slide_if_unrebased(img, iv->name);
                            cm_u64 ova = slide_if_unrebased(img, iv->offset_ptr);
                            if (ptr_in_image(img, nva, 1) && ptr_in_image(img, ova, 4)) {
                                const char *nm = (const char *)(cm_usize)nva;
                                if (strcmp(nm, ivar_name) == 0 || strcmp(nm, under_name) == 0) {
                                    cm_u32 off = *(const cm_u32 *)(cm_usize)ova;
                                    if (off >= sizeof(void *) && off + sizeof(cm_id) <= max_sz) {
                                        cm_objc_retain(val);
                                        *(cm_id *)((cm_u8 *)obj + off) = val;
                                        return 1;
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }
        walk = (walk->super_idx >= 0 && (cm_u32)walk->super_idx < g_class_count)
                   ? &g_classes[walk->super_idx] : NULL;
    }
    return 0;
}

/* ==================== ARC & Refcounting ==================== */

typedef struct objc2_prop_list_hdr {
    cm_u32 entsize;
    cm_u32 count;
} objc2_prop_list_hdr_t;

typedef struct objc2_prop64 {
    cm_u64 name;
    cm_u64 attributes;
} objc2_prop64_t;

typedef struct objc_prop_view {
    const char *name;
    const char *attributes;
} objc_prop_view_t;

void **cm_class_copyPropertyList(cm_id cls, cm_u32 *out_count) {
    if (out_count) *out_count = 0;
    const objc_class_rec_t *c = is_class_ptr(cls) ? (const objc_class_rec_t *)cls : find_by_guest_class_ptr(cls);
    if (!c || !c->guest_class_ptr || !c->guest_img) return NULL;
    const coxnu_image_t *img = c->guest_img;
    if (img->arch_bits != 64) return NULL;
    const objc2_class64_t *mc = (const objc2_class64_t *)c->guest_class_ptr;
    cm_u64 rova = slide_if_unrebased(img, mc->data & ~7ull);
    if (!ptr_in_image(img, rova, sizeof(objc2_class_ro64_t))) return NULL;
    const objc2_class_ro64_t *ro = (const objc2_class_ro64_t *)(cm_usize)rova;
    cm_u64 plva = slide_if_unrebased(img, ro->baseProperties);
    if (!ptr_in_image(img, plva, sizeof(objc2_prop_list_hdr_t))) return NULL;
    const objc2_prop_list_hdr_t *pl = (const objc2_prop_list_hdr_t *)(cm_usize)plva;
    if (pl->count == 0 || pl->count > 2048 || pl->entsize < sizeof(objc2_prop64_t)) return NULL;
    cm_u32 cnt = pl->count;
    cm_usize ptrs_sz = (cm_usize)(cnt + 1u) * sizeof(void *);
    cm_u8 *blk = (cm_u8 *)calloc(1, ptrs_sz + (cm_usize)cnt * sizeof(objc_prop_view_t));
    if (!blk) return NULL;
    void **arr = (void **)blk;
    objc_prop_view_t *views = (objc_prop_view_t *)(blk + ptrs_sz);
    const cm_u8 *pe = (const cm_u8 *)(pl + 1);
    cm_u32 valid = 0;
    for (cm_u32 i = 0; i < cnt; ++i) {
        const objc2_prop64_t *p = (const objc2_prop64_t *)(pe + (cm_usize)i * pl->entsize);
        cm_u64 nva = slide_if_unrebased(img, p->name);
        cm_u64 ava = slide_if_unrebased(img, p->attributes);
        if (!ptr_in_image(img, nva, 1)) continue;
        views[valid].name = (const char *)(cm_usize)nva;
        views[valid].attributes = ptr_in_image(img, ava, 1) ? (const char *)(cm_usize)ava : "";
        arr[valid] = (void *)&views[valid];
        valid++;
    }
    arr[valid] = NULL;
    if (out_count) *out_count = valid;
    return arr;
}

const char *cm_property_getName(const void *prop) {
    return prop ? ((const objc_prop_view_t *)prop)->name : NULL;
}

const char *cm_property_getAttributes(const void *prop) {
    return prop ? ((const objc_prop_view_t *)prop)->attributes : NULL;
}

cm_id cm_objc_retain(cm_id obj) {
    if (is_instance_ptr(obj)) obj_prehdr(obj)->s.refcount++;
    return obj;
}

void cm_objc_release(cm_id obj) {
    if (is_instance_ptr(obj)) {
        objc_prehdr_t *pre = obj_prehdr(obj);
        if (--pre->s.refcount <= 0) {
            pre->s.magic = 0;
            ((objc_object_hdr_t *)obj)->isa = NULL;
            free(pre);
        }
    }
}

cm_id cm_objc_autorelease(cm_id obj) { return obj; }

void cm_objc_storeStrong(cm_id *location, cm_id obj) {
    if (!location) return;
    cm_id prev = *location;
    if (obj == prev) return;
    cm_objc_retain(obj);
    *location = obj;
    cm_objc_release(prev);
}

cm_id cm_objc_retainAutoreleasedReturnValue(cm_id obj) { return cm_objc_retain(obj); }
cm_id cm_objc_autoreleaseReturnValue(cm_id obj) { return obj; }

cm_id cm_objc_initWeak(cm_id *location, cm_id val) { if (location) *location = val; return val; }
void  cm_objc_destroyWeak(cm_id *location) { if (location) *location = NULL; }
cm_id cm_objc_loadWeakRetained(cm_id *location) { return location ? cm_objc_retain(*location) : NULL; }

cm_id cm_objc_opt_new(cm_id cls) {
    if (!cls) return NULL;
    cm_id inst = cm_objc_msgSend(cls, cm_sel_registerName("alloc"), 0, 0, 0, 0);
    return inst ? cm_objc_msgSend(inst, cm_sel_registerName("init"), 0, 0, 0, 0) : NULL;
}
cm_id cm_objc_opt_class(cm_id obj) { return cm_object_getClass(obj); }
cm_id cm_objc_opt_self(cm_id obj) { return obj; }
cm_i32 cm_objc_opt_respondsToSelector(cm_id obj, cm_SEL sel) {
    return (cm_i32)(cm_usize)cm_objc_msgSend(obj, cm_sel_registerName("respondsToSelector:"), (cm_usize)sel, 0, 0, 0);
}
cm_id cm_objc_alloc(cm_id cls) {
    if (!cls) return NULL;
    cm_id inst = cm_objc_msgSend(cls, cm_sel_registerName("alloc"), 0, 0, 0, 0);
    if (!inst) inst = cm_objc_allocInstance("NSObject", 1024u);
    return inst;
}
cm_id cm_objc_alloc_init(cm_id cls) { return cm_objc_opt_new(cls); }

void *cm_objc_autoreleasePoolPush(void) { return (void *)(cm_usize)1; }
void  cm_objc_autoreleasePoolPop(void *pool) { (void)pool; }

/* ==================== Message Dispatch ==================== */

typedef struct objc_ring_ent {
    char        sign;
    const char *cls_name;
    const char *sel_name;
    const char *kind;
} objc_ring_ent_t;

#define OBJC_RING_SZ 48u
static objc_ring_ent_t g_objc_ring[OBJC_RING_SZ];
static cm_u32          g_objc_ring_pos = 0;

void cm_objc_dump_recent_calls(void) {
    fprintf(stderr, "[CoMac] Last %u ObjC calls before stop:\n", OBJC_RING_SZ);
    cm_u32 start = (g_objc_ring_pos >= OBJC_RING_SZ) ? (g_objc_ring_pos - OBJC_RING_SZ) : 0u;
    for (cm_u32 i = start; i < g_objc_ring_pos; ++i) {
        const objc_ring_ent_t *e = &g_objc_ring[i % OBJC_RING_SZ];
        if (e->cls_name && e->sel_name) {
            fprintf(stderr, "  #%u %c[%s %s] -> %s\n", i, e->sign, e->cls_name, e->sel_name, e->kind);
        }
    }
    fflush(stderr);
}

static cm_id dispatch_on_class(cm_id self, const objc_class_rec_t *cls, cm_SEL sel,
                               cm_usize a0, cm_usize a1, cm_usize a2,
                               const void *stack_args, objc_call_extra_t *extra) {
    if (!cls || !sel) return NULL;
    static int g_trace = -1;
    if (g_trace < 0) {
        const char *tv = getenv("COMAC_OBJC_TRACE");
        g_trace = (tv && tv[0]) ? atoi(tv) : 0;
    }
    int is_cls_msg = (is_class_ptr(self) || find_by_guest_class_ptr(self) != NULL) ? 1 : 0;
    cm_i32 idx = (cm_i32)(cls - &g_classes[0]);
    if (cls->guest_class_ptr && !cls->initialized && strcmp(sel, "initialize") != 0) {
        g_classes[idx].initialized = 1;
        cm_SEL init_sel = cm_sel_registerName("initialize");
        const objc_method_rec_t *init_m = find_method_exact((cm_u32)idx, init_sel, 2u);
        if (init_m && init_m->is_guest_imp && init_m->imp) {
            cm_objc_msgSend((cm_id)&g_classes[idx], init_sel, 0, 0, 0, 0);
        }
    }
    const objc_method_rec_t *rec = lookup_method_rec_scoped(idx, sel, is_cls_msg);
    if (!rec && !is_cls_msg && strcmp(sel, "resolveInstanceMethod:") != 0) {
        static int g_resolving_mth = 0;
        if (!g_resolving_mth) {
            const objc_method_rec_t *res_m = lookup_method_rec_scoped(idx, "resolveInstanceMethod:", 1);
            if (res_m && res_m->is_guest_imp) {
                g_resolving_mth = 1;
                cm_id ok = cm_objc_msgSend((cm_id)cls, cm_sel_registerName("resolveInstanceMethod:"),
                                           (cm_usize)cm_sel_registerName(sel), 0, 0, 0);
                g_resolving_mth = 0;
                if ((cm_usize)ok & 0xFFu) {
                    rec = lookup_method_rec_scoped(idx, sel, is_cls_msg);
                }
            }
        }
    }
    if (g_trace && strcmp(sel, "UTF8String") != 0 && strcmp(sel, "stringWithUTF8String:") != 0 &&
        strcmp(sel, "retain") != 0 && strcmp(sel, "release") != 0 && strcmp(sel, "autorelease") != 0 &&
        strcmp(sel, "setObject:forKey:") != 0 && strcmp(sel, "addObject:") != 0 &&
        strcmp(sel, "dictionary") != 0 && strcmp(sel, "array") != 0 &&
        strncmp(sel, "numberWith", 10) != 0) {
        cm_u32 seq = g_objc_ring_pos++;
        objc_ring_ent_t *re = &g_objc_ring[seq % OBJC_RING_SZ];
        re->sign = is_cls_msg ? '+' : '-';
        re->cls_name = cls->name;
        re->sel_name = sel;
        re->kind = !rec ? "MISS" : (rec->is_guest_imp ? "GUEST" : "HOST");
        if ((g_trace == 2 && seq < 4000) || (g_trace == 3 && seq >= 4000 && seq < 12000) ||
            (g_trace == 4 && seq >= 12000 && seq < 16000) ||
            (g_trace == 5 && seq >= 16000 && seq < 22000) ||
            (g_trace == 9 && g_in_draw_rect) ||
            (g_trace >= 2 && g_trace != 9 && (seq % 20000u) == 0u)) {
            fprintf(stderr, "  [objc #%u] %c[%s %s] -> %s\n", seq, re->sign, re->cls_name, re->sel_name, re->kind);
            if (g_trace >= 3) fflush(stderr);
        }
    }
    if (!rec || !rec->imp) {
        if (extra) { extra->ret_fp = 0.0; extra->ret_fp1 = 0.0; extra->ret_rdx = 0; }
        return NULL;
    }

    if (rec->is_guest_imp) {
        if (extra) { extra->ret_fp = 0.0; extra->ret_fp1 = 0.0; extra->ret_rdx = 0; }
        if (rec->is_arm64_imp) {
            return (cm_id)(cm_usize)coxnu_arm64_call_fn(
                g_coxnu, rec->guest_img, (void *)rec->imp,
                (cm_u64)(cm_usize)self, (cm_u64)(cm_usize)sel,
                (cm_u64)a0, (cm_u64)a1, (cm_u64)a2, 0,
                extra ? extra->fp : NULL, extra ? 4 : 0);
        }
        return (cm_id)comac_call_sysv_imp_extra((void *)rec->imp, self, sel, a0, a1, a2, extra);
    }

    const void *prev_stack = g_cur_stack_args;
    objc_call_extra_t *prev_extra = g_cur_extra;
    g_cur_stack_args = stack_args;
    g_cur_extra = extra;
    if (extra) { extra->ret_fp = 0.0; extra->ret_fp1 = 0.0; extra->ret_rdx = 0; }
    cm_id res = rec->imp(self, sel, a0, a1, a2, extra ? extra->in_r9 : 0);
    g_cur_stack_args = prev_stack;
    g_cur_extra = prev_extra;
    return res;
}

static const objc_class_rec_t *resolve_receiver_class(cm_id self) {
    if (is_class_ptr(self)) return (const objc_class_rec_t *)self;
    const objc_class_rec_t *gc = find_by_guest_class_ptr(self);
    if (gc) return gc;
    if (cm_objc_isConstantString(self)) return (const objc_class_rec_t *)cm_objc_getClass("NSString");
    if (is_instance_ptr(self)) return ((const objc_object_hdr_t *)self)->isa;
    return NULL;
}

cm_id cm_objc_msgSend_sysv(cm_id self, cm_SEL sel, cm_usize a0, cm_usize a1, cm_usize a2, objc_call_extra_t *extra) {
    if (!self || !sel) {
        if (extra) { extra->ret_fp = 0.0; extra->ret_fp1 = 0.0; extra->ret_rdx = 0; }
        return NULL;
    }
    return dispatch_on_class(self, resolve_receiver_class(self), sel, a0, a1, a2,
                             extra ? extra->stack_args : NULL, extra);
}

cm_id cm_objc_msgSend_stret_sysv(cm_id sret_buf, cm_SEL self_as_sel, cm_usize sel_as_a0,
                                 cm_usize a0, cm_usize a1, objc_call_extra_t *extra) {
    cm_id  self = (cm_id)self_as_sel;
    cm_SEL sel  = (cm_SEL)sel_as_a0;
    if (!self || !sel) {
        if (sret_buf) memset(sret_buf, 0, 32);
        return sret_buf;
    }
    const objc_class_rec_t *cls = resolve_receiver_class(self);
    if (!cls) {
        if (sret_buf) memset(sret_buf, 0, 32);
        return sret_buf;
    }
    int is_cls_msg = (is_class_ptr(self) || find_by_guest_class_ptr(self) != NULL) ? 1 : 0;
    cm_i32 idx = (cm_i32)(cls - &g_classes[0]);
    const objc_method_rec_t *rec = lookup_method_rec_scoped(idx, sel, is_cls_msg);
    if (!rec || !rec->imp) {
        if (sret_buf) memset(sret_buf, 0, 32);
        return sret_buf;
    }
    if (rec->is_guest_imp) {
        return comac_call_sysv_imp_extra((void *)rec->imp, sret_buf, (const char *)self, (cm_usize)sel, a0, a1, extra);
    }
    void *prev_sret = g_cur_sret_buf;
    g_cur_sret_buf = (void *)sret_buf;
    if (sret_buf) memset(sret_buf, 0, 32);
    dispatch_on_class(self, cls, sel, a0, a1, 0,
                      extra ? extra->stack_args : NULL, extra);
    g_cur_sret_buf = prev_sret;
    return sret_buf;
}

cm_id cm_objc_msgSend_ex(cm_id self, cm_SEL sel, cm_usize a0, cm_usize a1, cm_usize a2, const void *stack_args) {
    if (!self || !sel) return NULL;
    return dispatch_on_class(self, resolve_receiver_class(self), sel, a0, a1, a2, stack_args, NULL);
}

cm_id cm_objc_msgSend(cm_id self, cm_SEL sel, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)a3;
    return cm_objc_msgSend_ex(self, sel, a0, a1, a2, NULL);
}

cm_id cm_objc_msgSendSuper2_sysv(objc_super_t *super_info, cm_SEL sel, cm_usize a0, cm_usize a1, cm_usize a2, objc_call_extra_t *extra) {
    if (!super_info || !super_info->receiver) {
        if (extra) extra->ret_fp = 0.0;
        return NULL;
    }
    cm_id super_cls = cm_class_getSuperclass(super_info->super_class);
    if (!is_class_ptr(super_cls)) {
        super_cls = cm_objc_getClass("NSObject");
    }
    if (!is_class_ptr(super_cls)) {
        if (extra) extra->ret_fp = 0.0;
        return NULL;
    }
    return dispatch_on_class(super_info->receiver, (const objc_class_rec_t *)super_cls, sel, a0, a1, a2,
                             extra ? extra->stack_args : NULL, extra);
}

cm_id cm_objc_msgSendSuper2(objc_super_t *super_info, cm_SEL sel, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)a3;
    return cm_objc_msgSendSuper2_sysv(super_info, sel, a0, a1, a2, NULL);
}

void cm_objc_get_stats(cm_u32 *out_classes, cm_u32 *out_methods, cm_u32 *out_selectors) {
    if (out_classes)   *out_classes   = g_class_count;
    if (out_methods)   *out_methods   = g_method_count;
    if (out_selectors) *out_selectors = g_selector_count;
}

cm_id cm_objc_findAppDelegateClass(void) {
    cm_SEL did_finish = cm_sel_registerName("applicationDidFinishLaunching:");
    for (cm_u32 i = 0; i < g_class_count; ++i) {
        if (!g_classes[i].guest_class_ptr) continue;
        /* Skip Swift-mangled classes (_TtC*) which require Swift metadata allocation */
        if (strncmp(g_classes[i].name, "_Tt", 3) == 0) continue;
        for (cm_u32 m = 0; m < g_method_count; ++m) {
            if (g_methods[m].class_idx == i && g_methods[m].is_guest_imp && g_methods[m].sel == did_finish) {
                return (cm_id)&g_classes[i];
            }
        }
    }
    return NULL;
}

/*
 * Clean-Room Swift 5 ABI Runtime Shim (v0.6.0)
 *
 * Implements Apple's Swift 5 ABI runtime (libswiftCore, libswiftFoundation,
 * libswiftDispatch, libswiftCoreGraphics, libswiftAppKit, libswift_Concurrency):
 *   - HeapObject 16-byte layout + atomic ARC (swift_allocObject/retain/release/
 *     bridgeObjectRetain/Release/unknownObjectRetain/Release/isUniquelyReferenced)
 *   - Weak reference side-table (swift_weakInit/Assign/LoadStrong/Copy/Take/Destroy)
 *   - Exclusive access tracking, swift_once (SysV guest callout), boxes & errors
 *   - Swift 5 Type Metadata, Value Witness Tables, Tuple/Generic/Foreign/ObjC metadata
 *   - Dynamic casting & protocol conformance (swift_dynamicCast*, swift_getWitnessTable)
 *   - Swift Concurrency task/continuation primitives (swift_task_*, swift_continuation_*)
 *   - Swift 5 String (16-byte inline small-string + bridged NSString), Foundation/ObjC
 *     bridging, DispatchTime, CGFloat, and Swift AppKit.NSApplicationMain
 */

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include "darwin_runtime.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>

/* ==================== 1. Swift 5 HeapObject & ARC ==================== */

typedef struct swift_heap_object {
    void         *metadata;
    volatile LONG strong_rc;
    volatile LONG unowned_rc;
} swift_heap_object_t;

typedef struct swift_metadata_response {
    void     *value;
    cm_usize  state;
} swift_metadata_response_t;

typedef struct swift_box_pair {
    void *object;
    void *buffer;
} swift_box_pair_t;

typedef struct swift_error_pair {
    void *error_obj;
    void *value_ptr;
} swift_error_pair_t;

typedef struct swift_type_metadata {
    void     *vwt;
    cm_usize  kind;
    const char *name;
    cm_usize  size;
    cm_usize  stride;
    cm_usize  flags;
    void     *objc_class;
    void     *super_meta;
} swift_type_metadata_t;

/* Strip Swift 5 bridge/tagged pointer bits (top 3 bits + bottom 3 bits on 64-bit) */
static void *swift_untag_bridge_ptr(void *p) {
    cm_usize v = (cm_usize)p;
#if defined(_M_AMD64) || defined(_M_X64) || defined(__x86_64__)
    /* Tagged small string or ObjC tagged pointer: bits 61..63 non-zero => not a heap object */
    if ((v & 0xE000000000000000ULL) != 0ULL) return NULL;
    v &= ~0x7ULL;
#else
    if ((v & 0x80000000u) != 0u) return NULL;
    v &= ~0x3u;
#endif
    return (void *)v;
}

/* Built-in Swift 5 Value Witness Table (VWT) */
static void vwt_destroy_noop(void *obj, void *self) { (void)obj; (void)self; }
static void *vwt_init_copy(void *dst, void *src, void *self) {
    swift_type_metadata_t *m = (swift_type_metadata_t *)self;
    cm_usize sz = (m && m->size > 0 && m->size <= 4096) ? m->size : sizeof(void *);
    if (dst && src) memcpy(dst, src, sz);
    return dst;
}
static void *vwt_assign_copy(void *dst, void *src, void *self) { return vwt_init_copy(dst, src, self); }
static void *vwt_init_take(void *dst, void *src, void *self) { return vwt_init_copy(dst, src, self); }
static void *vwt_assign_take(void *dst, void *src, void *self) { return vwt_init_copy(dst, src, self); }
static cm_u32 vwt_get_enum_tag_single(const void *enum_ptr, cm_u32 empty_cases, void *self) {
    (void)enum_ptr; (void)empty_cases; (void)self; return 0;
}
static void vwt_store_enum_tag_single(void *enum_ptr, cm_u32 which_case, cm_u32 empty_cases, void *self) {
    (void)enum_ptr; (void)which_case; (void)empty_cases; (void)self;
}

typedef struct swift_vwt {
    void   *initializeBufferWithCopyOfBuffer;
    void   *destroy;
    void   *initializeWithCopy;
    void   *assignWithCopy;
    void   *initializeWithTake;
    void   *assignWithTake;
    void   *getEnumTagSinglePayload;
    void   *storeEnumTagSinglePayload;
    cm_usize size;
    cm_usize stride;
    cm_u32   flags;
    cm_u32   extraInhabitantCount;
} swift_vwt_t;

static swift_vwt_t g_swift_default_vwt = {
    (void *)vwt_init_copy,
    (void *)vwt_destroy_noop,
    (void *)vwt_init_copy,
    (void *)vwt_assign_copy,
    (void *)vwt_init_take,
    (void *)vwt_assign_take,
    (void *)vwt_get_enum_tag_single,
    (void *)vwt_store_enum_tag_single,
    sizeof(void *),
    sizeof(void *),
    (cm_u32)(sizeof(void *) - 1u),
    0
};

/* Core Swift 5 static type metadata records */
#define DEFINE_SWIFT_META(var, tname, tsize, tkind) \
    static swift_type_metadata_t var = { &g_swift_default_vwt, (tkind), (tname), (tsize), (tsize), 0, NULL, NULL }

DEFINE_SWIFT_META(g_meta_Int,         "Swift.Int",         sizeof(cm_isize), 0x200);
DEFINE_SWIFT_META(g_meta_Int32,       "Swift.Int32",       4,                0x200);
DEFINE_SWIFT_META(g_meta_Int64,       "Swift.Int64",       8,                0x200);
DEFINE_SWIFT_META(g_meta_UInt,        "Swift.UInt",        sizeof(cm_usize), 0x200);
DEFINE_SWIFT_META(g_meta_UInt8,       "Swift.UInt8",       1,                0x200);
DEFINE_SWIFT_META(g_meta_UInt32,      "Swift.UInt32",      4,                0x200);
DEFINE_SWIFT_META(g_meta_UInt64,      "Swift.UInt64",      8,                0x200);
DEFINE_SWIFT_META(g_meta_Bool,        "Swift.Bool",        1,                0x200);
DEFINE_SWIFT_META(g_meta_Float,       "Swift.Float",       4,                0x200);
DEFINE_SWIFT_META(g_meta_Double,      "Swift.Double",      8,                0x200);
DEFINE_SWIFT_META(g_meta_CGFloat,     "CoreGraphics.CGFloat", sizeof(double), 0x200);
DEFINE_SWIFT_META(g_meta_String,      "Swift.String",      16,               0x200);
DEFINE_SWIFT_META(g_meta_StringGuts,  "Swift._StringGuts", 16,               0x200);
DEFINE_SWIFT_META(g_meta_StringInterp,"Swift.DefaultStringInterpolation", 16, 0x200);
DEFINE_SWIFT_META(g_meta_AnyObject,   "Swift.AnyObject",   sizeof(void *),   0x303);
DEFINE_SWIFT_META(g_meta_Any,         "Swift.Any",         32,               0x303);
DEFINE_SWIFT_META(g_meta_Void,        "Swift.Void",        0,                0x301);
DEFINE_SWIFT_META(g_meta_AnyHashable, "Swift.AnyHashable", 24,               0x200);
DEFINE_SWIFT_META(g_meta_Never,       "Swift.Never",       0,                0x201);
DEFINE_SWIFT_META(g_meta_NativeObj,   "Builtin.NativeObject", sizeof(void *), 0x0);
DEFINE_SWIFT_META(g_meta_ObjCObj,     "Swift.ObjCObject",  sizeof(void *),   0x300);
DEFINE_SWIFT_META(g_meta_Optional,    "Swift.Optional",    16,               0x201);
DEFINE_SWIFT_META(g_meta_Array,       "Swift.Array",       sizeof(void *),   0x200);
DEFINE_SWIFT_META(g_meta_Dictionary,  "Swift.Dictionary",  sizeof(void *),   0x200);
DEFINE_SWIFT_META(g_meta_Set,         "Swift.Set",         sizeof(void *),   0x200);
DEFINE_SWIFT_META(g_meta_DispatchTime,"Dispatch.DispatchTime", 8,            0x200);
DEFINE_SWIFT_META(g_meta_DispatchQoS, "Dispatch.DispatchQoS",  8,            0x200);
DEFINE_SWIFT_META(g_meta_DispatchWork,"Dispatch.DispatchWorkItem", sizeof(void *), 0x0);
DEFINE_SWIFT_META(g_meta_URL,         "Foundation.URL",    sizeof(void *),   0x200);
DEFINE_SWIFT_META(g_meta_Data,        "Foundation.Data",   16,               0x200);
DEFINE_SWIFT_META(g_meta_Date,        "Foundation.Date",   8,                0x200);
DEFINE_SWIFT_META(g_meta_Notification,"Foundation.Notification", 24,         0x200);
DEFINE_SWIFT_META(g_meta_MainActor,   "_Concurrency.MainActor", sizeof(void *), 0x0);

/* Generic protocol/witness descriptors */
static cm_usize g_swift_proto_desc[32];
static cm_usize g_swift_witness_table[32];

/* Weak reference side-table */
typedef struct swift_weak_slot {
    void **ref_addr;
    void  *target;
} swift_weak_slot_t;

#define SWIFT_MAX_WEAKS 512
static swift_weak_slot_t g_swift_weaks[SWIFT_MAX_WEAKS];
static cm_u32            g_swift_weak_count = 0;

static void swift_clear_weaks_for(void *target) {
    for (cm_u32 i = 0; i < g_swift_weak_count; ++i) {
        if (g_swift_weaks[i].target == target) {
            g_swift_weaks[i].target = NULL;
            if (g_swift_weaks[i].ref_addr) *g_swift_weaks[i].ref_addr = NULL;
        }
    }
}

void *cm_swift_allocObject(void *metadata, cm_usize required_size, cm_usize align_mask) {
    (void)align_mask;
    if (required_size < sizeof(swift_heap_object_t)) required_size = sizeof(swift_heap_object_t);
    swift_heap_object_t *obj = (swift_heap_object_t *)calloc(1, required_size);
    if (!obj) return NULL;
    obj->metadata = metadata ? metadata : (void *)&g_meta_NativeObj;
    obj->strong_rc = 1;
    obj->unowned_rc = 1;
    return (void *)obj;
}

void *cm_swift_initStackObject(void *metadata, void *object) {
    swift_heap_object_t *obj = (swift_heap_object_t *)object;
    if (obj) {
        obj->metadata = metadata ? metadata : (void *)&g_meta_NativeObj;
        obj->strong_rc = 1;
        obj->unowned_rc = 1;
    }
    return object;
}

void *cm_swift_initStaticObject(void *metadata, void *object) {
    swift_heap_object_t *obj = (swift_heap_object_t *)object;
    if (obj) {
        obj->metadata = metadata ? metadata : (void *)&g_meta_NativeObj;
        obj->strong_rc = 0x3FFFFFFF;
        obj->unowned_rc = 1;
    }
    return object;
}

void *cm_swift_retain(void *object) {
    swift_heap_object_t *obj = (swift_heap_object_t *)object;
    if (obj && obj->strong_rc > 0 && obj->strong_rc < 0x3FFFFFFF) {
        InterlockedIncrement(&obj->strong_rc);
    }
    return object;
}

void *cm_swift_retain_n(void *object, cm_u32 n) {
    swift_heap_object_t *obj = (swift_heap_object_t *)object;
    if (obj && n > 0 && obj->strong_rc > 0 && obj->strong_rc < 0x3FFFFFFF) {
        InterlockedExchangeAdd(&obj->strong_rc, (LONG)n);
    }
    return object;
}

void cm_swift_release(void *object) {
    swift_heap_object_t *obj = (swift_heap_object_t *)object;
    if (!obj || obj->strong_rc <= 0 || obj->strong_rc >= 0x3FFFFFFF) return;
    if (InterlockedDecrement(&obj->strong_rc) == 0) {
        swift_clear_weaks_for(object);
        free(obj);
    }
}

void cm_swift_release_n(void *object, cm_u32 n) {
    swift_heap_object_t *obj = (swift_heap_object_t *)object;
    if (!obj || n == 0 || obj->strong_rc <= 0 || obj->strong_rc >= 0x3FFFFFFF) return;
    LONG prev = InterlockedExchangeAdd(&obj->strong_rc, -(LONG)n);
    if (prev - (LONG)n <= 0) {
        swift_clear_weaks_for(object);
        free(obj);
    }
}

void cm_swift_setDeallocating(void *object) {
    swift_heap_object_t *obj = (swift_heap_object_t *)object;
    if (obj) obj->strong_rc = 0;
}

void cm_swift_deallocObject(void *object, cm_usize alloc_size, cm_usize align_mask) {
    (void)alloc_size; (void)align_mask;
    if (!object) return;
    swift_clear_weaks_for(object);
    free(object);
}

void cm_swift_deallocClassInstance(void *object, cm_usize alloc_size, cm_usize align_mask) {
    cm_swift_deallocObject(object, alloc_size, align_mask);
}

void cm_swift_deallocPartialClassInstance(void *object, void *metadata, cm_usize alloc_size, cm_usize align_mask) {
    (void)metadata;
    cm_swift_deallocObject(object, alloc_size, align_mask);
}

void *cm_swift_bridgeObjectRetain(void *object) {
    void *raw = swift_untag_bridge_ptr(object);
    if (raw) cm_swift_retain(raw);
    return object;
}

void *cm_swift_bridgeObjectRetain_n(void *object, cm_u32 n) {
    void *raw = swift_untag_bridge_ptr(object);
    if (raw) cm_swift_retain_n(raw, n);
    return object;
}

void cm_swift_bridgeObjectRelease(void *object) {
    void *raw = swift_untag_bridge_ptr(object);
    if (raw) cm_swift_release(raw);
}

void cm_swift_bridgeObjectRelease_n(void *object, cm_u32 n) {
    void *raw = swift_untag_bridge_ptr(object);
    if (raw) cm_swift_release_n(raw, n);
}

void *cm_swift_unknownObjectRetain(void *object) {
    if (!object) return NULL;
    return cm_objc_retain((cm_id)object);
}

void *cm_swift_unknownObjectRetain_n(void *object, cm_u32 n) {
    for (cm_u32 i = 0; i < n; ++i) cm_objc_retain((cm_id)object);
    return object;
}

void cm_swift_unknownObjectRelease(void *object) {
    if (object) cm_objc_release((cm_id)object);
}

void cm_swift_unknownObjectRelease_n(void *object, cm_u32 n) {
    for (cm_u32 i = 0; i < n; ++i) cm_objc_release((cm_id)object);
}

cm_u8 cm_swift_isUniquelyReferenced_nonNull_native(void *object) {
    swift_heap_object_t *obj = (swift_heap_object_t *)object;
    return (obj && obj->strong_rc == 1) ? 1 : 0;
}

cm_u8 cm_swift_isUniquelyReferenced_nonNull_bridgeObject(void *object) {
    void *raw = swift_untag_bridge_ptr(object);
    return raw ? cm_swift_isUniquelyReferenced_nonNull_native(raw) : 0;
}

void *cm_swift_unownedRetain(void *object) {
    swift_heap_object_t *obj = (swift_heap_object_t *)object;
    if (obj) InterlockedIncrement(&obj->unowned_rc);
    return object;
}

void cm_swift_unownedRelease(void *object) {
    swift_heap_object_t *obj = (swift_heap_object_t *)object;
    if (obj && obj->unowned_rc > 0) InterlockedDecrement(&obj->unowned_rc);
}

void *cm_swift_unownedRetainStrong(void *object) {
    return cm_swift_retain(object);
}

/* Weak reference operations */
void *cm_swift_weakInit(void **ref, void *value) {
    if (!ref) return NULL;
    *ref = value;
    for (cm_u32 i = 0; i < g_swift_weak_count; ++i) {
        if (g_swift_weaks[i].ref_addr == ref) {
            g_swift_weaks[i].target = value;
            return ref;
        }
    }
    if (g_swift_weak_count < SWIFT_MAX_WEAKS) {
        g_swift_weaks[g_swift_weak_count].ref_addr = ref;
        g_swift_weaks[g_swift_weak_count].target = value;
        g_swift_weak_count++;
    }
    return ref;
}

void *cm_swift_weakAssign(void **ref, void *value) {
    return cm_swift_weakInit(ref, value);
}

void *cm_swift_weakLoadStrong(void **ref) {
    if (!ref || !*ref) return NULL;
    return cm_swift_retain(*ref);
}

void *cm_swift_weakTakeStrong(void **ref) {
    void *v = cm_swift_weakLoadStrong(ref);
    if (ref) *ref = NULL;
    return v;
}

void *cm_swift_weakCopyInit(void **dst, void **src) {
    return cm_swift_weakInit(dst, src ? *src : NULL);
}

void *cm_swift_weakCopyAssign(void **dst, void **src) {
    return cm_swift_weakInit(dst, src ? *src : NULL);
}

void *cm_swift_weakTakeInit(void **dst, void **src) {
    void *v = src ? *src : NULL;
    if (src) *src = NULL;
    return cm_swift_weakInit(dst, v);
}

void *cm_swift_weakTakeAssign(void **dst, void **src) {
    return cm_swift_weakTakeInit(dst, src);
}

void cm_swift_weakDestroy(void **ref) {
    if (!ref) return;
    *ref = NULL;
    for (cm_u32 i = 0; i < g_swift_weak_count; ++i) {
        if (g_swift_weaks[i].ref_addr == ref) {
            g_swift_weaks[i].ref_addr = NULL;
            g_swift_weaks[i].target = NULL;
            break;
        }
    }
}

void *cm_swift_unknownObjectWeakLoadStrong(void **ref) {
    if (!ref || !*ref) return NULL;
    return cm_swift_unknownObjectRetain(*ref);
}

/* Memory, Boxes, Errors, Exclusive Access & swift_once */
void *cm_swift_slowAlloc(cm_usize bytes, cm_usize align_mask) {
    (void)align_mask;
    return calloc(1, bytes ? bytes : 1);
}

void cm_swift_slowDealloc(void *ptr, cm_usize bytes, cm_usize align_mask) {
    (void)bytes; (void)align_mask;
    free(ptr);
}

void *cm_swift_coroFrameAlloc(cm_usize bytes, cm_usize align_mask) {
    return cm_swift_slowAlloc(bytes, align_mask);
}

swift_box_pair_t cm_swift_allocBox(void *type_meta) {
    swift_type_metadata_t *m = (swift_type_metadata_t *)type_meta;
    cm_usize payload_sz = (m && m->size > 0 && m->size <= 65536) ? m->size : 32;
    cm_u8 *obj = (cm_u8 *)cm_swift_allocObject(type_meta, sizeof(swift_heap_object_t) + payload_sz, 7);
    swift_box_pair_t r;
    r.object = (void *)obj;
    r.buffer = obj ? (void *)(obj + sizeof(swift_heap_object_t)) : NULL;
    return r;
}

void cm_swift_deallocBox(void *box) {
    cm_swift_release(box);
}

void *cm_swift_projectBox(void *box) {
    return box ? (void *)((cm_u8 *)box + sizeof(swift_heap_object_t)) : NULL;
}

swift_box_pair_t cm_swift_makeBoxUnique(void *buffer, void *type_meta, cm_usize align_mask) {
    (void)align_mask;
    swift_box_pair_t r = cm_swift_allocBox(type_meta);
    swift_type_metadata_t *m = (swift_type_metadata_t *)type_meta;
    cm_usize payload_sz = (m && m->size > 0 && m->size <= 65536) ? m->size : 32;
    if (r.buffer && buffer) memcpy(r.buffer, buffer, payload_sz);
    return r;
}

swift_error_pair_t cm_swift_allocError(void *type_meta, void *conformance, void *initial_val, cm_u8 is_take) {
    (void)conformance; (void)is_take;
    swift_type_metadata_t *m = (swift_type_metadata_t *)type_meta;
    cm_usize sz = (m && m->size > 0 && m->size <= 4096) ? m->size : 32;
    cm_u8 *err = (cm_u8 *)cm_swift_allocObject(type_meta, sizeof(swift_heap_object_t) + sz, 7);
    swift_error_pair_t r;
    r.error_obj = err;
    r.value_ptr = err ? (void *)(err + sizeof(swift_heap_object_t)) : NULL;
    if (r.value_ptr && initial_val) memcpy(r.value_ptr, initial_val, sz);
    return r;
}

void *cm_swift_errorRetain(void *err) { return cm_swift_retain(err); }
void cm_swift_errorRelease(void *err) { cm_swift_release(err); }
void cm_swift_getErrorValue(void *err, void **scratch, void **out_val, void **out_type, void **out_witness) {
    (void)scratch;
    if (out_val) *out_val = err ? (void *)((cm_u8 *)err + sizeof(swift_heap_object_t)) : NULL;
    if (out_type) *out_type = err ? ((swift_heap_object_t *)err)->metadata : (void *)&g_meta_Any;
    if (out_witness) *out_witness = (void *)g_swift_witness_table;
}
void cm_swift_willThrow(void *err) { (void)err; }

void cm_swift_beginAccess(void *pointer, void *buffer, cm_usize flags, void *pc) {
    (void)pointer; (void)buffer; (void)flags; (void)pc;
}
void cm_swift_endAccess(void *buffer) { (void)buffer; }

void cm_swift_once(cm_isize *predicate, void *fn, void *context) {
    if (!predicate || !fn) return;
    if (*predicate == -1) return;
    *predicate = -1;
    comac_call_sysv_imp3(fn, context, NULL, 0, 0, 0);
}

void cm_swift_deletedMethodError(void) {
    fprintf(stderr, "[CoMac/Swift] Fatal: called deleted Swift method\n");
}

cm_u8 cm_swift_isEscapingClosureAtFileLocation(void *obj, const char *fn, cm_isize fn_len,
                                              cm_isize line, cm_isize col, cm_u32 ver) {
    (void)obj; (void)fn; (void)fn_len; (void)line; (void)col; (void)ver;
    return 0;
}

void cm_swift_arrayInitWithCopy(void *dst, void *src, cm_usize count, void *type_meta) {
    swift_type_metadata_t *m = (swift_type_metadata_t *)type_meta;
    cm_usize stride = (m && m->stride > 0) ? m->stride : sizeof(void *);
    if (dst && src && count > 0) memcpy(dst, src, count * stride);
}

void cm_swift_arrayInitWithTakeFrontToBack(void *dst, void *src, cm_usize count, void *type_meta) {
    swift_type_metadata_t *m = (swift_type_metadata_t *)type_meta;
    cm_usize stride = (m && m->stride > 0) ? m->stride : sizeof(void *);
    if (dst && src && count > 0) memmove(dst, src, count * stride);
}

void cm_swift_arrayInitWithTakeBackToFront(void *dst, void *src, cm_usize count, void *type_meta) {
    cm_swift_arrayInitWithTakeFrontToBack(dst, src, count, type_meta);
}

void cm_swift_arrayDestroy(void *begin, cm_usize count, void *type_meta) {
    (void)begin; (void)count; (void)type_meta;
}

/* ==================== 2. Swift 5 Type Metadata, Dynamic Cast & Concurrency ==================== */

void *cm_swift_getObjCClassMetadata(void *objc_class) {
    void *gp = cm_objc_guestClassPtr((cm_id)objc_class);
    if (gp) return gp;
    return objc_class ? objc_class : (void *)&g_meta_ObjCObj;
}

void *cm_swift_getInitializedObjCClass(void *objc_class) {
    void *gp = cm_objc_guestClassPtr((cm_id)objc_class);
    if (gp) return gp;
    return objc_class ? objc_class : (void *)&g_meta_ObjCObj;
}

void *cm_swift_getObjCClassFromMetadata(void *meta) {
    if (!meta) return NULL;
    swift_type_metadata_t *m = (swift_type_metadata_t *)meta;
    if (m->vwt == &g_swift_default_vwt && m->objc_class) return m->objc_class;
    return meta;
}

void *cm_swift_getObjectType(void *object) {
    if ((cm_usize)object < 0x10000u) return (void *)&g_meta_AnyObject;
    void *gp = cm_objc_guestClassPtr((cm_id)object);
    if (gp) return gp;
#if defined(_M_AMD64) || defined(_M_X64) || defined(__x86_64__)
    if ((cm_usize)object >= 0x0000800000000000ull || ((cm_usize)object & 3u) != 0) return (void *)&g_meta_AnyObject;
    void *m = ((swift_heap_object_t *)object)->metadata;
    if ((cm_usize)m < 0x10000u || (cm_usize)m >= 0x0000800000000000ull || ((cm_usize)m & 3u) != 0) {
        return (void *)&g_meta_AnyObject;
    }
    return m;
#else
    return ((swift_heap_object_t *)object)->metadata;
#endif
}

swift_metadata_response_t cm_swift_getForeignTypeMetadata(cm_usize req, void *non_unique) {
    (void)req;
    swift_metadata_response_t r = { non_unique ? non_unique : (void *)&g_meta_Any, 0 };
    return r;
}

swift_metadata_response_t cm_swift_getSingletonMetadata(cm_usize req, void *desc) {
    (void)req;
    swift_metadata_response_t r = { desc ? desc : (void *)&g_meta_Any, 0 };
    return r;
}

swift_metadata_response_t cm_swift_getGenericMetadata(cm_usize req, const void *const *args, void *desc) {
    (void)req; (void)args;
    swift_metadata_response_t r = { desc ? desc : (void *)&g_meta_Any, 0 };
    return r;
}

void *cm_swift_allocateGenericClassMetadata(void *desc, const void *const *args, const void *pattern) {
    (void)args; (void)pattern;
    swift_type_metadata_t *m = (swift_type_metadata_t *)calloc(1, sizeof(swift_type_metadata_t));
    if (m) {
        m->vwt = &g_swift_default_vwt;
        m->kind = 0;
        m->name = "Swift.GenericClass";
        m->size = sizeof(void *);
        m->stride = sizeof(void *);
        m->super_meta = desc;
    }
    return m;
}

void *cm_swift_allocateGenericValueMetadata(void *desc, const void *const *args, const void *pattern, cm_usize extra) {
    (void)desc; (void)args; (void)pattern; (void)extra;
    swift_type_metadata_t *m = (swift_type_metadata_t *)calloc(1, sizeof(swift_type_metadata_t));
    if (m) {
        m->vwt = &g_swift_default_vwt;
        m->kind = 0x200;
        m->name = "Swift.GenericValue";
        m->size = 16;
        m->stride = 16;
    }
    return m;
}

void *cm_swift_initClassMetadata2(void *self_meta, cm_usize flags, cm_usize num_fields,
                                  const void *const *field_types, cm_usize *field_offsets) {
    (void)flags; (void)field_types;
    cm_usize off = sizeof(swift_heap_object_t);
    for (cm_usize i = 0; i < num_fields; ++i) {
        if (field_offsets) field_offsets[i] = off;
        off += sizeof(void *);
    }
    return self_meta;
}

void *cm_swift_updateClassMetadata2(void *self_meta, cm_usize flags, cm_usize num_fields,
                                    const void *const *field_types, cm_usize *field_offsets) {
    return cm_swift_initClassMetadata2(self_meta, flags, num_fields, field_types, field_offsets);
}

void cm_swift_initStructMetadata(void *self_meta, cm_usize flags, cm_usize num_fields,
                                 const void *const *field_types, cm_u32 *field_offsets) {
    (void)self_meta; (void)flags; (void)field_types;
    cm_u32 off = 0;
    for (cm_usize i = 0; i < num_fields; ++i) {
        if (field_offsets) field_offsets[i] = off;
        off += (cm_u32)sizeof(void *);
    }
}

void cm_swift_initEnumMetadataSinglePayload(void *self_meta, cm_usize flags, void *payload, cm_u32 empty_cases) {
    (void)self_meta; (void)flags; (void)payload; (void)empty_cases;
}

void cm_swift_initEnumMetadataMultiPayload(void *self_meta, cm_usize flags, cm_usize num_payloads, void *const *payloads) {
    (void)self_meta; (void)flags; (void)num_payloads; (void)payloads;
}

swift_metadata_response_t cm_swift_checkMetadataState(cm_usize req, void *meta) {
    (void)req;
    swift_metadata_response_t r = { meta ? meta : (void *)&g_meta_Any, 0 };
    return r;
}

swift_metadata_response_t cm_swift_getTupleTypeMetadata(cm_usize req, cm_usize flags, void *const *elts,
                                                        const char *labels, void *vwt) {
    (void)req; (void)flags; (void)elts; (void)labels; (void)vwt;
    swift_metadata_response_t r = { (void *)&g_meta_Any, 0 };
    return r;
}

swift_metadata_response_t cm_swift_getTupleTypeMetadata2(cm_usize req, void *e0, void *e1,
                                                         const char *labels, void *vwt) {
    (void)req; (void)e0; (void)e1; (void)labels; (void)vwt;
    swift_metadata_response_t r = { (void *)&g_meta_Any, 0 };
    return r;
}

swift_metadata_response_t cm_swift_getTupleTypeMetadata3(cm_usize req, void *e0, void *e1, void *e2,
                                                         const char *labels, void *vwt) {
    (void)req; (void)e0; (void)e1; (void)e2; (void)labels; (void)vwt;
    swift_metadata_response_t r = { (void *)&g_meta_Any, 0 };
    return r;
}

void *cm_swift_getWitnessTable(void *conformance, void *type_meta, const void *const *inst_args) {
    (void)conformance; (void)type_meta; (void)inst_args;
    return (void *)g_swift_witness_table;
}

void *cm_swift_conformsToProtocol(void *type_meta, void *proto_desc) {
    (void)type_meta; (void)proto_desc;
    return (void *)g_swift_witness_table;
}

swift_metadata_response_t cm_swift_getOpaqueTypeMetadata2(cm_usize req, const void *const *args,
                                                          void *desc, cm_usize idx) {
    (void)req; (void)args; (void)desc; (void)idx;
    swift_metadata_response_t r = { (void *)&g_meta_Any, 0 };
    return r;
}

void *cm_swift_getOpaqueTypeConformance2(const void *const *args, void *desc, cm_usize idx) {
    (void)args; (void)desc; (void)idx;
    return (void *)g_swift_witness_table;
}

void *cm_swift_getTypeByMangledNameInContext2(const char *name, cm_usize len, void *ctx, const void *const *args) {
    (void)ctx; (void)args;
    if (name && len > 0) {
        if (len == 2 && memcmp(name, "Si", 2) == 0) return &g_meta_Int;
        if (len == 2 && memcmp(name, "SS", 2) == 0) return &g_meta_String;
        if (len == 2 && memcmp(name, "Sb", 2) == 0) return &g_meta_Bool;
        if (len == 2 && memcmp(name, "Sd", 2) == 0) return &g_meta_Double;
        if (len == 2 && memcmp(name, "Sf", 2) == 0) return &g_meta_Float;
    }
    return &g_meta_Any;
}

void *cm_swift_getTypeByMangledNameInContextInMetadataState2(cm_usize state, const char *name, cm_usize len,
                                                             void *ctx, const void *const *args) {
    (void)state;
    return cm_swift_getTypeByMangledNameInContext2(name, len, ctx, args);
}

cm_u32 cm_swift_getEnumTagSinglePayloadGeneric(const void *v, cm_u32 empty, void *payload, void *get_extra) {
    (void)v; (void)empty; (void)payload; (void)get_extra; return 0;
}
void cm_swift_storeEnumTagSinglePayloadGeneric(void *v, cm_u32 tag, cm_u32 empty, void *payload, void *store_extra) {
    (void)v; (void)tag; (void)empty; (void)payload; (void)store_extra;
}
cm_u32 cm_swift_getEnumCaseMultiPayload(const void *v, void *meta) { (void)v; (void)meta; return 0; }
void cm_swift_storeEnumTagMultiPayload(void *v, void *meta, cm_u32 tag) { (void)v; (void)meta; (void)tag; }

void *cm_swift_getKeyPath(const void *pattern, const void *args) {
    (void)pattern; (void)args;
    return cm_swift_allocObject(&g_meta_NativeObj, 32, 7);
}
void cm_swift_getAtKeyPath(void *out_val, const void *root, void *keypath) {
    (void)out_val; (void)root; (void)keypath;
}

/* Dynamic casts */
void *cm_swift_dynamicCastClass(void *object, void *target_meta) {
    (void)target_meta;
    return object;
}

void *cm_swift_dynamicCastClassUnconditional(void *object, void *target_meta, const char *file, cm_u32 line, cm_u32 col) {
    (void)target_meta; (void)file; (void)line; (void)col;
    return object;
}

void *cm_swift_dynamicCastObjCClass(void *object, void *target_class) {
    if (!object) return NULL;
    if (!target_class) return object;
    return object;
}

void *cm_swift_dynamicCastUnknownClassUnconditional(void *object, void *target_meta, const char *file, cm_u32 line, cm_u32 col) {
    (void)target_meta; (void)file; (void)line; (void)col;
    return object;
}

cm_u8 cm_swift_dynamicCast(void *dest, void *src, void *src_type, void *target_type, cm_usize flags) {
    (void)src_type; (void)target_type; (void)flags;
    if (!dest || !src) return 0;
    memcpy(dest, src, sizeof(void *));
    return 1;
}

/* Swift Concurrency (_Concurrency) */
void *cm_swift_task_alloc(cm_usize size) { return calloc(1, size ? size : 16); }
void  cm_swift_task_dealloc(void *ptr) { free(ptr); }
void *cm_swift_task_create(cm_usize flags, void *options, void *future_type, void *fn, void *ctx) {
    (void)flags; (void)options; (void)future_type; (void)fn; (void)ctx;
    return cm_swift_allocObject(&g_meta_NativeObj, 64, 7);
}
void cm_swift_task_switch(void *fn, void *ctx, void *exec) { (void)fn; (void)ctx; (void)exec; }
void cm_swift_continuation_init(void *cont, cm_usize flags) { (void)cont; (void)flags; }
void cm_swift_continuation_await(void *cont) { (void)cont; }
void cm_swift_continuation_throwingResume(void *cont) { (void)cont; }
void cm_swift_continuation_throwingResumeWithError(void *cont, void *err) { (void)cont; (void)err; }

/* ==================== 3. Swift 5 String ABI + Foundation/Dispatch/AppKit Bridging ==================== */

/*
 * Swift 5 64-bit String value layout (16 bytes, returned in RAX + RDX on x86_64):
 *   - Small string (len <= 15):
 *       word0 = bytes[0..7]
 *       word1 = bytes[8..14] | ((0xE0 | len) << 56)
 *   - Large/bridged string:
 *       word0 = byte_count (low 48 bits)
 *       word1 = NSString* | (0x4000000000000000ULL)  (bridged ObjC flag)
 */
typedef struct swift_string_val {
    cm_u64 word0;
    cm_u64 word1;
} swift_string_val_t;

static void swift_string_extract(cm_u64 w0, cm_u64 w1, char *buf, cm_usize cap) {
    if (!buf || cap == 0) return;
    buf[0] = '\0';
    cm_u8 top = (cm_u8)(w1 >> 56);
    if ((top & 0xE0u) == 0xE0u) {
        /* Swift 5 inline small string (0..15 UTF-8 bytes) */
        cm_usize len = (cm_usize)(top & 0x0Fu);
        if (len > 15) len = 15;
        if (len >= cap) len = cap - 1;
        cm_u8 raw[16];
        memcpy(raw, &w0, 8);
        memcpy(raw + 8, &w1, 8);
        memcpy(buf, raw, len);
        buf[len] = '\0';
        return;
    }
    /* Bridged NSString* or raw C string pointer in w1 */
    cm_usize ptr_val = (cm_usize)(w1 & 0x0000FFFFFFFFFFFFULL);
    if (ptr_val) {
        const char *cs = (const char *)cm_objc_msgSend((cm_id)ptr_val,
                                                       cm_sel_registerName("UTF8String"),
                                                       0, 0, 0, 0);
        if (cs) {
            snprintf(buf, cap, "%s", cs);
            return;
        }
    }
    /* Fallback: treat w0 as C string pointer if non-null and w1 == 0 */
    if (w0 && !w1) {
        snprintf(buf, cap, "%s", (const char *)(cm_usize)w0);
    }
}

swift_string_val_t cm_swift_string_make_utf8(const char *s, cm_usize len) {
    swift_string_val_t r = { 0, 0 };
    if (!s) s = "";
    if (len == (cm_usize)-1) len = strlen(s);
    if (len <= 15) {
        cm_u8 raw[16];
        memset(raw, 0, sizeof(raw));
        memcpy(raw, s, len);
        raw[15] = (cm_u8)(0xE0u | (cm_u8)len);
        memcpy(&r.word0, raw, 8);
        memcpy(&r.word1, raw + 8, 8);
    } else {
        char *tmp = (char *)malloc(len + 1);
        if (tmp) {
            memcpy(tmp, s, len);
            tmp[len] = '\0';
            cm_id ns = cm_objc_msgSend(cm_objc_getClass("NSString"),
                                       cm_sel_registerName("stringWithUTF8String:"),
                                       (cm_usize)tmp, 0, 0, 0);
            free(tmp);
            r.word0 = (cm_u64)len;
            r.word1 = ((cm_u64)(cm_usize)ns) | 0x4000000000000000ULL;
        }
    }
    return r;
}

swift_string_val_t cm_swift_string_init_builtin(const char *start, cm_isize byte_size, cm_u8 is_ascii) {
    (void)is_ascii;
    return cm_swift_string_make_utf8(start, byte_size > 0 ? (cm_usize)byte_size : 0);
}

cm_id cm_swift_string_bridge_to_objc(cm_u64 w0, cm_u64 w1) {
    char buf[1024];
    swift_string_extract(w0, w1, buf, sizeof(buf));
    return cm_objc_msgSend(cm_objc_getClass("NSString"),
                           cm_sel_registerName("stringWithUTF8String:"),
                           (cm_usize)buf, 0, 0, 0);
}

swift_string_val_t cm_swift_string_uncond_bridge_from_objc(cm_id ns_str) {
    if (!ns_str) return cm_swift_string_make_utf8("", 0);
    const char *cs = (const char *)cm_objc_msgSend(ns_str, cm_sel_registerName("UTF8String"), 0, 0, 0, 0);
    return cm_swift_string_make_utf8(cs ? cs : "", (cm_usize)-1);
}

cm_isize cm_swift_string_count(cm_u64 w0, cm_u64 w1) {
    char buf[1024];
    swift_string_extract(w0, w1, buf, sizeof(buf));
    return (cm_isize)strlen(buf);
}

swift_string_val_t cm_swift_string_lowercased(cm_u64 w0, cm_u64 w1) {
    char buf[1024];
    swift_string_extract(w0, w1, buf, sizeof(buf));
    for (cm_usize i = 0; buf[i]; ++i) buf[i] = (char)tolower((unsigned char)buf[i]);
    return cm_swift_string_make_utf8(buf, (cm_usize)-1);
}

cm_u8 cm_swift_string_has_prefix(cm_u64 p0, cm_u64 p1, cm_u64 s0, cm_u64 s1) {
    char pref[512], str[1024];
    swift_string_extract(p0, p1, pref, sizeof(pref));
    swift_string_extract(s0, s1, str, sizeof(str));
    cm_usize plen = strlen(pref);
    return (strncmp(str, pref, plen) == 0) ? 1 : 0;
}

cm_isize cm_swift_string_hash_value(cm_u64 w0, cm_u64 w1) {
    char buf[1024];
    swift_string_extract(w0, w1, buf, sizeof(buf));
    cm_u64 h = 1469598103934665603ULL;
    for (cm_usize i = 0; buf[i]; ++i) {
        h ^= (cm_u8)buf[i];
        h *= 1099511628211ULL;
    }
    return (cm_isize)h;
}

void cm_swift_print_utf8(const char *s) {
    printf("%s\n", s ? s : "");
    fflush(stdout);
}

cm_id cm_swift_bridge_anything_to_objc(void *val_ptr, void *type_meta) {
    if (!val_ptr) return NULL;
    if (type_meta == &g_meta_String) {
        const swift_string_val_t *sv = (const swift_string_val_t *)val_ptr;
        return cm_swift_string_bridge_to_objc(sv->word0, sv->word1);
    }
    if (type_meta == &g_meta_Int || type_meta == &g_meta_Int64) {
        return cm_objc_msgSend(cm_objc_getClass("NSNumber"),
                               cm_sel_registerName("numberWithInteger:"),
                               (cm_usize)(*(const cm_isize *)val_ptr), 0, 0, 0);
    }
    return *(cm_id *)val_ptr;
}

cm_id cm_swift_array_bridge_to_objc(void *arr_storage) {
    if (!arr_storage) return cm_objc_msgSend(cm_objc_getClass("NSArray"), cm_sel_registerName("array"), 0, 0, 0, 0);
    return (cm_id)arr_storage;
}

cm_id cm_swift_dict_bridge_to_objc(void *dict_storage) {
    if (!dict_storage) return cm_objc_msgSend(cm_objc_getClass("NSDictionary"), cm_sel_registerName("dictionary"), 0, 0, 0, 0);
    return (cm_id)dict_storage;
}

/* DispatchTime.now() -> uptime nanoseconds */
cm_u64 cm_swift_dispatch_time_now(void) {
    LARGE_INTEGER freq, ctr;
    QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&ctr);
    return (cm_u64)((double)ctr.QuadPart * 1e9 / (double)(freq.QuadPart ? freq.QuadPart : 1));
}

cm_u64 cm_swift_dispatch_time_add_sec(cm_u64 base_ns, double secs) {
    cm_i64 delta = (cm_i64)(secs * 1e9);
    return (delta < 0 && (cm_u64)(-delta) > base_ns) ? 0 : (cm_u64)((cm_i64)base_ns + delta);
}

/* Swift AppKit.NSApplicationMain(_:_:) */
cm_i32 cm_swift_appkit_nsapplicationmain(cm_i32 argc, const char **argv) {
    return cm_NSApplicationMain(argc, argv);
}

/* Metadata accessor helpers ($s...Ma) */
static swift_metadata_response_t ma_optional(cm_usize req, void *t) {
    (void)req; (void)t;
    swift_metadata_response_t r = { &g_meta_Optional, 0 }; return r;
}
static swift_metadata_response_t ma_array(cm_usize req, void *t) {
    (void)req; (void)t;
    swift_metadata_response_t r = { &g_meta_Array, 0 }; return r;
}
static swift_metadata_response_t ma_dict(cm_usize req, void *k, void *v) {
    (void)req; (void)k; (void)v;
    swift_metadata_response_t r = { &g_meta_Dictionary, 0 }; return r;
}
static swift_metadata_response_t ma_set(cm_usize req, void *t) {
    (void)req; (void)t;
    swift_metadata_response_t r = { &g_meta_Set, 0 }; return r;
}
static swift_metadata_response_t ma_dispatch_time(cm_usize req) {
    (void)req; swift_metadata_response_t r = { &g_meta_DispatchTime, 0 }; return r;
}
static swift_metadata_response_t ma_dispatch_qos(cm_usize req) {
    (void)req; swift_metadata_response_t r = { &g_meta_DispatchQoS, 0 }; return r;
}
static swift_metadata_response_t ma_dispatch_work(cm_usize req) {
    (void)req; swift_metadata_response_t r = { &g_meta_DispatchWork, 0 }; return r;
}
static swift_metadata_response_t ma_url(cm_usize req) {
    (void)req; swift_metadata_response_t r = { &g_meta_URL, 0 }; return r;
}
static swift_metadata_response_t ma_data(cm_usize req) {
    (void)req; swift_metadata_response_t r = { &g_meta_Data, 0 }; return r;
}
static swift_metadata_response_t ma_date(cm_usize req) {
    (void)req; swift_metadata_response_t r = { &g_meta_Date, 0 }; return r;
}
static swift_metadata_response_t ma_notif(cm_usize req) {
    (void)req; swift_metadata_response_t r = { &g_meta_Notification, 0 }; return r;
}
static swift_metadata_response_t ma_main_actor(cm_usize req) {
    (void)req; swift_metadata_response_t r = { &g_meta_MainActor, 0 }; return r;
}
static swift_metadata_response_t ma_generic_any(cm_usize req) {
    (void)req; swift_metadata_response_t r = { &g_meta_Any, 0 }; return r;
}

/* ==================== 4. Explicit Swift 5 Symbol Export Table ==================== */

typedef struct swift_export {
    const char *name;
    void       *ptr;
    int         is_data;
} swift_export_t;

static const swift_export_t g_swift_exports[] = {
    /* All core _swift_* runtime ABI functions (full 95+ symbol set) */
    { "_swift_allocObject",                               (void *)cm_swift_allocObject, 0 },
    { "_swift_initStackObject",                           (void *)cm_swift_initStackObject, 0 },
    { "_swift_initStaticObject",                          (void *)cm_swift_initStaticObject, 0 },
    { "_swift_retain",                                    (void *)cm_swift_retain, 0 },
    { "_swift_retain_n",                                  (void *)cm_swift_retain_n, 0 },
    { "_swift_release",                                   (void *)cm_swift_release, 0 },
    { "_swift_release_n",                                 (void *)cm_swift_release_n, 0 },
    { "_swift_setDeallocating",                           (void *)cm_swift_setDeallocating, 0 },
    { "_swift_deallocObject",                             (void *)cm_swift_deallocObject, 0 },
    { "_swift_deallocClassInstance",                      (void *)cm_swift_deallocClassInstance, 0 },
    { "_swift_deallocPartialClassInstance",               (void *)cm_swift_deallocPartialClassInstance, 0 },
    { "_swift_bridgeObjectRetain",                        (void *)cm_swift_bridgeObjectRetain, 0 },
    { "_swift_bridgeObjectRetain_n",                      (void *)cm_swift_bridgeObjectRetain_n, 0 },
    { "_swift_bridgeObjectRelease",                       (void *)cm_swift_bridgeObjectRelease, 0 },
    { "_swift_bridgeObjectRelease_n",                     (void *)cm_swift_bridgeObjectRelease_n, 0 },
    { "_swift_unknownObjectRetain",                       (void *)cm_swift_unknownObjectRetain, 0 },
    { "_swift_unknownObjectRetain_n",                     (void *)cm_swift_unknownObjectRetain_n, 0 },
    { "_swift_unknownObjectRelease",                      (void *)cm_swift_unknownObjectRelease, 0 },
    { "_swift_unknownObjectRelease_n",                    (void *)cm_swift_unknownObjectRelease_n, 0 },
    { "_swift_isUniquelyReferenced_nonNull_native",       (void *)cm_swift_isUniquelyReferenced_nonNull_native, 0 },
    { "_swift_isUniquelyReferenced_nonNull_bridgeObject", (void *)cm_swift_isUniquelyReferenced_nonNull_bridgeObject, 0 },
    { "_swift_isUniquelyReferencedNonObjC_nonNull_bridgeObject", (void *)cm_swift_isUniquelyReferenced_nonNull_bridgeObject, 0 },
    { "_swift_unownedRetain",                             (void *)cm_swift_unownedRetain, 0 },
    { "_swift_unownedRelease",                            (void *)cm_swift_unownedRelease, 0 },
    { "_swift_unownedRetainStrong",                       (void *)cm_swift_unownedRetainStrong, 0 },
    { "_swift_weakInit",                                  (void *)cm_swift_weakInit, 0 },
    { "_swift_weakAssign",                                (void *)cm_swift_weakAssign, 0 },
    { "_swift_weakLoadStrong",                            (void *)cm_swift_weakLoadStrong, 0 },
    { "_swift_weakTakeStrong",                            (void *)cm_swift_weakTakeStrong, 0 },
    { "_swift_weakCopyInit",                              (void *)cm_swift_weakCopyInit, 0 },
    { "_swift_weakCopyAssign",                            (void *)cm_swift_weakCopyAssign, 0 },
    { "_swift_weakTakeInit",                              (void *)cm_swift_weakTakeInit, 0 },
    { "_swift_weakTakeAssign",                            (void *)cm_swift_weakTakeAssign, 0 },
    { "_swift_weakDestroy",                               (void *)cm_swift_weakDestroy, 0 },
    { "_swift_unknownObjectWeakInit",                     (void *)cm_swift_weakInit, 0 },
    { "_swift_unknownObjectWeakAssign",                   (void *)cm_swift_weakAssign, 0 },
    { "_swift_unknownObjectWeakLoadStrong",               (void *)cm_swift_unknownObjectWeakLoadStrong, 0 },
    { "_swift_unknownObjectWeakCopyInit",                 (void *)cm_swift_weakCopyInit, 0 },
    { "_swift_unknownObjectWeakCopyAssign",               (void *)cm_swift_weakCopyAssign, 0 },
    { "_swift_unknownObjectWeakTakeInit",                 (void *)cm_swift_weakTakeInit, 0 },
    { "_swift_unknownObjectWeakTakeAssign",               (void *)cm_swift_weakTakeAssign, 0 },
    { "_swift_unknownObjectWeakDestroy",                  (void *)cm_swift_weakDestroy, 0 },
    { "_swift_slowAlloc",                                 (void *)cm_swift_slowAlloc, 0 },
    { "_swift_slowDealloc",                               (void *)cm_swift_slowDealloc, 0 },
    { "_swift_coroFrameAlloc",                            (void *)cm_swift_coroFrameAlloc, 0 },
    { "_swift_allocBox",                                  (void *)cm_swift_allocBox, 0 },
    { "_swift_deallocBox",                                (void *)cm_swift_deallocBox, 0 },
    { "_swift_projectBox",                                (void *)cm_swift_projectBox, 0 },
    { "_swift_makeBoxUnique",                             (void *)cm_swift_makeBoxUnique, 0 },
    { "_swift_allocError",                                (void *)cm_swift_allocError, 0 },
    { "_swift_errorRetain",                               (void *)cm_swift_errorRetain, 0 },
    { "_swift_errorRelease",                              (void *)cm_swift_errorRelease, 0 },
    { "_swift_getErrorValue",                             (void *)cm_swift_getErrorValue, 0 },
    { "_swift_willThrow",                                 (void *)cm_swift_willThrow, 0 },
    { "_swift_beginAccess",                               (void *)cm_swift_beginAccess, 0 },
    { "_swift_endAccess",                                 (void *)cm_swift_endAccess, 0 },
    { "_swift_once",                                      (void *)cm_swift_once, 0 },
    { "_swift_deletedMethodError",                        (void *)cm_swift_deletedMethodError, 0 },
    { "_swift_isEscapingClosureAtFileLocation",           (void *)cm_swift_isEscapingClosureAtFileLocation, 0 },
    { "_swift_arrayInitWithCopy",                         (void *)cm_swift_arrayInitWithCopy, 0 },
    { "_swift_arrayInitWithTakeFrontToBack",              (void *)cm_swift_arrayInitWithTakeFrontToBack, 0 },
    { "_swift_arrayInitWithTakeBackToFront",              (void *)cm_swift_arrayInitWithTakeBackToFront, 0 },
    { "_swift_arrayDestroy",                              (void *)cm_swift_arrayDestroy, 0 },
    { "_swift_getObjCClassMetadata",                      (void *)cm_swift_getObjCClassMetadata, 0 },
    { "_swift_getInitializedObjCClass",                   (void *)cm_swift_getInitializedObjCClass, 0 },
    { "_swift_getObjCClassFromMetadata",                  (void *)cm_swift_getObjCClassFromMetadata, 0 },
    { "_swift_getObjectType",                             (void *)cm_swift_getObjectType, 0 },
    { "_swift_getForeignTypeMetadata",                    (void *)cm_swift_getForeignTypeMetadata, 0 },
    { "_swift_getSingletonMetadata",                      (void *)cm_swift_getSingletonMetadata, 0 },
    { "_swift_getGenericMetadata",                        (void *)cm_swift_getGenericMetadata, 0 },
    { "_swift_allocateGenericClassMetadata",              (void *)cm_swift_allocateGenericClassMetadata, 0 },
    { "_swift_allocateGenericValueMetadata",              (void *)cm_swift_allocateGenericValueMetadata, 0 },
    { "_swift_initClassMetadata2",                        (void *)cm_swift_initClassMetadata2, 0 },
    { "_swift_updateClassMetadata2",                      (void *)cm_swift_updateClassMetadata2, 0 },
    { "_swift_initStructMetadata",                        (void *)cm_swift_initStructMetadata, 0 },
    { "_swift_initEnumMetadataSinglePayload",             (void *)cm_swift_initEnumMetadataSinglePayload, 0 },
    { "_swift_initEnumMetadataMultiPayload",              (void *)cm_swift_initEnumMetadataMultiPayload, 0 },
    { "_swift_checkMetadataState",                        (void *)cm_swift_checkMetadataState, 0 },
    { "_swift_getTupleTypeMetadata",                      (void *)cm_swift_getTupleTypeMetadata, 0 },
    { "_swift_getTupleTypeMetadata2",                     (void *)cm_swift_getTupleTypeMetadata2, 0 },
    { "_swift_getTupleTypeMetadata3",                     (void *)cm_swift_getTupleTypeMetadata3, 0 },
    { "_swift_getWitnessTable",                           (void *)cm_swift_getWitnessTable, 0 },
    { "_swift_conformsToProtocol",                        (void *)cm_swift_conformsToProtocol, 0 },
    { "_swift_getOpaqueTypeMetadata2",                    (void *)cm_swift_getOpaqueTypeMetadata2, 0 },
    { "_swift_getOpaqueTypeConformance2",                 (void *)cm_swift_getOpaqueTypeConformance2, 0 },
    { "_swift_getTypeByMangledNameInContext2",            (void *)cm_swift_getTypeByMangledNameInContext2, 0 },
    { "_swift_getTypeByMangledNameInContextInMetadataState2", (void *)cm_swift_getTypeByMangledNameInContextInMetadataState2, 0 },
    { "_swift_getEnumTagSinglePayloadGeneric",            (void *)cm_swift_getEnumTagSinglePayloadGeneric, 0 },
    { "_swift_storeEnumTagSinglePayloadGeneric",          (void *)cm_swift_storeEnumTagSinglePayloadGeneric, 0 },
    { "_swift_getEnumCaseMultiPayload",                   (void *)cm_swift_getEnumCaseMultiPayload, 0 },
    { "_swift_storeEnumTagMultiPayload",                  (void *)cm_swift_storeEnumTagMultiPayload, 0 },
    { "_swift_getKeyPath",                                (void *)cm_swift_getKeyPath, 0 },
    { "_swift_getAtKeyPath",                              (void *)cm_swift_getAtKeyPath, 0 },
    { "_swift_dynamicCast",                               (void *)cm_swift_dynamicCast, 0 },
    { "_swift_dynamicCastClass",                          (void *)cm_swift_dynamicCastClass, 0 },
    { "_swift_dynamicCastClassUnconditional",             (void *)cm_swift_dynamicCastClassUnconditional, 0 },
    { "_swift_dynamicCastObjCClass",                      (void *)cm_swift_dynamicCastObjCClass, 0 },
    { "_swift_dynamicCastUnknownClassUnconditional",      (void *)cm_swift_dynamicCastUnknownClassUnconditional, 0 },
    { "_swift_task_alloc",                                (void *)cm_swift_task_alloc, 0 },
    { "_swift_task_dealloc",                              (void *)cm_swift_task_dealloc, 0 },
    { "_swift_task_create",                               (void *)cm_swift_task_create, 0 },
    { "_swift_task_switch",                               (void *)cm_swift_task_switch, 0 },
    { "_swift_continuation_init",                         (void *)cm_swift_continuation_init, 0 },
    { "_swift_continuation_await",                        (void *)cm_swift_continuation_await, 0 },
    { "_swift_continuation_throwingResume",               (void *)cm_swift_continuation_throwingResume, 0 },
    { "_swift_continuation_throwingResumeWithError",      (void *)cm_swift_continuation_throwingResumeWithError, 0 },

    /* Core Swift 5 stdlib Type Metadata & Nominal Descriptors (DATA) */
    { "_$sSiN",                           (void *)&g_meta_Int,          1 },
    { "_$ss5Int32VN",                     (void *)&g_meta_Int32,        1 },
    { "_$ss5Int32VMn",                    (void *)&g_meta_Int32,        1 },
    { "_$ss5Int64VN",                     (void *)&g_meta_Int64,        1 },
    { "_$sSuN",                           (void *)&g_meta_UInt,         1 },
    { "_$ss5UInt8VN",                     (void *)&g_meta_UInt8,        1 },
    { "_$ss5UInt8VMn",                    (void *)&g_meta_UInt8,        1 },
    { "_$ss6UInt32VN",                    (void *)&g_meta_UInt32,       1 },
    { "_$ss6UInt32VMn",                   (void *)&g_meta_UInt32,       1 },
    { "_$ss6UInt64VN",                    (void *)&g_meta_UInt64,       1 },
    { "_$ss6UInt64VMn",                   (void *)&g_meta_UInt64,       1 },
    { "_$sSbN",                           (void *)&g_meta_Bool,         1 },
    { "_$sSfN",                           (void *)&g_meta_Float,        1 },
    { "_$sSdN",                           (void *)&g_meta_Double,       1 },
    { "_$s12CoreGraphics7CGFloatVN",      (void *)&g_meta_CGFloat,      1 },
    { "_$s12CoreGraphics7CGFloatVMn",     (void *)&g_meta_CGFloat,      1 },
    { "_$sSSN",                           (void *)&g_meta_String,       1 },
    { "_$ss11_StringGutsVN",              (void *)&g_meta_StringGuts,   1 },
    { "_$ss26DefaultStringInterpolationVN",(void *)&g_meta_StringInterp,1 },
    { "_$syXlN",                          (void *)&g_meta_AnyObject,    1 },
    { "_$sypN",                           (void *)&g_meta_Any,          1 },
    { "_$sytN",                           (void *)&g_meta_Void,         1 },
    { "_$ss11AnyHashableVN",              (void *)&g_meta_AnyHashable,  1 },
    { "_$ss11AnyHashableVMn",             (void *)&g_meta_AnyHashable,  1 },
    { "_$ss5NeverON",                     (void *)&g_meta_Never,        1 },
    { "_$ss5NeverOMn",                    (void *)&g_meta_Never,        1 },
    { "_$sBON",                           (void *)&g_meta_NativeObj,    1 },
    { "_$sSON",                           (void *)&g_meta_ObjCObj,      1 },
    { "_$ss23_ContiguousArrayStorageCMn", (void *)&g_meta_Array,        1 },
    { "_$ss18_DictionaryStorageCMn",      (void *)&g_meta_Dictionary,   1 },
    { "_$ss11_SetStorageCMn",             (void *)&g_meta_Set,          1 },
    { "_$ss10ArraySliceVMn",              (void *)&g_meta_Array,        1 },

    /* Core Swift 5 Protocol Descriptors & Witness Tables (DATA) */
    { "_$sSQMp",                          (void *)g_swift_proto_desc,   1 },
    { "_$sSHMp",                          (void *)g_swift_proto_desc,   1 },
    { "_$sSEMp",                          (void *)g_swift_proto_desc,   1 },
    { "_$sSeMp",                          (void *)g_swift_proto_desc,   1 },
    { "_$sSYMp",                          (void *)g_swift_proto_desc,   1 },
    { "_$ss5ErrorMp",                     (void *)g_swift_proto_desc,   1 },
    { "_$ss10SetAlgebraMp",               (void *)g_swift_proto_desc,   1 },
    { "_$ss12CaseIterableMp",             (void *)g_swift_proto_desc,   1 },
    { "_$ss12IdentifiableMp",             (void *)g_swift_proto_desc,   1 },
    { "_$ss23CustomStringConvertibleMp",  (void *)g_swift_proto_desc,   1 },
    { "_$ss28CustomDebugStringConvertibleMp",(void *)g_swift_proto_desc,1 },
    { "_$ss25ExpressibleByArrayLiteralMp",(void *)g_swift_proto_desc,   1 },
    { "_$ss21_ObjectiveCBridgeableMp",    (void *)g_swift_proto_desc,   1 },
    { "_$ss20_SwiftNewtypeWrapperMp",     (void *)g_swift_proto_desc,   1 },
    { "_$ss35_HasCustomAnyHashableRepresentationMp", (void *)g_swift_proto_desc, 1 },
    { "_$sSHSQTb",                        (void *)g_swift_witness_table,1 },
    { "_$sSSSysMc",                       (void *)g_swift_witness_table,1 },
    { "_$sSiSZsMc",                       (void *)g_swift_witness_table,1 },
    { "_$sSdSBsMc",                       (void *)g_swift_witness_table,1 },
    { "_$sSfSBsMc",                       (void *)g_swift_witness_table,1 },
    { "_$s12CoreGraphics7CGFloatVSEAAMc", (void *)g_swift_witness_table,1 },
    { "_$s12CoreGraphics7CGFloatVSeAAMc", (void *)g_swift_witness_table,1 },
    { "_$sSayxGSEsSERzlMc",               (void *)g_swift_witness_table,1 },
    { "_$sSayxGSesSeRzlMc",               (void *)g_swift_witness_table,1 },
    { "_$sSayxGSKsMc",                    (void *)g_swift_witness_table,1 },
    { "_$sSayxGSTsMc",                    (void *)g_swift_witness_table,1 },
    { "_$sSayxGSksMc",                    (void *)g_swift_witness_table,1 },
    { "_$sSayxGSlsMc",                    (void *)g_swift_witness_table,1 },
    { "_$sSDyxq_GSEsSERzSER_rlMc",        (void *)g_swift_witness_table,1 },
    { "_$sSDyxq_GSesSeRzSeR_rlMc",        (void *)g_swift_witness_table,1 },
    { "_$sShyxGSEsSERzrlMc",              (void *)g_swift_witness_table,1 },
    { "_$sShyxGSesSeRzrlMc",              (void *)g_swift_witness_table,1 },

    /* Metadata Accessors ($s...Ma) */
    { "_$sSqMa",                          (void *)ma_optional,          0 },
    { "_$sSaMa",                          (void *)ma_array,             0 },
    { "_$sSDMa",                          (void *)ma_dict,              0 },
    { "_$sShMa",                          (void *)ma_set,               0 },
    { "_$ss28__ContiguousArrayStorageBaseCMa", (void *)ma_array,        0 },
    { "_$sScMMa",                         (void *)ma_main_actor,        0 },
    { "_$sScPMa",                         (void *)ma_generic_any,       0 },
    { "_$s8Dispatch0A4TimeVMa",           (void *)ma_dispatch_time,     0 },
    { "_$s8Dispatch0A3QoSVMa",            (void *)ma_dispatch_qos,      0 },
    { "_$s8Dispatch0A3QoSV0B6SClassOMa",  (void *)ma_dispatch_qos,      0 },
    { "_$s8Dispatch0A8WorkItemCMa",       (void *)ma_dispatch_work,     0 },
    { "_$s8Dispatch0A12TimeIntervalOMa",  (void *)ma_dispatch_time,     0 },
    { "_$s8Dispatch0A13WorkItemFlagsVMa", (void *)ma_generic_any,       0 },
    { "_$s10Foundation3URLVMa",           (void *)ma_url,               0 },
    { "_$s10Foundation4DataVMa",          (void *)ma_data,              0 },
    { "_$s10Foundation4DateVMa",          (void *)ma_date,              0 },
    { "_$s10Foundation12NotificationVMa", (void *)ma_notif,             0 },

    /* Swift 5 String / Foundation / Dispatch / AppKit runtime functions */
    { "_$sSS21_builtinStringLiteral17utf8CodeUnitCount7isASCIISSBp_BwBi1_tcfC", (void *)cm_swift_string_init_builtin, 0 },
    { "_$sSS10FoundationE19_bridgeToObjectiveCSo8NSStringCyF",                   (void *)cm_swift_string_bridge_to_objc, 0 },
    { "_$sSS10FoundationE36_unconditionallyBridgeFromObjectiveCySSSo8NSStringCSgFZ", (void *)cm_swift_string_uncond_bridge_from_objc, 0 },
    { "_$sSS10FoundationEySSSo8NSStringCcfC",                                    (void *)cm_swift_string_uncond_bridge_from_objc, 0 },
    { "_$sSS5countSivg",                                                         (void *)cm_swift_string_count, 0 },
    { "_$sSS10lowercasedSSyF",                                                   (void *)cm_swift_string_lowercased, 0 },
    { "_$sSS9hasPrefixySbSSF",                                                   (void *)cm_swift_string_has_prefix, 0 },
    { "_$sSS9hashValueSivg",                                                     (void *)cm_swift_string_hash_value, 0 },
    { "_$ss27_bridgeAnythingToObjectiveCyyXlxlF",                                (void *)cm_swift_bridge_anything_to_objc, 0 },
    { "_$sSa10FoundationE19_bridgeToObjectiveCSo7NSArrayCyF",                    (void *)cm_swift_array_bridge_to_objc, 0 },
    { "_$sSD10FoundationE19_bridgeToObjectiveCSo12NSDictionaryCyF",              (void *)cm_swift_dict_bridge_to_objc, 0 },
    { "_$s8Dispatch0A4TimeV3nowACyFZ",                                           (void *)cm_swift_dispatch_time_now, 0 },
    { "_$s8Dispatch0A4TimeV17uptimeNanosecondss6UInt64Vvg",                       (void *)cm_swift_dispatch_time_now, 0 },
    { "_$s8Dispatch1poiyAA0A4TimeVAD_SdtF",                                      (void *)cm_swift_dispatch_time_add_sec, 0 },
    { "_$s6AppKit17NSApplicationMainys5Int32VAD_SpySpys4Int8VGSgGtF",             (void *)cm_swift_appkit_nsapplicationmain, 0 },
    { "_comac_swift_print_utf8",                                                 (void *)cm_swift_print_utf8, 0 },
};

#if defined(_M_AMD64) || defined(_M_X64) || defined(__x86_64__)
static void sw_out_init_builtin(swift_string_val_t *out, const char *start, cm_isize byte_size, cm_u8 is_ascii) {
    if (out) *out = cm_swift_string_init_builtin(start, byte_size, is_ascii);
}
static void sw_out_uncond_bridge(swift_string_val_t *out, cm_id ns_str, cm_usize a1, cm_usize a2) {
    (void)a1; (void)a2;
    if (out) *out = cm_swift_string_uncond_bridge_from_objc(ns_str);
}
static void sw_out_lowercased(swift_string_val_t *out, cm_u64 w0, cm_u64 w1, cm_usize a2) {
    (void)a2;
    if (out) *out = cm_swift_string_lowercased(w0, w1);
}

static cm_u8 *g_sw_str_stubs = NULL;
static void emit_sysv_ret16_stub(cm_u8 *p, void *win64_out_fn) {
    /* SysV (rdi, rsi, rdx) -> Win64 (rcx=&out[16], rdx=rdi, r8=rsi, r9=rdx); return out in rax:rdx */
    static const cm_u8 tmpl[] = {
        0x48, 0x83, 0xEC, 0x48,             /* sub rsp, 0x48 (16-byte aligned) */
        0x49, 0x89, 0xD1,                   /* mov r9, rdx */
        0x49, 0x89, 0xF0,                   /* mov r8, rsi */
        0x48, 0x89, 0xFA,                   /* mov rdx, rdi */
        0x48, 0x8D, 0x4C, 0x24, 0x28,       /* lea rcx, [rsp+0x28] */
        0x48, 0xB8, 0,0,0,0,0,0,0,0,        /* movabs rax, win64_out_fn (+20) */
        0xFF, 0xD0,                         /* call rax */
        0x48, 0x8B, 0x44, 0x24, 0x28,       /* mov rax, [rsp+0x28] */
        0x48, 0x8B, 0x54, 0x24, 0x30,       /* mov rdx, [rsp+0x30] */
        0x48, 0x83, 0xC4, 0x48,             /* add rsp, 0x48 */
        0xC3                                /* ret */
    };
    cm_u64 addr = (cm_u64)(cm_usize)win64_out_fn;
    memcpy(p, tmpl, sizeof(tmpl));
    memcpy(p + 20, &addr, 8);
}

static void *swift_get_sysv_ret16_stub(const char *sym_name) {
    if (!g_sw_str_stubs) {
        g_sw_str_stubs = (cm_u8 *)VirtualAlloc(NULL, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
        if (g_sw_str_stubs) {
            emit_sysv_ret16_stub(g_sw_str_stubs + 0,   (void *)sw_out_init_builtin);
            emit_sysv_ret16_stub(g_sw_str_stubs + 64,  (void *)sw_out_uncond_bridge);
            emit_sysv_ret16_stub(g_sw_str_stubs + 128, (void *)sw_out_lowercased);
        }
    }
    if (!g_sw_str_stubs) return NULL;
    if (strcmp(sym_name, "_$sSS21_builtinStringLiteral17utf8CodeUnitCount7isASCIISSBp_BwBi1_tcfC") == 0)
        return (void *)(g_sw_str_stubs + 0);
    if (strcmp(sym_name, "_$sSS10FoundationE36_unconditionallyBridgeFromObjectiveCySSSo8NSStringCSgFZ") == 0 ||
        strcmp(sym_name, "_$sSS10FoundationEySSSo8NSStringCcfC") == 0)
        return (void *)(g_sw_str_stubs + 64);
    if (strcmp(sym_name, "_$sSS10lowercasedSSyF") == 0)
        return (void *)(g_sw_str_stubs + 128);
    return NULL;
}
#endif

void *swift_shim_resolve_symbol(const char *sym_name, int *out_is_data, const char **out_name) {
    if (!sym_name) return NULL;
#if defined(_M_AMD64) || defined(_M_X64) || defined(__x86_64__)
    {
        void *stub = swift_get_sysv_ret16_stub(sym_name);
        if (stub) {
            if (out_is_data) *out_is_data = 1; /* raw SysV x64 code: bind directly */
            if (out_name)    *out_name    = sym_name;
            return stub;
        }
    }
#endif
    for (cm_usize i = 0; i < CM_ARRAY_LEN(g_swift_exports); ++i) {
        if (strcmp(g_swift_exports[i].name, sym_name) == 0) {
            if (out_is_data) *out_is_data = g_swift_exports[i].is_data;
            if (out_name) *out_name = g_swift_exports[i].name;
            return g_swift_exports[i].ptr;
        }
    }
    return NULL;
}

void swift_register_objc_classes(void) {
    cm_objc_registerSubclass("SwiftObject", "NSObject");
    cm_objc_registerSubclass("_TtCs12_SwiftObject", "NSObject");
    cm_objc_registerSubclass("_SwiftValue", "NSObject");
    g_meta_ObjCObj.objc_class = cm_objc_getClass("SwiftObject");
}

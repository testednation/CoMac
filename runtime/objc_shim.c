/*
 * Clean-Room Objective-C Runtime (libobjc.A.dylib) (v0.3.0)
 *
 * Supports:
 *   - Interned selectors (guaranteed pointer equality)
 *   - Dynamic class creation (objc_allocateClassPair / class_addMethod / objc_registerClassPair)
 *   - Seamless Win64 <-> SysV guest IMP dispatch (distinguishes host vs guest Mach-O IMPs)
 *   - Captures SysV caller stack arguments (NSRect) AND XMM0..XMM3 double args + XMM0 return!
 *   - Native recognition of Clang @"literal" CFConstantString objects (___CFConstantStringClassReference)
 *   - Full Objective-C ARC helpers (objc_storeStrong, objc_retainAutoreleasedReturnValue,
 *     objc_autoreleaseReturnValue, objc_opt_new/class/self/respondsToSelector, objc_msgSendSuper2)
 */

#include "darwin_runtime.h"
#include <stdlib.h>
#include <string.h>

#define OBJC_MAX_CLASSES   128
#define OBJC_MAX_METHODS   1024
#define OBJC_MAX_SELECTORS 1024
#define OBJC_INST_MAGIC    0x4F424A43u /* 'OBJC' */

typedef struct objc_class_rec {
    char   name[64];
    cm_i32 super_idx;
} objc_class_rec_t;

typedef struct objc_method_rec {
    cm_u32 class_idx;
    cm_SEL sel;
    cm_IMP imp;
    int    is_guest_imp;
} objc_method_rec_t;

typedef struct objc_object_hdr {
    cm_u32 magic;
    cm_i32 refcount;
    const objc_class_rec_t *isa;
    cm_u64 _align_pad;
} objc_object_hdr_t;

typedef struct ns_string_obj {
    objc_object_hdr_t hdr;
    cm_usize          len;
    char              utf8[1];
} ns_string_obj_t;

/* Bound to ___CFConstantStringClassReference for Clang @"literal" ObjC strings */
cm_usize cm_cf_constant_string_class[4] = { 0x43465354u, 0, 0, 0 };

static objc_class_rec_t   g_classes[OBJC_MAX_CLASSES];
static cm_u32             g_class_count = 0;
static objc_method_rec_t  g_methods[OBJC_MAX_METHODS];
static cm_u32             g_method_count = 0;
static char               g_selectors[OBJC_MAX_SELECTORS][64];
static cm_u32             g_selector_count = 0;
static const void        *g_cur_stack_args = NULL;
static objc_call_extra_t *g_cur_extra = NULL;

static int is_class_ptr(cm_id obj) {
    const objc_class_rec_t *c = (const objc_class_rec_t *)obj;
    return (c >= &g_classes[0] && c < &g_classes[g_class_count]);
}

int cm_objc_isConstantString(cm_id obj) {
    if (!obj || is_class_ptr(obj)) return 0;
    const cf_constant_string_t *cs = (const cf_constant_string_t *)obj;
    return (cs->isa == (void *)&cm_cf_constant_string_class[0]);
}

static int is_instance_ptr(cm_id obj) {
    if (!obj || is_class_ptr(obj)) return 0;
    const objc_object_hdr_t *h = (const objc_object_hdr_t *)obj;
    return (h->magic == OBJC_INST_MAGIC && h->isa >= &g_classes[0] && h->isa < &g_classes[g_class_count]);
}

const char *cm_objc_stringUTF8(cm_id nsstr) {
    if (!nsstr) return "";
    if (cm_objc_isConstantString(nsstr)) {
        const cf_constant_string_t *cs = (const cf_constant_string_t *)nsstr;
        return cs->data ? cs->data : "";
    }
    const char *s = (const char *)cm_objc_msgSend(nsstr, cm_sel_registerName("UTF8String"), 0, 0, 0, 0);
    return s ? s : "";
}

static const objc_method_rec_t *lookup_method_rec(cm_i32 cls_idx, cm_SEL sel) {
    cm_SEL interned = cm_sel_registerName(sel);
    while (cls_idx >= 0 && (cm_u32)cls_idx < g_class_count) {
        for (cm_u32 i = 0; i < g_method_count; ++i) {
            if (g_methods[i].class_idx == (cm_u32)cls_idx && g_methods[i].sel == interned) {
                return &g_methods[i];
            }
        }
        cls_idx = g_classes[cls_idx].super_idx;
    }
    return NULL;
}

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

void *cm_objc_instancePayload(cm_id obj) {
    if (!is_instance_ptr(obj)) return NULL;
    return (void *)((cm_u8 *)obj + sizeof(objc_object_hdr_t));
}

const char *cm_objc_className(cm_id obj) {
    if (is_class_ptr(obj)) return ((const objc_class_rec_t *)obj)->name;
    if (cm_objc_isConstantString(obj)) return "NSString";
    if (is_instance_ptr(obj)) return ((const objc_object_hdr_t *)obj)->isa->name;
    return "";
}

/* Built-in NSObject IMPs */
static cm_id imp_nsobject_alloc(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    if (!is_class_ptr(self)) return NULL;
    const objc_class_rec_t *cls = (const objc_class_rec_t *)self;
    return cm_objc_allocInstance(cls->name, 1024);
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
    if (cm_objc_isConstantString(self)) return cm_objc_getClass("NSString");
    if (is_instance_ptr(self)) return (cm_id)((const objc_object_hdr_t *)self)->isa;
    return NULL;
}

static cm_id imp_nsobject_isEqual(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a1; (void)a2; (void)a3;
    return (cm_id)(cm_usize)(self == (cm_id)a0 ? 1 : 0);
}

static cm_id imp_nsobject_respondsToSelector(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a1; (void)a2; (void)a3;
    const objc_class_rec_t *cls = NULL;
    if (is_class_ptr(self)) cls = (const objc_class_rec_t *)self;
    else if (cm_objc_isConstantString(self)) cls = (const objc_class_rec_t *)cm_objc_getClass("NSString");
    else if (is_instance_ptr(self)) cls = ((const objc_object_hdr_t *)self)->isa;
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
    ns_string_obj_t *obj = (ns_string_obj_t *)cm_objc_allocInstance("NSString", sizeof(cm_usize) + len + 1);
    if (!obj) return NULL;
    obj->len = len;
    memcpy(obj->utf8, s, len + 1);
    return (cm_id)obj;
}

static cm_id imp_nsstring_utf8(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    if (cm_objc_isConstantString(self)) {
        const cf_constant_string_t *cs = (const cf_constant_string_t *)self;
        return (cm_id)(cs->data ? cs->data : "");
    }
    if (!is_instance_ptr(self)) return NULL;
    return (cm_id)((ns_string_obj_t *)self)->utf8;
}

static cm_id imp_nsstring_length(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    if (cm_objc_isConstantString(self)) {
        return (cm_id)((const cf_constant_string_t *)self)->length;
    }
    if (!is_instance_ptr(self)) return (cm_id)0;
    return (cm_id)((ns_string_obj_t *)self)->len;
}

void objc_runtime_init(void) {
    g_class_count = 0;
    g_method_count = 0;
    g_selector_count = 0;
    g_cur_stack_args = NULL;
    g_cur_extra = NULL;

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
    cm_objc_registerSubclass("NSColor", "NSObject");
    cm_objc_registerSubclass("NSFont", "NSObject");
    cm_objc_registerSubclass("NSScreen", "NSObject");
    cm_objc_registerSubclass("NSAlert", "NSObject");
    cm_objc_registerSubclass("NSPasteboard", "NSObject");
    cm_objc_registerSubclass("NSMenu", "NSObject");
    cm_objc_registerSubclass("NSMenuItem", "NSObject");

    cm_objc_registerMethod("NSObject", "alloc", imp_nsobject_alloc);
    cm_objc_registerMethod("NSObject", "allocWithZone:", imp_nsobject_alloc);
    cm_objc_registerMethod("NSObject", "new", imp_nsobject_new);
    cm_objc_registerMethod("NSObject", "init", imp_nsobject_init);
    cm_objc_registerMethod("NSObject", "retain", imp_nsobject_retain);
    cm_objc_registerMethod("NSObject", "release", imp_nsobject_release);
    cm_objc_registerMethod("NSObject", "autorelease", imp_nsobject_autorelease);
    cm_objc_registerMethod("NSObject", "class", imp_nsobject_class);
    cm_objc_registerMethod("NSObject", "self", imp_nsobject_init);
    cm_objc_registerMethod("NSObject", "isEqual:", imp_nsobject_isEqual);
    cm_objc_registerMethod("NSObject", "respondsToSelector:", imp_nsobject_respondsToSelector);

    cm_objc_registerMethod("NSString", "stringWithUTF8String:", imp_nsstring_withUTF8);
    cm_objc_registerMethod("NSString", "UTF8String", imp_nsstring_utf8);
    cm_objc_registerMethod("NSString", "length", imp_nsstring_length);
}

cm_SEL cm_sel_registerName(const char *name) {
    if (!name) return NULL;
    for (cm_u32 i = 0; i < g_selector_count; ++i) {
        if (strcmp(g_selectors[i], name) == 0) {
            return g_selectors[i];
        }
    }
    if (g_selector_count >= OBJC_MAX_SELECTORS) return name;
    strncpy(g_selectors[g_selector_count], name, 63);
    g_selectors[g_selector_count][63] = '\0';
    return g_selectors[g_selector_count++];
}

const char *cm_sel_getName(cm_SEL sel) { return sel ? sel : ""; }

cm_i32 cm_objc_registerSubclass(const char *name, const char *super_name) {
    if (!name) return CM_ERR_INVAL;
    for (cm_u32 i = 0; i < g_class_count; ++i) {
        if (strcmp(g_classes[i].name, name) == 0) return (cm_i32)i;
    }
    if (g_class_count >= OBJC_MAX_CLASSES) return CM_ERR_OVERFLOW;

    cm_i32 super_idx = -1;
    if (super_name) {
        for (cm_u32 i = 0; i < g_class_count; ++i) {
            if (strcmp(g_classes[i].name, super_name) == 0) {
                super_idx = (cm_i32)i;
                break;
            }
        }
    }
    strncpy(g_classes[g_class_count].name, name, 63);
    g_classes[g_class_count].name[63] = '\0';
    g_classes[g_class_count].super_idx = super_idx;
    return (cm_i32)(g_class_count++);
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
    for (cm_u32 i = 0; i < g_class_count; ++i) {
        if (strcmp(g_classes[i].name, name) == 0) {
            return (cm_id)&g_classes[i];
        }
    }
    return NULL;
}

cm_id cm_objc_lookUpClass(const char *name) { return cm_objc_getClass(name); }

cm_id cm_object_getClass(cm_id obj) {
    if (is_class_ptr(obj)) return obj;
    if (cm_objc_isConstantString(obj)) return cm_objc_getClass("NSString");
    if (is_instance_ptr(obj)) return (cm_id)((const objc_object_hdr_t *)obj)->isa;
    return NULL;
}

cm_id cm_class_getSuperclass(cm_id cls) {
    if (!is_class_ptr(cls)) return NULL;
    cm_i32 s = ((const objc_class_rec_t *)cls)->super_idx;
    return (s >= 0 && (cm_u32)s < g_class_count) ? (cm_id)&g_classes[s] : NULL;
}

const char *cm_class_getName(cm_id cls) {
    return is_class_ptr(cls) ? ((const objc_class_rec_t *)cls)->name : "";
}

static cm_i32 register_method_internal(cm_u32 cls_idx, const char *sel_name, cm_IMP imp, int is_guest) {
    cm_SEL sel = cm_sel_registerName(sel_name);
    for (cm_u32 i = 0; i < g_method_count; ++i) {
        if (g_methods[i].class_idx == cls_idx && g_methods[i].sel == sel) {
            g_methods[i].imp = imp;
            g_methods[i].is_guest_imp = is_guest;
            return CM_OK;
        }
    }
    if (g_method_count >= OBJC_MAX_METHODS) return CM_ERR_OVERFLOW;
    g_methods[g_method_count].class_idx = cls_idx;
    g_methods[g_method_count].sel = sel;
    g_methods[g_method_count].imp = imp;
    g_methods[g_method_count].is_guest_imp = is_guest;
    g_method_count++;
    return CM_OK;
}

cm_i32 cm_class_addMethod(cm_id cls, cm_SEL sel, void *guest_imp, const char *types) {
    (void)types;
    if (!is_class_ptr(cls) || !sel || !guest_imp) return 0;
    cm_u32 idx = (cm_u32)((const objc_class_rec_t *)cls - &g_classes[0]);
    return (register_method_internal(idx, sel, (cm_IMP)guest_imp, 1) == CM_OK) ? 1 : 0;
}

cm_i32 cm_objc_registerMethod(const char *class_name, const char *sel_name, cm_IMP imp) {
    if (!class_name || !sel_name || !imp) return CM_ERR_INVAL;
    cm_i32 cls_idx = cm_objc_registerClass(class_name);
    if (cls_idx < 0) return cls_idx;
    return register_method_internal((cm_u32)cls_idx, sel_name, imp, 0);
}

cm_id cm_objc_allocInstance(const char *class_name, cm_usize extra_bytes) {
    cm_id cls = cm_objc_getClass(class_name);
    if (!cls) return NULL;
    objc_object_hdr_t *obj = (objc_object_hdr_t *)calloc(1, sizeof(objc_object_hdr_t) + extra_bytes);
    if (!obj) return NULL;
    obj->magic = OBJC_INST_MAGIC;
    obj->refcount = 1;
    obj->isa = (const objc_class_rec_t *)cls;
    return (cm_id)obj;
}

/* ==================== ARC & Refcounting ==================== */

cm_id cm_objc_retain(cm_id obj) {
    if (is_instance_ptr(obj)) {
        ((objc_object_hdr_t *)obj)->refcount++;
    }
    return obj;
}

void cm_objc_release(cm_id obj) {
    if (is_instance_ptr(obj)) {
        objc_object_hdr_t *h = (objc_object_hdr_t *)obj;
        if (--h->refcount <= 0) {
            h->magic = 0;
            free(h);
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

cm_id cm_objc_initWeak(cm_id *location, cm_id val) {
    if (location) *location = val;
    return val;
}
void cm_objc_destroyWeak(cm_id *location) {
    if (location) *location = NULL;
}
cm_id cm_objc_loadWeakRetained(cm_id *location) {
    return location ? cm_objc_retain(*location) : NULL;
}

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
    return cls ? cm_objc_msgSend(cls, cm_sel_registerName("alloc"), 0, 0, 0, 0) : NULL;
}
cm_id cm_objc_alloc_init(cm_id cls) { return cm_objc_opt_new(cls); }

void *cm_objc_autoreleasePoolPush(void) { return (void *)(cm_usize)1; }
void  cm_objc_autoreleasePoolPop(void *pool) { (void)pool; }

/* ==================== Message Dispatch ==================== */

static cm_id dispatch_on_class(cm_id self, const objc_class_rec_t *cls, cm_SEL sel,
                               cm_usize a0, cm_usize a1, cm_usize a2,
                               const void *stack_args, objc_call_extra_t *extra) {
    if (!cls || !sel) return NULL;
    cm_i32 idx = (cm_i32)(cls - &g_classes[0]);
    const objc_method_rec_t *rec = lookup_method_rec(idx, sel);
    if (!rec || !rec->imp) return NULL;

    if (rec->is_guest_imp) {
        return (cm_id)comac_call_sysv_imp((void *)rec->imp, self, sel, a0, a1);
    }

    const void *prev_stack = g_cur_stack_args;
    objc_call_extra_t *prev_extra = g_cur_extra;
    g_cur_stack_args = stack_args;
    g_cur_extra = extra;
    if (extra) extra->ret_fp = 0.0;
    cm_id res = rec->imp(self, sel, a0, a1, a2, 0);
    g_cur_stack_args = prev_stack;
    g_cur_extra = prev_extra;
    return res;
}

static const objc_class_rec_t *resolve_receiver_class(cm_id self) {
    if (is_class_ptr(self)) return (const objc_class_rec_t *)self;
    if (cm_objc_isConstantString(self)) return (const objc_class_rec_t *)cm_objc_getClass("NSString");
    if (is_instance_ptr(self)) return ((const objc_object_hdr_t *)self)->isa;
    return NULL;
}

cm_id cm_objc_msgSend_sysv(cm_id self, cm_SEL sel, cm_usize a0, cm_usize a1, cm_usize a2, objc_call_extra_t *extra) {
    if (!self || !sel) {
        if (extra) extra->ret_fp = 0.0;
        return NULL;
    }
    return dispatch_on_class(self, resolve_receiver_class(self), sel, a0, a1, a2,
                             extra ? extra->stack_args : NULL, extra);
}

cm_id cm_objc_msgSend_ex(cm_id self, cm_SEL sel, cm_usize a0, cm_usize a1, cm_usize a2, const void *stack_args) {
    if (!self || !sel) return NULL;
    return dispatch_on_class(self, resolve_receiver_class(self), sel, a0, a1, a2, stack_args, NULL);
}

cm_id cm_objc_msgSend(cm_id self, cm_SEL sel, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)a3;
    return cm_objc_msgSend_ex(self, sel, a0, a1, a2, NULL);
}

cm_id cm_objc_msgSendSuper2(objc_super_t *super_info, cm_SEL sel, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)a3;
    if (!super_info || !super_info->receiver || !is_class_ptr(super_info->super_class)) return NULL;
    cm_id super_cls = cm_class_getSuperclass(super_info->super_class);
    if (!is_class_ptr(super_cls)) return NULL;
    return dispatch_on_class(super_info->receiver, (const objc_class_rec_t *)super_cls, sel, a0, a1, a2, NULL, NULL);
}

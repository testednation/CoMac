/*
 * Clean-Room CoreFoundation.framework Shim (v0.3.0)
 *
 * Implements reference-counted CoreFoundation types & services:
 *   - CFType (CFRetain, CFRelease, CFGetRetainCount, CFGetTypeID, CFEqual, CFHash)
 *   - CFBoolean, CFNull, CFString (toll-free compatible with Clang @"literals"),
 *     CFNumber, CFData, CFArray/CFMutableArray, CFDictionary/CFMutableDictionary
 *   - CFURL, CFBundle, CFPreferences (in-memory app defaults store)
 *   - CFRunLoop, CFRunLoopTimer, CFAbsoluteTimeGetCurrent
 */

#include "darwin_runtime.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CF_OBJ_MAGIC 0x43464F42u /* 'CFOB' */

enum {
    CF_TID_NULL    = 1,
    CF_TID_BOOLEAN = 2,
    CF_TID_STRING  = 7,
    CF_TID_ARRAY   = 19,
    CF_TID_DICT    = 18,
    CF_TID_DATA    = 20,
    CF_TID_NUMBER  = 22,
    CF_TID_URL     = 29,
    CF_TID_BUNDLE  = 31,
    CF_TID_RUNLOOP = 32,
    CF_TID_TIMER   = 33
};

typedef struct cf_hdr {
    cm_u32      magic;
    cm_i32      refcount;
    cm_CFTypeID type_id;
    int         immortal;
} cf_hdr_t;

typedef struct cf_bool_obj   { cf_hdr_t hdr; cm_u8 val; } cf_bool_obj_t;
typedef struct cf_string_obj { cf_hdr_t hdr; cm_usize len; char *utf8; } cf_string_obj_t;
typedef struct cf_number_obj { cf_hdr_t hdr; int is_float; cm_i64 ival; double dval; } cf_number_obj_t;
typedef struct cf_data_obj   { cf_hdr_t hdr; cm_usize len; cm_u8 *bytes; } cf_data_obj_t;

typedef struct cf_array_obj {
    cf_hdr_t     hdr;
    const void **items;
    cm_usize     count;
    cm_usize     cap;
} cf_array_obj_t;

typedef struct cf_dict_entry {
    const void *key;
    const void *val;
} cf_dict_entry_t;

typedef struct cf_dict_obj {
    cf_hdr_t         hdr;
    cf_dict_entry_t *entries;
    cm_usize         count;
    cm_usize         cap;
} cf_dict_obj_t;

typedef struct cf_url_obj {
    cf_hdr_t hdr;
    char     path[512];
    cm_u8    is_dir;
} cf_url_obj_t;

typedef struct cf_timer_obj {
    cf_hdr_t hdr;
    double   next_fire;
    double   interval;
    void    *guest_cb;
    void    *ctx;
    int      valid;
} cf_timer_obj_t;

typedef struct cf_runloop_obj {
    cf_hdr_t        hdr;
    int             stopped;
    cf_timer_obj_t *timers[32];
    cm_u32          timer_count;
} cf_runloop_obj_t;

static cf_bool_obj_t    g_cf_true_obj   = { { CF_OBJ_MAGIC, 1, CF_TID_BOOLEAN, 1 }, 1 };
static cf_bool_obj_t    g_cf_false_obj  = { { CF_OBJ_MAGIC, 1, CF_TID_BOOLEAN, 1 }, 0 };
static cf_hdr_t         g_cf_null_obj   = { CF_OBJ_MAGIC, 1, CF_TID_NULL, 1 };
static cf_hdr_t         g_cf_bundle_obj = { CF_OBJ_MAGIC, 1, CF_TID_BUNDLE, 1 };
static cf_runloop_obj_t g_cf_main_rl    = { { CF_OBJ_MAGIC, 1, CF_TID_RUNLOOP, 1 }, 0, {0}, 0 };
static cf_string_obj_t  g_cf_mode_def   = { { CF_OBJ_MAGIC, 1, CF_TID_STRING, 1 }, 21, "kCFRunLoopDefaultMode" };
static cf_string_obj_t  g_cf_mode_com   = { { CF_OBJ_MAGIC, 1, CF_TID_STRING, 1 }, 21, "kCFRunLoopCommonModes" };

const void *cm_kCFAllocatorDefault = NULL;
const void *cm_kCFAllocatorNull    = (const void *)(cm_usize)1;
const void *cm_kCFBooleanTrue      = (const void *)&g_cf_true_obj;
const void *cm_kCFBooleanFalse     = (const void *)&g_cf_false_obj;
const void *cm_kCFNull             = (const void *)&g_cf_null_obj;
cm_u64      cm_kCFTypeDictionaryKeyCallBacks[8]   = {0};
cm_u64      cm_kCFTypeDictionaryValueCallBacks[8] = {0};
const void *cm_kCFRunLoopDefaultMode = (const void *)&g_cf_mode_def;
const void *cm_kCFRunLoopCommonModes = (const void *)&g_cf_mode_com;

static cm_CFTypeRef g_cf_prefs_dict = NULL;
static cm_CFTypeRef g_cf_info_dict  = NULL;

static int is_cf_obj(cm_CFTypeRef p) {
    if (!p) return 0;
    const cf_hdr_t *h = (const cf_hdr_t *)p;
    return (h->magic == CF_OBJ_MAGIC);
}

void cf_runtime_init(void) {
    g_cf_main_rl.stopped = 0;
    g_cf_main_rl.timer_count = 0;
    g_cf_prefs_dict = cm_CFDictionaryCreateMutable(NULL, 16, NULL, NULL);
    g_cf_info_dict  = cm_CFDictionaryCreateMutable(NULL, 8, NULL, NULL);
    cm_CFTypeRef k1 = cm_CFStringCreateWithCString(NULL, "CFBundleIdentifier", 0x08000100u);
    cm_CFTypeRef v1 = cm_CFStringCreateWithCString(NULL, "org.comac.app", 0x08000100u);
    cm_CFDictionarySetValue((void *)g_cf_info_dict, k1, v1);
}

/* ==================== CFType ==================== */

cm_CFTypeRef cm_CFRetain(cm_CFTypeRef cf) {
    if (!cf) return NULL;
    if (is_cf_obj(cf)) {
        cf_hdr_t *h = (cf_hdr_t *)cf;
        if (!h->immortal) h->refcount++;
        return cf;
    }
    return cm_objc_retain((cm_id)cf);
}

void cm_CFRelease(cm_CFTypeRef cf) {
    if (!cf) return;
    if (!is_cf_obj(cf)) {
        cm_objc_release((cm_id)cf);
        return;
    }
    cf_hdr_t *h = (cf_hdr_t *)cf;
    if (h->immortal) return;
    if (--h->refcount > 0) return;

    h->magic = 0;
    if (h->type_id == CF_TID_STRING) {
        free(((cf_string_obj_t *)cf)->utf8);
    } else if (h->type_id == CF_TID_DATA) {
        free(((cf_data_obj_t *)cf)->bytes);
    } else if (h->type_id == CF_TID_ARRAY) {
        free(((cf_array_obj_t *)cf)->items);
    } else if (h->type_id == CF_TID_DICT) {
        free(((cf_dict_obj_t *)cf)->entries);
    }
    free(h);
}

cm_CFIndex cm_CFGetRetainCount(cm_CFTypeRef cf) {
    if (!cf) return 0;
    if (is_cf_obj(cf)) return (cm_CFIndex)((const cf_hdr_t *)cf)->refcount;
    return 1;
}

cm_CFTypeID cm_CFGetTypeID(cm_CFTypeRef cf) {
    if (!cf) return 0;
    if (cm_objc_isConstantString((cm_id)cf)) return CF_TID_STRING;
    if (is_cf_obj(cf)) return ((const cf_hdr_t *)cf)->type_id;
    const char *cname = cm_objc_className((cm_id)cf);
    if (strcmp(cname, "NSString") == 0 || strcmp(cname, "NSMutableString") == 0) return CF_TID_STRING;
    if (strcmp(cname, "NSNumber") == 0) return CF_TID_NUMBER;
    if (strcmp(cname, "NSArray") == 0 || strcmp(cname, "NSMutableArray") == 0) return CF_TID_ARRAY;
    if (strcmp(cname, "NSDictionary") == 0 || strcmp(cname, "NSMutableDictionary") == 0) return CF_TID_DICT;
    if (strcmp(cname, "NSData") == 0 || strcmp(cname, "NSMutableData") == 0) return CF_TID_DATA;
    return 0;
}

static const char *cfstr_cstr_any(cm_CFTypeRef s) {
    if (!s) return NULL;
    if (cm_objc_isConstantString((cm_id)s)) {
        return ((const cf_constant_string_t *)s)->data;
    }
    if (is_cf_obj(s) && ((const cf_hdr_t *)s)->type_id == CF_TID_STRING) {
        return ((const cf_string_obj_t *)s)->utf8;
    }
    if (cm_CFGetTypeID(s) == CF_TID_STRING) {
        return cm_objc_stringUTF8((cm_id)s);
    }
    return NULL;
}

cm_u8 cm_CFEqual(cm_CFTypeRef cf1, cm_CFTypeRef cf2) {
    if (cf1 == cf2) return 1;
    if (!cf1 || !cf2) return 0;
    const char *s1 = cfstr_cstr_any(cf1);
    const char *s2 = cfstr_cstr_any(cf2);
    if (s1 && s2) return (strcmp(s1, s2) == 0) ? 1 : 0;
    if (is_cf_obj(cf1) && is_cf_obj(cf2)) {
        const cf_hdr_t *h1 = (const cf_hdr_t *)cf1;
        const cf_hdr_t *h2 = (const cf_hdr_t *)cf2;
        if (h1->type_id != h2->type_id) return 0;
        if (h1->type_id == CF_TID_NUMBER) {
            const cf_number_obj_t *n1 = (const cf_number_obj_t *)cf1;
            const cf_number_obj_t *n2 = (const cf_number_obj_t *)cf2;
            return (n1->is_float || n2->is_float) ? (n1->dval == n2->dval) : (n1->ival == n2->ival);
        }
        if (h1->type_id == CF_TID_BOOLEAN) {
            return (((const cf_bool_obj_t *)cf1)->val == ((const cf_bool_obj_t *)cf2)->val) ? 1 : 0;
        }
    }
    return 0;
}

cm_usize cm_CFHash(cm_CFTypeRef cf) {
    if (!cf) return 0;
    const char *s = cfstr_cstr_any(cf);
    if (s) {
        cm_usize h = 5381;
        while (*s) h = ((h << 5) + h) ^ (cm_u8)(*s++);
        return h;
    }
    return (cm_usize)cf;
}

/* ==================== CFBoolean ==================== */

cm_CFTypeID cm_CFBooleanGetTypeID(void) { return CF_TID_BOOLEAN; }
cm_u8 cm_CFBooleanGetValue(cm_CFTypeRef b) {
    if (is_cf_obj(b) && ((const cf_hdr_t *)b)->type_id == CF_TID_BOOLEAN) {
        return ((const cf_bool_obj_t *)b)->val;
    }
    return 0;
}

/* ==================== CFString ==================== */

cm_CFTypeID cm_CFStringGetTypeID(void) { return CF_TID_STRING; }

cm_CFTypeRef cm_CFStringCreateWithCString(const void *alloc, const char *cstr, cm_u32 encoding) {
    (void)alloc; (void)encoding;
    if (!cstr) cstr = "";
    cf_string_obj_t *obj = (cf_string_obj_t *)calloc(1, sizeof(cf_string_obj_t));
    if (!obj) return NULL;
    obj->hdr.magic = CF_OBJ_MAGIC;
    obj->hdr.refcount = 1;
    obj->hdr.type_id = CF_TID_STRING;
    obj->len = strlen(cstr);
    obj->utf8 = (char *)malloc(obj->len + 1);
    if (!obj->utf8) { free(obj); return NULL; }
    memcpy(obj->utf8, cstr, obj->len + 1);
    return (cm_CFTypeRef)obj;
}

cm_CFTypeRef cm_CFStringCreateCopy(const void *alloc, cm_CFTypeRef str) {
    const char *s = cfstr_cstr_any(str);
    return cm_CFStringCreateWithCString(alloc, s ? s : "", 0x08000100u);
}

cm_CFIndex cm_CFStringGetLength(cm_CFTypeRef str) {
    const char *s = cfstr_cstr_any(str);
    return s ? (cm_CFIndex)strlen(s) : 0;
}

cm_u8 cm_CFStringGetCString(cm_CFTypeRef str, char *buf, cm_CFIndex buf_size, cm_u32 encoding) {
    (void)encoding;
    const char *s = cfstr_cstr_any(str);
    if (!s || !buf || buf_size <= 0) return 0;
    cm_usize len = strlen(s);
    if ((cm_CFIndex)(len + 1) > buf_size) return 0;
    memcpy(buf, s, len + 1);
    return 1;
}

const char *cm_CFStringGetCStringPtr(cm_CFTypeRef str, cm_u32 encoding) {
    (void)encoding;
    return cfstr_cstr_any(str);
}

cm_CFIndex cm_CFStringCompare(cm_CFTypeRef s1, cm_CFTypeRef s2, cm_usize options) {
    const char *a = cfstr_cstr_any(s1);
    const char *b = cfstr_cstr_any(s2);
    if (!a) a = "";
    if (!b) b = "";
    int r = (options & 1u) ? darwin_strcasecmp(a, b) : strcmp(a, b);
    return (r < 0) ? -1 : (r > 0 ? 1 : 0);
}

/* ==================== CFNumber ==================== */

cm_CFTypeID cm_CFNumberGetTypeID(void) { return CF_TID_NUMBER; }

/* Apple CFNumberType: 1=SInt8, 2=SInt16, 3=SInt32, 4=SInt64, 5=Float32, 6=Float64, 9=Int, 11=LongLong, 12=Float, 13=Double, 15=NSInteger, 16=CGFloat */
cm_CFTypeRef cm_CFNumberCreate(const void *alloc, cm_CFIndex type, const void *value_ptr) {
    (void)alloc;
    if (!value_ptr) return NULL;
    cf_number_obj_t *n = (cf_number_obj_t *)calloc(1, sizeof(cf_number_obj_t));
    if (!n) return NULL;
    n->hdr.magic = CF_OBJ_MAGIC;
    n->hdr.refcount = 1;
    n->hdr.type_id = CF_TID_NUMBER;
    switch (type) {
        case 1:  n->ival = *(const cm_i8 *)value_ptr;  n->dval = (double)n->ival; break;
        case 2:  n->ival = *(const cm_i16 *)value_ptr; n->dval = (double)n->ival; break;
        case 3:
        case 9:  n->ival = *(const cm_i32 *)value_ptr; n->dval = (double)n->ival; break;
        case 4:
        case 11:
        case 15: n->ival = *(const cm_i64 *)value_ptr; n->dval = (double)n->ival; break;
        case 5:
        case 12: n->is_float = 1; n->dval = *(const float *)value_ptr; n->ival = (cm_i64)n->dval; break;
        case 6:
        case 13:
        case 16: n->is_float = 1; n->dval = *(const double *)value_ptr; n->ival = (cm_i64)n->dval; break;
        default: n->ival = *(const cm_i64 *)value_ptr; n->dval = (double)n->ival; break;
    }
    return (cm_CFTypeRef)n;
}

cm_u8 cm_CFNumberGetValue(cm_CFTypeRef num, cm_CFIndex type, void *value_ptr) {
    if (!is_cf_obj(num) || ((const cf_hdr_t *)num)->type_id != CF_TID_NUMBER || !value_ptr) return 0;
    const cf_number_obj_t *n = (const cf_number_obj_t *)num;
    switch (type) {
        case 1:  *(cm_i8 *)value_ptr  = (cm_i8)n->ival; break;
        case 2:  *(cm_i16 *)value_ptr = (cm_i16)n->ival; break;
        case 3:
        case 9:  *(cm_i32 *)value_ptr = (cm_i32)n->ival; break;
        case 4:
        case 11:
        case 15: *(cm_i64 *)value_ptr = n->ival; break;
        case 5:
        case 12: *(float *)value_ptr  = (float)n->dval; break;
        case 6:
        case 13:
        case 16: *(double *)value_ptr = n->dval; break;
        default: *(cm_i64 *)value_ptr = n->ival; break;
    }
    return 1;
}

/* ==================== CFData ==================== */

cm_CFTypeID cm_CFDataGetTypeID(void) { return CF_TID_DATA; }

cm_CFTypeRef cm_CFDataCreate(const void *alloc, const cm_u8 *bytes, cm_CFIndex length) {
    (void)alloc;
    if (length < 0) return NULL;
    cf_data_obj_t *d = (cf_data_obj_t *)calloc(1, sizeof(cf_data_obj_t));
    if (!d) return NULL;
    d->hdr.magic = CF_OBJ_MAGIC;
    d->hdr.refcount = 1;
    d->hdr.type_id = CF_TID_DATA;
    d->len = (cm_usize)length;
    if (length > 0) {
        d->bytes = (cm_u8 *)malloc((cm_usize)length);
        if (!d->bytes) { free(d); return NULL; }
        if (bytes) memcpy(d->bytes, bytes, (cm_usize)length);
        else memset(d->bytes, 0, (cm_usize)length);
    }
    return (cm_CFTypeRef)d;
}

const cm_u8 *cm_CFDataGetBytePtr(cm_CFTypeRef data) {
    if (!is_cf_obj(data) || ((const cf_hdr_t *)data)->type_id != CF_TID_DATA) return NULL;
    return ((const cf_data_obj_t *)data)->bytes;
}

cm_CFIndex cm_CFDataGetLength(cm_CFTypeRef data) {
    if (!is_cf_obj(data) || ((const cf_hdr_t *)data)->type_id != CF_TID_DATA) return 0;
    return (cm_CFIndex)((const cf_data_obj_t *)data)->len;
}

/* ==================== CFArray ==================== */

cm_CFTypeID cm_CFArrayGetTypeID(void) { return CF_TID_ARRAY; }

cm_CFTypeRef cm_CFArrayCreateMutable(const void *alloc, cm_CFIndex capacity, const void *cbs) {
    (void)alloc; (void)cbs;
    cf_array_obj_t *a = (cf_array_obj_t *)calloc(1, sizeof(cf_array_obj_t));
    if (!a) return NULL;
    a->hdr.magic = CF_OBJ_MAGIC;
    a->hdr.refcount = 1;
    a->hdr.type_id = CF_TID_ARRAY;
    a->cap = (capacity > 8) ? (cm_usize)capacity : 8;
    a->items = (const void **)calloc(a->cap, sizeof(void *));
    if (!a->items) { free(a); return NULL; }
    return (cm_CFTypeRef)a;
}

cm_CFTypeRef cm_CFArrayCreate(const void *alloc, const void **values, cm_CFIndex count, const void *cbs) {
    if (count < 0) count = 0;
    cm_CFTypeRef a = cm_CFArrayCreateMutable(alloc, count, cbs);
    if (!a) return NULL;
    for (cm_CFIndex i = 0; i < count; ++i) {
        cm_CFArrayAppendValue((void *)a, values ? values[i] : NULL);
    }
    return a;
}

cm_CFIndex cm_CFArrayGetCount(cm_CFTypeRef arr) {
    if (!is_cf_obj(arr) || ((const cf_hdr_t *)arr)->type_id != CF_TID_ARRAY) return 0;
    return (cm_CFIndex)((const cf_array_obj_t *)arr)->count;
}

const void *cm_CFArrayGetValueAtIndex(cm_CFTypeRef arr, cm_CFIndex idx) {
    if (!is_cf_obj(arr) || ((const cf_hdr_t *)arr)->type_id != CF_TID_ARRAY) return NULL;
    const cf_array_obj_t *a = (const cf_array_obj_t *)arr;
    if (idx < 0 || (cm_usize)idx >= a->count) return NULL;
    return a->items[idx];
}

void cm_CFArrayAppendValue(void *arr, const void *val) {
    if (!is_cf_obj(arr) || ((const cf_hdr_t *)arr)->type_id != CF_TID_ARRAY) return;
    cf_array_obj_t *a = (cf_array_obj_t *)arr;
    if (a->count >= a->cap) {
        cm_usize ncap = a->cap ? a->cap * 2 : 8;
        const void **ni = (const void **)realloc((void *)a->items, ncap * sizeof(void *));
        if (!ni) return;
        a->items = ni;
        a->cap = ncap;
    }
    a->items[a->count++] = val;
}

void cm_CFArrayRemoveValueAtIndex(void *arr, cm_CFIndex idx) {
    if (!is_cf_obj(arr) || ((const cf_hdr_t *)arr)->type_id != CF_TID_ARRAY) return;
    cf_array_obj_t *a = (cf_array_obj_t *)arr;
    if (idx < 0 || (cm_usize)idx >= a->count) return;
    for (cm_usize i = (cm_usize)idx; i + 1 < a->count; ++i) {
        a->items[i] = a->items[i + 1];
    }
    a->count--;
}

/* ==================== CFDictionary ==================== */

cm_CFTypeID cm_CFDictionaryGetTypeID(void) { return CF_TID_DICT; }

cm_CFTypeRef cm_CFDictionaryCreateMutable(const void *alloc, cm_CFIndex capacity, const void *kcbs, const void *vcbs) {
    (void)alloc; (void)kcbs; (void)vcbs;
    cf_dict_obj_t *d = (cf_dict_obj_t *)calloc(1, sizeof(cf_dict_obj_t));
    if (!d) return NULL;
    d->hdr.magic = CF_OBJ_MAGIC;
    d->hdr.refcount = 1;
    d->hdr.type_id = CF_TID_DICT;
    d->cap = (capacity > 8) ? (cm_usize)capacity : 8;
    d->entries = (cf_dict_entry_t *)calloc(d->cap, sizeof(cf_dict_entry_t));
    if (!d->entries) { free(d); return NULL; }
    return (cm_CFTypeRef)d;
}

cm_CFTypeRef cm_CFDictionaryCreate(const void *alloc, const void **keys, const void **values,
                                   cm_CFIndex count, const void *kcbs, const void *vcbs) {
    if (count < 0) count = 0;
    cm_CFTypeRef d = cm_CFDictionaryCreateMutable(alloc, count, kcbs, vcbs);
    if (!d) return NULL;
    for (cm_CFIndex i = 0; i < count; ++i) {
        cm_CFDictionarySetValue((void *)d, keys ? keys[i] : NULL, values ? values[i] : NULL);
    }
    return d;
}

cm_CFIndex cm_CFDictionaryGetCount(cm_CFTypeRef dict) {
    if (!is_cf_obj(dict) || ((const cf_hdr_t *)dict)->type_id != CF_TID_DICT) return 0;
    return (cm_CFIndex)((const cf_dict_obj_t *)dict)->count;
}

const void *cm_CFDictionaryGetValue(cm_CFTypeRef dict, const void *key) {
    if (!is_cf_obj(dict) || ((const cf_hdr_t *)dict)->type_id != CF_TID_DICT) return NULL;
    const cf_dict_obj_t *d = (const cf_dict_obj_t *)dict;
    for (cm_usize i = 0; i < d->count; ++i) {
        if (cm_CFEqual(d->entries[i].key, key)) return d->entries[i].val;
    }
    return NULL;
}

cm_u8 cm_CFDictionaryContainsKey(cm_CFTypeRef dict, const void *key) {
    if (!is_cf_obj(dict) || ((const cf_hdr_t *)dict)->type_id != CF_TID_DICT) return 0;
    const cf_dict_obj_t *d = (const cf_dict_obj_t *)dict;
    for (cm_usize i = 0; i < d->count; ++i) {
        if (cm_CFEqual(d->entries[i].key, key)) return 1;
    }
    return 0;
}

void cm_CFDictionarySetValue(void *dict, const void *key, const void *val) {
    if (!is_cf_obj(dict) || ((const cf_hdr_t *)dict)->type_id != CF_TID_DICT) return;
    cf_dict_obj_t *d = (cf_dict_obj_t *)dict;
    for (cm_usize i = 0; i < d->count; ++i) {
        if (cm_CFEqual(d->entries[i].key, key)) {
            d->entries[i].val = val;
            return;
        }
    }
    if (d->count >= d->cap) {
        cm_usize ncap = d->cap ? d->cap * 2 : 8;
        cf_dict_entry_t *ne = (cf_dict_entry_t *)realloc(d->entries, ncap * sizeof(cf_dict_entry_t));
        if (!ne) return;
        d->entries = ne;
        d->cap = ncap;
    }
    d->entries[d->count].key = key;
    d->entries[d->count].val = val;
    d->count++;
}

void cm_CFDictionaryRemoveValue(void *dict, const void *key) {
    if (!is_cf_obj(dict) || ((const cf_hdr_t *)dict)->type_id != CF_TID_DICT) return;
    cf_dict_obj_t *d = (cf_dict_obj_t *)dict;
    for (cm_usize i = 0; i < d->count; ++i) {
        if (cm_CFEqual(d->entries[i].key, key)) {
            for (cm_usize j = i; j + 1 < d->count; ++j) d->entries[j] = d->entries[j + 1];
            d->count--;
            return;
        }
    }
}

/* ==================== CFURL / CFBundle / CFPreferences ==================== */

cm_CFTypeRef cm_CFURLCreateWithFileSystemPath(const void *alloc, cm_CFTypeRef path, cm_CFIndex style, cm_u8 is_dir) {
    (void)alloc; (void)style;
    cf_url_obj_t *u = (cf_url_obj_t *)calloc(1, sizeof(cf_url_obj_t));
    if (!u) return NULL;
    u->hdr.magic = CF_OBJ_MAGIC;
    u->hdr.refcount = 1;
    u->hdr.type_id = CF_TID_URL;
    const char *s = cfstr_cstr_any(path);
    snprintf(u->path, sizeof(u->path), "%s", s ? s : "/");
    u->is_dir = is_dir;
    return (cm_CFTypeRef)u;
}

cm_u8 cm_CFURLGetFileSystemRepresentation(cm_CFTypeRef url, cm_u8 resolve, cm_u8 *buf, cm_CFIndex max_buf) {
    (void)resolve;
    if (!is_cf_obj(url) || ((const cf_hdr_t *)url)->type_id != CF_TID_URL || !buf || max_buf <= 0) return 0;
    const cf_url_obj_t *u = (const cf_url_obj_t *)url;
    cm_usize len = strlen(u->path);
    if ((cm_CFIndex)(len + 1) > max_buf) return 0;
    memcpy(buf, u->path, len + 1);
    return 1;
}

cm_CFTypeRef cm_CFBundleGetMainBundle(void) { return (cm_CFTypeRef)&g_cf_bundle_obj; }

cm_CFTypeRef cm_CFBundleCopyBundleURL(cm_CFTypeRef bundle) {
    (void)bundle;
    char cwd[256] = "/";
    darwin_getcwd(cwd, sizeof(cwd));
    cm_CFTypeRef s = cm_CFStringCreateWithCString(NULL, cwd, 0x08000100u);
    cm_CFTypeRef u = cm_CFURLCreateWithFileSystemPath(NULL, s, 0, 1);
    cm_CFRelease(s);
    return u;
}

cm_CFTypeRef cm_CFBundleGetInfoDictionary(cm_CFTypeRef bundle) {
    (void)bundle;
    return g_cf_info_dict;
}

cm_CFTypeRef cm_CFPreferencesCopyAppValue(cm_CFTypeRef key, cm_CFTypeRef app_id) {
    (void)app_id;
    if (!g_cf_prefs_dict || !key) return NULL;
    const void *v = cm_CFDictionaryGetValue(g_cf_prefs_dict, key);
    return v ? cm_CFRetain(v) : NULL;
}

void cm_CFPreferencesSetAppValue(cm_CFTypeRef key, cm_CFTypeRef val, cm_CFTypeRef app_id) {
    (void)app_id;
    if (!g_cf_prefs_dict || !key) return;
    if (!val) cm_CFDictionaryRemoveValue((void *)g_cf_prefs_dict, key);
    else cm_CFDictionarySetValue((void *)g_cf_prefs_dict, cm_CFRetain(key), cm_CFRetain(val));
}

cm_u8 cm_CFPreferencesAppSynchronize(cm_CFTypeRef app_id) {
    (void)app_id;
    return 1;
}

/* ==================== CFRunLoop & Time ==================== */

/* Apple CFAbsoluteTime epoch is 2001-01-01 00:00:00 UTC (978307200s after Unix epoch) */
double cm_CFAbsoluteTimeGetCurrent(void) {
    darwin_timeval_t tv = {0, 0, 0};
    darwin_gettimeofday(&tv, NULL);
    return (double)(tv.tv_sec - 978307200ll) + (double)tv.tv_usec * 1e-6;
}

void *cm_CFRunLoopGetMain(void)    { return &g_cf_main_rl; }
void *cm_CFRunLoopGetCurrent(void) { return &g_cf_main_rl; }

void cm_CFRunLoopStop(void *rl) {
    cf_runloop_obj_t *r = rl ? (cf_runloop_obj_t *)rl : &g_cf_main_rl;
    r->stopped = 1;
}

void cm_CFRunLoopAddSource(void *rl, void *src, cm_CFTypeRef mode) { (void)rl; (void)src; (void)mode; }
void cm_CFRunLoopRemoveSource(void *rl, void *src, cm_CFTypeRef mode) { (void)rl; (void)src; (void)mode; }

void *cm_CFRunLoopTimerCreate(const void *alloc, double fire_date, double interval,
                              cm_usize flags, cm_CFIndex order, void *guest_cb, void *ctx) {
    (void)alloc; (void)flags; (void)order;
    cf_timer_obj_t *t = (cf_timer_obj_t *)calloc(1, sizeof(cf_timer_obj_t));
    if (!t) return NULL;
    t->hdr.magic = CF_OBJ_MAGIC;
    t->hdr.refcount = 1;
    t->hdr.type_id = CF_TID_TIMER;
    t->next_fire = fire_date;
    t->interval = interval;
    t->guest_cb = guest_cb;
    t->ctx = ctx;
    t->valid = 1;
    return t;
}

void cm_CFRunLoopTimerInvalidate(void *timer) {
    if (is_cf_obj(timer) && ((const cf_hdr_t *)timer)->type_id == CF_TID_TIMER) {
        ((cf_timer_obj_t *)timer)->valid = 0;
    }
}

void cm_CFRunLoopAddTimer(void *rl, void *timer, cm_CFTypeRef mode) {
    (void)mode;
    cf_runloop_obj_t *r = rl ? (cf_runloop_obj_t *)rl : &g_cf_main_rl;
    if (!timer || r->timer_count >= 32) return;
    r->timers[r->timer_count++] = (cf_timer_obj_t *)timer;
}

void cm_CFRunLoopRemoveTimer(void *rl, void *timer, cm_CFTypeRef mode) {
    (void)mode;
    cf_runloop_obj_t *r = rl ? (cf_runloop_obj_t *)rl : &g_cf_main_rl;
    for (cm_u32 i = 0; i < r->timer_count; ++i) {
        if (r->timers[i] == timer) {
            for (cm_u32 j = i; j + 1 < r->timer_count; ++j) r->timers[j] = r->timers[j + 1];
            r->timer_count--;
            return;
        }
    }
}

cm_i32 cm_CFRunLoopRunInMode(cm_CFTypeRef mode, double seconds, cm_u8 return_after_source) {
    (void)mode;
    double now = cm_CFAbsoluteTimeGetCurrent();
    double end = now + (seconds > 0.0 ? seconds : 0.0);
    g_cf_main_rl.stopped = 0;
    for (;;) {
        now = cm_CFAbsoluteTimeGetCurrent();
        int fired = 0;
        for (cm_u32 i = 0; i < g_cf_main_rl.timer_count; ++i) {
            cf_timer_obj_t *t = g_cf_main_rl.timers[i];
            if (t && t->valid && now >= t->next_fire) {
                if (t->guest_cb) {
                    comac_call_sysv_imp(t->guest_cb, t, (const char *)t->ctx, 0, 0);
                }
                fired = 1;
                if (t->interval > 0.0) t->next_fire = now + t->interval;
                else t->valid = 0;
            }
        }
        foundation_tick_timers();
        if (g_cf_main_rl.stopped) return 2; /* kCFRunLoopRunStopped */
        if (fired && return_after_source) return 4; /* kCFRunLoopRunHandledSource */
        if (now >= end) return 3; /* kCFRunLoopRunTimedOut */
        cm_NSApp_RunLoopOnce(5);
    }
}

void cm_CFRunLoopRun(void) {
    cm_CFRunLoopRunInMode(cm_kCFRunLoopDefaultMode, 0.05, 0);
}

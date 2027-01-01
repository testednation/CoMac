/*
 * Clean-Room Foundation.framework & libdispatch (GCD) Shims (v0.3.0)
 *
 * Implements Objective-C Foundation classes:
 *   - NSString / NSMutableString (isEqualToString:, hasPrefix:, hasSuffix:,
 *     stringByAppendingString:, appendString:, intValue, doubleValue, stringWithFormat:)
 *   - NSNumber (numberWithInt/Integer/LongLong/Double/Bool, *Value, stringValue)
 *   - NSArray / NSMutableArray (array, arrayWithObject:, count, objectAtIndex:, addObject:, remove*)
 *   - NSDictionary / NSMutableDictionary (dictionary, count, objectForKey:, setObject:forKey:, allKeys)
 *   - NSData / NSMutableData (dataWithBytes:length:, bytes, length, appendBytes:length:)
 *   - NSDate (date, timeIntervalSince1970, timeIntervalSinceReferenceDate)
 *   - NSUserDefaults (standardUserDefaults, object/string/integer/boolForKey:, set*:forKey:)
 *   - NSNotificationCenter (defaultCenter, addObserver:selector:name:object:, postNotificationName:object:)
 *   - NSTimer (scheduledTimerWithTimeInterval:target:selector:userInfo:repeats:, invalidate)
 *   - NSBundle, NSFileManager, NSAutoreleasePool, NSLog
 *
 * And Grand Central Dispatch (libdispatch):
 *   - dispatch_get_main_queue, dispatch_get_global_queue, dispatch_queue_create
 *   - dispatch_sync_f, dispatch_async_f, dispatch_once_f, dispatch_time, dispatch_after_f
 *   - dispatch_semaphore_create / wait / signal
 */

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include "darwin_runtime.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static cm_id make_nsstr(const char *s) {
    return cm_objc_msgSend(cm_objc_getClass("NSString"),
                           cm_sel_registerName("stringWithUTF8String:"),
                           (cm_usize)(s ? s : ""), 0, 0, 0);
}

/* ==================== NSString / NSMutableString extensions ==================== */

static cm_id imp_nsstr_isEqual(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a1; (void)a2; (void)a3;
    const char *s1 = cm_objc_stringUTF8(self);
    const char *s2 = cm_objc_stringUTF8((cm_id)a0);
    return (cm_id)(cm_usize)(strcmp(s1, s2) == 0 ? 1 : 0);
}

static cm_id imp_nsstr_hasPrefix(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a1; (void)a2; (void)a3;
    const char *s = cm_objc_stringUTF8(self);
    const char *p = cm_objc_stringUTF8((cm_id)a0);
    return (cm_id)(cm_usize)(strncmp(s, p, strlen(p)) == 0 ? 1 : 0);
}

static cm_id imp_nsstr_hasSuffix(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a1; (void)a2; (void)a3;
    const char *s = cm_objc_stringUTF8(self);
    const char *p = cm_objc_stringUTF8((cm_id)a0);
    cm_usize sl = strlen(s), pl = strlen(p);
    if (pl > sl) return (cm_id)0;
    return (cm_id)(cm_usize)(strcmp(s + sl - pl, p) == 0 ? 1 : 0);
}

static cm_id imp_nsstr_appending(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a1; (void)a2; (void)a3;
    const char *s1 = cm_objc_stringUTF8(self);
    const char *s2 = cm_objc_stringUTF8((cm_id)a0);
    cm_usize l1 = strlen(s1), l2 = strlen(s2);
    char *buf = (char *)malloc(l1 + l2 + 1);
    if (!buf) return NULL;
    memcpy(buf, s1, l1);
    memcpy(buf + l1, s2, l2 + 1);
    cm_id res = make_nsstr(buf);
    free(buf);
    return res;
}

static cm_id imp_nsstr_intValue(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    return (cm_id)(cm_isize)atoi(cm_objc_stringUTF8(self));
}

static cm_id imp_nsstr_doubleValue(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    cm_objc_set_return_double(atof(cm_objc_stringUTF8(self)));
    return NULL;
}

/* Format helper handling Apple's %@ specifier alongside standard %s/%d/%lld/%f/%g */
static void format_ns_string(char *out, cm_usize out_sz, const char *fmt, cm_usize a0, cm_usize a1, cm_usize a2) {
    cm_usize args[3] = { a0, a1, a2 };
    cm_u32 ai = 0, fi = 0;
    cm_usize pos = 0;
    for (const char *p = fmt; *p && pos + 1 < out_sz; ++p) {
        if (*p != '%') { out[pos++] = *p; continue; }
        p++;
        if (*p == '%') { out[pos++] = '%'; continue; }
        char spec[32];
        cm_u32 si = 0;
        spec[si++] = '%';
        while (*p && si < 28 && ((*p >= '0' && *p <= '9') || *p == '.' || *p == '-' || *p == '+' || *p == ' ' || *p == 'l' || *p == 'z')) {
            spec[si++] = *p++;
        }
        char conv = *p;
        if (!conv) break;
        spec[si++] = conv;
        spec[si] = '\0';

        char tmp[256];
        if (conv == '@') {
            cm_id obj = (ai < 3) ? (cm_id)args[ai++] : NULL;
            const char *s = obj ? cm_objc_stringUTF8(obj) : "(null)";
            snprintf(tmp, sizeof(tmp), "%s", s);
        } else if (conv == 'f' || conv == 'g' || conv == 'e' || conv == 'F' || conv == 'G') {
            double dv = cm_objc_get_fp_arg(fi++);
            snprintf(tmp, sizeof(tmp), spec, dv);
        } else if (conv == 's') {
            const char *s = (ai < 3 && args[ai]) ? (const char *)args[ai++] : "(null)";
            snprintf(tmp, sizeof(tmp), spec, s);
        } else {
            cm_usize v = (ai < 3) ? args[ai++] : 0;
            snprintf(tmp, sizeof(tmp), spec, v);
        }
        cm_usize tl = strlen(tmp);
        if (pos + tl >= out_sz) tl = out_sz - 1 - pos;
        memcpy(out + pos, tmp, tl);
        pos += tl;
    }
    out[pos] = '\0';
}

static cm_id imp_nsstr_withFormat(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)self; (void)_cmd; (void)a3;
    char buf[1024];
    format_ns_string(buf, sizeof(buf), cm_objc_stringUTF8((cm_id)a0), a1, a2, 0);
    return make_nsstr(buf);
}

void cm_NSLog(cm_id fmt_nsstr, cm_usize a0, cm_usize a1, cm_usize a2) {
    char buf[1024];
    format_ns_string(buf, sizeof(buf), cm_objc_stringUTF8(fmt_nsstr), a0, a1, a2);
    fprintf(stderr, "[NSLog] %s\n", buf);
}

/* ==================== NSNumber ==================== */

typedef struct ns_number_data {
    int    is_float;
    cm_i64 ival;
    double dval;
} ns_number_data_t;

static cm_id make_nsnum_int(cm_i64 v) {
    cm_id o = cm_objc_allocInstance("NSNumber", sizeof(ns_number_data_t));
    ns_number_data_t *d = (ns_number_data_t *)cm_objc_instancePayload(o);
    if (d) { d->is_float = 0; d->ival = v; d->dval = (double)v; }
    return o;
}

static cm_id make_nsnum_dbl(double v) {
    cm_id o = cm_objc_allocInstance("NSNumber", sizeof(ns_number_data_t));
    ns_number_data_t *d = (ns_number_data_t *)cm_objc_instancePayload(o);
    if (d) { d->is_float = 1; d->dval = v; d->ival = (cm_i64)v; }
    return o;
}

static cm_id imp_nsnum_withInt(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)self; (void)_cmd; (void)a1; (void)a2; (void)a3;
    return make_nsnum_int((cm_i32)a0);
}
static cm_id imp_nsnum_withInteger(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)self; (void)_cmd; (void)a1; (void)a2; (void)a3;
    return make_nsnum_int((cm_isize)a0);
}
static cm_id imp_nsnum_withBool(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)self; (void)_cmd; (void)a1; (void)a2; (void)a3;
    return make_nsnum_int(a0 ? 1 : 0);
}
static cm_id imp_nsnum_withDouble(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)self; (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    return make_nsnum_dbl(cm_objc_get_fp_arg(0));
}
static cm_id imp_nsnum_intVal(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    ns_number_data_t *d = (ns_number_data_t *)cm_objc_instancePayload(self);
    return (cm_id)(cm_isize)(d ? d->ival : 0);
}
static cm_id imp_nsnum_boolVal(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    ns_number_data_t *d = (ns_number_data_t *)cm_objc_instancePayload(self);
    return (cm_id)(cm_usize)((d && (d->ival != 0 || d->dval != 0.0)) ? 1 : 0);
}
static cm_id imp_nsnum_dblVal(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    ns_number_data_t *d = (ns_number_data_t *)cm_objc_instancePayload(self);
    cm_objc_set_return_double(d ? d->dval : 0.0);
    return NULL;
}
static cm_id imp_nsnum_strVal(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    ns_number_data_t *d = (ns_number_data_t *)cm_objc_instancePayload(self);
    char buf[64];
    if (!d) snprintf(buf, sizeof(buf), "0");
    else if (d->is_float) snprintf(buf, sizeof(buf), "%.10g", d->dval);
    else snprintf(buf, sizeof(buf), "%lld", (long long)d->ival);
    return make_nsstr(buf);
}

/* ==================== NSArray / NSMutableArray ==================== */

typedef struct ns_array_data {
    cm_id   *items;
    cm_usize count;
    cm_usize cap;
} ns_array_data_t;

static void nsarr_append(ns_array_data_t *a, cm_id obj) {
    if (!a || !obj) return;
    if (a->count >= a->cap) {
        cm_usize nc = a->cap ? a->cap * 2 : 8;
        cm_id *ni = (cm_id *)realloc(a->items, nc * sizeof(cm_id));
        if (!ni) return;
        a->items = ni;
        a->cap = nc;
    }
    a->items[a->count++] = cm_objc_retain(obj);
}

static cm_id imp_nsarr_array(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    return cm_objc_allocInstance(cm_objc_className(self), sizeof(ns_array_data_t));
}
static cm_id imp_nsarr_withObj(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a1; (void)a2; (void)a3;
    cm_id arr = cm_objc_allocInstance(cm_objc_className(self), sizeof(ns_array_data_t));
    nsarr_append((ns_array_data_t *)cm_objc_instancePayload(arr), (cm_id)a0);
    return arr;
}
static cm_id imp_nsarr_count(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    ns_array_data_t *a = (ns_array_data_t *)cm_objc_instancePayload(self);
    return (cm_id)(a ? a->count : 0);
}
static cm_id imp_nsarr_objAt(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a1; (void)a2; (void)a3;
    ns_array_data_t *a = (ns_array_data_t *)cm_objc_instancePayload(self);
    return (a && a0 < a->count) ? a->items[a0] : NULL;
}
static cm_id imp_nsarr_addObj(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a1; (void)a2; (void)a3;
    nsarr_append((ns_array_data_t *)cm_objc_instancePayload(self), (cm_id)a0);
    return NULL;
}
static cm_id imp_nsarr_removeAll(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    ns_array_data_t *a = (ns_array_data_t *)cm_objc_instancePayload(self);
    if (a) a->count = 0;
    return NULL;
}
static cm_id imp_nsarr_removeAt(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a1; (void)a2; (void)a3;
    ns_array_data_t *a = (ns_array_data_t *)cm_objc_instancePayload(self);
    if (a && a0 < a->count) {
        for (cm_usize i = a0; i + 1 < a->count; ++i) a->items[i] = a->items[i + 1];
        a->count--;
    }
    return NULL;
}

typedef struct cm_fast_enum_state {
    cm_usize  state;
    cm_id    *itemsPtr;
    cm_usize *mutationsPtr;
    cm_usize  extra[5];
} cm_fast_enum_state_t;

static cm_usize g_enum_mutation_sentinel = 1;

static cm_id imp_nsarr_fastEnum(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a3;
    ns_array_data_t *a = (ns_array_data_t *)cm_objc_instancePayload(self);
    cm_fast_enum_state_t *st = (cm_fast_enum_state_t *)a0;
    cm_id *buf = (cm_id *)a1;
    cm_usize len = a2;
    if (!a || !st || !buf || len == 0 || st->state >= a->count) return NULL;
    cm_usize n = 0;
    while (n < len && st->state < a->count) {
        buf[n++] = a->items[st->state++];
    }
    st->itemsPtr = buf;
    st->mutationsPtr = &g_enum_mutation_sentinel;
    return (cm_id)n;
}
static cm_id imp_nsarr_contains(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a1; (void)a2; (void)a3;
    ns_array_data_t *a = (ns_array_data_t *)cm_objc_instancePayload(self);
    if (!a || !a0) return NULL;
    cm_SEL eq = cm_sel_registerName("isEqual:");
    for (cm_usize i = 0; i < a->count; ++i) {
        if (a->items[i] == (cm_id)a0) return (cm_id)1;
        if (a->items[i] && cm_objc_msgSend(a->items[i], eq, a0, 0, 0, 0)) return (cm_id)1;
    }
    return NULL;
}
static cm_id imp_nsarr_indexOf(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a1; (void)a2; (void)a3;
    ns_array_data_t *a = (ns_array_data_t *)cm_objc_instancePayload(self);
    if (a && a0) {
        cm_SEL eq = cm_sel_registerName("isEqual:");
        for (cm_usize i = 0; i < a->count; ++i) {
            if (a->items[i] == (cm_id)a0) return (cm_id)i;
            if (a->items[i] && cm_objc_msgSend(a->items[i], eq, a0, 0, 0, 0)) return (cm_id)i;
        }
    }
    return (cm_id)((~(cm_usize)0) >> 1); /* NSNotFound = NSIntegerMax */
}
static cm_id imp_nsarr_first(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    ns_array_data_t *a = (ns_array_data_t *)cm_objc_instancePayload(self);
    return (a && a->count > 0) ? a->items[0] : NULL;
}
static cm_id imp_nsarr_last(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    ns_array_data_t *a = (ns_array_data_t *)cm_objc_instancePayload(self);
    return (a && a->count > 0) ? a->items[a->count - 1] : NULL;
}
static cm_id imp_nsarr_setAtSub(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a2; (void)a3;
    ns_array_data_t *a = (ns_array_data_t *)cm_objc_instancePayload(self);
    if (!a || !a0) return NULL;
    if (a1 < a->count) { a->items[a1] = cm_objc_retain((cm_id)a0); }
    else if (a1 == a->count) { nsarr_append(a, (cm_id)a0); }
    return NULL;
}
static cm_id imp_nsarr_insertAt(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a2; (void)a3;
    ns_array_data_t *a = (ns_array_data_t *)cm_objc_instancePayload(self);
    if (!a || !a0) return NULL;
    if (a1 >= a->count) { nsarr_append(a, (cm_id)a0); return NULL; }
    nsarr_append(a, a->items[a->count - 1]);
    for (cm_usize i = a->count - 1; i > a1; --i) a->items[i] = a->items[i - 1];
    a->items[a1] = cm_objc_retain((cm_id)a0);
    return NULL;
}
static cm_id imp_nsarr_removeObj(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a1; (void)a2; (void)a3;
    ns_array_data_t *a = (ns_array_data_t *)cm_objc_instancePayload(self);
    if (!a || !a0) return NULL;
    cm_usize w = 0;
    for (cm_usize i = 0; i < a->count; ++i) {
        if (a->items[i] != (cm_id)a0) a->items[w++] = a->items[i];
    }
    a->count = w;
    return NULL;
}
static cm_id imp_nsarr_withArray(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a1; (void)a2; (void)a3;
    cm_id arr = cm_objc_allocInstance(cm_objc_className(self), sizeof(ns_array_data_t));
    ns_array_data_t *dst = (ns_array_data_t *)cm_objc_instancePayload(arr);
    ns_array_data_t *src = (ns_array_data_t *)cm_objc_instancePayload((cm_id)a0);
    if (dst && src) {
        for (cm_usize i = 0; i < src->count; ++i) nsarr_append(dst, src->items[i]);
    }
    return arr;
}
static cm_id imp_nsarr_sortedFunc(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a2; (void)a3;
    cm_id arr = imp_nsarr_withArray(cm_objc_getClass("NSMutableArray"), NULL, (cm_usize)self, 0, 0, 0);
    ns_array_data_t *a = (ns_array_data_t *)cm_objc_instancePayload(arr);
    void *cmp_fn = (void *)a0;
    if (!a || !cmp_fn || a->count < 2) return arr;
    /* Simple insertion sort invoking guest SysV comparator: NSComparisonResult cmp(id a, id b, void *ctx) */
    for (cm_usize i = 1; i < a->count; ++i) {
        cm_id key = a->items[i];
        cm_isize j = (cm_isize)i - 1;
        while (j >= 0) {
            cm_isize r = (cm_isize)(cm_usize)comac_call_sysv_imp(cmp_fn, a->items[j], (const char *)key, a1, 0);
            if (r > 0) {
                a->items[j + 1] = a->items[j];
                j--;
            } else {
                break;
            }
        }
        a->items[j + 1] = key;
    }
    return arr;
}
static cm_id imp_nsarr_copy(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    return imp_nsarr_withArray(cm_objc_getClass("NSArray"), NULL, (cm_usize)self, 0, 0, 0);
}
static cm_id imp_nsarr_mutCopy(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    return imp_nsarr_withArray(cm_objc_getClass("NSMutableArray"), NULL, (cm_usize)self, 0, 0, 0);
}
static cm_id imp_nsset_initWithArray(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a1; (void)a2; (void)a3;
    ns_array_data_t *dst = (ns_array_data_t *)cm_objc_instancePayload(self);
    ns_array_data_t *src = (ns_array_data_t *)cm_objc_instancePayload((cm_id)a0);
    if (dst && src) {
        for (cm_usize i = 0; i < src->count; ++i) {
            int dup = 0;
            for (cm_usize k = 0; k < dst->count; ++k) {
                if (dst->items[k] == src->items[i]) { dup = 1; break; }
            }
            if (!dup) nsarr_append(dst, src->items[i]);
        }
    }
    return self;
}
static cm_id imp_nsset_allObjects(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    return imp_nsarr_withArray(cm_objc_getClass("NSArray"), NULL, (cm_usize)self, 0, 0, 0);
}
static cm_id imp_nsarr_sortSel(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a1; (void)a2; (void)a3;
    ns_array_data_t *a = (ns_array_data_t *)cm_objc_instancePayload(self);
    cm_SEL cmp_sel = (cm_SEL)a0;
    if (!a || !cmp_sel || a->count < 2) return NULL;
    for (cm_usize i = 1; i < a->count; ++i) {
        cm_id key = a->items[i];
        cm_isize j = (cm_isize)i - 1;
        while (j >= 0) {
            cm_isize r = (cm_isize)(cm_usize)cm_objc_msgSend(a->items[j], cmp_sel, (cm_usize)key, 0, 0, 0);
            if (r > 0) {
                a->items[j + 1] = a->items[j];
                j--;
            } else {
                break;
            }
        }
        a->items[j + 1] = key;
    }
    return NULL;
}
static cm_id imp_nsarr_enumBlock(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a1; (void)a2; (void)a3;
    ns_array_data_t *a = (ns_array_data_t *)cm_objc_instancePayload(self);
    struct { void *isa; int flags; int res; void *invoke; } *blk = (void *)a0;
    if (!a || !blk || !blk->invoke) return NULL;
    cm_u8 stop = 0;
    for (cm_usize i = 0; i < a->count && !stop; ++i) {
        comac_call_sysv_imp(blk->invoke, blk, (const char *)a->items[i], i, (cm_usize)&stop);
    }
    return NULL;
}
static cm_id imp_nsdata_empty(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)self; (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    return cm_objc_msgSend(cm_objc_getClass("NSData"), cm_sel_registerName("dataWithBytes:length:"),
                           (cm_usize)"", 0, 0, 0);
}

typedef struct ns_enum_data {
    cm_id    arr;
    cm_usize idx;
} ns_enum_data_t;

static cm_id make_ns_enumerator(cm_id arr) {
    cm_id e = cm_objc_allocInstance("NSEnumerator", sizeof(ns_enum_data_t));
    ns_enum_data_t *ed = (ns_enum_data_t *)cm_objc_instancePayload(e);
    if (ed) { ed->arr = cm_objc_retain(arr); ed->idx = 0; }
    return e;
}
static cm_id imp_nsenum_next(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    ns_enum_data_t *ed = (ns_enum_data_t *)cm_objc_instancePayload(self);
    if (!ed || !ed->arr) return NULL;
    ns_array_data_t *a = (ns_array_data_t *)cm_objc_instancePayload(ed->arr);
    if (!a || ed->idx >= a->count) return NULL;
    return a->items[ed->idx++];
}
static cm_id imp_nsenum_all(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    ns_enum_data_t *ed = (ns_enum_data_t *)cm_objc_instancePayload(self);
    return (ed && ed->arr) ? ed->arr : cm_objc_allocInstance("NSArray", sizeof(ns_array_data_t));
}
static cm_id imp_nsarr_objEnum(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    return make_ns_enumerator(self);
}

/* ==================== NSDictionary / NSMutableDictionary ==================== */

typedef struct ns_dict_pair { cm_id key; cm_id val; } ns_dict_pair_t;
typedef struct ns_dict_data {
    ns_dict_pair_t *pairs;
    cm_usize        count;
    cm_usize        cap;
} ns_dict_data_t;

static int nskey_eq(cm_id a, cm_id b) {
    if (a == b) return 1;
    if (!a || !b) return 0;
    if (cm_objc_isKindOfClassName(a, "NSNumber") && cm_objc_isKindOfClassName(b, "NSNumber")) {
        const ns_number_data_t *na = (const ns_number_data_t *)cm_objc_instancePayload(a);
        const ns_number_data_t *nb = (const ns_number_data_t *)cm_objc_instancePayload(b);
        if (na && nb) return (na->ival == nb->ival && na->dval == nb->dval) ? 1 : 0;
    }
    if (cm_objc_isKindOfClassName(a, "NSString") && cm_objc_isKindOfClassName(b, "NSString")) {
        return strcmp(cm_objc_stringUTF8(a), cm_objc_stringUTF8(b)) == 0;
    }
    /* Support CFConstantString literal keys whose isa is external */
    const char *sa = cm_objc_stringUTF8(a);
    const char *sb = cm_objc_stringUTF8(b);
    if (sa && sb && (sa[0] != '\0' || sb[0] != '\0')) {
        return strcmp(sa, sb) == 0;
    }
    return 0;
}

static cm_id imp_nsdict_new(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    return cm_objc_allocInstance(cm_objc_className(self), sizeof(ns_dict_data_t));
}
static cm_id imp_nsdict_count(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    ns_dict_data_t *d = (ns_dict_data_t *)cm_objc_instancePayload(self);
    return (cm_id)(d ? d->count : 0);
}
static cm_id imp_nsdict_objForKey(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a1; (void)a2; (void)a3;
    ns_dict_data_t *d = (ns_dict_data_t *)cm_objc_instancePayload(self);
    if (!d) return NULL;
    for (cm_usize i = 0; i < d->count; ++i) {
        if (nskey_eq(d->pairs[i].key, (cm_id)a0)) return d->pairs[i].val;
    }
    return NULL;
}
static cm_id imp_nsdict_setObj(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a2; (void)a3;
    ns_dict_data_t *d = (ns_dict_data_t *)cm_objc_instancePayload(self);
    if (!d || !a1) return NULL;
    for (cm_usize i = 0; i < d->count; ++i) {
        if (nskey_eq(d->pairs[i].key, (cm_id)a1)) {
            d->pairs[i].val = (cm_id)a0;
            return NULL;
        }
    }
    if (d->count >= d->cap) {
        cm_usize nc = d->cap ? d->cap * 2 : 8;
        ns_dict_pair_t *np = (ns_dict_pair_t *)realloc(d->pairs, nc * sizeof(ns_dict_pair_t));
        if (!np) return NULL;
        d->pairs = np;
        d->cap = nc;
    }
    d->pairs[d->count].key = cm_objc_retain((cm_id)a1);
    d->pairs[d->count].val = cm_objc_retain((cm_id)a0);
    d->count++;
    return NULL;
}
static cm_id imp_nsdict_removeKey(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a1; (void)a2; (void)a3;
    ns_dict_data_t *d = (ns_dict_data_t *)cm_objc_instancePayload(self);
    if (!d) return NULL;
    for (cm_usize i = 0; i < d->count; ++i) {
        if (nskey_eq(d->pairs[i].key, (cm_id)a0)) {
            for (cm_usize j = i; j + 1 < d->count; ++j) d->pairs[j] = d->pairs[j + 1];
            d->count--;
            return NULL;
        }
    }
    return NULL;
}
static cm_id imp_nsdict_allKeys(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    ns_dict_data_t *d = (ns_dict_data_t *)cm_objc_instancePayload(self);
    cm_id arr = cm_objc_msgSend(cm_objc_getClass("NSMutableArray"), cm_sel_registerName("array"), 0, 0, 0, 0);
    if (d && arr) {
        for (cm_usize i = 0; i < d->count; ++i) {
            cm_objc_msgSend(arr, cm_sel_registerName("addObject:"), (cm_usize)d->pairs[i].key, 0, 0, 0);
        }
    }
    return arr;
}
static cm_id imp_nsdict_allValues(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    ns_dict_data_t *d = (ns_dict_data_t *)cm_objc_instancePayload(self);
    cm_id arr = cm_objc_msgSend(cm_objc_getClass("NSMutableArray"), cm_sel_registerName("array"), 0, 0, 0, 0);
    if (d && arr) {
        for (cm_usize i = 0; i < d->count; ++i) {
            cm_objc_msgSend(arr, cm_sel_registerName("addObject:"), (cm_usize)d->pairs[i].val, 0, 0, 0);
        }
    }
    return arr;
}
static cm_id imp_nsdict_fastEnum(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a3;
    ns_dict_data_t *d = (ns_dict_data_t *)cm_objc_instancePayload(self);
    cm_fast_enum_state_t *st = (cm_fast_enum_state_t *)a0;
    cm_id *buf = (cm_id *)a1;
    cm_usize len = a2;
    if (!d || !st || !buf || len == 0 || st->state >= d->count) return NULL;
    cm_usize n = 0;
    while (n < len && st->state < d->count) {
        buf[n++] = d->pairs[st->state++].key;
    }
    st->itemsPtr = buf;
    st->mutationsPtr = &g_enum_mutation_sentinel;
    return (cm_id)n;
}
static cm_id imp_nsdict_keyEnum(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    return make_ns_enumerator(imp_nsdict_allKeys(self, _cmd, a0, a1, a2, a3));
}
static cm_id imp_nsdict_objEnum(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    return make_ns_enumerator(imp_nsdict_allValues(self, _cmd, a0, a1, a2, a3));
}
static cm_id imp_nsdict_initObjsForKeysCnt(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a3;
    const cm_id *objs = (const cm_id *)a0;
    const cm_id *keys = (const cm_id *)a1;
    cm_usize cnt = a2;
    if (objs && keys && cnt > 0 && cnt < 4096) {
        for (cm_usize i = 0; i < cnt; ++i) {
            if (keys[i] && objs[i]) {
                imp_nsdict_setObj(self, NULL, (cm_usize)objs[i], (cm_usize)keys[i], 0, 0);
            }
        }
    }
    return self;
}
static cm_id imp_nsdict_withObjsForKeysCnt(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    cm_id d = cm_objc_allocInstance(cm_objc_className(self), sizeof(ns_dict_data_t));
    return imp_nsdict_initObjsForKeysCnt(d, _cmd, a0, a1, a2, a3);
}
static cm_id imp_nsarr_initObjsCnt(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a2; (void)a3;
    ns_array_data_t *a = (ns_array_data_t *)cm_objc_instancePayload(self);
    const cm_id *objs = (const cm_id *)a0;
    cm_usize cnt = a1;
    if (a && objs && cnt > 0 && cnt < 4096) {
        for (cm_usize i = 0; i < cnt; ++i) {
            if (objs[i]) nsarr_append(a, objs[i]);
        }
    }
    return self;
}
static cm_id imp_nsarr_withObjsCnt(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    cm_id arr = cm_objc_allocInstance(cm_objc_className(self), sizeof(ns_array_data_t));
    return imp_nsarr_initObjsCnt(arr, _cmd, a0, a1, a2, a3);
}
static cm_id imp_nsval_withNonretained(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)self; (void)_cmd; (void)a1; (void)a2; (void)a3;
    return make_nsnum_int((cm_i64)(cm_usize)a0);
}
static cm_id imp_nsval_nonretained(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    ns_number_data_t *d = (ns_number_data_t *)cm_objc_instancePayload(self);
    return d ? (cm_id)(cm_usize)d->ival : NULL;
}
static cm_id imp_nsset_addObj(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a1; (void)a2; (void)a3;
    ns_array_data_t *a = (ns_array_data_t *)cm_objc_instancePayload(self);
    if (!a || !a0) return NULL;
    for (cm_usize i = 0; i < a->count; ++i) {
        if (a->items[i] == (cm_id)a0) return NULL;
    }
    nsarr_append(a, (cm_id)a0);
    return NULL;
}
static cm_id imp_nsset_makePerform(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a1; (void)a2; (void)a3;
    ns_array_data_t *a = (ns_array_data_t *)cm_objc_instancePayload(self);
    cm_SEL sel = (cm_SEL)a0;
    if (a && sel) {
        for (cm_usize i = 0; i < a->count; ++i) {
            if (a->items[i]) cm_objc_msgSend(a->items[i], sel, 0, 0, 0, 0);
        }
    }
    return NULL;
}
static cm_id imp_ud_doubleForKey(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)self; (void)_cmd; (void)a1; (void)a2; (void)a3;
    cm_id v = cm_objc_msgSend(self, cm_sel_registerName("objectForKey:"), a0, 0, 0, 0);
    double dv = 0.0;
    if (v && cm_objc_isKindOfClassName(v, "NSNumber")) {
        ns_number_data_t *nd = (ns_number_data_t *)cm_objc_instancePayload(v);
        if (nd) dv = nd->dval;
    }
    cm_objc_set_return_double(dv);
    return NULL;
}
static cm_id imp_nsnum_initInt(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a1; (void)a2; (void)a3;
    ns_number_data_t *d = (ns_number_data_t *)cm_objc_instancePayload(self);
    if (d) { d->is_float = 0; d->ival = (cm_i64)(cm_isize)a0; d->dval = (double)d->ival; }
    return self;
}
static cm_id imp_nsnum_initDbl(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    ns_number_data_t *d = (ns_number_data_t *)cm_objc_instancePayload(self);
    double v = cm_objc_get_fp_arg(0);
    if (d) { d->is_float = 1; d->dval = v; d->ival = (cm_i64)v; }
    return self;
}
static cm_id imp_nsdict_withDict(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a1; (void)a2; (void)a3;
    cm_id nd = cm_objc_allocInstance(cm_objc_className(self), sizeof(ns_dict_data_t));
    ns_dict_data_t *src = (ns_dict_data_t *)cm_objc_instancePayload((cm_id)a0);
    if (nd && src) {
        for (cm_usize i = 0; i < src->count; ++i) {
            imp_nsdict_setObj(nd, NULL, (cm_usize)src->pairs[i].val, (cm_usize)src->pairs[i].key, 0, 0);
        }
    }
    return nd;
}
static cm_id imp_nsdict_copy(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    return imp_nsdict_withDict(cm_objc_getClass("NSDictionary"), NULL, (cm_usize)self, 0, 0, 0);
}
static cm_id imp_nsdict_mutCopy(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    return imp_nsdict_withDict(cm_objc_getClass("NSMutableDictionary"), NULL, (cm_usize)self, 0, 0, 0);
}

/* ==================== NSData / NSDate ==================== */

typedef struct ns_data_payload {
    cm_u8   *bytes;
    cm_usize len;
} ns_data_payload_t;

static cm_id imp_nsdata_withBytes(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a2; (void)a3;
    cm_id o = cm_objc_allocInstance(cm_objc_className(self), sizeof(ns_data_payload_t));
    ns_data_payload_t *d = (ns_data_payload_t *)cm_objc_instancePayload(o);
    if (d && a1 > 0) {
        d->bytes = (cm_u8 *)malloc(a1);
        if (d->bytes) {
            if (a0) memcpy(d->bytes, (const void *)a0, a1);
            else memset(d->bytes, 0, a1);
            d->len = a1;
        }
    }
    return o;
}
static cm_id imp_nsdata_bytes(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    ns_data_payload_t *d = (ns_data_payload_t *)cm_objc_instancePayload(self);
    return d ? (cm_id)d->bytes : NULL;
}
static cm_id imp_nsdata_length(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    ns_data_payload_t *d = (ns_data_payload_t *)cm_objc_instancePayload(self);
    return (cm_id)(d ? d->len : 0);
}
static cm_id imp_nsdata_initBytes(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a2; (void)a3;
    ns_data_payload_t *d = (ns_data_payload_t *)cm_objc_instancePayload(self);
    if (!d) return imp_nsdata_withBytes(cm_objc_getClass("NSData"), NULL, a0, a1, 0, 0);
    if (d->bytes) { free(d->bytes); d->bytes = NULL; d->len = 0; }
    if (a1 > 0) {
        d->bytes = (cm_u8 *)malloc(a1);
        if (d->bytes) {
            if (a0) memcpy(d->bytes, (const void *)a0, a1);
            else memset(d->bytes, 0, a1);
            d->len = a1;
        }
    }
    return self;
}
static cm_id imp_nsdata_initBytesNoCopy(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a2; (void)a3;
    return imp_nsdata_initBytes(self, NULL, a0, a1, 0, 0);
}
static cm_id imp_nsdata_copy(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    ns_data_payload_t *d = (ns_data_payload_t *)cm_objc_instancePayload(self);
    if (!d) return cm_objc_retain(self);
    return imp_nsdata_withBytes(cm_objc_getClass("NSData"), NULL, (cm_usize)d->bytes, d->len, 0, 0);
}
static cm_id imp_nsdata_subdata(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a2; (void)a3;
    ns_data_payload_t *d = (ns_data_payload_t *)cm_objc_instancePayload(self);
    cm_usize loc = a0, len = a1;
    if (!d || !d->bytes || loc >= d->len || len == 0) {
        return imp_nsdata_withBytes(cm_objc_getClass("NSData"), NULL, (cm_usize)"", 0, 0, 0);
    }
    if (loc + len > d->len) len = d->len - loc;
    return imp_nsdata_withBytes(cm_objc_getClass("NSData"), NULL, (cm_usize)(d->bytes + loc), len, 0, 0);
}
static cm_id imp_nsdata_getBytesRange(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a3;
    ns_data_payload_t *d = (ns_data_payload_t *)cm_objc_instancePayload(self);
    void *dst = (void *)a0;
    cm_usize loc = a1, len = a2;
    if (!d || !d->bytes || !dst || loc >= d->len || len == 0) return NULL;
    if (loc + len > d->len) len = d->len - loc;
    memcpy(dst, d->bytes + loc, len);
    return NULL;
}

typedef struct ns_date_payload { double unix_sec; } ns_date_payload_t;
static cm_id imp_nsdate_date(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)self; (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    cm_id o = cm_objc_allocInstance("NSDate", sizeof(ns_date_payload_t));
    ns_date_payload_t *d = (ns_date_payload_t *)cm_objc_instancePayload(o);
    if (d) d->unix_sec = cm_CFAbsoluteTimeGetCurrent() + 978307200.0;
    return o;
}
static cm_id imp_nsdate_since1970(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    ns_date_payload_t *d = (ns_date_payload_t *)cm_objc_instancePayload(self);
    cm_objc_set_return_double(d ? d->unix_sec : 0.0);
    return NULL;
}
static cm_id imp_nsdate_sinceRef(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    ns_date_payload_t *d = (ns_date_payload_t *)cm_objc_instancePayload(self);
    cm_objc_set_return_double(d ? (d->unix_sec - 978307200.0) : 0.0);
    return NULL;
}
static cm_id imp_nsdate_sinceNow(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    ns_date_payload_t *d = (ns_date_payload_t *)cm_objc_instancePayload(self);
    double now = cm_CFAbsoluteTimeGetCurrent() + 978307200.0;
    cm_objc_set_return_double(d ? (d->unix_sec - now) : 0.0);
    return NULL;
}
static cm_id imp_nsdate_sinceDate(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a1; (void)a2; (void)a3;
    ns_date_payload_t *d  = (ns_date_payload_t *)cm_objc_instancePayload(self);
    ns_date_payload_t *od = a0 ? (ns_date_payload_t *)cm_objc_instancePayload((cm_id)a0) : NULL;
    cm_objc_set_return_double((d && od) ? (d->unix_sec - od->unix_sec) : 0.0);
    return NULL;
}

/* ==================== NSUserDefaults ==================== */

static cm_id g_std_defaults = NULL;
static cm_id g_std_defaults_dict = NULL;

static cm_id imp_ud_standard(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)self; (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    if (!g_std_defaults) {
        g_std_defaults = cm_objc_allocInstance("NSUserDefaults", 16);
        g_std_defaults_dict = cm_objc_msgSend(cm_objc_getClass("NSMutableDictionary"),
                                              cm_sel_registerName("dictionary"), 0, 0, 0, 0);
    }
    return g_std_defaults;
}
static cm_id imp_ud_objForKey(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)self; (void)_cmd; (void)a1; (void)a2; (void)a3;
    return cm_objc_msgSend(g_std_defaults_dict, cm_sel_registerName("objectForKey:"), a0, 0, 0, 0);
}
static cm_id imp_ud_setObj(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)self; (void)_cmd; (void)a2; (void)a3;
    return cm_objc_msgSend(g_std_defaults_dict, cm_sel_registerName("setObject:forKey:"), a0, a1, 0, 0);
}
static cm_id imp_ud_setInt(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)self; (void)_cmd; (void)a2; (void)a3;
    cm_id num = make_nsnum_int((cm_isize)a0);
    return cm_objc_msgSend(g_std_defaults_dict, cm_sel_registerName("setObject:forKey:"), (cm_usize)num, a1, 0, 0);
}
static cm_id imp_ud_intForKey(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)self; (void)_cmd; (void)a1; (void)a2; (void)a3;
    cm_id v = cm_objc_msgSend(g_std_defaults_dict, cm_sel_registerName("objectForKey:"), a0, 0, 0, 0);
    return v ? cm_objc_msgSend(v, cm_sel_registerName("integerValue"), 0, 0, 0, 0) : (cm_id)0;
}
static cm_id imp_ud_boolForKey(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)self; (void)_cmd; (void)a1; (void)a2; (void)a3;
    cm_id v = cm_objc_msgSend(g_std_defaults_dict, cm_sel_registerName("objectForKey:"), a0, 0, 0, 0);
    return v ? cm_objc_msgSend(v, cm_sel_registerName("boolValue"), 0, 0, 0, 0) : (cm_id)0;
}
static cm_id imp_ud_initSuite(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    if (!g_std_defaults_dict) {
        g_std_defaults_dict = cm_objc_msgSend(cm_objc_getClass("NSMutableDictionary"),
                                              cm_sel_registerName("dictionary"), 0, 0, 0, 0);
    }
    return self ? self : imp_ud_standard(NULL, NULL, 0, 0, 0, 0);
}
static cm_id imp_ud_removeObj(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)self; (void)_cmd; (void)a1; (void)a2; (void)a3;
    if (g_std_defaults_dict) {
        cm_objc_msgSend(g_std_defaults_dict, cm_sel_registerName("removeObjectForKey:"), a0, 0, 0, 0);
    }
    return NULL;
}
static cm_id imp_ud_sync(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)self; (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    return (cm_id)1;
}

/* ==================== NSNotification & NSNotificationCenter ==================== */

typedef struct ns_notif_data {
    cm_id name;
    cm_id object;
    cm_id user_info;
} ns_notif_data_t;

static cm_id make_nsnotif(cm_id name, cm_id object, cm_id user_info) {
    cm_id o = cm_objc_allocInstance("NSNotification", sizeof(ns_notif_data_t));
    ns_notif_data_t *d = (ns_notif_data_t *)cm_objc_instancePayload(o);
    if (d) {
        d->name = name ? cm_objc_retain(name) : make_nsstr("");
        d->object = object;
        d->user_info = user_info;
    }
    return o;
}
static cm_id imp_notif_create(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)self; (void)_cmd; (void)a3;
    return make_nsnotif((cm_id)a0, (cm_id)a1, (cm_id)a2);
}
static cm_id imp_notif_name(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    ns_notif_data_t *d = (ns_notif_data_t *)cm_objc_instancePayload(self);
    return d ? d->name : make_nsstr("");
}
static cm_id imp_notif_obj(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    ns_notif_data_t *d = (ns_notif_data_t *)cm_objc_instancePayload(self);
    return d ? d->object : NULL;
}
static cm_id imp_notif_info(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    ns_notif_data_t *d = (ns_notif_data_t *)cm_objc_instancePayload(self);
    return d ? d->user_info : NULL;
}

typedef struct notif_observer {
    cm_id  observer;
    cm_SEL sel;
    cm_id  filter_obj;
    char   name[96];
} notif_observer_t;

static cm_id            g_notif_center = NULL;
static notif_observer_t g_observers[256];
static cm_u32           g_observer_count = 0;

static cm_id imp_nc_default(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)self; (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    if (!g_notif_center) g_notif_center = cm_objc_allocInstance("NSNotificationCenter", 16);
    return g_notif_center;
}
static cm_id imp_nc_add(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)self; (void)_cmd;
    if (g_observer_count >= 256 || !a0 || !a1) return NULL;
    g_observers[g_observer_count].observer = (cm_id)a0;
    g_observers[g_observer_count].sel = (cm_SEL)a1;
    g_observers[g_observer_count].filter_obj = (cm_id)a3;
    snprintf(g_observers[g_observer_count].name, sizeof(g_observers[g_observer_count].name),
             "%s", a2 ? cm_objc_stringUTF8((cm_id)a2) : "");
    g_observer_count++;
    return NULL;
}
static cm_id imp_nc_post(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)self; (void)_cmd; (void)a3;
    const char *name = a0 ? cm_objc_stringUTF8((cm_id)a0) : "";
    cm_id sender = (cm_id)a1;
    cm_id note = make_nsnotif((cm_id)a0, sender, (cm_id)a2);
    /* Snapshot matching targets first in case observers mutate registration during dispatch */
    cm_id  targets[64];
    cm_SEL sels[64];
    cm_u32 n_hit = 0;
    for (cm_u32 i = 0; i < g_observer_count && n_hit < 64u; ++i) {
        int name_ok = (g_observers[i].name[0] == '\0' || strcmp(g_observers[i].name, name) == 0);
        int obj_ok  = (g_observers[i].filter_obj == NULL || g_observers[i].filter_obj == sender);
        if (name_ok && obj_ok) {
            targets[n_hit] = g_observers[i].observer;
            sels[n_hit] = g_observers[i].sel;
            n_hit++;
        }
    }
    for (cm_u32 i = 0; i < n_hit; ++i) {
        cm_objc_msgSend(targets[i], sels[i], (cm_usize)note, 0, 0, 0);
    }
    return NULL;
}
static cm_id imp_nc_remove(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)self; (void)_cmd; (void)a3;
    const char *name = a1 ? cm_objc_stringUTF8((cm_id)a1) : NULL;
    cm_id obj = (cm_id)a2;
    for (cm_u32 i = 0; i < g_observer_count; ) {
        int match = (g_observers[i].observer == (cm_id)a0);
        if (match && name && name[0] && strcmp(g_observers[i].name, name) != 0) match = 0;
        if (match && obj && g_observers[i].filter_obj != obj) match = 0;
        if (match) {
            for (cm_u32 j = i; j + 1 < g_observer_count; ++j) g_observers[j] = g_observers[j + 1];
            g_observer_count--;
        } else {
            i++;
        }
    }
    return NULL;
}

/* ==================== NSTimer ==================== */

typedef struct ns_timer_data {
    double next_fire;
    double interval;
    cm_id  target;
    cm_SEL sel;
    cm_id  user_info;
    int    repeats;
    int    valid;
} ns_timer_data_t;

static cm_id  g_ns_timers[32];
static cm_u32 g_ns_timer_count = 0;

void foundation_tick_timers(void) {
    double now = cm_CFAbsoluteTimeGetCurrent();
    for (cm_u32 i = 0; i < g_ns_timer_count; ++i) {
        ns_timer_data_t *td = (ns_timer_data_t *)cm_objc_instancePayload(g_ns_timers[i]);
        if (td && td->valid && now >= td->next_fire) {
            if (td->target && td->sel) {
                cm_objc_msgSend(td->target, td->sel, (cm_usize)g_ns_timers[i], 0, 0, 0);
            }
            if (td->repeats && td->interval > 0.0) td->next_fire = now + td->interval;
            else td->valid = 0;
        }
    }
}

static cm_id imp_nstimer_sched(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)self; (void)_cmd; (void)a3;
    /* scheduledTimerWithTimeInterval:(double in XMM0) target:(a0) selector:(a1) userInfo:(a2) repeats:(stack/a3) */
    double interval = cm_objc_get_fp_arg(0);
    cm_id t = cm_objc_allocInstance("NSTimer", sizeof(ns_timer_data_t));
    ns_timer_data_t *td = (ns_timer_data_t *)cm_objc_instancePayload(t);
    if (td) {
        td->interval = interval > 0.0 ? interval : 0.01;
        td->next_fire = cm_CFAbsoluteTimeGetCurrent() + td->interval;
        td->target = (cm_id)a0;
        td->sel = (cm_SEL)a1;
        td->user_info = (cm_id)a2;
        td->repeats = 1;
        td->valid = 1;
    }
    if (g_ns_timer_count < 32) g_ns_timers[g_ns_timer_count++] = t;
    return t;
}

static cm_id imp_nstimer_invalidate(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    ns_timer_data_t *td = (ns_timer_data_t *)cm_objc_instancePayload(self);
    if (td) td->valid = 0;
    return NULL;
}

static cm_id imp_nstimer_isValid(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    ns_timer_data_t *td = (ns_timer_data_t *)cm_objc_instancePayload(self);
    return (cm_id)(cm_usize)((td && td->valid) ? 1 : 0);
}

/* ==================== NSBundle / NSFileManager / NSAutoreleasePool ==================== */

typedef struct ns_bundle_data {
    char  bundle_path[512];
    char  exec_path[512];
    cm_id info_dict;
    int   loaded;
} ns_bundle_data_t;

static cm_id g_main_bundle = NULL;
static cm_id g_file_mgr = NULL;

static void bundle_norm_slashes(char *s) {
    for (; *s; ++s) { if (*s == '\\') *s = '/'; }
}

static int bundle_file_exists(const char *path) {
    FILE *fp = fopen(path, "rb");
    if (fp) { fclose(fp); return 1; }
    return 0;
}

static void bundle_load_info_plist(ns_bundle_data_t *bd) {
    if (!bd || bd->info_dict) return;
    char p[768];
    snprintf(p, sizeof(p), "%s/Contents/Info.plist", bd->bundle_path);
    bd->info_dict = cm_plist_parse_file(p);
    if (!bd->info_dict) {
        snprintf(p, sizeof(p), "%s/Resources/Info.plist", bd->bundle_path);
        bd->info_dict = cm_plist_parse_file(p);
    }
    if (!bd->info_dict) {
        snprintf(p, sizeof(p), "%s/Info.plist", bd->bundle_path);
        bd->info_dict = cm_plist_parse_file(p);
    }
    if (!bd->info_dict) {
        bd->info_dict = cm_objc_msgSend(cm_objc_getClass("NSMutableDictionary"),
                                        cm_sel_registerName("dictionary"), 0, 0, 0, 0);
    }
}

static cm_id bundle_create_for_path(const char *bpath, const char *epath) {
    cm_id b = cm_objc_allocInstance("NSBundle", sizeof(ns_bundle_data_t));
    ns_bundle_data_t *bd = (ns_bundle_data_t *)cm_objc_instancePayload(b);
    if (!bd) return b;
    if (bpath && bpath[0]) {
        snprintf(bd->bundle_path, sizeof(bd->bundle_path), "%s", bpath);
        bundle_norm_slashes(bd->bundle_path);
    } else {
        darwin_getcwd(bd->bundle_path, sizeof(bd->bundle_path));
    }
    if (epath && epath[0]) {
        snprintf(bd->exec_path, sizeof(bd->exec_path), "%s", epath);
        bundle_norm_slashes(bd->exec_path);
    }
    bd->loaded = 1;
    bundle_load_info_plist(bd);
    return b;
}

static cm_id imp_bundle_main(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)self; (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    if (!g_main_bundle) {
        char bpath[512] = "";
        char epath[512] = "";
        if (g_coxnu && g_coxnu->active_image && g_coxnu->active_image->exec_path[0]) {
            snprintf(epath, sizeof(epath), "%s", g_coxnu->active_image->exec_path);
            bundle_norm_slashes(epath);
            snprintf(bpath, sizeof(bpath), "%s", epath);
            char *cm = strstr(bpath, "/Contents/MacOS/");
            if (cm) {
                *cm = '\0';
            } else {
                char *sl = strrchr(bpath, '/');
                if (sl) *sl = '\0';
            }
        }
        g_main_bundle = bundle_create_for_path(bpath, epath);
    }
    return g_main_bundle;
}

static ns_bundle_data_t *bundle_payload_or_main(cm_id self) {
    ns_bundle_data_t *bd = (ns_bundle_data_t *)cm_objc_instancePayload(self);
    if (!bd) {
        cm_id mb = imp_bundle_main(NULL, NULL, 0, 0, 0, 0);
        bd = (ns_bundle_data_t *)cm_objc_instancePayload(mb);
    }
    if (bd && !bd->info_dict) bundle_load_info_plist(bd);
    return bd;
}

static cm_id imp_bundle_withPath(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)self; (void)_cmd; (void)a1; (void)a2; (void)a3;
    const char *p = cm_objc_stringUTF8((cm_id)a0);
    if (!p || !p[0]) return imp_bundle_main(self, _cmd, 0, 0, 0, 0);
    return bundle_create_for_path(p, NULL);
}
static cm_id imp_bundle_withURL(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)self; (void)_cmd; (void)a1; (void)a2; (void)a3;
    cm_id pstr = cm_objc_msgSend((cm_id)a0, cm_sel_registerName("path"), 0, 0, 0, 0);
    return imp_bundle_withPath(self, _cmd, (cm_usize)pstr, 0, 0, 0);
}
static cm_id imp_bundle_forClass(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)a1; (void)a2; (void)a3;
    const char *img_path = cm_objc_classImagePath((cm_id)a0);
    if (img_path && img_path[0]) {
        char bpath[512];
        snprintf(bpath, sizeof(bpath), "%s", img_path);
        bundle_norm_slashes(bpath);
        char *cm = strstr(bpath, "/Contents/MacOS/");
        if (cm) {
            *cm = '\0';
            return bundle_create_for_path(bpath, img_path);
        }
        char *sl = strrchr(bpath, '/');
        if (sl) {
            *sl = '\0';
            return bundle_create_for_path(bpath, img_path);
        }
    }
    return imp_bundle_main(self, _cmd, 0, 0, 0, 0);
}
static cm_id imp_bundle_withId(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)a0; (void)a1; (void)a2; (void)a3;
    return imp_bundle_main(self, _cmd, 0, 0, 0, 0);
}
static cm_id imp_bundle_allBundles(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)a0; (void)a1; (void)a2; (void)a3;
    cm_id mb = imp_bundle_main(self, _cmd, 0, 0, 0, 0);
    return cm_objc_msgSend(cm_objc_getClass("NSArray"), cm_sel_registerName("arrayWithObject:"),
                           (cm_usize)mb, 0, 0, 0);
}
static cm_id imp_bundle_path(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    ns_bundle_data_t *bd = bundle_payload_or_main(self);
    return make_nsstr(bd ? bd->bundle_path : "/");
}
static cm_id imp_bundle_url(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    cm_id p = imp_bundle_path(self, _cmd, a0, a1, a2, a3);
    return cm_objc_msgSend(cm_objc_getClass("NSURL"), cm_sel_registerName("fileURLWithPath:"),
                           (cm_usize)p, 0, 0, 0);
}
static cm_id imp_bundle_resPath(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    ns_bundle_data_t *bd = bundle_payload_or_main(self);
    char buf[640];
    snprintf(buf, sizeof(buf), "%s/Resources", bd ? bd->bundle_path : "");
    if (darwin_access(buf, 0) == 0) return make_nsstr(buf);
    snprintf(buf, sizeof(buf), "%s/Contents/Resources", bd ? bd->bundle_path : "");
    return make_nsstr(buf);
}
static cm_id imp_bundle_resURL(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    cm_id p = imp_bundle_resPath(self, _cmd, a0, a1, a2, a3);
    return cm_objc_msgSend(cm_objc_getClass("NSURL"), cm_sel_registerName("fileURLWithPath:"),
                           (cm_usize)p, 0, 0, 0);
}
static cm_id imp_bundle_execPath(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    ns_bundle_data_t *bd = bundle_payload_or_main(self);
    return make_nsstr((bd && bd->exec_path[0]) ? bd->exec_path : (bd ? bd->bundle_path : "/"));
}
static cm_id imp_bundle_execURL(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    cm_id p = imp_bundle_execPath(self, _cmd, a0, a1, a2, a3);
    return cm_objc_msgSend(cm_objc_getClass("NSURL"), cm_sel_registerName("fileURLWithPath:"),
                           (cm_usize)p, 0, 0, 0);
}
static cm_id imp_bundle_pluginsPath(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    ns_bundle_data_t *bd = bundle_payload_or_main(self);
    char buf[640];
    snprintf(buf, sizeof(buf), "%s/Contents/PlugIns", bd ? bd->bundle_path : "");
    return make_nsstr(buf);
}
static cm_id imp_bundle_fwPath(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    ns_bundle_data_t *bd = bundle_payload_or_main(self);
    char buf[640];
    snprintf(buf, sizeof(buf), "%s/Contents/Frameworks", bd ? bd->bundle_path : "");
    return make_nsstr(buf);
}
static cm_id imp_bundle_infoDict(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    ns_bundle_data_t *bd = bundle_payload_or_main(self);
    return bd ? bd->info_dict : NULL;
}
static cm_id imp_bundle_objForInfoKey(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a1; (void)a2; (void)a3;
    ns_bundle_data_t *bd = bundle_payload_or_main(self);
    if (!bd || !bd->info_dict || !a0) return NULL;
    return cm_objc_msgSend(bd->info_dict, cm_sel_registerName("objectForKey:"), a0, 0, 0, 0);
}
static cm_id imp_bundle_identifier(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    cm_id k = make_nsstr("CFBundleIdentifier");
    cm_id v = imp_bundle_objForInfoKey(self, NULL, (cm_usize)k, 0, 0, 0);
    return v ? v : make_nsstr("com.comac.app");
}
static cm_id imp_bundle_principalClass(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    cm_id k = make_nsstr("NSPrincipalClass");
    cm_id v = imp_bundle_objForInfoKey(self, NULL, (cm_usize)k, 0, 0, 0);
    if (!v) return cm_objc_getClass("NSApplication");
    const char *cn = cm_objc_stringUTF8(v);
    cm_id cls = (cn && cn[0]) ? cm_objc_getClass(cn) : NULL;
    return cls ? cls : cm_objc_getClass("NSApplication");
}
static cm_id bundle_find_resource(cm_id self, cm_id name_obj, cm_id ext_obj, cm_id sub_obj) {
    ns_bundle_data_t *bd = bundle_payload_or_main(self);
    const char *name = cm_objc_stringUTF8(name_obj);
    const char *ext  = ext_obj ? cm_objc_stringUTF8(ext_obj) : "";
    const char *sub  = sub_obj ? cm_objc_stringUTF8(sub_obj) : "";
    if (ext && ext[0] == '.') ext++;
    if (!bd || !name || !name[0]) return NULL;
    const char *roots[2] = { "Contents/Resources", "Resources" };
    const char *dirs[4]  = { "", "en.lproj", "Base.lproj", "English.lproj" };
    char cand[768];
    for (int r = 0; r < 2; ++r) {
        for (int i = 0; i < 4; ++i) {
            if (sub && sub[0]) {
                if (ext && ext[0]) snprintf(cand, sizeof(cand), "%s/%s/%s/%s.%s", bd->bundle_path, roots[r], sub, name, ext);
                else               snprintf(cand, sizeof(cand), "%s/%s/%s/%s", bd->bundle_path, roots[r], sub, name);
                if (bundle_file_exists(cand) || darwin_access(cand, 0) == 0) return make_nsstr(cand);
            }
            if (dirs[i][0]) {
                if (ext && ext[0]) snprintf(cand, sizeof(cand), "%s/%s/%s/%s.%s", bd->bundle_path, roots[r], dirs[i], name, ext);
                else               snprintf(cand, sizeof(cand), "%s/%s/%s/%s", bd->bundle_path, roots[r], dirs[i], name);
            } else {
                if (ext && ext[0]) snprintf(cand, sizeof(cand), "%s/%s/%s.%s", bd->bundle_path, roots[r], name, ext);
                else               snprintf(cand, sizeof(cand), "%s/%s/%s", bd->bundle_path, roots[r], name);
            }
            if (bundle_file_exists(cand) || darwin_access(cand, 0) == 0) return make_nsstr(cand);
        }
    }
    return NULL;
}
static cm_id imp_bundle_pathForRes2(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a2; (void)a3;
    return bundle_find_resource(self, (cm_id)a0, (cm_id)a1, NULL);
}
static cm_id imp_bundle_pathForRes3(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a3;
    return bundle_find_resource(self, (cm_id)a0, (cm_id)a1, (cm_id)a2);
}
static cm_id imp_bundle_urlForRes2(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    cm_id p = imp_bundle_pathForRes2(self, _cmd, a0, a1, a2, a3);
    if (!p) return NULL;
    return cm_objc_msgSend(cm_objc_getClass("NSURL"), cm_sel_registerName("fileURLWithPath:"),
                           (cm_usize)p, 0, 0, 0);
}
static cm_id imp_bundle_urlForRes3(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    cm_id p = imp_bundle_pathForRes3(self, _cmd, a0, a1, a2, a3);
    if (!p) return NULL;
    return cm_objc_msgSend(cm_objc_getClass("NSURL"), cm_sel_registerName("fileURLWithPath:"),
                           (cm_usize)p, 0, 0, 0);
}
static cm_id imp_bundle_locStr(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)self; (void)_cmd; (void)a2; (void)a3;
    if (a1) {
        const char *v = cm_objc_stringUTF8((cm_id)a1);
        if (v && v[0]) return (cm_id)a1;
    }
    return a0 ? (cm_id)a0 : make_nsstr("");
}
static cm_id imp_bundle_yes(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)self; (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    return (cm_id)1;
}

static cm_id imp_fm_default(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)self; (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    if (!g_file_mgr) g_file_mgr = cm_objc_allocInstance("NSFileManager", 16);
    return g_file_mgr;
}
static cm_id imp_fm_exists(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)self; (void)_cmd; (void)a1; (void)a2; (void)a3;
    const char *p = cm_objc_stringUTF8((cm_id)a0);
    return (cm_id)(cm_usize)(darwin_access(p, 0) == 0 ? 1 : 0);
}
static cm_id imp_fm_cwd(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)self; (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    char cwd[256] = "/";
    darwin_getcwd(cwd, sizeof(cwd));
    return make_nsstr(cwd);
}
static cm_id imp_pool_drain(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)self; (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    return NULL;
}

/* ==================== NSURL ==================== */
typedef struct nsurl_data {
    char *path_str;
} nsurl_data_t;

static cm_id imp_nsurl_make(cm_id s, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)s; (void)c; (void)a1; (void)a2; (void)a3;
    const char *cs = cm_objc_stringUTF8((cm_id)a0);
    cm_id u = cm_objc_allocInstance("NSURL", sizeof(nsurl_data_t));
    nsurl_data_t *d = (nsurl_data_t *)cm_objc_instancePayload(u);
    if (d && cs) {
        if (strncmp(cs, "file://", 7) == 0) cs += 7;
        cm_usize len = strlen(cs);
        d->path_str = (char *)malloc(len + 1);
        if (d->path_str) memcpy(d->path_str, cs, len + 1);
    }
    return u;
}

static cm_id imp_nsurl_init(cm_id s, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)s;
    return imp_nsurl_make(s, c, a0, a1, a2, a3);
}

static cm_id imp_nsurl_path(cm_id s, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)c; (void)a0; (void)a1; (void)a2; (void)a3;
    nsurl_data_t *d = (nsurl_data_t *)cm_objc_instancePayload(s);
    const char *p = (d && d->path_str) ? d->path_str : "";
    return cm_objc_msgSend(cm_objc_getClass("NSString"), cm_sel_registerName("stringWithUTF8String:"),
                           (cm_usize)p, 0, 0, 0);
}

static cm_id imp_nsurl_utf8(cm_id s, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)c; (void)a0; (void)a1; (void)a2; (void)a3;
    nsurl_data_t *d = (nsurl_data_t *)cm_objc_instancePayload(s);
    return (cm_id)((d && d->path_str) ? d->path_str : "");
}

static cm_id imp_nsstr_resolveSymlinks(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    return self;
}
static cm_id imp_nsstr_appendPath(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a1; (void)a2; (void)a3;
    const char *a = cm_objc_stringUTF8(self);
    const char *b = cm_objc_stringUTF8((cm_id)a0);
    if (!a) a = "";
    if (!b) b = "";
    char buf[1024];
    cm_usize la = strlen(a);
    if (la > 0 && (a[la - 1] == '/' || a[la - 1] == '\\')) snprintf(buf, sizeof(buf), "%s%s", a, b);
    else if (la > 0) snprintf(buf, sizeof(buf), "%s/%s", a, b);
    else snprintf(buf, sizeof(buf), "%s", b);
    return make_nsstr(buf);
}
static cm_id imp_nsdict_withObjKey(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a2; (void)a3;
    cm_id d = cm_objc_allocInstance("NSMutableDictionary", sizeof(ns_dict_data_t));
    if (d && a0 && a1) imp_nsdict_setObj(d, NULL, a0, a1, 0, 0);
    return d;
}
static cm_id imp_nsdict_withObjsAndKeys(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)self; (void)_cmd; (void)a3;
    cm_id d = cm_objc_allocInstance("NSMutableDictionary", sizeof(ns_dict_data_t));
    if (!d || !a0) return d;
    if (a1) imp_nsdict_setObj(d, NULL, a0, a1, 0, 0);
    /* SysV x64: a2 = r8 (val1), r9 not forwarded separately, stack_args has remaining varargs */
    const cm_usize *sa = (const cm_usize *)cm_objc_get_stack_args();
    if (a2 && sa && sa[0]) {
        imp_nsdict_setObj(d, NULL, a2, sa[0], 0, 0);
        for (int i = 1; i + 1 < 16 && sa[i] && sa[i + 1]; i += 2) {
            imp_nsdict_setObj(d, NULL, sa[i], sa[i + 1], 0, 0);
        }
    }
    return d;
}
static cm_id imp_bundle_pathsForRes(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)self; (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    return cm_objc_msgSend(cm_objc_getClass("NSMutableArray"), cm_sel_registerName("array"), 0, 0, 0, 0);
}
static cm_id imp_ud_registerDefaults(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)self; (void)_cmd; (void)a1; (void)a2; (void)a3;
    ns_dict_data_t *src = (ns_dict_data_t *)cm_objc_instancePayload((cm_id)a0);
    if (src && g_std_defaults_dict) {
        for (cm_usize i = 0; i < src->count; ++i) {
            if (!imp_nsdict_objForKey(g_std_defaults_dict, NULL, (cm_usize)src->pairs[i].key, 0, 0, 0)) {
                imp_nsdict_setObj(g_std_defaults_dict, NULL, (cm_usize)src->pairs[i].val, (cm_usize)src->pairs[i].key, 0, 0);
            }
        }
    }
    return NULL;
}
static cm_id imp_nsstr_self(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    return self;
}
static cm_id imp_nsstr_lower(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    const char *s = cm_objc_stringUTF8(self);
    cm_usize n = s ? strlen(s) : 0;
    char *b = (char *)malloc(n + 1);
    if (!b) return self;
    for (cm_usize i = 0; i < n; ++i) b[i] = (s[i] >= 'A' && s[i] <= 'Z') ? (char)(s[i] + 32) : s[i];
    b[n] = '\0';
    cm_id res = make_nsstr(b);
    free(b);
    return res;
}
static cm_id imp_nsstr_upper(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    const char *s = cm_objc_stringUTF8(self);
    cm_usize n = s ? strlen(s) : 0;
    char *b = (char *)malloc(n + 1);
    if (!b) return self;
    for (cm_usize i = 0; i < n; ++i) b[i] = (s[i] >= 'a' && s[i] <= 'z') ? (char)(s[i] - 32) : s[i];
    b[n] = '\0';
    cm_id res = make_nsstr(b);
    free(b);
    return res;
}
static cm_id imp_nsstr_subFrom(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a1; (void)a2; (void)a3;
    const char *s = cm_objc_stringUTF8(self);
    if (!s) return make_nsstr("");
    cm_usize n = strlen(s);
    if (a0 >= n) return make_nsstr("");
    return make_nsstr(s + a0);
}
static cm_id imp_nsstr_subTo(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a1; (void)a2; (void)a3;
    const char *s = cm_objc_stringUTF8(self);
    if (!s || a0 == 0) return make_nsstr("");
    cm_usize n = strlen(s);
    if (a0 >= n) return make_nsstr(s);
    char *b = (char *)malloc(a0 + 1);
    if (!b) return make_nsstr("");
    memcpy(b, s, a0);
    b[a0] = '\0';
    cm_id res = make_nsstr(b);
    free(b);
    return res;
}
static cm_id imp_nsstr_charAt(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a1; (void)a2; (void)a3;
    const char *s = cm_objc_stringUTF8(self);
    if (!s) return NULL;
    cm_usize n = strlen(s);
    return (a0 < n) ? (cm_id)(cm_usize)(unsigned char)s[a0] : NULL;
}
static cm_id imp_nsstr_getCharsRange(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a3;
    cm_u16 *buf = (cm_u16 *)a0;
    cm_usize loc = a1;
    cm_usize len = a2;
    const char *s = cm_objc_stringUTF8(self);
    if (!buf || !s || len == 0) return NULL;
    cm_usize n = strlen(s);
    for (cm_usize i = 0; i < len; ++i) {
        buf[i] = (loc + i < n) ? (cm_u16)(unsigned char)s[loc + i] : 0u;
    }
    return NULL;
}
static cm_id imp_nsstr_getChars(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a1; (void)a2; (void)a3;
    cm_u16 *buf = (cm_u16 *)a0;
    const char *s = cm_objc_stringUTF8(self);
    if (!buf || !s) return NULL;
    cm_usize n = strlen(s);
    for (cm_usize i = 0; i < n; ++i) buf[i] = (cm_u16)(unsigned char)s[i];
    return NULL;
}
static cm_id imp_nsstr_initBytes(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)self; (void)_cmd; (void)a2; (void)a3;
    const char *bytes = (const char *)a0;
    cm_usize len = a1;
    if (!bytes || len == 0) return make_nsstr("");
    if (len > 262144u) len = 262144u;
    char *buf = (char *)malloc(len + 1);
    if (!buf) return make_nsstr("");
    memcpy(buf, bytes, len);
    buf[len] = '\0';
    cm_id res = make_nsstr(buf);
    free(buf);
    return res;
}
static cm_id imp_nsstr_initBytesNoCopy(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)self; (void)_cmd; (void)a2;
    cm_id res = imp_nsstr_initBytes(self, _cmd, a0, a1, a2, 0);
    if ((a3 & 0xFFu) && a0) free((void *)a0);
    return res;
}
static cm_id imp_nsstr_initData(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)self; (void)_cmd; (void)a1; (void)a2; (void)a3;
    cm_id data = (cm_id)a0;
    if (!data) return make_nsstr("");
    const void *b = (const void *)cm_objc_msgSend(data, cm_sel_registerName("bytes"), 0, 0, 0, 0);
    cm_usize len = (cm_usize)cm_objc_msgSend(data, cm_sel_registerName("length"), 0, 0, 0, 0);
    return imp_nsstr_initBytes(self, _cmd, (cm_usize)b, len, a1, 0);
}
static cm_id imp_nsstr_dataUsingEnc(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    const char *s = cm_objc_stringUTF8(self);
    cm_usize len = s ? strlen(s) : 0;
    return cm_objc_msgSend(cm_objc_getClass("NSData"), cm_sel_registerName("dataWithBytes:length:"),
                           (cm_usize)(s ? s : ""), len, 0, 0);
}
static cm_id imp_nsstr_lenBytesEnc(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    const char *s = cm_objc_stringUTF8(self);
    return (cm_id)(s ? strlen(s) : 0);
}
static cm_id imp_nsstr_pathWithComponents(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)self; (void)_cmd; (void)a1; (void)a2; (void)a3;
    cm_id arr = (cm_id)a0;
    if (!arr) return make_nsstr("");
    cm_usize cnt = (cm_usize)cm_objc_msgSend(arr, cm_sel_registerName("count"), 0, 0, 0, 0);
    char out[2048];
    cm_usize w = 0;
    out[0] = '\0';
    for (cm_usize i = 0; i < cnt && w + 2 < sizeof(out); ++i) {
        cm_id item = cm_objc_msgSend(arr, cm_sel_registerName("objectAtIndex:"), i, 0, 0, 0);
        const char *cs = item ? cm_objc_stringUTF8(item) : NULL;
        if (!cs || !cs[0]) continue;
        if (w > 0 && out[w - 1] != '/' && out[w - 1] != '\\' && cs[0] != '/' && cs[0] != '\\') {
            out[w++] = '/';
        }
        cm_usize clen = strlen(cs);
        if (w + clen >= sizeof(out)) clen = sizeof(out) - 1 - w;
        memcpy(out + w, cs, clen);
        w += clen;
        out[w] = '\0';
    }
    return make_nsstr(out);
}
static cm_id imp_nsstr_contentsOfFile(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)self; (void)_cmd; (void)a1; (void)a2; (void)a3;
    const char *path = a0 ? cm_objc_stringUTF8((cm_id)a0) : NULL;
    if (!path || !path[0]) return NULL;
    void *fp = darwin_fopen(path, "rb");
    if (!fp) return NULL;
    darwin_fseek(fp, 0, 2);
    cm_i64 sz = darwin_ftell(fp);
    darwin_fseek(fp, 0, 0);
    if (sz < 0) { darwin_fclose(fp); return NULL; }
    cm_usize ulen = (cm_usize)sz;
    if (ulen > 524288u) ulen = 524288u;
    char *buf = (char *)malloc(ulen + 1u);
    if (!buf) { darwin_fclose(fp); return NULL; }
    cm_usize rd = ulen ? darwin_fread(buf, 1, ulen, fp) : 0;
    darwin_fclose(fp);
    buf[rd] = '\0';
    cm_id res = make_nsstr(buf);
    free(buf);
    return res;
}
static cm_id imp_nsstr_contentsOfURL(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    cm_id p = a0 ? cm_objc_msgSend((cm_id)a0, cm_sel_registerName("path"), 0, 0, 0, 0) : NULL;
    return imp_nsstr_contentsOfFile(self, _cmd, (cm_usize)(p ? p : (cm_id)a0), a1, a2, a3);
}
static cm_id imp_nsstr_capitalized(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    const char *s = cm_objc_stringUTF8(self);
    if (!s || !s[0]) return make_nsstr("");
    cm_usize len = strlen(s);
    char *buf = (char *)malloc(len + 1u);
    if (!buf) return make_nsstr(s);
    int new_word = 1;
    for (cm_usize i = 0; i < len; ++i) {
        unsigned char c = (unsigned char)s[i];
        if (c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '_' || c == '-') {
            buf[i] = (char)c;
            new_word = 1;
        } else if (new_word && c >= 'a' && c <= 'z') {
            buf[i] = (char)(c - 32);
            new_word = 0;
        } else if (!new_word && c >= 'A' && c <= 'Z') {
            buf[i] = (char)(c + 32);
        } else {
            buf[i] = (char)c;
            new_word = 0;
        }
    }
    buf[len] = '\0';
    cm_id res = make_nsstr(buf);
    free(buf);
    return res;
}
static cm_id imp_nsstr_componentsSep(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a1; (void)a2; (void)a3;
    const char *s = cm_objc_stringUTF8(self);
    const char *sep = a0 ? cm_objc_stringUTF8((cm_id)a0) : "";
    cm_id arr = cm_objc_msgSend(cm_objc_getClass("NSMutableArray"), cm_sel_registerName("array"), 0, 0, 0, 0);
    if (!s) s = "";
    if (!sep || !sep[0]) {
        cm_objc_msgSend(arr, cm_sel_registerName("addObject:"), (cm_usize)make_nsstr(s), 0, 0, 0);
        return arr;
    }
    cm_usize slen = strlen(sep);
    const char *cur = s;
    for (;;) {
        const char *hit = strstr(cur, sep);
        if (!hit) {
            cm_objc_msgSend(arr, cm_sel_registerName("addObject:"), (cm_usize)make_nsstr(cur), 0, 0, 0);
            break;
        }
        cm_usize plen = (cm_usize)(hit - cur);
        char *part = (char *)malloc(plen + 1u);
        if (part) {
            memcpy(part, cur, plen);
            part[plen] = '\0';
            cm_objc_msgSend(arr, cm_sel_registerName("addObject:"), (cm_usize)make_nsstr(part), 0, 0, 0);
            free(part);
        }
        cur = hit + slen;
    }
    return arr;
}
static cm_id imp_nsstr_subRange(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a2; (void)a3;
    const char *s = cm_objc_stringUTF8(self);
    if (!s) return make_nsstr("");
    cm_usize slen = strlen(s);
    if (a0 >= slen || a1 == 0) return make_nsstr("");
    cm_usize take = a1;
    if (a0 + take > slen) take = slen - a0;
    char *buf = (char *)malloc(take + 1u);
    if (!buf) return make_nsstr("");
    memcpy(buf, s + a0, take);
    buf[take] = '\0';
    cm_id res = make_nsstr(buf);
    free(buf);
    return res;
}
static cm_id imp_nsstr_fsRep(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    return (cm_id)(cm_usize)cm_objc_stringUTF8(self);
}
static cm_id imp_nsstr_lastPath(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    const char *s = cm_objc_stringUTF8(self);
    if (!s || !s[0]) return make_nsstr("");
    const char *sl = strrchr(s, '/');
    const char *bs = strrchr(s, '\\');
    if (bs > sl) sl = bs;
    return make_nsstr(sl ? (sl + 1) : s);
}
static cm_id imp_nsstr_delLastPath(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    const char *s = cm_objc_stringUTF8(self);
    if (!s || !s[0]) return make_nsstr("");
    const char *sl = strrchr(s, '/');
    const char *bs = strrchr(s, '\\');
    if (bs > sl) sl = bs;
    if (!sl) return make_nsstr("");
    cm_usize n = (cm_usize)(sl - s);
    char *b = (char *)malloc(n + 1);
    if (!b) return make_nsstr("");
    memcpy(b, s, n); b[n] = '\0';
    cm_id res = make_nsstr(b);
    free(b);
    return res;
}
static cm_id imp_nsstr_pathExt(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    const char *s = cm_objc_stringUTF8(self);
    if (!s) return make_nsstr("");
    const char *dot = strrchr(s, '.');
    return make_nsstr(dot ? (dot + 1) : "");
}
static cm_id imp_nsstr_delPathExt(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    const char *s = cm_objc_stringUTF8(self);
    if (!s) return make_nsstr("");
    const char *dot = strrchr(s, '.');
    if (!dot) return self;
    cm_usize n = (cm_usize)(dot - s);
    char *b = (char *)malloc(n + 1);
    if (!b) return self;
    memcpy(b, s, n); b[n] = '\0';
    cm_id res = make_nsstr(b);
    free(b);
    return res;
}
static cm_id imp_nsstr_replace(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a2; (void)a3;
    const char *s = cm_objc_stringUTF8(self);
    const char *t = cm_objc_stringUTF8((cm_id)a0);
    const char *r = cm_objc_stringUTF8((cm_id)a1);
    if (!s || !t || !t[0]) return self;
    if (!r) r = "";
    cm_usize tl = strlen(t), rl = strlen(r);
    char out[2048];
    cm_usize o = 0;
    const char *p = s;
    while (*p && o + 1 < sizeof(out)) {
        if (strncmp(p, t, tl) == 0) {
            cm_usize cp = (o + rl < sizeof(out)) ? rl : (sizeof(out) - 1 - o);
            memcpy(out + o, r, cp); o += cp; p += tl;
        } else {
            out[o++] = *p++;
        }
    }
    out[o] = '\0';
    return make_nsstr(out);
}
static cm_id imp_nsstr_appendPathExt(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a1; (void)a2; (void)a3;
    const char *a = cm_objc_stringUTF8(self);
    const char *e = cm_objc_stringUTF8((cm_id)a0);
    if (!e || !e[0]) return self;
    char buf[1024];
    snprintf(buf, sizeof(buf), "%s.%s", a ? a : "", e);
    return make_nsstr(buf);
}
static cm_id imp_coll_initCap(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    return self;
}

static cm_id imp_nsarr_addFromArr(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a1; (void)a2; (void)a3;
    ns_array_data_t *dst = (ns_array_data_t *)cm_objc_instancePayload(self);
    ns_array_data_t *src = (ns_array_data_t *)cm_objc_instancePayload((cm_id)a0);
    if (dst && src) {
        for (cm_usize i = 0; i < src->count; ++i) nsarr_append(dst, src->items[i]);
    }
    return NULL;
}
static cm_id imp_nsdict_removeAll(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    ns_dict_data_t *d = (ns_dict_data_t *)cm_objc_instancePayload(self);
    if (d) d->count = 0;
    return NULL;
}
static cm_id imp_fm_urlsForDir(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)self; (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    const char *up = getenv("USERPROFILE");
    cm_id u = cm_objc_msgSend(cm_objc_getClass("NSURL"), cm_sel_registerName("fileURLWithPath:"),
                              (cm_usize)make_nsstr(up ? up : "/tmp"), 0, 0, 0);
    return cm_objc_msgSend(cm_objc_getClass("NSArray"), cm_sel_registerName("arrayWithObject:"), (cm_usize)u, 0, 0, 0);
}

static cm_id imp_fm_createDir(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)self; (void)_cmd; (void)a1; (void)a2; (void)a3;
    const char *p = cm_objc_stringUTF8((cm_id)a0);
    if (p && p[0]) darwin_mkdir(p, 0755);
    return (cm_id)1;
}

void foundation_register_objc_classes(void) {
    g_std_defaults = NULL;
    g_std_defaults_dict = NULL;
    g_notif_center = NULL;
    g_observer_count = 0;
    g_ns_timer_count = 0;
    g_main_bundle = NULL;
    g_file_mgr = NULL;

    cm_objc_registerMethod("NSURL", "fileURLWithPath:", imp_nsurl_make);
    cm_objc_registerMethod("NSURL", "fileURLWithPath:isDirectory:", imp_nsurl_make);
    cm_objc_registerMethod("NSURL", "URLWithString:", imp_nsurl_make);
    cm_objc_registerMethod("NSURL", "initFileURLWithPath:", imp_nsurl_init);
    cm_objc_registerMethod("NSURL", "initFileURLWithPath:isDirectory:", imp_nsurl_init);
    cm_objc_registerMethod("NSURL", "path", imp_nsurl_path);
    cm_objc_registerMethod("NSURL", "lastPathComponent", imp_nsstr_lastPath);
    cm_objc_registerMethod("NSURL", "absoluteString", imp_nsurl_path);
    cm_objc_registerMethod("NSURL", "UTF8String", imp_nsurl_utf8);

    cm_objc_registerMethod("NSString", "isEqualToString:", imp_nsstr_isEqual);
    cm_objc_registerMethod("NSString", "isEqual:", imp_nsstr_isEqual);
    cm_objc_registerMethod("NSString", "hasPrefix:", imp_nsstr_hasPrefix);
    cm_objc_registerMethod("NSString", "hasSuffix:", imp_nsstr_hasSuffix);
    cm_objc_registerMethod("NSString", "stringByAppendingString:", imp_nsstr_appending);
    cm_objc_registerMethod("NSString", "stringByAppendingPathComponent:", imp_nsstr_appendPath);
    cm_objc_registerMethod("NSString", "stringByAppendingPathExtension:", imp_nsstr_appendPathExt);
    cm_objc_registerMethod("NSString", "pathWithComponents:", imp_nsstr_pathWithComponents);
    cm_objc_registerMethod("NSString", "stringByResolvingSymlinksInPath", imp_nsstr_resolveSymlinks);
    cm_objc_registerMethod("NSString", "stringByStandardizingPath", imp_nsstr_resolveSymlinks);
    cm_objc_registerMethod("NSString", "precomposedStringWithCanonicalMapping", imp_nsstr_self);
    cm_objc_registerMethod("NSString", "decomposedStringWithCanonicalMapping", imp_nsstr_self);
    cm_objc_registerMethod("NSString", "precomposedStringWithCompatibilityMapping", imp_nsstr_self);
    cm_objc_registerMethod("NSString", "decomposedStringWithCompatibilityMapping", imp_nsstr_self);
    cm_objc_registerMethod("NSString", "lowercaseString", imp_nsstr_lower);
    cm_objc_registerMethod("NSString", "uppercaseString", imp_nsstr_upper);
    cm_objc_registerMethod("NSString", "capitalizedString", imp_nsstr_capitalized);
    cm_objc_registerMethod("NSString", "componentsSeparatedByString:", imp_nsstr_componentsSep);
    cm_objc_registerMethod("NSString", "substringFromIndex:", imp_nsstr_subFrom);
    cm_objc_registerMethod("NSString", "substringToIndex:", imp_nsstr_subTo);
    cm_objc_registerMethod("NSString", "substringWithRange:", imp_nsstr_subRange);
    cm_objc_registerMethod("NSString", "characterAtIndex:", imp_nsstr_charAt);
    cm_objc_registerMethod("NSString", "getCharacters:", imp_nsstr_getChars);
    cm_objc_registerMethod("NSString", "getCharacters:range:", imp_nsstr_getCharsRange);
    cm_objc_registerMethod("NSString", "initWithBytes:length:encoding:", imp_nsstr_initBytes);
    cm_objc_registerMethod("NSString", "initWithBytesNoCopy:length:encoding:freeWhenDone:", imp_nsstr_initBytesNoCopy);
    cm_objc_registerMethod("NSString", "initWithData:encoding:", imp_nsstr_initData);
    cm_objc_registerMethod("NSString", "dataUsingEncoding:", imp_nsstr_dataUsingEnc);
    cm_objc_registerMethod("NSString", "dataUsingEncoding:allowLossyConversion:", imp_nsstr_dataUsingEnc);
    cm_objc_registerMethod("NSString", "lengthOfBytesUsingEncoding:", imp_nsstr_lenBytesEnc);
    cm_objc_registerMethod("NSString", "stringWithContentsOfFile:encoding:error:", imp_nsstr_contentsOfFile);
    cm_objc_registerMethod("NSString", "initWithContentsOfFile:encoding:error:", imp_nsstr_contentsOfFile);
    cm_objc_registerMethod("NSString", "stringWithContentsOfURL:encoding:error:", imp_nsstr_contentsOfURL);
    cm_objc_registerMethod("NSString", "initWithContentsOfURL:encoding:error:", imp_nsstr_contentsOfURL);
    cm_objc_registerMethod("NSString", "fileSystemRepresentation", imp_nsstr_fsRep);
    cm_objc_registerMethod("NSString", "lastPathComponent", imp_nsstr_lastPath);
    cm_objc_registerMethod("NSString", "stringByDeletingLastPathComponent", imp_nsstr_delLastPath);
    cm_objc_registerMethod("NSString", "pathExtension", imp_nsstr_pathExt);
    cm_objc_registerMethod("NSString", "stringByDeletingPathExtension", imp_nsstr_delPathExt);
    cm_objc_registerMethod("NSString", "stringByReplacingOccurrencesOfString:withString:", imp_nsstr_replace);
    cm_objc_registerMethod("NSString", "stringWithFormat:", imp_nsstr_withFormat);
    cm_objc_registerMethod("NSString", "intValue", imp_nsstr_intValue);
    cm_objc_registerMethod("NSString", "integerValue", imp_nsstr_intValue);
    cm_objc_registerMethod("NSString", "doubleValue", imp_nsstr_doubleValue);

    cm_objc_registerMethod("NSNumber", "numberWithChar:", imp_nsnum_withInt);
    cm_objc_registerMethod("NSNumber", "numberWithUnsignedChar:", imp_nsnum_withInteger);
    cm_objc_registerMethod("NSNumber", "numberWithShort:", imp_nsnum_withInt);
    cm_objc_registerMethod("NSNumber", "numberWithUnsignedShort:", imp_nsnum_withInteger);
    cm_objc_registerMethod("NSNumber", "numberWithInt:", imp_nsnum_withInt);
    cm_objc_registerMethod("NSNumber", "numberWithUnsignedInt:", imp_nsnum_withInteger);
    cm_objc_registerMethod("NSNumber", "numberWithLong:", imp_nsnum_withInteger);
    cm_objc_registerMethod("NSNumber", "numberWithUnsignedLong:", imp_nsnum_withInteger);
    cm_objc_registerMethod("NSNumber", "numberWithInteger:", imp_nsnum_withInteger);
    cm_objc_registerMethod("NSNumber", "numberWithUnsignedInteger:", imp_nsnum_withInteger);
    cm_objc_registerMethod("NSNumber", "numberWithLongLong:", imp_nsnum_withInteger);
    cm_objc_registerMethod("NSNumber", "numberWithUnsignedLongLong:", imp_nsnum_withInteger);
    cm_objc_registerMethod("NSNumber", "numberWithFloat:", imp_nsnum_withDouble);
    cm_objc_registerMethod("NSNumber", "numberWithDouble:", imp_nsnum_withDouble);
    cm_objc_registerMethod("NSNumber", "numberWithBool:", imp_nsnum_withBool);
    cm_objc_registerMethod("NSNumber", "intValue", imp_nsnum_intVal);
    cm_objc_registerMethod("NSNumber", "integerValue", imp_nsnum_intVal);
    cm_objc_registerMethod("NSNumber", "longLongValue", imp_nsnum_intVal);
    cm_objc_registerMethod("NSNumber", "boolValue", imp_nsnum_boolVal);
    cm_objc_registerMethod("NSNumber", "initWithInt:", imp_nsnum_initInt);
    cm_objc_registerMethod("NSNumber", "initWithInteger:", imp_nsnum_initInt);
    cm_objc_registerMethod("NSNumber", "initWithUnsignedInteger:", imp_nsnum_initInt);
    cm_objc_registerMethod("NSNumber", "initWithUnsignedInt:", imp_nsnum_initInt);
    cm_objc_registerMethod("NSNumber", "initWithLongLong:", imp_nsnum_initInt);
    cm_objc_registerMethod("NSNumber", "initWithUnsignedLongLong:", imp_nsnum_initInt);
    cm_objc_registerMethod("NSNumber", "initWithBool:", imp_nsnum_initInt);
    cm_objc_registerMethod("NSNumber", "initWithDouble:", imp_nsnum_initDbl);
    cm_objc_registerMethod("NSNumber", "initWithFloat:", imp_nsnum_initDbl);
    cm_objc_registerMethod("NSNumber", "unsignedIntValue", imp_nsnum_intVal);
    cm_objc_registerMethod("NSNumber", "unsignedIntegerValue", imp_nsnum_intVal);
    cm_objc_registerMethod("NSNumber", "unsignedLongLongValue", imp_nsnum_intVal);
    cm_objc_registerMethod("NSNumber", "floatValue", imp_nsnum_dblVal);
    cm_objc_registerMethod("NSNumber", "doubleValue", imp_nsnum_dblVal);
    cm_objc_registerMethod("NSNumber", "stringValue", imp_nsnum_strVal);

    cm_objc_registerSubclass("NSValue", "NSObject");
    cm_objc_registerMethod("NSValue", "valueWithNonretainedObject:", imp_nsval_withNonretained);
    cm_objc_registerMethod("NSValue", "nonretainedObjectValue", imp_nsval_nonretained);

    cm_objc_registerSubclass("NSSet", "NSObject");
    cm_objc_registerSubclass("NSMutableSet", "NSSet");
    cm_objc_registerMethod("NSSet", "set", imp_nsarr_array);
    cm_objc_registerMethod("NSSet", "setWithArray:", imp_nsarr_withArray);
    cm_objc_registerMethod("NSSet", "initWithArray:", imp_nsset_initWithArray);
    cm_objc_registerMethod("NSSet", "count", imp_nsarr_count);
    cm_objc_registerMethod("NSSet", "containsObject:", imp_nsarr_contains);
    cm_objc_registerMethod("NSSet", "allObjects", imp_nsset_allObjects);
    cm_objc_registerMethod("NSSet", "objectEnumerator", imp_nsarr_objEnum);
    cm_objc_registerMethod("NSSet", "countByEnumeratingWithState:objects:count:", imp_nsarr_fastEnum);
    cm_objc_registerMethod("NSSet", "makeObjectsPerformSelector:", imp_nsset_makePerform);
    cm_objc_registerMethod("NSMutableSet", "setWithCapacity:", imp_nsarr_array);
    cm_objc_registerMethod("NSMutableSet", "initWithCapacity:", imp_coll_initCap);
    cm_objc_registerMethod("NSMutableSet", "addObject:", imp_nsset_addObj);
    cm_objc_registerMethod("NSMutableSet", "removeObject:", imp_nsarr_removeObj);
    cm_objc_registerMethod("NSMutableSet", "removeAllObjects", imp_nsarr_removeAll);

    cm_objc_registerSubclass("NSEnumerator", "NSObject");
    cm_objc_registerMethod("NSEnumerator", "nextObject", imp_nsenum_next);
    cm_objc_registerMethod("NSEnumerator", "allObjects", imp_nsenum_all);
    cm_objc_registerMethod("NSEnumerator", "countByEnumeratingWithState:objects:count:", imp_nsarr_fastEnum);

    cm_objc_registerMethod("NSArray", "array", imp_nsarr_array);
    cm_objc_registerMethod("NSArray", "arrayWithCapacity:", imp_nsarr_array);
    cm_objc_registerMethod("NSArray", "arrayWithObject:", imp_nsarr_withObj);
    cm_objc_registerMethod("NSArray", "arrayWithObjects:count:", imp_nsarr_withObjsCnt);
    cm_objc_registerMethod("NSArray", "initWithObjects:count:", imp_nsarr_initObjsCnt);
    cm_objc_registerMethod("NSArray", "arrayWithArray:", imp_nsarr_withArray);
    cm_objc_registerMethod("NSArray", "count", imp_nsarr_count);
    cm_objc_registerMethod("NSArray", "objectAtIndex:", imp_nsarr_objAt);
    cm_objc_registerMethod("NSArray", "objectAtIndexedSubscript:", imp_nsarr_objAt);
    cm_objc_registerMethod("NSArray", "containsObject:", imp_nsarr_contains);
    cm_objc_registerMethod("NSArray", "indexOfObject:", imp_nsarr_indexOf);
    cm_objc_registerMethod("NSArray", "firstObject", imp_nsarr_first);
    cm_objc_registerMethod("NSArray", "lastObject", imp_nsarr_last);
    cm_objc_registerMethod("NSArray", "objectEnumerator", imp_nsarr_objEnum);
    cm_objc_registerMethod("NSArray", "sortedArrayUsingFunction:context:", imp_nsarr_sortedFunc);
    cm_objc_registerMethod("NSArray", "enumerateObjectsUsingBlock:", imp_nsarr_enumBlock);
    cm_objc_registerMethod("NSArray", "countByEnumeratingWithState:objects:count:", imp_nsarr_fastEnum);
    cm_objc_registerMethod("NSArray", "copy", imp_nsarr_copy);
    cm_objc_registerMethod("NSArray", "copyWithZone:", imp_nsarr_copy);
    cm_objc_registerMethod("NSArray", "mutableCopy", imp_nsarr_mutCopy);
    cm_objc_registerMethod("NSArray", "mutableCopyWithZone:", imp_nsarr_mutCopy);
    cm_objc_registerMethod("NSMutableArray", "initWithCapacity:", imp_coll_initCap);
    cm_objc_registerMethod("NSMutableArray", "addObject:", imp_nsarr_addObj);
    cm_objc_registerMethod("NSMutableArray", "addObjectsFromArray:", imp_nsarr_addFromArr);
    cm_objc_registerMethod("NSMutableArray", "setObject:atIndexedSubscript:", imp_nsarr_setAtSub);
    cm_objc_registerMethod("NSMutableArray", "insertObject:atIndex:", imp_nsarr_insertAt);
    cm_objc_registerMethod("NSMutableArray", "removeObject:", imp_nsarr_removeObj);
    cm_objc_registerMethod("NSMutableArray", "removeAllObjects", imp_nsarr_removeAll);
    cm_objc_registerMethod("NSMutableArray", "removeObjectAtIndex:", imp_nsarr_removeAt);
    cm_objc_registerMethod("NSMutableArray", "sortUsingSelector:", imp_nsarr_sortSel);

    cm_objc_registerMethod("NSDictionary", "dictionary", imp_nsdict_new);
    cm_objc_registerMethod("NSDictionary", "dictionaryWithCapacity:", imp_nsdict_new);
    cm_objc_registerMethod("NSDictionary", "dictionaryWithDictionary:", imp_nsdict_withDict);
    cm_objc_registerMethod("NSDictionary", "dictionaryWithObject:forKey:", imp_nsdict_withObjKey);
    cm_objc_registerMethod("NSDictionary", "dictionaryWithObjectsAndKeys:", imp_nsdict_withObjsAndKeys);
    cm_objc_registerMethod("NSDictionary", "dictionaryWithObjects:forKeys:count:", imp_nsdict_withObjsForKeysCnt);
    cm_objc_registerMethod("NSDictionary", "initWithObjects:forKeys:count:", imp_nsdict_initObjsForKeysCnt);
    cm_objc_registerMethod("NSDictionary", "count", imp_nsdict_count);
    cm_objc_registerMethod("NSDictionary", "objectForKey:", imp_nsdict_objForKey);
    cm_objc_registerMethod("NSDictionary", "objectForKeyedSubscript:", imp_nsdict_objForKey);
    cm_objc_registerMethod("NSDictionary", "valueForKey:", imp_nsdict_objForKey);
    cm_objc_registerMethod("NSDictionary", "allKeys", imp_nsdict_allKeys);
    cm_objc_registerMethod("NSDictionary", "allValues", imp_nsdict_allValues);
    cm_objc_registerMethod("NSDictionary", "keyEnumerator", imp_nsdict_keyEnum);
    cm_objc_registerMethod("NSDictionary", "objectEnumerator", imp_nsdict_objEnum);
    cm_objc_registerMethod("NSDictionary", "countByEnumeratingWithState:objects:count:", imp_nsdict_fastEnum);
    cm_objc_registerMethod("NSDictionary", "copy", imp_nsdict_copy);
    cm_objc_registerMethod("NSDictionary", "copyWithZone:", imp_nsdict_copy);
    cm_objc_registerMethod("NSDictionary", "mutableCopy", imp_nsdict_mutCopy);
    cm_objc_registerMethod("NSDictionary", "mutableCopyWithZone:", imp_nsdict_mutCopy);
    cm_objc_registerMethod("NSMutableDictionary", "initWithCapacity:", imp_coll_initCap);
    cm_objc_registerMethod("NSMutableDictionary", "setObject:forKey:", imp_nsdict_setObj);
    cm_objc_registerMethod("NSMutableDictionary", "setObject:forKeyedSubscript:", imp_nsdict_setObj);
    cm_objc_registerMethod("NSMutableDictionary", "removeObjectForKey:", imp_nsdict_removeKey);
    cm_objc_registerMethod("NSMutableDictionary", "removeAllObjects", imp_nsdict_removeAll);

    cm_objc_registerSubclass("NSMapTable", "NSMutableDictionary");
    cm_objc_registerMethod("NSMapTable", "strongToWeakObjectsMapTable", imp_nsdict_new);
    cm_objc_registerMethod("NSMapTable", "strongToStrongObjectsMapTable", imp_nsdict_new);
    cm_objc_registerMethod("NSMapTable", "weakToStrongObjectsMapTable", imp_nsdict_new);
    cm_objc_registerMethod("NSMapTable", "weakToWeakObjectsMapTable", imp_nsdict_new);
    cm_objc_registerMethod("NSMapTable", "mapTableWithKeyOptions:valueOptions:", imp_nsdict_new);
    cm_objc_registerMethod("NSMapTable", "initWithKeyOptions:valueOptions:capacity:", imp_coll_initCap);

    cm_objc_registerMethod("NSData", "data", imp_nsdata_empty);
    cm_objc_registerMethod("NSData", "dataWithBytes:length:", imp_nsdata_withBytes);
    cm_objc_registerMethod("NSData", "dataWithBytesNoCopy:length:freeWhenDone:", imp_nsdata_withBytes);
    cm_objc_registerMethod("NSData", "initWithBytes:length:", imp_nsdata_initBytes);
    cm_objc_registerMethod("NSData", "initWithBytesNoCopy:length:", imp_nsdata_initBytesNoCopy);
    cm_objc_registerMethod("NSData", "initWithBytesNoCopy:length:freeWhenDone:", imp_nsdata_initBytesNoCopy);
    cm_objc_registerMethod("NSData", "copy", imp_nsdata_copy);
    cm_objc_registerMethod("NSData", "copyWithZone:", imp_nsdata_copy);
    cm_objc_registerMethod("NSData", "subdataWithRange:", imp_nsdata_subdata);
    cm_objc_registerMethod("NSData", "getBytes:range:", imp_nsdata_getBytesRange);
    cm_objc_registerMethod("NSData", "bytes", imp_nsdata_bytes);
    cm_objc_registerMethod("NSData", "length", imp_nsdata_length);

    cm_objc_registerMethod("NSDate", "date", imp_nsdate_date);
    cm_objc_registerMethod("NSDate", "timeIntervalSince1970", imp_nsdate_since1970);
    cm_objc_registerMethod("NSDate", "timeIntervalSinceReferenceDate", imp_nsdate_sinceRef);
    cm_objc_registerMethod("NSDate", "timeIntervalSinceNow", imp_nsdate_sinceNow);
    cm_objc_registerMethod("NSDate", "timeIntervalSinceDate:", imp_nsdate_sinceDate);

    cm_objc_registerMethod("NSUserDefaults", "standardUserDefaults", imp_ud_standard);
    cm_objc_registerMethod("NSUserDefaults", "initWithSuiteName:", imp_ud_initSuite);
    cm_objc_registerMethod("NSUserDefaults", "registerDefaults:", imp_ud_registerDefaults);
    cm_objc_registerMethod("NSUserDefaults", "objectForKey:", imp_ud_objForKey);
    cm_objc_registerMethod("NSUserDefaults", "stringForKey:", imp_ud_objForKey);
    cm_objc_registerMethod("NSUserDefaults", "dictionaryForKey:", imp_ud_objForKey);
    cm_objc_registerMethod("NSUserDefaults", "arrayForKey:", imp_ud_objForKey);
    cm_objc_registerMethod("NSUserDefaults", "dataForKey:", imp_ud_objForKey);
    cm_objc_registerMethod("NSUserDefaults", "integerForKey:", imp_ud_intForKey);
    cm_objc_registerMethod("NSUserDefaults", "boolForKey:", imp_ud_boolForKey);
    cm_objc_registerMethod("NSUserDefaults", "doubleForKey:", imp_ud_doubleForKey);
    cm_objc_registerMethod("NSUserDefaults", "floatForKey:", imp_ud_doubleForKey);
    cm_objc_registerMethod("NSUserDefaults", "setObject:forKey:", imp_ud_setObj);
    cm_objc_registerMethod("NSUserDefaults", "setInteger:forKey:", imp_ud_setInt);
    cm_objc_registerMethod("NSUserDefaults", "setBool:forKey:", imp_ud_setInt);
    cm_objc_registerMethod("NSUserDefaults", "removeObjectForKey:", imp_ud_removeObj);
    cm_objc_registerMethod("NSUserDefaults", "synchronize", imp_ud_sync);

    cm_objc_registerSubclass("NSNotification", "NSObject");
    cm_objc_registerMethod("NSNotification", "notificationWithName:object:", imp_notif_create);
    cm_objc_registerMethod("NSNotification", "notificationWithName:object:userInfo:", imp_notif_create);
    cm_objc_registerMethod("NSNotification", "name", imp_notif_name);
    cm_objc_registerMethod("NSNotification", "object", imp_notif_obj);
    cm_objc_registerMethod("NSNotification", "userInfo", imp_notif_info);

    cm_objc_registerMethod("NSNotificationCenter", "defaultCenter", imp_nc_default);
    cm_objc_registerMethod("NSNotificationCenter", "addObserver:selector:name:object:", imp_nc_add);
    cm_objc_registerMethod("NSNotificationCenter", "postNotificationName:object:", imp_nc_post);
    cm_objc_registerMethod("NSNotificationCenter", "postNotificationName:object:userInfo:", imp_nc_post);
    cm_objc_registerMethod("NSNotificationCenter", "removeObserver:", imp_nc_remove);
    cm_objc_registerMethod("NSNotificationCenter", "removeObserver:name:object:", imp_nc_remove);

    cm_objc_registerMethod("NSTimer", "scheduledTimerWithTimeInterval:target:selector:userInfo:repeats:", imp_nstimer_sched);
    cm_objc_registerMethod("NSTimer", "invalidate", imp_nstimer_invalidate);
    cm_objc_registerMethod("NSTimer", "isValid", imp_nstimer_isValid);

    cm_objc_registerMethod("NSBundle", "mainBundle", imp_bundle_main);
    cm_objc_registerMethod("NSBundle", "bundleWithPath:", imp_bundle_withPath);
    cm_objc_registerMethod("NSBundle", "bundleWithURL:", imp_bundle_withURL);
    cm_objc_registerMethod("NSBundle", "bundleWithIdentifier:", imp_bundle_withId);
    cm_objc_registerMethod("NSBundle", "bundleForClass:", imp_bundle_forClass);
    cm_objc_registerMethod("NSBundle", "allBundles", imp_bundle_allBundles);
    cm_objc_registerMethod("NSBundle", "allFrameworks", imp_bundle_allBundles);
    cm_objc_registerMethod("NSBundle", "bundlePath", imp_bundle_path);
    cm_objc_registerMethod("NSBundle", "bundleURL", imp_bundle_url);
    cm_objc_registerMethod("NSBundle", "resourcePath", imp_bundle_resPath);
    cm_objc_registerMethod("NSBundle", "resourceURL", imp_bundle_resURL);
    cm_objc_registerMethod("NSBundle", "executablePath", imp_bundle_execPath);
    cm_objc_registerMethod("NSBundle", "executableURL", imp_bundle_execURL);
    cm_objc_registerMethod("NSBundle", "builtInPlugInsPath", imp_bundle_pluginsPath);
    cm_objc_registerMethod("NSBundle", "privateFrameworksPath", imp_bundle_fwPath);
    cm_objc_registerMethod("NSBundle", "sharedFrameworksPath", imp_bundle_fwPath);
    cm_objc_registerMethod("NSBundle", "infoDictionary", imp_bundle_infoDict);
    cm_objc_registerMethod("NSBundle", "localizedInfoDictionary", imp_bundle_infoDict);
    cm_objc_registerMethod("NSBundle", "objectForInfoDictionaryKey:", imp_bundle_objForInfoKey);
    cm_objc_registerMethod("NSBundle", "bundleIdentifier", imp_bundle_identifier);
    cm_objc_registerMethod("NSBundle", "principalClass", imp_bundle_principalClass);
    cm_objc_registerMethod("NSBundle", "pathForResource:ofType:", imp_bundle_pathForRes2);
    cm_objc_registerMethod("NSBundle", "pathForResource:ofType:inDirectory:", imp_bundle_pathForRes3);
    cm_objc_registerMethod("NSBundle", "pathsForResourcesOfType:inDirectory:", imp_bundle_pathsForRes);
    cm_objc_registerMethod("NSBundle", "URLForResource:withExtension:", imp_bundle_urlForRes2);
    cm_objc_registerMethod("NSBundle", "URLForResource:withExtension:subdirectory:", imp_bundle_urlForRes3);
    cm_objc_registerMethod("NSBundle", "localizedStringForKey:value:table:", imp_bundle_locStr);
    cm_objc_registerMethod("NSBundle", "load", imp_bundle_yes);
    cm_objc_registerMethod("NSBundle", "isLoaded", imp_bundle_yes);

    cm_objc_registerMethod("NSFileManager", "defaultManager", imp_fm_default);
    cm_objc_registerMethod("NSFileManager", "fileExistsAtPath:", imp_fm_exists);
    cm_objc_registerMethod("NSFileManager", "createDirectoryAtPath:withIntermediateDirectories:attributes:error:", imp_fm_createDir);
    cm_objc_registerMethod("NSFileManager", "URLsForDirectory:inDomains:", imp_fm_urlsForDir);
    cm_objc_registerMethod("NSFileManager", "currentDirectoryPath", imp_fm_cwd);

    cm_objc_registerMethod("NSAutoreleasePool", "drain", imp_pool_drain);
}

/* ==================== Grand Central Dispatch (libdispatch) ==================== */

cm_u64 cm_dispatch_main_q[8] = { 0x444953504D41494Eull, 0 };
static cm_u64 g_dispatch_global_q[8] = { 0x44495350474C4F42ull, 0 };

typedef struct cm_dispatch_queue {
    cm_u32 magic;
    char   label[64];
    int    is_concurrent;
} cm_dispatch_queue_t;

typedef struct cm_dispatch_sema {
    cm_u32 magic;
    HANDLE hsem;
} cm_dispatch_sema_t;

typedef struct cm_async_job {
    void *ctx;
    void *guest_work;
    cm_u64 delay_ms;
} cm_async_job_t;

static DWORD WINAPI gcd_worker_thread(LPVOID param) {
    cm_async_job_t *job = (cm_async_job_t *)param;
    if (job) {
        if (job->delay_ms > 0) Sleep((DWORD)job->delay_ms);
        if (job->guest_work) {
            comac_call_sysv_imp(job->guest_work, job->ctx, NULL, 0, 0);
        }
        free(job);
    }
    return 0;
}

void *cm_dispatch_get_main_queue(void) { return &cm_dispatch_main_q[0]; }

void *cm_dispatch_get_global_queue(cm_isize identifier, cm_usize flags) {
    (void)identifier; (void)flags;
    return &g_dispatch_global_q[0];
}

void *cm_dispatch_queue_create(const char *label, void *attr) {
    cm_dispatch_queue_t *q = (cm_dispatch_queue_t *)calloc(1, sizeof(cm_dispatch_queue_t));
    if (!q) return NULL;
    q->magic = 0x44515545u;
    q->is_concurrent = (attr != NULL);
    snprintf(q->label, sizeof(q->label), "%s", label ? label : "comac.queue");
    return q;
}

void cm_dispatch_sync_f(void *queue, void *ctx, void *guest_work) {
    (void)queue;
    if (guest_work) {
        comac_call_sysv_imp(guest_work, ctx, NULL, 0, 0);
    }
}

void cm_dispatch_async_f(void *queue, void *ctx, void *guest_work) {
    if (!guest_work) return;
    if (queue == (void *)&cm_dispatch_main_q[0]) {
        comac_call_sysv_imp(guest_work, ctx, NULL, 0, 0);
        return;
    }
    cm_async_job_t *job = (cm_async_job_t *)calloc(1, sizeof(cm_async_job_t));
    if (!job) return;
    job->ctx = ctx;
    job->guest_work = guest_work;
    HANDLE th = CreateThread(NULL, 0, gcd_worker_thread, job, 0, NULL);
    if (th) CloseHandle(th);
    else { comac_call_sysv_imp(guest_work, ctx, NULL, 0, 0); free(job); }
}

void cm_dispatch_once_f(cm_isize *predicate, void *ctx, void *guest_fn) {
    if (!predicate || !guest_fn) return;
    if (*predicate == -1) return;
    *predicate = -1;
    comac_call_sysv_imp(guest_fn, ctx, NULL, 0, 0);
}

cm_u64 cm_dispatch_time(cm_u64 when, cm_i64 delta_ns) {
    cm_u64 base = (when == 0) ? darwin_mach_absolute_time() : when;
    if (delta_ns < 0) return base;
    return base + (cm_u64)delta_ns;
}

void cm_dispatch_after_f(cm_u64 when, void *queue, void *ctx, void *guest_work) {
    if (!guest_work) return;
    cm_u64 now = darwin_mach_absolute_time();
    cm_u64 delay_ms = (when > now) ? ((when - now) / 1000000ull) : 0;
    if (queue == (void *)&cm_dispatch_main_q[0] || delay_ms == 0) {
        if (delay_ms > 0) Sleep((DWORD)delay_ms);
        comac_call_sysv_imp(guest_work, ctx, NULL, 0, 0);
        return;
    }
    cm_async_job_t *job = (cm_async_job_t *)calloc(1, sizeof(cm_async_job_t));
    if (!job) return;
    job->ctx = ctx;
    job->guest_work = guest_work;
    job->delay_ms = delay_ms;
    HANDLE th = CreateThread(NULL, 0, gcd_worker_thread, job, 0, NULL);
    if (th) CloseHandle(th);
    else free(job);
}

void *cm_dispatch_semaphore_create(cm_isize value) {
    cm_dispatch_sema_t *s = (cm_dispatch_sema_t *)calloc(1, sizeof(cm_dispatch_sema_t));
    if (!s) return NULL;
    s->magic = 0x4453454Du;
    s->hsem = CreateSemaphoreA(NULL, (LONG)(value > 0 ? value : 0), 0x7FFFFFFF, NULL);
    if (!s->hsem) { free(s); return NULL; }
    return s;
}

cm_isize cm_dispatch_semaphore_wait(void *dsema, cm_u64 timeout) {
    cm_dispatch_sema_t *s = (cm_dispatch_sema_t *)dsema;
    if (!s || s->magic != 0x4453454Du) return -1;
    DWORD ms;
    if (timeout == ~0ull) {
        ms = INFINITE;
    } else if (timeout == 0ull) {
        ms = 0;
    } else {
        cm_u64 now = darwin_mach_absolute_time();
        cm_u64 diff = (timeout > now) ? ((timeout - now) / 1000000ull) : 0ull;
        ms = (diff > 0x7FFFFFFFull) ? 0x7FFFFFFFu : (DWORD)diff;
    }
    if (ms > 1000 && getenv("COMAC_OBJC_TRACE")) {
        fprintf(stderr, "  [GCD] dispatch_semaphore_wait(%p, ms=%lu)\n", dsema, (unsigned long)ms);
        fflush(stderr);
    }
    DWORD r = WaitForSingleObject(s->hsem, ms);
    return (r == WAIT_OBJECT_0) ? 0 : 1;
}

cm_isize cm_dispatch_semaphore_signal(void *dsema) {
    cm_dispatch_sema_t *s = (cm_dispatch_sema_t *)dsema;
    if (!s || s->magic != 0x4453454Du) return 0;
    return ReleaseSemaphore(s->hsem, 1, NULL) ? 1 : 0;
}

void cm_dispatch_retain(void *obj) { (void)obj; }
void cm_dispatch_release(void *obj) {
    if (!obj || obj == (void *)&cm_dispatch_main_q[0] || obj == (void *)&g_dispatch_global_q[0]) return;
    cm_u32 magic = *(const cm_u32 *)obj;
    if (magic == 0x4453454Du) {
        cm_dispatch_sema_t *s = (cm_dispatch_sema_t *)obj;
        if (s->hsem) CloseHandle(s->hsem);
        free(s);
    } else if (magic == 0x44515545u) {
        free(obj);
    }
}

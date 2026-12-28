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
    return strcmp(cm_objc_stringUTF8(a), cm_objc_stringUTF8(b)) == 0;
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
static cm_id imp_ud_sync(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)self; (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    return (cm_id)1;
}

/* ==================== NSNotificationCenter ==================== */

typedef struct notif_observer {
    cm_id  observer;
    cm_SEL sel;
    char   name[96];
} notif_observer_t;

static cm_id            g_notif_center = NULL;
static notif_observer_t g_observers[64];
static cm_u32           g_observer_count = 0;

static cm_id imp_nc_default(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)self; (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    if (!g_notif_center) g_notif_center = cm_objc_allocInstance("NSNotificationCenter", 16);
    return g_notif_center;
}
static cm_id imp_nc_add(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)self; (void)_cmd; (void)a3;
    if (g_observer_count >= 64 || !a0 || !a1) return NULL;
    g_observers[g_observer_count].observer = (cm_id)a0;
    g_observers[g_observer_count].sel = (cm_SEL)a1;
    snprintf(g_observers[g_observer_count].name, sizeof(g_observers[g_observer_count].name),
             "%s", a2 ? cm_objc_stringUTF8((cm_id)a2) : "");
    g_observer_count++;
    return NULL;
}
static cm_id imp_nc_post(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)self; (void)_cmd; (void)a2; (void)a3;
    const char *name = a0 ? cm_objc_stringUTF8((cm_id)a0) : "";
    for (cm_u32 i = 0; i < g_observer_count; ++i) {
        if (g_observers[i].name[0] == '\0' || strcmp(g_observers[i].name, name) == 0) {
            cm_objc_msgSend(g_observers[i].observer, g_observers[i].sel, a1, 0, 0, 0);
        }
    }
    return NULL;
}
static cm_id imp_nc_remove(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)self; (void)_cmd; (void)a1; (void)a2; (void)a3;
    for (cm_u32 i = 0; i < g_observer_count; ) {
        if (g_observers[i].observer == (cm_id)a0) {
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

static cm_id g_main_bundle = NULL;
static cm_id g_file_mgr = NULL;

static cm_id imp_bundle_main(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)self; (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    if (!g_main_bundle) g_main_bundle = cm_objc_allocInstance("NSBundle", 16);
    return g_main_bundle;
}
static cm_id imp_bundle_path(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)self; (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    char cwd[256] = "/";
    darwin_getcwd(cwd, sizeof(cwd));
    return make_nsstr(cwd);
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

void foundation_register_objc_classes(void) {
    g_std_defaults = NULL;
    g_std_defaults_dict = NULL;
    g_notif_center = NULL;
    g_observer_count = 0;
    g_ns_timer_count = 0;
    g_main_bundle = NULL;
    g_file_mgr = NULL;

    cm_objc_registerMethod("NSURL", "fileURLWithPath:", imp_nsurl_make);
    cm_objc_registerMethod("NSURL", "URLWithString:", imp_nsurl_make);
    cm_objc_registerMethod("NSURL", "initFileURLWithPath:", imp_nsurl_init);
    cm_objc_registerMethod("NSURL", "path", imp_nsurl_path);
    cm_objc_registerMethod("NSURL", "absoluteString", imp_nsurl_path);
    cm_objc_registerMethod("NSURL", "UTF8String", imp_nsurl_utf8);

    cm_objc_registerMethod("NSString", "isEqualToString:", imp_nsstr_isEqual);
    cm_objc_registerMethod("NSString", "hasPrefix:", imp_nsstr_hasPrefix);
    cm_objc_registerMethod("NSString", "hasSuffix:", imp_nsstr_hasSuffix);
    cm_objc_registerMethod("NSString", "stringByAppendingString:", imp_nsstr_appending);
    cm_objc_registerMethod("NSString", "stringWithFormat:", imp_nsstr_withFormat);
    cm_objc_registerMethod("NSString", "intValue", imp_nsstr_intValue);
    cm_objc_registerMethod("NSString", "integerValue", imp_nsstr_intValue);
    cm_objc_registerMethod("NSString", "doubleValue", imp_nsstr_doubleValue);

    cm_objc_registerMethod("NSNumber", "numberWithInt:", imp_nsnum_withInt);
    cm_objc_registerMethod("NSNumber", "numberWithInteger:", imp_nsnum_withInteger);
    cm_objc_registerMethod("NSNumber", "numberWithLongLong:", imp_nsnum_withInteger);
    cm_objc_registerMethod("NSNumber", "numberWithDouble:", imp_nsnum_withDouble);
    cm_objc_registerMethod("NSNumber", "numberWithBool:", imp_nsnum_withBool);
    cm_objc_registerMethod("NSNumber", "intValue", imp_nsnum_intVal);
    cm_objc_registerMethod("NSNumber", "integerValue", imp_nsnum_intVal);
    cm_objc_registerMethod("NSNumber", "longLongValue", imp_nsnum_intVal);
    cm_objc_registerMethod("NSNumber", "boolValue", imp_nsnum_boolVal);
    cm_objc_registerMethod("NSNumber", "doubleValue", imp_nsnum_dblVal);
    cm_objc_registerMethod("NSNumber", "stringValue", imp_nsnum_strVal);

    cm_objc_registerMethod("NSArray", "array", imp_nsarr_array);
    cm_objc_registerMethod("NSArray", "arrayWithObject:", imp_nsarr_withObj);
    cm_objc_registerMethod("NSArray", "count", imp_nsarr_count);
    cm_objc_registerMethod("NSArray", "objectAtIndex:", imp_nsarr_objAt);
    cm_objc_registerMethod("NSMutableArray", "addObject:", imp_nsarr_addObj);
    cm_objc_registerMethod("NSMutableArray", "removeAllObjects", imp_nsarr_removeAll);
    cm_objc_registerMethod("NSMutableArray", "removeObjectAtIndex:", imp_nsarr_removeAt);

    cm_objc_registerMethod("NSDictionary", "dictionary", imp_nsdict_new);
    cm_objc_registerMethod("NSDictionary", "count", imp_nsdict_count);
    cm_objc_registerMethod("NSDictionary", "objectForKey:", imp_nsdict_objForKey);
    cm_objc_registerMethod("NSMutableDictionary", "setObject:forKey:", imp_nsdict_setObj);
    cm_objc_registerMethod("NSMutableDictionary", "removeObjectForKey:", imp_nsdict_removeKey);

    cm_objc_registerMethod("NSData", "dataWithBytes:length:", imp_nsdata_withBytes);
    cm_objc_registerMethod("NSData", "bytes", imp_nsdata_bytes);
    cm_objc_registerMethod("NSData", "length", imp_nsdata_length);

    cm_objc_registerMethod("NSDate", "date", imp_nsdate_date);
    cm_objc_registerMethod("NSDate", "timeIntervalSince1970", imp_nsdate_since1970);
    cm_objc_registerMethod("NSDate", "timeIntervalSinceReferenceDate", imp_nsdate_sinceRef);

    cm_objc_registerMethod("NSUserDefaults", "standardUserDefaults", imp_ud_standard);
    cm_objc_registerMethod("NSUserDefaults", "objectForKey:", imp_ud_objForKey);
    cm_objc_registerMethod("NSUserDefaults", "stringForKey:", imp_ud_objForKey);
    cm_objc_registerMethod("NSUserDefaults", "integerForKey:", imp_ud_intForKey);
    cm_objc_registerMethod("NSUserDefaults", "boolForKey:", imp_ud_boolForKey);
    cm_objc_registerMethod("NSUserDefaults", "setObject:forKey:", imp_ud_setObj);
    cm_objc_registerMethod("NSUserDefaults", "setInteger:forKey:", imp_ud_setInt);
    cm_objc_registerMethod("NSUserDefaults", "setBool:forKey:", imp_ud_setInt);
    cm_objc_registerMethod("NSUserDefaults", "synchronize", imp_ud_sync);

    cm_objc_registerMethod("NSNotificationCenter", "defaultCenter", imp_nc_default);
    cm_objc_registerMethod("NSNotificationCenter", "addObserver:selector:name:object:", imp_nc_add);
    cm_objc_registerMethod("NSNotificationCenter", "postNotificationName:object:", imp_nc_post);
    cm_objc_registerMethod("NSNotificationCenter", "removeObserver:", imp_nc_remove);

    cm_objc_registerMethod("NSTimer", "scheduledTimerWithTimeInterval:target:selector:userInfo:repeats:", imp_nstimer_sched);
    cm_objc_registerMethod("NSTimer", "invalidate", imp_nstimer_invalidate);
    cm_objc_registerMethod("NSTimer", "isValid", imp_nstimer_isValid);

    cm_objc_registerMethod("NSBundle", "mainBundle", imp_bundle_main);
    cm_objc_registerMethod("NSBundle", "bundlePath", imp_bundle_path);

    cm_objc_registerMethod("NSFileManager", "defaultManager", imp_fm_default);
    cm_objc_registerMethod("NSFileManager", "fileExistsAtPath:", imp_fm_exists);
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
    DWORD ms = (timeout == ~0ull) ? INFINITE : (DWORD)(timeout / 1000000ull);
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

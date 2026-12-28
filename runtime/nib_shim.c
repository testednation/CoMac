/*
 * Clean-Room NSKeyedUnarchiver & NSNib (.nib / bplist00) Loader (v0.4.0)
 *
 * Implements:
 *   - Full Apple Binary Property List (`bplist00`) parser (null, bool, int, real,
 *     data, ASCII & UTF-16BE strings, UID/CF$UID, arrays, dictionaries)
 *   - `NSKeyedUnarchiver` (unarchiveObjectWithData:, unarchiveObjectWithFile:,
 *     initForReadingWithData:, decodeObjectForKey:, decodeIntegerForKey:,
 *     decodeDoubleForKey:, decodeBoolForKey:, containsValueForKey:, finishDecoding)
 *   - `NSNib` (`initWithNibNamed:bundle:`, `initWithNibData:bundle:`,
 *     `instantiateWithOwner:topLevelObjects:`) & `NSBundle loadNibNamed:owner:topLevelObjects:`
 *   - Instantiates Cocoa widget trees (`NSWindow`, `NSView`, `NSBox`, `NSButton`,
 *     `NSTextField`, `NSSlider`, `NSProgressIndicator`, `NSImageView`, `NSScrollView`,
 *     `NSTableView`) from real Apple `bplist00` keyed archives and wires target/action!
 */

#include "darwin_runtime.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ==================== bplist00 Clean-Room Parser ==================== */

typedef enum bp_type {
    BP_NULL = 0,
    BP_BOOL,
    BP_INT,
    BP_REAL,
    BP_DATA,
    BP_STRING,
    BP_UID,
    BP_ARRAY,
    BP_DICT
} bp_type_t;

typedef struct bp_val bp_val_t;

typedef struct bp_dict_kv {
    bp_val_t *k;
    bp_val_t *v;
} bp_dict_kv_t;

struct bp_val {
    bp_type_t type;
    cm_i64    ival;
    double    dval;
    cm_u64    uid;
    char     *str;
    cm_u8    *data;
    cm_usize  len;
    bp_val_t **arr;
    bp_dict_kv_t *kvs;
};

static cm_u64 bp_read_be(const cm_u8 *p, cm_u32 n) {
    cm_u64 v = 0;
    for (cm_u32 i = 0; i < n; ++i) v = (v << 8) | p[i];
    return v;
}

static void bp_free(bp_val_t *v) {
    if (!v) return;
    if (v->type == BP_STRING) free(v->str);
    else if (v->type == BP_DATA) free(v->data);
    else if (v->type == BP_ARRAY) {
        for (cm_usize i = 0; i < v->len; ++i) bp_free(v->arr[i]);
        free(v->arr);
    } else if (v->type == BP_DICT) {
        for (cm_usize i = 0; i < v->len; ++i) { bp_free(v->kvs[i].k); bp_free(v->kvs[i].v); }
        free(v->kvs);
    }
    free(v);
}

typedef struct bp_ctx {
    const cm_u8 *buf;
    cm_usize     size;
    cm_u32       off_sz;
    cm_u32       ref_sz;
    cm_u64       num_objs;
    cm_u64       top_obj;
    cm_u64       off_tbl;
} bp_ctx_t;

static cm_u64 bp_read_len(const bp_ctx_t *c, cm_usize *pos, cm_u8 low) {
    if (low != 0x0Fu) return low;
    if (*pos >= c->size) return 0;
    cm_u8 m = c->buf[(*pos)++];
    if ((m & 0xF0u) != 0x10u) return 0;
    cm_u32 nbytes = 1u << (m & 0x0Fu);
    if (nbytes > 8 || *pos + nbytes > c->size) return 0;
    cm_u64 len = bp_read_be(c->buf + *pos, nbytes);
    *pos += nbytes;
    return len;
}

static bp_val_t *bp_parse_obj(const bp_ctx_t *c, cm_u64 idx, int depth) {
    if (depth > 32 || idx >= c->num_objs) return NULL;
    cm_u64 ot_pos = c->off_tbl + idx * c->off_sz;
    if (ot_pos + c->off_sz > c->size) return NULL;
    cm_usize pos = (cm_usize)bp_read_be(c->buf + ot_pos, c->off_sz);
    if (pos >= c->size) return NULL;

    cm_u8 marker = c->buf[pos++];
    cm_u8 hi = marker & 0xF0u;
    cm_u8 lo = marker & 0x0Fu;

    bp_val_t *v = (bp_val_t *)calloc(1, sizeof(bp_val_t));
    if (!v) return NULL;

    if (marker == 0x00u) { v->type = BP_NULL; return v; }
    if (marker == 0x08u) { v->type = BP_BOOL; v->ival = 0; return v; }
    if (marker == 0x09u) { v->type = BP_BOOL; v->ival = 1; return v; }

    if (hi == 0x10u) { /* Int */
        cm_u32 nb = 1u << lo;
        if (nb > 8 || pos + nb > c->size) { free(v); return NULL; }
        cm_u64 raw = bp_read_be(c->buf + pos, nb);
        v->type = BP_INT;
        if (nb == 1) v->ival = (cm_i8)raw;
        else if (nb == 2) v->ival = (cm_i16)raw;
        else if (nb == 4) v->ival = (cm_i32)raw;
        else v->ival = (cm_i64)raw;
        v->dval = (double)v->ival;
        return v;
    }
    if (hi == 0x20u) { /* Real */
        cm_u32 nb = 1u << lo;
        if ((nb != 4 && nb != 8) || pos + nb > c->size) { free(v); return NULL; }
        v->type = BP_REAL;
        if (nb == 4) {
            cm_u32 u = (cm_u32)bp_read_be(c->buf + pos, 4);
            float f = 0.0f; memcpy(&f, &u, 4);
            v->dval = (double)f;
        } else {
            cm_u64 u = bp_read_be(c->buf + pos, 8);
            double d = 0.0; memcpy(&d, &u, 8);
            v->dval = d;
        }
        v->ival = (cm_i64)v->dval;
        return v;
    }
    if (hi == 0x40u) { /* Data */
        cm_u64 n = bp_read_len(c, &pos, lo);
        if (pos + n > c->size || n > (16u * 1024u * 1024u)) { free(v); return NULL; }
        v->type = BP_DATA;
        v->len = (cm_usize)n;
        v->data = (cm_u8 *)malloc(v->len + 1);
        if (v->data) { memcpy(v->data, c->buf + pos, v->len); v->data[v->len] = 0; }
        return v;
    }
    if (hi == 0x50u) { /* ASCII string */
        cm_u64 n = bp_read_len(c, &pos, lo);
        if (pos + n > c->size || n > (4u * 1024u * 1024u)) { free(v); return NULL; }
        v->type = BP_STRING;
        v->len = (cm_usize)n;
        v->str = (char *)malloc(v->len + 1);
        if (v->str) { memcpy(v->str, c->buf + pos, v->len); v->str[v->len] = '\0'; }
        return v;
    }
    if (hi == 0x60u) { /* UTF-16BE string -> UTF-8 */
        cm_u64 n = bp_read_len(c, &pos, lo);
        if (pos + n * 2 > c->size || n > (1u * 1024u * 1024u)) { free(v); return NULL; }
        v->type = BP_STRING;
        v->str = (char *)malloc((cm_usize)n * 3 + 1);
        cm_usize out = 0;
        for (cm_u64 i = 0; i < n && v->str; ++i) {
            cm_u16 ch = (cm_u16)bp_read_be(c->buf + pos + (cm_usize)i * 2, 2);
            if (ch < 0x80u) v->str[out++] = (char)ch;
            else if (ch < 0x800u) {
                v->str[out++] = (char)(0xC0u | (ch >> 6));
                v->str[out++] = (char)(0x80u | (ch & 0x3Fu));
            } else {
                v->str[out++] = (char)(0xE0u | (ch >> 12));
                v->str[out++] = (char)(0x80u | ((ch >> 6) & 0x3Fu));
                v->str[out++] = (char)(0x80u | (ch & 0x3Fu));
            }
        }
        if (v->str) v->str[out] = '\0';
        v->len = out;
        return v;
    }
    if (hi == 0x80u) { /* UID (CF$UID) */
        cm_u32 nb = (cm_u32)lo + 1u;
        if (nb > 8 || pos + nb > c->size) { free(v); return NULL; }
        v->type = BP_UID;
        v->uid = bp_read_be(c->buf + pos, nb);
        return v;
    }
    if (hi == 0xA0u) { /* Array */
        cm_u64 n = bp_read_len(c, &pos, lo);
        if (n > 65536 || pos + n * c->ref_sz > c->size) { free(v); return NULL; }
        v->type = BP_ARRAY;
        v->len = (cm_usize)n;
        v->arr = (bp_val_t **)calloc(v->len ? v->len : 1, sizeof(bp_val_t *));
        for (cm_usize i = 0; i < v->len; ++i) {
            cm_u64 ref = bp_read_be(c->buf + pos + i * c->ref_sz, c->ref_sz);
            v->arr[i] = bp_parse_obj(c, ref, depth + 1);
        }
        return v;
    }
    if (hi == 0xD0u) { /* Dictionary */
        cm_u64 n = bp_read_len(c, &pos, lo);
        if (n > 65536 || pos + n * 2 * c->ref_sz > c->size) { free(v); return NULL; }
        v->type = BP_DICT;
        v->len = (cm_usize)n;
        v->kvs = (bp_dict_kv_t *)calloc(v->len ? v->len : 1, sizeof(bp_dict_kv_t));
        cm_usize vals_off = pos + (cm_usize)n * c->ref_sz;
        for (cm_usize i = 0; i < v->len; ++i) {
            cm_u64 kr = bp_read_be(c->buf + pos + i * c->ref_sz, c->ref_sz);
            cm_u64 vr = bp_read_be(c->buf + vals_off + i * c->ref_sz, c->ref_sz);
            v->kvs[i].k = bp_parse_obj(c, kr, depth + 1);
            v->kvs[i].v = bp_parse_obj(c, vr, depth + 1);
        }
        return v;
    }

    free(v);
    return NULL;
}

static bp_val_t *bp_parse_buffer(const cm_u8 *buf, cm_usize size) {
    if (!buf || size < 40 || memcmp(buf, "bplist00", 8) != 0) return NULL;
    const cm_u8 *tr = buf + size - 32;
    bp_ctx_t c;
    c.buf = buf;
    c.size = size - 32;
    c.off_sz = tr[6];
    c.ref_sz = tr[7];
    c.num_objs = bp_read_be(tr + 8, 8);
    c.top_obj  = bp_read_be(tr + 16, 8);
    c.off_tbl  = bp_read_be(tr + 24, 8);
    if (c.off_sz == 0 || c.off_sz > 8 || c.ref_sz == 0 || c.ref_sz > 8) return NULL;
    if (c.off_tbl >= c.size || c.num_objs == 0 || c.num_objs > 131072) return NULL;
    return bp_parse_obj(&c, c.top_obj, 0);
}

static bp_val_t *bp_dict_get(const bp_val_t *dict, const char *key) {
    if (!dict || dict->type != BP_DICT || !key) return NULL;
    for (cm_usize i = 0; i < dict->len; ++i) {
        if (dict->kvs[i].k && dict->kvs[i].k->type == BP_STRING &&
            dict->kvs[i].k->str && strcmp(dict->kvs[i].k->str, key) == 0) {
            return dict->kvs[i].v;
        }
    }
    return NULL;
}

static const bp_val_t *ka_resolve_uid(const bp_val_t *objects_arr, const bp_val_t *v) {
    if (!objects_arr || objects_arr->type != BP_ARRAY || !v) return v;
    if (v->type == BP_UID && v->uid < objects_arr->len) {
        return objects_arr->arr[v->uid];
    }
    if (v->type == BP_DICT) {
        bp_val_t *u = bp_dict_get(v, "CF$UID");
        if (u && (u->type == BP_INT || u->type == BP_UID)) {
            cm_u64 idx = (u->type == BP_UID) ? u->uid : (cm_u64)u->ival;
            if (idx < objects_arr->len) return objects_arr->arr[idx];
        }
    }
    return v;
}

static const char *ka_classname(const bp_val_t *objects_arr, const bp_val_t *obj) {
    if (!obj || obj->type != BP_DICT) return NULL;
    const bp_val_t *cls = ka_resolve_uid(objects_arr, bp_dict_get(obj, "$class"));
    if (!cls || cls->type != BP_DICT) return NULL;
    const bp_val_t *cn = ka_resolve_uid(objects_arr, bp_dict_get(cls, "$classname"));
    return (cn && cn->type == BP_STRING) ? cn->str : NULL;
}

static cm_id make_nsstr(const char *s) {
    return cm_objc_msgSend(cm_objc_getClass("NSString"),
                           cm_sel_registerName("stringWithUTF8String:"),
                           (cm_usize)(s ? s : ""), 0, 0, 0);
}

static int parse_nsrect_str(const char *s, double rect[4]) {
    if (!s) return 0;
    double x = 0, y = 0, w = 0, h = 0;
    if (sscanf(s, "{{%lf, %lf}, {%lf, %lf}}", &x, &y, &w, &h) == 4 ||
        sscanf(s, "{{%lf,%lf},{%lf,%lf}}", &x, &y, &w, &h) == 4) {
        rect[0] = x; rect[1] = y; rect[2] = w; rect[3] = h;
        return 1;
    }
    return 0;
}

static cm_id ka_materialize(const bp_val_t *objs, const bp_val_t *node, cm_id owner, int depth) {
    if (!node || depth > 24) return NULL;
    node = ka_resolve_uid(objs, node);
    if (!node) return NULL;

    if (node->type == BP_STRING) {
        if (node->str && strcmp(node->str, "$null") == 0) return NULL;
        return make_nsstr(node->str);
    }
    if (node->type == BP_INT) {
        return cm_objc_msgSend(cm_objc_getClass("NSNumber"),
                               cm_sel_registerName("numberWithLongLong:"), (cm_usize)node->ival, 0, 0, 0);
    }
    if (node->type == BP_BOOL) {
        return cm_objc_msgSend(cm_objc_getClass("NSNumber"),
                               cm_sel_registerName("numberWithBool:"), (cm_usize)node->ival, 0, 0, 0);
    }
    if (node->type == BP_REAL) {
        objc_call_extra_t ex;
        memset(&ex, 0, sizeof(ex));
        ex.fp[0] = node->dval;
        return cm_objc_msgSend_sysv(cm_objc_getClass("NSNumber"),
                                    cm_sel_registerName("numberWithDouble:"), 0, 0, 0, &ex);
    }
    if (node->type == BP_DATA) {
        return cm_objc_msgSend(cm_objc_getClass("NSData"),
                               cm_sel_registerName("dataWithBytes:length:"),
                               (cm_usize)node->data, node->len, 0, 0);
    }
    if (node->type == BP_ARRAY) {
        cm_id marr = cm_objc_msgSend(cm_objc_getClass("NSMutableArray"),
                                     cm_sel_registerName("array"), 0, 0, 0, 0);
        for (cm_usize i = 0; i < node->len; ++i) {
            cm_id item = ka_materialize(objs, node->arr[i], owner, depth + 1);
            if (item) cm_objc_msgSend(marr, cm_sel_registerName("addObject:"), (cm_usize)item, 0, 0, 0);
        }
        return marr;
    }
    if (node->type != BP_DICT) return NULL;

    const char *cname = ka_classname(objs, node);
    if (!cname) {
        /* Plain keyed dictionary */
        cm_id mdict = cm_objc_msgSend(cm_objc_getClass("NSMutableDictionary"),
                                      cm_sel_registerName("dictionary"), 0, 0, 0, 0);
        for (cm_usize i = 0; i < node->len; ++i) {
            if (!node->kvs[i].k || node->kvs[i].k->type != BP_STRING) continue;
            cm_id k = make_nsstr(node->kvs[i].k->str);
            cm_id v = ka_materialize(objs, node->kvs[i].v, owner, depth + 1);
            if (k && v) cm_objc_msgSend(mdict, cm_sel_registerName("setObject:forKey:"), (cm_usize)v, (cm_usize)k, 0, 0);
        }
        return mdict;
    }

    if (strcmp(cname, "NSString") == 0 || strcmp(cname, "NSMutableString") == 0) {
        const bp_val_t *s = ka_resolve_uid(objs, bp_dict_get(node, "NS.string"));
        return make_nsstr((s && s->type == BP_STRING) ? s->str : "");
    }
    if (strcmp(cname, "NSArray") == 0 || strcmp(cname, "NSMutableArray") == 0) {
        const bp_val_t *arr = ka_resolve_uid(objs, bp_dict_get(node, "NS.objects"));
        return ka_materialize(objs, arr, owner, depth + 1);
    }
    if (strcmp(cname, "NSDictionary") == 0 || strcmp(cname, "NSMutableDictionary") == 0) {
        const bp_val_t *keys = ka_resolve_uid(objs, bp_dict_get(node, "NS.keys"));
        const bp_val_t *vals = ka_resolve_uid(objs, bp_dict_get(node, "NS.objects"));
        cm_id mdict = cm_objc_msgSend(cm_objc_getClass("NSMutableDictionary"),
                                      cm_sel_registerName("dictionary"), 0, 0, 0, 0);
        if (keys && vals && keys->type == BP_ARRAY && vals->type == BP_ARRAY) {
            cm_usize n = (keys->len < vals->len) ? keys->len : vals->len;
            for (cm_usize i = 0; i < n; ++i) {
                cm_id k = ka_materialize(objs, keys->arr[i], owner, depth + 1);
                cm_id v = ka_materialize(objs, vals->arr[i], owner, depth + 1);
                if (k && v) cm_objc_msgSend(mdict, cm_sel_registerName("setObject:forKey:"), (cm_usize)v, (cm_usize)k, 0, 0);
            }
        }
        return mdict;
    }

    /* Cocoa NIB UI Objects! */
    double rect[4] = { 0.0, 0.0, 400.0, 280.0 };
    const bp_val_t *fval = ka_resolve_uid(objs, bp_dict_get(node, "NSFrame"));
    if (fval && fval->type == BP_STRING) parse_nsrect_str(fval->str, rect);
    else {
        const bp_val_t *wrect = ka_resolve_uid(objs, bp_dict_get(node, "NSWindowRect"));
        if (wrect && wrect->type == BP_STRING) parse_nsrect_str(wrect->str, rect);
    }

    if (strcmp(cname, "NSWindowTemplate") == 0 || strcmp(cname, "NSWindow") == 0) {
        cm_id win = cm_objc_msgSend(cm_objc_getClass("NSWindow"), cm_sel_registerName("alloc"), 0, 0, 0, 0);
        win = cm_objc_msgSend_ex(win, cm_sel_registerName("initWithContentRect:styleMask:backing:defer:"),
                                 15, 2, 0, rect);
        const bp_val_t *t = ka_resolve_uid(objs, bp_dict_get(node, "NSWindowTitle"));
        if (!t) t = ka_resolve_uid(objs, bp_dict_get(node, "NSTitle"));
        if (t && t->type == BP_STRING) {
            cm_objc_msgSend(win, cm_sel_registerName("setTitle:"), (cm_usize)make_nsstr(t->str), 0, 0, 0);
        }
        cm_id cv = cm_objc_msgSend(win, cm_sel_registerName("contentView"), 0, 0, 0, 0);
        const bp_val_t *subs = ka_resolve_uid(objs, bp_dict_get(node, "NSSubviews"));
        if (subs && subs->type == BP_DICT) subs = ka_resolve_uid(objs, bp_dict_get(subs, "NS.objects"));
        if (subs && subs->type == BP_ARRAY) {
            for (cm_usize i = 0; i < subs->len; ++i) {
                cm_id child = ka_materialize(objs, subs->arr[i], owner, depth + 1);
                if (child) cm_objc_msgSend(cv, cm_sel_registerName("addSubview:"), (cm_usize)child, 0, 0, 0);
            }
        }
        cm_objc_msgSend(win, cm_sel_registerName("makeKeyAndOrderFront:"), 0, 0, 0, 0);
        return win;
    }

    cm_id cls = cm_objc_getClass(cname);
    if (cls && cm_objc_isKindOfClassName(cls, "NSView")) {
        cm_id v = cm_objc_msgSend(cls, cm_sel_registerName("alloc"), 0, 0, 0, 0);
        v = cm_objc_msgSend_ex(v, cm_sel_registerName("initWithFrame:"), 0, 0, 0, rect);

        const bp_val_t *txt = ka_resolve_uid(objs, bp_dict_get(node, "NSTitle"));
        if (!txt) txt = ka_resolve_uid(objs, bp_dict_get(node, "NSString"));
        if (!txt) txt = ka_resolve_uid(objs, bp_dict_get(node, "NSStringValue"));
        if (txt && txt->type == BP_STRING) {
            cm_SEL s = cm_objc_isKindOfClassName(v, "NSButton") || cm_objc_isKindOfClassName(v, "NSBox")
                           ? cm_sel_registerName("setTitle:")
                           : cm_sel_registerName("setStringValue:");
            cm_objc_msgSend(v, s, (cm_usize)make_nsstr(txt->str), 0, 0, 0);
        }
        const bp_val_t *al = ka_resolve_uid(objs, bp_dict_get(node, "NSAlignment"));
        if (al && al->type == BP_INT) {
            cm_objc_msgSend(v, cm_sel_registerName("setAlignment:"), (cm_usize)al->ival, 0, 0, 0);
        }
        const bp_val_t *bz = ka_resolve_uid(objs, bp_dict_get(node, "NSBezeled"));
        if (bz && (bz->type == BP_BOOL || bz->type == BP_INT)) {
            cm_objc_msgSend(v, cm_sel_registerName("setBezeled:"), (cm_usize)(bz->ival ? 1 : 0), 0, 0, 0);
        }
        const bp_val_t *db = ka_resolve_uid(objs, bp_dict_get(node, "NSDrawsBackground"));
        if (db && (db->type == BP_BOOL || db->type == BP_INT)) {
            cm_objc_msgSend(v, cm_sel_registerName("setDrawsBackground:"), (cm_usize)(db->ival ? 1 : 0), 0, 0, 0);
        }
        const bp_val_t *ed = ka_resolve_uid(objs, bp_dict_get(node, "NSEditable"));
        if (ed && (ed->type == BP_BOOL || ed->type == BP_INT)) {
            cm_objc_msgSend(v, cm_sel_registerName("setEditable:"), (cm_usize)(ed->ival ? 1 : 0), 0, 0, 0);
        }
        const bp_val_t *val = ka_resolve_uid(objs, bp_dict_get(node, "NSDoubleValue"));
        if (val && (val->type == BP_REAL || val->type == BP_INT)) {
            objc_call_extra_t ex; memset(&ex, 0, sizeof(ex));
            ex.fp[0] = (val->type == BP_REAL) ? val->dval : (double)val->ival;
            cm_objc_msgSend_sysv(v, cm_sel_registerName("setDoubleValue:"), 0, 0, 0, &ex);
        }
        const bp_val_t *act = ka_resolve_uid(objs, bp_dict_get(node, "NSAction"));
        if (act && act->type == BP_STRING && owner) {
            cm_objc_msgSend(v, cm_sel_registerName("setTarget:"), (cm_usize)owner, 0, 0, 0);
            cm_objc_msgSend(v, cm_sel_registerName("setAction:"), (cm_usize)cm_sel_registerName(act->str), 0, 0, 0);
        }
        const bp_val_t *subs = ka_resolve_uid(objs, bp_dict_get(node, "NSSubviews"));
        if (subs && subs->type == BP_DICT) subs = ka_resolve_uid(objs, bp_dict_get(subs, "NS.objects"));
        if (subs && subs->type == BP_ARRAY) {
            for (cm_usize i = 0; i < subs->len; ++i) {
                cm_id child = ka_materialize(objs, subs->arr[i], owner, depth + 1);
                if (child) cm_objc_msgSend(v, cm_sel_registerName("addSubview:"), (cm_usize)child, 0, 0, 0);
            }
        }
        return v;
    }

    return NULL;
}

/* ==================== NSKeyedUnarchiver ObjC Class ==================== */

typedef struct unarchiver_data {
    bp_val_t       *root_plist;
    const bp_val_t *objects_arr;
    const bp_val_t *top_dict;
} unarchiver_data_t;

static cm_id unarchive_buffer(const cm_u8 *buf, cm_usize len, cm_id owner) {
    bp_val_t *root = bp_parse_buffer(buf, len);
    if (!root) return NULL;
    cm_id result = NULL;
    if (root->type == BP_DICT) {
        const bp_val_t *objs = bp_dict_get(root, "$objects");
        const bp_val_t *top  = bp_dict_get(root, "$top");
        if (objs && objs->type == BP_ARRAY && top && top->type == BP_DICT) {
            const bp_val_t *rnode = bp_dict_get(top, "root");
            if (!rnode && top->len > 0) rnode = top->kvs[0].v;
            result = ka_materialize(objs, rnode, owner, 0);
        } else {
            result = ka_materialize(NULL, root, owner, 0);
        }
    } else {
        result = ka_materialize(NULL, root, owner, 0);
    }
    bp_free(root);
    return result;
}

static cm_u8 *read_file_bytes(const char *path, cm_usize *out_len) {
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
    if (out_len) *out_len = got;
    return buf;
}

static cm_id imp_ku_unarchiveData(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)self; (void)_cmd; (void)a1; (void)a2; (void)a3;
    cm_id nsdata = (cm_id)a0;
    if (!nsdata) return NULL;
    const cm_u8 *bytes = (const cm_u8 *)cm_objc_msgSend(nsdata, cm_sel_registerName("bytes"), 0, 0, 0, 0);
    cm_usize len = (cm_usize)cm_objc_msgSend(nsdata, cm_sel_registerName("length"), 0, 0, 0, 0);
    return unarchive_buffer(bytes, len, NULL);
}

static cm_id imp_ku_unarchiveFile(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)self; (void)_cmd; (void)a1; (void)a2; (void)a3;
    const char *path = cm_objc_stringUTF8((cm_id)a0);
    cm_usize len = 0;
    cm_u8 *buf = read_file_bytes(path, &len);
    if (!buf) return NULL;
    cm_id res = unarchive_buffer(buf, len, NULL);
    free(buf);
    return res;
}

static cm_id imp_ku_initData(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a1; (void)a2; (void)a3;
    unarchiver_data_t *ud = (unarchiver_data_t *)cm_objc_instancePayload(self);
    cm_id nsdata = (cm_id)a0;
    if (!ud || !nsdata) return NULL;
    const cm_u8 *bytes = (const cm_u8 *)cm_objc_msgSend(nsdata, cm_sel_registerName("bytes"), 0, 0, 0, 0);
    cm_usize len = (cm_usize)cm_objc_msgSend(nsdata, cm_sel_registerName("length"), 0, 0, 0, 0);
    ud->root_plist = bp_parse_buffer(bytes, len);
    if (!ud->root_plist) return NULL;
    ud->objects_arr = bp_dict_get(ud->root_plist, "$objects");
    ud->top_dict = bp_dict_get(ud->root_plist, "$top");
    if (!ud->top_dict) ud->top_dict = ud->root_plist;
    return self;
}

static cm_id imp_ku_decodeObj(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a1; (void)a2; (void)a3;
    unarchiver_data_t *ud = (unarchiver_data_t *)cm_objc_instancePayload(self);
    if (!ud || !ud->top_dict) return NULL;
    const bp_val_t *v = bp_dict_get(ud->top_dict, cm_objc_stringUTF8((cm_id)a0));
    return ka_materialize(ud->objects_arr, v, NULL, 0);
}

static cm_id imp_ku_decodeInt(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a1; (void)a2; (void)a3;
    unarchiver_data_t *ud = (unarchiver_data_t *)cm_objc_instancePayload(self);
    if (!ud || !ud->top_dict) return (cm_id)0;
    const bp_val_t *v = ka_resolve_uid(ud->objects_arr, bp_dict_get(ud->top_dict, cm_objc_stringUTF8((cm_id)a0)));
    return (cm_id)(cm_isize)((v && (v->type == BP_INT || v->type == BP_BOOL)) ? v->ival : 0);
}

static cm_id imp_ku_decodeDouble(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a1; (void)a2; (void)a3;
    unarchiver_data_t *ud = (unarchiver_data_t *)cm_objc_instancePayload(self);
    double d = 0.0;
    if (ud && ud->top_dict) {
        const bp_val_t *v = ka_resolve_uid(ud->objects_arr, bp_dict_get(ud->top_dict, cm_objc_stringUTF8((cm_id)a0)));
        if (v) d = (v->type == BP_REAL) ? v->dval : (double)v->ival;
    }
    cm_objc_set_return_double(d);
    return NULL;
}

static cm_id imp_ku_contains(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a1; (void)a2; (void)a3;
    unarchiver_data_t *ud = (unarchiver_data_t *)cm_objc_instancePayload(self);
    if (!ud || !ud->top_dict) return (cm_id)0;
    return (cm_id)(cm_usize)(bp_dict_get(ud->top_dict, cm_objc_stringUTF8((cm_id)a0)) != NULL ? 1 : 0);
}

static cm_id imp_ku_finish(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a0; (void)a1; (void)a2; (void)a3;
    unarchiver_data_t *ud = (unarchiver_data_t *)cm_objc_instancePayload(self);
    if (ud && ud->root_plist) { bp_free(ud->root_plist); ud->root_plist = NULL; ud->top_dict = NULL; }
    return NULL;
}

/* ==================== NSNib & NSBundle loadNibNamed: ==================== */

typedef struct nib_data {
    cm_u8   *bytes;
    cm_usize len;
    char     path[512];
} nib_data_t;

static int resolve_nib_path(const char *nib_name, char *out, cm_usize out_sz) {
    if (!nib_name || !out) return 0;
    if (darwin_access(nib_name, 0) == 0) { snprintf(out, out_sz, "%s", nib_name); return 1; }
    if (g_coxnu && g_coxnu->active_image && g_coxnu->active_image->exec_path[0]) {
        /* .../MyApp.app/Contents/MacOS/MyApp -> .../MyApp.app/Contents/Resources/<nib_name>.nib */
        char base[COMAC_MAX_PATH];
        snprintf(base, sizeof(base), "%s", g_coxnu->active_image->exec_path);
        for (int strip = 0; strip < 2; ++strip) {
            char *sep = strrchr(base, '\\');
            char *sep2 = strrchr(base, '/');
            if (sep2 > sep) sep = sep2;
            if (sep) *sep = '\0';
        }
        snprintf(out, out_sz, "%s/Resources/%s.nib", base, nib_name);
        if (darwin_access(out, 0) == 0) return 1;
        snprintf(out, out_sz, "%s/Resources/%s", base, nib_name);
        if (darwin_access(out, 0) == 0) return 1;
    }
    snprintf(out, out_sz, "%s.nib", nib_name);
    return (darwin_access(out, 0) == 0);
}

static cm_id imp_nib_initNamed(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a1; (void)a2; (void)a3;
    nib_data_t *nd = (nib_data_t *)cm_objc_instancePayload(self);
    if (!nd) return NULL;
    if (!resolve_nib_path(cm_objc_stringUTF8((cm_id)a0), nd->path, sizeof(nd->path))) return NULL;
    nd->bytes = read_file_bytes(nd->path, &nd->len);
    return nd->bytes ? self : NULL;
}

static cm_id imp_nib_initData(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a1; (void)a2; (void)a3;
    nib_data_t *nd = (nib_data_t *)cm_objc_instancePayload(self);
    cm_id nsdata = (cm_id)a0;
    if (!nd || !nsdata) return NULL;
    const cm_u8 *b = (const cm_u8 *)cm_objc_msgSend(nsdata, cm_sel_registerName("bytes"), 0, 0, 0, 0);
    cm_usize l = (cm_usize)cm_objc_msgSend(nsdata, cm_sel_registerName("length"), 0, 0, 0, 0);
    if (!b || l == 0) return NULL;
    nd->bytes = (cm_u8 *)malloc(l);
    if (!nd->bytes) return NULL;
    memcpy(nd->bytes, b, l);
    nd->len = l;
    return self;
}

static cm_id imp_nib_instantiate(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)_cmd; (void)a2; (void)a3;
    nib_data_t *nd = (nib_data_t *)cm_objc_instancePayload(self);
    if (!nd || !nd->bytes) return (cm_id)0;
    cm_id root_obj = unarchive_buffer(nd->bytes, nd->len, (cm_id)a0);
    if (!root_obj) return (cm_id)0;
    if (a1) {
        cm_id *out_top = (cm_id *)a1;
        *out_top = cm_objc_msgSend(cm_objc_getClass("NSArray"),
                                   cm_sel_registerName("arrayWithObject:"), (cm_usize)root_obj, 0, 0, 0);
    }
    return (cm_id)1;
}

static cm_id imp_bundle_loadNib(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)self; (void)_cmd; (void)a3;
    cm_id nib = cm_objc_msgSend(cm_objc_getClass("NSNib"), cm_sel_registerName("alloc"), 0, 0, 0, 0);
    nib = cm_objc_msgSend(nib, cm_sel_registerName("initWithNibNamed:bundle:"), a0, (cm_usize)self, 0, 0);
    if (!nib) return (cm_id)0;
    return cm_objc_msgSend(nib, cm_sel_registerName("instantiateWithOwner:topLevelObjects:"), a1, a2, 0, 0);
}

void nib_register_objc_classes(void) {
    cm_objc_registerMethod("NSKeyedUnarchiver", "unarchiveObjectWithData:", imp_ku_unarchiveData);
    cm_objc_registerMethod("NSKeyedUnarchiver", "unarchiveObjectWithFile:", imp_ku_unarchiveFile);
    cm_objc_registerMethod("NSKeyedUnarchiver", "initForReadingWithData:", imp_ku_initData);
    cm_objc_registerMethod("NSKeyedUnarchiver", "initForReadingFromData:error:", imp_ku_initData);
    cm_objc_registerMethod("NSKeyedUnarchiver", "decodeObjectForKey:", imp_ku_decodeObj);
    cm_objc_registerMethod("NSKeyedUnarchiver", "decodeIntForKey:", imp_ku_decodeInt);
    cm_objc_registerMethod("NSKeyedUnarchiver", "decodeIntegerForKey:", imp_ku_decodeInt);
    cm_objc_registerMethod("NSKeyedUnarchiver", "decodeBoolForKey:", imp_ku_decodeInt);
    cm_objc_registerMethod("NSKeyedUnarchiver", "decodeDoubleForKey:", imp_ku_decodeDouble);
    cm_objc_registerMethod("NSKeyedUnarchiver", "containsValueForKey:", imp_ku_contains);
    cm_objc_registerMethod("NSKeyedUnarchiver", "finishDecoding", imp_ku_finish);

    cm_objc_registerMethod("NSNib", "initWithNibNamed:bundle:", imp_nib_initNamed);
    cm_objc_registerMethod("NSNib", "initWithNibData:bundle:", imp_nib_initData);
    cm_objc_registerMethod("NSNib", "instantiateWithOwner:topLevelObjects:", imp_nib_instantiate);

    cm_objc_registerMethod("NSBundle", "loadNibNamed:owner:topLevelObjects:", imp_bundle_loadNib);
}

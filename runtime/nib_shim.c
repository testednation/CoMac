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
    if (sscanf(s, "{%lf, %lf}", &w, &h) == 2 || sscanf(s, "{%lf,%lf}", &w, &h) == 2) {
        rect[0] = 0.0; rect[1] = 0.0; rect[2] = w; rect[3] = h;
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

/* ==================== Apple bplist00 NSIBObjectData NIB Instantiator ==================== */

static cm_id bplist_ib_instantiate(const bp_val_t *objs, const bp_val_t *ibdata, cm_id owner, cm_id *out_top_arr) {
    if (!objs || objs->type != BP_ARRAY || objs->len == 0 || !ibdata || ibdata->type != BP_DICT) return NULL;
    cm_usize n = objs->len;
    cm_id *insts = (cm_id *)calloc(n, sizeof(cm_id));
    if (!insts) return NULL;

    cm_id top_arr = cm_objc_msgSend(cm_objc_getClass("NSMutableArray"), cm_sel_registerName("array"), 0, 0, 0, 0);
    cm_id main_win = NULL;
    cm_id main_menu = NULL;

    cm_u64 root_uid = (cm_u64)-1;
    const bp_val_t *rv = bp_dict_get(ibdata, "NSRoot");
    if (rv && rv->type == BP_UID && rv->uid < n) {
        root_uid = rv->uid;
        if (owner) insts[root_uid] = owner;
    }

    /* Pass 1: Instantiate windows, views, custom objects, and menus */
    for (cm_usize i = 0; i < n; ++i) {
        if (insts[i]) continue;
        const bp_val_t *node = objs->arr[i];
        if (!node || node->type != BP_DICT) continue;
        const char *cn = ka_classname(objs, node);
        if (!cn || !cn[0]) continue;

        if (strcmp(cn, "NSCustomObject") == 0) {
            const bp_val_t *cnv = ka_resolve_uid(objs, bp_dict_get(node, "NSClassName"));
            const char *cname = (cnv && cnv->type == BP_STRING && cnv->str) ? cnv->str : "";
            if (i == root_uid && owner) {
                insts[i] = owner;
            } else if (cname[0] && strcmp(cname, "NSApplication") != 0 &&
                       strcmp(cname, "NSFontManager") != 0 &&
                       strcmp(cname, "NSObject") != 0 &&
                       strcmp(cname, "FirstResponder") != 0) {
                cm_id cls = cm_objc_getClass(cname);
                if (cls) {
                    cm_id obj = cm_objc_msgSend(cls, cm_sel_registerName("alloc"), 0, 0, 0, 0);
                    obj = cm_objc_msgSend(obj, cm_sel_registerName("init"), 0, 0, 0, 0);
                    insts[i] = obj;
                    if (obj && top_arr) {
                        cm_objc_msgSend(top_arr, cm_sel_registerName("addObject:"), (cm_usize)obj, 0, 0, 0);
                    }
                }
            }
        } else if (strcmp(cn, "NSWindowTemplate") == 0) {
            double rect[4] = { 60.0, 60.0, 960.0, 600.0 };
            const bp_val_t *wr = ka_resolve_uid(objs, bp_dict_get(node, "NSWindowRect"));
            if (wr && wr->type == BP_STRING && wr->str) parse_nsrect_str(wr->str, rect);
            if (rect[2] < 200.0) rect[2] = 960.0;
            if (rect[3] < 160.0) rect[3] = 600.0;
            const bp_val_t *wc = ka_resolve_uid(objs, bp_dict_get(node, "NSWindowClass"));
            const char *wcls_name = (wc && wc->type == BP_STRING && wc->str && wc->str[0]) ? wc->str : "NSWindow";
            cm_id wcls = cm_objc_getClass(wcls_name);
            if (!wcls) wcls = cm_objc_getClass("NSWindow");
            cm_id w = cm_objc_msgSend(wcls, cm_sel_registerName("alloc"), 0, 0, 0, 0);
            w = cm_objc_msgSend_ex(w, cm_sel_registerName("initWithContentRect:styleMask:backing:defer:"),
                                   15, 2, 0, rect);
            if (w) {
                const bp_val_t *wt = ka_resolve_uid(objs, bp_dict_get(node, "NSWindowTitle"));
                const char *title = (wt && wt->type == BP_STRING && wt->str && wt->str[0]) ? wt->str : "Window";
                cm_objc_msgSend(w, cm_sel_registerName("setTitle:"), (cm_usize)make_nsstr(title), 0, 0, 0);
                insts[i] = w;
                if (!main_win) main_win = w;
                if (top_arr) cm_objc_msgSend(top_arr, cm_sel_registerName("addObject:"), (cm_usize)w, 0, 0, 0);
                const bp_val_t *wv = bp_dict_get(node, "NSWindowView");
                if (wv && wv->type == BP_UID && wv->uid < n) {
                    cm_id cv = cm_objc_msgSend(w, cm_sel_registerName("contentView"), 0, 0, 0, 0);
                    if (cv) insts[wv->uid] = cv;
                }
            }
        } else if (strcmp(cn, "NSClassSwapper") == 0 || strcmp(cn, "NSCustomView") == 0) {
            const bp_val_t *cnv = ka_resolve_uid(objs, bp_dict_get(node, "NSClassName"));
            const bp_val_t *ocv = ka_resolve_uid(objs, bp_dict_get(node, "NSOriginalClassName"));
            const char *cname = (cnv && cnv->type == BP_STRING && cnv->str && cnv->str[0]) ? cnv->str
                              : ((ocv && ocv->type == BP_STRING && ocv->str && ocv->str[0]) ? ocv->str : "NSView");
            cm_id cls = cm_objc_getClass(cname);
            if (!cls && ocv && ocv->type == BP_STRING && ocv->str) cls = cm_objc_getClass(ocv->str);
            if (!cls) cls = cm_objc_getClass("NSView");
            double rect[4] = { 0.0, 0.0, 480.0, 480.0 };
            const bp_val_t *fv = ka_resolve_uid(objs, bp_dict_get(node, "NSFrame"));
            if (!fv) fv = ka_resolve_uid(objs, bp_dict_get(node, "NSFrameSize"));
            if (fv && fv->type == BP_STRING && fv->str) parse_nsrect_str(fv->str, rect);
            cm_id obj = cm_objc_msgSend(cls, cm_sel_registerName("alloc"), 0, 0, 0, 0);
            if (cm_objc_isKindOfClassName(cls, "NSView")) {
                obj = cm_objc_msgSend_ex(obj, cm_sel_registerName("initWithFrame:"), 0, 0, 0, rect);
            } else {
                obj = cm_objc_msgSend(obj, cm_sel_registerName("init"), 0, 0, 0, 0);
            }
            insts[i] = obj;
        } else if (strcmp(cn, "NSMenu") == 0) {
            cm_id m = cm_objc_allocInstance("NSMenu", 32);
            insts[i] = m;
            if (!main_menu) main_menu = m;
            if (m && top_arr && m == main_menu) {
                cm_objc_msgSend(top_arr, cm_sel_registerName("addObject:"), (cm_usize)m, 0, 0, 0);
            }
        } else if (strcmp(cn, "NSMenuItem") == 0) {
            insts[i] = cm_objc_allocInstance("NSMenuItem", 32);
        } else if (strcmp(cn, "NSToolbar") == 0 || strcmp(cn, "WebPreferences") == 0 ||
                   strcmp(cn, "NSLayoutConstraint") == 0 || strcmp(cn, "NSTextStorage") == 0 ||
                   strcmp(cn, "NSTextContainer") == 0 || strcmp(cn, "NSLayoutManager") == 0) {
            cm_id cls = cm_objc_getClass(cn);
            if (cls) {
                cm_id obj = cm_objc_msgSend(cls, cm_sel_registerName("alloc"), 0, 0, 0, 0);
                obj = cm_objc_msgSend(obj, cm_sel_registerName("init"), 0, 0, 0, 0);
                insts[i] = obj;
            }
        } else {
            cm_id cls = cm_objc_getClass(cn);
            if (cls && cm_objc_isKindOfClassName(cls, "NSView")) {
                double rect[4] = { 0.0, 0.0, 480.0, 480.0 };
                const bp_val_t *fv = ka_resolve_uid(objs, bp_dict_get(node, "NSFrame"));
                if (!fv) fv = ka_resolve_uid(objs, bp_dict_get(node, "NSFrameSize"));
                if (fv && fv->type == BP_STRING && fv->str) parse_nsrect_str(fv->str, rect);
                cm_id v = cm_objc_msgSend(cls, cm_sel_registerName("alloc"), 0, 0, 0, 0);
                v = cm_objc_msgSend_ex(v, cm_sel_registerName("initWithFrame:"), 0, 0, 0, rect);
                insts[i] = v;
            }
        }
    }

    /* Pass 2: Wire subview hierarchy, NSScrollView documentView, and NSSplitView pane frames */
    for (cm_usize i = 0; i < n; ++i) {
        if (!insts[i]) continue;
        const bp_val_t *node = objs->arr[i];
        if (!node || node->type != BP_DICT) continue;
        if (!cm_objc_isKindOfClassName(insts[i], "NSView")) continue;

        const bp_val_t *subs = ka_resolve_uid(objs, bp_dict_get(node, "NSSubviews"));
        if (subs && subs->type == BP_DICT) subs = ka_resolve_uid(objs, bp_dict_get(subs, "NS.objects"));
        if (subs && subs->type == BP_ARRAY) {
            int is_split = cm_objc_isKindOfClassName(insts[i], "NSSplitView");
            int is_vert = 1;
            if (is_split) {
                const bp_val_t *iv = ka_resolve_uid(objs, bp_dict_get(node, "NSIsVertical"));
                if (iv && (iv->type == BP_BOOL || iv->type == BP_INT)) is_vert = iv->ival ? 1 : 0;
                cm_objc_msgSend(insts[i], cm_sel_registerName("setVertical:"), (cm_usize)is_vert, 0, 0, 0);
            }
            cm_usize valid_cnt = 0;
            for (cm_usize j = 0; j < subs->len; ++j) {
                const bp_val_t *sv = subs->arr[j];
                if (sv && sv->type == BP_UID && sv->uid < n && insts[sv->uid]) valid_cnt++;
            }
            cm_usize pane_idx = 0;
            double pfr[4] = { 0.0, 0.0, 960.0, 600.0 };
            if (is_split && valid_cnt >= 2) {
                const bp_val_t *fv = ka_resolve_uid(objs, bp_dict_get(node, "NSFrame"));
                if (!fv) fv = ka_resolve_uid(objs, bp_dict_get(node, "NSFrameSize"));
                if (fv && fv->type == BP_STRING && fv->str) parse_nsrect_str(fv->str, pfr);
                if (pfr[2] < 200.0) pfr[2] = 960.0;
                if (pfr[3] < 160.0) pfr[3] = 578.0;
            }
            for (cm_usize j = 0; j < subs->len; ++j) {
                const bp_val_t *sv = subs->arr[j];
                if (!sv || sv->type != BP_UID || sv->uid >= n || !insts[sv->uid]) continue;
                cm_id child = insts[sv->uid];
                if (child == insts[i]) continue;
                if (is_split && valid_cnt >= 2) {
                    double cr[4] = { 0.0, 0.0, pfr[2], pfr[3] };
                    if (is_vert) {
                        double pw = pfr[2] / (double)valid_cnt;
                        cr[0] = pw * (double)pane_idx;
                        cr[1] = 0.0;
                        cr[2] = pw - 1.0;
                        cr[3] = pfr[3];
                    } else {
                        double ph = pfr[3] / (double)valid_cnt;
                        cr[0] = 0.0;
                        cr[1] = ph * (double)pane_idx;
                        cr[2] = pfr[2];
                        cr[3] = ph - 1.0;
                    }
                    cm_objc_msgSend_ex(child, cm_sel_registerName("setFrame:"), 0, 0, 0, cr);
                    pane_idx++;
                }
                cm_objc_msgSend(insts[i], cm_sel_registerName("addSubview:"), (cm_usize)child, 0, 0, 0);
            }
        }
        /* Wire NSScrollView documentView from NSContentView->NSDocView */
        if (cm_objc_isKindOfClassName(insts[i], "NSScrollView")) {
            const bp_val_t *cv_ref = bp_dict_get(node, "NSContentView");
            if (cv_ref && cv_ref->type == BP_UID && cv_ref->uid < n) {
                const bp_val_t *cv_node = objs->arr[cv_ref->uid];
                const bp_val_t *dv_ref = (cv_node && cv_node->type == BP_DICT) ? bp_dict_get(cv_node, "NSDocView") : NULL;
                if (dv_ref && dv_ref->type == BP_UID && dv_ref->uid < n && insts[dv_ref->uid]) {
                    cm_objc_msgSend(insts[i], cm_sel_registerName("setDocumentView:"), (cm_usize)insts[dv_ref->uid], 0, 0, 0);
                }
            }
        }
    }

    /* Pass 3: Wire ALL NSNibOutletConnector outlets */
    for (cm_usize i = 0; i < n; ++i) {
        const bp_val_t *node = objs->arr[i];
        if (!node || node->type != BP_DICT) continue;
        const char *cn = ka_classname(objs, node);
        if (!cn || strcmp(cn, "NSNibOutletConnector") != 0) continue;
        const bp_val_t *sr = bp_dict_get(node, "NSSource");
        const bp_val_t *dr = bp_dict_get(node, "NSDestination");
        const bp_val_t *lb = ka_resolve_uid(objs, bp_dict_get(node, "NSLabel"));
        if (!sr || sr->type != BP_UID || sr->uid >= n || !insts[sr->uid]) continue;
        if (!dr || dr->type != BP_UID || dr->uid >= n || !insts[dr->uid]) continue;
        if (!lb || lb->type != BP_STRING || !lb->str || !lb->str[0]) continue;
        char set_sel[140];
        char first = lb->str[0];
        if (first >= 'a' && first <= 'z') first = (char)(first - 32);
        snprintf(set_sel, sizeof(set_sel), "set%c%s:", first, lb->str + 1);
        cm_SEL s = cm_sel_registerName(set_sel);
        if (cm_objc_msgSend(insts[sr->uid], cm_sel_registerName("respondsToSelector:"), (cm_usize)s, 0, 0, 0)) {
            cm_objc_msgSend(insts[sr->uid], s, (cm_usize)insts[dr->uid], 0, 0, 0);
        } else {
            cm_objc_setIvarByName(insts[sr->uid], lb->str, insts[dr->uid]);
        }
    }

    if (owner && main_menu) {
        cm_objc_msgSend(owner, cm_sel_registerName("setMainMenu:"), (cm_usize)main_menu, 0, 0, 0);
    }
    if (owner && main_win) {
        cm_objc_msgSend(owner, cm_sel_registerName("setWindow:"), (cm_usize)main_win, 0, 0, 0);
    }

    /* Pass 4: Notify awakeFromNib on instantiated custom objects */
    for (cm_usize i = 0; i < n; ++i) {
        if (!insts[i] || insts[i] == owner) continue;
        const bp_val_t *node = objs->arr[i];
        if (!node || node->type != BP_DICT) continue;
        const char *cn = ka_classname(objs, node);
        if (!cn) continue;
        if (strcmp(cn, "NSCustomObject") == 0 || strcmp(cn, "NSClassSwapper") == 0 || strcmp(cn, "NSCustomView") == 0) {
            cm_SEL awake = cm_sel_registerName("awakeFromNib");
            if (cm_objc_msgSend(insts[i], cm_sel_registerName("respondsToSelector:"), (cm_usize)awake, 0, 0, 0)) {
                cm_objc_msgSend(insts[i], awake, 0, 0, 0, 0);
            }
        }
    }

    free(insts);
    if (out_top_arr) *out_top_arr = top_arr;
    return main_win ? main_win : (main_menu ? main_menu : (owner ? owner : top_arr));
}

/* ==================== NSKeyedUnarchiver ObjC Class ==================== */

typedef struct unarchiver_data {
    bp_val_t       *root_plist;
    const bp_val_t *objects_arr;
    const bp_val_t *top_dict;
} unarchiver_data_t;

static cm_id unarchive_buffer_ex(const cm_u8 *buf, cm_usize len, cm_id owner, cm_id *out_top_arr) {
    bp_val_t *root = bp_parse_buffer(buf, len);
    if (!root) return NULL;
    cm_id result = NULL;
    if (root->type == BP_DICT) {
        const bp_val_t *objs = bp_dict_get(root, "$objects");
        const bp_val_t *top  = bp_dict_get(root, "$top");
        if (objs && objs->type == BP_ARRAY && top && top->type == BP_DICT) {
            const bp_val_t *ib = ka_resolve_uid(objs, bp_dict_get(top, "IB.objectdata"));
            if (ib && ib->type == BP_DICT) {
                result = bplist_ib_instantiate(objs, ib, owner, out_top_arr);
            } else {
                const bp_val_t *rnode = bp_dict_get(top, "root");
                if (!rnode && top->len > 0) rnode = top->kvs[0].v;
                const bp_val_t *rr = ka_resolve_uid(objs, rnode);
                const char *rcn = (rr && rr->type == BP_DICT) ? ka_classname(objs, rr) : NULL;
                if (rcn && strcmp(rcn, "NSIBObjectData") == 0) {
                    result = bplist_ib_instantiate(objs, rr, owner, out_top_arr);
                } else {
                    result = ka_materialize(objs, rnode, owner, 0);
                }
            }
        } else {
            result = ka_materialize(NULL, root, owner, 0);
        }
    } else {
        result = ka_materialize(NULL, root, owner, 0);
    }
    bp_free(root);
    return result;
}

static cm_id unarchive_buffer(const cm_u8 *buf, cm_usize len, cm_id owner) {
    return unarchive_buffer_ex(buf, len, owner, NULL);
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
    if (!nib_name || !out || !nib_name[0]) return 0;
    if (darwin_access(nib_name, 0) == 0) { snprintf(out, out_sz, "%s", nib_name); return 1; }
    if (g_coxnu && g_coxnu->active_image && g_coxnu->active_image->exec_path[0]) {
        /* .../MyApp.app/Contents/MacOS/MyApp -> .../MyApp.app/Contents/Resources/[lproj/]<nib_name>.nib */
        char base[COMAC_MAX_PATH];
        snprintf(base, sizeof(base), "%s", g_coxnu->active_image->exec_path);
        for (int strip = 0; strip < 2; ++strip) {
            char *sep = strrchr(base, '\\');
            char *sep2 = strrchr(base, '/');
            if (sep2 > sep) sep = sep2;
            if (sep) *sep = '\0';
        }
        const char *lprojs[4] = { "", "Base.lproj/", "en.lproj/", "English.lproj/" };
        for (int i = 0; i < 4; ++i) {
            snprintf(out, out_sz, "%s/Resources/%s%s.nib", base, lprojs[i], nib_name);
            if (darwin_access(out, 0) == 0) {
                char ko[COMAC_MAX_PATH * 2];
                snprintf(ko, sizeof(ko), "%s/keyedobjects.nib", out);
                if (darwin_access(ko, 0) == 0) snprintf(out, out_sz, "%s", ko);
                return 1;
            }
            snprintf(out, out_sz, "%s/Resources/%s%s", base, lprojs[i], nib_name);
            if (darwin_access(out, 0) == 0) return 1;
        }
    }
    snprintf(out, out_sz, "%s.nib", nib_name);
    return (darwin_access(out, 0) == 0);
}

/* ==================== Apple NIBArchive Clean-Room Parser ==================== */

typedef struct na_obj {
    cm_u32 cls_idx;
    cm_u32 val_idx;
    cm_u32 val_cnt;
} na_obj_t;

typedef struct na_val {
    cm_u32  key_idx;
    cm_u8   type;
    cm_u64  uval;
    const cm_u8 *bytes;
    cm_usize blen;
} na_val_t;

static int na_read_varint(const cm_u8 *buf, cm_usize sz, cm_usize *pos, cm_u64 *out) {
    cm_u64 v = 0;
    unsigned sh = 0;
    while (*pos < sz && sh < 64) {
        cm_u8 b = buf[(*pos)++];
        v |= ((cm_u64)(b & 0x7Fu)) << sh;
        if (b & 0x80u) { *out = v; return 1; }
        sh += 7;
    }
    return 0;
}

static const char *na_obj_string(const na_obj_t *objs, cm_u32 obj_cnt,
                                 const na_val_t *vals, cm_u32 val_cnt,
                                 char **keys, cm_u32 key_cnt, cm_u32 idx,
                                 char *tmp, cm_usize tmp_sz) {
    if (idx >= obj_cnt) return "";
    const na_obj_t *o = &objs[idx];
    for (cm_u32 k = 0; k < o->val_cnt && o->val_idx + k < val_cnt; ++k) {
        const na_val_t *v = &vals[o->val_idx + k];
        if (v->key_idx < key_cnt && strcmp(keys[v->key_idx], "NS.bytes") == 0 && v->type == 8 && v->bytes) {
            cm_usize n = (v->blen < tmp_sz - 1) ? v->blen : (tmp_sz - 1);
            memcpy(tmp, v->bytes, n);
            tmp[n] = '\0';
            return tmp;
        }
    }
    return "";
}

static cm_id nibarchive_instantiate(const cm_u8 *buf, cm_usize sz, cm_id owner, cm_id *out_top_arr) {
    if (!buf || sz < 50 || memcmp(buf, "NIBArchive", 10) != 0) return NULL;
    cm_u32 hdr[10];
    memcpy(hdr, buf + 10, 40);
    cm_u32 obj_cnt = hdr[2], obj_off = hdr[3];
    cm_u32 key_cnt = hdr[4], key_off = hdr[5];
    cm_u32 val_cnt = hdr[6], val_off = hdr[7];
    cm_u32 cls_cnt = hdr[8], cls_off = hdr[9];
    if (obj_cnt == 0 || obj_cnt > 65536 || key_cnt > 8192 || val_cnt > 262144 || cls_cnt > 4096) return NULL;

    char **classes = (char **)calloc(cls_cnt ? cls_cnt : 1, sizeof(char *));
    char **keys    = (char **)calloc(key_cnt ? key_cnt : 1, sizeof(char *));
    na_obj_t *objs = (na_obj_t *)calloc(obj_cnt, sizeof(na_obj_t));
    na_val_t *vals = (na_val_t *)calloc(val_cnt ? val_cnt : 1, sizeof(na_val_t));
    cm_id *insts   = (cm_id *)calloc(obj_cnt, sizeof(cm_id));
    if (!classes || !keys || !objs || !vals || !insts) {
        free(classes); free(keys); free(objs); free(vals); free(insts);
        return NULL;
    }

    int ok = 1;
    cm_usize pos = cls_off;
    for (cm_u32 i = 0; i < cls_cnt && ok; ++i) {
        cm_u64 nlen = 0, extras = 0;
        if (!na_read_varint(buf, sz, &pos, &nlen) || !na_read_varint(buf, sz, &pos, &extras)) { ok = 0; break; }
        if (pos + (cm_usize)extras * 4u + (cm_usize)nlen > sz || nlen > 1024) { ok = 0; break; }
        pos += (cm_usize)extras * 4u;
        classes[i] = (char *)malloc((cm_usize)nlen + 1);
        if (classes[i]) { memcpy(classes[i], buf + pos, (cm_usize)nlen); classes[i][nlen] = '\0'; }
        pos += (cm_usize)nlen;
    }
    pos = key_off;
    for (cm_u32 i = 0; i < key_cnt && ok; ++i) {
        cm_u64 klen = 0;
        if (!na_read_varint(buf, sz, &pos, &klen) || pos + (cm_usize)klen > sz || klen > 1024) { ok = 0; break; }
        keys[i] = (char *)malloc((cm_usize)klen + 1);
        if (keys[i]) { memcpy(keys[i], buf + pos, (cm_usize)klen); keys[i][klen] = '\0'; }
        pos += (cm_usize)klen;
    }
    pos = obj_off;
    for (cm_u32 i = 0; i < obj_cnt && ok; ++i) {
        cm_u64 ci = 0, vi = 0, vc = 0;
        if (!na_read_varint(buf, sz, &pos, &ci) || !na_read_varint(buf, sz, &pos, &vi) || !na_read_varint(buf, sz, &pos, &vc)) {
            ok = 0; break;
        }
        objs[i].cls_idx = (cm_u32)ci;
        objs[i].val_idx = (cm_u32)vi;
        objs[i].val_cnt = (cm_u32)vc;
    }
    pos = val_off;
    for (cm_u32 i = 0; i < val_cnt && ok; ++i) {
        cm_u64 ki = 0;
        if (!na_read_varint(buf, sz, &pos, &ki) || pos >= sz) { ok = 0; break; }
        cm_u8 vt = buf[pos++];
        vals[i].key_idx = (cm_u32)ki;
        vals[i].type = vt;
        if (vt == 0 && pos + 1 <= sz) { vals[i].uval = buf[pos]; pos += 1; }
        else if (vt == 1 && pos + 2 <= sz) { cm_u16 u; memcpy(&u, buf + pos, 2); vals[i].uval = u; pos += 2; }
        else if (vt == 2 && pos + 4 <= sz) { cm_u32 u; memcpy(&u, buf + pos, 4); vals[i].uval = u; pos += 4; }
        else if (vt == 3 && pos + 8 <= sz) { cm_u64 u; memcpy(&u, buf + pos, 8); vals[i].uval = u; pos += 8; }
        else if (vt == 4) { vals[i].uval = 0; }
        else if (vt == 5) { vals[i].uval = 1; }
        else if (vt == 6 && pos + 4 <= sz) { pos += 4; }
        else if (vt == 7 && pos + 8 <= sz) { pos += 8; }
        else if (vt == 8) {
            cm_u64 bl = 0;
            if (!na_read_varint(buf, sz, &pos, &bl) || pos + (cm_usize)bl > sz) { ok = 0; break; }
            vals[i].bytes = buf + pos;
            vals[i].blen = (cm_usize)bl;
            pos += (cm_usize)bl;
        } else if (vt == 9) { vals[i].uval = 0; }
        else if (vt == 10 && pos + 4 <= sz) { cm_u32 r; memcpy(&r, buf + pos, 4); vals[i].uval = r; pos += 4; }
        else { ok = 0; break; }
    }

    cm_id top_arr = cm_objc_msgSend(cm_objc_getClass("NSMutableArray"), cm_sel_registerName("array"), 0, 0, 0, 0);
    cm_id main_menu = NULL;
    cm_id main_win  = NULL;

    if (ok) {
        /* Pass 1: Identify File's Owner & instantiate NSCustomObject / NSWindowTemplate / NSView / NSMenu */
        int owner_bound = 0;
        for (cm_u32 i = 0; i < obj_cnt; ++i) {
            const char *cn = (objs[i].cls_idx < cls_cnt && classes[objs[i].cls_idx]) ? classes[objs[i].cls_idx] : "";
            if (strcmp(cn, "NSCustomObject") == 0) {
                char cname[128] = "";
                for (cm_u32 k = 0; k < objs[i].val_cnt && objs[i].val_idx + k < val_cnt; ++k) {
                    const na_val_t *v = &vals[objs[i].val_idx + k];
                    if (v->key_idx < key_cnt && strcmp(keys[v->key_idx], "NSClassName") == 0 && v->type == 10) {
                        na_obj_string(objs, obj_cnt, vals, val_cnt, keys, key_cnt, (cm_u32)v->uval, cname, sizeof(cname));
                    }
                }
                if (!owner_bound && owner) {
                    insts[i] = owner;
                    owner_bound = 1;
                } else if (cname[0] && strcmp(cname, "NSApplication") != 0 && strcmp(cname, "NSFontManager") != 0 &&
                           strcmp(cname, "NSObject") != 0) {
                    cm_id cls = cm_objc_getClass(cname);
                    if (cls) {
                        cm_id obj = cm_objc_msgSend(cls, cm_sel_registerName("alloc"), 0, 0, 0, 0);
                        obj = cm_objc_msgSend(obj, cm_sel_registerName("init"), 0, 0, 0, 0);
                        insts[i] = obj;
                        if (obj && top_arr) {
                            cm_objc_msgSend(top_arr, cm_sel_registerName("addObject:"), (cm_usize)obj, 0, 0, 0);
                        }
                    }
                }
            } else if (strcmp(cn, "NSWindowTemplate") == 0) {
                char wtitle[128] = "Window";
                char wcls_name[128] = "NSWindow";
                cm_u32 view_ref = 0xFFFFFFFFu;
                for (cm_u32 k = 0; k < objs[i].val_cnt && objs[i].val_idx + k < val_cnt; ++k) {
                    const na_val_t *v = &vals[objs[i].val_idx + k];
                    if (v->key_idx >= key_cnt) continue;
                    const char *kn = keys[v->key_idx];
                    if (strcmp(kn, "NSWindowTitle") == 0 && v->type == 10) {
                        na_obj_string(objs, obj_cnt, vals, val_cnt, keys, key_cnt, (cm_u32)v->uval, wtitle, sizeof(wtitle));
                    } else if (strcmp(kn, "NSWindowClass") == 0 && v->type == 10) {
                        na_obj_string(objs, obj_cnt, vals, val_cnt, keys, key_cnt, (cm_u32)v->uval, wcls_name, sizeof(wcls_name));
                    } else if (strcmp(kn, "NSWindowView") == 0 && v->type == 10) {
                        view_ref = (cm_u32)v->uval;
                    }
                }
                cm_id wcls = cm_objc_getClass(wcls_name[0] ? wcls_name : "NSWindow");
                if (!wcls) wcls = cm_objc_getClass("NSWindow");
                cm_id w = cm_objc_msgSend(wcls, cm_sel_registerName("alloc"), 0, 0, 0, 0);
                double wrect[4] = { 60.0, 60.0, 860.0, 560.0 };
                w = cm_objc_msgSend_ex(w, cm_sel_registerName("initWithContentRect:styleMask:backing:defer:"), 15, 2, 0, wrect);
                if (w) {
                    cm_id tstr = cm_objc_msgSend(cm_objc_getClass("NSString"),
                                                 cm_sel_registerName("stringWithUTF8String:"),
                                                 (cm_usize)(wtitle[0] ? wtitle : "Window"), 0, 0, 0);
                    cm_objc_msgSend(w, cm_sel_registerName("setTitle:"), (cm_usize)tstr, 0, 0, 0);
                    insts[i] = w;
                    if (!main_win) main_win = w;
                    if (top_arr) cm_objc_msgSend(top_arr, cm_sel_registerName("addObject:"), (cm_usize)w, 0, 0, 0);
                    cm_id cv = cm_objc_msgSend(w, cm_sel_registerName("contentView"), 0, 0, 0, 0);
                    if (view_ref < obj_cnt && cv) insts[view_ref] = cv;
                }
            } else if (strcmp(cn, "NSMenu") == 0) {
                cm_id m = cm_objc_allocInstance("NSMenu", 32);
                insts[i] = m;
                if (!main_menu) main_menu = m;
                if (m && top_arr && m == main_menu) {
                    cm_objc_msgSend(top_arr, cm_sel_registerName("addObject:"), (cm_usize)m, 0, 0, 0);
                }
            } else if (strcmp(cn, "NSMenuItem") == 0) {
                insts[i] = cm_objc_allocInstance("NSMenuItem", 32);
            }
        }
        /* Pass 1b: Instantiate any remaining NSView objects (or alias window's contentView if only 1 NSView + 1 NSWindow) */
        for (cm_u32 i = 0; i < obj_cnt; ++i) {
            if (insts[i]) continue;
            const char *cn = (objs[i].cls_idx < cls_cnt && classes[objs[i].cls_idx]) ? classes[objs[i].cls_idx] : "";
            if (strcmp(cn, "NSView") == 0) {
                if (main_win) {
                    cm_id cv = cm_objc_msgSend(main_win, cm_sel_registerName("contentView"), 0, 0, 0, 0);
                    if (cv) { insts[i] = cv; continue; }
                }
                cm_id v = cm_objc_msgSend(cm_objc_getClass("NSView"), cm_sel_registerName("alloc"), 0, 0, 0, 0);
                double vr[4] = { 0.0, 0.0, 860.0, 560.0 };
                v = cm_objc_msgSend_ex(v, cm_sel_registerName("initWithFrame:"), 0, 0, 0, vr);
                insts[i] = v;
            }
        }

        /* Pass 2: Wire ALL NSNibOutletConnector outlets (setter set<CapLabel>: or ObjC 2.0 ivar) */
        for (cm_u32 i = 0; i < obj_cnt; ++i) {
            const char *cn = (objs[i].cls_idx < cls_cnt && classes[objs[i].cls_idx]) ? classes[objs[i].cls_idx] : "";
            if (strcmp(cn, "NSNibOutletConnector") != 0) continue;
            cm_u32 src_idx = 0xFFFFFFFFu, dst_idx = 0xFFFFFFFFu;
            char label[128] = "";
            for (cm_u32 k = 0; k < objs[i].val_cnt && objs[i].val_idx + k < val_cnt; ++k) {
                const na_val_t *v = &vals[objs[i].val_idx + k];
                if (v->key_idx >= key_cnt) continue;
                const char *kn = keys[v->key_idx];
                if (strcmp(kn, "NSSource") == 0 && v->type == 10) src_idx = (cm_u32)v->uval;
                else if (strcmp(kn, "NSDestination") == 0 && v->type == 10) dst_idx = (cm_u32)v->uval;
                else if (strcmp(kn, "NSLabel") == 0 && v->type == 10) {
                    na_obj_string(objs, obj_cnt, vals, val_cnt, keys, key_cnt, (cm_u32)v->uval, label, sizeof(label));
                }
            }
            if (src_idx < obj_cnt && dst_idx < obj_cnt && insts[src_idx] && insts[dst_idx] && label[0]) {
                char set_sel[140];
                char first = label[0];
                if (first >= 'a' && first <= 'z') first = (char)(first - 32);
                snprintf(set_sel, sizeof(set_sel), "set%c%s:", first, label + 1);
                cm_SEL s = cm_sel_registerName(set_sel);
                if (cm_objc_msgSend(insts[src_idx], cm_sel_registerName("respondsToSelector:"), (cm_usize)s, 0, 0, 0)) {
                    cm_objc_msgSend(insts[src_idx], s, (cm_usize)insts[dst_idx], 0, 0, 0);
                } else {
                    cm_objc_setIvarByName(insts[src_idx], label, insts[dst_idx]);
                }
            }
        }
        if (owner && main_menu) {
            cm_objc_msgSend(owner, cm_sel_registerName("setMainMenu:"), (cm_usize)main_menu, 0, 0, 0);
        }
        if (owner && main_win) {
            cm_objc_msgSend(owner, cm_sel_registerName("setWindow:"), (cm_usize)main_win, 0, 0, 0);
        }
        /* Pass 3: Notify awakeFromNib on instantiated custom objects (not File's Owner) */
        for (cm_u32 i = 0; i < obj_cnt; ++i) {
            const char *cn = (objs[i].cls_idx < cls_cnt && classes[objs[i].cls_idx]) ? classes[objs[i].cls_idx] : "";
            if (strcmp(cn, "NSCustomObject") == 0 && insts[i] && insts[i] != owner) {
                cm_SEL awake = cm_sel_registerName("awakeFromNib");
                if (cm_objc_msgSend(insts[i], cm_sel_registerName("respondsToSelector:"), (cm_usize)awake, 0, 0, 0)) {
                    cm_objc_msgSend(insts[i], awake, 0, 0, 0, 0);
                }
            }
        }
    }

    for (cm_u32 i = 0; i < cls_cnt; ++i) free(classes[i]);
    for (cm_u32 i = 0; i < key_cnt; ++i) free(keys[i]);
    free(classes); free(keys); free(objs); free(vals); free(insts);

    if (!ok) return NULL;
    if (out_top_arr) *out_top_arr = top_arr;
    return main_win ? main_win : (main_menu ? main_menu : (owner ? owner : top_arr));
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
    if (nd->len >= 50 && memcmp(nd->bytes, "NIBArchive", 10) == 0) {
        cm_id top_arr = NULL;
        cm_id root = nibarchive_instantiate(nd->bytes, nd->len, (cm_id)a0, &top_arr);
        if (!root) return (cm_id)0;
        if (a1) *(cm_id *)a1 = top_arr;
        return (cm_id)1;
    }
    cm_id top_arr = NULL;
    cm_id root_obj = unarchive_buffer_ex(nd->bytes, nd->len, (cm_id)a0, &top_arr);
    if (!root_obj) return (cm_id)0;
    if (a1) {
        cm_id *out_top = (cm_id *)a1;
        *out_top = top_arr ? top_arr : cm_objc_msgSend(cm_objc_getClass("NSArray"),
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

static cm_id imp_bundle_loadNibLegacy(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)a2; (void)a3;
    return imp_bundle_loadNib(self, _cmd, a0, a1, 0, 0);
}

static void xml_skip_ws_comments(const char **pp, const char *end) {
    const char *p = *pp;
    while (p < end) {
        if (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') { p++; continue; }
        if (p + 4 <= end && memcmp(p, "<!--", 4) == 0) {
            const char *ce = strstr(p + 4, "-->");
            if (!ce || ce >= end) { p = end; break; }
            p = ce + 3;
            continue;
        }
        break;
    }
    *pp = p;
}

static cm_id parse_xml_plist_val(const char **pp, const char *end, int depth) {
    if (depth > 32) return NULL;
    xml_skip_ws_comments(pp, end);
    const char *p = *pp;
    if (p >= end || *p != '<') return NULL;

    if (strncmp(p, "<dict>", 6) == 0) {
        p += 6;
        cm_id mdict = cm_objc_msgSend(cm_objc_getClass("NSMutableDictionary"),
                                      cm_sel_registerName("dictionary"), 0, 0, 0, 0);
        while (p < end) {
            xml_skip_ws_comments(&p, end);
            if (p >= end) break;
            if (strncmp(p, "</dict>", 7) == 0) { p += 7; break; }
            if (strncmp(p, "<key>", 5) != 0) {
                const char *gt = strchr(p, '>');
                if (!gt || gt >= end) break;
                p = gt + 1;
                continue;
            }
            const char *ks = p + 5;
            const char *ke = strstr(ks, "</key>");
            if (!ke || ke >= end) break;
            cm_usize kl = (cm_usize)(ke - ks);
            if (kl > 255) kl = 255;
            char kbuf[256];
            memcpy(kbuf, ks, kl);
            kbuf[kl] = '\0';
            p = ke + 6;
            cm_id vobj = parse_xml_plist_val(&p, end, depth + 1);
            if (mdict && vobj) {
                cm_id kobj = make_nsstr(kbuf);
                cm_objc_msgSend(mdict, cm_sel_registerName("setObject:forKey:"),
                                (cm_usize)vobj, (cm_usize)kobj, 0, 0);
            }
        }
        *pp = p;
        return mdict;
    }
    if (strncmp(p, "<dict/>", 7) == 0) {
        *pp = p + 7;
        return cm_objc_msgSend(cm_objc_getClass("NSMutableDictionary"),
                               cm_sel_registerName("dictionary"), 0, 0, 0, 0);
    }
    if (strncmp(p, "<array>", 7) == 0) {
        p += 7;
        cm_id marr = cm_objc_msgSend(cm_objc_getClass("NSMutableArray"),
                                     cm_sel_registerName("array"), 0, 0, 0, 0);
        while (p < end) {
            xml_skip_ws_comments(&p, end);
            if (p >= end) break;
            if (strncmp(p, "</array>", 8) == 0) { p += 8; break; }
            const char *before = p;
            cm_id vobj = parse_xml_plist_val(&p, end, depth + 1);
            if (marr && vobj) {
                cm_objc_msgSend(marr, cm_sel_registerName("addObject:"), (cm_usize)vobj, 0, 0, 0);
            }
            if (p == before) {
                const char *gt = strchr(p, '>');
                if (!gt || gt >= end) break;
                p = gt + 1;
            }
        }
        *pp = p;
        return marr;
    }
    if (strncmp(p, "<array/>", 8) == 0) {
        *pp = p + 8;
        return cm_objc_msgSend(cm_objc_getClass("NSMutableArray"),
                               cm_sel_registerName("array"), 0, 0, 0, 0);
    }
    if (strncmp(p, "<string>", 8) == 0) {
        const char *vs = p + 8;
        const char *ve = strstr(vs, "</string>");
        if (ve && ve < end) {
            cm_usize vl = (cm_usize)(ve - vs);
            char *vbuf = (char *)malloc(vl + 1);
            cm_id res = NULL;
            if (vbuf) { memcpy(vbuf, vs, vl); vbuf[vl] = '\0'; res = make_nsstr(vbuf); free(vbuf); }
            *pp = ve + 9;
            return res;
        }
    }
    if (strncmp(p, "<string/>", 9) == 0) { *pp = p + 9; return make_nsstr(""); }
    if (strncmp(p, "<true/>", 7) == 0) {
        *pp = p + 7;
        return cm_objc_msgSend(cm_objc_getClass("NSNumber"), cm_sel_registerName("numberWithBool:"), 1, 0, 0, 0);
    }
    if (strncmp(p, "<false/>", 8) == 0) {
        *pp = p + 8;
        return cm_objc_msgSend(cm_objc_getClass("NSNumber"), cm_sel_registerName("numberWithBool:"), 0, 0, 0, 0);
    }
    if (strncmp(p, "<integer>", 9) == 0) {
        const char *vs = p + 9;
        const char *ve = strstr(vs, "</integer>");
        if (ve && ve < end) {
            long long iv = strtoll(vs, NULL, 10);
            *pp = ve + 10;
            return cm_objc_msgSend(cm_objc_getClass("NSNumber"),
                                   cm_sel_registerName("numberWithLongLong:"), (cm_usize)iv, 0, 0, 0);
        }
    }
    if (strncmp(p, "<real>", 6) == 0) {
        const char *vs = p + 6;
        const char *ve = strstr(vs, "</real>");
        if (ve && ve < end) {
            double dv = strtod(vs, NULL);
            *pp = ve + 7;
            cm_id n = cm_objc_msgSend(cm_objc_getClass("NSNumber"), cm_sel_registerName("numberWithDouble:"), 0, 0, 0, 0);
            (void)dv;
            return n;
        }
    }
    if (strncmp(p, "<data>", 6) == 0) {
        const char *ve = strstr(p + 6, "</data>");
        if (ve && ve < end) { *pp = ve + 7; return make_nsstr(""); }
    }
    if (strncmp(p, "<date>", 6) == 0) {
        const char *vs = p + 6;
        const char *ve = strstr(vs, "</date>");
        if (ve && ve < end) { *pp = ve + 7; return make_nsstr(""); }
    }
    const char *gt = strchr(p, '>');
    *pp = (gt && gt < end) ? (gt + 1) : end;
    return NULL;
}

static cm_id parse_xml_plist_dict(const char *xml, cm_usize len) {
    if (!xml || len == 0) return NULL;
    const char *end = xml + len;
    const char *p = strstr(xml, "<dict>");
    if (!p || p >= end) {
        return cm_objc_msgSend(cm_objc_getClass("NSMutableDictionary"),
                               cm_sel_registerName("dictionary"), 0, 0, 0, 0);
    }
    return parse_xml_plist_val(&p, end, 0);
}

cm_id cm_plist_parse_file(const char *host_path) {
    if (!host_path || !host_path[0]) return NULL;
    FILE *fp = fopen(host_path, "rb");
    if (!fp) return NULL;
    fseek(fp, 0, SEEK_END);
    long fsz = ftell(fp);
    fseek(fp, 0, SEEK_SET);
    if (fsz <= 0 || fsz > (16 * 1024 * 1024)) { fclose(fp); return NULL; }
    cm_u8 *buf = (cm_u8 *)malloc((cm_usize)fsz + 1);
    if (!buf) { fclose(fp); return NULL; }
    cm_usize rd = fread(buf, 1, (cm_usize)fsz, fp);
    fclose(fp);
    buf[rd] = 0;

    cm_id res = NULL;
    if (rd >= 40 && memcmp(buf, "bplist00", 8) == 0) {
        bp_val_t *root = bp_parse_buffer(buf, rd);
        if (root) {
            res = ka_materialize(NULL, root, NULL, 0);
            bp_free(root);
        }
    } else if (rd >= 16) {
        res = parse_xml_plist_dict((const char *)buf, rd);
    }
    free(buf);
    return res;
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
    cm_objc_registerMethod("NSBundle", "loadNibNamed:owner:", imp_bundle_loadNibLegacy);
}

/*
 * Clean-Room Networking, Security/Keychain, JSON & Desktop Services Shim (v0.7.0)
 *
 * Implements with ZERO extra PE imports (dynamic LoadLibraryA only):
 *   - NSURLSession / NSURLRequest / NSMutableURLRequest / NSURLSessionDataTask /
 *     NSHTTPURLResponse (dynamic winhttp.dll HTTP/HTTPS + deterministic data:/file:)
 *   - NSJSONSerialization (clean-room recursive-descent JSON parser & serializer)
 *   - Security.framework Keychain (SecItemAdd/CopyMatching/Update/Delete +
 *     SecRandomCopyBytes, backed by dynamic crypt32.dll CryptProtectData DPAPI)
 *   - Accessibility (AXUIElement*, AXObserver*, AXValue*), CGEvent*, CF extras,
 *     and full CGRect geometry suite (CGRectGet*, Inset, Offset, Intersection, Union)
 */

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include "darwin_runtime.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <math.h>

static cm_id ns_str(const char *s) {
    return cm_objc_msgSend(cm_objc_getClass("NSString"),
                           cm_sel_registerName("stringWithUTF8String:"),
                           (cm_usize)(s ? s : ""), 0, 0, 0);
}

/* ==================== 1. Clean-Room NSJSONSerialization ==================== */

typedef struct json_cursor {
    const char *p;
    const char *end;
} json_cursor_t;

static void json_skip_ws(json_cursor_t *c) {
    while (c->p < c->end && (*c->p == ' ' || *c->p == '\t' || *c->p == '\r' || *c->p == '\n')) c->p++;
}

static cm_id json_parse_value(json_cursor_t *c, int depth);

static char *json_parse_raw_string(json_cursor_t *c) {
    json_skip_ws(c);
    if (c->p >= c->end || *c->p != '"') return NULL;
    c->p++;
    cm_usize cap = 64, len = 0;
    char *buf = (char *)malloc(cap);
    if (!buf) return NULL;
    while (c->p < c->end && *c->p != '"') {
        char ch = *c->p++;
        if (ch == '\\' && c->p < c->end) {
            char esc = *c->p++;
            switch (esc) {
                case 'n': ch = '\n'; break;
                case 'r': ch = '\r'; break;
                case 't': ch = '\t'; break;
                case '"': ch = '"'; break;
                case '\\': ch = '\\'; break;
                case '/': ch = '/'; break;
                default: ch = esc; break;
            }
        }
        if (len + 2 >= cap) {
            cap *= 2;
            char *nb = (char *)realloc(buf, cap);
            if (!nb) { free(buf); return NULL; }
            buf = nb;
        }
        buf[len++] = ch;
    }
    if (c->p < c->end && *c->p == '"') c->p++;
    buf[len] = '\0';
    return buf;
}

static cm_id json_parse_value(json_cursor_t *c, int depth) {
    if (depth > 32) return NULL;
    json_skip_ws(c);
    if (c->p >= c->end) return NULL;
    char ch = *c->p;

    if (ch == '"') {
        char *s = json_parse_raw_string(c);
        cm_id obj = ns_str(s ? s : "");
        free(s);
        return obj;
    }
    if (ch == '{') {
        c->p++;
        cm_id dict = cm_objc_msgSend(cm_objc_getClass("NSMutableDictionary"),
                                     cm_sel_registerName("dictionary"), 0, 0, 0, 0);
        json_skip_ws(c);
        if (c->p < c->end && *c->p == '}') { c->p++; return dict; }
        while (c->p < c->end) {
            char *key = json_parse_raw_string(c);
            if (!key) break;
            json_skip_ws(c);
            if (c->p < c->end && *c->p == ':') c->p++;
            cm_id val = json_parse_value(c, depth + 1);
            if (val) {
                cm_objc_msgSend(dict, cm_sel_registerName("setObject:forKey:"),
                                (cm_usize)val, (cm_usize)ns_str(key), 0, 0);
            }
            free(key);
            json_skip_ws(c);
            if (c->p < c->end && *c->p == ',') { c->p++; continue; }
            if (c->p < c->end && *c->p == '}') { c->p++; break; }
            break;
        }
        return dict;
    }
    if (ch == '[') {
        c->p++;
        cm_id arr = cm_objc_msgSend(cm_objc_getClass("NSMutableArray"),
                                    cm_sel_registerName("array"), 0, 0, 0, 0);
        json_skip_ws(c);
        if (c->p < c->end && *c->p == ']') { c->p++; return arr; }
        while (c->p < c->end) {
            cm_id val = json_parse_value(c, depth + 1);
            if (val) cm_objc_msgSend(arr, cm_sel_registerName("addObject:"), (cm_usize)val, 0, 0, 0);
            json_skip_ws(c);
            if (c->p < c->end && *c->p == ',') { c->p++; continue; }
            if (c->p < c->end && *c->p == ']') { c->p++; break; }
            break;
        }
        return arr;
    }
    if (c->end - c->p >= 4 && memcmp(c->p, "true", 4) == 0) {
        c->p += 4;
        return cm_objc_msgSend(cm_objc_getClass("NSNumber"), cm_sel_registerName("numberWithBool:"), 1, 0, 0, 0);
    }
    if (c->end - c->p >= 5 && memcmp(c->p, "false", 5) == 0) {
        c->p += 5;
        return cm_objc_msgSend(cm_objc_getClass("NSNumber"), cm_sel_registerName("numberWithBool:"), 0, 0, 0, 0);
    }
    if (c->end - c->p >= 4 && memcmp(c->p, "null", 4) == 0) {
        c->p += 4;
        return cm_objc_allocInstance("NSNull", 8);
    }
    if (ch == '-' || isdigit((unsigned char)ch)) {
        char numbuf[64];
        cm_usize ni = 0;
        int is_fp = 0;
        while (c->p < c->end && ni + 1 < sizeof(numbuf) &&
               (isdigit((unsigned char)*c->p) || *c->p == '-' || *c->p == '+' ||
                *c->p == '.' || *c->p == 'e' || *c->p == 'E')) {
            if (*c->p == '.' || *c->p == 'e' || *c->p == 'E') is_fp = 1;
            numbuf[ni++] = *c->p++;
        }
        numbuf[ni] = '\0';
        if (is_fp) {
            double dv = strtod(numbuf, NULL);
            objc_call_extra_t ex;
            memset(&ex, 0, sizeof(ex));
            ex.fp[0] = dv;
            return cm_objc_msgSend_ex(cm_objc_getClass("NSNumber"), cm_sel_registerName("numberWithDouble:"),
                                      0, 0, 0, &ex);
        }
        cm_isize iv = (cm_isize)strtoll(numbuf, NULL, 10);
        return cm_objc_msgSend(cm_objc_getClass("NSNumber"), cm_sel_registerName("numberWithInteger:"),
                               (cm_usize)iv, 0, 0, 0);
    }
    return NULL;
}

typedef struct strbuf {
    char    *data;
    cm_usize len;
    cm_usize cap;
} strbuf_t;

static void sb_append(strbuf_t *sb, const char *s) {
    if (!sb || !s) return;
    cm_usize sl = strlen(s);
    if (sb->len + sl + 1 >= sb->cap) {
        cm_usize ncap = (sb->cap ? sb->cap * 2 : 256) + sl;
        char *nd = (char *)realloc(sb->data, ncap);
        if (!nd) return;
        sb->data = nd;
        sb->cap = ncap;
    }
    memcpy(sb->data + sb->len, s, sl + 1);
    sb->len += sl;
}

static void sb_append_json_str(strbuf_t *sb, const char *s) {
    sb_append(sb, "\"");
    if (s) {
        for (; *s; ++s) {
            if (*s == '"') sb_append(sb, "\\\"");
            else if (*s == '\\') sb_append(sb, "\\\\");
            else if (*s == '\n') sb_append(sb, "\\n");
            else if (*s == '\r') sb_append(sb, "\\r");
            else if (*s == '\t') sb_append(sb, "\\t");
            else { char tmp[2] = { *s, 0 }; sb_append(sb, tmp); }
        }
    }
    sb_append(sb, "\"");
}

static void json_emit_obj(strbuf_t *sb, cm_id obj, int depth) {
    if (!obj || depth > 16) { sb_append(sb, "null"); return; }
    if (cm_objc_isKindOfClassName(obj, "NSString")) {
        sb_append_json_str(sb, cm_objc_stringUTF8(obj));
    } else if (cm_objc_isKindOfClassName(obj, "NSNumber")) {
        cm_id sv = cm_objc_msgSend(obj, cm_sel_registerName("stringValue"), 0, 0, 0, 0);
        sb_append(sb, sv ? cm_objc_stringUTF8(sv) : "0");
    } else if (cm_objc_isKindOfClassName(obj, "NSArray")) {
        sb_append(sb, "[");
        cm_usize cnt = (cm_usize)cm_objc_msgSend(obj, cm_sel_registerName("count"), 0, 0, 0, 0);
        for (cm_usize i = 0; i < cnt; ++i) {
            if (i > 0) sb_append(sb, ",");
            cm_id item = cm_objc_msgSend(obj, cm_sel_registerName("objectAtIndex:"), i, 0, 0, 0);
            json_emit_obj(sb, item, depth + 1);
        }
        sb_append(sb, "]");
    } else if (cm_objc_isKindOfClassName(obj, "NSDictionary")) {
        sb_append(sb, "{");
        cm_id keys = cm_objc_msgSend(obj, cm_sel_registerName("allKeys"), 0, 0, 0, 0);
        cm_usize cnt = keys ? (cm_usize)cm_objc_msgSend(keys, cm_sel_registerName("count"), 0, 0, 0, 0) : 0;
        for (cm_usize i = 0; i < cnt; ++i) {
            if (i > 0) sb_append(sb, ",");
            cm_id k = cm_objc_msgSend(keys, cm_sel_registerName("objectAtIndex:"), i, 0, 0, 0);
            cm_id v = cm_objc_msgSend(obj, cm_sel_registerName("objectForKey:"), (cm_usize)k, 0, 0, 0);
            sb_append_json_str(sb, cm_objc_stringUTF8(k));
            sb_append(sb, ":");
            json_emit_obj(sb, v, depth + 1);
        }
        sb_append(sb, "}");
    } else {
        sb_append(sb, "null");
    }
}

static cm_id imp_json_parse(cm_id s, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)s; (void)c; (void)a1; (void)a2; (void)a3;
    const char *bytes = (const char *)cm_objc_msgSend((cm_id)a0, cm_sel_registerName("bytes"), 0, 0, 0, 0);
    cm_usize len = (cm_usize)cm_objc_msgSend((cm_id)a0, cm_sel_registerName("length"), 0, 0, 0, 0);
    if (!bytes || len == 0) return NULL;
    json_cursor_t cur = { bytes, bytes + len };
    return json_parse_value(&cur, 0);
}

static cm_id imp_json_emit(cm_id s, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)s; (void)c; (void)a1; (void)a2; (void)a3;
    strbuf_t sb = { NULL, 0, 0 };
    json_emit_obj(&sb, (cm_id)a0, 0);
    cm_id data = cm_objc_msgSend(cm_objc_getClass("NSData"), cm_sel_registerName("dataWithBytes:length:"),
                                 (cm_usize)(sb.data ? sb.data : "{}"), sb.data ? sb.len : 2, 0, 0);
    free(sb.data);
    return data;
}

/* ==================== 2. NSURLSession / NSURLRequest (Dynamic winhttp.dll + data:/file:) ==================== */

typedef struct url_req_data {
    char   url[1024];
    char   method[16];
    cm_u8 *body;
    cm_usize body_len;
} url_req_data_t;

typedef struct http_resp_data {
    cm_isize status_code;
    char     url[512];
} http_resp_data_t;

typedef struct url_task_data {
    char   url[1024];
    char   method[16];
    cm_u8 *body;
    cm_usize body_len;
    void  *completion_block;
    cm_id  result_data;
    cm_id  result_resp;
    cm_isize status_code;
} url_task_data_t;

static int winhttp_fetch(const char *url, const char *method, const cm_u8 *body, cm_usize body_len,
                         cm_u8 **out_buf, cm_usize *out_len, cm_isize *out_status) {
    *out_buf = NULL; *out_len = 0; *out_status = 0;

    /* Deterministic offline schemes: data: and file: */
    if (strncmp(url, "data:", 5) == 0) {
        const char *comma = strchr(url + 5, ',');
        if (!comma) return 0;
        const char *payload = comma + 1;
        cm_usize plen = strlen(payload);
        cm_u8 *copy = (cm_u8 *)malloc(plen + 1);
        if (!copy) return 0;
        memcpy(copy, payload, plen + 1);
        *out_buf = copy;
        *out_len = plen;
        *out_status = 200;
        return 1;
    }
    if (strncmp(url, "file://", 7) == 0 || url[0] == '/') {
        const char *p = (strncmp(url, "file://", 7) == 0) ? (url + 7) : url;
        FILE *f = fopen(p, "rb");
        if (!f) f = (FILE *)darwin_fopen(p, "rb");
        if (!f && p[0] == '/') {
            char zp[MAX_PATH * 2];
            snprintf(zp, sizeof(zp), "Z:%s", p);
            f = fopen(zp, "rb");
        }
        if (!f) { *out_status = 404; return 0; }
        fseek(f, 0, SEEK_END);
        long sz = ftell(f);
        fseek(f, 0, SEEK_SET);
        if (sz > 0 && sz <= 16 * 1024 * 1024) {
            *out_buf = (cm_u8 *)malloc((cm_usize)sz + 1);
            if (*out_buf) {
                *out_len = fread(*out_buf, 1, (cm_usize)sz, f);
                (*out_buf)[*out_len] = 0;
                *out_status = 200;
            }
        }
        fclose(f);
        return (*out_buf != NULL);
    }

    /* Live HTTP/HTTPS via dynamically loaded winhttp.dll (zero extra PE imports) */
    int is_https = (strncmp(url, "https://", 8) == 0);
    const char *host_start = is_https ? (url + 8) : ((strncmp(url, "http://", 7) == 0) ? (url + 7) : NULL);
    if (!host_start) return 0;

    char host[256] = {0}, path[768] = "/";
    WORD port = is_https ? 443 : 80;
    const char *slash = strchr(host_start, '/');
    cm_usize hlen = slash ? (cm_usize)(slash - host_start) : strlen(host_start);
    if (hlen >= sizeof(host)) hlen = sizeof(host) - 1;
    memcpy(host, host_start, hlen);
    host[hlen] = '\0';
    char *colon = strchr(host, ':');
    if (colon) { *colon = '\0'; port = (WORD)atoi(colon + 1); }
    if (slash) snprintf(path, sizeof(path), "%s", slash);

    HMODULE hwh = LoadLibraryA("winhttp.dll");
    if (!hwh) return 0;

    typedef void *(WINAPI *pfn_Open)(LPCWSTR, DWORD, LPCWSTR, LPCWSTR, DWORD);
    typedef void *(WINAPI *pfn_Connect)(void *, LPCWSTR, WORD, DWORD);
    typedef void *(WINAPI *pfn_OpenReq)(void *, LPCWSTR, LPCWSTR, LPCWSTR, LPCWSTR, LPCWSTR *, DWORD);
    typedef BOOL  (WINAPI *pfn_SendReq)(void *, LPCWSTR, DWORD, LPVOID, DWORD, DWORD, DWORD_PTR);
    typedef BOOL  (WINAPI *pfn_RecvResp)(void *, LPVOID);
    typedef BOOL  (WINAPI *pfn_QueryHdrs)(void *, DWORD, LPCWSTR, LPVOID, LPDWORD, LPDWORD);
    typedef BOOL  (WINAPI *pfn_ReadData)(void *, LPVOID, DWORD, LPDWORD);
    typedef BOOL  (WINAPI *pfn_Close)(void *);

    pfn_Open      pOpen  = (pfn_Open)(void *)GetProcAddress(hwh, "WinHttpOpen");
    pfn_Connect   pConn  = (pfn_Connect)(void *)GetProcAddress(hwh, "WinHttpConnect");
    pfn_OpenReq   pReq   = (pfn_OpenReq)(void *)GetProcAddress(hwh, "WinHttpOpenRequest");
    pfn_SendReq   pSend  = (pfn_SendReq)(void *)GetProcAddress(hwh, "WinHttpSendRequest");
    pfn_RecvResp  pRecv  = (pfn_RecvResp)(void *)GetProcAddress(hwh, "WinHttpReceiveResponse");
    pfn_QueryHdrs pQry   = (pfn_QueryHdrs)(void *)GetProcAddress(hwh, "WinHttpQueryHeaders");
    pfn_ReadData  pRead  = (pfn_ReadData)(void *)GetProcAddress(hwh, "WinHttpReadData");
    pfn_Close     pClose = (pfn_Close)(void *)GetProcAddress(hwh, "WinHttpCloseHandle");
    if (!pOpen || !pConn || !pReq || !pSend || !pRecv || !pQry || !pRead || !pClose) {
        FreeLibrary(hwh);
        return 0;
    }

    WCHAR whost[256], wpath[768], wmeth[16];
    MultiByteToWideChar(CP_UTF8, 0, host, -1, whost, 256);
    MultiByteToWideChar(CP_UTF8, 0, path, -1, wpath, 768);
    MultiByteToWideChar(CP_UTF8, 0, (method && method[0]) ? method : "GET", -1, wmeth, 16);

    int ok = 0;
    void *hSess = pOpen(L"CoMac-NSURLSession/0.7", 0, NULL, NULL, 0);
    void *hConn = hSess ? pConn(hSess, whost, port, 0) : NULL;
    void *hReq  = hConn ? pReq(hConn, wmeth, wpath, NULL, NULL, NULL, is_https ? 0x00800000u : 0u) : NULL;
    if (hReq && pSend(hReq, NULL, 0, (LPVOID)body, (DWORD)body_len, (DWORD)body_len, 0) && pRecv(hReq, NULL)) {
        DWORD status = 0, ssz = sizeof(status);
        pQry(hReq, 0x20000000u | 19u, NULL, &status, &ssz, NULL); /* WINHTTP_QUERY_STATUS_CODE | FLAG_NUMBER */
        *out_status = (cm_isize)status;
        cm_usize cap = 4096, len = 0;
        cm_u8 *buf = (cm_u8 *)malloc(cap);
        if (buf) {
            for (;;) {
                if (len + 4096 > cap) {
                    cap *= 2;
                    if (cap > 8 * 1024 * 1024) break;
                    cm_u8 *nb = (cm_u8 *)realloc(buf, cap);
                    if (!nb) break;
                    buf = nb;
                }
                DWORD got = 0;
                if (!pRead(hReq, buf + len, 4096, &got) || got == 0) break;
                len += got;
            }
            buf[len] = 0;
            *out_buf = buf;
            *out_len = len;
            ok = 1;
        }
    }
    if (hReq)  pClose(hReq);
    if (hConn) pClose(hConn);
    if (hSess) pClose(hSess);
    FreeLibrary(hwh);
    return ok;
}

static void extract_url_str(cm_id obj, char *out, cm_usize cap) {
    out[0] = '\0';
    if (!obj) return;
    if (cm_objc_isKindOfClassName(obj, "NSURLRequest")) {
        url_req_data_t *rd = (url_req_data_t *)cm_objc_instancePayload(obj);
        if (rd) snprintf(out, cap, "%s", rd->url);
        return;
    }
    const char *cs = (const char *)cm_objc_msgSend(obj, cm_sel_registerName("UTF8String"), 0, 0, 0, 0);
    if (cs) snprintf(out, cap, "%s", cs);
}

static cm_id imp_urlreq_withURL(cm_id s, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)s; (void)c; (void)a1; (void)a2; (void)a3;
    cm_id r = cm_objc_allocInstance("NSMutableURLRequest", sizeof(url_req_data_t));
    url_req_data_t *d = (url_req_data_t *)cm_objc_instancePayload(r);
    if (d) {
        extract_url_str((cm_id)a0, d->url, sizeof(d->url));
        snprintf(d->method, sizeof(d->method), "GET");
    }
    return r;
}
static cm_id imp_urlreq_setMeth(cm_id s, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)c; (void)a1; (void)a2; (void)a3;
    url_req_data_t *d = (url_req_data_t *)cm_objc_instancePayload(s);
    const char *m = cm_objc_stringUTF8((cm_id)a0);
    if (d && m) snprintf(d->method, sizeof(d->method), "%s", m);
    return NULL;
}
static cm_id imp_httpresp_status(cm_id s, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)c; (void)a0; (void)a1; (void)a2; (void)a3;
    http_resp_data_t *d = (http_resp_data_t *)cm_objc_instancePayload(s);
    return (cm_id)(cm_usize)(d ? d->status_code : 0);
}

static cm_id g_shared_session = NULL;
static cm_id imp_urlsess_shared(cm_id s, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)s; (void)c; (void)a0; (void)a1; (void)a2; (void)a3;
    if (!g_shared_session) g_shared_session = cm_objc_allocInstance("NSURLSession", 16);
    return g_shared_session;
}
static cm_id imp_urlsess_dataTask(cm_id s, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)s; (void)c; (void)a2; (void)a3;
    cm_id task = cm_objc_allocInstance("NSURLSessionDataTask", sizeof(url_task_data_t));
    url_task_data_t *td = (url_task_data_t *)cm_objc_instancePayload(task);
    if (td) {
        extract_url_str((cm_id)a0, td->url, sizeof(td->url));
        snprintf(td->method, sizeof(td->method), "GET");
        if (cm_objc_isKindOfClassName((cm_id)a0, "NSURLRequest")) {
            url_req_data_t *rd = (url_req_data_t *)cm_objc_instancePayload((cm_id)a0);
            if (rd && rd->method[0]) snprintf(td->method, sizeof(td->method), "%s", rd->method);
        }
        td->completion_block = (void *)a1;
    }
    return task;
}
static cm_id imp_urltask_resume(cm_id s, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)c; (void)a0; (void)a1; (void)a2; (void)a3;
    url_task_data_t *td = (url_task_data_t *)cm_objc_instancePayload(s);
    if (!td) return NULL;
    cm_u8 *buf = NULL; cm_usize len = 0; cm_isize st = 0;
    if (winhttp_fetch(td->url, td->method, td->body, td->body_len, &buf, &len, &st)) {
        td->result_data = cm_objc_msgSend(cm_objc_getClass("NSData"), cm_sel_registerName("dataWithBytes:length:"),
                                          (cm_usize)buf, len, 0, 0);
        free(buf);
    }
    td->status_code = st;
    td->result_resp = cm_objc_allocInstance("NSHTTPURLResponse", sizeof(http_resp_data_t));
    http_resp_data_t *hr = (http_resp_data_t *)cm_objc_instancePayload(td->result_resp);
    if (hr) { hr->status_code = st; snprintf(hr->url, sizeof(hr->url), "%s", td->url); }

    /* Invoke Apple completion block: void (^)(NSData *, NSURLResponse *, NSError *) */
    if (td->completion_block) {
        typedef struct cm_blk_hdr { void *isa; int flags; int res; void *invoke; } cm_blk_hdr_t;
        cm_blk_hdr_t *blk = (cm_blk_hdr_t *)td->completion_block;
        if (blk->invoke) {
            comac_call_sysv_imp3(blk->invoke, td->completion_block, (const char *)td->result_data,
                                 (cm_usize)td->result_resp, 0, 0);
        }
    }
    return NULL;
}
static cm_id imp_urltask_data(cm_id s, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)c; (void)a0; (void)a1; (void)a2; (void)a3;
    url_task_data_t *td = (url_task_data_t *)cm_objc_instancePayload(s);
    return td ? td->result_data : NULL;
}
static cm_id imp_urltask_status(cm_id s, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)c; (void)a0; (void)a1; (void)a2; (void)a3;
    url_task_data_t *td = (url_task_data_t *)cm_objc_instancePayload(s);
    return (cm_id)(cm_usize)(td ? td->status_code : 0);
}

/* ==================== 3. Security.framework Keychain (Dynamic crypt32.dll DPAPI) ==================== */

const char *cm_kSecClass                = "class";
const char *cm_kSecClassGenericPassword = "genp";
const char *cm_kSecAttrService          = "svce";
const char *cm_kSecAttrAccount          = "acct";
const char *cm_kSecValueData            = "v_Data";
const char *cm_kSecReturnData           = "r_Data";
const char *cm_kSecMatchLimit           = "m_Limit";
const char *cm_kSecMatchLimitOne        = "m_LimitOne";
void       *cm_kSecRandomDefault        = NULL;

typedef struct kc_cfstr {
    void       *isa;
    cm_usize    flags;
    const char *data;
    cm_usize    length;
} kc_cfstr_t;

static const char *const g_kc_cfstr_names[8] = {
    "class", "genp", "svce", "acct", "v_Data", "r_Data", "m_Limit", "m_LimitOne"
};
static kc_cfstr_t g_kc_cfstrs[8];
static void      *g_kc_cfstr_ptrs[8];

typedef struct kc_entry {
    char     service[128];
    char     account[128];
    cm_u8   *blob;
    cm_usize blob_len;
    int      dpapi_protected;
    int      used;
} kc_entry_t;

#define KC_MAX_ITEMS 64
static kc_entry_t g_keychain[KC_MAX_ITEMS];

typedef struct cm_crypto_blob { DWORD cbData; BYTE *pbData; } cm_crypto_blob_t;

static int dpapi_protect(const cm_u8 *in, cm_usize in_len, cm_u8 **out, cm_usize *out_len) {
    HMODULE hc = LoadLibraryA("crypt32.dll");
    if (!hc) return 0;
    typedef BOOL (WINAPI *pfn_Prot)(cm_crypto_blob_t *, LPCWSTR, void *, void *, void *, DWORD, cm_crypto_blob_t *);
    pfn_Prot pProt = (pfn_Prot)(void *)GetProcAddress(hc, "CryptProtectData");
    int ok = 0;
    if (pProt) {
        cm_crypto_blob_t ib = { (DWORD)in_len, (BYTE *)in }, ob = { 0, NULL };
        if (pProt(&ib, L"CoMacKeychain", NULL, NULL, NULL, 1u /* CRYPTPROTECT_UI_FORBIDDEN */, &ob) && ob.pbData) {
            *out = (cm_u8 *)malloc(ob.cbData);
            if (*out) { memcpy(*out, ob.pbData, ob.cbData); *out_len = ob.cbData; ok = 1; }
            LocalFree(ob.pbData);
        }
    }
    FreeLibrary(hc);
    return ok;
}

static int dpapi_unprotect(const cm_u8 *in, cm_usize in_len, cm_u8 **out, cm_usize *out_len) {
    HMODULE hc = LoadLibraryA("crypt32.dll");
    if (!hc) return 0;
    typedef BOOL (WINAPI *pfn_Unprot)(cm_crypto_blob_t *, LPWSTR *, void *, void *, void *, DWORD, cm_crypto_blob_t *);
    pfn_Unprot pUnprot = (pfn_Unprot)(void *)GetProcAddress(hc, "CryptUnprotectData");
    int ok = 0;
    if (pUnprot) {
        cm_crypto_blob_t ib = { (DWORD)in_len, (BYTE *)in }, ob = { 0, NULL };
        if (pUnprot(&ib, NULL, NULL, NULL, NULL, 1u, &ob) && ob.pbData) {
            *out = (cm_u8 *)malloc(ob.cbData);
            if (*out) { memcpy(*out, ob.pbData, ob.cbData); *out_len = ob.cbData; ok = 1; }
            LocalFree(ob.pbData);
        }
    }
    FreeLibrary(hc);
    return ok;
}

static const char *kc_dict_str(cm_id dict, const char *key_cstr) {
    if (!dict) return "";
    cm_id v = cm_objc_msgSend(dict, cm_sel_registerName("objectForKey:"), (cm_usize)ns_str(key_cstr), 0, 0, 0);
    return v ? cm_objc_stringUTF8(v) : "";
}

cm_i32 cm_SecItemAdd(void *attrs_dict, void **result) {
    (void)result;
    if (!attrs_dict) return -50;
    const char *svc = kc_dict_str((cm_id)attrs_dict, cm_kSecAttrService);
    const char *acc = kc_dict_str((cm_id)attrs_dict, cm_kSecAttrAccount);
    cm_id vdata = cm_objc_msgSend((cm_id)attrs_dict, cm_sel_registerName("objectForKey:"),
                                  (cm_usize)ns_str(cm_kSecValueData), 0, 0, 0);
    if (!vdata) return -50;
    const cm_u8 *bytes = (const cm_u8 *)cm_objc_msgSend(vdata, cm_sel_registerName("bytes"), 0, 0, 0, 0);
    cm_usize len = (cm_usize)cm_objc_msgSend(vdata, cm_sel_registerName("length"), 0, 0, 0, 0);
    if (!bytes) return -50;

    int slot = -1;
    for (int i = 0; i < KC_MAX_ITEMS; ++i) {
        if (g_keychain[i].used && strcmp(g_keychain[i].service, svc) == 0 && strcmp(g_keychain[i].account, acc) == 0) {
            return -25299; /* errSecDuplicateItem */
        }
        if (!g_keychain[i].used && slot < 0) slot = i;
    }
    if (slot < 0) return -108;

    kc_entry_t *e = &g_keychain[slot];
    memset(e, 0, sizeof(*e));
    snprintf(e->service, sizeof(e->service), "%s", svc);
    snprintf(e->account, sizeof(e->account), "%s", acc);
    if (dpapi_protect(bytes, len, &e->blob, &e->blob_len)) {
        e->dpapi_protected = 1;
    } else {
        e->blob = (cm_u8 *)malloc(len ? len : 1);
        if (e->blob && len > 0) memcpy(e->blob, bytes, len);
        e->blob_len = len;
        e->dpapi_protected = 0;
    }
    e->used = 1;
    return 0; /* errSecSuccess */
}

cm_i32 cm_SecItemCopyMatching(void *query_dict, void **result) {
    if (!query_dict) return -50;
    const char *svc = kc_dict_str((cm_id)query_dict, cm_kSecAttrService);
    const char *acc = kc_dict_str((cm_id)query_dict, cm_kSecAttrAccount);
    for (int i = 0; i < KC_MAX_ITEMS; ++i) {
        if (!g_keychain[i].used) continue;
        if (svc[0] && strcmp(g_keychain[i].service, svc) != 0) continue;
        if (acc[0] && strcmp(g_keychain[i].account, acc) != 0) continue;
        if (result) {
            cm_u8 *plain = NULL; cm_usize plen = 0;
            if (g_keychain[i].dpapi_protected && dpapi_unprotect(g_keychain[i].blob, g_keychain[i].blob_len, &plain, &plen)) {
                *result = cm_objc_msgSend(cm_objc_getClass("NSData"), cm_sel_registerName("dataWithBytes:length:"),
                                          (cm_usize)plain, plen, 0, 0);
                free(plain);
            } else {
                *result = cm_objc_msgSend(cm_objc_getClass("NSData"), cm_sel_registerName("dataWithBytes:length:"),
                                          (cm_usize)g_keychain[i].blob, g_keychain[i].blob_len, 0, 0);
            }
        }
        return 0;
    }
    return -25300; /* errSecItemNotFound */
}

cm_i32 cm_SecItemUpdate(void *query_dict, void *update_dict) {
    if (!query_dict || !update_dict) return -50;
    const char *svc = kc_dict_str((cm_id)query_dict, cm_kSecAttrService);
    const char *acc = kc_dict_str((cm_id)query_dict, cm_kSecAttrAccount);
    for (int i = 0; i < KC_MAX_ITEMS; ++i) {
        if (!g_keychain[i].used) continue;
        if (strcmp(g_keychain[i].service, svc) == 0 && strcmp(g_keychain[i].account, acc) == 0) {
            cm_id vdata = cm_objc_msgSend((cm_id)update_dict, cm_sel_registerName("objectForKey:"),
                                          (cm_usize)ns_str(cm_kSecValueData), 0, 0, 0);
            if (!vdata) return -50;
            const cm_u8 *bytes = (const cm_u8 *)cm_objc_msgSend(vdata, cm_sel_registerName("bytes"), 0, 0, 0, 0);
            cm_usize len = (cm_usize)cm_objc_msgSend(vdata, cm_sel_registerName("length"), 0, 0, 0, 0);
            free(g_keychain[i].blob);
            g_keychain[i].blob = NULL;
            if (dpapi_protect(bytes, len, &g_keychain[i].blob, &g_keychain[i].blob_len)) {
                g_keychain[i].dpapi_protected = 1;
            } else {
                g_keychain[i].blob = (cm_u8 *)malloc(len ? len : 1);
                if (g_keychain[i].blob && len > 0) memcpy(g_keychain[i].blob, bytes, len);
                g_keychain[i].blob_len = len;
                g_keychain[i].dpapi_protected = 0;
            }
            return 0;
        }
    }
    return -25300;
}

cm_i32 cm_SecItemDelete(void *query_dict) {
    if (!query_dict) return -50;
    const char *svc = kc_dict_str((cm_id)query_dict, cm_kSecAttrService);
    const char *acc = kc_dict_str((cm_id)query_dict, cm_kSecAttrAccount);
    int deleted = 0;
    for (int i = 0; i < KC_MAX_ITEMS; ++i) {
        if (!g_keychain[i].used) continue;
        if (svc[0] && strcmp(g_keychain[i].service, svc) != 0) continue;
        if (acc[0] && strcmp(g_keychain[i].account, acc) != 0) continue;
        free(g_keychain[i].blob);
        memset(&g_keychain[i], 0, sizeof(g_keychain[i]));
        deleted = 1;
    }
    return deleted ? 0 : -25300;
}

cm_i32 cm_SecRandomCopyBytes(void *rnd, cm_usize count, void *bytes) {
    (void)rnd;
    if (!bytes) return -50;
    return darwin_getentropy(bytes, count);
}

/* ==================== 4. Accessibility (AXUIElement*), CGEvent*, CF Extras & Full CGRect Suite ==================== */

const cg_rect_t cm_CGRectNull     = { { 1e300, 1e300 }, { 0.0, 0.0 } };
const cg_rect_t cm_CGRectInfinite = { { -1e150, -1e150 }, { 2e150, 2e150 } };
const char     *cm_CADynamicRangeStandard = "standard";

static int g_ax_syswide = 1;
cm_u8  cm_AXIsProcessTrusted(void) { return 1; }
cm_u8  cm_AXIsProcessTrustedWithOptions(void *opts) { (void)opts; return 1; }
void  *cm_AXUIElementCreateSystemWide(void) { return &g_ax_syswide; }
void  *cm_AXUIElementCreateApplication(cm_i32 pid) {
    cm_i32 *p = (cm_i32 *)calloc(1, sizeof(cm_i32) * 4);
    if (p) *p = pid;
    return p;
}
cm_usize cm_AXUIElementGetTypeID(void) { return 41; }
cm_i32 cm_AXUIElementGetPid(void *elem, cm_i32 *out_pid) {
    if (out_pid) *out_pid = elem ? *(cm_i32 *)elem : (cm_i32)GetCurrentProcessId();
    return 0;
}
cm_i32 cm_AXUIElementCopyAttributeValue(void *e, void *a, void **v) { (void)e; (void)a; if (v) *v = NULL; return -25212; }
cm_i32 cm_AXUIElementCopyMultipleAttributeValues(void *e, void *a, cm_u32 o, void **v) { (void)e; (void)a; (void)o; if (v) *v = NULL; return -25212; }
cm_i32 cm_AXUIElementCopyElementAtPosition(void *e, float x, float y, void **v) { (void)e; (void)x; (void)y; if (v) *v = &g_ax_syswide; return 0; }
cm_i32 cm_AXUIElementSetAttributeValue(void *e, void *a, void *v) { (void)e; (void)a; (void)v; return 0; }
cm_i32 cm_AXUIElementIsAttributeSettable(void *e, void *a, cm_u8 *s) { (void)e; (void)a; if (s) *s = 1; return 0; }
cm_i32 cm_AXUIElementPerformAction(void *e, void *a) { (void)e; (void)a; return 0; }
cm_i32 cm_AXUIElementSetMessagingTimeout(void *e, float sec) { (void)e; (void)sec; return 0; }
cm_i32 cm_AXObserverCreate(cm_i32 pid, void *cb, void **out_obs) { (void)pid; (void)cb; if (out_obs) *out_obs = calloc(1, 32); return 0; }
cm_i32 cm_AXObserverAddNotification(void *obs, void *el, void *notif, void *ref) { (void)obs; (void)el; (void)notif; (void)ref; return 0; }
void  *cm_AXObserverGetRunLoopSource(void *obs) { return obs; }

typedef struct ax_val_obj { cm_u32 type; cm_u8 payload[64]; } ax_val_obj_t;
void  *cm_AXValueCreate(cm_u32 type, const void *val_ptr) {
    ax_val_obj_t *v = (ax_val_obj_t *)calloc(1, sizeof(ax_val_obj_t));
    if (v) { v->type = type; if (val_ptr) memcpy(v->payload, val_ptr, 32); }
    return v;
}
cm_u32 cm_AXValueGetType(void *v) { return v ? ((ax_val_obj_t *)v)->type : 0; }
cm_usize cm_AXValueGetTypeID(void) { return 42; }
cm_u8  cm_AXValueGetValue(void *v, cm_u32 type, void *out_ptr) {
    ax_val_obj_t *av = (ax_val_obj_t *)v;
    if (!av || !out_ptr || av->type != type) return 0;
    memcpy(out_ptr, av->payload, 32);
    return 1;
}

/* CGEvent* & Desktop Screen/CF Extras */
void  *cm_CGEventTapCreate(cm_u32 tap, cm_u32 place, cm_u32 opts, cm_u64 mask, void *cb, void *info) {
    (void)tap; (void)place; (void)opts; (void)mask; (void)cb; (void)info;
    return calloc(1, 32);
}
void  *cm_CGEventTapCreateForPid(cm_i32 pid, cm_u32 place, cm_u32 opts, cm_u64 mask, void *cb, void *info) {
    (void)pid; return cm_CGEventTapCreate(0, place, opts, mask, cb, info);
}
void   cm_CGEventTapEnable(void *tap, cm_u8 enable) { (void)tap; (void)enable; }
cg_point_t cm_CGEventGetLocation(void *ev) {
    (void)ev;
    POINT pt = { 0, 0 };
    GetCursorPos(&pt);
    cg_point_t r = { (double)pt.x, (double)pt.y };
    return r;
}
void   cm_CGEventSetLocation(void *ev, cg_point_t pt) { (void)ev; (void)pt; }
cm_u64 cm_CGEventGetTimestamp(void *ev) { (void)ev; return (cm_u64)GetTickCount64() * 1000000ULL; }
cm_i64 cm_CGEventGetIntegerValueField(void *ev, cm_u32 field) { (void)ev; (void)field; return 0; }
cm_u8  cm_CGPreflightScreenCaptureAccess(void) { return 1; }
void   cm_CGContextSetInterpolationQuality(void *ctx, cm_i32 q) { (void)ctx; (void)q; }
void   cm_CFMachPortInvalidate(void *port) { (void)port; }

/* Full CGRect geometry suite */
double cm_CGRectGetMinX(cg_rect_t r)   { return r.size.width  >= 0 ? r.origin.x : r.origin.x + r.size.width; }
double cm_CGRectGetMidX(cg_rect_t r)   { return r.origin.x + r.size.width * 0.5; }
double cm_CGRectGetMaxX(cg_rect_t r)   { return r.size.width  >= 0 ? r.origin.x + r.size.width : r.origin.x; }
double cm_CGRectGetMinY(cg_rect_t r)   { return r.size.height >= 0 ? r.origin.y : r.origin.y + r.size.height; }
double cm_CGRectGetMidY(cg_rect_t r)   { return r.origin.y + r.size.height * 0.5; }
double cm_CGRectGetMaxY(cg_rect_t r)   { return r.size.height >= 0 ? r.origin.y + r.size.height : r.origin.y; }
double cm_CGRectGetWidth(cg_rect_t r)  { return fabs(r.size.width); }
double cm_CGRectGetHeight(cg_rect_t r) { return fabs(r.size.height); }
cm_u8  cm_CGRectIsEmpty(cg_rect_t r)   { return (r.size.width <= 0.0 || r.size.height <= 0.0) ? 1 : 0; }
cm_u8  cm_CGRectIsNull(cg_rect_t r)    { return (r.origin.x >= 1e200) ? 1 : 0; }
cm_u8  cm_CGRectIsInfinite(cg_rect_t r){ return (r.size.width >= 1e100) ? 1 : 0; }
cm_u8  cm_CGRectContainsRect(cg_rect_t r1, cg_rect_t r2) {
    return (cm_CGRectGetMinX(r2) >= cm_CGRectGetMinX(r1) && cm_CGRectGetMaxX(r2) <= cm_CGRectGetMaxX(r1) &&
            cm_CGRectGetMinY(r2) >= cm_CGRectGetMinY(r1) && cm_CGRectGetMaxY(r2) <= cm_CGRectGetMaxY(r1)) ? 1 : 0;
}
cg_rect_t cm_CGRectInset(cg_rect_t r, double dx, double dy) {
    cg_rect_t o = { { r.origin.x + dx, r.origin.y + dy }, { r.size.width - 2.0 * dx, r.size.height - 2.0 * dy } };
    return o;
}
cg_rect_t cm_CGRectOffset(cg_rect_t r, double dx, double dy) {
    cg_rect_t o = { { r.origin.x + dx, r.origin.y + dy }, { r.size.width, r.size.height } };
    return o;
}
cg_rect_t cm_CGRectIntersection(cg_rect_t a, cg_rect_t b) {
    double x0 = cm_CGRectGetMinX(a) > cm_CGRectGetMinX(b) ? cm_CGRectGetMinX(a) : cm_CGRectGetMinX(b);
    double y0 = cm_CGRectGetMinY(a) > cm_CGRectGetMinY(b) ? cm_CGRectGetMinY(a) : cm_CGRectGetMinY(b);
    double x1 = cm_CGRectGetMaxX(a) < cm_CGRectGetMaxX(b) ? cm_CGRectGetMaxX(a) : cm_CGRectGetMaxX(b);
    double y1 = cm_CGRectGetMaxY(a) < cm_CGRectGetMaxY(b) ? cm_CGRectGetMaxY(a) : cm_CGRectGetMaxY(b);
    if (x1 <= x0 || y1 <= y0) return cm_CGRectNull;
    cg_rect_t o = { { x0, y0 }, { x1 - x0, y1 - y0 } };
    return o;
}
cg_rect_t cm_CGRectUnion(cg_rect_t a, cg_rect_t b) {
    double x0 = cm_CGRectGetMinX(a) < cm_CGRectGetMinX(b) ? cm_CGRectGetMinX(a) : cm_CGRectGetMinX(b);
    double y0 = cm_CGRectGetMinY(a) < cm_CGRectGetMinY(b) ? cm_CGRectGetMinY(a) : cm_CGRectGetMinY(b);
    double x1 = cm_CGRectGetMaxX(a) > cm_CGRectGetMaxX(b) ? cm_CGRectGetMaxX(a) : cm_CGRectGetMaxX(b);
    double y1 = cm_CGRectGetMaxY(a) > cm_CGRectGetMaxY(b) ? cm_CGRectGetMaxY(a) : cm_CGRectGetMaxY(b);
    cg_rect_t o = { { x0, y0 }, { x1 - x0, y1 - y0 } };
    return o;
}
void cm_CGRectDivide(cg_rect_t r, cg_rect_t *slice, cg_rect_t *rem, double amount, cm_u32 edge) {
    if (amount < 0.0) amount = 0.0;
    cg_rect_t s = r, m = r;
    switch (edge) {
    case 0:
        if (amount > r.size.width) amount = r.size.width;
        s.size.width = amount;
        m.origin.x = r.origin.x + amount;
        m.size.width = r.size.width - amount;
        break;
    case 1:
        if (amount > r.size.height) amount = r.size.height;
        s.size.height = amount;
        m.origin.y = r.origin.y + amount;
        m.size.height = r.size.height - amount;
        break;
    case 2:
        if (amount > r.size.width) amount = r.size.width;
        s.origin.x = r.origin.x + (r.size.width - amount);
        s.size.width = amount;
        m.size.width = r.size.width - amount;
        break;
    case 3:
        if (amount > r.size.height) amount = r.size.height;
        s.origin.y = r.origin.y + (r.size.height - amount);
        s.size.height = amount;
        m.size.height = r.size.height - amount;
        break;
    default:
        break;
    }
    if (slice) *slice = s;
    if (rem)   *rem = m;
}
void *cm_CGRectCreateDictionaryRepresentation(cg_rect_t r) {
    (void)r;
    return cm_objc_msgSend(cm_objc_getClass("NSMutableDictionary"), cm_sel_registerName("dictionary"), 0, 0, 0, 0);
}

/* ==================== 5. Symbol Export Table & ObjC Registration ==================== */

typedef struct ns_export {
    const char *name;
    void       *ptr;
    int         is_data;
} ns_export_t;

static const ns_export_t g_netsec_exports[] = {
    /* Security.framework */
    { "_kSecClass",                              (void *)&g_kc_cfstr_ptrs[0], 1 },
    { "_kSecClassGenericPassword",               (void *)&g_kc_cfstr_ptrs[1], 1 },
    { "_kSecAttrService",                        (void *)&g_kc_cfstr_ptrs[2], 1 },
    { "_kSecAttrAccount",                        (void *)&g_kc_cfstr_ptrs[3], 1 },
    { "_kSecValueData",                          (void *)&g_kc_cfstr_ptrs[4], 1 },
    { "_kSecReturnData",                         (void *)&g_kc_cfstr_ptrs[5], 1 },
    { "_kSecMatchLimit",                         (void *)&g_kc_cfstr_ptrs[6], 1 },
    { "_kSecMatchLimitOne",                      (void *)&g_kc_cfstr_ptrs[7], 1 },
    { "_kSecRandomDefault",                      (void *)&cm_kSecRandomDefault, 1 },
    { "_SecItemAdd",                             (void *)cm_SecItemAdd, 0 },
    { "_SecItemCopyMatching",                    (void *)cm_SecItemCopyMatching, 0 },
    { "_SecItemUpdate",                          (void *)cm_SecItemUpdate, 0 },
    { "_SecItemDelete",                          (void *)cm_SecItemDelete, 0 },
    { "_SecRandomCopyBytes",                     (void *)cm_SecRandomCopyBytes, 0 },

    /* ApplicationServices / Accessibility */
    { "_AXIsProcessTrusted",                     (void *)cm_AXIsProcessTrusted, 0 },
    { "_AXIsProcessTrustedWithOptions",          (void *)cm_AXIsProcessTrustedWithOptions, 0 },
    { "_AXUIElementCreateSystemWide",            (void *)cm_AXUIElementCreateSystemWide, 0 },
    { "_AXUIElementCreateApplication",           (void *)cm_AXUIElementCreateApplication, 0 },
    { "_AXUIElementGetTypeID",                   (void *)cm_AXUIElementGetTypeID, 0 },
    { "_AXUIElementGetPid",                      (void *)cm_AXUIElementGetPid, 0 },
    { "_AXUIElementCopyAttributeValue",          (void *)cm_AXUIElementCopyAttributeValue, 0 },
    { "_AXUIElementCopyMultipleAttributeValues", (void *)cm_AXUIElementCopyMultipleAttributeValues, 0 },
    { "_AXUIElementCopyElementAtPosition",       (void *)cm_AXUIElementCopyElementAtPosition, 0 },
    { "_AXUIElementSetAttributeValue",           (void *)cm_AXUIElementSetAttributeValue, 0 },
    { "_AXUIElementIsAttributeSettable",         (void *)cm_AXUIElementIsAttributeSettable, 0 },
    { "_AXUIElementPerformAction",               (void *)cm_AXUIElementPerformAction, 0 },
    { "_AXUIElementSetMessagingTimeout",         (void *)cm_AXUIElementSetMessagingTimeout, 0 },
    { "_AXObserverCreate",                       (void *)cm_AXObserverCreate, 0 },
    { "_AXObserverAddNotification",              (void *)cm_AXObserverAddNotification, 0 },
    { "_AXObserverGetRunLoopSource",             (void *)cm_AXObserverGetRunLoopSource, 0 },
    { "_AXValueCreate",                          (void *)cm_AXValueCreate, 0 },
    { "_AXValueGetType",                         (void *)cm_AXValueGetType, 0 },
    { "_AXValueGetTypeID",                       (void *)cm_AXValueGetTypeID, 0 },
    { "_AXValueGetValue",                        (void *)cm_AXValueGetValue, 0 },

    /* CGEvent / CoreGraphics / CF / QuartzCore extras */
    { "_CGEventTapCreate",                       (void *)cm_CGEventTapCreate, 0 },
    { "_CGEventTapCreateForPid",                 (void *)cm_CGEventTapCreateForPid, 0 },
    { "_CGEventTapEnable",                       (void *)cm_CGEventTapEnable, 0 },
    { "_CGEventGetLocation",                     (void *)cm_CGEventGetLocation, 0 },
    { "_CGEventSetLocation",                     (void *)cm_CGEventSetLocation, 0 },
    { "_CGEventGetTimestamp",                    (void *)cm_CGEventGetTimestamp, 0 },
    { "_CGEventGetIntegerValueField",            (void *)cm_CGEventGetIntegerValueField, 0 },
    { "_CGPreflightScreenCaptureAccess",         (void *)cm_CGPreflightScreenCaptureAccess, 0 },
    { "_CGContextSetInterpolationQuality",       (void *)cm_CGContextSetInterpolationQuality, 0 },
    { "_CFMachPortInvalidate",                   (void *)cm_CFMachPortInvalidate, 0 },
    { "_CFBooleanGetTypeID",                     (void *)cm_CFBooleanGetTypeID, 0 },
    { "_CADynamicRangeStandard",                 (void *)&cm_CADynamicRangeStandard, 1 },
    { "_CGRectNull",                             (void *)&cm_CGRectNull, 1 },
    { "_CGRectInfinite",                         (void *)&cm_CGRectInfinite, 1 },
    { "_CGRectGetMinX",                          (void *)cm_CGRectGetMinX, 8 },
    { "_CGRectGetMidX",                          (void *)cm_CGRectGetMidX, 8 },
    { "_CGRectGetMaxX",                          (void *)cm_CGRectGetMaxX, 8 },
    { "_CGRectGetMinY",                          (void *)cm_CGRectGetMinY, 8 },
    { "_CGRectGetMidY",                          (void *)cm_CGRectGetMidY, 8 },
    { "_CGRectGetMaxY",                          (void *)cm_CGRectGetMaxY, 8 },
    { "_CGRectGetWidth",                         (void *)cm_CGRectGetWidth, 8 },
    { "_CGRectGetHeight",                        (void *)cm_CGRectGetHeight, 8 },
    { "_CGRectIsEmpty",                          (void *)cm_CGRectIsEmpty, 8 },
    { "_CGRectIsNull",                           (void *)cm_CGRectIsNull, 8 },
    { "_CGRectIsInfinite",                       (void *)cm_CGRectIsInfinite, 8 },
    { "_CGRectContainsRect",                     (void *)cm_CGRectContainsRect, 11 },
    { "_CGRectInset",                            (void *)cm_CGRectInset, 9 },
    { "_CGRectOffset",                           (void *)cm_CGRectOffset, 9 },
    { "_CGRectIntersection",                     (void *)cm_CGRectIntersection, 10 },
    { "_CGRectUnion",                            (void *)cm_CGRectUnion, 10 },
    { "_CGRectDivide",                           (void *)cm_CGRectDivide, 12 },
    { "_CGRectCreateDictionaryRepresentation",   (void *)cm_CGRectCreateDictionaryRepresentation, 8 },
};

void *network_security_shim_resolve_symbol(const char *sym_name, int *out_is_data, const char **out_name) {
    if (!sym_name) return NULL;
    for (cm_usize i = 0; i < CM_ARRAY_LEN(g_netsec_exports); ++i) {
        if (strcmp(g_netsec_exports[i].name, sym_name) == 0) {
            if (out_is_data) *out_is_data = g_netsec_exports[i].is_data;
            if (out_name) *out_name = g_netsec_exports[i].name;
            return g_netsec_exports[i].ptr;
        }
    }
    return NULL;
}

void network_security_register_objc_classes(void) {
    g_shared_session = NULL;
    memset(g_keychain, 0, sizeof(g_keychain));
    for (cm_usize i = 0; i < CM_ARRAY_LEN(g_kc_cfstr_names); ++i) {
        g_kc_cfstrs[i].isa    = (void *)&cm_cf_constant_string_class[0];
        g_kc_cfstrs[i].flags  = 0x7C8u;
        g_kc_cfstrs[i].data   = g_kc_cfstr_names[i];
        g_kc_cfstrs[i].length = strlen(g_kc_cfstr_names[i]);
        g_kc_cfstr_ptrs[i]    = (void *)&g_kc_cfstrs[i];
    }

    cm_objc_registerSubclass("NSJSONSerialization", "NSObject");
    cm_objc_registerSubclass("NSNull", "NSObject");
    cm_objc_registerSubclass("NSURLRequest", "NSObject");
    cm_objc_registerSubclass("NSMutableURLRequest", "NSURLRequest");
    cm_objc_registerSubclass("NSURLResponse", "NSObject");
    cm_objc_registerSubclass("NSHTTPURLResponse", "NSURLResponse");
    cm_objc_registerSubclass("NSURLSession", "NSObject");
    cm_objc_registerSubclass("NSURLSessionDataTask", "NSObject");
    cm_objc_registerSubclass("NSURLComponents", "NSObject");

    cm_objc_registerMethod("NSJSONSerialization", "JSONObjectWithData:options:error:", imp_json_parse);
    cm_objc_registerMethod("NSJSONSerialization", "dataWithJSONObject:options:error:", imp_json_emit);

    cm_objc_registerMethod("NSURLRequest", "requestWithURL:", imp_urlreq_withURL);
    cm_objc_registerMethod("NSMutableURLRequest", "requestWithURL:", imp_urlreq_withURL);
    cm_objc_registerMethod("NSMutableURLRequest", "setHTTPMethod:", imp_urlreq_setMeth);
    cm_objc_registerMethod("NSHTTPURLResponse", "statusCode", imp_httpresp_status);

    cm_objc_registerMethod("NSURLSession", "sharedSession", imp_urlsess_shared);
    cm_objc_registerMethod("NSURLSession", "dataTaskWithURL:completionHandler:", imp_urlsess_dataTask);
    cm_objc_registerMethod("NSURLSession", "dataTaskWithRequest:completionHandler:", imp_urlsess_dataTask);
    cm_objc_registerMethod("NSURLSessionDataTask", "resume", imp_urltask_resume);
    cm_objc_registerMethod("NSURLSessionDataTask", "responseData", imp_urltask_data);
    cm_objc_registerMethod("NSURLSessionDataTask", "statusCode", imp_urltask_status);
}

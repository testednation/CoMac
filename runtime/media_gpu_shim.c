/*
 * Clean-Room CoreText (TrueType), ImageIO (PNG/BMP) & GPU (Metal + OpenGL) Shim (v0.5.0)
 *
 * Zero extra PE DLL dependencies (statically uses only GDI32/USER32/KERNEL32/msvcrt;
 * queries real Windows GPU adapter name via dynamic LoadLibraryA("dxgi.dll") when available):
 *   - CoreText + Win32 GDI ClearType/Anti-Aliased TrueType rasterizer into ARGB32 cg_context_t
 *   - ImageIO clean-room RFC 1950/1951 zlib/DEFLATE + PNG decoder (all 5 filters) & BMP decoder
 *   - Metal.framework (MTLCreateSystemDefaultDevice, MTLDevice, MTLBuffer, MTLTexture,
 *     MTLCommandQueue, MTLCommandBuffer, MTLRenderPassDescriptor, MTLRenderCommandEncoder
 *     with barycentric Gouraud triangle rasterizer, CAMetalLayer, MTKView)
 *   - OpenGL / NSOpenGLView (glClearColor, glClear, glBegin/glEnd, glVertex2f/3f, glColor3f/4f,
 *     glRotatef/glTranslatef/glScalef, glFlush, glGetString)
 */

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include "darwin_runtime.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ==================== 1. Win32 GDI Anti-Aliased TrueType Rasterizer & CoreText ==================== */

static HDC     g_tt_dc = NULL;
static HBITMAP g_tt_bmp = NULL;
static cm_u32 *g_tt_bits = NULL;
static cm_u32  g_tt_w = 0, g_tt_h = 0;

static int ensure_tt_surface(cm_u32 need_w, cm_u32 need_h) {
    if (need_w < 512) need_w = 512;
    if (need_h < 96)  need_h = 96;
    if (g_tt_dc && g_tt_bmp && g_tt_bits && need_w <= g_tt_w && need_h <= g_tt_h) return 1;
    if (g_tt_bmp) { DeleteObject(g_tt_bmp); g_tt_bmp = NULL; }
    if (!g_tt_dc) {
        HDC scr = GetDC(NULL);
        g_tt_dc = CreateCompatibleDC(scr);
        if (scr) ReleaseDC(NULL, scr);
    }
    if (!g_tt_dc) return 0;

    BITMAPINFO bmi;
    memset(&bmi, 0, sizeof(bmi));
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = (LONG)need_w;
    bmi.bmiHeader.biHeight = -(LONG)need_h; /* top-down */
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    void *bits = NULL;
    g_tt_bmp = CreateDIBSection(g_tt_dc, &bmi, DIB_RGB_COLORS, &bits, NULL, 0);
    if (!g_tt_bmp || !bits) return 0;
    SelectObject(g_tt_dc, g_tt_bmp);
    g_tt_bits = (cm_u32 *)bits;
    g_tt_w = need_w;
    g_tt_h = need_h;
    return 1;
}

static HFONT create_ui_font(const char *face, int px_height, int bold) {
    if (!face || !face[0]) face = "Segoe UI";
    HFONT f = CreateFontA(-px_height, 0, 0, 0,
                          bold ? FW_SEMIBOLD : FW_NORMAL,
                          FALSE, FALSE, FALSE,
                          DEFAULT_CHARSET, OUT_TT_PRECIS, CLIP_DEFAULT_PRECIS,
                          ANTIALIASED_QUALITY, DEFAULT_PITCH | FF_SWISS, face);
    if (!f) {
        f = CreateFontA(-px_height, 0, 0, 0,
                        bold ? FW_BOLD : FW_NORMAL,
                        FALSE, FALSE, FALSE,
                        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                        ANTIALIASED_QUALITY, DEFAULT_PITCH | FF_SWISS, "Arial");
    }
    return f;
}

cm_i32 cm_CGContextMeasureTextTrueType(const char *text, int pt_size, int bold) {
    if (!text || !text[0]) return 0;
    if (pt_size <= 0) pt_size = 13;
    if (!ensure_tt_surface(512, 96)) return (cm_i32)(strlen(text) * 8);
    HFONT f = create_ui_font("Segoe UI", pt_size, bold);
    if (!f) return (cm_i32)(strlen(text) * 8);
    HGDIOBJ old = SelectObject(g_tt_dc, f);
    WCHAR wbuf[512];
    int wlen = MultiByteToWideChar(CP_UTF8, 0, text, -1, wbuf, 512) - 1;
    SIZE sz = {0, 0};
    if (wlen > 0) GetTextExtentPoint32W(g_tt_dc, wbuf, wlen, &sz);
    SelectObject(g_tt_dc, old);
    DeleteObject(f);
    return (sz.cx > 0) ? (cm_i32)sz.cx : (cm_i32)(strlen(text) * 8);
}

int cm_CGContextDrawTextTrueType(cg_context_t *ctx, cm_i32 x, cm_i32 y,
                                 const char *text, cm_u32 argb,
                                 const char *font_name, int pt_size, int bold) {
    if (!ctx || !ctx->pixels || !text || !text[0]) return 0;
    if (pt_size <= 0) pt_size = 13;
    WCHAR wbuf[512];
    int wlen = MultiByteToWideChar(CP_UTF8, 0, text, -1, wbuf, 512) - 1;
    if (wlen <= 0) return 0;

    cm_u32 need_w = (cm_u32)(wlen * pt_size + 32);
    cm_u32 need_h = (cm_u32)(pt_size * 2 + 16);
    if (need_w > 2048) need_w = 2048;
    if (need_h > 256) need_h = 256;

    if (!ensure_tt_surface(need_w, need_h)) return 0;

    HFONT f = create_ui_font(font_name, pt_size, bold);
    if (!f) return 0;
    HGDIOBJ old = SelectObject(g_tt_dc, f);
    SIZE sz = {0, 0};
    GetTextExtentPoint32W(g_tt_dc, wbuf, wlen, &sz);
    if (sz.cx <= 0 || sz.cy <= 0) {
        SelectObject(g_tt_dc, old);
        DeleteObject(f);
        return 0;
    }
    cm_u32 bw = (cm_u32)sz.cx + 4;
    cm_u32 bh = (cm_u32)sz.cy + 4;
    if (bw > g_tt_w) bw = g_tt_w;
    if (bh > g_tt_h) bh = g_tt_h;

    for (cm_u32 r = 0; r < bh; ++r) {
        memset(&g_tt_bits[(cm_usize)r * g_tt_w], 0, bw * sizeof(cm_u32));
    }
    SetBkMode(g_tt_dc, TRANSPARENT);
    SetTextColor(g_tt_dc, RGB(255, 255, 255));
    TextOutW(g_tt_dc, 0, 0, wbuf, wlen);
    GdiFlush();

    SelectObject(g_tt_dc, old);
    DeleteObject(f);

    cm_u32 sr = (argb >> 16) & 0xFFu;
    cm_u32 sg = (argb >> 8)  & 0xFFu;
    cm_u32 sb =  argb        & 0xFFu;
    cm_u32 sa = (argb >> 24) & 0xFFu;
    if (sa == 0) sa = 0xFFu;

    int drew_any = 0;
    for (cm_u32 row = 0; row < bh; ++row) {
        cm_i32 py = y + (cm_i32)row;
        if (py < 0 || (cm_u32)py >= ctx->height) continue;
        const cm_u32 *src = &g_tt_bits[(cm_usize)row * g_tt_w];
        cm_u32 *dst = &ctx->pixels[(cm_usize)py * ctx->stride_pixels];
        for (cm_u32 col = 0; col < bw; ++col) {
            cm_i32 px = x + (cm_i32)col;
            if (px < 0 || (cm_u32)px >= ctx->width) continue;
            cm_u32 lum = src[col] & 0xFFu;
            if (lum == 0) continue;
            drew_any = 1;
            cm_u32 a = (lum * sa) / 255u;
            if (a >= 254u) {
                dst[px] = 0xFF000000u | (sr << 16) | (sg << 8) | sb;
            } else {
                cm_u32 bg = dst[px], inv = 255u - a;
                cm_u32 rr = (sr * a + ((bg >> 16) & 0xFFu) * inv) / 255u;
                cm_u32 gg = (sg * a + ((bg >> 8)  & 0xFFu) * inv) / 255u;
                cm_u32 bb = (sb * a + ( bg        & 0xFFu) * inv) / 255u;
                dst[px] = 0xFF000000u | (rr << 16) | (gg << 8) | bb;
            }
        }
    }
    return drew_any;
}

/* CoreText C API */
typedef struct ct_font {
    char   name[64];
    double size;
} ct_font_t;

typedef struct ct_line {
    char   text[512];
    double size;
} ct_line_t;

void *cm_CTFontCreateWithName(void *cf_name, double size, const void *matrix) {
    (void)matrix;
    ct_font_t *f = (ct_font_t *)calloc(1, sizeof(ct_font_t));
    if (!f) return NULL;
    const char *nm = cf_name ? cm_CFStringGetCStringPtr(cf_name, 0) : NULL;
    snprintf(f->name, sizeof(f->name), "%s", (nm && nm[0]) ? nm : "Segoe UI");
    f->size = (size > 0.0) ? size : 13.0;
    return f;
}

double cm_CTFontGetSize(void *font) {
    ct_font_t *f = (ct_font_t *)font;
    return f ? f->size : 13.0;
}

void *cm_CTLineCreateWithAttributedString(void *str_or_attr) {
    ct_line_t *l = (ct_line_t *)calloc(1, sizeof(ct_line_t));
    if (!l) return NULL;
    const char *s = str_or_attr ? cm_objc_stringUTF8((cm_id)str_or_attr) : "";
    if ((!s || !s[0]) && str_or_attr) {
        const char *cs = cm_CFStringGetCStringPtr(str_or_attr, 0);
        if (cs) s = cs;
    }
    snprintf(l->text, sizeof(l->text), "%s", s ? s : "");
    l->size = 13.0;
    return l;
}

void cm_CTLineDraw(void *line, cg_context_t *ctx) {
    ct_line_t *l = (ct_line_t *)line;
    if (!l || !ctx) return;
    if (!cm_CGContextDrawTextTrueType(ctx, 8, 8, l->text, ctx->fill_argb, "Segoe UI", (int)l->size, 0)) {
        cm_CGContextDrawText(ctx, 8, 8, l->text, ctx->fill_argb);
    }
}

double cm_CTLineGetTypographicBounds(void *line, double *ascent, double *descent, double *leading) {
    ct_line_t *l = (ct_line_t *)line;
    if (ascent)  *ascent  = l ? l->size * 0.8 : 10.0;
    if (descent) *descent = l ? l->size * 0.2 : 3.0;
    if (leading) *leading = 2.0;
    return l ? (double)cm_CGContextMeasureTextTrueType(l->text, (int)l->size, 0) : 0.0;
}

/* ==================== 2. Clean-Room Pure-C PNG (RFC 1950/1951 DEFLATE) & BMP Decoder (ImageIO) ==================== */

typedef struct bit_reader {
    const cm_u8 *buf;
    cm_usize     size;
    cm_usize     pos;
    cm_u32       bitbuf;
    cm_u32       bitcnt;
} bit_reader_t;

static cm_u32 br_read(bit_reader_t *br, cm_u32 n) {
    while (br->bitcnt < n) {
        if (br->pos >= br->size) return 0;
        br->bitbuf |= ((cm_u32)br->buf[br->pos++]) << br->bitcnt;
        br->bitcnt += 8;
    }
    cm_u32 v = br->bitbuf & ((1u << n) - 1u);
    br->bitbuf >>= n;
    br->bitcnt -= n;
    return v;
}

static void br_align(bit_reader_t *br) {
    cm_u32 drop = br->bitcnt & 7u;
    br->bitbuf >>= drop;
    br->bitcnt -= drop;
}

typedef struct huff_tbl {
    cm_u16 counts[16];
    cm_u16 symbols[288];
    cm_u32 max_sym;
} huff_tbl_t;

static int huff_build(huff_tbl_t *t, const cm_u8 *lens, cm_u32 num) {
    memset(t, 0, sizeof(*t));
    cm_u16 offs[16];
    for (cm_u32 i = 0; i < num; ++i) {
        if (lens[i] >= 16) return 0;
        if (lens[i] > 0) t->counts[lens[i]]++;
    }
    cm_u16 sum = 0;
    for (cm_u32 b = 1; b < 16; ++b) { offs[b] = sum; sum = (cm_u16)(sum + t->counts[b]); }
    for (cm_u32 i = 0; i < num; ++i) {
        if (lens[i] > 0) t->symbols[offs[lens[i]]++] = (cm_u16)i;
    }
    t->max_sym = num;
    return 1;
}

static int huff_decode(bit_reader_t *br, const huff_tbl_t *t) {
    cm_i32 code = 0, first = 0, index = 0;
    for (int len = 1; len < 16; ++len) {
        code |= (cm_i32)br_read(br, 1);
        cm_i32 cnt = t->counts[len];
        if (code - cnt < first) {
            return (int)t->symbols[index + (code - first)];
        }
        index += cnt;
        first = (first + cnt) << 1;
        code <<= 1;
    }
    return -1;
}

static int inflate_zlib(const cm_u8 *src, cm_usize src_len, cm_u8 **out_buf, cm_usize *out_len) {
    if (!src || src_len < 6) return 0;
    if ((src[0] & 0x0Fu) != 8u) return 0; /* DEFLATE method */
    cm_usize hdr = 2u + ((src[1] & 0x20u) ? 4u : 0u);
    if (hdr >= src_len) return 0;

    bit_reader_t br;
    memset(&br, 0, sizeof(br));
    br.buf = src + hdr;
    br.size = src_len - hdr;

    cm_usize cap = 65536, len = 0;
    cm_u8 *out = (cm_u8 *)malloc(cap);
    if (!out) return 0;

    static const cm_u16 len_base[29]  = {3,4,5,6,7,8,9,10,11,13,15,17,19,23,27,31,35,43,51,59,67,83,99,115,131,163,195,227,258};
    static const cm_u8  len_ext[29]   = {0,0,0,0,0,0,0,0,1,1,1,1,2,2,2,2,3,3,3,3,4,4,4,4,5,5,5,5,0};
    static const cm_u16 dist_base[30] = {1,2,3,4,5,7,9,13,17,25,33,49,65,97,129,193,257,385,513,769,1025,1537,2049,3073,4097,6145,8193,12289,16385,24577};
    static const cm_u8  dist_ext[30]  = {0,0,0,0,1,1,2,2,3,3,4,4,5,5,6,6,7,7,8,8,9,9,10,10,11,11,12,12,13,13};
    static const cm_u8  cl_order[19]  = {16,17,18,0,8,7,9,6,10,5,11,4,12,3,13,2,14,1,15};

    int bfinal = 0;
    while (!bfinal) {
        bfinal = (int)br_read(&br, 1);
        cm_u32 btype = br_read(&br, 2);
        if (btype == 0) {
            br_align(&br);
            cm_u32 blen = br_read(&br, 16);
            (void)br_read(&br, 16); /* nlen */
            if (len + blen > cap) {
                while (len + blen > cap) cap *= 2;
                cm_u8 *n = (cm_u8 *)realloc(out, cap);
                if (!n) { free(out); return 0; }
                out = n;
            }
            for (cm_u32 i = 0; i < blen; ++i) out[len++] = (cm_u8)br_read(&br, 8);
        } else if (btype == 1 || btype == 2) {
            huff_tbl_t lit_t, dist_t;
            if (btype == 1) {
                cm_u8 ll[288], dl[32];
                for (int i = 0; i <= 143; ++i) ll[i] = 8;
                for (int i = 144; i <= 255; ++i) ll[i] = 9;
                for (int i = 256; i <= 279; ++i) ll[i] = 7;
                for (int i = 280; i <= 287; ++i) ll[i] = 8;
                for (int i = 0; i < 32; ++i) dl[i] = 5;
                huff_build(&lit_t, ll, 288);
                huff_build(&dist_t, dl, 32);
            } else {
                cm_u32 hlit  = br_read(&br, 5) + 257;
                cm_u32 hdist = br_read(&br, 5) + 1;
                cm_u32 hclen = br_read(&br, 4) + 4;
                if (hlit > 286 || hdist > 30) { free(out); return 0; }
                cm_u8 cl[19]; memset(cl, 0, sizeof(cl));
                for (cm_u32 i = 0; i < hclen; ++i) cl[cl_order[i]] = (cm_u8)br_read(&br, 3);
                huff_tbl_t cl_t;
                huff_build(&cl_t, cl, 19);
                cm_u8 lens[320]; memset(lens, 0, sizeof(lens));
                cm_u32 total = hlit + hdist, idx = 0;
                while (idx < total) {
                    int sym = huff_decode(&br, &cl_t);
                    if (sym < 0) { free(out); return 0; }
                    if (sym < 16) { lens[idx++] = (cm_u8)sym; }
                    else if (sym == 16) {
                        cm_u32 rep = br_read(&br, 2) + 3;
                        cm_u8 prev = idx ? lens[idx - 1] : 0;
                        while (rep-- && idx < total) lens[idx++] = prev;
                    } else if (sym == 17) {
                        cm_u32 rep = br_read(&br, 3) + 3;
                        while (rep-- && idx < total) lens[idx++] = 0;
                    } else if (sym == 18) {
                        cm_u32 rep = br_read(&br, 7) + 11;
                        while (rep-- && idx < total) lens[idx++] = 0;
                    }
                }
                huff_build(&lit_t, lens, hlit);
                huff_build(&dist_t, lens + hlit, hdist);
            }
            for (;;) {
                int sym = huff_decode(&br, &lit_t);
                if (sym < 0) { free(out); return 0; }
                if (sym < 256) {
                    if (len >= cap) {
                        cap *= 2;
                        cm_u8 *n = (cm_u8 *)realloc(out, cap);
                        if (!n) { free(out); return 0; }
                        out = n;
                    }
                    out[len++] = (cm_u8)sym;
                } else if (sym == 256) {
                    break;
                } else {
                    int li = sym - 257;
                    if (li < 0 || li >= 29) { free(out); return 0; }
                    cm_u32 mlen = len_base[li] + br_read(&br, len_ext[li]);
                    int di = huff_decode(&br, &dist_t);
                    if (di < 0 || di >= 30) { free(out); return 0; }
                    cm_u32 dist = dist_base[di] + br_read(&br, dist_ext[di]);
                    if (dist == 0 || dist > len) { free(out); return 0; }
                    if (len + mlen > cap) {
                        while (len + mlen > cap) cap *= 2;
                        cm_u8 *n = (cm_u8 *)realloc(out, cap);
                        if (!n) { free(out); return 0; }
                        out = n;
                    }
                    for (cm_u32 k = 0; k < mlen; ++k) {
                        out[len] = out[len - dist];
                        len++;
                    }
                }
            }
        } else {
            free(out);
            return 0;
        }
    }
    *out_buf = out;
    *out_len = len;
    return 1;
}

static cm_u32 rd_be32(const cm_u8 *p) {
    return ((cm_u32)p[0] << 24) | ((cm_u32)p[1] << 16) | ((cm_u32)p[2] << 8) | p[3];
}

static cm_u8 paeth_pred(cm_u8 a, cm_u8 b, cm_u8 c) {
    int p = (int)a + (int)b - (int)c;
    int pa = p > (int)a ? p - (int)a : (int)a - p;
    int pb = p > (int)b ? p - (int)b : (int)b - p;
    int pc = p > (int)c ? p - (int)c : (int)c - p;
    if (pa <= pb && pa <= pc) return a;
    if (pb <= pc) return b;
    return c;
}

cg_context_t *cm_decode_image_bytes(const cm_u8 *data, cm_usize size) {
    if (!data || size < 24) return NULL;

    /* 1. PNG Decoder */
    static const cm_u8 png_sig[8] = { 137, 80, 78, 71, 13, 10, 26, 10 };
    if (memcmp(data, png_sig, 8) == 0) {
        cm_u32 w = 0, h = 0;
        cm_u8 bit_depth = 0, color_type = 0;
        cm_u8 plte[768]; cm_u32 plte_cnt = 0;
        cm_u8 *idat = NULL; cm_usize idat_len = 0, idat_cap = 0;

        cm_usize pos = 8;
        while (pos + 12 <= size) {
            cm_u32 clen = rd_be32(data + pos);
            const char *ctype = (const char *)(data + pos + 4);
            if (pos + 12 + clen > size) break;
            const cm_u8 *cdata = data + pos + 8;
            if (memcmp(ctype, "IHDR", 4) == 0 && clen >= 13) {
                w = rd_be32(cdata);
                h = rd_be32(cdata + 4);
                bit_depth = cdata[8];
                color_type = cdata[9];
            } else if (memcmp(ctype, "PLTE", 4) == 0 && clen <= 768) {
                memcpy(plte, cdata, clen);
                plte_cnt = clen / 3;
            } else if (memcmp(ctype, "IDAT", 4) == 0 && clen > 0) {
                if (idat_len + clen > idat_cap) {
                    cm_usize nc = idat_cap ? idat_cap * 2 : 16384;
                    while (nc < idat_len + clen) nc *= 2;
                    cm_u8 *ni = (cm_u8 *)realloc(idat, nc);
                    if (!ni) { free(idat); return NULL; }
                    idat = ni; idat_cap = nc;
                }
                memcpy(idat + idat_len, cdata, clen);
                idat_len += clen;
            } else if (memcmp(ctype, "IEND", 4) == 0) {
                break;
            }
            pos += 12 + clen;
        }
        if (w == 0 || h == 0 || w > 4096 || h > 4096 || bit_depth != 8 || !idat) {
            free(idat);
            return NULL;
        }
        cm_u32 bpp = (color_type == 6) ? 4 : (color_type == 2) ? 3 :
                     (color_type == 4) ? 2 : (color_type == 0 || color_type == 3) ? 1 : 0;
        if (bpp == 0) { free(idat); return NULL; }

        cm_u8 *raw = NULL; cm_usize raw_len = 0;
        int ok = inflate_zlib(idat, idat_len, &raw, &raw_len);
        free(idat);
        cm_usize stride = (cm_usize)w * bpp;
        if (!ok || raw_len < (cm_usize)h * (stride + 1)) { free(raw); return NULL; }

        cg_context_t *ctx = cm_CGBitmapContextCreate(NULL, w, h, 8, w * 4u, NULL, 0);
        if (!ctx) { free(raw); return NULL; }

        cm_u8 *prev = (cm_u8 *)calloc(1, stride);
        cm_u8 *cur  = (cm_u8 *)calloc(1, stride);
        for (cm_u32 y = 0; y < h; ++y) {
            const cm_u8 *row = raw + (cm_usize)y * (stride + 1);
            cm_u8 ftype = row[0];
            for (cm_usize i = 0; i < stride; ++i) {
                cm_u8 x = row[1 + i];
                cm_u8 a = (i >= bpp) ? cur[i - bpp] : 0;
                cm_u8 b = prev[i];
                cm_u8 c = (i >= bpp) ? prev[i - bpp] : 0;
                if (ftype == 0)      cur[i] = x;
                else if (ftype == 1) cur[i] = (cm_u8)(x + a);
                else if (ftype == 2) cur[i] = (cm_u8)(x + b);
                else if (ftype == 3) cur[i] = (cm_u8)(x + (((cm_u32)a + (cm_u32)b) >> 1));
                else if (ftype == 4) cur[i] = (cm_u8)(x + paeth_pred(a, b, c));
                else                 cur[i] = x;
            }
            cm_u32 *dst = &ctx->pixels[(cm_usize)y * ctx->stride_pixels];
            for (cm_u32 x = 0; x < w; ++x) {
                cm_u8 r = 0, g = 0, b = 0, a = 255;
                if (color_type == 6)      { r = cur[x*4]; g = cur[x*4+1]; b = cur[x*4+2]; a = cur[x*4+3]; }
                else if (color_type == 2) { r = cur[x*3]; g = cur[x*3+1]; b = cur[x*3+2]; }
                else if (color_type == 4) { r = g = b = cur[x*2]; a = cur[x*2+1]; }
                else if (color_type == 0) { r = g = b = cur[x]; }
                else if (color_type == 3 && cur[x] < plte_cnt) {
                    r = plte[cur[x]*3]; g = plte[cur[x]*3+1]; b = plte[cur[x]*3+2];
                }
                dst[x] = ((cm_u32)a << 24) | ((cm_u32)r << 16) | ((cm_u32)g << 8) | b;
            }
            memcpy(prev, cur, stride);
        }
        free(prev); free(cur); free(raw);
        return ctx;
    }

    /* 2. Uncompressed 24/32-bit BMP Decoder */
    if (size >= 54 && data[0] == 'B' && data[1] == 'M') {
        cm_u32 pix_off = *(const cm_u32 *)(data + 10);
        cm_i32 w = *(const cm_i32 *)(data + 18);
        cm_i32 h = *(const cm_i32 *)(data + 22);
        cm_u16 bpp = *(const cm_u16 *)(data + 28);
        int top_down = (h < 0);
        if (h < 0) h = -h;
        if (w <= 0 || h <= 0 || w > 4096 || h > 4096 || (bpp != 24 && bpp != 32)) return NULL;
        cm_usize row_stride = (((cm_usize)w * (bpp / 8u)) + 3u) & ~(cm_usize)3u;
        if ((cm_usize)pix_off + row_stride * (cm_usize)h > size) return NULL;
        cg_context_t *ctx = cm_CGBitmapContextCreate(NULL, (cm_u32)w, (cm_u32)h, 8, (cm_u32)w * 4u, NULL, 0);
        if (!ctx) return NULL;
        for (cm_i32 y = 0; y < h; ++y) {
            cm_i32 sy = top_down ? y : (h - 1 - y);
            const cm_u8 *row = data + pix_off + (cm_usize)sy * row_stride;
            cm_u32 *dst = &ctx->pixels[(cm_usize)y * ctx->stride_pixels];
            for (cm_i32 x = 0; x < w; ++x) {
                cm_u8 b = row[x * (bpp / 8) + 0];
                cm_u8 g = row[x * (bpp / 8) + 1];
                cm_u8 r = row[x * (bpp / 8) + 2];
                cm_u8 a = (bpp == 32) ? row[x * 4 + 3] : 255;
                dst[x] = ((cm_u32)a << 24) | ((cm_u32)r << 16) | ((cm_u32)g << 8) | b;
            }
        }
        return ctx;
    }

    return NULL;
}

/* ImageIO C API */
typedef struct cm_image_source {
    cg_context_t *decoded;
} cm_image_source_t;

void *cm_CGImageSourceCreateWithData(void *data_obj, void *opts) {
    (void)opts;
    if (!data_obj) return NULL;
    const cm_u8 *bytes = (const cm_u8 *)cm_objc_msgSend((cm_id)data_obj, cm_sel_registerName("bytes"), 0, 0, 0, 0);
    cm_usize len = (cm_usize)cm_objc_msgSend((cm_id)data_obj, cm_sel_registerName("length"), 0, 0, 0, 0);
    if (!bytes || len == 0) {
        bytes = cm_CFDataGetBytePtr(data_obj);
        len = (cm_usize)cm_CFDataGetLength(data_obj);
    }
    cg_context_t *ctx = cm_decode_image_bytes(bytes, len);
    if (!ctx) return NULL;
    cm_image_source_t *src = (cm_image_source_t *)calloc(1, sizeof(cm_image_source_t));
    if (!src) { cm_CGContextRelease(ctx); return NULL; }
    src->decoded = ctx;
    return src;
}

void *cm_CGImageSourceCreateWithURL(void *url_or_str, void *opts) {
    (void)opts;
    const char *path = url_or_str ? cm_objc_stringUTF8((cm_id)url_or_str) : "";
    if (!path || !path[0]) return NULL;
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
    cg_context_t *ctx = cm_decode_image_bytes(buf, got);
    free(buf);
    if (!ctx) return NULL;
    cm_image_source_t *src = (cm_image_source_t *)calloc(1, sizeof(cm_image_source_t));
    if (!src) { cm_CGContextRelease(ctx); return NULL; }
    src->decoded = ctx;
    return src;
}

cm_usize cm_CGImageSourceGetCount(void *src) {
    cm_image_source_t *s = (cm_image_source_t *)src;
    return (s && s->decoded) ? 1u : 0u;
}

void *cm_CGImageSourceCreateImageAtIndex(void *src, cm_usize idx, void *opts) {
    (void)idx; (void)opts;
    cm_image_source_t *s = (cm_image_source_t *)src;
    if (!s || !s->decoded) return NULL;
    return cm_CGBitmapContextCreateImage(s->decoded);
}

/* ==================== 3. Shared Shaded Triangle Rasterizer (Metal & OpenGL) ==================== */

typedef struct gpu_vertex {
    float x, y, z;
    float r, g, b, a;
} gpu_vertex_t;

static float edge_fn(float ax, float ay, float bx, float by, float cx, float cy) {
    return (cx - ax) * (by - ay) - (cy - ay) * (bx - ax);
}

static void raster_triangle(cg_context_t *fb, const gpu_vertex_t *v0,
                            const gpu_vertex_t *v1, const gpu_vertex_t *v2) {
    if (!fb || !fb->pixels || fb->width == 0 || fb->height == 0) return;
    /* NDC [-1, 1] -> pixel coords */
    float hw = (float)fb->width * 0.5f, hh = (float)fb->height * 0.5f;
    float x0 = (v0->x + 1.0f) * hw, y0 = (1.0f - v0->y) * hh;
    float x1 = (v1->x + 1.0f) * hw, y1 = (1.0f - v1->y) * hh;
    float x2 = (v2->x + 1.0f) * hw, y2 = (1.0f - v2->y) * hh;

    float area = edge_fn(x0, y0, x1, y1, x2, y2);
    if (fabsf(area) < 0.0001f) return;

    float minxf = x0 < x1 ? (x0 < x2 ? x0 : x2) : (x1 < x2 ? x1 : x2);
    float maxxf = x0 > x1 ? (x0 > x2 ? x0 : x2) : (x1 > x2 ? x1 : x2);
    float minyf = y0 < y1 ? (y0 < y2 ? y0 : y2) : (y1 < y2 ? y1 : y2);
    float maxyf = y0 > y1 ? (y0 > y2 ? y0 : y2) : (y1 > y2 ? y1 : y2);

    cm_i32 minx = (cm_i32)floorf(minxf); if (minx < 0) minx = 0;
    cm_i32 maxx = (cm_i32)ceilf(maxxf);  if (maxx >= (cm_i32)fb->width)  maxx = (cm_i32)fb->width - 1;
    cm_i32 miny = (cm_i32)floorf(minyf); if (miny < 0) miny = 0;
    cm_i32 maxy = (cm_i32)ceilf(maxyf);  if (maxy >= (cm_i32)fb->height) maxy = (cm_i32)fb->height - 1;

    float inv_area = 1.0f / area;
    int flip = (area < 0.0f);

    for (cm_i32 y = miny; y <= maxy; ++y) {
        float py = (float)y + 0.5f;
        cm_u32 *row = &fb->pixels[(cm_usize)y * fb->stride_pixels];
        for (cm_i32 x = minx; x <= maxx; ++x) {
            float px = (float)x + 0.5f;
            float w0 = edge_fn(x1, y1, x2, y2, px, py);
            float w1 = edge_fn(x2, y2, x0, y0, px, py);
            float w2 = edge_fn(x0, y0, x1, y1, px, py);
            if ((!flip && w0 >= 0 && w1 >= 0 && w2 >= 0) ||
                ( flip && w0 <= 0 && w1 <= 0 && w2 <= 0)) {
                w0 *= inv_area; w1 *= inv_area; w2 *= inv_area;
                float r = w0 * v0->r + w1 * v1->r + w2 * v2->r;
                float g = w0 * v0->g + w1 * v1->g + w2 * v2->g;
                float b = w0 * v0->b + w1 * v1->b + w2 * v2->b;
                cm_u32 cr = (cm_u32)(r < 0 ? 0 : (r > 1 ? 255 : r * 255.0f));
                cm_u32 cg = (cm_u32)(g < 0 ? 0 : (g > 1 ? 255 : g * 255.0f));
                cm_u32 cb = (cm_u32)(b < 0 ? 0 : (b > 1 ? 255 : b * 255.0f));
                row[x] = 0xFF000000u | (cr << 16) | (cg << 8) | cb;
            }
        }
    }
}

/* ==================== 4. Metal.framework + MTKView + DXGI Adapter Query ==================== */

static char g_gpu_name[128] = "CoMac Virtual Metal GPU (Software Rasterizer)";
static cm_id g_default_mtl_device = NULL;

static void detect_host_gpu_name(void) {
    /* Query real Windows DXGI adapter dynamically without adding dxgi.dll to PE imports */
    HMODULE hdxgi = LoadLibraryA("dxgi.dll");
    if (!hdxgi) return;
    typedef HRESULT (WINAPI *pfn_CreateDXGIFactory1)(const GUID *, void **);
    pfn_CreateDXGIFactory1 pCreate = (pfn_CreateDXGIFactory1)(void *)GetProcAddress(hdxgi, "CreateDXGIFactory1");
    if (!pCreate) { FreeLibrary(hdxgi); return; }

    /* IID_IDXGIFactory1 = {770aae78-f26f-4dba-a829-253c83d1b387} */
    static const GUID iid_f1 = { 0x770aae78u, 0xf26fu, 0x4dbau, { 0xa8, 0x29, 0x25, 0x3c, 0x83, 0xd1, 0xb3, 0x87 } };
    void **factory = NULL;
    if (SUCCEEDED(pCreate(&iid_f1, (void **)&factory)) && factory) {
        typedef HRESULT (WINAPI *pfn_EnumAdapters1)(void *, UINT, void **);
        typedef ULONG   (WINAPI *pfn_Release)(void *);
        void **vt = (void **)(*factory);
        pfn_EnumAdapters1 enum1 = (pfn_EnumAdapters1)vt[12];
        void **adapter = NULL;
        if (enum1 && SUCCEEDED(enum1(factory, 0, (void **)&adapter)) && adapter) {
            typedef HRESULT (WINAPI *pfn_GetDesc1)(void *, void *);
            void **avt = (void **)(*adapter);
            pfn_GetDesc1 getDesc1 = (pfn_GetDesc1)avt[10];
            struct { WCHAR Description[128]; UINT pad[24]; } desc;
            memset(&desc, 0, sizeof(desc));
            if (getDesc1 && SUCCEEDED(getDesc1(adapter, &desc)) && desc.Description[0]) {
                char utf8[128] = {0};
                WideCharToMultiByte(CP_UTF8, 0, desc.Description, -1, utf8, sizeof(utf8) - 1, NULL, NULL);
                if (utf8[0]) snprintf(g_gpu_name, sizeof(g_gpu_name), "%s (CoMac Metal)", utf8);
            }
            ((pfn_Release)avt[2])(adapter);
        }
        ((pfn_Release)vt[2])(factory);
    }
    FreeLibrary(hdxgi);
}

static cm_id make_nsstr(const char *s) {
    return cm_objc_msgSend(cm_objc_getClass("NSString"),
                           cm_sel_registerName("stringWithUTF8String:"),
                           (cm_usize)(s ? s : ""), 0, 0, 0);
}

typedef struct mtl_buf_data {
    void    *bytes;
    cm_usize length;
} mtl_buf_data_t;

typedef struct mtl_tex_data {
    cg_context_t *ctx;
    cm_u32        width;
    cm_u32        height;
    cm_u32        pixel_format;
} mtl_tex_data_t;

typedef struct mtl_rpd_data {
    cm_u32 clear_argb;
    cm_id  target_tex;
} mtl_rpd_data_t;

typedef struct mtl_lib_data {
    char *msl_src;
    char *hlsl_src;
} mtl_lib_data_t;

typedef struct mtl_fn_data {
    char  name[64];
    cm_id library;
} mtl_fn_data_t;

typedef struct mtl_pso_desc_data {
    cm_id vertex_fn;
    cm_id fragment_fn;
} mtl_pso_desc_data_t;

typedef struct mtl_pso_data {
    cm_id vertex_fn;
    cm_id fragment_fn;
    int   uses_d3d11;
    int   custom_compiled;
    void *d3d11_pso;
    char  label[64];
} mtl_pso_data_t;

typedef struct mtl_enc_data {
    cg_context_t *fb;
    cm_u32        clear_argb;
    cm_id         vbuf;
    cm_usize      vbuf_off;
    cm_id         pso;
    cm_id         frag_tex;
    float         uniform_tint[4];
    float         uniform_params[4];
    int           has_tint;
    int           has_params;
    int           did_draw;
} mtl_enc_data_t;

typedef struct mtl_cpso_data {
    cm_id fn;
    int   custom_compiled;
    int   uses_d3d11;
    void *d3d11_cpso;
    char  label[64];
} mtl_cpso_data_t;

typedef struct mtl_cenc_data {
    cm_id    cpso;
    cm_id    bufs[4];
    cm_usize offs[4];
    float    params[4];
    int      has_params;
    int      did_gpu_dispatch;
} mtl_cenc_data_t;

typedef struct gpu_view_rec {
    cm_id         view;
    int           is_metal;
    cm_id         device;
    cm_id         delegate;
    cm_id         drawable_tex;
    cm_u32        clear_argb;
    cg_context_t *fb;
    /* OpenGL state */
    float         gl_angle;
    float         gl_tx, gl_ty, gl_sx, gl_sy;
    float         gl_cr, gl_cg, gl_cb, gl_ca;
    int           gl_prim;
    gpu_vertex_t  gl_verts[64];
    cm_u32        gl_vcount;
} gpu_view_rec_t;

static gpu_view_rec_t g_gpu_views[16];
static cm_u32         g_gpu_view_count = 0;
static gpu_view_rec_t *g_cur_gl = NULL;

static gpu_view_rec_t *gpu_view_get(cm_id v, int create, int is_metal) {
    if (!v) return NULL;
    for (cm_u32 i = 0; i < g_gpu_view_count; ++i) {
        if (g_gpu_views[i].view == v) return &g_gpu_views[i];
    }
    if (!create || g_gpu_view_count >= 16) return NULL;
    gpu_view_rec_t *r = &g_gpu_views[g_gpu_view_count++];
    memset(r, 0, sizeof(*r));
    r->view = v;
    r->is_metal = is_metal;
    r->clear_argb = 0xFF0E121Cu;
    r->gl_sx = r->gl_sy = 1.0f;
    r->gl_cr = r->gl_cg = r->gl_cb = r->gl_ca = 1.0f;
    return r;
}

static void gpu_ensure_fb(gpu_view_rec_t *r, cm_u32 w, cm_u32 h) {
    if (!r || w == 0 || h == 0) return;
    if (r->fb && r->fb->width == w && r->fb->height == h) return;
    if (r->fb) cm_CGContextRelease(r->fb);
    r->fb = cm_CGBitmapContextCreate(NULL, w, h, 8, w * 4u, NULL, 0);
    if (r->fb) cm_CGContextClear(r->fb, r->clear_argb);
    if (r->is_metal) {
        if (!r->drawable_tex) r->drawable_tex = cm_objc_allocInstance("MTLTexture", sizeof(mtl_tex_data_t));
        mtl_tex_data_t *td = (mtl_tex_data_t *)cm_objc_instancePayload(r->drawable_tex);
        if (td) { td->ctx = r->fb; td->width = w; td->height = h; td->pixel_format = 80; }
    }
}

/* Metal C entry points */
cm_id cm_MTLCreateSystemDefaultDevice(void) {
    if (!g_default_mtl_device) {
        detect_host_gpu_name();
        cm_d3d11_init();
        g_default_mtl_device = cm_objc_allocInstance("MTLDevice", 32);
    }
    return g_default_mtl_device;
}

cm_id cm_MTLCopyAllDevices(void) {
    cm_id dev = cm_MTLCreateSystemDefaultDevice();
    return cm_objc_msgSend(cm_objc_getClass("NSArray"), cm_sel_registerName("arrayWithObject:"),
                           (cm_usize)dev, 0, 0, 0);
}

/* MTLDevice IMPs */
static cm_id imp_mtldev_name(cm_id s, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)s; (void)c; (void)a0; (void)a1; (void)a2; (void)a3;
    return make_nsstr(g_gpu_name);
}
static cm_id imp_mtldev_backendName(cm_id s, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)s; (void)c; (void)a0; (void)a1; (void)a2; (void)a3;
    return make_nsstr(cm_d3d11_backend_name());
}
static cm_id imp_mtldev_newQueue(cm_id s, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)s; (void)c; (void)a0; (void)a1; (void)a2; (void)a3;
    return cm_objc_allocInstance("MTLCommandQueue", 16);
}
static cm_id imp_mtldev_newLibSrc(cm_id s, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)s; (void)c; (void)a1; (void)a2; (void)a3;
    const char *msl = (const char *)cm_objc_msgSend((cm_id)a0, cm_sel_registerName("UTF8String"), 0, 0, 0, 0);
    if (!msl) msl = "";
    cm_id lib = cm_objc_allocInstance("MTLLibrary", sizeof(mtl_lib_data_t));
    mtl_lib_data_t *ld = (mtl_lib_data_t *)cm_objc_instancePayload(lib);
    if (ld) {
        cm_usize mlen = strlen(msl);
        ld->msl_src = (char *)malloc(mlen + 1);
        if (ld->msl_src) memcpy(ld->msl_src, msl, mlen + 1);
        cm_usize hcap = mlen * 2u + 512u;
        ld->hlsl_src = (char *)malloc(hcap);
        if (ld->hlsl_src) cm_msl_to_hlsl(msl, ld->hlsl_src, hcap);
    }
    return lib;
}
static cm_id imp_mtldev_newDefLib(cm_id s, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)a0; (void)a1; (void)a2; (void)a3;
    cm_id src = make_nsstr("vertex float4 vertex_main() { return float4(0); }\nfragment float4 fragment_main() { return float4(1); }\n");
    return imp_mtldev_newLibSrc(s, c, (cm_usize)src, 0, 0, 0);
}
static cm_id imp_mtldev_newPSO(cm_id s, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)s; (void)c; (void)a1; (void)a2; (void)a3;
    mtl_pso_desc_data_t *desc = (mtl_pso_desc_data_t *)cm_objc_instancePayload((cm_id)a0);
    cm_id pso = cm_objc_allocInstance("MTLRenderPipelineState", sizeof(mtl_pso_data_t));
    mtl_pso_data_t *pd = (mtl_pso_data_t *)cm_objc_instancePayload(pso);
    if (pd) {
        if (desc) { pd->vertex_fn = desc->vertex_fn; pd->fragment_fn = desc->fragment_fn; }
        pd->uses_d3d11 = cm_d3d11_is_available();
        if (pd->uses_d3d11 && pd->fragment_fn) {
            mtl_fn_data_t *ffd = (mtl_fn_data_t *)cm_objc_instancePayload(pd->fragment_fn);
            mtl_fn_data_t *vfd = pd->vertex_fn ? (mtl_fn_data_t *)cm_objc_instancePayload(pd->vertex_fn) : NULL;
            mtl_lib_data_t *ld = (ffd && ffd->library) ? (mtl_lib_data_t *)cm_objc_instancePayload(ffd->library) : NULL;
            if (ld && ld->msl_src && ffd->name[0]) {
                pd->d3d11_pso = cm_d3d11_compile_msl_pipeline(ld->msl_src,
                                                              vfd ? vfd->name : NULL,
                                                              ffd->name,
                                                              &pd->custom_compiled);
            }
        }
        snprintf(pd->label, sizeof(pd->label), "%s%s",
                 cm_d3d11_backend_name(), pd->custom_compiled ? " [Custom MSL->DXBC]" : "");
    }
    return pso;
}
static cm_id imp_mtldev_newComputePSO(cm_id s, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)s; (void)c; (void)a1; (void)a2; (void)a3;
    cm_id cpso = cm_objc_allocInstance("MTLComputePipelineState", sizeof(mtl_cpso_data_t));
    mtl_cpso_data_t *pd = (mtl_cpso_data_t *)cm_objc_instancePayload(cpso);
    if (pd) {
        pd->fn = (cm_id)a0;
        pd->uses_d3d11 = cm_d3d11_compute_available();
        if (pd->uses_d3d11 && pd->fn) {
            mtl_fn_data_t *fd = (mtl_fn_data_t *)cm_objc_instancePayload(pd->fn);
            mtl_lib_data_t *ld = (fd && fd->library) ? (mtl_lib_data_t *)cm_objc_instancePayload(fd->library) : NULL;
            if (ld && ld->msl_src && fd->name[0]) {
                pd->d3d11_cpso = cm_d3d11_compile_compute_msl(ld->msl_src, fd->name, &pd->custom_compiled);
            }
        }
        snprintf(pd->label, sizeof(pd->label), "%s%s",
                 cm_d3d11_backend_name(), pd->custom_compiled ? " [Custom CS5.0]" : "");
    }
    return cpso;
}
static cm_id imp_mtllib_newFn(cm_id s, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)c; (void)a1; (void)a2; (void)a3;
    const char *nm = (const char *)cm_objc_msgSend((cm_id)a0, cm_sel_registerName("UTF8String"), 0, 0, 0, 0);
    cm_id fn = cm_objc_allocInstance("MTLFunction", sizeof(mtl_fn_data_t));
    mtl_fn_data_t *fd = (mtl_fn_data_t *)cm_objc_instancePayload(fn);
    if (fd) {
        snprintf(fd->name, sizeof(fd->name), "%s", nm ? nm : "main");
        fd->library = s;
    }
    return fn;
}
static cm_id imp_mtllib_hlsl(cm_id s, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)c; (void)a0; (void)a1; (void)a2; (void)a3;
    mtl_lib_data_t *ld = (mtl_lib_data_t *)cm_objc_instancePayload(s);
    return make_nsstr((ld && ld->hlsl_src) ? ld->hlsl_src : "");
}
static cm_id imp_mtlfn_name(cm_id s, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)c; (void)a0; (void)a1; (void)a2; (void)a3;
    mtl_fn_data_t *fd = (mtl_fn_data_t *)cm_objc_instancePayload(s);
    return make_nsstr(fd ? fd->name : "");
}
static cm_id imp_mtlpdesc_setVF(cm_id s, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)c; (void)a1; (void)a2; (void)a3;
    mtl_pso_desc_data_t *d = (mtl_pso_desc_data_t *)cm_objc_instancePayload(s);
    if (d) d->vertex_fn = (cm_id)a0;
    return NULL;
}
static cm_id imp_mtlpdesc_setFF(cm_id s, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)c; (void)a1; (void)a2; (void)a3;
    mtl_pso_desc_data_t *d = (mtl_pso_desc_data_t *)cm_objc_instancePayload(s);
    if (d) d->fragment_fn = (cm_id)a0;
    return NULL;
}
static cm_id imp_mtlpso_label(cm_id s, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)c; (void)a0; (void)a1; (void)a2; (void)a3;
    mtl_pso_data_t *d = (mtl_pso_data_t *)cm_objc_instancePayload(s);
    return make_nsstr(d ? d->label : "");
}
static cm_id imp_mtlpso_customCompiled(cm_id s, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)c; (void)a0; (void)a1; (void)a2; (void)a3;
    mtl_pso_data_t *d = (mtl_pso_data_t *)cm_objc_instancePayload(s);
    return (cm_id)(cm_usize)(d ? d->custom_compiled : 0);
}
static cm_id imp_mtlcpso_label(cm_id s, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)c; (void)a0; (void)a1; (void)a2; (void)a3;
    mtl_cpso_data_t *d = (mtl_cpso_data_t *)cm_objc_instancePayload(s);
    return make_nsstr(d ? d->label : "");
}
static cm_id imp_mtlcpso_customCompiled(cm_id s, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)c; (void)a0; (void)a1; (void)a2; (void)a3;
    mtl_cpso_data_t *d = (mtl_cpso_data_t *)cm_objc_instancePayload(s);
    return (cm_id)(cm_usize)(d ? d->custom_compiled : 0);
}
static cm_id imp_mtldev_newBufLen(cm_id s, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)s; (void)c; (void)a1; (void)a2; (void)a3;
    cm_id b = cm_objc_allocInstance("MTLBuffer", sizeof(mtl_buf_data_t));
    mtl_buf_data_t *d = (mtl_buf_data_t *)cm_objc_instancePayload(b);
    if (d && a0 > 0 && a0 <= 64u * 1024u * 1024u) {
        d->bytes = calloc(1, a0);
        d->length = a0;
    }
    return b;
}
static cm_id imp_mtldev_newBufBytes(cm_id s, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)s; (void)c; (void)a2; (void)a3;
    cm_id b = cm_objc_allocInstance("MTLBuffer", sizeof(mtl_buf_data_t));
    mtl_buf_data_t *d = (mtl_buf_data_t *)cm_objc_instancePayload(b);
    if (d && a1 > 0 && a1 <= 64u * 1024u * 1024u) {
        d->bytes = malloc(a1);
        if (d->bytes && a0) memcpy(d->bytes, (const void *)a0, a1);
        d->length = a1;
    }
    return b;
}
static cm_id imp_mtldev_newTex(cm_id s, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)s; (void)c; (void)a1; (void)a2; (void)a3;
    mtl_tex_data_t *desc = (mtl_tex_data_t *)cm_objc_instancePayload((cm_id)a0);
    cm_u32 w = (desc && desc->width)  ? desc->width  : 256;
    cm_u32 h = (desc && desc->height) ? desc->height : 256;
    cm_id t = cm_objc_allocInstance("MTLTexture", sizeof(mtl_tex_data_t));
    mtl_tex_data_t *td = (mtl_tex_data_t *)cm_objc_instancePayload(t);
    if (td) {
        td->width = w; td->height = h;
        td->pixel_format = desc ? desc->pixel_format : 80;
        td->ctx = cm_CGBitmapContextCreate(NULL, w, h, 8, w * 4u, NULL, 0);
    }
    return t;
}
static cm_id imp_mtlbuf_contents(cm_id s, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)c; (void)a0; (void)a1; (void)a2; (void)a3;
    mtl_buf_data_t *d = (mtl_buf_data_t *)cm_objc_instancePayload(s);
    return d ? (cm_id)d->bytes : NULL;
}
static cm_id imp_mtlbuf_length(cm_id s, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)c; (void)a0; (void)a1; (void)a2; (void)a3;
    mtl_buf_data_t *d = (mtl_buf_data_t *)cm_objc_instancePayload(s);
    return d ? (cm_id)d->length : (cm_id)0;
}
static cm_id imp_mtltexdesc_2d(cm_id s, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)s; (void)c; (void)a3;
    cm_id td = cm_objc_allocInstance("MTLTextureDescriptor", sizeof(mtl_tex_data_t));
    mtl_tex_data_t *d = (mtl_tex_data_t *)cm_objc_instancePayload(td);
    if (d) { d->pixel_format = (cm_u32)a0; d->width = (cm_u32)a1; d->height = (cm_u32)a2; }
    return td;
}
static cm_id imp_mtltex_w(cm_id s, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)c; (void)a0; (void)a1; (void)a2; (void)a3;
    mtl_tex_data_t *d = (mtl_tex_data_t *)cm_objc_instancePayload(s);
    return (cm_id)(cm_usize)(d ? d->width : 0);
}
static cm_id imp_mtltex_h(cm_id s, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)c; (void)a0; (void)a1; (void)a2; (void)a3;
    mtl_tex_data_t *d = (mtl_tex_data_t *)cm_objc_instancePayload(s);
    return (cm_id)(cm_usize)(d ? d->height : 0);
}
static cm_id imp_mtltex_upload(cm_id s, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)c; (void)a2; (void)a3;
    mtl_tex_data_t *d = (mtl_tex_data_t *)cm_objc_instancePayload(s);
    if (!d || !d->ctx || !d->ctx->pixels || !a0) return NULL;
    cm_usize src_bpr = a1 ? a1 : (cm_usize)d->width * 4u;
    const cm_u8 *src = (const cm_u8 *)a0;
    for (cm_u32 y = 0; y < d->height; ++y) {
        memcpy(&d->ctx->pixels[(cm_usize)y * d->ctx->stride_pixels],
               src + (cm_usize)y * src_bpr,
               (cm_usize)d->width * 4u);
    }
    return NULL;
}
static cm_id imp_mtltex_replaceRegion(cm_id s, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)c; (void)a3;
    /* In x86_64 SysV ABI, MTLRegion (48B) is passed on stack, so a0=mipmapLevel, a1=withBytes, a2=bytesPerRow */
    mtl_tex_data_t *d = (mtl_tex_data_t *)cm_objc_instancePayload(s);
    if (!d || !d->ctx || !d->ctx->pixels) return NULL;
    const cm_u8 *bytes = (const cm_u8 *)a1;
    cm_usize bpr = a2 ? a2 : (cm_usize)d->width * 4u;
    if (!bytes && a0 > 0x10000u) { bytes = (const cm_u8 *)a0; bpr = a1 ? a1 : (cm_usize)d->width * 4u; }
    if (!bytes) return NULL;
    for (cm_u32 y = 0; y < d->height; ++y) {
        memcpy(&d->ctx->pixels[(cm_usize)y * d->ctx->stride_pixels],
               bytes + (cm_usize)y * bpr,
               (cm_usize)d->width * 4u);
    }
    return NULL;
}
static cm_id imp_mtltex_getBytes(cm_id s, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)c; (void)a2; (void)a3;
    mtl_tex_data_t *d = (mtl_tex_data_t *)cm_objc_instancePayload(s);
    if (!d || !d->ctx || !d->ctx->pixels || !a0) return NULL;
    cm_u8 *dst = (cm_u8 *)a0;
    cm_usize dst_bpr = a1 ? a1 : (cm_usize)d->width * 4u;
    for (cm_u32 y = 0; y < d->height; ++y) {
        memcpy(dst + (cm_usize)y * dst_bpr,
               &d->ctx->pixels[(cm_usize)y * d->ctx->stride_pixels],
               (cm_usize)d->width * 4u);
    }
    return NULL;
}
static cm_id imp_mtltex_pixels(cm_id s, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)c; (void)a0; (void)a1; (void)a2; (void)a3;
    mtl_tex_data_t *d = (mtl_tex_data_t *)cm_objc_instancePayload(s);
    return (d && d->ctx) ? (cm_id)d->ctx->pixels : NULL;
}

/* MTLCommandQueue / MTLCommandBuffer / MTLRenderCommandEncoder / MTLComputeCommandEncoder */
static cm_id imp_mtlq_cmdBuf(cm_id s, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)s; (void)c; (void)a0; (void)a1; (void)a2; (void)a3;
    return cm_objc_allocInstance("MTLCommandBuffer", 32);
}
static cm_id imp_mtlcb_encoder(cm_id s, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)s; (void)c; (void)a1; (void)a2; (void)a3;
    cm_id enc = cm_objc_allocInstance("MTLRenderCommandEncoder", sizeof(mtl_enc_data_t));
    mtl_enc_data_t *ed = (mtl_enc_data_t *)cm_objc_instancePayload(enc);
    mtl_rpd_data_t *rpd = (mtl_rpd_data_t *)cm_objc_instancePayload((cm_id)a0);
    if (ed && rpd && rpd->target_tex) {
        mtl_tex_data_t *td = (mtl_tex_data_t *)cm_objc_instancePayload(rpd->target_tex);
        if (td && td->ctx) {
            ed->fb = td->ctx;
            ed->clear_argb = rpd->clear_argb;
            cm_CGContextClear(ed->fb, rpd->clear_argb);
        }
    }
    return enc;
}
static cm_id imp_mtlcb_computeEnc(cm_id s, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)s; (void)c; (void)a0; (void)a1; (void)a2; (void)a3;
    return cm_objc_allocInstance("MTLComputeCommandEncoder", sizeof(mtl_cenc_data_t));
}
static cm_id imp_mtlcb_addComp(cm_id s, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)s; (void)c; (void)a1; (void)a2; (void)a3;
    if (a0) cm_block_invoke_void((void *)a0);
    return NULL;
}
static cm_id imp_mtlcb_noop(cm_id s, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)s; (void)c; (void)a0; (void)a1; (void)a2; (void)a3;
    return NULL;
}
static cm_id imp_mtlenc_setPSO(cm_id s, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)c; (void)a1; (void)a2; (void)a3;
    mtl_enc_data_t *ed = (mtl_enc_data_t *)cm_objc_instancePayload(s);
    if (ed) ed->pso = (cm_id)a0;
    return NULL;
}
static cm_id imp_mtlenc_setVBuf(cm_id s, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)c; (void)a2; (void)a3;
    mtl_enc_data_t *ed = (mtl_enc_data_t *)cm_objc_instancePayload(s);
    if (ed) { ed->vbuf = (cm_id)a0; ed->vbuf_off = a1; }
    return NULL;
}
static cm_id imp_mtlenc_setVBytes(cm_id s, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)c; (void)a2; (void)a3;
    mtl_enc_data_t *ed = (mtl_enc_data_t *)cm_objc_instancePayload(s);
    if (ed && a0 && a1 >= sizeof(float)) {
        cm_usize n = a1 / sizeof(float);
        if (n > 4) n = 4;
        memcpy(ed->uniform_params, (const void *)a0, n * sizeof(float));
        ed->has_params = 1;
    }
    return NULL;
}
static cm_id imp_mtlenc_setFBytes(cm_id s, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)c; (void)a2; (void)a3;
    mtl_enc_data_t *ed = (mtl_enc_data_t *)cm_objc_instancePayload(s);
    if (ed && a0 && a1 >= sizeof(float)) {
        cm_usize n = a1 / sizeof(float);
        if (n > 4) n = 4;
        memcpy(ed->uniform_tint, (const void *)a0, n * sizeof(float));
        ed->has_tint = 1;
    }
    return NULL;
}
static cm_id imp_mtlenc_setFTex(cm_id s, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)c; (void)a1; (void)a2; (void)a3;
    mtl_enc_data_t *ed = (mtl_enc_data_t *)cm_objc_instancePayload(s);
    if (ed) ed->frag_tex = (cm_id)a0;
    return NULL;
}

/* MTLComputeCommandEncoder IMPs */
static cm_id imp_mtlcenc_setPSO(cm_id s, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)c; (void)a1; (void)a2; (void)a3;
    mtl_cenc_data_t *cd = (mtl_cenc_data_t *)cm_objc_instancePayload(s);
    if (cd) cd->cpso = (cm_id)a0;
    return NULL;
}
static cm_id imp_mtlcenc_setBuf(cm_id s, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)c; (void)a3;
    mtl_cenc_data_t *cd = (mtl_cenc_data_t *)cm_objc_instancePayload(s);
    if (cd && a2 < 4) { cd->bufs[a2] = (cm_id)a0; cd->offs[a2] = a1; }
    return NULL;
}
static cm_id imp_mtlcenc_setBytes(cm_id s, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)c; (void)a2; (void)a3;
    mtl_cenc_data_t *cd = (mtl_cenc_data_t *)cm_objc_instancePayload(s);
    if (cd && a0 && a1 >= sizeof(float)) {
        cm_usize n = a1 / sizeof(float);
        if (n > 4) n = 4;
        memcpy(cd->params, (const void *)a0, n * sizeof(float));
        cd->has_params = 1;
    }
    return NULL;
}
static cm_id imp_mtlcenc_dispatch(cm_id s, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)c; (void)a1; (void)a2; (void)a3;
    mtl_cenc_data_t *cd = (mtl_cenc_data_t *)cm_objc_instancePayload(s);
    if (!cd || !cd->bufs[0] || !cd->bufs[1]) return NULL;
    mtl_buf_data_t *b0 = (mtl_buf_data_t *)cm_objc_instancePayload(cd->bufs[0]);
    mtl_buf_data_t *b1 = (mtl_buf_data_t *)cm_objc_instancePayload(cd->bufs[1]);
    if (!b0 || !b0->bytes || !b1 || !b1->bytes) return NULL;

    cm_usize max_elems = (b0->length < b1->length ? b0->length : b1->length) / sizeof(cm_u32);
    cm_usize count = max_elems;
    const cm_usize *st = (const cm_usize *)cm_objc_get_stack_args();
    if (st && st[0] > 0 && st[0] <= max_elems) {
        cm_usize h = (st[1] > 0 && st[1] <= 65536) ? st[1] : 1;
        cm_usize d = (st[2] > 0 && st[2] <= 65536) ? st[2] : 1;
        cm_usize prod = st[0] * h * d;
        if (prod > 0 && prod <= max_elems) count = prod;
    } else if (a0 > 0 && a0 <= max_elems) {
        count = a0;
    }
    if (count == 0) return NULL;

    const cm_u32 *in_ptr  = (const cm_u32 *)((const cm_u8 *)b0->bytes + cd->offs[0]);
    cm_u32       *out_ptr = (cm_u32 *)((cm_u8 *)b1->bytes + cd->offs[1]);

    void *d3d_cpso = NULL;
    if (cd->cpso) {
        mtl_cpso_data_t *pd = (mtl_cpso_data_t *)cm_objc_instancePayload(cd->cpso);
        if (pd && pd->d3d11_cpso) d3d_cpso = pd->d3d11_cpso;
    }
    if (cm_d3d11_dispatch_compute_u32(d3d_cpso, in_ptr, out_ptr, count,
                                      cd->has_params ? cd->params : NULL)) {
        cd->did_gpu_dispatch = 1;
        return (cm_id)1;
    }

    /* Deterministic CPU compute fallback */
    float gain = (cd->has_params && cd->params[0] > 0.001f) ? cd->params[0] : 1.0f;
    float bias = cd->has_params ? cd->params[1] : 0.0f;
    for (cm_usize i = 0; i < count; ++i) {
        cm_u32 px = in_ptr[i];
        float r = (float)((px >> 16) & 0xFFu) / 255.0f * gain + bias;
        float g = (float)((px >> 8)  & 0xFFu) / 255.0f * gain + bias;
        float b = (float)( px        & 0xFFu) / 255.0f * gain + bias;
        if (r < 0.0f) r = 0.0f; else if (r > 1.0f) r = 1.0f;
        if (g < 0.0f) g = 0.0f; else if (g > 1.0f) g = 1.0f;
        if (b < 0.0f) b = 0.0f; else if (b > 1.0f) b = 1.0f;
        out_ptr[i] = 0xFF000000u | ((cm_u32)(r * 255.0f + 0.5f) << 16)
                                 | ((cm_u32)(g * 255.0f + 0.5f) << 8)
                                 |  (cm_u32)(b * 255.0f + 0.5f);
    }
    return (cm_id)1;
}
static cm_id imp_mtlcenc_didGPU(cm_id s, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)c; (void)a0; (void)a1; (void)a2; (void)a3;
    mtl_cenc_data_t *cd = (mtl_cenc_data_t *)cm_objc_instancePayload(s);
    return (cm_id)(cm_usize)(cd ? cd->did_gpu_dispatch : 0);
}

static cm_id imp_mtlenc_drawPrim(cm_id s, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)c; (void)a0; (void)a3;
    mtl_enc_data_t *ed = (mtl_enc_data_t *)cm_objc_instancePayload(s);
    if (!ed || !ed->fb || !ed->vbuf) return NULL;
    mtl_buf_data_t *bd = (mtl_buf_data_t *)cm_objc_instancePayload(ed->vbuf);
    if (!bd || !bd->bytes) return NULL;
    /* Interpret tightly packed float[7] = {x, y, z, r, g, b, a} triangle vertices */
    cm_usize vstart = a1, vcnt = a2;
    if (ed->vbuf_off + (vstart + vcnt) * sizeof(gpu_vertex_t) > bd->length) return NULL;
    const gpu_vertex_t *verts = (const gpu_vertex_t *)((const cm_u8 *)bd->bytes + ed->vbuf_off) + vstart;

    void *custom_pso = NULL;
    if (ed->pso) {
        mtl_pso_data_t *pd = (mtl_pso_data_t *)cm_objc_instancePayload(ed->pso);
        if (pd && pd->d3d11_pso) custom_pso = pd->d3d11_pso;
    }
    cg_context_t *src_tex = NULL;
    if (ed->frag_tex) {
        mtl_tex_data_t *td = (mtl_tex_data_t *)cm_objc_instancePayload(ed->frag_tex);
        if (td && td->ctx) src_tex = td->ctx;
    }
    if (!ed->did_draw &&
        cm_d3d11_render_triangles_ex(ed->fb, ed->clear_argb, (const float *)verts, vcnt,
                                     ed->has_tint ? ed->uniform_tint : NULL,
                                     ed->has_params ? ed->uniform_params : NULL,
                                     custom_pso, src_tex)) {
        ed->did_draw = 1;
        return NULL;
    }

    /* Software fallback: if a source MTLTexture is bound, stretch-blit it cleanly */
    if (src_tex && src_tex->pixels && src_tex->width > 0 && src_tex->height > 0) {
        for (cm_u32 y = 0; y < ed->fb->height; ++y) {
            cm_u32 sy = (cm_u32)((cm_u64)y * src_tex->height / ed->fb->height);
            cm_u32 *dst = &ed->fb->pixels[(cm_usize)y * ed->fb->stride_pixels];
            const cm_u32 *src = &src_tex->pixels[(cm_usize)sy * src_tex->stride_pixels];
            for (cm_u32 x = 0; x < ed->fb->width; ++x) {
                cm_u32 sx = (cm_u32)((cm_u64)x * src_tex->width / ed->fb->width);
                dst[x] = src[sx];
            }
        }
        ed->did_draw = 1;
        return NULL;
    }

    /* Deterministic software Gouraud + uniform shader fallback */
    float ang = ed->has_params ? ed->uniform_params[0] : 0.0f;
    float cs = cosf(ang), sn = sinf(ang);
    float tint_amt = ed->has_tint ? ed->uniform_tint[3] : 0.0f;
    if (tint_amt < 0.0f) tint_amt = 0.0f;
    if (tint_amt > 1.0f) tint_amt = 1.0f;

    for (cm_usize i = 0; i + 2 < vcnt; i += 3) {
        gpu_vertex_t tri[3];
        for (int k = 0; k < 3; ++k) {
            tri[k] = verts[i + (cm_usize)k];
            if (ed->has_params && ang != 0.0f) {
                float x = tri[k].x, y = tri[k].y;
                tri[k].x = x * cs - y * sn;
                tri[k].y = x * sn + y * cs;
            }
            if (ed->has_tint && tint_amt > 0.0f) {
                tri[k].r = tri[k].r * (1.0f - tint_amt) + (tri[k].r * ed->uniform_tint[0]) * tint_amt;
                tri[k].g = tri[k].g * (1.0f - tint_amt) + (tri[k].g * ed->uniform_tint[1]) * tint_amt;
                tri[k].b = tri[k].b * (1.0f - tint_amt) + (tri[k].b * ed->uniform_tint[2]) * tint_amt;
            }
        }
        raster_triangle(ed->fb, &tri[0], &tri[1], &tri[2]);
    }
    ed->did_draw = 1;
    return NULL;
}

/* MTKView & CAMetalDrawable */
static cm_id imp_mtkv_setDev(cm_id s, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)c; (void)a1; (void)a2; (void)a3;
    gpu_view_rec_t *r = gpu_view_get(s, 1, 1);
    if (r) r->device = (cm_id)a0;
    return NULL;
}
static cm_id imp_mtkv_dev(cm_id s, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)c; (void)a0; (void)a1; (void)a2; (void)a3;
    gpu_view_rec_t *r = gpu_view_get(s, 1, 1);
    if (r && !r->device) r->device = cm_MTLCreateSystemDefaultDevice();
    return r ? r->device : cm_MTLCreateSystemDefaultDevice();
}
static cm_id imp_mtkv_setDel(cm_id s, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)c; (void)a1; (void)a2; (void)a3;
    gpu_view_rec_t *r = gpu_view_get(s, 1, 1);
    if (r) r->delegate = (cm_id)a0;
    return NULL;
}
static cm_id imp_mtkv_setClear(cm_id s, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)c; (void)a0; (void)a1; (void)a2; (void)a3;
    gpu_view_rec_t *r = gpu_view_get(s, 1, 1);
    const double *rgba = (const double *)cm_objc_get_stack_args();
    if (r && rgba) {
        cm_u32 rr = (cm_u32)(rgba[0] * 255.0); if (rr > 255) rr = 255;
        cm_u32 gg = (cm_u32)(rgba[1] * 255.0); if (gg > 255) gg = 255;
        cm_u32 bb = (cm_u32)(rgba[2] * 255.0); if (bb > 255) bb = 255;
        r->clear_argb = 0xFF000000u | (rr << 16) | (gg << 8) | bb;
    }
    return NULL;
}
static cm_id imp_mtkv_curRPD(cm_id s, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)c; (void)a0; (void)a1; (void)a2; (void)a3;
    gpu_view_rec_t *r = gpu_view_get(s, 1, 1);
    cm_id rpd = cm_objc_allocInstance("MTLRenderPassDescriptor", sizeof(mtl_rpd_data_t));
    mtl_rpd_data_t *d = (mtl_rpd_data_t *)cm_objc_instancePayload(rpd);
    if (d && r) { d->clear_argb = r->clear_argb; d->target_tex = r->drawable_tex; }
    return rpd;
}
static cm_id imp_mtkv_curDraw(cm_id s, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)c; (void)a0; (void)a1; (void)a2; (void)a3;
    gpu_view_rec_t *r = gpu_view_get(s, 1, 1);
    return r ? r->drawable_tex : NULL;
}

/* ==================== 5. CoreImage.framework (CIImage / CIFilter / CIContext) ==================== */

typedef struct ci_image_data {
    cg_context_t *ctx;
} ci_image_data_t;

typedef struct ci_filter_data {
    char   name[64];
    cm_id  input_image;
    double intensity;
    double radius;
    double brightness;
    double contrast;
    double saturation;
} ci_filter_data_t;

static cm_u8 ci_clamp_u8(double v) {
    if (v <= 0.0) return 0;
    if (v >= 255.0) return 255;
    return (cm_u8)(v + 0.5);
}

static cm_id ci_image_from_ctx(cg_context_t *ctx) {
    if (!ctx) return NULL;
    cm_id img = cm_objc_allocInstance("CIImage", sizeof(ci_image_data_t));
    ci_image_data_t *d = (ci_image_data_t *)cm_objc_instancePayload(img);
    if (d) d->ctx = ctx;
    return img;
}

static cm_id imp_ciimg_withCG(cm_id s, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)s; (void)c; (void)a1; (void)a2; (void)a3;
    cg_context_t *src = (cg_context_t *)a0;
    if (!src || !src->pixels || src->width == 0 || src->height == 0) return NULL;
    cg_context_t *copy = cm_CGBitmapContextCreate(NULL, src->width, src->height, 8, src->width * 4u, NULL, 0);
    if (!copy) return NULL;
    for (cm_u32 y = 0; y < src->height; ++y) {
        memcpy(&copy->pixels[(cm_usize)y * copy->stride_pixels],
               &src->pixels[(cm_usize)y * src->stride_pixels],
               (cm_usize)src->width * 4u);
    }
    return ci_image_from_ctx(copy);
}
static cm_id imp_ciimg_withData(cm_id s, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)s; (void)c; (void)a1; (void)a2; (void)a3;
    if (!a0) return NULL;
    const cm_u8 *bytes = (const cm_u8 *)cm_objc_msgSend((cm_id)a0, cm_sel_registerName("bytes"), 0, 0, 0, 0);
    cm_usize len = (cm_usize)cm_objc_msgSend((cm_id)a0, cm_sel_registerName("length"), 0, 0, 0, 0);
    cg_context_t *ctx = cm_decode_image_bytes(bytes, len);
    return ctx ? ci_image_from_ctx(ctx) : NULL;
}
static cm_id imp_ciimg_withRaw(cm_id s, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)s; (void)c; (void)a3;
    const cm_u32 *px = (const cm_u32 *)a0;
    cm_u32 w = (cm_u32)a1, h = (cm_u32)a2;
    if (!px || w == 0 || h == 0 || w > 4096 || h > 4096) return NULL;
    cg_context_t *ctx = cm_CGBitmapContextCreate(NULL, w, h, 8, w * 4u, NULL, 0);
    if (!ctx) return NULL;
    for (cm_u32 y = 0; y < h; ++y) {
        memcpy(&ctx->pixels[(cm_usize)y * ctx->stride_pixels],
               px + (cm_usize)y * w, (cm_usize)w * 4u);
    }
    return ci_image_from_ctx(ctx);
}
static cm_id imp_ciimg_w(cm_id s, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)c; (void)a0; (void)a1; (void)a2; (void)a3;
    ci_image_data_t *d = (ci_image_data_t *)cm_objc_instancePayload(s);
    return (cm_id)(cm_usize)((d && d->ctx) ? d->ctx->width : 0);
}
static cm_id imp_ciimg_h(cm_id s, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)c; (void)a0; (void)a1; (void)a2; (void)a3;
    ci_image_data_t *d = (ci_image_data_t *)cm_objc_instancePayload(s);
    return (cm_id)(cm_usize)((d && d->ctx) ? d->ctx->height : 0);
}
static cm_id imp_ciimg_pixels(cm_id s, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)c; (void)a0; (void)a1; (void)a2; (void)a3;
    ci_image_data_t *d = (ci_image_data_t *)cm_objc_instancePayload(s);
    return (d && d->ctx) ? (cm_id)d->ctx->pixels : NULL;
}

static cm_id imp_ciflt_withName(cm_id s, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)s; (void)c; (void)a1; (void)a2; (void)a3;
    const char *nm = a0 ? cm_objc_stringUTF8((cm_id)a0) : "";
    cm_id f = cm_objc_allocInstance("CIFilter", sizeof(ci_filter_data_t));
    ci_filter_data_t *d = (ci_filter_data_t *)cm_objc_instancePayload(f);
    if (d) {
        snprintf(d->name, sizeof(d->name), "%s", nm ? nm : "CISepiaTone");
        d->intensity = 1.0;
        d->radius = 2.0;
        d->brightness = 0.0;
        d->contrast = 1.0;
        d->saturation = 1.0;
    }
    return f;
}
static double nsnum_to_double(cm_id val, double def_val) {
    if (!val) return def_val;
    (void)cm_objc_msgSend(val, cm_sel_registerName("doubleValue"), 0, 0, 0, 0);
    /* Fallback: intValue if doubleValue wasn't set on FP reg */
    const char *utf = cm_objc_stringUTF8(val);
    if (utf && utf[0]) return strtod(utf, NULL);
    return def_val;
}
static cm_id imp_ciflt_setVal(cm_id s, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)c; (void)a2; (void)a3;
    ci_filter_data_t *d = (ci_filter_data_t *)cm_objc_instancePayload(s);
    const char *key = a1 ? cm_objc_stringUTF8((cm_id)a1) : "";
    if (!d || !key) return NULL;
    if (strcmp(key, "inputImage") == 0) {
        d->input_image = (cm_id)a0;
    } else if (strcmp(key, "inputIntensity") == 0) {
        d->intensity = nsnum_to_double((cm_id)a0, 1.0);
    } else if (strcmp(key, "inputRadius") == 0) {
        d->radius = nsnum_to_double((cm_id)a0, 2.0);
    } else if (strcmp(key, "inputBrightness") == 0) {
        d->brightness = nsnum_to_double((cm_id)a0, 0.0);
    } else if (strcmp(key, "inputContrast") == 0) {
        d->contrast = nsnum_to_double((cm_id)a0, 1.0);
    } else if (strcmp(key, "inputSaturation") == 0) {
        d->saturation = nsnum_to_double((cm_id)a0, 1.0);
    }
    return NULL;
}
static cm_id imp_ciflt_output(cm_id s, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)c; (void)a0; (void)a1; (void)a2; (void)a3;
    ci_filter_data_t *f = (ci_filter_data_t *)cm_objc_instancePayload(s);
    if (!f || !f->input_image) return NULL;
    ci_image_data_t *in_d = (ci_image_data_t *)cm_objc_instancePayload(f->input_image);
    if (!in_d || !in_d->ctx || !in_d->ctx->pixels) return NULL;

    cg_context_t *src = in_d->ctx;
    cm_u32 w = src->width, h = src->height;
    cg_context_t *dst = cm_CGBitmapContextCreate(NULL, w, h, 8, w * 4u, NULL, 0);
    if (!dst) return NULL;

    if (strcmp(f->name, "CISepiaTone") == 0) {
        double t = f->intensity;
        if (t < 0.0) t = 0.0; else if (t > 1.0) t = 1.0;
        for (cm_u32 y = 0; y < h; ++y) {
            const cm_u32 *sr = &src->pixels[(cm_usize)y * src->stride_pixels];
            cm_u32       *dr = &dst->pixels[(cm_usize)y * dst->stride_pixels];
            for (cm_u32 x = 0; x < w; ++x) {
                cm_u32 px = sr[x];
                double r = (double)((px >> 16) & 0xFFu);
                double g = (double)((px >> 8)  & 0xFFu);
                double b = (double)( px        & 0xFFu);
                double sr_v = 0.393 * r + 0.769 * g + 0.189 * b;
                double sg_v = 0.349 * r + 0.686 * g + 0.168 * b;
                double sb_v = 0.272 * r + 0.534 * g + 0.131 * b;
                cm_u8 or8 = ci_clamp_u8(r + (sr_v - r) * t);
                cm_u8 og8 = ci_clamp_u8(g + (sg_v - g) * t);
                cm_u8 ob8 = ci_clamp_u8(b + (sb_v - b) * t);
                dr[x] = (px & 0xFF000000u) | ((cm_u32)or8 << 16) | ((cm_u32)og8 << 8) | ob8;
            }
        }
    } else if (strcmp(f->name, "CIColorInvert") == 0) {
        for (cm_u32 y = 0; y < h; ++y) {
            const cm_u32 *sr = &src->pixels[(cm_usize)y * src->stride_pixels];
            cm_u32       *dr = &dst->pixels[(cm_usize)y * dst->stride_pixels];
            for (cm_u32 x = 0; x < w; ++x) {
                cm_u32 px = sr[x];
                dr[x] = (px & 0xFF000000u) | ((~px) & 0x00FFFFFFu);
            }
        }
    } else if (strcmp(f->name, "CIGaussianBlur") == 0) {
        int rad = (int)f->radius;
        if (rad < 1) rad = 1; else if (rad > 6) rad = 6;
        for (cm_u32 y = 0; y < h; ++y) {
            cm_u32 *dr = &dst->pixels[(cm_usize)y * dst->stride_pixels];
            for (cm_u32 x = 0; x < w; ++x) {
                cm_u32 sum_r = 0, sum_g = 0, sum_b = 0, cnt = 0;
                for (int dy = -rad; dy <= rad; ++dy) {
                    int sy = (int)y + dy;
                    if (sy < 0) sy = 0; else if (sy >= (int)h) sy = (int)h - 1;
                    const cm_u32 *sr = &src->pixels[(cm_usize)sy * src->stride_pixels];
                    for (int dx = -rad; dx <= rad; ++dx) {
                        int sx = (int)x + dx;
                        if (sx < 0) sx = 0; else if (sx >= (int)w) sx = (int)w - 1;
                        cm_u32 px = sr[sx];
                        sum_r += (px >> 16) & 0xFFu;
                        sum_g += (px >> 8)  & 0xFFu;
                        sum_b +=  px        & 0xFFu;
                        cnt++;
                    }
                }
                dr[x] = 0xFF000000u | ((sum_r / cnt) << 16) | ((sum_g / cnt) << 8) | (sum_b / cnt);
            }
        }
    } else if (strcmp(f->name, "CIEdges") == 0 || strcmp(f->name, "CIEdgeWork") == 0) {
        for (cm_u32 y = 0; y < h; ++y) {
            cm_u32 *dr = &dst->pixels[(cm_usize)y * dst->stride_pixels];
            for (cm_u32 x = 0; x < w; ++x) {
                cm_u32 x0 = (x > 0) ? x - 1 : 0, x1 = (x + 1 < w) ? x + 1 : w - 1;
                cm_u32 y0 = (y > 0) ? y - 1 : 0, y1 = (y + 1 < h) ? y + 1 : h - 1;
                cm_u32 pl = src->pixels[(cm_usize)y * src->stride_pixels + x0];
                cm_u32 pr = src->pixels[(cm_usize)y * src->stride_pixels + x1];
                cm_u32 pu = src->pixels[(cm_usize)y0 * src->stride_pixels + x];
                cm_u32 pd = src->pixels[(cm_usize)y1 * src->stride_pixels + x];
                int ll = (int)(((pl >> 16) & 255u) + ((pl >> 8) & 255u) + (pl & 255u)) / 3;
                int lr = (int)(((pr >> 16) & 255u) + ((pr >> 8) & 255u) + (pr & 255u)) / 3;
                int lu = (int)(((pu >> 16) & 255u) + ((pu >> 8) & 255u) + (pu & 255u)) / 3;
                int ld = (int)(((pd >> 16) & 255u) + ((pd >> 8) & 255u) + (pd & 255u)) / 3;
                int gx = lr - ll, gy = ld - lu;
                cm_u8 mag = ci_clamp_u8(sqrt((double)(gx * gx + gy * gy)) * 2.0 * f->intensity);
                dr[x] = 0xFF000000u | ((cm_u32)mag << 16) | ((cm_u32)mag << 8) | mag;
            }
        }
    } else {
        /* CIColorControls / default pass-through with brightness/contrast/saturation */
        for (cm_u32 y = 0; y < h; ++y) {
            const cm_u32 *sr = &src->pixels[(cm_usize)y * src->stride_pixels];
            cm_u32       *dr = &dst->pixels[(cm_usize)y * dst->stride_pixels];
            for (cm_u32 x = 0; x < w; ++x) {
                cm_u32 px = sr[x];
                double r = (double)((px >> 16) & 0xFFu);
                double g = (double)((px >> 8)  & 0xFFu);
                double b = (double)( px        & 0xFFu);
                double lum = 0.299 * r + 0.587 * g + 0.114 * b;
                r = lum + (r - lum) * f->saturation;
                g = lum + (g - lum) * f->saturation;
                b = lum + (b - lum) * f->saturation;
                r = (r - 128.0) * f->contrast + 128.0 + f->brightness * 255.0;
                g = (g - 128.0) * f->contrast + 128.0 + f->brightness * 255.0;
                b = (b - 128.0) * f->contrast + 128.0 + f->brightness * 255.0;
                dr[x] = (px & 0xFF000000u) | ((cm_u32)ci_clamp_u8(r) << 16)
                                           | ((cm_u32)ci_clamp_u8(g) << 8)
                                           |  (cm_u32)ci_clamp_u8(b);
            }
        }
    }
    return ci_image_from_ctx(dst);
}
static cm_id imp_cictx_new(cm_id s, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)s; (void)c; (void)a0; (void)a1; (void)a2; (void)a3;
    return cm_objc_allocInstance("CIContext", 16);
}
static cm_id imp_cictx_createCG(cm_id s, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)s; (void)c; (void)a1; (void)a2; (void)a3;
    ci_image_data_t *d = (ci_image_data_t *)cm_objc_instancePayload((cm_id)a0);
    if (!d || !d->ctx) return NULL;
    return (cm_id)cm_CGBitmapContextCreateImage(d->ctx);
}

/* ==================== 6. OpenGL (CGL / gl* / NSOpenGLView) ==================== */

void cm_glViewport(cm_i32 x, cm_i32 y, cm_i32 w, cm_i32 h) { (void)x; (void)y; (void)w; (void)h; }
void cm_glClearColor(float r, float g, float b, float a) {
    if (!g_cur_gl) return;
    cm_u32 cr = (cm_u32)(r < 0 ? 0 : (r > 1 ? 255 : r * 255.0f));
    cm_u32 cg = (cm_u32)(g < 0 ? 0 : (g > 1 ? 255 : g * 255.0f));
    cm_u32 cb = (cm_u32)(b < 0 ? 0 : (b > 1 ? 255 : b * 255.0f));
    (void)a;
    g_cur_gl->clear_argb = 0xFF000000u | (cr << 16) | (cg << 8) | cb;
}
void cm_glClear(cm_u32 mask) {
    (void)mask;
    if (g_cur_gl && g_cur_gl->fb) cm_CGContextClear(g_cur_gl->fb, g_cur_gl->clear_argb);
}
void cm_glMatrixMode(cm_u32 mode) { (void)mode; }
void cm_glLoadIdentity(void) {
    if (!g_cur_gl) return;
    g_cur_gl->gl_angle = 0.0f; g_cur_gl->gl_tx = g_cur_gl->gl_ty = 0.0f;
    g_cur_gl->gl_sx = g_cur_gl->gl_sy = 1.0f;
}
void cm_glTranslatef(float x, float y, float z) {
    (void)z;
    if (g_cur_gl) { g_cur_gl->gl_tx += x; g_cur_gl->gl_ty += y; }
}
void cm_glScalef(float x, float y, float z) {
    (void)z;
    if (g_cur_gl) { g_cur_gl->gl_sx *= x; g_cur_gl->gl_sy *= y; }
}
void cm_glRotatef(float deg, float x, float y, float z) {
    (void)x; (void)y; (void)z;
    if (g_cur_gl && isfinite(deg)) g_cur_gl->gl_angle += deg * 3.14159265f / 180.0f;
}
void cm_glColor3f(float r, float g, float b) {
    if (g_cur_gl) { g_cur_gl->gl_cr = r; g_cur_gl->gl_cg = g; g_cur_gl->gl_cb = b; g_cur_gl->gl_ca = 1.0f; }
}
void cm_glColor4f(float r, float g, float b, float a) {
    if (g_cur_gl) { g_cur_gl->gl_cr = r; g_cur_gl->gl_cg = g; g_cur_gl->gl_cb = b; g_cur_gl->gl_ca = a; }
}
void cm_glBegin(cm_u32 mode) {
    if (g_cur_gl) { g_cur_gl->gl_prim = (int)mode; g_cur_gl->gl_vcount = 0; }
}
void cm_glVertex3f(float x, float y, float z) {
    if (!g_cur_gl || g_cur_gl->gl_vcount >= 64) return;
    float cs = cosf(g_cur_gl->gl_angle), sn = sinf(g_cur_gl->gl_angle);
    float sx = x * g_cur_gl->gl_sx, sy = y * g_cur_gl->gl_sy;
    gpu_vertex_t *v = &g_cur_gl->gl_verts[g_cur_gl->gl_vcount++];
    v->x = sx * cs - sy * sn + g_cur_gl->gl_tx;
    v->y = sx * sn + sy * cs + g_cur_gl->gl_ty;
    v->z = z;
    v->r = g_cur_gl->gl_cr; v->g = g_cur_gl->gl_cg; v->b = g_cur_gl->gl_cb; v->a = g_cur_gl->gl_ca;
}
void cm_glVertex2f(float x, float y) { cm_glVertex3f(x, y, 0.0f); }
void cm_glEnd(void) {
    if (!g_cur_gl || !g_cur_gl->fb || g_cur_gl->gl_vcount < 3) return;
    if (g_cur_gl->gl_prim == 4) { /* GL_TRIANGLES */
        for (cm_u32 i = 0; i + 2 < g_cur_gl->gl_vcount; i += 3) {
            raster_triangle(g_cur_gl->fb, &g_cur_gl->gl_verts[i], &g_cur_gl->gl_verts[i + 1], &g_cur_gl->gl_verts[i + 2]);
        }
    } else if (g_cur_gl->gl_prim == 7) { /* GL_QUADS */
        for (cm_u32 i = 0; i + 3 < g_cur_gl->gl_vcount; i += 4) {
            raster_triangle(g_cur_gl->fb, &g_cur_gl->gl_verts[i], &g_cur_gl->gl_verts[i + 1], &g_cur_gl->gl_verts[i + 2]);
            raster_triangle(g_cur_gl->fb, &g_cur_gl->gl_verts[i], &g_cur_gl->gl_verts[i + 2], &g_cur_gl->gl_verts[i + 3]);
        }
    } else { /* GL_POLYGON / GL_TRIANGLE_FAN */
        for (cm_u32 i = 1; i + 1 < g_cur_gl->gl_vcount; ++i) {
            raster_triangle(g_cur_gl->fb, &g_cur_gl->gl_verts[0], &g_cur_gl->gl_verts[i], &g_cur_gl->gl_verts[i + 1]);
        }
    }
    g_cur_gl->gl_vcount = 0;
}
void cm_glFlush(void) {}
const char *cm_glGetString(cm_u32 name) {
    if (name == 0x1F00u) return "CoMac";
    if (name == 0x1F01u) return g_gpu_name;
    if (name == 0x1F02u) return "2.1 CoMac OpenGL";
    return "";
}

/* Render MTKView, NSOpenGLView, AVPlayerView, WKWebView, or SwiftUI NSHostingView into parent window */
int appkit_render_gpu_view(cg_context_t *cg, cm_id view_obj,
                           cm_i32 vx, cm_i32 vy, cm_i32 vw, cm_i32 vh) {
    if (!cg || !view_obj || vw <= 0 || vh <= 0) return 0;
    if (appkit_render_swiftui_view(cg, view_obj, vx, vy, vw, vh)) return 1;
    if (appkit_render_av_view(cg, view_obj, vx, vy, vw, vh)) return 1;
    if (appkit_render_webkit_view(cg, view_obj, vx, vy, vw, vh)) return 1;
    if (appkit_render_cocoa_extended_view(cg, view_obj, vx, vy, vw, vh)) return 1;
    int is_mtk = cm_objc_isKindOfClassName(view_obj, "MTKView");
    int is_ogl = cm_objc_isKindOfClassName(view_obj, "NSOpenGLView");
    if (!is_mtk && !is_ogl) return 0;

    gpu_view_rec_t *r = gpu_view_get(view_obj, 1, is_mtk);
    if (!r) return 0;
    gpu_ensure_fb(r, (cm_u32)vw, (cm_u32)vh);
    if (!r->fb) return 0;

    if (is_mtk && r->delegate) {
        cm_objc_msgSend(r->delegate, cm_sel_registerName("drawInMTKView:"), (cm_usize)view_obj, 0, 0, 0);
    } else if (is_ogl && cm_objc_hasGuestMethod(view_obj, "drawRect:")) {
        gpu_view_rec_t *prev = g_cur_gl;
        g_cur_gl = r;
        double drect[4] = { 0.0, 0.0, (double)vw, (double)vh };
        cm_objc_sendRect(view_obj, "drawRect:", drect);
        g_cur_gl = prev;
    }

    /* Blit GPU framebuffer into window */
    for (cm_i32 y = 0; y < vh; ++y) {
        cm_i32 ty = vy + y;
        if (ty < 0 || (cm_u32)ty >= cg->height) continue;
        cm_u32 *dst = &cg->pixels[(cm_usize)ty * cg->stride_pixels];
        const cm_u32 *src = &r->fb->pixels[(cm_usize)y * r->fb->stride_pixels];
        for (cm_i32 x = 0; x < vw; ++x) {
            cm_i32 tx = vx + x;
            if (tx >= 0 && (cm_u32)tx < cg->width) dst[tx] = src[x];
        }
    }
    cm_CGContextSetRGBStrokeColor(cg, 0x3A, 0x42, 0x52, 0xFF);
    cm_CGContextStrokeRect(cg, vx, vy, (cm_u32)vw, (cm_u32)vh);
    return 1;
}

void media_gpu_register_objc_classes(void) {
    cm_objc_registerSubclass("MTLDevice", "NSObject");
    cm_objc_registerSubclass("MTLLibrary", "NSObject");
    cm_objc_registerSubclass("MTLFunction", "NSObject");
    cm_objc_registerSubclass("MTLRenderPipelineDescriptor", "NSObject");
    cm_objc_registerSubclass("MTLRenderPipelineState", "NSObject");
    cm_objc_registerSubclass("MTLComputePipelineState", "NSObject");
    cm_objc_registerSubclass("MTLCommandQueue", "NSObject");
    cm_objc_registerSubclass("MTLCommandBuffer", "NSObject");
    cm_objc_registerSubclass("MTLBuffer", "NSObject");
    cm_objc_registerSubclass("MTLTextureDescriptor", "NSObject");
    cm_objc_registerSubclass("MTLTexture", "NSObject");
    cm_objc_registerSubclass("MTLRenderPassDescriptor", "NSObject");
    cm_objc_registerSubclass("MTLRenderCommandEncoder", "NSObject");
    cm_objc_registerSubclass("MTLComputeCommandEncoder", "NSObject");
    cm_objc_registerSubclass("CAMetalLayer", "CALayer");
    cm_objc_registerSubclass("MTKView", "NSView");
    cm_objc_registerSubclass("NSOpenGLView", "NSView");
    cm_objc_registerSubclass("NSOpenGLContext", "NSObject");
    cm_objc_registerSubclass("CIImage", "NSObject");
    cm_objc_registerSubclass("CIFilter", "NSObject");
    cm_objc_registerSubclass("CIContext", "NSObject");

    cm_objc_registerMethod("MTLDevice", "name", imp_mtldev_name);
    cm_objc_registerMethod("MTLDevice", "backendName", imp_mtldev_backendName);
    cm_objc_registerMethod("MTLDevice", "newCommandQueue", imp_mtldev_newQueue);
    cm_objc_registerMethod("MTLDevice", "newLibraryWithSource:options:error:", imp_mtldev_newLibSrc);
    cm_objc_registerMethod("MTLDevice", "newDefaultLibrary", imp_mtldev_newDefLib);
    cm_objc_registerMethod("MTLDevice", "newRenderPipelineStateWithDescriptor:error:", imp_mtldev_newPSO);
    cm_objc_registerMethod("MTLDevice", "newComputePipelineStateWithFunction:error:", imp_mtldev_newComputePSO);
    cm_objc_registerMethod("MTLDevice", "newBufferWithLength:options:", imp_mtldev_newBufLen);
    cm_objc_registerMethod("MTLDevice", "newBufferWithBytes:length:options:", imp_mtldev_newBufBytes);
    cm_objc_registerMethod("MTLDevice", "newTextureWithDescriptor:", imp_mtldev_newTex);

    cm_objc_registerMethod("MTLLibrary", "newFunctionWithName:", imp_mtllib_newFn);
    cm_objc_registerMethod("MTLLibrary", "translatedHLSL", imp_mtllib_hlsl);
    cm_objc_registerMethod("MTLFunction", "name", imp_mtlfn_name);
    cm_objc_registerMethod("MTLRenderPipelineDescriptor", "setVertexFunction:", imp_mtlpdesc_setVF);
    cm_objc_registerMethod("MTLRenderPipelineDescriptor", "setFragmentFunction:", imp_mtlpdesc_setFF);
    cm_objc_registerMethod("MTLRenderPipelineState", "label", imp_mtlpso_label);
    cm_objc_registerMethod("MTLRenderPipelineState", "customShaderCompiled", imp_mtlpso_customCompiled);
    cm_objc_registerMethod("MTLComputePipelineState", "label", imp_mtlcpso_label);
    cm_objc_registerMethod("MTLComputePipelineState", "customShaderCompiled", imp_mtlcpso_customCompiled);

    cm_objc_registerMethod("MTLBuffer", "contents", imp_mtlbuf_contents);
    cm_objc_registerMethod("MTLBuffer", "length", imp_mtlbuf_length);

    cm_objc_registerMethod("MTLTextureDescriptor", "texture2DDescriptorWithPixelFormat:width:height:mipmapped:", imp_mtltexdesc_2d);
    cm_objc_registerMethod("MTLTexture", "width", imp_mtltex_w);
    cm_objc_registerMethod("MTLTexture", "height", imp_mtltex_h);
    cm_objc_registerMethod("MTLTexture", "uploadPixels:bytesPerRow:", imp_mtltex_upload);
    cm_objc_registerMethod("MTLTexture", "replaceRegion:mipmapLevel:withBytes:bytesPerRow:", imp_mtltex_replaceRegion);
    cm_objc_registerMethod("MTLTexture", "getBytes:bytesPerRow:fromRegion:mipmapLevel:", imp_mtltex_getBytes);
    cm_objc_registerMethod("MTLTexture", "pixelData", imp_mtltex_pixels);

    cm_objc_registerMethod("MTLCommandQueue", "commandBuffer", imp_mtlq_cmdBuf);
    cm_objc_registerMethod("MTLCommandBuffer", "renderCommandEncoderWithDescriptor:", imp_mtlcb_encoder);
    cm_objc_registerMethod("MTLCommandBuffer", "computeCommandEncoder", imp_mtlcb_computeEnc);
    cm_objc_registerMethod("MTLCommandBuffer", "presentDrawable:", imp_mtlcb_noop);
    cm_objc_registerMethod("MTLCommandBuffer", "commit", imp_mtlcb_noop);
    cm_objc_registerMethod("MTLCommandBuffer", "waitUntilCompleted", imp_mtlcb_noop);
    cm_objc_registerMethod("MTLCommandBuffer", "addCompletedHandler:", imp_mtlcb_addComp);

    cm_objc_registerMethod("MTLRenderCommandEncoder", "setRenderPipelineState:", imp_mtlenc_setPSO);
    cm_objc_registerMethod("MTLRenderCommandEncoder", "setVertexBuffer:offset:atIndex:", imp_mtlenc_setVBuf);
    cm_objc_registerMethod("MTLRenderCommandEncoder", "setVertexBytes:length:atIndex:", imp_mtlenc_setVBytes);
    cm_objc_registerMethod("MTLRenderCommandEncoder", "setFragmentBytes:length:atIndex:", imp_mtlenc_setFBytes);
    cm_objc_registerMethod("MTLRenderCommandEncoder", "setFragmentTexture:atIndex:", imp_mtlenc_setFTex);
    cm_objc_registerMethod("MTLRenderCommandEncoder", "setViewport:", imp_mtlcb_noop);
    cm_objc_registerMethod("MTLRenderCommandEncoder", "drawPrimitives:vertexStart:vertexCount:", imp_mtlenc_drawPrim);
    cm_objc_registerMethod("MTLRenderCommandEncoder", "endEncoding", imp_mtlcb_noop);

    cm_objc_registerMethod("MTLComputeCommandEncoder", "setComputePipelineState:", imp_mtlcenc_setPSO);
    cm_objc_registerMethod("MTLComputeCommandEncoder", "setBuffer:offset:atIndex:", imp_mtlcenc_setBuf);
    cm_objc_registerMethod("MTLComputeCommandEncoder", "setBytes:length:atIndex:", imp_mtlcenc_setBytes);
    cm_objc_registerMethod("MTLComputeCommandEncoder", "dispatchThreads:threadsPerThreadgroup:", imp_mtlcenc_dispatch);
    cm_objc_registerMethod("MTLComputeCommandEncoder", "dispatchThreadgroups:threadsPerThreadgroup:", imp_mtlcenc_dispatch);
    cm_objc_registerMethod("MTLComputeCommandEncoder", "dispatchCount:", imp_mtlcenc_dispatch);
    cm_objc_registerMethod("MTLComputeCommandEncoder", "dispatchedOnGPU", imp_mtlcenc_didGPU);
    cm_objc_registerMethod("MTLComputeCommandEncoder", "endEncoding", imp_mtlcb_noop);

    cm_objc_registerMethod("MTKView", "setDevice:", imp_mtkv_setDev);
    cm_objc_registerMethod("MTKView", "device", imp_mtkv_dev);
    cm_objc_registerMethod("MTKView", "setDelegate:", imp_mtkv_setDel);
    cm_objc_registerMethod("MTKView", "setClearColor:", imp_mtkv_setClear);
    cm_objc_registerMethod("MTKView", "currentRenderPassDescriptor", imp_mtkv_curRPD);
    cm_objc_registerMethod("MTKView", "currentDrawable", imp_mtkv_curDraw);

    cm_objc_registerMethod("CIImage", "imageWithCGImage:", imp_ciimg_withCG);
    cm_objc_registerMethod("CIImage", "imageWithData:", imp_ciimg_withData);
    cm_objc_registerMethod("CIImage", "imageWithARGBPixels:width:height:", imp_ciimg_withRaw);
    cm_objc_registerMethod("CIImage", "width", imp_ciimg_w);
    cm_objc_registerMethod("CIImage", "height", imp_ciimg_h);
    cm_objc_registerMethod("CIImage", "pixelData", imp_ciimg_pixels);

    cm_objc_registerMethod("CIFilter", "filterWithName:", imp_ciflt_withName);
    cm_objc_registerMethod("CIFilter", "setValue:forKey:", imp_ciflt_setVal);
    cm_objc_registerMethod("CIFilter", "outputImage", imp_ciflt_output);

    cm_objc_registerMethod("CIContext", "context", imp_cictx_new);
    cm_objc_registerMethod("CIContext", "contextWithOptions:", imp_cictx_new);
    cm_objc_registerMethod("CIContext", "createCGImage:fromRect:", imp_cictx_createCG);
}

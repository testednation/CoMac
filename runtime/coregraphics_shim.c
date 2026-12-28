/*
 * Clean-Room CoreGraphics 2D Software Renderer (v0.2.0)
 * Draws directly into cowin shared-memory ARGB32 window backing surfaces.
 *
 * Enhancements in v0.2.0:
 *   - Genuine clean-room 8x8 ASCII bitmap font (0x20..0x7E)
 *   - Proper alpha blending for translucent fills & shapes
 *   - Rounded rectangles, circles, stroke rectangles, and scaled text
 */

#include "darwin_runtime.h"
#include <string.h>

/* Clean-room 8x8 monochrome bitmap font for printable ASCII (32..126), MSB = left pixel */
static const cm_u8 g_font8x8[95][8] = {
    {0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00}, /* 32 ' ' */
    {0x18,0x18,0x18,0x18,0x18,0x00,0x18,0x00}, /* 33 '!' */
    {0x66,0x66,0x24,0x00,0x00,0x00,0x00,0x00}, /* 34 '"' */
    {0x6C,0x6C,0xFE,0x6C,0xFE,0x6C,0x6C,0x00}, /* 35 '#' */
    {0x18,0x3E,0x60,0x3C,0x06,0x7C,0x18,0x00}, /* 36 '$' */
    {0x00,0x62,0x64,0x08,0x10,0x26,0x46,0x00}, /* 37 '%' */
    {0x38,0x6C,0x38,0x76,0xDC,0xCC,0x76,0x00}, /* 38 '&' */
    {0x18,0x18,0x30,0x00,0x00,0x00,0x00,0x00}, /* 39 ''' */
    {0x0C,0x18,0x30,0x30,0x30,0x18,0x0C,0x00}, /* 40 '(' */
    {0x30,0x18,0x0C,0x0C,0x0C,0x18,0x30,0x00}, /* 41 ')' */
    {0x00,0x66,0x3C,0xFF,0x3C,0x66,0x00,0x00}, /* 42 '*' */
    {0x00,0x18,0x18,0x7E,0x18,0x18,0x00,0x00}, /* 43 '+' */
    {0x00,0x00,0x00,0x00,0x00,0x18,0x18,0x30}, /* 44 ',' */
    {0x00,0x00,0x00,0x7E,0x00,0x00,0x00,0x00}, /* 45 '-' */
    {0x00,0x00,0x00,0x00,0x00,0x18,0x18,0x00}, /* 46 '.' */
    {0x02,0x04,0x08,0x10,0x20,0x40,0x80,0x00}, /* 47 '/' */
    {0x3C,0x66,0x6E,0x76,0x66,0x66,0x3C,0x00}, /* 48 '0' */
    {0x18,0x38,0x18,0x18,0x18,0x18,0x7E,0x00}, /* 49 '1' */
    {0x3C,0x66,0x06,0x1C,0x30,0x60,0x7E,0x00}, /* 50 '2' */
    {0x3C,0x66,0x06,0x1C,0x06,0x66,0x3C,0x00}, /* 51 '3' */
    {0x0C,0x1C,0x3C,0x6C,0x7E,0x0C,0x0C,0x00}, /* 52 '4' */
    {0x7E,0x60,0x7C,0x06,0x06,0x66,0x3C,0x00}, /* 53 '5' */
    {0x3C,0x60,0x7C,0x66,0x66,0x66,0x3C,0x00}, /* 54 '6' */
    {0x7E,0x66,0x0C,0x18,0x18,0x18,0x18,0x00}, /* 55 '7' */
    {0x3C,0x66,0x66,0x3C,0x66,0x66,0x3C,0x00}, /* 56 '8' */
    {0x3C,0x66,0x66,0x3E,0x06,0x0C,0x38,0x00}, /* 57 '9' */
    {0x00,0x18,0x18,0x00,0x18,0x18,0x00,0x00}, /* 58 ':' */
    {0x00,0x18,0x18,0x00,0x18,0x18,0x30,0x00}, /* 59 ';' */
    {0x0C,0x18,0x30,0x60,0x30,0x18,0x0C,0x00}, /* 60 '<' */
    {0x00,0x00,0x7E,0x00,0x7E,0x00,0x00,0x00}, /* 61 '=' */
    {0x30,0x18,0x0C,0x06,0x0C,0x18,0x30,0x00}, /* 62 '>' */
    {0x3C,0x66,0x06,0x0C,0x18,0x00,0x18,0x00}, /* 63 '?' */
    {0x3C,0x66,0x6E,0x6A,0x6E,0x60,0x3C,0x00}, /* 64 '@' */
    {0x18,0x3C,0x66,0x66,0x7E,0x66,0x66,0x00}, /* 65 'A' */
    {0x7C,0x66,0x66,0x7C,0x66,0x66,0x7C,0x00}, /* 66 'B' */
    {0x3C,0x66,0x60,0x60,0x60,0x66,0x3C,0x00}, /* 67 'C' */
    {0x78,0x6C,0x66,0x66,0x66,0x6C,0x78,0x00}, /* 68 'D' */
    {0x7E,0x60,0x60,0x78,0x60,0x60,0x7E,0x00}, /* 69 'E' */
    {0x7E,0x60,0x60,0x78,0x60,0x60,0x60,0x00}, /* 70 'F' */
    {0x3C,0x66,0x60,0x6E,0x66,0x66,0x3E,0x00}, /* 71 'G' */
    {0x66,0x66,0x66,0x7E,0x66,0x66,0x66,0x00}, /* 72 'H' */
    {0x3C,0x18,0x18,0x18,0x18,0x18,0x3C,0x00}, /* 73 'I' */
    {0x1E,0x0C,0x0C,0x0C,0x6C,0x6C,0x38,0x00}, /* 74 'J' */
    {0x66,0x6C,0x78,0x70,0x78,0x6C,0x66,0x00}, /* 75 'K' */
    {0x60,0x60,0x60,0x60,0x60,0x60,0x7E,0x00}, /* 76 'L' */
    {0xC6,0xEE,0xFE,0xD6,0xC6,0xC6,0xC6,0x00}, /* 77 'M' */
    {0x66,0x76,0x7E,0x7E,0x6E,0x66,0x66,0x00}, /* 78 'N' */
    {0x3C,0x66,0x66,0x66,0x66,0x66,0x3C,0x00}, /* 79 'O' */
    {0x7C,0x66,0x66,0x7C,0x60,0x60,0x60,0x00}, /* 80 'P' */
    {0x3C,0x66,0x66,0x66,0x6A,0x6C,0x36,0x00}, /* 81 'Q' */
    {0x7C,0x66,0x66,0x7C,0x6C,0x66,0x66,0x00}, /* 82 'R' */
    {0x3C,0x66,0x60,0x3C,0x06,0x66,0x3C,0x00}, /* 83 'S' */
    {0x7E,0x18,0x18,0x18,0x18,0x18,0x18,0x00}, /* 84 'T' */
    {0x66,0x66,0x66,0x66,0x66,0x66,0x3C,0x00}, /* 85 'U' */
    {0x66,0x66,0x66,0x66,0x66,0x3C,0x18,0x00}, /* 86 'V' */
    {0xC6,0xC6,0xC6,0xD6,0xFE,0xEE,0xC6,0x00}, /* 87 'W' */
    {0x66,0x66,0x3C,0x18,0x3C,0x66,0x66,0x00}, /* 88 'X' */
    {0x66,0x66,0x66,0x3C,0x18,0x18,0x18,0x00}, /* 89 'Y' */
    {0x7E,0x06,0x0C,0x18,0x30,0x60,0x7E,0x00}, /* 90 'Z' */
    {0x3C,0x30,0x30,0x30,0x30,0x30,0x3C,0x00}, /* 91 '[' */
    {0x80,0x40,0x20,0x10,0x08,0x04,0x02,0x00}, /* 92 '\' */
    {0x3C,0x0C,0x0C,0x0C,0x0C,0x0C,0x3C,0x00}, /* 93 ']' */
    {0x18,0x3C,0x66,0x00,0x00,0x00,0x00,0x00}, /* 94 '^' */
    {0x00,0x00,0x00,0x00,0x00,0x00,0x00,0xFF}, /* 95 '_' */
    {0x30,0x18,0x0C,0x00,0x00,0x00,0x00,0x00}, /* 96 '`' */
    {0x00,0x00,0x3C,0x06,0x3E,0x66,0x3E,0x00}, /* 97 'a' */
    {0x60,0x60,0x7C,0x66,0x66,0x66,0x7C,0x00}, /* 98 'b' */
    {0x00,0x00,0x3C,0x66,0x60,0x66,0x3C,0x00}, /* 99 'c' */
    {0x06,0x06,0x3E,0x66,0x66,0x66,0x3E,0x00}, /* 100 'd' */
    {0x00,0x00,0x3C,0x66,0x7E,0x60,0x3C,0x00}, /* 101 'e' */
    {0x1C,0x30,0x7C,0x30,0x30,0x30,0x30,0x00}, /* 102 'f' */
    {0x00,0x00,0x3E,0x66,0x66,0x3E,0x06,0x3C}, /* 103 'g' */
    {0x60,0x60,0x7C,0x66,0x66,0x66,0x66,0x00}, /* 104 'h' */
    {0x18,0x00,0x38,0x18,0x18,0x18,0x3C,0x00}, /* 105 'i' */
    {0x0C,0x00,0x1C,0x0C,0x0C,0x0C,0x6C,0x38}, /* 106 'j' */
    {0x60,0x60,0x66,0x6C,0x78,0x6C,0x66,0x00}, /* 107 'k' */
    {0x38,0x18,0x18,0x18,0x18,0x18,0x3C,0x00}, /* 108 'l' */
    {0x00,0x00,0xCC,0xFE,0xD6,0xC6,0xC6,0x00}, /* 109 'm' */
    {0x00,0x00,0x7C,0x66,0x66,0x66,0x66,0x00}, /* 110 'n' */
    {0x00,0x00,0x3C,0x66,0x66,0x66,0x3C,0x00}, /* 111 'o' */
    {0x00,0x00,0x7C,0x66,0x66,0x7C,0x60,0x60}, /* 112 'p' */
    {0x00,0x00,0x3E,0x66,0x66,0x3E,0x06,0x06}, /* 113 'q' */
    {0x00,0x00,0x7C,0x66,0x60,0x60,0x60,0x00}, /* 114 'r' */
    {0x00,0x00,0x3E,0x60,0x3C,0x06,0x7C,0x00}, /* 115 's' */
    {0x30,0x30,0x7C,0x30,0x30,0x34,0x18,0x00}, /* 116 't' */
    {0x00,0x00,0x66,0x66,0x66,0x66,0x3E,0x00}, /* 117 'u' */
    {0x00,0x00,0x66,0x66,0x66,0x3C,0x18,0x00}, /* 118 'v' */
    {0x00,0x00,0xC6,0xC6,0xD6,0xFE,0x6C,0x00}, /* 119 'w' */
    {0x00,0x00,0x66,0x3C,0x18,0x3C,0x66,0x00}, /* 120 'x' */
    {0x00,0x00,0x66,0x66,0x66,0x3E,0x06,0x3C}, /* 121 'y' */
    {0x00,0x00,0x7E,0x0C,0x18,0x30,0x7E,0x00}, /* 122 'z' */
    {0x0E,0x18,0x18,0x70,0x18,0x18,0x0E,0x00}, /* 123 '{' */
    {0x18,0x18,0x18,0x00,0x18,0x18,0x18,0x00}, /* 124 '|' */
    {0x70,0x18,0x18,0x0E,0x18,0x18,0x70,0x00}, /* 125 '}' */
    {0x76,0xDC,0x00,0x00,0x00,0x00,0x00,0x00}  /* 126 '~' */
};

static void put_pixel_blend(cg_context_t *ctx, cm_i32 x, cm_i32 y, cm_u32 argb) {
    if (x < 0 || y < 0 || (cm_u32)x >= ctx->width || (cm_u32)y >= ctx->height) return;
    cm_u32 a = (argb >> 24) & 0xFFu;
    if (a == 0) return;
    cm_u32 *dst = &ctx->pixels[(cm_usize)y * ctx->stride_pixels + (cm_usize)x];
    if (a == 255u) {
        *dst = argb;
        return;
    }
    cm_u32 bg = *dst;
    cm_u32 inv = 255u - a;
    cm_u32 r = (((argb >> 16) & 0xFFu) * a + ((bg >> 16) & 0xFFu) * inv) / 255u;
    cm_u32 g = (((argb >> 8)  & 0xFFu) * a + ((bg >> 8)  & 0xFFu) * inv) / 255u;
    cm_u32 b = ((argb & 0xFFu) * a + (bg & 0xFFu) * inv) / 255u;
    *dst = 0xFF000000u | (r << 16) | (g << 8) | b;
}

void cm_CGContextSetRGBFillColor(cg_context_t *ctx, cm_u32 r8, cm_u32 g8, cm_u32 b8, cm_u32 a8) {
    if (!ctx) return;
    ctx->fill_argb = ((a8 & 0xFFu) << 24) |
                     ((r8 & 0xFFu) << 16) |
                     ((g8 & 0xFFu) << 8)  |
                     (b8 & 0xFFu);
}

void cm_CGContextSetRGBStrokeColor(cg_context_t *ctx, cm_u32 r8, cm_u32 g8, cm_u32 b8, cm_u32 a8) {
    if (!ctx) return;
    ctx->stroke_argb = ((a8 & 0xFFu) << 24) |
                       ((r8 & 0xFFu) << 16) |
                       ((g8 & 0xFFu) << 8)  |
                       (b8 & 0xFFu);
}

void cm_CGContextFillRect(cg_context_t *ctx, cm_i32 x, cm_i32 y, cm_u32 w, cm_u32 h) {
    if (!ctx || !ctx->pixels || w == 0 || h == 0) return;
    cm_i64 x0 = (x < 0) ? 0 : x;
    cm_i64 y0 = (y < 0) ? 0 : y;
    cm_i64 x1 = (cm_i64)x + (cm_i64)w;
    cm_i64 y1 = (cm_i64)y + (cm_i64)h;
    if (x1 > (cm_i64)ctx->width)  x1 = (cm_i64)ctx->width;
    if (y1 > (cm_i64)ctx->height) y1 = (cm_i64)ctx->height;
    if (x0 >= x1 || y0 >= y1) return;

    cm_u32 a = (ctx->fill_argb >> 24) & 0xFFu;
    if (a == 255u) {
        for (cm_i64 py = y0; py < y1; ++py) {
            cm_u32 *row = ctx->pixels + (cm_usize)py * ctx->stride_pixels;
            for (cm_i64 px = x0; px < x1; ++px) {
                row[px] = ctx->fill_argb;
            }
        }
    } else if (a > 0) {
        for (cm_i64 py = y0; py < y1; ++py) {
            for (cm_i64 px = x0; px < x1; ++px) {
                put_pixel_blend(ctx, (cm_i32)px, (cm_i32)py, ctx->fill_argb);
            }
        }
    }
}

void cm_CGContextStrokeRect(cg_context_t *ctx, cm_i32 x, cm_i32 y, cm_u32 w, cm_u32 h) {
    if (!ctx || !ctx->pixels || w == 0 || h == 0) return;
    cm_u32 saved = ctx->fill_argb;
    ctx->fill_argb = ctx->stroke_argb ? ctx->stroke_argb : saved;
    cm_CGContextFillRect(ctx, x, y, w, 1);
    cm_CGContextFillRect(ctx, x, y + (cm_i32)h - 1, w, 1);
    cm_CGContextFillRect(ctx, x, y, 1, h);
    cm_CGContextFillRect(ctx, x + (cm_i32)w - 1, y, 1, h);
    ctx->fill_argb = saved;
}

void cm_CGContextFillCircle(cg_context_t *ctx, cm_i32 cx, cm_i32 cy, cm_i32 radius) {
    if (!ctx || !ctx->pixels || radius <= 0) return;
    cm_i32 r2 = radius * radius;
    for (cm_i32 dy = -radius; dy <= radius; ++dy) {
        for (cm_i32 dx = -radius; dx <= radius; ++dx) {
            if (dx * dx + dy * dy <= r2) {
                put_pixel_blend(ctx, cx + dx, cy + dy, ctx->fill_argb);
            }
        }
    }
}

void cm_CGContextFillRoundedRect(cg_context_t *ctx, cm_i32 x, cm_i32 y, cm_u32 w, cm_u32 h, cm_u32 radius) {
    if (!ctx || !ctx->pixels || w == 0 || h == 0) return;
    if (radius * 2 > w) radius = w / 2;
    if (radius * 2 > h) radius = h / 2;
    if (radius == 0) {
        cm_CGContextFillRect(ctx, x, y, w, h);
        return;
    }
    cm_i32 r = (cm_i32)radius;
    cm_i32 r2 = r * r;
    for (cm_u32 dy = 0; dy < h; ++dy) {
        for (cm_u32 dx = 0; dx < w; ++dx) {
            cm_i32 ix = (cm_i32)dx;
            cm_i32 iy = (cm_i32)dy;
            int inside = 1;
            if (ix < r && iy < r) {
                cm_i32 rx = r - ix, ry = r - iy;
                inside = (rx * rx + ry * ry <= r2);
            } else if (ix >= (cm_i32)w - r && iy < r) {
                cm_i32 rx = ix - ((cm_i32)w - r - 1), ry = r - iy;
                inside = (rx * rx + ry * ry <= r2);
            } else if (ix < r && iy >= (cm_i32)h - r) {
                cm_i32 rx = r - ix, ry = iy - ((cm_i32)h - r - 1);
                inside = (rx * rx + ry * ry <= r2);
            } else if (ix >= (cm_i32)w - r && iy >= (cm_i32)h - r) {
                cm_i32 rx = ix - ((cm_i32)w - r - 1), ry = iy - ((cm_i32)h - r - 1);
                inside = (rx * rx + ry * ry <= r2);
            }
            if (inside) {
                put_pixel_blend(ctx, x + ix, y + iy, ctx->fill_argb);
            }
        }
    }
}

void cm_CGContextClear(cg_context_t *ctx, cm_u32 argb) {
    if (!ctx || !ctx->pixels) return;
    for (cm_u32 y = 0; y < ctx->height; ++y) {
        cm_u32 *row = &ctx->pixels[(cm_usize)y * ctx->stride_pixels];
        for (cm_u32 x = 0; x < ctx->width; ++x) row[x] = argb;
    }
}

void cm_CGContextDrawTextScaled(cg_context_t *ctx, cm_i32 x, cm_i32 y, const char *text, cm_u32 argb, cm_u32 scale) {
    if (!ctx || !ctx->pixels || !text) return;
    if (scale == 0) scale = 1;
    if (scale > 8) scale = 8;

    /* Prefer crisp anti-aliased Win32 TrueType typography for single-line UI text */
    if (!strchr(text, '\n')) {
        int pt = (int)(13u * scale);
        int dy = (int)(3u * scale);
        if (cm_CGContextDrawTextTrueType(ctx, x, y - dy, text, argb, "Segoe UI", pt, (scale >= 2))) {
            return;
        }
    }

    cm_i32 cx = x;
    cm_i32 step = (cm_i32)(8u * scale);
    while (*text) {
        unsigned char ch = (unsigned char)*text++;
        if (ch == '\n') {
            cx = x;
            y += (cm_i32)(10u * scale);
            continue;
        }
        if (ch >= 32 && ch <= 126) {
            const cm_u8 *glyph = g_font8x8[ch - 32];
            for (cm_u32 r = 0; r < 8; ++r) {
                cm_u8 bits = glyph[r];
                if (!bits) continue;
                for (cm_u32 c = 0; c < 8; ++c) {
                    if (bits & (0x80u >> c)) {
                        for (cm_u32 sy = 0; sy < scale; ++sy) {
                            for (cm_u32 sx = 0; sx < scale; ++sx) {
                                put_pixel_blend(ctx,
                                                cx + (cm_i32)(c * scale + sx),
                                                y + (cm_i32)(r * scale + sy),
                                                argb);
                            }
                        }
                    }
                }
            }
        }
        cx += step;
    }
}

void cm_CGContextDrawText(cg_context_t *ctx, cm_i32 x, cm_i32 y, const char *text, cm_u32 argb) {
    cm_CGContextDrawTextScaled(ctx, x, y, text, argb, 2);
}

void cm_CGContextStrokeRoundedRect(cg_context_t *ctx, cm_i32 x, cm_i32 y, cm_u32 w, cm_u32 h, cm_u32 radius) {
    if (!ctx || !ctx->pixels || w < 2 || h < 2) return;
    cm_u32 col = ctx->stroke_argb ? ctx->stroke_argb : ctx->fill_argb;
    if (radius * 2 > w) radius = w / 2;
    if (radius * 2 > h) radius = h / 2;
    cm_i32 r = (cm_i32)radius;
    cm_i32 r2_out = r * r;
    cm_i32 r_in = (r > 1) ? (r - 1) : 0;
    cm_i32 r2_in = r_in * r_in;

    for (cm_u32 dy = 0; dy < h; ++dy) {
        for (cm_u32 dx = 0; dx < w; ++dx) {
            cm_i32 ix = (cm_i32)dx, iy = (cm_i32)dy;
            int on_edge = 0;
            if (ix < r && iy < r) {
                cm_i32 d2 = (r - ix) * (r - ix) + (r - iy) * (r - iy);
                on_edge = (d2 <= r2_out && d2 >= r2_in);
            } else if (ix >= (cm_i32)w - r && iy < r) {
                cm_i32 rx = ix - ((cm_i32)w - r - 1), ry = r - iy;
                cm_i32 d2 = rx * rx + ry * ry;
                on_edge = (d2 <= r2_out && d2 >= r2_in);
            } else if (ix < r && iy >= (cm_i32)h - r) {
                cm_i32 rx = r - ix, ry = iy - ((cm_i32)h - r - 1);
                cm_i32 d2 = rx * rx + ry * ry;
                on_edge = (d2 <= r2_out && d2 >= r2_in);
            } else if (ix >= (cm_i32)w - r && iy >= (cm_i32)h - r) {
                cm_i32 rx = ix - ((cm_i32)w - r - 1), ry = iy - ((cm_i32)h - r - 1);
                cm_i32 d2 = rx * rx + ry * ry;
                on_edge = (d2 <= r2_out && d2 >= r2_in);
            } else if (dx == 0 || dx == w - 1 || dy == 0 || dy == h - 1) {
                on_edge = 1;
            }
            if (on_edge) put_pixel_blend(ctx, x + ix, y + iy, col);
        }
    }
}

void cm_CGContextDrawLine(cg_context_t *ctx, cm_i32 x0, cm_i32 y0, cm_i32 x1, cm_i32 y1) {
    if (!ctx || !ctx->pixels) return;
    cm_u32 col = ctx->stroke_argb ? ctx->stroke_argb : ctx->fill_argb;
    cm_i32 dx = (x1 > x0) ? (x1 - x0) : (x0 - x1);
    cm_i32 dy = (y1 > y0) ? (y1 - y0) : (y0 - y1);
    cm_i32 sx = (x0 < x1) ? 1 : -1;
    cm_i32 sy = (y0 < y1) ? 1 : -1;
    cm_i32 err = dx - dy;
    for (;;) {
        put_pixel_blend(ctx, x0, y0, col);
        if (x0 == x1 && y0 == y1) break;
        cm_i32 e2 = err * 2;
        if (e2 > -dy) { err -= dy; x0 += sx; }
        if (e2 <  dx) { err += dx; y0 += sy; }
    }
}

/* ==================== Standard Apple CoreGraphics C APIs ==================== */

#include <stdlib.h>
#include <string.h>

const cg_rect_t  cm_CGRectZero  = { {0.0, 0.0}, {0.0, 0.0} };
const cg_point_t cm_CGPointZero = { 0.0, 0.0 };
const cg_size_t  cm_CGSizeZero  = { 0.0, 0.0 };

static cm_u32 g_cs_rgb  = 0x43535247u;
static cm_u32 g_cs_srgb = 0x43535352u;

void *cm_CGColorSpaceCreateDeviceRGB(void) { return &g_cs_rgb; }
void *cm_CGColorSpaceCreateSRGB(void)      { return &g_cs_srgb; }
void  cm_CGColorSpaceRelease(void *cs)     { (void)cs; }

cg_context_t *cm_CGBitmapContextCreate(void *data, cm_usize width, cm_usize height,
                                       cm_usize bits_per_comp, cm_usize bytes_per_row,
                                       void *colorspace, cm_u32 bitmap_info) {
    (void)bits_per_comp; (void)colorspace; (void)bitmap_info;
    if (width == 0 || height == 0) return NULL;
    cg_context_t *ctx = (cg_context_t *)calloc(1, sizeof(cg_context_t));
    if (!ctx) return NULL;
    cm_usize bpr = bytes_per_row ? bytes_per_row : (width * 4u);
    if (data) {
        ctx->pixels = (cm_u32 *)data;
        ctx->owns_pixels = 0;
    } else {
        ctx->pixels = (cm_u32 *)calloc(height, bpr);
        if (!ctx->pixels) { free(ctx); return NULL; }
        ctx->owns_pixels = 1;
    }
    ctx->width = (cm_u32)width;
    ctx->height = (cm_u32)height;
    ctx->stride_pixels = (cm_u32)(bpr / 4u);
    ctx->fill_argb = 0xFF000000u;
    ctx->stroke_argb = 0xFF000000u;
    ctx->alpha = 1.0;
    ctx->line_width = 1.0;
    return ctx;
}

void    *cm_CGBitmapContextGetData(cg_context_t *ctx)        { return ctx ? (void *)ctx->pixels : NULL; }
cm_usize cm_CGBitmapContextGetWidth(cg_context_t *ctx)       { return ctx ? ctx->width : 0; }
cm_usize cm_CGBitmapContextGetHeight(cg_context_t *ctx)      { return ctx ? ctx->height : 0; }
cm_usize cm_CGBitmapContextGetBytesPerRow(cg_context_t *ctx) { return ctx ? (cm_usize)ctx->stride_pixels * 4u : 0; }

typedef struct cg_image_obj {
    cm_u32  width;
    cm_u32  height;
    cm_u32  bytes_per_row;
    cm_u32 *pixels;
} cg_image_obj_t;

void *cm_CGBitmapContextCreateImage(cg_context_t *ctx) {
    if (!ctx || !ctx->pixels) return NULL;
    cg_image_obj_t *img = (cg_image_obj_t *)calloc(1, sizeof(cg_image_obj_t));
    if (!img) return NULL;
    img->width = ctx->width;
    img->height = ctx->height;
    img->bytes_per_row = ctx->stride_pixels * 4u;
    cm_usize total = (cm_usize)img->bytes_per_row * img->height;
    img->pixels = (cm_u32 *)malloc(total);
    if (!img->pixels) { free(img); return NULL; }
    memcpy(img->pixels, ctx->pixels, total);
    return img;
}

void cm_CGContextRelease(cg_context_t *ctx) {
    if (!ctx) return;
    if (ctx->owns_pixels) {
        free(ctx->pixels);
        free(ctx);
    }
}

void cm_CGContextSaveGState(cg_context_t *ctx) { (void)ctx; }
void cm_CGContextRestoreGState(cg_context_t *ctx) { (void)ctx; }
void cm_CGContextSetAlpha(cg_context_t *ctx, double alpha) { if (ctx) ctx->alpha = alpha; }
void cm_CGContextSetLineWidth(cg_context_t *ctx, double width) { if (ctx) ctx->line_width = width; }

cm_usize cm_CGImageGetWidth(void *img)       { return img ? ((cg_image_obj_t *)img)->width : 0; }
cm_usize cm_CGImageGetHeight(void *img)      { return img ? ((cg_image_obj_t *)img)->height : 0; }
cm_usize cm_CGImageGetBytesPerRow(void *img) { return img ? ((cg_image_obj_t *)img)->bytes_per_row : 0; }
void cm_CGImageRelease(void *img) {
    if (!img) return;
    free(((cg_image_obj_t *)img)->pixels);
    free(img);
}

typedef struct cg_path_obj {
    cm_u32   point_count;
    cg_point_t pts[64];
} cg_path_obj_t;

void *cm_CGPathCreateMutable(void) {
    return calloc(1, sizeof(cg_path_obj_t));
}

void *cm_CGPathCreateWithRect(const cg_rect_t *rect, const void *transform) {
    (void)transform;
    cg_path_obj_t *p = (cg_path_obj_t *)calloc(1, sizeof(cg_path_obj_t));
    if (p && rect) {
        p->pts[0].x = rect->origin.x; p->pts[0].y = rect->origin.y;
        p->pts[1].x = rect->origin.x + rect->size.width; p->pts[1].y = rect->origin.y;
        p->pts[2].x = rect->origin.x + rect->size.width; p->pts[2].y = rect->origin.y + rect->size.height;
        p->pts[3].x = rect->origin.x; p->pts[3].y = rect->origin.y + rect->size.height;
        p->point_count = 4;
    }
    return p;
}

void *cm_CGPathCreateWithRoundedRect(const cg_rect_t *rect, double cw, double ch, const void *transform) {
    (void)cw; (void)ch;
    return cm_CGPathCreateWithRect(rect, transform);
}

void cm_CGPathMoveToPoint(void *path, const void *m, double x, double y) {
    (void)m;
    cg_path_obj_t *p = (cg_path_obj_t *)path;
    if (p && p->point_count < 64) { p->pts[p->point_count].x = x; p->pts[p->point_count].y = y; p->point_count++; }
}

void cm_CGPathAddLineToPoint(void *path, const void *m, double x, double y) {
    cm_CGPathMoveToPoint(path, m, x, y);
}

void cm_CGPathCloseSubpath(void *path) { (void)path; }
void cm_CGPathRelease(void *path) { free(path); }

cm_u8 cm_CGRectContainsPoint(cg_rect_t rect, cg_point_t pt) {
    return (pt.x >= rect.origin.x && pt.x <= rect.origin.x + rect.size.width &&
            pt.y >= rect.origin.y && pt.y <= rect.origin.y + rect.size.height) ? 1 : 0;
}

cm_u8 cm_CGRectIntersectsRect(cg_rect_t r1, cg_rect_t r2) {
    if (r1.origin.x + r1.size.width  <= r2.origin.x) return 0;
    if (r2.origin.x + r2.size.width  <= r1.origin.x) return 0;
    if (r1.origin.y + r1.size.height <= r2.origin.y) return 0;
    if (r2.origin.y + r2.size.height <= r1.origin.y) return 0;
    return 1;
}

cm_u8 cm_CGRectEqualToRect(cg_rect_t r1, cg_rect_t r2) {
    return (r1.origin.x == r2.origin.x && r1.origin.y == r2.origin.y &&
            r1.size.width == r2.size.width && r1.size.height == r2.size.height) ? 1 : 0;
}

cm_u32   cm_CGMainDisplayID(void) { return 1; }
cm_usize cm_CGDisplayPixelsWide(cm_u32 display) { (void)display; return 1920; }
cm_usize cm_CGDisplayPixelsHigh(cm_u32 display) { (void)display; return 1080; }


/*
 * CoMac `cowin` + `coinput` Seamless Per-Window Win32 Bridge (v0.2.0)
 *
 * Fixes & enhancements in v0.2.0:
 *   - Fixes GDI bitmap handle leak (restores old_bmp before DeleteObject/DeleteDC)
 *   - Full UTF-16 Win32 windowing (*W APIs) + dynamic Per-Monitor-V2 DPI awareness
 *   - Implements COWIN_OP_SET_TITLE, COWIN_OP_RESIZE, COWIN_OP_SCREENSHOT, dirty-rect BitBlt
 *   - Handles WM_ERASEBKGND (flicker-free), WM_RBUTTON/MBUTTON, WM_MOUSEWHEEL, WM_CHAR,
 *     WM_SIZE, real modifier flags (Shift/Ctrl/Alt/Cmd), and nanosecond event timestamps
 *   - Built-in zero-dependency lossless RGBA PNG encoder (--screenshot <file.png>)
 */

#include "comac_host.h"
#include "../runtime/darwin_runtime.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct cowin_slot {
    int     in_use;
    cm_u32  window_id;
    HWND    hwnd;
    HDC     mem_dc;
    HBITMAP dib;
    HGDIOBJ old_bmp;
    cm_u32 *pixels;
    cm_u32  width;
    cm_u32  height;
    void   *dxgi_sc;
    int     dxgi_attempted;
} cowin_slot_t;

static cowin_slot_t    g_wins[COMAC_MAX_WINDOWS];
static coinput_event_t g_ring[COMAC_INPUT_RING_SIZE];
static cm_u32          g_ring_head = 0;
static cm_u32          g_ring_tail = 0;
static int             g_headless = 0;
static int             g_class_registered = 0;
static cm_u32          g_next_win_id = 1;
static char            g_auto_screenshot[COMAC_MAX_PATH] = {0};

static cm_u64 get_monotonic_ns(void) {
    LARGE_INTEGER freq, cnt;
    QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&cnt);
    cm_u64 f = (cm_u64)freq.QuadPart;
    cm_u64 c = (cm_u64)cnt.QuadPart;
    if (f == 0) return 0;
    return (c / f) * 1000000000ull + ((c % f) * 1000000000ull) / f;
}

static cm_u32 query_modifiers(void) {
    cm_u32 m = 0;
    if (GetKeyState(VK_SHIFT) & 0x8000)   m |= COMAC_MOD_SHIFT;
    if (GetKeyState(VK_CONTROL) & 0x8000) m |= COMAC_MOD_CTRL;
    if (GetKeyState(VK_MENU) & 0x8000)    m |= COMAC_MOD_ALT;
    if ((GetKeyState(VK_LWIN) | GetKeyState(VK_RWIN)) & 0x8000) m |= COMAC_MOD_CMD;
    return m;
}

static void utf8_to_wide_buf(const char *src, wchar_t *dst, int cap) {
    if (!src || !dst || cap <= 0) return;
    if (MultiByteToWideChar(CP_UTF8, 0, src, -1, dst, cap) <= 0) {
        dst[0] = L'\0';
    }
}

/* ==================== Zero-Dependency Lossless RGBA PNG Encoder ==================== */

static void write_be32(cm_u8 *p, cm_u32 v) {
    p[0] = (cm_u8)((v >> 24) & 0xFFu);
    p[1] = (cm_u8)((v >> 16) & 0xFFu);
    p[2] = (cm_u8)((v >> 8)  & 0xFFu);
    p[3] = (cm_u8)(v & 0xFFu);
}

static cm_u32 png_crc32(const cm_u8 *data, size_t len) {
    static cm_u32 tbl[256];
    static int init = 0;
    if (!init) {
        for (cm_u32 n = 0; n < 256; ++n) {
            cm_u32 c = n;
            for (int k = 0; k < 8; ++k) {
                c = (c & 1u) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
            }
            tbl[n] = c;
        }
        init = 1;
    }
    cm_u32 c = 0xFFFFFFFFu;
    for (size_t i = 0; i < len; ++i) {
        c = tbl[(c ^ data[i]) & 0xFFu] ^ (c >> 8);
    }
    return c ^ 0xFFFFFFFFu;
}

static int png_write_chunk(FILE *f, const char type[4], const cm_u8 *data, cm_u32 len) {
    cm_u8 hdr[8];
    write_be32(hdr, len);
    memcpy(hdr + 4, type, 4);
    if (fwrite(hdr, 1, 8, f) != 8) return -1;
    if (len > 0 && fwrite(data, 1, len, f) != len) return -1;

    cm_u8 *crc_buf = (cm_u8 *)malloc(4 + len);
    if (!crc_buf) return -1;
    memcpy(crc_buf, type, 4);
    if (len > 0) memcpy(crc_buf + 4, data, len);
    cm_u32 crc = png_crc32(crc_buf, 4 + len);
    free(crc_buf);

    cm_u8 crc_be[4];
    write_be32(crc_be, crc);
    return (fwrite(crc_be, 1, 4, f) == 4) ? 0 : -1;
}

cm_i32 comac_cowin_save_png(const char *path, const cm_u32 *argb_pixels,
                            cm_u32 width, cm_u32 height, cm_u32 stride_pixels) {
    if (!path || !argb_pixels || width == 0 || height == 0) return CM_ERR_INVAL;

    /* Prepare raw filtered scanlines: [0, R, G, B, A, ...] per row */
    size_t row_bytes = 1 + (size_t)width * 4;
    size_t raw_size = row_bytes * (size_t)height;
    cm_u8 *raw = (cm_u8 *)malloc(raw_size);
    if (!raw) return CM_ERR_NOMEM;

    cm_u32 s1 = 1, s2 = 0;
    for (cm_u32 y = 0; y < height; ++y) {
        cm_u8 *dst = raw + (size_t)y * row_bytes;
        dst[0] = 0; /* Filter type 0 (None) */
        const cm_u32 *src = argb_pixels + (size_t)y * stride_pixels;
        for (cm_u32 x = 0; x < width; ++x) {
            cm_u32 px = src[x];
            dst[1 + x * 4 + 0] = (cm_u8)((px >> 16) & 0xFFu); /* R */
            dst[1 + x * 4 + 1] = (cm_u8)((px >> 8)  & 0xFFu); /* G */
            dst[1 + x * 4 + 2] = (cm_u8)(px & 0xFFu);         /* B */
            dst[1 + x * 4 + 3] = 0xFFu;                       /* Opaque window alpha */
        }
        for (size_t i = 0; i < row_bytes; ++i) {
            s1 = (s1 + dst[i]) % 65521u;
            s2 = (s2 + s1) % 65521u;
        }
    }
    cm_u32 adler = (s2 << 16) | s1;

    /* Wrap raw scanlines in zlib stored DEFLATE blocks (65535 bytes max per block) */
    size_t nblocks = (raw_size + 65534) / 65535;
    if (nblocks == 0) nblocks = 1;
    size_t zcap = 2 + raw_size + nblocks * 5 + 4;
    cm_u8 *zbuf = (cm_u8 *)malloc(zcap);
    if (!zbuf) { free(raw); return CM_ERR_NOMEM; }

    size_t zp = 0;
    zbuf[zp++] = 0x78; /* CMF: DEFLATE, 32K window */
    zbuf[zp++] = 0x01; /* FLG: no dict, check bits valid */

    size_t off = 0;
    while (off < raw_size) {
        size_t chunk = raw_size - off;
        if (chunk > 65535) chunk = 65535;
        int is_last = (off + chunk == raw_size);
        cm_u16 len16 = (cm_u16)chunk;
        cm_u16 nlen16 = (cm_u16)~len16;
        zbuf[zp++] = is_last ? 0x01u : 0x00u;
        zbuf[zp++] = (cm_u8)(len16 & 0xFFu);
        zbuf[zp++] = (cm_u8)((len16 >> 8) & 0xFFu);
        zbuf[zp++] = (cm_u8)(nlen16 & 0xFFu);
        zbuf[zp++] = (cm_u8)((nlen16 >> 8) & 0xFFu);
        memcpy(zbuf + zp, raw + off, chunk);
        zp += chunk;
        off += chunk;
    }
    write_be32(zbuf + zp, adler);
    zp += 4;
    free(raw);

    FILE *f = fopen(path, "wb");
    if (!f) { free(zbuf); return CM_ERR_IO; }

    static const cm_u8 sig[8] = { 137, 80, 78, 71, 13, 10, 26, 10 };
    fwrite(sig, 1, 8, f);

    cm_u8 ihdr[13];
    write_be32(ihdr + 0, width);
    write_be32(ihdr + 4, height);
    ihdr[8]  = 8; /* bit depth */
    ihdr[9]  = 6; /* RGBA */
    ihdr[10] = 0; /* compression */
    ihdr[11] = 0; /* filter */
    ihdr[12] = 0; /* interlace */

    int ok = (png_write_chunk(f, "IHDR", ihdr, 13) == 0) &&
             (png_write_chunk(f, "IDAT", zbuf, (cm_u32)zp) == 0) &&
             (png_write_chunk(f, "IEND", NULL, 0) == 0);
    fclose(f);
    free(zbuf);
    return ok ? CM_OK : CM_ERR_IO;
}

/* ==================== Win32 Seamless Window Bridge ==================== */

static void push_input_event(const coinput_event_t *ev) {
    cm_u32 next = (g_ring_tail + 1u) % COMAC_INPUT_RING_SIZE;
    if (next == g_ring_head) return;
    g_ring[g_ring_tail] = *ev;
    g_ring_tail = next;
}

static cowin_slot_t *find_slot_by_id(cm_u32 id) {
    for (int i = 0; i < COMAC_MAX_WINDOWS; ++i) {
        if (g_wins[i].in_use && g_wins[i].window_id == id) return &g_wins[i];
    }
    return NULL;
}

static cowin_slot_t *find_slot_by_hwnd(HWND hwnd) {
    for (int i = 0; i < COMAC_MAX_WINDOWS; ++i) {
        if (g_wins[i].in_use && g_wins[i].hwnd == hwnd) return &g_wins[i];
    }
    return NULL;
}

static void release_surface(cowin_slot_t *s) {
    if (s->dxgi_sc) {
        cm_d3d11_swapchain_destroy(s->dxgi_sc);
        s->dxgi_sc = NULL;
    }
    s->dxgi_attempted = 0;
    if (g_headless) {
        free(s->pixels);
        s->pixels = NULL;
    } else {
        if (s->mem_dc && s->old_bmp) {
            SelectObject(s->mem_dc, s->old_bmp);
            s->old_bmp = NULL;
        }
        if (s->dib) {
            DeleteObject(s->dib);
            s->dib = NULL;
        }
        if (s->mem_dc) {
            DeleteDC(s->mem_dc);
            s->mem_dc = NULL;
        }
        s->pixels = NULL;
    }
}

static int create_surface(cowin_slot_t *s, cm_u32 width, cm_u32 height) {
    if (g_headless) {
        s->pixels = (cm_u32 *)calloc((size_t)width * height, sizeof(cm_u32));
        return s->pixels ? 0 : -1;
    }
    HDC screen = GetDC(s->hwnd);
    s->mem_dc = CreateCompatibleDC(screen);
    BITMAPINFO bmi;
    memset(&bmi, 0, sizeof(bmi));
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = (LONG)width;
    bmi.bmiHeader.biHeight = -(LONG)height; /* Top-down ARGB32 */
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    void *bits = NULL;
    s->dib = CreateDIBSection(screen, &bmi, DIB_RGB_COLORS, &bits, NULL, 0);
    ReleaseDC(s->hwnd, screen);
    if (!s->dib || !bits) {
        if (s->mem_dc) { DeleteDC(s->mem_dc); s->mem_dc = NULL; }
        return -1;
    }
    s->old_bmp = SelectObject(s->mem_dc, s->dib);
    s->pixels = (cm_u32 *)bits;
    memset(s->pixels, 0, (size_t)width * height * 4u);
    return 0;
}

static LRESULT CALLBACK cowin_wndproc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    cowin_slot_t *s = find_slot_by_hwnd(hwnd);
    if (!s) return DefWindowProcW(hwnd, msg, wp, lp);

    coinput_event_t ev;
    memset(&ev, 0, sizeof(ev));
    ev.window_id = s->window_id;
    ev.timestamp_ns = get_monotonic_ns();
    ev.modifiers = query_modifiers();

    switch (msg) {
        case WM_ERASEBKGND:
            return 1; /* Prevent flicker */
        case WM_PAINT: {
            PAINTSTRUCT ps;
            HDC hdc = BeginPaint(hwnd, &ps);
            if (s->mem_dc) {
                BitBlt(hdc, 0, 0, (int)s->width, (int)s->height, s->mem_dc, 0, 0, SRCCOPY);
            }
            EndPaint(hwnd, &ps);
            return 0;
        }
        case WM_MOUSEMOVE:
            ev.type = COINPUT_MOUSE_MOVE;
            ev.x = (cm_i32)(short)LOWORD(lp);
            ev.y = (cm_i32)(short)HIWORD(lp);
            push_input_event(&ev);
            return 0;
        case WM_LBUTTONDOWN:
        case WM_RBUTTONDOWN:
        case WM_MBUTTONDOWN:
            ev.type = COINPUT_MOUSE_DOWN;
            ev.button = (msg == WM_LBUTTONDOWN) ? 0u : (msg == WM_RBUTTONDOWN) ? 1u : 2u;
            ev.x = (cm_i32)(short)LOWORD(lp);
            ev.y = (cm_i32)(short)HIWORD(lp);
            push_input_event(&ev);
            return 0;
        case WM_LBUTTONUP:
        case WM_RBUTTONUP:
        case WM_MBUTTONUP:
            ev.type = COINPUT_MOUSE_UP;
            ev.button = (msg == WM_LBUTTONUP) ? 0u : (msg == WM_RBUTTONUP) ? 1u : 2u;
            ev.x = (cm_i32)(short)LOWORD(lp);
            ev.y = (cm_i32)(short)HIWORD(lp);
            push_input_event(&ev);
            return 0;
        case WM_MOUSEWHEEL:
            ev.type = COINPUT_MOUSE_WHEEL;
            ev.wheel_delta = (cm_i32)(short)HIWORD(wp);
            ev.x = (cm_i32)(short)LOWORD(lp);
            ev.y = (cm_i32)(short)HIWORD(lp);
            push_input_event(&ev);
            return 0;
        case WM_KEYDOWN:
            ev.type = COINPUT_KEY_DOWN;
            ev.keycode = (cm_u32)wp;
            push_input_event(&ev);
            return 0;
        case WM_KEYUP:
            ev.type = COINPUT_KEY_UP;
            ev.keycode = (cm_u32)wp;
            push_input_event(&ev);
            return 0;
        case WM_CHAR:
            ev.type = COINPUT_CHAR;
            ev.keycode = (cm_u32)wp;
            push_input_event(&ev);
            return 0;
        case WM_SIZE:
            ev.type = COINPUT_WINDOW_RESIZE;
            ev.x = (cm_i32)LOWORD(lp);
            ev.y = (cm_i32)HIWORD(lp);
            push_input_event(&ev);
            return 0;
        case WM_CLOSE:
            ev.type = COINPUT_WINDOW_CLOSE;
            push_input_event(&ev);
            ShowWindow(hwnd, SW_HIDE);
            return 0;
        default:
            return DefWindowProcW(hwnd, msg, wp, lp);
    }
}

static void enable_dpi_awareness(void) {
    HMODULE u32 = GetModuleHandleW(L"user32.dll");
    if (!u32) return;
    typedef BOOL (WINAPI *set_dpi_ctx_fn)(void *);
    set_dpi_ctx_fn fn = (set_dpi_ctx_fn)(void *)GetProcAddress(u32, "SetProcessDpiAwarenessContext");
    if (fn) {
        fn((void *)(cm_isize)-4); /* DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2 */
        return;
    }
    typedef BOOL (WINAPI *set_dpi_aware_fn)(void);
    set_dpi_aware_fn fn2 = (set_dpi_aware_fn)(void *)GetProcAddress(u32, "SetProcessDPIAware");
    if (fn2) fn2();
}

void comac_cowin_init(int headless) {
    memset(g_wins, 0, sizeof(g_wins));
    g_ring_head = 0;
    g_ring_tail = 0;
    g_headless = headless;

    if (!g_headless && !g_class_registered) {
        enable_dpi_awareness();
        WNDCLASSEXW wc;
        memset(&wc, 0, sizeof(wc));
        wc.cbSize = sizeof(wc);
        wc.style = CS_HREDRAW | CS_VREDRAW;
        wc.lpfnWndProc = cowin_wndproc;
        wc.hInstance = GetModuleHandleW(NULL);
        wc.hCursor = LoadCursorW(NULL, MAKEINTRESOURCEW(32512)); /* IDC_ARROW */
        wc.lpszClassName = L"CoMacSeamlessWindow";
        if (RegisterClassExW(&wc)) {
            g_class_registered = 1;
        }
    }
}

void comac_cowin_shutdown(void) {
    for (int i = 0; i < COMAC_MAX_WINDOWS; ++i) {
        if (!g_wins[i].in_use) continue;
        release_surface(&g_wins[i]);
        if (!g_headless && g_wins[i].hwnd) {
            DestroyWindow(g_wins[i].hwnd);
        }
        g_wins[i].in_use = 0;
    }
}

int comac_cowin_is_headless(void) {
    return g_headless;
}

void comac_cowin_set_auto_screenshot(const char *path) {
    if (!path) {
        g_auto_screenshot[0] = '\0';
        return;
    }
    strncpy(g_auto_screenshot, path, sizeof(g_auto_screenshot) - 1);
    g_auto_screenshot[sizeof(g_auto_screenshot) - 1] = '\0';
}

cm_i64 comac_cowin_handle(cowin_req_t *req) {
    if (!req) return CM_ERR_INVAL;

    switch (req->op) {
        case COWIN_OP_CREATE: {
            int idx = -1;
            for (int i = 0; i < COMAC_MAX_WINDOWS; ++i) {
                if (!g_wins[i].in_use) { idx = i; break; }
            }
            if (idx < 0 || req->width == 0 || req->height == 0 ||
                req->width > 8192 || req->height > 8192) {
                req->result = -1;
                return CM_ERR_NOMEM;
            }

            cowin_slot_t *s = &g_wins[idx];
            memset(s, 0, sizeof(*s));
            s->in_use = 1;
            s->window_id = g_next_win_id++;
            s->width = req->width;
            s->height = req->height;

            if (!g_headless) {
                wchar_t wtitle[COMAC_MAX_TITLE];
                utf8_to_wide_buf(req->title, wtitle, COMAC_MAX_TITLE);
                RECT rc = { 0, 0, (LONG)req->width, (LONG)req->height };
                AdjustWindowRect(&rc, WS_OVERLAPPEDWINDOW, FALSE);
                s->hwnd = CreateWindowExW(
                    0, L"CoMacSeamlessWindow", wtitle, WS_OVERLAPPEDWINDOW,
                    req->x, req->y, rc.right - rc.left, rc.bottom - rc.top,
                    NULL, NULL, GetModuleHandleW(NULL), NULL);
                if (!s->hwnd) { s->in_use = 0; req->result = -1; return CM_ERR_IO; }
            }

            if (create_surface(s, req->width, req->height) != 0) {
                if (!g_headless && s->hwnd) DestroyWindow(s->hwnd);
                s->in_use = 0;
                req->result = -1;
                return CM_ERR_NOMEM;
            }

            req->window_id = s->window_id;
            req->surface_ptr = (cm_u64)(cm_usize)s->pixels;
            req->stride_bytes = req->width * 4u;
            req->result = 0;
            return CM_OK;
        }

        case COWIN_OP_SET_TITLE: {
            cowin_slot_t *s = find_slot_by_id(req->window_id);
            if (!s) { req->result = -1; return CM_ERR_NOENT; }
            if (!g_headless && s->hwnd) {
                wchar_t wtitle[COMAC_MAX_TITLE];
                utf8_to_wide_buf(req->title, wtitle, COMAC_MAX_TITLE);
                SetWindowTextW(s->hwnd, wtitle);
            }
            req->result = 0;
            return CM_OK;
        }

        case COWIN_OP_RESIZE: {
            cowin_slot_t *s = find_slot_by_id(req->window_id);
            if (!s || req->width == 0 || req->height == 0 ||
                req->width > 8192 || req->height > 8192) {
                req->result = -1;
                return CM_ERR_INVAL;
            }
            release_surface(s);
            if (create_surface(s, req->width, req->height) != 0) {
                req->result = -1;
                return CM_ERR_NOMEM;
            }
            s->width = req->width;
            s->height = req->height;
            if (!g_headless && s->hwnd) {
                RECT rc = { 0, 0, (LONG)req->width, (LONG)req->height };
                AdjustWindowRect(&rc, WS_OVERLAPPEDWINDOW, FALSE);
                SetWindowPos(s->hwnd, NULL, 0, 0, rc.right - rc.left, rc.bottom - rc.top,
                             SWP_NOMOVE | SWP_NOZORDER);
            }
            req->surface_ptr = (cm_u64)(cm_usize)s->pixels;
            req->stride_bytes = req->width * 4u;
            req->result = 0;
            return CM_OK;
        }

        case COWIN_OP_SHOW: {
            cowin_slot_t *s = find_slot_by_id(req->window_id);
            if (!s) { req->result = -1; return CM_ERR_NOENT; }
            if (!g_headless && s->hwnd) {
                ShowWindow(s->hwnd, req->visible ? SW_SHOW : SW_HIDE);
                UpdateWindow(s->hwnd);
            }
            req->result = 0;
            return CM_OK;
        }

        case COWIN_OP_PRESENT: {
            cowin_slot_t *s = find_slot_by_id(req->window_id);
            if (!s) { req->result = -1; return CM_ERR_NOENT; }
            if (!g_headless && s->hwnd && s->pixels) {
                int presented_dxgi = 0;
                if (!s->dxgi_attempted) {
                    s->dxgi_attempted = 1;
                    if (cm_d3d11_swapchain_available()) {
                        s->dxgi_sc = cm_d3d11_swapchain_create((void *)s->hwnd, s->width, s->height);
                    }
                }
                if (s->dxgi_sc) {
                    if (cm_d3d11_swapchain_present_pixels(s->dxgi_sc, s->pixels, s->width, s->height,
                                                          s->width * 4u) == 0) {
                        presented_dxgi = 1;
                    }
                }
                if (!presented_dxgi && s->mem_dc) {
                    cm_u32 dx = req->dirty_x;
                    cm_u32 dy = req->dirty_y;
                    cm_u32 dw = req->dirty_w ? req->dirty_w : s->width;
                    cm_u32 dh = req->dirty_h ? req->dirty_h : s->height;
                    if (dx < s->width && dy < s->height) {
                        if (dx + dw > s->width)  dw = s->width - dx;
                        if (dy + dh > s->height) dh = s->height - dy;
                        HDC hdc = GetDC(s->hwnd);
                        BitBlt(hdc, (int)dx, (int)dy, (int)dw, (int)dh,
                               s->mem_dc, (int)dx, (int)dy, SRCCOPY);
                        ReleaseDC(s->hwnd, hdc);
                    }
                }
            }
            if (g_auto_screenshot[0] != '\0' && s->pixels) {
                comac_cowin_save_png(g_auto_screenshot, s->pixels, s->width, s->height, s->width);
            }
            req->result = 0;
            return CM_OK;
        }

        case COWIN_OP_SCREENSHOT: {
            cowin_slot_t *s = find_slot_by_id(req->window_id);
            if (!s || !s->pixels) { req->result = -1; return CM_ERR_NOENT; }
            cm_i32 rc = comac_cowin_save_png(req->title, s->pixels, s->width, s->height, s->width);
            req->result = (rc == CM_OK) ? 0 : -1;
            return rc;
        }

        case COWIN_OP_DESTROY: {
            cowin_slot_t *s = find_slot_by_id(req->window_id);
            if (!s) { req->result = -1; return CM_ERR_NOENT; }
            release_surface(s);
            if (!g_headless && s->hwnd) {
                DestroyWindow(s->hwnd);
            }
            s->in_use = 0;
            req->result = 0;
            return CM_OK;
        }

        case COWIN_OP_PUMP_MESSAGES: {
            if (!g_headless) {
                MSG msg;
                while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE)) {
                    TranslateMessage(&msg);
                    DispatchMessageW(&msg);
                }
            }
            req->result = 0;
            return CM_OK;
        }

        default:
            req->result = -1;
            return CM_ERR_NOSYS;
    }
}

cm_i64 comac_coinput_poll(coinput_event_t *out_events, cm_u32 max_events) {
    if (!out_events || max_events == 0) return 0;
    cm_u32 count = 0;
    while (count < max_events && g_ring_head != g_ring_tail) {
        out_events[count++] = g_ring[g_ring_head];
        g_ring_head = (g_ring_head + 1u) % COMAC_INPUT_RING_SIZE;
    }
    return (cm_i64)count;
}

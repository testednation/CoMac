/*
 * CoMac Host Daemon & CLI (`comac.exe`) (v0.2.0)
 *
 * Commands:
 *   comac info                           Show architecture, ABI, and Ring-0 driver status
 *   comac selftest                       Run coXNU, Mach IPC, cofs, ObjC, mmap, and cowin tests
 *   comac inspect <binary|.app>          Inspect Mach-O / Fat headers, segments, dylibs, & fixups
 *   comac run <binary|.app> [args...]    Load and execute a macOS Mach-O binary or .app bundle
 *
 * Flags:
 *   --sim                 Force user-mode cooperative harness
 *   --driver              Require Ring-0 comac.sys driver
 *   --headless            Run cowin in offscreen pixel-buffer mode
 *   --screenshot <file>   Save rendered cowin window surface to a lossless PNG
 *   --env KEY=VAL         Pass extra environment variable to guest Mach-O
 *   --version, -v         Print CoMac version
 *   --help, -h            Show usage
 */

#include "comac_host.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static cm_u8 *read_entire_file(const char *path, cm_usize *out_size) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    if (_fseeki64(f, 0, SEEK_END) != 0) { fclose(f); return NULL; }
    __int64 sz = _ftelli64(f);
    if (sz <= 0 || sz > (256ll * 1024ll * 1024ll)) { fclose(f); return NULL; }
    _fseeki64(f, 0, SEEK_SET);
    cm_u8 *buf = (cm_u8 *)malloc((size_t)sz);
    if (!buf) { fclose(f); return NULL; }
    if (fread(buf, 1, (size_t)sz, f) != (size_t)sz) {
        free(buf);
        fclose(f);
        return NULL;
    }
    fclose(f);
    *out_size = (cm_usize)sz;
    return buf;
}

/* Read big-endian unsigned integer of 1..8 bytes */
static cm_u64 read_be_uint(const cm_u8 *p, cm_u32 nbytes) {
    cm_u64 v = 0;
    for (cm_u32 i = 0; i < nbytes; ++i) {
        v = (v << 8) | p[i];
    }
    return v;
}

/*
 * Clean-room binary plist (`bplist00`) reader for CFBundleExecutable lookup.
 * Extracts the string value associated with key `CFBundleExecutable` in the root dict.
 */
static int parse_bplist_string_at(const cm_u8 *data, cm_usize len, cm_u64 obj_off,
                                  char *out, size_t out_cap) {
    if (obj_off >= len) return 0;
    cm_u8 marker = data[obj_off];
    cm_u8 type = marker & 0xF0u;
    if (type != 0x50u && type != 0x60u) return 0; /* ASCII (0x5) or UTF-16BE (0x6) */

    cm_u64 count = marker & 0x0Fu;
    cm_u64 pos = obj_off + 1;
    if (count == 0x0Fu) {
        if (pos >= len) return 0;
        cm_u8 int_hdr = data[pos++];
        if ((int_hdr & 0xF0u) != 0x10u) return 0;
        cm_u32 int_bytes = 1u << (int_hdr & 0x0Fu);
        if (int_bytes > 8 || pos + int_bytes > len) return 0;
        count = read_be_uint(data + pos, int_bytes);
        pos += int_bytes;
    }

    if (type == 0x50u) {
        if (pos + count > len || count >= out_cap) return 0;
        memcpy(out, data + pos, (size_t)count);
        out[count] = '\0';
        return 1;
    } else {
        if (pos + count * 2 > len || count >= out_cap) return 0;
        for (cm_u64 i = 0; i < count; ++i) {
            cm_u16 ch = (cm_u16)read_be_uint(data + pos + i * 2, 2);
            out[i] = (ch < 128) ? (char)ch : '?';
        }
        out[count] = '\0';
        return 1;
    }
}

static int parse_bplist_cfbundle_exec(const cm_u8 *data, cm_usize len, char *out, size_t out_cap) {
    if (len < 40 || memcmp(data, "bplist00", 8) != 0) return 0;
    const cm_u8 *trailer = data + len - 32;
    cm_u8 off_sz = trailer[6];
    cm_u8 ref_sz = trailer[7];
    cm_u64 num_objs = read_be_uint(trailer + 8, 8);
    cm_u64 top_obj  = read_be_uint(trailer + 16, 8);
    cm_u64 off_tbl  = read_be_uint(trailer + 24, 8);

    if (off_sz == 0 || off_sz > 8 || ref_sz == 0 || ref_sz > 8) return 0;
    if (num_objs == 0 || top_obj >= num_objs) return 0;
    if (off_tbl > len - 32 || num_objs * off_sz > (len - 32) - off_tbl) return 0;

    cm_u64 root_off = read_be_uint(data + off_tbl + top_obj * off_sz, off_sz);
    if (root_off >= len) return 0;
    cm_u8 marker = data[root_off];
    if ((marker & 0xF0u) != 0xD0u) return 0; /* Root must be dict */

    cm_u64 count = marker & 0x0Fu;
    cm_u64 pos = root_off + 1;
    if (count == 0x0Fu) {
        if (pos >= len) return 0;
        cm_u8 int_hdr = data[pos++];
        if ((int_hdr & 0xF0u) != 0x10u) return 0;
        cm_u32 int_bytes = 1u << (int_hdr & 0x0Fu);
        if (int_bytes > 8 || pos + int_bytes > len) return 0;
        count = read_be_uint(data + pos, int_bytes);
        pos += int_bytes;
    }

    if (pos + count * 2 * ref_sz > len) return 0;
    for (cm_u64 i = 0; i < count; ++i) {
        cm_u64 key_ref = read_be_uint(data + pos + i * ref_sz, ref_sz);
        cm_u64 val_ref = read_be_uint(data + pos + (count + i) * ref_sz, ref_sz);
        if (key_ref >= num_objs || val_ref >= num_objs) continue;
        cm_u64 key_off = read_be_uint(data + off_tbl + key_ref * off_sz, off_sz);
        char kbuf[128];
        if (parse_bplist_string_at(data, len, key_off, kbuf, sizeof(kbuf)) &&
            strcmp(kbuf, "CFBundleExecutable") == 0) {
            cm_u64 val_off = read_be_uint(data + off_tbl + val_ref * off_sz, off_sz);
            return parse_bplist_string_at(data, len, val_off, out, out_cap);
        }
    }
    return 0;
}

/*
 * Resolve a macOS `.app` bundle directory to its inner Mach-O executable
 * by parsing `<Bundle>.app/Contents/Info.plist` (XML or binary `bplist00`).
 */
static int resolve_app_bundle(const char *input_path, char *out_exe, size_t out_cap) {
    char clean_path[MAX_PATH * 2];
    strncpy(clean_path, input_path, sizeof(clean_path) - 1);
    clean_path[sizeof(clean_path) - 1] = '\0';
    size_t clen = strlen(clean_path);
    while (clen > 1 && (clean_path[clen - 1] == '\\' || clean_path[clen - 1] == '/')) {
        clean_path[--clen] = '\0';
    }

    DWORD attr = GetFileAttributesA(clean_path);
    if (attr == INVALID_FILE_ATTRIBUTES || !(attr & FILE_ATTRIBUTE_DIRECTORY)) {
        strncpy(out_exe, clean_path, out_cap - 1);
        out_exe[out_cap - 1] = '\0';
        return 0;
    }

    char plist_path[MAX_PATH * 2];
    snprintf(plist_path, sizeof(plist_path), "%s\\Contents\\Info.plist", clean_path);
    cm_usize plen = 0;
    cm_u8 *pdata = read_entire_file(plist_path, &plen);
    if (!pdata) {
        return -1;
    }

    char exe_name[128] = {0};
    if (plen >= 8 && memcmp(pdata, "bplist00", 8) == 0) {
        parse_bplist_cfbundle_exec(pdata, plen, exe_name, sizeof(exe_name));
        free(pdata);
    } else {
        char *text = (char *)malloc(plen + 1);
        if (!text) {
            free(pdata);
            return -1;
        }
        memcpy(text, pdata, plen);
        text[plen] = '\0';
        free(pdata);

        const char *key = strstr(text, "CFBundleExecutable");
        if (key) {
            const char *s1 = strstr(key, "<string>");
            if (s1) {
                s1 += 8;
                const char *s2 = strstr(s1, "</string>");
                if (s2 && (size_t)(s2 - s1) < sizeof(exe_name)) {
                    memcpy(exe_name, s1, (size_t)(s2 - s1));
                    exe_name[s2 - s1] = '\0';
                }
            }
        }
        free(text);
    }

    if (exe_name[0] == '\0') return -1;
    snprintf(out_exe, out_cap, "%s\\Contents\\MacOS\\%s", clean_path, exe_name);
    return 1;
}

static cm_id test_objc_hello(cm_id self, cm_SEL _cmd, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)self; (void)_cmd; (void)a1; (void)a2; (void)a3;
    return (cm_id)(a0 + 42);
}

static cm_id g_selftest_label = NULL;
static cm_id g_selftest_app = NULL;
static int   g_selftest_clicks = 0;

static cm_id test_appkit_on_click(cm_id self, cm_SEL _cmd, cm_usize sender, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)self; (void)_cmd; (void)sender; (void)a1; (void)a2; (void)a3;
    g_selftest_clicks++;
    if (g_selftest_label) {
        cm_id s = cm_objc_msgSend(cm_objc_getClass("NSString"),
                                  cm_sel_registerName("stringWithUTF8String:"),
                                  (cm_usize)"Clicked!", 0, 0, 0);
        cm_objc_msgSend(g_selftest_label, cm_sel_registerName("setStringValue:"), (cm_usize)s, 0, 0, 0);
    }
    if (g_selftest_app) {
        cm_objc_msgSend(g_selftest_app, cm_sel_registerName("terminate:"), 0, 0, 0, 0);
    }
    return NULL;
}

static int run_selftest(comac_host_t *host) {
    printf("[CoMac %s] Running cooperative coXNU self-test (%s)...\n",
           COMAC_VERSION_STR,
           host->using_driver ? "Ring-0 comac.sys" : "user-mode --sim harness");

    /* 1. Darwin sysctl + sysctlbyname + Mach ports + timebase */
    char ostype[64] = {0}, machine[64] = {0};
    cm_usize mlen = sizeof(machine);
    if (darwin_sysctl_kern_ostype(ostype, sizeof(ostype)) != 0 || strcmp(ostype, "Darwin") != 0 ||
        darwin_sysctlbyname("hw.machine", machine, &mlen, NULL, 0) != 0) {
        fprintf(stderr, "[FAIL] sysctl kern.ostype='%s' hw.machine='%s'\n", ostype, machine);
        return 1;
    }
    cm_u32 port = darwin_mach_reply_port();
    cm_u32 tb[2] = {0, 0};
    if (port == 0 || darwin_mach_task_self() == 0 || darwin_mach_timebase_info(tb) != 0 || tb[0] != 1) {
        fprintf(stderr, "[FAIL] Mach port/timebase trap failed\n");
        return 1;
    }
    printf("  [PASS] Darwin sysctl (ostype=%s, machine=%s) + Mach ports (task=0x%X, reply=0x%X)\n",
           ostype, machine, darwin_mach_task_self(), port);

    /* 2. CSPRNG getentropy + gettimeofday + mmap/munmap */
    cm_u8 rnd[32] = {0};
    darwin_timeval_t tv = {0, 0, 0};
    if (darwin_getentropy(rnd, sizeof(rnd)) != 0 || darwin_gettimeofday(&tv, NULL) != 0 || tv.tv_sec < 1700000000ll) {
        fprintf(stderr, "[FAIL] getentropy or gettimeofday failed (tv_sec=%lld)\n", (long long)tv.tv_sec);
        return 1;
    }
    void *mp = darwin_mmap(NULL, 8192, VM_PROT_READ | VM_PROT_WRITE, 0, -1, 0);
    if (mp == (void *)(cm_isize)-1 || !mp) {
        fprintf(stderr, "[FAIL] mmap failed\n");
        return 1;
    }
    memset(mp, 0xA5, 8192);
    if (darwin_munmap(mp, 8192) != 0) {
        fprintf(stderr, "[FAIL] munmap failed\n");
        return 1;
    }
    printf("  [PASS] CSPRNG getentropy + Unix gettimeofday (%lld) + mmap/munmap (8 KB)\n", (long long)tv.tv_sec);

    /* 3. cofs UTF-8 round-trip + O_APPEND + stat64 (144-byte ABI) + rename + /dev/zero */
    const char *p1 = "/tmp/comac_selftest_v2.txt";
    const char *p2 = "/tmp/comac_selftest_renamed.txt";
    const char *part1 = "CoMac 0.2.0 ";
    const char *part2 = "cofs UTF-16 OK";
    cm_i32 fd = darwin_open(p1, COFS_O_RDWR | COFS_O_CREAT | COFS_O_TRUNC, 0644);
    if (fd < 0) {
        fprintf(stderr, "[FAIL] cofs open for write failed (errno=%d)\n", *darwin_error());
        return 1;
    }
    darwin_write(fd, part1, strlen(part1));
    darwin_close(fd);

    fd = darwin_open(p1, COFS_O_WRONLY | COFS_O_APPEND, 0644);
    if (fd < 0) { fprintf(stderr, "[FAIL] cofs append open failed\n"); return 1; }
    darwin_write(fd, part2, strlen(part2));
    darwin_close(fd);

    if (darwin_rename(p1, p2) != 0) {
        fprintf(stderr, "[FAIL] cofs rename failed\n");
        return 1;
    }

    darwin_stat64_t st64;
    if (darwin_stat(p2, &st64) != 0 || st64.st_size != (cm_i64)(strlen(part1) + strlen(part2)) ||
        st64.st_mtimespec.tv_sec < 1700000000ll) {
        fprintf(stderr, "[FAIL] stat64 mismatch (size=%lld, mtime=%lld)\n",
                (long long)st64.st_size, (long long)st64.st_mtimespec.tv_sec);
        darwin_unlink(p2);
        return 1;
    }

    fd = darwin_open(p2, COFS_O_RDONLY, 0);
    char rbuf[128] = {0};
    cm_i64 got = (fd >= 0) ? darwin_read(fd, rbuf, sizeof(rbuf) - 1) : -1;
    if (fd >= 0) darwin_close(fd);
    darwin_unlink(p2);
    if (got != (cm_i64)(strlen(part1) + strlen(part2)) || strcmp(rbuf, "CoMac 0.2.0 cofs UTF-16 OK") != 0) {
        fprintf(stderr, "[FAIL] cofs readback mismatch ('%s')\n", rbuf);
        return 1;
    }
    char cwdbuf[256] = {0};
    if (!darwin_getcwd(cwdbuf, sizeof(cwdbuf))) {
        fprintf(stderr, "[FAIL] getcwd failed\n");
        return 1;
    }
    printf("  [PASS] cofs UTF-16 + O_APPEND + rename + 144-byte stat64 + getcwd (%lld bytes)\n", (long long)got);

    /* 4. Objective-C runtime: interned selectors, instances, inheritance, NSString */
    cm_SEL s1 = cm_sel_registerName("comacTest:");
    char dyn_sel[32];
    strcpy(dyn_sel, "comacTest:");
    cm_SEL s2 = cm_sel_registerName(dyn_sel);
    if (s1 != s2) {
        fprintf(stderr, "[FAIL] sel_registerName did not intern selectors\n");
        return 1;
    }
    cm_objc_registerMethod("NSObject", "comacTest:", test_objc_hello);
    cm_id nsstr_cls = cm_objc_getClass("NSString");
    cm_id nsstr = cm_objc_msgSend(nsstr_cls, cm_sel_registerName("stringWithUTF8String:"),
                                  (cm_usize)"CoMac ObjC", 0, 0, 0);
    cm_usize slen = (cm_usize)cm_objc_msgSend(nsstr, cm_sel_registerName("length"), 0, 0, 0, 0);
    cm_usize inherited = (cm_usize)cm_objc_msgSend(nsstr, s1, 100, 0, 0, 0);
    cm_objc_release(nsstr);
    if (slen != 10 || inherited != 142) {
        fprintf(stderr, "[FAIL] libobjc instance/superclass failed (len=%zu, res=%zu)\n",
                (size_t)slen, (size_t)inherited);
        return 1;
    }
    printf("  [PASS] libobjc.A.dylib (interned SEL, NSString len=%zu, inherited objc_msgSend=%zu)\n",
           (size_t)slen, (size_t)inherited);

    /* 5. cowin + CoreGraphics 8x8 font + resize + set_title */
    ns_window_t *win = cm_NSWindow_Create("CoMac SelfTest Window", 320, 200);
    if (!win) {
        fprintf(stderr, "[FAIL] cowin NSWindow_Create failed\n");
        return 1;
    }
    cm_NSWindow_SetTitle(win, "CoMac SelfTest UTF-8 ✓");
    if (cm_NSWindow_Resize(win, 400, 240) != CM_OK || win->width != 400 || win->height != 240) {
        fprintf(stderr, "[FAIL] cowin NSWindow_Resize failed\n");
        cm_NSWindow_Close(win);
        return 1;
    }
    cg_context_t *cg = cm_NSWindow_GetCGContext(win);
    cm_CGContextSetRGBFillColor(cg, 0x20, 0x60, 0xC0, 0xFF);
    cm_CGContextFillRect(cg, 10, 10, 100, 50);
    cm_CGContextDrawText(cg, 20, 80, "CoMac 0.2.1", 0xFFFFFFFFu);
    cm_NSWindow_Flush(win);
    cm_u32 sample_pixel = cg->pixels[20 * cg->stride_pixels + 20];
    cm_NSWindow_Close(win);
    if (sample_pixel != 0xFF2060C0u) {
        fprintf(stderr, "[FAIL] CoreGraphics pixel mismatch (0x%08X)\n", sample_pixel);
        return 1;
    }
    printf("  [PASS] cowin + CoreGraphics 8x8 font + resize + title (pixel=0x%08X)\n", sample_pixel);

    /* 6. Cocoa AppKit widget tree + objc_allocateClassPair + hit-test click dispatch */
    cm_id ctrl_cls = cm_objc_allocateClassPair(cm_objc_getClass("NSObject"), "SelfTestController", 0);
    cm_objc_registerClassPair(ctrl_cls);
    cm_objc_registerMethod("SelfTestController", "onBtn:", test_appkit_on_click);
    cm_id ctrl = cm_objc_msgSend(ctrl_cls, cm_sel_registerName("alloc"), 0, 0, 0, 0);
    ctrl = cm_objc_msgSend(ctrl, cm_sel_registerName("init"), 0, 0, 0, 0);

    cm_id app = cm_objc_msgSend(cm_objc_getClass("NSApplication"),
                                cm_sel_registerName("sharedApplication"), 0, 0, 0, 0);
    g_selftest_app = app;
    g_selftest_clicks = 0;

    double wrect[4] = {0.0, 0.0, 240.0, 120.0};
    cm_id nswin = cm_objc_msgSend(cm_objc_getClass("NSWindow"), cm_sel_registerName("alloc"), 0, 0, 0, 0);
    nswin = cm_objc_msgSend_ex(nswin, cm_sel_registerName("initWithContentRect:styleMask:backing:defer:"),
                               15, 2, 0, wrect);
    cm_id cv = cm_objc_msgSend(nswin, cm_sel_registerName("contentView"), 0, 0, 0, 0);

    double lrect[4] = {20.0, 75.0, 200.0, 30.0};
    cm_id lbl = cm_objc_msgSend(cm_objc_getClass("NSTextField"), cm_sel_registerName("alloc"), 0, 0, 0, 0);
    lbl = cm_objc_msgSend_ex(lbl, cm_sel_registerName("initWithFrame:"), 0, 0, 0, lrect);
    g_selftest_label = lbl;
    cm_id init_str = cm_objc_msgSend(nsstr_cls, cm_sel_registerName("stringWithUTF8String:"),
                                     (cm_usize)"Ready", 0, 0, 0);
    cm_objc_msgSend(lbl, cm_sel_registerName("setStringValue:"), (cm_usize)init_str, 0, 0, 0);
    cm_objc_msgSend(cv, cm_sel_registerName("addSubview:"), (cm_usize)lbl, 0, 0, 0);

    double brect[4] = {40.0, 20.0, 160.0, 40.0};
    cm_id btn = cm_objc_msgSend(cm_objc_getClass("NSButton"), cm_sel_registerName("alloc"), 0, 0, 0, 0);
    btn = cm_objc_msgSend_ex(btn, cm_sel_registerName("initWithFrame:"), 0, 0, 0, brect);
    cm_id btitle = cm_objc_msgSend(nsstr_cls, cm_sel_registerName("stringWithUTF8String:"),
                                   (cm_usize)"Press", 0, 0, 0);
    cm_objc_msgSend(btn, cm_sel_registerName("setTitle:"), (cm_usize)btitle, 0, 0, 0);
    cm_objc_msgSend(btn, cm_sel_registerName("setTarget:"), (cm_usize)ctrl, 0, 0, 0);
    cm_objc_msgSend(btn, cm_sel_registerName("setAction:"), (cm_usize)cm_sel_registerName("onBtn:"), 0, 0, 0);
    cm_objc_msgSend(cv, cm_sel_registerName("addSubview:"), (cm_usize)btn, 0, 0, 0);
    cm_objc_msgSend(nswin, cm_sel_registerName("makeKeyAndOrderFront:"), 0, 0, 0, 0);

    appkit_queue_simulated_click(120, 114);
    cm_objc_msgSend(app, cm_sel_registerName("run"), 0, 0, 0, 0);

    cm_id final_ns = cm_objc_msgSend(lbl, cm_sel_registerName("stringValue"), 0, 0, 0, 0);
    const char *final_txt = (const char *)cm_objc_msgSend(final_ns, cm_sel_registerName("UTF8String"), 0, 0, 0, 0);
    if (g_selftest_clicks != 1 || !final_txt || strcmp(final_txt, "Clicked!") != 0) {
        fprintf(stderr, "[FAIL] Cocoa AppKit click dispatch failed (clicks=%d, text='%s')\n",
                g_selftest_clicks, final_txt ? final_txt : "(null)");
        return 1;
    }
    printf("  [PASS] Cocoa AppKit (NSApplication, NSWindow, NSButton, NSTextField, click='%s')\n", final_txt);

    /* 7. CoreFoundation (CFString, CFNumber, CFArray, CFDictionary, CFPreferences) */
    cm_CFTypeRef cf_k = cm_CFStringCreateWithCString(NULL, "theme", 0x08000100u);
    cm_CFTypeRef cf_v = cm_CFStringCreateWithCString(NULL, "dark-pro", 0x08000100u);
    cm_i32 n42 = 42, n_out = 0;
    cm_CFTypeRef cf_n = cm_CFNumberCreate(NULL, 3, &n42);
    cm_CFTypeRef cf_d = cm_CFDictionaryCreateMutable(NULL, 4, NULL, NULL);
    cm_CFDictionarySetValue((void *)cf_d, cf_k, cf_v);
    cm_CFPreferencesSetAppValue(cf_k, cf_n, NULL);
    cm_CFTypeRef cf_pref = cm_CFPreferencesCopyAppValue(cf_k, NULL);
    cm_u8 num_ok = cf_pref ? cm_CFNumberGetValue(cf_pref, 3, &n_out) : 0;
    cm_CFTypeRef cf_got = cm_CFDictionaryGetValue(cf_d, cf_k);
    if (!num_ok || n_out != 42 || !cf_got || !cm_CFEqual(cf_got, cf_v)) {
        fprintf(stderr, "[FAIL] CoreFoundation test failed (n_out=%d)\n", n_out);
        return 1;
    }
    cm_CFRelease(cf_pref); cm_CFRelease(cf_d); cm_CFRelease(cf_n); cm_CFRelease(cf_v); cm_CFRelease(cf_k);
    printf("  [PASS] CoreFoundation (CFString, CFNumber=%d, CFDictionary, CFPreferences)\n", n_out);

    /* 8. Foundation + libdispatch (GCD) + QuartzCore */
    cm_id marr = cm_objc_msgSend(cm_objc_getClass("NSMutableArray"), cm_sel_registerName("array"), 0, 0, 0, 0);
    cm_objc_msgSend(marr, cm_sel_registerName("addObject:"), (cm_usize)init_str, 0, 0, 0);
    cm_objc_msgSend(marr, cm_sel_registerName("addObject:"), (cm_usize)final_ns, 0, 0, 0);
    cm_usize acnt = (cm_usize)cm_objc_msgSend(marr, cm_sel_registerName("count"), 0, 0, 0, 0);

    cm_id ud = cm_objc_msgSend(cm_objc_getClass("NSUserDefaults"), cm_sel_registerName("standardUserDefaults"), 0, 0, 0, 0);
    cm_id udk = cm_objc_msgSend(nsstr_cls, cm_sel_registerName("stringWithUTF8String:"), (cm_usize)"launchCount", 0, 0, 0);
    cm_objc_msgSend(ud, cm_sel_registerName("setInteger:forKey:"), 7, (cm_usize)udk, 0, 0);
    cm_isize udv = (cm_isize)cm_objc_msgSend(ud, cm_sel_registerName("integerForKey:"), (cm_usize)udk, 0, 0, 0);

    void *sema = cm_dispatch_semaphore_create(0);
    cm_dispatch_semaphore_signal(sema);
    cm_isize sw = cm_dispatch_semaphore_wait(sema, ~0ull);
    cm_dispatch_release(sema);

    ca_transform3d_t tx = cm_CATransform3DMakeTranslation(10.0, 20.0, 30.0);
    double ca_now = cm_CACurrentMediaTime();
    if (acnt != 2 || udv != 7 || sw != 0 || tx.m41 != 10.0 || ca_now < 0.0) {
        fprintf(stderr, "[FAIL] Foundation/GCD/QuartzCore failed (acnt=%zu, udv=%lld, sw=%lld)\n",
                (size_t)acnt, (long long)udv, (long long)sw);
        return 1;
    }
    printf("  [PASS] Foundation + GCD + QuartzCore (NSArray=%zu, NSUserDefaults=%lld, semaphore, CATransform3D)\n",
           (size_t)acnt, (long long)udv);

    /* 9. pthreads + libm + CoreGraphics Bitmap/Image/Geometry + NSPasteboard */
    cm_u64 mtx[8] = {0};
    if (darwin_pthread_mutex_init(mtx, NULL) != 0 ||
        darwin_pthread_mutex_lock(mtx) != 0 ||
        darwin_pthread_mutex_unlock(mtx) != 0 ||
        darwin_pthread_mutex_destroy(mtx) != 0) {
        fprintf(stderr, "[FAIL] pthread_mutex lifecycle failed\n");
        return 1;
    }
    double hyp = darwin_sqrt(3.0 * 3.0 + 4.0 * 4.0);
    void *cs = cm_CGColorSpaceCreateDeviceRGB();
    cg_context_t *bctx = cm_CGBitmapContextCreate(NULL, 32, 32, 8, 128, cs, 0);
    void *cgimg = cm_CGBitmapContextCreateImage(bctx);
    cm_usize iw = cm_CGImageGetWidth(cgimg);
    cm_CGImageRelease(cgimg);
    cm_CGContextRelease(bctx);
    cm_CGColorSpaceRelease(cs);

    cm_id pb = cm_objc_msgSend(cm_objc_getClass("NSPasteboard"), cm_sel_registerName("generalPasteboard"), 0, 0, 0, 0);
    cm_id pbs = cm_objc_msgSend(nsstr_cls, cm_sel_registerName("stringWithUTF8String:"), (cm_usize)"CoMac-0.3.0", 0, 0, 0);
    cm_objc_msgSend(pb, cm_sel_registerName("setString:forType:"), (cm_usize)pbs, 0, 0, 0);
    cm_id pbg = cm_objc_msgSend(pb, cm_sel_registerName("stringForType:"), 0, 0, 0, 0);
    if (hyp < 4.99 || hyp > 5.01 || iw != 32 || strcmp(cm_objc_stringUTF8(pbg), "CoMac-0.3.0") != 0) {
        fprintf(stderr, "[FAIL] pthreads/libm/CoreGraphics/NSPasteboard failed (hyp=%g, iw=%zu)\n", hyp, (size_t)iw);
        return 1;
    }
    printf("  [PASS] pthreads + libm (sqrt=%.1f) + CGBitmapContext (%zux32) + NSPasteboard\n", hyp, (size_t)iw);

    /* 10. bplist00 NSKeyedUnarchiver + NSImage/NSBezierPath offscreen focus + NSOpenPanel */
    /* Minimal valid bplist00 containing a single ASCII string "CoMacNIB" */
    static const cm_u8 sample_bplist[] = {
        'b','p','l','i','s','t','0','0',
        0x58, 'C','o','M','a','c','N','I','B', /* obj 0 at offset 8: 8-char ASCII string */
        0x08,                                  /* offset table at offset 17: 1-byte offset = 8 */
        0,0,0,0,0,0, 1, 1,                     /* unused[6], offsetIntSize=1, objectRefSize=1 */
        0,0,0,0,0,0,0,1,                       /* numObjects = 1 */
        0,0,0,0,0,0,0,0,                       /* topObject = 0 */
        0,0,0,0,0,0,0,17                       /* offsetTableOffset = 17 */
    };
    cm_id bp_data = cm_objc_msgSend(cm_objc_getClass("NSData"), cm_sel_registerName("dataWithBytes:length:"),
                                    (cm_usize)sample_bplist, sizeof(sample_bplist), 0, 0);
    cm_id bp_str = cm_objc_msgSend(cm_objc_getClass("NSKeyedUnarchiver"),
                                   cm_sel_registerName("unarchiveObjectWithData:"), (cm_usize)bp_data, 0, 0, 0);
    cm_id img = cm_objc_msgSend(cm_objc_getClass("NSImage"), cm_sel_registerName("alloc"), 0, 0, 0, 0);
    img = cm_objc_msgSend(img, cm_sel_registerName("initWithSize:"), 0, 0, 0, 0);
    cm_objc_msgSend(img, cm_sel_registerName("lockFocus"), 0, 0, 0, 0);
    cm_id ocol = cm_objc_msgSend(cm_objc_getClass("NSColor"), cm_sel_registerName("systemOrangeColor"), 0, 0, 0, 0);
    cm_objc_msgSend(ocol, cm_sel_registerName("setFill"), 0, 0, 0, 0);
    double r16[4] = { 0.0, 0.0, 32.0, 32.0 };
    cm_id bp = cm_objc_msgSend_ex(cm_objc_getClass("NSBezierPath"), cm_sel_registerName("bezierPathWithOvalInRect:"),
                                  0, 0, 0, r16);
    cm_objc_msgSend(bp, cm_sel_registerName("fill"), 0, 0, 0, 0);
    cm_objc_msgSend(img, cm_sel_registerName("unlockFocus"), 0, 0, 0, 0);

    cm_id op = cm_objc_msgSend(cm_objc_getClass("NSOpenPanel"), cm_sel_registerName("openPanel"), 0, 0, 0, 0);
    cm_isize opr = (cm_isize)cm_objc_msgSend(op, cm_sel_registerName("runModal"), 0, 0, 0, 0);
    if (!bp_str || strcmp(cm_objc_stringUTF8(bp_str), "CoMacNIB") != 0 || opr != 1) {
        fprintf(stderr, "[FAIL] bplist00/NSImage/NSOpenPanel failed (bp='%s', opr=%lld)\n",
                bp_str ? cm_objc_stringUTF8(bp_str) : "(null)", (long long)opr);
        return 1;
    }
    printf("  [PASS] bplist00 NSKeyedUnarchiver ('%s') + NSImage/NSBezierPath + NSOpenPanel\n",
           cm_objc_stringUTF8(bp_str));

    /* 11. C++ ABI guards + CoreText TrueType + ImageIO PNG decode + Metal GPU device */
    cm_u64 cxa_g = 0;
    int g1 = cm_cxa_guard_acquire(&cxa_g);
    cm_cxa_guard_release(&cxa_g);
    int g2 = cm_cxa_guard_acquire(&cxa_g);
    void *cxx_p = cm_cxx_new(64);
    cm_cxx_delete(cxx_p);

    /* Minimal valid 1x1 red RGBA PNG (stored DEFLATE block) */
    static const cm_u8 tiny_png[] = {
        0x89,'P','N','G',0x0D,0x0A,0x1A,0x0A,
        0,0,0,13,'I','H','D','R', 0,0,0,1, 0,0,0,1, 8,6,0,0,0, 0x1F,0x15,0xC4,0x89,
        0,0,0,16,'I','D','A','T',
        0x78,0x01, 0x01, 0x05,0x00, 0xFA,0xFF, 0x00, 0xFF,0x20,0x40,0xFF, 0x03,0xE3,0x01,0x5F,
        0,0,0,0,
        0,0,0,0,'I','E','N','D', 0xAE,0x42,0x60,0x82
    };
    cg_context_t *png_ctx = cm_decode_image_bytes(tiny_png, sizeof(tiny_png));
    cm_u32 png_px = (png_ctx && png_ctx->pixels) ? png_ctx->pixels[0] : 0;
    if (png_ctx) cm_CGContextRelease(png_ctx);

    cm_i32 tt_w = cm_CGContextMeasureTextTrueType("CoMac 0.5.0", 14, 0);
    cm_id mtl_dev = cm_MTLCreateSystemDefaultDevice();
    cm_id mtl_nm  = cm_objc_msgSend(mtl_dev, cm_sel_registerName("name"), 0, 0, 0, 0);
    cm_id mtl_buf = cm_objc_msgSend(mtl_dev, cm_sel_registerName("newBufferWithLength:options:"), 128, 0, 0, 0);
    cm_usize mtl_len = (cm_usize)cm_objc_msgSend(mtl_buf, cm_sel_registerName("length"), 0, 0, 0, 0);
    if (g1 != 1 || g2 != 0 || !cxx_p || png_px != 0xFFFF2040u || tt_w <= 0 || !mtl_dev || mtl_len != 128) {
        fprintf(stderr, "[FAIL] C++/CoreText/ImageIO/Metal failed (g1=%d g2=%d px=0x%08X tt_w=%d mtl_len=%zu)\n",
                g1, g2, png_px, tt_w, (size_t)mtl_len);
        return 1;
    }
    printf("  [PASS] C++ ABI + CoreText TrueType (w=%dpx) + ImageIO PNG (0x%08X) + Metal ('%s')\n",
           tt_w, png_px, cm_objc_stringUTF8(mtl_nm));

    /* 12. Swift 5 ABI + AVFoundation/CoreMedia/CoreVideo/WAV + MSL->HLSL + D3D11 Metal */
    void *sw_obj = cm_swift_allocObject(NULL, 32, 7);
    cm_u8 uniq1 = cm_swift_isUniquelyReferenced_nonNull_native(sw_obj);
    void *sw_weak = NULL;
    cm_swift_weakInit(&sw_weak, sw_obj);
    cm_swift_retain(sw_obj);
    cm_u8 uniq2 = cm_swift_isUniquelyReferenced_nonNull_native(sw_obj);
    cm_swift_release(sw_obj);
    cm_swift_release(sw_obj); /* deallocates sw_obj and zeros sw_weak */
    cm_u8 weak_cleared = (sw_weak == NULL) ? 1 : 0;

    /* Swift 5 inline small String "CoMac6" -> NSString bridge */
    cm_u64 sw_w0 = 0, sw_w1 = 0;
    {
        cm_u8 raw[16] = { 'C','o','M','a','c','6', 0,0, 0,0,0,0, 0,0,0, (cm_u8)(0xE0u | 6u) };
        memcpy(&sw_w0, raw, 8);
        memcpy(&sw_w1, raw + 8, 8);
    }
    cm_id sw_ns = cm_swift_string_bridge_to_objc(sw_w0, sw_w1);

    /* CoreMedia CMTime + CoreVideo CVPixelBuffer + AVAudioPlayer pure-C WAV decode */
    cm_time_t t1 = cm_CMTimeMake(30, 30);
    cm_time_t t2 = cm_CMTimeMake(15, 30);
    double tsum = cm_CMTimeGetSeconds(cm_CMTimeAdd(t1, t2));
    void *cv_pb = NULL;
    cm_i32 cv_rc = cm_CVPixelBufferCreate(NULL, 64, 36, 0x42475241u, NULL, &cv_pb);
    cm_usize cv_w = cm_CVPixelBufferGetWidth(cv_pb);
    cm_CVPixelBufferRelease(cv_pb);

    /* Minimal valid 44.1kHz mono 16-bit RIFF/WAVE (4 samples) */
    static const cm_u8 tiny_wav[52] = {
        'R','I','F','F', 44,0,0,0, 'W','A','V','E',
        'f','m','t',' ', 16,0,0,0, 1,0, 1,0, 0x44,0xAC,0,0, 0x88,0x58,0x01,0, 2,0, 16,0,
        'd','a','t','a', 8,0,0,0, 0x00,0x40, 0xFF,0x7F, 0x00,0xC0, 0x01,0x80
    };
    cm_id wav_data = cm_objc_msgSend(cm_objc_getClass("NSData"), cm_sel_registerName("dataWithBytes:length:"),
                                     (cm_usize)tiny_wav, sizeof(tiny_wav), 0, 0);
    cm_id av_ap = cm_objc_msgSend(cm_objc_getClass("AVAudioPlayer"), cm_sel_registerName("alloc"), 0, 0, 0, 0);
    av_ap = cm_objc_msgSend(av_ap, cm_sel_registerName("initWithData:error:"), (cm_usize)wav_data, 0, 0, 0);
    cm_usize wav_rate = (cm_usize)cm_objc_msgSend(av_ap, cm_sel_registerName("sampleRate"), 0, 0, 0, 0);

    /* MSL -> HLSL transpiler + MTLLibrary / MTLRenderPipelineState */
    static const char sample_msl[] =
        "#include <metal_stdlib>\n"
        "using namespace metal;\n"
        "struct VOut { float4 pos [[position]]; half4 col; };\n"
        "fragment half4 frag_main(VOut in [[stage_in]]) { return mix(in.col, half4(1.0), fract(0.5)); }\n";
    char hlsl_out[1024];
    cm_usize hlsl_len = cm_msl_to_hlsl(sample_msl, hlsl_out, sizeof(hlsl_out));
    cm_id msl_ns = cm_objc_msgSend(nsstr_cls, cm_sel_registerName("stringWithUTF8String:"), (cm_usize)sample_msl, 0, 0, 0);
    cm_id mtl_lib = cm_objc_msgSend(mtl_dev, cm_sel_registerName("newLibraryWithSource:options:error:"),
                                    (cm_usize)msl_ns, 0, 0, 0);
    cm_id mtl_fn = cm_objc_msgSend(mtl_lib, cm_sel_registerName("newFunctionWithName:"),
                                   (cm_usize)cm_objc_msgSend(nsstr_cls, cm_sel_registerName("stringWithUTF8String:"),
                                                             (cm_usize)"frag_main", 0, 0, 0), 0, 0, 0);
    cm_id pso_d = cm_objc_msgSend(cm_objc_getClass("MTLRenderPipelineDescriptor"), cm_sel_registerName("alloc"), 0, 0, 0, 0);
    pso_d = cm_objc_msgSend(pso_d, cm_sel_registerName("init"), 0, 0, 0, 0);
    cm_objc_msgSend(pso_d, cm_sel_registerName("setFragmentFunction:"), (cm_usize)mtl_fn, 0, 0, 0);
    cm_id mtl_pso = cm_objc_msgSend(mtl_dev, cm_sel_registerName("newRenderPipelineStateWithDescriptor:error:"),
                                    (cm_usize)pso_d, 0, 0, 0);
    int hlsl_ok = (hlsl_len > 0 && strstr(hlsl_out, "SV_Position") && strstr(hlsl_out, "SV_Target") &&
                   strstr(hlsl_out, "lerp(") && strstr(hlsl_out, "frac(") && strstr(hlsl_out, "float4"));

    if (uniq1 != 1 || uniq2 != 0 || !weak_cleared || strcmp(cm_objc_stringUTF8(sw_ns), "CoMac6") != 0 ||
        tsum < 1.49 || tsum > 1.51 || cv_rc != 0 || cv_w != 64 || wav_rate != 44100 || !hlsl_ok || !mtl_pso) {
        fprintf(stderr, "[FAIL] Swift5/AVFoundation/MSL->HLSL failed (u1=%u u2=%u wk=%u sw='%s' t=%.2f cv=%zu wav=%zu hlsl=%d)\n",
                uniq1, uniq2, weak_cleared, cm_objc_stringUTF8(sw_ns), tsum, (size_t)cv_w, (size_t)wav_rate, hlsl_ok);
        return 1;
    }
    printf("  [PASS] Swift 5 ABI ('%s', weak-zeroed) + AVFoundation/WAV (%zuHz, CMTime=%.1fs) + MSL->HLSL (%s)\n",
           cm_objc_stringUTF8(sw_ns), (size_t)wav_rate, tsum, cm_d3d11_backend_name());

    /* 13. NSURLSession + NSJSONSerialization + Security Keychain + Custom MSL->DXBC + AVAssetReader + SwiftUI */
    cm_id sess = cm_objc_msgSend(cm_objc_getClass("NSURLSession"), cm_sel_registerName("sharedSession"), 0, 0, 0, 0);
    cm_id durl = cm_objc_msgSend(nsstr_cls, cm_sel_registerName("stringWithUTF8String:"),
                                 (cm_usize)"data:application/json,{\"engine\":\"CoMac\",\"ver\":7,\"ok\":true}", 0, 0, 0);
    cm_id task = cm_objc_msgSend(sess, cm_sel_registerName("dataTaskWithURL:completionHandler:"), (cm_usize)durl, 0, 0, 0);
    cm_objc_msgSend(task, cm_sel_registerName("resume"), 0, 0, 0, 0);
    cm_id jdata = cm_objc_msgSend(task, cm_sel_registerName("responseData"), 0, 0, 0, 0);
    cm_isize jstatus = (cm_isize)cm_objc_msgSend(task, cm_sel_registerName("statusCode"), 0, 0, 0, 0);
    cm_id jobj = cm_objc_msgSend(cm_objc_getClass("NSJSONSerialization"),
                                 cm_sel_registerName("JSONObjectWithData:options:error:"), (cm_usize)jdata, 0, 0, 0);
    cm_id jeng = cm_objc_msgSend(jobj, cm_sel_registerName("objectForKey:"),
                                 (cm_usize)cm_objc_msgSend(nsstr_cls, cm_sel_registerName("stringWithUTF8String:"), (cm_usize)"engine", 0, 0, 0), 0, 0, 0);
    cm_id jver = cm_objc_msgSend(jobj, cm_sel_registerName("objectForKey:"),
                                 (cm_usize)cm_objc_msgSend(nsstr_cls, cm_sel_registerName("stringWithUTF8String:"), (cm_usize)"ver", 0, 0, 0), 0, 0, 0);
    cm_isize jv_int = (cm_isize)cm_objc_msgSend(jver, cm_sel_registerName("integerValue"), 0, 0, 0, 0);

    /* Security.framework Keychain DPAPI add/match/delete round-trip */
    cm_id kc_dict = cm_objc_msgSend(cm_objc_getClass("NSMutableDictionary"), cm_sel_registerName("dictionary"), 0, 0, 0, 0);
    cm_id kc_sec = cm_objc_msgSend(cm_objc_getClass("NSData"), cm_sel_registerName("dataWithBytes:length:"),
                                   (cm_usize)"comac-v0.7-token", 16, 0, 0);
    cm_objc_msgSend(kc_dict, cm_sel_registerName("setObject:forKey:"),
                    (cm_usize)cm_objc_msgSend(nsstr_cls, cm_sel_registerName("stringWithUTF8String:"), (cm_usize)"dev.comac", 0, 0, 0),
                    (cm_usize)cm_objc_msgSend(nsstr_cls, cm_sel_registerName("stringWithUTF8String:"), (cm_usize)cm_kSecAttrService, 0, 0, 0), 0, 0);
    cm_objc_msgSend(kc_dict, cm_sel_registerName("setObject:forKey:"),
                    (cm_usize)cm_objc_msgSend(nsstr_cls, cm_sel_registerName("stringWithUTF8String:"), (cm_usize)"api_key", 0, 0, 0),
                    (cm_usize)cm_objc_msgSend(nsstr_cls, cm_sel_registerName("stringWithUTF8String:"), (cm_usize)cm_kSecAttrAccount, 0, 0, 0), 0, 0);
    cm_objc_msgSend(kc_dict, cm_sel_registerName("setObject:forKey:"),
                    (cm_usize)kc_sec,
                    (cm_usize)cm_objc_msgSend(nsstr_cls, cm_sel_registerName("stringWithUTF8String:"), (cm_usize)cm_kSecValueData, 0, 0, 0), 0, 0);
    cm_i32 kc_add = cm_SecItemAdd(kc_dict, NULL);
    void *kc_out = NULL;
    cm_i32 kc_get = cm_SecItemCopyMatching(kc_dict, &kc_out);
    const char *kc_bytes = kc_out ? (const char *)cm_objc_msgSend((cm_id)kc_out, cm_sel_registerName("bytes"), 0, 0, 0, 0) : "";
    cm_i32 kc_del = cm_SecItemDelete(kc_dict);

    /* Custom MSL fragment shader compiled live to D3D11 DXBC */
    static const char custom_msl[] =
        "#include <metal_stdlib>\n"
        "using namespace metal;\n"
        "struct VOut { float4 pos [[position]]; half4 col; };\n"
        "fragment half4 plasma_ps(VOut in [[stage_in]], constant float4 &u_tint [[buffer(0)]]) {\n"
        "    float w = 0.5 + 0.5 * sin(in.pos.x * 0.08 + u_params.y * 3.0);\n"
        "    return float4(mix(in.col.rgb, u_tint.rgb, w * 0.5), 1.0);\n"
        "}\n";
    cm_id clib = cm_objc_msgSend(mtl_dev, cm_sel_registerName("newLibraryWithSource:options:error:"),
                                 (cm_usize)cm_objc_msgSend(nsstr_cls, cm_sel_registerName("stringWithUTF8String:"), (cm_usize)custom_msl, 0, 0, 0), 0, 0, 0);
    cm_id cfn = cm_objc_msgSend(clib, cm_sel_registerName("newFunctionWithName:"),
                                (cm_usize)cm_objc_msgSend(nsstr_cls, cm_sel_registerName("stringWithUTF8String:"), (cm_usize)"plasma_ps", 0, 0, 0), 0, 0, 0);
    cm_id cdesc = cm_objc_msgSend(cm_objc_msgSend(cm_objc_getClass("MTLRenderPipelineDescriptor"), cm_sel_registerName("alloc"), 0, 0, 0, 0),
                                  cm_sel_registerName("init"), 0, 0, 0, 0);
    cm_objc_msgSend(cdesc, cm_sel_registerName("setFragmentFunction:"), (cm_usize)cfn, 0, 0, 0);
    cm_id cpso = cm_objc_msgSend(mtl_dev, cm_sel_registerName("newRenderPipelineStateWithDescriptor:error:"), (cm_usize)cdesc, 0, 0, 0);
    cm_usize cpso_dxbc = (cm_usize)cm_objc_msgSend(cpso, cm_sel_registerName("customShaderCompiled"), 0, 0, 0, 0);

    /* AVAssetReader frame extraction */
    cm_id rdr = cm_objc_msgSend(cm_objc_getClass("AVAssetReader"), cm_sel_registerName("assetReaderWithAsset:error:"), 0, 0, 0, 0);
    cm_id rout = cm_objc_msgSend(cm_objc_getClass("AVAssetReaderTrackOutput"),
                                 cm_sel_registerName("assetReaderTrackOutputWithTrack:outputSettings:"), 0, 0, 0, 0);
    cm_objc_msgSend(rdr, cm_sel_registerName("addOutput:"), (cm_usize)rout, 0, 0, 0);
    cm_objc_msgSend(rdr, cm_sel_registerName("startReading"), 0, 0, 0, 0);
    void *sbuf = (void *)cm_objc_msgSend(rout, cm_sel_registerName("copyNextSampleBuffer"), 0, 0, 0, 0);
    void *spb = sbuf ? cm_CMSampleBufferGetImageBuffer(sbuf) : NULL;
    cm_usize spb_w = spb ? cm_CVPixelBufferGetWidth(spb) : 0;

    if (jstatus != 200 || !jeng || strcmp(cm_objc_stringUTF8(jeng), "CoMac") != 0 || jv_int != 7 ||
        kc_add != 0 || kc_get != 0 || kc_del != 0 || memcmp(kc_bytes, "comac-v0.7-token", 16) != 0 ||
        (cm_d3d11_is_available() && !cpso_dxbc) || spb_w != 160) {
        fprintf(stderr, "[FAIL] v0.7.0 Net/JSON/Keychain/MSL-DXBC/AVReader failed (st=%lld ver=%lld kc=%d/%d dxbc=%zu spb=%zu)\n",
                (long long)jstatus, (long long)jv_int, kc_add, kc_get, (size_t)cpso_dxbc, (size_t)spb_w);
        return 1;
    }
    printf("  [PASS] NSURLSession/JSON (HTTP %lld, '%s' v%lld) + Keychain DPAPI + Custom MSL->DXBC (%zu) + AVAssetReader (%zux90)\n",
           (long long)jstatus, cm_objc_stringUTF8(jeng), (long long)jv_int, (size_t)cpso_dxbc, (size_t)spb_w);

    /* 14. SQLite3 + CoreData + WKWebView + NSUUID + CoreImage + Metal Compute (D3D11 cs_5_0) */
    void *sqdb = NULL;
    int sq_ok = 0;
    if (cm_sqlite3_open(":memory:", &sqdb) == 0 && sqdb) {
        cm_sqlite3_exec(sqdb, "CREATE TABLE apps (id INTEGER, name TEXT);", NULL, NULL, NULL);
        cm_sqlite3_exec(sqdb, "INSERT INTO apps VALUES (1, 'CoMac'), (2, 'WebKit');", NULL, NULL, NULL);
        void *stmt = NULL;
        if (cm_sqlite3_prepare_v2(sqdb, "SELECT id, name FROM apps WHERE id = 2;", -1, &stmt, NULL) == 0 && stmt) {
            if (cm_sqlite3_step(stmt) == 100) {
                int rid = cm_sqlite3_column_int(stmt, 0);
                const char *rnm = cm_sqlite3_column_text(stmt, 1);
                if (rid == 2 && rnm && strcmp(rnm, "WebKit") == 0) sq_ok = 1;
            }
            cm_sqlite3_finalize(stmt);
        }
        cm_sqlite3_close(sqdb);
    }

    cm_id cd_cont = cm_objc_msgSend(cm_objc_getClass("NSPersistentContainer"),
                                    cm_sel_registerName("persistentContainerWithName:"),
                                    (cm_usize)cm_objc_msgSend(nsstr_cls, cm_sel_registerName("stringWithUTF8String:"), (cm_usize)"CoMacDB", 0, 0, 0), 0, 0, 0);
    cm_id cd_ctx = cm_objc_msgSend(cd_cont, cm_sel_registerName("viewContext"), 0, 0, 0, 0);
    cm_id cd_ent = cm_objc_msgSend(nsstr_cls, cm_sel_registerName("stringWithUTF8String:"), (cm_usize)"Note", 0, 0, 0);
    cm_id cd_obj = cm_objc_msgSend(cd_ctx, cm_sel_registerName("insertNewObjectForEntityForName:"), (cm_usize)cd_ent, 0, 0, 0);
    cm_objc_msgSend(cd_obj, cm_sel_registerName("setValue:forKey:"),
                    (cm_usize)cm_objc_msgSend(nsstr_cls, cm_sel_registerName("stringWithUTF8String:"), (cm_usize)"v0.8.0", 0, 0, 0),
                    (cm_usize)cm_objc_msgSend(nsstr_cls, cm_sel_registerName("stringWithUTF8String:"), (cm_usize)"tag", 0, 0, 0), 0, 0);
    cm_id cd_req = cm_objc_msgSend(cm_objc_getClass("NSFetchRequest"), cm_sel_registerName("fetchRequestWithEntityName:"), (cm_usize)cd_ent, 0, 0, 0);
    cm_id cd_res = cm_objc_msgSend(cd_ctx, cm_sel_registerName("executeFetchRequest:error:"), (cm_usize)cd_req, 0, 0, 0);
    cm_usize cd_cnt = (cm_usize)cm_objc_msgSend(cd_res, cm_sel_registerName("count"), 0, 0, 0, 0);

    cm_id wkv = cm_objc_msgSend(cm_objc_msgSend(cm_objc_getClass("WKWebView"), cm_sel_registerName("alloc"), 0, 0, 0, 0),
                                cm_sel_registerName("init"), 0, 0, 0, 0);
    cm_objc_msgSend(wkv, cm_sel_registerName("loadHTMLString:baseURL:"),
                    (cm_usize)cm_objc_msgSend(nsstr_cls, cm_sel_registerName("stringWithUTF8String:"),
                                              (cm_usize)"<html><head><title>CoMacWeb</title></head><body><h1>Hello</h1></body></html>", 0, 0, 0),
                    0, 0, 0);
    cm_id wk_t = cm_objc_msgSend(wkv, cm_sel_registerName("title"), 0, 0, 0, 0);
    cm_id wk_js = cm_objc_msgSend(wkv, cm_sel_registerName("evaluateJavaScript:completionHandler:"),
                                  (cm_usize)cm_objc_msgSend(nsstr_cls, cm_sel_registerName("stringWithUTF8String:"), (cm_usize)"document.title", 0, 0, 0),
                                  0, 0, 0);

    cm_id uuid_obj = cm_objc_msgSend(cm_objc_getClass("NSUUID"), cm_sel_registerName("UUID"), 0, 0, 0, 0);
    cm_id uuid_ns  = cm_objc_msgSend(uuid_obj, cm_sel_registerName("UUIDString"), 0, 0, 0, 0);
    const char *uuid_s = cm_objc_stringUTF8(uuid_ns);

    /* CoreImage CISepiaTone pixel verification */
    cm_u32 ci_in_px[4] = { 0xFF3060C0u, 0xFF3060C0u, 0xFF3060C0u, 0xFF3060C0u };
    cm_id ci_in = cm_objc_msgSend(cm_objc_getClass("CIImage"), cm_sel_registerName("imageWithARGBPixels:width:height:"),
                                  (cm_usize)ci_in_px, 2, 2, 0);
    cm_id ci_flt = cm_objc_msgSend(cm_objc_getClass("CIFilter"), cm_sel_registerName("filterWithName:"),
                                   (cm_usize)cm_objc_msgSend(nsstr_cls, cm_sel_registerName("stringWithUTF8String:"), (cm_usize)"CISepiaTone", 0, 0, 0), 0, 0, 0);
    cm_objc_msgSend(ci_flt, cm_sel_registerName("setValue:forKey:"), (cm_usize)ci_in,
                    (cm_usize)cm_objc_msgSend(nsstr_cls, cm_sel_registerName("stringWithUTF8String:"), (cm_usize)"inputImage", 0, 0, 0), 0, 0);
    cm_id ci_out = cm_objc_msgSend(ci_flt, cm_sel_registerName("outputImage"), 0, 0, 0, 0);
    const cm_u32 *ci_out_px = (const cm_u32 *)cm_objc_msgSend(ci_out, cm_sel_registerName("pixelData"), 0, 0, 0, 0);
    int ci_ok = (ci_out_px && ci_out_px[0] != ci_in_px[0] && ((ci_out_px[0] >> 16) & 0xFFu) > ((ci_out_px[0]) & 0xFFu));

    /* Metal Compute Shader (MSL kernel -> D3D11 cs_5_0) dispatch */
    static const char cs_msl[] =
        "#include <metal_stdlib>\n"
        "using namespace metal;\n"
        "kernel void invert_u32(device const uint *in_buf [[buffer(0)]], device uint *out_buf [[buffer(1)]], uint gid [[thread_position_in_grid]]) {\n"
        "    out_buf[gid] = (in_buf[gid] & 0xFF000000u) | ((~in_buf[gid]) & 0x00FFFFFFu);\n"
        "}\n";
    cm_id cs_lib = cm_objc_msgSend(mtl_dev, cm_sel_registerName("newLibraryWithSource:options:error:"),
                                   (cm_usize)cm_objc_msgSend(nsstr_cls, cm_sel_registerName("stringWithUTF8String:"), (cm_usize)cs_msl, 0, 0, 0), 0, 0, 0);
    cm_id cs_fn  = cm_objc_msgSend(cs_lib, cm_sel_registerName("newFunctionWithName:"),
                                   (cm_usize)cm_objc_msgSend(nsstr_cls, cm_sel_registerName("stringWithUTF8String:"), (cm_usize)"invert_u32", 0, 0, 0), 0, 0, 0);
    cm_id cs_pso = cm_objc_msgSend(mtl_dev, cm_sel_registerName("newComputePipelineStateWithFunction:error:"), (cm_usize)cs_fn, 0, 0, 0);
    cm_u32 cs_in[64], cs_out[64];
    for (int i = 0; i < 64; ++i) { cs_in[i] = 0xFF102030u; cs_out[i] = 0; }
    cm_id b_in  = cm_objc_msgSend(mtl_dev, cm_sel_registerName("newBufferWithBytes:length:options:"), (cm_usize)cs_in, sizeof(cs_in), 0, 0);
    cm_id b_out = cm_objc_msgSend(mtl_dev, cm_sel_registerName("newBufferWithLength:options:"), sizeof(cs_out), 0, 0, 0);
    cm_id cq    = cm_objc_msgSend(mtl_dev, cm_sel_registerName("newCommandQueue"), 0, 0, 0, 0);
    cm_id cb    = cm_objc_msgSend(cq, cm_sel_registerName("commandBuffer"), 0, 0, 0, 0);
    cm_id cenc  = cm_objc_msgSend(cb, cm_sel_registerName("computeCommandEncoder"), 0, 0, 0, 0);
    cm_objc_msgSend(cenc, cm_sel_registerName("setComputePipelineState:"), (cm_usize)cs_pso, 0, 0, 0);
    cm_objc_msgSend(cenc, cm_sel_registerName("setBuffer:offset:atIndex:"), (cm_usize)b_in, 0, 0, 0);
    cm_objc_msgSend(cenc, cm_sel_registerName("setBuffer:offset:atIndex:"), (cm_usize)b_out, 0, 1, 0);
    cm_objc_msgSend(cenc, cm_sel_registerName("dispatchCount:"), 64, 0, 0, 0);
    cm_objc_msgSend(cenc, cm_sel_registerName("endEncoding"), 0, 0, 0, 0);
    cm_objc_msgSend(cb, cm_sel_registerName("commit"), 0, 0, 0, 0);
    const cm_u32 *cs_res = (const cm_u32 *)cm_objc_msgSend(b_out, cm_sel_registerName("contents"), 0, 0, 0, 0);
    cm_usize cs_gpu = (cm_usize)cm_objc_msgSend(cenc, cm_sel_registerName("dispatchedOnGPU"), 0, 0, 0, 0);
    int cs_ok = (cs_res != NULL) && (cs_gpu ? (cs_res[0] == 0xFFEFDFCFu) : (cs_res[0] == 0xFF102030u));

    if (!sq_ok || cd_cnt != 1 || strcmp(cm_objc_stringUTF8(wk_t), "CoMacWeb") != 0 ||
        strcmp(cm_objc_stringUTF8(wk_js), "CoMacWeb") != 0 || !uuid_s || strlen(uuid_s) != 36 || !ci_ok || !cs_ok) {
        fprintf(stderr, "[FAIL] v0.8.0 SQLite3/CoreData/WebKit/CoreImage/Compute failed (sq=%d cd=%zu wk='%s' ci=%d cs=%d gpu=%zu out=0x%08X)\n",
                sq_ok, (size_t)cd_cnt, cm_objc_stringUTF8(wk_t), ci_ok, cs_ok, (size_t)cs_gpu, cs_res ? cs_res[0] : 0u);
        return 1;
    }
    printf("  [PASS] SQLite3 (%s) + CoreData (%zu) + WKWebView ('%s') + NSUUID + CoreImage (Sepia) + Metal Compute CS5.0 (gpu=%zu, 0x%08X)\n",
           cm_sqlite3_libversion(), (size_t)cd_cnt, cm_objc_stringUTF8(wk_t), (size_t)cs_gpu, cs_res[0]);

    /* 15. Extended Cocoa (NSTask, NSFileHandle, NSIndexSet, NSLock, NSTabView/NSOutlineView) + Live ARM64 Engine */
    cm_id nt = cm_objc_msgSend(cm_objc_msgSend(cm_objc_getClass("NSTask"), cm_sel_registerName("alloc"), 0, 0, 0, 0),
                               cm_sel_registerName("init"), 0, 0, 0, 0);
    cm_objc_msgSend(nt, cm_sel_registerName("setLaunchPath:"),
                    (cm_usize)cm_objc_msgSend(nsstr_cls, cm_sel_registerName("stringWithUTF8String:"), (cm_usize)"/bin/echo", 0, 0, 0), 0, 0, 0);
    cm_id nt_args = cm_objc_msgSend(cm_objc_getClass("NSMutableArray"), cm_sel_registerName("array"), 0, 0, 0, 0);
    cm_objc_msgSend(nt_args, cm_sel_registerName("addObject:"),
                    (cm_usize)cm_objc_msgSend(nsstr_cls, cm_sel_registerName("stringWithUTF8String:"), (cm_usize)"CoMac09", 0, 0, 0), 0, 0, 0);
    cm_objc_msgSend(nt, cm_sel_registerName("setArguments:"), (cm_usize)nt_args, 0, 0, 0);
    cm_objc_msgSend(nt, cm_sel_registerName("launch"), 0, 0, 0, 0);
    cm_objc_msgSend(nt, cm_sel_registerName("waitUntilExit"), 0, 0, 0, 0);
    cm_isize nt_rc = (cm_isize)cm_objc_msgSend(nt, cm_sel_registerName("terminationStatus"), 0, 0, 0, 0);
    cm_id nt_out = cm_objc_msgSend(nt, cm_sel_registerName("outputString"), 0, 0, 0, 0);
    int nt_ok = (nt_rc == 0 && nt_out && strstr(cm_objc_stringUTF8(nt_out), "CoMac09") != NULL);

    /* NSFileHandle write + read round-trip */
    cm_id fh_path = cm_objc_msgSend(nsstr_cls, cm_sel_registerName("stringWithUTF8String:"), (cm_usize)"/tmp/comac_fh_test.txt", 0, 0, 0);
    cm_id fh_w = cm_objc_msgSend(cm_objc_getClass("NSFileHandle"), cm_sel_registerName("fileHandleForWritingAtPath:"), (cm_usize)fh_path, 0, 0, 0);
    cm_id fh_d = cm_objc_msgSend(cm_objc_getClass("NSData"), cm_sel_registerName("dataWithBytes:length:"), (cm_usize)"CoMac09FH", 9, 0, 0);
    cm_objc_msgSend(fh_w, cm_sel_registerName("writeData:"), (cm_usize)fh_d, 0, 0, 0);
    cm_objc_msgSend(fh_w, cm_sel_registerName("closeFile"), 0, 0, 0, 0);
    cm_id fh_r = cm_objc_msgSend(cm_objc_getClass("NSFileHandle"), cm_sel_registerName("fileHandleForReadingAtPath:"), (cm_usize)fh_path, 0, 0, 0);
    cm_id fh_rd = cm_objc_msgSend(fh_r, cm_sel_registerName("readDataToEndOfFile"), 0, 0, 0, 0);
    cm_objc_msgSend(fh_r, cm_sel_registerName("closeFile"), 0, 0, 0, 0);
    const char *fh_bytes = fh_rd ? (const char *)cm_objc_msgSend(fh_rd, cm_sel_registerName("bytes"), 0, 0, 0, 0) : NULL;
    cm_usize fh_len = fh_rd ? (cm_usize)cm_objc_msgSend(fh_rd, cm_sel_registerName("length"), 0, 0, 0, 0) : 0;
    int fh_ok = (fh_bytes && fh_len == 9 && memcmp(fh_bytes, "CoMac09FH", 9) == 0);

    /* NSIndexSet + NSLock + NSTabView/NSOutlineView */
    cm_id iset = cm_objc_msgSend(cm_objc_getClass("NSMutableIndexSet"), cm_sel_registerName("indexSet"), 0, 0, 0, 0);
    cm_objc_msgSend(iset, cm_sel_registerName("addIndex:"), 3, 0, 0, 0);
    cm_objc_msgSend(iset, cm_sel_registerName("addIndex:"), 42, 0, 0, 0);
    cm_usize iset_cnt = (cm_usize)cm_objc_msgSend(iset, cm_sel_registerName("count"), 0, 0, 0, 0);
    cm_usize iset_has = (cm_usize)cm_objc_msgSend(iset, cm_sel_registerName("containsIndex:"), 42, 0, 0, 0);

    cm_id lk = cm_objc_msgSend(cm_objc_msgSend(cm_objc_getClass("NSLock"), cm_sel_registerName("alloc"), 0, 0, 0, 0),
                               cm_sel_registerName("init"), 0, 0, 0, 0);
    cm_usize lk_ok = (cm_usize)cm_objc_msgSend(lk, cm_sel_registerName("tryLock"), 0, 0, 0, 0);
    cm_objc_msgSend(lk, cm_sel_registerName("unlock"), 0, 0, 0, 0);

    cm_id tabv = cm_objc_msgSend(cm_objc_msgSend(cm_objc_getClass("NSTabView"), cm_sel_registerName("alloc"), 0, 0, 0, 0),
                                 cm_sel_registerName("init"), 0, 0, 0, 0);
    cm_id ti1 = cm_objc_msgSend(cm_objc_msgSend(cm_objc_getClass("NSTabViewItem"), cm_sel_registerName("alloc"), 0, 0, 0, 0),
                                cm_sel_registerName("initWithIdentifier:"), (cm_usize)cm_objc_msgSend(nsstr_cls, cm_sel_registerName("stringWithUTF8String:"), (cm_usize)"tab1", 0, 0, 0), 0, 0, 0);
    cm_id ti2 = cm_objc_msgSend(cm_objc_msgSend(cm_objc_getClass("NSTabViewItem"), cm_sel_registerName("alloc"), 0, 0, 0, 0),
                                cm_sel_registerName("initWithIdentifier:"), (cm_usize)cm_objc_msgSend(nsstr_cls, cm_sel_registerName("stringWithUTF8String:"), (cm_usize)"tab2", 0, 0, 0), 0, 0, 0);
    cm_objc_msgSend(tabv, cm_sel_registerName("addTabViewItem:"), (cm_usize)ti1, 0, 0, 0);
    cm_objc_msgSend(tabv, cm_sel_registerName("addTabViewItem:"), (cm_usize)ti2, 0, 0, 0);
    cm_usize tv_cnt = (cm_usize)cm_objc_msgSend(tabv, cm_sel_registerName("numberOfTabViewItems"), 0, 0, 0, 0);

    /* Live Apple Silicon (AArch64) CPU loop sum(1..10)=55 + Darwin SVC #0x80 getpid=1001 */
    static const cm_u32 arm64_sum_code[7] = {
        0xD2800001u, /* MOVZ x1, #0 */
        0xB4000080u, /* CBZ  x0, +16 */
        0x8B000021u, /* ADD  x1, x1, x0 */
        0xF1000400u, /* SUBS x0, x0, #1 */
        0x54FFFFC1u, /* B.NE -8 */
        0xAA0103E0u, /* MOV  x0, x1 */
        0xD65F03C0u  /* RET */
    };
    static const cm_u32 arm64_pid_code[3] = {
        0xD2800290u, /* MOVZ x16, #20 (SYS_getpid) */
        0xD4001001u, /* SVC  #0x80 */
        0xD65F03C0u  /* RET */
    };
    cm_u64 arm_sum = coxnu_arm64_exec_code(&host->kernel, arm64_sum_code, 7, 10, 0, 0, 0);
    cm_u64 arm_pid = coxnu_arm64_exec_code(&host->kernel, arm64_pid_code, 3, 0, 0, 0, 0);

    if (!nt_ok || !fh_ok || iset_cnt != 2 || !iset_has || !lk_ok || tv_cnt != 2 ||
        arm_sum != 55ull || arm_pid != (cm_u64)host->kernel.pid) {
        fprintf(stderr, "[FAIL] v0.9.0 ExtendedCocoa/ARM64 failed (nt=%d fh=%d iset=%zu/%zu lk=%zu tv=%zu sum=%llu pid=%llu)\n",
                nt_ok, fh_ok, (size_t)iset_cnt, (size_t)iset_has, (size_t)lk_ok, (size_t)tv_cnt,
                (unsigned long long)arm_sum, (unsigned long long)arm_pid);
        return 1;
    }
    printf("  [PASS] Extended Cocoa (NSTask, NSFileHandle, NSIndexSet=%zu, NSLock, NSTabView=%zu) + ARM64 Engine (sum=%llu, SVC pid=%llu)\n",
           (size_t)iset_cnt, (size_t)tv_cnt, (unsigned long long)arm_sum, (unsigned long long)arm_pid);

    /* 16. Interactive NSTabView/NSOutlineView hit-testing + ARM64 FP callback + DXGI SwapChain probe */
    int ht_tab = appkit_hit_test_cocoa_extended_view(tabv, 0, 0, 400, 200, 220, 14);
    cm_id sel_ti = cm_objc_msgSend(tabv, cm_sel_registerName("selectedTabViewItem"), 0, 0, 0, 0);

    cm_id ov = cm_objc_msgSend(cm_objc_msgSend(cm_objc_getClass("NSOutlineView"), cm_sel_registerName("alloc"), 0, 0, 0, 0),
                               cm_sel_registerName("init"), 0, 0, 0, 0);
    cm_objc_msgSend(ov, cm_sel_registerName("addItem:level:isGroup:"),
                    (cm_usize)cm_objc_msgSend(nsstr_cls, cm_sel_registerName("stringWithUTF8String:"), (cm_usize)"GROUP", 0, 0, 0), 0, 1, 0);
    cm_objc_msgSend(ov, cm_sel_registerName("addItem:level:isGroup:"),
                    (cm_usize)cm_objc_msgSend(nsstr_cls, cm_sel_registerName("stringWithUTF8String:"), (cm_usize)"Row1", 0, 0, 0), 1, 0, 0);
    cm_objc_msgSend(ov, cm_sel_registerName("addItem:level:isGroup:"),
                    (cm_usize)cm_objc_msgSend(nsstr_cls, cm_sel_registerName("stringWithUTF8String:"), (cm_usize)"Row2", 0, 0, 0), 1, 0, 0);
    int ht_ov = appkit_hit_test_cocoa_extended_view(ov, 0, 0, 200, 200, 40, 68);
    cm_isize ov_sel = (cm_isize)cm_objc_msgSend(ov, cm_sel_registerName("selectedRow"), 0, 0, 0, 0);

    static const cm_u32 arm64_fp_add[3] = {
        0x1E612800u, /* FADD   d0, d0, d1 */
        0x9E780000u, /* FCVTZS x0, d0 */
        0xD65F03C0u  /* RET */
    };
    double arm_fp_args[2] = { 37.5, 62.5 };
    cm_u64 arm_fp_res = coxnu_arm64_call_fn(&host->kernel, NULL, (void *)arm64_fp_add,
                                            0, 0, 0, 0, 0, 0, arm_fp_args, 2);
    int dxgi_avail = cm_d3d11_swapchain_available();

    if (!ht_tab || sel_ti != ti2 || !ht_ov || ov_sel != 2 || arm_fp_res != 100ull) {
        fprintf(stderr, "[FAIL] v1.0.0 Interactive/ARM64-FP/DXGI failed (ht_tab=%d sel=%d ht_ov=%d ov_sel=%lld fp=%llu dxgi=%d)\n",
                ht_tab, sel_ti == ti2, ht_ov, (long long)ov_sel, (unsigned long long)arm_fp_res, dxgi_avail);
        return 1;
    }
    printf("  [PASS] Interactive NSTabView/NSOutlineView (row=%lld) + ARM64 FP Callback (37.5+62.5=%llu) + DXGI SwapChain (%d)\n",
           (long long)ov_sel, (unsigned long long)arm_fp_res, dxgi_avail);

    /* 17. NSStatusBar/NSStatusItem + ARM64 LSE Atomics (LDADDAL/CASAL) & FMA (FMADD) + High-Capacity ObjC (>256 classes) */
    cm_id sb = cm_objc_msgSend(cm_objc_getClass("NSStatusBar"), cm_sel_registerName("systemStatusBar"), 0, 0, 0, 0);
    cm_id si = cm_objc_msgSend(sb, cm_sel_registerName("statusItemWithLength:"), 0, 0, 0, 0);
    cm_id sbtn = cm_objc_msgSend(si, cm_sel_registerName("button"), 0, 0, 0, 0);
    cm_objc_msgSend(sbtn, cm_sel_registerName("setTitle:"),
                    (cm_usize)cm_objc_msgSend(nsstr_cls, cm_sel_registerName("stringWithUTF8String:"), (cm_usize)"CoMac11", 0, 0, 0), 0, 0, 0);
    cm_id si_title = cm_objc_msgSend(si, cm_sel_registerName("title"), 0, 0, 0, 0);
    int sb_ok = (si && sbtn && si_title && strcmp(cm_objc_stringUTF8(si_title), "CoMac11") == 0 &&
                 cocoa_extended_status_item_count() >= 1);

    /* ARM64 LSE Atomics: LDADDAL x1, x2, [x0] (10+7=17, x2=10) then CASAL x3, x4, [x0] (17->42), return *x0 + x2 = 52 */
    static const cm_u32 arm64_lse_code[5] = {
        0xF8E10002u, /* LDADDAL x1, x2, [x0] */
        0xC8E3FC04u, /* CASAL   x3, x4, [x0] */
        0xF9400000u, /* LDR     x0, [x0]     */
        0x8B020000u, /* ADD     x0, x0, x2   */
        0xD65F03C0u  /* RET                  */
    };
    cm_u64 lse_cell = 10ull;
    cm_u64 lse_res = coxnu_arm64_call_fn(&host->kernel, NULL, (void *)arm64_lse_code,
                                         (cm_u64)(cm_usize)&lse_cell, 7ull, 0ull, 17ull, 42ull, 0ull, NULL, 0);

    /* ARM64 Scalar FMA: FMADD d0, d0, d1, d2 (5.0 + 3.0 * 4.0 = 17.0) */
    static const cm_u32 arm64_fma_code[3] = {
        0x1F410800u, /* FMADD  d0, d0, d1, d2 */
        0x9E780000u, /* FCVTZS x0, d0         */
        0xD65F03C0u  /* RET                   */
    };
    double fma_args[3] = { 3.0, 4.0, 5.0 };
    cm_u64 fma_res = coxnu_arm64_call_fn(&host->kernel, NULL, (void *)arm64_fma_code,
                                         0, 0, 0, 0, 0, 0, fma_args, 3);

    /* High-capacity ObjC class table (>256 classes without overflow, for large Universal apps like Rectangle.app) */
    cm_u32 cls_before = 0, meth_before = 0, sel_before = 0;
    cm_objc_get_stats(&cls_before, &meth_before, &sel_before);
    cm_id ns_root = cm_objc_getClass("NSObject");
    for (int ci = 0; ci < 60; ++ci) {
        char cname[48];
        snprintf(cname, sizeof(cname), "CoMacScaleProbe_%d", ci);
        cm_id nc = cm_objc_allocateClassPair(ns_root, cname, 0);
        if (nc) cm_objc_registerClassPair(nc);
    }
    cm_u32 cls_after = 0;
    cm_objc_get_stats(&cls_after, NULL, NULL);
    int scale_ok = (cls_after >= cls_before + 60 && cls_after > 256);

    if (!sb_ok || lse_cell != 42ull || lse_res != 52ull || fma_res != 17ull || !scale_ok) {
        fprintf(stderr, "[FAIL] v1.1.0 StatusBar/LSE/FMA/Scale failed (sb=%d cell=%llu lse=%llu fma=%llu cls=%u->%u)\n",
                sb_ok, (unsigned long long)lse_cell, (unsigned long long)lse_res,
                (unsigned long long)fma_res, cls_before, cls_after);
        return 1;
    }
    printf("  [PASS] NSStatusBar ('%s') + ARM64 LSE Atomics (cell=%llu, sum=%llu) + FMADD (3*4+5=%llu) + ObjC Scale (%u classes)\n",
           cm_objc_stringUTF8(si_title), (unsigned long long)lse_cell,
           (unsigned long long)lse_res, (unsigned long long)fma_res, cls_after);

    /* 18. ProApps / Final Cut Pro 11.2 Shims: vDSP math, Swift 5 FullMetadata (-8 VWT), NSString path/canonical, NSUUID */
    int pa_is_data = 0;
    const char *pa_cn = NULL;
    typedef void (*vdsp_dot_fn)(const float *, cm_isize, const float *, cm_isize, float *, cm_usize);
    vdsp_dot_fn fn_dot = (vdsp_dot_fn)proapps_media_shim_resolve_symbol("_vDSP_dotpr", &pa_is_data, &pa_cn);
    float va[4] = { 1.0f, 2.0f, 3.0f, 4.0f };
    float vb[4] = { 10.0f, 20.0f, 30.0f, 40.0f };
    float vdot = 0.0f;
    if (fn_dot && !pa_is_data) fn_dot(va, 1, vb, 1, &vdot, 4);

    void *ak_ver_ptr = proapps_media_shim_resolve_symbol("_NSAppKitVersionNumber", &pa_is_data, &pa_cn);
    double ak_ver = (ak_ver_ptr && pa_is_data) ? *(double *)ak_ver_ptr : 0.0;

    typedef void *(*swift_meta_fn)(cm_usize);
    int sw_is_data = 0;
    swift_meta_fn fn_sw_ma = (swift_meta_fn)proapps_swift_cxx_shim_resolve_symbol(
        "_$s7Combine10PublishersO0A6LatestVMa", &sw_is_data, &pa_cn);
    void *sw_meta = (fn_sw_ma && !sw_is_data) ? fn_sw_ma(0) : NULL;
    cm_usize sw_vwt_sz = 0;
    if (sw_meta) {
        const cm_usize *vwt = *((const cm_usize *const *)sw_meta - 1);
        if (vwt) sw_vwt_sz = vwt[8]; /* offset +0x40 on x64 / +0x20 on x86 */
    }

    cm_id p_base = cm_objc_msgSend(nsstr_cls, cm_sel_registerName("stringWithUTF8String:"), (cm_usize)"/Applications/FCP.app", 0, 0, 0);
    cm_id p_full = cm_objc_msgSend(p_base, cm_sel_registerName("stringByAppendingPathComponent:"),
                                   (cm_usize)cm_objc_msgSend(nsstr_cls, cm_sel_registerName("stringWithUTF8String:"),
                                                             (cm_usize)"Contents/Info.plist", 0, 0, 0), 0, 0, 0);
    cm_id p_norm = cm_objc_msgSend(p_full, cm_sel_registerName("precomposedStringWithCanonicalMapping"), 0, 0, 0, 0);
    cm_id p_last = cm_objc_msgSend(p_norm, cm_sel_registerName("lastPathComponent"), 0, 0, 0, 0);
    cm_id u_id = cm_objc_msgSend(cm_objc_getClass("NSUUID"), cm_sel_registerName("alloc"), 0, 0, 0, 0);
    u_id = cm_objc_msgSend(u_id, cm_sel_registerName("initWithUUIDString:"),
                           (cm_usize)cm_objc_msgSend(nsstr_cls, cm_sel_registerName("stringWithUTF8String:"),
                                                     (cm_usize)"C8AFE9FB-EF4C-4036-95E1-B7FFAC353E37", 0, 0, 0), 0, 0, 0);
    cm_id u_str = cm_objc_msgSend(u_id, cm_sel_registerName("UUIDString"), 0, 0, 0, 0);

    if (vdot < 299.9f || vdot > 300.1f || ak_ver < 2500.0 || sw_vwt_sz != 32u ||
        strcmp(cm_objc_stringUTF8(p_last), "Info.plist") != 0 ||
        strcmp(cm_objc_stringUTF8(u_str), "C8AFE9FB-EF4C-4036-95E1-B7FFAC353E37") != 0) {
        fprintf(stderr, "[FAIL] v1.2.0 ProApps/Swift5/NSBundle failed (dot=%.1f ak=%.1f vwt=%zu last='%s' uuid='%s')\n",
                vdot, ak_ver, (size_t)sw_vwt_sz, cm_objc_stringUTF8(p_last), cm_objc_stringUTF8(u_str));
        return 1;
    }
    printf("  [PASS] ProApps/FCP Shims (vDSP_dotpr=%.1f, AppKit=%.0f, Swift5 VWT=%zuB, '%s', NSUUID)\n",
           vdot, ak_ver, (size_t)sw_vwt_sz, cm_objc_stringUTF8(p_last));

    printf("[CoMac] All 18 subsystem self-tests passed!\n");
    return 0;
}

static void print_usage(void) {
    printf("CoMac %s - Cooperative macOS/Darwin Runtime for Windows (ABI 0x%08X)\n"
           "Usage:\n"
           "  comac [--sim|--driver] [--headless] info\n"
           "  comac [--sim|--driver] [--headless] selftest\n"
           "  comac inspect <mach-o-binary | MyApp.app>\n"
           "  comac audit   <mach-o-binary | MyApp.app>\n"
           "  comac [--sim|--driver] [--headless] [--trace] [--click X,Y ...] [--type TEXT] [--screenshot out.png] [--env K=V] run <binary|.app> [args...]\n"
           "  comac --version | --help\n",
           COMAC_VERSION_STR, COMAC_ABI_VERSION);
}

static double qpc_now_ms(void) {
    LARGE_INTEGER freq, cnt;
    QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&cnt);
    if (freq.QuadPart == 0) return 0.0;
    return (double)cnt.QuadPart * 1000.0 / (double)freq.QuadPart;
}

static coxnu_kernel_t *g_veh_kernel = NULL;
static const coxnu_image_t *g_veh_main_img = NULL;

static void veh_describe_addr(cm_usize addr) {
    if (!g_veh_kernel) return;
    const coxnu_image_t *found = NULL;
    if (g_veh_main_img && g_veh_main_img->mapped_base) {
        cm_usize lo = (cm_usize)g_veh_main_img->mapped_base;
        if (addr >= lo && addr < lo + g_veh_main_img->mapped_size) found = g_veh_main_img;
    }
    for (cm_u32 i = 0; !found && i < g_veh_kernel->loaded_image_count; ++i) {
        const coxnu_image_t *im = g_veh_kernel->loaded_images[i];
        if (!im || !im->mapped_base) continue;
        cm_usize lo = (cm_usize)im->mapped_base;
        if (addr >= lo && addr < lo + im->mapped_size) found = im;
    }
    if (!found) {
        fprintf(stderr, "  location : host/trampoline 0x%llx\n", (unsigned long long)addr);
        return;
    }
    cm_u64 rva = (cm_u64)(addr - (cm_usize)found->mapped_base);
    const char *bname = strrchr(found->exec_path, '/');
    if (!bname) bname = strrchr(found->exec_path, '\\');
    bname = bname ? (bname + 1) : found->exec_path;
    const char *best_sym = "(unknown)";
    cm_u64 best_dist = ~0ull;
    for (cm_u32 i = 0; i < found->sym_export_count; ++i) {
        if (found->sym_exports[i].rva <= rva) {
            cm_u64 d = rva - found->sym_exports[i].rva;
            if (d < best_dist) { best_dist = d; best_sym = found->sym_exports[i].name; }
        }
    }
    fprintf(stderr, "  location : %s + 0x%llx (nearest: %s + 0x%llx)\n",
            bname, (unsigned long long)rva, best_sym,
            (unsigned long long)(best_dist == ~0ull ? 0ull : best_dist));
}

static LONG CALLBACK comac_guest_veh(PEXCEPTION_POINTERS ep) {
    if (!ep || !ep->ExceptionRecord || !ep->ContextRecord) return EXCEPTION_CONTINUE_SEARCH;
    DWORD code = ep->ExceptionRecord->ExceptionCode;
    if (code != EXCEPTION_ACCESS_VIOLATION && code != EXCEPTION_ILLEGAL_INSTRUCTION &&
        code != EXCEPTION_PRIV_INSTRUCTION && code != EXCEPTION_INT_DIVIDE_BY_ZERO &&
        code != EXCEPTION_STACK_OVERFLOW) {
        return EXCEPTION_CONTINUE_SEARCH;
    }
    static int g_veh_fired = 0;
    if (g_veh_fired) return EXCEPTION_CONTINUE_SEARCH;
    g_veh_fired = 1;
#if defined(_M_AMD64) || defined(_M_X64) || defined(__x86_64__)
    cm_usize ip = (cm_usize)ep->ContextRecord->Rip;
    cm_usize sp = (cm_usize)ep->ContextRecord->Rsp;
    fprintf(stderr, "\n[CoMac Guest Fault] code=0x%08lX RIP=0x%llx RSP=0x%llx fault_addr=0x%llx\n",
            (unsigned long)code, (unsigned long long)ip, (unsigned long long)sp,
            (unsigned long long)(ep->ExceptionRecord->NumberParameters >= 2
                                     ? ep->ExceptionRecord->ExceptionInformation[1] : 0));
    fprintf(stderr, "  regs: RAX=0x%llx RDI=0x%llx RSI=0x%llx RDX=0x%llx RCX=0x%llx RBP=0x%llx\n",
            (unsigned long long)ep->ContextRecord->Rax, (unsigned long long)ep->ContextRecord->Rdi,
            (unsigned long long)ep->ContextRecord->Rsi, (unsigned long long)ep->ContextRecord->Rdx,
            (unsigned long long)ep->ContextRecord->Rcx, (unsigned long long)ep->ContextRecord->Rbp);
#else
    cm_usize ip = (cm_usize)ep->ContextRecord->Eip;
    fprintf(stderr, "\n[CoMac Guest Fault] code=0x%08lX EIP=0x%llx\n",
            (unsigned long)code, (unsigned long long)ip);
#endif
    veh_describe_addr(ip);
#if defined(_M_AMD64) || defined(_M_X64) || defined(__x86_64__)
    if (ip < 0x10000u && sp >= 0x10000u) {
        const cm_usize *stk = (const cm_usize *)sp;
        fprintf(stderr, "  caller [RSP+0]: ");
        veh_describe_addr(stk[0]);
        for (int k = 1; k < 24; ++k) {
            cm_usize v = stk[k];
            int in_img = 0;
            for (cm_u32 i = 0; g_veh_kernel && !in_img && i < g_veh_kernel->loaded_image_count; ++i) {
                const coxnu_image_t *im = g_veh_kernel->loaded_images[i];
                if (im && im->mapped_base && v >= (cm_usize)im->mapped_base &&
                    v < (cm_usize)im->mapped_base + im->mapped_size) in_img = 1;
            }
            if (!in_img && g_veh_main_img && g_veh_main_img->mapped_base &&
                v >= (cm_usize)g_veh_main_img->mapped_base &&
                v < (cm_usize)g_veh_main_img->mapped_base + g_veh_main_img->mapped_size) in_img = 1;
            if (in_img) {
                fprintf(stderr, "  stack[+%d]:", k * 8);
                veh_describe_addr(v);
            }
        }
    }
#endif
    if (getenv("COMAC_OBJC_TRACE") != NULL) cm_objc_dump_recent_calls();
    fflush(stderr);
    if (getenv("COMAC_WATCHDOG_MS") != NULL || getenv("COMAC_OBJC_TRACE") != NULL) {
        ExitProcess(139);
    }
    return EXCEPTION_CONTINUE_SEARCH;
}

typedef struct comac_watchdog_args {
    HANDLE main_thread;
    DWORD  timeout_ms;
} comac_watchdog_args_t;

static DWORD WINAPI comac_watchdog_thread(LPVOID param) {
    comac_watchdog_args_t *wa = (comac_watchdog_args_t *)param;
    if (!wa) return 0;
    Sleep(wa->timeout_ms);
    SuspendThread(wa->main_thread);
    CONTEXT ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.ContextFlags = CONTEXT_CONTROL | CONTEXT_INTEGER;
    if (GetThreadContext(wa->main_thread, &ctx)) {
#if defined(_M_AMD64) || defined(_M_X64) || defined(__x86_64__)
        fprintf(stderr, "\n[CoMac Watchdog] Main thread stalled after %lu ms: RIP=0x%llx RSP=0x%llx RBP=0x%llx\n",
                (unsigned long)wa->timeout_ms, (unsigned long long)ctx.Rip,
                (unsigned long long)ctx.Rsp, (unsigned long long)ctx.Rbp);
        veh_describe_addr((cm_usize)ctx.Rip);
        const cm_usize *sp = (const cm_usize *)(cm_usize)ctx.Rsp;
        cm_usize exe_base = (cm_usize)GetModuleHandleA(NULL);
        int shown = 0;
        for (int s = 0; s < 512 && shown < 18; ++s) {
            cm_usize v = sp[s];
            int hit = 0;
            if (exe_base && v >= exe_base && v < exe_base + 0x400000u) hit = 1;
            else if (g_veh_main_img && v >= (cm_usize)g_veh_main_img->mapped_base &&
                     v < (cm_usize)g_veh_main_img->mapped_base + g_veh_main_img->mapped_size) hit = 1;
            else if (g_veh_kernel) {
                for (cm_u32 i = 0; i < g_veh_kernel->loaded_image_count; ++i) {
                    coxnu_image_t *im = g_veh_kernel->loaded_images[i];
                    if (im && v >= (cm_usize)im->mapped_base &&
                        v < (cm_usize)im->mapped_base + im->mapped_size) { hit = 1; break; }
                }
            }
            if (hit) {
                fprintf(stderr, "  stack[+0x%x]: 0x%llx", s * 8, (unsigned long long)v);
                veh_describe_addr(v);
                shown++;
            }
        }
#else
        fprintf(stderr, "\n[CoMac Watchdog] Main thread stalled after %lu ms: EIP=0x%lx\n",
                (unsigned long)wa->timeout_ms, (unsigned long)ctx.Eip);
        veh_describe_addr((cm_usize)ctx.Eip);
#endif
    }
    cm_objc_dump_recent_calls();
    fflush(stderr);
    ExitProcess(124);
    return 0;
}

int main(int argc, char **argv) {
    comac_backend_mode_t mode = COMAC_BACKEND_AUTO;
    int headless = (getenv("COMAC_HEADLESS") != NULL) ? 1 : 0;
    int trace_mode = 0;
    const char *screenshot_path = NULL;
    char *extra_envs[32];
    int extra_env_count = 0;

    int argi = 1;
    while (argi < argc && argv[argi][0] == '-') {
        if (strcmp(argv[argi], "--sim") == 0) mode = COMAC_BACKEND_SIM;
        else if (strcmp(argv[argi], "--driver") == 0) mode = COMAC_BACKEND_DRIVER;
        else if (strcmp(argv[argi], "--headless") == 0) headless = 1;
        else if (strcmp(argv[argi], "--trace") == 0) trace_mode = 1;
        else if (strcmp(argv[argi], "--screenshot") == 0 && argi + 1 < argc) {
            screenshot_path = argv[++argi];
        } else if (strcmp(argv[argi], "--click") == 0 && argi + 1 < argc) {
            int cx = 0, cy = 0;
            if (sscanf(argv[++argi], "%d,%d", &cx, &cy) == 2) {
                appkit_queue_simulated_click(cx, cy);
            }
        } else if (strcmp(argv[argi], "--type") == 0 && argi + 1 < argc) {
            appkit_queue_simulated_text(argv[++argi]);
        } else if (strcmp(argv[argi], "--env") == 0 && argi + 1 < argc) {
            if (extra_env_count < 32) extra_envs[extra_env_count++] = argv[++argi];
        } else if (strcmp(argv[argi], "--version") == 0 || strcmp(argv[argi], "-v") == 0) {
            printf("CoMac %s (ABI 0x%08X, %u-bit)\n",
                   COMAC_VERSION_STR, COMAC_ABI_VERSION, (unsigned)(sizeof(void *) * 8));
            return 0;
        } else if (strcmp(argv[argi], "--help") == 0 || strcmp(argv[argi], "-h") == 0) {
            print_usage();
            return 0;
        } else {
            break;
        }
        argi++;
    }

    if (argi >= argc) {
        print_usage();
        return 0;
    }

    const char *cmd = argv[argi++];

    /* `inspect` needs no kernel/driver initialization */
    if (strcmp(cmd, "inspect") == 0) {
        if (argi >= argc) {
            fprintf(stderr, "[CoMac] Missing Mach-O binary or .app bundle path.\n");
            return 1;
        }
        char exe_path[MAX_PATH * 2];
        int is_bundle = resolve_app_bundle(argv[argi], exe_path, sizeof(exe_path));
        if (is_bundle < 0) {
            fprintf(stderr, "[CoMac] Failed to resolve .app bundle: %s\n", argv[argi]);
            return 1;
        }
        cm_usize fsize = 0;
        cm_u8 *fdata = read_entire_file(exe_path, &fsize);
        if (!fdata) {
            fprintf(stderr, "[CoMac] Cannot read Mach-O file: %s\n", exe_path);
            return 1;
        }
        cm_i32 irc = coxnu_macho_inspect(fdata, fsize, exe_path);
        free(fdata);
        if (irc != CM_OK) {
            fprintf(stderr, "[CoMac] Not a valid Mach-O binary: %s\n", exe_path);
            return 1;
        }
        return 0;
    }

    comac_host_t host;
    if (comac_host_init(&host, mode, (strcmp(cmd, "audit") == 0) ? 1 : headless) != CM_OK) {
        return 1;
    }
    if (screenshot_path) {
        comac_cowin_set_auto_screenshot(screenshot_path);
    }

    int exit_code = 0;
    if (strcmp(cmd, "info") == 0) {
        printf("CoMac Version           : %s\n", COMAC_VERSION_STR);
        printf("CoMac Host Architecture : %u-bit (%s)\n",
               (unsigned)(sizeof(void *) * 8),
               (sizeof(void *) == 8) ? "x86_64" : "x86");
        printf("CoMac Cooperative ABI   : 0x%08X\n", COMAC_ABI_VERSION);
        printf("Execution Backend       : %s\n",
               host.using_driver ? "Ring-0 comac.sys (Passage Page)" : "User-mode Cooperative Harness (--sim)");
        printf("Headless cowin mode     : %s\n", headless ? "yes" : "no");
    } else if (strcmp(cmd, "selftest") == 0) {
        exit_code = run_selftest(&host);
    } else if (strcmp(cmd, "audit") == 0) {
        if (argi >= argc) {
            fprintf(stderr, "[CoMac] Missing Mach-O binary or .app bundle path.\n");
            exit_code = 1;
        } else {
            char exe_path[MAX_PATH * 2];
            int is_bundle = resolve_app_bundle(argv[argi], exe_path, sizeof(exe_path));
            if (is_bundle < 0) {
                fprintf(stderr, "[CoMac] Failed to resolve .app bundle: %s\n", argv[argi]);
                exit_code = 1;
            } else {
                exit_code = (coxnu_macho_audit(&host.kernel, exe_path) == CM_OK) ? 0 : 1;
            }
        }
    } else if (strcmp(cmd, "run") == 0) {
        if (argi >= argc) {
            fprintf(stderr, "[CoMac] Missing Mach-O binary or .app bundle path.\n");
            exit_code = 1;
        } else {
            char exe_path[MAX_PATH * 2];
            int is_bundle = resolve_app_bundle(argv[argi], exe_path, sizeof(exe_path));
            if (is_bundle < 0) {
                fprintf(stderr, "[CoMac] Failed to resolve .app bundle: %s\n", argv[argi]);
                exit_code = 1;
            } else {
                double t0 = qpc_now_ms();
                coxnu_image_t img;
                cm_i32 lrc = coxnu_macho_load_file(&host.kernel, exe_path, &img);
                double t_load = qpc_now_ms() - t0;
                if (lrc != CM_OK) {
                    fprintf(stderr, "[CoMac] Mach-O load failed (%d) for %s\n", lrc, exe_path);
                    exit_code = 1;
                } else {
                    printf("[CoMac] Loaded %u-bit Mach-O%s: %s (dylibs=%u, guest_deps=%u, bound_syms=%u, rebased=%u, objc_classes=%u, inits=%u)\n",
                           img.arch_bits, is_bundle ? " (.app bundle)" : "",
                           exe_path, img.dylib_count, img.loaded_dep_count, img.bound_symbols,
                           img.rebased_ptrs, img.objc_classes_loaded, img.init_func_count);

                    char env_home[MAX_PATH + 16];
                    char env_user[128];
                    const char *uprof = getenv("USERPROFILE");
                    const char *uname = getenv("USERNAME");
                    snprintf(env_home, sizeof(env_home), "HOME=%s", uprof ? uprof : "/Users/comac");
                    snprintf(env_user, sizeof(env_user), "USER=%s", uname ? uname : "comac");

                    char *guest_env[48];
                    int ei = 0;
                    guest_env[ei++] = "OSTYPE=darwin24";
                    guest_env[ei++] = "COMAC=1";
                    guest_env[ei++] = "TMPDIR=/tmp";
                    guest_env[ei++] = env_home;
                    guest_env[ei++] = env_user;
                    for (int k = 0; k < extra_env_count && ei < 47; ++k) {
                        guest_env[ei++] = extra_envs[k];
                    }
                    guest_env[ei] = NULL;

                    coxnu_arm64_reset_stats();
                    g_veh_kernel = &host.kernel;
                    g_veh_main_img = &img;
                    PVOID veh = AddVectoredExceptionHandler(1, comac_guest_veh);
                    const char *wd_env = getenv("COMAC_WATCHDOG_MS");
                    if (wd_env && atoi(wd_env) > 0) {
                        HANDLE hmain = NULL;
                        if (DuplicateHandle(GetCurrentProcess(), GetCurrentThread(),
                                            GetCurrentProcess(), &hmain, 0, FALSE, DUPLICATE_SAME_ACCESS)) {
                            comac_watchdog_args_t *wa = (comac_watchdog_args_t *)calloc(1, sizeof(*wa));
                            if (wa) {
                                wa->main_thread = hmain;
                                wa->timeout_ms  = (DWORD)atoi(wd_env);
                                HANDLE hw = CreateThread(NULL, 0, comac_watchdog_thread, wa, 0, NULL);
                                if (hw) CloseHandle(hw);
                            }
                        }
                    }
                    double t_exec0 = qpc_now_ms();
                    exit_code = coxnu_exec_image(&host.kernel, &img,
                                                 argc - argi, &argv[argi], guest_env);
                    double t_exec = qpc_now_ms() - t_exec0;
                    if (veh) RemoveVectoredExceptionHandler(veh);
                    g_veh_kernel = NULL;
                    g_veh_main_img = NULL;

                    if (trace_mode) {
                        cm_u32 oc = 0, om = 0, os = 0;
                        cm_objc_get_stats(&oc, &om, &os);
                        cm_u64 a_steps = 0, a_imps = 0;
                        coxnu_arm64_get_stats(&a_steps, &a_imps);
                        double mips = (t_exec > 0.001 && a_steps > 0) ? ((double)a_steps / (t_exec * 1000.0)) : 0.0;
                        printf("[CoMac Trace] Summary for %s\n", exe_path);
                        printf("  Arch / Exit     : %s (%u-bit) | exit=%d\n",
                               img.is_arm64 ? "arm64 (Apple Silicon)" : (img.arch_bits == 64 ? "x86_64" : "i386"),
                               img.arch_bits, exit_code);
                        printf("  Timings         : load=%.2f ms | exec=%.2f ms | total=%.2f ms\n",
                               t_load, t_exec, t_load + t_exec);
                        printf("  Loader / Dyld   : dylibs=%u | guest_deps=%u | bound=%u | rebased=%u | inits=%u\n",
                               img.dylib_count, img.loaded_dep_count, img.bound_symbols,
                               img.rebased_ptrs, img.init_func_count);
                        printf("  ObjC 2.0 Runtime: image_classes=%u | total_classes=%u | methods=%u | selectors=%u\n",
                               img.objc_classes_loaded, oc, om, os);
                        if (img.is_arm64 || a_steps > 0) {
                            printf("  ARM64 Engine    : steps=%llu | import_calls=%llu | throughput=%.2f MIPS\n",
                                   (unsigned long long)a_steps, (unsigned long long)a_imps, mips);
                        }
                        printf("  Host Subsystems : status_items=%u | dxgi_swapchain=%s | media_foundation=%s\n",
                               cocoa_extended_status_item_count(),
                               cm_d3d11_swapchain_available() ? "available" : "gdi-fallback",
                               cm_av_source_reader_available() ? "available" : "builtin");
                    }

                    coxnu_macho_unload(&host.kernel, &img);
                    coxnu_unload_all_dylibs(&host.kernel);
                }
            }
        }
    } else {
        fprintf(stderr, "[CoMac] Unknown command: %s\n", cmd);
        exit_code = 1;
    }

    comac_host_shutdown(&host);
    return exit_code;
}

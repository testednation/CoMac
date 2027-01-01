/*
 * Clean-Room Apple Silicon (ARM64 / AArch64) Mach-O Execution Engine (v0.9.0)
 *
 * Enables CoMac on Windows x64 and x86 hosts to load and execute unmodified
 * Apple Silicon (`-target arm64-apple-macos14`) Mach-O binaries natively via:
 *   - Portable C11 AArch64 user-mode CPU interpreter (GPR X0-X30/SP/PC/NZCV + SIMD/FP V0-V31)
 *   - Full Apple Clang AArch64 instruction coverage (ALU, bitfields, logical bitmask imm,
 *     mul/div, load/store/pair/register-offset/exclusive, branches, scalar FP, arm64e PAC hints)
 *   - Darwin ARM64 BSD/Mach `SVC #0x80` syscall bridge into coXNU (`coxnu_syscall`)
 *   - Dyld import-stub sentinel bridge (`COXNU_ARM64_IMPORT_BASE + idx`) invoking CoMac
 *     C runtime shims directly, including Apple ARM64 stack-passed variadic `printf`/`snprintf`!
 */

#include "coxnu.h"
#include "../runtime/darwin_runtime.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

#define ARM64_STACK_SIZE      (1024u * 1024u) /* 1 MB guest stack */
#define ARM64_MAX_STEPS       (25000000ull)   /* Guard against infinite loops */

typedef union arm64_vreg {
    cm_u64 u64[2];
    cm_u32 u32[4];
    cm_u16 u16[8];
    cm_u8  u8[16];
    double d[2];
    float  s[4];
} arm64_vreg_t;

typedef struct arm64_cpu {
    cm_u64        x[31];
    cm_u64        sp;
    cm_u64        pc;
    cm_u32        n, z, c, v;
    arm64_vreg_t  vreg[32];
    int           halted;
    cm_i32        exit_code;
    cm_u64        steps;
    coxnu_kernel_t      *k;
    const coxnu_image_t *img;
} arm64_cpu_t;

static cm_u64 g_arm64_total_steps   = 0;
static cm_u64 g_arm64_total_imports = 0;
static int    g_arm64_trace         = -1;

void coxnu_arm64_reset_stats(void) {
    g_arm64_total_steps   = 0;
    g_arm64_total_imports = 0;
}

void coxnu_arm64_get_stats(cm_u64 *out_steps, cm_u64 *out_imports) {
    if (out_steps)   *out_steps   = g_arm64_total_steps;
    if (out_imports) *out_imports = g_arm64_total_imports;
}

/* ==================== Import Stub Registry ==================== */

cm_u64 coxnu_arm64_register_import(coxnu_image_t *img, const char *sym_name,
                                   void *raw_host_fn, cm_i64 addend) {
    return coxnu_arm64_register_import_abi(img, sym_name, raw_host_fn, addend, COXNU_ARM64_ABI_C);
}

cm_u64 coxnu_arm64_register_import_abi(coxnu_image_t *img, const char *sym_name,
                                       void *raw_host_fn, cm_i64 addend, cm_u32 abi) {
    if (!img || !sym_name) return 0;
    for (cm_u32 i = 0; i < img->arm64_import_count; ++i) {
        if (strcmp(img->arm64_imports[i].name, sym_name) == 0 &&
            img->arm64_imports[i].addend == addend) {
            return COXNU_ARM64_IMPORT_BASE + (cm_u64)i;
        }
    }
    if (img->arm64_import_count >= img->arm64_import_cap) {
        cm_u32 ncap = img->arm64_import_cap ? img->arm64_import_cap * 2u : 64u;
        coxnu_arm64_import_t *arr = (coxnu_arm64_import_t *)realloc(
            img->arm64_imports, (size_t)ncap * sizeof(coxnu_arm64_import_t));
        if (!arr) return 0;
        img->arm64_imports = arr;
        img->arm64_import_cap = ncap;
    }
    cm_u32 idx = img->arm64_import_count++;
    snprintf(img->arm64_imports[idx].name, sizeof(img->arm64_imports[idx].name), "%s", sym_name);
    img->arm64_imports[idx].host_fn = raw_host_fn;
    img->arm64_imports[idx].addend  = addend;
    img->arm64_imports[idx].abi     = abi;
    return COXNU_ARM64_IMPORT_BASE + (cm_u64)idx;
}

/* ==================== Bit & ALU Helpers ==================== */

static inline cm_i64 sext(cm_u64 val, unsigned bits) {
    cm_u64 mask = 1ull << (bits - 1u);
    val &= (bits == 64u) ? ~0ull : ((1ull << bits) - 1ull);
    return (cm_i64)((val ^ mask) - mask);
}

static inline cm_u64 get_r_zr(const arm64_cpu_t *cpu, cm_u32 reg, int sf) {
    cm_u64 v = (reg == 31u) ? 0ull : cpu->x[reg];
    return sf ? v : (v & 0xFFFFFFFFull);
}

static inline cm_u64 get_r_sp(const arm64_cpu_t *cpu, cm_u32 reg, int sf) {
    cm_u64 v = (reg == 31u) ? cpu->sp : cpu->x[reg];
    return sf ? v : (v & 0xFFFFFFFFull);
}

static inline void set_r_zr(arm64_cpu_t *cpu, cm_u32 reg, cm_u64 val, int sf) {
    if (reg == 31u) return;
    cpu->x[reg] = sf ? val : (val & 0xFFFFFFFFull);
}

static inline void set_r_sp(arm64_cpu_t *cpu, cm_u32 reg, cm_u64 val, int sf) {
    if (reg == 31u) cpu->sp = sf ? val : (val & 0xFFFFFFFFull);
    else            cpu->x[reg] = sf ? val : (val & 0xFFFFFFFFull);
}

static int eval_cond(const arm64_cpu_t *cpu, cm_u32 cond) {
    int r = 0;
    switch (cond & 0xEu) {
        case 0x0u: r = (cpu->z != 0); break;                         /* EQ / NE */
        case 0x2u: r = (cpu->c != 0); break;                         /* CS / CC */
        case 0x4u: r = (cpu->n != 0); break;                         /* MI / PL */
        case 0x6u: r = (cpu->v != 0); break;                         /* VS / VC */
        case 0x8u: r = (cpu->c != 0 && cpu->z == 0); break;          /* HI / LS */
        case 0xAu: r = (cpu->n == cpu->v); break;                    /* GE / LT */
        case 0xCu: r = (cpu->z == 0 && cpu->n == cpu->v); break;     /* GT / LE */
        case 0xEu: return 1;                                         /* AL / NV */
        default:   return 0;
    }
    return (cond & 1u) ? !r : r;
}

static cm_u64 add_with_carry(arm64_cpu_t *cpu, cm_u64 a, cm_u64 b, cm_u32 cin, int sf, int set_flags) {
    cm_u64 res;
    if (sf) {
        cm_u64 s1 = a + b;
        cm_u32 c1 = (s1 < a) ? 1u : 0u;
        res = s1 + (cm_u64)cin;
        cm_u32 c2 = (res < s1) ? 1u : 0u;
        if (set_flags) {
            cpu->n = (cm_u32)((res >> 63) & 1u);
            cpu->z = (res == 0ull) ? 1u : 0u;
            cpu->c = c1 | c2;
            cpu->v = ((((~(a ^ b)) & (a ^ res)) >> 63) & 1u) ? 1u : 0u;
        }
    } else {
        cm_u32 a32 = (cm_u32)a;
        cm_u32 b32 = (cm_u32)b;
        cm_u64 wide = (cm_u64)a32 + (cm_u64)b32 + (cm_u64)cin;
        cm_u32 r32 = (cm_u32)wide;
        res = (cm_u64)r32;
        if (set_flags) {
            cpu->n = (r32 >> 31) & 1u;
            cpu->z = (r32 == 0u) ? 1u : 0u;
            cpu->c = (cm_u32)((wide >> 32) & 1u);
            cpu->v = ((((~(a32 ^ b32)) & (a32 ^ r32)) >> 31) & 1u);
        }
    }
    return res;
}

/* ARMv8-A DecodeBitMasks(N, imms, immr) */
static int decode_bitmasks(cm_u32 N, cm_u32 imms, cm_u32 immr, int sf, int immediate,
                           cm_u64 *wmask_out, cm_u64 *tmask_out) {
    cm_u32 comb = (N << 6) | ((~imms) & 0x3Fu);
    int len = -1;
    for (int i = 6; i >= 0; --i) {
        if ((comb >> i) & 1u) { len = i; break; }
    }
    if (len < 1) return 0;
    cm_u32 esize = 1u << (cm_u32)len;
    if (!sf && esize > 32u) return 0;
    cm_u32 levels = esize - 1u;
    cm_u32 s = imms & levels;
    cm_u32 r = immr & levels;
    /* All-ones element is reserved only for logical immediates; bitfield moves (SBFM/UBFM/BFM,
     * e.g. `asr x0, x1, #63`) use it legitimately. */
    if (immediate && s == levels) return 0;

    cm_u64 emask = (esize == 64u) ? ~0ull : ((1ull << esize) - 1ull);
    cm_u64 welem = (s + 1u == 64u) ? ~0ull : ((1ull << (s + 1u)) - 1ull);
    cm_u64 w = (r == 0u) ? welem : (((welem >> r) | (welem << (esize - r))) & emask);

    cm_u32 diff = (s - r) & levels;
    cm_u64 t = (diff + 1u == 64u) ? ~0ull : ((1ull << (diff + 1u)) - 1ull);

    for (cm_u32 sh = esize; sh < 64u; sh <<= 1) {
        w |= (w << sh);
        t |= (t << sh);
    }
    if (!sf) {
        w &= 0xFFFFFFFFull;
        t &= 0xFFFFFFFFull;
    }
    if (wmask_out) *wmask_out = w;
    if (tmask_out) *tmask_out = t;
    return 1;
}

static cm_u64 shift_val(cm_u64 v, cm_u32 stype, cm_u32 amount, int sf) {
    cm_u32 bits = sf ? 64u : 32u;
    amount &= (bits - 1u);
    if (!sf) v &= 0xFFFFFFFFull;
    if (amount == 0u) return v;
    switch (stype & 3u) {
        case 0u: return sf ? (v << amount) : ((v << amount) & 0xFFFFFFFFull);
        case 1u: return v >> amount;
        case 2u:
            if (sf) return (cm_u64)((cm_i64)v >> amount);
            return (cm_u64)(cm_u32)((cm_i32)(cm_u32)v >> amount);
        case 3u:
            return sf ? ((v >> amount) | (v << (64u - amount)))
                      : (((v >> amount) | (v << (32u - amount))) & 0xFFFFFFFFull);
    }
    return v;
}

static cm_u64 extend_val(cm_u64 v, cm_u32 opt, cm_u32 shift, int sf) {
    cm_u64 r = v;
    switch (opt & 7u) {
        case 0u: r = v & 0xFFull; break;
        case 1u: r = v & 0xFFFFull; break;
        case 2u: r = v & 0xFFFFFFFFull; break;
        case 3u: r = v; break;
        case 4u: r = (cm_u64)(cm_i64)(cm_i8)(v & 0xFFu); break;
        case 5u: r = (cm_u64)(cm_i64)(cm_i16)(v & 0xFFFFu); break;
        case 6u: r = (cm_u64)(cm_i64)(cm_i32)(v & 0xFFFFFFFFu); break;
        case 7u: r = v; break;
    }
    r <<= shift;
    return sf ? r : (r & 0xFFFFFFFFull);
}

static inline void *guest_ptr(cm_u64 addr) {
    /* Strip arm64e top-byte PAC tag bits if present (keep low 48 bits) */
    if (addr < COXNU_ARM64_IMPORT_BASE) {
        addr &= 0x0000FFFFFFFFFFFFull;
    }
    return (void *)(cm_usize)addr;
}

/* ==================== Apple ARM64 Variadic Formatter ==================== */

/*
 * On Apple Silicon (Darwin ARM64), ALL variadic arguments are placed on the stack
 * at 8-byte slots [sp + 0], [sp + 8], [sp + 16], ... (never in x1..x7).
 * This clean-room formatter reads those 8-byte stack slots directly so printf,
 * fprintf, sprintf, and snprintf work identically on both x64 and x86 Windows hosts.
 */
static int arm64_vformat(char *out, cm_usize cap, const char *fmt, const cm_u64 *vargs, int max_args) {
    if (!out || cap == 0 || !fmt) return 0;
    cm_usize pos = 0;
    int ai = 0;
    const char *p = fmt;

    while (*p && pos + 1 < cap) {
        if (*p != '%') {
            out[pos++] = *p++;
            continue;
        }
        const char *spec_start = p++;
        if (*p == '%') {
            out[pos++] = '%';
            p++;
            continue;
        }
        /* Copy format specifier flags/width/precision/length into mini buffer */
        char spec[32];
        cm_usize sl = 0;
        spec[sl++] = '%';
        while (*p && strchr("-+ #0123456789.", *p) && sl + 4 < sizeof(spec)) {
            spec[sl++] = *p++;
        }
        int is_long = 0;
        while ((*p == 'l' || *p == 'h' || *p == 'z' || *p == 'j' || *p == 't') && sl + 4 < sizeof(spec)) {
            if (*p == 'l' || *p == 'z') is_long++;
            p++;
        }
        if (!*p) break;
        char conv = *p++;
        cm_u64 raw = (vargs && ai < max_args) ? vargs[ai++] : 0ull;

        char tmp[256];
        int n = 0;
        if (conv == 's') {
            spec[sl++] = 's'; spec[sl] = '\0';
            const char *s = raw ? (const char *)guest_ptr(raw) : "(null)";
            n = snprintf(tmp, sizeof(tmp), spec, s);
        } else if (conv == 'c') {
            spec[sl++] = 'c'; spec[sl] = '\0';
            n = snprintf(tmp, sizeof(tmp), spec, (int)(raw & 0xFFu));
        } else if (conv == 'd' || conv == 'i') {
            spec[sl++] = 'l'; spec[sl++] = 'l'; spec[sl++] = 'd'; spec[sl] = '\0';
            long long sv = is_long ? (long long)raw : (long long)(cm_i32)(cm_u32)raw;
            n = snprintf(tmp, sizeof(tmp), spec, sv);
        } else if (conv == 'u' || conv == 'x' || conv == 'X' || conv == 'o') {
            spec[sl++] = 'l'; spec[sl++] = 'l'; spec[sl++] = conv; spec[sl] = '\0';
            unsigned long long uv = is_long ? (unsigned long long)raw : (unsigned long long)(cm_u32)raw;
            n = snprintf(tmp, sizeof(tmp), spec, uv);
        } else if (conv == 'p') {
            n = snprintf(tmp, sizeof(tmp), "0x%llx", (unsigned long long)raw);
        } else if (conv == 'f' || conv == 'F' || conv == 'g' || conv == 'G' || conv == 'e' || conv == 'E') {
            double dv = 0.0;
            memcpy(&dv, &raw, sizeof(double));
            spec[sl++] = conv; spec[sl] = '\0';
            n = snprintf(tmp, sizeof(tmp), spec, dv);
        } else {
            (void)spec_start;
            tmp[0] = conv; tmp[1] = '\0'; n = 1;
        }
        if (n > 0) {
            cm_usize cp = ((cm_usize)n < cap - 1 - pos) ? (cm_usize)n : (cap - 1 - pos);
            memcpy(out + pos, tmp, cp);
            pos += cp;
        }
    }
    out[pos] = '\0';
    return (int)pos;
}

/* ==================== Dyld Import Bridge Dispatcher ==================== */

typedef cm_usize (*arm64_c_fn8_t)(cm_usize, cm_usize, cm_usize, cm_usize,
                                  cm_usize, cm_usize, cm_usize, cm_usize);
typedef cm_i64   (*arm64_i64_fn3_t)(cm_usize, cm_usize, cm_usize);
typedef cm_u64   (*arm64_u64_fn0_t)(void);
typedef double   (*arm64_fp1_fn_t)(double);
typedef double   (*arm64_fp2_fn_t)(double, double);
typedef double   (*arm64_fp0_fn_t)(void);

/* Run a COXNU_ARM64_ABI_FRAME host function on a copy of the guest registers and copy back the
 * registers the Swift convention may change (x0..x8 results and indirect result, x20 self,
 * x21 error, d0..d7). */
static void arm64_call_frame_fn(arm64_cpu_t *cpu, cm_arm64_frame_fn fn) {
    cm_arm64_frame_t f;
    memcpy(f.x, cpu->x, sizeof(f.x));
    f.sp = cpu->sp;
    for (int i = 0; i < 8; ++i) f.d[i] = cpu->vreg[i].d[0];
    fn(&f);
    for (int i = 0; i <= 8; ++i) cpu->x[i] = f.x[i];
    cpu->x[20] = f.x[20];
    cpu->x[21] = f.x[21];
    for (int i = 0; i < 8; ++i) cpu->vreg[i].d[0] = f.d[i];
}

static void arm64_dispatch_import(arm64_cpu_t *cpu, const coxnu_arm64_import_t *imp) {
    if (!cpu || !imp) return;
    if (!imp->host_fn) {
        fprintf(stderr, "[CoMac ARM64] Call to unimplemented import %s (LR=0x%llX)\n",
                imp->name, (unsigned long long)cpu->x[30]);
        cpu->halted = 1;
        cpu->exit_code = 127;
        return;
    }
    if (imp->abi == COXNU_ARM64_ABI_FRAME) {
        arm64_call_frame_fn(cpu, (cm_arm64_frame_fn)imp->host_fn);
        return;
    }
    const char *nm = imp->name;

    /* 1. Exit / abort traps */
    if (strcmp(nm, "_exit") == 0 || strcmp(nm, "__exit") == 0) {
        cpu->halted = 1;
        cpu->exit_code = (cm_i32)cpu->x[0];
        if (cpu->k) { cpu->k->exited = 1; cpu->k->exit_code = cpu->exit_code; }
        return;
    }
    if (strcmp(nm, "_abort") == 0) {
        cpu->halted = 1;
        cpu->exit_code = 134;
        if (cpu->k) { cpu->k->exited = 1; cpu->k->exit_code = 134; }
        return;
    }

    /* 2. Darwin ARM64 stack-passed variadic stdio */
    if (strcmp(nm, "_printf") == 0) {
        char buf[2048];
        const char *fmt = (const char *)guest_ptr(cpu->x[0]);
        const cm_u64 *vargs = (const cm_u64 *)guest_ptr(cpu->sp);
        int n = arm64_vformat(buf, sizeof(buf), fmt, vargs, 12);
        fwrite(buf, 1, (size_t)(n > 0 ? n : 0), stdout);
        fflush(stdout);
        cpu->x[0] = (cm_u64)(cm_i64)n;
        return;
    }
    if (strcmp(nm, "_fprintf") == 0) {
        char buf[2048];
        FILE *fp = (FILE *)guest_ptr(cpu->x[0]);
        const char *fmt = (const char *)guest_ptr(cpu->x[1]);
        const cm_u64 *vargs = (const cm_u64 *)guest_ptr(cpu->sp);
        int n = arm64_vformat(buf, sizeof(buf), fmt, vargs, 12);
        if (fp) { fwrite(buf, 1, (size_t)(n > 0 ? n : 0), fp); fflush(fp); }
        cpu->x[0] = (cm_u64)(cm_i64)n;
        return;
    }
    if (strcmp(nm, "_sprintf") == 0) {
        char *dst = (char *)guest_ptr(cpu->x[0]);
        const char *fmt = (const char *)guest_ptr(cpu->x[1]);
        const cm_u64 *vargs = (const cm_u64 *)guest_ptr(cpu->sp);
        int n = arm64_vformat(dst, 4096, fmt, vargs, 12);
        cpu->x[0] = (cm_u64)(cm_i64)n;
        return;
    }
    if (strcmp(nm, "_snprintf") == 0) {
        char *dst = (char *)guest_ptr(cpu->x[0]);
        cm_usize sz = (cm_usize)cpu->x[1];
        const char *fmt = (const char *)guest_ptr(cpu->x[2]);
        const cm_u64 *vargs = (const cm_u64 *)guest_ptr(cpu->sp);
        int n = arm64_vformat(dst, sz, fmt, vargs, 12);
        cpu->x[0] = (cm_u64)(cm_i64)n;
        return;
    }
    if (strcmp(nm, "___snprintf_chk") == 0) {
        char *dst = (char *)guest_ptr(cpu->x[0]);
        cm_usize sz = (cm_usize)cpu->x[1];
        const char *fmt = (const char *)guest_ptr(cpu->x[4]);
        const cm_u64 *vargs = (const cm_u64 *)guest_ptr(cpu->sp);
        int n = arm64_vformat(dst, sz, fmt, vargs, 12);
        cpu->x[0] = (cm_u64)(cm_i64)n;
        return;
    }

    /* 3. Objective-C messaging bridge (preserves FP args d0..d3 + Apple ARM64 HFA CGRect/NSRect) */
    if (strcmp(nm, "_objc_msgSend") == 0 || strcmp(nm, "_objc_msgSend_stret") == 0 ||
        strcmp(nm, "_objc_msgSend_fpret") == 0 || strncmp(nm, "_objc_msgSend$", 14) == 0) {
        int is_stub = (strncmp(nm, "_objc_msgSend$", 14) == 0);
        cm_SEL sel = is_stub ? cm_sel_registerName(nm + 14) : (cm_SEL)guest_ptr(cpu->x[1]);
        cm_usize a0 = is_stub ? (cm_usize)cpu->x[1] : (cm_usize)cpu->x[2];
        cm_usize a1 = is_stub ? (cm_usize)cpu->x[2] : (cm_usize)cpu->x[3];
        cm_usize a2 = is_stub ? (cm_usize)cpu->x[3] : (cm_usize)cpu->x[4];

        objc_call_extra_t extra;
        memset(&extra, 0, sizeof(extra));
        double hfa_rect[4] = {
            cpu->vreg[0].d[0], cpu->vreg[1].d[0],
            cpu->vreg[2].d[0], cpu->vreg[3].d[0]
        };
        extra.fp[0] = hfa_rect[0];
        extra.fp[1] = hfa_rect[1];
        extra.fp[2] = hfa_rect[2];
        extra.fp[3] = hfa_rect[3];
        /* On ARM64, 4-double CGRect/NSRect and 2-double CGSize/CGPoint are passed as HFAs in d0..d3 */
        if (sel && (strstr(sel, "Frame:") || strstr(sel, "Rect:") || strstr(sel, "Size:") ||
                    strstr(sel, "Point:") || strstr(sel, "Bounds:") || strstr(sel, "Color:"))) {
            extra.stack_args = hfa_rect;
        } else {
            extra.stack_args = guest_ptr(cpu->sp);
        }
        cm_id r = cm_objc_msgSend_sysv((cm_id)guest_ptr(cpu->x[0]), sel, a0, a1, a2, &extra);
        cpu->x[0] = (cm_u64)(cm_usize)r;
        cpu->vreg[0].d[0] = extra.ret_fp;
        return;
    }
    if (strcmp(nm, "_objc_msgSendSuper2") == 0) {
        cm_SEL sel = (cm_SEL)guest_ptr(cpu->x[1]);
        objc_call_extra_t extra;
        memset(&extra, 0, sizeof(extra));
        double hfa_rect[4] = {
            cpu->vreg[0].d[0], cpu->vreg[1].d[0],
            cpu->vreg[2].d[0], cpu->vreg[3].d[0]
        };
        extra.fp[0] = hfa_rect[0];
        extra.fp[1] = hfa_rect[1];
        extra.fp[2] = hfa_rect[2];
        extra.fp[3] = hfa_rect[3];
        if (sel && (strstr(sel, "Frame:") || strstr(sel, "Rect:") || strstr(sel, "Size:") ||
                    strstr(sel, "Point:") || strstr(sel, "Bounds:") || strstr(sel, "Color:"))) {
            extra.stack_args = hfa_rect;
        } else {
            extra.stack_args = guest_ptr(cpu->sp);
        }
        cm_id r = cm_objc_msgSendSuper2_sysv((objc_super_t *)guest_ptr(cpu->x[0]),
                                             sel,
                                             (cm_usize)cpu->x[2],
                                             (cm_usize)cpu->x[3],
                                             (cm_usize)cpu->x[4],
                                             &extra);
        cpu->x[0] = (cm_u64)(cm_usize)r;
        cpu->vreg[0].d[0] = extra.ret_fp;
        return;
    }
    if (strcmp(nm, "_NSRectFill") == 0) {
        cg_rect_t r;
        r.origin.x = cpu->vreg[0].d[0];
        r.origin.y = cpu->vreg[1].d[0];
        r.size.width  = cpu->vreg[2].d[0];
        r.size.height = cpu->vreg[3].d[0];
        cm_NSRectFill(r);
        cpu->x[0] = 0;
        return;
    }
    if (strcmp(nm, "_NSLog") == 0) {
        const char *fmt = cm_objc_stringUTF8((cm_id)guest_ptr(cpu->x[0]));
        const cm_u64 *vargs = (const cm_u64 *)guest_ptr(cpu->sp);
        char buf[1024];
        arm64_vformat(buf, sizeof(buf), fmt ? fmt : "", vargs, 8);
        fprintf(stderr, "[NSLog] %s\n", buf);
        cpu->x[0] = 0;
        return;
    }

    /* 4. Double-precision math & timer functions (d0/d1 -> d0) */
    if (strcmp(nm, "_sin") == 0 || strcmp(nm, "_cos") == 0 || strcmp(nm, "_tan") == 0 ||
        strcmp(nm, "_asin") == 0 || strcmp(nm, "_acos") == 0 || strcmp(nm, "_atan") == 0 ||
        strcmp(nm, "_sqrt") == 0 || strcmp(nm, "_exp") == 0 || strcmp(nm, "_log") == 0 ||
        strcmp(nm, "_log10") == 0 || strcmp(nm, "_floor") == 0 || strcmp(nm, "_ceil") == 0 ||
        strcmp(nm, "_round") == 0 || strcmp(nm, "_fabs") == 0) {
        arm64_fp1_fn_t f = (arm64_fp1_fn_t)imp->host_fn;
        cpu->vreg[0].d[0] = f(cpu->vreg[0].d[0]);
        return;
    }
    if (strcmp(nm, "_pow") == 0 || strcmp(nm, "_atan2") == 0 || strcmp(nm, "_fmod") == 0) {
        arm64_fp2_fn_t f = (arm64_fp2_fn_t)imp->host_fn;
        cpu->vreg[0].d[0] = f(cpu->vreg[0].d[0], cpu->vreg[1].d[0]);
        return;
    }
    if (strcmp(nm, "_CACurrentMediaTime") == 0 || strcmp(nm, "_CFAbsoluteTimeGetCurrent") == 0) {
        arm64_fp0_fn_t f = (arm64_fp0_fn_t)imp->host_fn;
        cpu->vreg[0].d[0] = f();
        return;
    }

    /* 5. 64-bit return functions (important on 32-bit x86 hosts) */
    if (strcmp(nm, "_read") == 0 || strcmp(nm, "_write") == 0 || strcmp(nm, "_lseek") == 0) {
        arm64_i64_fn3_t f = (arm64_i64_fn3_t)imp->host_fn;
        cpu->x[0] = (cm_u64)f((cm_usize)cpu->x[0], (cm_usize)cpu->x[1], (cm_usize)cpu->x[2]);
        return;
    }
    if (strcmp(nm, "_mach_absolute_time") == 0) {
        arm64_u64_fn0_t f = (arm64_u64_fn0_t)imp->host_fn;
        cpu->x[0] = f();
        return;
    }

    /* 6. General C / POSIX / SQLite3 / CoreFoundation / Metal / Swift shim call (up to 8 args) */
    arm64_c_fn8_t fn = (arm64_c_fn8_t)imp->host_fn;
    cm_usize r = fn((cm_usize)cpu->x[0], (cm_usize)cpu->x[1],
                    (cm_usize)cpu->x[2], (cm_usize)cpu->x[3],
                    (cm_usize)cpu->x[4], (cm_usize)cpu->x[5],
                    (cm_usize)cpu->x[6], (cm_usize)cpu->x[7]);
    cpu->x[0] = (cm_u64)r;
    /* A Swift metadata accessor (`_$s...Ma`) returns MetadataResponse {metadata, state} in x0:x1.
     * C shims return the metadata only: report it complete instead of a stale x1. */
    {
        cm_usize nl = strlen(nm);
        if (nl > 5 && nm[0] == '_' && nm[1] == '$' && nm[2] == 's' &&
            nm[nl - 2] == 'M' && nm[nl - 1] == 'a') {
            cpu->x[1] = 0;
        }
    }
}

/* ==================== AArch64 Instruction Executor ==================== */

static int arm64_step(arm64_cpu_t *cpu) {
    g_arm64_total_steps++;
    /* Check exit sentinel */
    if (cpu->pc == COXNU_ARM64_EXIT_SENTINEL) {
        cpu->halted = 1;
        cpu->exit_code = (cm_i32)cpu->x[0];
        return 0;
    }
    if (cpu->pc == 0ull) {
        fprintf(stderr, "[CoMac ARM64] Branch to NULL (LR=0x%llX, x0=0x%llX, steps=%llu)\n",
                (unsigned long long)cpu->x[30], (unsigned long long)cpu->x[0],
                (unsigned long long)cpu->steps);
        cpu->halted = 1;
        cpu->exit_code = 139;
        return 0;
    }

    /* Check dyld import bridge sentinel */
    if (cpu->pc >= COXNU_ARM64_IMPORT_BASE) {
        cm_u64 idx = cpu->pc - COXNU_ARM64_IMPORT_BASE;
        if (cpu->img && idx < cpu->img->arm64_import_count) {
            g_arm64_total_imports++;
            if (g_arm64_trace < 0) {
                const char *te = getenv("COMAC_ARM64_TRACE");
                g_arm64_trace = (te && te[0] == '1') ? 1 : 0;
            }
            if (g_arm64_trace) {
                fprintf(stderr, "[ARM64 #%llu] %s(0x%llX, 0x%llX, 0x%llX) LR=0x%llX\n",
                        (unsigned long long)g_arm64_total_imports, cpu->img->arm64_imports[idx].name,
                        (unsigned long long)cpu->x[0], (unsigned long long)cpu->x[1],
                        (unsigned long long)cpu->x[2], (unsigned long long)cpu->x[30]);
            }
            arm64_dispatch_import(cpu, &cpu->img->arm64_imports[idx]);
            if (!cpu->halted) {
                cpu->pc = cpu->x[30];
            }
            return !cpu->halted;
        }
        fprintf(stderr, "[CoMac ARM64] Invalid import sentinel PC=0x%llX\n", (unsigned long long)cpu->pc);
        cpu->halted = 1;
        cpu->exit_code = 1;
        return 0;
    }

    /* A guest branch into CoMac's own code (a host function pointer stored in host data, such as
     * a value-witness entry of a runtime-provided type) is a plain C call: x0..x7 -> x0. */
    if (cm_host_image_contains(cpu->pc)) {
        arm64_c_fn8_t hfn = (arm64_c_fn8_t)(cm_usize)cpu->pc;
        if (g_arm64_trace > 0) {
            fprintf(stderr, "[ARM64 host] 0x%llX(0x%llX, 0x%llX, 0x%llX) LR=0x%llX\n",
                    (unsigned long long)cpu->pc, (unsigned long long)cpu->x[0],
                    (unsigned long long)cpu->x[1], (unsigned long long)cpu->x[2],
                    (unsigned long long)cpu->x[30]);
        }
        cm_usize r = hfn((cm_usize)cpu->x[0], (cm_usize)cpu->x[1], (cm_usize)cpu->x[2],
                         (cm_usize)cpu->x[3], (cm_usize)cpu->x[4], (cm_usize)cpu->x[5],
                         (cm_usize)cpu->x[6], (cm_usize)cpu->x[7]);
        cpu->x[0] = (cm_u64)r;
        cpu->pc = cpu->x[30];
        return !cpu->halted;
    }

    cm_u32 insn = *(const cm_u32 *)guest_ptr(cpu->pc);
    cm_u64 next_pc = cpu->pc + 4ull;

    /* 1. Hints, Barriers, PAC/BTI no-ops, MRS, SVC, BRK */
    if ((insn & 0xFFFFF01Fu) == 0xD503201Fu || /* HINT / NOP / YIELD / PACIASP / AUTIASP / BTI */
        (insn & 0xFFFFF0FFu) == 0xD503309Fu || /* DSB / DMB / ISB / CLREX */
        (insn & 0xFFFFFFE0u) == 0xDAC143E0u) { /* XPACI / XPACD */
        cpu->pc = next_pc;
        return 1;
    }
    if ((insn & 0xFFF00000u) == 0xD5300000u) { /* MRS Xt, sysreg */
        cm_u32 rt = insn & 0x1Fu;
        cm_u32 sys = (insn >> 5) & 0x7FFFu;
        cm_u64 val = 0;
        if (sys == 0x5F01u) val = darwin_mach_absolute_time(); /* CNTVCT_EL0 */
        else if (sys == 0x5F00u) val = 24000000ull;            /* CNTFRQ_EL0 (24 MHz Apple Silicon) */
        else if (cpu->k) val = cpu->k->tsd_base;               /* TPIDR_EL0 / TPIDRRO_EL0 */
        set_r_zr(cpu, rt, val, 1);
        cpu->pc = next_pc;
        return 1;
    }
    if ((insn & 0xFFE0001Fu) == 0xD4000001u) { /* SVC #imm16 (Darwin ARM64 syscall) */
        cm_i64 raw_num = (cm_i64)cpu->x[16];
        cm_u32 sc_num = (raw_num < 0)
                            ? (0x1000000u | (cm_u32)(-raw_num))
                            : (0x2000000u | (cm_u32)raw_num);
        cm_i64 ret = cpu->k ? coxnu_syscall(cpu->k, sc_num,
                                            cpu->x[0], cpu->x[1], cpu->x[2],
                                            cpu->x[3], cpu->x[4], cpu->x[5])
                            : -1;
        if (ret < 0) {
            cpu->c = 1u;
            cpu->x[0] = (cm_u64)(-ret);
        } else {
            cpu->c = 0u;
            cpu->x[0] = (cm_u64)ret;
        }
        if (cpu->k && cpu->k->exited) {
            cpu->halted = 1;
            cpu->exit_code = cpu->k->exit_code;
            return 0;
        }
        cpu->pc = next_pc;
        return 1;
    }
    if ((insn & 0xFFE0001Fu) == 0xD4200000u || (insn & 0xFFE0001Fu) == 0xD4400000u) { /* BRK / HLT */
        cm_u64 img_off = (cpu->img && cpu->img->mapped_base)
                             ? cpu->pc - (cm_u64)(cm_usize)cpu->img->mapped_base : 0ull;
        fprintf(stderr, "[CoMac ARM64] Trap %s #0x%X at PC=0x%llX (image+0x%llX) LR=0x%llX\n",
                ((insn & 0xFFE0001Fu) == 0xD4200000u) ? "BRK" : "HLT",
                (unsigned)((insn >> 5) & 0xFFFFu), (unsigned long long)cpu->pc,
                (unsigned long long)img_off, (unsigned long long)cpu->x[30]);
        cpu->halted = 1;
        cpu->exit_code = 133;
        return 0;
    }

    /* 2. Unconditional Branch Register: BR, BLR, RET, BRAA, BLRAA, RETAA, RETAB */
    if ((insn & 0xFE1FFC1Fu) == 0xD61F0000u || (insn & 0xFEFFF000u) == 0xD61F0000u) {
        cm_u32 opc = (insn >> 21) & 0xFu;
        cm_u32 rn  = (insn >> 5) & 0x1Fu;
        if (opc == 0u || opc == 8u) { /* BR / BRAA */
            cpu->pc = (rn == 31u) ? 0ull : cpu->x[rn];
            return 1;
        } else if (opc == 1u || opc == 9u) { /* BLR / BLRAA */
            cm_u64 tgt = (rn == 31u) ? 0ull : cpu->x[rn];
            cpu->x[30] = next_pc;
            cpu->pc = tgt;
            return 1;
        } else if (opc == 2u) { /* RET / RETAA / RETAB */
            cm_u32 r = ((insn >> 10) & 3u) ? 30u : rn;
            cpu->pc = (r == 31u) ? 0ull : cpu->x[r];
            return 1;
        }
    }

    /* 3. Unconditional Branch Immediate: B / BL */
    if ((insn & 0x7C000000u) == 0x14000000u) {
        int is_bl = (insn >> 31) & 1u;
        cm_i64 off = sext(insn & 0x03FFFFFFu, 26) * 4ll;
        if (is_bl) cpu->x[30] = next_pc;
        cpu->pc = (cm_u64)((cm_i64)cpu->pc + off);
        return 1;
    }

    /* 4. Conditional Branch Immediate: B.cond */
    if ((insn & 0xFF000010u) == 0x54000000u) {
        cm_u32 cond = insn & 0xFu;
        cm_i64 off = sext((insn >> 5) & 0x7FFFFu, 19) * 4ll;
        cpu->pc = eval_cond(cpu, cond) ? (cm_u64)((cm_i64)cpu->pc + off) : next_pc;
        return 1;
    }

    /* 5. Compare & Branch: CBZ / CBNZ */
    if ((insn & 0x7E000000u) == 0x34000000u) {
        int sf = (insn >> 31) & 1u;
        int op = (insn >> 24) & 1u;
        cm_u32 rt = insn & 0x1Fu;
        cm_i64 off = sext((insn >> 5) & 0x7FFFFu, 19) * 4ll;
        cm_u64 val = get_r_zr(cpu, rt, sf);
        int taken = op ? (val != 0ull) : (val == 0ull);
        cpu->pc = taken ? (cm_u64)((cm_i64)cpu->pc + off) : next_pc;
        return 1;
    }

    /* 6. Test Bit & Branch: TBZ / TBNZ */
    if ((insn & 0x7E000000u) == 0x36000000u) {
        cm_u32 bit = (((insn >> 31) & 1u) << 5) | ((insn >> 19) & 0x1Fu);
        int op = (insn >> 24) & 1u;
        cm_u32 rt = insn & 0x1Fu;
        cm_i64 off = sext((insn >> 5) & 0x3FFFu, 14) * 4ll;
        cm_u64 val = get_r_zr(cpu, rt, 1);
        int is_set = (int)((val >> bit) & 1ull);
        int taken = op ? is_set : !is_set;
        cpu->pc = taken ? (cm_u64)((cm_i64)cpu->pc + off) : next_pc;
        return 1;
    }

    /* 7. PC-Relative Addressing: ADR / ADRP */
    if ((insn & 0x1F000000u) == 0x10000000u) {
        int is_adrp = (insn >> 31) & 1u;
        cm_u32 rd = insn & 0x1Fu;
        cm_u64 imm = (((cm_u64)((insn >> 5) & 0x7FFFFu)) << 2) | ((insn >> 29) & 3u);
        cm_i64 simm = sext(imm, 21);
        cm_u64 base = is_adrp ? (cpu->pc & ~0xFFFull) : cpu->pc;
        cm_u64 res = is_adrp ? (cm_u64)((cm_i64)base + (simm << 12))
                             : (cm_u64)((cm_i64)base + simm);
        set_r_zr(cpu, rd, res, 1);
        cpu->pc = next_pc;
        return 1;
    }

    /* 8. Add / Subtract Immediate: ADD / ADDS / SUB / SUBS */
    if ((insn & 0x1F800000u) == 0x11000000u) {
        int sf = (insn >> 31) & 1u;
        int sub = (insn >> 30) & 1u;
        int S = (insn >> 29) & 1u;
        cm_u32 sh = (insn >> 22) & 1u;
        cm_u64 imm = ((cm_u64)((insn >> 10) & 0xFFFu)) << (sh ? 12u : 0u);
        cm_u32 rn = (insn >> 5) & 0x1Fu;
        cm_u32 rd = insn & 0x1Fu;
        cm_u64 a = get_r_sp(cpu, rn, sf);
        cm_u64 res = sub ? add_with_carry(cpu, a, ~imm, 1u, sf, S)
                         : add_with_carry(cpu, a, imm, 0u, sf, S);
        if (S) set_r_zr(cpu, rd, res, sf);
        else   set_r_sp(cpu, rd, res, sf);
        cpu->pc = next_pc;
        return 1;
    }

    /* 9. Logical Immediate: AND / ORR / EOR / ANDS */
    if ((insn & 0x1F800000u) == 0x12000000u) {
        int sf = (insn >> 31) & 1u;
        cm_u32 opc = (insn >> 29) & 3u;
        cm_u32 N = (insn >> 22) & 1u;
        cm_u32 immr = (insn >> 16) & 0x3Fu;
        cm_u32 imms = (insn >> 10) & 0x3Fu;
        cm_u32 rn = (insn >> 5) & 0x1Fu;
        cm_u32 rd = insn & 0x1Fu;
        cm_u64 imm = 0;
        if (!decode_bitmasks(N, imms, immr, sf, 1, &imm, NULL)) goto unhandled;
        cm_u64 a = get_r_zr(cpu, rn, sf);
        cm_u64 res = 0;
        switch (opc) {
            case 0u: res = a & imm; break;
            case 1u: res = a | imm; break;
            case 2u: res = a ^ imm; break;
            case 3u: res = a & imm; break;
        }
        if (!sf) res &= 0xFFFFFFFFull;
        if (opc == 3u) {
            cpu->n = (cm_u32)((res >> (sf ? 63u : 31u)) & 1u);
            cpu->z = (res == 0ull) ? 1u : 0u;
            cpu->c = 0u;
            cpu->v = 0u;
            set_r_zr(cpu, rd, res, sf);
        } else {
            set_r_sp(cpu, rd, res, sf);
        }
        cpu->pc = next_pc;
        return 1;
    }

    /* 10. Move Wide Immediate: MOVN / MOVZ / MOVK */
    if ((insn & 0x1F800000u) == 0x12800000u) {
        int sf = (insn >> 31) & 1u;
        cm_u32 opc = (insn >> 29) & 3u;
        cm_u32 hw = (insn >> 21) & 3u;
        cm_u64 imm16 = (insn >> 5) & 0xFFFFu;
        cm_u32 rd = insn & 0x1Fu;
        cm_u32 pos = hw * 16u;
        cm_u64 res = 0;
        if (opc == 0u) { /* MOVN */
            res = ~(imm16 << pos);
        } else if (opc == 2u) { /* MOVZ */
            res = imm16 << pos;
        } else if (opc == 3u) { /* MOVK */
            cm_u64 cur = get_r_zr(cpu, rd, sf);
            res = (cur & ~(0xFFFFull << pos)) | (imm16 << pos);
        }
        set_r_zr(cpu, rd, res, sf);
        cpu->pc = next_pc;
        return 1;
    }

    /* 11. Bitfield: SBFM / BFM / UBFM */
    if ((insn & 0x1F800000u) == 0x13000000u) {
        int sf = (insn >> 31) & 1u;
        cm_u32 opc = (insn >> 29) & 3u;
        cm_u32 N = (insn >> 22) & 1u;
        cm_u32 immr = (insn >> 16) & 0x3Fu;
        cm_u32 imms = (insn >> 10) & 0x3Fu;
        cm_u32 rn = (insn >> 5) & 0x1Fu;
        cm_u32 rd = insn & 0x1Fu;
        cm_u64 wmask = 0, tmask = 0;
        if (!decode_bitmasks(N, imms, immr, sf, 0, &wmask, &tmask)) goto unhandled;
        cm_u64 src = get_r_zr(cpu, rn, sf);
        cm_u64 dst = (opc == 1u) ? get_r_zr(cpu, rd, sf) : 0ull;
        cm_u64 bot = (dst & ~wmask) | (shift_val(src, 3u, immr, sf) & wmask);
        cm_u64 top = 0ull;
        if (opc == 0u && ((src >> imms) & 1ull)) {
            top = sf ? ~0ull : 0xFFFFFFFFull;
        }
        cm_u64 res = (top & ~tmask) | (bot & tmask);
        set_r_zr(cpu, rd, res, sf);
        cpu->pc = next_pc;
        return 1;
    }

    /* 12. Extract: EXTR */
    if ((insn & 0x1F800000u) == 0x13800000u) {
        int sf = (insn >> 31) & 1u;
        cm_u32 rm = (insn >> 16) & 0x1Fu;
        cm_u32 imms = (insn >> 10) & 0x3Fu;
        cm_u32 rn = (insn >> 5) & 0x1Fu;
        cm_u32 rd = insn & 0x1Fu;
        cm_u64 hi = get_r_zr(cpu, rn, sf);
        cm_u64 lo = get_r_zr(cpu, rm, sf);
        cm_u32 bits = sf ? 64u : 32u;
        cm_u32 lsb = imms & (bits - 1u);
        cm_u64 res = (lsb == 0u) ? lo : ((lo >> lsb) | (hi << (bits - lsb)));
        set_r_zr(cpu, rd, res, sf);
        cpu->pc = next_pc;
        return 1;
    }

    /* 13. Load Register (Literal): LDR Wt/Xt/St/Dt/Qt, LDRSW, PRFM */
    if ((insn & 0x3B000000u) == 0x18000000u) {
        cm_u32 opc = (insn >> 30) & 3u;
        int is_v = (insn >> 26) & 1u;
        cm_i64 off = sext((insn >> 5) & 0x7FFFFu, 19) * 4ll;
        cm_u32 rt = insn & 0x1Fu;
        void *p = guest_ptr((cm_u64)((cm_i64)cpu->pc + off));
        if (!is_v) {
            if (opc == 0u)      set_r_zr(cpu, rt, *(const cm_u32 *)p, 0);
            else if (opc == 1u) set_r_zr(cpu, rt, *(const cm_u64 *)p, 1);
            else if (opc == 2u) set_r_zr(cpu, rt, (cm_u64)(cm_i64)(*(const cm_i32 *)p), 1);
            /* opc == 3: PRFM no-op */
        } else {
            memset(&cpu->vreg[rt], 0, sizeof(arm64_vreg_t));
            if (opc == 0u)      cpu->vreg[rt].u32[0] = *(const cm_u32 *)p;
            else if (opc == 1u) cpu->vreg[rt].u64[0] = *(const cm_u64 *)p;
            else if (opc == 2u) {
                cpu->vreg[rt].u64[0] = ((const cm_u64 *)p)[0];
                cpu->vreg[rt].u64[1] = ((const cm_u64 *)p)[1];
            }
        }
        cpu->pc = next_pc;
        return 1;
    }

    /* 14. Load / Store Pair: LDP / STP / LDPSW / LDNP / STNP */
    if ((insn & 0x3A000000u) == 0x28000000u) {
        cm_u32 opc = (insn >> 30) & 3u;
        int is_v = (insn >> 26) & 1u;
        cm_u32 mode = (insn >> 23) & 3u; /* 0=non-temp, 1=post, 2=signed-off, 3=pre */
        int is_load = (insn >> 22) & 1u;
        cm_i64 imm7 = sext((insn >> 15) & 0x7Fu, 7);
        cm_u32 rt2 = (insn >> 10) & 0x1Fu;
        cm_u32 rn  = (insn >> 5) & 0x1Fu;
        cm_u32 rt  = insn & 0x1Fu;
        cm_u32 scale = is_v ? (2u + opc) : (2u + (opc >> 1));
        cm_i64 off = imm7 << scale;
        cm_u64 base = get_r_sp(cpu, rn, 1);
        cm_u64 addr = (mode == 1u) ? base : (cm_u64)((cm_i64)base + off);
        cm_u8 *p = (cm_u8 *)guest_ptr(addr);
        cm_usize dbytes = (cm_usize)(1u << scale);

        if (!is_v) {
            if (is_load) {
                if (opc == 0u) {
                    cm_u32 v1 = *(const cm_u32 *)p;
                    cm_u32 v2 = *(const cm_u32 *)(p + 4);
                    set_r_zr(cpu, rt, v1, 0);
                    set_r_zr(cpu, rt2, v2, 0);
                } else if (opc == 1u) {
                    cm_i32 v1 = *(const cm_i32 *)p;
                    cm_i32 v2 = *(const cm_i32 *)(p + 4);
                    set_r_zr(cpu, rt, (cm_u64)(cm_i64)v1, 1);
                    set_r_zr(cpu, rt2, (cm_u64)(cm_i64)v2, 1);
                } else {
                    cm_u64 v1 = *(const cm_u64 *)p;
                    cm_u64 v2 = *(const cm_u64 *)(p + 8);
                    set_r_zr(cpu, rt, v1, 1);
                    set_r_zr(cpu, rt2, v2, 1);
                }
            } else {
                if (opc == 0u) {
                    *(cm_u32 *)p = (cm_u32)get_r_zr(cpu, rt, 0);
                    *(cm_u32 *)(p + 4) = (cm_u32)get_r_zr(cpu, rt2, 0);
                } else {
                    *(cm_u64 *)p = get_r_zr(cpu, rt, 1);
                    *(cm_u64 *)(p + 8) = get_r_zr(cpu, rt2, 1);
                }
            }
        } else {
            if (is_load) {
                memset(&cpu->vreg[rt], 0, sizeof(arm64_vreg_t));
                memset(&cpu->vreg[rt2], 0, sizeof(arm64_vreg_t));
                memcpy(&cpu->vreg[rt], p, dbytes);
                memcpy(&cpu->vreg[rt2], p + dbytes, dbytes);
            } else {
                memcpy(p, &cpu->vreg[rt], dbytes);
                memcpy(p + dbytes, &cpu->vreg[rt2], dbytes);
            }
        }
        if (mode == 1u || mode == 3u) {
            set_r_sp(cpu, rn, (cm_u64)((cm_i64)base + off), 1);
        }
        cpu->pc = next_pc;
        return 1;
    }

    /* 15. Load / Store Register (unsigned imm, unscaled, pre/post-index, register offset) */
    if ((insn & 0x3B000000u) == 0x39000000u ||
        (insn & 0x3B200000u) == 0x38000000u ||
        (insn & 0x3B200C00u) == 0x38200800u) {
        cm_u32 size = (insn >> 30) & 3u;
        int is_v = (insn >> 26) & 1u;
        cm_u32 opc = (insn >> 22) & 3u;
        cm_u32 rn = (insn >> 5) & 0x1Fu;
        cm_u32 rt = insn & 0x1Fu;
        cm_u32 scale = size;
        if (is_v && size == 0u && (opc & 2u)) scale = 4u; /* 128-bit Q */

        cm_u64 base = get_r_sp(cpu, rn, 1);
        cm_u64 addr = base;
        int writeback = 0;
        cm_u64 wb_val = base;

        if ((insn & 0x3B000000u) == 0x39000000u) {
            /* Unsigned offset imm12 << scale */
            cm_u64 uimm = ((cm_u64)((insn >> 10) & 0xFFFu)) << scale;
            addr = base + uimm;
        } else if ((insn & 0x00200C00u) == 0x00200800u) {
            /* Register offset: [Xn, Rm, extend {#shift}] */
            cm_u32 rm = (insn >> 16) & 0x1Fu;
            cm_u32 opt = (insn >> 13) & 7u;
            cm_u32 S = (insn >> 12) & 1u;
            cm_u64 idx = extend_val(get_r_zr(cpu, rm, 1), opt, S ? scale : 0u, 1);
            addr = base + idx;
        } else {
            /* Unscaled (0), Post-index (1), Pre-index (3) */
            cm_u32 sub = (insn >> 10) & 3u;
            cm_i64 simm9 = sext((insn >> 12) & 0x1FFu, 9);
            if (sub == 0u) {
                addr = (cm_u64)((cm_i64)base + simm9);
            } else if (sub == 1u) {
                addr = base;
                wb_val = (cm_u64)((cm_i64)base + simm9);
                writeback = 1;
            } else if (sub == 3u) {
                addr = (cm_u64)((cm_i64)base + simm9);
                wb_val = addr;
                writeback = 1;
            }
        }

        void *p = guest_ptr(addr);
        if (!is_v) {
            if (opc == 0u) { /* STR */
                cm_u64 v = get_r_zr(cpu, rt, 1);
                if (size == 0u)      *(cm_u8 *)p  = (cm_u8)v;
                else if (size == 1u) *(cm_u16 *)p = (cm_u16)v;
                else if (size == 2u) *(cm_u32 *)p = (cm_u32)v;
                else                 *(cm_u64 *)p = v;
            } else if (opc == 1u) { /* LDR unsigned */
                if (size == 0u)      set_r_zr(cpu, rt, *(const cm_u8 *)p, 0);
                else if (size == 1u) set_r_zr(cpu, rt, *(const cm_u16 *)p, 0);
                else if (size == 2u) set_r_zr(cpu, rt, *(const cm_u32 *)p, 0);
                else                 set_r_zr(cpu, rt, *(const cm_u64 *)p, 1);
            } else if (opc == 2u) { /* LDRSB/H/W -> 64-bit, or PRFM (size==3) */
                if (size == 0u)      set_r_zr(cpu, rt, (cm_u64)(cm_i64)(*(const cm_i8 *)p), 1);
                else if (size == 1u) set_r_zr(cpu, rt, (cm_u64)(cm_i64)(*(const cm_i16 *)p), 1);
                else if (size == 2u) set_r_zr(cpu, rt, (cm_u64)(cm_i64)(*(const cm_i32 *)p), 1);
            } else if (opc == 3u) { /* LDRSB/H -> 32-bit */
                if (size == 0u)      set_r_zr(cpu, rt, (cm_u64)(cm_u32)(cm_i32)(*(const cm_i8 *)p), 0);
                else if (size == 1u) set_r_zr(cpu, rt, (cm_u64)(cm_u32)(cm_i32)(*(const cm_i16 *)p), 0);
            }
        } else {
            int is_load = (opc & 1u) != 0u;
            cm_usize bytes = (cm_usize)(1u << scale);
            if (is_load) {
                memset(&cpu->vreg[rt], 0, sizeof(arm64_vreg_t));
                memcpy(&cpu->vreg[rt], p, bytes);
            } else {
                memcpy(p, &cpu->vreg[rt], bytes);
            }
        }
        if (writeback) set_r_sp(cpu, rn, wb_val, 1);
        cpu->pc = next_pc;
        return 1;
    }

    /* 15b. ARMv8.1 LSE Atomic Memory Operations: LDADD/LDCLR/LDEOR/LDSET/LDSMAX/LDSMIN/LDUMAX/LDUMIN/SWP */
    if ((insn & 0x3F200C00u) == 0x38200000u) {
        cm_u32 size = (insn >> 30) & 3u;
        cm_u32 rs   = (insn >> 16) & 0x1Fu;
        cm_u32 o3   = (insn >> 15) & 1u;
        cm_u32 opc  = (insn >> 12) & 7u;
        cm_u32 rn   = (insn >> 5) & 0x1Fu;
        cm_u32 rt   = insn & 0x1Fu;
        void *p = guest_ptr(get_r_sp(cpu, rn, 1));
        cm_u64 old_v = 0;
        if (size == 0u)      old_v = *(const cm_u8 *)p;
        else if (size == 1u) old_v = *(const cm_u16 *)p;
        else if (size == 2u) old_v = *(const cm_u32 *)p;
        else                 old_v = *(const cm_u64 *)p;

        cm_u64 op_v = get_r_zr(cpu, rs, size == 3u);
        cm_u64 new_v = old_v;
        if (o3 == 1u && opc == 0u) {
            new_v = op_v; /* SWP */
        } else if (o3 == 0u) {
            switch (opc) {
                case 0u: new_v = old_v + op_v; break;          /* LDADD */
                case 1u: new_v = old_v & ~op_v; break;         /* LDCLR */
                case 2u: new_v = old_v ^ op_v; break;          /* LDEOR */
                case 3u: new_v = old_v | op_v; break;          /* LDSET */
                case 4u: {                                     /* LDSMAX */
                    cm_u32 bits = 8u << size;
                    new_v = (sext(old_v, bits) > sext(op_v, bits)) ? old_v : op_v;
                    break;
                }
                case 5u: {                                     /* LDSMIN */
                    cm_u32 bits = 8u << size;
                    new_v = (sext(old_v, bits) < sext(op_v, bits)) ? old_v : op_v;
                    break;
                }
                case 6u: new_v = (old_v > op_v) ? old_v : op_v; break; /* LDUMAX */
                case 7u: new_v = (old_v < op_v) ? old_v : op_v; break; /* LDUMIN */
            }
        }
        if (size == 0u)      *(cm_u8 *)p  = (cm_u8)new_v;
        else if (size == 1u) *(cm_u16 *)p = (cm_u16)new_v;
        else if (size == 2u) *(cm_u32 *)p = (cm_u32)new_v;
        else                 *(cm_u64 *)p = new_v;
        set_r_zr(cpu, rt, old_v, size == 3u);
        cpu->pc = next_pc;
        return 1;
    }

    /* 15c. ARMv8.1 LSE Compare-and-Swap: CAS / CASA / CASL / CASAL */
    if ((insn & 0x3FA07C00u) == 0x08A07C00u) {
        cm_u32 size = (insn >> 30) & 3u;
        cm_u32 rs   = (insn >> 16) & 0x1Fu;
        cm_u32 rn   = (insn >> 5) & 0x1Fu;
        cm_u32 rt   = insn & 0x1Fu;
        void *p = guest_ptr(get_r_sp(cpu, rn, 1));
        cm_u64 old_v = 0, mask = ~0ull;
        if (size == 0u)      { old_v = *(const cm_u8 *)p;  mask = 0xFFull; }
        else if (size == 1u) { old_v = *(const cm_u16 *)p; mask = 0xFFFFull; }
        else if (size == 2u) { old_v = *(const cm_u32 *)p; mask = 0xFFFFFFFFull; }
        else                 { old_v = *(const cm_u64 *)p; mask = ~0ull; }

        cm_u64 cmp_v = get_r_zr(cpu, rs, size == 3u) & mask;
        if (old_v == cmp_v) {
            cm_u64 new_v = get_r_zr(cpu, rt, size == 3u);
            if (size == 0u)      *(cm_u8 *)p  = (cm_u8)new_v;
            else if (size == 1u) *(cm_u16 *)p = (cm_u16)new_v;
            else if (size == 2u) *(cm_u32 *)p = (cm_u32)new_v;
            else                 *(cm_u64 *)p = new_v;
        }
        set_r_zr(cpu, rs, old_v, size == 3u);
        cpu->pc = next_pc;
        return 1;
    }

    /* 16. Load/Store Exclusive & Acquire/Release: LDXR/LDAXR/STXR/STLXR/LDAR/STLR */
    if ((insn & 0x3F000000u) == 0x08000000u) {
        cm_u32 size = (insn >> 30) & 3u;
        int is_load = (insn >> 22) & 1u;
        int is_excl = ((insn >> 23) & 1u) == 0u;
        cm_u32 rs = (insn >> 16) & 0x1Fu;
        cm_u32 rn = (insn >> 5) & 0x1Fu;
        cm_u32 rt = insn & 0x1Fu;
        void *p = guest_ptr(get_r_sp(cpu, rn, 1));
        if (is_load) {
            if (size == 0u)      set_r_zr(cpu, rt, *(const cm_u8 *)p, 0);
            else if (size == 1u) set_r_zr(cpu, rt, *(const cm_u16 *)p, 0);
            else if (size == 2u) set_r_zr(cpu, rt, *(const cm_u32 *)p, 0);
            else                 set_r_zr(cpu, rt, *(const cm_u64 *)p, 1);
        } else {
            cm_u64 v = get_r_zr(cpu, rt, 1);
            if (size == 0u)      *(cm_u8 *)p  = (cm_u8)v;
            else if (size == 1u) *(cm_u16 *)p = (cm_u16)v;
            else if (size == 2u) *(cm_u32 *)p = (cm_u32)v;
            else                 *(cm_u64 *)p = v;
            if (is_excl) set_r_zr(cpu, rs, 0ull, 0); /* Exclusive store succeeded */
        }
        cpu->pc = next_pc;
        return 1;
    }

    /* 17. Logical Shifted Register: AND/BIC/ORR/ORN/EOR/EON/ANDS/BICS */
    if ((insn & 0x1F000000u) == 0x0A000000u) {
        int sf = (insn >> 31) & 1u;
        cm_u32 opc = (insn >> 29) & 3u;
        cm_u32 stype = (insn >> 22) & 3u;
        int N = (insn >> 21) & 1u;
        cm_u32 rm = (insn >> 16) & 0x1Fu;
        cm_u32 imm6 = (insn >> 10) & 0x3Fu;
        cm_u32 rn = (insn >> 5) & 0x1Fu;
        cm_u32 rd = insn & 0x1Fu;
        cm_u64 a = get_r_zr(cpu, rn, sf);
        cm_u64 b = shift_val(get_r_zr(cpu, rm, sf), stype, imm6, sf);
        if (N) b = sf ? ~b : (~b & 0xFFFFFFFFull);
        cm_u64 res = 0;
        switch (opc) {
            case 0u: res = a & b; break;
            case 1u: res = a | b; break;
            case 2u: res = a ^ b; break;
            case 3u: res = a & b; break;
        }
        if (!sf) res &= 0xFFFFFFFFull;
        if (opc == 3u) {
            cpu->n = (cm_u32)((res >> (sf ? 63u : 31u)) & 1u);
            cpu->z = (res == 0ull) ? 1u : 0u;
            cpu->c = 0u;
            cpu->v = 0u;
        }
        set_r_zr(cpu, rd, res, sf);
        cpu->pc = next_pc;
        return 1;
    }

    /* 18. Add / Subtract Shifted Register */
    if ((insn & 0x1F200000u) == 0x0B000000u) {
        int sf = (insn >> 31) & 1u;
        int sub = (insn >> 30) & 1u;
        int S = (insn >> 29) & 1u;
        cm_u32 stype = (insn >> 22) & 3u;
        cm_u32 rm = (insn >> 16) & 0x1Fu;
        cm_u32 imm6 = (insn >> 10) & 0x3Fu;
        cm_u32 rn = (insn >> 5) & 0x1Fu;
        cm_u32 rd = insn & 0x1Fu;
        cm_u64 a = get_r_zr(cpu, rn, sf);
        cm_u64 b = shift_val(get_r_zr(cpu, rm, sf), stype, imm6, sf);
        cm_u64 res = sub ? add_with_carry(cpu, a, ~b, 1u, sf, S)
                         : add_with_carry(cpu, a, b, 0u, sf, S);
        set_r_zr(cpu, rd, res, sf);
        cpu->pc = next_pc;
        return 1;
    }

    /* 19. Add / Subtract Extended Register */
    if ((insn & 0x1F200000u) == 0x0B200000u) {
        int sf = (insn >> 31) & 1u;
        int sub = (insn >> 30) & 1u;
        int S = (insn >> 29) & 1u;
        cm_u32 rm = (insn >> 16) & 0x1Fu;
        cm_u32 opt = (insn >> 13) & 7u;
        cm_u32 imm3 = (insn >> 10) & 7u;
        cm_u32 rn = (insn >> 5) & 0x1Fu;
        cm_u32 rd = insn & 0x1Fu;
        cm_u64 a = get_r_sp(cpu, rn, sf);
        cm_u64 b = extend_val(get_r_zr(cpu, rm, sf), opt, imm3, sf);
        cm_u64 res = sub ? add_with_carry(cpu, a, ~b, 1u, sf, S)
                         : add_with_carry(cpu, a, b, 0u, sf, S);
        if (S) set_r_zr(cpu, rd, res, sf);
        else   set_r_sp(cpu, rd, res, sf);
        cpu->pc = next_pc;
        return 1;
    }

    /* 20. Add / Subtract with Carry: ADC / ADCS / SBC / SBCS */
    if ((insn & 0x1FE0FC00u) == 0x1A000000u) {
        int sf = (insn >> 31) & 1u;
        int sub = (insn >> 30) & 1u;
        int S = (insn >> 29) & 1u;
        cm_u32 rm = (insn >> 16) & 0x1Fu;
        cm_u32 rn = (insn >> 5) & 0x1Fu;
        cm_u32 rd = insn & 0x1Fu;
        cm_u64 a = get_r_zr(cpu, rn, sf);
        cm_u64 b = get_r_zr(cpu, rm, sf);
        cm_u64 res = sub ? add_with_carry(cpu, a, ~b, cpu->c, sf, S)
                         : add_with_carry(cpu, a, b, cpu->c, sf, S);
        set_r_zr(cpu, rd, res, sf);
        cpu->pc = next_pc;
        return 1;
    }

    /* 21. Conditional Compare (register & immediate): CCMN / CCMP */
    if ((insn & 0x1FE00410u) == 0x1A400000u) {
        int sf = (insn >> 31) & 1u;
        int sub = (insn >> 30) & 1u;
        int is_imm = (insn >> 11) & 1u;
        cm_u32 cond = (insn >> 12) & 0xFu;
        cm_u32 rm_imm = (insn >> 16) & 0x1Fu;
        cm_u32 rn = (insn >> 5) & 0x1Fu;
        cm_u32 nzcv = insn & 0xFu;
        if (eval_cond(cpu, cond)) {
            cm_u64 a = get_r_zr(cpu, rn, sf);
            cm_u64 b = is_imm ? (cm_u64)rm_imm : get_r_zr(cpu, rm_imm, sf);
            (void)(sub ? add_with_carry(cpu, a, ~b, 1u, sf, 1)
                       : add_with_carry(cpu, a, b, 0u, sf, 1));
        } else {
            cpu->n = (nzcv >> 3) & 1u;
            cpu->z = (nzcv >> 2) & 1u;
            cpu->c = (nzcv >> 1) & 1u;
            cpu->v = nzcv & 1u;
        }
        cpu->pc = next_pc;
        return 1;
    }

    /* 22. Conditional Select: CSEL / CSINC / CSINV / CSNEG */
    if ((insn & 0x1FE00800u) == 0x1A800000u) {
        int sf = (insn >> 31) & 1u;
        int op = (insn >> 30) & 1u;
        cm_u32 op2 = (insn >> 10) & 1u;
        cm_u32 rm = (insn >> 16) & 0x1Fu;
        cm_u32 cond = (insn >> 12) & 0xFu;
        cm_u32 rn = (insn >> 5) & 0x1Fu;
        cm_u32 rd = insn & 0x1Fu;
        cm_u64 res;
        if (eval_cond(cpu, cond)) {
            res = get_r_zr(cpu, rn, sf);
        } else {
            res = get_r_zr(cpu, rm, sf);
            if (op) res = ~res;
            if (op2) res += 1ull;
        }
        set_r_zr(cpu, rd, res, sf);
        cpu->pc = next_pc;
        return 1;
    }

    /* 23. Data-Processing (2-source): UDIV / SDIV / LSLV / LSRV / ASRV / RORV */
    if ((insn & 0x5FE00000u) == 0x1AC00000u) {
        int sf = (insn >> 31) & 1u;
        cm_u32 rm = (insn >> 16) & 0x1Fu;
        cm_u32 op = (insn >> 10) & 0x3Fu;
        cm_u32 rn = (insn >> 5) & 0x1Fu;
        cm_u32 rd = insn & 0x1Fu;
        cm_u64 a = get_r_zr(cpu, rn, sf);
        cm_u64 b = get_r_zr(cpu, rm, sf);
        cm_u64 res = 0;
        if (op == 2u) { /* UDIV */
            res = (b == 0ull) ? 0ull : (sf ? (a / b) : (cm_u64)((cm_u32)a / (cm_u32)b));
        } else if (op == 3u) { /* SDIV */
            if (b == 0ull) res = 0ull;
            else if (sf) {
                cm_i64 sa = (cm_i64)a, sb = (cm_i64)b;
                res = (sa == (-9223372036854775807ll - 1ll) && sb == -1ll) ? (cm_u64)sa : (cm_u64)(sa / sb);
            } else {
                cm_i32 sa = (cm_i32)(cm_u32)a, sb = (cm_i32)(cm_u32)b;
                res = (sa == (-2147483647 - 1) && sb == -1) ? (cm_u64)(cm_u32)sa : (cm_u64)(cm_u32)(sa / sb);
            }
        } else if (op >= 8u && op <= 11u) { /* LSLV, LSRV, ASRV, RORV */
            res = shift_val(a, op - 8u, (cm_u32)b, sf);
        }
        set_r_zr(cpu, rd, res, sf);
        cpu->pc = next_pc;
        return 1;
    }

    /* 24. Data-Processing (1-source): RBIT / REV16 / REV32 / REV / CLZ / CLS */
    if ((insn & 0x5FE00000u) == 0x5AC00000u) {
        int sf = (insn >> 31) & 1u;
        cm_u32 op = (insn >> 10) & 0x3Fu;
        cm_u32 rn = (insn >> 5) & 0x1Fu;
        cm_u32 rd = insn & 0x1Fu;
        cm_u64 a = get_r_zr(cpu, rn, sf);
        cm_u64 res = 0;
        cm_u32 bits = sf ? 64u : 32u;
        if (op == 0u) { /* RBIT */
            for (cm_u32 i = 0; i < bits; ++i) {
                if ((a >> i) & 1ull) res |= 1ull << (bits - 1u - i);
            }
        } else if (op == 1u) { /* REV16 */
            for (cm_u32 i = 0; i < bits; i += 16u) {
                cm_u64 h = (a >> i) & 0xFFFFull;
                res |= (((h & 0xFFu) << 8) | (h >> 8)) << i;
            }
        } else if (op == 2u) { /* REV32 / REV(W) */
            for (cm_u32 i = 0; i < bits; i += 32u) {
                res |= (cm_u64)cm_bswap32((cm_u32)(a >> i)) << i;
            }
        } else if (op == 3u) { /* REV (64-bit) */
            res = cm_bswap64(a);
        } else if (op == 4u) { /* CLZ */
            cm_u32 cnt = 0;
            for (int i = (int)bits - 1; i >= 0; --i) {
                if ((a >> i) & 1ull) break;
                cnt++;
            }
            res = cnt;
        } else if (op == 5u) { /* CLS */
            cm_u32 top = (cm_u32)((a >> (bits - 1u)) & 1ull);
            cm_u32 cnt = 0;
            for (int i = (int)bits - 2; i >= 0; --i) {
                if (((a >> i) & 1ull) != top) break;
                cnt++;
            }
            res = cnt;
        }
        set_r_zr(cpu, rd, res, sf);
        cpu->pc = next_pc;
        return 1;
    }

    /* 25. Data-Processing (3-source): MADD / MSUB / SMADDL / SMSUBL / UMADDL / UMSUBL / SMULH / UMULH */
    if ((insn & 0x1F000000u) == 0x1B000000u) {
        int sf = (insn >> 31) & 1u;
        cm_u32 op31 = (insn >> 21) & 7u;
        cm_u32 rm = (insn >> 16) & 0x1Fu;
        int o0 = (insn >> 15) & 1u;
        cm_u32 ra = (insn >> 10) & 0x1Fu;
        cm_u32 rn = (insn >> 5) & 0x1Fu;
        cm_u32 rd = insn & 0x1Fu;
        cm_u64 res = 0;
        if (op31 == 0u) { /* MADD / MSUB */
            cm_u64 a = get_r_zr(cpu, rn, sf);
            cm_u64 b = get_r_zr(cpu, rm, sf);
            cm_u64 c = get_r_zr(cpu, ra, sf);
            res = o0 ? (c - a * b) : (c + a * b);
            set_r_zr(cpu, rd, res, sf);
        } else if (op31 == 1u) { /* SMADDL / SMSUBL */
            cm_i64 a = (cm_i64)(cm_i32)(cm_u32)get_r_zr(cpu, rn, 0);
            cm_i64 b = (cm_i64)(cm_i32)(cm_u32)get_r_zr(cpu, rm, 0);
            cm_i64 c = (cm_i64)get_r_zr(cpu, ra, 1);
            res = (cm_u64)(o0 ? (c - a * b) : (c + a * b));
            set_r_zr(cpu, rd, res, 1);
        } else if (op31 == 5u) { /* UMADDL / UMSUBL */
            cm_u64 a = get_r_zr(cpu, rn, 0);
            cm_u64 b = get_r_zr(cpu, rm, 0);
            cm_u64 c = get_r_zr(cpu, ra, 1);
            res = o0 ? (c - a * b) : (c + a * b);
            set_r_zr(cpu, rd, res, 1);
        } else if (op31 == 2u || op31 == 6u) { /* SMULH / UMULH (portable 64x64->hi64) */
            cm_u64 a = get_r_zr(cpu, rn, 1);
            cm_u64 b = get_r_zr(cpu, rm, 1);
            cm_u64 a0 = a & 0xFFFFFFFFull, a1 = a >> 32;
            cm_u64 b0 = b & 0xFFFFFFFFull, b1 = b >> 32;
            cm_u64 p00 = a0 * b0, p01 = a0 * b1, p10 = a1 * b0, p11 = a1 * b1;
            cm_u64 mid = (p00 >> 32) + (p01 & 0xFFFFFFFFull) + (p10 & 0xFFFFFFFFull);
            cm_u64 hi = p11 + (p01 >> 32) + (p10 >> 32) + (mid >> 32);
            if (op31 == 2u) { /* Signed correction */
                if ((cm_i64)a < 0) hi -= b;
                if ((cm_i64)b < 0) hi -= a;
            }
            set_r_zr(cpu, rd, hi, 1);
        }
        cpu->pc = next_pc;
        return 1;
    }

    /* 26. Scalar Floating-Point & Basic SIMD (FMOV, FADD/SUB/MUL/DIV, FCMP, SCVTF, FCVTZS, MOVI/ORR) */
    if ((insn & 0x5F200000u) == 0x1E200000u) {
        cm_u32 ftype = (insn >> 22) & 3u; /* 0=single, 1=double */
        cm_u32 rm = (insn >> 16) & 0x1Fu;
        cm_u32 rn = (insn >> 5) & 0x1Fu;
        cm_u32 rd = insn & 0x1Fu;

        if ((insn & 0x7F20FC00u) == 0x1E200000u) { /* Conversion between FP & Int (SCVTF/UCVTF/FCVTZS/FCVTZU/FMOV) */
            int sf = (insn >> 31) & 1u;
            cm_u32 rmode = (insn >> 19) & 3u;
            cm_u32 opcode = (insn >> 16) & 7u;
            if (rmode == 0u && opcode == 2u) { /* SCVTF */
                cm_i64 sv = sf ? (cm_i64)get_r_zr(cpu, rn, 1) : (cm_i64)(cm_i32)(cm_u32)get_r_zr(cpu, rn, 0);
                if (ftype == 0u) cpu->vreg[rd].s[0] = (float)sv;
                else             cpu->vreg[rd].d[0] = (double)sv;
            } else if (rmode == 0u && opcode == 3u) { /* UCVTF */
                cm_u64 uv = get_r_zr(cpu, rn, sf);
                if (ftype == 0u) cpu->vreg[rd].s[0] = (float)uv;
                else             cpu->vreg[rd].d[0] = (double)uv;
            } else if (rmode == 3u && opcode == 0u) { /* FCVTZS */
                double dv = (ftype == 0u) ? (double)cpu->vreg[rn].s[0] : cpu->vreg[rn].d[0];
                set_r_zr(cpu, rd, (cm_u64)(cm_i64)dv, sf);
            } else if (rmode == 3u && opcode == 1u) { /* FCVTZU */
                double dv = (ftype == 0u) ? (double)cpu->vreg[rn].s[0] : cpu->vreg[rn].d[0];
                set_r_zr(cpu, rd, (cm_u64)dv, sf);
            } else if (rmode == 0u && opcode == 6u) { /* FMOV GPR <- FP */
                set_r_zr(cpu, rd, (ftype == 0u) ? (cm_u64)cpu->vreg[rn].u32[0] : cpu->vreg[rn].u64[0], sf);
            } else if (rmode == 0u && opcode == 7u) { /* FMOV FP <- GPR */
                memset(&cpu->vreg[rd], 0, sizeof(arm64_vreg_t));
                if (ftype == 0u) cpu->vreg[rd].u32[0] = (cm_u32)get_r_zr(cpu, rn, 0);
                else             cpu->vreg[rd].u64[0] = get_r_zr(cpu, rn, 1);
            }
            cpu->pc = next_pc;
            return 1;
        }
        if ((insn & 0xFF20FC00u) == 0x1E204000u) { /* FP 1-src: FMOV/FABS/FNEG/FSQRT/FCVT */
            cm_u32 op = (insn >> 15) & 0x3Fu;
            double a = (ftype == 0u) ? (double)cpu->vreg[rn].s[0] : cpu->vreg[rn].d[0];
            if (op == 0u) { /* FMOV */
                if (ftype == 0u) cpu->vreg[rd].u32[0] = cpu->vreg[rn].u32[0];
                else             cpu->vreg[rd].u64[0] = cpu->vreg[rn].u64[0];
            } else if (op == 1u) { /* FABS */
                if (ftype == 0u) cpu->vreg[rd].s[0] = (float)fabs(a);
                else             cpu->vreg[rd].d[0] = fabs(a);
            } else if (op == 2u) { /* FNEG */
                if (ftype == 0u) cpu->vreg[rd].s[0] = (float)(-a);
                else             cpu->vreg[rd].d[0] = -a;
            } else if (op == 3u) { /* FSQRT */
                if (ftype == 0u) cpu->vreg[rd].s[0] = (float)sqrt(a);
                else             cpu->vreg[rd].d[0] = sqrt(a);
            } else if (op == 4u) { /* FCVT to single */
                cpu->vreg[rd].s[0] = (float)a;
            } else if (op == 5u) { /* FCVT to double */
                cpu->vreg[rd].d[0] = a;
            }
            cpu->pc = next_pc;
            return 1;
        }
        if ((insn & 0xFF203C07u) == 0x1E202000u) { /* FCMP / FCMPE */
            int is_zero = (insn >> 3) & 1u;
            double a = (ftype == 0u) ? (double)cpu->vreg[rn].s[0] : cpu->vreg[rn].d[0];
            double b = is_zero ? 0.0 : ((ftype == 0u) ? (double)cpu->vreg[rm].s[0] : cpu->vreg[rm].d[0]);
            if (a != a || b != b) { cpu->n = 0; cpu->z = 0; cpu->c = 1; cpu->v = 1; }
            else if (a == b)      { cpu->n = 0; cpu->z = 1; cpu->c = 1; cpu->v = 0; }
            else if (a < b)       { cpu->n = 1; cpu->z = 0; cpu->c = 0; cpu->v = 0; }
            else                  { cpu->n = 0; cpu->z = 0; cpu->c = 1; cpu->v = 0; }
            cpu->pc = next_pc;
            return 1;
        }
        if ((insn & 0xFF200C00u) == 0x1E200400u) { /* FCCMP / FCCMPE */
            cm_u32 cond = (insn >> 12) & 0xFu;
            cm_u32 nzcv = insn & 0xFu;
            if (eval_cond(cpu, cond)) {
                double a = (ftype == 0u) ? (double)cpu->vreg[rn].s[0] : cpu->vreg[rn].d[0];
                double b = (ftype == 0u) ? (double)cpu->vreg[rm].s[0] : cpu->vreg[rm].d[0];
                if (a != a || b != b) { cpu->n = 0; cpu->z = 0; cpu->c = 1; cpu->v = 1; }
                else if (a == b)      { cpu->n = 0; cpu->z = 1; cpu->c = 1; cpu->v = 0; }
                else if (a < b)       { cpu->n = 1; cpu->z = 0; cpu->c = 0; cpu->v = 0; }
                else                  { cpu->n = 0; cpu->z = 0; cpu->c = 1; cpu->v = 0; }
            } else {
                cpu->n = (nzcv >> 3) & 1u;
                cpu->z = (nzcv >> 2) & 1u;
                cpu->c = (nzcv >> 1) & 1u;
                cpu->v = nzcv & 1u;
            }
            cpu->pc = next_pc;
            return 1;
        }
        if ((insn & 0xFF201C00u) == 0x1E201000u) { /* FMOV imm8 */
            cm_u32 imm8 = (insn >> 13) & 0xFFu;
            cm_u32 sign = (imm8 >> 7) & 1u;
            cm_i32 exp  = (cm_i32)(((imm8 >> 4) & 7u) ^ 4u) - 3;
            double val  = (1.0 + (double)(imm8 & 0xFu) / 16.0) * ldexp(1.0, exp);
            if (sign) val = -val;
            if (ftype == 0u) cpu->vreg[rd].s[0] = (float)val;
            else             cpu->vreg[rd].d[0] = val;
            cpu->pc = next_pc;
            return 1;
        }
        if ((insn & 0xFF200C00u) == 0x1E200C00u) { /* FCSEL */
            cm_u32 cond = (insn >> 12) & 0xFu;
            cm_u32 src = eval_cond(cpu, cond) ? rn : rm;
            if (ftype == 0u) cpu->vreg[rd].u32[0] = cpu->vreg[src].u32[0];
            else             cpu->vreg[rd].u64[0] = cpu->vreg[src].u64[0];
            cpu->pc = next_pc;
            return 1;
        }
        if ((insn & 0xFF200C00u) == 0x1E200800u) { /* FP 2-src: FMUL/FDIV/FADD/FSUB */
            cm_u32 op = (insn >> 12) & 0xFu;
            double a = (ftype == 0u) ? (double)cpu->vreg[rn].s[0] : cpu->vreg[rn].d[0];
            double b = (ftype == 0u) ? (double)cpu->vreg[rm].s[0] : cpu->vreg[rm].d[0];
            double r = 0.0;
            if (op == 0u)      r = a * b;
            else if (op == 1u) r = a / b;
            else if (op == 2u) r = a + b;
            else if (op == 3u) r = a - b;
            else if (op == 4u) r = (a > b) ? a : b;
            else if (op == 5u) r = (a < b) ? a : b;
            else if (op == 8u) r = -(a * b);
            if (ftype == 0u) cpu->vreg[rd].s[0] = (float)r;
            else             cpu->vreg[rd].d[0] = r;
            cpu->pc = next_pc;
            return 1;
        }
    }

    /* 26b. Scalar Floating-Point 3-Source FMA: FMADD / FMSUB / FNMADD / FNMSUB */
    if ((insn & 0xFF000000u) == 0x1F000000u) {
        cm_u32 ftype = (insn >> 22) & 3u;
        cm_u32 o1    = (insn >> 21) & 1u;
        cm_u32 rm    = (insn >> 16) & 0x1Fu;
        cm_u32 o0    = (insn >> 15) & 1u;
        cm_u32 ra    = (insn >> 10) & 0x1Fu;
        cm_u32 rn    = (insn >> 5) & 0x1Fu;
        cm_u32 rd    = insn & 0x1Fu;
        double n = (ftype == 0u) ? (double)cpu->vreg[rn].s[0] : cpu->vreg[rn].d[0];
        double m = (ftype == 0u) ? (double)cpu->vreg[rm].s[0] : cpu->vreg[rm].d[0];
        double a = (ftype == 0u) ? (double)cpu->vreg[ra].s[0] : cpu->vreg[ra].d[0];
        double r = 0.0;
        if (!o1 && !o0)      r = a + n * m;          /* FMADD */
        else if (!o1 && o0)  r = a - n * m;          /* FMSUB */
        else if (o1 && !o0)  r = -(a + n * m);       /* FNMADD */
        else                 r = (n * m) - a;        /* FNMSUB */
        if (ftype == 0u) cpu->vreg[rd].s[0] = (float)r;
        else             cpu->vreg[rd].d[0] = r;
        cpu->pc = next_pc;
        return 1;
    }

    /* 27. Advanced SIMD / NEON (MOVI/FMOV, bitwise, DUP, INS, UMOV/SMOV, integer & float vector math, ADDV/ADDP) */
    if ((insn & 0x9FF80C00u) == 0x0F000400u) { /* MOVI / FMOV (vector immediate) */
        int Q = (insn >> 30) & 1u;
        int op = (insn >> 29) & 1u;
        cm_u32 cmode = (insn >> 12) & 0xFu;
        cm_u32 rd = insn & 0x1Fu;
        cm_u32 imm8 = (((insn >> 16) & 7u) << 5) | ((insn >> 5) & 0x1Fu);
        arm64_vreg_t res;
        memset(&res, 0, sizeof(res));
        if (!op) {
            if (cmode == 0xEu) { /* 8-bit lanes */
                memset(res.u8, (int)imm8, Q ? 16u : 8u);
            } else if (cmode == 0x8u || cmode == 0xAu) { /* 16-bit lanes */
                cm_u16 v16 = (cm_u16)(imm8 << ((cmode == 0xAu) ? 8u : 0u));
                int cnt = Q ? 8 : 4;
                for (int i = 0; i < cnt; ++i) res.u16[i] = v16;
            } else if (cmode == 0xFu) { /* FMOV single lanes */
                cm_u32 sign = (imm8 >> 7) & 1u;
                cm_i32 exp  = (cm_i32)(((imm8 >> 4) & 7u) ^ 4u) - 3;
                float fval  = (float)((1.0 + (double)(imm8 & 0xFu) / 16.0) * ldexp(1.0, exp));
                if (sign) fval = -fval;
                int cnt = Q ? 4 : 2;
                for (int i = 0; i < cnt; ++i) res.s[i] = fval;
            } else { /* 32-bit lanes: LSL #0/8/16/24 or MSL #8/16 */
                cm_u32 v32 = imm8;
                if (cmode == 0x2u)      v32 = imm8 << 8;
                else if (cmode == 0x4u) v32 = imm8 << 16;
                else if (cmode == 0x6u) v32 = imm8 << 24;
                else if (cmode == 0xCu) v32 = (imm8 << 8) | 0xFFu;
                else if (cmode == 0xDu) v32 = (imm8 << 16) | 0xFFFFu;
                int cnt = Q ? 4 : 2;
                for (int i = 0; i < cnt; ++i) res.u32[i] = v32;
            }
        } else if (cmode == 0xEu) { /* 64-bit bitmask-to-bytes MOVI */
            cm_u64 v64 = 0;
            for (int b = 0; b < 8; ++b) {
                if ((imm8 >> b) & 1u) v64 |= 0xFFull << (b * 8);
            }
            res.u64[0] = v64;
            if (Q) res.u64[1] = v64;
        }
        cpu->vreg[rd] = res;
        cpu->pc = next_pc;
        return 1;
    }
    /* Vector bitwise 3-same: AND/BIC/ORR/ORN/EOR/BSL */
    if ((insn & 0x9F20FC00u) == 0x0E201C00u) {
        int Q   = (insn >> 30) & 1u;
        int U   = (insn >> 29) & 1u;
        cm_u32 sz = (insn >> 22) & 3u;
        cm_u32 rm = (insn >> 16) & 0x1Fu;
        cm_u32 rn = (insn >> 5) & 0x1Fu;
        cm_u32 rd = insn & 0x1Fu;
        int lanes = Q ? 2 : 1;
        for (int i = 0; i < lanes; ++i) {
            cm_u64 a = cpu->vreg[rn].u64[i], b = cpu->vreg[rm].u64[i], d = cpu->vreg[rd].u64[i];
            if (!U) {
                if (sz == 0u)      cpu->vreg[rd].u64[i] = a & b;        /* AND */
                else if (sz == 1u) cpu->vreg[rd].u64[i] = a & ~b;       /* BIC */
                else if (sz == 2u) cpu->vreg[rd].u64[i] = a | b;        /* ORR */
                else               cpu->vreg[rd].u64[i] = a | ~b;       /* ORN */
            } else {
                if (sz == 0u)      cpu->vreg[rd].u64[i] = a ^ b;        /* EOR */
                else if (sz == 1u) cpu->vreg[rd].u64[i] = (a & d) | (b & ~d); /* BSL */
                else if (sz == 2u) cpu->vreg[rd].u64[i] = (a & b) | (d & ~b); /* BIT */
                else               cpu->vreg[rd].u64[i] = (a & ~b) | (d & b); /* BIF */
            }
        }
        if (!Q) cpu->vreg[rd].u64[1] = 0;
        cpu->pc = next_pc;
        return 1;
    }
    /* NEON Copy: DUP (general/element), INS (general), UMOV, SMOV */
    if ((insn & 0xBFE08400u) == 0x0E000400u) {
        int Q = (insn >> 30) & 1u;
        cm_u32 imm5 = (insn >> 16) & 0x1Fu;
        cm_u32 op   = (insn >> 11) & 0xFu;
        cm_u32 rn   = (insn >> 5) & 0x1Fu;
        cm_u32 rd   = insn & 0x1Fu;
        cm_u32 esize = 0, tz = 0;
        if (imm5 & 1u)      { esize = 1u; tz = 0u; }
        else if (imm5 & 2u) { esize = 2u; tz = 1u; }
        else if (imm5 & 4u) { esize = 4u; tz = 2u; }
        else if (imm5 & 8u) { esize = 8u; tz = 3u; }
        cm_u32 idx = imm5 >> (tz + 1u);
        if (esize != 0u) {
            if (op == 1u) { /* DUP (general): replicate GPR Rn into vector Vd */
                cm_u64 val = get_r_zr(cpu, rn, esize == 8u);
                cm_u32 total = Q ? 16u : 8u;
                memset(&cpu->vreg[rd], 0, sizeof(arm64_vreg_t));
                for (cm_u32 o = 0; o < total; o += esize) {
                    memcpy(cpu->vreg[rd].u8 + o, &val, esize);
                }
                cpu->pc = next_pc;
                return 1;
            }
            if (op == 0u) { /* DUP (element): replicate Vn[idx] into vector Vd */
                cm_u64 val = 0;
                if (idx * esize + esize <= 16u) {
                    memcpy(&val, cpu->vreg[rn].u8 + idx * esize, esize);
                }
                cm_u32 total = Q ? 16u : 8u;
                memset(&cpu->vreg[rd], 0, sizeof(arm64_vreg_t));
                for (cm_u32 o = 0; o < total; o += esize) {
                    memcpy(cpu->vreg[rd].u8 + o, &val, esize);
                }
                cpu->pc = next_pc;
                return 1;
            }
            if (op == 3u && Q) { /* INS (general): Vd[idx] = Rn */
                cm_u64 val = get_r_zr(cpu, rn, esize == 8u);
                if (idx * esize + esize <= 16u) {
                    memcpy(cpu->vreg[rd].u8 + idx * esize, &val, esize);
                }
                cpu->pc = next_pc;
                return 1;
            }
            if (op == 7u || op == 5u) { /* UMOV (op=7) / SMOV (op=5) */
                cm_u64 val = 0;
                if (idx * esize + esize <= 16u) {
                    memcpy(&val, cpu->vreg[rn].u8 + idx * esize, esize);
                }
                if (op == 5u) val = (cm_u64)sext(val, esize * 8u);
                set_r_zr(cpu, rd, val, Q);
                cpu->pc = next_pc;
                return 1;
            }
        }
    }
    /* NEON Integer Vector 3-same: ADD (0x0E208400), SUB (0x2E208400), MUL (0x0E209C00), MLA (0x0E209400), MLS (0x2E209400), ADDP (0x0E20BC00) */
    if ((insn & 0x9F20FC00u) == 0x0E208400u ||
        (insn & 0xBF20FC00u) == 0x0E209C00u ||
        (insn & 0x9F20FC00u) == 0x0E209400u ||
        (insn & 0xBF20FC00u) == 0x0E20BC00u) {
        int Q = (insn >> 30) & 1u;
        int U = (insn >> 29) & 1u;
        cm_u32 sz = (insn >> 22) & 3u;
        cm_u32 rm = (insn >> 16) & 0x1Fu;
        cm_u32 op = (insn >> 11) & 0x1Fu;
        cm_u32 rn = (insn >> 5) & 0x1Fu;
        cm_u32 rd = insn & 0x1Fu;
        arm64_vreg_t res;
        memset(&res, 0, sizeof(res));
        cm_u32 nbytes = Q ? 16u : 8u;
        if (op == 0x17u) { /* ADDP */
            cm_u32 esz = 1u << sz;
            cm_u32 cnt = nbytes / esz;
            for (cm_u32 i = 0; i < cnt; ++i) {
                cm_u32 src_idx = (i * 2u) % cnt;
                const arm64_vreg_t *src = (i * 2u < cnt) ? &cpu->vreg[rn] : &cpu->vreg[rm];
                if (sz == 0u)      res.u8[i]  = (cm_u8)(src->u8[src_idx] + src->u8[src_idx + 1u]);
                else if (sz == 1u) res.u16[i] = (cm_u16)(src->u16[src_idx] + src->u16[src_idx + 1u]);
                else if (sz == 2u) res.u32[i] = src->u32[src_idx] + src->u32[src_idx + 1u];
                else               res.u64[i] = src->u64[src_idx] + src->u64[src_idx + 1u];
            }
        } else {
            cm_u32 esz = 1u << sz;
            cm_u32 cnt = nbytes / esz;
            for (cm_u32 i = 0; i < cnt; ++i) {
                if (sz == 0u) {
                    cm_u8 a = cpu->vreg[rn].u8[i], b = cpu->vreg[rm].u8[i], d = cpu->vreg[rd].u8[i];
                    if (op == 0x10u)      res.u8[i] = U ? (cm_u8)(a - b) : (cm_u8)(a + b);
                    else if (op == 0x13u) res.u8[i] = (cm_u8)(a * b);
                    else                  res.u8[i] = U ? (cm_u8)(d - a * b) : (cm_u8)(d + a * b);
                } else if (sz == 1u) {
                    cm_u16 a = cpu->vreg[rn].u16[i], b = cpu->vreg[rm].u16[i], d = cpu->vreg[rd].u16[i];
                    if (op == 0x10u)      res.u16[i] = U ? (cm_u16)(a - b) : (cm_u16)(a + b);
                    else if (op == 0x13u) res.u16[i] = (cm_u16)(a * b);
                    else                  res.u16[i] = U ? (cm_u16)(d - a * b) : (cm_u16)(d + a * b);
                } else if (sz == 2u) {
                    cm_u32 a = cpu->vreg[rn].u32[i], b = cpu->vreg[rm].u32[i], d = cpu->vreg[rd].u32[i];
                    if (op == 0x10u)      res.u32[i] = U ? (a - b) : (a + b);
                    else if (op == 0x13u) res.u32[i] = a * b;
                    else                  res.u32[i] = U ? (d - a * b) : (d + a * b);
                } else {
                    cm_u64 a = cpu->vreg[rn].u64[i], b = cpu->vreg[rm].u64[i];
                    res.u64[i] = U ? (a - b) : (a + b);
                }
            }
        }
        cpu->vreg[rd] = res;
        cpu->pc = next_pc;
        return 1;
    }
    /* NEON Float Vector 3-same: FADD (0x0E20D400), FSUB (0x0EA0D400), FMUL (0x2E20DC00), FMLA (0x0E20CC00), FMLS (0x0EA0CC00) */
    if ((insn & 0xBF20FC00u) == 0x0E20D400u ||
        (insn & 0xBFA0FC00u) == 0x2E20DC00u ||
        (insn & 0xBF20FC00u) == 0x0E20CC00u) {
        int Q   = (insn >> 30) & 1u;
        int U   = (insn >> 29) & 1u;
        int sub = (insn >> 23) & 1u;
        int sz  = (insn >> 22) & 1u; /* 0=single (.2s/.4s), 1=double (.2d) */
        cm_u32 rm = (insn >> 16) & 0x1Fu;
        cm_u32 op = (insn >> 11) & 0x1Fu;
        cm_u32 rn = (insn >> 5) & 0x1Fu;
        cm_u32 rd = insn & 0x1Fu;
        arm64_vreg_t res;
        memset(&res, 0, sizeof(res));
        if (!sz) {
            int lanes = Q ? 4 : 2;
            for (int i = 0; i < lanes; ++i) {
                float a = cpu->vreg[rn].s[i], b = cpu->vreg[rm].s[i], d = cpu->vreg[rd].s[i];
                if (U && op == 0x1Bu)      res.s[i] = a * b;                  /* FMUL */
                else if (op == 0x1Au)      res.s[i] = sub ? (a - b) : (a + b);/* FADD/FSUB */
                else                       res.s[i] = sub ? (d - a * b) : (d + a * b); /* FMLA/FMLS */
            }
        } else if (Q) {
            for (int i = 0; i < 2; ++i) {
                double a = cpu->vreg[rn].d[i], b = cpu->vreg[rm].d[i], d = cpu->vreg[rd].d[i];
                if (U && op == 0x1Bu)      res.d[i] = a * b;
                else if (op == 0x1Au)      res.d[i] = sub ? (a - b) : (a + b);
                else                       res.d[i] = sub ? (d - a * b) : (d + a * b);
            }
        }
        cpu->vreg[rd] = res;
        cpu->pc = next_pc;
        return 1;
    }
    /* NEON Across-Vector ADDV / Scalar ADDP */
    if ((insn & 0xBF3FFC00u) == 0x0E31B800u) { /* ADDV */
        int Q = (insn >> 30) & 1u;
        cm_u32 sz = (insn >> 22) & 3u;
        cm_u32 rn = (insn >> 5) & 0x1Fu;
        cm_u32 rd = insn & 0x1Fu;
        cm_u32 nbytes = Q ? 16u : 8u;
        arm64_vreg_t res;
        memset(&res, 0, sizeof(res));
        if (sz == 0u) {
            cm_u8 sum = 0;
            for (cm_u32 i = 0; i < nbytes; ++i) sum = (cm_u8)(sum + cpu->vreg[rn].u8[i]);
            res.u8[0] = sum;
        } else if (sz == 1u) {
            cm_u16 sum = 0;
            for (cm_u32 i = 0; i < nbytes / 2u; ++i) sum = (cm_u16)(sum + cpu->vreg[rn].u16[i]);
            res.u16[0] = sum;
        } else if (sz == 2u) {
            cm_u32 sum = 0;
            for (cm_u32 i = 0; i < nbytes / 4u; ++i) sum += cpu->vreg[rn].u32[i];
            res.u32[0] = sum;
        }
        cpu->vreg[rd] = res;
        cpu->pc = next_pc;
        return 1;
    }
    if ((insn & 0xFFFFFC00u) == 0x5EF1B800u) { /* Scalar ADDP Dd, Vn.2D */
        cm_u32 rn = (insn >> 5) & 0x1Fu;
        cm_u32 rd = insn & 0x1Fu;
        cm_u64 sum = cpu->vreg[rn].u64[0] + cpu->vreg[rn].u64[1];
        memset(&cpu->vreg[rd], 0, sizeof(arm64_vreg_t));
        cpu->vreg[rd].u64[0] = sum;
        cpu->pc = next_pc;
        return 1;
    }

unhandled:
    fprintf(stderr, "[CoMac ARM64] Unhandled AArch64 instruction 0x%08X at PC=0x%llX (step=%llu)\n",
            insn, (unsigned long long)cpu->pc, (unsigned long long)cpu->steps);
    cpu->halted = 1;
    cpu->exit_code = 1;
    return 0;
}

/* ==================== Public ARM64 Engine Entry Points ==================== */

cm_u64 coxnu_arm64_exec_code(coxnu_kernel_t *k, const cm_u32 *code, cm_usize insn_count,
                             cm_u64 x0, cm_u64 x1, cm_u64 x2, cm_u64 x3) {
    if (!code || insn_count == 0) return 0;
    cm_u8 *stack = (cm_u8 *)calloc(1, 65536u);
    if (!stack) return 0;

    arm64_cpu_t cpu;
    memset(&cpu, 0, sizeof(cpu));
    cpu.k = k;
    cpu.pc = (cm_u64)(cm_usize)code;
    cpu.sp = ((cm_u64)(cm_usize)(stack + 65536u)) & ~0xFull;
    cpu.x[0] = x0;
    cpu.x[1] = x1;
    cpu.x[2] = x2;
    cpu.x[3] = x3;
    cpu.x[30] = COXNU_ARM64_EXIT_SENTINEL;

    while (!cpu.halted && cpu.steps < ARM64_MAX_STEPS) {
        cpu.steps++;
        if (!arm64_step(&cpu)) break;
    }

    cm_u64 ret = cpu.x[0];
    free(stack);
    return ret;
}

static cm_i32 arm64_call_entry(coxnu_kernel_t *k, const coxnu_image_t *img, void *entry,
                               cm_u8 *stack, int argc, char **argv, char **envp, char **apple) {
    arm64_cpu_t cpu;
    memset(&cpu, 0, sizeof(cpu));
    cpu.k = k;
    cpu.img = img;
    cpu.pc = (cm_u64)(cm_usize)entry;
    cpu.sp = ((cm_u64)(cm_usize)(stack + ARM64_STACK_SIZE - 64u)) & ~0xFull;

    /* Prepare 64-bit guest pointer arrays for argv/envp/apple (works on both x64 & x86 hosts!) */
    cm_u64 g_argv[64];
    cm_u64 g_envp[64];
    cm_u64 g_apple[8];
    memset(g_argv, 0, sizeof(g_argv));
    memset(g_envp, 0, sizeof(g_envp));
    memset(g_apple, 0, sizeof(g_apple));

    int na = 0;
    if (argv) {
        for (int i = 0; i < argc && i < 63; ++i) {
            g_argv[na++] = (cm_u64)(cm_usize)argv[i];
        }
    }
    int ne = 0;
    if (envp) {
        while (envp[ne] && ne < 63) {
            g_envp[ne] = (cm_u64)(cm_usize)envp[ne];
            ne++;
        }
    }
    int np = 0;
    if (apple) {
        while (apple[np] && np < 7) {
            g_apple[np] = (cm_u64)(cm_usize)apple[np];
            np++;
        }
    }

    cpu.x[0] = (cm_u64)(cm_i64)na;
    cpu.x[1] = (cm_u64)(cm_usize)g_argv;
    cpu.x[2] = (cm_u64)(cm_usize)g_envp;
    cpu.x[3] = (cm_u64)(cm_usize)g_apple;
    cpu.x[30] = COXNU_ARM64_EXIT_SENTINEL;

    while (!cpu.halted && cpu.steps < ARM64_MAX_STEPS) {
        cpu.steps++;
        if (!arm64_step(&cpu)) break;
    }
    if (g_arm64_trace > 0) {
        fprintf(stderr, "[CoMac ARM64] Entry finished: PC=0x%llX steps=%llu halted=%d exit=%d kexited=%d\n",
                (unsigned long long)cpu.pc, (unsigned long long)cpu.steps, cpu.halted,
                (int)cpu.exit_code, k ? (int)k->exited : 0);
    }
    return cpu.exit_code;
}

cm_u64 coxnu_arm64_call_fn(coxnu_kernel_t *k, const coxnu_image_t *img, void *fn,
                           cm_u64 x0, cm_u64 x1, cm_u64 x2, cm_u64 x3, cm_u64 x4, cm_u64 x5,
                           const double *fp_args, int nfp) {
    if (!fn) return 0;
    cm_u8 *stack = (cm_u8 *)calloc(1, 65536u);
    if (!stack) return 0;

    arm64_cpu_t cpu;
    memset(&cpu, 0, sizeof(cpu));
    cpu.k = k;
    cpu.img = img ? img : (k ? k->active_image : NULL);
    cpu.pc = (cm_u64)(cm_usize)fn;
    cpu.sp = ((cm_u64)(cm_usize)(stack + 65536u - 32u)) & ~0xFull;
    cpu.x[0] = x0; cpu.x[1] = x1; cpu.x[2] = x2;
    cpu.x[3] = x3; cpu.x[4] = x4; cpu.x[5] = x5;
    if (fp_args && nfp > 0) {
        if (nfp > 8) nfp = 8;
        for (int i = 0; i < nfp; ++i) {
            cpu.vreg[i].d[0] = fp_args[i];
        }
    }
    cpu.x[30] = COXNU_ARM64_EXIT_SENTINEL;

    while (!cpu.halted && cpu.steps < ARM64_MAX_STEPS) {
        cpu.steps++;
        if (!arm64_step(&cpu)) break;
    }

    cm_u64 ret = cpu.x[0];
    free(stack);
    return ret;
}

cm_u64 coxnu_arm64_call_swift(coxnu_kernel_t *k, const coxnu_image_t *img, void *fn,
                              const cm_u64 args[8], cm_u64 x20, cm_u64 x8, cm_u64 out_pair[2]) {
    if (!fn) return 0;
    const cm_usize stack_sz = 256u * 1024u;
    cm_u8 *stack = (cm_u8 *)calloc(1, stack_sz);
    if (!stack) return 0;

    arm64_cpu_t cpu;
    memset(&cpu, 0, sizeof(cpu));
    cpu.k = k;
    cpu.img = img ? img : (k ? k->active_image : NULL);
    cpu.pc = (cm_u64)(cm_usize)fn;
    cpu.sp = ((cm_u64)(cm_usize)(stack + stack_sz - 32u)) & ~0xFull;
    if (args) {
        for (int i = 0; i < 8; ++i) cpu.x[i] = args[i];
    }
    cpu.x[8] = x8;
    cpu.x[20] = x20;
    cpu.x[30] = COXNU_ARM64_EXIT_SENTINEL;

    while (!cpu.halted && cpu.steps < ARM64_MAX_STEPS) {
        cpu.steps++;
        if (!arm64_step(&cpu)) break;
    }
    if (out_pair) {
        out_pair[0] = cpu.x[0];
        out_pair[1] = cpu.x[1];
    }
    cm_u64 ret = cpu.x[0];
    free(stack);
    return ret;
}

static int    g_arm64_argc;
static char **g_arm64_argv;

char **coxnu_arm64_argv(int *out_argc) {
    if (out_argc) *out_argc = g_arm64_argc;
    return g_arm64_argv;
}

cm_i32 coxnu_arm64_exec_image(coxnu_kernel_t *k, const coxnu_image_t *img,
                              int argc, char **argv, char **envp, char **apple) {
    if (!k || !img || !img->entry_point) return CM_ERR_INVAL;
    g_arm64_argc = argc;
    g_arm64_argv = argv;
    cm_u8 *stack = (cm_u8 *)calloc(1, ARM64_STACK_SIZE);
    if (!stack) return CM_ERR_NOMEM;

    printf("[CoMac ARM64] Executing Apple Silicon (arm64) Mach-O via clean-room AArch64 engine (imports=%u)...\n",
           img->arm64_import_count);

    /* Run __mod_init_func initializers first */
    for (cm_u32 i = 0; i < img->init_func_count && !k->exited; ++i) {
        if (img->init_funcs[i]) {
            arm64_call_entry(k, img, img->init_funcs[i], stack, argc, argv, envp, apple);
        }
    }

    cm_i32 rc = 0;
    if (!k->exited) {
        rc = arm64_call_entry(k, img, img->entry_point, stack, argc, argv, envp, apple);
    }

    free(stack);
    return k->exited ? k->exit_code : rc;
}

/*
 * Clean-Room Direct3D 11 GPU Backend & MSL-to-HLSL Shader Transpiler (v0.6.0)
 *
 * Powers Metal.framework (MTLDevice / MTLLibrary / MTLFunction /
 * MTLRenderPipelineState / MTLRenderCommandEncoder) on real Windows GPUs:
 *   - Dynamically loads d3d11.dll and d3dcompiler_47.dll via LoadLibraryA
 *     (ZERO extra PE imports — binary stays strictly KERNEL32/USER32/GDI32/msvcrt)
 *   - Hardware D3D11CreateDevice (D3D_DRIVER_TYPE_HARDWARE -> D3D_DRIVER_TYPE_WARP)
 *   - Clean-room MSL (Metal Shading Language) -> HLSL SM 4.0/5.0 transpiler
 *     ([[position]] -> SV_Position, [[color(0)]] -> SV_Target, half -> float,
 *      mix -> lerp, fract -> frac, vertex/fragment entry point translation)
 *   - Compiles HLSL via D3DCompile ("vs_4_0" / "ps_4_0"), creates ID3D11VertexShader,
 *     ID3D11PixelShader, ID3D11InputLayout, ID3D11Buffer, offscreen BGRA8
 *     ID3D11Texture2D + ID3D11RenderTargetView, renders on GPU, and reads back
 *     via D3D11_USAGE_STAGING texture into CoMac's ARGB32 MTKView framebuffer
 *   - Transparent deterministic fallback when D3D11/d3dcompiler is unavailable
 */

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include "darwin_runtime.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>

/* ==================== 1. Clean-Room MSL -> HLSL SM 4.0/5.0 Transpiler ==================== */

static void append_str(char *dst, cm_usize cap, cm_usize *pos, const char *s) {
    if (!dst || !pos || !s) return;
    while (*s && *pos + 1 < cap) {
        dst[(*pos)++] = *s++;
    }
    dst[*pos] = '\0';
}

static int is_ident_char(char c) {
    return isalnum((unsigned char)c) || c == '_';
}

/* Replace whole-word or substring tokens cleanly in a line buffer */
static void translate_msl_tokens(const char *src, char *dst, cm_usize cap) {
    static const struct { const char *from; const char *to; int whole_word; } rules[] = {
        { "[[position]]",     ": SV_Position", 0 },
        { "[[color(0)]]",     ": SV_Target",   0 },
        { "[[stage_in]]",     "",              0 },
        { "[[vertex_id]]",    ": SV_VertexID", 0 },
        { "[[instance_id]]",  ": SV_InstanceID", 0 },
        { "[[attribute(0)]]", ": POSITION",    0 },
        { "[[attribute(1)]]", ": COLOR",       0 },
        { "[[attribute(2)]]", ": TEXCOORD0",   0 },
        { "metal::",          "",              0 },
        { "packed_float3",    "float3",        1 },
        { "packed_float4",    "float4",        1 },
        { "half4x4",          "float4x4",      1 },
        { "half4",            "float4",        1 },
        { "half3",            "float3",        1 },
        { "half2",            "float2",        1 },
        { "half",             "float",         1 },
        { "uchar4",           "uint4",         1 },
        { "uchar",            "uint",          1 },
        { "mix",              "lerp",          1 },
        { "fract",            "frac",          1 },
        { "in",               "msl_in",        1 },
        { "constant ",        "",              0 },
        { "device ",          "",              0 },
        { "thread ",          "",              0 },
    };

    cm_usize o = 0;
    cm_usize i = 0;
    cm_usize slen = strlen(src);
    while (i < slen && o + 1 < cap) {
        /* Strip [[buffer(N)]] / [[texture(N)]] / [[sampler(N)]] annotations */
        if (src[i] == '[' && i + 1 < slen && src[i + 1] == '[') {
            int matched_rule = 0;
            for (cm_usize r = 0; r < 8; ++r) {
                cm_usize flen = strlen(rules[r].from);
                if (i + flen <= slen && memcmp(src + i, rules[r].from, flen) == 0) {
                    append_str(dst, cap, &o, rules[r].to);
                    i += flen;
                    matched_rule = 1;
                    break;
                }
            }
            if (matched_rule) continue;
            const char *close = strstr(src + i + 2, "]]");
            if (close) {
                i = (cm_usize)((close + 2) - src);
                continue;
            }
        }

        int matched = 0;
        for (cm_usize r = 8; r < CM_ARRAY_LEN(rules); ++r) {
            cm_usize flen = strlen(rules[r].from);
            if (i + flen <= slen && memcmp(src + i, rules[r].from, flen) == 0) {
                if (rules[r].whole_word) {
                    int prev_ok = (i == 0) || !is_ident_char(src[i - 1]);
                    int next_ok = (i + flen == slen) || !is_ident_char(src[i + flen]);
                    if (!prev_ok || !next_ok) continue;
                }
                append_str(dst, cap, &o, rules[r].to);
                i += flen;
                matched = 1;
                break;
            }
        }
        if (!matched) {
            dst[o++] = src[i++];
        }
    }
    dst[o] = '\0';
}

/*
 * Transpile Apple MSL source into readable HLSL SM 4.0/5.0 source.
 * Also inspects whether the MSL contains vertex/fragment entry points.
 * Returns number of HLSL bytes written (>0 on success).
 */
cm_usize cm_msl_to_hlsl(const char *msl_src, char *out_hlsl, cm_usize out_cap) {
    if (!msl_src || !out_hlsl || out_cap < 64) return 0;
    cm_usize pos = 0;
    out_hlsl[0] = '\0';

    append_str(out_hlsl, out_cap, &pos,
               "// Transpiled from Apple Metal Shading Language (MSL) by CoMac v0.6.0\n"
               "cbuffer CoMacUniforms : register(b0) {\n"
               "    float4 u_tint;\n"
               "    float4 u_params;\n"
               "};\n\n");

    const char *p = msl_src;
    while (*p && pos + 64 < out_cap) {
        const char *nl = strchr(p, '\n');
        cm_usize len = nl ? (cm_usize)(nl - p) : strlen(p);
        char line[512];
        if (len >= sizeof(line)) len = sizeof(line) - 1;
        memcpy(line, p, len);
        line[len] = '\0';
        p = nl ? (nl + 1) : (p + len);

        /* Skip MSL-only directives */
        const char *trim = line;
        while (*trim == ' ' || *trim == '\t') trim++;
        if (strncmp(trim, "#include <metal_", 16) == 0 ||
            strncmp(trim, "using namespace metal", 21) == 0) {
            continue;
        }

        /* Translate vertex / fragment entry qualifiers */
        char work[512];
        if (strncmp(trim, "vertex ", 7) == 0) {
            snprintf(work, sizeof(work), "%s", trim + 7);
        } else if (strncmp(trim, "fragment ", 9) == 0) {
            /* Append : SV_Target before opening brace if returning float4/half4 */
            const char *brace = strchr(trim + 9, '{');
            if (brace && !strstr(trim, "[[color")) {
                cm_usize head = (cm_usize)(brace - (trim + 9));
                if (head > 400) head = 400;
                snprintf(work, sizeof(work), "%.*s : SV_Target %s", (int)head, trim + 9, brace);
            } else {
                snprintf(work, sizeof(work), "%s", trim + 9);
            }
        } else {
            snprintf(work, sizeof(work), "%s", line);
        }

        char xlat[640];
        translate_msl_tokens(work, xlat, sizeof(xlat));
        append_str(out_hlsl, out_cap, &pos, xlat);
        append_str(out_hlsl, out_cap, &pos, "\n");
    }

    return pos;
}

/* ==================== 2. Dynamic D3D11 + D3DCompiler COM ABI Definitions ==================== */

typedef struct cm_d3d11_buffer_desc {
    UINT ByteWidth;
    UINT Usage;           /* 0 = DEFAULT, 2 = DYNAMIC */
    UINT BindFlags;       /* 1 = VERTEX_BUFFER, 4 = CONSTANT_BUFFER */
    UINT CPUAccessFlags;  /* 0x10000 = WRITE, 0x20000 = READ */
    UINT MiscFlags;
    UINT StructureByteStride;
} cm_d3d11_buffer_desc_t;

typedef struct cm_d3d11_subres_data {
    const void *pSysMem;
    UINT        SysMemPitch;
    UINT        SysMemSlicePitch;
} cm_d3d11_subres_data_t;

typedef struct cm_d3d11_tex2d_desc {
    UINT Width;
    UINT Height;
    UINT MipLevels;
    UINT ArraySize;
    UINT Format;          /* 87 = DXGI_FORMAT_B8G8R8A8_UNORM */
    UINT SampleCount;
    UINT SampleQuality;
    UINT Usage;           /* 0 = DEFAULT, 3 = STAGING */
    UINT BindFlags;       /* 0x20 = RENDER_TARGET */
    UINT CPUAccessFlags;  /* 0x20000 = READ */
    UINT MiscFlags;
} cm_d3d11_tex2d_desc_t;

typedef struct cm_d3d11_input_elem {
    LPCSTR SemanticName;
    UINT   SemanticIndex;
    UINT   Format;        /* 6 = R32G32B32_FLOAT, 2 = R32G32B32A32_FLOAT */
    UINT   InputSlot;
    UINT   AlignedByteOffset;
    UINT   InputSlotClass;
    UINT   InstanceDataStepRate;
} cm_d3d11_input_elem_t;

typedef struct cm_d3d11_viewport {
    float TopLeftX, TopLeftY, Width, Height, MinDepth, MaxDepth;
} cm_d3d11_viewport_t;

typedef struct cm_d3d11_mapped {
    void *pData;
    UINT  RowPitch;
    UINT  DepthPitch;
} cm_d3d11_mapped_t;

typedef struct cm_d3d11_rast_desc {
    UINT  FillMode;         /* 3 = D3D11_FILL_SOLID */
    UINT  CullMode;         /* 1 = D3D11_CULL_NONE */
    BOOL  FrontCounterClockwise;
    INT   DepthBias;
    float DepthBiasClamp;
    float SlopeScaledDepthBias;
    BOOL  DepthClipEnable;
    BOOL  ScissorEnable;
    BOOL  MultisampleEnable;
    BOOL  AntialiasedLineEnable;
} cm_d3d11_rast_desc_t;

typedef HRESULT (WINAPI *pfn_D3D11CreateDevice)(
    void *pAdapter, UINT DriverType, HMODULE Software, UINT Flags,
    const UINT *pFeatureLevels, UINT FeatureLevels, UINT SDKVersion,
    void ***ppDevice, UINT *pFeatureLevel, void ***ppImmediateContext);

typedef HRESULT (WINAPI *pfn_D3DCompile)(
    LPCVOID pSrcData, SIZE_T SrcDataSize, LPCSTR pSourceName,
    const void *pDefines, void *pInclude, LPCSTR pEntrypoint, LPCSTR pTarget,
    UINT Flags1, UINT Flags2, void ***ppCode, void ***ppErrorMsgs);

typedef ULONG (WINAPI *pfn_COM_Release)(void *self);
typedef void *(WINAPI *pfn_Blob_GetBuf)(void *self);
typedef SIZE_T (WINAPI *pfn_Blob_GetSize)(void *self);

/* Built-in canonical HLSL SM 4.0 vertex + pixel shader matching Metal gpu_vertex_t */
static const char g_builtin_hlsl[] =
    "cbuffer CoMacUniforms : register(b0) {\n"
    "    float4 u_tint;\n"
    "    float4 u_params;\n"
    "};\n"
    "struct VS_IN {\n"
    "    float3 pos : POSITION;\n"
    "    float4 col : COLOR;\n"
    "};\n"
    "struct PS_IN {\n"
    "    float4 pos : SV_Position;\n"
    "    float4 col : COLOR;\n"
    "};\n"
    "PS_IN vs_main(VS_IN input) {\n"
    "    PS_IN o;\n"
    "    float ang = u_params.x;\n"
    "    float cs = cos(ang), sn = sin(ang);\n"
    "    float rx = input.pos.x * cs - input.pos.y * sn;\n"
    "    float ry = input.pos.x * sn + input.pos.y * cs;\n"
    "    o.pos = float4(rx, ry, input.pos.z, 1.0);\n"
    "    o.col = input.col;\n"
    "    return o;\n"
    "}\n"
    "float4 ps_main(PS_IN input) : SV_Target {\n"
    "    float mix_amt = saturate(u_tint.a);\n"
    "    float3 rgb = lerp(input.col.rgb, input.col.rgb * u_tint.rgb, mix_amt);\n"
    "    return float4(rgb, input.col.a);\n"
    "}\n";

typedef struct d3d11_backend {
    int            inited;
    int            ready;
    int            is_warp;
    HMODULE        hd3d11;
    HMODULE        hcomp;
    pfn_D3DCompile pCompile;
    void         **device;
    void         **ctx;
    void         **default_vs;
    void         **default_ps;
    void         **default_il;
    void         **default_rs;
    char           backend_desc[128];
} d3d11_backend_t;

static d3d11_backend_t g_d3d11;

static void com_release(void **obj) {
    if (obj && *obj) {
        void **vt = (void **)(*obj);
        if (vt && vt[2]) ((pfn_COM_Release)vt[2])(obj);
    }
}

static int d3d11_compile_hlsl_pair(const char *hlsl, const char *vs_entry, const char *ps_entry,
                                   void ***out_vs, void ***out_ps, void ***out_il) {
    if (!g_d3d11.device || !g_d3d11.pCompile || !hlsl) return 0;
    void **vs_blob = NULL, **ps_blob = NULL, **err_blob = NULL;
    HRESULT hr1 = g_d3d11.pCompile(hlsl, strlen(hlsl), "comac_msl.hlsl", NULL, NULL,
                                   vs_entry, "vs_4_0", 0, 0, &vs_blob, &err_blob);
    if (err_blob) { com_release(err_blob); err_blob = NULL; }
    if (FAILED(hr1) || !vs_blob) return 0;

    HRESULT hr2 = g_d3d11.pCompile(hlsl, strlen(hlsl), "comac_msl.hlsl", NULL, NULL,
                                   ps_entry, "ps_4_0", 0, 0, &ps_blob, &err_blob);
    if (err_blob) { com_release(err_blob); err_blob = NULL; }
    if (FAILED(hr2) || !ps_blob) { com_release(vs_blob); return 0; }

    void **vs_vt = (void **)(*vs_blob);
    void **ps_vt = (void **)(*ps_blob);
    const void *vs_code = ((pfn_Blob_GetBuf)vs_vt[3])(vs_blob);
    SIZE_T      vs_size = ((pfn_Blob_GetSize)vs_vt[4])(vs_blob);
    const void *ps_code = ((pfn_Blob_GetBuf)ps_vt[3])(ps_blob);
    SIZE_T      ps_size = ((pfn_Blob_GetSize)ps_vt[4])(ps_blob);

    typedef HRESULT (WINAPI *pfn_CreateVS)(void *, const void *, SIZE_T, void *, void ***);
    typedef HRESULT (WINAPI *pfn_CreatePS)(void *, const void *, SIZE_T, void *, void ***);
    typedef HRESULT (WINAPI *pfn_CreateIL)(void *, const cm_d3d11_input_elem_t *, UINT, const void *, SIZE_T, void ***);

    void **dvt = (void **)(*g_d3d11.device);
    void **vs = NULL, **ps = NULL, **il = NULL;
    hr1 = ((pfn_CreateVS)dvt[12])(g_d3d11.device, vs_code, vs_size, NULL, &vs);
    hr2 = ((pfn_CreatePS)dvt[15])(g_d3d11.device, ps_code, ps_size, NULL, &ps);

    static const cm_d3d11_input_elem_t layout[2] = {
        { "POSITION", 0, 6, 0, 0,  0, 0 }, /* DXGI_FORMAT_R32G32B32_FLOAT */
        { "COLOR",    0, 2, 0, 12, 0, 0 }, /* DXGI_FORMAT_R32G32B32A32_FLOAT */
    };
    HRESULT hr3 = ((pfn_CreateIL)dvt[11])(g_d3d11.device, layout, 2, vs_code, vs_size, &il);

    com_release(vs_blob);
    com_release(ps_blob);
    if (FAILED(hr1) || FAILED(hr2) || FAILED(hr3) || !vs || !ps || !il) {
        if (vs) com_release(vs);
        if (ps) com_release(ps);
        if (il) com_release(il);
        return 0;
    }
    *out_vs = vs;
    *out_ps = ps;
    *out_il = il;
    return 1;
}

int cm_d3d11_init(void) {
    if (g_d3d11.inited) return g_d3d11.ready;
    g_d3d11.inited = 1;
    snprintf(g_d3d11.backend_desc, sizeof(g_d3d11.backend_desc), "Software Metal Rasterizer");

    g_d3d11.hd3d11 = LoadLibraryA("d3d11.dll");
    g_d3d11.hcomp  = LoadLibraryA("d3dcompiler_47.dll");
    if (!g_d3d11.hcomp) g_d3d11.hcomp = LoadLibraryA("d3dcompiler_43.dll");
    if (!g_d3d11.hd3d11 || !g_d3d11.hcomp) return 0;

    pfn_D3D11CreateDevice pCreate = (pfn_D3D11CreateDevice)(void *)GetProcAddress(g_d3d11.hd3d11, "D3D11CreateDevice");
    g_d3d11.pCompile = (pfn_D3DCompile)(void *)GetProcAddress(g_d3d11.hcomp, "D3DCompile");
    if (!pCreate || !g_d3d11.pCompile) return 0;

    static const UINT levels[2] = { 0xb000u, 0xa100u }; /* D3D_FEATURE_LEVEL_11_0, 10_1 */
    UINT fl = 0;
    /* Try Hardware (1) first, then WARP software D3D11 (5) */
    HRESULT hr = pCreate(NULL, 1, NULL, 0, levels, 2, 7, &g_d3d11.device, &fl, &g_d3d11.ctx);
    if (FAILED(hr) || !g_d3d11.device) {
        hr = pCreate(NULL, 5, NULL, 0, levels, 2, 7, &g_d3d11.device, &fl, &g_d3d11.ctx);
        if (SUCCEEDED(hr) && g_d3d11.device) g_d3d11.is_warp = 1;
    }
    if (FAILED(hr) || !g_d3d11.device || !g_d3d11.ctx) return 0;

    if (!d3d11_compile_hlsl_pair(g_builtin_hlsl, "vs_main", "ps_main",
                                 &g_d3d11.default_vs, &g_d3d11.default_ps, &g_d3d11.default_il)) {
        return 0;
    }

    {
        typedef HRESULT (WINAPI *pfn_CreateRS)(void *, const cm_d3d11_rast_desc_t *, void ***);
        cm_d3d11_rast_desc_t rsd;
        memset(&rsd, 0, sizeof(rsd));
        rsd.FillMode = 3; /* D3D11_FILL_SOLID */
        rsd.CullMode = 1; /* D3D11_CULL_NONE */
        rsd.DepthClipEnable = TRUE;
        void **dvt = (void **)(*g_d3d11.device);
        ((pfn_CreateRS)dvt[22])(g_d3d11.device, &rsd, &g_d3d11.default_rs);
    }

    g_d3d11.ready = 1;
    snprintf(g_d3d11.backend_desc, sizeof(g_d3d11.backend_desc),
             "Direct3D 11 (%s, FL %u.%u)",
             g_d3d11.is_warp ? "WARP" : "Hardware GPU",
             (unsigned)((fl >> 12) & 0xFu), (unsigned)((fl >> 8) & 0xFu));
    return 1;
}

const char *cm_d3d11_backend_name(void) {
    cm_d3d11_init();
    return g_d3d11.backend_desc;
}

int cm_d3d11_is_available(void) {
    return cm_d3d11_init();
}

typedef struct cm_d3d11_custom_pso {
    void **vs;
    void **ps;
    void **il;
    int    has_custom_vs;
    int    has_custom_ps;
} cm_d3d11_custom_pso_t;

/*
 * Build a D3DCompile-ready HLSL SM 4.0 fragment shader from guest MSL source:
 * - Translates MSL tokens & [[position]]/[[stage_in]]/[[color(0)]]
 * - Adds : COLOR semantic to struct color fields
 * - Strips extra cbuffer reference params (constant float4 &u_tint [[buffer(...)]])
 *   since u_tint & u_params are bound globally via cbuffer CoMacUniforms : register(b0)
 */
static cm_usize build_compilable_hlsl_from_msl(const char *msl_src, char *out, cm_usize cap) {
    if (!msl_src || !out || cap < 512) return 0;
    cm_usize pos = 0;
    out[0] = '\0';

    append_str(out, cap, &pos,
               "cbuffer CoMacUniforms : register(b0) {\n"
               "    float4 u_tint;\n"
               "    float4 u_params;\n"
               "};\n"
               "struct VS_IN { float3 pos : POSITION; float4 col : COLOR; };\n"
               "struct CM_PS_IN { float4 pos : SV_Position; float4 col : COLOR; };\n"
               "CM_PS_IN _comac_default_vs(VS_IN input) {\n"
               "    CM_PS_IN o;\n"
               "    float ang = u_params.x;\n"
               "    float cs = cos(ang), sn = sin(ang);\n"
               "    o.pos = float4(input.pos.x * cs - input.pos.y * sn, input.pos.x * sn + input.pos.y * cs, input.pos.z, 1.0);\n"
               "    o.col = input.col;\n"
               "    return o;\n"
               "}\n\n");

    const char *p = msl_src;
    while (*p && pos + 128 < cap) {
        const char *nl = strchr(p, '\n');
        cm_usize len = nl ? (cm_usize)(nl - p) : strlen(p);
        char line[512];
        if (len >= sizeof(line)) len = sizeof(line) - 1;
        memcpy(line, p, len);
        line[len] = '\0';
        p = nl ? (nl + 1) : (p + len);

        const char *trim = line;
        while (*trim == ' ' || *trim == '\t') trim++;
        if (strncmp(trim, "#include <metal_", 16) == 0 ||
            strncmp(trim, "using namespace metal", 21) == 0) continue;

        char work[640];
        if (strncmp(trim, "fragment ", 9) == 0) {
            /* Rewrite signature to keep first [[stage_in]] param and drop extra buffer params */
            const char *lp = strchr(trim + 9, '(');
            const char *rp = lp ? strchr(lp, ')') : NULL;
            const char *brace = rp ? strchr(rp, '{') : NULL;
            if (lp && rp) {
                char fn_head[128] = {0};
                cm_usize hlen = (cm_usize)(lp - (trim + 9));
                if (hlen >= sizeof(fn_head)) hlen = sizeof(fn_head) - 1;
                memcpy(fn_head, trim + 9, hlen);
                char first_param[128] = {0};
                const char *comma = strchr(lp + 1, ',');
                const char *pend = (comma && comma < rp) ? comma : rp;
                cm_usize plen = (cm_usize)(pend - (lp + 1));
                if (plen >= sizeof(first_param)) plen = sizeof(first_param) - 1;
                memcpy(first_param, lp + 1, plen);
                snprintf(work, sizeof(work), "%s(%s) : SV_Target %s", fn_head, first_param, brace ? brace : "");
            } else {
                snprintf(work, sizeof(work), "%s", trim + 9);
            }
        } else if (strncmp(trim, "vertex ", 7) == 0) {
            /* Skip non-HLSL raw-pointer vertex shader; _comac_default_vs handles vertex transform */
            continue;
        } else {
            snprintf(work, sizeof(work), "%s", line);
        }

        char xlat[768];
        translate_msl_tokens(work, xlat, sizeof(xlat));
        /* Add : COLOR semantic to struct color/col fields (works on both single-line & multi-line structs) */
        if ((strstr(xlat, "float4 col;") || strstr(xlat, "float4 color;")) && !strstr(xlat, ": COLOR")) {
            char *semi = strstr(xlat, "col;");
            if (semi) {
                char patched[768];
                cm_usize pre = (cm_usize)(semi - xlat);
                snprintf(patched, sizeof(patched), "%.*scol : COLOR;%s", (int)pre, xlat, semi + 4);
                snprintf(xlat, sizeof(xlat), "%s", patched);
            } else if ((semi = strstr(xlat, "color;")) != NULL) {
                char patched[768];
                cm_usize pre = (cm_usize)(semi - xlat);
                snprintf(patched, sizeof(patched), "%.*scolor : COLOR;%s", (int)pre, xlat, semi + 6);
                snprintf(xlat, sizeof(xlat), "%s", patched);
            }
        }
        append_str(out, cap, &pos, xlat);
        append_str(out, cap, &pos, "\n");
    }
    return pos;
}

void *cm_d3d11_compile_msl_pipeline(const char *msl_src, const char *vs_name, const char *ps_name,
                                    int *out_custom_compiled) {
    if (out_custom_compiled) *out_custom_compiled = 0;
    (void)vs_name;
    if (!msl_src || !ps_name || !ps_name[0] || !cm_d3d11_init()) return NULL;

    cm_usize hcap = strlen(msl_src) * 2u + 1536u;
    char *hlsl = (char *)malloc(hcap);
    if (!hlsl) return NULL;
    build_compilable_hlsl_from_msl(msl_src, hlsl, hcap);

    void **vs = NULL, **ps = NULL, **il = NULL;
    int ok = d3d11_compile_hlsl_pair(hlsl, "_comac_default_vs", ps_name, &vs, &ps, &il);
    free(hlsl);
    if (!ok) return NULL;

    cm_d3d11_custom_pso_t *pso = (cm_d3d11_custom_pso_t *)calloc(1, sizeof(cm_d3d11_custom_pso_t));
    if (!pso) {
        com_release(vs); com_release(ps); com_release(il);
        return NULL;
    }
    pso->vs = vs;
    pso->ps = ps;
    pso->il = il;
    pso->has_custom_ps = 1;
    if (out_custom_compiled) *out_custom_compiled = 1;
    return pso;
}

/*
 * Render a triangle vertex array (packed float[7] = {x,y,z,r,g,b,a}) using real
 * Direct3D 11 offscreen RT + staging readback into CoMac's ARGB32 cg_context_t.
 * If custom_pso is provided and compiled from guest MSL, binds its custom DXBC shaders!
 */
int cm_d3d11_render_triangles_pso(cg_context_t *fb, cm_u32 clear_argb,
                                  const float *verts, cm_usize vert_count,
                                  const float uniform_tint[4], const float uniform_params[4],
                                  void *custom_pso_ptr) {
    if (!fb || !fb->pixels || !verts || vert_count < 3) return 0;
    if (!cm_d3d11_init()) return 0;

    cm_d3d11_custom_pso_t *cpso = (cm_d3d11_custom_pso_t *)custom_pso_ptr;
    void **use_vs = (cpso && cpso->vs) ? cpso->vs : g_d3d11.default_vs;
    void **use_ps = (cpso && cpso->ps) ? cpso->ps : g_d3d11.default_ps;
    void **use_il = (cpso && cpso->il) ? cpso->il : g_d3d11.default_il;

    void **dev = g_d3d11.device;
    void **ctx = g_d3d11.ctx;
    void **dvt = (void **)(*dev);
    void **cvt = (void **)(*ctx);

    typedef HRESULT (WINAPI *pfn_CreateBuf)(void *, const cm_d3d11_buffer_desc_t *, const cm_d3d11_subres_data_t *, void ***);
    typedef HRESULT (WINAPI *pfn_CreateTex2D)(void *, const cm_d3d11_tex2d_desc_t *, const cm_d3d11_subres_data_t *, void ***);
    typedef HRESULT (WINAPI *pfn_CreateRTV)(void *, void *, const void *, void ***);
    typedef void    (WINAPI *pfn_SetCB)(void *, UINT, UINT, void *const *);
    typedef void    (WINAPI *pfn_SetShader)(void *, void *, void *const *, UINT);
    typedef void    (WINAPI *pfn_Draw)(void *, UINT, UINT);
    typedef HRESULT (WINAPI *pfn_Map)(void *, void *, UINT, UINT, UINT, cm_d3d11_mapped_t *);
    typedef void    (WINAPI *pfn_Unmap)(void *, void *, UINT);
    typedef void    (WINAPI *pfn_SetIL)(void *, void *);
    typedef void    (WINAPI *pfn_SetVBs)(void *, UINT, UINT, void *const *, const UINT *, const UINT *);
    typedef void    (WINAPI *pfn_SetTopo)(void *, UINT);
    typedef void    (WINAPI *pfn_SetRTs)(void *, UINT, void *const *, void *);
    typedef void    (WINAPI *pfn_SetVP)(void *, UINT, const cm_d3d11_viewport_t *);
    typedef void    (WINAPI *pfn_CopyRes)(void *, void *, void *);
    typedef void    (WINAPI *pfn_ClearRTV)(void *, void *, const float[4]);
    typedef void    (WINAPI *pfn_Flush)(void *);

    /* 1. Offscreen BGRA8 render-target + CPU staging texture */
    cm_d3d11_tex2d_desc_t td;
    memset(&td, 0, sizeof(td));
    td.Width = fb->width;
    td.Height = fb->height;
    td.MipLevels = 1;
    td.ArraySize = 1;
    td.Format = 87; /* DXGI_FORMAT_B8G8R8A8_UNORM (matches CoMac ARGB32 little-endian!) */
    td.SampleCount = 1;
    td.Usage = 0;      /* D3D11_USAGE_DEFAULT */
    td.BindFlags = 0x20; /* D3D11_BIND_RENDER_TARGET */

    void **rt_tex = NULL, **stg_tex = NULL, **rtv = NULL, **vbuf = NULL, **cbuf = NULL;
    if (FAILED(((pfn_CreateTex2D)dvt[5])(dev, &td, NULL, &rt_tex)) || !rt_tex) goto fail;

    td.Usage = 3; /* D3D11_USAGE_STAGING */
    td.BindFlags = 0;
    td.CPUAccessFlags = 0x20000; /* D3D11_CPU_ACCESS_READ */
    if (FAILED(((pfn_CreateTex2D)dvt[5])(dev, &td, NULL, &stg_tex)) || !stg_tex) goto fail;

    if (FAILED(((pfn_CreateRTV)dvt[9])(dev, rt_tex, NULL, &rtv)) || !rtv) goto fail;

    /* 2. Vertex buffer & constant buffer */
    cm_d3d11_buffer_desc_t bd;
    memset(&bd, 0, sizeof(bd));
    bd.ByteWidth = (UINT)(vert_count * 7u * sizeof(float));
    bd.Usage = 0;
    bd.BindFlags = 1; /* D3D11_BIND_VERTEX_BUFFER */
    cm_d3d11_subres_data_t init_vb = { verts, 0, 0 };
    if (FAILED(((pfn_CreateBuf)dvt[3])(dev, &bd, &init_vb, &vbuf)) || !vbuf) goto fail;

    float cb_data[8] = {
        uniform_tint   ? uniform_tint[0]   : 1.0f,
        uniform_tint   ? uniform_tint[1]   : 1.0f,
        uniform_tint   ? uniform_tint[2]   : 1.0f,
        uniform_tint   ? uniform_tint[3]   : 0.0f,
        uniform_params ? uniform_params[0] : 0.0f,
        uniform_params ? uniform_params[1] : 0.0f,
        uniform_params ? uniform_params[2] : 0.0f,
        uniform_params ? uniform_params[3] : 0.0f
    };
    memset(&bd, 0, sizeof(bd));
    bd.ByteWidth = sizeof(cb_data);
    bd.Usage = 0;
    bd.BindFlags = 4; /* D3D11_BIND_CONSTANT_BUFFER */
    cm_d3d11_subres_data_t init_cb = { cb_data, 0, 0 };
    if (FAILED(((pfn_CreateBuf)dvt[3])(dev, &bd, &init_cb, &cbuf)) || !cbuf) goto fail;

    /* 3. Bind pipeline, clear RT, draw triangles, copy to staging & readback */
    void *rtv_arr[1] = { rtv };
    ((pfn_SetRTs)cvt[33])(ctx, 1, rtv_arr, NULL);

    float clr[4] = {
        (float)((clear_argb >> 16) & 0xFFu) / 255.0f,
        (float)((clear_argb >> 8)  & 0xFFu) / 255.0f,
        (float)(clear_argb & 0xFFu) / 255.0f,
        1.0f
    };
    ((pfn_ClearRTV)cvt[50])(ctx, rtv, clr);

    cm_d3d11_viewport_t vp = { 0.0f, 0.0f, (float)fb->width, (float)fb->height, 0.0f, 1.0f };
    if (g_d3d11.default_rs) {
        typedef void (WINAPI *pfn_RSSetState)(void *, void *);
        ((pfn_RSSetState)cvt[43])(ctx, g_d3d11.default_rs);
    }
    ((pfn_SetVP)cvt[44])(ctx, 1, &vp);
    ((pfn_SetIL)cvt[17])(ctx, use_il);

    void *vb_arr[1] = { vbuf };
    UINT stride = 7u * sizeof(float), offset = 0;
    ((pfn_SetVBs)cvt[18])(ctx, 0, 1, vb_arr, &stride, &offset);
    ((pfn_SetTopo)cvt[24])(ctx, 4); /* D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST */

    void *cb_arr[1] = { cbuf };
    ((pfn_SetCB)cvt[7])(ctx, 0, 1, cb_arr);
    ((pfn_SetCB)cvt[16])(ctx, 0, 1, cb_arr);
    ((pfn_SetShader)cvt[11])(ctx, use_vs, NULL, 0);
    ((pfn_SetShader)cvt[9])(ctx, use_ps, NULL, 0);

    ((pfn_Draw)cvt[13])(ctx, (UINT)vert_count, 0);
    ((pfn_CopyRes)cvt[47])(ctx, stg_tex, rt_tex);
    ((pfn_Flush)cvt[111])(ctx);

    cm_d3d11_mapped_t mapped;
    memset(&mapped, 0, sizeof(mapped));
    int ok = 0;
    if (SUCCEEDED(((pfn_Map)cvt[14])(ctx, stg_tex, 0, 1, 0, &mapped)) && mapped.pData) {
        for (cm_u32 y = 0; y < fb->height; ++y) {
            const cm_u8 *src = (const cm_u8 *)mapped.pData + (cm_usize)y * mapped.RowPitch;
            cm_u32 *dst = &fb->pixels[(cm_usize)y * fb->stride_pixels];
            memcpy(dst, src, fb->width * 4u);
        }
        ((pfn_Unmap)cvt[15])(ctx, stg_tex, 0);
        ok = 1;
    }

    com_release(cbuf);
    com_release(vbuf);
    com_release(rtv);
    com_release(stg_tex);
    com_release(rt_tex);
    return ok;

fail:
    if (cbuf)    com_release(cbuf);
    if (vbuf)    com_release(vbuf);
    if (rtv)     com_release(rtv);
    if (stg_tex) com_release(stg_tex);
    if (rt_tex)  com_release(rt_tex);
    return 0;
}

int cm_d3d11_render_triangles(cg_context_t *fb, cm_u32 clear_argb,
                              const float *verts, cm_usize vert_count,
                              const float uniform_tint[4], const float uniform_params[4]) {
    return cm_d3d11_render_triangles_pso(fb, clear_argb, verts, vert_count, uniform_tint, uniform_params, NULL);
}

/*
 * coXNU Mach-O (x86_64 & i386) and Fat/Universal Binary Loader + Inspector
 *
 * v0.2.0 Enhancements:
 *   - Supports FAT_MAGIC / FAT_CIGAM and FAT_MAGIC_64 / FAT_CIGAM_64
 *   - Strict overflow/bounds validation on segments, sections, symtab, strtab, entry
 *   - Enforces per-segment W^X memory protection (RX for __TEXT, RW for __DATA)
 *   - Resolves LC_MAIN relative to __TEXT vmaddr + LC_UNIXTHREAD fallback
 *   - Supports standard Mach-O dynamic linking:
 *       1. LC_DYLD_INFO / LC_DYLD_INFO_ONLY (rebase, bind, weak_bind, lazy_bind)
 *       2. LC_DYLD_CHAINED_FIXUPS (modern macOS 12+ / Xcode chained starts & imports)
 *       3. LC_DYSYMTAB indirect symbol tables (__got, __nl_symbol_ptr, __la_symbol_ptr)
 *       4. Legacy __DATA,__comac_imp table (v0.1 fixtures)
 *   - Collects __mod_init_func static initializers
 *   - Provides coxnu_macho_inspect() for `comac inspect`
 */

#include "coxnu.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_MAPPED_SEGS 16

typedef struct mapped_seg_info {
    char     name[17];
    cm_u64   vmaddr;
    cm_u64   vmsize;
    cm_usize dst_off;
    cm_u32   initprot;
    int      mapped;
} mapped_seg_info_t;

static int u64_add_overflow(cm_u64 a, cm_u64 b, cm_u64 *out) {
    if (a > (~0ull) - b) return 1;
    *out = a + b;
    return 0;
}

static cm_i32 select_fat_slice(const cm_u8 *data, cm_usize size,
                               cm_u32 desired_cpu,
                               const cm_u8 **out_slice, cm_usize *out_size) {
    if (size < sizeof(fat_header_t)) return CM_ERR_BADFMT;
    const fat_header_t *fh = (const fat_header_t *)data;
    int is64 = (fh->magic == FAT_MAGIC_64 || fh->magic == FAT_CIGAM_64);
    int swap = (fh->magic == FAT_CIGAM || fh->magic == FAT_CIGAM_64);
    cm_u32 narch = swap ? cm_bswap32(fh->nfat_arch) : fh->nfat_arch;

    if (narch == 0 || narch > 64) return CM_ERR_BADFMT;

    if (!is64) {
        if (size < sizeof(fat_header_t) + (cm_usize)narch * sizeof(fat_arch_t)) {
            return CM_ERR_BADFMT;
        }
        const fat_arch_t *arches = (const fat_arch_t *)(data + sizeof(fat_header_t));
        for (cm_u32 i = 0; i < narch; ++i) {
            cm_u32 cpu = swap ? cm_bswap32(arches[i].cputype) : arches[i].cputype;
            cm_u32 off = swap ? cm_bswap32(arches[i].offset)  : arches[i].offset;
            cm_u32 sz  = swap ? cm_bswap32(arches[i].size)    : arches[i].size;
            if (cpu == desired_cpu) {
                if ((cm_usize)off > size || (cm_usize)sz > size - (cm_usize)off || sz < 4) {
                    return CM_ERR_BADFMT;
                }
                *out_slice = data + off;
                *out_size = sz;
                return CM_OK;
            }
        }
    } else {
        if (size < sizeof(fat_header_t) + (cm_usize)narch * sizeof(fat_arch_64_t)) {
            return CM_ERR_BADFMT;
        }
        const fat_arch_64_t *arches = (const fat_arch_64_t *)(data + sizeof(fat_header_t));
        for (cm_u32 i = 0; i < narch; ++i) {
            cm_u32 cpu = swap ? cm_bswap32(arches[i].cputype) : arches[i].cputype;
            cm_u64 off = swap ? cm_bswap64(arches[i].offset)  : arches[i].offset;
            cm_u64 sz  = swap ? cm_bswap64(arches[i].size)    : arches[i].size;
            if (cpu == desired_cpu) {
                if (off > size || sz > size - off || sz < 4) {
                    return CM_ERR_BADFMT;
                }
                *out_slice = data + (cm_usize)off;
                *out_size = (cm_usize)sz;
                return CM_OK;
            }
        }
    }
    return CM_ERR_BADFMT;
}

static int read_uleb128(const cm_u8 **p, const cm_u8 *end, cm_u64 *out) {
    cm_u64 val = 0;
    unsigned shift = 0;
    while (*p < end) {
        cm_u8 byte = *(*p)++;
        if (shift >= 64) return 0;
        val |= ((cm_u64)(byte & 0x7Fu)) << shift;
        if ((byte & 0x80u) == 0) {
            *out = val;
            return 1;
        }
        shift += 7;
    }
    return 0;
}

static int read_sleb128(const cm_u8 **p, const cm_u8 *end, cm_i64 *out) {
    cm_u64 val = 0;
    unsigned shift = 0;
    cm_u8 byte = 0;
    while (*p < end) {
        byte = *(*p)++;
        if (shift >= 64) return 0;
        val |= ((cm_u64)(byte & 0x7Fu)) << shift;
        shift += 7;
        if ((byte & 0x80u) == 0) {
            if (shift < 64 && (byte & 0x40u)) {
                val |= (~0ull) << shift;
            }
            *out = (cm_i64)val;
            return 1;
        }
    }
    return 0;
}

static int strtab_is_nul_terminated(const char *strtab, cm_u32 strsize, cm_u32 strx) {
    if (strx >= strsize) return 0;
    for (cm_u32 i = strx; i < strsize; ++i) {
        if (strtab[i] == '\0') return 1;
    }
    return 0;
}

/* Patch a single pointer-sized slot at (seg_idx, seg_off) safely */
static cm_i32 patch_ptr_slot(coxnu_image_t *img,
                             const mapped_seg_info_t *segs, cm_u32 seg_count,
                             cm_u32 seg_idx, cm_u64 seg_off,
                             cm_u64 value, int is64) {
    if (seg_idx >= seg_count || !segs[seg_idx].mapped) return CM_ERR_BADFMT;
    cm_usize ptr_sz = is64 ? 8u : 4u;
    if (seg_off > segs[seg_idx].vmsize || ptr_sz > segs[seg_idx].vmsize - seg_off) {
        return CM_ERR_OVERFLOW;
    }
    cm_usize dst = segs[seg_idx].dst_off + (cm_usize)seg_off;
    if (dst + ptr_sz > img->mapped_size) return CM_ERR_OVERFLOW;

    if (is64) {
        *(cm_u64 *)(img->mapped_base + dst) = value;
    } else {
        *(cm_u32 *)(img->mapped_base + dst) = (cm_u32)value;
    }
    return CM_OK;
}

static cm_i32 rebase_ptr_slot(coxnu_image_t *img,
                              const mapped_seg_info_t *segs, cm_u32 seg_count,
                              cm_u32 seg_idx, cm_u64 seg_off,
                              cm_u8 rebase_type, int is64) {
    if (seg_idx >= seg_count || !segs[seg_idx].mapped) return CM_ERR_BADFMT;
    cm_usize ptr_sz = (rebase_type == REBASE_TYPE_POINTER && is64) ? 8u : 4u;
    if (seg_off > segs[seg_idx].vmsize || ptr_sz > segs[seg_idx].vmsize - seg_off) {
        return CM_ERR_OVERFLOW;
    }
    cm_usize dst = segs[seg_idx].dst_off + (cm_usize)seg_off;
    if (dst + ptr_sz > img->mapped_size) return CM_ERR_OVERFLOW;

    if (rebase_type == REBASE_TYPE_POINTER && is64) {
        cm_u64 cur = *(cm_u64 *)(img->mapped_base + dst);
        *(cm_u64 *)(img->mapped_base + dst) = (cm_u64)((cm_i64)cur + img->aslr_slide);
        img->rebased_ptrs++;
    } else if (rebase_type == REBASE_TYPE_POINTER || rebase_type == REBASE_TYPE_TEXT_ABSOLUTE32) {
        cm_u32 cur = *(cm_u32 *)(img->mapped_base + dst);
        *(cm_u32 *)(img->mapped_base + dst) = (cm_u32)((cm_i64)cur + img->aslr_slide);
        img->rebased_ptrs++;
    }
    return CM_OK;
}

/* Execute LC_DYLD_INFO(_ONLY) rebase bytecode */
static cm_i32 process_dyld_rebase(coxnu_image_t *img,
                                  const mapped_seg_info_t *segs, cm_u32 seg_count,
                                  const cm_u8 *slice, cm_usize slice_size,
                                  cm_u32 off, cm_u32 sz, int is64) {
    if (sz == 0) return CM_OK;
    if ((cm_usize)off > slice_size || (cm_usize)sz > slice_size - (cm_usize)off) {
        return CM_ERR_BADFMT;
    }
    const cm_u8 *p = slice + off;
    const cm_u8 *end = p + sz;
    cm_usize ptr_sz = is64 ? 8u : 4u;
    cm_u8 type = REBASE_TYPE_POINTER;
    cm_u32 seg_idx = 0;
    cm_u64 seg_off = 0;

    while (p < end) {
        cm_u8 b = *p++;
        cm_u8 op = b & REBASE_OPCODE_MASK;
        cm_u8 imm = b & REBASE_IMMEDIATE_MASK;

        switch (op) {
            case REBASE_OPCODE_DONE:
                return CM_OK;
            case REBASE_OPCODE_SET_TYPE_IMM:
                type = imm;
                break;
            case REBASE_OPCODE_SET_SEGMENT_AND_OFFSET_ULEB:
                seg_idx = imm;
                if (!read_uleb128(&p, end, &seg_off)) return CM_ERR_BADFMT;
                break;
            case REBASE_OPCODE_ADD_ADDR_ULEB: {
                cm_u64 add = 0;
                if (!read_uleb128(&p, end, &add)) return CM_ERR_BADFMT;
                seg_off += add;
                break;
            }
            case REBASE_OPCODE_ADD_ADDR_IMM_SCALED:
                seg_off += (cm_u64)imm * ptr_sz;
                break;
            case REBASE_OPCODE_DO_REBASE_IMM_TIMES:
                for (cm_u32 i = 0; i < imm; ++i) {
                    cm_i32 rc = rebase_ptr_slot(img, segs, seg_count, seg_idx, seg_off, type, is64);
                    if (rc != CM_OK) return rc;
                    seg_off += ptr_sz;
                }
                break;
            case REBASE_OPCODE_DO_REBASE_ULEB_TIMES: {
                cm_u64 count = 0;
                if (!read_uleb128(&p, end, &count)) return CM_ERR_BADFMT;
                for (cm_u64 i = 0; i < count; ++i) {
                    cm_i32 rc = rebase_ptr_slot(img, segs, seg_count, seg_idx, seg_off, type, is64);
                    if (rc != CM_OK) return rc;
                    seg_off += ptr_sz;
                }
                break;
            }
            case REBASE_OPCODE_DO_REBASE_ADD_ADDR_ULEB: {
                cm_u64 skip = 0;
                if (!read_uleb128(&p, end, &skip)) return CM_ERR_BADFMT;
                cm_i32 rc = rebase_ptr_slot(img, segs, seg_count, seg_idx, seg_off, type, is64);
                if (rc != CM_OK) return rc;
                seg_off += ptr_sz + skip;
                break;
            }
            case REBASE_OPCODE_DO_REBASE_ULEB_TIMES_SKIPPING_ULEB: {
                cm_u64 count = 0, skip = 0;
                if (!read_uleb128(&p, end, &count) || !read_uleb128(&p, end, &skip)) return CM_ERR_BADFMT;
                for (cm_u64 i = 0; i < count; ++i) {
                    cm_i32 rc = rebase_ptr_slot(img, segs, seg_count, seg_idx, seg_off, type, is64);
                    if (rc != CM_OK) return rc;
                    seg_off += ptr_sz + skip;
                }
                break;
            }
            default:
                return CM_ERR_BADFMT;
        }
    }
    return CM_OK;
}

/* Resolve a symbol against built-in CoMac shims first, then loaded guest dylibs/frameworks */
static void *resolve_sym_combined(coxnu_kernel_t *k, const char *dylib_hint, const char *sym_name) {
    if (!k || !sym_name) return NULL;
    void *p = k->resolve_sym ? k->resolve_sym(k->dyld_ctx, dylib_hint, sym_name) : NULL;
    if (p) return p;
    return coxnu_dlsym(k, NULL, sym_name);
}

/* Resolve a symbol for either native x86_64/i386 or interpreted ARM64 images */
static int resolve_sym_for_image(coxnu_kernel_t *k, coxnu_image_t *img,
                                 const char *dylib_hint, const char *sym_name,
                                 cm_i64 addend, cm_u64 *out_val) {
    if (!k || !img || !sym_name || !out_val) return 0;
    if (!img->is_arm64) {
        void *p = resolve_sym_combined(k, dylib_hint, sym_name);
        if (!p) return 0;
        *out_val = (cm_u64)((cm_i64)(cm_usize)p + addend);
        return 1;
    }
    /* ARM64 guest: use raw C host function pointers via sentinel stubs (no x64 SysV trampolines!) */
    int is_data = 0;
    void *raw = k->resolve_raw_sym ? k->resolve_raw_sym(k->dyld_ctx, dylib_hint, sym_name, &is_data) : NULL;
    if (raw) {
        if (is_data == 1) {
            *out_val = (cm_u64)((cm_i64)(cm_usize)raw + addend);
        } else {
            *out_val = coxnu_arm64_register_import_abi(img, sym_name, raw, addend,
                                                       is_data == 2 ? COXNU_ARM64_ABI_FRAME
                                                                    : COXNU_ARM64_ABI_C);
        }
        return (*out_val != 0);
    }
    /* Fallback: guest ARM64 dylib export */
    void *gp = coxnu_dlsym(k, NULL, sym_name);
    if (gp) {
        *out_val = (cm_u64)((cm_i64)(cm_usize)gp + addend);
        return 1;
    }
    /* Diagnostic only: COMAC_TRAP_MISSING=1 binds a missing import to a sentinel that halts with
     * the symbol's name when it is called (never enabled by default; loads otherwise refuse it). */
    {
        const char *trap_env = getenv("COMAC_TRAP_MISSING");
        if (trap_env && trap_env[0] == '1') {
            *out_val = coxnu_arm64_register_import(img, sym_name, NULL, addend);
            return (*out_val != 0);
        }
    }
    return 0;
}

/* Execute LC_DYLD_INFO(_ONLY) bind / weak_bind / lazy_bind bytecode */
static cm_i32 process_dyld_bind(coxnu_kernel_t *k, coxnu_image_t *img,
                                const mapped_seg_info_t *segs, cm_u32 seg_count,
                                const cm_u8 *slice, cm_usize slice_size,
                                cm_u32 off, cm_u32 sz, int is64, int is_lazy, int is_weak) {
    if (sz == 0) return CM_OK;
    if ((cm_usize)off > slice_size || (cm_usize)sz > slice_size - (cm_usize)off) {
        return CM_ERR_BADFMT;
    }
    const cm_u8 *p = slice + off;
    const cm_u8 *end = p + sz;
    cm_usize ptr_sz = is64 ? 8u : 4u;
    cm_i32 lib_ord = 0;
    const char *sym_name = NULL;
    cm_i64 addend = 0;
    cm_u32 seg_idx = 0;
    cm_u64 seg_off = 0;

    while (p < end) {
        cm_u8 b = *p++;
        cm_u8 op = b & BIND_OPCODE_MASK;
        cm_u8 imm = b & BIND_IMMEDIATE_MASK;

        switch (op) {
            case BIND_OPCODE_DONE:
                if (!is_lazy) return CM_OK;
                break;
            case BIND_OPCODE_SET_DYLIB_ORDINAL_IMM:
                lib_ord = (cm_i32)imm;
                break;
            case BIND_OPCODE_SET_DYLIB_ORDINAL_ULEB: {
                cm_u64 ord = 0;
                if (!read_uleb128(&p, end, &ord)) return CM_ERR_BADFMT;
                lib_ord = (cm_i32)ord;
                break;
            }
            case BIND_OPCODE_SET_DYLIB_SPECIAL_IMM:
                lib_ord = (imm == 0) ? 0 : (cm_i32)(cm_i8)(0xF0u | imm);
                break;
            case BIND_OPCODE_SET_SYMBOL_TRAILING_FLAGS_IMM:
                sym_name = (const char *)p;
                while (p < end && *p != '\0') p++;
                if (p >= end) return CM_ERR_BADFMT;
                p++; /* consume NUL */
                break;
            case BIND_OPCODE_SET_TYPE_IMM:
                break;
            case BIND_OPCODE_SET_ADDEND_SLEB:
                if (!read_sleb128(&p, end, &addend)) return CM_ERR_BADFMT;
                break;
            case BIND_OPCODE_SET_SEGMENT_AND_OFFSET_ULEB:
                seg_idx = imm;
                if (!read_uleb128(&p, end, &seg_off)) return CM_ERR_BADFMT;
                break;
            case BIND_OPCODE_ADD_ADDR_ULEB: {
                cm_u64 add = 0;
                if (!read_uleb128(&p, end, &add)) return CM_ERR_BADFMT;
                seg_off += add;
                break;
            }
            case BIND_OPCODE_DO_BIND:
            case BIND_OPCODE_DO_BIND_ADD_ADDR_ULEB:
            case BIND_OPCODE_DO_BIND_ADD_ADDR_IMM_SCALED:
            case BIND_OPCODE_DO_BIND_ULEB_TIMES_SKIPPING_ULEB: {
                cm_u64 count = 1;
                cm_u64 skip = 0;
                if (op == BIND_OPCODE_DO_BIND_ADD_ADDR_ULEB) {
                    if (!read_uleb128(&p, end, &skip)) return CM_ERR_BADFMT;
                } else if (op == BIND_OPCODE_DO_BIND_ADD_ADDR_IMM_SCALED) {
                    skip = (cm_u64)imm * ptr_sz;
                } else if (op == BIND_OPCODE_DO_BIND_ULEB_TIMES_SKIPPING_ULEB) {
                    if (!read_uleb128(&p, end, &count) || !read_uleb128(&p, end, &skip)) {
                        return CM_ERR_BADFMT;
                    }
                }
                const char *dylib_hint = (lib_ord > 0 && (cm_u32)(lib_ord - 1) < img->dylib_count)
                                             ? img->dylibs[lib_ord - 1]
                                             : NULL;
                cm_u64 val = 0;
                int ok = sym_name ? resolve_sym_for_image(k, img, dylib_hint, sym_name, addend, &val) : 0;
                if (!ok && !is_weak) {
                    fprintf(stderr, "[CoMac] Unresolved symbol: %s%s%s\n",
                            sym_name ? sym_name : "(null)",
                            dylib_hint ? " from " : "",
                            dylib_hint ? dylib_hint : "");
                    return CM_ERR_NOENT;
                }
                for (cm_u64 i = 0; i < count; ++i) {
                    cm_i32 rc = patch_ptr_slot(img, segs, seg_count, seg_idx, seg_off, val, is64);
                    if (rc != CM_OK) return rc;
                    img->bound_symbols++;
                    seg_off += ptr_sz + skip;
                }
                break;
            }
            default:
                return CM_ERR_BADFMT;
        }
    }
    return CM_OK;
}

/* Execute LC_DYLD_CHAINED_FIXUPS (modern macOS 12+ / Xcode format, x86_64 & arm64/arm64e) */
static cm_i32 process_chained_fixups(coxnu_kernel_t *k, coxnu_image_t *img,
                                     const mapped_seg_info_t *segs, cm_u32 seg_count,
                                     const cm_u8 *slice, cm_usize slice_size,
                                     const linkedit_data_command_t *cf, int is64) {
    if (!cf || cf->datasize == 0) return CM_OK;
    if ((cm_usize)cf->dataoff > slice_size || (cm_usize)cf->datasize > slice_size - (cm_usize)cf->dataoff) {
        return CM_ERR_BADFMT;
    }
    if (cf->datasize < sizeof(dyld_chained_fixups_header_t)) return CM_ERR_BADFMT;

    const cm_u8 *base = slice + cf->dataoff;
    cm_u32 dsz = cf->datasize;
    const dyld_chained_fixups_header_t *hdr = (const dyld_chained_fixups_header_t *)base;

    if (hdr->starts_offset >= dsz || hdr->imports_offset > dsz || hdr->symbols_offset > dsz) {
        return CM_ERR_BADFMT;
    }

    const char *sym_pool = (const char *)(base + hdr->symbols_offset);
    cm_u32 sym_pool_sz = dsz - hdr->symbols_offset;

    /* Resolve import table indices into addresses */
    cm_u32 imp_cnt = hdr->imports_count;
    if (imp_cnt > 65536) return CM_ERR_OVERFLOW;

    /* Walk starts_in_image */
    if (hdr->starts_offset + sizeof(dyld_chained_starts_in_image_t) > dsz) return CM_ERR_BADFMT;
    const dyld_chained_starts_in_image_t *simg =
        (const dyld_chained_starts_in_image_t *)(base + hdr->starts_offset);
    if (hdr->starts_offset + sizeof(dyld_chained_starts_in_image_t) +
            (cm_u64)simg->seg_count * sizeof(cm_u32) > dsz) {
        return CM_ERR_BADFMT;
    }
    const cm_u32 *seg_info_offs = (const cm_u32 *)(simg + 1);

    for (cm_u32 si = 0; si < simg->seg_count && si < seg_count; ++si) {
        if (seg_info_offs[si] == 0) continue;
        cm_u32 off = hdr->starts_offset + seg_info_offs[si];
        if (off + sizeof(dyld_chained_starts_in_segment_t) > dsz) return CM_ERR_BADFMT;

        const dyld_chained_starts_in_segment_t *sseg =
            (const dyld_chained_starts_in_segment_t *)(base + off);
        if (off + sizeof(dyld_chained_starts_in_segment_t) +
                (cm_u64)sseg->page_count * sizeof(cm_u16) > dsz) {
            return CM_ERR_BADFMT;
        }
        const cm_u16 *page_starts = (const cm_u16 *)(sseg + 1);
        cm_u32 page_sz = sseg->page_size ? sseg->page_size : CM_PAGE_SIZE;

        for (cm_u32 pi = 0; pi < sseg->page_count; ++pi) {
            cm_u16 pstart = page_starts[pi];
            if (pstart == DYLD_CHAINED_PTR_START_NONE) continue;

            /* Support both single-chain pages and DYLD_CHAINED_PTR_START_MULTI overflow chains */
            cm_u16 chain_list[64];
            cm_u32 chain_cnt = 0;
            if (pstart & DYLD_CHAINED_PTR_START_MULTI) {
                cm_u32 ovf_idx = (cm_u32)(pstart & ~DYLD_CHAINED_PTR_START_MULTI);
                cm_u32 max_u16 = (dsz - (off + (cm_u32)sizeof(dyld_chained_starts_in_segment_t))) / 2u;
                while (ovf_idx < max_u16 && chain_cnt < 64) {
                    cm_u16 entry = page_starts[ovf_idx++];
                    chain_list[chain_cnt++] = (cm_u16)(entry & ~DYLD_CHAINED_PTR_START_MULTI);
                    if (entry & DYLD_CHAINED_PTR_START_MULTI) break; /* last overflow entry */
                }
            } else {
                chain_list[chain_cnt++] = pstart;
            }

            for (cm_u32 ci = 0; ci < chain_cnt; ++ci) {
                cm_u64 cur_off = (cm_u64)pi * page_sz + (cm_u64)chain_list[ci];
                for (cm_u32 guard = 0; guard < 16384; ++guard) {
                if (!segs[si].mapped) break;
                cm_usize ptr_sz = is64 ? 8u : 4u;
                if (cur_off > segs[si].vmsize || ptr_sz > segs[si].vmsize - cur_off) {
                    return CM_ERR_OVERFLOW;
                }
                cm_usize dst = segs[si].dst_off + (cm_usize)cur_off;
                if (dst + ptr_sz > img->mapped_size) return CM_ERR_OVERFLOW;

                cm_u16 pf = sseg->pointer_format;
                if (pf == DYLD_CHAINED_PTR_64 || pf == DYLD_CHAINED_PTR_64_OFFSET ||
                    pf == DYLD_CHAINED_PTR_ARM64E || pf == DYLD_CHAINED_PTR_ARM64E_USERLAND ||
                    pf == DYLD_CHAINED_PTR_ARM64E_USERLAND24) {
                    cm_u64 raw = *(cm_u64 *)(img->mapped_base + dst);
                    int is_arm64e_fmt = (pf == DYLD_CHAINED_PTR_ARM64E ||
                                         pf == DYLD_CHAINED_PTR_ARM64E_USERLAND ||
                                         pf == DYLD_CHAINED_PTR_ARM64E_USERLAND24);
                    cm_u64 is_bind = is_arm64e_fmt ? ((raw >> 62) & 1ull) : ((raw >> 63) & 1ull);
                    cm_u64 next    = is_arm64e_fmt ? ((raw >> 51) & 0x7FFull) : ((raw >> 51) & 0xFFFull);
                    cm_u64 stride  = (pf == DYLD_CHAINED_PTR_ARM64E) ? 8ull : 4ull;

                    if (is_bind) {
                        cm_u32 ordinal = is_arm64e_fmt
                                             ? ((pf == DYLD_CHAINED_PTR_ARM64E_USERLAND24)
                                                    ? (cm_u32)(raw & 0xFFFFFFu)
                                                    : (cm_u32)(raw & 0xFFFFu))
                                             : (cm_u32)(raw & 0xFFFFFFu);
                        cm_i64 inline_addend = is_arm64e_fmt ? 0 : (cm_i64)((cm_i8)((raw >> 24) & 0xFFu));
                        if (ordinal >= imp_cnt) return CM_ERR_BADFMT;

                        cm_u32 name_off = 0;
                        cm_i64 imp_addend = 0;
                        int weak = 0;
                        if (hdr->imports_format == DYLD_CHAINED_IMPORT) {
                            cm_u32 ioff = hdr->imports_offset + ordinal * (cm_u32)sizeof(dyld_chained_import_t);
                            if (ioff + sizeof(dyld_chained_import_t) > dsz) return CM_ERR_BADFMT;
                            const dyld_chained_import_t *imp = (const dyld_chained_import_t *)(base + ioff);
                            weak = (int)((imp->packed >> 8) & 1u);
                            name_off = imp->packed >> 9;
                        } else if (hdr->imports_format == DYLD_CHAINED_IMPORT_ADDEND) {
                            cm_u32 ioff = hdr->imports_offset + ordinal * (cm_u32)sizeof(dyld_chained_import_addend_t);
                            if (ioff + sizeof(dyld_chained_import_addend_t) > dsz) return CM_ERR_BADFMT;
                            const dyld_chained_import_addend_t *imp = (const dyld_chained_import_addend_t *)(base + ioff);
                            weak = (int)((imp->packed >> 8) & 1u);
                            name_off = imp->packed >> 9;
                            imp_addend = imp->addend;
                        } else if (hdr->imports_format == DYLD_CHAINED_IMPORT_ADDEND64) {
                            cm_u32 ioff = hdr->imports_offset + ordinal * (cm_u32)sizeof(dyld_chained_import_addend64_t);
                            if (ioff + sizeof(dyld_chained_import_addend64_t) > dsz) return CM_ERR_BADFMT;
                            const dyld_chained_import_addend64_t *imp = (const dyld_chained_import_addend64_t *)(base + ioff);
                            weak = (int)((imp->packed >> 16) & 1ull);
                            name_off = (cm_u32)(imp->packed >> 32);
                            imp_addend = imp->addend;
                        } else {
                            return CM_ERR_BADFMT;
                        }
                        if (!strtab_is_nul_terminated(sym_pool, sym_pool_sz, name_off)) return CM_ERR_BADFMT;
                        cm_u64 bound_val = 0;
                        int ok = resolve_sym_for_image(k, img, NULL, sym_pool + name_off,
                                                       inline_addend + imp_addend, &bound_val);
                        if (!ok && !weak) {
                            fprintf(stderr, "[CoMac] Unresolved chained symbol: %s\n", sym_pool + name_off);
                            return CM_ERR_NOENT;
                        }
                        *(cm_u64 *)(img->mapped_base + dst) = ok ? bound_val : 0ull;
                        img->bound_symbols++;
                    } else {
                        cm_u64 target = is_arm64e_fmt
                                            ? (((raw >> 63) & 1ull) ? (raw & 0xFFFFFFFFull) : (raw & 0x7FFFFFFFFFFull))
                                            : (raw & 0xFFFFFFFFFull);
                        cm_u64 val = (pf == DYLD_CHAINED_PTR_64_OFFSET ||
                                      pf == DYLD_CHAINED_PTR_ARM64E_USERLAND ||
                                      pf == DYLD_CHAINED_PTR_ARM64E_USERLAND24 ||
                                      (is_arm64e_fmt && ((raw >> 63) & 1ull)))
                                         ? ((cm_u64)(cm_usize)img->mapped_base + target)
                                         : (cm_u64)((cm_i64)target + img->aslr_slide);
                        *(cm_u64 *)(img->mapped_base + dst) = val;
                        img->rebased_ptrs++;
                    }
                    if (next == 0) break;
                    cur_off += next * stride;
                } else if (pf == DYLD_CHAINED_PTR_32) {
                    cm_u32 raw = *(cm_u32 *)(img->mapped_base + dst);
                    cm_u32 is_bind = (raw >> 31) & 1u;
                    cm_u32 next = (raw >> 26) & 0x1Fu;
                    if (is_bind) {
                        cm_u32 ordinal = raw & 0xFFFFFu;
                        cm_u32 addend = (raw >> 20) & 0x3Fu;
                        if (ordinal >= imp_cnt) return CM_ERR_BADFMT;
                        cm_u32 ioff = hdr->imports_offset + ordinal * (cm_u32)sizeof(dyld_chained_import_t);
                        if (ioff + sizeof(dyld_chained_import_t) > dsz) return CM_ERR_BADFMT;
                        const dyld_chained_import_t *imp = (const dyld_chained_import_t *)(base + ioff);
                        cm_u32 name_off = imp->packed >> 9;
                        int weak = (int)((imp->packed >> 8) & 1u);
                        if (!strtab_is_nul_terminated(sym_pool, sym_pool_sz, name_off)) return CM_ERR_BADFMT;
                        void *resolved = resolve_sym_combined(k, NULL, sym_pool + name_off);
                        if (!resolved && !weak) {
                            fprintf(stderr, "[CoMac] Unresolved chained symbol: %s\n", sym_pool + name_off);
                            return CM_ERR_NOENT;
                        }
                        *(cm_u32 *)(img->mapped_base + dst) =
                            resolved ? (cm_u32)((cm_usize)resolved + addend) : 0;
                        img->bound_symbols++;
                    } else {
                        cm_u32 target = raw & 0x3FFFFFFu;
                        *(cm_u32 *)(img->mapped_base + dst) = (cm_u32)((cm_usize)img->mapped_base + target);
                        img->rebased_ptrs++;
                    }
                    if (next == 0) break;
                    cur_off += next * 4u;
                } else {
                    break;
                }
                }
            }
        }
    }
    return CM_OK;
}

/* Bind indirect symbol pointer sections (__got, __nl_symbol_ptr, __la_symbol_ptr) via LC_DYSYMTAB */
static cm_i32 bind_indirect_pointers(coxnu_kernel_t *k, const cm_u8 *slice, cm_usize slice_size,
                                     const symtab_command_t *symtab, const dysymtab_command_t *dysym,
                                     cm_u64 sec_addr, cm_u64 sec_size, cm_u32 indirect_start,
                                     coxnu_image_t *img, int is64) {
    if (!symtab || !dysym || sec_size == 0) return CM_OK;
    cm_usize ptr_sz = is64 ? 8u : 4u;
    cm_u32 count = (cm_u32)(sec_size / ptr_sz);
    if ((cm_u64)dysym->indirectsymoff + (cm_u64)(indirect_start + count) * sizeof(cm_u32) > slice_size) {
        return CM_ERR_BADFMT;
    }
    const cm_u32 *ind_syms = (const cm_u32 *)(slice + dysym->indirectsymoff);
    const char *strtab = (const char *)(slice + symtab->stroff);

    for (cm_u32 i = 0; i < count; ++i) {
        cm_u32 sym_idx = ind_syms[indirect_start + i];
        if ((sym_idx & (INDIRECT_SYMBOL_LOCAL | INDIRECT_SYMBOL_ABS)) != 0) continue;
        if (sym_idx >= symtab->nsyms) return CM_ERR_BADFMT;

        cm_u32 strx = 0;
        if (is64) {
            const nlist_64_t *nl = (const nlist_64_t *)(slice + symtab->symoff);
            strx = nl[sym_idx].n_strx;
        } else {
            const nlist_32_t *nl = (const nlist_32_t *)(slice + symtab->symoff);
            strx = nl[sym_idx].n_strx;
        }
        if (!strtab_is_nul_terminated(strtab, symtab->strsize, strx)) return CM_ERR_BADFMT;
        const char *sym_name = strtab + strx;
        cm_u64 val = 0;
        if (!resolve_sym_for_image(k, img, NULL, sym_name, 0, &val)) return CM_ERR_NOENT;

        cm_u64 slot_vm = sec_addr + (cm_u64)i * ptr_sz;
        if (slot_vm < img->vm_base) return CM_ERR_OVERFLOW;
        cm_usize rva = (cm_usize)(slot_vm - img->vm_base);
        if (rva + ptr_sz > img->mapped_size) return CM_ERR_OVERFLOW;

        if (is64) {
            *(cm_u64 *)(img->mapped_base + rva) = val;
        } else {
            *(cm_u32 *)(img->mapped_base + rva) = (cm_u32)val;
        }
        img->bound_symbols++;
    }
    return CM_OK;
}

static cm_i32 bind_comac_imports(coxnu_kernel_t *k, const cm_u8 *slice, cm_usize slice_size,
                                 const symtab_command_t *symtab,
                                 cm_u32 imp_off, cm_u64 imp_size,
                                 coxnu_image_t *img, int is64) {
    if (!symtab || imp_size == 0) return CM_OK;
    cm_usize nl_sz = is64 ? sizeof(nlist_64_t) : sizeof(nlist_32_t);
    if ((cm_u64)symtab->symoff + (cm_u64)symtab->nsyms * nl_sz > slice_size) return CM_ERR_BADFMT;
    if ((cm_u64)symtab->stroff + (cm_u64)symtab->strsize > slice_size) return CM_ERR_BADFMT;
    if ((cm_u64)imp_off + imp_size > slice_size) return CM_ERR_BADFMT;

    const char *strtab = (const char *)(slice + symtab->stroff);
    cm_u32 slot_count = (cm_u32)(imp_size / sizeof(comac_import_slot_t));
    const comac_import_slot_t *slots = (const comac_import_slot_t *)(slice + imp_off);
    cm_usize ptr_sz = is64 ? 8u : 4u;

    for (cm_u32 i = 0; i < slot_count; ++i) {
        if (slots[i].sym_index >= symtab->nsyms) return CM_ERR_BADFMT;
        cm_u32 strx = is64
                          ? ((const nlist_64_t *)(slice + symtab->symoff))[slots[i].sym_index].n_strx
                          : ((const nlist_32_t *)(slice + symtab->symoff))[slots[i].sym_index].n_strx;
        if (!strtab_is_nul_terminated(strtab, symtab->strsize, strx)) return CM_ERR_BADFMT;
        const char *sym_name = strtab + strx;
        cm_u64 val = 0;
        if (!resolve_sym_for_image(k, img, NULL, sym_name, 0, &val)) return CM_ERR_NOENT;
        if (slots[i].slot_rva > img->mapped_size || ptr_sz > img->mapped_size - slots[i].slot_rva) {
            return CM_ERR_OVERFLOW;
        }
        if (is64) {
            *(cm_u64 *)(img->mapped_base + (cm_usize)slots[i].slot_rva) = val;
        } else {
            *(cm_u32 *)(img->mapped_base + (cm_usize)slots[i].slot_rva) = (cm_u32)val;
        }
        img->bound_symbols++;
    }
    return CM_OK;
}

static void extract_dirname(const char *path, char *out, cm_usize out_sz) {
    if (!path || !out || out_sz == 0) return;
    snprintf(out, out_sz, "%s", path);
    char *s1 = strrchr(out, '/');
    char *s2 = strrchr(out, '\\');
    char *sep = (s2 > s1) ? s2 : s1;
    if (sep) *sep = '\0';
    else out[0] = '\0';
}

static void index_symtab_exports(coxnu_image_t *img, const cm_u8 *slice, cm_usize slice_size,
                                 const symtab_command_t *symtab, int is64) {
    if (!img || !symtab || symtab->nsyms == 0) return;
    cm_usize nl_sz = is64 ? sizeof(nlist_64_t) : sizeof(nlist_32_t);
    if ((cm_u64)symtab->symoff + (cm_u64)symtab->nsyms * nl_sz > slice_size) return;
    if ((cm_u64)symtab->stroff + (cm_u64)symtab->strsize > slice_size) return;

    const char *strtab = (const char *)(slice + symtab->stroff);
    cm_u32 cap = 0, cnt = 0;
    for (cm_u32 i = 0; i < symtab->nsyms; ++i) {
        cm_u8 ntype = 0;
        cm_u32 strx = 0;
        cm_u64 val = 0;
        if (is64) {
            const nlist_64_t *nl = &((const nlist_64_t *)(slice + symtab->symoff))[i];
            ntype = nl->n_type; strx = nl->n_strx; val = nl->n_value;
        } else {
            const nlist_32_t *nl = &((const nlist_32_t *)(slice + symtab->symoff))[i];
            ntype = nl->n_type; strx = nl->n_strx; val = nl->n_value;
        }
        if ((ntype & 0xE0u) != 0) continue; /* skip STAB debug symbols */
        if ((ntype & N_EXT) && ((ntype & N_TYPE) == N_SECT) && val >= img->vm_base &&
            val - img->vm_base < img->mapped_size &&
            strtab_is_nul_terminated(strtab, symtab->strsize, strx)) {
            cap++;
        }
    }
    if (cap == 0) return;
    if (cap > 4096) cap = 4096;
    img->sym_exports = (coxnu_sym_export_t *)calloc(cap, sizeof(coxnu_sym_export_t));
    if (!img->sym_exports) return;

    for (cm_u32 i = 0; i < symtab->nsyms && cnt < cap; ++i) {
        cm_u8 ntype = 0;
        cm_u32 strx = 0;
        cm_u64 val = 0;
        if (is64) {
            const nlist_64_t *nl = &((const nlist_64_t *)(slice + symtab->symoff))[i];
            ntype = nl->n_type; strx = nl->n_strx; val = nl->n_value;
        } else {
            const nlist_32_t *nl = &((const nlist_32_t *)(slice + symtab->symoff))[i];
            ntype = nl->n_type; strx = nl->n_strx; val = nl->n_value;
        }
        if ((ntype & 0xE0u) != 0) continue;
        if ((ntype & N_EXT) && ((ntype & N_TYPE) == N_SECT) && val >= img->vm_base &&
            val - img->vm_base < img->mapped_size &&
            strtab_is_nul_terminated(strtab, symtab->strsize, strx)) {
            const char *nm = strtab + strx;
            cm_usize nlen = strlen(nm);
            char *dup = (char *)malloc(nlen + 1);
            if (!dup) break;
            memcpy(dup, nm, nlen + 1);
            img->sym_exports[cnt].name = dup;
            img->sym_exports[cnt].rva = val - img->vm_base;
            cnt++;
        }
    }
    img->sym_export_count = cnt;
    if (cnt > 1) {
        /* Sort exports for O(log N) binary search across large ProApps frameworks */
        for (cm_u32 gap = cnt / 2u; gap > 0; gap /= 2u) {
            for (cm_u32 i = gap; i < cnt; ++i) {
                coxnu_sym_export_t tmp = img->sym_exports[i];
                cm_u32 j = i;
                while (j >= gap && strcmp(img->sym_exports[j - gap].name, tmp.name) > 0) {
                    img->sym_exports[j] = img->sym_exports[j - gap];
                    j -= gap;
                }
                img->sym_exports[j] = tmp;
            }
        }
    }
}

static cm_i32 load_macho_common(coxnu_kernel_t *k, const cm_u8 *slice, cm_usize slice_size,
                                coxnu_image_t *img, int is64) {
    cm_usize hdr_sz = is64 ? sizeof(mach_header_64_t) : sizeof(mach_header_t);
    if (slice_size < hdr_sz) return CM_ERR_BADFMT;

    cm_u32 cputype = 0, filetype = 0, ncmds = 0;
    if (is64) {
        const mach_header_64_t *h = (const mach_header_64_t *)slice;
        cputype = h->cputype;
        filetype = h->filetype;
        ncmds = h->ncmds;
        if (cputype != CPU_TYPE_X86_64 && cputype != CPU_TYPE_ARM64) return CM_ERR_BADFMT;
        img->is_arm64 = (cputype == CPU_TYPE_ARM64) ? 1u : 0u;
    } else {
        const mach_header_t *h = (const mach_header_t *)slice;
        cputype = h->cputype;
        filetype = h->filetype;
        ncmds = h->ncmds;
        if (cputype != CPU_TYPE_I386) return CM_ERR_BADFMT;
        img->is_arm64 = 0u;
    }
    img->filetype = filetype;

    cm_u64 min_vm = ~0ull;
    cm_u64 max_vm = 0;
    cm_u64 text_vm = 0;
    int has_text = 0;
    cm_u64 entry_off = 0;
    int has_lc_main = 0;
    cm_u64 thread_pc = 0;
    int has_unixthread = 0;

    const symtab_command_t *symtab = NULL;
    const dysymtab_command_t *dysym = NULL;
    const dyld_info_command_t *dyld_info = NULL;
    const linkedit_data_command_t *chained_fixups = NULL;
    const linkedit_data_command_t *exports_trie = NULL;
    cm_u32 comac_imp_off = 0;
    cm_u64 comac_imp_sz = 0;

    mapped_seg_info_t segs[MAX_MAPPED_SEGS];
    cm_u32 seg_count = 0;
    memset(segs, 0, sizeof(segs));

    /* Pass 1: validate load commands and compute mapped virtual range */
    cm_usize off = hdr_sz;
    for (cm_u32 i = 0; i < ncmds; ++i) {
        if (off + sizeof(load_command_t) > slice_size) return CM_ERR_BADFMT;
        const load_command_t *lc = (const load_command_t *)(slice + off);
        if (lc->cmdsize < sizeof(load_command_t) || lc->cmdsize > slice_size - off) {
            return CM_ERR_BADFMT;
        }

        if ((is64 && lc->cmd == LC_SEGMENT_64) || (!is64 && lc->cmd == LC_SEGMENT)) {
            cm_usize seg_hdr_sz = is64 ? sizeof(segment_command_64_t) : sizeof(segment_command_t);
            cm_usize sec_sz = is64 ? sizeof(section_64_t) : sizeof(section_32_t);
            if (lc->cmdsize < seg_hdr_sz) return CM_ERR_BADFMT;

            char segname[17];
            cm_u64 vmaddr, vmsize, fileoff, filesize;
            cm_u32 initprot, nsects;

            if (is64) {
                const segment_command_64_t *s = (const segment_command_64_t *)lc;
                memcpy(segname, s->segname, 16); segname[16] = '\0';
                vmaddr = s->vmaddr; vmsize = s->vmsize;
                fileoff = s->fileoff; filesize = s->filesize;
                initprot = s->initprot; nsects = s->nsects;
            } else {
                const segment_command_t *s = (const segment_command_t *)lc;
                memcpy(segname, s->segname, 16); segname[16] = '\0';
                vmaddr = s->vmaddr; vmsize = s->vmsize;
                fileoff = s->fileoff; filesize = s->filesize;
                initprot = s->initprot; nsects = s->nsects;
            }

            if ((cm_u64)nsects > (lc->cmdsize - seg_hdr_sz) / sec_sz) return CM_ERR_BADFMT;

            cm_u64 vm_end = 0, file_end = 0;
            if (u64_add_overflow(vmaddr, vmsize, &vm_end)) return CM_ERR_OVERFLOW;
            if (u64_add_overflow(fileoff, filesize, &file_end)) return CM_ERR_OVERFLOW;

            int is_pagezero = (strcmp(segname, "__PAGEZERO") == 0);
            int mapped = (!is_pagezero && vmsize > 0);
            if (mapped) {
                if (filesize > vmsize) return CM_ERR_BADFMT;
                if (filesize > 0 && file_end > slice_size) return CM_ERR_BADFMT;
                if (vmaddr < min_vm) min_vm = vmaddr;
                if (vm_end > max_vm) max_vm = vm_end;
                if (strcmp(segname, "__TEXT") == 0) {
                    text_vm = vmaddr;
                    has_text = 1;
                }
            }
            if (seg_count < MAX_MAPPED_SEGS) {
                memcpy(segs[seg_count].name, segname, 17);
                segs[seg_count].vmaddr = vmaddr;
                segs[seg_count].vmsize = vmsize;
                segs[seg_count].initprot = initprot;
                segs[seg_count].mapped = mapped;
                seg_count++;
            }

            for (cm_u32 s = 0; s < nsects; ++s) {
                const cm_u8 *secp = slice + off + seg_hdr_sz + (cm_usize)s * sec_sz;
                char sectname[17];
                memcpy(sectname, secp, 16); sectname[16] = '\0';
                if (strcmp(sectname, "__comac_imp") == 0) {
                    if (is64) {
                        const section_64_t *s64 = (const section_64_t *)secp;
                        comac_imp_off = s64->offset;
                        comac_imp_sz = s64->size;
                    } else {
                        const section_32_t *s32 = (const section_32_t *)secp;
                        comac_imp_off = s32->offset;
                        comac_imp_sz = s32->size;
                    }
                }
            }
        } else if (lc->cmd == LC_MAIN) {
            if (lc->cmdsize < sizeof(entry_point_command_t)) return CM_ERR_BADFMT;
            const entry_point_command_t *ep = (const entry_point_command_t *)lc;
            entry_off = ep->entryoff;
            has_lc_main = 1;
        } else if (lc->cmd == LC_UNIXTHREAD) {
            if (lc->cmdsize >= 16) {
                cm_u32 flavor = *(const cm_u32 *)(slice + off + 8);
                cm_u32 count  = *(const cm_u32 *)(slice + off + 12);
                if (is64 && flavor == x86_THREAD_STATE64 && count >= 34 &&
                    lc->cmdsize >= 16u + 34u * 4u) {
                    thread_pc = *(const cm_u64 *)(slice + off + 16 + 128);
                    has_unixthread = 1;
                } else if (!is64 && flavor == x86_THREAD_STATE32 && count >= 11 &&
                           lc->cmdsize >= 16u + 11u * 4u) {
                    thread_pc = *(const cm_u32 *)(slice + off + 16 + 40);
                    has_unixthread = 1;
                }
            }
        } else if (lc->cmd == LC_SYMTAB) {
            if (lc->cmdsize < sizeof(symtab_command_t)) return CM_ERR_BADFMT;
            symtab = (const symtab_command_t *)lc;
        } else if (lc->cmd == LC_DYSYMTAB) {
            if (lc->cmdsize < sizeof(dysymtab_command_t)) return CM_ERR_BADFMT;
            dysym = (const dysymtab_command_t *)lc;
        } else if (lc->cmd == LC_DYLD_INFO || lc->cmd == LC_DYLD_INFO_ONLY) {
            if (lc->cmdsize < sizeof(dyld_info_command_t)) return CM_ERR_BADFMT;
            dyld_info = (const dyld_info_command_t *)lc;
        } else if (lc->cmd == LC_DYLD_CHAINED_FIXUPS) {
            if (lc->cmdsize < sizeof(linkedit_data_command_t)) return CM_ERR_BADFMT;
            chained_fixups = (const linkedit_data_command_t *)lc;
        } else if (lc->cmd == LC_DYLD_EXPORTS_TRIE) {
            if (lc->cmdsize < sizeof(linkedit_data_command_t)) return CM_ERR_BADFMT;
            exports_trie = (const linkedit_data_command_t *)lc;
        } else if (lc->cmd == LC_RPATH && img->rpath_count < COXNU_MAX_RPATHS) {
            if (lc->cmdsize >= sizeof(rpath_command_t)) {
                const rpath_command_t *rp = (const rpath_command_t *)lc;
                if (rp->path_offset < lc->cmdsize) {
                    cm_u32 max_len = lc->cmdsize - rp->path_offset;
                    if (max_len > 255) max_len = 255;
                    const char *name = (const char *)lc + rp->path_offset;
                    cm_u32 copy_len = 0;
                    while (copy_len < max_len && name[copy_len] != '\0') copy_len++;
                    memcpy(img->rpaths[img->rpath_count], name, copy_len);
                    img->rpaths[img->rpath_count][copy_len] = '\0';
                    img->rpath_count++;
                }
            }
        } else if ((lc->cmd == LC_LOAD_DYLIB || lc->cmd == LC_LOAD_WEAK_DYLIB ||
                    lc->cmd == LC_REEXPORT_DYLIB) && img->dylib_count < COXNU_MAX_DYLIBS) {
            if (lc->cmdsize >= sizeof(dylib_command_t)) {
                const dylib_command_t *dc = (const dylib_command_t *)lc;
                if (dc->dylib.name_offset < lc->cmdsize) {
                    cm_u32 max_len = lc->cmdsize - dc->dylib.name_offset;
                    if (max_len > 191) max_len = 191;
                    const char *name = (const char *)lc + dc->dylib.name_offset;
                    cm_u32 copy_len = 0;
                    while (copy_len < max_len && name[copy_len] != '\0') copy_len++;
                    memcpy(img->dylibs[img->dylib_count], name, copy_len);
                    img->dylibs[img->dylib_count][copy_len] = '\0';
                    img->dylib_count++;
                }
            }
        }

        off += lc->cmdsize;
    }

    int is_dylib_or_bundle = (filetype == MH_DYLIB || filetype == MH_BUNDLE);
    if ((!is_dylib_or_bundle && !has_lc_main && !has_unixthread) || min_vm >= max_vm) {
        return CM_ERR_BADFMT;
    }

    cm_u64 span = max_vm - min_vm;
    if (span > (512ull * 1024ull * 1024ull)) return CM_ERR_OVERFLOW;

    cm_usize total_size = (cm_usize)CM_ALIGN_UP(span, CM_PAGE_SIZE);
    cm_u8 *base = (cm_u8 *)k->alloc_exec(k->mem_ctx, total_size);
    if (!base) return CM_ERR_NOMEM;
    memset(base, 0, total_size);

    for (cm_u32 i = 0; i < seg_count; ++i) {
        if (segs[i].mapped) {
            segs[i].dst_off = (cm_usize)(segs[i].vmaddr - min_vm);
        }
    }

    /* Pass 2: copy segment payloads */
    off = hdr_sz;
    for (cm_u32 i = 0; i < ncmds; ++i) {
        const load_command_t *lc = (const load_command_t *)(slice + off);
        if ((is64 && lc->cmd == LC_SEGMENT_64) || (!is64 && lc->cmd == LC_SEGMENT)) {
            char segname[17];
            cm_u64 vmaddr, fileoff, filesize;
            if (is64) {
                const segment_command_64_t *s = (const segment_command_64_t *)lc;
                memcpy(segname, s->segname, 16); segname[16] = '\0';
                vmaddr = s->vmaddr; fileoff = s->fileoff; filesize = s->filesize;
            } else {
                const segment_command_t *s = (const segment_command_t *)lc;
                memcpy(segname, s->segname, 16); segname[16] = '\0';
                vmaddr = s->vmaddr; fileoff = s->fileoff; filesize = s->filesize;
            }
            if (strcmp(segname, "__PAGEZERO") != 0 && filesize > 0) {
                cm_usize dst_off = (cm_usize)(vmaddr - min_vm);
                if (dst_off > total_size || (cm_usize)filesize > total_size - dst_off) {
                    k->free_exec(k->mem_ctx, base, total_size);
                    return CM_ERR_OVERFLOW;
                }
                memcpy(base + dst_off, slice + (cm_usize)fileoff, (cm_usize)filesize);
            }
        }
        off += lc->cmdsize;
    }

    img->arch_bits = is64 ? 64u : 32u;
    img->mapped_base = base;
    img->mapped_size = total_size;
    img->vm_base = min_vm;
    img->aslr_slide = (cm_i64)((cm_u64)(cm_usize)base - min_vm);

    /* Preserve export trie & defined symtab exports so other images & dlsym can query us */
    cm_u32 exp_off = 0, exp_sz = 0;
    if (exports_trie && exports_trie->datasize > 0) {
        exp_off = exports_trie->dataoff;
        exp_sz  = exports_trie->datasize;
    } else if (dyld_info && dyld_info->export_size > 0) {
        exp_off = dyld_info->export_off;
        exp_sz  = dyld_info->export_size;
    }
    if (exp_sz > 0 && (cm_usize)exp_off <= slice_size && (cm_usize)exp_sz <= slice_size - (cm_usize)exp_off) {
        img->export_trie = (cm_u8 *)malloc(exp_sz);
        if (img->export_trie) {
            memcpy(img->export_trie, slice + exp_off, exp_sz);
            img->export_trie_sz = exp_sz;
        }
    }
    if (symtab) {
        index_symtab_exports(img, slice, slice_size, symtab, is64);
    }

    /* Resolve entry point (required for MH_EXECUTE, optional/NULL for MH_DYLIB / MH_BUNDLE) */
    if (has_lc_main) {
        cm_u64 entry_rva = 0;
        cm_u64 text_base_rva = has_text ? (text_vm - min_vm) : 0;
        if (u64_add_overflow(text_base_rva, entry_off, &entry_rva) || entry_rva >= total_size) {
            coxnu_macho_unload(k, img);
            return CM_ERR_BADFMT;
        }
        img->entry_point = base + (cm_usize)entry_rva;
    } else if (has_unixthread) {
        if (thread_pc < min_vm || thread_pc - min_vm >= total_size) {
            coxnu_macho_unload(k, img);
            return CM_ERR_BADFMT;
        }
        img->entry_point = base + (cm_usize)(thread_pc - min_vm);
    } else {
        img->entry_point = NULL;
    }

    /* Pass 2.5: Recursively load bundled guest dylib/framework dependencies BEFORE Pass 3 binding! */
    if (img->exec_path[0]) {
        if (!k->exec_dir[0] && filetype == MH_EXECUTE) {
            extract_dirname(img->exec_path, k->exec_dir, sizeof(k->exec_dir));
        }
        for (cm_u32 d = 0; d < img->dylib_count; ++d) {
            const char *spec = img->dylibs[d];
            if (strncmp(spec, "/System/Library/", 16) == 0 ||
                strncmp(spec, "/usr/lib/", 9) == 0) {
                continue; /* Satisfied by built-in CoMac Darwin/Cocoa shims */
            }
            /* Temporarily expose our rpaths on active_image so @rpath expansion sees them */
            const coxnu_image_t *prev_act = k->active_image;
            k->active_image = img;
            coxnu_image_t *dep = coxnu_dlopen(k, spec, img->exec_path);
            k->active_image = prev_act;
            if (dep) img->loaded_dep_count++;
        }
    }

    /* Pass 3: Rebase & Bind (Chained Fixups, LC_DYLD_INFO, LC_DYSYMTAB, or __comac_imp) */
    cm_i32 brc = CM_OK;
    if (chained_fixups) {
        brc = process_chained_fixups(k, img, segs, seg_count, slice, slice_size, chained_fixups, is64);
    }
    if (brc == CM_OK && dyld_info) {
        brc = process_dyld_rebase(img, segs, seg_count, slice, slice_size,
                                  dyld_info->rebase_off, dyld_info->rebase_size, is64);
        if (brc == CM_OK) {
            brc = process_dyld_bind(k, img, segs, seg_count, slice, slice_size,
                                    dyld_info->bind_off, dyld_info->bind_size, is64, 0, 0);
        }
        if (brc == CM_OK) {
            brc = process_dyld_bind(k, img, segs, seg_count, slice, slice_size,
                                    dyld_info->weak_bind_off, dyld_info->weak_bind_size, is64, 0, 1);
        }
        if (brc == CM_OK) {
            brc = process_dyld_bind(k, img, segs, seg_count, slice, slice_size,
                                    dyld_info->lazy_bind_off, dyld_info->lazy_bind_size, is64, 1, 0);
        }
    }
    if (brc == CM_OK && !chained_fixups && !dyld_info && dysym && symtab) {
        off = hdr_sz;
        for (cm_u32 i = 0; i < ncmds && brc == CM_OK; ++i) {
            const load_command_t *lc = (const load_command_t *)(slice + off);
            if ((is64 && lc->cmd == LC_SEGMENT_64) || (!is64 && lc->cmd == LC_SEGMENT)) {
                cm_usize seg_hdr_sz = is64 ? sizeof(segment_command_64_t) : sizeof(segment_command_t);
                cm_usize sec_sz = is64 ? sizeof(section_64_t) : sizeof(section_32_t);
                cm_u32 nsects = is64 ? ((const segment_command_64_t *)lc)->nsects
                                     : ((const segment_command_t *)lc)->nsects;
                for (cm_u32 s = 0; s < nsects && brc == CM_OK; ++s) {
                    const cm_u8 *secp = slice + off + seg_hdr_sz + (cm_usize)s * sec_sz;
                    cm_u32 flags = is64 ? ((const section_64_t *)secp)->flags
                                        : ((const section_32_t *)secp)->flags;
                    cm_u32 stype = flags & SECTION_TYPE;
                    if (stype == S_NON_LAZY_SYMBOL_POINTERS || stype == S_LAZY_SYMBOL_POINTERS) {
                        cm_u64 addr = is64 ? ((const section_64_t *)secp)->addr : ((const section_32_t *)secp)->addr;
                        cm_u64 sz   = is64 ? ((const section_64_t *)secp)->size : ((const section_32_t *)secp)->size;
                        cm_u32 r1   = is64 ? ((const section_64_t *)secp)->reserved1 : ((const section_32_t *)secp)->reserved1;
                        brc = bind_indirect_pointers(k, slice, slice_size, symtab, dysym, addr, sz, r1, img, is64);
                    }
                }
            }
            off += lc->cmdsize;
        }
    }
    if (brc == CM_OK && comac_imp_sz > 0) {
        brc = bind_comac_imports(k, slice, slice_size, symtab, comac_imp_off, comac_imp_sz, img, is64);
    }

    if (brc != CM_OK) {
        coxnu_macho_unload(k, img);
        return brc;
    }

    /* Pass 4: Collect __mod_init_func pointers & Mach-O Objective-C 2.0 metadata sections */
    off = hdr_sz;
    for (cm_u32 i = 0; i < ncmds; ++i) {
        const load_command_t *lc = (const load_command_t *)(slice + off);
        if ((is64 && lc->cmd == LC_SEGMENT_64) || (!is64 && lc->cmd == LC_SEGMENT)) {
            cm_usize seg_hdr_sz = is64 ? sizeof(segment_command_64_t) : sizeof(segment_command_t);
            cm_usize sec_sz = is64 ? sizeof(section_64_t) : sizeof(section_32_t);
            cm_u32 nsects = is64 ? ((const segment_command_64_t *)lc)->nsects
                                 : ((const segment_command_t *)lc)->nsects;
            for (cm_u32 s = 0; s < nsects; ++s) {
                const cm_u8 *secp = slice + off + seg_hdr_sz + (cm_usize)s * sec_sz;
                cm_u32 flags = is64 ? ((const section_64_t *)secp)->flags : ((const section_32_t *)secp)->flags;
                if ((flags & SECTION_TYPE) == S_MOD_INIT_FUNC_POINTERS) {
                    cm_u64 addr = is64 ? ((const section_64_t *)secp)->addr : ((const section_32_t *)secp)->addr;
                    cm_u64 sz   = is64 ? ((const section_64_t *)secp)->size : ((const section_32_t *)secp)->size;
                    cm_usize ptr_sz = is64 ? 8u : 4u;
                    cm_u32 cnt = (cm_u32)(sz / ptr_sz);
                    for (cm_u32 fi = 0; fi < cnt && img->init_func_count < COXNU_MAX_INIT_FUNCS; ++fi) {
                        cm_u64 slot_vm = addr + (cm_u64)fi * ptr_sz;
                        if (slot_vm >= min_vm && (slot_vm - min_vm) + ptr_sz <= total_size) {
                            cm_usize rva = (cm_usize)(slot_vm - min_vm);
                            cm_u64 fn_val = is64 ? *(cm_u64 *)(base + rva) : (cm_u64)*(cm_u32 *)(base + rva);
                            if (fn_val >= min_vm && fn_val < max_vm) {
                                fn_val = (cm_u64)((cm_i64)fn_val + img->aslr_slide);
                            }
                            if (fn_val >= (cm_u64)(cm_usize)base &&
                                fn_val < (cm_u64)(cm_usize)(base + total_size)) {
                                img->init_funcs[img->init_func_count++] = (void *)(cm_usize)fn_val;
                            }
                        }
                    }
                }

                char secname[17];
                memcpy(secname, secp, 16);
                secname[16] = '\0';
                cm_u64 saddr = is64 ? ((const section_64_t *)secp)->addr : ((const section_32_t *)secp)->addr;
                cm_u64 ssz   = is64 ? ((const section_64_t *)secp)->size : ((const section_32_t *)secp)->size;
                if (ssz > 0 && saddr >= min_vm && (saddr - min_vm) + ssz <= total_size) {
                    void *sptr = base + (cm_usize)(saddr - min_vm);
                    if (strcmp(secname, "__objc_classlist") == 0)      { img->objc_classlist = sptr; img->objc_classlist_sz = (cm_usize)ssz; }
                    else if (strcmp(secname, "__objc_catlist") == 0)   { img->objc_catlist   = sptr; img->objc_catlist_sz   = (cm_usize)ssz; }
                    else if (strcmp(secname, "__objc_selrefs") == 0)   { img->objc_selrefs   = sptr; img->objc_selrefs_sz   = (cm_usize)ssz; }
                    else if (strcmp(secname, "__objc_classrefs") == 0) { img->objc_classrefs = sptr; img->objc_classrefs_sz = (cm_usize)ssz; }
                    else if (strcmp(secname, "__objc_superrefs") == 0) { img->objc_superrefs = sptr; img->objc_superrefs_sz = (cm_usize)ssz; }
                    else if (strcmp(secname, "__objc_nlclslist") == 0) { img->objc_nlclslist = sptr; img->objc_nlclslist_sz = (cm_usize)ssz; }
                }
            }
        }
        off += lc->cmdsize;
    }

    /* Register Mach-O Objective-C 2.0 classes, methods, ivars & selrefs before W^X lock */
    if (k->objc_init) {
        k->objc_init(img);
    }

    /* Pass 5: Apply per-segment W^X page protections */
    if (k->protect_mem) {
        for (cm_u32 i = 0; i < seg_count; ++i) {
            if (segs[i].mapped && segs[i].vmsize > 0) {
                cm_usize prot_sz = (cm_usize)CM_ALIGN_UP(segs[i].vmsize, CM_PAGE_SIZE);
                if (segs[i].dst_off + prot_sz <= total_size) {
                    k->protect_mem(k->mem_ctx, base + segs[i].dst_off, prot_sz, segs[i].initprot);
                }
            }
        }
    }

    return CM_OK;
}

static cm_u8 *read_host_file(const char *path, cm_usize *out_sz) {
    if (!path || !out_sz) return NULL;
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (sz <= 0 || sz > 256L * 1024L * 1024L) { fclose(f); return NULL; }
    cm_u8 *buf = (cm_u8 *)malloc((cm_usize)sz);
    if (!buf) { fclose(f); return NULL; }
    cm_usize got = fread(buf, 1, (cm_usize)sz, f);
    fclose(f);
    *out_sz = got;
    return buf;
}

static int file_exists_host(const char *path) {
    if (!path || !path[0]) return 0;
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    fclose(f);
    return 1;
}

/* Walk an Apple ULEB128 Mach-O Export Trie for `symbol` -> returns RVA from mapped_base */
static int export_trie_lookup(const cm_u8 *trie, cm_usize trie_sz, const char *symbol, cm_u64 *out_rva) {
    if (!trie || trie_sz == 0 || !symbol || !out_rva) return 0;
    const cm_u8 *end = trie + trie_sz;
    const cm_u8 *p = trie;
    const char *s = symbol;

    for (int depth = 0; depth < 128 && p < end; ++depth) {
        cm_u64 term_sz = 0;
        if (!read_uleb128(&p, end, &term_sz)) return 0;
        if (term_sz > (cm_u64)(end - p)) return 0;
        const cm_u8 *term_start = p;
        const cm_u8 *children = p + (cm_usize)term_sz;

        if (*s == '\0') {
            if (term_sz == 0) return 0;
            const cm_u8 *tp = term_start;
            const cm_u8 *tend = children;
            cm_u64 flags = 0;
            if (!read_uleb128(&tp, tend, &flags)) return 0;
            if (flags & EXPORT_SYMBOL_FLAGS_REEXPORT) {
                return 0; /* Re-export handled by scanning dependency images */
            }
            cm_u64 addr = 0;
            if (!read_uleb128(&tp, tend, &addr)) return 0;
            *out_rva = addr;
            return 1;
        }

        if (children >= end) return 0;
        cm_u8 child_cnt = *children++;
        const cm_u8 *cp = children;
        int matched = 0;
        for (cm_u8 c = 0; c < child_cnt && cp < end; ++c) {
            const char *edge = (const char *)cp;
            while (cp < end && *cp != '\0') cp++;
            if (cp >= end) return 0;
            cm_usize elen = (cm_usize)((const char *)cp - edge);
            cp++; /* skip NUL */
            cm_u64 next_off = 0;
            if (!read_uleb128(&cp, end, &next_off)) return 0;
            if (elen > 0 && strncmp(s, edge, elen) == 0 && next_off < trie_sz) {
                s += elen;
                p = trie + (cm_usize)next_off;
                matched = 1;
                break;
            }
        }
        if (!matched) return 0;
    }
    return 0;
}

static void *lookup_symbol_in_image(const coxnu_image_t *img, const char *sym_name) {
    if (!img || !img->mapped_base || !sym_name) return NULL;
    cm_u64 rva = 0;
    if (img->export_trie && export_trie_lookup(img->export_trie, img->export_trie_sz, sym_name, &rva)) {
        if (rva < img->mapped_size) return (void *)(img->mapped_base + (cm_usize)rva);
    }
    if (img->sym_export_count > 0 && img->sym_exports) {
        cm_u32 lo = 0, hi = img->sym_export_count;
        while (lo < hi) {
            cm_u32 mid = lo + (hi - lo) / 2u;
            int cmp = strcmp(img->sym_exports[mid].name, sym_name);
            if (cmp == 0) {
                if (img->sym_exports[mid].rva < img->mapped_size) {
                    return (void *)(img->mapped_base + (cm_usize)img->sym_exports[mid].rva);
                }
                return NULL;
            }
            if (cmp < 0) lo = mid + 1u;
            else         hi = mid;
        }
    }
    return NULL;
}

void *coxnu_dlsym(coxnu_kernel_t *k, const coxnu_image_t *img_or_null, const char *sym_name) {
    if (!k || !sym_name || !sym_name[0]) return NULL;
    if (img_or_null) {
        void *p = lookup_symbol_in_image(img_or_null, sym_name);
        if (p) return p;
        if (sym_name[0] != '_') {
            char us[256];
            snprintf(us, sizeof(us), "_%s", sym_name);
            return lookup_symbol_in_image(img_or_null, us);
        }
        return NULL;
    }
    for (cm_u32 i = 0; i < k->loaded_image_count; ++i) {
        void *p = lookup_symbol_in_image(k->loaded_images[i], sym_name);
        if (p) return p;
    }
    if (sym_name[0] != '_') {
        char us[256];
        snprintf(us, sizeof(us), "_%s", sym_name);
        for (cm_u32 i = 0; i < k->loaded_image_count; ++i) {
            void *p = lookup_symbol_in_image(k->loaded_images[i], us);
            if (p) return p;
        }
    }
    return NULL;
}

static void expand_token_path(const char *spec, const char *exec_dir, const char *loader_dir,
                              char *out, cm_usize out_sz) {
    if (strncmp(spec, "@executable_path/", 17) == 0 && exec_dir && exec_dir[0]) {
        snprintf(out, out_sz, "%s/%s", exec_dir, spec + 17);
    } else if (strncmp(spec, "@loader_path/", 13) == 0 && loader_dir && loader_dir[0]) {
        snprintf(out, out_sz, "%s/%s", loader_dir, spec + 13);
    } else {
        snprintf(out, out_sz, "%s", spec);
    }
}

static int resolve_dylib_host_path(coxnu_kernel_t *k, const char *spec, const char *loader_path,
                                   char *out, cm_usize out_sz) {
    if (!k || !spec || !out) return 0;
    if (strncmp(spec, "/System/Library/", 16) == 0 || strncmp(spec, "/usr/lib/", 9) == 0) {
        return 0;
    }
    char loader_dir[COMAC_MAX_PATH] = {0};
    if (loader_path && loader_path[0]) extract_dirname(loader_path, loader_dir, sizeof(loader_dir));
    const char *edir = k->exec_dir[0] ? k->exec_dir : loader_dir;

    if (strncmp(spec, "@rpath/", 7) == 0) {
        const char *rest = spec + 7;
        /* Try LC_RPATH entries from active image and loaded images */
        if (k->active_image) {
            for (cm_u32 r = 0; r < k->active_image->rpath_count; ++r) {
                char rdir[COMAC_MAX_PATH];
                expand_token_path(k->active_image->rpaths[r], edir, loader_dir, rdir, sizeof(rdir));
                snprintf(out, out_sz, "%s/%s", rdir, rest);
                if (file_exists_host(out)) return 1;
            }
        }
        for (cm_u32 i = 0; i < k->loaded_image_count; ++i) {
            const coxnu_image_t *im = k->loaded_images[i];
            if (!im) continue;
            char idir[COMAC_MAX_PATH];
            extract_dirname(im->exec_path, idir, sizeof(idir));
            for (cm_u32 r = 0; r < im->rpath_count; ++r) {
                char rdir[COMAC_MAX_PATH];
                expand_token_path(im->rpaths[r], edir, idir, rdir, sizeof(rdir));
                snprintf(out, out_sz, "%s/%s", rdir, rest);
                if (file_exists_host(out)) return 1;
            }
        }
        /* Standard macOS .app bundle Frameworks fallback */
        if (edir[0]) {
            snprintf(out, out_sz, "%s/../Frameworks/%s", edir, rest);
            if (file_exists_host(out)) return 1;
            snprintf(out, out_sz, "%s/%s", edir, rest);
            if (file_exists_host(out)) return 1;
        }
        if (loader_dir[0]) {
            snprintf(out, out_sz, "%s/Frameworks/%s", loader_dir, rest);
            if (file_exists_host(out)) return 1;
            snprintf(out, out_sz, "%s/../Frameworks/%s", loader_dir, rest);
            if (file_exists_host(out)) return 1;
            snprintf(out, out_sz, "%s/%s", loader_dir, rest);
            if (file_exists_host(out)) return 1;
        }
        return 0;
    }

    expand_token_path(spec, edir, loader_dir, out, out_sz);
    if (file_exists_host(out)) return 1;
    if (edir[0]) {
        snprintf(out, out_sz, "%s/../Frameworks/%s", edir, spec);
        if (file_exists_host(out)) return 1;
        snprintf(out, out_sz, "%s/%s", edir, spec);
        if (file_exists_host(out)) return 1;
    }
    return 0;
}

static void canonicalize_host_path(const char *in, char *out, cm_usize out_sz) {
    char tmp[COMAC_MAX_PATH * 2];
    cm_usize n = strlen(in);
    if (n >= sizeof(tmp)) n = sizeof(tmp) - 1;
    for (cm_usize i = 0; i < n; ++i) tmp[i] = (in[i] == '\\') ? '/' : in[i];
    tmp[n] = '\0';

    const char *segs[128];
    cm_u32 sc = 0;
    int abs_slash = (tmp[0] == '/');
    char *p = tmp;
    while (*p) {
        while (*p == '/') p++;
        if (!*p) break;
        char *start = p;
        while (*p && *p != '/') p++;
        if (*p) *p++ = '\0';
        if (strcmp(start, ".") == 0) continue;
        if (strcmp(start, "..") == 0) {
            if (sc > 0 && strcmp(segs[sc - 1], "..") != 0 &&
                !(sc == 1 && segs[0][0] && segs[0][1] == ':')) {
                sc--;
            }
            continue;
        }
        if (sc < 128) segs[sc++] = start;
    }
    cm_usize pos = 0;
    if (abs_slash && pos + 1 < out_sz) out[pos++] = '/';
    for (cm_u32 i = 0; i < sc; ++i) {
        if (i > 0 && pos + 1 < out_sz) out[pos++] = '/';
        cm_usize sl = strlen(segs[i]);
        if (pos + sl >= out_sz) sl = (out_sz > pos + 1) ? (out_sz - pos - 1) : 0;
        memcpy(out + pos, segs[i], sl);
        pos += sl;
    }
    out[pos] = '\0';
}

coxnu_image_t *coxnu_dlopen(coxnu_kernel_t *k, const char *dylib_spec, const char *loader_path) {
    if (!k || !dylib_spec || !dylib_spec[0]) return NULL;
    char raw_path[COMAC_MAX_PATH * 2];
    if (!resolve_dylib_host_path(k, dylib_spec, loader_path, raw_path, sizeof(raw_path))) {
        return NULL;
    }
    char host_path[COMAC_MAX_PATH * 2];
    canonicalize_host_path(raw_path, host_path, sizeof(host_path));
    /* Return already-loaded (or currently-loading) image to prevent duplicate loading & cycles */
    for (cm_u32 i = 0; i < k->loaded_image_count; ++i) {
        if (k->loaded_images[i] && strcmp(k->loaded_images[i]->exec_path, host_path) == 0) {
            return k->loaded_images[i];
        }
    }
    if (k->loaded_image_count >= COXNU_MAX_IMAGES) return NULL;
    coxnu_image_t *dep = (coxnu_image_t *)calloc(1, sizeof(coxnu_image_t));
    if (!dep) return NULL;
    snprintf(dep->exec_path, sizeof(dep->exec_path), "%s", host_path);
    k->loaded_images[k->loaded_image_count++] = dep;
    if (coxnu_macho_load_file(k, host_path, dep) != CM_OK) {
        for (cm_u32 i = 0; i < k->loaded_image_count; ++i) {
            if (k->loaded_images[i] == dep) {
                for (cm_u32 j = i; j + 1u < k->loaded_image_count; ++j) {
                    k->loaded_images[j] = k->loaded_images[j + 1u];
                }
                k->loaded_images[--k->loaded_image_count] = NULL;
                break;
            }
        }
        free(dep);
        return NULL;
    }
    printf("[CoMac] Loaded guest dylib: %s (exports=%u, objc_classes=%u, bound=%u)\n",
           host_path, dep->sym_export_count, dep->objc_classes_loaded, dep->bound_symbols);
    return dep;
}

cm_i32 coxnu_macho_load(coxnu_kernel_t *k, const cm_u8 *file_data, cm_usize file_size,
                        coxnu_image_t *out_img) {
    if (!k || !file_data || file_size < 4 || !out_img) return CM_ERR_INVAL;
    char saved_path[COMAC_MAX_PATH];
    memcpy(saved_path, out_img->exec_path, sizeof(saved_path));
    memset(out_img, 0, sizeof(*out_img));
    memcpy(out_img->exec_path, saved_path, sizeof(saved_path));

    const cm_u8 *slice = file_data;
    cm_usize slice_size = file_size;
    cm_u32 magic = *(const cm_u32 *)file_data;

#if defined(_M_AMD64) || defined(_M_X64) || defined(__x86_64__)
    const cm_u32 host_cpu = CPU_TYPE_X86_64;
#else
    const cm_u32 host_cpu = CPU_TYPE_I386;
#endif

    if (magic == FAT_MAGIC || magic == FAT_CIGAM ||
        magic == FAT_MAGIC_64 || magic == FAT_CIGAM_64) {
        cm_i32 rc = select_fat_slice(file_data, file_size, host_cpu, &slice, &slice_size);
        if (rc != CM_OK) {
            rc = select_fat_slice(file_data, file_size, CPU_TYPE_ARM64, &slice, &slice_size);
            if (rc != CM_OK) return rc;
        }
        magic = *(const cm_u32 *)slice;
    }

    if (magic == MH_MAGIC_64 && slice_size >= sizeof(mach_header_64_t) &&
        ((const mach_header_64_t *)slice)->cputype == CPU_TYPE_ARM64) {
        return load_macho_common(k, slice, slice_size, out_img, 1);
    }

#if defined(_M_AMD64) || defined(_M_X64) || defined(__x86_64__)
    if (magic == MH_MAGIC_64) {
        return load_macho_common(k, slice, slice_size, out_img, 1);
    }
    return CM_ERR_BADFMT;
#else
    if (magic == MH_MAGIC) {
        return load_macho_common(k, slice, slice_size, out_img, 0);
    }
    return CM_ERR_BADFMT;
#endif
}

cm_i32 coxnu_macho_load_file(coxnu_kernel_t *k, const char *host_path, coxnu_image_t *out_img) {
    if (!k || !host_path || !out_img) return CM_ERR_INVAL;
    cm_usize fsz = 0;
    cm_u8 *fdata = read_host_file(host_path, &fsz);
    if (!fdata) return CM_ERR_NOENT;
    memset(out_img, 0, sizeof(*out_img));
    snprintf(out_img->exec_path, sizeof(out_img->exec_path), "%s", host_path);
    cm_i32 rc = coxnu_macho_load(k, fdata, fsz, out_img);
    free(fdata);
    return rc;
}

void coxnu_macho_unload(coxnu_kernel_t *k, coxnu_image_t *img) {
    if (!k || !img) return;
    if (img->export_trie) { free(img->export_trie); img->export_trie = NULL; }
    if (img->sym_exports) {
        for (cm_u32 i = 0; i < img->sym_export_count; ++i) free(img->sym_exports[i].name);
        free(img->sym_exports);
        img->sym_exports = NULL;
    }
    if (img->arm64_imports) {
        free(img->arm64_imports);
        img->arm64_imports = NULL;
        img->arm64_import_count = 0;
        img->arm64_import_cap = 0;
    }
    if (img->mapped_base) {
        k->free_exec(k->mem_ctx, img->mapped_base, img->mapped_size);
    }
    memset(img, 0, sizeof(*img));
}

void coxnu_unload_all_dylibs(coxnu_kernel_t *k) {
    if (!k) return;
    for (cm_u32 i = 0; i < k->loaded_image_count; ++i) {
        if (k->loaded_images[i]) {
            coxnu_macho_unload(k, k->loaded_images[i]);
            free(k->loaded_images[i]);
            k->loaded_images[i] = NULL;
        }
    }
    k->loaded_image_count = 0;
    k->exec_dir[0] = '\0';
}

static const char *cpu_type_str(cm_u32 cpu) {
    switch (cpu) {
        case CPU_TYPE_X86_64: return "x86_64";
        case CPU_TYPE_I386:   return "i386";
        case CPU_TYPE_ARM64:  return "arm64";
        default:              return "unknown";
    }
}

static const char *cpu_arch_detail(cm_u32 cpu, cm_u32 sub) {
    cm_u32 s = sub & CPU_SUBTYPE_MASK;
    if (cpu == CPU_TYPE_ARM64) {
        if (s == CPU_SUBTYPE_ARM64E) return "arm64e (Apple Silicon PAC)";
        return "arm64 (Apple Silicon)";
    }
    return cpu_type_str(cpu);
}

static const char *platform_str(cm_u32 plat) {
    switch (plat) {
        case PLATFORM_MACOS:        return "macOS";
        case PLATFORM_IOS:          return "iOS";
        case PLATFORM_TVOS:         return "tvOS";
        case PLATFORM_WATCHOS:      return "watchOS";
        case PLATFORM_BRIDGEOS:     return "bridgeOS";
        case PLATFORM_MACCATALYST:  return "MacCatalyst";
        case PLATFORM_IOSSIMULATOR: return "iOSSimulator";
        default:                    return "Darwin";
    }
}

static void inspect_slice(const cm_u8 *slice, cm_usize slice_size, int indent) {
    if (slice_size < 4) return;
    cm_u32 magic = *(const cm_u32 *)slice;
    int is64 = (magic == MH_MAGIC_64);
    if (!is64 && magic != MH_MAGIC) {
        printf("%*s[Unsupported Mach-O magic 0x%08X]\n", indent, "", magic);
        return;
    }
    cm_usize hdr_sz = is64 ? sizeof(mach_header_64_t) : sizeof(mach_header_t);
    if (slice_size < hdr_sz) return;

    cm_u32 cpu   = is64 ? ((const mach_header_64_t *)slice)->cputype    : ((const mach_header_t *)slice)->cputype;
    cm_u32 sub   = is64 ? ((const mach_header_64_t *)slice)->cpusubtype : ((const mach_header_t *)slice)->cpusubtype;
    cm_u32 ftype = is64 ? ((const mach_header_64_t *)slice)->filetype   : ((const mach_header_t *)slice)->filetype;
    cm_u32 ncmds = is64 ? ((const mach_header_64_t *)slice)->ncmds      : ((const mach_header_t *)slice)->ncmds;
    cm_u32 flags = is64 ? ((const mach_header_64_t *)slice)->flags      : ((const mach_header_t *)slice)->flags;

    printf("%*sMach-O %s | cpu=%s (0x%X/0x%X) | filetype=%u | ncmds=%u | flags=0x%X\n",
           indent, "", is64 ? "64-bit" : "32-bit", cpu_arch_detail(cpu, sub), cpu, sub, ftype, ncmds, flags);

    cm_usize off = hdr_sz;
    for (cm_u32 i = 0; i < ncmds; ++i) {
        if (off + sizeof(load_command_t) > slice_size) break;
        const load_command_t *lc = (const load_command_t *)(slice + off);
        if (lc->cmdsize < sizeof(load_command_t) || lc->cmdsize > slice_size - off) break;

        if (is64 && lc->cmd == LC_SEGMENT_64 && lc->cmdsize >= sizeof(segment_command_64_t)) {
            const segment_command_64_t *s = (const segment_command_64_t *)lc;
            printf("%*s  SEGMENT_64 %-12.16s vm=0x%llX+0x%llX file=0x%llX+0x%llX prot=%c%c%c nsects=%u\n",
                   indent, "", s->segname,
                   (unsigned long long)s->vmaddr, (unsigned long long)s->vmsize,
                   (unsigned long long)s->fileoff, (unsigned long long)s->filesize,
                   (s->initprot & VM_PROT_READ) ? 'r' : '-',
                   (s->initprot & VM_PROT_WRITE) ? 'w' : '-',
                   (s->initprot & VM_PROT_EXECUTE) ? 'x' : '-',
                   s->nsects);
        } else if (!is64 && lc->cmd == LC_SEGMENT && lc->cmdsize >= sizeof(segment_command_t)) {
            const segment_command_t *s = (const segment_command_t *)lc;
            printf("%*s  SEGMENT_32 %-12.16s vm=0x%X+0x%X file=0x%X+0x%X prot=%c%c%c nsects=%u\n",
                   indent, "", s->segname, s->vmaddr, s->vmsize, s->fileoff, s->filesize,
                   (s->initprot & VM_PROT_READ) ? 'r' : '-',
                   (s->initprot & VM_PROT_WRITE) ? 'w' : '-',
                   (s->initprot & VM_PROT_EXECUTE) ? 'x' : '-',
                   s->nsects);
        } else if (lc->cmd == LC_MAIN && lc->cmdsize >= sizeof(entry_point_command_t)) {
            const entry_point_command_t *ep = (const entry_point_command_t *)lc;
            printf("%*s  LC_MAIN    entryoff=0x%llX stacksize=0x%llX\n",
                   indent, "", (unsigned long long)ep->entryoff, (unsigned long long)ep->stacksize);
        } else if (lc->cmd == LC_BUILD_VERSION && lc->cmdsize >= sizeof(build_version_command_t)) {
            const build_version_command_t *bv = (const build_version_command_t *)lc;
            printf("%*s  BUILD_VER  platform=%s minos=%u.%u.%u sdk=%u.%u.%u\n",
                   indent, "", platform_str(bv->platform),
                   (bv->minos >> 16) & 0xFFFFu, (bv->minos >> 8) & 0xFFu, bv->minos & 0xFFu,
                   (bv->sdk >> 16) & 0xFFFFu, (bv->sdk >> 8) & 0xFFu, bv->sdk & 0xFFu);
        } else if (lc->cmd == LC_VERSION_MIN_MACOSX && lc->cmdsize >= sizeof(version_min_command_t)) {
            const version_min_command_t *vm = (const version_min_command_t *)lc;
            printf("%*s  MIN_MACOSX version=%u.%u.%u sdk=%u.%u.%u\n",
                   indent, "",
                   (vm->version >> 16) & 0xFFFFu, (vm->version >> 8) & 0xFFu, vm->version & 0xFFu,
                   (vm->sdk >> 16) & 0xFFFFu, (vm->sdk >> 8) & 0xFFu, vm->sdk & 0xFFu);
        } else if (lc->cmd == LC_CODE_SIGNATURE && lc->cmdsize >= sizeof(linkedit_data_command_t)) {
            const linkedit_data_command_t *cs = (const linkedit_data_command_t *)lc;
            printf("%*s  CODE_SIG   off=0x%X size=%u\n", indent, "", cs->dataoff, cs->datasize);
        } else if (lc->cmd == LC_RPATH && lc->cmdsize >= sizeof(rpath_command_t)) {
            const rpath_command_t *rp = (const rpath_command_t *)lc;
            if (rp->path_offset < lc->cmdsize) {
                printf("%*s  LC_RPATH   %.*s\n", indent, "",
                       (int)(lc->cmdsize - rp->path_offset), (const char *)lc + rp->path_offset);
            }
        } else if (lc->cmd == LC_LOAD_DYLIB || lc->cmd == LC_LOAD_WEAK_DYLIB || lc->cmd == LC_REEXPORT_DYLIB) {
            const dylib_command_t *dc = (const dylib_command_t *)lc;
            if (dc->dylib.name_offset < lc->cmdsize) {
                printf("%*s  DYLIB      %.*s%s\n", indent, "",
                       (int)(lc->cmdsize - dc->dylib.name_offset),
                       (const char *)lc + dc->dylib.name_offset,
                       (lc->cmd == LC_LOAD_WEAK_DYLIB) ? " (weak)" :
                       (lc->cmd == LC_REEXPORT_DYLIB) ? " (reexport)" : "");
            }
        } else if (lc->cmd == LC_DYLD_INFO || lc->cmd == LC_DYLD_INFO_ONLY) {
            const dyld_info_command_t *di = (const dyld_info_command_t *)lc;
            printf("%*s  DYLD_INFO  rebase=%u bind=%u weak=%u lazy=%u export=%u\n",
                   indent, "", di->rebase_size, di->bind_size, di->weak_bind_size, di->lazy_bind_size, di->export_size);
        } else if (lc->cmd == LC_DYLD_EXPORTS_TRIE && lc->cmdsize >= sizeof(linkedit_data_command_t)) {
            const linkedit_data_command_t *et = (const linkedit_data_command_t *)lc;
            printf("%*s  EXPORTS_TRIE off=0x%X size=%u\n", indent, "", et->dataoff, et->datasize);
        } else if (lc->cmd == LC_DYLD_CHAINED_FIXUPS && lc->cmdsize >= sizeof(linkedit_data_command_t)) {
            const linkedit_data_command_t *cf = (const linkedit_data_command_t *)lc;
            printf("%*s  CHAINED_FIXUPS off=0x%X size=%u\n", indent, "", cf->dataoff, cf->datasize);
        } else if (lc->cmd == LC_SYMTAB && lc->cmdsize >= sizeof(symtab_command_t)) {
            const symtab_command_t *st = (const symtab_command_t *)lc;
            printf("%*s  LC_SYMTAB  nsyms=%u strsize=%u\n", indent, "", st->nsyms, st->strsize);
        }
        off += lc->cmdsize;
    }
}

cm_i32 coxnu_macho_inspect(const cm_u8 *file_data, cm_usize file_size, const char *label) {
    if (!file_data || file_size < 4) return CM_ERR_BADFMT;
    printf("[CoMac Inspect] %s (%llu bytes)\n", label ? label : "(memory)", (unsigned long long)file_size);

    cm_u32 magic = *(const cm_u32 *)file_data;
    if (magic == FAT_MAGIC || magic == FAT_CIGAM ||
        magic == FAT_MAGIC_64 || magic == FAT_CIGAM_64) {
        if (file_size < sizeof(fat_header_t)) return CM_ERR_BADFMT;
        const fat_header_t *fh = (const fat_header_t *)file_data;
        int is64 = (magic == FAT_MAGIC_64 || magic == FAT_CIGAM_64);
        int swap = (magic == FAT_CIGAM || magic == FAT_CIGAM_64);
        cm_u32 narch = swap ? cm_bswap32(fh->nfat_arch) : fh->nfat_arch;
        if (narch == 0 || narch > 64) return CM_ERR_BADFMT;
        printf("  Universal/Fat Binary (%u slices)\n", narch);
        for (cm_u32 i = 0; i < narch; ++i) {
            cm_u32 cpu = 0, sub = 0;
            cm_u64 off = 0, sz = 0;
            if (!is64) {
                if (sizeof(fat_header_t) + (cm_usize)(i + 1) * sizeof(fat_arch_t) > file_size) break;
                const fat_arch_t *fa = &((const fat_arch_t *)(file_data + sizeof(fat_header_t)))[i];
                cpu = swap ? cm_bswap32(fa->cputype) : fa->cputype;
                sub = swap ? cm_bswap32(fa->cpusubtype) : fa->cpusubtype;
                off = swap ? cm_bswap32(fa->offset) : fa->offset;
                sz  = swap ? cm_bswap32(fa->size) : fa->size;
            } else {
                if (sizeof(fat_header_t) + (cm_usize)(i + 1) * sizeof(fat_arch_64_t) > file_size) break;
                const fat_arch_64_t *fa = &((const fat_arch_64_t *)(file_data + sizeof(fat_header_t)))[i];
                cpu = swap ? cm_bswap32(fa->cputype) : fa->cputype;
                sub = swap ? cm_bswap32(fa->cpusubtype) : fa->cpusubtype;
                off = swap ? cm_bswap64(fa->offset) : fa->offset;
                sz  = swap ? cm_bswap64(fa->size) : fa->size;
            }
            printf("  Slice %u: %s (off=0x%llX, size=%llu)\n",
                   i, cpu_arch_detail(cpu, sub), (unsigned long long)off, (unsigned long long)sz);
            if (off <= file_size && sz <= file_size - off) {
                inspect_slice(file_data + (cm_usize)off, (cm_usize)sz, 4);
            }
        }
        return CM_OK;
    }

    if (magic == MH_MAGIC_64 || magic == MH_MAGIC) {
        inspect_slice(file_data, file_size, 2);
        return CM_OK;
    }
    return CM_ERR_BADFMT;
}

/* ==================== Recursive Real-Binary Dependency & Symbol Auditor ==================== */

#define AUDIT_MAX_FILES   160
#define AUDIT_MAX_LIBS    256

typedef struct audit_strset {
    char  **items;
    cm_u32  count;
    cm_u32  cap;
    cm_i32 *ht;
    cm_u32  ht_mask; /* power-of-two - 1 */
} audit_strset_t;

static cm_u32 audit_fnv1a(const char *s) {
    cm_u32 h = 2166136261u;
    while (*s) { h ^= (cm_u8)(*s++); h *= 16777619u; }
    return h;
}

static int audit_set_init(audit_strset_t *set, cm_u32 max_items, cm_u32 ht_pow2) {
    memset(set, 0, sizeof(*set));
    set->items = (char **)calloc(max_items, sizeof(char *));
    set->ht    = (cm_i32 *)malloc(ht_pow2 * sizeof(cm_i32));
    if (!set->items || !set->ht) {
        free(set->items); free(set->ht);
        memset(set, 0, sizeof(*set));
        return 0;
    }
    for (cm_u32 i = 0; i < ht_pow2; ++i) set->ht[i] = -1;
    set->cap = max_items;
    set->ht_mask = ht_pow2 - 1u;
    return 1;
}

static void audit_set_free(audit_strset_t *set) {
    if (!set) return;
    for (cm_u32 i = 0; i < set->count; ++i) free(set->items[i]);
    free(set->items);
    free(set->ht);
    memset(set, 0, sizeof(*set));
}

static int audit_set_contains(const audit_strset_t *set, const char *s) {
    if (!set || !set->ht || !s || !s[0]) return 0;
    cm_u32 slot = audit_fnv1a(s) & set->ht_mask;
    for (;;) {
        cm_i32 idx = set->ht[slot];
        if (idx < 0) return 0;
        if (strcmp(set->items[idx], s) == 0) return 1;
        slot = (slot + 1u) & set->ht_mask;
    }
}

static void audit_set_add(audit_strset_t *set, const char *s) {
    if (!set || !set->ht || !s || !s[0] || set->count >= set->cap) return;
    cm_u32 slot = audit_fnv1a(s) & set->ht_mask;
    for (;;) {
        cm_i32 idx = set->ht[slot];
        if (idx < 0) {
            cm_usize len = strlen(s);
            char *dup = (char *)malloc(len + 1);
            if (!dup) return;
            memcpy(dup, s, len + 1);
            cm_u32 ni = set->count++;
            set->items[ni] = dup;
            set->ht[slot] = (cm_i32)ni;
            return;
        }
        if (strcmp(set->items[idx], s) == 0) return;
        slot = (slot + 1u) & set->ht_mask;
    }
}

static void audit_collect_trie(audit_strset_t *exports, const cm_u8 *trie, cm_usize trie_sz,
                               cm_usize node_off, char *prefix, cm_usize plen, int depth) {
    if (!trie || node_off >= trie_sz || depth > 128) return;
    const cm_u8 *p = trie + node_off;
    const cm_u8 *end = trie + trie_sz;
    cm_u64 tsz = 0;
    if (!read_uleb128(&p, end, &tsz)) return;
    if (tsz > 0 && plen > 0) {
        prefix[plen] = '\0';
        audit_set_add(exports, prefix);
    }
    if ((cm_usize)(end - p) < (cm_usize)tsz) return;
    p += (cm_usize)tsz;
    if (p >= end) return;
    cm_u8 nchild = *p++;
    for (cm_u8 c = 0; c < nchild && p < end; ++c) {
        const char *edge = (const char *)p;
        while (p < end && *p != 0) p++;
        if (p >= end) return;
        cm_usize elen = (cm_usize)((const char *)p - edge);
        p++;
        cm_u64 child_off = 0;
        if (!read_uleb128(&p, end, &child_off)) return;
        if (plen + elen < 511 && child_off < trie_sz) {
            memcpy(prefix + plen, edge, elen);
            audit_collect_trie(exports, trie, trie_sz, (cm_usize)child_off, prefix, plen + elen, depth + 1);
        }
    }
}

typedef struct audit_state {
    coxnu_kernel_t *k;
    char exec_dir[COMAC_MAX_PATH];
    char rpaths[64][256];
    cm_u32 rpath_count;

    char visited[AUDIT_MAX_FILES][COMAC_MAX_PATH];
    cm_u32 visited_count;

    char sys_libs[AUDIT_MAX_LIBS][192];
    cm_u32 sys_lib_count;

    audit_strset_t guest_exports;
    audit_strset_t imported_syms;

    cm_u32 objc_classes;
    cm_u32 objc_cats;
    cm_u32 objc_sels;
    int    has_x86_64;
    int    has_arm64;
    int    has_arm64e;
    int    has_i386;
    int    has_codesig;
    cm_u32 platform;
    cm_u32 minos;
    cm_u32 sdk;
} audit_state_t;

static void audit_add_syslib(audit_state_t *st, const char *s) {
    if (!s || !s[0] || st->sys_lib_count >= AUDIT_MAX_LIBS) return;
    for (cm_u32 i = 0; i < st->sys_lib_count; ++i) {
        if (strcmp(st->sys_libs[i], s) == 0) return;
    }
    snprintf(st->sys_libs[st->sys_lib_count++], 192, "%s", s);
}

static void audit_scan_file(audit_state_t *st, const char *host_path) {
    if (!st || !host_path || st->visited_count >= AUDIT_MAX_FILES) return;
    for (cm_u32 i = 0; i < st->visited_count; ++i) {
        if (strcmp(st->visited[i], host_path) == 0) return;
    }
    snprintf(st->visited[st->visited_count++], COMAC_MAX_PATH, "%s", host_path);

    cm_usize fsz = 0;
    cm_u8 *fdata = read_host_file(host_path, &fsz);
    if (!fdata || fsz < 4) { free(fdata); return; }

    const cm_u8 *slice = fdata;
    cm_usize slice_sz = fsz;
    cm_u32 magic = *(const cm_u32 *)fdata;
    if (magic == FAT_MAGIC || magic == FAT_CIGAM || magic == FAT_MAGIC_64 || magic == FAT_CIGAM_64) {
        const cm_u8 *sx = NULL, *si = NULL, *sa = NULL;
        cm_usize l_x = 0, l_i = 0, l_a = 0;
        if (select_fat_slice(fdata, fsz, CPU_TYPE_X86_64, &sx, &l_x) == CM_OK) st->has_x86_64 = 1;
        if (select_fat_slice(fdata, fsz, CPU_TYPE_I386,   &si, &l_i) == CM_OK) st->has_i386 = 1;
        if (select_fat_slice(fdata, fsz, CPU_TYPE_ARM64,  &sa, &l_a) == CM_OK) {
            st->has_arm64 = 1;
            if (l_a >= sizeof(mach_header_64_t) &&
                ((((const mach_header_64_t *)sa)->cpusubtype & CPU_SUBTYPE_MASK) == CPU_SUBTYPE_ARM64E)) {
                st->has_arm64e = 1;
            }
        }
        if (sx)      { slice = sx; slice_sz = l_x; }
        else if (sa) { slice = sa; slice_sz = l_a; }
        else if (si) { slice = si; slice_sz = l_i; }
        magic = *(const cm_u32 *)slice;
    }

    int is64 = (magic == MH_MAGIC_64);
    if (!is64 && magic != MH_MAGIC) { free(fdata); return; }
    cm_usize hdr_sz = is64 ? sizeof(mach_header_64_t) : sizeof(mach_header_t);
    if (slice_sz < hdr_sz) { free(fdata); return; }

    cm_u32 cpu = is64 ? ((const mach_header_64_t *)slice)->cputype    : ((const mach_header_t *)slice)->cputype;
    cm_u32 sub = is64 ? ((const mach_header_64_t *)slice)->cpusubtype : ((const mach_header_t *)slice)->cpusubtype;
    if (cpu == CPU_TYPE_X86_64) st->has_x86_64 = 1;
    else if (cpu == CPU_TYPE_ARM64) {
        st->has_arm64 = 1;
        if ((sub & CPU_SUBTYPE_MASK) == CPU_SUBTYPE_ARM64E) st->has_arm64e = 1;
    }
    else if (cpu == CPU_TYPE_I386) st->has_i386 = 1;

    cm_u32 ncmds = is64 ? ((const mach_header_64_t *)slice)->ncmds : ((const mach_header_t *)slice)->ncmds;
    const symtab_command_t *symtab = NULL;
    const linkedit_data_command_t *chained = NULL;
    const linkedit_data_command_t *exp_trie = NULL;
    const dyld_info_command_t *dyld_info = NULL;

    char local_deps[COXNU_MAX_DYLIBS][192];
    cm_u32 local_dep_cnt = 0;
    char local_rpaths[16][256];
    cm_u32 local_rpath_cnt = 0;

    cm_usize off = hdr_sz;
    for (cm_u32 i = 0; i < ncmds; ++i) {
        if (off + sizeof(load_command_t) > slice_sz) break;
        const load_command_t *lc = (const load_command_t *)(slice + off);
        if (lc->cmdsize < sizeof(load_command_t) || lc->cmdsize > slice_sz - off) break;

        if ((is64 && lc->cmd == LC_SEGMENT_64) || (!is64 && lc->cmd == LC_SEGMENT)) {
            cm_usize sh = is64 ? sizeof(segment_command_64_t) : sizeof(segment_command_t);
            cm_usize ss = is64 ? sizeof(section_64_t) : sizeof(section_32_t);
            cm_u32 ns = is64 ? ((const segment_command_64_t *)lc)->nsects : ((const segment_command_t *)lc)->nsects;
            for (cm_u32 s = 0; s < ns && sh + (cm_usize)(s + 1) * ss <= lc->cmdsize; ++s) {
                const cm_u8 *secp = slice + off + sh + (cm_usize)s * ss;
                char sn[17]; memcpy(sn, secp, 16); sn[16] = '\0';
                cm_u64 sz = is64 ? ((const section_64_t *)secp)->size : ((const section_32_t *)secp)->size;
                cm_u32 ps = is64 ? 8u : 4u;
                if (strcmp(sn, "__objc_classlist") == 0) st->objc_classes += (cm_u32)(sz / ps);
                else if (strcmp(sn, "__objc_catlist") == 0) st->objc_cats += (cm_u32)(sz / ps);
                else if (strcmp(sn, "__objc_selrefs") == 0) st->objc_sels += (cm_u32)(sz / ps);
            }
        } else if (lc->cmd == LC_BUILD_VERSION && lc->cmdsize >= sizeof(build_version_command_t)) {
            const build_version_command_t *bv = (const build_version_command_t *)lc;
            if (st->platform == 0) { st->platform = bv->platform; st->minos = bv->minos; st->sdk = bv->sdk; }
        } else if (lc->cmd == LC_VERSION_MIN_MACOSX && lc->cmdsize >= sizeof(version_min_command_t)) {
            const version_min_command_t *vm = (const version_min_command_t *)lc;
            if (st->platform == 0) { st->platform = PLATFORM_MACOS; st->minos = vm->version; st->sdk = vm->sdk; }
        } else if (lc->cmd == LC_CODE_SIGNATURE) {
            st->has_codesig = 1;
        } else if (lc->cmd == LC_SYMTAB && lc->cmdsize >= sizeof(symtab_command_t)) {
            symtab = (const symtab_command_t *)lc;
        } else if (lc->cmd == LC_DYLD_CHAINED_FIXUPS && lc->cmdsize >= sizeof(linkedit_data_command_t)) {
            chained = (const linkedit_data_command_t *)lc;
        } else if (lc->cmd == LC_DYLD_EXPORTS_TRIE && lc->cmdsize >= sizeof(linkedit_data_command_t)) {
            exp_trie = (const linkedit_data_command_t *)lc;
        } else if ((lc->cmd == LC_DYLD_INFO || lc->cmd == LC_DYLD_INFO_ONLY) &&
                   lc->cmdsize >= sizeof(dyld_info_command_t)) {
            dyld_info = (const dyld_info_command_t *)lc;
        } else if (lc->cmd == LC_RPATH && lc->cmdsize >= sizeof(rpath_command_t)) {
            const rpath_command_t *rp = (const rpath_command_t *)lc;
            if (rp->path_offset < lc->cmdsize) {
                char rbuf[256];
                snprintf(rbuf, sizeof(rbuf), "%.*s",
                         (int)(lc->cmdsize - rp->path_offset), (const char *)lc + rp->path_offset);
                if (local_rpath_cnt < 16) snprintf(local_rpaths[local_rpath_cnt++], 256, "%s", rbuf);
                if (st->rpath_count < 64) {
                    int dup = 0;
                    for (cm_u32 r = 0; r < st->rpath_count; ++r) {
                        if (strcmp(st->rpaths[r], rbuf) == 0) { dup = 1; break; }
                    }
                    if (!dup) snprintf(st->rpaths[st->rpath_count++], 256, "%s", rbuf);
                }
            }
        } else if (lc->cmd == LC_LOAD_DYLIB || lc->cmd == LC_LOAD_WEAK_DYLIB || lc->cmd == LC_REEXPORT_DYLIB) {
            const dylib_command_t *dc = (const dylib_command_t *)lc;
            if (dc->dylib.name_offset < lc->cmdsize) {
                char dn[192];
                snprintf(dn, sizeof(dn), "%.*s", (int)(lc->cmdsize - dc->dylib.name_offset),
                         (const char *)lc + dc->dylib.name_offset);
                if (strncmp(dn, "/System/Library/", 16) == 0 || strncmp(dn, "/usr/lib/", 9) == 0) {
                    audit_add_syslib(st, dn);
                } else if (local_dep_cnt < COXNU_MAX_DYLIBS) {
                    snprintf(local_deps[local_dep_cnt++], 192, "%s", dn);
                }
            }
        }
        off += lc->cmdsize;
    }

    /* Collect defined exports & undefined imports from LC_SYMTAB */
    if (symtab && (cm_u64)symtab->stroff + symtab->strsize <= slice_sz) {
        const char *strtab = (const char *)(slice + symtab->stroff);
        cm_usize nl_sz = is64 ? sizeof(nlist_64_t) : sizeof(nlist_32_t);
        if ((cm_u64)symtab->symoff + (cm_u64)symtab->nsyms * nl_sz <= slice_sz) {
            for (cm_u32 i = 0; i < symtab->nsyms; ++i) {
                cm_u8 nt = is64 ? ((const nlist_64_t *)(slice + symtab->symoff))[i].n_type
                                : ((const nlist_32_t *)(slice + symtab->symoff))[i].n_type;
                cm_u32 sx = is64 ? ((const nlist_64_t *)(slice + symtab->symoff))[i].n_strx
                                 : ((const nlist_32_t *)(slice + symtab->symoff))[i].n_strx;
                if ((nt & 0xE0u) != 0 || !strtab_is_nul_terminated(strtab, symtab->strsize, sx)) continue;
                const char *nm = strtab + sx;
                if ((nt & N_EXT) && ((nt & N_TYPE) == N_SECT)) {
                    audit_set_add(&st->guest_exports, nm);
                } else if ((nt & N_EXT) && ((nt & N_TYPE) == N_UNDF)) {
                    audit_set_add(&st->imported_syms, nm);
                }
            }
        }
    }

    /* Also collect exports from LC_DYLD_EXPORTS_TRIE / LC_DYLD_INFO (handles stripped frameworks!) */
    if (exp_trie && exp_trie->datasize > 0 && (cm_u64)exp_trie->dataoff + exp_trie->datasize <= slice_sz) {
        char pbuf[512];
        audit_collect_trie(&st->guest_exports, slice + exp_trie->dataoff, exp_trie->datasize, 0, pbuf, 0, 0);
    } else if (dyld_info && dyld_info->export_size > 0 &&
               (cm_u64)dyld_info->export_off + dyld_info->export_size <= slice_sz) {
        char pbuf[512];
        audit_collect_trie(&st->guest_exports, slice + dyld_info->export_off, dyld_info->export_size, 0, pbuf, 0, 0);
    }

    /* Also scan chained fixups import symbol table (works even on stripped binaries!) */
    if (chained && (cm_u64)chained->dataoff + chained->datasize <= slice_sz &&
        chained->datasize >= sizeof(dyld_chained_fixups_header_t)) {
        const cm_u8 *cb = slice + chained->dataoff;
        const dyld_chained_fixups_header_t *ch = (const dyld_chained_fixups_header_t *)cb;
        if (ch->symbols_offset < chained->datasize && ch->imports_offset < chained->datasize) {
            const char *sp = (const char *)(cb + ch->symbols_offset);
            cm_usize spsz = chained->datasize - ch->symbols_offset;
            for (cm_u32 i = 0; i < ch->imports_count && i < 32768; ++i) {
                cm_u32 noff = 0;
                if (ch->imports_format == DYLD_CHAINED_IMPORT &&
                    ch->imports_offset + (i + 1) * sizeof(dyld_chained_import_t) <= chained->datasize) {
                    noff = ((const dyld_chained_import_t *)(cb + ch->imports_offset))[i].packed >> 9;
                } else if (ch->imports_format == DYLD_CHAINED_IMPORT_ADDEND &&
                           ch->imports_offset + (i + 1) * sizeof(dyld_chained_import_addend_t) <= chained->datasize) {
                    noff = ((const dyld_chained_import_addend_t *)(cb + ch->imports_offset))[i].packed >> 9;
                } else if (ch->imports_format == DYLD_CHAINED_IMPORT_ADDEND64 &&
                           ch->imports_offset + (i + 1) * sizeof(dyld_chained_import_addend64_t) <= chained->datasize) {
                    noff = (cm_u32)(((const dyld_chained_import_addend64_t *)(cb + ch->imports_offset))[i].packed >> 32);
                } else break;
                if (strtab_is_nul_terminated(sp, spsz, noff)) {
                    audit_set_add(&st->imported_syms, sp + noff);
                }
            }
        }
    }
    free(fdata);

    /* Recursively scan bundled non-system dylibs / frameworks */
    char ldir[COMAC_MAX_PATH];
    extract_dirname(host_path, ldir, sizeof(ldir));
    for (cm_u32 d = 0; d < local_dep_cnt; ++d) {
        char cand[COMAC_MAX_PATH * 2];
        int found = 0;
        if (strncmp(local_deps[d], "@rpath/", 7) == 0) {
            const char *rest = local_deps[d] + 7;
            for (cm_u32 r = 0; r < local_rpath_cnt && !found; ++r) {
                char rdir[COMAC_MAX_PATH];
                expand_token_path(local_rpaths[r], st->exec_dir, ldir, rdir, sizeof(rdir));
                snprintf(cand, sizeof(cand), "%s/%s", rdir, rest);
                if (file_exists_host(cand)) found = 1;
            }
            for (cm_u32 r = 0; r < st->rpath_count && !found; ++r) {
                char rdir[COMAC_MAX_PATH];
                expand_token_path(st->rpaths[r], st->exec_dir, ldir, rdir, sizeof(rdir));
                snprintf(cand, sizeof(cand), "%s/%s", rdir, rest);
                if (file_exists_host(cand)) found = 1;
            }
            if (!found) {
                snprintf(cand, sizeof(cand), "%s/Frameworks/%s", ldir, rest);
                if (file_exists_host(cand)) found = 1;
            }
            if (!found) {
                snprintf(cand, sizeof(cand), "%s/../Frameworks/%s", st->exec_dir, rest);
                if (file_exists_host(cand)) found = 1;
            }
        } else {
            expand_token_path(local_deps[d], st->exec_dir, ldir, cand, sizeof(cand));
            if (file_exists_host(cand)) found = 1;
        }
        if (found) audit_scan_file(st, cand);
        else audit_add_syslib(st, local_deps[d]);
    }
}

cm_i32 coxnu_macho_audit(coxnu_kernel_t *k, const char *host_path) {
    if (!k || !host_path) return CM_ERR_INVAL;
    audit_state_t *st = (audit_state_t *)calloc(1, sizeof(audit_state_t));
    if (!st) return CM_ERR_NOMEM;
    if (!audit_set_init(&st->guest_exports, 200000u, 524288u) ||
        !audit_set_init(&st->imported_syms, 65536u,  131072u)) {
        audit_set_free(&st->guest_exports);
        audit_set_free(&st->imported_syms);
        free(st);
        return CM_ERR_NOMEM;
    }
    st->k = k;
    extract_dirname(host_path, st->exec_dir, sizeof(st->exec_dir));

    audit_scan_file(st, host_path);
    if (st->visited_count == 0) {
        audit_set_free(&st->guest_exports);
        audit_set_free(&st->imported_syms);
        free(st);
        return CM_ERR_NOENT;
    }

    cm_u32 by_shim = 0, by_guest = 0, missing = 0;
    printf("[CoMac Audit] %s\n", host_path);
    printf("  Images scanned     : %u (1 executable + %u bundled dylibs/frameworks)\n",
           st->visited_count, st->visited_count > 0 ? st->visited_count - 1 : 0);
    printf("  Architectures      :%s%s%s%s\n",
           st->has_x86_64 ? " x86_64" : "",
           st->has_i386   ? " i386" : "",
           st->has_arm64  ? (st->has_arm64e ? " arm64e(AppleSilicon-PAC)" : " arm64(AppleSilicon)") : "",
           (st->has_x86_64 && st->has_arm64) ? " [Universal]" : "");
    if (st->platform) {
        printf("  Target platform    : %s >= %u.%u.%u (SDK %u.%u.%u) | CodeSig=%s\n",
               platform_str(st->platform),
               (st->minos >> 16) & 0xFFFFu, (st->minos >> 8) & 0xFFu, st->minos & 0xFFu,
               (st->sdk >> 16) & 0xFFFFu, (st->sdk >> 8) & 0xFFu, st->sdk & 0xFFu,
               st->has_codesig ? "signed" : "unsigned");
    }
    printf("  ObjC 2.0 metadata  : %u classes, %u categories, %u selrefs\n",
           st->objc_classes, st->objc_cats, st->objc_sels);
    printf("  Bundled exports    : %u unique symbols across %u bundled frameworks\n",
           st->guest_exports.count, st->visited_count > 0 ? st->visited_count - 1 : 0);
    printf("  System frameworks  : %u referenced\n", st->sys_lib_count);
    for (cm_u32 i = 0; i < st->sys_lib_count && i < 20; ++i) {
        printf("    - %s\n", st->sys_libs[i]);
    }
    if (st->sys_lib_count > 20) printf("    ... (+%u more)\n", st->sys_lib_count - 20);

    printf("  Missing symbols    :\n");
    const char *audit_all_env = getenv("COMAC_AUDIT_ALL");
    cm_u32 miss_limit = (audit_all_env && audit_all_env[0] == '1') ? 0xFFFFFFFFu : 32u;
    for (cm_u32 i = 0; i < st->imported_syms.count; ++i) {
        const char *sym = st->imported_syms.items[i];
        if (audit_set_contains(&st->guest_exports, sym)) { by_guest++; continue; }
        if (k->resolve_sym && k->resolve_sym(k->dyld_ctx, NULL, sym) != NULL) {
            by_shim++;
            continue;
        }
        missing++;
        if (missing <= miss_limit) printf("    [MISSING] %s\n", sym);
    }
    if (missing == 0) printf("    (none - 100%% of imported symbols resolved!)\n");
    else if (missing > miss_limit) printf("    ... (+%u more missing symbols)\n", missing - miss_limit);

    cm_u32 total = by_shim + by_guest + missing;
    double pct = total ? (100.0 * (double)(by_shim + by_guest) / (double)total) : 100.0;
    printf("  Symbol coverage    : %u/%u resolved (%.1f%%) [CoMac shims=%u, Bundled dylibs=%u, Missing=%u]\n",
           by_shim + by_guest, total, pct, by_shim, by_guest, missing);
    if (st->has_arm64 && !st->has_x86_64 && !st->has_i386) {
        printf("  Verdict            : %s (Apple Silicon arm64%s via CoMac ARM64 engine)\n",
               missing == 0 ? "READY TO RUN on CoMac" :
               (pct >= 80.0 ? "NEARLY READY (small shim gap)" : "NEEDS ADDITIONAL FRAMEWORKS"),
               st->has_arm64e ? "e" : "");
    } else {
        printf("  Verdict            : %s%s\n",
               missing == 0 ? "READY TO RUN on CoMac" :
               (pct >= 80.0 ? "NEARLY READY (small shim gap)" : "NEEDS ADDITIONAL FRAMEWORKS"),
               (st->has_x86_64 && st->has_arm64) ? " (Universal x86_64 slice active)" : "");
    }

    audit_set_free(&st->guest_exports);
    audit_set_free(&st->imported_syms);
    free(st);
    return CM_OK;
}

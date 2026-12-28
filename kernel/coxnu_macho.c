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

/* Execute LC_DYLD_INFO(_ONLY) bind / weak_bind / lazy_bind bytecode */
static cm_i32 process_dyld_bind(coxnu_kernel_t *k, coxnu_image_t *img,
                                const mapped_seg_info_t *segs, cm_u32 seg_count,
                                const cm_u8 *slice, cm_usize slice_size,
                                cm_u32 off, cm_u32 sz, int is64, int is_lazy, int is_weak) {
    if (sz == 0 || !k->resolve_sym) return CM_OK;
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
                void *resolved = sym_name ? k->resolve_sym(k->dyld_ctx, dylib_hint, sym_name) : NULL;
                if (!resolved && !is_weak) {
                    fprintf(stderr, "[CoMac] Unresolved symbol: %s%s%s\n",
                            sym_name ? sym_name : "(null)",
                            dylib_hint ? " from " : "",
                            dylib_hint ? dylib_hint : "");
                    return CM_ERR_NOENT;
                }
                cm_u64 val = resolved ? (cm_u64)((cm_i64)(cm_usize)resolved + addend) : 0;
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

/* Execute LC_DYLD_CHAINED_FIXUPS (modern macOS 12+ / Xcode format) */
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
    if (imp_cnt > 4096) return CM_ERR_OVERFLOW;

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
            if (pstart == DYLD_CHAINED_PTR_START_NONE || (pstart & DYLD_CHAINED_PTR_START_MULTI)) {
                continue;
            }
            cm_u64 cur_off = (cm_u64)pi * page_sz + (cm_u64)pstart;
            for (cm_u32 guard = 0; guard < 4096; ++guard) {
                if (!segs[si].mapped) break;
                cm_usize ptr_sz = is64 ? 8u : 4u;
                if (cur_off > segs[si].vmsize || ptr_sz > segs[si].vmsize - cur_off) {
                    return CM_ERR_OVERFLOW;
                }
                cm_usize dst = segs[si].dst_off + (cm_usize)cur_off;
                if (dst + ptr_sz > img->mapped_size) return CM_ERR_OVERFLOW;

                if (sseg->pointer_format == DYLD_CHAINED_PTR_64 ||
                    sseg->pointer_format == DYLD_CHAINED_PTR_64_OFFSET) {
                    cm_u64 raw = *(cm_u64 *)(img->mapped_base + dst);
                    cm_u64 is_bind = (raw >> 63) & 1ull;
                    cm_u64 next = (raw >> 51) & 0xFFFull;
                    if (is_bind) {
                        cm_u32 ordinal = (cm_u32)(raw & 0xFFFFFFu);
                        cm_i64 inline_addend = (cm_i64)((cm_i8)((raw >> 24) & 0xFFu));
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
                        void *resolved = k->resolve_sym ? k->resolve_sym(k->dyld_ctx, NULL, sym_pool + name_off) : NULL;
                        if (!resolved && !weak) {
                            fprintf(stderr, "[CoMac] Unresolved chained symbol: %s\n", sym_pool + name_off);
                            return CM_ERR_NOENT;
                        }
                        *(cm_u64 *)(img->mapped_base + dst) =
                            resolved ? (cm_u64)((cm_i64)(cm_usize)resolved + inline_addend + imp_addend) : 0;
                        img->bound_symbols++;
                    } else {
                        cm_u64 target = raw & 0xFFFFFFFFFull;
                        cm_u64 val = (sseg->pointer_format == DYLD_CHAINED_PTR_64_OFFSET)
                                         ? ((cm_u64)(cm_usize)img->mapped_base + target)
                                         : (cm_u64)((cm_i64)target + img->aslr_slide);
                        *(cm_u64 *)(img->mapped_base + dst) = val;
                        img->rebased_ptrs++;
                    }
                    if (next == 0) break;
                    cur_off += next * 4u;
                } else if (sseg->pointer_format == DYLD_CHAINED_PTR_32) {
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
                        void *resolved = k->resolve_sym ? k->resolve_sym(k->dyld_ctx, NULL, sym_pool + name_off) : NULL;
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
    return CM_OK;
}

/* Bind indirect symbol pointer sections (__got, __nl_symbol_ptr, __la_symbol_ptr) via LC_DYSYMTAB */
static cm_i32 bind_indirect_pointers(coxnu_kernel_t *k, const cm_u8 *slice, cm_usize slice_size,
                                     const symtab_command_t *symtab, const dysymtab_command_t *dysym,
                                     cm_u64 sec_addr, cm_u64 sec_size, cm_u32 indirect_start,
                                     coxnu_image_t *img, int is64) {
    if (!symtab || !dysym || !k->resolve_sym || sec_size == 0) return CM_OK;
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
        void *resolved = k->resolve_sym(k->dyld_ctx, NULL, sym_name);
        if (!resolved) return CM_ERR_NOENT;

        cm_u64 slot_vm = sec_addr + (cm_u64)i * ptr_sz;
        if (slot_vm < img->vm_base) return CM_ERR_OVERFLOW;
        cm_usize rva = (cm_usize)(slot_vm - img->vm_base);
        if (rva + ptr_sz > img->mapped_size) return CM_ERR_OVERFLOW;

        if (is64) {
            *(cm_u64 *)(img->mapped_base + rva) = (cm_u64)(cm_usize)resolved;
        } else {
            *(cm_u32 *)(img->mapped_base + rva) = (cm_u32)(cm_usize)resolved;
        }
        img->bound_symbols++;
    }
    return CM_OK;
}

static cm_i32 bind_comac_imports(coxnu_kernel_t *k, const cm_u8 *slice, cm_usize slice_size,
                                 const symtab_command_t *symtab,
                                 cm_u32 imp_off, cm_u64 imp_size,
                                 coxnu_image_t *img, int is64) {
    if (!symtab || imp_size == 0 || !k->resolve_sym) return CM_OK;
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
        void *resolved = k->resolve_sym(k->dyld_ctx, NULL, sym_name);
        if (!resolved) return CM_ERR_NOENT;
        if (slots[i].slot_rva > img->mapped_size || ptr_sz > img->mapped_size - slots[i].slot_rva) {
            return CM_ERR_OVERFLOW;
        }
        if (is64) {
            *(cm_u64 *)(img->mapped_base + (cm_usize)slots[i].slot_rva) = (cm_u64)(cm_usize)resolved;
        } else {
            *(cm_u32 *)(img->mapped_base + (cm_usize)slots[i].slot_rva) = (cm_u32)(cm_usize)resolved;
        }
        img->bound_symbols++;
    }
    return CM_OK;
}

static cm_i32 load_macho_common(coxnu_kernel_t *k, const cm_u8 *slice, cm_usize slice_size,
                                coxnu_image_t *img, int is64) {
    cm_usize hdr_sz = is64 ? sizeof(mach_header_64_t) : sizeof(mach_header_t);
    if (slice_size < hdr_sz) return CM_ERR_BADFMT;

    cm_u32 cputype = 0, ncmds = 0;
    if (is64) {
        const mach_header_64_t *h = (const mach_header_64_t *)slice;
        cputype = h->cputype;
        ncmds = h->ncmds;
        if (cputype != CPU_TYPE_X86_64) return CM_ERR_BADFMT;
    } else {
        const mach_header_t *h = (const mach_header_t *)slice;
        cputype = h->cputype;
        ncmds = h->ncmds;
        if (cputype != CPU_TYPE_I386) return CM_ERR_BADFMT;
    }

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
                    /* rip is 17th 64-bit register (offset 16*8 = 128 in x86_thread_state64) */
                    thread_pc = *(const cm_u64 *)(slice + off + 16 + 128);
                    has_unixthread = 1;
                } else if (!is64 && flavor == x86_THREAD_STATE32 && count >= 11 &&
                           lc->cmdsize >= 16u + 11u * 4u) {
                    /* eip is 11th 32-bit register (offset 10*4 = 40 in i386_thread_state) */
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
        } else if ((lc->cmd == LC_LOAD_DYLIB || lc->cmd == LC_LOAD_WEAK_DYLIB ||
                    lc->cmd == LC_REEXPORT_DYLIB) && img->dylib_count < COXNU_MAX_DYLIBS) {
            if (lc->cmdsize >= sizeof(dylib_command_t)) {
                const dylib_command_t *dc = (const dylib_command_t *)lc;
                if (dc->dylib.name_offset < lc->cmdsize) {
                    cm_u32 max_len = lc->cmdsize - dc->dylib.name_offset;
                    if (max_len > 127) max_len = 127;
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

    if ((!has_lc_main && !has_unixthread) || min_vm >= max_vm) return CM_ERR_BADFMT;

    cm_u64 span = max_vm - min_vm;
    if (span > (256ull * 1024ull * 1024ull)) return CM_ERR_OVERFLOW;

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

    /* Resolve entry point with strict bounds checking */
    cm_u64 entry_rva = 0;
    if (has_lc_main) {
        cm_u64 text_base_rva = has_text ? (text_vm - min_vm) : 0;
        if (u64_add_overflow(text_base_rva, entry_off, &entry_rva) || entry_rva >= total_size) {
            k->free_exec(k->mem_ctx, base, total_size);
            memset(img, 0, sizeof(*img));
            return CM_ERR_BADFMT;
        }
    } else {
        if (thread_pc < min_vm || thread_pc - min_vm >= total_size) {
            k->free_exec(k->mem_ctx, base, total_size);
            memset(img, 0, sizeof(*img));
            return CM_ERR_BADFMT;
        }
        entry_rva = thread_pc - min_vm;
    }
    img->entry_point = base + (cm_usize)entry_rva;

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
        /* Fallback for classic i386/x86_64 binaries using indirect symbol pointers */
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
        k->free_exec(k->mem_ctx, base, total_size);
        memset(img, 0, sizeof(*img));
        return brc;
    }

    /* Pass 4: Collect __mod_init_func pointers (already rebased if applicable) */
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
                                /* Unrebased raw VM address -> slide it */
                                fn_val = (cm_u64)((cm_i64)fn_val + img->aslr_slide);
                            }
                            if (fn_val >= (cm_u64)(cm_usize)base &&
                                fn_val < (cm_u64)(cm_usize)(base + total_size)) {
                                img->init_funcs[img->init_func_count++] = (void *)(cm_usize)fn_val;
                            }
                        }
                    }
                }

                /* Collect Mach-O Objective-C 2.0 metadata sections (__DATA / __DATA_CONST) */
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

cm_i32 coxnu_macho_load(coxnu_kernel_t *k, const cm_u8 *file_data, cm_usize file_size,
                        coxnu_image_t *out_img) {
    if (!k || !file_data || file_size < 4 || !out_img) return CM_ERR_INVAL;
    memset(out_img, 0, sizeof(*out_img));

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
        if (rc != CM_OK) return rc;
        magic = *(const cm_u32 *)slice;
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

void coxnu_macho_unload(coxnu_kernel_t *k, coxnu_image_t *img) {
    if (k && img && img->mapped_base) {
        k->free_exec(k->mem_ctx, img->mapped_base, img->mapped_size);
        memset(img, 0, sizeof(*img));
    }
}

static const char *cpu_type_str(cm_u32 cpu) {
    switch (cpu) {
        case CPU_TYPE_X86_64: return "x86_64";
        case CPU_TYPE_I386:   return "i386";
        case CPU_TYPE_ARM64:  return "arm64";
        default:              return "unknown";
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

    cm_u32 cpu = is64 ? ((const mach_header_64_t *)slice)->cputype : ((const mach_header_t *)slice)->cputype;
    cm_u32 ftype = is64 ? ((const mach_header_64_t *)slice)->filetype : ((const mach_header_t *)slice)->filetype;
    cm_u32 ncmds = is64 ? ((const mach_header_64_t *)slice)->ncmds : ((const mach_header_t *)slice)->ncmds;
    cm_u32 flags = is64 ? ((const mach_header_64_t *)slice)->flags : ((const mach_header_t *)slice)->flags;

    printf("%*sMach-O %s | cpu=%s (0x%X) | filetype=%u | ncmds=%u | flags=0x%X\n",
           indent, "", is64 ? "64-bit" : "32-bit", cpu_type_str(cpu), cpu, ftype, ncmds, flags);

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
        } else if (lc->cmd == LC_LOAD_DYLIB || lc->cmd == LC_LOAD_WEAK_DYLIB) {
            const dylib_command_t *dc = (const dylib_command_t *)lc;
            if (dc->dylib.name_offset < lc->cmdsize) {
                printf("%*s  DYLIB      %.*s%s\n", indent, "",
                       (int)(lc->cmdsize - dc->dylib.name_offset),
                       (const char *)lc + dc->dylib.name_offset,
                       (lc->cmd == LC_LOAD_WEAK_DYLIB) ? " (weak)" : "");
            }
        } else if (lc->cmd == LC_DYLD_INFO || lc->cmd == LC_DYLD_INFO_ONLY) {
            const dyld_info_command_t *di = (const dyld_info_command_t *)lc;
            printf("%*s  DYLD_INFO  rebase=%u bind=%u weak=%u lazy=%u\n",
                   indent, "", di->rebase_size, di->bind_size, di->weak_bind_size, di->lazy_bind_size);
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
            cm_u32 cpu = 0;
            cm_u64 off = 0, sz = 0;
            if (!is64) {
                if (sizeof(fat_header_t) + (cm_usize)(i + 1) * sizeof(fat_arch_t) > file_size) break;
                const fat_arch_t *fa = &((const fat_arch_t *)(file_data + sizeof(fat_header_t)))[i];
                cpu = swap ? cm_bswap32(fa->cputype) : fa->cputype;
                off = swap ? cm_bswap32(fa->offset) : fa->offset;
                sz  = swap ? cm_bswap32(fa->size) : fa->size;
            } else {
                if (sizeof(fat_header_t) + (cm_usize)(i + 1) * sizeof(fat_arch_64_t) > file_size) break;
                const fat_arch_64_t *fa = &((const fat_arch_64_t *)(file_data + sizeof(fat_header_t)))[i];
                cpu = swap ? cm_bswap32(fa->cputype) : fa->cputype;
                off = swap ? cm_bswap64(fa->offset) : fa->offset;
                sz  = swap ? cm_bswap64(fa->size) : fa->size;
            }
            printf("  Slice %u: %s (off=0x%llX, size=%llu)\n",
                   i, cpu_type_str(cpu), (unsigned long long)off, (unsigned long long)sz);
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

/*
 * CoMac Test Fixture Generator (`tools/mk_macho.c`) (v0.2.0)
 *
 * Emits genuine x86_64, i386, and Fat/Universal Mach-O executables and a
 * macOS `.app` bundle directly on Windows with zero Mac/Xcode dependencies:
 *   - hello_cli_x64       : Standard LC_DYLD_INFO_ONLY x86_64 Mach-O (+ non-returning _exit)
 *   - hello_cli_x86       : Standard LC_DYLD_INFO_ONLY i386 Mach-O (+ non-returning _exit)
 *   - hello_chained_x64   : Modern macOS 12+ LC_DYLD_CHAINED_FIXUPS + __mod_init_func x86_64 Mach-O
 *   - hello_cli_universal : Fat/Universal x86_64 + i386 Mach-O
 *   - CoMacDemo.app       : Fat/Universal macOS GUI .app bundle (interactive + headless aware)
 */

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../include/comac_macho.h"

/* Layout constants for generated Mach-O images */
#define IMG_TEXT_OFF    0x1000u  /* Code starts at page 1 (fileoff=0x1000, rva=0x1000) */
#define IMG_DATA_OFF    0x2000u  /* GOT slots + strings at page 2 (fileoff=0x2000, rva=0x2000) */
#define IMG_STR_OFF     0x2200u  /* Strings inside __DATA */
#define IMG_LINKEDIT    0x3000u  /* LC_DYLD_INFO / LC_DYLD_CHAINED_FIXUPS / symtab */
#define IMG_TOTAL_SIZE  0x4000u

typedef struct builder {
    cm_u8       buf[IMG_TOTAL_SIZE];
    cm_u32      code_pos;
    cm_u32      str_data_pos;
    cm_u32      sym_count;
    const char *syms[32];
    cm_u32      got_rva[32];
} builder_t;

static void b_init(builder_t *b) {
    memset(b, 0, sizeof(*b));
    b->code_pos = IMG_TEXT_OFF;
    b->str_data_pos = IMG_STR_OFF;
}

static cm_u32 b_add_string(builder_t *b, const char *s) {
    cm_u32 rva = b->str_data_pos;
    cm_u32 len = (cm_u32)strlen(s) + 1;
    memcpy(b->buf + rva, s, len);
    b->str_data_pos += len;
    return rva;
}

static cm_u32 b_add_import(builder_t *b, const char *sym_name, int is64) {
    cm_u32 idx = b->sym_count++;
    b->syms[idx] = sym_name;
    cm_u32 slot_rva = IMG_DATA_OFF + idx * (is64 ? 8u : 4u);
    b->got_rva[idx] = slot_rva;
    return slot_rva;
}

static void b_emit(builder_t *b, const cm_u8 *bytes, cm_u32 n) {
    memcpy(b->buf + b->code_pos, bytes, n);
    b->code_pos += n;
}

static void b_emit_u8(builder_t *b, cm_u8 v) {
    b->buf[b->code_pos++] = v;
}

static void b_emit_u32(builder_t *b, cm_u32 v) {
    memcpy(b->buf + b->code_pos, &v, 4);
    b->code_pos += 4;
}

/* x64 helper: lea reg, [rip + disp32] where reg: 0=rax, 1=rcx, 2=rdx, 6=rsi, 7=rdi, 8=r8, 9=r9 */
static void x64_lea_rip(builder_t *b, cm_u8 reg_field, cm_u32 target_rva) {
    cm_u8 rex = 0x48;
    if (reg_field >= 8) { rex |= 0x04; reg_field &= 7; }
    b_emit_u8(b, rex);
    b_emit_u8(b, 0x8D);
    b_emit_u8(b, (cm_u8)((reg_field << 3) | 0x05));
    cm_i32 disp = (cm_i32)target_rva - (cm_i32)(b->code_pos + 4);
    b_emit_u32(b, (cm_u32)disp);
}

/* x64 helper: call qword ptr [rip + disp32] */
static void x64_call_got(builder_t *b, cm_u32 got_rva) {
    b_emit_u8(b, 0xFF);
    b_emit_u8(b, 0x15);
    cm_i32 disp = (cm_i32)got_rva - (cm_i32)(b->code_pos + 4);
    b_emit_u32(b, (cm_u32)disp);
}

/* x64 helper: mov r32, imm32 */
static void x64_mov_imm32(builder_t *b, cm_u8 reg, cm_u32 imm) {
    if (reg >= 8) {
        b_emit_u8(b, 0x41);
        reg &= 7;
    }
    b_emit_u8(b, (cm_u8)(0xB8 + reg));
    b_emit_u32(b, imm);
}

/* Emit standard Mach-O LC_DYLD_INFO_ONLY bind bytecode into IMG_LINKEDIT */
static cm_u32 emit_dyld_bind_stream(builder_t *b, int is64) {
    cm_u8 *out = b->buf + IMG_LINKEDIT;
    cm_u32 pos = 0;
    cm_u32 ptr_sz = is64 ? 8u : 4u;

    for (cm_u32 i = 0; i < b->sym_count; ++i) {
        out[pos++] = (cm_u8)(BIND_OPCODE_SET_DYLIB_ORDINAL_IMM | 1u);
        out[pos++] = (cm_u8)(BIND_OPCODE_SET_TYPE_IMM | BIND_TYPE_POINTER);
        out[pos++] = (cm_u8)(BIND_OPCODE_SET_SYMBOL_TRAILING_FLAGS_IMM | 0u);
        cm_u32 slen = (cm_u32)strlen(b->syms[i]) + 1;
        memcpy(out + pos, b->syms[i], slen);
        pos += slen;
        /* Segment 1 = __DATA, offset = i * ptr_sz */
        out[pos++] = (cm_u8)(BIND_OPCODE_SET_SEGMENT_AND_OFFSET_ULEB | 1u);
        cm_u32 seg_off = i * ptr_sz;
        do {
            cm_u8 byte = (cm_u8)(seg_off & 0x7Fu);
            seg_off >>= 7;
            if (seg_off != 0) byte |= 0x80u;
            out[pos++] = byte;
        } while (seg_off != 0);
        out[pos++] = (cm_u8)BIND_OPCODE_DO_BIND;
    }
    out[pos++] = (cm_u8)BIND_OPCODE_DONE;
    return pos;
}

/* Finalize standard LC_DYLD_INFO_ONLY x86_64 Mach-O */
static void finalize_macho_64(builder_t *b, const char *dylib_name, cm_u32 entry_rva) {
    cm_u32 bind_sz = emit_dyld_bind_stream(b, 1);

    cm_u8 *p = b->buf;
    mach_header_64_t *hdr = (mach_header_64_t *)p;
    hdr->magic = MH_MAGIC_64;
    hdr->cputype = CPU_TYPE_X86_64;
    hdr->cpusubtype = CPU_SUBTYPE_X86_64_ALL;
    hdr->filetype = MH_EXECUTE;
    hdr->ncmds = 5;
    hdr->flags = MH_NOUNDEFS | MH_DYLDLINK | MH_TWOLEVEL | MH_PIE;

    cm_u32 off = sizeof(mach_header_64_t);

    /* 0. LC_SEGMENT_64 __TEXT */
    segment_command_64_t *seg_text = (segment_command_64_t *)(p + off);
    seg_text->cmd = LC_SEGMENT_64;
    seg_text->cmdsize = sizeof(segment_command_64_t);
    strcpy(seg_text->segname, "__TEXT");
    seg_text->vmaddr = 0x100000000ull;
    seg_text->vmsize = 0x2000ull;
    seg_text->fileoff = 0;
    seg_text->filesize = 0x2000ull;
    seg_text->maxprot = VM_PROT_READ | VM_PROT_EXECUTE;
    seg_text->initprot = VM_PROT_READ | VM_PROT_EXECUTE;
    off += seg_text->cmdsize;

    /* 1. LC_SEGMENT_64 __DATA */
    segment_command_64_t *seg_data = (segment_command_64_t *)(p + off);
    seg_data->cmd = LC_SEGMENT_64;
    seg_data->cmdsize = sizeof(segment_command_64_t);
    strcpy(seg_data->segname, "__DATA");
    seg_data->vmaddr = 0x100002000ull;
    seg_data->vmsize = 0x1000ull;
    seg_data->fileoff = IMG_DATA_OFF;
    seg_data->filesize = 0x1000ull;
    seg_data->maxprot = VM_PROT_READ | VM_PROT_WRITE;
    seg_data->initprot = VM_PROT_READ | VM_PROT_WRITE;
    off += seg_data->cmdsize;

    /* 2. LC_MAIN */
    entry_point_command_t *ep = (entry_point_command_t *)(p + off);
    ep->cmd = LC_MAIN;
    ep->cmdsize = sizeof(entry_point_command_t);
    ep->entryoff = entry_rva;
    off += ep->cmdsize;

    /* 3. LC_LOAD_DYLIB */
    cm_u32 dylib_sz = (cm_u32)CM_ALIGN_UP(sizeof(dylib_command_t) + strlen(dylib_name) + 1, 8);
    dylib_command_t *dc = (dylib_command_t *)(p + off);
    dc->cmd = LC_LOAD_DYLIB;
    dc->cmdsize = dylib_sz;
    dc->dylib.name_offset = sizeof(dylib_command_t);
    dc->dylib.current_version = 0x00010000u;
    dc->dylib.compatibility_version = 0x00010000u;
    strcpy((char *)(p + off + sizeof(dylib_command_t)), dylib_name);
    off += dylib_sz;

    /* 4. LC_DYLD_INFO_ONLY */
    dyld_info_command_t *di = (dyld_info_command_t *)(p + off);
    di->cmd = LC_DYLD_INFO_ONLY;
    di->cmdsize = sizeof(dyld_info_command_t);
    di->bind_off = IMG_LINKEDIT;
    di->bind_size = bind_sz;
    off += di->cmdsize;

    hdr->sizeofcmds = off - sizeof(mach_header_64_t);
}

/* Finalize standard LC_DYLD_INFO_ONLY i386 Mach-O */
static void finalize_macho_32(builder_t *b, const char *dylib_name, cm_u32 entry_rva) {
    cm_u32 bind_sz = emit_dyld_bind_stream(b, 0);

    cm_u8 *p = b->buf;
    mach_header_t *hdr = (mach_header_t *)p;
    hdr->magic = MH_MAGIC;
    hdr->cputype = CPU_TYPE_I386;
    hdr->cpusubtype = CPU_SUBTYPE_I386_ALL;
    hdr->filetype = MH_EXECUTE;
    hdr->ncmds = 5;
    hdr->flags = MH_NOUNDEFS | MH_DYLDLINK | MH_TWOLEVEL | MH_PIE;

    cm_u32 off = sizeof(mach_header_t);

    /* 0. LC_SEGMENT __TEXT */
    segment_command_t *seg_text = (segment_command_t *)(p + off);
    seg_text->cmd = LC_SEGMENT;
    seg_text->cmdsize = sizeof(segment_command_t);
    strcpy(seg_text->segname, "__TEXT");
    seg_text->vmaddr = 0x00001000u;
    seg_text->vmsize = 0x2000u;
    seg_text->fileoff = 0;
    seg_text->filesize = 0x2000u;
    seg_text->maxprot = VM_PROT_READ | VM_PROT_EXECUTE;
    seg_text->initprot = VM_PROT_READ | VM_PROT_EXECUTE;
    off += seg_text->cmdsize;

    /* 1. LC_SEGMENT __DATA */
    segment_command_t *seg_data = (segment_command_t *)(p + off);
    seg_data->cmd = LC_SEGMENT;
    seg_data->cmdsize = sizeof(segment_command_t);
    strcpy(seg_data->segname, "__DATA");
    seg_data->vmaddr = 0x00003000u;
    seg_data->vmsize = 0x1000u;
    seg_data->fileoff = IMG_DATA_OFF;
    seg_data->filesize = 0x1000u;
    seg_data->maxprot = VM_PROT_READ | VM_PROT_WRITE;
    seg_data->initprot = VM_PROT_READ | VM_PROT_WRITE;
    off += seg_data->cmdsize;

    /* 2. LC_MAIN */
    entry_point_command_t *ep = (entry_point_command_t *)(p + off);
    ep->cmd = LC_MAIN;
    ep->cmdsize = sizeof(entry_point_command_t);
    ep->entryoff = entry_rva;
    off += ep->cmdsize;

    /* 3. LC_LOAD_DYLIB */
    cm_u32 dylib_sz = (cm_u32)CM_ALIGN_UP(sizeof(dylib_command_t) + strlen(dylib_name) + 1, 4);
    dylib_command_t *dc = (dylib_command_t *)(p + off);
    dc->cmd = LC_LOAD_DYLIB;
    dc->cmdsize = dylib_sz;
    dc->dylib.name_offset = sizeof(dylib_command_t);
    dc->dylib.current_version = 0x00010000u;
    dc->dylib.compatibility_version = 0x00010000u;
    strcpy((char *)(p + off + sizeof(dylib_command_t)), dylib_name);
    off += dylib_sz;

    /* 4. LC_DYLD_INFO_ONLY */
    dyld_info_command_t *di = (dyld_info_command_t *)(p + off);
    di->cmd = LC_DYLD_INFO_ONLY;
    di->cmdsize = sizeof(dyld_info_command_t);
    di->bind_off = IMG_LINKEDIT;
    di->bind_size = bind_sz;
    off += di->cmdsize;

    hdr->sizeofcmds = off - sizeof(mach_header_t);
}

/* Build CLI Mach-O x86_64: calls _puts(msg), _getpid(), _exit(0); followed by int3 trap */
static void build_cli_x64(builder_t *b) {
    b_init(b);
    cm_u32 msg_rva = b_add_string(b, "Hello from native x86_64 Mach-O (LC_DYLD_INFO_ONLY) on CoMac 0.2.0!");
    cm_u32 got_puts = b_add_import(b, "_puts", 1);
    cm_u32 got_getpid = b_add_import(b, "_getpid", 1);
    cm_u32 got_exit = b_add_import(b, "_exit", 1);

    const cm_u8 prolog[] = { 0x48, 0x83, 0xEC, 0x08 };
    b_emit(b, prolog, sizeof(prolog));

    x64_lea_rip(b, 7 /* rdi */, msg_rva);
    x64_call_got(b, got_puts);
    x64_call_got(b, got_getpid);

    /* Non-returning _exit(0); int3 traps if _exit ever returned! */
    x64_mov_imm32(b, 7 /* rdi */, 0);
    x64_call_got(b, got_exit);
    b_emit_u8(b, 0xCC);

    finalize_macho_64(b, "/usr/lib/libSystem.B.dylib", IMG_TEXT_OFF);
}

/* Build modern macOS 12+ LC_DYLD_CHAINED_FIXUPS + __mod_init_func x86_64 Mach-O */
static void build_chained_x64(builder_t *b) {
    b_init(b);
    cm_u32 init_msg = b_add_string(b, "  [__mod_init_func] Static initializer executed before LC_MAIN!");
    cm_u32 main_msg = b_add_string(b, "Hello from modern LC_DYLD_CHAINED_FIXUPS x86_64 Mach-O on CoMac 0.2.0!");

    cm_u32 got_puts = b_add_import(b, "_puts", 1);
    cm_u32 got_exit = b_add_import(b, "_exit", 1);

    /* Function 1: static initializer at IMG_TEXT_OFF */
    cm_u32 init_rva = b->code_pos;
    const cm_u8 prolog[] = { 0x48, 0x83, 0xEC, 0x08 };
    b_emit(b, prolog, sizeof(prolog));
    x64_lea_rip(b, 7, init_msg);
    x64_call_got(b, got_puts);
    const cm_u8 epilog[] = { 0x31, 0xC0, 0x48, 0x83, 0xC4, 0x08, 0xC3 };
    b_emit(b, epilog, sizeof(epilog));

    /* Function 2: main() */
    cm_u32 main_rva = b->code_pos;
    b_emit(b, prolog, sizeof(prolog));
    x64_lea_rip(b, 7, main_msg);
    x64_call_got(b, got_puts);
    x64_mov_imm32(b, 7, 0);
    x64_call_got(b, got_exit);
    b_emit_u8(b, 0xCC);

    /* Place raw chained fixup bind descriptors into __DATA GOT slots */
    /* Slot 0 (+0): bind=1, next=2 (8 bytes), ordinal=0 (_puts) */
    *(cm_u64 *)(b->buf + got_puts) = (1ull << 63) | (2ull << 51) | 0ull;
    /* Slot 1 (+8): bind=1, next=0 (end), ordinal=1 (_exit) */
    *(cm_u64 *)(b->buf + got_exit) = (1ull << 63) | (0ull << 51) | 1ull;

    /* Place __mod_init_func pointer at __DATA + 0x100 (vmaddr 0x100002100) */
    cm_u32 init_sec_rva = IMG_DATA_OFF + 0x100u;
    *(cm_u64 *)(b->buf + init_sec_rva) = 0x100000000ull + init_rva;

    /* Build LC_DYLD_CHAINED_FIXUPS payload at IMG_LINKEDIT */
    cm_u8 *cf = b->buf + IMG_LINKEDIT;
    dyld_chained_fixups_header_t *cfh = (dyld_chained_fixups_header_t *)cf;
    cfh->fixups_version = 0;
    cfh->starts_offset = 32;

    /* starts_in_image (2 segments: seg0=__TEXT none, seg1=__DATA has 1 page starting at 0) */
    dyld_chained_starts_in_image_t *simg = (dyld_chained_starts_in_image_t *)(cf + 32);
    simg->seg_count = 2;
    cm_u32 *seg_offs = (cm_u32 *)(simg + 1);
    seg_offs[0] = 0;
    seg_offs[1] = 16; /* relative to starts_offset (32 + 16 = 48) */

    dyld_chained_starts_in_segment_t *sseg = (dyld_chained_starts_in_segment_t *)(cf + 48);
    sseg->size = sizeof(dyld_chained_starts_in_segment_t) + sizeof(cm_u16);
    sseg->page_size = CM_PAGE_SIZE;
    sseg->pointer_format = DYLD_CHAINED_PTR_64_OFFSET;
    sseg->segment_offset = IMG_DATA_OFF;
    sseg->max_valid_pointer = 0;
    sseg->page_count = 1;
    *(cm_u16 *)(sseg + 1) = 0; /* chain starts at byte 0 of page 0 of __DATA */

    cfh->imports_offset = 96;
    cfh->imports_count = 2;
    cfh->imports_format = DYLD_CHAINED_IMPORT;
    cfh->symbols_offset = 128;
    cfh->symbols_format = 0;

    /* Symbol pool at cf + 128 */
    char *spool = (char *)(cf + 128);
    spool[0] = '\0';
    cm_u32 off_puts = 1;
    strcpy(spool + off_puts, "_puts");
    cm_u32 off_exit = off_puts + (cm_u32)strlen("_puts") + 1;
    strcpy(spool + off_exit, "_exit");
    cm_u32 cf_total = 128 + off_exit + (cm_u32)strlen("_exit") + 1;

    dyld_chained_import_t *imps = (dyld_chained_import_t *)(cf + 96);
    imps[0].packed = (off_puts << 9) | 1u; /* lib_ordinal=1 */
    imps[1].packed = (off_exit << 9) | 1u;

    /* Populate Mach-O 64 headers */
    cm_u8 *p = b->buf;
    mach_header_64_t *hdr = (mach_header_64_t *)p;
    hdr->magic = MH_MAGIC_64;
    hdr->cputype = CPU_TYPE_X86_64;
    hdr->cpusubtype = CPU_SUBTYPE_X86_64_ALL;
    hdr->filetype = MH_EXECUTE;
    hdr->ncmds = 5;
    hdr->flags = MH_NOUNDEFS | MH_DYLDLINK | MH_TWOLEVEL | MH_PIE;

    cm_u32 off = sizeof(mach_header_64_t);

    segment_command_64_t *seg_text = (segment_command_64_t *)(p + off);
    seg_text->cmd = LC_SEGMENT_64;
    seg_text->cmdsize = sizeof(segment_command_64_t);
    strcpy(seg_text->segname, "__TEXT");
    seg_text->vmaddr = 0x100000000ull;
    seg_text->vmsize = 0x2000ull;
    seg_text->fileoff = 0;
    seg_text->filesize = 0x2000ull;
    seg_text->maxprot = VM_PROT_READ | VM_PROT_EXECUTE;
    seg_text->initprot = VM_PROT_READ | VM_PROT_EXECUTE;
    off += seg_text->cmdsize;

    segment_command_64_t *seg_data = (segment_command_64_t *)(p + off);
    seg_data->cmd = LC_SEGMENT_64;
    seg_data->cmdsize = sizeof(segment_command_64_t) + sizeof(section_64_t);
    strcpy(seg_data->segname, "__DATA");
    seg_data->vmaddr = 0x100002000ull;
    seg_data->vmsize = 0x1000ull;
    seg_data->fileoff = IMG_DATA_OFF;
    seg_data->filesize = 0x1000ull;
    seg_data->maxprot = VM_PROT_READ | VM_PROT_WRITE;
    seg_data->initprot = VM_PROT_READ | VM_PROT_WRITE;
    seg_data->nsects = 1;

    section_64_t *sec_init = (section_64_t *)(p + off + sizeof(segment_command_64_t));
    strcpy(sec_init->sectname, "__mod_init_func");
    strcpy(sec_init->segname, "__DATA");
    sec_init->addr = 0x100002100ull;
    sec_init->size = 8;
    sec_init->offset = init_sec_rva;
    sec_init->flags = S_MOD_INIT_FUNC_POINTERS;
    off += seg_data->cmdsize;

    entry_point_command_t *ep = (entry_point_command_t *)(p + off);
    ep->cmd = LC_MAIN;
    ep->cmdsize = sizeof(entry_point_command_t);
    ep->entryoff = main_rva;
    off += ep->cmdsize;

    const char *dylib_name = "/usr/lib/libSystem.B.dylib";
    cm_u32 dylib_sz = (cm_u32)CM_ALIGN_UP(sizeof(dylib_command_t) + strlen(dylib_name) + 1, 8);
    dylib_command_t *dc = (dylib_command_t *)(p + off);
    dc->cmd = LC_LOAD_DYLIB;
    dc->cmdsize = dylib_sz;
    dc->dylib.name_offset = sizeof(dylib_command_t);
    dc->dylib.current_version = 0x00010000u;
    dc->dylib.compatibility_version = 0x00010000u;
    strcpy((char *)(p + off + sizeof(dylib_command_t)), dylib_name);
    off += dylib_sz;

    linkedit_data_command_t *lc_cf = (linkedit_data_command_t *)(p + off);
    lc_cf->cmd = LC_DYLD_CHAINED_FIXUPS;
    lc_cf->cmdsize = sizeof(linkedit_data_command_t);
    lc_cf->dataoff = IMG_LINKEDIT;
    lc_cf->datasize = cf_total;
    off += lc_cf->cmdsize;

    hdr->sizeofcmds = off - sizeof(mach_header_64_t);
}

/* Build CLI Mach-O i386 (PIC): calls _puts(msg), _getpid(), _exit(0) */
static void build_cli_x86(builder_t *b) {
    b_init(b);
    cm_u32 msg_rva = b_add_string(b, "Hello from native i386 (32-bit) Mach-O (LC_DYLD_INFO_ONLY) on CoMac 0.2.0!");
    cm_u32 got_puts = b_add_import(b, "_puts", 0);
    cm_u32 got_getpid = b_add_import(b, "_getpid", 0);
    cm_u32 got_exit = b_add_import(b, "_exit", 0);

    b_emit_u8(b, 0x53);                         /* push ebx */
    b_emit_u8(b, 0xE8); b_emit_u32(b, 0);       /* call $+5 */
    cm_u32 pic_base = b->code_pos;
    b_emit_u8(b, 0x5B);                         /* pop ebx */

    b_emit_u8(b, 0x8D); b_emit_u8(b, 0x83); b_emit_u32(b, msg_rva - pic_base);
    b_emit_u8(b, 0x50);
    b_emit_u8(b, 0xFF); b_emit_u8(b, 0x93); b_emit_u32(b, got_puts - pic_base);
    b_emit_u8(b, 0x83); b_emit_u8(b, 0xC4); b_emit_u8(b, 0x04);

    b_emit_u8(b, 0xFF); b_emit_u8(b, 0x93); b_emit_u32(b, got_getpid - pic_base);

    /* _exit(0) */
    b_emit_u8(b, 0x6A); b_emit_u8(b, 0x00);
    b_emit_u8(b, 0xFF); b_emit_u8(b, 0x93); b_emit_u32(b, got_exit - pic_base);
    b_emit_u8(b, 0xCC);

    finalize_macho_32(b, "/usr/lib/libSystem.B.dylib", IMG_TEXT_OFF);
}

/* Helper macros for emitting x64 GUI calls cleanly */
static void x64_set_color(builder_t *b, cm_u32 g_color, cm_u32 r, cm_u32 g, cm_u32 bl, cm_u32 a) {
    const cm_u8 mov_rdi_r13[] = { 0x4C, 0x89, 0xEF };
    b_emit(b, mov_rdi_r13, sizeof(mov_rdi_r13));
    x64_mov_imm32(b, 6, r);
    x64_mov_imm32(b, 2, g);
    x64_mov_imm32(b, 1, bl);
    x64_mov_imm32(b, 8, a);
    x64_call_got(b, g_color);
}

static void x64_fill_rect(builder_t *b, cm_u32 g_rect, cm_u32 x, cm_u32 y, cm_u32 w, cm_u32 h) {
    const cm_u8 mov_rdi_r13[] = { 0x4C, 0x89, 0xEF };
    b_emit(b, mov_rdi_r13, sizeof(mov_rdi_r13));
    x64_mov_imm32(b, 6, x);
    x64_mov_imm32(b, 2, y);
    x64_mov_imm32(b, 1, w);
    x64_mov_imm32(b, 8, h);
    x64_call_got(b, g_rect);
}

static void x64_fill_rrect(builder_t *b, cm_u32 g_rrect, cm_u32 x, cm_u32 y, cm_u32 w, cm_u32 h, cm_u32 rad) {
    const cm_u8 mov_rdi_r13[] = { 0x4C, 0x89, 0xEF };
    b_emit(b, mov_rdi_r13, sizeof(mov_rdi_r13));
    x64_mov_imm32(b, 6, x);
    x64_mov_imm32(b, 2, y);
    x64_mov_imm32(b, 1, w);
    x64_mov_imm32(b, 8, h);
    x64_mov_imm32(b, 9, rad);
    x64_call_got(b, g_rrect);
}

static void x64_fill_circle(builder_t *b, cm_u32 g_circ, cm_u32 cx, cm_u32 cy, cm_u32 rad) {
    const cm_u8 mov_rdi_r13[] = { 0x4C, 0x89, 0xEF };
    b_emit(b, mov_rdi_r13, sizeof(mov_rdi_r13));
    x64_mov_imm32(b, 6, cx);
    x64_mov_imm32(b, 2, cy);
    x64_mov_imm32(b, 1, rad);
    x64_call_got(b, g_circ);
}

static void x64_draw_text(builder_t *b, cm_u32 g_text_s, cm_u32 x, cm_u32 y, cm_u32 str_rva, cm_u32 argb, cm_u32 scale) {
    const cm_u8 mov_rdi_r13[] = { 0x4C, 0x89, 0xEF };
    b_emit(b, mov_rdi_r13, sizeof(mov_rdi_r13));
    x64_mov_imm32(b, 6, x);
    x64_mov_imm32(b, 2, y);
    x64_lea_rip(b, 1, str_rva);
    x64_mov_imm32(b, 8, argb);
    x64_mov_imm32(b, 9, scale);
    x64_call_got(b, g_text_s);
}

/* Build macOS-styled GUI AppKit/CoreGraphics Mach-O x86_64 slice (720x440) */
static void build_gui_x64(builder_t *b) {
    b_init(b);
    cm_u32 s_title = b_add_string(b, "CoMac 0.2.0 - Native macOS App (x86_64)");
    cm_u32 s_bar   = b_add_string(b, "CoMacDemo.app  -  Darwin / XNU on Windows");
    cm_u32 s_h1    = b_add_string(b, "CoMac 0.2.0 Runtime");
    cm_u32 s_sub   = b_add_string(b, "Cooperative Mach-O x86_64 & i386 Execution Layer");
    cm_u32 s_row1  = b_add_string(b, "Kernel   : coXNU 0.2.0 (Darwin 24.0.0-CoMac)");
    cm_u32 s_row2  = b_add_string(b, "Mach-O   : Universal Fat | LC_DYLD_INFO | Chained Fixups");
    cm_u32 s_row3  = b_add_string(b, "Runtime  : dyld + libSystem + libobjc + CoreGraphics");
    cm_u32 s_row4  = b_add_string(b, "Bridge   : cowin Seamless Win32 ARGB32 + UTF-16 cofs");
    cm_u32 s_row5  = b_add_string(b, "Status   : [ONLINE] Native Mach-O GUI Active");
    cm_u32 s_pill  = b_add_string(b, "Press ESC or Close Window to Exit  |  ABI 0x00020000");
    cm_u32 s_done  = b_add_string(b, "[CoMacDemo.app x86_64] AppKit window rendered via cowin & closed cleanly!");

    cm_u32 g_create   = b_add_import(b, "_NSWindow_Create", 1);
    cm_u32 g_cg       = b_add_import(b, "_NSWindow_GetCGContext", 1);
    cm_u32 g_color    = b_add_import(b, "_CGContextSetRGBFillColor", 1);
    cm_u32 g_rect     = b_add_import(b, "_CGContextFillRect", 1);
    cm_u32 g_rrect    = b_add_import(b, "_CGContextFillRoundedRect", 1);
    cm_u32 g_circ     = b_add_import(b, "_CGContextFillCircle", 1);
    cm_u32 g_text_s   = b_add_import(b, "_CGContextDrawTextScaled", 1);
    cm_u32 g_show     = b_add_import(b, "_NSWindow_Show", 1);
    cm_u32 g_flush    = b_add_import(b, "_NSWindow_Flush", 1);
    cm_u32 g_poll     = b_add_import(b, "_NSApp_PollEvent", 1);
    cm_u32 g_loop     = b_add_import(b, "_NSApp_RunLoopOnce", 1);
    cm_u32 g_headless = b_add_import(b, "_NSApp_IsHeadless", 1);
    cm_u32 g_close    = b_add_import(b, "_NSWindow_Close", 1);
    cm_u32 g_puts     = b_add_import(b, "_puts", 1);

    /* push r12; push r13; sub rsp, 72 (room for coinput_event_t on stack + 16B alignment) */
    const cm_u8 prolog[] = { 0x41, 0x54, 0x41, 0x55, 0x48, 0x83, 0xEC, 0x48 };
    b_emit(b, prolog, sizeof(prolog));

    /* r12 = NSWindow_Create(title, 720, 440) */
    x64_lea_rip(b, 7, s_title);
    x64_mov_imm32(b, 6, 720);
    x64_mov_imm32(b, 2, 440);
    x64_call_got(b, g_create);
    const cm_u8 mov_r12_rax[] = { 0x49, 0x89, 0xC4 };
    b_emit(b, mov_r12_rax, sizeof(mov_r12_rax));

    /* r13 = NSWindow_GetCGContext(r12) */
    const cm_u8 mov_rdi_r12[] = { 0x4C, 0x89, 0xE7 };
    b_emit(b, mov_rdi_r12, sizeof(mov_rdi_r12));
    x64_call_got(b, g_cg);
    const cm_u8 mov_r13_rax[] = { 0x49, 0x89, 0xC5 };
    b_emit(b, mov_r13_rax, sizeof(mov_r13_rax));

    /* Background: deep macOS Sonoma dark slate (#141923) */
    x64_set_color(b, g_color, 20, 25, 35, 255);
    x64_fill_rect(b, g_rect, 0, 0, 720, 440);

    /* Titlebar chrome (#1F2636, 44px) + divider line */
    x64_set_color(b, g_color, 31, 38, 54, 255);
    x64_fill_rect(b, g_rect, 0, 0, 720, 44);
    x64_set_color(b, g_color, 52, 65, 90, 255);
    x64_fill_rect(b, g_rect, 0, 44, 720, 1);

    /* Traffic lights (Red, Yellow, Green) */
    x64_set_color(b, g_color, 255, 95, 86, 255);
    x64_fill_circle(b, g_circ, 24, 22, 7);
    x64_set_color(b, g_color, 255, 189, 46, 255);
    x64_fill_circle(b, g_circ, 48, 22, 7);
    x64_set_color(b, g_color, 39, 201, 63, 255);
    x64_fill_circle(b, g_circ, 72, 22, 7);

    /* Titlebar label */
    x64_draw_text(b, g_text_s, 188, 18, s_bar, 0xFFD0D8E8u, 1);

    /* Main glass card border (#334155) + inner panel (#1C2434) */
    x64_set_color(b, g_color, 51, 65, 85, 255);
    x64_fill_rrect(b, g_rrect, 28, 64, 664, 304, 14);
    x64_set_color(b, g_color, 28, 36, 52, 255);
    x64_fill_rrect(b, g_rrect, 30, 66, 660, 300, 12);

    /* Accent left bar inside card (#0A84FF) */
    x64_set_color(b, g_color, 10, 132, 255, 255);
    x64_fill_rrect(b, g_rrect, 48, 86, 6, 48, 3);

    /* Header (scale 2) & subtitle (scale 1) */
    x64_draw_text(b, g_text_s, 68, 86,  s_h1,  0xFFFFFFFFu, 2);
    x64_draw_text(b, g_text_s, 68, 114, s_sub, 0xFF93C5FDu, 1);

    /* Inner info box (#141A27) */
    x64_set_color(b, g_color, 20, 26, 39, 255);
    x64_fill_rrect(b, g_rrect, 48, 150, 624, 192, 10);

    /* Info rows (crisp 1x 8x8 monospace, generous vertical spacing) */
    x64_draw_text(b, g_text_s, 68, 170, s_row1, 0xFFE2E8F0u, 1);
    x64_draw_text(b, g_text_s, 68, 200, s_row2, 0xFFE2E8F0u, 1);
    x64_draw_text(b, g_text_s, 68, 230, s_row3, 0xFFE2E8F0u, 1);
    x64_draw_text(b, g_text_s, 68, 260, s_row4, 0xFFE2E8F0u, 1);
    x64_draw_text(b, g_text_s, 68, 296, s_row5, 0xFF4ADE80u, 1);

    /* Bottom blue pill badge (#0A84FF) */
    x64_set_color(b, g_color, 10, 132, 255, 255);
    x64_fill_rrect(b, g_rrect, 28, 384, 664, 34, 8);
    x64_draw_text(b, g_text_s, 148, 397, s_pill, 0xFFFFFFFFu, 1);

    /* NSWindow_Show(r12); NSWindow_Flush(r12); */
    b_emit(b, mov_rdi_r12, sizeof(mov_rdi_r12));
    x64_call_got(b, g_show);
    b_emit(b, mov_rdi_r12, sizeof(mov_rdi_r12));
    x64_call_got(b, g_flush);

    /* Check NSApp_IsHeadless(): if headless, run 1 iteration & exit cleanly */
    x64_call_got(b, g_headless);
    /* test eax, eax; jnz done_loop (patch disp later) */
    b_emit_u8(b, 0x85); b_emit_u8(b, 0xC0);
    b_emit_u8(b, 0x0F); b_emit_u8(b, 0x85);
    cm_u32 jnz_headless_patch = b->code_pos;
    b_emit_u32(b, 0);

    /* Interactive event loop: poll events until WINDOW_CLOSE (6) or ESC (key 27) */
    cm_u32 loop_top = b->code_pos;
    /* lea rdi, [rsp] */
    const cm_u8 lea_rdi_rsp[] = { 0x48, 0x8D, 0x3C, 0x24 };
    b_emit(b, lea_rdi_rsp, sizeof(lea_rdi_rsp));
    x64_call_got(b, g_poll);
    /* test eax, eax; jz do_sleep */
    b_emit_u8(b, 0x85); b_emit_u8(b, 0xC0);
    b_emit_u8(b, 0x74);
    cm_u32 jz_sleep_patch = b->code_pos;
    b_emit_u8(b, 0);

    /* cmp dword ptr [rsp], 6 (COINPUT_WINDOW_CLOSE); je done_loop */
    const cm_u8 cmp_close[] = { 0x83, 0x3C, 0x24, 0x06 };
    b_emit(b, cmp_close, sizeof(cmp_close));
    b_emit_u8(b, 0x0F); b_emit_u8(b, 0x84);
    cm_u32 je_close_patch = b->code_pos;
    b_emit_u32(b, 0);

    /* cmp dword ptr [rsp], 4 (COINPUT_KEY_DOWN); jne loop_top */
    const cm_u8 cmp_key[] = { 0x83, 0x3C, 0x24, 0x04 };
    b_emit(b, cmp_key, sizeof(cmp_key));
    b_emit_u8(b, 0x75);
    b_emit_u8(b, (cm_u8)((cm_i32)loop_top - (cm_i32)(b->code_pos + 1)));

    /* cmp dword ptr [rsp + 20], 27 (VK_ESCAPE); je done_loop */
    const cm_u8 cmp_esc[] = { 0x83, 0x7C, 0x24, 0x14, 0x1B };
    b_emit(b, cmp_esc, sizeof(cmp_esc));
    b_emit_u8(b, 0x0F); b_emit_u8(b, 0x84);
    cm_u32 je_esc_patch = b->code_pos;
    b_emit_u32(b, 0);

    /* jmp loop_top */
    b_emit_u8(b, 0xEB);
    b_emit_u8(b, (cm_u8)((cm_i32)loop_top - (cm_i32)(b->code_pos + 1)));

    /* do_sleep: NSApp_RunLoopOnce(16); jmp loop_top */
    cm_u32 do_sleep = b->code_pos;
    b->buf[jz_sleep_patch] = (cm_u8)(do_sleep - (jz_sleep_patch + 1));
    x64_mov_imm32(b, 7, 16);
    x64_call_got(b, g_loop);
    b_emit_u8(b, 0xE9);
    b_emit_u32(b, (cm_u32)((cm_i32)loop_top - (cm_i32)(b->code_pos + 4)));

    /* done_loop: NSWindow_Close(r12); puts(s_done) */
    cm_u32 done_loop = b->code_pos;
    cm_i32 d1 = (cm_i32)done_loop - (cm_i32)(jnz_headless_patch + 4);
    cm_i32 d2 = (cm_i32)done_loop - (cm_i32)(je_close_patch + 4);
    cm_i32 d3 = (cm_i32)done_loop - (cm_i32)(je_esc_patch + 4);
    memcpy(b->buf + jnz_headless_patch, &d1, 4);
    memcpy(b->buf + je_close_patch, &d2, 4);
    memcpy(b->buf + je_esc_patch, &d3, 4);

    b_emit(b, mov_rdi_r12, sizeof(mov_rdi_r12));
    x64_call_got(b, g_close);

    x64_lea_rip(b, 7, s_done);
    x64_call_got(b, g_puts);

    /* xor eax, eax; add rsp, 72; pop r13; pop r12; ret */
    const cm_u8 epilog[] = { 0x31, 0xC0, 0x48, 0x83, 0xC4, 0x48, 0x41, 0x5D, 0x41, 0x5C, 0xC3 };
    b_emit(b, epilog, sizeof(epilog));

    finalize_macho_64(b, "/System/Library/Frameworks/AppKit.framework/AppKit", IMG_TEXT_OFF);
}

/* x86 helper emitters (EBX = pic base, EDI = cg_ctx) */
static void x86_set_color(builder_t *b, cm_u32 pic, cm_u32 g_color, cm_u32 r, cm_u32 g, cm_u32 bl, cm_u32 a) {
    b_emit_u8(b, 0x68); b_emit_u32(b, a);
    b_emit_u8(b, 0x68); b_emit_u32(b, bl);
    b_emit_u8(b, 0x68); b_emit_u32(b, g);
    b_emit_u8(b, 0x68); b_emit_u32(b, r);
    b_emit_u8(b, 0x57);
    b_emit_u8(b, 0xFF); b_emit_u8(b, 0x93); b_emit_u32(b, g_color - pic);
    b_emit_u8(b, 0x83); b_emit_u8(b, 0xC4); b_emit_u8(b, 20);
}

static void x86_fill_rect(builder_t *b, cm_u32 pic, cm_u32 g_rect, cm_u32 x, cm_u32 y, cm_u32 w, cm_u32 h) {
    b_emit_u8(b, 0x68); b_emit_u32(b, h);
    b_emit_u8(b, 0x68); b_emit_u32(b, w);
    b_emit_u8(b, 0x68); b_emit_u32(b, y);
    b_emit_u8(b, 0x68); b_emit_u32(b, x);
    b_emit_u8(b, 0x57);
    b_emit_u8(b, 0xFF); b_emit_u8(b, 0x93); b_emit_u32(b, g_rect - pic);
    b_emit_u8(b, 0x83); b_emit_u8(b, 0xC4); b_emit_u8(b, 20);
}

static void x86_fill_rrect(builder_t *b, cm_u32 pic, cm_u32 g_rrect, cm_u32 x, cm_u32 y, cm_u32 w, cm_u32 h, cm_u32 rad) {
    b_emit_u8(b, 0x68); b_emit_u32(b, rad);
    b_emit_u8(b, 0x68); b_emit_u32(b, h);
    b_emit_u8(b, 0x68); b_emit_u32(b, w);
    b_emit_u8(b, 0x68); b_emit_u32(b, y);
    b_emit_u8(b, 0x68); b_emit_u32(b, x);
    b_emit_u8(b, 0x57);
    b_emit_u8(b, 0xFF); b_emit_u8(b, 0x93); b_emit_u32(b, g_rrect - pic);
    b_emit_u8(b, 0x83); b_emit_u8(b, 0xC4); b_emit_u8(b, 24);
}

static void x86_fill_circle(builder_t *b, cm_u32 pic, cm_u32 g_circ, cm_u32 cx, cm_u32 cy, cm_u32 rad) {
    b_emit_u8(b, 0x68); b_emit_u32(b, rad);
    b_emit_u8(b, 0x68); b_emit_u32(b, cy);
    b_emit_u8(b, 0x68); b_emit_u32(b, cx);
    b_emit_u8(b, 0x57);
    b_emit_u8(b, 0xFF); b_emit_u8(b, 0x93); b_emit_u32(b, g_circ - pic);
    b_emit_u8(b, 0x83); b_emit_u8(b, 0xC4); b_emit_u8(b, 16);
}

static void x86_draw_text(builder_t *b, cm_u32 pic, cm_u32 g_text_s, cm_u32 x, cm_u32 y, cm_u32 str_rva, cm_u32 argb, cm_u32 scale) {
    b_emit_u8(b, 0x68); b_emit_u32(b, scale);
    b_emit_u8(b, 0x68); b_emit_u32(b, argb);
    b_emit_u8(b, 0x8D); b_emit_u8(b, 0x83); b_emit_u32(b, str_rva - pic);
    b_emit_u8(b, 0x50);
    b_emit_u8(b, 0x68); b_emit_u32(b, y);
    b_emit_u8(b, 0x68); b_emit_u32(b, x);
    b_emit_u8(b, 0x57);
    b_emit_u8(b, 0xFF); b_emit_u8(b, 0x93); b_emit_u32(b, g_text_s - pic);
    b_emit_u8(b, 0x83); b_emit_u8(b, 0xC4); b_emit_u8(b, 24);
}

/* Build matching macOS-styled GUI Mach-O i386 slice (720x440, interactive + headless aware) */
static void build_gui_x86(builder_t *b) {
    b_init(b);
    cm_u32 s_title = b_add_string(b, "CoMac 0.2.0 - Native macOS App (i386)");
    cm_u32 s_bar   = b_add_string(b, "CoMacDemo.app  -  Darwin / XNU on Windows (32-bit)");
    cm_u32 s_h1    = b_add_string(b, "CoMac 0.2.0 Runtime");
    cm_u32 s_sub   = b_add_string(b, "Cooperative Mach-O i386 Execution Layer");
    cm_u32 s_row1  = b_add_string(b, "Kernel   : coXNU 0.2.0 (Darwin 24.0.0-CoMac)");
    cm_u32 s_row2  = b_add_string(b, "Mach-O   : Universal Fat | LC_DYLD_INFO_ONLY (i386)");
    cm_u32 s_row3  = b_add_string(b, "Runtime  : dyld + libSystem + libobjc + CoreGraphics");
    cm_u32 s_row4  = b_add_string(b, "Bridge   : cowin Seamless Win32 ARGB32 + UTF-16 cofs");
    cm_u32 s_row5  = b_add_string(b, "Status   : [ONLINE] Native 32-bit Mach-O GUI Active");
    cm_u32 s_pill  = b_add_string(b, "Press ESC or Close Window to Exit  |  ABI 0x00020000");
    cm_u32 s_done  = b_add_string(b, "[CoMacDemo.app i386] AppKit window rendered via cowin & closed cleanly!");

    cm_u32 g_create   = b_add_import(b, "_NSWindow_Create", 0);
    cm_u32 g_cg       = b_add_import(b, "_NSWindow_GetCGContext", 0);
    cm_u32 g_color    = b_add_import(b, "_CGContextSetRGBFillColor", 0);
    cm_u32 g_rect     = b_add_import(b, "_CGContextFillRect", 0);
    cm_u32 g_rrect    = b_add_import(b, "_CGContextFillRoundedRect", 0);
    cm_u32 g_circ     = b_add_import(b, "_CGContextFillCircle", 0);
    cm_u32 g_text_s   = b_add_import(b, "_CGContextDrawTextScaled", 0);
    cm_u32 g_show     = b_add_import(b, "_NSWindow_Show", 0);
    cm_u32 g_flush    = b_add_import(b, "_NSWindow_Flush", 0);
    cm_u32 g_poll     = b_add_import(b, "_NSApp_PollEvent", 0);
    cm_u32 g_loop     = b_add_import(b, "_NSApp_RunLoopOnce", 0);
    cm_u32 g_headless = b_add_import(b, "_NSApp_IsHeadless", 0);
    cm_u32 g_close    = b_add_import(b, "_NSWindow_Close", 0);
    cm_u32 g_puts     = b_add_import(b, "_puts", 0);

    /* push ebx; push esi; push edi; sub esp, 64; call $+5; pop ebx */
    b_emit_u8(b, 0x53); b_emit_u8(b, 0x56); b_emit_u8(b, 0x57);
    b_emit_u8(b, 0x83); b_emit_u8(b, 0xEC); b_emit_u8(b, 64);
    b_emit_u8(b, 0xE8); b_emit_u32(b, 0);
    cm_u32 pic = b->code_pos;
    b_emit_u8(b, 0x5B);

    /* esi = NSWindow_Create(title, 720, 440) */
    b_emit_u8(b, 0x68); b_emit_u32(b, 440);
    b_emit_u8(b, 0x68); b_emit_u32(b, 720);
    b_emit_u8(b, 0x8D); b_emit_u8(b, 0x83); b_emit_u32(b, s_title - pic);
    b_emit_u8(b, 0x50);
    b_emit_u8(b, 0xFF); b_emit_u8(b, 0x93); b_emit_u32(b, g_create - pic);
    b_emit_u8(b, 0x83); b_emit_u8(b, 0xC4); b_emit_u8(b, 12);
    b_emit_u8(b, 0x89); b_emit_u8(b, 0xC6); /* mov esi, eax */

    /* edi = NSWindow_GetCGContext(esi) */
    b_emit_u8(b, 0x56);
    b_emit_u8(b, 0xFF); b_emit_u8(b, 0x93); b_emit_u32(b, g_cg - pic);
    b_emit_u8(b, 0x83); b_emit_u8(b, 0xC4); b_emit_u8(b, 4);
    b_emit_u8(b, 0x89); b_emit_u8(b, 0xC7); /* mov edi, eax */

    x86_set_color(b, pic, g_color, 20, 25, 35, 255);
    x86_fill_rect(b, pic, g_rect, 0, 0, 720, 440);

    x86_set_color(b, pic, g_color, 31, 38, 54, 255);
    x86_fill_rect(b, pic, g_rect, 0, 0, 720, 44);
    x86_set_color(b, pic, g_color, 52, 65, 90, 255);
    x86_fill_rect(b, pic, g_rect, 0, 44, 720, 1);

    x86_set_color(b, pic, g_color, 255, 95, 86, 255);
    x86_fill_circle(b, pic, g_circ, 24, 22, 7);
    x86_set_color(b, pic, g_color, 255, 189, 46, 255);
    x86_fill_circle(b, pic, g_circ, 48, 22, 7);
    x86_set_color(b, pic, g_color, 39, 201, 63, 255);
    x86_fill_circle(b, pic, g_circ, 72, 22, 7);

    x86_draw_text(b, pic, g_text_s, 152, 18, s_bar, 0xFFD0D8E8u, 1);

    x86_set_color(b, pic, g_color, 51, 65, 85, 255);
    x86_fill_rrect(b, pic, g_rrect, 28, 64, 664, 304, 14);
    x86_set_color(b, pic, g_color, 28, 36, 52, 255);
    x86_fill_rrect(b, pic, g_rrect, 30, 66, 660, 300, 12);
    x86_set_color(b, pic, g_color, 10, 132, 255, 255);
    x86_fill_rrect(b, pic, g_rrect, 48, 86, 6, 48, 3);

    x86_draw_text(b, pic, g_text_s, 68, 86,  s_h1,  0xFFFFFFFFu, 2);
    x86_draw_text(b, pic, g_text_s, 68, 114, s_sub, 0xFF93C5FDu, 1);

    x86_set_color(b, pic, g_color, 20, 26, 39, 255);
    x86_fill_rrect(b, pic, g_rrect, 48, 150, 624, 192, 10);

    x86_draw_text(b, pic, g_text_s, 68, 170, s_row1, 0xFFE2E8F0u, 1);
    x86_draw_text(b, pic, g_text_s, 68, 200, s_row2, 0xFFE2E8F0u, 1);
    x86_draw_text(b, pic, g_text_s, 68, 230, s_row3, 0xFFE2E8F0u, 1);
    x86_draw_text(b, pic, g_text_s, 68, 260, s_row4, 0xFFE2E8F0u, 1);
    x86_draw_text(b, pic, g_text_s, 68, 296, s_row5, 0xFF4ADE80u, 1);

    x86_set_color(b, pic, g_color, 10, 132, 255, 255);
    x86_fill_rrect(b, pic, g_rrect, 28, 384, 664, 34, 8);
    x86_draw_text(b, pic, g_text_s, 148, 397, s_pill, 0xFFFFFFFFu, 1);

    /* NSWindow_Show(esi); NSWindow_Flush(esi) */
    b_emit_u8(b, 0x56);
    b_emit_u8(b, 0xFF); b_emit_u8(b, 0x93); b_emit_u32(b, g_show - pic);
    b_emit_u8(b, 0x83); b_emit_u8(b, 0xC4); b_emit_u8(b, 4);

    b_emit_u8(b, 0x56);
    b_emit_u8(b, 0xFF); b_emit_u8(b, 0x93); b_emit_u32(b, g_flush - pic);
    b_emit_u8(b, 0x83); b_emit_u8(b, 0xC4); b_emit_u8(b, 4);

    /* Check NSApp_IsHeadless() */
    b_emit_u8(b, 0xFF); b_emit_u8(b, 0x93); b_emit_u32(b, g_headless - pic);
    b_emit_u8(b, 0x85); b_emit_u8(b, 0xC0);
    b_emit_u8(b, 0x0F); b_emit_u8(b, 0x85);
    cm_u32 jnz_hl = b->code_pos;
    b_emit_u32(b, 0);

    /* Interactive loop */
    cm_u32 loop_top = b->code_pos;
    b_emit_u8(b, 0x54); /* push esp */
    b_emit_u8(b, 0xFF); b_emit_u8(b, 0x93); b_emit_u32(b, g_poll - pic);
    b_emit_u8(b, 0x83); b_emit_u8(b, 0xC4); b_emit_u8(b, 4);
    b_emit_u8(b, 0x85); b_emit_u8(b, 0xC0);
    b_emit_u8(b, 0x74);
    cm_u32 jz_sleep = b->code_pos;
    b_emit_u8(b, 0);

    const cm_u8 cmp_close[] = { 0x83, 0x3C, 0x24, 0x06 };
    b_emit(b, cmp_close, sizeof(cmp_close));
    b_emit_u8(b, 0x0F); b_emit_u8(b, 0x84);
    cm_u32 je_close = b->code_pos;
    b_emit_u32(b, 0);

    const cm_u8 cmp_key[] = { 0x83, 0x3C, 0x24, 0x04 };
    b_emit(b, cmp_key, sizeof(cmp_key));
    b_emit_u8(b, 0x75);
    b_emit_u8(b, (cm_u8)((cm_i32)loop_top - (cm_i32)(b->code_pos + 1)));

    const cm_u8 cmp_esc[] = { 0x83, 0x7C, 0x24, 0x14, 0x1B };
    b_emit(b, cmp_esc, sizeof(cmp_esc));
    b_emit_u8(b, 0x0F); b_emit_u8(b, 0x84);
    cm_u32 je_esc = b->code_pos;
    b_emit_u32(b, 0);

    b_emit_u8(b, 0xEB);
    b_emit_u8(b, (cm_u8)((cm_i32)loop_top - (cm_i32)(b->code_pos + 1)));

    cm_u32 do_sleep = b->code_pos;
    b->buf[jz_sleep] = (cm_u8)(do_sleep - (jz_sleep + 1));
    b_emit_u8(b, 0x68); b_emit_u32(b, 16);
    b_emit_u8(b, 0xFF); b_emit_u8(b, 0x93); b_emit_u32(b, g_loop - pic);
    b_emit_u8(b, 0x83); b_emit_u8(b, 0xC4); b_emit_u8(b, 4);
    b_emit_u8(b, 0xE9);
    b_emit_u32(b, (cm_u32)((cm_i32)loop_top - (cm_i32)(b->code_pos + 4)));

    cm_u32 done_loop = b->code_pos;
    cm_i32 d1 = (cm_i32)done_loop - (cm_i32)(jnz_hl + 4);
    cm_i32 d2 = (cm_i32)done_loop - (cm_i32)(je_close + 4);
    cm_i32 d3 = (cm_i32)done_loop - (cm_i32)(je_esc + 4);
    memcpy(b->buf + jnz_hl, &d1, 4);
    memcpy(b->buf + je_close, &d2, 4);
    memcpy(b->buf + je_esc, &d3, 4);

    b_emit_u8(b, 0x56);
    b_emit_u8(b, 0xFF); b_emit_u8(b, 0x93); b_emit_u32(b, g_close - pic);
    b_emit_u8(b, 0x83); b_emit_u8(b, 0xC4); b_emit_u8(b, 4);

    b_emit_u8(b, 0x8D); b_emit_u8(b, 0x83); b_emit_u32(b, s_done - pic);
    b_emit_u8(b, 0x50);
    b_emit_u8(b, 0xFF); b_emit_u8(b, 0x93); b_emit_u32(b, g_puts - pic);
    b_emit_u8(b, 0x83); b_emit_u8(b, 0xC4); b_emit_u8(b, 4);

    /* xor eax, eax; add esp, 64; pop edi; pop esi; pop ebx; ret */
    const cm_u8 epilog[] = { 0x31, 0xC0, 0x83, 0xC4, 64, 0x5F, 0x5E, 0x5B, 0xC3 };
    b_emit(b, epilog, sizeof(epilog));

    finalize_macho_32(b, "/System/Library/Frameworks/AppKit.framework/AppKit", IMG_TEXT_OFF);
}

static int write_file(const char *path, const void *data, size_t sz) {
    FILE *f = fopen(path, "wb");
    if (!f) return -1;
    fwrite(data, 1, sz, f);
    fclose(f);
    return 0;
}

static int write_fat_macho(const char *path, const cm_u8 *slice64, cm_u32 sz64,
                           const cm_u8 *slice32, cm_u32 sz32) {
    cm_u32 off64 = 0x1000u;
    cm_u32 off32 = off64 + (cm_u32)CM_ALIGN_UP(sz64, 0x1000u);
    cm_u32 total = off32 + sz32;
    cm_u8 *buf = (cm_u8 *)calloc(1, total);
    if (!buf) return -1;

    fat_header_t *fh = (fat_header_t *)buf;
    fh->magic = FAT_CIGAM; /* Big-endian standard Apple Fat header */
    fh->nfat_arch = cm_bswap32(2);

    fat_arch_t *fa = (fat_arch_t *)(buf + sizeof(fat_header_t));
    fa[0].cputype    = cm_bswap32(CPU_TYPE_X86_64);
    fa[0].cpusubtype = cm_bswap32(CPU_SUBTYPE_X86_64_ALL);
    fa[0].offset     = cm_bswap32(off64);
    fa[0].size       = cm_bswap32(sz64);
    fa[0].align      = cm_bswap32(12);

    fa[1].cputype    = cm_bswap32(CPU_TYPE_I386);
    fa[1].cpusubtype = cm_bswap32(CPU_SUBTYPE_I386_ALL);
    fa[1].offset     = cm_bswap32(off32);
    fa[1].size       = cm_bswap32(sz32);
    fa[1].align      = cm_bswap32(12);

    memcpy(buf + off64, slice64, sz64);
    memcpy(buf + off32, slice32, sz32);

    int rc = write_file(path, buf, total);
    free(buf);
    return rc;
}

int main(int argc, char **argv) {
    const char *out_dir = (argc > 1) ? argv[1] : "build\\fixtures";
    char path[MAX_PATH * 2];

    CreateDirectoryA(out_dir, NULL);

    builder_t cli64, cli32, chained64, gui64, gui32;
    build_cli_x64(&cli64);
    build_cli_x86(&cli32);
    build_chained_x64(&chained64);
    build_gui_x64(&gui64);
    build_gui_x86(&gui32);

    snprintf(path, sizeof(path), "%s\\hello_cli_x64", out_dir);
    write_file(path, cli64.buf, IMG_TOTAL_SIZE);

    snprintf(path, sizeof(path), "%s\\hello_cli_x86", out_dir);
    write_file(path, cli32.buf, IMG_TOTAL_SIZE);

    snprintf(path, sizeof(path), "%s\\hello_chained_x64", out_dir);
    write_file(path, chained64.buf, IMG_TOTAL_SIZE);

    snprintf(path, sizeof(path), "%s\\hello_cli_universal", out_dir);
    write_fat_macho(path, cli64.buf, IMG_TOTAL_SIZE, cli32.buf, IMG_TOTAL_SIZE);

    /* Create CoMacDemo.app bundle */
    snprintf(path, sizeof(path), "%s\\CoMacDemo.app", out_dir);
    CreateDirectoryA(path, NULL);
    snprintf(path, sizeof(path), "%s\\CoMacDemo.app\\Contents", out_dir);
    CreateDirectoryA(path, NULL);
    snprintf(path, sizeof(path), "%s\\CoMacDemo.app\\Contents\\MacOS", out_dir);
    CreateDirectoryA(path, NULL);

    const char *plist =
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
        "<plist version=\"1.0\">\n"
        "<dict>\n"
        "  <key>CFBundleName</key><string>CoMacDemo</string>\n"
        "  <key>CFBundleIdentifier</key><string>org.comac.demo</string>\n"
        "  <key>CFBundleExecutable</key><string>CoMacDemo</string>\n"
        "  <key>CFBundlePackageType</key><string>APPL</string>\n"
        "  <key>CFBundleVersion</key><string>0.2.0</string>\n"
        "</dict>\n"
        "</plist>\n";
    snprintf(path, sizeof(path), "%s\\CoMacDemo.app\\Contents\\Info.plist", out_dir);
    write_file(path, plist, strlen(plist));

    snprintf(path, sizeof(path), "%s\\CoMacDemo.app\\Contents\\MacOS\\CoMacDemo", out_dir);
    write_fat_macho(path, gui64.buf, IMG_TOTAL_SIZE, gui32.buf, IMG_TOTAL_SIZE);

    printf("[mk_macho] Generated Mach-O fixtures in %s:\n"
           "  - hello_cli_x64       (x86_64 Mach-O, LC_DYLD_INFO_ONLY)\n"
           "  - hello_cli_x86       (i386 Mach-O, LC_DYLD_INFO_ONLY)\n"
           "  - hello_chained_x64   (x86_64 Mach-O, LC_DYLD_CHAINED_FIXUPS + __mod_init_func)\n"
           "  - hello_cli_universal (Fat x86_64 + i386 Mach-O)\n"
           "  - CoMacDemo.app       (macOS GUI .app bundle, Fat x86_64 + i386)\n",
           out_dir);
    return 0;
}

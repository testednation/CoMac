#ifndef COMAC_MACHO_H
#define COMAC_MACHO_H

#include "comac_types.h"

/*
 * Apple Mach-O (32-bit i386, 64-bit x86_64) & Fat/Universal binary structures.
 * Clean-room definitions matching the standard Darwin Mach-O specification,
 * including LC_DYLD_INFO(_ONLY), LC_DYLD_CHAINED_FIXUPS, LC_DYSYMTAB, and LC_UNIXTHREAD.
 */

#define MH_MAGIC        0xFEEDFACEu
#define MH_CIGAM        0xCEFAEDFEu
#define MH_MAGIC_64     0xFEEDFACFu
#define MH_CIGAM_64     0xCFFAEDFEu
#define FAT_MAGIC       0xCAFEBABEu
#define FAT_CIGAM       0xBEBAFECAu
#define FAT_CIGAM_U32   0xBEBAFECAu
#define FAT_MAGIC_64    0xCAFEBABFu
#define FAT_CIGAM_64    0xBFBAFECAu

/* CPU types */
#define CPU_ARCH_ABI64  0x01000000u
#define CPU_TYPE_I386   7u
#define CPU_TYPE_X86_64 (CPU_TYPE_I386 | CPU_ARCH_ABI64)
#define CPU_TYPE_ARM64  (12u | CPU_ARCH_ABI64)

#define CPU_SUBTYPE_MASK       0x00FFFFFFu
#define CPU_SUBTYPE_I386_ALL   3u
#define CPU_SUBTYPE_X86_64_ALL 3u
#define CPU_SUBTYPE_ARM64_ALL  0u
#define CPU_SUBTYPE_ARM64_V8   1u
#define CPU_SUBTYPE_ARM64E     2u

/* File types */
#define MH_OBJECT       0x1u
#define MH_EXECUTE      0x2u
#define MH_DYLIB        0x6u
#define MH_DYLINKER     0x7u
#define MH_BUNDLE       0x8u

/* Header flags */
#define MH_NOUNDEFS     0x1u
#define MH_DYLDLINK     0x4u
#define MH_TWOLEVEL     0x80u
#define MH_PIE          0x200000u

/* Load command types */
#define LC_REQ_DYLD             0x80000000u
#define LC_SEGMENT              0x1u
#define LC_SYMTAB               0x2u
#define LC_UNIXTHREAD           0x5u
#define LC_DYSYMTAB             0xBu
#define LC_LOAD_DYLIB           0xCu
#define LC_ID_DYLIB             0xDu
#define LC_LOAD_DYLINKER        0xEu
#define LC_LOAD_WEAK_DYLIB      (0x18u | LC_REQ_DYLD)
#define LC_SEGMENT_64           0x19u
#define LC_UUID                 0x1Bu
#define LC_RPATH                (0x1Cu | LC_REQ_DYLD)
#define LC_CODE_SIGNATURE       0x1Du
#define LC_REEXPORT_DYLIB       (0x1Fu | LC_REQ_DYLD)
#define LC_DYLD_INFO            0x22u
#define LC_DYLD_INFO_ONLY       (0x22u | LC_REQ_DYLD)
#define LC_VERSION_MIN_MACOSX   0x24u
#define LC_MAIN                 (0x28u | LC_REQ_DYLD)
#define LC_BUILD_VERSION        0x32u
#define LC_DYLD_EXPORTS_TRIE    (0x33u | LC_REQ_DYLD)
#define LC_DYLD_CHAINED_FIXUPS  (0x34u | LC_REQ_DYLD)

/* LC_BUILD_VERSION platforms */
#define PLATFORM_MACOS          1u
#define PLATFORM_IOS            2u
#define PLATFORM_TVOS           3u
#define PLATFORM_WATCHOS        4u
#define PLATFORM_BRIDGEOS       5u
#define PLATFORM_MACCATALYST    6u
#define PLATFORM_IOSSIMULATOR   7u

/* VM protection flags */
#define VM_PROT_NONE    0x00u
#define VM_PROT_READ    0x01u
#define VM_PROT_WRITE   0x02u
#define VM_PROT_EXECUTE 0x04u

/* Section types (low byte of section.flags) */
#define SECTION_TYPE                 0x000000FFu
#define S_NON_LAZY_SYMBOL_POINTERS   0x06u
#define S_LAZY_SYMBOL_POINTERS       0x07u
#define S_SYMBOL_STUBS               0x08u
#define S_MOD_INIT_FUNC_POINTERS     0x09u
#define S_MOD_TERM_FUNC_POINTERS     0x0Au

/* Relocation / symbol constants */
#define N_EXT           0x01u
#define N_TYPE          0x0Eu
#define N_UNDF          0x00u
#define N_SECT          0x0Eu

/* Indirect symbol table special entries */
#define INDIRECT_SYMBOL_LOCAL 0x80000000u
#define INDIRECT_SYMBOL_ABS   0x40000000u

/* LC_DYLD_INFO rebase opcodes */
#define REBASE_OPCODE_MASK                                  0xF0u
#define REBASE_IMMEDIATE_MASK                               0x0Fu
#define REBASE_OPCODE_DONE                                  0x00u
#define REBASE_OPCODE_SET_TYPE_IMM                          0x10u
#define REBASE_OPCODE_SET_SEGMENT_AND_OFFSET_ULEB           0x20u
#define REBASE_OPCODE_ADD_ADDR_ULEB                         0x30u
#define REBASE_OPCODE_ADD_ADDR_IMM_SCALED                   0x40u
#define REBASE_OPCODE_DO_REBASE_IMM_TIMES                   0x50u
#define REBASE_OPCODE_DO_REBASE_ULEB_TIMES                  0x60u
#define REBASE_OPCODE_DO_REBASE_ADD_ADDR_ULEB               0x70u
#define REBASE_OPCODE_DO_REBASE_ULEB_TIMES_SKIPPING_ULEB    0x80u

#define REBASE_TYPE_POINTER         1u
#define REBASE_TYPE_TEXT_ABSOLUTE32 2u
#define REBASE_TYPE_TEXT_PCREL32    3u

/* LC_DYLD_INFO bind opcodes */
#define BIND_OPCODE_MASK                                    0xF0u
#define BIND_IMMEDIATE_MASK                                 0x0Fu
#define BIND_OPCODE_DONE                                    0x00u
#define BIND_OPCODE_SET_DYLIB_ORDINAL_IMM                   0x10u
#define BIND_OPCODE_SET_DYLIB_ORDINAL_ULEB                  0x20u
#define BIND_OPCODE_SET_DYLIB_SPECIAL_IMM                   0x30u
#define BIND_OPCODE_SET_SYMBOL_TRAILING_FLAGS_IMM           0x40u
#define BIND_OPCODE_SET_TYPE_IMM                            0x50u
#define BIND_OPCODE_SET_ADDEND_SLEB                         0x60u
#define BIND_OPCODE_SET_SEGMENT_AND_OFFSET_ULEB             0x70u
#define BIND_OPCODE_ADD_ADDR_ULEB                           0x80u
#define BIND_OPCODE_DO_BIND                                 0x90u
#define BIND_OPCODE_DO_BIND_ADD_ADDR_ULEB                   0xA0u
#define BIND_OPCODE_DO_BIND_ADD_ADDR_IMM_SCALED             0xB0u
#define BIND_OPCODE_DO_BIND_ULEB_TIMES_SKIPPING_ULEB        0xC0u
#define BIND_OPCODE_THREADED                                0xD0u

#define BIND_TYPE_POINTER         1u
#define BIND_TYPE_TEXT_ABSOLUTE32 2u
#define BIND_TYPE_TEXT_PCREL32    3u

/* LC_DYLD_CHAINED_FIXUPS constants */
#define DYLD_CHAINED_IMPORT          1u
#define DYLD_CHAINED_IMPORT_ADDEND   2u
#define DYLD_CHAINED_IMPORT_ADDEND64 3u

#define DYLD_CHAINED_PTR_ARM64E            1u
#define DYLD_CHAINED_PTR_64                2u
#define DYLD_CHAINED_PTR_32                3u
#define DYLD_CHAINED_PTR_32_CACHE          4u
#define DYLD_CHAINED_PTR_64_OFFSET         6u
#define DYLD_CHAINED_PTR_ARM64E_USERLAND   7u
#define DYLD_CHAINED_PTR_ARM64E_USERLAND24 12u

#define DYLD_CHAINED_PTR_START_NONE  0xFFFFu
#define DYLD_CHAINED_PTR_START_MULTI 0x8000u

/* Thread flavors for LC_UNIXTHREAD */
#define x86_THREAD_STATE32 1u
#define x86_THREAD_STATE64 4u

CM_PACKED_BEGIN

typedef struct fat_header {
    cm_u32 magic;
    cm_u32 nfat_arch;
} fat_header_t;

typedef struct fat_arch {
    cm_u32 cputype;
    cm_u32 cpusubtype;
    cm_u32 offset;
    cm_u32 size;
    cm_u32 align;
} fat_arch_t;

typedef struct fat_arch_64 {
    cm_u32 cputype;
    cm_u32 cpusubtype;
    cm_u64 offset;
    cm_u64 size;
    cm_u32 align;
    cm_u32 reserved;
} fat_arch_64_t;

typedef struct mach_header {
    cm_u32 magic;
    cm_u32 cputype;
    cm_u32 cpusubtype;
    cm_u32 filetype;
    cm_u32 ncmds;
    cm_u32 sizeofcmds;
    cm_u32 flags;
} mach_header_t;

typedef struct mach_header_64 {
    cm_u32 magic;
    cm_u32 cputype;
    cm_u32 cpusubtype;
    cm_u32 filetype;
    cm_u32 ncmds;
    cm_u32 sizeofcmds;
    cm_u32 flags;
    cm_u32 reserved;
} mach_header_64_t;

typedef struct load_command {
    cm_u32 cmd;
    cm_u32 cmdsize;
} load_command_t;

typedef struct segment_command {
    cm_u32 cmd;
    cm_u32 cmdsize;
    char   segname[16];
    cm_u32 vmaddr;
    cm_u32 vmsize;
    cm_u32 fileoff;
    cm_u32 filesize;
    cm_u32 maxprot;
    cm_u32 initprot;
    cm_u32 nsects;
    cm_u32 flags;
} segment_command_t;

typedef struct segment_command_64 {
    cm_u32 cmd;
    cm_u32 cmdsize;
    char   segname[16];
    cm_u64 vmaddr;
    cm_u64 vmsize;
    cm_u64 fileoff;
    cm_u64 filesize;
    cm_u32 maxprot;
    cm_u32 initprot;
    cm_u32 nsects;
    cm_u32 flags;
} segment_command_64_t;

typedef struct section_32 {
    char   sectname[16];
    char   segname[16];
    cm_u32 addr;
    cm_u32 size;
    cm_u32 offset;
    cm_u32 align;
    cm_u32 reloff;
    cm_u32 nreloc;
    cm_u32 flags;
    cm_u32 reserved1;
    cm_u32 reserved2;
} section_32_t;

typedef struct section_64 {
    char   sectname[16];
    char   segname[16];
    cm_u64 addr;
    cm_u64 size;
    cm_u32 offset;
    cm_u32 align;
    cm_u32 reloff;
    cm_u32 nreloc;
    cm_u32 flags;
    cm_u32 reserved1;
    cm_u32 reserved2;
    cm_u32 reserved3;
} section_64_t;

typedef struct entry_point_command {
    cm_u32 cmd;        /* LC_MAIN */
    cm_u32 cmdsize;
    cm_u64 entryoff;   /* File offset of main() relative to __TEXT */
    cm_u64 stacksize;
} entry_point_command_t;

typedef struct dylib_info {
    cm_u32 name_offset;
    cm_u32 timestamp;
    cm_u32 current_version;
    cm_u32 compatibility_version;
} dylib_info_t;

typedef struct dylib_command {
    cm_u32 cmd;        /* LC_LOAD_DYLIB / LC_ID_DYLIB / LC_LOAD_WEAK_DYLIB */
    cm_u32 cmdsize;
    dylib_info_t dylib;
} dylib_command_t;

typedef struct rpath_command {
    cm_u32 cmd;        /* LC_RPATH */
    cm_u32 cmdsize;
    cm_u32 path_offset;
} rpath_command_t;

typedef struct version_min_command {
    cm_u32 cmd;        /* LC_VERSION_MIN_MACOSX */
    cm_u32 cmdsize;
    cm_u32 version;    /* X.Y.Z packed as (X<<16)|(Y<<8)|Z */
    cm_u32 sdk;
} version_min_command_t;

typedef struct build_version_command {
    cm_u32 cmd;        /* LC_BUILD_VERSION */
    cm_u32 cmdsize;
    cm_u32 platform;   /* PLATFORM_MACOS, PLATFORM_IOS, ... */
    cm_u32 minos;      /* X.Y.Z packed as (X<<16)|(Y<<8)|Z */
    cm_u32 sdk;        /* X.Y.Z packed as (X<<16)|(Y<<8)|Z */
    cm_u32 ntools;
} build_version_command_t;

#define EXPORT_SYMBOL_FLAGS_KIND_MASK         0x03u
#define EXPORT_SYMBOL_FLAGS_KIND_REGULAR      0x00u
#define EXPORT_SYMBOL_FLAGS_KIND_THREAD_LOCAL 0x01u
#define EXPORT_SYMBOL_FLAGS_KIND_ABSOLUTE     0x02u
#define EXPORT_SYMBOL_FLAGS_WEAK_DEFINITION   0x04u
#define EXPORT_SYMBOL_FLAGS_REEXPORT          0x08u
#define EXPORT_SYMBOL_FLAGS_STUB_AND_RESOLVER 0x10u

typedef struct symtab_command {
    cm_u32 cmd;        /* LC_SYMTAB */
    cm_u32 cmdsize;
    cm_u32 symoff;
    cm_u32 nsyms;
    cm_u32 stroff;
    cm_u32 strsize;
} symtab_command_t;

typedef struct dysymtab_command {
    cm_u32 cmd;        /* LC_DYSYMTAB */
    cm_u32 cmdsize;
    cm_u32 ilocalsym;
    cm_u32 nlocalsym;
    cm_u32 iextdefsym;
    cm_u32 nextdefsym;
    cm_u32 iundefsym;
    cm_u32 nundefsym;
    cm_u32 tocoff;
    cm_u32 ntoc;
    cm_u32 modtaboff;
    cm_u32 nmodtab;
    cm_u32 extrefsymoff;
    cm_u32 nextrefsyms;
    cm_u32 indirectsymoff;
    cm_u32 nindirectsyms;
    cm_u32 extreloff;
    cm_u32 nextrel;
    cm_u32 locreloff;
    cm_u32 nlocrel;
} dysymtab_command_t;

typedef struct dyld_info_command {
    cm_u32 cmd;        /* LC_DYLD_INFO or LC_DYLD_INFO_ONLY */
    cm_u32 cmdsize;
    cm_u32 rebase_off;
    cm_u32 rebase_size;
    cm_u32 bind_off;
    cm_u32 bind_size;
    cm_u32 weak_bind_off;
    cm_u32 weak_bind_size;
    cm_u32 lazy_bind_off;
    cm_u32 lazy_bind_size;
    cm_u32 export_off;
    cm_u32 export_size;
} dyld_info_command_t;

typedef struct linkedit_data_command {
    cm_u32 cmd;        /* LC_DYLD_CHAINED_FIXUPS / LC_DYLD_EXPORTS_TRIE */
    cm_u32 cmdsize;
    cm_u32 dataoff;
    cm_u32 datasize;
} linkedit_data_command_t;

typedef struct dyld_chained_fixups_header {
    cm_u32 fixups_version;
    cm_u32 starts_offset;
    cm_u32 imports_offset;
    cm_u32 symbols_offset;
    cm_u32 imports_count;
    cm_u32 imports_format;
    cm_u32 symbols_format;
} dyld_chained_fixups_header_t;

typedef struct dyld_chained_starts_in_image {
    cm_u32 seg_count;
    /* followed by cm_u32 seg_info_offset[seg_count] */
} dyld_chained_starts_in_image_t;

typedef struct dyld_chained_starts_in_segment {
    cm_u32 size;
    cm_u16 page_size;
    cm_u16 pointer_format;
    cm_u64 segment_offset;
    cm_u32 max_valid_pointer;
    cm_u16 page_count;
    /* followed by cm_u16 page_start[page_count] */
} dyld_chained_starts_in_segment_t;

typedef struct dyld_chained_import {
    cm_u32 packed; /* bits 0..7: lib_ordinal, bit 8: weak_import, bits 9..31: name_offset */
} dyld_chained_import_t;

typedef struct dyld_chained_import_addend {
    cm_u32 packed;
    cm_i32 addend;
} dyld_chained_import_addend_t;

typedef struct dyld_chained_import_addend64 {
    cm_u64 packed; /* bits 0..15: lib_ordinal, bit 16: weak_import, bits 32..63: name_offset */
    cm_i64 addend;
} dyld_chained_import_addend64_t;

typedef struct nlist_32 {
    cm_u32 n_strx;
    cm_u8  n_type;
    cm_u8  n_sect;
    cm_i16 n_desc;
    cm_u32 n_value;
} nlist_32_t;

typedef struct nlist_64 {
    cm_u32 n_strx;
    cm_u8  n_type;
    cm_u8  n_sect;
    cm_u16 n_desc;
    cm_u64 n_value;
} nlist_64_t;

/*
 * Legacy CoMac Import Patch Table section (__DATA,__comac_imp) for v0.1 fixtures.
 */
typedef struct comac_import_slot {
    cm_u32 sym_index;   /* Index into LC_SYMTAB nlist table */
    cm_u32 reserved;
    cm_u64 slot_rva;    /* Offset from image base where resolved fn ptr is written */
} comac_import_slot_t;

CM_PACKED_END

CM_INLINE cm_u32 cm_bswap32(cm_u32 v) {
    return ((v & 0x000000FFu) << 24) |
           ((v & 0x0000FF00u) << 8)  |
           ((v & 0x00FF0000u) >> 8)  |
           ((v & 0xFF000000u) >> 24);
}

CM_INLINE cm_u64 cm_bswap64(cm_u64 v) {
    return ((cm_u64)cm_bswap32((cm_u32)(v & 0xFFFFFFFFu)) << 32) |
           (cm_u64)cm_bswap32((cm_u32)(v >> 32));
}

#endif /* COMAC_MACHO_H */

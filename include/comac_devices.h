#ifndef COMAC_DEVICES_H
#define COMAC_DEVICES_H

#include "comac_types.h"

/*
 * Cooperative Paravirtual Device Protocols:
 *   1. cofs    - Cooperative Host Filesystem (Darwin POSIX paths <-> Win32 UTF-16 FS)
 *   2. cowin   - Seamless Per-Window Cooperative Surface Bridge (ARGB32 -> Win32 HWND)
 *   3. coinput - Cooperative Mouse/Keyboard/Window Event Ring (Win32 -> coXNU/AppKit)
 */

#define COMAC_MAX_PATH        512
#define COMAC_MAX_TITLE       256
#define COMAC_MAX_WINDOWS     64
#define COMAC_INPUT_RING_SIZE 256

/* ===================== 1. cofs (Host Filesystem) ===================== */

typedef enum cofs_op {
    COFS_OP_OPEN      = 1,
    COFS_OP_CLOSE     = 2,
    COFS_OP_READ      = 3,
    COFS_OP_WRITE     = 4,
    COFS_OP_STAT      = 5,
    COFS_OP_LSEEK     = 6,
    COFS_OP_MKDIR     = 7,
    COFS_OP_UNLINK    = 8,
    COFS_OP_GETCWD    = 9,
    COFS_OP_RENAME    = 10,
    COFS_OP_RMDIR     = 11,
    COFS_OP_FTRUNCATE = 12,
    COFS_OP_FSTAT     = 13,
    COFS_OP_CHDIR     = 14,
    COFS_OP_READDIR   = 15
} cofs_op_t;

/* Darwin open(2) flags subset (matching XNU sys/fcntl.h) */
#define COFS_O_ACCMODE   0x0003u
#define COFS_O_RDONLY    0x0000u
#define COFS_O_WRONLY    0x0001u
#define COFS_O_RDWR      0x0002u
#define COFS_O_APPEND    0x0008u
#define COFS_O_CREAT     0x0200u
#define COFS_O_TRUNC     0x0400u
#define COFS_O_EXCL      0x0800u
#define COFS_O_DIRECTORY 0x100000u

typedef struct cofs_stat {
    cm_u64 size;
    cm_u32 mode;
    cm_u32 is_dir;
    cm_u64 mtime_sec;
    cm_u64 atime_sec;
    cm_u64 ctime_sec;
    cm_u64 ino;
} cofs_stat_t;

typedef struct cofs_req {
    cm_u32 op;             /* cofs_op_t */
    cm_i32 fd;
    cm_u32 flags;
    cm_u32 mode;
    cm_i64 offset;
    cm_u32 whence;
    cm_u32 length;
    cm_u64 buf_ptr;        /* Pointer to guest/host buffer */
    char   path[COMAC_MAX_PATH];
    char   path2[COMAC_MAX_PATH]; /* Destination path for rename */
    cofs_stat_t st;
    cm_i32 darwin_errno;   /* Mapped positive Darwin errno on failure */
    cm_i64 result;
} cofs_req_t;

/* ===================== 2. cowin (Seamless Win32 Window Bridge) ===================== */

typedef enum cowin_op {
    COWIN_OP_CREATE        = 1, /* Create native Win32 HWND + ARGB32 shared surface */
    COWIN_OP_DESTROY       = 2, /* Destroy Win32 HWND and release surface */
    COWIN_OP_PRESENT       = 3, /* Present dirty rect (or full surface) to HWND */
    COWIN_OP_SET_TITLE     = 4, /* Update HWND window title (UTF-8) */
    COWIN_OP_SHOW          = 5, /* Show/hide HWND */
    COWIN_OP_RESIZE        = 6, /* Resize HWND + reallocate shared surface */
    COWIN_OP_PUMP_MESSAGES = 7, /* Pump Win32 message loop (non-blocking) */
    COWIN_OP_SCREENSHOT    = 8  /* Export window ARGB32 surface to PNG/BMP file */
} cowin_op_t;

typedef struct cowin_req {
    cm_u32 op;             /* cowin_op_t */
    cm_u32 window_id;      /* Assigned by host on CREATE */
    cm_i32 x;
    cm_i32 y;
    cm_u32 width;
    cm_u32 height;
    cm_u32 visible;
    cm_u32 dirty_x;
    cm_u32 dirty_y;
    cm_u32 dirty_w;
    cm_u32 dirty_h;
    cm_u64 surface_ptr;    /* Out: pointer to ARGB32 pixel buffer (width*height*4) */
    cm_u32 stride_bytes;   /* Out: bytes per row */
    cm_u32 flags;
    char   title[COMAC_MAX_TITLE];
    cm_i64 result;
} cowin_req_t;

/* ===================== 3. coinput (Input & Window Event Ring) ===================== */

typedef enum coinput_type {
    COINPUT_NONE          = 0,
    COINPUT_MOUSE_MOVE    = 1,
    COINPUT_MOUSE_DOWN    = 2,
    COINPUT_MOUSE_UP      = 3,
    COINPUT_KEY_DOWN      = 4,
    COINPUT_KEY_UP        = 5,
    COINPUT_WINDOW_CLOSE  = 6,
    COINPUT_WINDOW_RESIZE = 7,
    COINPUT_WINDOW_PAINT  = 8,
    COINPUT_MOUSE_WHEEL   = 9,
    COINPUT_CHAR          = 10
} coinput_type_t;

#define COMAC_MOD_SHIFT 0x01u
#define COMAC_MOD_CTRL  0x02u
#define COMAC_MOD_ALT   0x04u
#define COMAC_MOD_CMD   0x08u

typedef struct coinput_event {
    cm_u32 type;           /* coinput_type_t */
    cm_u32 window_id;
    cm_i32 x;
    cm_i32 y;
    cm_u32 button;         /* 0=left, 1=right, 2=middle */
    cm_u32 keycode;        /* Virtual key / UTF-32 codepoint for COINPUT_CHAR */
    cm_u32 modifiers;      /* COMAC_MOD_* bitmask */
    cm_i32 wheel_delta;    /* Scroll delta for COINPUT_MOUSE_WHEEL */
    cm_u64 timestamp_ns;
} coinput_event_t;

#endif /* COMAC_DEVICES_H */

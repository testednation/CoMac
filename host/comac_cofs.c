/*
 * CoMac `cofs` Host Filesystem Bridge (Windows Win32 UTF-16) (v0.2.0)
 *
 * Fixes & enhancements in v0.2.0:
 *   - Full UTF-8 <-> UTF-16 conversion using *W Win32 APIs (supports non-ASCII filenames)
 *   - Fixes "/tmp" OOB read bug and eliminates hardcoded "C:\Users\" drive assumption
 *   - Real POSIX O_APPEND behavior (seeks to FILE_END on every write)
 *   - Real FILETIME -> Unix mtime/atime/ctime conversion in STAT / FSTAT
 *   - Maps Win32 GetLastError() to genuine Darwin errno values
 *   - Implements GETCWD, CHDIR, RENAME, RMDIR, FTRUNCATE, FSTAT, and O_EXCL
 */

#include "comac_host.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define COFS_MAX_HANDLES 64
#define COFS_WPATH_CAP   1024

static HANDLE g_handles[COFS_MAX_HANDLES];
static int    g_used[COFS_MAX_HANDLES];
static int    g_append[COFS_MAX_HANDLES];

void comac_cofs_init(void) {
    memset(g_handles, 0, sizeof(g_handles));
    memset(g_used, 0, sizeof(g_used));
    memset(g_append, 0, sizeof(g_append));
}

void comac_cofs_shutdown(void) {
    for (int i = 0; i < COFS_MAX_HANDLES; ++i) {
        if (g_used[i] && g_handles[i] != INVALID_HANDLE_VALUE) {
            CloseHandle(g_handles[i]);
            g_used[i] = 0;
            g_append[i] = 0;
        }
    }
}

static cm_i32 win32_err_to_darwin(DWORD err) {
    switch (err) {
        case ERROR_FILE_NOT_FOUND:
        case ERROR_PATH_NOT_FOUND:
        case ERROR_INVALID_DRIVE:      return DARWIN_ENOENT;
        case ERROR_ACCESS_DENIED:
        case ERROR_SHARING_VIOLATION:  return DARWIN_EACCES;
        case ERROR_FILE_EXISTS:
        case ERROR_ALREADY_EXISTS:     return DARWIN_EEXIST;
        case ERROR_DIRECTORY:          return DARWIN_ENOTDIR;
        case ERROR_DIR_NOT_EMPTY:      return DARWIN_ENOTEMPTY;
        case ERROR_TOO_MANY_OPEN_FILES:return DARWIN_EMFILE;
        case ERROR_FILENAME_EXCED_RANGE: return DARWIN_ENAMETOOLONG;
        case ERROR_DISK_FULL:          return DARWIN_ENOSPC;
        case ERROR_WRITE_PROTECT:      return DARWIN_EROFS;
        case ERROR_NOT_SAME_DEVICE:    return DARWIN_EXDEV;
        case ERROR_INVALID_HANDLE:     return DARWIN_EBADF;
        case ERROR_INVALID_PARAMETER:  return DARWIN_EINVAL;
        default:                       return DARWIN_EIO;
    }
}

static cm_u64 filetime_to_unix_sec(FILETIME ft) {
    ULARGE_INTEGER ui;
    ui.LowPart = ft.dwLowDateTime;
    ui.HighPart = ft.dwHighDateTime;
    const cm_u64 EPOCH_DIFF = 116444736000000000ull;
    if (ui.QuadPart <= EPOCH_DIFF) return 0;
    return (ui.QuadPart - EPOCH_DIFF) / 10000000ull;
}

static void utf8_to_wide(const char *src, wchar_t *dst, int dst_chars) {
    if (!src || !dst || dst_chars <= 0) return;
    int n = MultiByteToWideChar(CP_UTF8, 0, src, -1, dst, dst_chars);
    if (n <= 0) {
        dst[0] = L'\0';
    }
}

static void translate_darwin_path_w(const char *darwin_path, wchar_t *win_path, size_t win_cap) {
    if (!darwin_path || !win_path || win_cap == 0) return;
    win_path[0] = L'\0';

    char utf8_buf[COMAC_MAX_PATH * 2];
    utf8_buf[0] = '\0';

    if (strncmp(darwin_path, "/tmp/", 5) == 0 || strcmp(darwin_path, "/tmp") == 0) {
        wchar_t wtmp[MAX_PATH] = {0};
        DWORD n = GetTempPathW(MAX_PATH, wtmp);
        const char *rest = (darwin_path[4] == '/') ? (darwin_path + 5) : "";
        if (n > 0 && n < MAX_PATH) {
            char tmp_u8[MAX_PATH * 3] = {0};
            WideCharToMultiByte(CP_UTF8, 0, wtmp, -1, tmp_u8, (int)sizeof(tmp_u8), NULL, NULL);
            snprintf(utf8_buf, sizeof(utf8_buf), "%s%s", tmp_u8, rest);
        } else {
            const char *sysdrv = getenv("SystemDrive");
            snprintf(utf8_buf, sizeof(utf8_buf), "%s\\Temp\\%s",
                     (sysdrv && sysdrv[0]) ? sysdrv : "C:", rest);
        }
    } else if (strncmp(darwin_path, "/Users/", 7) == 0 || strcmp(darwin_path, "/Users") == 0) {
        const char *sysdrv = getenv("SystemDrive");
        const char *rest = (darwin_path[6] == '/') ? (darwin_path + 7) : "";
        snprintf(utf8_buf, sizeof(utf8_buf), "%s\\Users\\%s",
                 (sysdrv && sysdrv[0]) ? sysdrv : "C:", rest);
    } else if (darwin_path[0] == '/' &&
               ((darwin_path[1] >= 'a' && darwin_path[1] <= 'z') ||
                (darwin_path[1] >= 'A' && darwin_path[1] <= 'Z')) &&
               (darwin_path[2] == '/' || darwin_path[2] == '\0')) {
        /* /c/foo -> C:\foo */
        const char *rest = (darwin_path[2] == '/') ? (darwin_path + 3) : "";
        snprintf(utf8_buf, sizeof(utf8_buf), "%c:\\%s", darwin_path[1], rest);
    } else {
        strncpy(utf8_buf, darwin_path, sizeof(utf8_buf) - 1);
        utf8_buf[sizeof(utf8_buf) - 1] = '\0';
    }

    for (char *p = utf8_buf; *p; ++p) {
        if (*p == '/') *p = '\\';
    }
    utf8_to_wide(utf8_buf, win_path, (int)win_cap);
}

cm_i64 comac_cofs_handle(cofs_req_t *req) {
    if (!req) return CM_ERR_INVAL;
    wchar_t wpath[COFS_WPATH_CAP];
    wchar_t wpath2[COFS_WPATH_CAP];
    req->darwin_errno = 0;

    switch (req->op) {
        case COFS_OP_OPEN: {
            int slot = -1;
            for (int i = 0; i < COFS_MAX_HANDLES; ++i) {
                if (!g_used[i]) { slot = i; break; }
            }
            if (slot < 0) {
                req->darwin_errno = DARWIN_EMFILE;
                req->result = -1;
                return CM_ERR_NOMEM;
            }

            translate_darwin_path_w(req->path, wpath, COFS_WPATH_CAP);
            cm_u32 acc = req->flags & COFS_O_ACCMODE;
            DWORD access = GENERIC_READ;
            if (acc == COFS_O_RDWR) access = GENERIC_READ | GENERIC_WRITE;
            else if (acc == COFS_O_WRONLY) access = GENERIC_WRITE;

            DWORD disp = OPEN_EXISTING;
            if ((req->flags & COFS_O_CREAT) && (req->flags & COFS_O_EXCL)) disp = CREATE_NEW;
            else if ((req->flags & COFS_O_CREAT) && (req->flags & COFS_O_TRUNC)) disp = CREATE_ALWAYS;
            else if (req->flags & COFS_O_CREAT) disp = OPEN_ALWAYS;
            else if (req->flags & COFS_O_TRUNC) disp = TRUNCATE_EXISTING;

            HANDLE h = CreateFileW(wpath, access,
                                   FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                   NULL, disp, FILE_ATTRIBUTE_NORMAL, NULL);
            if (h == INVALID_HANDLE_VALUE) {
                req->darwin_errno = win32_err_to_darwin(GetLastError());
                req->result = -1;
                return CM_ERR_NOENT;
            }
            g_handles[slot] = h;
            g_used[slot] = 1;
            g_append[slot] = (req->flags & COFS_O_APPEND) ? 1 : 0;
            if (g_append[slot]) {
                LARGE_INTEGER z = {0};
                SetFilePointerEx(h, z, NULL, FILE_END);
            }
            req->result = slot;
            return CM_OK;
        }

        case COFS_OP_CLOSE:
            if (req->fd < 0 || req->fd >= COFS_MAX_HANDLES || !g_used[req->fd]) {
                req->darwin_errno = DARWIN_EBADF;
                req->result = -1;
                return CM_ERR_INVAL;
            }
            CloseHandle(g_handles[req->fd]);
            g_used[req->fd] = 0;
            g_append[req->fd] = 0;
            req->result = 0;
            return CM_OK;

        case COFS_OP_READ: {
            if (req->fd < 0 || req->fd >= COFS_MAX_HANDLES || !g_used[req->fd]) {
                req->darwin_errno = DARWIN_EBADF;
                req->result = -1;
                return CM_ERR_INVAL;
            }
            DWORD got = 0;
            if (!ReadFile(g_handles[req->fd], (void *)(cm_usize)req->buf_ptr, req->length, &got, NULL)) {
                req->darwin_errno = win32_err_to_darwin(GetLastError());
                req->result = -1;
                return CM_ERR_IO;
            }
            req->result = (cm_i64)got;
            return CM_OK;
        }

        case COFS_OP_WRITE: {
            if (req->fd < 0 || req->fd >= COFS_MAX_HANDLES || !g_used[req->fd]) {
                req->darwin_errno = DARWIN_EBADF;
                req->result = -1;
                return CM_ERR_INVAL;
            }
            if (g_append[req->fd]) {
                LARGE_INTEGER z = {0};
                SetFilePointerEx(g_handles[req->fd], z, NULL, FILE_END);
            }
            DWORD wrote = 0;
            if (!WriteFile(g_handles[req->fd], (const void *)(cm_usize)req->buf_ptr, req->length, &wrote, NULL)) {
                req->darwin_errno = win32_err_to_darwin(GetLastError());
                req->result = -1;
                return CM_ERR_IO;
            }
            req->result = (cm_i64)wrote;
            return CM_OK;
        }

        case COFS_OP_LSEEK: {
            if (req->fd < 0 || req->fd >= COFS_MAX_HANDLES || !g_used[req->fd]) {
                req->darwin_errno = DARWIN_EBADF;
                req->result = -1;
                return CM_ERR_INVAL;
            }
            LARGE_INTEGER li, out;
            li.QuadPart = req->offset;
            DWORD method = (req->whence == 1) ? FILE_CURRENT :
                           (req->whence == 2) ? FILE_END : FILE_BEGIN;
            if (!SetFilePointerEx(g_handles[req->fd], li, &out, method)) {
                req->darwin_errno = win32_err_to_darwin(GetLastError());
                req->result = -1;
                return CM_ERR_IO;
            }
            req->result = (cm_i64)out.QuadPart;
            return CM_OK;
        }

        case COFS_OP_STAT: {
            translate_darwin_path_w(req->path, wpath, COFS_WPATH_CAP);
            WIN32_FILE_ATTRIBUTE_DATA fad;
            if (!GetFileAttributesExW(wpath, GetFileExInfoStandard, &fad)) {
                req->darwin_errno = win32_err_to_darwin(GetLastError());
                req->result = -1;
                return CM_ERR_NOENT;
            }
            req->st.size = ((cm_u64)fad.nFileSizeHigh << 32) | fad.nFileSizeLow;
            req->st.is_dir = (fad.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) ? 1u : 0u;
            req->st.mode = req->st.is_dir ? 0040755u : 0100644u;
            req->st.mtime_sec = filetime_to_unix_sec(fad.ftLastWriteTime);
            req->st.atime_sec = filetime_to_unix_sec(fad.ftLastAccessTime);
            req->st.ctime_sec = filetime_to_unix_sec(fad.ftCreationTime);
            req->st.ino = 1;
            req->result = 0;
            return CM_OK;
        }

        case COFS_OP_FSTAT: {
            if (req->fd < 0 || req->fd >= COFS_MAX_HANDLES || !g_used[req->fd]) {
                req->darwin_errno = DARWIN_EBADF;
                req->result = -1;
                return CM_ERR_INVAL;
            }
            BY_HANDLE_FILE_INFORMATION bhfi;
            if (!GetFileInformationByHandle(g_handles[req->fd], &bhfi)) {
                req->darwin_errno = win32_err_to_darwin(GetLastError());
                req->result = -1;
                return CM_ERR_IO;
            }
            req->st.size = ((cm_u64)bhfi.nFileSizeHigh << 32) | bhfi.nFileSizeLow;
            req->st.is_dir = (bhfi.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) ? 1u : 0u;
            req->st.mode = req->st.is_dir ? 0040755u : 0100644u;
            req->st.mtime_sec = filetime_to_unix_sec(bhfi.ftLastWriteTime);
            req->st.atime_sec = filetime_to_unix_sec(bhfi.ftLastAccessTime);
            req->st.ctime_sec = filetime_to_unix_sec(bhfi.ftCreationTime);
            req->st.ino = ((cm_u64)bhfi.nFileIndexHigh << 32) | bhfi.nFileIndexLow;
            req->result = 0;
            return CM_OK;
        }

        case COFS_OP_MKDIR:
            translate_darwin_path_w(req->path, wpath, COFS_WPATH_CAP);
            if (!CreateDirectoryW(wpath, NULL)) {
                req->darwin_errno = win32_err_to_darwin(GetLastError());
                req->result = -1;
                return CM_ERR_IO;
            }
            req->result = 0;
            return CM_OK;

        case COFS_OP_RMDIR:
            translate_darwin_path_w(req->path, wpath, COFS_WPATH_CAP);
            if (!RemoveDirectoryW(wpath)) {
                req->darwin_errno = win32_err_to_darwin(GetLastError());
                req->result = -1;
                return CM_ERR_IO;
            }
            req->result = 0;
            return CM_OK;

        case COFS_OP_UNLINK:
            translate_darwin_path_w(req->path, wpath, COFS_WPATH_CAP);
            if (!DeleteFileW(wpath)) {
                req->darwin_errno = win32_err_to_darwin(GetLastError());
                req->result = -1;
                return CM_ERR_NOENT;
            }
            req->result = 0;
            return CM_OK;

        case COFS_OP_RENAME:
            translate_darwin_path_w(req->path, wpath, COFS_WPATH_CAP);
            translate_darwin_path_w(req->path2, wpath2, COFS_WPATH_CAP);
            if (!MoveFileExW(wpath, wpath2, MOVEFILE_REPLACE_EXISTING)) {
                req->darwin_errno = win32_err_to_darwin(GetLastError());
                req->result = -1;
                return CM_ERR_IO;
            }
            req->result = 0;
            return CM_OK;

        case COFS_OP_FTRUNCATE: {
            if (req->fd < 0 || req->fd >= COFS_MAX_HANDLES || !g_used[req->fd]) {
                req->darwin_errno = DARWIN_EBADF;
                req->result = -1;
                return CM_ERR_INVAL;
            }
            LARGE_INTEGER cur = {0}, pos, z = {0};
            SetFilePointerEx(g_handles[req->fd], z, &cur, FILE_CURRENT);
            pos.QuadPart = req->offset;
            if (!SetFilePointerEx(g_handles[req->fd], pos, NULL, FILE_BEGIN) ||
                !SetEndOfFile(g_handles[req->fd])) {
                req->darwin_errno = win32_err_to_darwin(GetLastError());
                SetFilePointerEx(g_handles[req->fd], cur, NULL, FILE_BEGIN);
                req->result = -1;
                return CM_ERR_IO;
            }
            SetFilePointerEx(g_handles[req->fd], cur, NULL, FILE_BEGIN);
            req->result = 0;
            return CM_OK;
        }

        case COFS_OP_GETCWD: {
            wchar_t wcur[COFS_WPATH_CAP];
            DWORD n = GetCurrentDirectoryW(COFS_WPATH_CAP, wcur);
            if (n == 0 || n >= COFS_WPATH_CAP) {
                req->darwin_errno = DARWIN_EIO;
                req->result = -1;
                return CM_ERR_IO;
            }
            char u8[COMAC_MAX_PATH * 2];
            int ulen = WideCharToMultiByte(CP_UTF8, 0, wcur, -1, u8, (int)sizeof(u8), NULL, NULL);
            if (ulen <= 0 || (cm_u32)ulen > req->length) {
                req->darwin_errno = DARWIN_ERANGE;
                req->result = -1;
                return CM_ERR_OVERFLOW;
            }
            for (char *p = u8; *p; ++p) {
                if (*p == '\\') *p = '/';
            }
            memcpy((void *)(cm_usize)req->buf_ptr, u8, (size_t)ulen);
            req->result = 0;
            return CM_OK;
        }

        case COFS_OP_CHDIR:
            translate_darwin_path_w(req->path, wpath, COFS_WPATH_CAP);
            if (!SetCurrentDirectoryW(wpath)) {
                req->darwin_errno = win32_err_to_darwin(GetLastError());
                req->result = -1;
                return CM_ERR_NOENT;
            }
            req->result = 0;
            return CM_OK;

        default:
            req->darwin_errno = DARWIN_ENOSYS;
            req->result = -1;
            return CM_ERR_NOSYS;
    }
}

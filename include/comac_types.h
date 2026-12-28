#ifndef COMAC_TYPES_H
#define COMAC_TYPES_H

/*
 * Freestanding C11 fixed-width integer types and compiler macros.
 * Shared across:
 *   - Windows Ring-0 driver (comac.sys, WDK)
 *   - Cooperative Darwin/XNU guest kernel (coXNU)
 *   - Host daemon & CLI (comac.exe)
 *   - Clean-room Darwin runtime shims
 */

#if defined(_KERNEL_MODE)
#include <ntddk.h>
typedef UINT8  cm_u8;
typedef UINT16 cm_u16;
typedef UINT32 cm_u32;
typedef UINT64 cm_u64;
typedef INT8   cm_i8;
typedef INT16  cm_i16;
typedef INT32  cm_i32;
typedef INT64  cm_i64;
typedef ULONG_PTR cm_usize;
typedef LONG_PTR  cm_isize;
#else
#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
typedef uint8_t   cm_u8;
typedef uint16_t  cm_u16;
typedef uint32_t  cm_u32;
typedef uint64_t  cm_u64;
typedef int8_t    cm_i8;
typedef int16_t   cm_i16;
typedef int32_t   cm_i32;
typedef int64_t   cm_i64;
typedef uintptr_t cm_usize;
typedef intptr_t  cm_isize;
#endif

#if defined(_MSC_VER)
#define CM_PACKED_BEGIN __pragma(pack(push, 1))
#define CM_PACKED_END   __pragma(pack(pop))
#define CM_ALIGN(n)     __declspec(align(n))
#define CM_INLINE       static __inline
#else
#define CM_PACKED_BEGIN _Pragma("pack(push, 1)")
#define CM_PACKED_END   _Pragma("pack(pop)")
#define CM_ALIGN(n)     __attribute__((aligned(n)))
#define CM_INLINE       static inline
#endif

#define CM_PAGE_SIZE    4096u
#define CM_PAGE_MASK    (~(cm_u64)(CM_PAGE_SIZE - 1u))
#define CM_ALIGN_UP(v, a) (((v) + ((a) - 1u)) & ~((a) - 1u))

#define CM_OK            0
#define CM_ERR_INVAL    -1
#define CM_ERR_NOMEM    -2
#define CM_ERR_NOENT    -3
#define CM_ERR_IO       -4
#define CM_ERR_NOSYS    -5
#define CM_ERR_BADFMT   -6
#define CM_ERR_BUSY     -7
#define CM_ERR_PERM     -8
#define CM_ERR_OVERFLOW -9

#define CM_ARRAY_LEN(a) (sizeof(a) / sizeof((a)[0]))

#endif /* COMAC_TYPES_H */

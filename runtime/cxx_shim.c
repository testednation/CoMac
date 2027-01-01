/*
 * Clean-Room Objective-C Blocks, Block-Based GCD & C++ / Itanium ABI Runtime (v0.5.0)
 *
 * Implements:
 *   - Apple Blocks ABI (_NSConcreteStackBlock, _NSConcreteGlobalBlock, _NSConcreteMallocBlock,
 *     _Block_copy, _Block_release, _Block_object_assign, _Block_object_dispose with __block byref)
 *   - Block-based GCD (dispatch_async, dispatch_sync, dispatch_once, dispatch_after,
 *     dispatch_apply, dispatch_group_create/enter/leave/async/wait/notify)
 *   - Itanium C++ / libc++ / libc++abi core symbols (operator new/delete, __cxa_guard_*,
 *     __cxa_atexit, __cxa_pure_virtual, __cxa_allocate_exception, RTTI type_info vtables,
 *     std::__1::mutex, std::__1::chrono::steady_clock::now, objc_sync_enter/exit, objc_exception_throw)
 */

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include "darwin_runtime.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ==================== Apple Objective-C Blocks ABI ==================== */

enum {
    BLOCK_DEALLOCATING     = (0x0001),
    BLOCK_REFCOUNT_MASK    = (0xFFFE),
    BLOCK_NEEDS_FREE       = (1 << 24),
    BLOCK_HAS_COPY_DISPOSE = (1 << 25),
    BLOCK_HAS_CTOR         = (1 << 26),
    BLOCK_IS_GC            = (1 << 27),
    BLOCK_IS_GLOBAL        = (1 << 28),
    BLOCK_USE_STRET        = (1 << 29),
    BLOCK_HAS_SIGNATURE    = (1 << 30)
};

enum {
    BLOCK_FIELD_IS_OBJECT = 3,
    BLOCK_FIELD_IS_BLOCK  = 7,
    BLOCK_FIELD_IS_BYREF  = 8,
    BLOCK_FIELD_IS_WEAK   = 16,
    BLOCK_BYREF_CALLER    = 128
};

typedef struct cm_block_descriptor_1 {
    cm_usize reserved;
    cm_usize size;
    void    *copy_helper;    /* present if BLOCK_HAS_COPY_DISPOSE */
    void    *dispose_helper; /* present if BLOCK_HAS_COPY_DISPOSE */
} cm_block_descriptor_1_t;

typedef struct cm_block_layout {
    void *isa;
    volatile cm_i32 flags;
    cm_i32 reserved;
    void *invoke;
    cm_block_descriptor_1_t *descriptor;
} cm_block_layout_t;

typedef struct cm_block_byref {
    void *isa;
    struct cm_block_byref *forwarding;
    volatile cm_i32 flags;
    cm_u32 size;
    void *byref_keep;    /* if BLOCK_HAS_COPY_DISPOSE */
    void *byref_destroy; /* if BLOCK_HAS_COPY_DISPOSE */
} cm_block_byref_t;

/* Exported class stubs bound by Clang-compiled Mach-O blocks */
cm_usize cm_ns_concrete_stack_block[32]  = { 0x424C4B53u };
cm_usize cm_ns_concrete_global_block[32] = { 0x424C4B47u };
cm_usize cm_ns_concrete_malloc_block[32] = { 0x424C4B4Du };

void *cm_Block_copy(const void *aBlock) {
    if (!aBlock) return NULL;
    cm_block_layout_t *blk = (cm_block_layout_t *)(cm_usize)aBlock;
    if (blk->flags & BLOCK_IS_GLOBAL) {
        return blk;
    }
    if (blk->flags & BLOCK_NEEDS_FREE) {
        InterlockedExchangeAdd((volatile LONG *)&blk->flags, 2);
        return blk;
    }
    /* Copy stack block onto heap */
    if (!blk->descriptor || blk->descriptor->size < sizeof(cm_block_layout_t) ||
        blk->descriptor->size > (16u * 1024u * 1024u)) {
        return blk;
    }
    cm_block_layout_t *copy = (cm_block_layout_t *)malloc(blk->descriptor->size);
    if (!copy) return NULL;
    memcpy(copy, blk, blk->descriptor->size);
    copy->isa = (void *)cm_ns_concrete_malloc_block;
    copy->flags = (blk->flags & ~BLOCK_REFCOUNT_MASK) | BLOCK_NEEDS_FREE | 2;
    if ((blk->flags & BLOCK_HAS_COPY_DISPOSE) && blk->descriptor->copy_helper) {
        comac_call_sysv_imp(blk->descriptor->copy_helper, copy, (const char *)blk, 0, 0);
    }
    return copy;
}

void cm_Block_release(const void *aBlock) {
    if (!aBlock) return;
    cm_block_layout_t *blk = (cm_block_layout_t *)(cm_usize)aBlock;
    if ((blk->flags & BLOCK_IS_GLOBAL) || !(blk->flags & BLOCK_NEEDS_FREE)) {
        return;
    }
    cm_i32 old_flags = (cm_i32)InterlockedExchangeAdd((volatile LONG *)&blk->flags, -2);
    cm_i32 old_rc = old_flags & BLOCK_REFCOUNT_MASK;
    if (old_rc <= 2) {
        if ((blk->flags & BLOCK_HAS_COPY_DISPOSE) && blk->descriptor && blk->descriptor->dispose_helper) {
            comac_call_sysv_imp(blk->descriptor->dispose_helper, blk, NULL, 0, 0);
        }
        free(blk);
    }
}

void cm_Block_object_assign(void *destArg, const void *object, cm_i32 flags) {
    if (!destArg) return;
    int kind = flags & 0x1F;
    if (kind == BLOCK_FIELD_IS_OBJECT) {
        *(cm_id *)destArg = cm_objc_retain((cm_id)(cm_usize)object);
    } else if (kind == BLOCK_FIELD_IS_BLOCK) {
        *(void **)destArg = cm_Block_copy(object);
    } else if (kind == BLOCK_FIELD_IS_BYREF) {
        cm_block_byref_t *src = (cm_block_byref_t *)(cm_usize)object;
        if (!src) { *(void **)destArg = NULL; return; }
        cm_block_byref_t *fwd = src->forwarding ? src->forwarding : src;
        if ((fwd->flags & BLOCK_NEEDS_FREE) == 0 && fwd->size >= sizeof(cm_block_byref_t) - 2 * sizeof(void *) &&
            fwd->size <= (1024u * 1024u)) {
            cm_block_byref_t *copy = (cm_block_byref_t *)malloc(fwd->size);
            if (copy) {
                memcpy(copy, fwd, fwd->size);
                copy->forwarding = copy;
                copy->flags = (fwd->flags & ~BLOCK_REFCOUNT_MASK) | BLOCK_NEEDS_FREE | 2;
                fwd->forwarding = copy;
                if ((fwd->flags & BLOCK_HAS_COPY_DISPOSE) && fwd->byref_keep) {
                    comac_call_sysv_imp(fwd->byref_keep, copy, (const char *)fwd, 0, 0);
                }
                fwd = copy;
            }
        } else if (fwd->flags & BLOCK_NEEDS_FREE) {
            InterlockedExchangeAdd((volatile LONG *)&fwd->flags, 2);
        }
        *(void **)destArg = fwd;
    } else {
        *(void **)destArg = (void *)(cm_usize)object;
    }
}

void cm_Block_object_dispose(const void *object, cm_i32 flags) {
    if (!object) return;
    int kind = flags & 0x1F;
    if (kind == BLOCK_FIELD_IS_OBJECT) {
        cm_objc_release((cm_id)(cm_usize)object);
    } else if (kind == BLOCK_FIELD_IS_BLOCK) {
        cm_Block_release(object);
    } else if (kind == BLOCK_FIELD_IS_BYREF) {
        cm_block_byref_t *br = (cm_block_byref_t *)(cm_usize)object;
        if (br->forwarding) br = br->forwarding;
        if (br->flags & BLOCK_NEEDS_FREE) {
            cm_i32 old_flags = (cm_i32)InterlockedExchangeAdd((volatile LONG *)&br->flags, -2);
            if ((old_flags & BLOCK_REFCOUNT_MASK) <= 2) {
                if ((br->flags & BLOCK_HAS_COPY_DISPOSE) && br->byref_destroy) {
                    comac_call_sysv_imp(br->byref_destroy, br, NULL, 0, 0);
                }
                free(br);
            }
        }
    }
}

void cm_block_invoke_void(void *block) {
    if (!block) return;
    cm_block_layout_t *blk = (cm_block_layout_t *)block;
    if (blk->invoke) {
        comac_call_sysv_imp(blk->invoke, blk, NULL, 0, 0);
    }
}

static void cm_block_invoke_idx(void *block, cm_usize idx) {
    if (!block) return;
    cm_block_layout_t *blk = (cm_block_layout_t *)block;
    if (blk->invoke) {
        comac_call_sysv_imp(blk->invoke, blk, (const char *)idx, 0, 0);
    }
}

/* ==================== Block-Based GCD & Dispatch Groups ==================== */

typedef struct cm_dispatch_group {
    volatile LONG pending;
    HANDLE        zero_evt;
} cm_dispatch_group_t;

typedef struct gcd_block_job {
    void                *block;
    cm_dispatch_group_t *group;
    cm_u64               delay_ms;
} gcd_block_job_t;

static DWORD WINAPI gcd_block_thread_proc(LPVOID param) {
    gcd_block_job_t *job = (gcd_block_job_t *)param;
    if (job) {
        if (job->delay_ms > 0) Sleep((DWORD)job->delay_ms);
        cm_block_invoke_void(job->block);
        cm_Block_release(job->block);
        if (job->group) {
            cm_dispatch_group_leave(job->group);
        }
        free(job);
    }
    return 0;
}

void cm_dispatch_sync(void *queue, void *block) {
    (void)queue;
    cm_block_invoke_void(block);
}

void cm_dispatch_async(void *queue, void *block) {
    if (!block) return;
    void *copied = cm_Block_copy(block);
    if (!copied) return;
    if (queue == cm_dispatch_get_main_queue()) {
        /* Execute on main thread cooperatively */
        cm_block_invoke_void(copied);
        cm_Block_release(copied);
        return;
    }
    gcd_block_job_t *job = (gcd_block_job_t *)calloc(1, sizeof(gcd_block_job_t));
    if (!job) { cm_block_invoke_void(copied); cm_Block_release(copied); return; }
    job->block = copied;
    HANDLE h = CreateThread(NULL, 0, gcd_block_thread_proc, job, 0, NULL);
    if (h) CloseHandle(h);
    else { cm_block_invoke_void(copied); cm_Block_release(copied); free(job); }
}

void cm_dispatch_once(cm_i64 *predicate, void *block) {
    if (!predicate || !block) return;
    if (*predicate == -1) return;
    if (InterlockedCompareExchange((volatile LONG *)predicate, 1, 0) == 0) {
        cm_block_invoke_void(block);
        *predicate = -1;
    } else {
        while (*predicate != -1) Sleep(0);
    }
}

void cm_dispatch_after(cm_u64 when, void *queue, void *block) {
    if (!block) return;
    cm_u64 now = cm_dispatch_time(0, 0);
    cm_u64 delay_ms = (when > now) ? ((when - now) / 1000000ull) : 0;
    if (delay_ms > 10000) delay_ms = 10000;
    void *copied = cm_Block_copy(block);
    if (!copied) return;
    if (queue == cm_dispatch_get_main_queue() || delay_ms == 0) {
        if (delay_ms > 0) Sleep((DWORD)delay_ms);
        cm_block_invoke_void(copied);
        cm_Block_release(copied);
        return;
    }
    gcd_block_job_t *job = (gcd_block_job_t *)calloc(1, sizeof(gcd_block_job_t));
    if (!job) { cm_block_invoke_void(copied); cm_Block_release(copied); return; }
    job->block = copied;
    job->delay_ms = delay_ms;
    HANDLE h = CreateThread(NULL, 0, gcd_block_thread_proc, job, 0, NULL);
    if (h) CloseHandle(h);
    else { cm_block_invoke_void(copied); cm_Block_release(copied); free(job); }
}

void cm_dispatch_apply(cm_usize iterations, void *queue, void *block) {
    (void)queue;
    if (!block) return;
    for (cm_usize i = 0; i < iterations; ++i) {
        cm_block_invoke_idx(block, i);
    }
}

void *cm_dispatch_group_create(void) {
    cm_dispatch_group_t *g = (cm_dispatch_group_t *)calloc(1, sizeof(cm_dispatch_group_t));
    if (!g) return NULL;
    g->pending = 0;
    g->zero_evt = CreateEventA(NULL, TRUE, TRUE, NULL);
    return g;
}

void cm_dispatch_group_enter(void *group) {
    cm_dispatch_group_t *g = (cm_dispatch_group_t *)group;
    if (!g) return;
    if (InterlockedIncrement(&g->pending) == 1 && g->zero_evt) {
        ResetEvent(g->zero_evt);
    }
}

void cm_dispatch_group_leave(void *group) {
    cm_dispatch_group_t *g = (cm_dispatch_group_t *)group;
    if (!g) return;
    if (InterlockedDecrement(&g->pending) <= 0 && g->zero_evt) {
        SetEvent(g->zero_evt);
    }
}

void cm_dispatch_group_async(void *group, void *queue, void *block) {
    if (!block) return;
    void *copied = cm_Block_copy(block);
    if (!copied) return;
    cm_dispatch_group_enter(group);
    if (queue == cm_dispatch_get_main_queue()) {
        cm_block_invoke_void(copied);
        cm_Block_release(copied);
        cm_dispatch_group_leave(group);
        return;
    }
    gcd_block_job_t *job = (gcd_block_job_t *)calloc(1, sizeof(gcd_block_job_t));
    if (!job) {
        cm_block_invoke_void(copied);
        cm_Block_release(copied);
        cm_dispatch_group_leave(group);
        return;
    }
    job->block = copied;
    job->group = (cm_dispatch_group_t *)group;
    HANDLE h = CreateThread(NULL, 0, gcd_block_thread_proc, job, 0, NULL);
    if (h) CloseHandle(h);
    else {
        cm_block_invoke_void(copied);
        cm_Block_release(copied);
        cm_dispatch_group_leave(group);
        free(job);
    }
}

typedef struct gcd_notify_job {
    cm_dispatch_group_t *group;
    void                *queue;
    void                *block;
} gcd_notify_job_t;

static DWORD WINAPI gcd_group_notify_thread(LPVOID param) {
    gcd_notify_job_t *nj = (gcd_notify_job_t *)param;
    if (nj) {
        if (nj->group && nj->group->zero_evt) {
            WaitForSingleObject(nj->group->zero_evt, INFINITE);
        }
        cm_block_invoke_void(nj->block);
        cm_Block_release(nj->block);
        free(nj);
    }
    return 0;
}

cm_isize cm_dispatch_group_wait(void *group, cm_u64 timeout) {
    cm_dispatch_group_t *g = (cm_dispatch_group_t *)group;
    if (!g || !g->zero_evt) return 0;
    DWORD ms;
    if (timeout == ~0ull) {
        ms = INFINITE;
    } else if (timeout == 0ull) {
        ms = 0;
    } else {
        cm_u64 now = darwin_mach_absolute_time();
        cm_u64 diff = (timeout > now) ? ((timeout - now) / 1000000ull) : 0ull;
        ms = (diff > 0x7FFFFFFFull) ? 0x7FFFFFFFu : (DWORD)diff;
    }
    if (ms > 1000 && getenv("COMAC_OBJC_TRACE")) {
        fprintf(stderr, "  [GCD] dispatch_group_wait(%p, ms=%lu)\n", group, (unsigned long)ms);
        fflush(stderr);
    }
    return (WaitForSingleObject(g->zero_evt, ms) == WAIT_OBJECT_0) ? 0 : 1;
}

void cm_dispatch_group_notify(void *group, void *queue, void *block) {
    cm_dispatch_group_t *g = (cm_dispatch_group_t *)group;
    if (!block) return;
    if (!g || !g->zero_evt || g->pending <= 0) {
        cm_dispatch_async(queue, block);
        return;
    }
    void *copied = cm_Block_copy(block);
    if (!copied) return;
    gcd_notify_job_t *nj = (gcd_notify_job_t *)calloc(1, sizeof(gcd_notify_job_t));
    if (!nj) { cm_Block_release(copied); return; }
    nj->group = g;
    nj->queue = queue;
    nj->block = copied;
    HANDLE h = CreateThread(NULL, 0, gcd_group_notify_thread, nj, 0, NULL);
    if (h) CloseHandle(h);
    else { cm_Block_release(copied); free(nj); }
}

/* ==================== Itanium C++ & Objective-C++ Core ABI ==================== */

/* RTTI type_info vtable placeholders (data symbols bound by Clang C++ classes) */
cm_usize cm_cxx_vtable_class_type_info[8]     = { 0 };
cm_usize cm_cxx_vtable_si_class_type_info[8]  = { 0 };
cm_usize cm_cxx_vtable_vmi_class_type_info[8] = { 0 };
cm_usize cm_cxx_std_nothrow_obj[2]            = { 0 };

void *cm_cxx_new(cm_usize sz) {
    void *p = malloc(sz ? sz : 1u);
    return p;
}

void *cm_cxx_new_nothrow(cm_usize sz, const void *nt) {
    (void)nt;
    return malloc(sz ? sz : 1u);
}

void cm_cxx_delete(void *p) {
    free(p);
}

void cm_cxx_delete_sized(void *p, cm_usize sz) {
    (void)sz;
    free(p);
}

/* Itanium C++ ABI thread-safe function-local static guard (64-bit guard object, byte 0 = initialized) */
cm_i32 cm_cxa_guard_acquire(cm_u64 *guard) {
    if (!guard) return 0;
    volatile cm_u8 *b = (volatile cm_u8 *)guard;
    if (b[0] != 0) return 0; /* already initialized */
    while (InterlockedCompareExchange((volatile LONG *)guard, 0x100, 0) != 0) {
        if (b[0] != 0) return 0;
        Sleep(0);
    }
    return 1;
}

void cm_cxa_guard_release(cm_u64 *guard) {
    if (!guard) return;
    InterlockedExchange((volatile LONG *)guard, 1);
}

void cm_cxa_guard_abort(cm_u64 *guard) {
    if (!guard) return;
    InterlockedExchange((volatile LONG *)guard, 0);
}

typedef struct cxa_atexit_rec {
    void *fn;
    void *arg;
    void *dso;
} cxa_atexit_rec_t;

static cxa_atexit_rec_t g_cxa_atexit[64];
static cm_u32           g_cxa_atexit_cnt = 0;

cm_i32 cm_cxa_atexit(void *fn, void *arg, void *dso) {
    if (g_cxa_atexit_cnt >= 64) return -1;
    g_cxa_atexit[g_cxa_atexit_cnt].fn  = fn;
    g_cxa_atexit[g_cxa_atexit_cnt].arg = arg;
    g_cxa_atexit[g_cxa_atexit_cnt].dso = dso;
    g_cxa_atexit_cnt++;
    return 0;
}

void cm_cxa_finalize(void *dso) {
    while (g_cxa_atexit_cnt > 0) {
        cm_u32 idx = --g_cxa_atexit_cnt;
        if (dso && g_cxa_atexit[idx].dso != dso) continue;
        if (g_cxa_atexit[idx].fn) {
            comac_call_sysv_imp(g_cxa_atexit[idx].fn, g_cxa_atexit[idx].arg, NULL, 0, 0);
        }
    }
}

void cm_cxa_pure_virtual(void) {
    fprintf(stderr, "[CoMac] C++ pure virtual function called (__cxa_pure_virtual)\n");
    darwin_abort();
}

void *cm_cxa_allocate_exception(cm_usize thrown_size) {
    /* Reserve 128-byte unwind header before thrown object */
    cm_u8 *raw = (cm_u8 *)calloc(1, 128u + thrown_size);
    return raw ? (void *)(raw + 128u) : NULL;
}

void cm_cxa_free_exception(void *thrown_obj) {
    if (thrown_obj) free((cm_u8 *)thrown_obj - 128u);
}

void cm_cxa_throw(void *thrown_obj, void *tinfo, void *dest) {
    (void)thrown_obj; (void)tinfo; (void)dest;
    fprintf(stderr, "[CoMac] Uncaught C++ exception (__cxa_throw)\n");
    darwin_abort();
}

void *cm_cxa_begin_catch(void *exc) { return exc; }
void  cm_cxa_end_catch(void) {}
void  cm_unwind_resume(void *exc) { (void)exc; darwin_abort(); }
cm_i32 cm_gxx_personality_v0(cm_i32 ver, cm_i32 act, cm_u64 cls, void *ue, void *ctx) {
    (void)ver; (void)act; (void)cls; (void)ue; (void)ctx;
    return 8; /* _URC_CONTINUE_UNWIND */
}

void cm_std_terminate(void) {
    fprintf(stderr, "[CoMac] std::terminate() called\n");
    darwin_abort();
}

/* libc++ std::__1::mutex (wraps Darwin 64-byte pthread_mutex_t at offset 0!) */
void cm_libcxx_mutex_lock(void *m)   { darwin_pthread_mutex_lock(m); }
void cm_libcxx_mutex_unlock(void *m) { darwin_pthread_mutex_unlock(m); }
void cm_libcxx_mutex_dtor(void *m)   { darwin_pthread_mutex_destroy(m); }

/* libc++ std::__1::chrono::steady_clock::now() -> nanoseconds */
cm_i64 cm_libcxx_steady_clock_now(void) {
    static LARGE_INTEGER freq = {0};
    if (freq.QuadPart == 0) QueryPerformanceFrequency(&freq);
    LARGE_INTEGER cnt;
    QueryPerformanceCounter(&cnt);
    if (freq.QuadPart == 0) return 0;
    return (cm_i64)((cnt.QuadPart / freq.QuadPart) * 1000000000LL +
                    ((cnt.QuadPart % freq.QuadPart) * 1000000000LL) / freq.QuadPart);
}

/* libc++ std::__1::__next_prime(size_t) for std::unordered_map */
cm_usize cm_libcxx_next_prime(cm_usize n) {
    static const cm_usize primes[] = {
        2, 3, 5, 7, 11, 13, 17, 23, 29, 37, 53, 97, 193, 389, 769,
        1543, 3079, 6151, 12289, 24593, 49157, 98317, 196613, 393241, 786433
    };
    for (cm_usize i = 0; i < CM_ARRAY_LEN(primes); ++i) {
        if (primes[i] >= n) return primes[i];
    }
    return n | 1u;
}

/* Objective-C @synchronized & @throw helpers */
static CRITICAL_SECTION g_sync_cs;
static int              g_sync_init = 0;

cm_i32 cm_objc_sync_enter(cm_id obj) {
    (void)obj;
    if (!g_sync_init) { InitializeCriticalSection(&g_sync_cs); g_sync_init = 1; }
    EnterCriticalSection(&g_sync_cs);
    return 0;
}

cm_i32 cm_objc_sync_exit(cm_id obj) {
    (void)obj;
    if (g_sync_init) LeaveCriticalSection(&g_sync_cs);
    return 0;
}

void cm_objc_exception_throw(cm_id exc) {
    fprintf(stderr, "[CoMac] Uncaught Objective-C exception (%s)\n",
            exc ? cm_objc_className(exc) : "(nil)");
    darwin_abort();
}

cm_id cm_objc_begin_catch(void *exc) { return (cm_id)exc; }
void  cm_objc_end_catch(void) {}

/* NSOperationQueueObjC class using real Blocks! */
static cm_id g_main_op_queue = NULL;
static cm_id imp_opq_main(cm_id s, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)s; (void)c; (void)a0; (void)a1; (void)a2; (void)a3;
    if (!g_main_op_queue) g_main_op_queue = cm_objc_allocInstance("NSOperationQueue", 16);
    return g_main_op_queue;
}
static cm_id imp_opq_addBlock(cm_id s, cm_SEL c, cm_usize a0, cm_usize a1, cm_usize a2, cm_usize a3) {
    (void)c; (void)a1; (void)a2; (void)a3;
    void *q = (s == g_main_op_queue) ? cm_dispatch_get_main_queue() : cm_dispatch_get_global_queue(0, 0);
    cm_dispatch_async(q, (void *)a0);
    return NULL;
}

void cxx_blocks_register_objc_classes(void) {
    cm_objc_registerSubclass("NSOperationQueue", "NSObject");
    cm_objc_registerMethod("NSOperationQueue", "mainQueue", imp_opq_main);
    cm_objc_registerMethod("NSOperationQueue", "addOperationWithBlock:", imp_opq_addBlock);
}

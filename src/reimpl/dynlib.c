#include "reimpl/dynlib.h"
#include "reimpl/android_ndk.h"
#include "reimpl/bionic_errno.h"
#include "reimpl/bionic_io.h"
#include "reimpl/bionic_pthread.h"
#include "reimpl/bionic_sys.h"
#include "reimpl/egl_shim.h"
#include "reimpl/logger.h"

#include <ctype.h>
#include <errno.h>
#include <locale.h>
#include <malloc.h>
#include <math.h>
#include <setjmp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <wchar.h>
#include <wctype.h>
#include <zlib.h>
#include <psp2/kernel/threadmgr.h>
#include <psp2/kernel/clib.h>
#include <psp2/kernel/sysmem.h>
#include "loader/so_util.h"

static void *bionic_aeabi_memset(void *dst, size_t n, int c) {
    return sceClibMemset(dst, c, n);
}
static void *bionic_aeabi_memclr(void *dst, size_t n) {
    return sceClibMemset(dst, 0, n);
}

// Rewrites C99 %zu/%zd/%zi/%zx/%zX/%zo -> %lu/%ld/... for VitaSDK newlib printf
// (ARM32 size_t and unsigned long are both 32-bit, preventing strlen(NULL) crashes on OOM logs).
static const char *rewrite_z_fmt(const char *fmt, char *tmp, size_t tmp_sz) {
    if (!fmt) return "";
    int has_z = 0;
    for (const char *p = fmt; *p; p++) {
        if (*p != '%') continue;
        p++;
        if (*p == '%') continue;
        while (*p == '-' || *p == '+' || *p == ' ' || *p == '#' || *p == '0' || *p == '\'') p++;
        if (*p == '*') p++;
        else while (*p >= '0' && *p <= '9') p++;
        if (*p == '.') {
            p++;
            if (*p == '*') p++;
            else while (*p >= '0' && *p <= '9') p++;
        }
        if (*p == 'z' && (p[1] == 'u' || p[1] == 'd' || p[1] == 'i' || p[1] == 'x' || p[1] == 'X' || p[1] == 'o' || p[1] == 'n')) {
            has_z = 1;
            break;
        }
        if (!*p) break;
    }
    if (!has_z) return fmt;
    size_t out = 0;
    for (const char *p = fmt; *p && out + 1 < tmp_sz; p++) {
        if (*p == '%' && p[1] != '%') {
            const char *start = p;
            p++;
            while (*p == '-' || *p == '+' || *p == ' ' || *p == '#' || *p == '0' || *p == '\'') p++;
            if (*p == '*') p++;
            else while (*p >= '0' && *p <= '9') p++;
            if (*p == '.') {
                p++;
                if (*p == '*') p++;
                else while (*p >= '0' && *p <= '9') p++;
            }
            size_t pre = (size_t)(p - start);
            if (out + pre >= tmp_sz) break;
            sceClibMemcpy(tmp + out, start, pre);
            out += pre;
            if (*p == 'z' && (p[1] == 'u' || p[1] == 'd' || p[1] == 'i' || p[1] == 'x' || p[1] == 'X' || p[1] == 'o' || p[1] == 'n')) {
                tmp[out++] = 'l';
            } else if (*p) {
                tmp[out++] = *p;
            } else {
                break;
            }
        } else {
            tmp[out++] = *p;
        }
    }
    tmp[out] = '\0';
    return tmp;
}

static int wrap_vsnprintf(char *buf, size_t size, const char *fmt, va_list ap) {
    char fbuf[512];
    return vsnprintf(buf, size, rewrite_z_fmt(fmt, fbuf, sizeof(fbuf)), ap);
}
static int wrap_snprintf(char *buf, size_t size, const char *fmt, ...) {
    char fbuf[512];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf, size, rewrite_z_fmt(fmt, fbuf, sizeof(fbuf)), ap);
    va_end(ap);
    return n;
}
static int wrap_vsprintf(char *buf, const char *fmt, va_list ap) {
    char fbuf[512];
    return vsprintf(buf, rewrite_z_fmt(fmt, fbuf, sizeof(fbuf)), ap);
}
static int wrap_sprintf(char *buf, const char *fmt, ...) {
    char fbuf[512];
    va_list ap;
    va_start(ap, fmt);
    int n = vsprintf(buf, rewrite_z_fmt(fmt, fbuf, sizeof(fbuf)), ap);
    va_end(ap);
    return n;
}

static int ret0(void) { return 0; }
static int ret1(void) { return 1; }
static int retm1_enosys(void) { errno = ENOSYS; return -1; }
static int retm1_enet(void) { errno = ENETUNREACH; return -1; }
static void *retnull(void) { return NULL; }
static const char *stub_gai_strerror(int e) { (void)e; return "offline"; }
static char *stub_inet_ntoa(uint32_t in) { (void)in; return "127.0.0.1"; }
static uint32_t stub_inet_addr(const char *cp) { (void)cp; return 0xffffffffu; }
static int stub_inet_aton(const char *cp, void *inp) { (void)cp; (void)inp; return 0; }
static int stub_inet_pton(int af, const char *src, void *dst) { (void)af; (void)src; (void)dst; return 0; }
static const char *stub_inet_ntop(int af, const void *src, char *dst, size_t sz) {
    (void)af; (void)src;
    if (dst && sz > 0) snprintf(dst, sz, "127.0.0.1");
    return dst;
}
static int stub_gethostname(char *name, size_t len) {
    if (name && len > 0) snprintf(name, len, "psvita");
    return 0;
}
static int stub_setenv(const char *n, const char *v, int o) { (void)n; (void)v; (void)o; return 0; }
static int stub_unsetenv(const char *n) { (void)n; return 0; }
static char *stub_getenv(const char *name) {
    if (!name) return NULL;
    if (strcmp(name, "HOME") == 0) return DATA_PATH;
    if (strcmp(name, "TMPDIR") == 0 || strcmp(name, "TMP") == 0) return DATA_PATH "cache";
    return NULL;
}
static int stub_isatty(int fd) { (void)fd; return 0; }
static int stub_chmod(const char *p, mode_t m) { (void)p; (void)m; return 0; }
static int stub_utime(const char *p, const void *t) { (void)p; (void)t; return 0; }
static int stub_pipe(int p[2]) { (void)p; errno = ENOSYS; return -1; }
static int stub_fork(void) { errno = ENOSYS; return -1; }
static int stub_execl(const char *p, const char *a, ...) { (void)p; (void)a; errno = ENOSYS; return -1; }
static int stub_waitpid(int pid, int *st, int opt) { (void)pid; (void)st; (void)opt; return -1; }
static long stub_ptrace(int req, ...) { (void)req; errno = EPERM; return -1; }
static FILE *stub_popen(const char *c, const char *t) { (void)c; (void)t; return NULL; }
static int stub_pclose(FILE *f) { (void)f; return -1; }
static void *stub_getpwuid(int uid) { (void)uid; return NULL; }
static long stub_lrand48(void) { return (long)rand(); }
static size_t stub_strlcpy(char *dst, const char *src, size_t size) {
    size_t slen = strlen(src);
    if (size > 0) {
        size_t copy = slen >= size ? size - 1 : slen;
        memcpy(dst, src, copy);
        dst[copy] = '\0';
    }
    return slen;
}
static void alloc_breadcrumb(const char *kind, uint64_t size, const void *result,
                             const void *failure, uintptr_t caller) {
    if (result != failure && size <= 256ULL * 1024 * 1024) return;
    int saved_errno = errno;
    so_module *mod = so_find_module_by_addr(caller & ~(uintptr_t)1);
    SceKernelFreeMemorySizeInfo mi = {0};
    mi.size = sizeof(mi);
    sceKernelGetFreeMemorySize(&mi);
    struct mallinfo heap = mallinfo();
    LOGE("[ALLOC-FAIL] op=%s size=%llu result=%p caller=%s+0x%x thread=0x%x heap_free=%u lpddr_free=%u",
         kind, (unsigned long long)size, result, (mod && mod->soname) ? mod->soname : "unknown",
         (unsigned)(mod ? (caller & ~(uintptr_t)1) - mod->load_addr : caller),
         (unsigned)sceKernelGetThreadId(), (unsigned)heap.fordblks, (unsigned)mi.size_user);
    impl_log_flush();
    errno = saved_errno;
}

// Off-heap paged MemBlock allocator for large guest allocations (>= 512 KB) and
// newlib OOM fallback. VitaSDK newlib dlmalloc has HAVE_MMAP=0, so mixing multi-MB
// Unity VertexData/Mesh/Texture/AssetBundle buffers with small persistent objects
// fragments the sbrk arena until 2 MB allocs fail with 50+ MB free in fordblks.
// SCE_KERNEL_MEMBLOCK_TYPE_USER_RW uses 4 KB paged virtual memory (zero physical
// fragmentation) and returns 100% of pages to sys_lpddr immediately on free().
#define MB_ALLOC_THRESHOLD  (512u * 1024u)
#define MB_ALLOC_MAX_SIZE   (256u * 1024u * 1024u)
#define MB_TABLE_CAP        2048u
#define MB_TABLE_MASK       (MB_TABLE_CAP - 1u)
#define MB_TABLE_MAX_LOAD   1536u

typedef struct {
    void   *ptr;
    SceUID  uid;
    size_t  req_size;
    size_t  aligned_size;
} MbAllocRec;

static MbAllocRec g_mb_table[MB_TABLE_CAP];
static SceKernelLwMutexWork g_mb_mtx;
static int g_mb_mtx_inited;
static uint32_t g_mb_live_count;
static uint64_t g_mb_live_bytes;
static uint64_t g_mb_peak_bytes;
static uint32_t g_mb_fallback_count;

static inline void mb_lock(void) {
    int expected = 0;
    if (__atomic_compare_exchange_n(&g_mb_mtx_inited, &expected, 1, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
        sceKernelCreateLwMutex(&g_mb_mtx, "bionic_mb", 0, 0, NULL);
        __atomic_store_n(&g_mb_mtx_inited, 2, __ATOMIC_RELEASE);
    } else {
        while (__atomic_load_n(&g_mb_mtx_inited, __ATOMIC_ACQUIRE) != 2) sceKernelDelayThread(100);
    }
    sceKernelLockLwMutex(&g_mb_mtx, 1, NULL);
}
static inline void mb_unlock(void) { sceKernelUnlockLwMutex(&g_mb_mtx, 1); }

static inline uint32_t mb_hash(const void *ptr) {
    return (uint32_t)((((uintptr_t)ptr) >> 12) * 2654435761u) & MB_TABLE_MASK;
}

void dynlib_get_mb_stats(uint32_t *live_cnt, uint32_t *live_kb, uint32_t *peak_kb, uint32_t *fb_cnt) {
    if (live_cnt) *live_cnt = __atomic_load_n(&g_mb_live_count, __ATOMIC_RELAXED);
    if (live_kb)  *live_kb  = (uint32_t)(__atomic_load_n(&g_mb_live_bytes, __ATOMIC_RELAXED) / 1024u);
    if (peak_kb)  *peak_kb  = (uint32_t)(__atomic_load_n(&g_mb_peak_bytes, __ATOMIC_RELAXED) / 1024u);
    if (fb_cnt)   *fb_cnt   = __atomic_load_n(&g_mb_fallback_count, __ATOMIC_RELAXED);
}

static void *mb_alloc(size_t size, int is_fallback) {
    if (size == 0) size = 1u;
    if (size > MB_ALLOC_MAX_SIZE) return NULL;
    if (__atomic_load_n(&g_mb_live_count, __ATOMIC_RELAXED) >= MB_TABLE_MAX_LOAD) return NULL;

    SceSize aligned_sz = (SceSize)((size + 4095u) & ~4095u);
    SceUID uid = sceKernelAllocMemBlock("bionic_big", SCE_KERNEL_MEMBLOCK_TYPE_USER_RW, aligned_sz, NULL);
    if (uid < 0) return NULL;
    void *base = NULL;
    if (sceKernelGetMemBlockBase(uid, &base) < 0 || !base) {
        sceKernelFreeMemBlock(uid);
        return NULL;
    }

    mb_lock();
    if (g_mb_live_count >= MB_TABLE_MAX_LOAD) {
        mb_unlock();
        sceKernelFreeMemBlock(uid);
        return NULL;
    }
    uint32_t idx = mb_hash(base);
    while (g_mb_table[idx].ptr != NULL) {
        idx = (idx + 1u) & MB_TABLE_MASK;
    }
    g_mb_table[idx].ptr = base;
    g_mb_table[idx].uid = uid;
    g_mb_table[idx].req_size = size;
    g_mb_table[idx].aligned_size = aligned_sz;
    uint32_t cnt = __atomic_add_fetch(&g_mb_live_count, 1u, __ATOMIC_RELAXED);
    (void)cnt;
    uint64_t live = __atomic_add_fetch(&g_mb_live_bytes, (uint64_t)aligned_sz, __ATOMIC_RELAXED);
    uint64_t peak = __atomic_load_n(&g_mb_peak_bytes, __ATOMIC_RELAXED);
    if (live > peak) __atomic_store_n(&g_mb_peak_bytes, live, __ATOMIC_RELAXED);
    if (is_fallback) __atomic_add_fetch(&g_mb_fallback_count, 1u, __ATOMIC_RELAXED);
    mb_unlock();
    return base;
}

static int mb_try_free(void *ptr) {
    SceUID uid = -1;
    size_t aligned_sz = 0;

    mb_lock();
    uint32_t idx = mb_hash(ptr);
    for (uint32_t probe = 0; probe < MB_TABLE_CAP; ++probe) {
        if (g_mb_table[idx].ptr == NULL) break;
        if (g_mb_table[idx].ptr == ptr) {
            uid = g_mb_table[idx].uid;
            aligned_sz = g_mb_table[idx].aligned_size;
            // Backward-shift deletion (no tombstones)
            uint32_t hole = idx;
            uint32_t cur = (hole + 1u) & MB_TABLE_MASK;
            while (g_mb_table[cur].ptr != NULL) {
                uint32_t home = mb_hash(g_mb_table[cur].ptr);
                if (((hole - home) & MB_TABLE_MASK) < ((cur - home) & MB_TABLE_MASK)) {
                    g_mb_table[hole] = g_mb_table[cur];
                    hole = cur;
                }
                cur = (cur + 1u) & MB_TABLE_MASK;
            }
            g_mb_table[hole].ptr = NULL;
            g_mb_table[hole].uid = -1;
            g_mb_table[hole].req_size = 0;
            g_mb_table[hole].aligned_size = 0;
            __atomic_sub_fetch(&g_mb_live_count, 1u, __ATOMIC_RELAXED);
            __atomic_sub_fetch(&g_mb_live_bytes, (uint64_t)aligned_sz, __ATOMIC_RELAXED);
            break;
        }
        idx = (idx + 1u) & MB_TABLE_MASK;
    }
    mb_unlock();

    if (uid >= 0) {
        sceKernelFreeMemBlock(uid);
        return 1;
    }
    return 0;
}

// Returns: 0 = not a MemBlock; 1 = resized in-place (caller returns ptr);
//          2 = is a MemBlock, needs move (old_req_out populated).
static int mb_check_realloc(void *ptr, size_t new_size, size_t *old_req_out) {
    int status = 0;
    mb_lock();
    uint32_t idx = mb_hash(ptr);
    for (uint32_t probe = 0; probe < MB_TABLE_CAP; ++probe) {
        if (g_mb_table[idx].ptr == NULL) break;
        if (g_mb_table[idx].ptr == ptr) {
            size_t old_req = g_mb_table[idx].req_size;
            size_t cap = g_mb_table[idx].aligned_size;
            if (new_size <= cap && (new_size >= MB_ALLOC_THRESHOLD || (cap - new_size) < 256u * 1024u)) {
                g_mb_table[idx].req_size = new_size;
                status = 1;
            } else {
                if (old_req_out) *old_req_out = old_req;
                status = 2;
            }
            break;
        }
        idx = (idx + 1u) & MB_TABLE_MASK;
    }
    mb_unlock();
    return status;
}

// Zero-initializing Bionic heap allocators (matches Android Scudo ZeroContents semantics
// and prevents Unity from reading stale newlib heap bytes on failed OBB archive reads).
static void *bionic_malloc_core(size_t size, uintptr_t caller, const char *kind) {
    size_t n = size ? size : 1u;
    void *p = NULL;
    if (n <= MB_ALLOC_MAX_SIZE) {
        if (n >= MB_ALLOC_THRESHOLD) {
            p = mb_alloc(n, 0);
            if (!p) {
                p = malloc(n);
                if (p) sceClibMemset(p, 0, n);
            }
        } else {
            p = malloc(n);
            if (p) {
                sceClibMemset(p, 0, n);
            } else {
                p = mb_alloc(n, 1);
            }
        }
    }
    alloc_breadcrumb(kind, size, p, NULL, caller);
    return p;
}

static void *bionic_malloc(size_t size) {
    return bionic_malloc_core(size, (uintptr_t)__builtin_return_address(0), "malloc");
}

static void *bionic_memalign(size_t alignment, size_t size) {
    uintptr_t caller = (uintptr_t)__builtin_return_address(0);
    size_t n = size ? size : 1u;
    void *p = NULL;
    if (n <= MB_ALLOC_MAX_SIZE) {
        if (alignment <= 4096u && n >= MB_ALLOC_THRESHOLD) {
            p = mb_alloc(n, 0);
            if (!p) {
                p = memalign(alignment, n);
                if (p && size > 0) sceClibMemset(p, 0, size);
            }
        } else {
            p = memalign(alignment, n);
            if (p) {
                if (size > 0) sceClibMemset(p, 0, size);
            } else if (alignment <= 4096u) {
                p = mb_alloc(n, 1);
            }
        }
    }
    alloc_breadcrumb("memalign", size, p, NULL, caller);
    return p;
}

static void *bionic_calloc_diag(size_t n, size_t size) {
    uintptr_t caller = (uintptr_t)__builtin_return_address(0);
    uint64_t total64 = (uint64_t)n * (uint64_t)size;
    void *p = NULL;
    if (total64 <= MB_ALLOC_MAX_SIZE) {
        size_t total = (size_t)total64;
        if (total >= MB_ALLOC_THRESHOLD) {
            p = mb_alloc(total, 0);
            if (!p) p = calloc(n, size);
        } else {
            p = calloc(n, size);
            if (!p) p = mb_alloc(total ? total : 1u, 1);
        }
    }
    alloc_breadcrumb("calloc", total64, p, NULL, caller);
    return p;
}

static void bionic_free(void *ptr) {
    if (!ptr) return;
    if ((((uintptr_t)ptr) & 0xFFFu) == 0 &&
        __atomic_load_n(&g_mb_live_count, __ATOMIC_RELAXED) > 0) {
        if (mb_try_free(ptr)) return;
    }
    free(ptr);
}

static void *bionic_realloc_diag(void *ptr, size_t size) {
    uintptr_t caller = (uintptr_t)__builtin_return_address(0);
    if (!ptr) return bionic_malloc_core(size, caller, "realloc");
    if (size == 0) {
        bionic_free(ptr);
        return NULL;
    }
    if (size > MB_ALLOC_MAX_SIZE) {
        alloc_breadcrumb("realloc", size, NULL, NULL, caller);
        return NULL;
    }

    if ((((uintptr_t)ptr) & 0xFFFu) == 0 &&
        __atomic_load_n(&g_mb_live_count, __ATOMIC_RELAXED) > 0) {
        size_t old_req = 0;
        int st = mb_check_realloc(ptr, size, &old_req);
        if (st == 1) return ptr;
        if (st == 2) {
            void *new_p = bionic_malloc_core(size, caller, "realloc");
            if (!new_p) return NULL;
            size_t copy_sz = old_req < size ? old_req : size;
            if (copy_sz > 0) sceClibMemcpy(new_p, ptr, copy_sz);
            mb_try_free(ptr);
            return new_p;
        }
    }

    // ptr is a newlib heap allocation
    if (size >= MB_ALLOC_THRESHOLD) {
        size_t old_sz = malloc_usable_size(ptr);
        void *new_p = mb_alloc(size, 0);
        if (new_p) {
            size_t copy_sz = old_sz < size ? old_sz : size;
            if (copy_sz > 0) sceClibMemcpy(new_p, ptr, copy_sz);
            free(ptr);
            return new_p;
        }
    }
    void *p = realloc(ptr, size);
    if (!p) {
        size_t old_sz = malloc_usable_size(ptr);
        p = mb_alloc(size, 1);
        if (p) {
            size_t copy_sz = old_sz < size ? old_sz : size;
            if (copy_sz > 0) sceClibMemcpy(p, ptr, copy_sz);
            free(ptr);
            return p;
        }
    }
    alloc_breadcrumb("realloc", size, p, NULL, caller);
    return p;
}
static void *bionic_mmap_diag(void *addr, size_t length, int prot, int flags, int fd, off_t offset) {
    void *p = bionic_mmap(addr, length, prot, flags, fd, offset);
    alloc_breadcrumb("mmap", length, p, (void *)-1, (uintptr_t)__builtin_return_address(0));
    return p;
}

static void *stub_memmem(const void *haystack, size_t hlen, const void *needle, size_t nlen) {
    if (nlen == 0) return (void *)haystack;
    if (hlen < nlen) return NULL;
    const uint8_t *h = (const uint8_t *)haystack;
    const uint8_t *n = (const uint8_t *)needle;
    for (size_t i = 0; i <= hlen - nlen; i++) {
        if (h[i] == n[0] && memcmp(h + i, n, nlen) == 0) return (void *)(h + i);
    }
    return NULL;
}
static int stub_poll(void *fds, unsigned long nfds, int timeout) {
    (void)fds; (void)nfds;
    if (timeout > 0) bionic_usleep((unsigned int)timeout * 1000u);
    return 0;
}
static int stub_select(int nfds, void *rf, void *wf, void *ef, struct timeval *tv) {
    (void)nfds; (void)rf; (void)wf; (void)ef;
    if (tv && (tv->tv_sec > 0 || tv->tv_usec > 0)) {
        bionic_usleep((unsigned int)(tv->tv_sec * 1000000 + tv->tv_usec));
    }
    return 0;
}
static int bionic_aeabi_atexit(void *obj, void (*dtor)(void *), void *dso) {
    return bionic_cxa_atexit(dtor, obj, dso);
}
static int bionic_sigsetjmp(jmp_buf env, int savemask) { (void)savemask; return setjmp(env); }
static void bionic_siglongjmp(jmp_buf env, int val) { longjmp(env, val); }
static int g_dummy_end_sym = 0;

// Soft-float (AAPCS) trampolines for guest ARMv7 softfp -> VitaSDK hardfp math/float APIs
#define SFP __attribute__((pcs("aapcs")))
#define SFP_D1(fn) static SFP double sfp_##fn(double a) { return fn(a); }
#define SFP_F1(fn) static SFP float sfp_##fn(float a) { return fn(a); }
#define SFP_D2(fn) static SFP double sfp_##fn(double a, double b) { return fn(a, b); }
#define SFP_F2(fn) static SFP float sfp_##fn(float a, float b) { return fn(a, b); }

SFP_D1(sin) SFP_F1(sinf) SFP_D1(sinh)
SFP_D1(cos) SFP_F1(cosf) SFP_D1(cosh)
SFP_D1(tan) SFP_F1(tanf) SFP_D1(tanh)
SFP_D1(asin) SFP_F1(asinf)
SFP_D1(acos) SFP_F1(acosf)
SFP_D1(atan) SFP_F1(atanf)
SFP_D2(atan2) SFP_F2(atan2f)
SFP_D1(exp) SFP_F1(expf) SFP_D1(exp2) SFP_F1(exp2f)
SFP_D1(log) SFP_F1(logf) SFP_D1(log10) SFP_F1(log10f)
SFP_D2(pow) SFP_F2(powf)
SFP_D1(sqrt) SFP_F1(sqrtf)
SFP_D1(ceil) SFP_F1(ceilf)
SFP_D1(floor) SFP_F1(floorf)
SFP_F1(roundf) SFP_F1(rintf) SFP_F1(truncf)
SFP_D2(fmod) SFP_F2(fmodf) SFP_F2(fmaxf) SFP_F2(fminf)
SFP_D2(remainder)
static SFP double sfp_modf(double x, double *i) { return modf(x, i); }
static SFP float sfp_modff(float x, float *i) { return modff(x, i); }
static SFP double sfp_frexp(double x, int *e) { return frexp(x, e); }
static SFP double sfp_ldexp(double x, int e) { return ldexp(x, e); }
static SFP float sfp_ldexpf(float x, int e) { return ldexpf(x, e); }
static SFP double sfp_difftime(time_t t1, time_t t0) { return difftime(t1, t0); }
static SFP double sfp_strtod(const char *s, char **e) { return strtod(s, e); }

static int is_bionic_stdstream(FILE *f) {
    return f == &_bionic_sF[1] || f == &_bionic_sF[2] || f == stdout || f == stderr;
}
static int wrap_printf(const char *fmt, ...) {
    char buf[1024];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf, sizeof(buf), fmt ? fmt : "", ap);
    va_end(ap);
    LOGI("[STDOUT] %s", buf);
    return n;
}
static int wrap_vprintf(const char *fmt, va_list ap) {
    char buf[1024];
    int n = vsnprintf(buf, sizeof(buf), fmt ? fmt : "", ap);
    LOGI("[STDOUT] %s", buf);
    return n;
}
static int wrap_puts(const char *s) {
    LOGI("[STDOUT] %s", s ? s : "(null)");
    return 0;
}
static int wrap_fprintf(FILE *f, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    int n;
    if (is_bionic_stdstream(f)) {
        char buf[1024];
        n = vsnprintf(buf, sizeof(buf), fmt ? fmt : "", ap);
        LOGI("[STDERR] %s", buf);
    } else {
        n = vfprintf(f, fmt, ap);
    }
    va_end(ap);
    return n;
}
static int wrap_vfprintf(FILE *f, const char *fmt, va_list ap) {
    if (is_bionic_stdstream(f)) {
        char buf[1024];
        int n = vsnprintf(buf, sizeof(buf), fmt ? fmt : "", ap);
        LOGI("[STDERR] %s", buf);
        return n;
    }
    return vfprintf(f, fmt, ap);
}
static int wrap_fputs(const char *s, FILE *f) {
    if (is_bionic_stdstream(f)) {
        LOGI("[STDERR] %s", s ? s : "(null)");
        return 0;
    }
    return fputs(s, f);
}
static size_t wrap_fwrite(const void *ptr, size_t size, size_t nmemb, FILE *f) {
    if (is_bionic_stdstream(f)) {
        size_t total = size * nmemb;
        char buf[512];
        size_t n = total < sizeof(buf) - 1 ? total : sizeof(buf) - 1;
        memcpy(buf, ptr, n);
        buf[n] = '\0';
        LOGI("[STDERR] %s", buf);
        return nmemb;
    }
    return fwrite(ptr, size, nmemb, f);
}
static int wrap_fflush(FILE *f) {
    if (!f || is_bionic_stdstream(f) || bionic_io_is_obb_file(f)) return 0;
    return fflush(f);
}

static const so_default_dynlib g_default_dynlib[] = {
    // Bionic globals / errno / ctype / stdio
    { "__errno", (uintptr_t)&bionic_errno },
    { "_ctype_", (uintptr_t)&_bionic_ctype_ },
    { "__sF", (uintptr_t)&_bionic_sF },
    { "__stack_chk_guard", (uintptr_t)&bionic_stack_chk_guard },
    { "__stack_chk_fail", (uintptr_t)&bionic_stack_chk_fail },
    { "environ", (uintptr_t)&bionic_environ },
    { "__end__", (uintptr_t)&g_dummy_end_sym },

    // AEABI / C++ / Unwind
    { "__aeabi_memcpy", (uintptr_t)&sceClibMemcpy },
    { "__aeabi_memcpy4", (uintptr_t)&sceClibMemcpy },
    { "__aeabi_memcpy8", (uintptr_t)&sceClibMemcpy },
    { "__aeabi_memmove", (uintptr_t)&sceClibMemmove },
    { "__aeabi_memmove4", (uintptr_t)&sceClibMemmove },
    { "__aeabi_memmove8", (uintptr_t)&sceClibMemmove },
    { "__aeabi_memset", (uintptr_t)&bionic_aeabi_memset },
    { "__aeabi_memset4", (uintptr_t)&bionic_aeabi_memset },
    { "__aeabi_memset8", (uintptr_t)&bionic_aeabi_memset },
    { "__aeabi_memclr", (uintptr_t)&bionic_aeabi_memclr },
    { "__aeabi_memclr4", (uintptr_t)&bionic_aeabi_memclr },
    { "__aeabi_memclr8", (uintptr_t)&bionic_aeabi_memclr },
    { "__aeabi_atexit", (uintptr_t)&bionic_aeabi_atexit },
    { "__cxa_atexit", (uintptr_t)&bionic_cxa_atexit },
    { "__cxa_finalize", (uintptr_t)&bionic_cxa_finalize },
    { "__cxa_begin_cleanup", (uintptr_t)&ret1 },
    { "__cxa_type_match", (uintptr_t)&ret0 },
    { "__cxa_call_unexpected", (uintptr_t)&bionic_abort },
    { "__gnu_Unwind_Find_exidx", (uintptr_t)&bionic_gnu_Unwind_Find_exidx },
    { "__google_potentially_blocking_region_begin", (uintptr_t)&ret0 },
    { "__google_potentially_blocking_region_end", (uintptr_t)&ret0 },

    // Android logging & system properties
    { "__android_log_write", (uintptr_t)&bionic_android_log_write },
    { "__android_log_vprint", (uintptr_t)&bionic_android_log_vprint },
    { "__android_log_print", (uintptr_t)&bionic_android_log_print },
    { "__system_property_get", (uintptr_t)&bionic_system_property_get },

    // dlfcn
    { "dlopen", (uintptr_t)&bionic_dlopen },
    { "dlsym", (uintptr_t)&bionic_dlsym },
    { "dlclose", (uintptr_t)&bionic_dlclose },
    { "dlerror", (uintptr_t)&bionic_dlerror },
    { "dladdr", (uintptr_t)&bionic_dladdr },

    // Android NDK (Looper / NativeWindow / Sensor)
    { "ALooper_forThread", (uintptr_t)&ndk_ALooper_forThread },
    { "ALooper_prepare", (uintptr_t)&ndk_ALooper_prepare },
    { "ANativeWindow_fromSurface", (uintptr_t)&ndk_ANativeWindow_fromSurface },
    { "ANativeWindow_acquire", (uintptr_t)&ndk_ANativeWindow_acquire },
    { "ANativeWindow_release", (uintptr_t)&ndk_ANativeWindow_release },
    { "ANativeWindow_getWidth", (uintptr_t)&ndk_ANativeWindow_getWidth },
    { "ANativeWindow_getHeight", (uintptr_t)&ndk_ANativeWindow_getHeight },
    { "ANativeWindow_setBuffersGeometry", (uintptr_t)&ndk_ANativeWindow_setBuffersGeometry },
    { "ASensorManager_getInstance", (uintptr_t)&ndk_ASensorManager_getInstance },
    { "ASensorManager_getSensorList", (uintptr_t)&ndk_ASensorManager_getSensorList },
    { "ASensorManager_getDefaultSensor", (uintptr_t)&ndk_ASensorManager_getDefaultSensor },
    { "ASensorManager_createEventQueue", (uintptr_t)&ndk_ASensorManager_createEventQueue },
    { "ASensorManager_destroyEventQueue", (uintptr_t)&ndk_ASensorManager_destroyEventQueue },
    { "ASensorEventQueue_enableSensor", (uintptr_t)&ndk_ASensorEventQueue_enableSensor },
    { "ASensorEventQueue_disableSensor", (uintptr_t)&ndk_ASensorEventQueue_disableSensor },
    { "ASensorEventQueue_setEventRate", (uintptr_t)&ndk_ASensorEventQueue_setEventRate },
    { "ASensorEventQueue_hasEvents", (uintptr_t)&ndk_ASensorEventQueue_hasEvents },
    { "ASensorEventQueue_getEvents", (uintptr_t)&ndk_ASensorEventQueue_getEvents },
    { "ASensor_getName", (uintptr_t)&ndk_ASensor_getName },
    { "ASensor_getVendor", (uintptr_t)&ndk_ASensor_getVendor },
    { "ASensor_getType", (uintptr_t)&ndk_ASensor_getType },
    { "ASensor_getResolution", (uintptr_t)&ndk_ASensor_getResolution },
    { "ASensor_getMinDelay", (uintptr_t)&ndk_ASensor_getMinDelay },

    // EGL
    { "eglGetDisplay", (uintptr_t)&egl_shim_GetDisplay },
    { "eglInitialize", (uintptr_t)&egl_shim_Initialize },
    { "eglTerminate", (uintptr_t)&egl_shim_Terminate },
    { "eglQueryString", (uintptr_t)&egl_shim_QueryString },
    { "eglChooseConfig", (uintptr_t)&egl_shim_ChooseConfig },
    { "eglGetConfigAttrib", (uintptr_t)&egl_shim_GetConfigAttrib },
    { "eglCreateWindowSurface", (uintptr_t)&egl_shim_CreateWindowSurface },
    { "eglCreatePbufferSurface", (uintptr_t)&egl_shim_CreatePbufferSurface },
    { "eglDestroySurface", (uintptr_t)&egl_shim_DestroySurface },
    { "eglQuerySurface", (uintptr_t)&egl_shim_QuerySurface },
    { "eglCreateContext", (uintptr_t)&egl_shim_CreateContext },
    { "eglDestroyContext", (uintptr_t)&egl_shim_DestroyContext },
    { "eglMakeCurrent", (uintptr_t)&egl_shim_MakeCurrent },
    { "eglGetCurrentContext", (uintptr_t)&egl_shim_GetCurrentContext },
    { "eglGetCurrentSurface", (uintptr_t)&egl_shim_GetCurrentSurface },
    { "eglSwapInterval", (uintptr_t)&egl_shim_SwapInterval },
    { "eglSwapBuffers", (uintptr_t)&egl_shim_SwapBuffers },
    { "eglGetError", (uintptr_t)&egl_shim_GetError },
    { "eglGetProcAddress", (uintptr_t)&egl_shim_get_proc_address },

    // zlib
    { "inflate", (uintptr_t)&inflate },
    { "inflateEnd", (uintptr_t)&inflateEnd },
    { "inflateInit2_", (uintptr_t)&inflateInit2_ },

    // pthread / sem
    { "pthread_create", (uintptr_t)&bionic_pthread_create },
    { "pthread_exit", (uintptr_t)&pthread_exit },
    { "pthread_join", (uintptr_t)&bionic_pthread_join },
    { "pthread_detach", (uintptr_t)&bionic_pthread_detach },
    { "pthread_self", (uintptr_t)&bionic_pthread_self },
    { "pthread_equal", (uintptr_t)&bionic_pthread_equal },
    { "pthread_kill", (uintptr_t)&bionic_pthread_kill },
    { "pthread_setname_np", (uintptr_t)&bionic_pthread_setname_np },
    { "pthread_setschedparam", (uintptr_t)&bionic_pthread_setschedparam },
    { "pthread_getschedparam", (uintptr_t)&bionic_pthread_getschedparam },
    { "pthread_getattr_np", (uintptr_t)&bionic_pthread_getattr_np },
    { "pthread_attr_init", (uintptr_t)&bionic_pthread_attr_init },
    { "pthread_attr_destroy", (uintptr_t)&bionic_pthread_attr_destroy },
    { "pthread_attr_setdetachstate", (uintptr_t)&bionic_pthread_attr_setdetachstate },
    { "pthread_attr_getdetachstate", (uintptr_t)&bionic_pthread_attr_getdetachstate },
    { "pthread_attr_setstacksize", (uintptr_t)&bionic_pthread_attr_setstacksize },
    { "pthread_attr_getstacksize", (uintptr_t)&bionic_pthread_attr_getstacksize },
    { "pthread_attr_getstack", (uintptr_t)&bionic_pthread_attr_getstack },
    { "pthread_attr_setschedpolicy", (uintptr_t)&bionic_pthread_attr_setschedpolicy },
    { "pthread_attr_setschedparam", (uintptr_t)&bionic_pthread_attr_setschedparam },
    { "pthread_mutexattr_init", (uintptr_t)&bionic_pthread_mutexattr_init },
    { "pthread_mutexattr_destroy", (uintptr_t)&bionic_pthread_mutexattr_destroy },
    { "pthread_mutexattr_settype", (uintptr_t)&bionic_pthread_mutexattr_settype },
    { "pthread_mutex_init", (uintptr_t)&bionic_pthread_mutex_init },
    { "pthread_mutex_destroy", (uintptr_t)&bionic_pthread_mutex_destroy },
    { "pthread_mutex_lock", (uintptr_t)&bionic_pthread_mutex_lock },
    { "pthread_mutex_trylock", (uintptr_t)&bionic_pthread_mutex_trylock },
    { "pthread_mutex_unlock", (uintptr_t)&bionic_pthread_mutex_unlock },
    { "pthread_condattr_init", (uintptr_t)&bionic_pthread_condattr_init },
    { "pthread_condattr_destroy", (uintptr_t)&bionic_pthread_condattr_destroy },
    { "pthread_cond_init", (uintptr_t)&bionic_pthread_cond_init },
    { "pthread_cond_destroy", (uintptr_t)&bionic_pthread_cond_destroy },
    { "pthread_cond_signal", (uintptr_t)&bionic_pthread_cond_signal },
    { "pthread_cond_broadcast", (uintptr_t)&bionic_pthread_cond_broadcast },
    { "pthread_cond_wait", (uintptr_t)&bionic_pthread_cond_wait },
    { "pthread_cond_timedwait", (uintptr_t)&bionic_pthread_cond_timedwait },
    { "pthread_cond_timedwait_relative_np", (uintptr_t)&bionic_pthread_cond_timedwait_relative_np },
    { "pthread_rwlock_init", (uintptr_t)&bionic_pthread_rwlock_init },
    { "pthread_rwlock_destroy", (uintptr_t)&bionic_pthread_rwlock_destroy },
    { "pthread_rwlock_rdlock", (uintptr_t)&bionic_pthread_rwlock_rdlock },
    { "pthread_rwlock_wrlock", (uintptr_t)&bionic_pthread_rwlock_wrlock },
    { "pthread_rwlock_unlock", (uintptr_t)&bionic_pthread_rwlock_unlock },
    { "pthread_once", (uintptr_t)&bionic_pthread_once },
    { "pthread_key_create", (uintptr_t)&bionic_pthread_key_create },
    { "pthread_key_delete", (uintptr_t)&bionic_pthread_key_delete },
    { "pthread_getspecific", (uintptr_t)&bionic_pthread_getspecific },
    { "pthread_setspecific", (uintptr_t)&bionic_pthread_setspecific },
    { "pthread_sigmask", (uintptr_t)&bionic_pthread_sigmask },
    { "__pthread_cleanup_push", (uintptr_t)&bionic_pthread_cleanup_push },
    { "__pthread_cleanup_pop", (uintptr_t)&bionic_pthread_cleanup_pop },
    { "sem_init", (uintptr_t)&bionic_sem_init },
    { "sem_destroy", (uintptr_t)&bionic_sem_destroy },
    { "sem_wait", (uintptr_t)&bionic_sem_wait },
    { "sem_trywait", (uintptr_t)&bionic_sem_trywait },
    { "sem_timedwait", (uintptr_t)&bionic_sem_timedwait },
    { "sem_post", (uintptr_t)&bionic_sem_post },
    { "sem_getvalue", (uintptr_t)&bionic_sem_getvalue },
    { "sem_open", (uintptr_t)&bionic_sem_open },

    // File I/O & mmap
    { "fopen", (uintptr_t)&bionic_fopen },
    { "fdopen", (uintptr_t)&bionic_fdopen },
    { "fclose", (uintptr_t)&bionic_fclose },
    { "fread", (uintptr_t)&bionic_fread },
    { "fwrite", (uintptr_t)&wrap_fwrite },
    { "fseek", (uintptr_t)&bionic_fseek },
    { "ftell", (uintptr_t)&bionic_ftell },
    { "fflush", (uintptr_t)&wrap_fflush },
    { "feof", (uintptr_t)&bionic_feof },
    { "ferror", (uintptr_t)&bionic_ferror },
    { "clearerr", (uintptr_t)&bionic_clearerr },
    { "fgets", (uintptr_t)&bionic_fgets },
    { "fputs", (uintptr_t)&wrap_fputs },
    { "fputc", (uintptr_t)&fputc },
    { "getc", (uintptr_t)&bionic_fgetc },
    { "setvbuf", (uintptr_t)&bionic_setvbuf },
    { "fprintf", (uintptr_t)&wrap_fprintf },
    { "vfprintf", (uintptr_t)&wrap_vfprintf },
    { "fscanf", (uintptr_t)&fscanf },
    { "printf", (uintptr_t)&wrap_printf },
    { "vprintf", (uintptr_t)&wrap_vprintf },
    { "puts", (uintptr_t)&wrap_puts },
    { "putchar", (uintptr_t)&putchar },
    { "perror", (uintptr_t)&perror },
    { "sprintf", (uintptr_t)&wrap_sprintf },
    { "vsprintf", (uintptr_t)&wrap_vsprintf },
    { "snprintf", (uintptr_t)&wrap_snprintf },
    { "vsnprintf", (uintptr_t)&wrap_vsnprintf },
    { "sscanf", (uintptr_t)&sscanf },
    { "open", (uintptr_t)&bionic_open },
    { "close", (uintptr_t)&bionic_close },
    { "read", (uintptr_t)&bionic_read },
    { "write", (uintptr_t)&bionic_write },
    { "writev", (uintptr_t)&bionic_writev },
    { "lseek", (uintptr_t)&bionic_lseek },
    { "lseek64", (uintptr_t)&bionic_lseek64 },
    { "stat", (uintptr_t)&bionic_stat },
    { "lstat", (uintptr_t)&bionic_lstat },
    { "fstat", (uintptr_t)&bionic_fstat },
    { "statfs", (uintptr_t)&bionic_statfs },
    { "access", (uintptr_t)&bionic_access },
    { "mkdir", (uintptr_t)&bionic_mkdir },
    { "unlink", (uintptr_t)&bionic_unlink },
    { "remove", (uintptr_t)&bionic_unlink },
    { "rmdir", (uintptr_t)&bionic_rmdir },
    { "rename", (uintptr_t)&bionic_rename },
    { "opendir", (uintptr_t)&bionic_opendir },
    { "readdir", (uintptr_t)&bionic_readdir },
    { "closedir", (uintptr_t)&bionic_closedir },
    { "realpath", (uintptr_t)&bionic_realpath },
    { "readlink", (uintptr_t)&bionic_readlink },
    { "getcwd", (uintptr_t)&bionic_getcwd },
    { "chdir", (uintptr_t)&bionic_chdir },
    { "fcntl", (uintptr_t)&bionic_fcntl },
    { "ioctl", (uintptr_t)&bionic_ioctl },
    { "flock", (uintptr_t)&bionic_flock },
    { "fsync", (uintptr_t)&bionic_fsync },
    { "ftruncate", (uintptr_t)&bionic_ftruncate },
    { "truncate", (uintptr_t)&bionic_truncate },
    { "mmap", (uintptr_t)&bionic_mmap_diag },
    { "munmap", (uintptr_t)&bionic_munmap },
    { "mprotect", (uintptr_t)&bionic_mprotect },
    { "msync", (uintptr_t)&bionic_msync },
    { "sendfile", (uintptr_t)&retm1_enosys },

    // Time / Process / Sys / Signals
    { "clock_gettime", (uintptr_t)&bionic_clock_gettime },
    { "clock_getres", (uintptr_t)&bionic_clock_getres },
    { "clock", (uintptr_t)&clock },
    { "time", (uintptr_t)&time },
    { "gettimeofday", (uintptr_t)&bionic_gettimeofday },
    { "nanosleep", (uintptr_t)&bionic_nanosleep },
    { "usleep", (uintptr_t)&bionic_usleep },
    { "sched_yield", (uintptr_t)&bionic_sched_yield },
    { "sched_get_priority_min", (uintptr_t)&bionic_sched_get_priority_min },
    { "sched_get_priority_max", (uintptr_t)&bionic_sched_get_priority_max },
    { "localtime", (uintptr_t)&localtime },
    { "gmtime", (uintptr_t)&gmtime },
    { "mktime", (uintptr_t)&mktime },
    { "difftime", (uintptr_t)&sfp_difftime },
    { "asctime", (uintptr_t)&asctime },
    { "strftime", (uintptr_t)&strftime },
    { "sysconf", (uintptr_t)&bionic_sysconf },
    { "uname", (uintptr_t)&bionic_uname },
    { "getpid", (uintptr_t)&bionic_getpid },
    { "gettid", (uintptr_t)&bionic_gettid },
    { "getuid", (uintptr_t)&bionic_getuid },
    { "getpwuid", (uintptr_t)&stub_getpwuid },
    { "getpriority", (uintptr_t)&bionic_getpriority },
    { "setpriority", (uintptr_t)&bionic_setpriority },
    { "prctl", (uintptr_t)&bionic_prctl },
    { "syscall", (uintptr_t)&bionic_syscall },
    { "sigaction", (uintptr_t)&bionic_sigaction },
    { "bsd_signal", (uintptr_t)&bionic_bsd_signal },
    { "sigsuspend", (uintptr_t)&bionic_sigsuspend },
    { "raise", (uintptr_t)&bionic_raise },
    { "kill", (uintptr_t)&bionic_kill },
    { "tgkill", (uintptr_t)&bionic_tgkill },
    { "abort", (uintptr_t)&bionic_abort },
    { "exit", (uintptr_t)&bionic_exit },
    { "setjmp", (uintptr_t)&setjmp },
    { "longjmp", (uintptr_t)&longjmp },
    { "sigsetjmp", (uintptr_t)&bionic_sigsetjmp },
    { "siglongjmp", (uintptr_t)&bionic_siglongjmp },
    { "getenv", (uintptr_t)&stub_getenv },
    { "setenv", (uintptr_t)&stub_setenv },
    { "unsetenv", (uintptr_t)&stub_unsetenv },
    { "setlocale", (uintptr_t)&setlocale },
    { "isatty", (uintptr_t)&stub_isatty },
    { "chmod", (uintptr_t)&stub_chmod },
    { "utime", (uintptr_t)&stub_utime },
    { "dup", (uintptr_t)&bionic_dup },
    { "dup2", (uintptr_t)&bionic_dup2 },
    { "pipe", (uintptr_t)&stub_pipe },
    { "fork", (uintptr_t)&stub_fork },
    { "execl", (uintptr_t)&stub_execl },
    { "waitpid", (uintptr_t)&stub_waitpid },
    { "ptrace", (uintptr_t)&stub_ptrace },
    { "popen", (uintptr_t)&stub_popen },
    { "pclose", (uintptr_t)&stub_pclose },
    { "poll", (uintptr_t)&stub_poll },
    { "select", (uintptr_t)&stub_select },

    // Memory / String / Stdlib
    { "malloc", (uintptr_t)&bionic_malloc },
    { "calloc", (uintptr_t)&bionic_calloc_diag },
    { "realloc", (uintptr_t)&bionic_realloc_diag },
    { "free", (uintptr_t)&bionic_free },
    { "memalign", (uintptr_t)&bionic_memalign },
    { "memcpy", (uintptr_t)&sceClibMemcpy },
    { "memmove", (uintptr_t)&sceClibMemmove },
    { "memset", (uintptr_t)&sceClibMemset },
    { "memcmp", (uintptr_t)&memcmp },
    { "memchr", (uintptr_t)&sceClibMemchr },
    { "memmem", (uintptr_t)&stub_memmem },
    { "strlen", (uintptr_t)&strlen },
    { "strnlen", (uintptr_t)&sceClibStrnlen },
    { "strcpy", (uintptr_t)&strcpy },
    { "strncpy", (uintptr_t)&strncpy },
    { "strlcpy", (uintptr_t)&stub_strlcpy },
    { "strcat", (uintptr_t)&strcat },
    { "strncat", (uintptr_t)&strncat },
    { "strcmp", (uintptr_t)&strcmp },
    { "strncmp", (uintptr_t)&sceClibStrncmp },
    { "strcasecmp", (uintptr_t)&strcasecmp },
    { "strncasecmp", (uintptr_t)&sceClibStrncasecmp },
    { "strchr", (uintptr_t)&sceClibStrchr },
    { "strrchr", (uintptr_t)&sceClibStrrchr },
    { "strstr", (uintptr_t)&sceClibStrstr },
    { "strpbrk", (uintptr_t)&strpbrk },
    { "strsep", (uintptr_t)&strsep },
    { "strdup", (uintptr_t)&strdup },
    { "strerror", (uintptr_t)&bionic_strerror },
    { "strcoll", (uintptr_t)&strcoll },
    { "strxfrm", (uintptr_t)&strxfrm },
    { "atoi", (uintptr_t)&atoi },
    { "atol", (uintptr_t)&atol },
    { "strtol", (uintptr_t)&strtol },
    { "strtoul", (uintptr_t)&strtoul },
    { "strtoull", (uintptr_t)&strtoull },
    { "strtod", (uintptr_t)&sfp_strtod },
    { "div", (uintptr_t)&div },
    { "qsort", (uintptr_t)&qsort },
    { "bsearch", (uintptr_t)&bsearch },
    { "lrand48", (uintptr_t)&stub_lrand48 },
    { "isalnum", (uintptr_t)&isalnum },
    { "isalpha", (uintptr_t)&isalpha },
    { "isspace", (uintptr_t)&isspace },
    { "tolower", (uintptr_t)&tolower },

    // Wide char
    { "btowc", (uintptr_t)&btowc },
    { "wctob", (uintptr_t)&wctob },
    { "mbrtowc", (uintptr_t)&mbrtowc },
    { "wcrtomb", (uintptr_t)&wcrtomb },
    { "wcslen", (uintptr_t)&wcslen },
    { "wcscoll", (uintptr_t)&wcscoll },
    { "wcsxfrm", (uintptr_t)&wcsxfrm },
    { "wcsftime", (uintptr_t)&wcsftime },
    { "wctype", (uintptr_t)&wctype },
    { "iswctype", (uintptr_t)&iswctype },
    { "towlower", (uintptr_t)&towlower },
    { "towupper", (uintptr_t)&towupper },
    { "wmemchr", (uintptr_t)&wmemchr },
    { "wmemcmp", (uintptr_t)&wmemcmp },
    { "wmemcpy", (uintptr_t)&wmemcpy },
    { "wmemmove", (uintptr_t)&wmemmove },
    { "wmemset", (uintptr_t)&wmemset },

    // Math (libm) via AAPCS softfp trampolines
    { "sin", (uintptr_t)&sfp_sin },
    { "sinf", (uintptr_t)&sfp_sinf },
    { "sinh", (uintptr_t)&sfp_sinh },
    { "cos", (uintptr_t)&sfp_cos },
    { "cosf", (uintptr_t)&sfp_cosf },
    { "cosh", (uintptr_t)&sfp_cosh },
    { "tan", (uintptr_t)&sfp_tan },
    { "tanf", (uintptr_t)&sfp_tanf },
    { "tanh", (uintptr_t)&sfp_tanh },
    { "asin", (uintptr_t)&sfp_asin },
    { "asinf", (uintptr_t)&sfp_asinf },
    { "acos", (uintptr_t)&sfp_acos },
    { "acosf", (uintptr_t)&sfp_acosf },
    { "atan", (uintptr_t)&sfp_atan },
    { "atanf", (uintptr_t)&sfp_atanf },
    { "atan2", (uintptr_t)&sfp_atan2 },
    { "atan2f", (uintptr_t)&sfp_atan2f },
    { "exp", (uintptr_t)&sfp_exp },
    { "expf", (uintptr_t)&sfp_expf },
    { "exp2", (uintptr_t)&sfp_exp2 },
    { "exp2f", (uintptr_t)&sfp_exp2f },
    { "log", (uintptr_t)&sfp_log },
    { "logf", (uintptr_t)&sfp_logf },
    { "log10", (uintptr_t)&sfp_log10 },
    { "log10f", (uintptr_t)&sfp_log10f },
    { "pow", (uintptr_t)&sfp_pow },
    { "powf", (uintptr_t)&sfp_powf },
    { "sqrt", (uintptr_t)&sfp_sqrt },
    { "sqrtf", (uintptr_t)&sfp_sqrtf },
    { "ceil", (uintptr_t)&sfp_ceil },
    { "ceilf", (uintptr_t)&sfp_ceilf },
    { "floor", (uintptr_t)&sfp_floor },
    { "floorf", (uintptr_t)&sfp_floorf },
    { "roundf", (uintptr_t)&sfp_roundf },
    { "rintf", (uintptr_t)&sfp_rintf },
    { "truncf", (uintptr_t)&sfp_truncf },
    { "fmod", (uintptr_t)&sfp_fmod },
    { "fmodf", (uintptr_t)&sfp_fmodf },
    { "fmaxf", (uintptr_t)&sfp_fmaxf },
    { "fminf", (uintptr_t)&sfp_fminf },
    { "modf", (uintptr_t)&sfp_modf },
    { "modff", (uintptr_t)&sfp_modff },
    { "frexp", (uintptr_t)&sfp_frexp },
    { "ldexp", (uintptr_t)&sfp_ldexp },
    { "ldexpf", (uintptr_t)&sfp_ldexpf },
    { "remainder", (uintptr_t)&sfp_remainder },

    // Offline networking stubs (cleanly fail without crashing Firebase/UnityWebRequest)
    { "socket", (uintptr_t)&retm1_enet },
    { "connect", (uintptr_t)&retm1_enet },
    { "bind", (uintptr_t)&retm1_enet },
    { "listen", (uintptr_t)&retm1_enet },
    { "accept", (uintptr_t)&retm1_enet },
    { "send", (uintptr_t)&retm1_enet },
    { "sendto", (uintptr_t)&retm1_enet },
    { "sendmsg", (uintptr_t)&retm1_enet },
    { "recv", (uintptr_t)&retm1_enet },
    { "recvfrom", (uintptr_t)&retm1_enet },
    { "recvmsg", (uintptr_t)&retm1_enet },
    { "shutdown", (uintptr_t)&ret0 },
    { "getsockname", (uintptr_t)&retm1_enet },
    { "getpeername", (uintptr_t)&retm1_enet },
    { "getsockopt", (uintptr_t)&retm1_enet },
    { "setsockopt", (uintptr_t)&ret0 },
    { "getaddrinfo", (uintptr_t)&retm1_enet },
    { "freeaddrinfo", (uintptr_t)&ret0 },
    { "getnameinfo", (uintptr_t)&retm1_enet },
    { "gai_strerror", (uintptr_t)&stub_gai_strerror },
    { "gethostbyname", (uintptr_t)&retnull },
    { "gethostbyaddr", (uintptr_t)&retnull },
    { "gethostname", (uintptr_t)&stub_gethostname },
    { "inet_addr", (uintptr_t)&stub_inet_addr },
    { "inet_aton", (uintptr_t)&stub_inet_aton },
    { "inet_ntoa", (uintptr_t)&stub_inet_ntoa },
    { "inet_pton", (uintptr_t)&stub_inet_pton },
    { "inet_ntop", (uintptr_t)&stub_inet_ntop },
};

int dynlib_resolve_module(const so_module *mod, int default_only) {
    return so_resolve(mod, g_default_dynlib, (int)sizeof(g_default_dynlib), default_only);
}

uintptr_t dynlib_lookup(const char *symbol) {
    if (!symbol) return 0;
    int n = (int)(sizeof(g_default_dynlib) / sizeof(g_default_dynlib[0]));
    for (int i = 0; i < n; i++) {
        if (strcmp(g_default_dynlib[i].symbol, symbol) == 0) {
            return g_default_dynlib[i].func;
        }
    }
    return 0;
}

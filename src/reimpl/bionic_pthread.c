#include "reimpl/bionic_pthread.h"
#include "reimpl/logger.h"
#include "reimpl/egl_shim.h"
#include "reimpl/hang_diag.h"
#include <psp2/kernel/cpu.h>
#include "loader/so_util.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <sys/time.h>
#include <psp2/kernel/processmgr.h>
#include <psp2/kernel/threadmgr.h>
#include <psp2/rtc.h>

static uint64_t abstime_diff_us(const struct timespec *abstime) {
    uint64_t tgt_us = (uint64_t)abstime->tv_sec * 1000000ULL + (uint64_t)abstime->tv_nsec / 1000ULL;
    uint64_t now_us;
    // Detect CLOCK_MONOTONIC timestamps (uptime seconds < 1e9) vs CLOCK_REALTIME (Unix epoch >= 1e9)
    if (abstime->tv_sec < 1000000000L) {
        now_us = sceKernelGetProcessTimeWide();
    } else {
        struct timeval tv;
        gettimeofday(&tv, NULL);
        now_us = (uint64_t)tv.tv_sec * 1000000ULL + (uint64_t)tv.tv_usec;
    }
    return (tgt_us > now_us) ? (tgt_us - now_us) : 0ULL;
}

static void log_long_wait_timeout(const char *kind, uint64_t waited_us, void *lr) {
    if (waited_us < 500000ULL) return;
    static volatile uint32_t cnt = 0;
    uint32_t n = __atomic_add_fetch(&cnt, 1, __ATOMIC_RELAXED);
    if (n <= 20u || (n % 50u) == 0u) {
        so_module *m = so_find_module_by_addr((uintptr_t)lr);
        LOGW("[WAIT-TIMEOUT] #%u %s waited=%.1fms tid=0x%x lr=%p (%s+0x%x)",
             (unsigned)n, kind, (double)waited_us / 1000.0,
             (unsigned)sceKernelGetThreadId(), lr,
             (m && m->soname) ? m->soname : "loader",
             m ? (unsigned)((uintptr_t)lr - m->load_addr) : 0u);
    }
}

#define BIONIC_MUTEX_INIT_NORMAL     0x0000u
#define BIONIC_MUTEX_INIT_RECURSIVE  0x4000u
#define BIONIC_MUTEX_INIT_ERRORCHECK 0x8000u

#define BIONIC_MUTEX_TYPE_NORMAL     0
#define BIONIC_MUTEX_TYPE_RECURSIVE  1
#define BIONIC_MUTEX_TYPE_ERRORCHECK 2

#define BIONIC_DETACHED_FLAG         0x00000001u

static SceKernelLwMutexWork g_init_mtx;
static volatile int g_init_mtx_ready = 0;

static void lock_init_mtx(void) {
    int expected = 0;
    if (__atomic_compare_exchange_n(&g_init_mtx_ready, &expected, 1, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
        sceKernelCreateLwMutex(&g_init_mtx, "bionic_pthr_init", 0, 0, NULL);
        __atomic_store_n(&g_init_mtx_ready, 2, __ATOMIC_RELEASE);
    } else {
        while (__atomic_load_n(&g_init_mtx_ready, __ATOMIC_ACQUIRE) != 2) sceKernelDelayThread(100);
    }
    sceKernelLockLwMutex(&g_init_mtx, 1, NULL);
}

static void unlock_init_mtx(void) {
    sceKernelUnlockLwMutex(&g_init_mtx, 1);
}

static inline int is_heap_ptr(uint32_t v) {
    return (v >= 0x80000000u && (v & 3u) == 0);
}

static SceKernelLwMutexWork *alloc_lw_mutex(int recursive) {
    SceKernelLwMutexWork *m = (SceKernelLwMutexWork *)calloc(1, sizeof(SceKernelLwMutexWork));
    if (!m) return NULL;
    unsigned int attr = recursive ? SCE_KERNEL_MUTEX_ATTR_RECURSIVE : 0;
    if (sceKernelCreateLwMutex(m, "bionic_mtx", attr, 0, NULL) < 0) {
        free(m);
        return NULL;
    }
    return m;
}

static inline SceKernelLwMutexWork *ensure_mutex(bionic_mutex_t *m) {
    if (!m) return NULL;
    uint32_t v = __atomic_load_n(&m->value, __ATOMIC_ACQUIRE);
    if (is_heap_ptr(v)) return (SceKernelLwMutexWork *)(uintptr_t)v;
    lock_init_mtx();
    v = m->value;
    if (!is_heap_ptr(v)) {
        int rec = (v == BIONIC_MUTEX_INIT_RECURSIVE) ? 1 : 0;
        SceKernelLwMutexWork *real = alloc_lw_mutex(rec);
        __atomic_store_n(&m->value, (uint32_t)(uintptr_t)real, __ATOMIC_RELEASE);
        v = m->value;
    }
    unlock_init_mtx();
    return (SceKernelLwMutexWork *)(uintptr_t)v;
}

typedef struct {
    SceKernelLwCondWork cond;
    SceKernelLwMutexWork *mtx;
    volatile int created;
} vita_cond_impl;

static vita_cond_impl *ensure_cond(bionic_cond_t *c, SceKernelLwMutexWork *mtx) {
    if (!c) return NULL;
    uint32_t v = __atomic_load_n(&c->value, __ATOMIC_ACQUIRE);
    vita_cond_impl *impl = is_heap_ptr(v) ? (vita_cond_impl *)(uintptr_t)v : NULL;
    if (!impl) {
        lock_init_mtx();
        v = c->value;
        if (!is_heap_ptr(v)) {
            impl = (vita_cond_impl *)calloc(1, sizeof(vita_cond_impl));
            __atomic_store_n(&c->value, (uint32_t)(uintptr_t)impl, __ATOMIC_RELEASE);
        } else {
            impl = (vita_cond_impl *)(uintptr_t)v;
        }
        unlock_init_mtx();
    }
    if (impl && mtx && !__atomic_load_n(&impl->created, __ATOMIC_ACQUIRE)) {
        lock_init_mtx();
        if (!impl->created) {
            if (sceKernelCreateLwCond(&impl->cond, "bionic_cond", 0, mtx, NULL) >= 0) {
                impl->mtx = mtx;
                __atomic_store_n(&impl->created, 1, __ATOMIC_RELEASE);
            }
        }
        unlock_init_mtx();
    }
    return impl;
}

typedef struct {
    SceUID sema;
    volatile int count;
} vita_sem_impl;

static inline vita_sem_impl *ensure_sem(bionic_sem_t *s) {
    if (!s || !is_heap_ptr(s->value)) return NULL;
    return (vita_sem_impl *)(uintptr_t)s->value;
}

typedef struct { void *(*start)(void *); void *arg; } diag_start_arg;
static void diag_pthread_cleanup(void *unused) { (void)unused; diag_unregister_thread(); }
static void *diag_pthread_entry(void *opaque) {
    diag_start_arg data = *(diag_start_arg *)opaque; free(opaque);
    void *result;
    int worker_mask = egl_shim_worker_cpu_mask();
    if (worker_mask) {
        sceKernelChangeThreadCpuAffinityMask(sceKernelGetThreadId(), worker_mask);
    }
    diag_register_thread();
    pthread_cleanup_push(diag_pthread_cleanup, NULL);
    result = data.start(data.arg);
    pthread_cleanup_pop(1);
    return result;
}

int bionic_pthread_create(pthread_t *thread, const bionic_pthread_attr_t *attr, void *(*start)(void *), void *arg) {
    pthread_attr_t a;
    pthread_attr_init(&a);
    size_t stksz = (attr && attr->stack_size > 0) ? attr->stack_size : (256 * 1024);
    if (stksz < 128 * 1024) stksz = 128 * 1024;
    if (stksz > 2 * 1024 * 1024) stksz = 2 * 1024 * 1024;
    pthread_attr_setstacksize(&a, stksz);
    if (attr && (attr->flags & BIONIC_DETACHED_FLAG)) {
        pthread_attr_setdetachstate(&a, PTHREAD_CREATE_DETACHED);
    }
    diag_start_arg *wrapped = malloc(sizeof(*wrapped));
    if (!wrapped) { pthread_attr_destroy(&a); return ENOMEM; }
    wrapped->start = start; wrapped->arg = arg;
    int rc = pthread_create(thread, &a, diag_pthread_entry, wrapped);
    if (rc) free(wrapped);
    pthread_attr_destroy(&a);
    return rc;
}

int bionic_pthread_join(pthread_t thread, void **retval) { return pthread_join(thread, retval); }
int bionic_pthread_detach(pthread_t thread) { return pthread_detach(thread); }
pthread_t bionic_pthread_self(void) { return pthread_self(); }
int bionic_pthread_equal(pthread_t t1, pthread_t t2) { return pthread_equal(t1, t2); }
int bionic_pthread_kill(pthread_t thread, int sig) {
    (void)thread;
    // PS Vita has no POSIX async thread signals. Return ESRCH for non-zero signals
    // so Boehm GC (GC_suspend_all/resume_all) does not deadlock waiting on GC_suspend_ack_sem.
    if (sig == 0) return 0;
    return ESRCH;
}
int bionic_pthread_setname_np(pthread_t thread, const char *name) { (void)thread; (void)name; return 0; }
int bionic_pthread_setschedparam(pthread_t thread, int policy, const void *param) { (void)thread; (void)policy; (void)param; return 0; }
int bionic_pthread_getschedparam(pthread_t thread, int *policy, void *param) {
    (void)thread;
    if (policy) *policy = 0;
    if (param) memset(param, 0, sizeof(int));
    return 0;
}

int bionic_pthread_getattr_np(pthread_t thread, bionic_pthread_attr_t *attr) {
    (void)thread;
    if (!attr) return EINVAL;
    memset(attr, 0, sizeof(*attr));
    SceKernelThreadInfo info;
    memset(&info, 0, sizeof(info));
    info.size = sizeof(info);
    if (sceKernelGetThreadInfo(sceKernelGetThreadId(), &info) >= 0 && info.stack && info.stackSize >= 4096) {
        attr->stack_base = info.stack;
        attr->stack_size = info.stackSize;
    } else {
        int dummy = 0;
        attr->stack_base = (void *)(((uintptr_t)&dummy - 512 * 1024) & ~0xfffu);
        attr->stack_size = 1024 * 1024;
    }
    return 0;
}

int bionic_pthread_attr_init(bionic_pthread_attr_t *attr) {
    if (!attr) return EINVAL;
    memset(attr, 0, sizeof(*attr));
    attr->stack_size = 256 * 1024;
    return 0;
}
int bionic_pthread_attr_destroy(bionic_pthread_attr_t *attr) { (void)attr; return 0; }
int bionic_pthread_attr_setdetachstate(bionic_pthread_attr_t *attr, int state) {
    if (!attr) return EINVAL;
    if (state) attr->flags |= BIONIC_DETACHED_FLAG;
    else attr->flags &= ~BIONIC_DETACHED_FLAG;
    return 0;
}
int bionic_pthread_attr_getdetachstate(const bionic_pthread_attr_t *attr, int *state) {
    if (!attr || !state) return EINVAL;
    *state = (attr->flags & BIONIC_DETACHED_FLAG) ? 1 : 0;
    return 0;
}
int bionic_pthread_attr_setstacksize(bionic_pthread_attr_t *attr, size_t stacksize) {
    if (!attr) return EINVAL;
    attr->stack_size = stacksize;
    return 0;
}
int bionic_pthread_attr_getstacksize(const bionic_pthread_attr_t *attr, size_t *stacksize) {
    if (!attr || !stacksize) return EINVAL;
    *stacksize = attr->stack_size ? attr->stack_size : (256 * 1024);
    return 0;
}
int bionic_pthread_attr_getstack(const bionic_pthread_attr_t *attr, void **stackaddr, size_t *stacksize) {
    if (!attr) return EINVAL;
    if (stackaddr) *stackaddr = attr->stack_base;
    if (stacksize) *stacksize = attr->stack_size;
    return 0;
}
int bionic_pthread_attr_setschedpolicy(bionic_pthread_attr_t *attr, int policy) {
    if (!attr) return EINVAL;
    attr->sched_policy = policy;
    return 0;
}
int bionic_pthread_attr_setschedparam(bionic_pthread_attr_t *attr, const void *param) {
    if (!attr || !param) return EINVAL;
    attr->sched_priority = *(const int32_t *)param;
    return 0;
}

int bionic_pthread_mutexattr_init(bionic_mutexattr_t *attr) { if (attr) *attr = BIONIC_MUTEX_TYPE_NORMAL; return 0; }
int bionic_pthread_mutexattr_destroy(bionic_mutexattr_t *attr) { (void)attr; return 0; }
int bionic_pthread_mutexattr_settype(bionic_mutexattr_t *attr, int type) { if (attr) *attr = (uint32_t)type; return 0; }

int bionic_pthread_mutex_init(bionic_mutex_t *mutex, const bionic_mutexattr_t *attr) {
    if (!mutex) return EINVAL;
    int rec = (attr && *attr == BIONIC_MUTEX_TYPE_RECURSIVE) ? 1 : 0;
    SceKernelLwMutexWork *real = alloc_lw_mutex(rec);
    if (!real) return ENOMEM;
    mutex->value = (uint32_t)(uintptr_t)real;
    return 0;
}

int bionic_pthread_mutex_destroy(bionic_mutex_t *mutex) {
    if (!mutex || !is_heap_ptr(mutex->value)) return 0;
    SceKernelLwMutexWork *real = (SceKernelLwMutexWork *)(uintptr_t)mutex->value;
    sceKernelDeleteLwMutex(real);
    free(real);
    mutex->value = 0;
    return 0;
}

int bionic_pthread_mutex_lock(bionic_mutex_t *mutex) {
    SceKernelLwMutexWork *real = ensure_mutex(mutex);
    if (!real) return EINVAL;
    int rc = sceKernelLockLwMutex(real, 1, NULL);
    return (rc >= 0) ? 0 : EINVAL;
}

int bionic_pthread_mutex_trylock(bionic_mutex_t *mutex) {
    SceKernelLwMutexWork *real = ensure_mutex(mutex);
    if (!real) return EINVAL;
    int rc = sceKernelTryLockLwMutex(real, 1);
    return (rc >= 0) ? 0 : EBUSY;
}

int bionic_pthread_mutex_unlock(bionic_mutex_t *mutex) {
    if (!mutex || !is_heap_ptr(mutex->value)) return 0;
    int rc = sceKernelUnlockLwMutex((SceKernelLwMutexWork *)(uintptr_t)mutex->value, 1);
    return (rc >= 0) ? 0 : EINVAL;
}

int bionic_pthread_condattr_init(bionic_condattr_t *attr) { if (attr) *attr = 0; return 0; }
int bionic_pthread_condattr_destroy(bionic_condattr_t *attr) { (void)attr; return 0; }

int bionic_pthread_cond_init(bionic_cond_t *cond, const bionic_condattr_t *attr) {
    (void)attr;
    if (!cond) return EINVAL;
    vita_cond_impl *impl = (vita_cond_impl *)calloc(1, sizeof(vita_cond_impl));
    if (!impl) return ENOMEM;
    cond->value = (uint32_t)(uintptr_t)impl;
    return 0;
}

int bionic_pthread_cond_destroy(bionic_cond_t *cond) {
    if (!cond || !is_heap_ptr(cond->value)) return 0;
    vita_cond_impl *impl = (vita_cond_impl *)(uintptr_t)cond->value;
    if (impl->created) {
        sceKernelDeleteLwCond(&impl->cond);
    }
    free(impl);
    cond->value = 0;
    return 0;
}

int bionic_pthread_cond_signal(bionic_cond_t *cond) {
    if (!cond || !is_heap_ptr(cond->value)) return 0;
    vita_cond_impl *impl = (vita_cond_impl *)(uintptr_t)cond->value;
    if (!__atomic_load_n(&impl->created, __ATOMIC_ACQUIRE)) return 0;
    return (sceKernelSignalLwCond(&impl->cond) >= 0) ? 0 : EINVAL;
}

int bionic_pthread_cond_broadcast(bionic_cond_t *cond) {
    if (!cond || !is_heap_ptr(cond->value)) return 0;
    vita_cond_impl *impl = (vita_cond_impl *)(uintptr_t)cond->value;
    if (!__atomic_load_n(&impl->created, __ATOMIC_ACQUIRE)) return 0;
    return (sceKernelSignalLwCondAll(&impl->cond) >= 0) ? 0 : EINVAL;
}

int bionic_pthread_cond_wait(bionic_cond_t *cond, bionic_mutex_t *mutex) {
    SceKernelLwMutexWork *rm = ensure_mutex(mutex);
    vita_cond_impl *impl = ensure_cond(cond, rm);
    if (!impl || !rm || !impl->created) return EINVAL;
    int rc = sceKernelWaitLwCond(&impl->cond, NULL);
    return (rc >= 0) ? 0 : EINVAL;
}

int bionic_pthread_cond_timedwait(bionic_cond_t *cond, bionic_mutex_t *mutex, const struct timespec *abstime) {
    if (!abstime) return bionic_pthread_cond_wait(cond, mutex);
    SceKernelLwMutexWork *rm = ensure_mutex(mutex);
    vita_cond_impl *impl = ensure_cond(cond, rm);
    if (!impl || !rm || !impl->created) return EINVAL;
    uint64_t diff = abstime_diff_us(abstime);
    if (diff == 0) return ETIMEDOUT;
    SceUInt to = (diff > 0x7fffffffULL) ? 0x7fffffffU : (SceUInt)diff;
    uint64_t t0 = sceKernelGetProcessTimeWide();
    int rc = sceKernelWaitLwCond(&impl->cond, &to);
    if (rc >= 0) return 0;
    log_long_wait_timeout("cond_timedwait", sceKernelGetProcessTimeWide() - t0, __builtin_return_address(0));
    return ETIMEDOUT;
}

int bionic_pthread_cond_timedwait_relative_np(bionic_cond_t *cond, bionic_mutex_t *mutex, const struct timespec *reltime) {
    if (!reltime) return bionic_pthread_cond_wait(cond, mutex);
    SceKernelLwMutexWork *rm = ensure_mutex(mutex);
    vita_cond_impl *impl = ensure_cond(cond, rm);
    if (!impl || !rm || !impl->created) return EINVAL;
    uint64_t us = (uint64_t)reltime->tv_sec * 1000000ULL + (uint64_t)reltime->tv_nsec / 1000ULL;
    if (us == 0) return ETIMEDOUT;
    SceUInt to = (us > 0x7fffffffULL) ? 0x7fffffffU : (SceUInt)us;
    uint64_t t0 = sceKernelGetProcessTimeWide();
    int rc = sceKernelWaitLwCond(&impl->cond, &to);
    if (rc >= 0) return 0;
    log_long_wait_timeout("cond_timedwait_rel", sceKernelGetProcessTimeWide() - t0, __builtin_return_address(0));
    return ETIMEDOUT;
}

// rwlock backed by recursive SceKernelLwMutexWork in words[0]
int bionic_pthread_rwlock_init(bionic_rwlock_t *rw, const void *attr) {
    (void)attr;
    if (!rw) return EINVAL;
    memset(rw, 0, sizeof(*rw));
    SceKernelLwMutexWork *m = alloc_lw_mutex(1);
    if (!m) return ENOMEM;
    rw->words[0] = (uint32_t)(uintptr_t)m;
    return 0;
}
int bionic_pthread_rwlock_destroy(bionic_rwlock_t *rw) {
    if (!rw || !is_heap_ptr(rw->words[0])) return 0;
    SceKernelLwMutexWork *m = (SceKernelLwMutexWork *)(uintptr_t)rw->words[0];
    sceKernelDeleteLwMutex(m);
    free(m);
    rw->words[0] = 0;
    return 0;
}
static SceKernelLwMutexWork *ensure_rwlock_mtx(bionic_rwlock_t *rw) {
    if (!rw) return NULL;
    if (!is_heap_ptr(rw->words[0])) {
        lock_init_mtx();
        if (!is_heap_ptr(rw->words[0])) {
            rw->words[0] = (uint32_t)(uintptr_t)alloc_lw_mutex(1);
        }
        unlock_init_mtx();
    }
    return (SceKernelLwMutexWork *)(uintptr_t)rw->words[0];
}
int bionic_pthread_rwlock_rdlock(bionic_rwlock_t *rw) {
    SceKernelLwMutexWork *m = ensure_rwlock_mtx(rw);
    return (m && sceKernelLockLwMutex(m, 1, NULL) >= 0) ? 0 : EINVAL;
}
int bionic_pthread_rwlock_wrlock(bionic_rwlock_t *rw) {
    SceKernelLwMutexWork *m = ensure_rwlock_mtx(rw);
    return (m && sceKernelLockLwMutex(m, 1, NULL) >= 0) ? 0 : EINVAL;
}
int bionic_pthread_rwlock_unlock(bionic_rwlock_t *rw) {
    if (!rw || !is_heap_ptr(rw->words[0])) return 0;
    return (sceKernelUnlockLwMutex((SceKernelLwMutexWork *)(uintptr_t)rw->words[0], 1) >= 0) ? 0 : EINVAL;
}

int bionic_pthread_once(bionic_once_t *once_control, void (*init_routine)(void)) {
    if (!once_control || !init_routine) return EINVAL;
    if (__atomic_load_n(once_control, __ATOMIC_ACQUIRE) == 1) return 0;
    lock_init_mtx();
    if (*once_control == 0) {
        *once_control = 2;
        unlock_init_mtx();
        init_routine();
        __atomic_store_n(once_control, 1, __ATOMIC_RELEASE);
        return 0;
    }
    unlock_init_mtx();
    while (__atomic_load_n(once_control, __ATOMIC_ACQUIRE) != 1) {
        sceKernelDelayThread(100);
    }
    return 0;
}

int bionic_pthread_key_create(pthread_key_t *key, void (*destructor)(void *)) {
    return pthread_key_create(key, destructor);
}
int bionic_pthread_key_delete(pthread_key_t key) { return pthread_key_delete(key); }
void *bionic_pthread_getspecific(pthread_key_t key) { return pthread_getspecific(key); }
int bionic_pthread_setspecific(pthread_key_t key, const void *value) { return pthread_setspecific(key, value); }
int bionic_pthread_sigmask(int how, const void *set, void *oldset) { (void)how; (void)set; (void)oldset; return 0; }

typedef struct {
    void *prev;
    void (*routine)(void *);
    void *arg;
} bionic_cleanup_t;

void bionic_pthread_cleanup_push(void *c, void (*routine)(void *), void *arg) {
    bionic_cleanup_t *cl = (bionic_cleanup_t *)c;
    if (cl) { cl->prev = NULL; cl->routine = routine; cl->arg = arg; }
}
void bionic_pthread_cleanup_pop(void *c, int execute) {
    bionic_cleanup_t *cl = (bionic_cleanup_t *)c;
    if (cl && execute && cl->routine) cl->routine(cl->arg);
}

int bionic_sem_init(bionic_sem_t *sem, int pshared, unsigned int value) {
    (void)pshared;
    if (!sem) { errno = EINVAL; return -1; }
    vita_sem_impl *s = (vita_sem_impl *)calloc(1, sizeof(vita_sem_impl));
    if (!s) { errno = ENOMEM; return -1; }
    s->sema = sceKernelCreateSema("bionic_sem", 0, (int)value, 0x7fffffff, NULL);
    if (s->sema < 0) { free(s); errno = ENOMEM; return -1; }
    s->count = (int)value;
    sem->value = (uint32_t)(uintptr_t)s;
    return 0;
}
int bionic_sem_destroy(bionic_sem_t *sem) {
    vita_sem_impl *s = ensure_sem(sem);
    if (!s) return 0;
    sceKernelDeleteSema(s->sema);
    free(s);
    sem->value = 0;
    return 0;
}
int bionic_sem_wait(bionic_sem_t *sem) {
    vita_sem_impl *s = ensure_sem(sem);
    if (!s) { errno = EINVAL; return -1; }
    int rc = sceKernelWaitSema(s->sema, 1, NULL);
    if (rc >= 0) __atomic_sub_fetch(&s->count, 1, __ATOMIC_RELAXED);
    return (rc >= 0) ? 0 : -1;
}
int bionic_sem_trywait(bionic_sem_t *sem) {
    vita_sem_impl *s = ensure_sem(sem);
    if (!s) { errno = EINVAL; return -1; }
    int rc = sceKernelPollSema(s->sema, 1);
    if (rc >= 0) {
        __atomic_sub_fetch(&s->count, 1, __ATOMIC_RELAXED);
        return 0;
    }
    errno = EAGAIN;
    return -1;
}
int bionic_sem_timedwait(bionic_sem_t *sem, const struct timespec *abstime) {
    vita_sem_impl *s = ensure_sem(sem);
    if (!s) { errno = EINVAL; return -1; }
    if (!abstime) return bionic_sem_wait(sem);
    uint64_t diff = abstime_diff_us(abstime);
    if (diff == 0) {
        int prc = sceKernelPollSema(s->sema, 1);
        if (prc >= 0) {
            __atomic_sub_fetch(&s->count, 1, __ATOMIC_RELAXED);
            return 0;
        }
        errno = ETIMEDOUT;
        return -1;
    }
    SceUInt timeout = (diff > 0x7fffffffULL) ? 0x7fffffffU : (SceUInt)diff;
    uint64_t t0 = sceKernelGetProcessTimeWide();
    int rc = sceKernelWaitSema(s->sema, 1, &timeout);
    if (rc >= 0) {
        __atomic_sub_fetch(&s->count, 1, __ATOMIC_RELAXED);
        return 0;
    }
    log_long_wait_timeout("sem_timedwait", sceKernelGetProcessTimeWide() - t0, __builtin_return_address(0));
    errno = ETIMEDOUT;
    return -1;
}
int bionic_sem_post(bionic_sem_t *sem) {
    vita_sem_impl *s = ensure_sem(sem);
    if (!s) { errno = EINVAL; return -1; }
    __atomic_add_fetch(&s->count, 1, __ATOMIC_RELAXED);
    return (sceKernelSignalSema(s->sema, 1) >= 0) ? 0 : -1;
}
int bionic_sem_getvalue(bionic_sem_t *sem, int *sval) {
    vita_sem_impl *s = ensure_sem(sem);
    if (!s || !sval) { errno = EINVAL; return -1; }
    *sval = __atomic_load_n(&s->count, __ATOMIC_RELAXED);
    return 0;
}
void *bionic_sem_open(const char *name, int oflag, ...) {
    (void)name; (void)oflag;
    errno = ENOSYS;
    return (void *)-1;
}

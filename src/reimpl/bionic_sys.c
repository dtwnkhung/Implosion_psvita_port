#include "reimpl/bionic_sys.h"
#include "reimpl/dynlib.h"
#include "reimpl/egl_shim.h"
#include "reimpl/video_vita.h"
#include "reimpl/logger.h"
#include "loader/so_util.h"

#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <psp2/kernel/clib.h>
#include <psp2/kernel/processmgr.h>
#include <psp2/kernel/threadmgr.h>
#include <psp2/rtc.h>

#define UNIX_EPOCH_US 62135587294000000ULL

uintptr_t bionic_stack_chk_guard = 0xDEADBEEFu;

// Real POSIX/Bionic environment table so IL2CPP startup env vars (especially
// MONO_REFLECTION_SERIALIZER=yes and MONO_XMLSERIALIZER_THS=no, required for
// BinaryFormatter on IL2CPP AOT without System.Reflection.Emit) persist cleanly
// across getenv(), setenv(), unsetenv(), putenv(), and extern char **environ.
#define BIONIC_ENV_MAX 64
#define BIONIC_ENV_BUF 256
static char  g_env_storage[BIONIC_ENV_MAX][BIONIC_ENV_BUF];
static char *g_env_ptrs[BIONIC_ENV_MAX + 1];
static int   g_env_count = 0;
static int   g_env_inited = 0;
static SceKernelLwMutexWork g_env_mtx;
char **bionic_environ = g_env_ptrs;

static void env_ensure_init_locked(void) {
    if (g_env_inited) return;
    g_env_inited = 1;
    static const char *const k_defaults[] = {
        "HOME=" DATA_PATH,
        "TMPDIR=" DATA_PATH "cache",
        "TMP=" DATA_PATH "cache",
        "MONO_REFLECTION_SERIALIZER=yes",
        "MONO_XMLSERIALIZER_THS=no",
    };
    g_env_count = 0;
    for (size_t i = 0; i < sizeof(k_defaults) / sizeof(k_defaults[0]); i++) {
        snprintf(g_env_storage[g_env_count], BIONIC_ENV_BUF, "%s", k_defaults[i]);
        g_env_ptrs[g_env_count] = g_env_storage[g_env_count];
        g_env_count++;
    }
    g_env_ptrs[g_env_count] = NULL;
}

static void env_lock(void) {
    static volatile int mtx_state = 0;
    if (__atomic_load_n(&mtx_state, __ATOMIC_ACQUIRE) != 2) {
        int expected = 0;
        if (__atomic_compare_exchange_n(&mtx_state, &expected, 1, 0, __ATOMIC_ACQ_REL, __ATOMIC_RELAXED)) {
            sceKernelCreateLwMutex(&g_env_mtx, "bionic_env", SCE_KERNEL_MUTEX_ATTR_RECURSIVE, 0, NULL);
            __atomic_store_n(&mtx_state, 2, __ATOMIC_RELEASE);
        } else {
            while (__atomic_load_n(&mtx_state, __ATOMIC_ACQUIRE) != 2) {
                sceKernelDelayThread(100);
            }
        }
    }
    sceKernelLockLwMutex(&g_env_mtx, 1, NULL);
    env_ensure_init_locked();
}

static void env_unlock(void) {
    sceKernelUnlockLwMutex(&g_env_mtx, 1);
}

static int env_find_locked(const char *name, size_t nlen) {
    for (int i = 0; i < g_env_count; i++) {
        if (strncmp(g_env_storage[i], name, nlen) == 0 && g_env_storage[i][nlen] == '=') {
            return i;
        }
    }
    return -1;
}

char *bionic_getenv(const char *name) {
    if (!name || !name[0] || strchr(name, '=') != NULL) return NULL;
    size_t nlen = strlen(name);
    env_lock();
    int idx = env_find_locked(name, nlen);
    char *val = (idx >= 0) ? (g_env_storage[idx] + nlen + 1) : NULL;
    env_unlock();
    return val;
}

int bionic_setenv(const char *name, const char *value, int overwrite) {
    if (!name || !name[0] || strchr(name, '=') != NULL || !value) {
        errno = EINVAL;
        return -1;
    }
    size_t nlen = strlen(name);
    env_lock();
    int idx = env_find_locked(name, nlen);
    if (idx >= 0) {
        if (overwrite) {
            snprintf(g_env_storage[idx], BIONIC_ENV_BUF, "%s=%s", name, value);
        }
        env_unlock();
        return 0;
    }
    if (g_env_count >= BIONIC_ENV_MAX) {
        env_unlock();
        errno = ENOMEM;
        return -1;
    }
    snprintf(g_env_storage[g_env_count], BIONIC_ENV_BUF, "%s=%s", name, value);
    g_env_ptrs[g_env_count] = g_env_storage[g_env_count];
    g_env_count++;
    g_env_ptrs[g_env_count] = NULL;
    env_unlock();
    LOGI("[ENV] setenv(%s=%s)", name, value);
    return 0;
}

int bionic_unsetenv(const char *name) {
    if (!name || !name[0] || strchr(name, '=') != NULL) {
        errno = EINVAL;
        return -1;
    }
    size_t nlen = strlen(name);
    env_lock();
    int idx = env_find_locked(name, nlen);
    if (idx >= 0) {
        for (int i = idx; i < g_env_count - 1; i++) {
            memcpy(g_env_storage[i], g_env_storage[i + 1], BIONIC_ENV_BUF);
            g_env_ptrs[i] = g_env_storage[i];
        }
        g_env_count--;
        g_env_ptrs[g_env_count] = NULL;
    }
    env_unlock();
    return 0;
}

int bionic_putenv(char *string) {
    if (!string) return -1;
    const char *eq = strchr(string, '=');
    if (!eq || eq == string) return bionic_unsetenv(string);
    char key[128];
    size_t klen = (size_t)(eq - string);
    if (klen >= sizeof(key)) klen = sizeof(key) - 1;
    memcpy(key, string, klen);
    key[klen] = '\0';
    return bionic_setenv(key, eq + 1, 1);
}

static const char *g_dlerror_msg = NULL;

#define DL_HANDLE_GLES     ((void *)0x1001)
#define DL_HANDLE_EGL      ((void *)0x1002)
#define DL_HANDLE_ANDROID  ((void *)0x1003)
#define DL_HANDLE_LIBC     ((void *)0x1004)
#define DL_HANDLE_FIREBASE ((void *)0x1005)
#define DL_HANDLE_BLUEDOVE ((void *)0x1006)

// Offline third-party Google Firebase C++ SDK (SWIG P/Invoke) stubs for PS Vita
typedef char *(*fb_swig_str_cb_t)(const char *);
static fb_swig_str_cb_t g_fb_str_cb = NULL;
static void fb_register_str_cb(fb_swig_str_cb_t cb) { g_fb_str_cb = cb; }
static int fb_ret0(void) { return 0; }
static void *fb_ret_handle(void) { return (void *)0xF1BA0001; }
static char *fb_ret_default_name(void) {
    return g_fb_str_cb ? g_fb_str_cb("[DEFAULT]") : "[DEFAULT]";
}
static char *fb_ret_empty_str(void) {
    return g_fb_str_cb ? g_fb_str_cb("") : "";
}

static void bd_render_event_noop(int event_id) { (void)event_id; }
static void *bd_get_render_event_func(void) { return (void *)&bd_render_event_noop; }

static const char *prio_str(int p) {
    switch (p) {
        case 2: return "AND-V";
        case 3: return "AND-D";
        case 4: return "AND-I";
        case 5: return "AND-W";
        case 6: return "AND-E";
        case 7: return "AND-F";
        default: return "AND";
    }
}

// Rate-limit repeated Android/Unity log messages (first 3 occurrences + periodic repeat counts)
// so Unity error/stack-trace storms cannot stall SD card I/O on real PS Vita (L2).
#define AND_LOG_BUCKETS 32
typedef struct {
    uint32_t hash;
    uint32_t count;
} AndLogRec;
static AndLogRec g_and_log_rl[AND_LOG_BUCKETS];
static uint32_t  g_and_log_rl_next = 0;

static uint32_t hash_and_msg_prefix(int prio, const char *tag, const char *text) {
    uint32_t h = 2166136261u ^ (uint32_t)prio;
    if (tag) {
        for (const char *p = tag; *p; p++) h = (h ^ (uint8_t)*p) * 16777619u;
    }
    if (text) {
        for (int i = 0; i < 80 && text[i] && text[i] != '\n' && text[i] != '\r'; i++) {
            h = (h ^ (uint8_t)text[i]) * 16777619u;
        }
    }
    return h ? h : 1u;
}

static void emit_android_log_rl(int prio, const char *tag, const char *text) {
    const char *t = tag ? tag : "?";
    const char *s = text ? text : "";
    uint32_t h = hash_and_msg_prefix(prio, t, s);
    uint32_t cnt = 1;
    int found = -1;
    for (int i = 0; i < AND_LOG_BUCKETS; i++) {
        if (g_and_log_rl[i].hash == h) {
            found = i;
            break;
        }
    }
    if (found >= 0) {
        cnt = ++g_and_log_rl[found].count;
    } else {
        uint32_t slot = g_and_log_rl_next++ & (AND_LOG_BUCKETS - 1u);
        g_and_log_rl[slot].hash = h;
        g_and_log_rl[slot].count = 1;
    }
    if (cnt <= 3u) {
        if (cnt > 1u) {
            // Trim trailing stack trace on repeats 2..3 to keep boot.log concise
            char trimmed[256];
            size_t len = 0;
            while (s[len] && s[len] != '\n' && s[len] != '\r' && len < sizeof(trimmed) - 1) {
                trimmed[len] = s[len];
                len++;
            }
            trimmed[len] = '\0';
            impl_log_printf(prio_str(prio), "[%s] %s (repeat #%u)", t, trimmed, (unsigned)cnt);
        } else {
            impl_log_printf(prio_str(prio), "[%s] %s", t, s);
        }
    } else if ((cnt % 100u) == 0u) {
        char trimmed[160];
        size_t len = 0;
        while (s[len] && s[len] != '\n' && s[len] != '\r' && len < sizeof(trimmed) - 1) {
            trimmed[len] = s[len];
            len++;
        }
        trimmed[len] = '\0';
        impl_log_printf(prio_str(prio), "[%s] %s (suppressed %u repeats)", t, trimmed, (unsigned)(cnt - 3u));
    }
}

int bionic_android_log_write(int prio, const char *tag, const char *text) {
    emit_android_log_rl(prio, tag, text);
    return 0;
}

int bionic_android_log_vprint(int prio, const char *tag, const char *fmt, va_list ap) {
    char buf[1400];
    vsnprintf(buf, sizeof(buf), fmt ? fmt : "", ap);
    emit_android_log_rl(prio, tag, buf);
    return 0;
}

int bionic_android_log_print(int prio, const char *tag, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    int r = bionic_android_log_vprint(prio, tag, fmt, ap);
    va_end(ap);
    return r;
}

int bionic_clock_gettime(int clock_id, struct timespec *tp) {
    if (!tp) return -1;
    if (clock_id == 0 || clock_id == 5 || clock_id == 8 || clock_id == 11) {
        struct timeval tv;
        gettimeofday(&tv, NULL);
        tp->tv_sec = tv.tv_sec;
        tp->tv_nsec = tv.tv_usec * 1000L;
    } else {
        uint64_t us = sceKernelGetProcessTimeWide();
        tp->tv_sec = (time_t)(us / 1000000ULL);
        tp->tv_nsec = (long)((us % 1000000ULL) * 1000ULL);
    }
    return 0;
}

int bionic_clock_getres(int clock_id, struct timespec *res) {
    (void)clock_id;
    if (res) { res->tv_sec = 0; res->tv_nsec = 1000; }
    return 0;
}

int bionic_gettimeofday(struct timeval *tv, void *tz) {
    (void)tz;
    if (tv) gettimeofday(tv, NULL);
    return 0;
}

int bionic_nanosleep(const struct timespec *req, struct timespec *rem) {
    if (req) {
        uint64_t us = (uint64_t)req->tv_sec * 1000000ULL + (uint64_t)req->tv_nsec / 1000ULL;
        if (us == 0 && req->tv_nsec > 0) us = 1;
        sceKernelDelayThread((SceUInt)us);
    }
    if (rem) { rem->tv_sec = 0; rem->tv_nsec = 0; }
    return 0;
}

int bionic_usleep(unsigned int usec) {
    sceKernelDelayThread(usec);
    return 0;
}

int bionic_sched_yield(void) {
    sceKernelDelayThread(0);
    return 0;
}

int bionic_system_property_get(const char *name, char *value) {
    if (!name || !value) return 0;
    const char *v = "";
    if (strcmp(name, "ro.build.version.sdk") == 0) v = "28";
    else if (strcmp(name, "ro.build.version.release") == 0) v = "9";
    else if (strcmp(name, "ro.product.model") == 0) v = "PSVita";
    else if (strcmp(name, "ro.product.manufacturer") == 0) v = "Sony";
    else if (strcmp(name, "ro.product.brand") == 0) v = "Sony";
    else if (strcmp(name, "ro.product.device") == 0) v = "vita";
    else if (strcmp(name, "ro.product.cpu.abi") == 0) v = "armeabi-v7a";
    else if (strcmp(name, "ro.product.cpu.abilist") == 0) v = "armeabi-v7a,armeabi";
    else if (strcmp(name, "ro.product.cpu.abilist32") == 0) v = "armeabi-v7a,armeabi";
    else if (strcmp(name, "ro.hardware") == 0) v = "vita";
    else if (strcmp(name, "persist.sys.locale") == 0 || strcmp(name, "ro.product.locale") == 0) v = "en-US";
    strcpy(value, v);
    LOGD("__system_property_get(%s) -> \"%s\"", name, v);
    return (int)strlen(v);
}

long bionic_sysconf(int name) {
    // Bionic sysconf constants (ARM32)
    switch (name) {
        case 0x0027: // _SC_PAGESIZE
        case 0x0028: // _SC_PAGE_SIZE
            return 4096;
        case 0x0060: // _SC_NPROCESSORS_CONF
        case 0x0061: // _SC_NPROCESSORS_ONLN
            return 3;
        case 0x0002: // _SC_CLK_TCK
            return 100;
        case 0x0062: // _SC_PHYS_PAGES
            return 112500; // ~450 MB
        default:
            return 4096;
    }
}

unsigned long bionic_getauxval(unsigned long type) {
    if (type == 16) { // AT_HWCAP: VFP (0x40) | NEON (0x1000) | VFPv3 (0x2000) | THUMBEE | IDIVA? Keep safe VFP+NEON+VFPv3
        return 0x00003040UL;
    }
    return 0;
}

typedef struct {
    char sysname[65];
    char nodename[65];
    char release[65];
    char version[65];
    char machine[65];
    char domainname[65];
} bionic_utsname;

int bionic_uname(void *buf) {
    if (!buf) return -1;
    bionic_utsname *u = (bionic_utsname *)buf;
    memset(u, 0, sizeof(*u));
    strcpy(u->sysname, "Linux");
    strcpy(u->nodename, "psvita");
    strcpy(u->release, "4.14.0-vita");
    strcpy(u->version, "#1 SMP");
    strcpy(u->machine, "armv7l");
    return 0;
}

int bionic_getpid(void) { return 1000; }
int bionic_gettid(void) { return (int)sceKernelGetThreadId(); }
int bionic_getuid(void) { return 10000; }
int bionic_prctl(int option, ...) { (void)option; return 0; }
#define FUTEX_BUCKETS 64

typedef struct {
    SceKernelLwMutexWork mtx;
    SceKernelLwCondWork cond;
} FutexBucket;

static FutexBucket g_futex_buckets[FUTEX_BUCKETS];
static volatile int g_futex_inited = 0;
static SceKernelLwMutexWork g_futex_init_mtx;
static volatile int g_futex_init_mtx_ready = 0;

static void ensure_futex_init(void) {
    if (__atomic_load_n(&g_futex_inited, __ATOMIC_ACQUIRE)) return;
    if (!g_futex_init_mtx_ready) {
        sceKernelCreateLwMutex(&g_futex_init_mtx, "futex_init", 0, 0, NULL);
        g_futex_init_mtx_ready = 1;
    }
    sceKernelLockLwMutex(&g_futex_init_mtx, 1, NULL);
    if (!g_futex_inited) {
        for (int i = 0; i < FUTEX_BUCKETS; i++) {
            sceKernelCreateLwMutex(&g_futex_buckets[i].mtx, "futex_m", 0, 0, NULL);
            sceKernelCreateLwCond(&g_futex_buckets[i].cond, "futex_c", 0, &g_futex_buckets[i].mtx, NULL);
        }
        __atomic_store_n(&g_futex_inited, 1, __ATOMIC_RELEASE);
    }
    sceKernelUnlockLwMutex(&g_futex_init_mtx, 1);
}

static long bionic_futex(volatile int *uaddr, int op, int val, const struct timespec *timeout) {
    if (!uaddr) { errno = EINVAL; return -1; }
    ensure_futex_init();
    int cmd = op & 0x7F; // strip FUTEX_PRIVATE_FLAG (0x80)
    FutexBucket *b = &g_futex_buckets[((uintptr_t)uaddr >> 2) & (FUTEX_BUCKETS - 1)];

    if (cmd == 0) { // FUTEX_WAIT
        sceKernelLockLwMutex(&b->mtx, 1, NULL);
        if (__atomic_load_n(uaddr, __ATOMIC_SEQ_CST) != val) {
            sceKernelUnlockLwMutex(&b->mtx, 1);
            errno = EAGAIN;
            return -1;
        }
        int rc;
        if (timeout) {
            uint64_t us = (uint64_t)timeout->tv_sec * 1000000ULL + (uint64_t)timeout->tv_nsec / 1000ULL;
            if (us == 0) {
                sceKernelUnlockLwMutex(&b->mtx, 1);
                errno = ETIMEDOUT;
                return -1;
            }
            SceUInt to = (us > 0x7fffffffULL) ? 0x7fffffffU : (SceUInt)us;
            uint64_t t0 = sceKernelGetProcessTimeWide();
            rc = sceKernelWaitLwCond(&b->cond, &to);
            sceKernelUnlockLwMutex(&b->mtx, 1);
            if (rc < 0) {
                uint64_t dt = sceKernelGetProcessTimeWide() - t0;
                if (dt >= 500000ULL) {
                    static volatile uint32_t fto = 0;
                    uint32_t n = __atomic_add_fetch(&fto, 1, __ATOMIC_RELAXED);
                    if (n <= 20u || (n % 50u) == 0u) {
                        LOGW("[WAIT-TIMEOUT] #%u futex(uaddr=%p) waited=%.1fms tid=0x%x",
                             (unsigned)n, (void *)uaddr, (double)dt / 1000.0, (unsigned)sceKernelGetThreadId());
                    }
                }
                errno = ETIMEDOUT;
                return -1;
            }
            return 0;
        }
        rc = sceKernelWaitLwCond(&b->cond, NULL);
        sceKernelUnlockLwMutex(&b->mtx, 1);
        return (rc >= 0) ? 0 : -1;
    } else if (cmd == 1) { // FUTEX_WAKE
        sceKernelLockLwMutex(&b->mtx, 1, NULL);
        if (val > 0) {
            sceKernelSignalLwCondAll(&b->cond);
        }
        sceKernelUnlockLwMutex(&b->mtx, 1);
        return val > 0 ? val : 0;
    }
    LOGW("[FUTEX] unhandled cmd=%d (op=0x%x)", cmd, op);
    return 0;
}

long bionic_syscall(long number, ...) {
    if (number == 224) return (long)sceKernelGetThreadId(); // __NR_gettid on ARM EABI
    if (number == 240) { // __NR_futex on ARM EABI
        va_list ap;
        va_start(ap, number);
        volatile int *uaddr = va_arg(ap, volatile int *);
        int op = va_arg(ap, int);
        int val = va_arg(ap, int);
        const struct timespec *timeout = va_arg(ap, const struct timespec *);
        va_end(ap);
        return bionic_futex(uaddr, op, val, timeout);
    }
    return 0;
}
int bionic_sigaction(int signum, const void *act, void *oldact) {
    (void)signum; (void)act;
    if (oldact) memset(oldact, 0, 20);
    return 0;
}
void *bionic_bsd_signal(int signum, void *handler) { (void)signum; (void)handler; return NULL; }
int bionic_sigsuspend(const void *mask) { (void)mask; errno = EINTR; return -1; }
int bionic_raise(int sig) { LOGW("raise(%d)", sig); return 0; }
int bionic_kill(int pid, int sig) { LOGW("kill(%d, %d)", pid, sig); return 0; }
int bionic_tgkill(int tgid, int tid, int sig) { LOGW("tgkill(%d, %d, %d)", tgid, tid, sig); return 0; }
int bionic_getpriority(int which, int who) { (void)which; (void)who; return 0; }
int bionic_setpriority(int which, int who, int prio) { (void)which; (void)who; (void)prio; return 0; }
int bionic_sched_get_priority_min(int policy) { (void)policy; return 0; }
int bionic_sched_get_priority_max(int policy) { (void)policy; return 99; }

void *bionic_dlopen(const char *filename, int flags) {
    (void)flags;
    g_dlerror_msg = NULL;
    if (!filename) return DL_HANDLE_LIBC;
    LOGI("dlopen(\"%s\", 0x%x)", filename, flags);

    so_module *m = so_find_module(filename);
    if (m) return m;

    if (strstr(filename, "libGLES") != NULL) return DL_HANDLE_GLES;
    if (strstr(filename, "libEGL") != NULL) return DL_HANDLE_EGL;
    if (strstr(filename, "libandroid") != NULL) return DL_HANDLE_ANDROID;
    if (strstr(filename, "libc.so") != NULL || strstr(filename, "libm.so") != NULL ||
        strstr(filename, "libdl.so") != NULL || strstr(filename, "liblog.so") != NULL) {
        return DL_HANDLE_LIBC;
    }
    if (strstr(filename, "libFirebase") != NULL) {
        LOGI("dlopen(\"%s\") -> DL_HANDLE_FIREBASE (offline SDK shim)", filename);
        return DL_HANDLE_FIREBASE;
    }
    if (strstr(filename, "BlueDoveMediaRender") != NULL) {
        LOGI("dlopen(\"%s\") -> DL_HANDLE_BLUEDOVE (video shim)", filename);
        return DL_HANDLE_BLUEDOVE;
    }
    if (strstr(filename, "libvulkan") != NULL || strstr(filename, "libOpenSLES") != NULL ||
        strstr(filename, "libmediandk") != NULL || strstr(filename, "OMX") != NULL ||
        strstr(filename, "libAppGuard") != NULL) {
        g_dlerror_msg = "library disabled/not present on PS Vita";
        LOGW("dlopen(\"%s\") -> NULL (stubbed/disabled)", filename);
        return NULL;
    }

    g_dlerror_msg = "library not found";
    LOGW("dlopen(\"%s\") -> NULL (unknown)", filename);
    return NULL;
}

void *bionic_dlsym(void *handle, const char *symbol) {
    g_dlerror_msg = NULL;
    if (!symbol) return NULL;

    if (handle == DL_HANDLE_BLUEDOVE) {
        if (strcmp(symbol, "EasyMovieTextureRender") == 0) {
            return (void *)&video_vita_get_render_event_func;
        }
        if (strcmp(symbol, "InitNDK") == 0) {
            return (void *)&video_vita_init_ndk;
        }
        static int bd_log = 0;
        if (++bd_log <= 10) {
            LOGI("[VIDEO] BlueDoveMediaRender stub dlsym(\"%s\") -> ret0", symbol);
        }
        return (void *)&fb_ret0;
    }
    if (handle == DL_HANDLE_FIREBASE) {
        if (strstr(symbol, "SWIGRegisterStringCallback") != NULL) return (void *)&fb_register_str_cb;
        if (strstr(symbol, "DefaultName_get") != NULL || strstr(symbol, "NameInternal_get") != NULL) {
            return (void *)&fb_ret_default_name;
        }
        if (strstr(symbol, "error_message") != NULL || strstr(symbol, "String") != NULL) {
            return (void *)&fb_ret_empty_str;
        }
        if (strstr(symbol, "CreateInternal") != NULL || strstr(symbol, "FixAndroidDependencies") != NULL ||
            strstr(symbol, "SWIGUpcast") != NULL || strstr(symbol, "new_") != NULL) {
            return (void *)&fb_ret_handle;
        }
        static int fb_log_cnt = 0;
        if (++fb_log_cnt <= 25) {
            LOGI("[FIREBASE] stub dlsym(\"%s\") -> ret0", symbol);
        }
        return (void *)&fb_ret0;
    }
    if (handle == DL_HANDLE_GLES || handle == DL_HANDLE_EGL) {
        void *p = egl_shim_get_proc_address(symbol);
        if (!p) {
            uintptr_t dp = dynlib_lookup(symbol);
            p = (void *)dp;
        }
        return p;
    }
    if (handle == DL_HANDLE_ANDROID || handle == DL_HANDLE_LIBC || handle == NULL || handle == (void *)-1) {
        if (strcmp(symbol, "getauxval") == 0) return (void *)&bionic_getauxval;
        uintptr_t dp = dynlib_lookup(symbol);
        if (dp) return (void *)dp;
        so_module *il2 = so_find_module("libil2cpp.so");
        if (il2) {
            uintptr_t s = so_symbol(il2, symbol);
            if (s) return (void *)s;
        }
        so_module *uni = so_find_module("libunity.so");
        if (uni) {
            uintptr_t s = so_symbol(uni, symbol);
            if (s) return (void *)s;
        }
        void *gp = egl_shim_get_proc_address(symbol);
        if (gp) return gp;
        LOGW("dlsym(%p, \"%s\") -> NULL", handle, symbol);
        return NULL;
    }

    so_module *mod = (so_module *)handle;
    uintptr_t sym = so_symbol(mod, symbol);
    if (!sym) {
        LOGW("dlsym(%s, \"%s\") -> NULL", mod->soname ? mod->soname : "?", symbol);
    }
    return (void *)sym;
}

int bionic_dlclose(void *handle) { (void)handle; return 0; }
const char *bionic_dlerror(void) {
    const char *m = g_dlerror_msg;
    g_dlerror_msg = NULL;
    return m;
}

typedef struct {
    const char *dli_fname;
    void *dli_fbase;
    const char *dli_sname;
    void *dli_saddr;
} bionic_Dl_info;

int bionic_dladdr(const void *addr, void *info_ptr) {
    bionic_Dl_info *info = (bionic_Dl_info *)info_ptr;
    if (info) memset(info, 0, sizeof(*info));
    so_module *m = so_find_module_by_addr((uintptr_t)addr);
    if (!m) return 0;
    if (info) {
        info->dli_fname = m->soname;
        info->dli_fbase = (void *)m->load_addr;
    }
    return 1;
}

void bionic_stack_chk_fail(void) {
    LOGE("FATAL: __stack_chk_fail called from %p", __builtin_return_address(0));
    impl_log_flush();
    sceClibAbort();
}
void bionic_abort(void) {
    LOGE("FATAL: abort() called from %p", __builtin_return_address(0));
    impl_log_flush();
    sceClibAbort();
}
void bionic_exit(int status) {
    LOGE("exit(%d) called from %p", status, __builtin_return_address(0));
    impl_log_close();
    sceKernelExitProcess(status);
}
int bionic_cxa_atexit(void (*func)(void *), void *arg, void *dso_handle) {
    (void)func; (void)arg; (void)dso_handle;
    return 0;
}
void bionic_cxa_finalize(void *dso_handle) { (void)dso_handle; }

void *bionic_gnu_Unwind_Find_exidx(void *pc, int *pcount) {
    so_module *m = so_find_module_by_addr((uintptr_t)pc);
    if (m && m->exidx_base && m->exidx_size) {
        if (pcount) *pcount = (int)(m->exidx_size / 8);
        return (void *)m->exidx_base;
    }
    if (pcount) *pcount = 0;
    return NULL;
}

#include "reimpl/hang_diag.h"
#include "reimpl/bionic_io.h"
#include "reimpl/logger.h"
#include "reimpl/egl_shim.h"

#include <errno.h>
#include <fcntl.h>
#include <malloc.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <psp2/io/fcntl.h>
#include <psp2/io/stat.h>
#include <psp2/kernel/clib.h>
#include <psp2/kernel/processmgr.h>
#include <psp2/kernel/sysmem.h>
#include <psp2/kernel/threadmgr.h>

#define BIONIC_O_WRONLY     01
#define BIONIC_O_RDWR       02
#define BIONIC_O_CREAT      0100
#define BIONIC_O_EXCL       0200
#define BIONIC_O_TRUNC      01000
#define BIONIC_O_APPEND     02000
#define BIONIC_O_NONBLOCK   04000
#define BIONIC_O_DIRECTORY  0200000

#define MAP_FAILED_PTR      ((void *)-1)

static const char *k_cpuinfo =
    "Processor\t: ARMv7 Processor rev 1 (v7l)\n"
    "processor\t: 0\n"
    "BogoMIPS\t: 888.00\n"
    "processor\t: 1\n"
    "BogoMIPS\t: 888.00\n"
    "processor\t: 2\n"
    "BogoMIPS\t: 888.00\n"
    "Features\t: half thumb fastmult vfp edsp neon vfpv3 tls\n"
    "CPU implementer\t: 0x41\n"
    "CPU architecture: 7\n"
    "CPU variant\t: 0x2\n"
    "CPU part\t: 0xc09\n"
    "CPU revision\t: 1\n"
    "Hardware\t: PSVita\n";

static const char *k_meminfo =
    "MemTotal:         450000 kB\n"
    "MemFree:          260000 kB\n"
    "MemAvailable:     260000 kB\n"
    "Buffers:            2048 kB\n"
    "Cached:            16384 kB\n";

static void ensure_synthetic_proc_files(void) {
    static int done = 0;
    if (done) return;
    done = 1;
    mkdir("ux0:data/implosion/proc", 0777);
    mkdir("ux0:data/implosion/files", 0777);
    mkdir("ux0:data/implosion/cache", 0777);
    mkdir("ux0:data/implosion/sdcard", 0777);
    FILE *f = fopen("ux0:data/implosion/proc/cpuinfo", "wb");
    if (f) { fwrite(k_cpuinfo, 1, strlen(k_cpuinfo), f); fclose(f); }
    f = fopen("ux0:data/implosion/proc/meminfo", "wb");
    if (f) { fwrite(k_meminfo, 1, strlen(k_meminfo), f); fclose(f); }
    f = fopen("ux0:data/implosion/proc/cpuinfo_max_freq", "wb");
    if (f) { const char *freq = "444000\n"; fwrite(freq, 1, strlen(freq), f); fclose(f); }
    f = fopen("ux0:data/implosion/proc/cpu_present", "wb");
    if (f) { const char *pres = "0-2\n"; fwrite(pres, 1, strlen(pres), f); fclose(f); }
    f = fopen("ux0:data/implosion/proc/urandom", "wb");
    if (f) {
        uint32_t s = 0x12345678u;
        uint8_t buf[1024];
        for (size_t i = 0; i < sizeof(buf); i++) {
            s = s * 1664525u + 1013904223u;
            buf[i] = (uint8_t)(s >> 24);
        }
        fwrite(buf, 1, sizeof(buf), f);
        fclose(f);
    }
}

void bionic_io_remap_path(const char *in, char *out, size_t out_sz) {
    if (!in || !in[0]) {
        snprintf(out, out_sz, "%s", "");
        return;
    }
    ensure_synthetic_proc_files();

    if (strncmp(in, "ux0:", 4) == 0 || strncmp(in, "app0:", 5) == 0 || strncmp(in, "ur0:", 4) == 0) {
        snprintf(out, out_sz, "%s", in);
        return;
    }
    if (strcmp(in, "/proc/cpuinfo") == 0) {
        snprintf(out, out_sz, "ux0:data/implosion/proc/cpuinfo");
        return;
    }
    if (strcmp(in, "/proc/meminfo") == 0) {
        snprintf(out, out_sz, "ux0:data/implosion/proc/meminfo");
        return;
    }
    if (strstr(in, "cpuinfo_max_freq") != NULL) {
        snprintf(out, out_sz, "ux0:data/implosion/proc/cpuinfo_max_freq");
        return;
    }
    if (strcmp(in, "/sys/devices/system/cpu/present") == 0 || strcmp(in, "/sys/devices/system/cpu/possible") == 0 ||
        strcmp(in, "/sys/devices/system/cpu/online") == 0) {
        snprintf(out, out_sz, "ux0:data/implosion/proc/cpu_present");
        return;
    }
    if (strcmp(in, "/dev/urandom") == 0 || strcmp(in, "/dev/random") == 0) {
        snprintf(out, out_sz, "ux0:data/implosion/proc/urandom");
        return;
    }
    if (strcmp(in, "/data/app/com.rayark.implosion.apk") == 0) {
        snprintf(out, out_sz, DATA_PATH "com.rayark.implosion.apk");
        return;
    }
    if (strncmp(in, "/data/app/lib/", 14) == 0) {
        snprintf(out, out_sz, DATA_PATH "%s", in + 14);
        return;
    }
    if (strcmp(in, "/data/data/com.rayark.implosion") == 0 ||
        strcmp(in, "/data/user/0/com.rayark.implosion") == 0) {
        snprintf(out, out_sz, "ux0:data/implosion");
        return;
    }
    if (strncmp(in, "/data/data/com.rayark.implosion/", 32) == 0) {
        snprintf(out, out_sz, DATA_PATH "%s", in + 32);
        return;
    }
    if (strncmp(in, "/data/user/0/com.rayark.implosion/", 34) == 0) {
        snprintf(out, out_sz, DATA_PATH "%s", in + 34);
        return;
    }
    if (strcmp(in, "/storage/emulated/0/Android/obb/com.rayark.implosion") == 0) {
        snprintf(out, out_sz, "ux0:data/implosion");
        return;
    }
    if (strncmp(in, "/storage/emulated/0/Android/obb/com.rayark.implosion/", 53) == 0) {
        snprintf(out, out_sz, DATA_PATH "%s", in + 53);
        return;
    }
    if (strcmp(in, "/storage/emulated/0/Android/data/com.rayark.implosion/files") == 0) {
        snprintf(out, out_sz, "ux0:data/implosion/files");
        return;
    }
    if (strncmp(in, "/storage/emulated/0/Android/data/com.rayark.implosion/", 54) == 0) {
        snprintf(out, out_sz, DATA_PATH "%s", in + 54);
        return;
    }
    if (strncmp(in, "/sdcard/", 8) == 0) {
        snprintf(out, out_sz, DATA_PATH "sdcard/%s", in + 8);
        return;
    }
    if (in[0] == '/') {
        if (strncmp(in, "/proc/", 6) == 0 || strncmp(in, "/sys/", 5) == 0 ||
            strncmp(in, "/dev/", 5) == 0 || strncmp(in, "/system/", 8) == 0) {
            snprintf(out, out_sz, "%s", in);
            return;
        }
        // Any other absolute path (e.g. /assets/..., /il2cpp/...) maps under ux0:data/implosion/
        snprintf(out, out_sz, DATA_PATH "%s", in + 1);
        return;
    }
    snprintf(out, out_sz, DATA_PATH "%s", in);
}

static int oflags_bionic_to_newlib(int flags) {
    int out = 0;
    if (flags & BIONIC_O_RDWR) out |= O_RDWR;
    else if (flags & BIONIC_O_WRONLY) out |= O_WRONLY;
    else out |= O_RDONLY;
    if (flags & BIONIC_O_CREAT) out |= O_CREAT;
    if (flags & BIONIC_O_EXCL) out |= O_EXCL;
    if (flags & BIONIC_O_TRUNC) out |= O_TRUNC;
    if (flags & BIONIC_O_APPEND) out |= O_APPEND;
    if (flags & BIONIC_O_NONBLOCK) out |= O_NONBLOCK;
    return out;
}

static void stat_newlib_to_bionic(const struct stat *src, stat_bionic *dst) {
    memset(dst, 0, sizeof(*dst));
    dst->st_dev = (uint64_t)src->st_dev;
    dst->__st_ino = (uint32_t)src->st_ino;
    dst->st_ino = (uint64_t)src->st_ino;
    dst->st_mode = (uint32_t)src->st_mode;
    dst->st_nlink = (uint32_t)src->st_nlink;
    dst->st_uid = (uint32_t)src->st_uid;
    dst->st_gid = (uint32_t)src->st_gid;
    dst->st_rdev = (uint64_t)src->st_rdev;
    dst->st_size = (int64_t)src->st_size;
    dst->st_blksize = (uint32_t)(src->st_blksize ? src->st_blksize : 4096);
    dst->st_blocks = (uint64_t)src->st_blocks;
    dst->st_atim.tv_sec = (uint32_t)src->st_atime;
    dst->st_mtim.tv_sec = (uint32_t)src->st_mtime;
    dst->st_ctim.tv_sec = (uint32_t)src->st_ctime;
}

static int is_metadata_path(const char *path) {
    return path && strstr(path, "global-metadata.dat") != NULL &&
           strstr(path, "_tmp") == NULL;
}

static int is_archive_subpath(const char *p) {
    return p && (strstr(p, ".obb/") != NULL || strstr(p, ".apk/") != NULL);
}

static int ends_with_obb(const char *p) {
    if (!p) return 0;
    size_t n = strlen(p);
    return (n >= 4 && strcmp(p + n - 4, ".obb") == 0);
}

// Virtual FILE* handles for read-only .obb streams so fopen/fdopen/fread/fseek/ftell/fclose
// use our 64-bit sceIo* layer (supporting >2 GiB STORED OBBs, [LOADPROF] telemetry, and P2 caching).
#define MAX_OBB_FILES 64
typedef struct {
    int in_use;
    int vfd;
    int eof;
    int err;
} VirtualObbFile;

static VirtualObbFile g_obb_files[MAX_OBB_FILES];

static VirtualObbFile *as_obb_file(FILE *f) {
    uintptr_t a = (uintptr_t)f;
    if (a >= (uintptr_t)&g_obb_files[0] && a < (uintptr_t)&g_obb_files[MAX_OBB_FILES]) {
        VirtualObbFile *vf = (VirtualObbFile *)f;
        if (vf->in_use) return vf;
    }
    return NULL;
}

int bionic_io_is_obb_file(FILE *f) {
    return as_obb_file(f) != NULL;
}

static SceKernelLwMutexWork g_fd_mtx;
static int g_fd_mtx_init = 0;
static void ensure_fd_mtx(void);
static int is_sce_fd(int fd);

static FILE *wrap_vfd_as_file(int vfd) {
    ensure_fd_mtx();
    sceKernelLockLwMutex(&g_fd_mtx, 1, NULL);
    VirtualObbFile *vf = NULL;
    for (int i = 0; i < MAX_OBB_FILES; i++) {
        if (!g_obb_files[i].in_use) {
            g_obb_files[i].in_use = 1;
            g_obb_files[i].vfd = vfd;
            g_obb_files[i].eof = 0;
            g_obb_files[i].err = 0;
            vf = &g_obb_files[i];
            break;
        }
    }
    sceKernelUnlockLwMutex(&g_fd_mtx, 1);
    return (FILE *)vf;
}

FILE *bionic_fopen(const char *path, const char *mode) {
    char mapped[512];
    int is_write = mode && (strchr(mode, 'w') || strchr(mode, 'a') || strchr(mode, '+'));
    if (is_metadata_path(path) && !is_write) {
        snprintf(mapped, sizeof(mapped), DATA_PATH "global-metadata.dat");
        LOGI("fopen(%s) -> decrypted %s", path, mapped);
    } else {
        bionic_io_remap_path(path, mapped, sizeof(mapped));
    }
    if (is_archive_subpath(mapped)) {
        errno = ENOENT;
        return NULL;
    }
    if (!is_write && ends_with_obb(mapped)) {
        int vfd = bionic_open(path, 0);
        if (vfd < 0) return NULL;
        FILE *vf = wrap_vfd_as_file(vfd);
        if (!vf) {
            bionic_close(vfd);
            errno = EMFILE;
            return NULL;
        }
        return vf;
    }
    FILE *f = fopen(mapped, mode);
    if (!f) LOGW("fopen(%s -> %s, %s) failed", path ? path : "(null)", mapped, mode ? mode : "");
    return f;
}

FILE *bionic_fdopen(int fd, const char *mode) {
    if (is_sce_fd(fd)) {
        FILE *vf = wrap_vfd_as_file(fd);
        if (!vf) errno = EMFILE;
        return vf;
    }
    return fdopen(fd, mode);
}

int bionic_fclose(FILE *f) {
    VirtualObbFile *vf = as_obb_file(f);
    if (vf) {
        int vfd = vf->vfd;
        ensure_fd_mtx();
        sceKernelLockLwMutex(&g_fd_mtx, 1, NULL);
        vf->in_use = 0;
        vf->vfd = -1;
        sceKernelUnlockLwMutex(&g_fd_mtx, 1);
        return bionic_close(vfd);
    }
    return fclose(f);
}

size_t bionic_fread(void *ptr, size_t size, size_t nmemb, FILE *f) {
    VirtualObbFile *vf = as_obb_file(f);
    if (vf) {
        if (!ptr || size == 0 || nmemb == 0) return 0;
        size_t want = size * nmemb;
        size_t got = 0;
        while (got < want) {
            ssize_t r = bionic_read(vf->vfd, (uint8_t *)ptr + got, want - got);
            if (r < 0) { vf->err = 1; break; }
            if (r == 0) { vf->eof = 1; break; }
            got += (size_t)r;
        }
        return got / size;
    }
    return fread(ptr, size, nmemb, f);
}

int bionic_fseek(FILE *f, long offset, int whence) {
    VirtualObbFile *vf = as_obb_file(f);
    if (vf) {
        int64_t off64 = (whence == SEEK_SET) ? (int64_t)(uint32_t)offset : (int64_t)offset;
        int64_t r = bionic_lseek64(vf->vfd, off64, whence);
        if (r < 0) { vf->err = 1; return -1; }
        vf->eof = 0;
        return 0;
    }
    return fseek(f, offset, whence);
}

long bionic_ftell(FILE *f) {
    VirtualObbFile *vf = as_obb_file(f);
    if (vf) {
        int64_t r = bionic_lseek64(vf->vfd, 0, SEEK_CUR);
        return (r < 0) ? -1L : (long)(uint32_t)r;
    }
    return ftell(f);
}

int bionic_feof(FILE *f) {
    VirtualObbFile *vf = as_obb_file(f);
    if (vf) return vf->eof;
    return feof(f);
}

int bionic_ferror(FILE *f) {
    VirtualObbFile *vf = as_obb_file(f);
    if (vf) return vf->err;
    return ferror(f);
}

void bionic_clearerr(FILE *f) {
    VirtualObbFile *vf = as_obb_file(f);
    if (vf) { vf->eof = 0; vf->err = 0; return; }
    clearerr(f);
}

char *bionic_fgets(char *s, int size, FILE *f) {
    VirtualObbFile *vf = as_obb_file(f);
    if (vf) {
        if (!s || size <= 1) return NULL;
        int i = 0;
        while (i < size - 1) {
            uint8_t c = 0;
            ssize_t r = bionic_read(vf->vfd, &c, 1);
            if (r <= 0) {
                if (r == 0) vf->eof = 1; else vf->err = 1;
                break;
            }
            s[i++] = (char)c;
            if (c == '\n') break;
        }
        if (i == 0) return NULL;
        s[i] = '\0';
        return s;
    }
    return fgets(s, size, f);
}

int bionic_fgetc(FILE *f) {
    VirtualObbFile *vf = as_obb_file(f);
    if (vf) {
        uint8_t c = 0;
        ssize_t r = bionic_read(vf->vfd, &c, 1);
        if (r <= 0) {
            if (r == 0) vf->eof = 1; else vf->err = 1;
            return EOF;
        }
        return (int)c;
    }
    return fgetc(f);
}

int bionic_setvbuf(FILE *f, char *buf, int mode, size_t size) {
    if (as_obb_file(f)) return 0;
    return setvbuf(f, buf, mode, size);
}

#define MAX_TRACKED_FDS 512
#define SCE_FD_BASE     256

// M8 P2 + M10: Persistent shared read-only OBB handle + aligned 64 KB LRU block cache
// (128x64KB = 8 MB in OS LPDDR MemBlock, fallback 64/32 slots) + O(1) hash lookup +
// 256 KB adaptive sequential prefetch + persistent disk Local Header cache.
#define OBB_CACHE_MAX_SLOTS 128
#define OBB_CACHE_MID_SLOTS 64
#define OBB_CACHE_MIN_SLOTS 32
#define OBB_HASH_SIZE       256
#define OBB_PREFETCH_BLKS   4
#define OBB_BLK_SIZE        (64u * 1024u)
#define OBB_DIRECT_THRESH   (256u * 1024u)
#define OBB_LH_CACHE_MAGIC  0x43484C4Fu // "OLHC"
#define OBB_LH_CACHE_PATH   DATA_PATH "obb_lh_cache.bin"

typedef struct {
    uint8_t *data;
    int64_t  off;
    size_t   len;
    uint32_t lru;
    int      valid;
} ObbCacheSlot;

typedef struct {
    int64_t  lh_off;
    int64_t  data_off; // resolved lazily from 30-byte local header on first hit
    int64_t  end_off;
    uint32_t comp_size;
    uint16_t name_len;
    uint16_t set_idx;
} ObbBrokenShard;

#define OBB_MAX_BROKEN_SETS   64
#define OBB_MAX_BROKEN_SHARDS 512

typedef struct {
    char name[96];
    int  logged;
} ObbBrokenSetInfo;

typedef struct {
    uint32_t lh_off;
    uint8_t  hdr[30];
    uint8_t  valid;
    uint8_t  is_sparse;
} ObbLhCacheEntry;

typedef struct __attribute__((packed)) {
    uint32_t magic;
    uint32_t version;
    int64_t  obb_size;
    int64_t  cd_off;
    uint32_t cd_size;
    uint32_t lh_cnt;
    uint64_t cd_hash;
} ObbLhDiskHdr;

typedef struct __attribute__((packed)) {
    uint8_t valid;
    uint8_t hdr[30];
} ObbLhDiskRec;

typedef struct {
    SceKernelLwMutexWork mtx;
    int          mtx_init;
    SceUID       fd;
    int64_t      size;
    int64_t      phys_pos;
    SceIoStat    st;
    int          st_valid;
    char         path[512];
    SceUID       slab_uid;
    uint8_t     *slab;
    uint8_t     *prefetch_buf;
    int          num_slots;
    uint32_t     lru_tick;
    int64_t      last_miss_blk_off;
    int          seq_miss_streak;
    int16_t      slot_hash[OBB_HASH_SIZE];
    ObbCacheSlot slots[OBB_CACHE_MAX_SLOTS];
    // M9/M10: persistent Central Directory + sorted Local Header cache
    uint8_t         *cd_buf;
    int64_t          cd_off;
    uint32_t         cd_size;
    uint64_t         cd_hash;
    ObbLhCacheEntry *lh_entries;
    int              lh_cnt;
    int              lh_valid_cnt;
    int              lh_saved;
    uint32_t         lh_ram_hits;
    // M8 P6: fast-fail table for orphaned shards of incomplete .split* sets in damaged mirror OBBs
    int              broken_set_cnt;
    ObbBrokenSetInfo broken_sets[OBB_MAX_BROKEN_SETS];
    int              broken_shard_cnt;
    ObbBrokenShard   broken_shards[OBB_MAX_BROKEN_SHARDS];
    char             last_broken_asset[64];
    uint64_t         last_broken_us;
} SharedObbCache;

static SharedObbCache g_obb_shared = { .fd = -1, .slab_uid = -1 };
static struct { uint32_t off, end; char name[32]; } g_scene_headers[256];
static unsigned g_scene_header_count;
static volatile uint64_t g_obb_fastfails = 0;

typedef struct {
    int     in_use;
    int     flags;
    int     is_sce;
    int     is_obb_ro;
    SceUID  sce_fd;
    int64_t obb_pos;
    char    path[512];
} TrackedFd;

static TrackedFd g_fd_table[MAX_TRACKED_FDS];
static volatile uint64_t g_obb_bytes_read   = 0;
static volatile uint64_t g_obb_reads        = 0;
static volatile uint64_t g_obb_read_us      = 0;
static volatile uint64_t g_obb_seeks        = 0;
static volatile uint64_t g_obb_opens        = 0;
static volatile uint64_t g_obb_cache_hits   = 0;
static volatile uint64_t g_obb_cache_misses = 0;
static volatile uint64_t g_obb_last_read_us = 0;
static volatile uint64_t g_obb_cb_last_us   = 0;
static bionic_obb_activity_cb_t g_obb_activity_cb = NULL;

uint64_t bionic_io_get_obb_read_bytes(void) {
    return __atomic_load_n(&g_obb_bytes_read, __ATOMIC_RELAXED);
}

void bionic_io_get_obb_stats(BionicObbIoStats *out) {
    if (!out) return;
    out->bytes        = __atomic_load_n(&g_obb_bytes_read,   __ATOMIC_RELAXED);
    out->reads        = __atomic_load_n(&g_obb_reads,        __ATOMIC_RELAXED);
    out->read_us      = __atomic_load_n(&g_obb_read_us,      __ATOMIC_RELAXED);
    out->seeks        = __atomic_load_n(&g_obb_seeks,        __ATOMIC_RELAXED);
    out->opens        = __atomic_load_n(&g_obb_opens,        __ATOMIC_RELAXED);
    out->cache_hits   = __atomic_load_n(&g_obb_cache_hits,   __ATOMIC_RELAXED);
    out->cache_misses = __atomic_load_n(&g_obb_cache_misses, __ATOMIC_RELAXED);
    out->last_read_us = __atomic_load_n(&g_obb_last_read_us, __ATOMIC_RELAXED);
}

void bionic_io_set_obb_activity_cb(bionic_obb_activity_cb_t cb) {
    g_obb_activity_cb = cb;
}

int bionic_io_get_recent_broken_asset(char *out, size_t out_sz, uint64_t *out_us) {
    if (__atomic_load_n(&g_obb_shared.mtx_init, __ATOMIC_ACQUIRE) != 2) return 0;
    sceKernelLockLwMutex(&g_obb_shared.mtx, 1, NULL);
    int ok = (g_obb_shared.last_broken_us != 0ULL && g_obb_shared.last_broken_asset[0] != '\0');
    if (ok) {
        if (out && out_sz > 0) snprintf(out, out_sz, "%s", g_obb_shared.last_broken_asset);
        if (out_us) *out_us = g_obb_shared.last_broken_us;
    }
    sceKernelUnlockLwMutex(&g_obb_shared.mtx, 1);
    return ok;
}

static void ensure_fd_mtx(void) {
    int expected = 0;
    if (__atomic_compare_exchange_n(&g_fd_mtx_init, &expected, 1, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
        sceKernelCreateLwMutex(&g_fd_mtx, "bionic_fd_mtx", 0, 0, NULL);
        __atomic_store_n(&g_fd_mtx_init, 2, __ATOMIC_RELEASE);
    } else {
        while (__atomic_load_n(&g_fd_mtx_init, __ATOMIC_ACQUIRE) != 2) sceKernelDelayThread(100);
    }
}

static int oflags_bionic_to_sce(int flags) {
    int out = 0;
    if (flags & BIONIC_O_RDWR) out |= SCE_O_RDWR;
    else if (flags & BIONIC_O_WRONLY) out |= SCE_O_WRONLY;
    else out |= SCE_O_RDONLY;
    if (flags & BIONIC_O_CREAT) out |= SCE_O_CREAT;
    if (flags & BIONIC_O_TRUNC) out |= SCE_O_TRUNC;
    if (flags & BIONIC_O_APPEND) out |= SCE_O_APPEND;
    return out;
}

static int whence_to_sce(int whence) {
    if (whence == SEEK_CUR) return SCE_SEEK_CUR;
    if (whence == SEEK_END) return SCE_SEEK_END;
    return SCE_SEEK_SET;
}

static void sce_stat_to_bionic(const SceIoStat *src, stat_bionic *dst) {
    memset(dst, 0, sizeof(*dst));
    dst->st_mode = SCE_S_ISDIR(src->st_mode) ? (S_IFDIR | 0755u) : (S_IFREG | 0644u);
    dst->st_nlink = 1;
    dst->st_size = (int64_t)src->st_size;
    dst->st_blksize = 4096;
    dst->st_blocks = (uint64_t)((src->st_size + 511LL) / 512LL);
}

static int is_sce_fd(int fd) {
    return (fd >= SCE_FD_BASE && fd < MAX_TRACKED_FDS && g_fd_table[fd].in_use && g_fd_table[fd].is_sce);
}

static int alloc_sce_fd_slot(SceUID sfd, int sce_flags, int is_obb_ro, const char *mapped) {
    ensure_fd_mtx();
    sceKernelLockLwMutex(&g_fd_mtx, 1, NULL);
    int slot = -1;
    for (int i = SCE_FD_BASE; i < MAX_TRACKED_FDS; i++) {
        if (!g_fd_table[i].in_use) {
            g_fd_table[i].in_use = 1;
            g_fd_table[i].is_sce = 1;
            g_fd_table[i].is_obb_ro = is_obb_ro;
            g_fd_table[i].sce_fd = sfd;
            g_fd_table[i].obb_pos = 0;
            g_fd_table[i].flags = sce_flags & ~(SCE_O_CREAT | SCE_O_TRUNC);
            snprintf(g_fd_table[i].path, sizeof(g_fd_table[i].path), "%s", mapped);
            slot = i;
            break;
        }
    }
    sceKernelUnlockLwMutex(&g_fd_mtx, 1);
    return slot;
}

static void ensure_obb_cache_mtx(void) {
    int expected = 0;
    if (__atomic_compare_exchange_n(&g_obb_shared.mtx_init, &expected, 1, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
        sceKernelCreateLwMutex(&g_obb_shared.mtx, "obb_cache_mtx", 0, 0, NULL);
        __atomic_store_n(&g_obb_shared.mtx_init, 2, __ATOMIC_RELEASE);
    } else {
        while (__atomic_load_n(&g_obb_shared.mtx_init, __ATOMIC_ACQUIRE) != 2) sceKernelDelayThread(100);
    }
}

static uint16_t rd_le16(const uint8_t *p) {
    return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}
static uint32_t rd_le32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

// Parse "<base>.split<K>" from a ZIP entry name; returns 1 with base_len & split_idx on match.
static int parse_split_name(const char *name, size_t nlen, size_t *out_base_len, int *out_k) {
    if (!name || nlen < 7) return 0;
    size_t i = nlen;
    while (i > 0 && name[i - 1] >= '0' && name[i - 1] <= '9') i--;
    if (i == nlen || i < 6) return 0; // no trailing digits or too short
    if (memcmp(name + i - 6, ".split", 6) != 0) return 0;
    int k = 0;
    for (size_t j = i; j < nlen; j++) {
        k = k * 10 + (name[j] - '0');
        if (k > 1024) return 0;
    }
    *out_base_len = i - 6;
    *out_k = k;
    return 1;
}

typedef struct {
    const char *base_ptr;
    size_t      base_len;
    int         max_k;
    int         present_cnt;
    uint64_t    mask;
    int         broken_set_idx;
} SplitSetTmp;

static int cmp_lh_entry(const void *a, const void *b) {
    const ObbLhCacheEntry *ea = (const ObbLhCacheEntry *)a;
    const ObbLhCacheEntry *eb = (const ObbLhCacheEntry *)b;
    if (ea->lh_off < eb->lh_off) return -1;
    if (ea->lh_off > eb->lh_off) return 1;
    return 0;
}

static uint64_t obb_hash_cd(const uint8_t *cd, uint32_t cd_size) {
    uint64_t h = 14695981039346656037ULL;
    for (uint32_t i = 0; i < cd_size; i++) {
        h = (h ^ cd[i]) * 1099511628211ULL;
    }
    return h;
}

static void obb_try_load_lh_cache_locked(int64_t fsz, int64_t cd_off, uint32_t cd_size,
                                         uint64_t cd_hash, ObbLhCacheEntry *lh, int lh_cnt) {
    SceUID fd = sceIoOpen(OBB_LH_CACHE_PATH, SCE_O_RDONLY, 0);
    if (fd < 0) return;
    ObbLhDiskHdr hdr;
    int hr = sceIoRead(fd, &hdr, sizeof(hdr));
    if (hr != (int)sizeof(hdr) || hdr.magic != OBB_LH_CACHE_MAGIC || hdr.version != 1u ||
        hdr.obb_size != fsz || hdr.cd_off != cd_off || hdr.cd_size != cd_size ||
        hdr.lh_cnt != (uint32_t)lh_cnt || hdr.cd_hash != cd_hash) {
        sceIoClose(fd);
        sceIoRemove(OBB_LH_CACHE_PATH);
        return;
    }
    size_t body_sz = (size_t)lh_cnt * sizeof(ObbLhDiskRec);
    ObbLhDiskRec *recs = (ObbLhDiskRec *)malloc(body_sz);
    if (!recs) {
        sceIoClose(fd);
        return;
    }
    size_t got = 0;
    while (got < body_sz) {
        int r = sceIoRead(fd, (uint8_t *)recs + got, (SceSize)(body_sz - got));
        if (r <= 0) break;
        got += (size_t)r;
    }
    sceIoClose(fd);
    if (got != body_sz) {
        free(recs);
        sceIoRemove(OBB_LH_CACHE_PATH);
        return;
    }
    int vcnt = 0;
    for (int i = 0; i < lh_cnt; i++) {
        if (recs[i].valid) {
            lh[i].valid = 1;
            sceClibMemcpy(lh[i].hdr, recs[i].hdr, 30);
            vcnt++;
        }
    }
    free(recs);
    g_obb_shared.lh_valid_cnt = vcnt;
    g_obb_shared.lh_saved = (vcnt >= (lh_cnt * 9) / 10) ? 1 : 0;
    LOGI("[OBB-IO] Loaded persistent LH cache (%d/%d valid, %uKB) -> Pass 1+2 RAM hit!",
         vcnt, lh_cnt, (unsigned)((sizeof(hdr) + body_sz) / 1024u));
}

static void obb_save_lh_cache_locked(void) {
    if (g_obb_shared.lh_saved || !g_obb_shared.lh_entries || g_obb_shared.lh_cnt <= 0) return;
    g_obb_shared.lh_saved = 1;
    int lh_cnt = g_obb_shared.lh_cnt;
    size_t body_sz = (size_t)lh_cnt * sizeof(ObbLhDiskRec);
    size_t tot_sz = sizeof(ObbLhDiskHdr) + body_sz;
    uint8_t *buf = (uint8_t *)malloc(tot_sz);
    if (!buf) return;
    ObbLhDiskHdr *hdr = (ObbLhDiskHdr *)buf;
    hdr->magic    = OBB_LH_CACHE_MAGIC;
    hdr->version  = 1u;
    hdr->obb_size = g_obb_shared.size;
    hdr->cd_off   = g_obb_shared.cd_off;
    hdr->cd_size  = g_obb_shared.cd_size;
    hdr->lh_cnt   = (uint32_t)lh_cnt;
    hdr->cd_hash  = g_obb_shared.cd_hash;
    ObbLhDiskRec *recs = (ObbLhDiskRec *)(buf + sizeof(ObbLhDiskHdr));
    for (int i = 0; i < lh_cnt; i++) {
        recs[i].valid = g_obb_shared.lh_entries[i].valid;
        sceClibMemcpy(recs[i].hdr, g_obb_shared.lh_entries[i].hdr, 30);
    }
    const char *tmp_path = OBB_LH_CACHE_PATH ".tmp";
    SceUID fd = sceIoOpen(tmp_path, SCE_O_WRONLY | SCE_O_CREAT | SCE_O_TRUNC, 0777);
    if (fd >= 0) {
        size_t wrote = 0;
        while (wrote < tot_sz) {
            int w = sceIoWrite(fd, buf + wrote, (SceSize)(tot_sz - wrote));
            if (w <= 0) break;
            wrote += (size_t)w;
        }
        sceIoClose(fd);
        if (wrote == tot_sz) {
            sceIoRemove(OBB_LH_CACHE_PATH);
            if (sceIoRename(tmp_path, OBB_LH_CACHE_PATH) >= 0) {
                LOGI("[OBB-IO] Saved persistent LH cache (%d/%d valid, %uKB)",
                     g_obb_shared.lh_valid_cnt, lh_cnt, (unsigned)(tot_sz / 1024u));
            } else {
                sceIoRemove(tmp_path);
            }
        } else {
            sceIoRemove(tmp_path);
        }
    }
    free(buf);
}

// M8 P6 + M9/M10: One-time ZIP Central Directory scan on first OBB open to:
// 1. Identify incomplete .split* sets and fast-fail orphaned shards (prevents 0.4 FPS SD retry storm).
// 2. Retain the CD (~718 KB) and build/load a sorted Local Header cache (~287 KB) so Unity's 2x 7,972-entry
//    boot scan across 3 GB hits RAM on Pass 1 (warm) and Pass 2 (cold+warm).
static void obb_scan_incomplete_splits_locked(SceUID sfd, int64_t fsz) {
    g_obb_shared.broken_set_cnt = 0;
    g_obb_shared.broken_shard_cnt = 0;
    g_obb_shared.cd_buf = NULL;
    g_obb_shared.cd_off = 0;
    g_obb_shared.cd_size = 0;
    g_obb_shared.cd_hash = 0;
    g_obb_shared.lh_entries = NULL;
    g_obb_shared.lh_cnt = 0;
    g_obb_shared.lh_valid_cnt = 0;
    g_obb_shared.lh_saved = 0;
    g_obb_shared.lh_ram_hits = 0;
    if (sfd < 0 || fsz < 22LL) return;

    size_t tail_sz = (fsz > 4096LL) ? 4096u : (size_t)fsz;
    uint8_t tail[4096];
    if (sceIoLseek(sfd, (SceOff)(fsz - (int64_t)tail_sz), SCE_SEEK_SET) < 0) return;
    int tr = sceIoRead(sfd, tail, (SceSize)tail_sz);
    if (tr < 22) return;

    int eocd = -1;
    for (int i = tr - 22; i >= 0; i--) {
        if (rd_le32(tail + i) == 0x06054B50u) {
            eocd = i;
            break;
        }
    }
    if (eocd < 0) return;
    uint16_t total_ent = rd_le16(tail + eocd + 10);
    uint32_t cd_size   = rd_le32(tail + eocd + 12);
    uint32_t cd_off    = rd_le32(tail + eocd + 16);
    if (cd_size == 0 || cd_size > 8u * 1024u * 1024u || (int64_t)cd_off + (int64_t)cd_size > fsz) return;

    uint8_t *cd = (uint8_t *)malloc(cd_size);
    if (!cd) return;
    if (sceIoLseek(sfd, (SceOff)cd_off, SCE_SEEK_SET) < 0) { free(cd); return; }
    size_t got = 0;
    while (got < cd_size) {
        int r = sceIoRead(sfd, cd + got, (SceSize)(cd_size - got));
        if (r <= 0) break;
        got += (size_t)r;
    }
    if (got < cd_size) { free(cd); return; }

    const int max_sets = 256;
    SplitSetTmp *sets = (SplitSetTmp *)calloc((size_t)max_sets, sizeof(SplitSetTmp));
    if (!sets) { free(cd); return; }
    int n_sets = 0;

    // Pass 1: discover all .split* sets and which indices are present
    size_t off = 0;
    uint32_t parsed = 0;
    while (off + 46u <= cd_size) {
        if (rd_le32(cd + off) != 0x02014B50u) break;
        uint16_t nlen = rd_le16(cd + off + 28);
        uint16_t elen = rd_le16(cd + off + 30);
        uint16_t clen = rd_le16(cd + off + 32);
        if (off + 46u + nlen + elen + clen > cd_size) break;
        const char *name = (const char *)(cd + off + 46u);
        if (nlen < 192 && g_scene_header_count < 256) {
            char path[192];
            memcpy(path, name, nlen); path[nlen] = 0;
            const char *base = strrchr(path, '/'); base = base ? base + 1 : path;
            const char *digits = NULL;
            if (strncmp(base, "level", 5) == 0) digits = base + 5;
            else if (strncmp(base, "sharedassets", 12) == 0) digits = base + 12;
            if (digits && *digits >= '0' && *digits <= '9') {
                const char *end = digits;
                while (*end >= '0' && *end <= '9') end++;
                if ((*end == 0 || strcmp(end, ".split0") == 0) && (size_t)(end - base) < 32) {
                    uint32_t lh_off = rd_le32(cd + off + 42);
                    uint32_t comp_size = rd_le32(cd + off + 20);
                    uint8_t hdr[30];
                    if (sceIoLseek(sfd, lh_off, SCE_SEEK_SET) >= 0 &&
                        sceIoRead(sfd, hdr, sizeof(hdr)) == sizeof(hdr) &&
                        rd_le32(hdr) == 0x04034b50u) {
                        uint64_t start = (uint64_t)lh_off + 30u + rd_le16(hdr + 26) + rd_le16(hdr + 28);
                        uint64_t finish = start + comp_size;
                        if (comp_size && finish <= (uint64_t)fsz && finish <= 0xffffffffu) {
                            unsigned i = g_scene_header_count++;
                            g_scene_headers[i].off = (uint32_t)start;
                            g_scene_headers[i].end = (uint32_t)finish;
                            memcpy(g_scene_headers[i].name, base, (size_t)(end - base));
                            g_scene_headers[i].name[end - base] = 0;
                        }
                    }
                }
            }
        }
        size_t blen = 0;
        int k = 0;
        if (parse_split_name(name, nlen, &blen, &k)) {
            int found = -1;
            for (int s = 0; s < n_sets; s++) {
                if (sets[s].base_len == blen && memcmp(sets[s].base_ptr, name, blen) == 0) {
                    found = s;
                    break;
                }
            }
            if (found < 0 && n_sets < max_sets) {
                found = n_sets++;
                sets[found].base_ptr = name;
                sets[found].base_len = blen;
                sets[found].max_k = -1;
                sets[found].present_cnt = 0;
                sets[found].mask = 0;
                sets[found].broken_set_idx = -1;
            }
            if (found >= 0) {
                if (k > sets[found].max_k) sets[found].max_k = k;
                if (k >= 0 && k < 64) {
                    if (!(sets[found].mask & (1ULL << k))) {
                        sets[found].mask |= (1ULL << k);
                        sets[found].present_cnt++;
                    }
                } else {
                    sets[found].present_cnt++;
                }
            }
        }
        parsed++;
        off += 46u + nlen + elen + clen;
    }

    // Mark incomplete split sets (any missing shard in 0..max_k)
    for (int s = 0; s < n_sets; s++) {
        if (sets[s].max_k >= 0 && sets[s].present_cnt < sets[s].max_k + 1) {
            if (g_obb_shared.broken_set_cnt < OBB_MAX_BROKEN_SETS) {
                int bi = g_obb_shared.broken_set_cnt++;
                sets[s].broken_set_idx = bi;
                size_t cp = sets[s].base_len;
                if (cp >= sizeof(g_obb_shared.broken_sets[bi].name)) {
                    cp = sizeof(g_obb_shared.broken_sets[bi].name) - 1u;
                }
                memcpy(g_obb_shared.broken_sets[bi].name, sets[s].base_ptr, cp);
                g_obb_shared.broken_sets[bi].name[cp] = '\0';
                g_obb_shared.broken_sets[bi].logged = 0;
            }
        }
    }

    // Pass 2: record orphaned shard ranges for incomplete split sets
    if (g_obb_shared.broken_set_cnt > 0) {
        off = 0;
        while (off + 46u <= cd_size) {
            if (rd_le32(cd + off) != 0x02014B50u) break;
            uint32_t comp_sz = rd_le32(cd + off + 20);
            uint16_t nlen    = rd_le16(cd + off + 28);
            uint16_t elen    = rd_le16(cd + off + 30);
            uint16_t clen    = rd_le16(cd + off + 32);
            uint32_t lh_off  = rd_le32(cd + off + 42);
            if (off + 46u + nlen + elen + clen > cd_size) break;
            const char *name = (const char *)(cd + off + 46u);
            size_t blen = 0;
            int k = 0;
            if (comp_sz > 0 && parse_split_name(name, nlen, &blen, &k)) {
                for (int s = 0; s < n_sets; s++) {
                    if (sets[s].broken_set_idx >= 0 && sets[s].base_len == blen &&
                        memcmp(sets[s].base_ptr, name, blen) == 0) {
                        if (g_obb_shared.broken_shard_cnt < OBB_MAX_BROKEN_SHARDS) {
                            ObbBrokenShard *sh = &g_obb_shared.broken_shards[g_obb_shared.broken_shard_cnt++];
                            sh->lh_off    = (int64_t)lh_off;
                            sh->data_off  = 0;
                            sh->end_off   = 0;
                            sh->comp_size = comp_sz;
                            sh->name_len  = nlen;
                            sh->set_idx   = (uint16_t)sets[s].broken_set_idx;
                        }
                        break;
                    }
                }
            }
            off += 46u + nlen + elen + clen;
        }
        // Sort shards by lh_off for O(log N) lookup during reads
        for (int i = 1; i < g_obb_shared.broken_shard_cnt; i++) {
            ObbBrokenShard key = g_obb_shared.broken_shards[i];
            int j = i - 1;
            while (j >= 0 && g_obb_shared.broken_shards[j].lh_off > key.lh_off) {
                g_obb_shared.broken_shards[j + 1] = g_obb_shared.broken_shards[j];
                j--;
            }
            g_obb_shared.broken_shards[j + 1] = key;
        }
    }

    LOGI("[OBB-IO] CD scan (%u/%u entries, %d split sets): %d incomplete split sets (%d orphaned shards -> fast-fail %s)",
         (unsigned)parsed, (unsigned)total_ent, n_sets, g_obb_shared.broken_set_cnt,
         g_obb_shared.broken_shard_cnt, g_obb_shared.broken_shard_cnt > 0 ? "ARMED" : "idle/clean OBB");
    free(sets);

    // M9: Keep CD + sorted Local Header index in RAM (~1 MB) if within strict bounds
    int keep_cd = (cd_size <= 2u * 1024u * 1024u && parsed > 0u && parsed <= 16384u);
    if (keep_cd) {
        ObbLhCacheEntry *lh = (ObbLhCacheEntry *)calloc((size_t)parsed, sizeof(ObbLhCacheEntry));
        if (lh) {
            size_t lh_pos = 0;
            uint32_t lh_i = 0;
            uint32_t prev_off = 0;
            int is_sorted = 1;
            while (lh_pos + 46u <= cd_size && lh_i < parsed) {
                if (rd_le32(cd + lh_pos) != 0x02014B50u) break;
                uint16_t nlen = rd_le16(cd + lh_pos + 28);
                uint16_t elen = rd_le16(cd + lh_pos + 30);
                uint16_t clen = rd_le16(cd + lh_pos + 32);
                if (lh_pos + 46u + nlen + elen + clen > cd_size) break;
                uint32_t loff = rd_le32(cd + lh_pos + 42);
                if (lh_i > 0 && loff < prev_off) is_sorted = 0;
                prev_off = loff;
                lh[lh_i].lh_off = loff;
                lh_i++;
                lh_pos += 46u + nlen + elen + clen;
            }
            if (lh_i > 0) {
                if (!is_sorted) qsort(lh, lh_i, sizeof(ObbLhCacheEntry), cmp_lh_entry);
                int sparse_cnt = 0;
                for (uint32_t i = 0; i < lh_i; i++) {
                    int far_prev = (i == 0) || ((lh[i].lh_off - lh[i - 1].lh_off) >= OBB_BLK_SIZE);
                    int far_next = (i + 1 == lh_i) || ((lh[i + 1].lh_off - lh[i].lh_off) >= OBB_BLK_SIZE);
                    if (far_prev && far_next) {
                        lh[i].is_sparse = 1;
                        sparse_cnt++;
                    }
                }
                uint64_t cd_hash = obb_hash_cd(cd, cd_size);
                g_obb_shared.lh_entries = lh;
                g_obb_shared.lh_cnt = (int)lh_i;
                g_obb_shared.cd_buf = cd;
                g_obb_shared.cd_off = (int64_t)cd_off;
                g_obb_shared.cd_size = cd_size;
                g_obb_shared.cd_hash = cd_hash;
                LOGI("[OBB-IO] Boot metadata cache armed: CD=%uKB + LH=%d entries (%uKB, %d sparse)",
                     (unsigned)(cd_size / 1024u), g_obb_shared.lh_cnt,
                     (unsigned)((lh_i * sizeof(ObbLhCacheEntry)) / 1024u), sparse_cnt);
                obb_try_load_lh_cache_locked(fsz, (int64_t)cd_off, cd_size, cd_hash, lh, (int)lh_i);
                return;
            }
            free(lh);
        }
    }
    free(cd);
}

// Check if a read at [pos, pos+count) hits the payload of a known-incomplete split shard.
// Allows ZIP local header reads to pass normally; fast-fails payload reads with EIO (zero SD I/O).
static int obb_is_broken_split_payload_locked(int64_t pos, size_t count) {
    int n = g_obb_shared.broken_shard_cnt;
    if (n <= 0 || count == 0) return 0;
    // Binary search for largest index with lh_off <= pos
    int lo = 0, hi = n - 1, cand = -1;
    while (lo <= hi) {
        int mid = (lo + hi) >> 1;
        if (g_obb_shared.broken_shards[mid].lh_off <= pos) {
            cand = mid;
            lo = mid + 1;
        } else {
            hi = mid - 1;
        }
    }
    if (cand < 0) return 0;
    ObbBrokenShard *sh = &g_obb_shared.broken_shards[cand];
    int64_t max_end = sh->end_off ? sh->end_off : (sh->lh_off + 30LL + (int64_t)sh->name_len + 8192LL + (int64_t)sh->comp_size);
    if (pos >= max_end) return 0;

    // Resolve exact local-header payload offset lazily on first touch of this shard
    if (sh->data_off == 0) {
        uint8_t lh[30];
        if (sceIoLseek(g_obb_shared.fd, (SceOff)sh->lh_off, SCE_SEEK_SET) >= 0) {
            int r = sceIoRead(g_obb_shared.fd, lh, 30);
            g_obb_shared.phys_pos = sh->lh_off + (r > 0 ? r : 0);
            if (r == 30 && rd_le32(lh) == 0x04034B50u) {
                uint16_t ln = rd_le16(lh + 26);
                uint16_t le = rd_le16(lh + 28);
                sh->data_off = sh->lh_off + 30LL + (int64_t)ln + (int64_t)le;
                sh->end_off  = sh->data_off + (int64_t)sh->comp_size;
            }
        }
        if (sh->data_off == 0) {
            sh->data_off = sh->lh_off + 30LL + (int64_t)sh->name_len;
            sh->end_off  = sh->data_off + (int64_t)sh->comp_size;
        }
    }
    if (pos >= sh->data_off && pos < sh->end_off) {
        if (sh->set_idx < (uint16_t)g_obb_shared.broken_set_cnt) {
            const char *full = g_obb_shared.broken_sets[sh->set_idx].name;
            const char *slash = strrchr(full, '/');
            const char *short_name = slash ? (slash + 1) : full;
            snprintf(g_obb_shared.last_broken_asset, sizeof(g_obb_shared.last_broken_asset), "%s", short_name);
            g_obb_shared.last_broken_us = sceKernelGetProcessTimeWide();
            if (!g_obb_shared.broken_sets[sh->set_idx].logged) {
                g_obb_shared.broken_sets[sh->set_idx].logged = 1;
                LOGW("[OBB-IO] Fast-failing payload read into incomplete split asset '%s' (missing shard(s); prevents SD retry storm)",
                     full);
            }
        }
        __atomic_add_fetch(&g_obb_fastfails, 1ULL, __ATOMIC_RELAXED);
        return 1;
    }
    return 0;
}

// Returns 1 if mapped is handled by persistent shared OBB cache, 0 to fall back to dedicated sceIoOpen, -1 on ENOENT
static int obb_shared_ensure_open(const char *mapped) {
    ensure_obb_cache_mtx();
    sceKernelLockLwMutex(&g_obb_shared.mtx, 1, NULL);
    if (g_obb_shared.fd >= 0) {
        int same = (strcmp(g_obb_shared.path, mapped) == 0);
        sceKernelUnlockLwMutex(&g_obb_shared.mtx, 1);
        return same ? 1 : 0;
    }
    SceUID sfd = sceIoOpen(mapped, SCE_O_RDONLY, 0777);
    if (sfd < 0) {
        sceKernelUnlockLwMutex(&g_obb_shared.mtx, 1);
        return -1;
    }
    SceIoStat st;
    memset(&st, 0, sizeof(st));
    int st_ok = (sceIoGetstatByFd(sfd, &st) == 0) || (sceIoGetstat(mapped, &st) == 0);
    SceOff fsz = sceIoLseek(sfd, 0, SCE_SEEK_END);
    sceIoLseek(sfd, 0, SCE_SEEK_SET);
    if (fsz < 0 && st_ok) fsz = st.st_size;
    if (st_ok && fsz > 0) st.st_size = fsz;

    // Allocate OBB block cache in OS LPDDR MemBlock (frees Newlib heap for Unity/IL2CPP!)
    // Try 128 slots (+4 prefetch = 8.25 MB) -> 64 (+4 = 4.25 MB) -> 32 (+4 = 2.25 MB), then memalign fallback.
    int slots = 0;
    SceUID slab_uid = -1;
    uint8_t *slab = NULL;
    uint8_t *prefetch_buf = NULL;
    const int try_slots[3] = { OBB_CACHE_MAX_SLOTS, OBB_CACHE_MID_SLOTS, OBB_CACHE_MIN_SLOTS };
    for (int t = 0; t < 3; t++) {
        int cand = try_slots[t];
        SceSize mb_sz = (SceSize)(cand + OBB_PREFETCH_BLKS) * (SceSize)OBB_BLK_SIZE;
        SceUID uid = sceKernelAllocMemBlock("obb_cache", SCE_KERNEL_MEMBLOCK_TYPE_USER_RW, mb_sz, NULL);
        if (uid >= 0) {
            void *base = NULL;
            if (sceKernelGetMemBlockBase(uid, &base) >= 0 && base) {
                slab_uid = uid;
                slab = (uint8_t *)base;
                prefetch_buf = slab + (size_t)cand * OBB_BLK_SIZE;
                slots = cand;
                break;
            }
            sceKernelFreeMemBlock(uid);
        }
    }
    if (!slab) {
        slots = OBB_CACHE_MIN_SLOTS;
        slab = (uint8_t *)memalign(4096, (size_t)slots * OBB_BLK_SIZE);
        if (!slab) slots = 0;
    }

    g_obb_shared.fd = sfd;
    g_obb_shared.size = (fsz >= 0) ? (int64_t)fsz : 0LL;
    obb_scan_incomplete_splits_locked(sfd, g_obb_shared.size);
    sceIoLseek(sfd, 0, SCE_SEEK_SET);
    g_obb_shared.phys_pos = 0;
    g_obb_shared.st = st;
    g_obb_shared.st_valid = st_ok;
    snprintf(g_obb_shared.path, sizeof(g_obb_shared.path), "%s", mapped);
    g_obb_shared.slab_uid = slab_uid;
    g_obb_shared.slab = slab;
    g_obb_shared.prefetch_buf = prefetch_buf;
    g_obb_shared.num_slots = slots;
    g_obb_shared.lru_tick = 0;
    g_obb_shared.last_miss_blk_off = -1LL;
    g_obb_shared.seq_miss_streak = 0;
    for (int i = 0; i < OBB_HASH_SIZE; i++) g_obb_shared.slot_hash[i] = -1;
    for (int i = 0; i < OBB_CACHE_MAX_SLOTS; i++) {
        g_obb_shared.slots[i].data  = (i < slots && slab) ? (slab + (size_t)i * OBB_BLK_SIZE) : NULL;
        g_obb_shared.slots[i].off   = 0;
        g_obb_shared.slots[i].len   = 0;
        g_obb_shared.slots[i].lru   = 0;
        g_obb_shared.slots[i].valid = 0;
    }
    __atomic_add_fetch(&g_obb_opens, 1ULL, __ATOMIC_RELAXED);
    LOGI("[OBB-IO] Shared cached handle ready: %s (sce=%d, size=%lld B, cache=%dx%uKB=%uKB via %s)",
         mapped, (int)sfd, (long long)g_obb_shared.size, slots,
         (unsigned)(OBB_BLK_SIZE / 1024u), (unsigned)((slots * OBB_BLK_SIZE) / 1024u),
         (slab_uid >= 0) ? "MemBlock" : "heap");
    sceKernelUnlockLwMutex(&g_obb_shared.mtx, 1);
    return 1;
}

static inline uint32_t obb_blk_hash_idx(int64_t blk_off) {
    uint64_t k = (uint64_t)blk_off >> 16;
    return (uint32_t)((k * 2654435761ULL) & (OBB_HASH_SIZE - 1u));
}

static int obb_slot_lookup_locked(int64_t blk_off) {
    uint32_t h = obb_blk_hash_idx(blk_off);
    for (int p = 0; p < OBB_HASH_SIZE; p++) {
        uint32_t idx = (h + (uint32_t)p) & (OBB_HASH_SIZE - 1u);
        int16_t s = g_obb_shared.slot_hash[idx];
        if (s < 0) return -1;
        if (g_obb_shared.slots[s].valid && g_obb_shared.slots[s].off == blk_off) return (int)s;
    }
    return -1;
}

static void obb_slot_rebuild_hash_locked(void) {
    for (int i = 0; i < OBB_HASH_SIZE; i++) g_obb_shared.slot_hash[i] = -1;
    for (int i = 0; i < g_obb_shared.num_slots; i++) {
        if (!g_obb_shared.slots[i].valid) continue;
        uint32_t h = obb_blk_hash_idx(g_obb_shared.slots[i].off);
        for (int p = 0; p < OBB_HASH_SIZE; p++) {
            uint32_t idx = (h + (uint32_t)p) & (OBB_HASH_SIZE - 1u);
            if (g_obb_shared.slot_hash[idx] < 0) {
                g_obb_shared.slot_hash[idx] = (int16_t)i;
                break;
            }
        }
    }
}

static int obb_pick_victim_slot_locked(void) {
    int evict_idx = 0;
    uint32_t min_lru = 0xFFFFFFFFu;
    for (int i = 0; i < g_obb_shared.num_slots; i++) {
        ObbCacheSlot *s = &g_obb_shared.slots[i];
        if (!s->valid) return i;
        if (s->lru < min_lru) {
            min_lru = s->lru;
            evict_idx = i;
        }
    }
    return evict_idx;
}

// Caller holds the shared OBB mutex. Uses single-syscall sceIoPread instead of
// sceIoLseek + sceIoRead (halves kernel I/O syscall overhead on Vita eMMC/SD2Vita).
// A zero return before the known end is an I/O failure, not a cacheable block.
static int obb_pread_full_locked(int64_t off, void *dst, size_t want) {
    if (g_obb_shared.phys_pos != off) {
        __atomic_add_fetch(&g_obb_seeks, 1ULL, __ATOMIC_RELAXED);
    }
    size_t done = 0;
    while (done < want) {
        int r = sceIoPread(g_obb_shared.fd, (uint8_t *)dst + done,
                           (SceSize)(want - done), (SceOff)(off + (int64_t)done));
        if (r <= 0) {
            static unsigned errors;
            if (errors++ < 32 || (errors & 255u) == 0)
                LOGW("[OBB-ERR] offset=%lld wanted=%u got=%u rc=0x%x", (long long)off,
                     (unsigned)want, (unsigned)done, (unsigned)r);
            if (r < 0) g_obb_shared.phys_pos = -1;
            return -1;
        }
        done += (size_t)r;
    }
    g_obb_shared.phys_pos = off + (int64_t)done;
    if (egl_shim_obb_verify()) {
        uint8_t check[4096];
        size_t verified = 0;
        while (verified < done) {
            size_t chunk = done - verified;
            if (chunk > sizeof(check)) chunk = sizeof(check);
            int r = sceIoPread(g_obb_shared.fd, check, (SceSize)chunk,
                               (SceOff)(off + (int64_t)verified));
            if (r <= 0) {
                LOGW("[OBB-ERR] verify offset=%lld wanted=%u got=%u rc=0x%x", (long long)off, (unsigned)done, (unsigned)verified, (unsigned)r);
                g_obb_shared.phys_pos = -1;
                return -1;
            }
            if (memcmp(check, (uint8_t *)dst + verified, (size_t)r) != 0)
                LOGW("[OBB-VERIFY] mismatch offset=%lld wanted=%u got=%u", (long long)(off + (int64_t)verified), (unsigned)chunk, (unsigned)r);
            verified += (size_t)r;
        }
        g_obb_shared.phys_pos = off + (int64_t)done;
    }
    return (int)done;
}

static ssize_t obb_shared_read_at(int64_t pos, uint8_t *dst, size_t count) {
    diag_op(9, (unsigned)pos, (unsigned)count);
    ensure_obb_cache_mtx();
    sceKernelLockLwMutex(&g_obb_shared.mtx, 1, NULL);
    if (g_obb_shared.fd < 0 || pos < 0 || pos >= g_obb_shared.size || count == 0) {
        sceKernelUnlockLwMutex(&g_obb_shared.mtx, 1);
        return 0;
    }
    if (egl_shim_scene_trace_ready()) {
        static char last_scene[32];
        for (unsigned i = 0; i < g_scene_header_count; i++) {
            if ((uint64_t)pos < g_scene_headers[i].end &&
                (uint64_t)pos + count > g_scene_headers[i].off) {
                if (strcmp(last_scene, g_scene_headers[i].name) != 0) {
                    memcpy(last_scene, g_scene_headers[i].name, sizeof(last_scene));
                    LOGI("[SCENE] payload %s thread=0x%x", last_scene, (unsigned)sceKernelGetThreadId());
                }
                break;
            }
        }
    }
    if (obb_is_broken_split_payload_locked(pos, count)) {
        sceKernelUnlockLwMutex(&g_obb_shared.mtx, 1);
        return -1;
    }
    size_t rem = count;
    int64_t avail = g_obb_shared.size - pos;
    if ((int64_t)rem > avail) rem = (size_t)avail;

    // M9 Fast-path 1: Serve ZIP Central Directory reads directly from cached CD in RAM (0 SD I/O)
    if (g_obb_shared.cd_buf && pos >= g_obb_shared.cd_off &&
        (pos + (int64_t)rem) <= (g_obb_shared.cd_off + (int64_t)g_obb_shared.cd_size)) {
        memcpy(dst, g_obb_shared.cd_buf + (pos - g_obb_shared.cd_off), rem);
        __atomic_add_fetch(&g_obb_cache_hits, 1ULL, __ATOMIC_RELAXED);
        sceKernelUnlockLwMutex(&g_obb_shared.mtx, 1);
        return (ssize_t)rem;
    }

    size_t total = 0;
    uint64_t io_us_acc = 0;
    ObbLhCacheEntry *dense_lh = NULL;

    // M9 Fast-path 2: Serve 30-byte ZIP Local Header reads from cached LH table (Pass 2 = 100% RAM hit,
    // sparse Pass 1 = 30 B read instead of 64 KB block amplification, dense Pass 1 populates from 64 KB block)
    if (g_obb_shared.lh_entries && g_obb_shared.lh_cnt > 0 && rem <= 30u && pos <= 0xFFFFFFFFLL) {
        uint32_t upos = (uint32_t)pos;
        int lo = 0, hi = g_obb_shared.lh_cnt - 1, cand = -1;
        while (lo <= hi) {
            int mid = (lo + hi) >> 1;
            if (g_obb_shared.lh_entries[mid].lh_off <= upos) {
                cand = mid;
                lo = mid + 1;
            } else {
                hi = mid - 1;
            }
        }
        if (cand >= 0) {
            ObbLhCacheEntry *e = &g_obb_shared.lh_entries[cand];
            if ((uint64_t)upos + (uint64_t)rem <= (uint64_t)e->lh_off + 30ULL) {
                if (e->valid) {
                    sceClibMemcpy(dst, e->hdr + (upos - e->lh_off), rem);
                    __atomic_add_fetch(&g_obb_cache_hits, 1ULL, __ATOMIC_RELAXED);
                    g_obb_shared.lh_ram_hits++;
                    if (!g_obb_shared.lh_saved && g_obb_shared.lh_ram_hits >= 32u &&
                        g_obb_shared.lh_valid_cnt >= (g_obb_shared.lh_cnt * 3) / 4) {
                        obb_save_lh_cache_locked();
                    }
                    sceKernelUnlockLwMutex(&g_obb_shared.mtx, 1);
                    return (ssize_t)rem;
                }
                if (e->is_sparse) {
                    uint64_t t0 = sceKernelGetProcessTimeWide();
                    int r = obb_pread_full_locked((int64_t)e->lh_off, e->hdr, 30);
                    uint64_t t1 = sceKernelGetProcessTimeWide();
                    if (t1 > t0) io_us_acc += (t1 - t0);
                    __atomic_add_fetch(&g_obb_cache_misses, 1ULL, __ATOMIC_RELAXED);
                    if (r < 0) {
                        sceKernelUnlockLwMutex(&g_obb_shared.mtx, 1);
                        return -1;
                    }
                    if (r == 30) {
                        e->valid = 1;
                        g_obb_shared.lh_valid_cnt++;
                        if (!g_obb_shared.lh_saved && g_obb_shared.lh_valid_cnt >= g_obb_shared.lh_cnt) {
                            obb_save_lh_cache_locked();
                        }
                        sceClibMemcpy(dst, e->hdr + (upos - e->lh_off), rem);
                        sceKernelUnlockLwMutex(&g_obb_shared.mtx, 1);
                        if (io_us_acc > 0) __atomic_add_fetch(&g_obb_read_us, io_us_acc, __ATOMIC_RELAXED);
                        return (ssize_t)rem;
                    }
                } else {
                    dense_lh = e;
                }
            }
        }
    }

    // Large sequential reads (>= 256 KB) bypass block cache when the starting block is not cached,
    // avoiding double-copy and keeping hot ZIP/asset header blocks resident in the LRU cache.
    if (rem >= OBB_DIRECT_THRESH) {
        int64_t first_blk = pos & ~((int64_t)OBB_BLK_SIZE - 1LL);
        int cached = (g_obb_shared.num_slots > 0 && obb_slot_lookup_locked(first_blk) >= 0);
        if (!cached) {
            uint64_t t0 = sceKernelGetProcessTimeWide();
            int r = obb_pread_full_locked(pos, dst, rem);
            uint64_t t1 = sceKernelGetProcessTimeWide();
            if (r < 0) {
                sceKernelUnlockLwMutex(&g_obb_shared.mtx, 1);
                return -1;
            }
            if (t1 > t0) io_us_acc += (t1 - t0);
            __atomic_add_fetch(&g_obb_cache_misses, 1ULL, __ATOMIC_RELAXED);
            total = (size_t)r;
            rem = 0;
        }
    }

    while (rem > 0) {
        if (g_obb_shared.num_slots <= 0) {
            uint64_t t0 = sceKernelGetProcessTimeWide();
            int r = obb_pread_full_locked(pos, dst + total, rem);
            uint64_t t1 = sceKernelGetProcessTimeWide();
            if (r <= 0) {
                sceKernelUnlockLwMutex(&g_obb_shared.mtx, 1);
                return (r < 0 && total == 0) ? -1 : (ssize_t)total;
            }
            if (t1 > t0) io_us_acc += (t1 - t0);
            total += (size_t)r;
            pos += (int64_t)r;
            rem -= (size_t)r;
            break;
        }

        int64_t blk_off = pos & ~((int64_t)OBB_BLK_SIZE - 1LL);
        size_t blk_in = (size_t)(pos - blk_off);
        size_t take = OBB_BLK_SIZE - blk_in;
        if (take > rem) take = rem;

        int hit_idx = obb_slot_lookup_locked(blk_off);
        ObbCacheSlot *hit = (hit_idx >= 0) ? &g_obb_shared.slots[hit_idx] : NULL;

        if (hit) {
            hit->lru = ++g_obb_shared.lru_tick;
            __atomic_add_fetch(&g_obb_cache_hits, 1ULL, __ATOMIC_RELAXED);
        } else {
            if (blk_off == g_obb_shared.last_miss_blk_off + (int64_t)OBB_BLK_SIZE) {
                g_obb_shared.seq_miss_streak++;
            } else {
                g_obb_shared.seq_miss_streak = 0;
            }
            g_obb_shared.last_miss_blk_off = blk_off;

            int do_prefetch = (g_obb_shared.seq_miss_streak >= (egl_shim_obb_readahead() ? 1 : 2) &&
                               g_obb_shared.prefetch_buf != NULL &&
                               g_obb_shared.num_slots >= OBB_PREFETCH_BLKS &&
                               blk_off + (int64_t)(OBB_PREFETCH_BLKS * OBB_BLK_SIZE) <= g_obb_shared.size &&
                               obb_slot_lookup_locked(blk_off + (int64_t)OBB_BLK_SIZE) < 0 &&
                               obb_slot_lookup_locked(blk_off + 2LL * (int64_t)OBB_BLK_SIZE) < 0 &&
                               obb_slot_lookup_locked(blk_off + 3LL * (int64_t)OBB_BLK_SIZE) < 0);

            if (do_prefetch) {
                size_t want_pf = (size_t)OBB_PREFETCH_BLKS * OBB_BLK_SIZE;
                uint64_t t0 = sceKernelGetProcessTimeWide();
                int r = obb_pread_full_locked(blk_off, g_obb_shared.prefetch_buf, want_pf);
                uint64_t t1 = sceKernelGetProcessTimeWide();
                if (r <= 0) {
                    sceKernelUnlockLwMutex(&g_obb_shared.mtx, 1);
                    return (r < 0 && total == 0) ? -1 : (ssize_t)total;
                }
                    if (t1 > t0) io_us_acc += (t1 - t0);
                __atomic_add_fetch(&g_obb_cache_misses, 1ULL, __ATOMIC_RELAXED);
                int got_blks = (int)(((size_t)r + OBB_BLK_SIZE - 1u) / OBB_BLK_SIZE);
                if (got_blks > OBB_PREFETCH_BLKS) got_blks = OBB_PREFETCH_BLKS;
                for (int b = 0; b < got_blks; b++) {
                    int vidx = obb_pick_victim_slot_locked();
                    ObbCacheSlot *vs = &g_obb_shared.slots[vidx];
                    size_t boff = (size_t)b * OBB_BLK_SIZE;
                    size_t blen = (size_t)r - boff;
                    if (blen > OBB_BLK_SIZE) blen = OBB_BLK_SIZE;
                    sceClibMemcpy(vs->data, g_obb_shared.prefetch_buf + boff, blen);
                    vs->valid = 1;
                    vs->off   = blk_off + (int64_t)boff;
                    vs->len   = blen;
                    vs->lru   = ++g_obb_shared.lru_tick;
                    if (b == 0) hit = vs;
                }
                obb_slot_rebuild_hash_locked();
            } else {
                int evict_idx = obb_pick_victim_slot_locked();
                hit = &g_obb_shared.slots[evict_idx];
                int was_valid = hit->valid;
                hit->valid = 0;
                if (was_valid) obb_slot_rebuild_hash_locked();
                size_t want_blk = OBB_BLK_SIZE;
                if (blk_off + (int64_t)want_blk > g_obb_shared.size) {
                    want_blk = (size_t)(g_obb_shared.size - blk_off);
                }
                uint64_t t0 = sceKernelGetProcessTimeWide();
                int r = obb_pread_full_locked(blk_off, hit->data, want_blk);
                uint64_t t1 = sceKernelGetProcessTimeWide();
                if (r <= 0) {
                    sceKernelUnlockLwMutex(&g_obb_shared.mtx, 1);
                    return (r < 0 && total == 0) ? -1 : (ssize_t)total;
                }
                    if (t1 > t0) io_us_acc += (t1 - t0);
                hit->valid = 1;
                hit->off = blk_off;
                hit->len = (size_t)r;
                hit->lru = ++g_obb_shared.lru_tick;
                if (was_valid) {
                    obb_slot_rebuild_hash_locked();
                } else {
                    uint32_t h = obb_blk_hash_idx(blk_off);
                    for (int p = 0; p < OBB_HASH_SIZE; p++) {
                        uint32_t idx = (h + (uint32_t)p) & (OBB_HASH_SIZE - 1u);
                        if (g_obb_shared.slot_hash[idx] < 0) {
                            g_obb_shared.slot_hash[idx] = (int16_t)evict_idx;
                            break;
                        }
                    }
                }
                __atomic_add_fetch(&g_obb_cache_misses, 1ULL, __ATOMIC_RELAXED);
            }
        }

        if (blk_in >= hit->len) break;
        if (dense_lh && !dense_lh->valid &&
            (int64_t)dense_lh->lh_off >= blk_off &&
            (int64_t)dense_lh->lh_off + 30LL <= blk_off + (int64_t)hit->len) {
            sceClibMemcpy(dense_lh->hdr, hit->data + ((int64_t)dense_lh->lh_off - blk_off), 30);
            dense_lh->valid = 1;
            g_obb_shared.lh_valid_cnt++;
            if (!g_obb_shared.lh_saved && g_obb_shared.lh_valid_cnt >= g_obb_shared.lh_cnt) {
                obb_save_lh_cache_locked();
            }
        }
        if (take > hit->len - blk_in) take = hit->len - blk_in;
        sceClibMemcpy(dst + total, hit->data + blk_in, take);
        pos += (int64_t)take;
        total += take;
        rem -= take;
    }

    sceKernelUnlockLwMutex(&g_obb_shared.mtx, 1);
    if (io_us_acc > 0) __atomic_add_fetch(&g_obb_read_us, io_us_acc, __ATOMIC_RELAXED);
    return (ssize_t)total;
}

int bionic_open(const char *path, int flags, ...) {
    mode_t mode = 0666;
    if (flags & BIONIC_O_CREAT) {
        va_list ap;
        va_start(ap, flags);
        mode = (mode_t)va_arg(ap, int);
        va_end(ap);
    }
    char mapped[512];
    int is_write = (flags & (BIONIC_O_WRONLY | BIONIC_O_RDWR | BIONIC_O_CREAT | BIONIC_O_TRUNC)) != 0;
    if (is_metadata_path(path) && !is_write) {
        snprintf(mapped, sizeof(mapped), DATA_PATH "global-metadata.dat");
        LOGI("open(%s) -> decrypted %s", path, mapped);
    } else {
        bionic_io_remap_path(path, mapped, sizeof(mapped));
    }

    // Fast-fail Unity's speculative probes like "...main.obb/assets/..." without hitting Vita SD card VFS
    if (is_archive_subpath(mapped)) {
        errno = ENOENT;
        return -1;
    }

    // Use native 64-bit sceIoOpen for .obb files (supports >2 GiB repacked STORED OBBs
    // without VitaSDK newlib's 32-bit off_t truncation). Read-only OBB opens share one persistent
    // kernel handle + 128 KB LRU block cache (0 syscalls on repeated open/close/seek).
    if (ends_with_obb(mapped)) {
        if (!is_write) {
            int sh = obb_shared_ensure_open(mapped);
            if (sh < 0) {
                errno = ENOENT;
                return -1;
            }
            if (sh > 0) {
                int vfd = alloc_sce_fd_slot(g_obb_shared.fd, SCE_O_RDONLY, 1, mapped);
                if (vfd < 0) {
                    errno = EMFILE;
                    return -1;
                }
                return vfd;
            }
        }
        int sflags = oflags_bionic_to_sce(flags);
        SceUID sfd = sceIoOpen(mapped, sflags, 0777);
        if (sfd < 0) {
            errno = ENOENT;
            return -1;
        }
        int vfd = alloc_sce_fd_slot(sfd, sflags, 0, mapped);
        if (vfd < 0) {
            sceIoClose(sfd);
            errno = EMFILE;
            return -1;
        }
        uint64_t open_n = __atomic_add_fetch(&g_obb_opens, 1ULL, __ATOMIC_RELAXED);
        if (open_n <= 8ULL) {
            LOGI("[OBB-IO] open(%s -> %s, 0x%x) -> vfd=%d (sce=%d)", path ? path : "", mapped, flags, vfd, (int)sfd);
        }
        return vfd;
    }

    int nflags = oflags_bionic_to_newlib(flags);
    int fd = open(mapped, nflags, mode);
    if (fd >= 0 && fd < SCE_FD_BASE) {
        g_fd_table[fd].in_use = 1;
        g_fd_table[fd].is_sce = 0;
        g_fd_table[fd].sce_fd = -1;
        g_fd_table[fd].flags = nflags & ~(O_CREAT | O_TRUNC | O_EXCL);
        snprintf(g_fd_table[fd].path, sizeof(g_fd_table[fd].path), "%s", mapped);
    }
    if (fd < 0 && path && strstr(path, "/proc/") == NULL && strstr(path, "/sys/") == NULL &&
        strstr(path, "ArchivedEvents") == NULL) {
        static int open_fail_logs = 0;
        if (++open_fail_logs <= 5) {
            LOGW("open(%s -> %s, 0x%x) failed (errno=%d)", path, mapped, flags, errno);
        }
    }
    return fd;
}

static int is_obb_fd(int fd) {
    return (fd >= 0 && fd < MAX_TRACKED_FDS && g_fd_table[fd].in_use && strstr(g_fd_table[fd].path, ".obb") != NULL);
}

int bionic_close(int fd) {
    if (is_sce_fd(fd)) {
        SceUID sfd = g_fd_table[fd].sce_fd;
        int is_ro = g_fd_table[fd].is_obb_ro;
        ensure_fd_mtx();
        sceKernelLockLwMutex(&g_fd_mtx, 1, NULL);
        g_fd_table[fd].in_use = 0;
        g_fd_table[fd].is_sce = 0;
        g_fd_table[fd].is_obb_ro = 0;
        g_fd_table[fd].sce_fd = -1;
        g_fd_table[fd].obb_pos = 0;
        sceKernelUnlockLwMutex(&g_fd_mtx, 1);
        if (is_ro) return 0; // keep g_obb_shared.fd open persistently
        return (sceIoClose(sfd) < 0) ? -1 : 0;
    }
    if (fd >= 0 && fd < SCE_FD_BASE) {
        g_fd_table[fd].in_use = 0;
    }
    return close(fd);
}

int bionic_dup(int fd) {
    if (fd < 0 || fd >= MAX_TRACKED_FDS || !g_fd_table[fd].in_use) {
        errno = EBADF;
        return -1;
    }
    if (g_fd_table[fd].is_sce) {
        if (g_fd_table[fd].is_obb_ro) {
            int64_t cur_pos = g_fd_table[fd].obb_pos;
            int vfd = alloc_sce_fd_slot(g_fd_table[fd].sce_fd, g_fd_table[fd].flags, 1, g_fd_table[fd].path);
            if (vfd < 0) { errno = EMFILE; return -1; }
            g_fd_table[vfd].obb_pos = cur_pos;
            return vfd;
        }
        SceUID nfd = sceIoOpen(g_fd_table[fd].path, g_fd_table[fd].flags, 0777);
        if (nfd < 0) { errno = ENOENT; return -1; }
        SceOff pos = sceIoLseek(g_fd_table[fd].sce_fd, 0, SCE_SEEK_CUR);
        if (pos >= 0) sceIoLseek(nfd, pos, SCE_SEEK_SET);
        int vfd = alloc_sce_fd_slot(nfd, g_fd_table[fd].flags, 0, g_fd_table[fd].path);
        if (vfd < 0) { sceIoClose(nfd); errno = EMFILE; return -1; }
        return vfd;
    }
    int nfd = open(g_fd_table[fd].path, g_fd_table[fd].flags, 0666);
    if (nfd < 0) return -1;
    off_t pos = lseek(fd, 0, SEEK_CUR);
    if (pos >= 0) lseek(nfd, pos, SEEK_SET);
    if (nfd < SCE_FD_BASE) {
        g_fd_table[nfd] = g_fd_table[fd];
    }
    return nfd;
}

int bionic_dup2(int oldfd, int newfd) {
    (void)newfd;
    return bionic_dup(oldfd);
}
ssize_t bionic_read(int fd, void *buf, size_t count) {
    if (is_sce_fd(fd)) {
        ssize_t r;
        uint64_t t1;
        if (g_fd_table[fd].is_obb_ro) {
            int64_t pos = g_fd_table[fd].obb_pos;
            r = obb_shared_read_at(pos, (uint8_t *)buf, count);
            t1 = sceKernelGetProcessTimeWide();
            if (r < 0) { errno = EIO; return -1; }
            g_fd_table[fd].obb_pos = pos + (int64_t)r;
        } else {
            uint64_t t0 = sceKernelGetProcessTimeWide();
            int sr = sceIoRead(g_fd_table[fd].sce_fd, buf, (SceSize)count);
            t1 = sceKernelGetProcessTimeWide();
            if (sr < 0) { errno = EIO; return -1; }
            if (t1 > t0) __atomic_add_fetch(&g_obb_read_us, (t1 - t0), __ATOMIC_RELAXED);
            r = (ssize_t)sr;
        }
        __atomic_add_fetch(&g_obb_reads, 1ULL, __ATOMIC_RELAXED);
        if (r > 0) __atomic_add_fetch(&g_obb_bytes_read, (uint64_t)r, __ATOMIC_RELAXED);
        __atomic_store_n(&g_obb_last_read_us, t1, __ATOMIC_RELAXED);
        bionic_obb_activity_cb_t cb = g_obb_activity_cb;
        if (cb) {
            uint64_t prev = __atomic_load_n(&g_obb_cb_last_us, __ATOMIC_RELAXED);
            if (t1 > prev && (t1 - prev) >= 140000ULL) {
                __atomic_store_n(&g_obb_cb_last_us, t1, __ATOMIC_RELAXED);
                cb(t1);
            }
        }
        return r;
    }
    return read(fd, buf, count);
}
ssize_t bionic_write(int fd, const void *buf, size_t count) {
    if (is_sce_fd(fd)) {
        int r = sceIoWrite(g_fd_table[fd].sce_fd, buf, (SceSize)count);
        if (r < 0) { errno = EIO; return -1; }
        return (ssize_t)r;
    }
    return write(fd, buf, count);
}
static int64_t obb_virtual_lseek(int fd, int64_t off64, int whence) {
    int64_t base;
    if (whence == SEEK_CUR) base = g_fd_table[fd].obb_pos;
    else if (whence == SEEK_END) base = g_obb_shared.size;
    else base = 0LL;
    int64_t npos = base + off64;
    if (npos < 0) { errno = EINVAL; return -1LL; }
    g_fd_table[fd].obb_pos = npos;
    return npos;
}
off_t bionic_lseek(int fd, off_t offset, int whence) {
    if (is_sce_fd(fd)) {
        int64_t off64 = (whence == SEEK_SET) ? (int64_t)(uint32_t)offset : (int64_t)offset;
        if (g_fd_table[fd].is_obb_ro) {
            int64_t r = obb_virtual_lseek(fd, off64, whence);
            return (r < 0) ? (off_t)-1 : (off_t)r;
        }
        __atomic_add_fetch(&g_obb_seeks, 1ULL, __ATOMIC_RELAXED);
        SceOff r = sceIoLseek(g_fd_table[fd].sce_fd, (SceOff)off64, whence_to_sce(whence));
        if (r < 0) { errno = EINVAL; return (off_t)-1; }
        return (off_t)r;
    }
    return lseek(fd, offset, whence);
}
int64_t bionic_lseek64(int fd, int64_t offset, int whence) {
    if (is_sce_fd(fd)) {
        if (g_fd_table[fd].is_obb_ro) {
            return obb_virtual_lseek(fd, offset, whence);
        }
        __atomic_add_fetch(&g_obb_seeks, 1ULL, __ATOMIC_RELAXED);
        SceOff r = sceIoLseek(g_fd_table[fd].sce_fd, (SceOff)offset, whence_to_sce(whence));
        if (r < 0) { errno = EINVAL; return -1LL; }
        return (int64_t)r;
    }
    return (int64_t)lseek(fd, (off_t)offset, whence);
}

int bionic_stat(const char *path, stat_bionic *buf) {
    if (!path || !buf) { errno = EINVAL; return -1; }
    if (strcmp(path, "/system/lib/libOpenSLES.so") == 0) {
        // Force Unity/FMOD onto org/fmod/FMODAudioDevice -> PS Vita sceAudioOut driver
        errno = ENOENT;
        return -1;
    }
    char mapped[512];
    if (is_metadata_path(path)) {
        snprintf(mapped, sizeof(mapped), DATA_PATH "global-metadata.dat");
    } else {
        bionic_io_remap_path(path, mapped, sizeof(mapped));
    }
    if (is_archive_subpath(mapped)) {
        errno = ENOENT;
        return -1;
    }
    if (g_obb_shared.st_valid && strcmp(mapped, g_obb_shared.path) == 0) {
        sce_stat_to_bionic(&g_obb_shared.st, buf);
        return 0;
    }
    SceIoStat sst;
    if (sceIoGetstat(mapped, &sst) == 0) {
        sce_stat_to_bionic(&sst, buf);
        return 0;
    }
    errno = ENOENT;
    return -1;
}

int bionic_lstat(const char *path, stat_bionic *buf) {
    return bionic_stat(path, buf);
}

int bionic_fstat(int fd, stat_bionic *buf) {
    if (!buf) { errno = EINVAL; return -1; }
    if (is_sce_fd(fd)) {
        if (g_fd_table[fd].is_obb_ro && g_obb_shared.st_valid) {
            sce_stat_to_bionic(&g_obb_shared.st, buf);
            return 0;
        }
        SceIoStat sst;
        int rc = (sceIoGetstatByFd(g_fd_table[fd].sce_fd, &sst) == 0) ? 0 : -1;
        if (rc == 0) {
            sce_stat_to_bionic(&sst, buf);
        } else if (sceIoGetstat(g_fd_table[fd].path, &sst) == 0) {
            sce_stat_to_bionic(&sst, buf);
            rc = 0;
        }
        static uint32_t fstat_logs = 0;
        if (is_obb_fd(fd) && ++fstat_logs <= 8u) {
            LOGI("[OBB-IO] fstat(vfd=%d) -> rc=%d st_size=%lld", fd, rc, rc == 0 ? (long long)buf->st_size : -1LL);
        }
        return rc;
    }
    struct stat st;
    int rc = fstat(fd, &st);
    if (rc == 0) stat_newlib_to_bionic(&st, buf);
    return rc;
}

int bionic_statfs(const char *path, statfs_bionic *buf) {
    (void)path;
    if (!buf) { errno = EINVAL; return -1; }
    memset(buf, 0, sizeof(*buf));
    buf->f_bsize = 4096;
    buf->f_frsize = 4096;
    buf->f_blocks = 1024 * 1024;
    buf->f_bfree = 512 * 1024;
    buf->f_bavail = 512 * 1024;
    buf->f_namelen = 255;
    return 0;
}

int bionic_access(const char *path, int mode) {
    (void)mode;
    char mapped[512];
    bionic_io_remap_path(path, mapped, sizeof(mapped));
    struct stat st;
    return stat(mapped, &st);
}

int bionic_mkdir(const char *path, mode_t mode) {
    char mapped[512];
    bionic_io_remap_path(path, mapped, sizeof(mapped));
    return mkdir(mapped, mode);
}

int bionic_unlink(const char *path) {
    char mapped[512];
    bionic_io_remap_path(path, mapped, sizeof(mapped));
    return unlink(mapped);
}

int bionic_rmdir(const char *path) {
    char mapped[512];
    bionic_io_remap_path(path, mapped, sizeof(mapped));
    return rmdir(mapped);
}

int bionic_rename(const char *oldpath, const char *newpath) {
    char m1[512], m2[512];
    bionic_io_remap_path(oldpath, m1, sizeof(m1));
    bionic_io_remap_path(newpath, m2, sizeof(m2));
    return rename(m1, m2);
}

DIR *bionic_opendir(const char *path) {
    char mapped[512];
    bionic_io_remap_path(path, mapped, sizeof(mapped));
    return opendir(mapped);
}

dirent_bionic *bionic_readdir(DIR *dir) {
    static __thread dirent_bionic entry;
    struct dirent *d = readdir(dir);
    if (!d) return NULL;
    memset(&entry, 0, sizeof(entry));
    entry.d_ino = 1;
    entry.d_reclen = sizeof(entry);
    entry.d_type = SCE_S_ISDIR(d->d_stat.st_mode) ? 4 : 8; // DT_DIR : DT_REG
    snprintf(entry.d_name, sizeof(entry.d_name), "%s", d->d_name);
    return &entry;
}

int bionic_closedir(DIR *dir) { return closedir(dir); }

char *bionic_realpath(const char *path, char *resolved) {
    char mapped[512];
    bionic_io_remap_path(path, mapped, sizeof(mapped));
    if (!resolved) resolved = (char *)malloc(512);
    if (resolved) snprintf(resolved, 512, "%s", mapped);
    return resolved;
}

ssize_t bionic_readlink(const char *path, char *buf, size_t bufsiz) {
    (void)path; (void)buf; (void)bufsiz;
    errno = EINVAL;
    return -1;
}

char *bionic_getcwd(char *buf, size_t size) {
    if (!buf) {
        size = 256;
        buf = (char *)malloc(size);
    }
    if (buf) snprintf(buf, size, DATA_PATH);
    return buf;
}

int bionic_chdir(const char *path) {
    (void)path;
    return 0;
}

int bionic_fcntl(int fd, int cmd, ...) { (void)fd; (void)cmd; return 0; }
int bionic_ioctl(int fd, unsigned long req, ...) { (void)fd; (void)req; return 0; }
int bionic_flock(int fd, int op) { (void)fd; (void)op; return 0; }
int bionic_fsync(int fd) { (void)fd; return 0; }
int bionic_ftruncate(int fd, off_t length) { return ftruncate(fd, length); }

int bionic_truncate(const char *path, off_t length) {
    char mapped[512];
    bionic_io_remap_path(path, mapped, sizeof(mapped));
    int fd = open(mapped, O_WRONLY);
    if (fd < 0) return -1;
    int rc = ftruncate(fd, length);
    close(fd);
    return rc;
}

// Regions handed out by bionic_mmap, so munmap only frees real allocation starts.
#define MMAP_TRACK_MAX 4096
static struct { void *base; size_t len; SceUID mb_uid; } g_mmap_regions[MMAP_TRACK_MAX];
static SceKernelLwMutexWork g_mmap_lock;
static int g_mmap_lock_inited;

static void mmap_lock(void) {
    int expected = 0;
    if (__atomic_compare_exchange_n(&g_mmap_lock_inited, &expected, 1, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
        sceKernelCreateLwMutex(&g_mmap_lock, "bionic_mmap", 0, 0, NULL);
        __atomic_store_n(&g_mmap_lock_inited, 2, __ATOMIC_RELEASE);
    } else {
        while (__atomic_load_n(&g_mmap_lock_inited, __ATOMIC_ACQUIRE) != 2) sceKernelDelayThread(100);
    }
    sceKernelLockLwMutex(&g_mmap_lock, 1, NULL);
}
static void mmap_unlock(void) { sceKernelUnlockLwMutex(&g_mmap_lock, 1); }

void bionic_io_resource_counts(unsigned *fds, unsigned *maps) {
    unsigned nf = 0, nm = 0;
    ensure_fd_mtx();
    sceKernelLockLwMutex(&g_fd_mtx, 1, NULL);
    for (int i = 0; i < MAX_TRACKED_FDS; ++i) nf += !!g_fd_table[i].in_use;
    sceKernelUnlockLwMutex(&g_fd_mtx, 1);
    mmap_lock();
    for (int i = 0; i < MMAP_TRACK_MAX; ++i) nm += g_mmap_regions[i].base != NULL;
    mmap_unlock();
    *fds = nf; *maps = nm;
}

static int mmap_find_containing(void *addr, size_t length) {
    uintptr_t a = (uintptr_t)addr;
    for (int i = 0; i < MMAP_TRACK_MAX; i++) {
        uintptr_t b = (uintptr_t)g_mmap_regions[i].base;
        if (b && a >= b && a + length <= b + g_mmap_regions[i].len) return i;
    }
    return -1;
}

#define BIONIC_MAP_FIXED 0x10

void *bionic_mmap(void *addr, size_t length, int prot, int flags, int fd, off_t offset) {
    (void)prot;
    if (length == 0) return MAP_FAILED_PTR;

    // MAP_FIXED over memory we already handed out (Boehm GC GC_unmap/GC_remap use
    // mmap(PROT_NONE|..., MAP_FIXED) on sub-ranges of its heap). Android keeps the
    // address; returning a different one makes the GC abort(). Keep the backing,
    // honour "fresh anonymous pages" by zeroing.
    if ((flags & BIONIC_MAP_FIXED) && addr && fd < 0) {
        mmap_lock();
        int idx = mmap_find_containing(addr, length);
        mmap_unlock();
        if (idx >= 0) {
            sceClibMemset(addr, 0, length);
            return addr;
        }
        LOGE("mmap(MAP_FIXED %p, %u B) outside known regions", addr, (unsigned)length);
        errno = ENOMEM;
        return MAP_FAILED_PTR;
    }

    SceUID mb_uid = -1;
    void *mem = NULL;
    // Prefer paged MemBlock directly for large mappings (>=512 KB, e.g. global-metadata.dat
    // and BoehmGC heap chunks) so they never fragment the newlib sbrk arena.
    if (length >= 512u * 1024u) {
        SceSize aligned_sz = (SceSize)((length + 4095u) & ~4095u);
        SceUID uid = sceKernelAllocMemBlock("bionic_mmap", SCE_KERNEL_MEMBLOCK_TYPE_USER_RW, aligned_sz, NULL);
        if (uid >= 0) {
            if (sceKernelGetMemBlockBase(uid, &mem) >= 0 && mem) {
                mb_uid = uid;
            } else {
                sceKernelFreeMemBlock(uid);
                mem = NULL;
            }
        }
    }
    if (!mem) {
        mem = memalign(4096, length);
    }
    if (!mem && length < 512u * 1024u) {
        SceSize aligned_sz = (SceSize)((length + 4095u) & ~4095u);
        SceUID uid = sceKernelAllocMemBlock("bionic_mmap", SCE_KERNEL_MEMBLOCK_TYPE_USER_RW, aligned_sz, NULL);
        if (uid >= 0) {
            if (sceKernelGetMemBlockBase(uid, &mem) >= 0 && mem) {
                mb_uid = uid;
                LOGI("[MEM] mmap(%u B) heap full -> MemBlock fallback uid=0x%x @ %p",
                     (unsigned)length, (unsigned)uid, mem);
            } else {
                sceKernelFreeMemBlock(uid);
                mem = NULL;
            }
        }
    }
    if (!mem) {
        LOGE("mmap(%u B, fd=%d, off=%ld) OOM", (unsigned)length, fd, (long)offset);
        errno = ENOMEM;
        return MAP_FAILED_PTR;
    }
    if (fd >= 0) {
        int64_t cur = bionic_lseek64(fd, 0, SEEK_CUR);
        if (bionic_lseek64(fd, (int64_t)(uint32_t)offset, SEEK_SET) >= 0) {
            size_t total = 0;
            while (total < length) {
                ssize_t r = bionic_read(fd, (uint8_t *)mem + total, length - total);
                if (r <= 0) break;
                total += (size_t)r;
            }
            if (total < length) sceClibMemset((uint8_t *)mem + total, 0, length - total);
            if (length >= 1024 * 1024) {
                LOGI("mmap(fd=%d, len=%u B, off=%ld) -> %p (read %u B)",
                     fd, (unsigned)length, (long)offset, mem, (unsigned)total);
            }
        } else {
            sceClibMemset(mem, 0, length);
        }
        if (cur >= 0) bionic_lseek64(fd, cur, SEEK_SET);
    } else if (mb_uid < 0) {
        // SceKernelAllocMemBlock pages are zeroed by kernel; only zero heap memalign blocks.
        sceClibMemset(mem, 0, length);
    }
    mmap_lock();
    int tracked = 0;
    for (int i = 0; i < MMAP_TRACK_MAX; i++) {
        if (!g_mmap_regions[i].base) {
            g_mmap_regions[i].base = mem;
            g_mmap_regions[i].len = length;
            g_mmap_regions[i].mb_uid = mb_uid;
            tracked = 1;
            break;
        }
    }
    mmap_unlock();
    if (!tracked) {
        if (mb_uid >= 0) sceKernelFreeMemBlock(mb_uid);
        else free(mem);
        errno = ENOMEM;
        LOGE("[MMAP] tracking table full (%u entries)", (unsigned)MMAP_TRACK_MAX);
        return MAP_FAILED_PTR;
    }
    return mem;
}

int bionic_munmap(void *addr, size_t length) {
    if (!addr || addr == MAP_FAILED_PTR) return 0;
    mmap_lock();
    int whole = -1;
    for (int i = 0; i < MMAP_TRACK_MAX; i++) {
        if (g_mmap_regions[i].base == addr) { whole = i; break; }
    }
    if (whole >= 0 && length >= g_mmap_regions[whole].len) {
        SceUID uid = g_mmap_regions[whole].mb_uid;
        g_mmap_regions[whole].base = NULL;
        g_mmap_regions[whole].len = 0;
        g_mmap_regions[whole].mb_uid = -1;
        mmap_unlock();
        if (uid >= 0) sceKernelFreeMemBlock(uid);
        else free(addr);
        return 0;
    }
    mmap_unlock();
    // Partial unmap (or unknown pointer): never free() an interior pointer.
    return 0;
}

int bionic_mprotect(void *addr, size_t length, int prot) {
    (void)addr; (void)length; (void)prot;
    return 0;
}

int bionic_msync(void *addr, size_t length, int flags) {
    (void)addr; (void)length; (void)flags;
    return 0;
}

typedef struct { void *iov_base; size_t iov_len; } bionic_iovec;

ssize_t bionic_writev(int fd, const void *iov_ptr, int iovcnt) {
    const bionic_iovec *iov = (const bionic_iovec *)iov_ptr;
    ssize_t total = 0;
    for (int i = 0; i < iovcnt; i++) {
        if (iov[i].iov_len == 0) continue;
        ssize_t w = write(fd, iov[i].iov_base, iov[i].iov_len);
        if (w < 0) return total > 0 ? total : -1;
        total += w;
    }
    return total;
}

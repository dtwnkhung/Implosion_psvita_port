#include "reimpl/bionic_io.h"
#include "reimpl/logger.h"

#include <errno.h>
#include <fcntl.h>
#include <malloc.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <psp2/io/stat.h>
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

FILE *bionic_fopen(const char *path, const char *mode) {
    char mapped[512];
    int is_write = mode && (strchr(mode, 'w') || strchr(mode, 'a') || strchr(mode, '+'));
    if (is_metadata_path(path) && !is_write) {
        snprintf(mapped, sizeof(mapped), DATA_PATH "global-metadata.dat");
        LOGI("fopen(%s) -> decrypted %s", path, mapped);
    } else {
        bionic_io_remap_path(path, mapped, sizeof(mapped));
    }
    FILE *f = fopen(mapped, mode);
    if (!f) LOGW("fopen(%s -> %s, %s) failed", path ? path : "(null)", mapped, mode ? mode : "");
    return f;
}

#define MAX_TRACKED_FDS 512

typedef struct {
    int in_use;
    int flags;
    char path[512];
} TrackedFd;

static TrackedFd g_fd_table[MAX_TRACKED_FDS];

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
    int nflags = oflags_bionic_to_newlib(flags);
    int fd = open(mapped, nflags, mode);
    if (fd >= 0 && fd < MAX_TRACKED_FDS) {
        g_fd_table[fd].in_use = 1;
        g_fd_table[fd].flags = nflags & ~(O_CREAT | O_TRUNC | O_EXCL);
        snprintf(g_fd_table[fd].path, sizeof(g_fd_table[fd].path), "%s", mapped);
        if (strstr(mapped, ".obb") != NULL) {
            LOGI("[OBB-IO] open(%s -> %s, 0x%x) -> fd=%d", path ? path : "", mapped, flags, fd);
        }
    }
    if (fd < 0 && path && strstr(path, "/proc/") == NULL && strstr(path, "/sys/") == NULL) {
        LOGW("open(%s -> %s, 0x%x) failed (errno=%d)", path, mapped, flags, errno);
    }
    return fd;
}

static int is_obb_fd(int fd) {
    return (fd >= 0 && fd < MAX_TRACKED_FDS && g_fd_table[fd].in_use && strstr(g_fd_table[fd].path, ".obb") != NULL);
}

int bionic_close(int fd) {
    if (is_obb_fd(fd)) {
        LOGI("[OBB-IO] close(fd=%d)", fd);
    }
    if (fd >= 0 && fd < MAX_TRACKED_FDS) {
        g_fd_table[fd].in_use = 0;
    }
    return close(fd);
}

int bionic_dup(int fd) {
    if (fd < 0 || fd >= MAX_TRACKED_FDS || !g_fd_table[fd].in_use) {
        errno = EBADF;
        return -1;
    }
    int nfd = open(g_fd_table[fd].path, g_fd_table[fd].flags, 0666);
    if (nfd < 0) return -1;
    off_t pos = lseek(fd, 0, SEEK_CUR);
    if (pos >= 0) lseek(nfd, pos, SEEK_SET);
    if (nfd < MAX_TRACKED_FDS) {
        g_fd_table[nfd] = g_fd_table[fd];
    }
    return nfd;
}

int bionic_dup2(int oldfd, int newfd) {
    (void)newfd;
    return bionic_dup(oldfd);
}
ssize_t bionic_read(int fd, void *buf, size_t count) { return read(fd, buf, count); }
ssize_t bionic_write(int fd, const void *buf, size_t count) { return write(fd, buf, count); }
off_t bionic_lseek(int fd, off_t offset, int whence) { return lseek(fd, offset, whence); }
int64_t bionic_lseek64(int fd, int64_t offset, int whence) { return (int64_t)lseek(fd, (off_t)offset, whence); }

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
    struct stat st;
    int rc = stat(mapped, &st);
    if (rc == 0) stat_newlib_to_bionic(&st, buf);
    return rc;
}

int bionic_lstat(const char *path, stat_bionic *buf) {
    return bionic_stat(path, buf);
}

int bionic_fstat(int fd, stat_bionic *buf) {
    if (!buf) { errno = EINVAL; return -1; }
    struct stat st;
    int rc = fstat(fd, &st);
    if (rc == 0) stat_newlib_to_bionic(&st, buf);
    if (is_obb_fd(fd)) {
        LOGI("[OBB-IO] fstat(fd=%d) -> rc=%d st_size=%lld", fd, rc, rc == 0 ? (long long)buf->st_size : -1LL);
    }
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

void *bionic_mmap(void *addr, size_t length, int prot, int flags, int fd, off_t offset) {
    (void)addr; (void)prot; (void)flags;
    if (length == 0) return MAP_FAILED_PTR;
    void *mem = memalign(4096, length);
    if (!mem) {
        LOGE("mmap(%u B, fd=%d, off=%ld) OOM", (unsigned)length, fd, (long)offset);
        errno = ENOMEM;
        return MAP_FAILED_PTR;
    }
    if (fd >= 0) {
        off_t cur = lseek(fd, 0, SEEK_CUR);
        if (lseek(fd, offset, SEEK_SET) != (off_t)-1) {
            size_t total = 0;
            while (total < length) {
                ssize_t r = read(fd, (uint8_t *)mem + total, length - total);
                if (r <= 0) break;
                total += (size_t)r;
            }
            if (total < length) memset((uint8_t *)mem + total, 0, length - total);
            if (length >= 1024 * 1024) {
                LOGI("mmap(fd=%d, len=%u B, off=%ld) -> %p (read %u B)",
                     fd, (unsigned)length, (long)offset, mem, (unsigned)total);
            }
        } else {
            memset(mem, 0, length);
        }
        if (cur != (off_t)-1) lseek(fd, cur, SEEK_SET);
    } else {
        memset(mem, 0, length);
    }
    return mem;
}

int bionic_munmap(void *addr, size_t length) {
    (void)length;
    if (addr && addr != MAP_FAILED_PTR) free(addr);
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

#ifndef IMPLOSION_BIONIC_IO_H
#define IMPLOSION_BIONIC_IO_H

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <dirent.h>
#include <sys/types.h>

#ifdef __cplusplus
extern "C" {
#endif

// Android ARM32 Bionic struct stat (natural 8-byte EABI alignment, sizeof == 104)
typedef struct {
    uint64_t st_dev;
    uint8_t  __pad0[4];
    uint32_t __st_ino;
    uint32_t st_mode;
    uint32_t st_nlink;
    uint32_t st_uid;
    uint32_t st_gid;
    uint64_t st_rdev;
    uint8_t  __pad3[4];
    int64_t  st_size;
    uint32_t st_blksize;
    uint64_t st_blocks;
    struct { uint32_t tv_sec; uint32_t tv_nsec; } st_atim;
    struct { uint32_t tv_sec; uint32_t tv_nsec; } st_mtim;
    struct { uint32_t tv_sec; uint32_t tv_nsec; } st_ctim;
    uint64_t st_ino;
} stat_bionic;

_Static_assert(sizeof(stat_bionic) == 104, "stat_bionic must be 104 bytes (ARM32 Bionic ABI)");
_Static_assert(offsetof(stat_bionic, st_size) == 48, "stat_bionic.st_size must be at offset 48");
_Static_assert(offsetof(stat_bionic, st_ino) == 96, "stat_bionic.st_ino must be at offset 96");

typedef struct __attribute__((packed)) {
    uint64_t d_ino;
    int64_t  d_off;
    uint16_t d_reclen;
    uint8_t  d_type;
    char     d_name[256];
} dirent_bionic;

typedef struct {
    uint32_t f_type;
    uint32_t f_bsize;
    uint64_t f_blocks;
    uint64_t f_bfree;
    uint64_t f_bavail;
    uint64_t f_files;
    uint64_t f_ffree;
    uint32_t f_fsid[2];
    uint32_t f_namelen;
    uint32_t f_frsize;
    uint32_t f_flags;
    uint32_t f_spare[4];
} statfs_bionic;

typedef struct {
    uint64_t bytes;
    uint64_t reads;
    uint64_t read_us;
    uint64_t seeks;
    uint64_t opens;
    uint64_t cache_hits;
    uint64_t cache_misses;
    uint64_t last_read_us;
} BionicObbIoStats;

typedef void (*bionic_obb_activity_cb_t)(uint64_t now_us);

void bionic_io_remap_path(const char *in, char *out, size_t out_sz);
uint64_t bionic_io_get_obb_read_bytes(void);
void bionic_io_get_obb_stats(BionicObbIoStats *out);
void bionic_io_resource_counts(unsigned *fds, unsigned *maps);
void bionic_io_set_obb_activity_cb(bionic_obb_activity_cb_t cb);
int  bionic_io_get_recent_broken_asset(char *out, size_t out_sz, uint64_t *out_us);

int bionic_io_is_obb_file(FILE *f);

FILE *bionic_fopen(const char *path, const char *mode);
FILE *bionic_fdopen(int fd, const char *mode);
int bionic_fclose(FILE *f);
size_t bionic_fread(void *ptr, size_t size, size_t nmemb, FILE *f);
int bionic_fseek(FILE *f, long offset, int whence);
long bionic_ftell(FILE *f);
int bionic_feof(FILE *f);
int bionic_ferror(FILE *f);
void bionic_clearerr(FILE *f);
char *bionic_fgets(char *s, int size, FILE *f);
int bionic_fgetc(FILE *f);
int bionic_setvbuf(FILE *f, char *buf, int mode, size_t size);
int bionic_open(const char *path, int flags, ...);
int bionic_close(int fd);
int bionic_dup(int fd);
int bionic_dup2(int oldfd, int newfd);
ssize_t bionic_read(int fd, void *buf, size_t count);
ssize_t bionic_write(int fd, const void *buf, size_t count);
off_t bionic_lseek(int fd, off_t offset, int whence);
int64_t bionic_lseek64(int fd, int64_t offset, int whence);
int bionic_stat(const char *path, stat_bionic *buf);
int bionic_lstat(const char *path, stat_bionic *buf);
int bionic_fstat(int fd, stat_bionic *buf);
int bionic_statfs(const char *path, statfs_bionic *buf);
int bionic_access(const char *path, int mode);
int bionic_mkdir(const char *path, mode_t mode);
int bionic_unlink(const char *path);
int bionic_rmdir(const char *path);
int bionic_rename(const char *oldpath, const char *newpath);
DIR *bionic_opendir(const char *path);
dirent_bionic *bionic_readdir(DIR *dir);
int bionic_closedir(DIR *dir);
char *bionic_realpath(const char *path, char *resolved);
ssize_t bionic_readlink(const char *path, char *buf, size_t bufsiz);
char *bionic_getcwd(char *buf, size_t size);
int bionic_chdir(const char *path);
int bionic_fcntl(int fd, int cmd, ...);
int bionic_ioctl(int fd, unsigned long req, ...);
int bionic_flock(int fd, int op);
int bionic_fsync(int fd);
int bionic_ftruncate(int fd, off_t length);
int bionic_truncate(const char *path, off_t length);
void *bionic_mmap(void *addr, size_t length, int prot, int flags, int fd, off_t offset);
int bionic_munmap(void *addr, size_t length);
int bionic_mprotect(void *addr, size_t length, int prot);
int bionic_msync(void *addr, size_t length, int flags);
ssize_t bionic_writev(int fd, const void *iov, int iovcnt);

#ifdef __cplusplus
}
#endif

#endif // IMPLOSION_BIONIC_IO_H

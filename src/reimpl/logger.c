#include "reimpl/logger.h"
#include "reimpl/test_harness.h"

#include <stdio.h>
#include <string.h>
#include <psp2/io/fcntl.h>
#include <psp2/io/stat.h>
#include <psp2/kernel/clib.h>
#include <psp2/kernel/threadmgr.h>

static SceUID g_log_fd = -1;
static SceKernelLwMutexWork g_log_mtx;
static int g_log_mtx_init = 0;

void impl_log_init(const char *path) {
    if (!g_log_mtx_init) {
        sceKernelCreateLwMutex(&g_log_mtx, "impl_log", 0, 0, NULL);
        g_log_mtx_init = 1;
    }
    sceIoMkdir("ux0:data", 0777);
    sceIoMkdir("ux0:data/implosion", 0777);
    if (g_log_fd >= 0) {
        sceIoClose(g_log_fd);
    }
    g_log_fd = sceIoOpen(path, SCE_O_WRONLY | SCE_O_CREAT | SCE_O_TRUNC, 0777);
}

void impl_log_close(void) {
    if (g_log_fd >= 0) {
        sceIoClose(g_log_fd);
        g_log_fd = -1;
    }
}

void impl_log_vprintf(const char *tag, const char *fmt, va_list ap) {
    char msg[1536];
    char line[1664];
    vsnprintf(msg, sizeof(msg), fmt, ap);
    size_t mlen = strlen(msg);
    while (mlen > 0 && (msg[mlen - 1] == '\n' || msg[mlen - 1] == '\r')) {
        msg[--mlen] = '\0';
    }
    int n = snprintf(line, sizeof(line), "[IMPL][%s] %s\n", tag ? tag : "LOG", msg);
    if (n <= 0) return;

    if (g_log_mtx_init) sceKernelLockLwMutex(&g_log_mtx, 1, NULL);
    sceClibPrintf("%s", line);
    if (g_log_fd >= 0) {
        sceIoWrite(g_log_fd, line, (SceSize)n);
    }
    if (g_log_mtx_init) sceKernelUnlockLwMutex(&g_log_mtx, 1);
    test_harness_on_log(msg);
}

void impl_log_printf(const char *tag, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    impl_log_vprintf(tag, fmt, ap);
    va_end(ap);
}

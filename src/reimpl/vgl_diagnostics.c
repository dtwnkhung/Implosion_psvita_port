#include "reimpl/logger.h"
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <psp2/kernel/clib.h>

static volatile unsigned g_forced_gc, g_alloc_fail;
static volatile unsigned g_forced_gc_total, g_alloc_fail_total;
static int g_enabled = 1;
static __thread int g_in_wrapper;
void vgl_diagnostics_enable(int enabled) { g_enabled = enabled; }
void vgl_diagnostics_window(unsigned *gc, unsigned *fail) {
    *gc = __atomic_exchange_n(&g_forced_gc, 0, __ATOMIC_RELAXED);
    *fail = __atomic_exchange_n(&g_alloc_fail, 0, __ATOMIC_RELAXED);
}
void vgl_diagnostics_totals(unsigned *gc, unsigned *fail) {
    *gc = __atomic_load_n(&g_forced_gc_total, __ATOMIC_RELAXED);
    *fail = __atomic_load_n(&g_alloc_fail_total, __ATOMIC_RELAXED);
}

int __real_sceClibPrintf(const char *fmt, ...);

int __wrap_sceClibPrintf(const char *fmt, ...) {
    va_list ap, copy;
    va_start(ap, fmt);
    va_copy(copy, ap);
    // Forward through the real sceClibPrintf: Vita3K's sceClibVprintf prints garbage,
    // which blanks the emulator log the test harness reads. Logger lines use "%s".
    int result;
    if (fmt && strcmp(fmt, "%s") == 0) {
        result = __real_sceClibPrintf("%s", va_arg(ap, const char *));
    } else {
        char out[1024];
        vsnprintf(out, sizeof(out), fmt ? fmt : "", ap);
        result = __real_sceClibPrintf("%s", out);
    }
    va_end(ap);
    // The allocator messages have distinct literal formats in gpu_utils.c.
    if (g_enabled && fmt && strstr(fmt, "gpu_alloc_mapped_aligned_") &&
        (strstr(fmt, "failed with a requested size") || strstr(fmt, "garbage collection cycles")) && !g_in_wrapper) {
        int forcing = strstr(fmt, "attempting to forcefully free") != NULL;
        if (forcing) { __atomic_add_fetch(&g_forced_gc, 1, __ATOMIC_RELAXED); __atomic_add_fetch(&g_forced_gc_total, 1, __ATOMIC_RELAXED); }
        else if (strstr(fmt, "failed with a requested size")) { __atomic_add_fetch(&g_alloc_fail, 1, __ATOMIC_RELAXED); __atomic_add_fetch(&g_alloc_fail_total, 1, __ATOMIC_RELAXED); }
        static volatile unsigned messages;
        unsigned n = __atomic_add_fetch(&messages, 1, __ATOMIC_RELAXED);
        if (n <= 5 || n % 100 == 0) {
            char line[384];
            vsnprintf(line, sizeof(line), fmt, copy);
            g_in_wrapper = 1;
            LOGI("[VGL] event=%u %s", n, line);
            impl_log_flush();
            g_in_wrapper = 0;
        }
    }
    va_end(copy);
    return result;
}

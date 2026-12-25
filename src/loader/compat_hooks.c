#include "loader/compat_hooks.h"
#include "loader/unlock_hooks.h"
#include "reimpl/logger.h"

#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include <psp2/kernel/threadmgr.h>

// Target: libil2cpp.so (Android v1.5.6 unpacked, SHA-256 a0dde0adc78d914e2397f0091a354b8694080d40c6b2b4a516ab88e05b474d2a)
enum {
    RVA_SCREEN_GET_WIDTH             = 0x00ecba10u,
    RVA_SCREEN_GET_HEIGHT            = 0x00ecba94u,
    RVA_SCREEN_GET_SAFEAREA_INJECTED = 0x00ecbdb4u,
    RVA_SUBTITLE_BEAN_GET_ARRAY      = 0x006af398u,
};

typedef int  (*fn_screen_geti_t)(void *method);
typedef void (*fn_safearea_injected_t)(float rect[4], void *method);

static uintptr_t g_il2cpp_base = 0;
static fn_safearea_injected_t g_orig_get_safearea_injected = NULL;

static int g_logged_safearea_fix = 0;
static int g_logged_subtitle_fix = 0;

// Hook A: Screen.get_safeArea_Injected(out Rect ret, MethodInfo *method)
// Calls original first; only overwrites when any component is non-finite or width/height <= 0.
static void hook_screen_get_safearea_injected(float rect[4], void *method) {
    if (g_orig_get_safearea_injected) {
        g_orig_get_safearea_injected(rect, method);
    }
    if (!rect) return;

    float orig_x = rect[0];
    float orig_y = rect[1];
    float orig_w = rect[2];
    float orig_h = rect[3];

    if (!isfinite(orig_x) || !isfinite(orig_y) || !isfinite(orig_w) || !isfinite(orig_h) ||
        orig_w <= 0.0f || orig_h <= 0.0f) {
        int sw = ((fn_screen_geti_t)(g_il2cpp_base + RVA_SCREEN_GET_WIDTH))(NULL);
        int sh = ((fn_screen_geti_t)(g_il2cpp_base + RVA_SCREEN_GET_HEIGHT))(NULL);
        rect[0] = 0.0f;
        rect[1] = 0.0f;
        rect[2] = (float)sw;
        rect[3] = (float)sh;

        if (!g_logged_safearea_fix) {
            g_logged_safearea_fix = 1;
            LOGI("[COMPAT] Screen.get_safeArea_Injected sanitized: (%.2f, %.2f, %.2f, %.2f) -> (%.2f, %.2f, %.2f, %.2f)",
                 orig_x, orig_y, orig_w, orig_h,
                 rect[0], rect[1], rect[2], rect[3]);
        }
    }
}

// Hook B: SubtitleBean.get_Array(SubtitleBean *self, MethodInfo *method)
// Full replacement of the 2-instruction getter (`ldr r0, [r0, #0xc]; bx lr`).
// Fixes only the known upstream typo in subtitles/japanese/l01s01.* entry 54 (of 63):
// start 525.22f (0x44034e14) -> 252.22f (0x437c3852) when end is 256.84f +/- 0.01f.
static void *hook_subtitle_bean_get_array(void *self, void *method) {
    (void)method;
    if (!self) return NULL;

    void *arr = *(void **)((uint8_t *)self + 0x0cu);
    if (arr) {
        int32_t len = *(const int32_t *)((const uint8_t *)arr + 0x0cu);
        if (len == 63) {
            uint8_t *elem = *(uint8_t **)((uint8_t *)arr + 0x10u + 54u * 4u);
            if (elem) {
                uint32_t start_bits = 0;
                float end_val = 0.0f;
                memcpy(&start_bits, elem + 0x08u, sizeof(start_bits));
                memcpy(&end_val, elem + 0x0cu, sizeof(end_val));
                if (start_bits == 0x44034e14u && isfinite(end_val) && fabsf(end_val - 256.84f) <= 0.01f) {
                    uint32_t fixed_bits = 0x437c3852u;
                    memcpy(elem + 0x08u, &fixed_bits, sizeof(fixed_bits));
                    if (!g_logged_subtitle_fix) {
                        g_logged_subtitle_fix = 1;
                        LOGI("[COMPAT] SubtitleBean.get_Array patched l01s01[54] start: 525.22 -> 252.22 (end=%.2f)",
                             end_val);
                    }
                }
            }
        }
    }
    return arr;
}

void il2cpp_compat_hooks_install(so_module *mod) {
    if (!mod || !mod->load_addr) return;
    g_il2cpp_base = mod->load_addr;

    int installed = 0;
    installed += il2cpp_install_arm_hook_tagged(mod, "COMPAT",
                                                "Screen.get_safeArea_Injected",
                                                RVA_SCREEN_GET_SAFEAREA_INJECTED,
                                                0xe92d4830u, 0xe28db008u,
                                                (uintptr_t)hook_screen_get_safearea_injected,
                                                (uintptr_t *)&g_orig_get_safearea_injected);
    installed += il2cpp_install_arm_hook_tagged(mod, "COMPAT",
                                                "SubtitleBean.get_Array",
                                                RVA_SUBTITLE_BEAN_GET_ARRAY,
                                                0xe590000cu, 0xe12fff1eu,
                                                (uintptr_t)hook_subtitle_bean_get_array,
                                                NULL);

    LOGI("[COMPAT] Installed %d/2 compatibility hooks (base=0x%08x)",
         installed, (unsigned)mod->load_addr);
}

// Target: libunity.so (2018.4.14f1, SHA-256 7fc3e4ae6b0e7f0a9568b4dbf8aa512dd1d18a84f688fca6dd5bd9506bac889d)
enum {
    RVA_UNITY_CPU_RELAX = 0x007e8b74u, // `yield; bx lr`
    SPIN_CALLS_PER_SLEEP = 64u,        // power of two
    SPIN_SLEEP_US = 50u,
};

static unsigned g_spin_calls = 0;

// Unity's job-group wait loop (0x7eb71c) and spinlock slow paths call this helper between polls. The
// ARM `yield` hint never enters the kernel, and the Vita does not time-slice threads of equal priority,
// so a waiting job worker could hold core 1 forever. If the GL thread, pinned to core 1, had just been
// handed the malloc lock, it never ran again and every other thread blocked on malloc: loading hung.
static void hook_unity_cpu_relax(void) {
    unsigned n = __atomic_add_fetch(&g_spin_calls, 1u, __ATOMIC_RELAXED);
    if ((n & (SPIN_CALLS_PER_SLEEP - 1u)) == 0u) sceKernelDelayThread(SPIN_SLEEP_US);
}

void unity_compat_hooks_install(so_module *mod) {
    if (!mod || !mod->load_addr) return;
    int installed = il2cpp_install_arm_hook_tagged(mod, "COMPAT", "libunity cpu_relax",
                                                   RVA_UNITY_CPU_RELAX, 0xe320f001u, 0xe12fff1eu,
                                                   (uintptr_t)hook_unity_cpu_relax, NULL);
    LOGI("[COMPAT] Installed %d/1 libunity compatibility hooks (base=0x%08x)",
         installed, (unsigned)mod->load_addr);
}

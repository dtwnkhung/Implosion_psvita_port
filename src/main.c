#include "loader/so_util.h"
#include "loader/unlock_hooks.h"
#include "loader/compat_hooks.h"
#include "reimpl/dynlib.h"
#include "reimpl/egl_shim.h"
#include "reimpl/input_vita.h"
#include "reimpl/logger.h"
#include "reimpl/crash_handler.h"
#include "reimpl/test_harness.h"
#include "jni/unity_jni.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <psp2/ctrl.h>
#include <psp2/kernel/clib.h>
#include <psp2/kernel/processmgr.h>
#include <psp2/kernel/sysmem.h>
#include <psp2/kernel/threadmgr.h>
#include <psp2/power.h>
#include <psp2/sysmodule.h>

void *__wrap_memcpy(void *dest, const void *src, size_t n) {
    return sceClibMemcpy(dest, src, n);
}
void *__wrap_memmove(void *dest, const void *src, size_t n) {
    return sceClibMemmove(dest, src, n);
}
void *__wrap_memset(void *s, int c, size_t n) {
    return sceClibMemset(s, c, n);
}

// Tuned after hw_run_13 (224 MB -> 144 MB): large guest allocs (>=512 KB) and large
// bionic_mmap regions now use paged SCE_KERNEL_MEMBLOCK_TYPE_USER_RW MemBlocks directly
// (zero physical fragmentation, immediate return to sys_lpddr on free). Reducing the
// static sbrk cap from 224 MB to 144 MB gives +80 MB of sys_lpddr (~97 MB in gameplay)
// for paged large buffers (~60-75 MB peak) and OS/AvPlayer headroom, while leaving
// ~32-52 MB headroom inside newlib for <512 KB allocations (~92-112 MB Ch4 peak).
int _newlib_heap_size_user = 144 * 1024 * 1024;
unsigned int sceUserMainThreadStackSize = 4 * 1024 * 1024;

static so_module g_mod_main;
static so_module g_mod_unity;
static so_module g_mod_il2cpp;

static void log_free_mem(const char *stage) {
    SceKernelFreeMemorySizeInfo info;
    memset(&info, 0, sizeof(info));
    info.size = sizeof(info);
    if (sceKernelGetFreeMemorySize(&info) >= 0) {
        LOGI("[MEM] %-24s lpddr=%u MB, cdram=%u MB, phycont=%u MB",
             stage,
             (unsigned)(info.size_user / (1024 * 1024)),
             (unsigned)(info.size_cdram / (1024 * 1024)),
             (unsigned)(info.size_phycont / (1024 * 1024)));
    }
}

static int load_and_init_so(so_module *mod, const char *path) {
    int rc = so_file_load(mod, path, 0);
    if (rc < 0) {
        LOGE("Failed to load %s (rc=%d)", path, rc);
        return rc;
    }
    so_relocate(mod);
    dynlib_resolve_module(mod, 0);
    so_flush_caches(mod);
    return 0;
}

int main(int argc, char *argv[]) {
    (void)argc; (void)argv;

    scePowerSetArmClockFrequency(444);
    scePowerSetBusClockFrequency(222);
    scePowerSetGpuClockFrequency(222);
    scePowerSetGpuXbarClockFrequency(166);
    sceCtrlSetSamplingMode(SCE_CTRL_MODE_ANALOG_WIDE);

    impl_log_init(DATA_PATH "boot.log");
    LOGI("=== Implosion: Never Lose Hope (PS Vita so_loader) M1 Boot ===");
    crash_handler_install();
    log_free_mem("startup");

    // Pre-init vitaGL before loading huge .so segments so CDRAM/GXM pools are cleanly claimed
    egl_shim_ensure_vgl_init();
    log_free_mem("after_vitaGL");
    egl_shim_boot_progress(0.10f, "LOADING ENGINE LIBRARIES", "LIBMAIN.SO");

    if (load_and_init_so(&g_mod_main, DATA_PATH "libmain.so") < 0) goto fail;
    egl_shim_boot_progress(0.22f, "LOADING ENGINE LIBRARIES", "LIBUNITY.SO");
    if (load_and_init_so(&g_mod_unity, DATA_PATH "libunity.so") < 0) goto fail;
    egl_shim_boot_progress(0.42f, "LOADING GAME CODE", "LIBIL2CPP.SO (27 MB)");
    if (load_and_init_so(&g_mod_il2cpp, DATA_PATH "libil2cpp.so") < 0) goto fail;
    log_free_mem("after_so_load");

    egl_shim_boot_progress(0.58f, "INITIALIZING RUNTIME", "CONSTRUCTORS & JNI");
    so_initialize(&g_mod_main);
    so_initialize(&g_mod_unity);
    so_initialize(&g_mod_il2cpp);
    LOGI("All .so .init_array constructors completed.");
    il2cpp_unlock_hooks_install(&g_mod_il2cpp,
                                egl_shim_unlock_full_version(),
                                egl_shim_unlock_all_progress(),
                                egl_shim_unlock_all_skills_stats(),
                                egl_shim_no_skill_cooldown(),
                                egl_shim_no_skill_energy(),
                                egl_shim_one_hit_kill());
    il2cpp_compat_hooks_install(&g_mod_il2cpp);
    unity_compat_hooks_install(&g_mod_unity);

    unity_jni_init();

    // Call libunity.so JNI_OnLoad(&jvm, NULL)
    typedef jint (*jni_onload_fn)(JavaVM *, void *);
    jni_onload_fn unity_onload = (jni_onload_fn)so_symbol(&g_mod_unity, "JNI_OnLoad");
    if (!unity_onload) {
        LOGE("JNI_OnLoad not found in libunity.so!");
        goto fail;
    }
    LOGI("Calling libunity.so JNI_OnLoad @ %p...", unity_onload);
    jint jni_ver = unity_onload(&jvm, NULL);
    LOGI("libunity.so JNI_OnLoad returned 0x%08x", (unsigned)jni_ver);

    // Retrieve UnityPlayer native lifecycle entry points registered by JNI_OnLoad
    typedef void (*initJni_fn)(JNIEnv *, jobject, jobject);
    typedef void (*resume_fn)(JNIEnv *, jobject);
    typedef void (*focus_fn)(JNIEnv *, jobject, jboolean);
    typedef void (*recreateGfx_fn)(JNIEnv *, jobject, jint, jobject);
    typedef void (*surfaceChanged_fn)(JNIEnv *, jobject);
    typedef jboolean (*render_fn)(JNIEnv *, jobject);

    initJni_fn fn_initJni = (initJni_fn)unity_jni_get_native("initJni");
    resume_fn fn_resume = (resume_fn)unity_jni_get_native("nativeResume");
    focus_fn fn_focus = (focus_fn)unity_jni_get_native("nativeFocusChanged");
    recreateGfx_fn fn_recreateGfx = (recreateGfx_fn)unity_jni_get_native("nativeRecreateGfxState");
    surfaceChanged_fn fn_surfaceChanged = (surfaceChanged_fn)unity_jni_get_native("nativeSendSurfaceChangedEvent");
    render_fn fn_render = (render_fn)unity_jni_get_native("nativeRender");

    jobject player = unity_jni_get_unity_player();
    jobject ctx = unity_jni_get_context();
    jobject surf = unity_jni_get_surface();

    egl_shim_boot_progress(0.72f, "STARTING UNITY ENGINE", "LOADING ASSETS & SHADERS");
    if (fn_initJni) {
        LOGI("Calling UnityPlayer.initJni @ %p...", fn_initJni);
        fn_initJni(&jni, player, ctx);
        LOGI("UnityPlayer.initJni returned.");
    } else {
        LOGE("initJni was not registered!");
    }

    if (fn_recreateGfx) {
        LOGI("Calling nativeRecreateGfxState(0, surface) @ %p...", fn_recreateGfx);
        fn_recreateGfx(&jni, player, 0, surf);
        LOGI("nativeRecreateGfxState returned.");
    }
    if (fn_surfaceChanged) {
        LOGI("Calling nativeSendSurfaceChangedEvent @ %p...", fn_surfaceChanged);
        fn_surfaceChanged(&jni, player);
    }
    if (fn_resume) {
        LOGI("Calling nativeResume @ %p...", fn_resume);
        fn_resume(&jni, player);
    }
    if (fn_focus) {
        LOGI("Calling nativeFocusChanged(true) @ %p...", fn_focus);
        fn_focus(&jni, player, JNI_TRUE);
    }
    egl_shim_boot_progress(0.85f, "LOADING SCENE & SHADERS", "PREPARING MAIN MENU");

    log_free_mem("before_render_loop");
    LOGI("Main thread SceUID = 0x%x (libunity=0x%08x, libil2cpp=0x%08x)",
         (unsigned)sceKernelGetThreadId(), (unsigned)g_mod_unity.load_addr, (unsigned)g_mod_il2cpp.load_addr);

    input_vita_init();

    int frame = 0;
    while (fn_render) {
        SceCtrlData pad;
        sceCtrlPeekBufferPositive(0, &pad, 1);
        if ((pad.buttons & (SCE_CTRL_SELECT | SCE_CTRL_START)) == (SCE_CTRL_SELECT | SCE_CTRL_START)) {
            LOGI("Exit requested by user (SELECT+START).");
            break;
        }
        input_vita_poll_and_inject(player);
        jboolean cont = fn_render(&jni, player);
        test_harness_tick_main_thread(&g_mod_il2cpp);
        frame++;
#ifdef IMPL_TEST_HARNESS
        if (frame == 1 || (frame % 60) == 0) {
            LOGI("nativeRender frame=%d ret=%d", frame, (int)cont);
        }
#else
        if (frame == 1) {
            LOGI("nativeRender frame=1 ret=%d", (int)cont);
        }
#endif
        if (!cont) {
            LOGI("nativeRender returned false at frame %d, stopping.", frame);
            break;
        }
    }

fail:
    LOGI("=== Implosion loader exiting ===");
    impl_log_close();
    sceKernelExitProcess(0);
    return 0;
}

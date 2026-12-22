#include "reimpl/egl_shim.h"
#include "loader/unlock_hooks.h"
#include "reimpl/astc_decode.h"
#include "reimpl/bionic_io.h"
#include "reimpl/dynlib.h"
#include "reimpl/glsl3_to_100.h"
#include "reimpl/video_vita.h"
#include "reimpl/vita_overlay.h"
#include "reimpl/logger.h"
#include "reimpl/hang_diag.h"
#include "reimpl/test_harness.h"

#include <malloc.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <psp2/ctrl.h>
#include <psp2/io/fcntl.h>
#include <psp2/io/devctl.h>
#include <psp2/kernel/processmgr.h>
#include <psp2/kernel/cpu.h>
#include <psp2/kernel/sysmem.h>
#include <psp2/kernel/threadmgr.h>
#if defined(__ARM_NEON) || defined(__ARM_NEON__)
#include <arm_neon.h>
#endif

static int g_vgl_inited = 0;
static int g_unity_gl_started = 0;
static uint64_t g_boot_start_us = 0;
static EGLContext g_cur_ctx = (EGLContext)0x5151;
static EGLSurface g_cur_surf = (EGLSurface)0x5252;

// Optional user config loaded from ux0:data/implosion/config.ini
static volatile int g_show_perf_hud   = 0;
static int          g_cfg_fps_cap     = 0;   // 0 = unlocked/60 vsync, 30 = 30fps cap
static GLsizei      g_cfg_max_tex_dim    = 512; // 256..1024 (2D UI/HUD single-level textures)
static GLsizei      g_cfg_max_3d_tex_dim = 512; // 128..512 (3D mipmapped textures, matches M9 sharpness)
static int g_cfg_rebase_state_cache = 0;
static int g_cfg_obb_readahead = 0;
static int g_cfg_obb_verify = 0;
static int g_cfg_tex_cache_wide = 0;
static int g_cfg_thread_affinity = 1;
static int g_cfg_dxt_compress = 1;
static int g_cfg_gl_state_filter = 1;
static int g_cfg_shader_opt_unsafe = 1;
static int g_cfg_draw_timers = 0;
static int g_has_4th_core = 0;
static SceUID g_main_thread_id = -1;
static uint32_t g_gl_st_inited = 0;
static uint32_t g_gl_tex2d_inited_mask = 0;
static uint32_t g_gl_texcube_inited_mask = 0;
static uint32_t g_gl_state_skipped = 0;

static inline void gl_state_cache_invalidate(void) {
    g_gl_st_inited = 0;
    g_gl_tex2d_inited_mask = 0;
    g_gl_texcube_inited_mask = 0;
}
static int g_cfg_scene_trace = 1;
static int g_cfg_pool_telemetry = 1;
static int g_cfg_ring_safe_overflow = 1;
static int g_cfg_cache_trim_kb = 512;
static int g_cfg_vgl_ram_mb = 56;
static int g_cfg_vgl_param_mb = 8;
static int g_cfg_vgl_cdram_mb = 88;
static int g_cfg_scratch_trim = 1;
static int g_cfg_vgl_diagnostics = 1;
static int g_cfg_hang_log_s = 20, g_cfg_hang_dump_s = 60;
static int g_cfg_threads_telemetry = 1;
void vgl_diagnostics_enable(int enabled);
void vgl_diagnostics_window(unsigned *gc, unsigned *fail);
static volatile unsigned g_completed_swaps = 0;
int egl_shim_scene_trace_ready(void) { return g_cfg_scene_trace && __atomic_load_n(&g_completed_swaps, __ATOMIC_RELAXED) != 0; }
static int          g_cfg_video_en    = 1;
static int          g_cfg_loading_overlay = 1; // 0 = hide the port's in-game loading / shader banners
static int          g_cfg_boot_screen = 1; // 0 = plain black screen while the port boots
static int          g_cfg_render_scale = 100; // 100 = 960x544 (native Vita), 75 = 720x408, 67 = 640x368
static int          g_cfg_unlock_full_version = 1; // 1 (default) = offline Full Version (3 IAPManager* hooks)
static int          g_cfg_unlock_all_progress = 0; // 1 = unlock all chapters/stages/modes/Warmechs (12 hooks)
static int          g_cfg_unlock_all_skills_stats = 0; // 1 = max Warmech Lv30 stats, 9999999 Credits & unlock all ARK skills/chips in shop
static int          g_cfg_no_skill_cooldown = 0; // 1 = use active skills with 0 cooldown (no OVERHEAT)
static int          g_cfg_no_skill_energy   = 0; // 1 = use active skills with 0 Rage energy cost (even at 0 Rage)
static int          g_cfg_one_hit_kill      = 0; // 1 = kill enemies in one hit (Player & Allies protected)
static int          g_disp_w          = 960;
static int          g_disp_h          = 544;

static void apply_render_scale_dims(int req_scale) {
    // Real PS Vita sceDisplaySetFrameBuf natively hardware-scales ONLY exact Vita display modes:
    // 960x544 (100%), 720x408 (75%, pitch 768, exact 16:9), 640x368 (67%, pitch 640).
    // Passing arbitrary sizes like 816x462 fails sceDisplaySetFrameBuf on real hardware.
    if (req_scale >= 90) {
        g_cfg_render_scale = 100;
        g_disp_w = 960;
        g_disp_h = 544;
    } else if (req_scale >= 70) {
        g_cfg_render_scale = 75;
        g_disp_w = 720;
        g_disp_h = 408;
    } else {
        g_cfg_render_scale = 67;
        g_disp_w = 640;
        g_disp_h = 368;
    }
}

static void load_runtime_config(void) {
    apply_render_scale_dims(g_cfg_render_scale);
    SceUID fd = sceIoOpen(DATA_PATH "config.ini", SCE_O_RDONLY, 0);
    if (fd < 0) return;
    char buf[2048];
    int n = sceIoRead(fd, buf, sizeof(buf) - 1);
    sceIoClose(fd);
    if (n <= 0) return;
    buf[n] = '\0';
    int req_scale = g_cfg_render_scale;
    char *line = buf;
    while (line && *line) {
        char *nl = strchr(line, '\n');
        if (nl) *nl++ = '\0';
        while (*line == ' ' || *line == '\t' || *line == '\r') line++;
        if (*line != '#' && *line != ';' && *line != '\0') {
            char *eq = strchr(line, '=');
            if (eq) {
                *eq++ = '\0';
                int v = atoi(eq);
                if (strncmp(line, "show_fps", 8) == 0) g_show_perf_hud = (v != 0);
                else if (strncmp(line, "fps_cap", 7) == 0) g_cfg_fps_cap = (v == 30) ? 30 : 0;
                else if (strncmp(line, "max_tex_dim", 11) == 0) {
                    if (v >= 256 && v <= 1024) g_cfg_max_tex_dim = (GLsizei)v;
                } else if (strncmp(line, "max_3d_tex_dim", 14) == 0) {
                    if (v >= 128 && v <= 512) g_cfg_max_3d_tex_dim = (GLsizei)v;
                } else if (strcmp(line, "rebase_state_cache") == 0) g_cfg_rebase_state_cache = (v != 0);
                else if (strcmp(line, "obb_readahead") == 0) g_cfg_obb_readahead = (v != 0);
                else if (strcmp(line, "obb_verify") == 0) g_cfg_obb_verify = (v != 0);
                else if (strcmp(line, "tex_cache_wide") == 0) g_cfg_tex_cache_wide = (v != 0);
                else if (strcmp(line, "thread_affinity") == 0) g_cfg_thread_affinity = (v != 0);
                else if (strcmp(line, "dxt_compress") == 0) g_cfg_dxt_compress = (v != 0);
                else if (strcmp(line, "gl_state_filter") == 0) g_cfg_gl_state_filter = (v != 0);
                else if (strcmp(line, "shader_opt_unsafe") == 0) g_cfg_shader_opt_unsafe = (v != 0);
                else if (strcmp(line, "draw_timers") == 0) g_cfg_draw_timers = (v != 0);
                else if (strcmp(line, "scene_trace") == 0) g_cfg_scene_trace = (v != 0);
                else if (strcmp(line, "pool_telemetry") == 0) g_cfg_pool_telemetry = (v != 0);
                else if (strcmp(line, "ring_safe_overflow") == 0) g_cfg_ring_safe_overflow = (v != 0);
                else if (strcmp(line, "threads_telemetry") == 0) g_cfg_threads_telemetry = (v != 0);
                else if (strcmp(line, "hang_log_s") == 0) g_cfg_hang_log_s = v < 0 ? 0 : (v > 3600 ? 3600 : v);
                else if (strcmp(line, "hang_dump_s") == 0) g_cfg_hang_dump_s = v < 0 ? 0 : (v > 3600 ? 3600 : v);
                else if (strcmp(line, "vgl_diagnostics") == 0) g_cfg_vgl_diagnostics = (v != 0);
                else if (strcmp(line, "vgl_ram_mb") == 0) g_cfg_vgl_ram_mb = v < 36 ? 36 : (v > 64 ? 64 : v);
                else if (strcmp(line, "vgl_param_mb") == 0) g_cfg_vgl_param_mb = v < 6 ? 6 : (v > 16 ? 16 : v);
                else if (strcmp(line, "vgl_cdram_mb") == 0) g_cfg_vgl_cdram_mb = v < 64 ? 64 : (v > 96 ? 96 : v);
                else if (strcmp(line, "scratch_trim") == 0) g_cfg_scratch_trim = (v != 0);
                else if (strcmp(line, "cache_trim_kb") == 0) g_cfg_cache_trim_kb = v < 0 ? 0 : (v > 4096 ? 4096 : v);
                else if (strncmp(line, "video_enabled", 13) == 0) g_cfg_video_en = (v != 0);
                else if (strcmp(line, "loading_overlay") == 0) g_cfg_loading_overlay = (v != 0);
                else if (strcmp(line, "boot_screen") == 0) g_cfg_boot_screen = (v != 0);
                else if (strncmp(line, "render_scale", 12) == 0) {
                    if (v >= 50 && v <= 100) req_scale = v;
                } else if (strncmp(line, "unlock_full_version", 19) == 0) g_cfg_unlock_full_version = (v != 0);
                else if (strncmp(line, "unlock_all_progress", 19) == 0) g_cfg_unlock_all_progress = (v != 0);
                else if (strncmp(line, "unlock_all_skills_stats", 23) == 0) g_cfg_unlock_all_skills_stats = (v != 0);
                else if (strncmp(line, "no_skill_cooldown", 17) == 0) g_cfg_no_skill_cooldown = (v != 0);
                else if (strncmp(line, "no_skill_energy_cost", 20) == 0) g_cfg_no_skill_energy = (v != 0);
                else if (strncmp(line, "one_hit_kill", 12) == 0) g_cfg_one_hit_kill = (v != 0);
            }
        }
        line = nl;
    }
    apply_render_scale_dims(req_scale);
    LOGI("[CFG] opt loading_overlay=%d boot_screen=%d", g_cfg_loading_overlay, g_cfg_boot_screen);
    LOGI("[CFG] Loaded config.ini: show_fps=%d fps_cap=%d max_tex_dim=%d max_3d_tex_dim=%d video_enabled=%d render_scale=%d (req=%d -> %dx%d) unlock_full_version=%d unlock_all_progress=%d unlock_all_skills_stats=%d no_skill_cd=%d no_skill_energy=%d one_hit_kill=%d",
         g_show_perf_hud, g_cfg_fps_cap, (int)g_cfg_max_tex_dim, (int)g_cfg_max_3d_tex_dim, g_cfg_video_en,
         g_cfg_render_scale, req_scale, g_disp_w, g_disp_h,
         g_cfg_unlock_full_version, g_cfg_unlock_all_progress, g_cfg_unlock_all_skills_stats,
         g_cfg_no_skill_cooldown, g_cfg_no_skill_energy, g_cfg_one_hit_kill);
}

int egl_shim_obb_readahead(void) { return g_cfg_obb_readahead; }
int egl_shim_obb_verify(void) { return g_cfg_obb_verify; }
int egl_shim_thread_affinity(void) { return g_cfg_thread_affinity; }
int egl_shim_has_4th_core(void) { return g_has_4th_core; }

int egl_shim_worker_cpu_mask(void) {
    if (!g_cfg_thread_affinity) return 0;
    // Keep Unity job workers & background pthreads off Core 0 (reserved exclusively for main game thread).
    if (g_has_4th_core) return SCE_KERNEL_CPU_MASK_USER_2 | SCE_KERNEL_CPU_MASK_SYSTEM;
    return SCE_KERNEL_CPU_MASK_USER_1 | SCE_KERNEL_CPU_MASK_USER_2;
}

int egl_shim_audio_cpu_mask(void) {
    if (!g_cfg_thread_affinity) return 0;
    if (g_has_4th_core) return SCE_KERNEL_CPU_MASK_SYSTEM;
    return SCE_KERNEL_CPU_MASK_USER_2;
}

static void probe_4th_core_once(void) {
    static int probed = 0;
    if (probed) return;
    probed = 1;
    SceUID self = sceKernelGetThreadId();
    int before = sceKernelGetThreadCpuAffinityMask(self);
    int rc = sceKernelChangeThreadCpuAffinityMask(self, SCE_KERNEL_CPU_MASK_USER_0 | SCE_KERNEL_CPU_MASK_SYSTEM);
    int after = sceKernelGetThreadCpuAffinityMask(self);
    if (before > 0) sceKernelChangeThreadCpuAffinityMask(self, before);
    g_has_4th_core = (rc >= 0 && after > 0 && (after & SCE_KERNEL_CPU_MASK_SYSTEM) != 0) ? 1 : 0;
    LOGI("[CPU] capunlocker_4th_core=%d (probe_rc=0x%x before=0x%x after=0x%x)",
         g_has_4th_core, (unsigned)rc, (unsigned)before, (unsigned)after);
}

void egl_shim_pin_main_thread(int main_tid) {
    g_main_thread_id = (SceUID)main_tid;
    if (!g_cfg_thread_affinity || main_tid <= 0) return;
    int rc = sceKernelChangeThreadCpuAffinityMask((SceUID)main_tid, SCE_KERNEL_CPU_MASK_USER_0);
    LOGI("[AFFINITY] tid=0x%x role=MAIN mask=0x%x rc=0x%x",
         (unsigned)main_tid, SCE_KERNEL_CPU_MASK_USER_0, (unsigned)rc);
}

void egl_shim_toggle_perf_hud(void) {
    g_show_perf_hud = !g_show_perf_hud;
    LOGI("[PERF] On-screen FPS HUD %s (L+R+SELECT)", g_show_perf_hud ? "ENABLED" : "DISABLED");
}
static int g_is_vita3k = 0;

int egl_shim_video_enabled(void) {
    return g_cfg_video_en;
}

int egl_shim_get_display_width(void) {
    return g_disp_w;
}

int egl_shim_get_display_height(void) {
    return g_disp_h;
}

int egl_shim_unlock_full_version(void) {
    return g_cfg_unlock_full_version;
}

int egl_shim_unlock_all_progress(void) {
    return g_cfg_unlock_all_progress;
}

int egl_shim_unlock_all_skills_stats(void) {
    return g_cfg_unlock_all_skills_stats;
}

int egl_shim_no_skill_cooldown(void) {
    return g_cfg_no_skill_cooldown;
}

int egl_shim_no_skill_energy(void) {
    return g_cfg_no_skill_energy;
}

int egl_shim_one_hit_kill(void) {
    return g_cfg_one_hit_kill;
}

static volatile int g_menu_open = 0;
static volatile int g_menu_selected = 0;
static volatile uint64_t g_menu_saved_until_us = 0;

static void save_runtime_config(void) {
    mkdir("ux0:data", 0777);
    mkdir("ux0:data/implosion", 0777);
    char buf[1536];
    int n = snprintf(buf, sizeof(buf),
                     "# Implosion: Never Lose Hope PS Vita runtime config (ux0:data/implosion/config.ini)\n"
                     "show_fps=%d\n"
                     "render_scale=%d\n"
                     "fps_cap=%d\n"
                     "max_tex_dim=%d\n"
                     "max_3d_tex_dim=%d\n"
                     "video_enabled=%d\n"
                     "loading_overlay=%d\n"
                     "boot_screen=%d\n"
                     "unlock_full_version=%d\n"
                     "unlock_all_progress=%d\n"
                     "unlock_all_skills_stats=%d\n"
                     "no_skill_cooldown=%d\n"
                     "no_skill_energy_cost=%d\n"
                     "one_hit_kill=%d\n"
                     "rebase_state_cache=%d\nobb_readahead=%d\nthread_affinity=%d\nobb_verify=%d\ntex_cache_wide=%d\ndxt_compress=%d\ngl_state_filter=%d\nshader_opt_unsafe=%d\ndraw_timers=%d\nscene_trace=%d\npool_telemetry=%d\nring_safe_overflow=%d\ncache_trim_kb=%d\nvgl_ram_mb=%d\nvgl_param_mb=%d\nvgl_cdram_mb=%d\nscratch_trim=%d\nvgl_diagnostics=%d\nhang_log_s=%d\nhang_dump_s=%d\nthreads_telemetry=%d\n",
                     g_show_perf_hud ? 1 : 0,
                     g_cfg_render_scale,
                     g_cfg_fps_cap,
                     (int)g_cfg_max_tex_dim,
                     (int)g_cfg_max_3d_tex_dim,
                     g_cfg_video_en ? 1 : 0,
                     g_cfg_loading_overlay,
                     g_cfg_boot_screen,
                     g_cfg_unlock_full_version ? 1 : 0,
                     g_cfg_unlock_all_progress ? 1 : 0,
                     g_cfg_unlock_all_skills_stats ? 1 : 0,
                     g_cfg_no_skill_cooldown ? 1 : 0,
                     g_cfg_no_skill_energy ? 1 : 0,
                     g_cfg_one_hit_kill ? 1 : 0,
                     g_cfg_rebase_state_cache, g_cfg_obb_readahead, g_cfg_thread_affinity, g_cfg_obb_verify, g_cfg_tex_cache_wide, g_cfg_dxt_compress, g_cfg_gl_state_filter, g_cfg_shader_opt_unsafe, g_cfg_draw_timers, g_cfg_scene_trace, g_cfg_pool_telemetry, g_cfg_ring_safe_overflow, g_cfg_cache_trim_kb, g_cfg_vgl_ram_mb, g_cfg_vgl_param_mb, g_cfg_vgl_cdram_mb, g_cfg_scratch_trim, g_cfg_vgl_diagnostics, g_cfg_hang_log_s, g_cfg_hang_dump_s, g_cfg_threads_telemetry);
    if (n <= 0 || n >= (int)sizeof(buf)) return;
    SceUID fd = sceIoOpen(DATA_PATH "config.ini", SCE_O_WRONLY | SCE_O_CREAT | SCE_O_TRUNC, 0777);
    if (fd >= 0) {
        sceIoWrite(fd, buf, (SceSize)n);
        sceIoClose(fd);
        g_menu_saved_until_us = sceKernelGetProcessTimeWide() + 2500000ULL;
        LOGI("[CFG] Saved config.ini (full_ver=%d all_prog=%d skills_stats=%d no_cd=%d no_energy=%d ohk=%d show_fps=%d fps_cap=%d)",
             g_cfg_unlock_full_version, g_cfg_unlock_all_progress, g_cfg_unlock_all_skills_stats,
             g_cfg_no_skill_cooldown, g_cfg_no_skill_energy, g_cfg_one_hit_kill,
             g_show_perf_hud, g_cfg_fps_cap);
    } else {
        LOGW("[CFG] Failed to write %sconfig.ini (rc=0x%08x)", DATA_PATH, (unsigned)fd);
    }
}

int egl_shim_menu_is_open(void) {
    return g_menu_open;
}

void egl_shim_menu_toggle(void) {
    g_menu_open = !g_menu_open;
    LOGI("[MENU] In-game PS Vita config menu %s (L+R+START)", g_menu_open ? "OPENED" : "CLOSED");
}

void egl_shim_menu_handle_input(uint32_t newly_pressed) {
    if (!g_menu_open || !newly_pressed) return;
    if (newly_pressed & SCE_CTRL_CIRCLE) {
        g_menu_open = 0;
        LOGI("[MENU] In-game PS Vita config menu CLOSED (CIRCLE)");
        return;
    }
    if (newly_pressed & SCE_CTRL_UP) {
        int s = g_menu_selected - 1;
        if (s < 0) s = VITA_MENU_ROWS - 1;
        g_menu_selected = s;
        return;
    }
    if (newly_pressed & SCE_CTRL_DOWN) {
        int s = g_menu_selected + 1;
        if (s >= VITA_MENU_ROWS) s = 0;
        g_menu_selected = s;
        return;
    }
    if (newly_pressed & (SCE_CTRL_CROSS | SCE_CTRL_LEFT | SCE_CTRL_RIGHT)) {
        int unlock_changed = 0;
        switch (g_menu_selected) {
            case 0:
                g_cfg_unlock_full_version = !g_cfg_unlock_full_version;
                unlock_changed = 1;
                break;
            case 1:
                g_cfg_unlock_all_progress = !g_cfg_unlock_all_progress;
                unlock_changed = 1;
                break;
            case 2:
                g_cfg_unlock_all_skills_stats = !g_cfg_unlock_all_skills_stats;
                unlock_changed = 1;
                break;
            case 3:
                g_cfg_no_skill_cooldown = !g_cfg_no_skill_cooldown;
                unlock_changed = 1;
                break;
            case 4:
                g_cfg_no_skill_energy = !g_cfg_no_skill_energy;
                unlock_changed = 1;
                break;
            case 5:
                g_cfg_one_hit_kill = !g_cfg_one_hit_kill;
                unlock_changed = 1;
                break;
            case 6:
                g_show_perf_hud = !g_show_perf_hud;
                break;
            case 7:
                g_cfg_fps_cap = (g_cfg_fps_cap == 30) ? 0 : 30;
                break;
            case 8:
                g_cfg_loading_overlay = !g_cfg_loading_overlay;
                break;
            case 9:
                g_cfg_boot_screen = !g_cfg_boot_screen;
                break;
            default:
                break;
        }
        if (unlock_changed) {
            il2cpp_unlock_hooks_update(g_cfg_unlock_full_version,
                                       g_cfg_unlock_all_progress,
                                       g_cfg_unlock_all_skills_stats,
                                       g_cfg_no_skill_cooldown,
                                       g_cfg_no_skill_energy,
                                       g_cfg_one_hit_kill);
        }
        save_runtime_config();
    }
}

static GLsizei g_st_vp_w, g_st_vp_h, g_st_sc_w, g_st_sc_h;

static void on_obb_io_activity(uint64_t now_us);

// boot_screen=0 still presents (and swaps) every boot frame, just in plain black.
static void draw_boot_screen(float progress01, const char *stage, const char *detail,
                             const VitaOverlaySavedState *saved) {
    if (g_cfg_boot_screen) vita_overlay_draw_boot_screen(progress01, stage, detail, saved);
    else vita_overlay_draw_black_frame(saved);
}

void egl_shim_ensure_vgl_init(void) {
    if (g_vgl_inited) return;
    g_vgl_inited = 1;
    g_boot_start_us = sceKernelGetProcessTimeWide();
    bionic_io_set_obb_activity_cb(on_obb_io_activity);
    mkdir("ux0:data", 0777);
    mkdir("ux0:data/implosion", 0777);
    mkdir("ux0:data/implosion/shader_cache", 0777);
    mkdir("ux0:data/implosion/shader_cache/v5", 0777);
    mkdir("ux0:data/implosion/shader_cache/v5/v", 0777);
    mkdir("ux0:data/implosion/shader_cache/v5/f", 0777);
    mkdir("ux0:data/implosion/tex_cache", 0777);
    mkdir("ux0:data/implosion/tex_cache/v5", 0777);
    mkdir("ux0:data/implosion/tex_cache/v5wide", 0777);
    mkdir("ux0:data/implosion/tex_cache/v6", 0777);
    astc_decode_init();
    load_runtime_config();
    probe_4th_core_once();
    egl_shim_pin_main_thread((int)sceKernelGetThreadId());
    vgl_diagnostics_enable(g_cfg_vgl_diagnostics);
    diag_start(g_cfg_hang_log_s, g_cfg_hang_dump_s);
    LOGI("[CFG] opt thread_affinity=%d dxt_compress=%d gl_state_filter=%d shader_opt_unsafe=%d draw_timers=%d rebase_state_cache=%d obb_readahead=%d",
         g_cfg_thread_affinity, g_cfg_dxt_compress, g_cfg_gl_state_filter, g_cfg_shader_opt_unsafe, g_cfg_draw_timers, g_cfg_rebase_state_cache, g_cfg_obb_readahead);
    g_st_vp_w = g_disp_w;
    g_st_vp_h = g_disp_h;
    g_st_sc_w = g_disp_w;
    g_st_sc_h = g_disp_h;
    SceKernelFreeMemorySizeInfo pool_before = {0}, pool_after = {0};
    pool_before.size = sizeof(pool_before);
    int pool_query = sceKernelGetFreeMemorySize(&pool_before);
    // Run 12: startup 130 MiB LPDDR -> gameplay 29 MiB with 36 MiB RAM pool;
    // startup 112 MiB CDRAM -> 16 MiB free with 80 MiB CDRAM pool + 16 MiB default param buffer.
    // Reserve observed 101 MiB LPDDR consumption + 14 MiB OS/video, and >= 16 MiB OS CDRAM for SceAvPlayer.
    unsigned extra_mb = (unsigned)(g_cfg_vgl_ram_mb - 36);
    int granted_mb = 36;
    if (pool_query >= 0 && pool_before.size_user >= (101u + 14u + extra_mb) * 1024u * 1024u)
        granted_mb = g_cfg_vgl_ram_mb;
    int param_mb = g_cfg_vgl_param_mb;
    int granted_cdram_mb = 80;
    if (g_cfg_vgl_cdram_mb <= 80) {
        granted_cdram_mb = g_cfg_vgl_cdram_mb;
    } else if (pool_query >= 0 &&
               pool_before.size_cdram >= (unsigned)(g_cfg_vgl_cdram_mb + param_mb + 16) * 1024u * 1024u) {
        granted_cdram_mb = g_cfg_vgl_cdram_mb;
    }
    LOGI("[VGL-POOL] ram_req=%dMB ram_granted=%dMB cdram_req=%dMB cdram_granted=%dMB param=%dMB free_before_lpddr=%uKB free_before_cdram=%uKB query=%d",
         g_cfg_vgl_ram_mb, granted_mb, g_cfg_vgl_cdram_mb, granted_cdram_mb, param_mb,
         (unsigned)(pool_before.size_user / 1024), (unsigned)(pool_before.size_cdram / 1024), pool_query);
    vglSetSemanticBindingMode(VGL_MODE_POSTPONED);
    vglSetShaderCachePath("ux0:data/implosion/shader_cache");
    if (g_cfg_shader_opt_unsafe) {
        vglSetupRuntimeShaderCompiler(SHARK_OPT_UNSAFE, GL_TRUE, GL_TRUE, GL_TRUE);
    }
    vglSetParamBufferSize((uint32_t)param_mb * 1024u * 1024u);
    vglSetCircularPoolSize(8 * 1024 * 1024);
    vglInitWithCustomSizes(
        0x100000,           // legacy pool 1 MB (GLES3 shaders only)
        g_disp_w, g_disp_h,
        granted_mb * 1024 * 1024,       // RAM pool
        granted_cdram_mb * 1024 * 1024, // CDRAM pool (reclaims param-buffer savings while keeping >=16 MB OS CDRAM for SceAvPlayer)
        16 * 1024 * 1024,   // phycont pool
        0,
        SCE_GXM_MULTISAMPLE_NONE
    );
    pool_after.size = sizeof(pool_after);
    int after_query = sceKernelGetFreeMemorySize(&pool_after);
    LOGI("[VGL-POOL] ram_granted=%dMB cdram_granted=%dMB param=%dMB free_after_lpddr=%uKB free_after_cdram=%uKB query=%d",
         granted_mb, granted_cdram_mb, param_mb,
         (unsigned)(pool_after.size_user / 1024), (unsigned)(pool_after.size_cdram / 1024), after_query);
    // Recompress non-native compressed formats (e.g. ETC1 with SAFE_ETC1=1) to hardware DXT1/DXT5
    // (same 4bpp/8bpp VRAM footprint on real Vita SGX543 and supported by Vita3K Metal)
    glHint(GL_TEXTURE_COMPRESSION_HINT, GL_NICEST);
    LOGI("vitaGL initialized: renderer=\"%s\" (%dx%d)", (const char *)glGetString(GL_RENDERER), g_disp_w, g_disp_h);
    {
        uint32_t vram_free_mb = (uint32_t)(vglMemFree(VGL_MEM_VRAM) / (1024u * 1024u));
        // Real PS Vita has 128 MB total CDRAM (free VRAM is always <= 112 MB); Vita3K reports >= 230 MB.
        if (vram_free_mb > 140u) {
            g_is_vita3k = 1;
            LOGI("[VGL-ENV] Vita3K detected (vram_free=%uMB); enabling VKTextureCache staging-ring flush guard", vram_free_mb);
        }
    }
    vita_overlay_set_viewport(g_disp_w, g_disp_h);
    vita_overlay_init();
    draw_boot_screen(0.04f, "INITIALIZING GRAPHICS", "VITAGL + SHADER CACHE", NULL);
}

void egl_shim_boot_progress(float progress01, const char *stage, const char *detail) {
    if (!g_vgl_inited || g_unity_gl_started) return;
    draw_boot_screen(progress01, stage, detail, NULL);
}

// Report OpenGL ES 3.0 so Unity 2018.4 loads platform-9 (#version 300 es) shaders,
// and GL_KHR_texture_compression_astc_ldr so Unity hands raw ASTC blocks directly to
// glCompressedTexSubImage2D/glCompressedTexImage2D without running single-core ASTCenc or
// allocating 16 MB temporary RGBA32 CPU buffers on Stage 3.
static const GLubyte *gl_shim_GetString(GLenum name) {
    switch (name) {
        case GL_VERSION:
            return (const GLubyte *)"OpenGL ES 3.0 vitaGL";
        case GL_SHADING_LANGUAGE_VERSION:
            return (const GLubyte *)"OpenGL ES GLSL ES 3.00";
        case GL_VENDOR:
            return (const GLubyte *)"Imagination Technologies";
        case GL_RENDERER:
            return (const GLubyte *)"PowerVR SGX 543MP4+ (vitaGL)";
        case GL_EXTENSIONS:
            return (const GLubyte *)"GL_OES_compressed_ETC1_RGB8_texture GL_OES_depth24 "
                                    "GL_OES_packed_depth_stencil GL_OES_rgb8_rgba8 GL_OES_standard_derivatives "
                                    "GL_OES_texture_npot GL_OES_vertex_half_float GL_OES_vertex_array_object "
                                    "GL_EXT_texture_filter_anisotropic GL_EXT_discard_framebuffer "
                                    "GL_EXT_texture_rg GL_KHR_texture_compression_astc_ldr";
        default:
            return glGetString(name);
    }
}

static const GLubyte *gl_shim_GetStringi(GLenum name, GLuint index) {
    if (name == GL_EXTENSIONS) {
        static const char *exts[] = {
            "GL_OES_compressed_ETC1_RGB8_texture",
            "GL_OES_depth24",
            "GL_OES_packed_depth_stencil",
            "GL_OES_rgb8_rgba8",
            "GL_OES_standard_derivatives",
            "GL_OES_texture_npot",
            "GL_OES_vertex_half_float",
            "GL_OES_vertex_array_object",
            "GL_EXT_texture_filter_anisotropic",
            "GL_EXT_discard_framebuffer",
            "GL_EXT_texture_rg",
            "GL_KHR_texture_compression_astc_ldr"
        };
        if (index < sizeof(exts) / sizeof(exts[0])) return (const GLubyte *)exts[index];
        return NULL;
    }
    return glGetStringi(name, index);
}

static void gl_shim_GetIntegerv(GLenum pname, GLint *params) {
    if (!params) return;
    switch (pname) {
        case 0x821B: // GL_MAJOR_VERSION
            *params = 3; return;
        case 0x821C: // GL_MINOR_VERSION
            *params = 0; return;
        case 0x821D: // GL_NUM_EXTENSIONS
            *params = 12; return;
        case 0x87FF: // GL_NUM_PROGRAM_BINARY_FORMATS
        case 0x80A8: // GL_SAMPLE_BUFFERS
            *params = 0; return;
        case 0x8B4A: // GL_MAX_VERTEX_UNIFORM_COMPONENTS
            *params = 1024; return;
        case 0x8B49: // GL_MAX_FRAGMENT_UNIFORM_COMPONENTS
            *params = 1024; return;
        case 0x8A2B: // GL_MAX_VERTEX_UNIFORM_BLOCKS
        case 0x8A2D: // GL_MAX_FRAGMENT_UNIFORM_BLOCKS
        case 0x8A2E: // GL_MAX_COMBINED_UNIFORM_BLOCKS
        case 0x8A2F: // GL_MAX_UNIFORM_BUFFER_BINDINGS
            *params = 12; return;
        case 0x8A30: // GL_MAX_UNIFORM_BLOCK_SIZE
            *params = 16384; return;
        case 0x8A34: // GL_UNIFORM_BUFFER_OFFSET_ALIGNMENT
            *params = 16; return;
        case 0x8824: // GL_MAX_DRAW_BUFFERS
        case 0x8CDF: // GL_MAX_COLOR_ATTACHMENTS
            *params = 1; return;
        case 0x8D57: // GL_MAX_SAMPLES
            *params = 0; return;
        case 0x88FF: // GL_MAX_ARRAY_TEXTURE_LAYERS
            *params = 256; return;
        case 0x8073: // GL_MAX_3D_TEXTURE_SIZE
            *params = 256; return;
        case 0x84FF: // GL_MAX_TEXTURE_MAX_ANISOTROPY_EXT
            *params = 1; return;
        default:
            glGetIntegerv(pname, params);
            return;
    }
}

static void gl_shim_DrawBuffers(GLsizei n, const GLenum *bufs) { (void)n; (void)bufs; }
static void gl_shim_InvalidateFramebuffer(GLenum target, GLsizei numAttachments, const GLenum *attachments) {
    (void)target; (void)numAttachments; (void)attachments;
}
static void gl_shim_DiscardFramebufferEXT(GLenum target, GLsizei numAttachments, const GLenum *attachments) {
    (void)target; (void)numAttachments; (void)attachments;
}
static void gl_shim_TexStorage2D(GLenum target, GLsizei levels, GLenum internalformat, GLsizei width, GLsizei height);
static void gl_shim_CompressedTexSubImage2D(GLenum t, GLint l, GLint xo, GLint yo, GLsizei w, GLsizei h, GLenum f, GLsizei sz, const void *d);
static void gl_shim_TexImage3D(GLenum target, GLint level, GLint internalformat, GLsizei w, GLsizei h, GLsizei d,
                               GLint border, GLenum format, GLenum type, const void *data) {
    (void)target; (void)level; (void)internalformat; (void)w; (void)h; (void)d;
    (void)border; (void)format; (void)type; (void)data;
}
static void gl_shim_TexSubImage3D(GLenum target, GLint level, GLint xo, GLint yo, GLint zo,
                                  GLsizei w, GLsizei h, GLsizei d, GLenum format, GLenum type, const void *data) {
    (void)target; (void)level; (void)xo; (void)yo; (void)zo;
    (void)w; (void)h; (void)d; (void)format; (void)type; (void)data;
}
static void gl_shim_RenderbufferStorageMultisample(GLenum target, GLsizei samples, GLenum internalformat, GLsizei width, GLsizei height) {
    (void)samples;
    glRenderbufferStorage(target, internalformat, width, height);
}
static void *gl_shim_FenceSync(GLenum condition, GLbitfield flags) { (void)condition; (void)flags; return (void *)1; }
static void gl_shim_DeleteSync(void *sync) { (void)sync; }
static GLenum gl_shim_ClientWaitSync(void *sync, GLbitfield flags, uint64_t timeout) {
    (void)sync; (void)flags; (void)timeout;
    return 0x911A; // GL_ALREADY_SIGNALED
}
static void gl_shim_WaitSync(void *sync, GLbitfield flags, uint64_t timeout) { (void)sync; (void)flags; (void)timeout; }
static void gl_shim_ReadBuffer(GLenum mode) { (void)mode; }
static void gl_shim_VertexAttribDivisor(GLuint index, GLuint divisor) { (void)index; (void)divisor; }
static void gl_shim_VertexAttribPointer(GLuint index, GLint size, GLenum type, GLboolean norm, GLsizei stride, const void *ptr);
static void gl_shim_VertexAttribIPointer(GLuint index, GLint size, GLenum type, GLsizei stride, const void *pointer) {
    gl_shim_VertexAttribPointer(index, size, type, GL_FALSE, stride, pointer);
}
static void gl_shim_ProgramBinary(GLuint prog, GLenum fmt, const void *bin, GLsizei len) { (void)prog; (void)fmt; (void)bin; (void)len; }
static void gl_shim_GetProgramBinary(GLuint prog, GLsizei bufSize, GLsizei *len, GLenum *fmt, void *bin) {
    (void)prog; (void)bufSize; (void)fmt; (void)bin;
    if (len) *len = 0;
}
static void gl_shim_ProgramParameteri(GLuint prog, GLenum pname, GLint value) { (void)prog; (void)pname; (void)value; }

static void gl_shim_GetShaderPrecisionFormat(GLenum shadertype, GLenum precisiontype, GLint *range, GLint *precision) {
    (void)shadertype;
    if (precisiontype >= 0x8DF3 && precisiontype <= 0x8DF5) { // LOW_INT..HIGH_INT
        if (range) { range[0] = 31; range[1] = 30; }
        if (precision) *precision = 0;
    } else { // LOW_FLOAT..HIGH_FLOAT
        if (range) { range[0] = 127; range[1] = 127; }
        if (precision) *precision = 23;
    }
}
static void gl_shim_DetachShader(GLuint program, GLuint shader) { (void)program; (void)shader; }
static void gl_shim_ValidateProgram(GLuint program) { (void)program; }
static void gl_shim_GetActiveUniformBlockiv(GLuint prog, GLuint idx, GLenum pname, GLint *params) {
    (void)prog; (void)idx; (void)pname;
    if (params) *params = 0;
}
static void gl_shim_GetActiveUniformBlockName(GLuint prog, GLuint idx, GLsizei bufSize, GLsizei *length, GLchar *name) {
    (void)prog; (void)idx;
    if (length) *length = 0;
    if (name && bufSize > 0) name[0] = '\0';
}
static void gl_shim_GetActiveUniformsiv(GLuint prog, GLsizei count, const GLuint *indices, GLenum pname, GLint *params) {
    (void)prog; (void)indices; (void)pname;
    if (params) {
        for (GLsizei i = 0; i < count; i++) params[i] = 0;
    }
}
static void gl_shim_GetUniformIndices(GLuint prog, GLsizei count, const GLchar *const *names, GLuint *indices) {
    (void)prog; (void)names;
    if (indices) {
        for (GLsizei i = 0; i < count; i++) indices[i] = 0xFFFFFFFFu;
    }
}
static void gl_shim_GetUniformiv(GLuint prog, GLint loc, GLint *params) { (void)prog; (void)loc; if (params) *params = 0; }
static void gl_shim_GetIntegeri_v(GLenum target, GLuint index, GLint *data) { (void)target; (void)index; if (data) *data = 0; }
static void gl_shim_GetInternalformativ(GLenum target, GLenum fmt, GLenum pname, GLsizei bufSize, GLint *params) {
    (void)target; (void)fmt; (void)pname;
    if (params && bufSize > 0) params[0] = 0;
}
static void gl_shim_GetRenderbufferParameteriv(GLenum target, GLenum pname, GLint *params) { (void)target; (void)pname; if (params) *params = 0; }
static void gl_shim_GetTexParameteriv(GLenum target, GLenum pname, GLint *params) { (void)target; (void)pname; if (params) *params = 0; }
static void gl_shim_Uniform1uiv(GLint loc, GLsizei count, const GLuint *v) { glUniform1iv(loc, count, (const GLint *)v); }
static void gl_shim_Uniform2uiv(GLint loc, GLsizei count, const GLuint *v) { glUniform2iv(loc, count, (const GLint *)v); }
static void gl_shim_Uniform3uiv(GLint loc, GLsizei count, const GLuint *v) { glUniform3iv(loc, count, (const GLint *)v); }
static void gl_shim_Uniform4uiv(GLint loc, GLsizei count, const GLuint *v) { glUniform4iv(loc, count, (const GLint *)v); }
static void gl_shim_CompressedTexSubImage3D(GLenum t, GLint l, GLint xo, GLint yo, GLint zo, GLsizei w, GLsizei h, GLsizei dep, GLenum f, GLsizei sz, const void *d) {
    (void)t; (void)l; (void)xo; (void)yo; (void)zo; (void)w; (void)h; (void)dep; (void)f; (void)sz; (void)d;
}
static void gl_shim_CopyBufferSubData(GLenum rt, GLenum wt, GLintptr ro, GLintptr wo, GLsizeiptr sz);
static void gl_shim_FramebufferTextureLayer(GLenum t, GLenum a, GLuint tex, GLint l, GLint layer) {
    (void)layer;
    glFramebufferTexture2D(t, a, GL_TEXTURE_2D, tex, l);
}
static void gl_shim_TexStorage3D(GLenum t, GLsizei l, GLenum f, GLsizei w, GLsizei h, GLsizei d) {
    (void)t; (void)l; (void)f; (void)w; (void)h; (void)d;
}
static GLboolean gl_shim_IsVertexArray(GLuint arr) { return arr != 0 ? GL_TRUE : GL_FALSE; }
static void gl_shim_nop_void(void) {}
static void gl_shim_GenDummy(GLsizei n, GLuint *ids) {
    static GLuint next_id = 1;
    if (ids) for (GLsizei i = 0; i < n; i++) ids[i] = next_id++;
}

static uint32_t g_shader_src_cnt = 0;
static uint32_t g_shader_cmp_cnt = 0;
static uint32_t g_prog_link_cnt  = 0;
static uint32_t g_shader_cache_hits = 0;
static uint32_t g_shader_cache_misses = 0;
static uint64_t g_shader_link_total_us = 0;
static uint64_t g_last_shader_ovl_us = 0;
static uint32_t g_draw_cnt       = 0;
static uint32_t g_swap_cnt       = 0;
static uint32_t g_last_frame_draws = 0;
static int      g_load_ui_active   = 0;

// Shadowed Unity GL state for 100% non-destructive overlay rendering
static GLuint  g_st_program    = 0;
static GLuint  g_st_draw_fbo   = 0;
static GLint   g_st_vp_x = 0, g_st_vp_y = 0;
static GLsizei g_st_vp_w = 960, g_st_vp_h = 544;
static GLint   g_st_sc_x = 0, g_st_sc_y = 0;
static GLsizei g_st_sc_w = 960, g_st_sc_h = 544;
static uint8_t g_st_scissor_en = 0;
static uint8_t g_st_depth_en   = 0;
static uint8_t g_st_depth_mask = 1;
static uint8_t g_st_cull_en    = 0;
static uint8_t g_st_blend_en   = 0;
static uint8_t g_st_stencil_en = 0;
static uint8_t g_st_color_mask[4] = { 1, 1, 1, 1 };
static GLenum  g_st_blend_src_rgb = GL_ONE, g_st_blend_dst_rgb = GL_ZERO;
static GLenum  g_st_blend_src_a   = GL_ONE, g_st_blend_dst_a   = GL_ZERO;

static void capture_overlay_state(VitaOverlaySavedState *out);

#define MAX_TRACKED_SHADERS 2048
static GLenum g_shader_types[MAX_TRACKED_SHADERS];

static GLuint gl_shim_CreateShader(GLenum type) {
    GLuint id = glCreateShader(type);
    if (id < MAX_TRACKED_SHADERS) {
        g_shader_types[id] = type;
    }
    return id;
}

static void gl_shim_ShaderSource(GLuint shader, GLsizei count, const GLchar *const *string, const GLint *length) {
    uint32_t idx = ++g_shader_src_cnt;
    if (count <= 0 || !string) {
        glShaderSource(shader, count, (const GLchar **)string, length);
        return;
    }
    size_t total = 0;
    for (GLsizei i = 0; i < count; i++) {
        if (!string[i]) continue;
        total += (length && length[i] >= 0) ? (size_t)length[i] : strlen(string[i]);
    }
    char *joined = (char *)malloc(total + 1);
    if (!joined) {
        glShaderSource(shader, count, (const GLchar **)string, length);
        return;
    }
    size_t pos = 0;
    for (GLsizei i = 0; i < count; i++) {
        if (!string[i]) continue;
        size_t l = (length && length[i] >= 0) ? (size_t)length[i] : strlen(string[i]);
        memcpy(joined + pos, string[i], l);
        pos += l;
    }
    joined[pos] = '\0';

    GLenum stype = (shader < MAX_TRACKED_SHADERS) ? g_shader_types[shader] : 0;
    if (stype == 0) {
        GLint q = 0;
        glGetShaderiv(shader, GL_SHADER_TYPE, &q);
        stype = (GLenum)q;
    }

    char *translated = glsl3_to_100_translate(joined, stype);
    const char *final_src = translated ? translated : joined;
    if (idx <= 6) {
        LOGI("[GL] glShaderSource #%u (shader=%u, type=0x%x, translated=%d, len=%u)",
             idx, shader, (unsigned)stype, translated ? 1 : 0, (unsigned)strlen(final_src));
    }
    const GLchar *arr[1] = { final_src };
    glShaderSource(shader, 1, (const GLchar **)arr, NULL);
    free(translated);
    free(joined);
}

static void gl_shim_CompileShader(GLuint shader) {
    uint32_t idx = ++g_shader_cmp_cnt;
    glCompileShader(shader);
    GLint ok = 0;
    glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char logbuf[512] = {0};
        glGetShaderInfoLog(shader, sizeof(logbuf) - 1, NULL, logbuf);
        LOGW("[GL] glCompileShader #%u (shader=%u) FAILED: %.450s", idx, shader, logbuf);
    } else if (idx <= 5) {
        LOGI("[GL] glCompileShader #%u (shader=%u) OK", idx, shader);
    }
}

typedef struct {
    GLuint prog;
    GLuint idx;
    char name[64];
} pending_attrib_bind_t;

#define MAX_PENDING_ATTRIB_BINDS 512
static pending_attrib_bind_t g_pending_attribs[MAX_PENDING_ATTRIB_BINDS];
static int g_pending_attrib_cnt = 0;

static void gl_shim_BindAttribLocation(GLuint prog, GLuint idx, const GLchar *name) {
    if (!name) return;
    // Always remember per-program attribute bindings so they survive detach/re-attach/re-link
    // and replay cleanly after both shaders are attached in VGL_MODE_POSTPONED.
    int found = 0;
    for (int i = 0; i < g_pending_attrib_cnt; i++) {
        if (g_pending_attribs[i].prog == prog && strcmp(g_pending_attribs[i].name, name) == 0) {
            g_pending_attribs[i].idx = idx;
            found = 1;
            break;
        }
    }
    if (!found && g_pending_attrib_cnt < MAX_PENDING_ATTRIB_BINDS) {
        g_pending_attribs[g_pending_attrib_cnt].prog = prog;
        g_pending_attribs[g_pending_attrib_cnt].idx = idx;
        strncpy(g_pending_attribs[g_pending_attrib_cnt].name, name, 63);
        g_pending_attribs[g_pending_attrib_cnt].name[63] = '\0';
        g_pending_attrib_cnt++;
    }
    // Always defer actual glBindAttribLocation to gl_shim_LinkProgram so vitaGL's
    // p->glsl_attr_map never receives duplicate entries (max VERTEX_ATTRIBS_NUM=16).
}

static void gl_shim_DeleteProgram(GLuint prog) {
    int write_pos = 0;
    for (int i = 0; i < g_pending_attrib_cnt; i++) {
        if (g_pending_attribs[i].prog != prog) {
            if (write_pos != i) g_pending_attribs[write_pos] = g_pending_attribs[i];
            write_pos++;
        }
    }
    g_pending_attrib_cnt = write_pos;
    if (g_st_program == prog) {
        g_st_program = 0;
        g_gl_st_inited &= ~(1u << 2);
    }
    glDeleteProgram(prog);
}

static void gl_shim_GetProgramiv(GLuint prog, GLenum pname, GLint *params) {
    if (pname == 0x8A36 /* GL_ACTIVE_UNIFORM_BLOCKS */) {
        if (params) *params = 0;
        return;
    }
    glGetProgramiv(prog, pname, params);
}

// M8 P1: Load profiler ([LOADPROF]) — tracks OBB I/O, texture upload/downscale CPU, shader link,
// and main/GL thread blocking every 1.0 s during scene transitions and boot.
static uint64_t g_prev_swap_us = 0;
static volatile uint32_t g_lp_tex_uploads  = 0;
static volatile uint64_t g_lp_tex_total_us = 0;
static volatile uint32_t g_lp_tex_ds_cnt   = 0;
static volatile uint64_t g_lp_tex_ds_cpu_us = 0;
static volatile uint32_t g_lp_tex_mip_cand = 0;
static volatile uint32_t g_lp_tex_mip_sk   = 0;
static volatile uint32_t g_lp_astc_cnt     = 0;
static volatile uint32_t g_lp_astc_hits    = 0;
static volatile uint32_t g_lp_shd_cnt      = 0;
static volatile uint64_t g_lp_shd_us       = 0;

static SceKernelLwMutexWork g_lp_mtx;
static int      g_lp_mtx_init   = 0;
static int      g_lp_active     = 0;
static int      g_lp_idle_wins  = 0;
static uint64_t g_lp_last_us    = 0;
static uint64_t g_lp_span_start_us = 0;
static uint32_t g_lp_span_start_swap = 0;
static uint64_t g_lp_win_max_block_us = 0;
static BionicObbIoStats g_lp_prev_obb;
static BionicObbIoStats g_lp_span_obb;
static uint32_t g_lp_prev_tex_u = 0, g_lp_span_tex_u = 0;
static uint64_t g_lp_prev_tex_us = 0, g_lp_span_tex_us = 0;
static uint32_t g_lp_prev_ds_c = 0, g_lp_span_ds_c = 0;
static uint64_t g_lp_prev_ds_us = 0, g_lp_span_ds_us = 0;
static uint32_t g_lp_prev_mip_c = 0, g_lp_span_mip_c = 0;
static uint32_t g_lp_prev_mip_sk = 0, g_lp_span_mip_sk = 0;
static uint32_t g_lp_prev_astc_c = 0, g_lp_span_astc_c = 0;
static uint32_t g_lp_prev_astc_h = 0, g_lp_span_astc_h = 0;
static uint32_t g_lp_prev_shd_c = 0, g_lp_span_shd_c = 0;
static uint64_t g_lp_prev_shd_us = 0, g_lp_span_shd_us = 0;

static void loadprof_tick(uint64_t now, const char *src, uint32_t drw_hint) {
    if (!g_lp_mtx_init) {
        sceKernelCreateLwMutex(&g_lp_mtx, "loadprof_mtx", 0, 0, NULL);
        g_lp_mtx_init = 1;
        g_lp_last_us = now;
        bionic_io_get_obb_stats(&g_lp_prev_obb);
        return;
    }
    if (now <= g_lp_last_us || (now - g_lp_last_us) < 1000000ULL) return;
    if (sceKernelTryLockLwMutex(&g_lp_mtx, 1) < 0) return;

    if (now <= g_lp_last_us || (now - g_lp_last_us) < 1000000ULL) {
        sceKernelUnlockLwMutex(&g_lp_mtx, 1);
        return;
    }

    BionicObbIoStats obb;
    bionic_io_get_obb_stats(&obb);
    uint32_t cur_tex_u  = __atomic_load_n(&g_lp_tex_uploads,   __ATOMIC_RELAXED);
    uint64_t cur_tex_us = __atomic_load_n(&g_lp_tex_total_us,  __ATOMIC_RELAXED);
    uint32_t cur_ds_c   = __atomic_load_n(&g_lp_tex_ds_cnt,    __ATOMIC_RELAXED);
    uint64_t cur_ds_us  = __atomic_load_n(&g_lp_tex_ds_cpu_us, __ATOMIC_RELAXED);
    uint32_t cur_mip_c  = __atomic_load_n(&g_lp_tex_mip_cand,  __ATOMIC_RELAXED);
    uint32_t cur_mip_sk = __atomic_load_n(&g_lp_tex_mip_sk,    __ATOMIC_RELAXED);
    uint32_t cur_astc_c = __atomic_load_n(&g_lp_astc_cnt,      __ATOMIC_RELAXED);
    uint32_t cur_astc_h = __atomic_load_n(&g_lp_astc_hits,     __ATOMIC_RELAXED);
    uint32_t cur_shd_c  = __atomic_load_n(&g_lp_shd_cnt,       __ATOMIC_RELAXED);
    uint64_t cur_shd_us = __atomic_load_n(&g_lp_shd_us,        __ATOMIC_RELAXED);

    uint64_t d_bytes = (obb.bytes >= g_lp_prev_obb.bytes) ? (obb.bytes - g_lp_prev_obb.bytes) : 0ULL;
    uint64_t d_reads = (obb.reads >= g_lp_prev_obb.reads) ? (obb.reads - g_lp_prev_obb.reads) : 0ULL;
    uint64_t d_ious  = (obb.read_us >= g_lp_prev_obb.read_us) ? (obb.read_us - g_lp_prev_obb.read_us) : 0ULL;
    uint64_t d_seeks = (obb.seeks >= g_lp_prev_obb.seeks) ? (obb.seeks - g_lp_prev_obb.seeks) : 0ULL;
    uint64_t d_opens = (obb.opens >= g_lp_prev_obb.opens) ? (obb.opens - g_lp_prev_obb.opens) : 0ULL;
    uint64_t d_chits = (obb.cache_hits >= g_lp_prev_obb.cache_hits) ? (obb.cache_hits - g_lp_prev_obb.cache_hits) : 0ULL;
    uint64_t d_cmiss = (obb.cache_misses >= g_lp_prev_obb.cache_misses) ? (obb.cache_misses - g_lp_prev_obb.cache_misses) : 0ULL;

    uint32_t d_tex_u  = cur_tex_u - g_lp_prev_tex_u;
    uint64_t d_tex_us = cur_tex_us - g_lp_prev_tex_us;
    uint32_t d_ds_c   = cur_ds_c - g_lp_prev_ds_c;
    uint64_t d_ds_us  = cur_ds_us - g_lp_prev_ds_us;
    uint32_t d_mip_c  = cur_mip_c - g_lp_prev_mip_c;
    uint32_t d_mip_sk = cur_mip_sk - g_lp_prev_mip_sk;
    uint32_t d_shd_c  = cur_shd_c - g_lp_prev_shd_c;
    uint64_t d_shd_us = cur_shd_us - g_lp_prev_shd_us;

    uint64_t cur_block_us = (g_prev_swap_us > 0 && now > g_prev_swap_us) ? (now - g_prev_swap_us) : 0ULL;
    uint64_t max_blk_us = (cur_block_us > g_lp_win_max_block_us) ? cur_block_us : g_lp_win_max_block_us;

    int busy = (d_bytes >= 64ULL * 1024ULL) || (d_reads >= 8ULL) ||
               (d_tex_u >= 8u) || (d_tex_us >= 15000ULL) || (d_shd_c >= 1u) ||
               (max_blk_us >= 250000ULL);

    if (busy && !g_lp_active) {
        g_lp_active = 1;
        g_lp_idle_wins = 0;
        g_lp_span_start_us = g_lp_last_us;
        g_lp_span_start_swap = g_swap_cnt;
        g_lp_span_obb = g_lp_prev_obb;
        g_lp_span_tex_u = g_lp_prev_tex_u;
        g_lp_span_tex_us = g_lp_prev_tex_us;
        g_lp_span_ds_c = g_lp_prev_ds_c;
        g_lp_span_ds_us = g_lp_prev_ds_us;
        g_lp_span_mip_c = g_lp_prev_mip_c;
        g_lp_span_mip_sk = g_lp_prev_mip_sk;
        g_lp_span_astc_c = g_lp_prev_astc_c;
        g_lp_span_astc_h = g_lp_prev_astc_h;
        g_lp_span_shd_c = g_lp_prev_shd_c;
        g_lp_span_shd_us = g_lp_prev_shd_us;
    }

    if (g_lp_active) {
        double avg_kb = d_reads ? ((double)d_bytes / ((double)d_reads * 1024.0)) : 0.0;
        LOGI("[LOADPROF] 1s(%s) swap=%u block=%.1fms obb=%.2fMB(r=%llu avg=%.1fKB io=%.1fms seek=%llu open=%llu hit=%llu/%llu) tex=%u(tot=%.1fms ds_cpu=%.1fms ds=%u mip=%u/%u astc=%u/%u) shd=%u(%.1fms) drw=%u",
             src ? src : "?", (unsigned)g_swap_cnt, (double)max_blk_us / 1000.0,
             (double)d_bytes / (1024.0 * 1024.0),
             (unsigned long long)d_reads, avg_kb, (double)d_ious / 1000.0,
             (unsigned long long)d_seeks, (unsigned long long)d_opens,
             (unsigned long long)d_chits, (unsigned long long)(d_chits + d_cmiss),
             (unsigned)d_tex_u, (double)d_tex_us / 1000.0, (double)d_ds_us / 1000.0,
             (unsigned)d_ds_c, (unsigned)d_mip_sk, (unsigned)d_mip_c,
             (unsigned)(cur_astc_h - g_lp_prev_astc_h), (unsigned)(cur_astc_c - g_lp_prev_astc_c),
             (unsigned)d_shd_c, (double)d_shd_us / 1000.0, (unsigned)drw_hint);
        impl_log_flush();

        if (!busy && drw_hint >= 4u) {
            if (++g_lp_idle_wins >= 2) {
                uint64_t span_us = (now > g_lp_span_start_us) ? (now - g_lp_span_start_us) : 0ULL;
                uint64_t sb = (obb.bytes >= g_lp_span_obb.bytes) ? (obb.bytes - g_lp_span_obb.bytes) : 0ULL;
                uint64_t sr = (obb.reads >= g_lp_span_obb.reads) ? (obb.reads - g_lp_span_obb.reads) : 0ULL;
                uint64_t sio = (obb.read_us >= g_lp_span_obb.read_us) ? (obb.read_us - g_lp_span_obb.read_us) : 0ULL;
                uint64_t ss = (obb.seeks >= g_lp_span_obb.seeks) ? (obb.seeks - g_lp_span_obb.seeks) : 0ULL;
                uint64_t so = (obb.opens >= g_lp_span_obb.opens) ? (obb.opens - g_lp_span_obb.opens) : 0ULL;
                uint64_t sch = (obb.cache_hits >= g_lp_span_obb.cache_hits) ? (obb.cache_hits - g_lp_span_obb.cache_hits) : 0ULL;
                uint64_t scm = (obb.cache_misses >= g_lp_span_obb.cache_misses) ? (obb.cache_misses - g_lp_span_obb.cache_misses) : 0ULL;
                double s_avg_kb = sr ? ((double)sb / ((double)sr * 1024.0)) : 0.0;
                LOGI("[LOADPROF] SUMMARY dur=%.1fms swaps=%u->%u obb=%.2fMB(r=%llu avg=%.1fKB io=%.1fms seek=%llu open=%llu hit=%llu/%llu) tex=%u(tot=%.1fms ds_cpu=%.1fms ds=%u mip=%u/%u astc=%u/%u) shd=%u(%.1fms)",
                     (double)span_us / 1000.0, (unsigned)g_lp_span_start_swap, (unsigned)g_swap_cnt,
                     (double)sb / (1024.0 * 1024.0), (unsigned long long)sr, s_avg_kb, (double)sio / 1000.0,
                     (unsigned long long)ss, (unsigned long long)so,
                     (unsigned long long)sch, (unsigned long long)(sch + scm),
                     (unsigned)(cur_tex_u - g_lp_span_tex_u), (double)(cur_tex_us - g_lp_span_tex_us) / 1000.0,
                     (double)(cur_ds_us - g_lp_span_ds_us) / 1000.0,
                     (unsigned)(cur_ds_c - g_lp_span_ds_c),
                     (unsigned)(cur_mip_sk - g_lp_span_mip_sk), (unsigned)(cur_mip_c - g_lp_span_mip_c),
                     (unsigned)(cur_astc_h - g_lp_span_astc_h), (unsigned)(cur_astc_c - g_lp_span_astc_c),
                     (unsigned)(cur_shd_c - g_lp_span_shd_c), (double)(cur_shd_us - g_lp_span_shd_us) / 1000.0);
                impl_log_flush();
                g_lp_active = 0;
                g_lp_idle_wins = 0;
            }
        } else {
            g_lp_idle_wins = 0;
        }
    }

    g_lp_last_us = now;
    g_lp_win_max_block_us = 0;
    g_lp_prev_obb = obb;
    g_lp_prev_tex_u = cur_tex_u;
    g_lp_prev_tex_us = cur_tex_us;
    g_lp_prev_ds_c = cur_ds_c;
    g_lp_prev_ds_us = cur_ds_us;
    g_lp_prev_mip_c = cur_mip_c;
    g_lp_prev_mip_sk = cur_mip_sk;
    g_lp_prev_astc_c = cur_astc_c;
    g_lp_prev_astc_h = cur_astc_h;
    g_lp_prev_shd_c = cur_shd_c;
    g_lp_prev_shd_us = cur_shd_us;
    sceKernelUnlockLwMutex(&g_lp_mtx, 1);
}

static void maybe_draw_blocking_load_overlay(int count_tex);

static void on_obb_io_activity(uint64_t now_us) {
    loadprof_tick(now_us, "obb", 0);
    maybe_draw_blocking_load_overlay(0);
}

static void gl_shim_LinkProgram(GLuint program) {
    diag_op(2, (unsigned)(program), (unsigned)(0));
    uint32_t idx = ++g_prog_link_cnt;
    // Replay all recorded glBindAttribLocation bindings for this program before linking
    for (int i = 0; i < g_pending_attrib_cnt; i++) {
        if (g_pending_attribs[i].prog == program) {
            if (idx <= 5) {
                LOGI("[GL] Replay BindAttribLocation(prog=%u, idx=%u, \"%s\")",
                     program, g_pending_attribs[i].idx, g_pending_attribs[i].name);
            }
            glBindAttribLocation(program, g_pending_attribs[i].idx, g_pending_attribs[i].name);
        }
    }

    uint64_t t0 = sceKernelGetProcessTimeWide();
    glLinkProgram(program);
    uint64_t t1 = sceKernelGetProcessTimeWide();
    uint64_t dt_us = t1 - t0;
    g_shader_link_total_us += dt_us;
    __atomic_add_fetch(&g_lp_shd_cnt, 1u, __ATOMIC_RELAXED);
    __atomic_add_fetch(&g_lp_shd_us, dt_us, __ATOMIC_RELAXED);
    loadprof_tick(t1, "shd", 0);
    int is_miss = (dt_us >= 80000ULL) ? 1 : 0; // >=80ms separates fresh SceShaccCg compile (400-1600ms on Vita) from SD-card GXP cache hit (5-20ms)
    if (is_miss) g_shader_cache_misses++; else g_shader_cache_hits++;

    GLint ok = 0;
    glGetProgramiv(program, GL_LINK_STATUS, &ok);
    if (!ok) {
        char logbuf[512] = {0};
        glGetProgramInfoLog(program, sizeof(logbuf) - 1, NULL, logbuf);
        LOGW("[GL] glLinkProgram #%u (prog=%u) FAILED (%.1fms): %.450s", idx, program, (double)dt_us / 1000.0, logbuf);
    } else {
        if (is_miss || idx <= 12 || (idx % 10) == 0) {
            LOGI("[SHADER] link #%u (prog=%u) dt=%.1fms (%s, hits=%u, misses=%u, total=%.1fms)",
                 idx, program, (double)dt_us / 1000.0, is_miss ? "MISS" : "HIT",
                 g_shader_cache_hits, g_shader_cache_misses, (double)g_shader_link_total_us / 1000.0);
        }
        if (idx <= 6) {
            GLuint shads[4] = {0};
            GLsizei scnt = 0;
            glGetAttachedShaders(program, 4, &scnt, shads);
            LOGI("[GL] glLinkProgram #%u (prog=%u) OK (attached=%d)", idx, program, (int)scnt);
        }
    }

    // Update visible loading/shader progress overlay ONLY on boot or loading transitions (never interrupt active 3D gameplay)
    uint64_t now = sceKernelGetProcessTimeWide();
    if (g_swap_cnt == 0) {
        if (is_miss || idx <= 4 || (now - g_last_shader_ovl_us) >= 150000ULL) {
            VitaOverlaySavedState st;
            capture_overlay_state(&st);
            char detail[96];
            snprintf(detail, sizeof(detail), "SHADERS: %u  (CACHED: %u  COMPILED: %u)",
                     (unsigned)idx, (unsigned)g_shader_cache_hits, (unsigned)g_shader_cache_misses);
            float p = 0.84f + 0.14f * ((float)(idx < 8 ? idx : 8) / 8.0f);
            draw_boot_screen(p, "COMPILING SHADERS", detail, &st);
            g_last_shader_ovl_us = now;
        }
    } else if (g_cfg_loading_overlay && (g_load_ui_active || g_last_frame_draws < 20u) && is_miss &&
               (now - g_last_shader_ovl_us) >= 250000ULL) {
        VitaOverlaySavedState st;
        capture_overlay_state(&st);
        vita_overlay_draw_shader_banner(idx, g_shader_cache_hits, g_shader_cache_misses,
                                        (uint32_t)(dt_us / 1000ULL), 1, &st);
        g_last_shader_ovl_us = now;
    }
}

#define GL_COPY_READ_BUFFER_ES3  0x8F36
#define GL_COPY_WRITE_BUFFER_ES3 0x8F37

#define MAX_TRACKED_ATTRIBS 16
static GLuint g_bound_array_buf = 0;
static GLuint g_bound_ebo = 0;
static GLuint g_bound_copy_read_buf = 0;
static GLuint g_bound_copy_write_buf = 0;
static GLuint g_bound_vao = 0;
static uint32_t g_attrib_en_mask = 0;
static uint32_t g_attrib_zero_vbo_mask = 0xFFFFu; // bit a == 1 iff g_attrib_vbo[a] == 0 (O(1) all_vbo check)
static uint32_t g_attrib_rebased_dirty = 0;       // bit a == 1 iff attrib a holds rebased offset (lazy restore)
static GLuint g_attrib_vbo[MAX_TRACKED_ATTRIBS];
static GLint g_attrib_size[MAX_TRACKED_ATTRIBS];
static GLenum g_attrib_type[MAX_TRACKED_ATTRIBS];
static GLboolean g_attrib_norm[MAX_TRACKED_ATTRIBS];
static GLsizei g_attrib_stride[MAX_TRACKED_ATTRIBS];
static GLsizei g_attrib_eff_stride[MAX_TRACKED_ATTRIBS];
static uintptr_t g_attrib_off[MAX_TRACKED_ATTRIBS];
static uintptr_t g_attrib_rebased_off[MAX_TRACKED_ATTRIBS];
static uint32_t g_rebased_draws = 0;
static uint32_t g_rebase_cache_hits = 0;
static uint32_t g_rebase_cache_misses = 0;
static uint32_t g_rebase_dyn_skips = 0;

// Static EBO rebase cache (eliminates per-frame CPU index scans & circular-pool uploads on Cortex-A9;
// 1024 slots / 4096 EBOs / 4 MB budget + tombstone slot reclamation & streaming EBO separation)
#define EBO_GEN_SLOTS        4096
#define REBASE_CACHE_SLOTS   1024
#define REBASE_EBO_BUDGET_B  (4u * 1024u * 1024u)
#define EBO_TOMBSTONE        0xFFFFFFFFu

typedef struct {
    GLuint   ebo;
    uint32_t gen;
    uint16_t cached_cnt; // active entries in g_rebase_cache for this EBO
    uint8_t  is_dynamic; // 1 = streaming/dynamic low-index EBO (skip readback & cache)
    uint8_t  is_streaming; // 1 = non-STATIC_DRAW or updated >=4 times (never pollute static cache)
    uint8_t  seen_high;  // 1 = ever observed imin >= 64 on this EBO
} EboGenRec;

typedef struct {
    uint8_t   valid;
    GLuint    ebo;
    uint32_t  gen;
    uintptr_t offset;
    GLsizei   count;
    uint16_t  imin;
    GLuint    rebased_ebo;
    uint32_t  bytes;
    uint32_t  last_use;
} EboRebaseRec;

static EboGenRec    g_ebo_gen[EBO_GEN_SLOTS];
static EboRebaseRec g_rebase_cache[REBASE_CACHE_SLOTS];
static uint32_t     g_rebase_lru_tick  = 0;
static uint32_t     g_rebase_ebo_bytes = 0;

// Bounded diagnostic history: collisions are reported as new keys, never as facts.
#define REBASE_HISTORY_SLOTS 2048
typedef struct { GLuint ebo; uintptr_t off; GLsizei count; uint32_t gen; uint8_t reason; } RebaseHistory;
typedef struct { GLuint ebo; uintptr_t off; GLsizei count; uint32_t misses; } RebaseOffender;
static RebaseHistory g_rebase_history[REBASE_HISTORY_SLOTS];
static RebaseOffender g_rebase_offenders[16];
static uint32_t g_rebase_reasons[5]; // new, eviction, generation, streaming, cached without GPU EBO
static uint32_t rebase_history_index(GLuint ebo, uintptr_t off, GLsizei count) {
    return (ebo * 2654435761u ^ (uint32_t)(off * 40503u) ^ (uint32_t)count * 2246822519u) & (REBASE_HISTORY_SLOTS - 1u);
}
static void rebase_history_remember(const EboRebaseRec *e, uint8_t reason) {
    RebaseHistory *h = &g_rebase_history[rebase_history_index(e->ebo, e->offset, e->count)];
    h->ebo = e->ebo; h->off = e->offset; h->count = e->count; h->gen = e->gen; h->reason = reason;
}
static void rebase_record_miss(GLuint ebo, uintptr_t off, GLsizei count, uint32_t gen, int streaming, int no_gpu) {
    RebaseHistory *h = &g_rebase_history[rebase_history_index(ebo, off, count)];
    unsigned reason = 0;
    if (streaming) reason = 3;
    else if (no_gpu) reason = 4;
    else if (h->ebo == ebo && h->off == off && h->count == count) {
        if (h->gen != gen || h->reason == 2) reason = 2;
        else if (h->reason == 1) reason = 1;
    }
    g_rebase_reasons[reason]++;
    // Space-saving heavy-hitter estimate, bounded regardless of draw count.
    int slot = 0;
    for (int i = 0; i < 16; i++) {
        RebaseOffender *o = &g_rebase_offenders[i];
        if (o->misses && o->ebo == ebo && o->off == off && o->count == count) { o->misses++; return; }
        if (o->misses < g_rebase_offenders[slot].misses) slot = i;
    }
    RebaseOffender *o = &g_rebase_offenders[slot];
    o->ebo = ebo; o->off = off; o->count = count; o->misses++;
}


static EboGenRec *ebo_find_or_add(GLuint ebo) {
    if (!ebo || ebo == EBO_TOMBSTONE) return NULL;
    uint32_t h = (ebo * 2654435761u) & (EBO_GEN_SLOTS - 1u);
    int first_tomb = -1;
    for (int p = 0; p < 32; p++) {
        uint32_t idx = (h + (uint32_t)p) & (EBO_GEN_SLOTS - 1u);
        if (g_ebo_gen[idx].ebo == ebo) return &g_ebo_gen[idx];
        if (g_ebo_gen[idx].ebo == EBO_TOMBSTONE) {
            if (first_tomb < 0) first_tomb = (int)idx;
            continue;
        }
        if (g_ebo_gen[idx].ebo == 0) {
            uint32_t slot = (first_tomb >= 0) ? (uint32_t)first_tomb : idx;
            g_ebo_gen[slot].ebo = ebo;
            g_ebo_gen[slot].gen = 1;
            g_ebo_gen[slot].cached_cnt = 0;
            g_ebo_gen[slot].is_dynamic = 0;
            g_ebo_gen[slot].is_streaming = 0;
            g_ebo_gen[slot].seen_high = 0;
            return &g_ebo_gen[slot];
        }
    }
    if (first_tomb >= 0) {
        g_ebo_gen[first_tomb].ebo = ebo;
        g_ebo_gen[first_tomb].gen = 1;
        g_ebo_gen[first_tomb].cached_cnt = 0;
        g_ebo_gen[first_tomb].is_dynamic = 0;
        g_ebo_gen[first_tomb].is_streaming = 0;
        g_ebo_gen[first_tomb].seen_high = 0;
        return &g_ebo_gen[first_tomb];
    }
    return NULL;
}

static EboGenRec *ebo_find(GLuint ebo) {
    if (!ebo || ebo == EBO_TOMBSTONE) return NULL;
    uint32_t h = (ebo * 2654435761u) & (EBO_GEN_SLOTS - 1u);
    for (int p = 0; p < 32; p++) {
        uint32_t idx = (h + (uint32_t)p) & (EBO_GEN_SLOTS - 1u);
        if (g_ebo_gen[idx].ebo == ebo) return &g_ebo_gen[idx];
        if (g_ebo_gen[idx].ebo == 0) return NULL;
    }
    return NULL;
}

static void ebo_invalidate(GLuint ebo, int is_delete, GLenum usage_hint, int only_if_tracked) {
    if (!ebo || ebo == EBO_TOMBSTONE) return;
    EboGenRec *rec = (is_delete || only_if_tracked) ? ebo_find(ebo) : ebo_find_or_add(ebo);
    uint16_t had_cached = 0;
    if (rec) {
        had_cached = rec->cached_cnt;
        rec->gen++;
        if (rec->gen == 0) rec->gen = 1;
        if (is_delete) {
            rec->ebo = EBO_TOMBSTONE;
            rec->gen = 0;
            rec->is_dynamic = 0;
            rec->is_streaming = 0;
            rec->seen_high = 0;
        } else {
            if ((usage_hint != 0 && usage_hint != GL_STATIC_DRAW) || rec->gen >= 4u) {
                rec->is_streaming = 1;
            }
            if (rec->is_streaming && !rec->seen_high) {
                rec->is_dynamic = 1;
            }
        }
        rec->cached_cnt = 0;
    }
    if (!had_cached) return;
    for (int i = 0; i < REBASE_CACHE_SLOTS; i++) {
        if (g_rebase_cache[i].valid && g_rebase_cache[i].ebo == ebo) {
            rebase_history_remember(&g_rebase_cache[i], 2);
            if (g_rebase_cache[i].rebased_ebo) {
                glDeleteBuffers(1, &g_rebase_cache[i].rebased_ebo);
                if (g_rebase_ebo_bytes >= g_rebase_cache[i].bytes) {
                    g_rebase_ebo_bytes -= g_rebase_cache[i].bytes;
                } else {
                    g_rebase_ebo_bytes = 0;
                }
            }
            g_rebase_cache[i].valid = 0;
            g_rebase_cache[i].rebased_ebo = 0;
            g_rebase_cache[i].bytes = 0;
        }
    }
}

static int is_copy_buf_target(GLenum target) {
    return target == GL_COPY_READ_BUFFER_ES3 || target == GL_COPY_WRITE_BUFFER_ES3;
}

static GLuint get_copy_buf(GLenum target) {
    return (target == GL_COPY_READ_BUFFER_ES3) ? g_bound_copy_read_buf : g_bound_copy_write_buf;
}

static void ebo_gen_rehash_if_needed(unsigned tombstones) {
    if (tombstones < (EBO_GEN_SLOTS / 4u)) return;
    EboGenRec *tmp = (EboGenRec *)malloc(sizeof(g_ebo_gen));
    if (!tmp) return;
    memcpy(tmp, g_ebo_gen, sizeof(g_ebo_gen));
    memset(g_ebo_gen, 0, sizeof(g_ebo_gen));
    unsigned kept = 0;
    for (int i = 0; i < EBO_GEN_SLOTS; i++) {
        GLuint ebo = tmp[i].ebo;
        if (!ebo || ebo == EBO_TOMBSTONE) continue;
        uint32_t h = (ebo * 2654435761u) & (EBO_GEN_SLOTS - 1u);
        for (int p = 0; p < EBO_GEN_SLOTS; p++) {
            uint32_t idx = (h + (uint32_t)p) & (EBO_GEN_SLOTS - 1u);
            if (g_ebo_gen[idx].ebo == 0) {
                g_ebo_gen[idx] = tmp[i];
                kept++;
                break;
            }
        }
    }
    free(tmp);
    LOGI("[REBASE] Rehashed g_ebo_gen: cleared %u tombstones (kept %u live EBOs)", tombstones, kept);
}

// Per-buffer monotonic ring-write tracker for gl_shim_MapBufferRange (L3/L4):
// Unity appends dynamic UI/particle/batch data monotonically into 256 KB ring VBO/EBOs.
// Only orphan when the ring wraps (offset == 0 or offset < max_end), using INVALIDATE_BUFFER_BIT
// at offset == 0 to skip vitaGL's full-buffer vgl_memcpy and cut vgl_ram churn by >10x.
#define BUF_RING_SLOTS 512
typedef struct {
    GLuint   buf;
    GLintptr max_end;
} BufRingRec;
static BufRingRec g_buf_ring[BUF_RING_SLOTS];
static uint32_t   g_buf_ring_overflows = 0;

// M8 P6: Live GPU VRAM tracker (buffers + textures by category) for exact per-scene diagnostics
#define VRAM_BUF_SLOTS 2048
typedef struct {
    GLuint   buf;
    uint32_t bytes;
} VramBufRec;
static VramBufRec g_vram_bufs[VRAM_BUF_SLOTS];
static uint64_t   g_vram_buf_bytes = 0;

static void vram_buf_set(GLuint buf, uint32_t bytes) {
    if (!buf) return;
    uint32_t h = (buf * 2654435761u) & (VRAM_BUF_SLOTS - 1u);
    int free_idx = -1;
    for (int p = 0; p < 32; p++) {
        uint32_t idx = (h + (uint32_t)p) & (VRAM_BUF_SLOTS - 1u);
        if (g_vram_bufs[idx].buf == buf) {
            if (g_vram_buf_bytes >= g_vram_bufs[idx].bytes) g_vram_buf_bytes -= g_vram_bufs[idx].bytes;
            else g_vram_buf_bytes = 0;
            g_vram_bufs[idx].bytes = bytes;
            g_vram_buf_bytes += bytes;
            return;
        }
        if (g_vram_bufs[idx].buf == 0 && free_idx < 0) free_idx = (int)idx;
    }
    if (free_idx >= 0) {
        g_vram_bufs[free_idx].buf = buf;
        g_vram_bufs[free_idx].bytes = bytes;
        g_vram_buf_bytes += bytes;
    }
}

static void vram_buf_del(GLuint buf) {
    if (!buf) return;
    uint32_t h = (buf * 2654435761u) & (VRAM_BUF_SLOTS - 1u);
    for (int p = 0; p < 32; p++) {
        uint32_t idx = (h + (uint32_t)p) & (VRAM_BUF_SLOTS - 1u);
        if (g_vram_bufs[idx].buf == buf) {
            if (g_vram_buf_bytes >= g_vram_bufs[idx].bytes) g_vram_buf_bytes -= g_vram_bufs[idx].bytes;
            else g_vram_buf_bytes = 0;
            g_vram_bufs[idx].buf = 0;
            g_vram_bufs[idx].bytes = 0;
            return;
        }
    }
}

static BufRingRec *buf_ring_find_or_add(GLuint buf) {
    if (!buf) return NULL;
    uint32_t h = (buf * 2654435761u) & (BUF_RING_SLOTS - 1u);
    int free_idx = -1;
    for (int p = 0; p < 16; p++) {
        uint32_t idx = (h + (uint32_t)p) & (BUF_RING_SLOTS - 1u);
        if (g_buf_ring[idx].buf == buf) return &g_buf_ring[idx];
        if (!g_buf_ring[idx].buf && free_idx < 0) free_idx = (int)idx;
    }
    if (free_idx < 0) {
        g_buf_ring_overflows++;
        if (g_cfg_ring_safe_overflow) return NULL;
    }
    uint32_t slot = free_idx >= 0 ? (uint32_t)free_idx : h;
    g_buf_ring[slot].buf = buf;
    g_buf_ring[slot].max_end = 0;
    return &g_buf_ring[slot];
}

static void buf_ring_reset(GLuint buf) {
    if (!buf) return;
    uint32_t h = (buf * 2654435761u) & (BUF_RING_SLOTS - 1u);
    for (int p = 0; p < 16; p++) {
        uint32_t idx = (h + (uint32_t)p) & (BUF_RING_SLOTS - 1u);
        if (g_buf_ring[idx].buf == buf) {
            g_buf_ring[idx].max_end = 0;
            return;
        }
    }
}

static void buf_ring_delete(GLuint buf) {
    if (!buf) return;
    uint32_t h = (buf * 2654435761u) & (BUF_RING_SLOTS - 1u);
    for (int p = 0; p < 16; p++) {
        uint32_t idx = (h + (uint32_t)p) & (BUF_RING_SLOTS - 1u);
        if (g_buf_ring[idx].buf == buf) {
            g_buf_ring[idx].buf = 0;
            g_buf_ring[idx].max_end = 0;
            return;
        }
    }
}

static void gl_shim_DeleteBuffers(GLsizei n, const GLuint *bufs) {
    if (bufs) {
        for (GLsizei i = 0; i < n; i++) {
            ebo_invalidate(bufs[i], 1, 0, 0);
            buf_ring_delete(bufs[i]);
            vram_buf_del(bufs[i]);
            if (bufs[i] == g_bound_array_buf) g_bound_array_buf = 0;
            if (bufs[i] == g_bound_ebo) g_bound_ebo = 0;
            if (bufs[i] == g_bound_copy_read_buf) g_bound_copy_read_buf = 0;
            if (bufs[i] == g_bound_copy_write_buf) g_bound_copy_write_buf = 0;
            for (int a = 0; a < MAX_TRACKED_ATTRIBS; a++) {
                if (g_attrib_vbo[a] == bufs[i]) {
                    g_attrib_vbo[a] = 0;
                    g_attrib_zero_vbo_mask |= (1u << a);
                    g_attrib_rebased_dirty &= ~(1u << a);
                }
            }
        }
    }
    glDeleteBuffers(n, bufs);
}

static void gl_shim_BindBuffer(GLenum target, GLuint buf) {
    if (target == GL_COPY_WRITE_BUFFER_ES3) {
        g_bound_copy_write_buf = buf;
        return;
    }
    if (target == GL_COPY_READ_BUFFER_ES3) {
        g_bound_copy_read_buf = buf;
        return;
    }
    if (target == GL_ARRAY_BUFFER) {
        g_bound_array_buf = buf;
    } else if (target == GL_ELEMENT_ARRAY_BUFFER && g_bound_vao == 0) {
        g_bound_ebo = buf;
    }
    glBindBuffer(target, buf);
}

static void gl_shim_BufferData(GLenum target, GLsizeiptr size, const void *data, GLenum usage) {
    diag_op(3, (unsigned)(target), (unsigned)(size));
    if (g_swap_cnt == 60 && data && size >= 96 && size <= 1024) {
        static int d60 = 0;
        if (++d60 <= 2) {
            const uint8_t *b = (const uint8_t *)data;
            LOGI("[GL@60] BufferData sz=%d v0: pos=(%.1f,%.1f,%.1f) col=(%u,%u,%u,%u) uv=(%.2f,%.2f)",
                 (int)size,
                 *(const float *)(b+0), *(const float *)(b+4), *(const float *)(b+8),
                 b[12], b[13], b[14], b[15],
                 *(const float *)(b+16), *(const float *)(b+20));
            LOGI("[GL@60]   v2: pos=(%.1f,%.1f,%.1f) col=(%u,%u,%u,%u) uv=(%.2f,%.2f)",
                 *(const float *)(b+48), *(const float *)(b+52), *(const float *)(b+56),
                 b[60], b[61], b[62], b[63],
                 *(const float *)(b+64), *(const float *)(b+68));
        }
    }
    if (is_copy_buf_target(target)) {
        GLuint cb = get_copy_buf(target);
        ebo_invalidate(cb, 0, usage, 1);
        buf_ring_reset(cb);
        vram_buf_set(cb, (size > 0) ? (uint32_t)size : 0u);
        glBindBuffer(GL_ARRAY_BUFFER, cb);
        glBufferData(GL_ARRAY_BUFFER, size, data, usage);
        glBindBuffer(GL_ARRAY_BUFFER, g_bound_array_buf);
        return;
    }
    if (target == GL_ARRAY_BUFFER && g_bound_array_buf) {
        buf_ring_reset(g_bound_array_buf);
        vram_buf_set(g_bound_array_buf, (size > 0) ? (uint32_t)size : 0u);
    }
    if (target == GL_ELEMENT_ARRAY_BUFFER && g_bound_ebo) {
        ebo_invalidate(g_bound_ebo, 0, usage, 0);
        buf_ring_reset(g_bound_ebo);
        vram_buf_set(g_bound_ebo, (size > 0) ? (uint32_t)size : 0u);
    }
    glBufferData(target, size, data, usage);
}

static void gl_shim_BufferSubData(GLenum target, GLintptr offset, GLsizeiptr size, const void *data) {
    diag_op(3,(unsigned)(target),(unsigned)(size));
    if (is_copy_buf_target(target)) {
        GLuint cb = get_copy_buf(target);
        ebo_invalidate(cb, 0, 0, 1);
        glBindBuffer(GL_ARRAY_BUFFER, cb);
        glBufferSubData(GL_ARRAY_BUFFER, offset, size, data);
        glBindBuffer(GL_ARRAY_BUFFER, g_bound_array_buf);
        return;
    }
    if (target == GL_ELEMENT_ARRAY_BUFFER && g_bound_ebo) ebo_invalidate(g_bound_ebo, 0, 0, 0);
    glBufferSubData(target, offset, size, data);
}

static void *gl_shim_MapBufferRange(GLenum target, GLintptr offset, GLsizeiptr length, GLbitfield access) {
    diag_op(4, (unsigned)(target), (unsigned)(length));
    GLuint active_buf = 0;
    if (is_copy_buf_target(target)) active_buf = get_copy_buf(target);
    else if (target == GL_ARRAY_BUFFER) active_buf = g_bound_array_buf;
    else if (target == GL_ELEMENT_ARRAY_BUFFER) active_buf = g_bound_ebo;

    // vitaGL keeps up to FRAME_PURGE_FREQ (4) frames in flight. Orphan a ring VBO/EBO ONLY when
    // the write wraps or overlaps a previously written range (offset == 0 or offset < max_end).
    // Monotonic ring appends (offset >= max_end) write into untouched tail space with zero realloc/memcpy.
    if ((access & 0x0002u /* GL_MAP_WRITE_BIT */) && !(access & 0x0001u /* GL_MAP_READ_BIT */)) {
        BufRingRec *rr = buf_ring_find_or_add(active_buf);
        int explicit_inv_buf = (access & 0x0008u /* GL_MAP_INVALIDATE_BUFFER_BIT */) != 0;
        int wrapped = (!rr) || (offset == 0 && rr->max_end > 0) || (offset < rr->max_end);

        access &= ~0x0020u; // strip GL_MAP_UNSYNCHRONIZED_BIT
        if (explicit_inv_buf || (wrapped && offset == 0)) {
            // Whole-buffer orphan: INVALIDATE_BUFFER_BIT skips vitaGL's full-buffer vgl_memcpy!
            access = (access & ~0x0004u) | 0x0008u;
            if (rr) rr->max_end = offset + length;
        } else if (wrapped) {
            // Partial overwrite inside active ring: orphan & preserve prefix safely
            access |= 0x0004u;
            if (rr) rr->max_end = offset + length;
        } else {
            // Monotonic append into untouched ring tail: keep current buffer without reallocating
            access &= ~(0x0004u | 0x0008u);
            if (rr && offset + length > rr->max_end) rr->max_end = offset + length;
        }
    }
    if (access & 0x0002u) {
        if (is_copy_buf_target(target)) ebo_invalidate(get_copy_buf(target), 0, 0, 1);
        else if (target == GL_ELEMENT_ARRAY_BUFFER && g_bound_ebo) ebo_invalidate(g_bound_ebo, 0, 0, 0);
    }
    if (is_copy_buf_target(target)) {
        glBindBuffer(GL_ARRAY_BUFFER, get_copy_buf(target));
        void *p = glMapBufferRange(GL_ARRAY_BUFFER, offset, length, access);
        glBindBuffer(GL_ARRAY_BUFFER, g_bound_array_buf);
        return p;
    }
    return glMapBufferRange(target, offset, length, access);
}

static void *gl_shim_MapBuffer(GLenum target, GLbitfield access) {
    diag_op(4,(unsigned)(target),(unsigned)(access));
    GLenum real_target = is_copy_buf_target(target) ? GL_ARRAY_BUFFER : target;
    if (access != 0x88B8 /* GL_READ_ONLY */) {
        if (is_copy_buf_target(target)) ebo_invalidate(get_copy_buf(target), 0, 0, 1);
        else if (target == GL_ELEMENT_ARRAY_BUFFER && g_bound_ebo) ebo_invalidate(g_bound_ebo, 0, 0, 0);
    }
    if (is_copy_buf_target(target)) {
        glBindBuffer(GL_ARRAY_BUFFER, get_copy_buf(target));
    }
    void *p = NULL;
    if (access == 0x88B9 /* GL_WRITE_ONLY */) {
        GLint bsz = 0;
        glGetBufferParameteriv(real_target, GL_BUFFER_SIZE, &bsz);
        if (bsz > 0) {
            p = glMapBufferRange(real_target, 0, bsz, 0x0002u /* WRITE */ | 0x0008u /* INVALIDATE_BUFFER */);
        }
    }
    if (!p) {
        p = glMapBuffer(real_target, access);
    }
    if (is_copy_buf_target(target)) {
        glBindBuffer(GL_ARRAY_BUFFER, g_bound_array_buf);
    }
    return p;
}

static GLboolean gl_shim_UnmapBuffer(GLenum target) {
    if (is_copy_buf_target(target)) {
        glBindBuffer(GL_ARRAY_BUFFER, get_copy_buf(target));
        GLboolean r = glUnmapBuffer(GL_ARRAY_BUFFER);
        glBindBuffer(GL_ARRAY_BUFFER, g_bound_array_buf);
        return r;
    }
    return glUnmapBuffer(target);
}

static void gl_shim_FlushMappedBufferRange(GLenum target, GLintptr offset, GLsizeiptr length) {
    if (is_copy_buf_target(target)) {
        glBindBuffer(GL_ARRAY_BUFFER, get_copy_buf(target));
        glFlushMappedBufferRange(GL_ARRAY_BUFFER, offset, length);
        glBindBuffer(GL_ARRAY_BUFFER, g_bound_array_buf);
        return;
    }
    glFlushMappedBufferRange(target, offset, length);
}

static void gl_shim_GetBufferParameteriv(GLenum target, GLenum pname, GLint *params) {
    if (is_copy_buf_target(target)) {
        glBindBuffer(GL_ARRAY_BUFFER, get_copy_buf(target));
        glGetBufferParameteriv(GL_ARRAY_BUFFER, pname, params);
        glBindBuffer(GL_ARRAY_BUFFER, g_bound_array_buf);
        return;
    }
    glGetBufferParameteriv(target, pname, params);
}

static GLuint resolve_buf_for_target(GLenum target) {
    if (target == GL_COPY_READ_BUFFER_ES3)  return g_bound_copy_read_buf;
    if (target == GL_COPY_WRITE_BUFFER_ES3) return g_bound_copy_write_buf;
    if (target == GL_ARRAY_BUFFER)          return g_bound_array_buf;
    GLint b = 0;
    if (target == GL_ELEMENT_ARRAY_BUFFER) {
        glGetIntegerv(GL_ELEMENT_ARRAY_BUFFER_BINDING, &b);
        return (GLuint)b;
    }
    return 0;
}

static void gl_shim_CopyBufferSubData(GLenum rt, GLenum wt, GLintptr ro, GLintptr wo, GLsizeiptr sz) {
    static int copy_logs = 0;
    if (++copy_logs <= 10) {
        LOGI("[GL] CopyBufferSubData(rt=0x%x wt=0x%x ro=%ld wo=%ld sz=%ld)",
             rt, wt, (long)ro, (long)wo, (long)sz);
    }
    if (sz <= 0) return;
    GLuint rbuf = resolve_buf_for_target(rt);
    GLuint wbuf = resolve_buf_for_target(wt);
    if (!rbuf || !wbuf) return;
    void *tmp = malloc((size_t)sz);
    if (!tmp) return;
    glBindBuffer(GL_ARRAY_BUFFER, rbuf);
    void *src = glMapBufferRange(GL_ARRAY_BUFFER, ro, sz, GL_MAP_READ_BIT);
    if (src) {
        memcpy(tmp, src, (size_t)sz);
        glUnmapBuffer(GL_ARRAY_BUFFER);
        ebo_invalidate(wbuf, 0, 0, 1);
        glBindBuffer(GL_ARRAY_BUFFER, wbuf);
        glBufferSubData(GL_ARRAY_BUFFER, wo, sz, tmp);
    }
    glBindBuffer(GL_ARRAY_BUFFER, g_bound_array_buf);
    free(tmp);
}

#define MAX_TRACKED_TEX 4096
#define MAX_TEX_DIM_CAP (g_cfg_max_tex_dim)
#define MAX_TEX_UNITS   32
static GLenum   g_tex_swizzle[MAX_TRACKED_TEX][4];
static uint8_t  g_tex_swizzle_inited[MAX_TRACKED_TEX];
static uint8_t  g_tex_downscaled[MAX_TRACKED_TEX];
static uint8_t  g_tex_mip_levels[MAX_TRACKED_TEX];
static uint8_t  g_tex_is_rgb565[MAX_TRACKED_TEX];
static uint8_t  g_tex_no_mips[MAX_TRACKED_TEX];
static uint8_t  g_tex_is_depth_dummy[MAX_TRACKED_TEX];
static uint8_t  g_tex_is_astc[MAX_TRACKED_TEX];
static uint8_t  g_tex_vita3k_dirty[MAX_TRACKED_TEX];
static uint16_t g_tex_orig_w[MAX_TRACKED_TEX];
static uint16_t g_tex_orig_h[MAX_TRACKED_TEX];
// M8 P6: per-texture VRAM accounting
enum {
    TEXK_NONE = 0,
    TEXK_2D   = 1,
    TEXK_DS   = 2,
    TEXK_MIP  = 3,
    TEXK_CUBE = 4,
    TEXK_COMP = 5,
    TEXK_RT   = 6,
    TEXK_VID  = 7,
    TEXK_MAX  = 8
};
static uint32_t g_tex_vram_bytes[MAX_TRACKED_TEX];
static uint16_t g_tex_cur_w[MAX_TRACKED_TEX];
static uint16_t g_tex_cur_h[MAX_TRACKED_TEX];
static uint16_t g_tex_ifmt[MAX_TRACKED_TEX];
static uint8_t  g_tex_kind[MAX_TRACKED_TEX];
static uint8_t  g_tex_cur_lvls[MAX_TRACKED_TEX];
static uint64_t g_vram_kind_bytes[TEXK_MAX];
static uint32_t g_vram_kind_cnt[TEXK_MAX];
static uint32_t g_bound_tex_cube_units[MAX_TEX_UNITS];
#define g_bound_tex_cube (g_bound_tex_cube_units[g_active_tex_unit])

static uint32_t vram_next_po2(uint32_t v) {
    if (v <= 1u) return 1u;
    uint32_t p = 1u;
    while (p < v && p < 4096u) p <<= 1;
    return p;
}

static uint32_t vram_est_tex_bytes(GLsizei w, GLsizei h, uint32_t bpp, int has_mips, int is_cube) {
    if (w <= 0 || h <= 0) return 0;
    uint32_t aw = ((uint32_t)w + 7u) & ~7u;
    uint32_t sz;
    if (has_mips) {
        uint32_t pw = vram_next_po2((uint32_t)w);
        uint32_t ph = vram_next_po2((uint32_t)h);
        sz = 0;
        while (pw > 1u && ph > 1u) {
            sz += (pw < 8u ? 8u : pw) * ph * bpp;
            pw >>= 1; ph >>= 1;
        }
        sz += (pw < 8u ? 8u : pw) * ph * bpp;
    } else {
        sz = aw * (uint32_t)h * bpp;
    }
    if (is_cube) sz *= 6u;
    return sz;
}

static void vram_tex_set(GLuint tex, uint8_t kind, GLsizei w, GLsizei h, uint8_t lvls, GLenum ifmt, uint32_t bytes) {
    if (tex == 0 || tex >= MAX_TRACKED_TEX) return;
    uint8_t old_k = g_tex_kind[tex];
    uint32_t old_b = g_tex_vram_bytes[tex];
    if (old_k < TEXK_MAX) {
        if (g_vram_kind_bytes[old_k] >= old_b) g_vram_kind_bytes[old_k] -= old_b;
        else g_vram_kind_bytes[old_k] = 0;
        if (old_k != TEXK_NONE && g_vram_kind_cnt[old_k] > 0) g_vram_kind_cnt[old_k]--;
    }
    g_tex_kind[tex] = kind;
    g_tex_vram_bytes[tex] = bytes;
    g_tex_cur_w[tex] = (w > 0 && w < 65536) ? (uint16_t)w : 0;
    g_tex_cur_h[tex] = (h > 0 && h < 65536) ? (uint16_t)h : 0;
    g_tex_cur_lvls[tex] = lvls;
    g_tex_ifmt[tex] = (uint16_t)(ifmt & 0xFFFFu);
    if (kind < TEXK_MAX) {
        g_vram_kind_bytes[kind] += bytes;
        if (kind != TEXK_NONE) {
            g_vram_kind_cnt[kind]++;
            if (g_is_vita3k) g_tex_vita3k_dirty[tex] = 1;
        }
    }
}

static void vram_log_breakdown(const char *tag, uint32_t vgl_vram_mb, uint32_t vgl_ram_mb) {
    uint64_t tex_tot = 0;
    for (int k = 1; k < TEXK_MAX; k++) tex_tot += g_vram_kind_bytes[k];
    LOGI("[VRAM] %s vgl_vram=%uMB vgl_ram=%uMB | tracked=%.1fMB (2d=%.1fMB/%u ds=%.1fMB/%u mip=%.1fMB/%u cube=%.1fMB/%u comp=%.1fMB/%u rt=%.1fMB/%u vid=%.1fMB/%u buf=%.1fMB)",
         tag ? tag : "snap", vgl_vram_mb, vgl_ram_mb,
         (double)(tex_tot + g_vram_buf_bytes) / (1024.0 * 1024.0),
         (double)g_vram_kind_bytes[TEXK_2D]   / (1024.0 * 1024.0), g_vram_kind_cnt[TEXK_2D],
         (double)g_vram_kind_bytes[TEXK_DS]   / (1024.0 * 1024.0), g_vram_kind_cnt[TEXK_DS],
         (double)g_vram_kind_bytes[TEXK_MIP]  / (1024.0 * 1024.0), g_vram_kind_cnt[TEXK_MIP],
         (double)g_vram_kind_bytes[TEXK_CUBE] / (1024.0 * 1024.0), g_vram_kind_cnt[TEXK_CUBE],
         (double)g_vram_kind_bytes[TEXK_COMP] / (1024.0 * 1024.0), g_vram_kind_cnt[TEXK_COMP],
         (double)g_vram_kind_bytes[TEXK_RT]   / (1024.0 * 1024.0), g_vram_kind_cnt[TEXK_RT],
         (double)g_vram_kind_bytes[TEXK_VID]  / (1024.0 * 1024.0), g_vram_kind_cnt[TEXK_VID],
         (double)g_vram_buf_bytes             / (1024.0 * 1024.0));
    // Log top 8 largest live textures
    uint32_t top_id[8] = {0};
    uint32_t top_sz[8] = {0};
    for (uint32_t t = 1; t < MAX_TRACKED_TEX; t++) {
        uint32_t b = g_tex_vram_bytes[t];
        if (b < 256u * 1024u) continue;
        for (int j = 0; j < 8; j++) {
            if (b > top_sz[j]) {
                for (int s = 7; s > j; s--) { top_sz[s] = top_sz[s-1]; top_id[s] = top_id[s-1]; }
                top_sz[j] = b; top_id[j] = t;
                break;
            }
        }
    }
    if (top_id[0]) {
        static const char *kn[TEXK_MAX] = {"none","2d","ds","mip","cube","comp","rt","vid"};
        char line[512];
        int pos = snprintf(line, sizeof(line), "[VRAM-TOP]");
        for (int j = 0; j < 8 && top_id[j]; j++) {
            uint32_t t = top_id[j];
            pos += snprintf(line + pos, sizeof(line) - (size_t)pos, " t%u(%s,%ux%u,m%u,0x%x,%uKB)",
                            t, kn[g_tex_kind[t] < TEXK_MAX ? g_tex_kind[t] : 0],
                            g_tex_cur_w[t], g_tex_cur_h[t], g_tex_cur_lvls[t],
                            g_tex_ifmt[t], top_sz[j] / 1024u);
            if (pos >= (int)sizeof(line) - 64) break;
        }
        LOGI("%s", line);
    }
    // Log top 4 largest live GPU buffers to attribute buf VRAM growth (e.g. L04S03 22 MB)
    GLuint top_bid[4] = {0};
    uint32_t top_bsz[4] = {0};
    unsigned live_bufs = 0;
    for (int i = 0; i < VRAM_BUF_SLOTS; i++) {
        if (!g_vram_bufs[i].buf) continue;
        live_bufs++;
        uint32_t b = g_vram_bufs[i].bytes;
        if (b < 64u * 1024u) continue;
        for (int j = 0; j < 4; j++) {
            if (b > top_bsz[j]) {
                for (int s = 3; s > j; s--) { top_bsz[s] = top_bsz[s - 1]; top_bid[s] = top_bid[s - 1]; }
                top_bsz[j] = b; top_bid[j] = g_vram_bufs[i].buf;
                break;
            }
        }
    }
    if (top_bid[0]) {
        LOGI("[BUF-TOP] live=%u total=%uKB ring_ovf=%u top=b%u(%uKB),b%u(%uKB),b%u(%uKB),b%u(%uKB)",
             live_bufs, (unsigned)(g_vram_buf_bytes / 1024ULL), g_buf_ring_overflows,
             top_bid[0], top_bsz[0] / 1024u, top_bid[1], top_bsz[1] / 1024u,
             top_bid[2], top_bsz[2] / 1024u, top_bid[3], top_bsz[3] / 1024u);
    }
}
#ifdef IMPL_TEST_HARNESS
void egl_shim_log_vram_snap(const char *tag) {
    uint32_t vram_mb = (uint32_t)(vglMemFree(VGL_MEM_VRAM) / (1024u * 1024u));
    uint32_t ram_mb  = (uint32_t)(vglMemFree(VGL_MEM_RAM)  / (1024u * 1024u));
    vram_log_breakdown(tag, vram_mb, ram_mb);
}
#endif
static uint32_t g_active_tex_unit = 0;
static GLuint   g_bound_tex_2d_units[MAX_TEX_UNITS];
#define g_bound_tex_2d (g_bound_tex_2d_units[g_active_tex_unit])
static uint32_t g_tex_downscaled_cnt = 0;
static uint64_t g_tex_bytes_saved = 0;
static uint32_t g_comp_tex_cnt = 0;
static uint64_t g_comp_tex_bytes = 0;
static uint32_t g_vita3k_new_tex_in_scene = 0;

static inline void vita3k_guard_scene_textures(void) {
    if (__builtin_expect(!g_is_vita3k, 1)) return;
    for (int u = 0; u < 8; u++) {
        GLuint t = g_bound_tex_2d_units[u];
        if (t > 0 && t < MAX_TRACKED_TEX && g_tex_vita3k_dirty[t]) {
            g_tex_vita3k_dirty[t] = 0;
            g_vita3k_new_tex_in_scene++;
        }
    }
    GLuint c = g_bound_tex_cube_units[0];
    if (c > 0 && c < MAX_TRACKED_TEX && g_tex_vita3k_dirty[c]) {
        g_tex_vita3k_dirty[c] = 0;
        g_vita3k_new_tex_in_scene++;
    }
    if (g_vita3k_new_tex_in_scene >= 4u) {
        glFinish();
        g_vita3k_new_tex_in_scene = 0;
    }
}

// L5/P3 loading overlay state (detects blocking OBB/texture loads & scene transitions even over UI/title bg)
static SceUID   g_gl_thread_id        = -1;
static uint64_t g_last_load_ovl_us    = 0;
static uint64_t g_load_activity_until_us = 0;
static uint64_t g_prev_frame_obb_b    = 0;
static uint32_t g_prev_frame_draws    = 0;
static uint32_t g_prev_frame_tex_u    = 0;
static uint32_t g_load_tex_uploads    = 0;
static uint32_t g_load_anim_step      = 0;
static uint32_t g_empty_frames        = 0;
static int      g_in_load_ovl         = 0;

static void capture_overlay_state(VitaOverlaySavedState *out);

static void maybe_draw_blocking_load_overlay(int count_tex) {
    if (count_tex) g_load_tex_uploads++;
    if (!g_cfg_loading_overlay || g_in_load_ovl) return;
    if (!g_unity_gl_started || g_swap_cnt < 2) return;
    if (g_gl_thread_id < 0 || sceKernelGetThreadId() != g_gl_thread_id) return;
    uint64_t now = sceKernelGetProcessTimeWide();
    uint64_t min_stall_us = (!g_load_ui_active && g_last_frame_draws >= 20u) ? 1200000ULL : 150000ULL;
    if (g_prev_swap_us == 0 || now <= g_prev_swap_us || (now - g_prev_swap_us) < min_stall_us) return;
    if (now > g_last_load_ovl_us && (now - g_last_load_ovl_us) < 150000ULL) return;
    g_in_load_ovl = 1;
    g_last_load_ovl_us = now;
    g_load_activity_until_us = now + 550000ULL;
    g_load_anim_step++;
    if (!g_load_ui_active) {
        g_load_ui_active = 1;
        LOGI("[LOAD-UI] Showing loading overlay (blocking %s burst, swap=%u, tex=%u)",
             count_tex ? "texture" : "obb", (unsigned)g_swap_cnt, (unsigned)g_load_tex_uploads);
    }
    uint32_t obb_mb = (uint32_t)(bionic_io_get_obb_read_bytes() / (1024ULL * 1024ULL));
    VitaOverlaySavedState st;
    capture_overlay_state(&st);
    vita_overlay_draw_loading_banner(g_load_anim_step, g_load_tex_uploads, obb_mb, 1, &st);
    g_in_load_ovl = 0;
}

static void init_tex_swizzle_if_needed(GLuint tex) {
    if (tex < MAX_TRACKED_TEX && !g_tex_swizzle_inited[tex]) {
        g_tex_swizzle_inited[tex] = 1;
        g_tex_swizzle[tex][0] = GL_RED;
        g_tex_swizzle[tex][1] = GL_GREEN;
        g_tex_swizzle[tex][2] = GL_BLUE;
        g_tex_swizzle[tex][3] = GL_ALPHA;
    }
}

static uint8_t eval_swizzle(GLenum sw, uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
    switch (sw) {
        case GL_RED:   return r;
        case GL_GREEN: return g;
        case GL_BLUE:  return b;
        case GL_ALPHA: return a;
        case GL_ZERO:  return 0;
        case GL_ONE:   return 255;
        default:       return r;
    }
}

static uint8_t fp16_to_u8(uint16_t h) {
    uint32_t sign = (h >> 15) & 1u;
    uint32_t exp  = (h >> 10) & 0x1Fu;
    uint32_t frac = h & 0x3FFu;
    if (sign || (exp == 0 && frac == 0)) return 0;
    if (exp == 31) return 255;
    float v;
    if (exp == 0) {
        v = (float)frac * (1.0f / (1024.0f * 16384.0f));
    } else {
        union { uint32_t u; float f; } uf;
        uf.u = ((exp + 112u) << 23) | (frac << 13);
        v = uf.f;
    }
    if (v <= 0.0f) return 0;
    if (v >= 1.0f) return 255;
    return (uint8_t)(v * 255.0f + 0.5f);
}

static uint8_t *g_ds_scratch = NULL;
static size_t   g_ds_scratch_cap = 0;
static uint8_t *g_conv_scratch = NULL;
static size_t   g_conv_scratch_cap = 0;
#define CONV_SCRATCH_MAX_CAP (4u * 1024u * 1024u)

static uint8_t *alloc_conv_buf(size_t sz) {
    if (sz <= CONV_SCRATCH_MAX_CAP) {
        if (sz > g_conv_scratch_cap) {
            uint8_t *nb = (uint8_t *)realloc(g_conv_scratch, sz);
            if (!nb) return NULL;
            g_conv_scratch = nb;
            g_conv_scratch_cap = sz;
        }
        return g_conv_scratch;
    }
    return (uint8_t *)malloc(sz);
}

static void free_zeroed(void *p, size_t sz) {
    if (!p) return;
    if (sz > 0) memset(p, 0, sz);
    free(p);
}

static void release_conv_buf(uint8_t *p, size_t sz) {
    if (!p || p == g_conv_scratch) return;
    free_zeroed(p, sz);
}

static uint8_t *convert_to_rgba8(GLuint tex, GLsizei w, GLsizei h, GLenum fmt, GLenum type, const void *data, size_t *out_sz) {
    if (out_sz) *out_sz = 0;
    if (!data || w <= 0 || h <= 0) return NULL;
    if (type == 0x140B /* GL_HALF_FLOAT */ || type == 0x8D61 /* GL_HALF_FLOAT_OES */) {
        size_t npix = (size_t)w * (size_t)h;
        size_t sz = npix * 4;
        uint8_t *dst = alloc_conv_buf(sz);
        if (!dst) return NULL;
        if (out_sz) *out_sz = sz;
        const uint16_t *src = (const uint16_t *)data;
        if (fmt == GL_RGBA) {
            for (size_t i = 0; i < npix; i++) {
                dst[i*4+0] = fp16_to_u8(src[i*4+0]);
                dst[i*4+1] = fp16_to_u8(src[i*4+1]);
                dst[i*4+2] = fp16_to_u8(src[i*4+2]);
                dst[i*4+3] = fp16_to_u8(src[i*4+3]);
            }
        } else if (fmt == GL_RGB) {
            for (size_t i = 0; i < npix; i++) {
                dst[i*4+0] = fp16_to_u8(src[i*3+0]);
                dst[i*4+1] = fp16_to_u8(src[i*3+1]);
                dst[i*4+2] = fp16_to_u8(src[i*3+2]);
                dst[i*4+3] = 255;
            }
        } else if (fmt == 0x8227 /* GL_RG */) {
            for (size_t i = 0; i < npix; i++) {
                dst[i*4+0] = fp16_to_u8(src[i*2+0]);
                dst[i*4+1] = fp16_to_u8(src[i*2+1]);
                dst[i*4+2] = 0; dst[i*4+3] = 255;
            }
        } else {
            for (size_t i = 0; i < npix; i++) {
                uint8_t v = fp16_to_u8(src[i]);
                dst[i*4+0] = v; dst[i*4+1] = v; dst[i*4+2] = v; dst[i*4+3] = 255;
            }
        }
        return dst;
    }
    if (type != GL_UNSIGNED_BYTE) return NULL;
    if (fmt != 0x1903 /* GL_RED */ && fmt != 0x8227 /* GL_RG */ &&
        fmt != GL_ALPHA && fmt != GL_LUMINANCE && fmt != GL_LUMINANCE_ALPHA && fmt != GL_RGB) {
        return NULL;
    }
    init_tex_swizzle_if_needed(tex);
    GLenum sw[4] = { GL_RED, GL_GREEN, GL_BLUE, GL_ALPHA };
    if (tex < MAX_TRACKED_TEX) {
        for (int c = 0; c < 4; c++) sw[c] = g_tex_swizzle[tex][c];
    }
    size_t npix = (size_t)w * (size_t)h;
    size_t sz = npix * 4;
    uint8_t *dst = alloc_conv_buf(sz);
    if (!dst) return NULL;
    if (out_sz) *out_sz = sz;
    const uint8_t *src = (const uint8_t *)data;
    if (fmt == 0x1903 /* GL_RED */) {
        // Unity 2018.4 uploads Alpha8 font atlases as GL_R8 with swizzle (0,0,0,R) or (1,1,1,R).
        // Map pure-alpha (0,0,0,R) to (255,255,255,v) just like GL_ALPHA so text renders crisp white
        // under both UI/Default and GUI/Text shaders.
        int is_alpha8 = (sw[0] == GL_ZERO && sw[1] == GL_ZERO && sw[2] == GL_ZERO && sw[3] == GL_RED);
        for (size_t i = 0; i < npix; i++) {
            uint8_t v = src[i];
            if (is_alpha8) {
                dst[i*4 + 0] = 255;
                dst[i*4 + 1] = 255;
                dst[i*4 + 2] = 255;
                dst[i*4 + 3] = v;
            } else {
                dst[i*4 + 0] = eval_swizzle(sw[0], v, 0, 0, 255);
                dst[i*4 + 1] = eval_swizzle(sw[1], v, 0, 0, 255);
                dst[i*4 + 2] = eval_swizzle(sw[2], v, 0, 0, 255);
                dst[i*4 + 3] = eval_swizzle(sw[3], v, 0, 0, 255);
            }
        }
    } else if (fmt == GL_ALPHA) {
        for (size_t i = 0; i < npix; i++) {
            dst[i*4 + 0] = 255;
            dst[i*4 + 1] = 255;
            dst[i*4 + 2] = 255;
            dst[i*4 + 3] = src[i];
        }
    } else if (fmt == GL_LUMINANCE) {
        for (size_t i = 0; i < npix; i++) {
            uint8_t v = src[i];
            dst[i*4 + 0] = v; dst[i*4 + 1] = v; dst[i*4 + 2] = v; dst[i*4 + 3] = 255;
        }
    } else if (fmt == 0x8227 /* GL_RG */ || fmt == GL_LUMINANCE_ALPHA) {
        for (size_t i = 0; i < npix; i++) {
            uint8_t r = src[i*2 + 0], g = src[i*2 + 1];
            if (fmt == GL_LUMINANCE_ALPHA) {
                dst[i*4 + 0] = r; dst[i*4 + 1] = r; dst[i*4 + 2] = r; dst[i*4 + 3] = g;
            } else {
                dst[i*4 + 0] = eval_swizzle(sw[0], r, g, 0, 255);
                dst[i*4 + 1] = eval_swizzle(sw[1], r, g, 0, 255);
                dst[i*4 + 2] = eval_swizzle(sw[2], r, g, 0, 255);
                dst[i*4 + 3] = eval_swizzle(sw[3], r, g, 0, 255);
            }
        }
    } else if (fmt == GL_RGB) {
        size_t i = 0;
#if defined(__ARM_NEON) || defined(__ARM_NEON__)
        uint8x16_t a255 = vdupq_n_u8(255);
        for (; i + 16 <= npix; i += 16) {
            uint8x16x3_t rgb = vld3q_u8(src + i * 3);
            uint8x16x4_t rgba;
            rgba.val[0] = rgb.val[0];
            rgba.val[1] = rgb.val[1];
            rgba.val[2] = rgb.val[2];
            rgba.val[3] = a255;
            vst4q_u8(dst + i * 4, rgba);
        }
#endif
        for (; i < npix; i++) {
            dst[i*4 + 0] = src[i*3 + 0];
            dst[i*4 + 1] = src[i*3 + 1];
            dst[i*4 + 2] = src[i*3 + 2];
            dst[i*4 + 3] = 255;
        }
    }
    return dst;
}

static uint8_t *ensure_ds_scratch(size_t need) {
    if (need > g_ds_scratch_cap) {
        uint8_t *nb = (uint8_t *)realloc(g_ds_scratch, need);
        if (!nb) return NULL;
        g_ds_scratch = nb;
        g_ds_scratch_cap = need;
    }
    return g_ds_scratch;
}

// Fast direct RGB8 -> RGBA8 box-filter downscale (no intermediate 16 MB RGBA buffer, zero division)
static uint8_t *downscale_rgb8_to_rgba8_shift(const uint8_t *src, GLsizei w, GLsizei h, int shift, GLsizei *out_w, GLsizei *out_h) {
    GLsizei nw = w >> shift;
    GLsizei nh = h >> shift;
    if (nw < 1) nw = 1;
    if (nh < 1) nh = 1;
    uint8_t *dst = ensure_ds_scratch((size_t)nw * (size_t)nh * 4);
    if (!dst) return NULL;
    size_t row_stride = (size_t)w * 3;
    if (shift == 1 && w >= 2 && h >= 2) {
        for (GLsizei y = 0; y < nh; y++) {
            const uint8_t *r0 = src + ((size_t)(y * 2) * row_stride);
            const uint8_t *r1 = r0 + row_stride;
            uint8_t *out = dst + ((size_t)y * (size_t)nw) * 4;
            for (GLsizei x = 0; x < nw; x++) {
                const uint8_t *p0 = r0 + (size_t)x * 6;
                const uint8_t *p1 = r1 + (size_t)x * 6;
                out[0] = (uint8_t)((p0[0] + p0[3] + p1[0] + p1[3] + 2u) >> 2);
                out[1] = (uint8_t)((p0[1] + p0[4] + p1[1] + p1[4] + 2u) >> 2);
                out[2] = (uint8_t)((p0[2] + p0[5] + p1[2] + p1[5] + 2u) >> 2);
                out[3] = 255;
                out += 4;
            }
        }
    } else if (shift == 2 && w >= 4 && h >= 4) {
        for (GLsizei y = 0; y < nh; y++) {
            const uint8_t *r0 = src + ((size_t)(y * 4) * row_stride);
            const uint8_t *r1 = r0 + row_stride;
            const uint8_t *r2 = r1 + row_stride;
            const uint8_t *r3 = r2 + row_stride;
            uint8_t *out = dst + ((size_t)y * (size_t)nw) * 4;
            for (GLsizei x = 0; x < nw; x++) {
                size_t xo = (size_t)x * 12;
                const uint8_t *a0 = r0 + xo, *a1 = r1 + xo, *a2 = r2 + xo, *a3 = r3 + xo;
                uint32_t cr = a0[0]+a0[3]+a0[6]+a0[9] + a1[0]+a1[3]+a1[6]+a1[9] + a2[0]+a2[3]+a2[6]+a2[9] + a3[0]+a3[3]+a3[6]+a3[9];
                uint32_t cg = a0[1]+a0[4]+a0[7]+a0[10]+ a1[1]+a1[4]+a1[7]+a1[10]+ a2[1]+a2[4]+a2[7]+a2[10]+ a3[1]+a3[4]+a3[7]+a3[10];
                uint32_t cb = a0[2]+a0[5]+a0[8]+a0[11]+ a1[2]+a1[5]+a1[8]+a1[11]+ a2[2]+a2[5]+a2[8]+a2[11]+ a3[2]+a3[5]+a3[8]+a3[11];
                out[0] = (uint8_t)((cr + 8u) >> 4);
                out[1] = (uint8_t)((cg + 8u) >> 4);
                out[2] = (uint8_t)((cb + 8u) >> 4);
                out[3] = 255;
                out += 4;
            }
        }
    } else {
        int step = 1 << shift;
        int sh2 = shift * 2;
        uint32_t half = 1u << (sh2 - 1);
        for (GLsizei y = 0; y < nh; y++) {
            GLsizei sy0 = y << shift;
            for (GLsizei x = 0; x < nw; x++) {
                GLsizei sx0 = x << shift;
                uint32_t r = 0, g = 0, b = 0;
                for (int dy = 0; dy < step; dy++) {
                    GLsizei sy = sy0 + dy;
                    if (sy >= h) sy = h - 1;
                    const uint8_t *row = src + (size_t)sy * row_stride;
                    for (int dx = 0; dx < step; dx++) {
                        GLsizei sx = sx0 + dx;
                        if (sx >= w) sx = w - 1;
                        const uint8_t *px = row + (size_t)sx * 3;
                        r += px[0]; g += px[1]; b += px[2];
                    }
                }
                uint8_t *out = dst + ((size_t)y * (size_t)nw + (size_t)x) * 4;
                out[0] = (uint8_t)((r + half) >> sh2);
                out[1] = (uint8_t)((g + half) >> sh2);
                out[2] = (uint8_t)((b + half) >> sh2);
                out[3] = 255;
            }
        }
    }
    *out_w = nw;
    *out_h = nh;
    return dst;
}

// Fast ARMv7 NEON / shift-only box-filter downscale RGBA8 by 2^shift using reusable scratch buffer
// (eliminates millions of software __aeabi_uidiv calls on PS Vita Cortex-A9).
static uint8_t *downscale_rgba8_shift(const uint8_t *src, GLsizei w, GLsizei h, int shift, GLsizei *out_w, GLsizei *out_h) {
    GLsizei nw = w >> shift;
    GLsizei nh = h >> shift;
    if (nw < 1) nw = 1;
    if (nh < 1) nh = 1;
    uint8_t *dst = ensure_ds_scratch((size_t)nw * (size_t)nh * 4);
    if (!dst) return NULL;
    size_t row_stride = (size_t)w * 4;

    if (shift == 1 && w >= 2 && h >= 2) {
        int aligned4 = (((uintptr_t)src & 3u) == 0u);
        for (GLsizei y = 0; y < nh; y++) {
            const uint8_t *r0 = src + ((size_t)(y * 2) * row_stride);
            const uint8_t *r1 = r0 + row_stride;
            uint8_t *out = dst + ((size_t)y * (size_t)nw) * 4;
            GLsizei x = 0;
#if defined(__ARM_NEON) || defined(__ARM_NEON__)
            if (aligned4) {
                for (; x + 4 <= nw; x += 4) {
                    uint32x4x2_t p0 = vld2q_u32((const uint32_t *)(r0 + (size_t)x * 8));
                    uint32x4x2_t p1 = vld2q_u32((const uint32_t *)(r1 + (size_t)x * 8));
                    uint8x16_t h0 = vhaddq_u8(vreinterpretq_u8_u32(p0.val[0]), vreinterpretq_u8_u32(p0.val[1]));
                    uint8x16_t h1 = vhaddq_u8(vreinterpretq_u8_u32(p1.val[0]), vreinterpretq_u8_u32(p1.val[1]));
                    vst1q_u8(out + (size_t)x * 4, vrhaddq_u8(h0, h1));
                }
            }
#endif
            (void)aligned4;
            for (; x < nw; x++) {
                const uint8_t *a0 = r0 + (size_t)x * 8;
                const uint8_t *a1 = r1 + (size_t)x * 8;
                uint8_t *o = out + (size_t)x * 4;
                o[0] = (uint8_t)((a0[0] + a0[4] + a1[0] + a1[4] + 2u) >> 2);
                o[1] = (uint8_t)((a0[1] + a0[5] + a1[1] + a1[5] + 2u) >> 2);
                o[2] = (uint8_t)((a0[2] + a0[6] + a1[2] + a1[6] + 2u) >> 2);
                o[3] = (uint8_t)((a0[3] + a0[7] + a1[3] + a1[7] + 2u) >> 2);
            }
        }
    } else if (shift == 2 && w >= 4 && h >= 4) {
        for (GLsizei y = 0; y < nh; y++) {
            const uint8_t *r0 = src + ((size_t)(y * 4) * row_stride);
            const uint8_t *r1 = r0 + row_stride;
            const uint8_t *r2 = r1 + row_stride;
            const uint8_t *r3 = r2 + row_stride;
            uint8_t *out = dst + ((size_t)y * (size_t)nw) * 4;
#if defined(__ARM_NEON) || defined(__ARM_NEON__)
            for (GLsizei x = 0; x < nw; x++) {
                size_t xo = (size_t)x * 16;
                uint8x16_t v01 = vhaddq_u8(vld1q_u8(r0 + xo), vld1q_u8(r1 + xo));
                uint8x16_t v23 = vhaddq_u8(vld1q_u8(r2 + xo), vld1q_u8(r3 + xo));
                uint8x16_t v = vrhaddq_u8(v01, v23);
                uint8x8_t h02 = vhadd_u8(vget_low_u8(v), vget_high_u8(v));
                uint8x8_t fin = vrhadd_u8(h02, vext_u8(h02, h02, 4));
                vst1_lane_u32((uint32_t *)(out + (size_t)x * 4), vreinterpret_u32_u8(fin), 0);
            }
#else
            for (GLsizei x = 0; x < nw; x++) {
                size_t xo = (size_t)x * 16;
                const uint8_t *a0 = r0 + xo, *a1 = r1 + xo, *a2 = r2 + xo, *a3 = r3 + xo;
                uint32_t cr = a0[0]+a0[4]+a0[8]+a0[12] + a1[0]+a1[4]+a1[8]+a1[12] + a2[0]+a2[4]+a2[8]+a2[12] + a3[0]+a3[4]+a3[8]+a3[12];
                uint32_t cg = a0[1]+a0[5]+a0[9]+a0[13] + a1[1]+a1[5]+a1[9]+a1[13] + a2[1]+a2[5]+a2[9]+a2[13] + a3[1]+a3[5]+a3[9]+a3[13];
                uint32_t cb = a0[2]+a0[6]+a0[10]+a0[14]+ a1[2]+a1[6]+a1[10]+a1[14]+ a2[2]+a2[6]+a2[10]+a2[14]+ a3[2]+a3[6]+a3[10]+a3[14];
                uint32_t ca = a0[3]+a0[7]+a0[11]+a0[15]+ a1[3]+a1[7]+a1[11]+a1[15]+ a2[3]+a2[7]+a2[11]+a2[15]+ a3[3]+a3[7]+a3[11]+a3[15];
                uint8_t *o = out + (size_t)x * 4;
                o[0] = (uint8_t)((cr + 8u) >> 4);
                o[1] = (uint8_t)((cg + 8u) >> 4);
                o[2] = (uint8_t)((cb + 8u) >> 4);
                o[3] = (uint8_t)((ca + 8u) >> 4);
            }
#endif
        }
    } else {
        int step = 1 << shift;
        int sh2 = shift * 2;
        uint32_t half = 1u << (sh2 - 1);
        for (GLsizei y = 0; y < nh; y++) {
            GLsizei sy0 = y << shift;
            for (GLsizei x = 0; x < nw; x++) {
                GLsizei sx0 = x << shift;
                uint32_t r = 0, g = 0, b = 0, a = 0;
                for (int dy = 0; dy < step; dy++) {
                    GLsizei sy = sy0 + dy;
                    if (sy >= h) sy = h - 1;
                    const uint8_t *row = src + (size_t)sy * row_stride;
                    for (int dx = 0; dx < step; dx++) {
                        GLsizei sx = sx0 + dx;
                        if (sx >= w) sx = w - 1;
                        const uint8_t *px = row + (size_t)sx * 4;
                        r += px[0]; g += px[1]; b += px[2]; a += px[3];
                    }
                }
                uint8_t *out = dst + ((size_t)y * (size_t)nw + (size_t)x) * 4;
                out[0] = (uint8_t)((r + half) >> sh2);
                out[1] = (uint8_t)((g + half) >> sh2);
                out[2] = (uint8_t)((b + half) >> sh2);
                out[3] = (uint8_t)((a + half) >> sh2);
            }
        }
    }
    *out_w = nw;
    *out_h = nh;
    return dst;
}

static inline uint16_t pack_rgb565_dither(uint8_t r, uint8_t g, uint8_t b, GLsizei x, GLsizei y) {
    static const int8_t bayer_rb[4][4] = {
        { -4,  0, -3,  1 },
        {  2, -2,  3, -1 },
        { -2,  1, -4,  0 },
        {  3, -1,  2, -3 },
    };
    static const int8_t bayer_g[4][4] = {
        { -2,  0, -1,  1 },
        {  1, -1,  2,  0 },
        { -1,  1, -2,  0 },
        {  2,  0,  1, -1 },
    };
    int r0 = (int)r, g0 = (int)g, b0 = (int)b;
    int maxc = r0 > g0 ? (r0 > b0 ? r0 : b0) : (g0 > b0 ? g0 : b0);
    int minc = r0 < g0 ? (r0 < b0 ? r0 : b0) : (g0 < b0 ? g0 : b0);
    if (maxc <= 5) return 0u;
    int xi = (int)(x & 3), yi = (int)(y & 3);
    if (maxc < 24 && (maxc - minc) <= 4) {
        int lum = (r0 + g0 * 2 + b0 + 2) >> 2;
        int q = lum + bayer_rb[yi][xi];
        q = (q < 0) ? 0 : (q > 255 ? 255 : q);
        int q5 = q & 0xF8;
        return (uint16_t)(((uint16_t)q5 << 8) | ((uint16_t)q5 << 3) | (uint16_t)(q5 >> 3));
    }
    int rr = r0 + bayer_rb[yi][xi];
    int gg = g0 + bayer_g[yi][xi];
    int bb = b0 + bayer_rb[yi][xi];
    rr = (rr < 0) ? 0 : (rr > 255 ? 255 : rr);
    gg = (gg < 0) ? 0 : (gg > 255 ? 255 : gg);
    bb = (bb < 0) ? 0 : (bb > 255 ? 255 : bb);
    return (uint16_t)(((uint16_t)(rr & 0xF8) << 8) | ((uint16_t)(gg & 0xFC) << 3) | (uint16_t)(bb >> 3));
}

static uint16_t *convert_to_rgb565(GLsizei w, GLsizei h, GLenum fmt, GLenum type, const void *data, size_t *out_sz) {
    if (out_sz) *out_sz = 0;
    if (!data || w <= 0 || h <= 0 || type != GL_UNSIGNED_BYTE) return NULL;
    if (fmt != GL_RGB && fmt != GL_RGBA) return NULL;
    size_t npix = (size_t)w * (size_t)h;
    size_t sz = npix * 2u;
    uint16_t *dst = (uint16_t *)alloc_conv_buf(sz);
    if (!dst) return NULL;
    if (out_sz) *out_sz = sz;
    const uint8_t *src = (const uint8_t *)data;
    if (fmt == GL_RGB) {
        for (GLsizei y = 0; y < h; y++) {
            size_t base = (size_t)y * (size_t)w;
            for (GLsizei x = 0; x < w; x++) {
                size_t i = base + (size_t)x;
                dst[i] = pack_rgb565_dither(src[i * 3u + 0u], src[i * 3u + 1u], src[i * 3u + 2u], x, y);
            }
        }
    } else {
        for (GLsizei y = 0; y < h; y++) {
            size_t base = (size_t)y * (size_t)w;
            for (GLsizei x = 0; x < w; x++) {
                size_t i = base + (size_t)x;
                dst[i] = pack_rgb565_dither(src[i * 4u + 0u], src[i * 4u + 1u], src[i * 4u + 2u], x, y);
            }
        }
    }
    return dst;
}

// Fast direct RGB8 -> dithered RGB565 box-filter downscale (2 B/px output, zero division, reusable scratch)
static uint16_t *downscale_rgb8_to_rgb565_shift(const uint8_t *src, GLsizei w, GLsizei h, int shift, GLsizei *out_w, GLsizei *out_h) {
    GLsizei nw = w >> shift;
    GLsizei nh = h >> shift;
    if (nw < 1) nw = 1;
    if (nh < 1) nh = 1;
    uint16_t *dst = (uint16_t *)ensure_ds_scratch((size_t)nw * (size_t)nh * 2u);
    if (!dst) return NULL;
    size_t row_stride = (size_t)w * 3u;
    if (shift == 1 && w >= 2 && h >= 2) {
        for (GLsizei y = 0; y < nh; y++) {
            const uint8_t *r0 = src + ((size_t)(y * 2) * row_stride);
            const uint8_t *r1 = r0 + row_stride;
            uint16_t *out = dst + (size_t)y * (size_t)nw;
            for (GLsizei x = 0; x < nw; x++) {
                const uint8_t *p0 = r0 + (size_t)x * 6u;
                const uint8_t *p1 = r1 + (size_t)x * 6u;
                uint8_t rr = (uint8_t)((p0[0] + p0[3] + p1[0] + p1[3] + 2u) >> 2);
                uint8_t gg = (uint8_t)((p0[1] + p0[4] + p1[1] + p1[4] + 2u) >> 2);
                uint8_t bb = (uint8_t)((p0[2] + p0[5] + p1[2] + p1[5] + 2u) >> 2);
                out[x] = pack_rgb565_dither(rr, gg, bb, x, y);
            }
        }
    } else if (shift == 2 && w >= 4 && h >= 4) {
        for (GLsizei y = 0; y < nh; y++) {
            const uint8_t *r0 = src + ((size_t)(y * 4) * row_stride);
            const uint8_t *r1 = r0 + row_stride;
            const uint8_t *r2 = r1 + row_stride;
            const uint8_t *r3 = r2 + row_stride;
            uint16_t *out = dst + (size_t)y * (size_t)nw;
            for (GLsizei x = 0; x < nw; x++) {
                size_t xo = (size_t)x * 12u;
                const uint8_t *a0 = r0 + xo, *a1 = r1 + xo, *a2 = r2 + xo, *a3 = r3 + xo;
                uint32_t cr = a0[0]+a0[3]+a0[6]+a0[9] + a1[0]+a1[3]+a1[6]+a1[9] + a2[0]+a2[3]+a2[6]+a2[9] + a3[0]+a3[3]+a3[6]+a3[9];
                uint32_t cg = a0[1]+a0[4]+a0[7]+a0[10]+ a1[1]+a1[4]+a1[7]+a1[10]+ a2[1]+a2[4]+a2[7]+a2[10]+ a3[1]+a3[4]+a3[7]+a3[10];
                uint32_t cb = a0[2]+a0[5]+a0[8]+a0[11]+ a1[2]+a1[5]+a1[8]+a1[11]+ a2[2]+a2[5]+a2[8]+a2[11]+ a3[2]+a3[5]+a3[8]+a3[11];
                out[x] = pack_rgb565_dither((uint8_t)((cr + 8u) >> 4), (uint8_t)((cg + 8u) >> 4), (uint8_t)((cb + 8u) >> 4), x, y);
            }
        }
    } else {
        int step = 1 << shift;
        int sh2 = shift * 2;
        uint32_t half = 1u << (sh2 - 1);
        for (GLsizei y = 0; y < nh; y++) {
            GLsizei sy0 = y << shift;
            for (GLsizei x = 0; x < nw; x++) {
                GLsizei sx0 = x << shift;
                uint32_t r = 0, g = 0, b = 0;
                for (int dy = 0; dy < step; dy++) {
                    GLsizei sy = sy0 + dy;
                    if (sy >= h) sy = h - 1;
                    const uint8_t *row = src + (size_t)sy * row_stride;
                    for (int dx = 0; dx < step; dx++) {
                        GLsizei sx = sx0 + dx;
                        if (sx >= w) sx = w - 1;
                        const uint8_t *px = row + (size_t)sx * 3u;
                        r += px[0]; g += px[1]; b += px[2];
                    }
                }
                dst[(size_t)y * (size_t)nw + (size_t)x] = pack_rgb565_dither(
                    (uint8_t)((r + half) >> sh2),
                    (uint8_t)((g + half) >> sh2),
                    (uint8_t)((b + half) >> sh2), x, y);
            }
        }
    }
    *out_w = nw;
    *out_h = nh;
    return dst;
}

static int is_depth_ifmt(GLenum f) {
    return f == 0x1902 /* GL_DEPTH_COMPONENT */ ||
           f == 0x81A5 /* GL_DEPTH_COMPONENT16 */ ||
           f == 0x81A6 /* GL_DEPTH_COMPONENT24 */ ||
           f == 0x81A7 /* GL_DEPTH_COMPONENT32 */ ||
           f == 0x8CAC /* GL_DEPTH_COMPONENT32F */ ||
           f == 0x88F0 /* GL_DEPTH24_STENCIL8 */ ||
           f == 0x8CAD /* GL_DEPTH32F_STENCIL8 */;
}

// Preserve thin UI bars/strips (min side <= 128) and wide banners whose pixel area <= dim_cap^2.
static int tex_compute_downscale_shift(GLsizei w, GLsizei h, GLsizei dim_cap) {
    if (w <= 0 || h <= 0 || dim_cap <= 0) return 0;
    if (w <= 128 || h <= 128) return 0;
    if ((uint64_t)w * (uint64_t)h <= (uint64_t)dim_cap * (uint64_t)dim_cap) return 0;
    int shift = 1;
    while (shift < 3) {
        GLsizei nw = w >> shift, nh = h >> shift;
        if (nw <= 128 || nh <= 128) break;
        if ((uint64_t)nw * (uint64_t)nh <= (uint64_t)dim_cap * (uint64_t)dim_cap &&
            nw <= dim_cap * 2 && nh <= dim_cap * 2) break;
        shift++;
    }
    return shift;
}

static int is_rgb565_target_ifmt(GLenum f, GLsizei levels, GLsizei w, GLsizei h) {
    // Explicit 16-bit GL_RGB565 (including main screen RT) stays RGB565.
    // Opaque 3D mipmapped sRGB assets > 128px use Bayer-dithered RGB565 (2 B/px) so 512px textures
    // fit safely within Vita CDRAM; tiny (<=128px) FX/LUTs and single-level UI stay 32-bit RGBA8.
    if (f == 0x8D62 /* GL_RGB565 */) return 1;
    if (levels > 1 && (w > 128 || h > 128) &&
        (f == GL_RGB || f == 0x8051 /* GL_RGB8 */ || f == 0x8C41 /* GL_SRGB8 */)) {
        return 1;
    }
    return 0;
}

static void gl_shim_TexImage2D(GLenum target, GLint level, GLint ifmt, GLsizei w, GLsizei h, GLint border, GLenum fmt, GLenum type, const void *data) {
    diag_op(5, (unsigned)(w), (unsigned)(h));
    uint64_t t_tex0 = sceKernelGetProcessTimeWide();
    if (level == 0 && data) maybe_draw_blocking_load_overlay(1);
    // vitaGL does not support GL_DEPTH_ATTACHMENT textures; avoid wasting 4 MB on shadowmap depth textures (P6)
    if (target == GL_TEXTURE_2D && is_depth_ifmt((GLenum)ifmt)) {
        if (level == 0) {
            if (g_bound_tex_2d < MAX_TRACKED_TEX) {
                g_tex_is_depth_dummy[g_bound_tex_2d] = 1;
                g_tex_is_astc[g_bound_tex_2d] = 0;
                g_tex_downscaled[g_bound_tex_2d] = 0;
                g_tex_mip_levels[g_bound_tex_2d] = 0;
                g_tex_is_rgb565[g_bound_tex_2d] = 0;
                g_tex_no_mips[g_bound_tex_2d] = 1;
            }
            if (w > 16 || h > 16) g_tex_bytes_saved += (uint64_t)w * (uint64_t)h * 4ULL;
            glTexImage2D(target, 0, GL_RGBA, 16, 16, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
            vram_tex_set(g_bound_tex_2d, TEXK_2D, 16, 16, 1, (GLenum)ifmt, vram_est_tex_bytes(16, 16, 4, 0, 0));
        }
        return;
    }
    // Drop sub-mips for textures whose level 0 was downscaled or allocated single-level
    if (target == GL_TEXTURE_2D && level > 0 && g_bound_tex_2d < MAX_TRACKED_TEX &&
        (g_tex_downscaled[g_bound_tex_2d] || g_tex_no_mips[g_bound_tex_2d])) {
        g_tex_bytes_saved += (uint64_t)w * (uint64_t)h * 4ULL;
        return;
    }

    // Downscale large static RGBA/RGB 2D textures (>dim_cap^2 area) to reduce CDRAM/VRAM pressure.
    // Never downscale dynamic font atlases (GL_RED/GL_ALPHA), FBO attachments (data == NULL), or narrow strips (<=128px).
    if (target == GL_TEXTURE_2D && level == 0 && data &&
        (fmt == GL_RGBA || fmt == GL_RGB) && type == GL_UNSIGNED_BYTE) {
        int shift = tex_compute_downscale_shift(w, h, MAX_TEX_DIM_CAP);
        if (shift > 0) {
            uint64_t t_cpu0 = sceKernelGetProcessTimeWide();
            GLsizei nw = w, nh = h;
            uint8_t *ds = (fmt == GL_RGB)
                ? downscale_rgb8_to_rgba8_shift((const uint8_t *)data, w, h, shift, &nw, &nh)
                : downscale_rgba8_shift((const uint8_t *)data, w, h, shift, &nw, &nh);
            if (ds) {
                uint64_t t_cpu1 = sceKernelGetProcessTimeWide();
                __atomic_add_fetch(&g_lp_tex_ds_cnt, 1u, __ATOMIC_RELAXED);
                if (t_cpu1 > t_cpu0) __atomic_add_fetch(&g_lp_tex_ds_cpu_us, (t_cpu1 - t_cpu0), __ATOMIC_RELAXED);
                if (g_bound_tex_2d < MAX_TRACKED_TEX) {
                    g_tex_is_astc[g_bound_tex_2d] = 0;
                    g_tex_downscaled[g_bound_tex_2d] = (uint8_t)shift;
                    g_tex_mip_levels[g_bound_tex_2d] = 0;
                    g_tex_is_rgb565[g_bound_tex_2d] = 0;
                    g_tex_no_mips[g_bound_tex_2d] = 1;
                    g_tex_is_depth_dummy[g_bound_tex_2d] = 0;
                }
                g_tex_downscaled_cnt++;
                g_tex_bytes_saved += (uint64_t)w * (uint64_t)h * 4ULL - (uint64_t)nw * (uint64_t)nh * 4ULL;
                if (g_tex_downscaled_cnt <= 20) {
                    LOGI("[MEM-TEX] Downscaled tex=%u %dx%d -> %dx%d (fmt=0x%x, saved_total=%u KB)",
                         g_bound_tex_2d, (int)w, (int)h, (int)nw, (int)nh, (unsigned)fmt,
                         (unsigned)(g_tex_bytes_saved / 1024ULL));
                }
                glTexImage2D(target, 0, GL_RGBA, nw, nh, border, GL_RGBA, GL_UNSIGNED_BYTE, ds);
                vram_tex_set(g_bound_tex_2d, TEXK_DS, nw, nh, 1, (GLenum)ifmt, vram_est_tex_bytes(nw, nh, 4, 0, 0));
                uint64_t t_tex1 = sceKernelGetProcessTimeWide();
                __atomic_add_fetch(&g_lp_tex_uploads, 1u, __ATOMIC_RELAXED);
                if (t_tex1 > t_tex0) __atomic_add_fetch(&g_lp_tex_total_us, (t_tex1 - t_tex0), __ATOMIC_RELAXED);
                loadprof_tick(t_tex1, "tex", 0);
                return;
            }
        }
    }

    // Preserve full 32-bit RGBA8 for GL_RGB/GL_UNSIGNED_BYTE uploads (avoid 16-bit RGB565 banding).

    size_t conv_sz = 0;
    uint8_t *conv = convert_to_rgba8(g_bound_tex_2d, w, h, fmt, type, data, &conv_sz);

    if (target == GL_TEXTURE_2D && level == 0 && g_bound_tex_2d < MAX_TRACKED_TEX) {
        g_tex_is_astc[g_bound_tex_2d] = 0;
        g_tex_downscaled[g_bound_tex_2d] = 0;
        g_tex_mip_levels[g_bound_tex_2d] = 0;
        g_tex_is_rgb565[g_bound_tex_2d] = (is_rgb565_target_ifmt((GLenum)ifmt, 1, w, h) && type == GL_UNSIGNED_SHORT_5_6_5) ? 1 : 0;
        g_tex_no_mips[g_bound_tex_2d] = 0;
        g_tex_is_depth_dummy[g_bound_tex_2d] = 0;
    }

    if (conv) {
        glTexImage2D(target, level, GL_RGBA, w, h, border, GL_RGBA, GL_UNSIGNED_BYTE, conv);
        if (target == GL_TEXTURE_2D) {
            if (level == 0) vram_tex_set(g_bound_tex_2d, TEXK_2D, w, h, 1, (GLenum)ifmt, vram_est_tex_bytes(w, h, 4, 0, 0));
            else if (g_bound_tex_2d < MAX_TRACKED_TEX && g_tex_cur_w[g_bound_tex_2d])
                vram_tex_set(g_bound_tex_2d, TEXK_MIP, g_tex_cur_w[g_bound_tex_2d], g_tex_cur_h[g_bound_tex_2d], (uint8_t)(level + 1), (GLenum)ifmt,
                             vram_est_tex_bytes(g_tex_cur_w[g_bound_tex_2d], g_tex_cur_h[g_bound_tex_2d], 4, 1, 0));
        } else if (target >= GL_TEXTURE_CUBE_MAP_POSITIVE_X && target <= GL_TEXTURE_CUBE_MAP_NEGATIVE_Z && level == 0) {
            vram_tex_set(g_bound_tex_cube, TEXK_CUBE, w, h, 1, (GLenum)ifmt, vram_est_tex_bytes(w, h, 4, 0, 1));
        }
        release_conv_buf(conv, conv_sz);
        uint64_t t_tex1 = sceKernelGetProcessTimeWide();
        __atomic_add_fetch(&g_lp_tex_uploads, 1u, __ATOMIC_RELAXED);
        if (t_tex1 > t_tex0) __atomic_add_fetch(&g_lp_tex_total_us, (t_tex1 - t_tex0), __ATOMIC_RELAXED);
        loadprof_tick(t_tex1, "tex", 0);
        return;
    }
    GLenum orig_ifmt = (GLenum)ifmt;
    if (ifmt == 0x8229 /* GL_R8 */ || ifmt == 0x822B /* GL_RG8 */ || ifmt == 0x8058 /* GL_RGBA8 */ || ifmt == 0x8051 /* GL_RGB8 */ ||
        ifmt == 0x881A /* GL_RGBA16F */ || ifmt == 0x881B /* GL_RGB16F */ || ifmt == 0x822D /* GL_R16F */ || ifmt == 0x822F /* GL_RG16F */) {
        ifmt = GL_RGBA;
        if (!data) { fmt = GL_RGBA; type = GL_UNSIGNED_BYTE; }
    }
    glTexImage2D(target, level, ifmt, w, h, border, fmt, type, data);
    {
        uint32_t bpp = (type == GL_UNSIGNED_SHORT_5_6_5 || type == GL_UNSIGNED_SHORT_4_4_4_4 || type == GL_UNSIGNED_SHORT_5_5_5_1) ? 2u
                     : ((ifmt == GL_ALPHA || ifmt == GL_LUMINANCE || ifmt == GL_RED) ? 1u : 4u);
        if (target == GL_TEXTURE_2D) {
            if (level == 0) vram_tex_set(g_bound_tex_2d, TEXK_2D, w, h, 1, orig_ifmt, vram_est_tex_bytes(w, h, bpp, 0, 0));
            else if (g_bound_tex_2d < MAX_TRACKED_TEX && g_tex_cur_w[g_bound_tex_2d])
                vram_tex_set(g_bound_tex_2d, TEXK_MIP, g_tex_cur_w[g_bound_tex_2d], g_tex_cur_h[g_bound_tex_2d], (uint8_t)(level + 1), orig_ifmt,
                             vram_est_tex_bytes(g_tex_cur_w[g_bound_tex_2d], g_tex_cur_h[g_bound_tex_2d], bpp, 1, 0));
        } else if (target >= GL_TEXTURE_CUBE_MAP_POSITIVE_X && target <= GL_TEXTURE_CUBE_MAP_NEGATIVE_Z && level == 0) {
            vram_tex_set(g_bound_tex_cube, TEXK_CUBE, w, h, 1, orig_ifmt, vram_est_tex_bytes(w, h, bpp, 0, 1));
        }
    }
    if (data) {
        uint64_t t_tex1 = sceKernelGetProcessTimeWide();
        __atomic_add_fetch(&g_lp_tex_uploads, 1u, __ATOMIC_RELAXED);
        if (t_tex1 > t_tex0) __atomic_add_fetch(&g_lp_tex_total_us, (t_tex1 - t_tex0), __ATOMIC_RELAXED);
        loadprof_tick(t_tex1, "tex", 0);
    }
}

static int is_compressed_ifmt(GLenum f) {
    if (astc_get_format_info(f, NULL, NULL, NULL)) return 1;
    return f == 0x8D64 /* GL_ETC1_RGB8_OES */ ||
           f == 0x9274 /* GL_COMPRESSED_RGB8_ETC2 */ ||
           f == 0x9275 /* GL_COMPRESSED_SRGB8_ETC2 */ ||
           f == 0x9276 /* GL_COMPRESSED_RGB8_PUNCHTHROUGH_ALPHA1_ETC2 */ ||
           f == 0x9277 /* GL_COMPRESSED_SRGB8_PUNCHTHROUGH_ALPHA1_ETC2 */ ||
           f == 0x9278 /* GL_COMPRESSED_RGBA8_ETC2_EAC */ ||
           f == 0x9279 /* GL_COMPRESSED_SRGB8_ALPHA8_ETC2_EAC */;
}

static GLenum map_compressed_fmt(GLenum f) {
    switch (f) {
        case 0x9274: // GL_COMPRESSED_RGB8_ETC2
        case 0x9275: // GL_COMPRESSED_SRGB8_ETC2
        case 0x9276:
        case 0x9277:
            return 0x8D64; // GL_ETC1_RGB8_OES (identical 8 B / 4x4 block)
        case 0x9279: // GL_COMPRESSED_SRGB8_ALPHA8_ETC2_EAC
            return 0x9278; // GL_COMPRESSED_RGBA8_ETC2_EAC
        default:
            return f;
    }
}

static int is_downscalable_color_ifmt(GLenum f) {
    return f == GL_RGBA || f == GL_RGB ||
           f == 0x8058 /* GL_RGBA8 */ || f == 0x8051 /* GL_RGB8 */ ||
           f == 0x8C43 /* GL_SRGB8_ALPHA8 */ || f == 0x8C41 /* GL_SRGB8 */;
}

static void gl_shim_TexStorage2D(GLenum target, GLsizei levels, GLenum internalformat, GLsizei width, GLsizei height) {
    if (levels < 1) levels = 1;
    // Compressed textures: defer allocation to glCompressedTexSubImage2D -> glCompressedTexImage2D
    // so we never waste 8x VRAM allocating uncompressed RGBA8 storage for ETC1/ETC2/ASTC textures!
    if (astc_get_format_info(internalformat, NULL, NULL, NULL)) {
        if (target == GL_TEXTURE_2D && g_bound_tex_2d < MAX_TRACKED_TEX) {
            GLsizei dim_cap = (levels > 1) ? g_cfg_max_3d_tex_dim : MAX_TEX_DIM_CAP;
            int shift = tex_compute_downscale_shift(width, height, dim_cap);
            g_tex_is_astc[g_bound_tex_2d] = 1;
            g_tex_downscaled[g_bound_tex_2d] = (uint8_t)shift;
            g_tex_mip_levels[g_bound_tex_2d] = (uint8_t)(levels > 255 ? 255 : levels);
            g_tex_is_rgb565[g_bound_tex_2d] = 0;
            g_tex_no_mips[g_bound_tex_2d] = 1;
            g_tex_is_depth_dummy[g_bound_tex_2d] = 0;
            g_tex_orig_w[g_bound_tex_2d] = (uint16_t)width;
            g_tex_orig_h[g_bound_tex_2d] = (uint16_t)height;
            if (levels > shift && shift > 0) {
                __atomic_add_fetch(&g_lp_tex_mip_cand, 1u, __ATOMIC_RELAXED);
            }
        }
        return;
    }
    if (is_compressed_ifmt(internalformat)) {
        if (target == GL_TEXTURE_2D && g_bound_tex_2d < MAX_TRACKED_TEX) {
            g_tex_is_astc[g_bound_tex_2d] = 0;
            g_tex_downscaled[g_bound_tex_2d] = 0;
            g_tex_mip_levels[g_bound_tex_2d] = 0;
            g_tex_is_rgb565[g_bound_tex_2d] = 0;
            g_tex_no_mips[g_bound_tex_2d] = 0;
            g_tex_is_depth_dummy[g_bound_tex_2d] = 0;
        }
        return;
    }
    // Depth textures (shadow maps) cannot be attached in vitaGL (GL_DEPTH_ATTACHMENT ignored);
    // allocate a 16x16 dummy (1 KB instead of 4096 KB per 1024x1024 shadow map, P6).
    if (target == GL_TEXTURE_2D && is_depth_ifmt(internalformat)) {
        if (g_bound_tex_2d < MAX_TRACKED_TEX) {
            g_tex_is_astc[g_bound_tex_2d] = 0;
            g_tex_downscaled[g_bound_tex_2d] = 0;
            g_tex_mip_levels[g_bound_tex_2d] = 0;
            g_tex_is_rgb565[g_bound_tex_2d] = 0;
            g_tex_no_mips[g_bound_tex_2d] = 1;
            g_tex_is_depth_dummy[g_bound_tex_2d] = 1;
        }
        if (width > 16 || height > 16) g_tex_bytes_saved += (uint64_t)width * (uint64_t)height * 4ULL;
        glTexImage2D(target, 0, GL_RGBA, 16, 16, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
        vram_tex_set(g_bound_tex_2d, TEXK_2D, 16, 16, 1, internalformat, vram_est_tex_bytes(16, 16, 4, 0, 0));
        return;
    }

    int use_565 = is_rgb565_target_ifmt(internalformat, levels, width, height);
    GLenum fmt = GL_RGBA, type = GL_UNSIGNED_BYTE;
    uint32_t bpp = 4u;
    if (use_565) {
        fmt = GL_RGB;
        type = GL_UNSIGNED_SHORT_5_6_5;
        bpp = 2u;
    } else if (internalformat == 0x8056 /* GL_RGBA4 */) {
        fmt = GL_RGBA;
        type = GL_UNSIGNED_SHORT_4_4_4_4;
        bpp = 2u;
    } else if (internalformat == 0x8057 /* GL_RGB5_A1 */) {
        fmt = GL_RGBA;
        type = GL_UNSIGNED_SHORT_5_5_5_1;
        bpp = 2u;
    }

    if (target == GL_TEXTURE_CUBE_MAP) {
        // vitaGL only allocates level 0 for cubemaps anyway; skip wasted mip loops
        for (int face = 0; face < 6; face++) {
            glTexImage2D(GL_TEXTURE_CUBE_MAP_POSITIVE_X + face, 0, (GLint)fmt, width, height, 0, fmt, type, NULL);
        }
        vram_tex_set(g_bound_tex_cube, TEXK_CUBE, width, height, 1,
                     internalformat, vram_est_tex_bytes(width, height, bpp, 0, 1));
        return;
    }

    // M8 P6 VRAM policy:
    // - 2D UI/HUD/sprite textures (levels == 1): cap at max_tex_dim (512)
    // - 3D world/character mipmapped textures (levels > 1): cap at max_3d_tex_dim (256) using
    //   Unity's own pre-filtered mip level == shift (zero CPU resampling!) and drop sub-mips
    //   (eliminates +33..100% PO2 mip-chain VRAM & ~1200 wasted NULL sceGxmTransferDownscale calls).
    // - Never downscale screen-sized RenderTextures (g_disp_w x g_disp_h); any FBO attachment is
    //   also restored to full size in gl_shim_FramebufferTexture2D.
    GLsizei dim_cap = (levels > 1) ? g_cfg_max_3d_tex_dim : MAX_TEX_DIM_CAP;
    int shift = (target == GL_TEXTURE_2D && is_downscalable_color_ifmt(internalformat) &&
                 !(width == g_disp_w && height == g_disp_h) &&
                 !(width == 960 && height == 544) &&
                 !(levels == 1 && width == 840 && height == 476))
                ? tex_compute_downscale_shift(width, height, dim_cap) : 0;
    if (shift > 0) {
        GLsizei nw = width >> shift; if (nw < 1) nw = 1;
        GLsizei nh = height >> shift; if (nh < 1) nh = 1;
        if (g_bound_tex_2d < MAX_TRACKED_TEX) {
            g_tex_is_astc[g_bound_tex_2d] = 0;
            g_tex_downscaled[g_bound_tex_2d] = (uint8_t)shift;
            g_tex_mip_levels[g_bound_tex_2d] = (uint8_t)(levels > 255 ? 255 : levels);
            g_tex_is_rgb565[g_bound_tex_2d] = (uint8_t)use_565;
            g_tex_no_mips[g_bound_tex_2d] = 1;
            g_tex_is_depth_dummy[g_bound_tex_2d] = 0;
            g_tex_orig_w[g_bound_tex_2d] = (uint16_t)width;
            g_tex_orig_h[g_bound_tex_2d] = (uint16_t)height;
        }
        if (levels > shift) {
            __atomic_add_fetch(&g_lp_tex_mip_cand, 1u, __ATOMIC_RELAXED);
        }
        g_tex_downscaled_cnt++;
        uint64_t orig_bytes = (uint64_t)width * (uint64_t)height * 4ULL * (levels > 1 ? 4ULL : 3ULL) / 3ULL;
        uint64_t new_bytes  = (uint64_t)nw * (uint64_t)nh * (uint64_t)bpp;
        if (orig_bytes > new_bytes) g_tex_bytes_saved += (orig_bytes - new_bytes);
        if (g_tex_downscaled_cnt <= 24) {
            LOGI("[MEM-TEX] TexStorage2D downscaled tex=%u %dx%d (lvls=%d ifmt=0x%x%s) -> %dx%d (saved_total=%u KB)",
                 g_bound_tex_2d, (int)width, (int)height, (int)levels, (unsigned)internalformat,
                 use_565 ? "->565" : "", (int)nw, (int)nh, (unsigned)(g_tex_bytes_saved / 1024ULL));
        }
        glTexImage2D(target, 0, (GLint)fmt, nw, nh, 0, fmt, type, NULL);
        if (levels > 1) {
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        }
        vram_tex_set(g_bound_tex_2d, TEXK_DS, nw, nh, 1, internalformat, vram_est_tex_bytes(nw, nh, bpp, 0, 0));
        return;
    }

    if (target == GL_TEXTURE_2D && g_bound_tex_2d < MAX_TRACKED_TEX) {
        g_tex_is_astc[g_bound_tex_2d] = 0;
        g_tex_downscaled[g_bound_tex_2d] = 0;
        g_tex_mip_levels[g_bound_tex_2d] = (uint8_t)(levels > 255 ? 255 : levels);
        g_tex_is_rgb565[g_bound_tex_2d] = (uint8_t)use_565;
        g_tex_no_mips[g_bound_tex_2d] = 1;
        g_tex_is_depth_dummy[g_bound_tex_2d] = 0;
    }
    if (levels > 1 || bpp < 4u) {
        uint64_t orig_bytes = (uint64_t)width * (uint64_t)height * 4ULL * (levels > 1 ? 4ULL : 3ULL) / 3ULL;
        uint64_t new_bytes  = (uint64_t)width * (uint64_t)height * (uint64_t)bpp;
        if (orig_bytes > new_bytes) g_tex_bytes_saved += (orig_bytes - new_bytes);
    }
    glTexImage2D(target, 0, (GLint)fmt, width, height, 0, fmt, type, NULL);
    if (target == GL_TEXTURE_2D && levels > 1) {
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    }
    if (target == GL_TEXTURE_2D) {
        vram_tex_set(g_bound_tex_2d, TEXK_2D, width, height, 1, internalformat,
                     vram_est_tex_bytes(width, height, bpp, 0, 0));
    }
}

#define TEX_CACHE_MAGIC 0x58455456u // "VTEX"
#define TEX_CACHE_DIR   "ux0:data/implosion/tex_cache/v5"
#define TEX_CACHE_MAX_FILES 1024u

typedef struct {
    uint32_t magic;
    uint32_t version;
    uint32_t fmt_kind; // 1 = RGB565, 2 = RGBA8888, 3 = DXT1 (BC1), 4 = DXT5 (BC3)
    uint32_t data_sz;
    uint16_t w;
    uint16_t h;
    uint32_t reserved;
    uint64_t h0;
    uint64_t h1;
} TexCacheHdr;

static uint32_t g_tex_cache_writes = 0;
static uint32_t g_astc_upload_logs = 0;

static void astc_hash_key(GLenum ifmt, GLsizei w, GLsizei h, GLsizei nw, GLsizei nh,
                          GLsizei imageSize, const uint8_t *data, uint64_t *out_h0, uint64_t *out_h1) {
    uint64_t h0 = 14695981039346656037ULL;
    uint64_t h1 = 0x9e3779b97f4a7c15ULL;
    const uint32_t meta[6] = { (uint32_t)ifmt, (uint32_t)w, (uint32_t)h, (uint32_t)nw, (uint32_t)nh, (uint32_t)imageSize };
    for (int i = 0; i < 6; i++) {
        h0 = (h0 ^ meta[i]) * 1099511628211ULL;
        h1 = (h1 + meta[i]) * 0xbf58476d1ce4e5b9ULL;
    }
    const size_t n4 = (size_t)imageSize / 4u;
    const uint32_t *wptr = (const uint32_t *)data;
    if (((uintptr_t)data & 3u) == 0u) {
        for (size_t i = 0; i < n4; i++) {
            uint32_t v = wptr[i];
            h0 = (h0 ^ v) * 1099511628211ULL;
            h1 = (h1 ^ (v + (uint32_t)i)) * 0x94d049bb133111ebULL;
        }
    } else {
        for (size_t i = 0; i < n4; i++) {
            uint32_t v;
            memcpy(&v, data + i * 4u, 4u);
            h0 = (h0 ^ v) * 1099511628211ULL;
            h1 = (h1 ^ (v + (uint32_t)i)) * 0x94d049bb133111ebULL;
        }
    }
    for (size_t i = n4 * 4u; i < (size_t)imageSize; i++) {
        h0 = (h0 ^ data[i]) * 1099511628211ULL;
        h1 = (h1 ^ data[i]) * 0x94d049bb133111ebULL;
    }
    *out_h0 = h0;
    *out_h1 = h1;
}

static void upload_astc_texture(GLenum target, GLint level, GLenum internalformat,
                                GLsizei width, GLsizei height, GLsizei imageSize,
                                const void *data, int bw, int bh, int is_srgb,
                                uint64_t t_tex0) {
    int dec_shift = 0;
    int used_mip_skip = 0;
    if (target == GL_TEXTURE_2D) {
        int tracked = (g_bound_tex_2d < MAX_TRACKED_TEX);
        if (tracked && g_tex_is_astc[g_bound_tex_2d]) {
            uint8_t shift = g_tex_downscaled[g_bound_tex_2d];
            uint8_t lvls  = g_tex_mip_levels[g_bound_tex_2d];
            if (lvls > shift) {
                if (level != (GLint)shift) return;
                dec_shift = 0;
                used_mip_skip = (shift > 0);
            } else {
                if (level > 0) return;
                dec_shift = (int)shift;
            }
        } else {
            if (level > 0) return;
            dec_shift = tex_compute_downscale_shift(width, height, MAX_TEX_DIM_CAP);
            if (tracked) {
                g_tex_is_astc[g_bound_tex_2d] = 1;
                g_tex_downscaled[g_bound_tex_2d] = (uint8_t)dec_shift;
                g_tex_mip_levels[g_bound_tex_2d] = 0;
                g_tex_no_mips[g_bound_tex_2d] = 1;
                g_tex_is_depth_dummy[g_bound_tex_2d] = 0;
                g_tex_orig_w[g_bound_tex_2d] = (uint16_t)width;
                g_tex_orig_h[g_bound_tex_2d] = (uint16_t)height;
            }
        }
    } else {
        if (level > 0) return;
        dec_shift = 0;
    }

    GLsizei nw = width >> dec_shift; if (nw < 1) nw = 1;
    GLsizei nh = height >> dec_shift; if (nh < 1) nh = 1;

    if (!data) {
        glTexImage2D(target, 0, GL_RGBA, nw, nh, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
        if (target == GL_TEXTURE_2D) {
            if (g_bound_tex_2d < MAX_TRACKED_TEX) g_tex_is_rgb565[g_bound_tex_2d] = 0;
            vram_tex_set(g_bound_tex_2d, dec_shift > 0 ? TEXK_DS : TEXK_2D, nw, nh, 1,
                         internalformat, vram_est_tex_bytes(nw, nh, 4, 0, 0));
        }
        return;
    }
    if (imageSize <= 0) return;

    maybe_draw_blocking_load_overlay(1);

    uint8_t *scratch = ensure_ds_scratch((size_t)nw * (size_t)nh * 4u);
    if (!scratch) return;

    __atomic_add_fetch(&g_lp_astc_cnt, 1u, __ATOMIC_RELAXED);

    // Only disk-cache heavy >=1024x1024 CPU-downscaled mip-0 decodes in v5; when DXT1/DXT5
    // hardware compression is enabled (v6), compress POT ASTC textures >= 64x64 into native
    // SGX543 BC1 (4 bpp) / BC3 (8 bpp) — 4x-8x smaller VRAM & 4x-8x faster cache reads.
    int is_3d_tex = (target == GL_TEXTURE_2D && g_bound_tex_2d < MAX_TRACKED_TEX && g_tex_mip_levels[g_bound_tex_2d] > 1);
    int allow_565 = is_3d_tex && (nw > 128 || nh > 128);
    int allow_dxt = g_cfg_dxt_compress && (target == GL_TEXTURE_2D) &&
                    nw >= 64 && nh >= 64 && nw <= 2048 && nh <= 2048 &&
                    ((nw & (nw - 1)) == 0) && ((nh & (nh - 1)) == 0);
    int legacy_cache = (target == GL_TEXTURE_2D) && (dec_shift > 0) && ((uint64_t)width * (uint64_t)height >= 1024ULL * 1024ULL);
    int wide_cache = g_cfg_tex_cache_wide && !legacy_cache && target == GL_TEXTURE_2D &&
                     (uint64_t)width * (uint64_t)height >= 512ULL * 512ULL;
    int dxt_cache = allow_dxt && ((uint64_t)nw * (uint64_t)nh >= 256ULL * 256ULL);
    int use_cache = dxt_cache || legacy_cache || wide_cache;
    uint64_t h0 = 0, h1 = 0;
    char cpath[128];
    int cache_hit = 0;
    int use_565 = 0;
    int dxt_mode = 0; // 0 = uncompressed, 1 = DXT1 (BC1), 2 = DXT5 (BC3)
    size_t payload_sz = 0;

    if (use_cache) {
        astc_hash_key(internalformat, width, height, nw, nh, imageSize, (const uint8_t *)data, &h0, &h1);
        if (dxt_cache) {
            h0 ^= 0x510e527fade682d1ULL;
            h1 ^= 0x9b05688c2b3e6c1fULL;
            snprintf(cpath, sizeof(cpath), "ux0:data/implosion/tex_cache/v6/%016llx.vtex",
                     (unsigned long long)h0);
        } else {
            if (wide_cache) {
                h0 ^= allow_565 ? 0x6a09e667f3bcc909ULL : 0xbb67ae8584caa73bULL;
                h1 ^= allow_565 ? 0x3c6ef372fe94f82bULL : 0xa54ff53a5f1d36f1ULL;
            }
            snprintf(cpath, sizeof(cpath), "ux0:data/implosion/tex_cache/%s/%016llx.vtex",
                     wide_cache ? "v5wide" : "v5", (unsigned long long)h0);
        }
        SceUID fd = sceIoOpen(cpath, SCE_O_RDONLY, 0);
        if (fd >= 0) {
            TexCacheHdr hdr = {0};
            int hr = sceIoRead(fd, &hdr, sizeof(hdr));
            uint32_t exp_ver = dxt_cache ? 6u : 5u;
            int fmt_ok = dxt_cache
                ? (hdr.fmt_kind == 3u || hdr.fmt_kind == 4u)
                : ((hdr.fmt_kind == 2u) || (hdr.fmt_kind == 1u && allow_565));
            if (hr == (int)sizeof(hdr) &&
                hdr.magic == TEX_CACHE_MAGIC && hdr.version == exp_ver &&
                hdr.w == (uint16_t)nw && hdr.h == (uint16_t)nh &&
                hdr.h0 == h0 && hdr.h1 == h1 && fmt_ok) {
                uint32_t exp_sz = 0;
                if (hdr.fmt_kind == 3u)      exp_sz = ((uint32_t)nw / 4u) * ((uint32_t)nh / 4u) * 8u;
                else if (hdr.fmt_kind == 4u) exp_sz = ((uint32_t)nw / 4u) * ((uint32_t)nh / 4u) * 16u;
                else                         exp_sz = (uint32_t)nw * (uint32_t)nh * ((hdr.fmt_kind == 1u) ? 2u : 4u);
                if (hdr.data_sz == exp_sz) {
                    size_t got = 0;
                    while (got < exp_sz) {
                        int r = sceIoRead(fd, scratch + got, (SceSize)(exp_sz - got));
                        if (r <= 0) break;
                        got += (size_t)r;
                    }
                    if (got == exp_sz) {
                        cache_hit = 1;
                        if (hdr.fmt_kind == 3u) dxt_mode = 1;
                        else if (hdr.fmt_kind == 4u) dxt_mode = 2;
                        else use_565 = (hdr.fmt_kind == 1u) ? 1 : 0;
                        payload_sz = exp_sz;
                        __atomic_add_fetch(&g_lp_astc_hits, 1u, __ATOMIC_RELAXED);
                    }
                }
            }
            sceIoClose(fd);
            if (!cache_hit) sceIoRemove(cpath);
        }
    }

    uint64_t t_cpu0 = sceKernelGetProcessTimeWide();
    if (!cache_hit) {
        int out_nw = nw, out_nh = nh, has_alpha = 1;
        if (!astc_decode_and_downscale((const uint8_t *)data, (size_t)imageSize,
                                       (int)width, (int)height, bw, bh, is_srgb,
                                       dec_shift, scratch, &out_nw, &out_nh, &has_alpha)) {
            return;
        }
        nw = out_nw;
        nh = out_nh;
        allow_dxt = g_cfg_dxt_compress && (target == GL_TEXTURE_2D) &&
                    nw >= 64 && nh >= 64 && nw <= 2048 && nh <= 2048 &&
                    ((nw & (nw - 1)) == 0) && ((nh & (nh - 1)) == 0);
        allow_565 = is_3d_tex && (nw > 128 || nh > 128);
        if (allow_dxt) {
            int is_dxt5 = has_alpha ? 1 : 0;
            astc_pack_rgba_to_dxt(scratch, scratch, nw, nh, is_dxt5);
            dxt_mode = is_dxt5 ? 2 : 1;
            use_565 = 0;
            payload_sz = ((size_t)nw / 4u) * ((size_t)nh / 4u) * (is_dxt5 ? 16u : 8u);
        } else if (allow_565 && !has_alpha) {
            astc_pack_rgba_to_rgb565(scratch, (uint16_t *)scratch, nw, nh);
            use_565 = 1;
            payload_sz = (size_t)nw * (size_t)nh * 2u;
        } else {
            use_565 = 0;
            payload_sz = (size_t)nw * (size_t)nh * 4u;
        }
        uint64_t t_cpu1 = sceKernelGetProcessTimeWide();
        __atomic_add_fetch(&g_lp_tex_ds_cnt, 1u, __ATOMIC_RELAXED);
        if (t_cpu1 > t_cpu0) __atomic_add_fetch(&g_lp_tex_ds_cpu_us, (t_cpu1 - t_cpu0), __ATOMIC_RELAXED);

        int write_cache = use_cache && (!dxt_cache || dxt_mode != 0);
        SceIoDevInfo devinfo;
        int space_ok = write_cache && sceIoDevctl("ux0:", 0x3001, NULL, 0, &devinfo, sizeof(devinfo)) >= 0 &&
                       devinfo.free_size >= (SceOff)(payload_sz + 32u * 1024u * 1024u);
        if (write_cache && !space_ok) LOGW("[TEX-CACHE] write skipped: free-space query failed or reserve too low size=%u", (unsigned)payload_sz);
        if (write_cache && space_ok && g_tex_cache_writes < TEX_CACHE_MAX_FILES && payload_sz <= 4u * 1024u * 1024u) {
            char tpath[140];
            snprintf(tpath, sizeof(tpath), "%s.tmp", cpath);
            SceUID wfd = sceIoOpen(tpath, SCE_O_WRONLY | SCE_O_CREAT | SCE_O_TRUNC, 0777);
            if (wfd >= 0) {
                TexCacheHdr hdr;
                memset(&hdr, 0, sizeof(hdr));
                hdr.magic    = TEX_CACHE_MAGIC;
                hdr.version  = dxt_mode ? 6u : 5u;
                hdr.fmt_kind = (dxt_mode == 1) ? 3u : ((dxt_mode == 2) ? 4u : (use_565 ? 1u : 2u));
                hdr.data_sz  = (uint32_t)payload_sz;
                hdr.w        = (uint16_t)nw;
                hdr.h        = (uint16_t)nh;
                hdr.h0       = h0;
                hdr.h1       = h1;
                int wh = sceIoWrite(wfd, &hdr, sizeof(hdr));
                size_t wrote = 0;
                if (wh == (int)sizeof(hdr)) {
                    while (wrote < payload_sz) {
                        int w1 = sceIoWrite(wfd, scratch + wrote, (SceSize)(payload_sz - wrote));
                        if (w1 <= 0) break;
                        wrote += (size_t)w1;
                    }
                }
                sceIoClose(wfd);
                if (wh == (int)sizeof(hdr) && wrote == payload_sz) {
                    sceIoRemove(cpath);
                    if (sceIoRename(tpath, cpath) >= 0) g_tex_cache_writes++;
                    else { LOGW("[TEX-CACHE] rename failed %s", cpath); sceIoRemove(tpath); }
                } else {
                    LOGW("[TEX-CACHE] short write %s wanted=%u got=%u header=%d", cpath, (unsigned)payload_sz, (unsigned)wrote, wh);
                    sceIoRemove(tpath);
                }
            } else LOGW("[TEX-CACHE] open failed %s rc=0x%x", tpath, (unsigned)wfd);
        }
    }

    if (dxt_mode == 1) {
        glCompressedTexImage2D(target, 0, GL_COMPRESSED_RGB_S3TC_DXT1_EXT, nw, nh, 0, (GLsizei)payload_sz, scratch);
    } else if (dxt_mode == 2) {
        glCompressedTexImage2D(target, 0, GL_COMPRESSED_RGBA_S3TC_DXT5_EXT, nw, nh, 0, (GLsizei)payload_sz, scratch);
    } else if (use_565) {
        glTexImage2D(target, 0, GL_RGB, nw, nh, 0, GL_RGB, GL_UNSIGNED_SHORT_5_6_5, scratch);
    } else {
        glTexImage2D(target, 0, GL_RGBA, nw, nh, 0, GL_RGBA, GL_UNSIGNED_BYTE, scratch);
    }

    if (target == GL_TEXTURE_2D) {
        if (g_bound_tex_2d < MAX_TRACKED_TEX) {
            g_tex_is_rgb565[g_bound_tex_2d] = (uint8_t)use_565;
            if (g_tex_no_mips[g_bound_tex_2d]) {
                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
            }
        }
        uint32_t orig_w = (g_bound_tex_2d < MAX_TRACKED_TEX && g_tex_orig_w[g_bound_tex_2d]) ? g_tex_orig_w[g_bound_tex_2d] : (uint32_t)width;
        uint32_t orig_h = (g_bound_tex_2d < MAX_TRACKED_TEX && g_tex_orig_h[g_bound_tex_2d]) ? g_tex_orig_h[g_bound_tex_2d] : (uint32_t)height;
        uint64_t rgba_orig = (uint64_t)orig_w * (uint64_t)orig_h * 4ULL;
        uint64_t new_b     = (dxt_mode != 0) ? (uint64_t)payload_sz : ((uint64_t)nw * (uint64_t)nh * (uint64_t)(use_565 ? 2u : 4u));
        if (rgba_orig > new_b) g_tex_bytes_saved += (rgba_orig - new_b);
        if (dec_shift > 0 || used_mip_skip) g_tex_downscaled_cnt++;
        if (dxt_mode != 0) {
            vram_tex_set(g_bound_tex_2d, TEXK_COMP, nw, nh, 1,
                         dxt_mode == 1 ? GL_COMPRESSED_RGB_S3TC_DXT1_EXT : GL_COMPRESSED_RGBA_S3TC_DXT5_EXT,
                         (uint32_t)payload_sz);
        } else {
            uint32_t bpp = use_565 ? 2u : 4u;
            vram_tex_set(g_bound_tex_2d, (dec_shift > 0 || used_mip_skip) ? TEXK_DS : TEXK_2D,
                         nw, nh, 1, internalformat, vram_est_tex_bytes(nw, nh, bpp, 0, 0));
        }
    }

    if (used_mip_skip) {
        __atomic_add_fetch(&g_lp_tex_mip_sk, 1u, __ATOMIC_RELAXED);
    }
    uint64_t t_tex1 = sceKernelGetProcessTimeWide();
    __atomic_add_fetch(&g_lp_tex_uploads, 1u, __ATOMIC_RELAXED);
    if (t_tex1 > t_tex0) __atomic_add_fetch(&g_lp_tex_total_us, (t_tex1 - t_tex0), __ATOMIC_RELAXED);

    if (++g_astc_upload_logs <= 20u) {
        const char *fmt_str = (dxt_mode == 1) ? "DXT1" : ((dxt_mode == 2) ? "DXT5" : (use_565 ? "RGB565" : "RGBA8"));
        LOGI("[ASTC-TEX] #%u tex=%u fmt=0x%x(%dx%d) %dx%d(lvl=%d)->%dx%d %s dt=%.1fms (%s%s)",
             g_astc_upload_logs, g_bound_tex_2d, (unsigned)internalformat, bw, bh,
             (int)width, (int)height, (int)level, (int)nw, (int)nh,
             fmt_str, (double)(t_tex1 - t_tex0) / 1000.0,
             cache_hit ? "CACHE-HIT" : "DECODE", used_mip_skip ? "+MIPSK" : "");
    }
    loadprof_tick(t_tex1, cache_hit ? "astc_hit" : "astc", 0);
}

static void gl_shim_CompressedTexImage2D(GLenum target, GLint level, GLenum internalformat, GLsizei width, GLsizei height, GLint border, GLsizei imageSize, const void *data) {
    diag_op(5,(unsigned)(width),(unsigned)(height));
    uint64_t t_tex0 = sceKernelGetProcessTimeWide();
    int bw = 0, bh = 0, is_srgb = 0;
    if (astc_get_format_info(internalformat, &bw, &bh, &is_srgb)) {
        upload_astc_texture(target, level, internalformat, width, height, imageSize, data, bw, bh, is_srgb, t_tex0);
        return;
    }
    if (level == 0 && data) maybe_draw_blocking_load_overlay(1);
    g_comp_tex_cnt++;
    g_comp_tex_bytes += (imageSize > 0) ? (uint64_t)imageSize : 0ULL;
    GLenum mfmt = map_compressed_fmt(internalformat);
    if (g_comp_tex_cnt <= 16) {
        LOGI("[MEM-TEX] CompressedTexImage2D #%u: fmt=0x%x->0x%x %dx%d lvl=%d sz=%d",
             g_comp_tex_cnt, (unsigned)internalformat, (unsigned)mfmt, (int)width, (int)height, (int)level, (int)imageSize);
    }
    glCompressedTexImage2D(target, level, mfmt, width, height, border, imageSize, data);
    if (target == GL_TEXTURE_2D) {
        uint32_t est;
        if (mfmt == 0x9278 /* GL_COMPRESSED_RGBA8_ETC2_EAC -> decoded to RGBA8 in vitaGL */) {
            est = vram_est_tex_bytes(width, height, 4, level > 0, 0);
        } else {
            uint32_t pw = vram_next_po2((uint32_t)(width > 0 ? width : 1));
            uint32_t ph = vram_next_po2((uint32_t)(height > 0 ? height : 1));
            est = ((pw + 3u) / 4u) * ((ph + 3u) / 4u) * 8u;
            if (level > 0) est = (est * 4u) / 3u;
        }
        if (level == 0) {
            vram_tex_set(g_bound_tex_2d, TEXK_COMP, width, height, 1, mfmt, est);
        } else if (g_bound_tex_2d < MAX_TRACKED_TEX && g_tex_cur_w[g_bound_tex_2d]) {
            uint32_t w0 = g_tex_cur_w[g_bound_tex_2d], h0 = g_tex_cur_h[g_bound_tex_2d];
            uint32_t est_m = (mfmt == 0x9278)
                ? vram_est_tex_bytes((GLsizei)w0, (GLsizei)h0, 4, 1, 0)
                : ((((vram_next_po2(w0) + 3u) / 4u) * ((vram_next_po2(h0) + 3u) / 4u) * 8u * 4u) / 3u);
            vram_tex_set(g_bound_tex_2d, TEXK_COMP, (GLsizei)w0, (GLsizei)h0, (uint8_t)(level + 1), mfmt, est_m);
        }
    }
    if (data) {
        uint64_t t_tex1 = sceKernelGetProcessTimeWide();
        __atomic_add_fetch(&g_lp_tex_uploads, 1u, __ATOMIC_RELAXED);
        if (t_tex1 > t_tex0) __atomic_add_fetch(&g_lp_tex_total_us, (t_tex1 - t_tex0), __ATOMIC_RELAXED);
        loadprof_tick(t_tex1, "ctex", 0);
    }
}

static void gl_shim_CompressedTexSubImage2D(GLenum target, GLint level, GLint xo, GLint yo, GLsizei w, GLsizei h, GLenum fmt, GLsizei sz, const void *data) {
    diag_op(6,(unsigned)(w),(unsigned)(h));
    if (xo == 0 && yo == 0 && data && sz > 0) {
        gl_shim_CompressedTexImage2D(target, level, fmt, w, h, 0, sz, data);
    }
}

static void gl_shim_TexSubImage2D(GLenum target, GLint level, GLint xo, GLint yo, GLsizei w, GLsizei h, GLenum fmt, GLenum type, const void *data) {
    diag_op(6, (unsigned)(w), (unsigned)(h));
    uint64_t t_tex0 = sceKernelGetProcessTimeWide();
    if (level == 0 && data) maybe_draw_blocking_load_overlay(1);
    int is_2d_tracked = (target == GL_TEXTURE_2D && g_bound_tex_2d < MAX_TRACKED_TEX);
    if (is_2d_tracked && g_tex_is_depth_dummy[g_bound_tex_2d]) return;
    uint8_t shift   = is_2d_tracked ? g_tex_downscaled[g_bound_tex_2d] : 0;
    uint8_t lvls    = is_2d_tracked ? g_tex_mip_levels[g_bound_tex_2d] : 0;
    uint8_t use_565 = is_2d_tracked ? g_tex_is_rgb565[g_bound_tex_2d]  : 0;
    uint8_t no_mips = is_2d_tracked ? g_tex_no_mips[g_bound_tex_2d]    : 0;
    size_t conv_sz = 0;
    if (shift > 0) {
        // M8 P2/P6 mip-skip: when TexStorage2D declared a mip chain with levels > shift, Unity uploads
        // pre-filtered mip level == shift right after mip 0 -> skip mip 0 CPU resampling completely!
        if (lvls > shift) {
            if (level != (GLint)shift) return;
            if (use_565) {
                if (fmt == GL_RGB && type == GL_UNSIGNED_SHORT_5_6_5) {
                    glTexSubImage2D(target, 0, xo, yo, w, h, GL_RGB, GL_UNSIGNED_SHORT_5_6_5, data);
                } else {
                    uint16_t *c565 = convert_to_rgb565(w, h, fmt, type, data, &conv_sz);
                    if (c565) {
                        glTexSubImage2D(target, 0, xo, yo, w, h, GL_RGB, GL_UNSIGNED_SHORT_5_6_5, c565);
                        release_conv_buf((uint8_t *)c565, conv_sz);
                    }
                }
            } else {
                uint8_t *conv = convert_to_rgba8(g_bound_tex_2d, w, h, fmt, type, data, &conv_sz);
                const void *src_ptr = conv ? (const void *)conv : data;
                GLenum ufmt  = conv ? GL_RGBA : fmt;
                GLenum utype = conv ? GL_UNSIGNED_BYTE : type;
                glTexSubImage2D(target, 0, xo, yo, w, h, ufmt, utype, src_ptr);
                release_conv_buf(conv, conv_sz);
            }
            uint64_t t_tex1 = sceKernelGetProcessTimeWide();
            __atomic_add_fetch(&g_lp_tex_mip_sk, 1u, __ATOMIC_RELAXED);
            __atomic_add_fetch(&g_lp_tex_uploads, 1u, __ATOMIC_RELAXED);
            if (t_tex1 > t_tex0) __atomic_add_fetch(&g_lp_tex_total_us, (t_tex1 - t_tex0), __ATOMIC_RELAXED);
            loadprof_tick(t_tex1, "mipsk", 0);
            return;
        }
        if (level > 0) return; // sub-mips dropped for downscaled texture
        uint64_t t_cpu0 = sceKernelGetProcessTimeWide();
        if (fmt == GL_RGB && type == GL_UNSIGNED_BYTE && data) {
            GLsizei nw = w, nh = h;
            if (use_565) {
                uint16_t *ds = downscale_rgb8_to_rgb565_shift((const uint8_t *)data, w, h, shift, &nw, &nh);
                uint64_t t_cpu1 = sceKernelGetProcessTimeWide();
                if (ds) {
                    __atomic_add_fetch(&g_lp_tex_ds_cnt, 1u, __ATOMIC_RELAXED);
                    if (t_cpu1 > t_cpu0) __atomic_add_fetch(&g_lp_tex_ds_cpu_us, (t_cpu1 - t_cpu0), __ATOMIC_RELAXED);
                    glTexSubImage2D(target, 0, xo >> shift, yo >> shift, nw, nh, GL_RGB, GL_UNSIGNED_SHORT_5_6_5, ds);
                    uint64_t t_tex1 = sceKernelGetProcessTimeWide();
                    __atomic_add_fetch(&g_lp_tex_uploads, 1u, __ATOMIC_RELAXED);
                    if (t_tex1 > t_tex0) __atomic_add_fetch(&g_lp_tex_total_us, (t_tex1 - t_tex0), __ATOMIC_RELAXED);
                    loadprof_tick(t_tex1, "subds565", 0);
                    return;
                }
            } else {
                uint8_t *ds = downscale_rgb8_to_rgba8_shift((const uint8_t *)data, w, h, shift, &nw, &nh);
                uint64_t t_cpu1 = sceKernelGetProcessTimeWide();
                if (ds) {
                    __atomic_add_fetch(&g_lp_tex_ds_cnt, 1u, __ATOMIC_RELAXED);
                    if (t_cpu1 > t_cpu0) __atomic_add_fetch(&g_lp_tex_ds_cpu_us, (t_cpu1 - t_cpu0), __ATOMIC_RELAXED);
                    glTexSubImage2D(target, 0, xo >> shift, yo >> shift, nw, nh, GL_RGBA, GL_UNSIGNED_BYTE, ds);
                    uint64_t t_tex1 = sceKernelGetProcessTimeWide();
                    __atomic_add_fetch(&g_lp_tex_uploads, 1u, __ATOMIC_RELAXED);
                    if (t_tex1 > t_tex0) __atomic_add_fetch(&g_lp_tex_total_us, (t_tex1 - t_tex0), __ATOMIC_RELAXED);
                    loadprof_tick(t_tex1, "subds", 0);
                    return;
                }
            }
        }
        uint8_t *conv = convert_to_rgba8(g_bound_tex_2d, w, h, fmt, type, data, &conv_sz);
        const uint8_t *rgba_src = conv ? conv : ((fmt == GL_RGBA && type == GL_UNSIGNED_BYTE) ? (const uint8_t *)data : NULL);
        if (rgba_src) {
            GLsizei nw = w, nh = h;
            uint8_t *ds = downscale_rgba8_shift(rgba_src, w, h, shift, &nw, &nh);
            uint64_t t_cpu1 = sceKernelGetProcessTimeWide();
            if (ds) {
                __atomic_add_fetch(&g_lp_tex_ds_cnt, 1u, __ATOMIC_RELAXED);
                if (t_cpu1 > t_cpu0) __atomic_add_fetch(&g_lp_tex_ds_cpu_us, (t_cpu1 - t_cpu0), __ATOMIC_RELAXED);
                if (use_565) {
                    size_t c2_sz = 0;
                    uint16_t *c565 = convert_to_rgb565(nw, nh, GL_RGBA, GL_UNSIGNED_BYTE, ds, &c2_sz);
                    if (c565) {
                        glTexSubImage2D(target, 0, xo >> shift, yo >> shift, nw, nh, GL_RGB, GL_UNSIGNED_SHORT_5_6_5, c565);
                        release_conv_buf((uint8_t *)c565, c2_sz);
                    }
                } else {
                    glTexSubImage2D(target, 0, xo >> shift, yo >> shift, nw, nh, GL_RGBA, GL_UNSIGNED_BYTE, ds);
                }
                release_conv_buf(conv, conv_sz);
                uint64_t t_tex1 = sceKernelGetProcessTimeWide();
                __atomic_add_fetch(&g_lp_tex_uploads, 1u, __ATOMIC_RELAXED);
                if (t_tex1 > t_tex0) __atomic_add_fetch(&g_lp_tex_total_us, (t_tex1 - t_tex0), __ATOMIC_RELAXED);
                loadprof_tick(t_tex1, "subds", 0);
                return;
            }
        }
        release_conv_buf(conv, conv_sz);
        return;
    }
    if (level > 0 && (no_mips || (is_2d_tracked && g_tex_mip_levels[g_bound_tex_2d] > 1))) return; // sub-mips dropped or generated via glGenerateMipmap
    if (use_565) {
        if (fmt == GL_RGB && type == GL_UNSIGNED_SHORT_5_6_5) {
            glTexSubImage2D(target, level, xo, yo, w, h, GL_RGB, GL_UNSIGNED_SHORT_5_6_5, data);
        } else {
            uint16_t *c565 = convert_to_rgb565(w, h, fmt, type, data, &conv_sz);
            if (c565) {
                glTexSubImage2D(target, level, xo, yo, w, h, GL_RGB, GL_UNSIGNED_SHORT_5_6_5, c565);
                release_conv_buf((uint8_t *)c565, conv_sz);
            } else {
                glTexSubImage2D(target, level, xo, yo, w, h, fmt, type, data);
            }
        }
        if (data) {
            uint64_t t_tex1 = sceKernelGetProcessTimeWide();
            __atomic_add_fetch(&g_lp_tex_uploads, 1u, __ATOMIC_RELAXED);
            if (t_tex1 > t_tex0) __atomic_add_fetch(&g_lp_tex_total_us, (t_tex1 - t_tex0), __ATOMIC_RELAXED);
            loadprof_tick(t_tex1, "sub565", 0);
        }
        return;
    }
    uint8_t *conv = convert_to_rgba8(g_bound_tex_2d, w, h, fmt, type, data, &conv_sz);
    if (conv) {
        glTexSubImage2D(target, level, xo, yo, w, h, GL_RGBA, GL_UNSIGNED_BYTE, conv);
        release_conv_buf(conv, conv_sz);
        uint64_t t_tex1 = sceKernelGetProcessTimeWide();
        __atomic_add_fetch(&g_lp_tex_uploads, 1u, __ATOMIC_RELAXED);
        if (t_tex1 > t_tex0) __atomic_add_fetch(&g_lp_tex_total_us, (t_tex1 - t_tex0), __ATOMIC_RELAXED);
        loadprof_tick(t_tex1, "sub", 0);
        return;
    }
    glTexSubImage2D(target, level, xo, yo, w, h, fmt, type, data);
    if (data) {
        uint64_t t_tex1 = sceKernelGetProcessTimeWide();
        __atomic_add_fetch(&g_lp_tex_uploads, 1u, __ATOMIC_RELAXED);
        if (t_tex1 > t_tex0) __atomic_add_fetch(&g_lp_tex_total_us, (t_tex1 - t_tex0), __ATOMIC_RELAXED);
        loadprof_tick(t_tex1, "sub", 0);
    }
}
static GLuint g_dummy_depth_fbo_color_tex = 0;

static void ensure_dummy_color_attachment(GLenum target) {
    if (glCheckFramebufferStatus(target) == GL_FRAMEBUFFER_COMPLETE) return;
    if (g_dummy_depth_fbo_color_tex == 0) {
        GLuint prev_tex = g_bound_tex_2d;
        glGenTextures(1, &g_dummy_depth_fbo_color_tex);
        glBindTexture(GL_TEXTURE_2D, g_dummy_depth_fbo_color_tex);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 64, 64, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
        glBindTexture(GL_TEXTURE_2D, prev_tex);
    }
    glFramebufferTexture2D(target, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, g_dummy_depth_fbo_color_tex, 0);
}

static void gl_shim_FramebufferTexture2D(GLenum target, GLenum att, GLenum textarget, GLuint tex, GLint level) {
    if (g_draw_cnt < 5) LOGI("[GL] glFramebufferTexture2D(t=0x%x, att=0x%x, tex=%u, lvl=%d)", target, att, tex, (int)level);
    if (att == 0x8D00 /* GL_DEPTH_ATTACHMENT */ ||
        att == 0x8D20 /* GL_STENCIL_ATTACHMENT */ ||
        att == 0x821A /* GL_DEPTH_STENCIL_ATTACHMENT */) {
        // vitaGL only supports GL_COLOR_ATTACHMENT0; ensure depth-only FBOs have a valid color tex
        // so scene_reset() never dereferences active_write_fb->tex == NULL.
        if (tex != 0) ensure_dummy_color_attachment(target);
        return;
    }
    if (att == GL_COLOR_ATTACHMENT0 && tex == 0) {
        // Keep dummy color tex bound rather than setting active_write_fb->tex = NULL on depth-only FBOs
        ensure_dummy_color_attachment(target);
        return;
    }
    // If a RenderTexture was downscaled in glTexStorage2D before being bound as an FBO color target,
    // restore its exact original resolution so camera viewports and post-process passes match 1:1.
    if (att == GL_COLOR_ATTACHMENT0 && tex > 0 && tex < MAX_TRACKED_TEX &&
        g_tex_downscaled[tex] > 0 && g_tex_orig_w[tex] > 0 && g_tex_orig_h[tex] > 0) {
        GLsizei ow = (GLsizei)g_tex_orig_w[tex];
        GLsizei oh = (GLsizei)g_tex_orig_h[tex];
        GLuint prev_tex = g_bound_tex_2d;
        int use_565 = g_tex_is_rgb565[tex];
        glBindTexture(GL_TEXTURE_2D, tex);
        if (use_565) {
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB, ow, oh, 0, GL_RGB, GL_UNSIGNED_SHORT_5_6_5, NULL);
        } else {
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, ow, oh, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
        }
        glBindTexture(GL_TEXTURE_2D, prev_tex);
        g_tex_downscaled[tex] = 0;
        g_tex_mip_levels[tex] = 0;
        LOGI("[MEM-TEX] Restored FBO RenderTexture tex=%u to full %dx%d%s", tex, (int)ow, (int)oh, use_565 ? " (RGB565)" : "");
        vram_tex_set(tex, TEXK_RT, ow, oh, 1, use_565 ? 0x8D62 : GL_RGBA, vram_est_tex_bytes(ow, oh, use_565 ? 2 : 4, 0, 0));
    } else if (att == GL_COLOR_ATTACHMENT0 && tex > 0 && tex < MAX_TRACKED_TEX && g_tex_kind[tex] != TEXK_RT) {
        GLsizei tw = g_tex_cur_w[tex] ? (GLsizei)g_tex_cur_w[tex] : g_disp_w;
        GLsizei th = g_tex_cur_h[tex] ? (GLsizei)g_tex_cur_h[tex] : g_disp_h;
        uint32_t rt_bpp = g_tex_is_rgb565[tex] ? 2u : 4u;
        vram_tex_set(tex, TEXK_RT, tw, th, 1, g_tex_ifmt[tex] ? g_tex_ifmt[tex] : GL_RGBA,
                     vram_est_tex_bytes(tw, th, rt_bpp, 0, 0));
    }
    glFramebufferTexture2D(target, att, textarget, tex, level);
}
static void gl_shim_FramebufferRenderbuffer(GLenum target, GLenum att, GLenum rbtarget, GLuint rb) {
    if (att == 0x8D00 /* GL_DEPTH_ATTACHMENT */ ||
        att == 0x8D20 /* GL_STENCIL_ATTACHMENT */ ||
        att == 0x821A /* GL_DEPTH_STENCIL_ATTACHMENT */) {
        if (rb != 0) ensure_dummy_color_attachment(target);
    }
    glFramebufferRenderbuffer(target, att, rbtarget, rb);
}
static GLenum gl_shim_CheckFramebufferStatus(GLenum target) {
    GLenum st = glCheckFramebufferStatus(target);
    if (g_draw_cnt < 5) LOGI("[GL] glCheckFramebufferStatus(0x%x) -> 0x%x", target, st);
    return st;
}
static void gl_shim_Viewport(GLint x, GLint y, GLsizei w, GLsizei h) {
    if (g_draw_cnt < 5) LOGI("[GL] glViewport(%d, %d, %d, %d)", (int)x, (int)y, (int)w, (int)h);
    if (g_cfg_gl_state_filter && (g_gl_st_inited & (1u << 0)) &&
        g_st_vp_x == x && g_st_vp_y == y && g_st_vp_w == w && g_st_vp_h == h) {
        g_gl_state_skipped++;
        return;
    }
    g_st_vp_x = x; g_st_vp_y = y; g_st_vp_w = w; g_st_vp_h = h;
    g_gl_st_inited |= (1u << 0);
    glViewport(x, y, w, h);
}
static void gl_shim_Scissor(GLint x, GLint y, GLsizei w, GLsizei h) {
    if (g_cfg_gl_state_filter && (g_gl_st_inited & (1u << 1)) &&
        g_st_sc_x == x && g_st_sc_y == y && g_st_sc_w == w && g_st_sc_h == h) {
        g_gl_state_skipped++;
        return;
    }
    g_st_sc_x = x; g_st_sc_y = y; g_st_sc_w = w; g_st_sc_h = h;
    g_gl_st_inited |= (1u << 1);
    glScissor(x, y, w, h);
}
static void gl_shim_UseProgram(GLuint prog) {
    if (g_cfg_gl_state_filter && (g_gl_st_inited & (1u << 2)) && g_st_program == prog) {
        g_gl_state_skipped++;
        return;
    }
    g_st_program = prog;
    g_gl_st_inited |= (1u << 2);
    glUseProgram(prog);
}
static void gl_shim_BindFramebuffer(GLenum target, GLuint fb) {
    if (target == GL_FRAMEBUFFER || target == 0x8CA9 /* GL_DRAW_FRAMEBUFFER */) {
        if (g_is_vita3k && g_st_draw_fbo != fb && g_vita3k_new_tex_in_scene > 0u) {
            glFinish();
            g_vita3k_new_tex_in_scene = 0;
        }
        g_st_draw_fbo = fb;
    }
    glBindFramebuffer(target, fb);
}
static int is_unsupported_vgl_cap(GLenum cap) {
    switch (cap) {
        case 0x0BD0: // GL_DITHER
        case 0x809D: // GL_MULTISAMPLE
        case 0x809E: // GL_SAMPLE_ALPHA_TO_COVERAGE
        case 0x80A0: // GL_SAMPLE_COVERAGE
        case 0x8C89: // GL_RASTERIZER_DISCARD
        case 0x8D69: // GL_PRIMITIVE_RESTART_FIXED_INDEX
        case 0x8DB9: // GL_FRAMEBUFFER_SRGB
            return 1;
        default:
            return 0;
    }
}

static void gl_shim_PixelStorei(GLenum pname, GLint param) {
    // vitaGL's glPixelStorei only supports GL_UNPACK_ROW_LENGTH (0x0CF2) and sets GL_INVALID_ENUM
    // for standard ES2/ES3 alignment pnames (GL_PACK_ALIGNMENT 0x0D05, GL_UNPACK_ALIGNMENT 0x0CF5),
    // which caused 300+ Unity OPENGL NATIVE PLUG-IN ERROR logs per session (L2).
    if (pname == 0x0CF2 /* GL_UNPACK_ROW_LENGTH */) {
        glPixelStorei(pname, param);
        return;
    }
    switch (pname) {
        case 0x0D05: // GL_PACK_ALIGNMENT
        case 0x0CF5: // GL_UNPACK_ALIGNMENT
        case 0x0CF3: // GL_UNPACK_SKIP_ROWS
        case 0x0CF4: // GL_UNPACK_SKIP_PIXELS
        case 0x0D02: // GL_PACK_ROW_LENGTH
        case 0x0D03: // GL_PACK_SKIP_ROWS
        case 0x0D04: // GL_PACK_SKIP_PIXELS
        case 0x806D: // GL_UNPACK_SKIP_IMAGES
        case 0x806E: // GL_UNPACK_IMAGE_HEIGHT
            return;
        default:
            return;
    }
}

static void gl_shim_Enable(GLenum cap) {
    if (is_unsupported_vgl_cap(cap)) return;
    uint32_t bit = 0; uint8_t *slot = NULL;
    switch (cap) {
        case GL_SCISSOR_TEST: bit = (1u << 7);  slot = &g_st_scissor_en; break;
        case GL_DEPTH_TEST:   bit = (1u << 8);  slot = &g_st_depth_en;   break;
        case GL_CULL_FACE:    bit = (1u << 9);  slot = &g_st_cull_en;    break;
        case GL_BLEND:        bit = (1u << 10); slot = &g_st_blend_en;   break;
        case GL_STENCIL_TEST: bit = (1u << 11); slot = &g_st_stencil_en; break;
        default: break;
    }
    if (slot) {
        if (g_cfg_gl_state_filter && (g_gl_st_inited & bit) && *slot == 1) {
            g_gl_state_skipped++;
            return;
        }
        *slot = 1;
        g_gl_st_inited |= bit;
    }
    glEnable(cap);
}
static void gl_shim_Disable(GLenum cap) {
    if (is_unsupported_vgl_cap(cap)) return;
    uint32_t bit = 0; uint8_t *slot = NULL;
    switch (cap) {
        case GL_SCISSOR_TEST: bit = (1u << 7);  slot = &g_st_scissor_en; break;
        case GL_DEPTH_TEST:   bit = (1u << 8);  slot = &g_st_depth_en;   break;
        case GL_CULL_FACE:    bit = (1u << 9);  slot = &g_st_cull_en;    break;
        case GL_BLEND:        bit = (1u << 10); slot = &g_st_blend_en;   break;
        case GL_STENCIL_TEST: bit = (1u << 11); slot = &g_st_stencil_en; break;
        default: break;
    }
    if (slot) {
        if (g_cfg_gl_state_filter && (g_gl_st_inited & bit) && *slot == 0) {
            g_gl_state_skipped++;
            return;
        }
        *slot = 0;
        g_gl_st_inited |= bit;
    }
    glDisable(cap);
}
static void gl_shim_DepthMask(GLboolean flag) {
    uint8_t v = flag ? 1 : 0;
    if (g_cfg_gl_state_filter && (g_gl_st_inited & (1u << 3)) && g_st_depth_mask == v) {
        g_gl_state_skipped++;
        return;
    }
    g_st_depth_mask = v;
    g_gl_st_inited |= (1u << 3);
    glDepthMask(flag);
}
static void gl_shim_ColorMask(GLboolean r, GLboolean g, GLboolean b, GLboolean a) {
    uint8_t vr = r ? 1 : 0, vg = g ? 1 : 0, vb = b ? 1 : 0, va = a ? 1 : 0;
    if (g_cfg_gl_state_filter && (g_gl_st_inited & (1u << 4)) &&
        g_st_color_mask[0] == vr && g_st_color_mask[1] == vg &&
        g_st_color_mask[2] == vb && g_st_color_mask[3] == va) {
        g_gl_state_skipped++;
        return;
    }
    g_st_color_mask[0] = vr;
    g_st_color_mask[1] = vg;
    g_st_color_mask[2] = vb;
    g_st_color_mask[3] = va;
    g_gl_st_inited |= (1u << 4);
    glColorMask(r, g, b, a);
}
static void gl_shim_BlendFunc(GLenum sfactor, GLenum dfactor) {
    if (g_cfg_gl_state_filter && (g_gl_st_inited & (1u << 5)) &&
        g_st_blend_src_rgb == sfactor && g_st_blend_dst_rgb == dfactor &&
        g_st_blend_src_a == sfactor && g_st_blend_dst_a == dfactor) {
        g_gl_state_skipped++;
        return;
    }
    g_st_blend_src_rgb = g_st_blend_src_a = sfactor;
    g_st_blend_dst_rgb = g_st_blend_dst_a = dfactor;
    g_gl_st_inited |= (1u << 5);
    glBlendFunc(sfactor, dfactor);
}
static void gl_shim_BlendFuncSeparate(GLenum srgb, GLenum drgb, GLenum sa, GLenum da) {
    if (g_cfg_gl_state_filter && (g_gl_st_inited & (1u << 5)) &&
        g_st_blend_src_rgb == srgb && g_st_blend_dst_rgb == drgb &&
        g_st_blend_src_a == sa && g_st_blend_dst_a == da) {
        g_gl_state_skipped++;
        return;
    }
    g_st_blend_src_rgb = srgb; g_st_blend_dst_rgb = drgb;
    g_st_blend_src_a   = sa;   g_st_blend_dst_a   = da;
    g_gl_st_inited |= (1u << 5);
    glBlendFuncSeparate(srgb, drgb, sa, da);
}

static void flush_rebased_attribs(void);

static void capture_overlay_state(VitaOverlaySavedState *out) {
    flush_rebased_attribs();
    gl_state_cache_invalidate();
    out->program = g_st_program;
    out->draw_fbo = g_st_draw_fbo;
    out->vp_x = g_st_vp_x; out->vp_y = g_st_vp_y; out->vp_w = g_st_vp_w; out->vp_h = g_st_vp_h;
    out->sc_x = g_st_sc_x; out->sc_y = g_st_sc_y; out->sc_w = g_st_sc_w; out->sc_h = g_st_sc_h;
    out->scissor_en = g_st_scissor_en;
    out->depth_en   = g_st_depth_en;
    out->depth_mask = g_st_depth_mask;
    out->cull_en    = g_st_cull_en;
    out->blend_en   = g_st_blend_en;
    out->stencil_en = g_st_stencil_en;
    for (int i = 0; i < 4; i++) out->color_mask[i] = g_st_color_mask[i];
    out->blend_src_rgb = g_st_blend_src_rgb; out->blend_dst_rgb = g_st_blend_dst_rgb;
    out->blend_src_a   = g_st_blend_src_a;   out->blend_dst_a   = g_st_blend_dst_a;
    out->vao = g_bound_vao;
    out->array_buf = g_bound_array_buf;
    out->ebo = g_bound_ebo;
    out->attrib_en_mask = g_attrib_en_mask;
    for (int a = 0; a < 2; a++) {
        out->attrib_vbo[a]    = g_attrib_vbo[a];
        out->attrib_size[a]   = g_attrib_size[a];
        out->attrib_type[a]   = g_attrib_type[a];
        out->attrib_norm[a]   = g_attrib_norm[a];
        out->attrib_stride[a] = g_attrib_stride[a];
        out->attrib_off[a]    = g_attrib_off[a];
    }
}
static GLint gl_shim_GetUniformLocation(GLuint prog, const GLchar *name) {
    GLint loc = glGetUniformLocation(prog, name);
    if (g_draw_cnt < 5) LOGI("[GL] glGetUniformLocation(prog=%u, \"%s\") -> %d", prog, name ? name : "", (int)loc);
    return loc;
}
static void gl_shim_GetActiveUniform(GLuint prog, GLuint idx, GLsizei bsz, GLsizei *len, GLint *sz, GLenum *type, GLchar *name) {
    glGetActiveUniform(prog, idx, bsz, len, sz, type, name);
    if (g_draw_cnt < 5) LOGI("[GL] glGetActiveUniform(prog=%u, idx=%u) -> \"%s\" sz=%d type=0x%x", prog, idx, name ? name : "", sz ? (int)*sz : -1, type ? *type : 0);
}
static void gl_shim_Uniform4fv(GLint loc, GLsizei count, const GLfloat *val) {
    if (g_draw_cnt < 5 && val && count >= 1 && count <= 4) {
        LOGI("[GL] Uniform4fv(loc=%d, cnt=%d): v0=(%.4f,%.4f,%.4f,%.4f)",
             (int)loc, (int)count, val[0], val[1], val[2], val[3]);
    }
    glUniform4fv(loc, count, val);
}
static void gl_shim_Uniform1i(GLint loc, GLint v0) {
    if (g_draw_cnt < 5) LOGI("[GL] glUniform1i(loc=%d, v=%d)", (int)loc, (int)v0);
    glUniform1i(loc, v0);
}
static void gl_shim_ActiveTexture(GLenum tex) {
    if (tex >= GL_TEXTURE0 && tex < GL_TEXTURE0 + MAX_TEX_UNITS) {
        uint32_t u = (uint32_t)(tex - GL_TEXTURE0);
        if (g_cfg_gl_state_filter && (g_gl_st_inited & (1u << 6)) && g_active_tex_unit == u) {
            g_gl_state_skipped++;
            return;
        }
        g_active_tex_unit = u;
        g_gl_st_inited |= (1u << 6);
    }
    glActiveTexture(tex);
}
static void gl_shim_TexParameteri(GLenum target, GLenum pname, GLint param) {
    if (target == 0x806F /* GL_TEXTURE_3D */ || target == 0x8C1A /* GL_TEXTURE_2D_ARRAY */) {
        return;
    }
    // Track GLES3 texture swizzle state per texture for RGBA8 upload emulation;
    // ignore other GLES3-only texture parameters unsupported by vitaGL.
    if (pname >= 0x8E42 && pname <= 0x8E45) { // GL_TEXTURE_SWIZZLE_R/G/B/A
        if (target == GL_TEXTURE_2D && g_bound_tex_2d < MAX_TRACKED_TEX) {
            init_tex_swizzle_if_needed(g_bound_tex_2d);
            g_tex_swizzle[g_bound_tex_2d][pname - 0x8E42] = (GLenum)param;
        }
        return;
    }
    if (target == GL_TEXTURE_2D && pname == GL_TEXTURE_MIN_FILTER &&
        g_bound_tex_2d < MAX_TRACKED_TEX && g_tex_no_mips[g_bound_tex_2d] > 0) {
        if (param == GL_LINEAR_MIPMAP_LINEAR || param == GL_LINEAR_MIPMAP_NEAREST) param = GL_LINEAR;
        else if (param == GL_NEAREST_MIPMAP_LINEAR || param == GL_NEAREST_MIPMAP_NEAREST) param = GL_NEAREST;
    }
    switch (pname) {
        case 0x8072: // GL_TEXTURE_WRAP_R
        case 0x813C: // GL_TEXTURE_BASE_LEVEL
        case 0x813D: // GL_TEXTURE_MAX_LEVEL
        case 0x884C: // GL_TEXTURE_COMPARE_MODE
        case 0x884D: // GL_TEXTURE_COMPARE_FUNC
            return;
        default:
            glTexParameteri(target, pname, param);
            return;
    }
}

static void gl_shim_BindTexture(GLenum target, GLuint tex) {
    if (target == 0x806F /* GL_TEXTURE_3D */ || target == 0x8C1A /* GL_TEXTURE_2D_ARRAY */) {
        return;
    }
    uint32_t ubit = (g_active_tex_unit < 32u) ? (1u << g_active_tex_unit) : 0u;
    if (target == GL_TEXTURE_2D) {
        if (g_cfg_gl_state_filter && (g_gl_tex2d_inited_mask & ubit) && g_bound_tex_2d == tex) {
            g_gl_state_skipped++;
            return;
        }
        g_bound_tex_2d = tex;
        g_gl_tex2d_inited_mask |= ubit;
    } else if (target == GL_TEXTURE_CUBE_MAP) {
        if (g_cfg_gl_state_filter && (g_gl_texcube_inited_mask & ubit) && g_bound_tex_cube == tex) {
            g_gl_state_skipped++;
            return;
        }
        g_bound_tex_cube = tex;
        g_gl_texcube_inited_mask |= ubit;
    }
    glBindTexture(target, tex);
}

static void gl_shim_DeleteTextures(GLsizei n, const GLuint *textures) {
    if (textures) {
        for (GLsizei i = 0; i < n; i++) {
            if (textures[i] < MAX_TRACKED_TEX) {
                g_tex_swizzle_inited[textures[i]] = 0;
                g_tex_swizzle[textures[i]][0] = 0;
                g_tex_downscaled[textures[i]] = 0;
                g_tex_mip_levels[textures[i]] = 0;
                g_tex_is_rgb565[textures[i]] = 0;
                g_tex_no_mips[textures[i]] = 0;
                g_tex_is_depth_dummy[textures[i]] = 0;
                g_tex_is_astc[textures[i]] = 0;
                g_tex_orig_w[textures[i]] = 0;
                g_tex_orig_h[textures[i]] = 0;
                vram_tex_set(textures[i], TEXK_NONE, 0, 0, 0, 0, 0);
            }
            for (int u = 0; u < MAX_TEX_UNITS; u++) {
                if (g_bound_tex_2d_units[u] == textures[i]) {
                    g_bound_tex_2d_units[u] = 0;
                    if (u < 32) g_gl_tex2d_inited_mask &= ~(1u << u);
                }
                if (g_bound_tex_cube_units[u] == textures[i]) {
                    g_bound_tex_cube_units[u] = 0;
                    if (u < 32) g_gl_texcube_inited_mask &= ~(1u << u);
                }
            }
        }
    }
    glDeleteTextures(n, textures);
}

void egl_shim_upload_video_rgba(GLuint tex_id, GLsizei w, GLsizei h, const void *rgba) {
    if (!tex_id || !rgba || w <= 0 || h <= 0) return;
    uint32_t prev_unit = g_active_tex_unit;
    GLuint prev_tex = g_bound_tex_2d_units[0];
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, tex_id);
    if (tex_id < MAX_TRACKED_TEX && g_tex_kind[tex_id] == TEXK_VID &&
        g_tex_cur_w[tex_id] == (uint16_t)w && g_tex_cur_h[tex_id] == (uint16_t)h) {
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
    } else {
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
        vram_tex_set(tex_id, TEXK_VID, w, h, 1, GL_RGBA, vram_est_tex_bytes(w, h, 4, 0, 0));
    }
    glBindTexture(GL_TEXTURE_2D, prev_tex);
    glActiveTexture(GL_TEXTURE0 + prev_unit);
}

static GLsizei gl_type_bpe(GLenum type) {
    switch (type) {
        case GL_BYTE:
        case GL_UNSIGNED_BYTE:
            return 1;
        case GL_SHORT:
        case GL_UNSIGNED_SHORT:
        case 0x140B: // GL_HALF_FLOAT
        case 0x8D61: // GL_HALF_FLOAT_OES
            return 2;
        default:
            return 4;
    }
}

static void flush_rebased_attribs(void) {
    uint32_t m = g_attrib_rebased_dirty;
    if (!m) return;
    g_attrib_rebased_dirty = 0;
    GLuint cur_ab = g_bound_array_buf;
    for (int a = 0; a < MAX_TRACKED_ATTRIBS && m; a++, m >>= 1) {
        if ((m & 1u) && g_attrib_size[a] > 0) {
            if (g_cfg_rebase_state_cache && g_attrib_rebased_off[a] == g_attrib_off[a]) continue;
            if (g_attrib_vbo[a] != cur_ab) {
                cur_ab = g_attrib_vbo[a];
                glBindBuffer(GL_ARRAY_BUFFER, cur_ab);
            }
            glVertexAttribPointer((GLuint)a, g_attrib_size[a], g_attrib_type[a],
                                  g_attrib_norm[a], g_attrib_stride[a],
                                  (const void *)g_attrib_off[a]);
        }
    }
    if (cur_ab != g_bound_array_buf) {
        glBindBuffer(GL_ARRAY_BUFFER, g_bound_array_buf);
    }
}

static void gl_shim_BindVertexArray(GLuint arr) {
    if (g_bound_vao == 0 && arr != 0) flush_rebased_attribs();
    g_bound_vao = arr;
    glBindVertexArray(arr);
}

static void gl_shim_EnableVertexAttribArray(GLuint index) {
    if (g_bound_vao == 0 && index < MAX_TRACKED_ATTRIBS) {
        g_attrib_en_mask |= (1u << index);
    }
    glEnableVertexAttribArray(index);
}

static void gl_shim_DisableVertexAttribArray(GLuint index) {
    if (g_bound_vao == 0 && index < MAX_TRACKED_ATTRIBS) {
        g_attrib_en_mask &= ~(1u << index);
    }
    glDisableVertexAttribArray(index);
}

static void gl_shim_VertexAttribPointer(GLuint index, GLint size, GLenum type, GLboolean norm, GLsizei stride, const void *ptr) {
    if (g_bound_vao == 0 && index < MAX_TRACKED_ATTRIBS) {
        g_attrib_vbo[index] = g_bound_array_buf;
        if (g_bound_array_buf == 0) g_attrib_zero_vbo_mask |= (1u << index);
        else                        g_attrib_zero_vbo_mask &= ~(1u << index);
        g_attrib_rebased_dirty &= ~(1u << index);
        g_attrib_size[index] = size;
        g_attrib_type[index] = type;
        g_attrib_norm[index] = norm;
        g_attrib_stride[index] = stride;
        g_attrib_eff_stride[index] = stride ? stride : (size * gl_type_bpe(type));
        g_attrib_off[index] = (uintptr_t)ptr;
    }
    glVertexAttribPointer(index, size, type, norm, stride, ptr);
}

// Rebase high-index static-batched glDrawElements calls (e.g. Unity static batch VBOs with
// indices in [6688..63938]) down to [0..imax-imin] by advancing each VBO attribute pointer by
// imin * stride. Without rebasing, sceGxmSetVertexStream + sceGxmDraw references the full
// 2 MB VBO range on every draw (~80 draws x 4 streams = ~490 MB/frame), overflowing the GXM/
// Vita3K per-frame vertex upload ring and causing missing/corrupted geometry (B1).
static uint16_t *g_rebase_idx_buf = NULL;
static GLsizei   g_rebase_idx_cap = 0;

static void draw_elements_rebased_exec(GLenum mode, GLsizei count, uint16_t imin,
                                       GLuint rebased_ebo, const uint16_t *cpu_idx) {
    GLuint cur_ab = g_bound_array_buf;
    uint32_t m = g_attrib_en_mask;
    for (int a = 0; a < MAX_TRACKED_ATTRIBS && m; a++, m >>= 1) {
        if (m & 1u) {
            uintptr_t new_off = g_attrib_off[a] + (uintptr_t)imin * (uintptr_t)g_attrib_eff_stride[a];
            if (g_cfg_rebase_state_cache && (g_attrib_rebased_dirty & (1u << a)) &&
                g_attrib_rebased_off[a] == new_off) continue;
            if (g_attrib_vbo[a] != cur_ab) {
                cur_ab = g_attrib_vbo[a];
                glBindBuffer(GL_ARRAY_BUFFER, cur_ab);
            }
            glVertexAttribPointer((GLuint)a, g_attrib_size[a], g_attrib_type[a],
                                  g_attrib_norm[a], g_attrib_stride[a], (const void *)new_off);
            g_attrib_rebased_off[a] = new_off;
        }
    }
    g_attrib_rebased_dirty |= g_attrib_en_mask;
    if (cur_ab != g_bound_array_buf) {
        glBindBuffer(GL_ARRAY_BUFFER, g_bound_array_buf);
    }
    if (rebased_ebo) {
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, rebased_ebo);
        glDrawElements(mode, count, GL_UNSIGNED_SHORT, (const void *)0);
    } else {
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
        glDrawElements(mode, count, GL_UNSIGNED_SHORT, cpu_idx);
    }
    g_rebased_draws++;
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, g_bound_ebo);
}

static void draw_elements_impl(GLenum mode, GLsizei count, GLenum type, const void *indices) {
    ++g_draw_cnt;
    if (g_bound_vao == 0 && g_bound_ebo != 0 && type == GL_UNSIGNED_SHORT &&
        count > 0 && count <= 65536 && (g_attrib_en_mask & 1u) != 0) {
        EboGenRec *grec = ebo_find_or_add(g_bound_ebo);
        if (grec && grec->is_dynamic) {
            g_rebase_dyn_skips++;
            flush_rebased_attribs();
            glDrawElements(mode, count, type, indices);
            return;
        }
        if ((g_attrib_en_mask & g_attrib_zero_vbo_mask) == 0) {
            uintptr_t off = (uintptr_t)indices;
            uint32_t gen = grec ? grec->gen : 1u;
            uint32_t tick = ++g_rebase_lru_tick;

            // Fast lookup in static EBO rebase cache (16-way associative hash across 512 slots)
            uint32_t h = (g_bound_ebo * 2654435761u ^ (uint32_t)(off * 40503u) ^ ((uint32_t)count * 2246822519u))
                         & (REBASE_CACHE_SLOTS - 1u);
            int no_gpu = 0;
            int lru_slot = (int)h;
            uint32_t lru_min = 0xFFFFFFFFu;
            for (int p = 0; p < 16; p++) {
                int s = (int)((h + (uint32_t)p) & (REBASE_CACHE_SLOTS - 1u));
                EboRebaseRec *e = &g_rebase_cache[s];
                if (e->valid && e->ebo == g_bound_ebo && e->gen == gen &&
                    e->offset == off && e->count == count) {
                    e->last_use = tick;
                    g_rebase_cache_hits++;
                    if (e->imin < 64) {
                        flush_rebased_attribs();
                        glDrawElements(mode, count, type, indices);
                        return;
                    }
                    if (e->rebased_ebo != 0) {
                        draw_elements_rebased_exec(mode, count, e->imin, e->rebased_ebo, NULL);
                        return;
                    }
                    no_gpu = 1;
                    break;
                }
                if (!e->valid) {
                    lru_slot = s;
                    lru_min = 0;
                } else if (e->last_use < lru_min) {
                    lru_min = e->last_use;
                    lru_slot = s;
                }
            }

            // Cache miss: map EBO once, compute imin, and cache static rebased GPU EBO
            // (streaming/dynamic EBOs bypass static cache & glGenBuffers/glDeleteBuffers churn)
            g_rebase_cache_misses++;
            rebase_record_miss(g_bound_ebo, off, count, gen, grec && grec->is_streaming, no_gpu);
            const uint16_t *idxp = (const uint16_t *)glMapBufferRange(
                GL_ELEMENT_ARRAY_BUFFER, (GLintptr)off,
                (GLsizeiptr)count * (GLsizeiptr)sizeof(uint16_t), GL_MAP_READ_BIT);
            if (idxp) {
                uint16_t imin = 0xFFFFu;
                for (GLsizei i = 0; i < count; i++) {
                    if (idxp[i] < imin) imin = idxp[i];
                }
                if (grec && grec->is_streaming) {
                    if (imin < 64) {
                        if (!grec->seen_high) grec->is_dynamic = 1;
                        glUnmapBuffer(GL_ELEMENT_ARRAY_BUFFER);
                        flush_rebased_attribs();
                        glDrawElements(mode, count, type, indices);
                        return;
                    }
                    grec->seen_high = 1;
                    grec->is_dynamic = 0;
                    if (count > g_rebase_idx_cap) {
                        uint16_t *nb = (uint16_t *)realloc(g_rebase_idx_buf, (size_t)count * sizeof(uint16_t));
                        if (nb) {
                            g_rebase_idx_buf = nb;
                            g_rebase_idx_cap = count;
                        }
                    }
                    if (g_rebase_idx_buf && count <= g_rebase_idx_cap) {
                        for (GLsizei i = 0; i < count; i++) {
                            g_rebase_idx_buf[i] = (uint16_t)(idxp[i] - imin);
                        }
                        glUnmapBuffer(GL_ELEMENT_ARRAY_BUFFER);
                        draw_elements_rebased_exec(mode, count, imin, 0, g_rebase_idx_buf);
                        return;
                    }
                    glUnmapBuffer(GL_ELEMENT_ARRAY_BUFFER);
                    flush_rebased_attribs();
                    glDrawElements(mode, count, type, indices);
                    return;
                }
                if (imin >= 64 && grec) {
                    grec->seen_high = 1;
                    grec->is_dynamic = 0;
                }
                EboRebaseRec *dst = &g_rebase_cache[lru_slot];
                if (dst->valid) {
                    rebase_history_remember(dst, 1);
                    EboGenRec *old_grec = ebo_find(dst->ebo);
                    if (old_grec && old_grec->cached_cnt > 0) old_grec->cached_cnt--;
                    if (dst->rebased_ebo) {
                        glDeleteBuffers(1, &dst->rebased_ebo);
                        if (g_rebase_ebo_bytes >= dst->bytes) g_rebase_ebo_bytes -= dst->bytes;
                        else g_rebase_ebo_bytes = 0;
                        dst->rebased_ebo = 0;
                        dst->bytes = 0;
                    }
                }
                dst->valid    = 1;
                dst->ebo      = g_bound_ebo;
                dst->gen      = gen;
                dst->offset   = off;
                dst->count    = count;
                dst->imin     = imin;
                dst->last_use = tick;
                if (grec && grec->cached_cnt < 0xFFFFu) grec->cached_cnt++;

                if (imin >= 64) {
                    if (count > g_rebase_idx_cap) {
                        uint16_t *nb = (uint16_t *)realloc(g_rebase_idx_buf, (size_t)count * sizeof(uint16_t));
                        if (nb) {
                            g_rebase_idx_buf = nb;
                            g_rebase_idx_cap = count;
                        }
                    }
                    if (g_rebase_idx_buf && count <= g_rebase_idx_cap) {
                        for (GLsizei i = 0; i < count; i++) {
                            g_rebase_idx_buf[i] = (uint16_t)(idxp[i] - imin);
                        }
                        glUnmapBuffer(GL_ELEMENT_ARRAY_BUFFER);

                        uint32_t bsz = (uint32_t)count * (uint32_t)sizeof(uint16_t);
                        GLuint rb = 0;
                        if (g_rebase_ebo_bytes + bsz <= REBASE_EBO_BUDGET_B) {
                            glGenBuffers(1, &rb);
                            if (rb) {
                                glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, rb);
                                glBufferData(GL_ELEMENT_ARRAY_BUFFER, (GLsizeiptr)bsz, g_rebase_idx_buf, GL_STATIC_DRAW);
                                glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, g_bound_ebo);
                                dst->rebased_ebo = rb;
                                dst->bytes = bsz;
                                g_rebase_ebo_bytes += bsz;
                            }
                        }
                        draw_elements_rebased_exec(mode, count, imin, rb, g_rebase_idx_buf);
                        return;
                    }
                }
                glUnmapBuffer(GL_ELEMENT_ARRAY_BUFFER);
            }
        }
    }
    flush_rebased_attribs();
    glDrawElements(mode, count, type, indices);
}

static uint64_t g_perf_draw_us = 0;
static uint64_t g_perf_cpu_us = 0;
static uint64_t g_perf_swap_us = 0;
static uint64_t g_perf_swap_return_us = 0;

static void gl_shim_DrawElements(GLenum mode, GLsizei count, GLenum type, const void *indices) {
    diag_op(7, (unsigned)(mode), (unsigned)(count));
    vita3k_guard_scene_textures();
    if (g_cfg_draw_timers) {
        uint64_t start = sceKernelGetProcessTimeWide();
        draw_elements_impl(mode, count, type, indices);
        g_perf_draw_us += sceKernelGetProcessTimeWide() - start;
    } else {
        draw_elements_impl(mode, count, type, indices);
    }
}

static void draw_arrays_chunked(GLenum mode, GLint first, GLsizei count) {
    // vitaGL's internal index buffer caps glDrawArrays at 0xC000 (49152) vertices;
    // split larger non-strip draws into 0xC000 chunks (divisible by 2 and 3) to avoid silent corruption.
    const GLsizei MAX_VGL_ARRAYS = 0xC000;
    if (count > MAX_VGL_ARRAYS && (mode == GL_TRIANGLES || mode == GL_LINES || mode == GL_POINTS)) {
        GLint cur = first;
        GLsizei rem = count;
        while (rem > 0) {
            GLsizei chunk = rem > MAX_VGL_ARRAYS ? MAX_VGL_ARRAYS : rem;
            glDrawArrays(mode, cur, chunk);
            cur += chunk;
            rem -= chunk;
        }
        return;
    }
    glDrawArrays(mode, first, count);
}

static void gl_shim_DrawArrays(GLenum mode, GLint first, GLsizei count) {
    diag_op(8, (unsigned)(mode), (unsigned)(count));
    vita3k_guard_scene_textures();
    ++g_draw_cnt;
    if (g_cfg_draw_timers) {
        uint64_t start = sceKernelGetProcessTimeWide();
        flush_rebased_attribs();
        draw_arrays_chunked(mode, first, count);
        g_perf_draw_us += sceKernelGetProcessTimeWide() - start;
    } else {
        flush_rebased_attribs();
        draw_arrays_chunked(mode, first, count);
    }
}

// Softfp (AAPCS) trampolines for GL functions taking float args
#define SFP __attribute__((pcs("aapcs")))
static SFP void sfp_glClearColor(GLfloat r, GLfloat g, GLfloat b, GLfloat a) { glClearColor(r, g, b, a); }
static SFP void sfp_glClearDepthf(GLfloat d) { glClearDepthf(d); }
static SFP void sfp_glDepthRangef(GLfloat n, GLfloat f) { glDepthRangef(n, f); }
static SFP void sfp_glBlendColor(GLfloat r, GLfloat g, GLfloat b, GLfloat a) { (void)r; (void)g; (void)b; (void)a; }
static SFP void sfp_glLineWidth(GLfloat w) { glLineWidth(w); }
static SFP void sfp_glPolygonOffset(GLfloat f, GLfloat u) { glPolygonOffset(f, u); }
static SFP void sfp_glSampleCoverage(GLfloat v, GLboolean inv) { (void)v; (void)inv; }
static SFP void sfp_glTexParameterf(GLenum t, GLenum p, GLfloat v) { glTexParameterf(t, p, v); }
static SFP void sfp_glSamplerParameterf(GLuint s, GLenum p, GLfloat v) { glSamplerParameterf(s, p, v); }
static SFP void sfp_glUniform1f(GLint l, GLfloat v0) { glUniform1f(l, v0); }
static SFP void sfp_glUniform2f(GLint l, GLfloat v0, GLfloat v1) { glUniform2f(l, v0, v1); }
static SFP void sfp_glUniform3f(GLint l, GLfloat v0, GLfloat v1, GLfloat v2) { glUniform3f(l, v0, v1, v2); }
static SFP void sfp_glUniform4f(GLint l, GLfloat v0, GLfloat v1, GLfloat v2, GLfloat v3) { glUniform4f(l, v0, v1, v2, v3); }
static SFP void sfp_glVertexAttrib1f(GLuint i, GLfloat v0) { glVertexAttrib1f(i, v0); }
static SFP void sfp_glVertexAttrib2f(GLuint i, GLfloat v0, GLfloat v1) { glVertexAttrib2f(i, v0, v1); }
static SFP void sfp_glVertexAttrib3f(GLuint i, GLfloat v0, GLfloat v1, GLfloat v2) { glVertexAttrib3f(i, v0, v1, v2); }
static SFP void sfp_glVertexAttrib4f(GLuint i, GLfloat v0, GLfloat v1, GLfloat v2, GLfloat v3) { glVertexAttrib4f(i, v0, v1, v2, v3); }

static void gl_shim_Finish(void) { diag_op(10,0,0); glFinish(); }
static void gl_shim_Flush(void) { diag_op(11,0,0); glFlush(); }

void *egl_shim_get_proc_address(const char *procname) {
    if (!procname) return NULL;
    if (strcmp(procname, "glFinish") == 0) return (void *)gl_shim_Finish;
    if (strcmp(procname, "glFlush") == 0) return (void *)gl_shim_Flush;
    if (strcmp(procname, "glClearColor") == 0) return (void *)sfp_glClearColor;
    if (strcmp(procname, "glClearDepthf") == 0) return (void *)sfp_glClearDepthf;
    if (strcmp(procname, "glDepthRangef") == 0) return (void *)sfp_glDepthRangef;
    if (strcmp(procname, "glBlendColor") == 0) return (void *)sfp_glBlendColor;
    if (strcmp(procname, "glLineWidth") == 0) return (void *)sfp_glLineWidth;
    if (strcmp(procname, "glPolygonOffset") == 0) return (void *)sfp_glPolygonOffset;
    if (strcmp(procname, "glSampleCoverage") == 0) return (void *)sfp_glSampleCoverage;
    if (strcmp(procname, "glTexParameterf") == 0) return (void *)sfp_glTexParameterf;
    if (strcmp(procname, "glSamplerParameterf") == 0) return (void *)sfp_glSamplerParameterf;
    if (strcmp(procname, "glUniform1f") == 0) return (void *)sfp_glUniform1f;
    if (strcmp(procname, "glUniform2f") == 0) return (void *)sfp_glUniform2f;
    if (strcmp(procname, "glUniform3f") == 0) return (void *)sfp_glUniform3f;
    if (strcmp(procname, "glUniform4f") == 0) return (void *)sfp_glUniform4f;
    if (strcmp(procname, "glVertexAttrib1f") == 0) return (void *)sfp_glVertexAttrib1f;
    if (strcmp(procname, "glVertexAttrib2f") == 0) return (void *)sfp_glVertexAttrib2f;
    if (strcmp(procname, "glVertexAttrib3f") == 0) return (void *)sfp_glVertexAttrib3f;
    if (strcmp(procname, "glVertexAttrib4f") == 0) return (void *)sfp_glVertexAttrib4f;
    if (strcmp(procname, "glCreateShader") == 0) return (void *)gl_shim_CreateShader;
    if (strcmp(procname, "glShaderSource") == 0) return (void *)gl_shim_ShaderSource;
    if (strcmp(procname, "glCompileShader") == 0) return (void *)gl_shim_CompileShader;
    if (strcmp(procname, "glLinkProgram") == 0) return (void *)gl_shim_LinkProgram;
    if (strcmp(procname, "glBindBuffer") == 0) return (void *)gl_shim_BindBuffer;
    if (strcmp(procname, "glDeleteBuffers") == 0) return (void *)gl_shim_DeleteBuffers;
    if (strcmp(procname, "glBufferData") == 0) return (void *)gl_shim_BufferData;
    if (strcmp(procname, "glBufferSubData") == 0) return (void *)gl_shim_BufferSubData;
    if (strcmp(procname, "glMapBufferRange") == 0 || strcmp(procname, "glMapBufferRangeEXT") == 0) return (void *)gl_shim_MapBufferRange;
    if (strcmp(procname, "glMapBuffer") == 0 || strcmp(procname, "glMapBufferOES") == 0) return (void *)gl_shim_MapBuffer;
    if (strcmp(procname, "glUnmapBuffer") == 0 || strcmp(procname, "glUnmapBufferOES") == 0 || strcmp(procname, "glUnmapBufferEXT") == 0) return (void *)gl_shim_UnmapBuffer;
    if (strcmp(procname, "glFlushMappedBufferRange") == 0 || strcmp(procname, "glFlushMappedBufferRangeEXT") == 0) return (void *)gl_shim_FlushMappedBufferRange;
    if (strcmp(procname, "glGetBufferParameteriv") == 0) return (void *)gl_shim_GetBufferParameteriv;
    if (strcmp(procname, "glBindAttribLocation") == 0) return (void *)gl_shim_BindAttribLocation;
    if (strcmp(procname, "glDeleteProgram") == 0) return (void *)gl_shim_DeleteProgram;
    if (strcmp(procname, "glGetProgramiv") == 0) return (void *)gl_shim_GetProgramiv;
    if (strcmp(procname, "glUseProgram") == 0) return (void *)gl_shim_UseProgram;
    if (strcmp(procname, "glBindFramebuffer") == 0) return (void *)gl_shim_BindFramebuffer;
    if (strcmp(procname, "glViewport") == 0) return (void *)gl_shim_Viewport;
    if (strcmp(procname, "glScissor") == 0) return (void *)gl_shim_Scissor;
    if (strcmp(procname, "glEnable") == 0) return (void *)gl_shim_Enable;
    if (strcmp(procname, "glDisable") == 0) return (void *)gl_shim_Disable;
    if (strcmp(procname, "glPixelStorei") == 0) return (void *)gl_shim_PixelStorei;
    if (strcmp(procname, "glDepthMask") == 0) return (void *)gl_shim_DepthMask;
    if (strcmp(procname, "glColorMask") == 0) return (void *)gl_shim_ColorMask;
    if (strcmp(procname, "glBlendFunc") == 0) return (void *)gl_shim_BlendFunc;
    if (strcmp(procname, "glBlendFuncSeparate") == 0) return (void *)gl_shim_BlendFuncSeparate;
    if (strcmp(procname, "glActiveTexture") == 0) return (void *)gl_shim_ActiveTexture;
    if (strcmp(procname, "glBindTexture") == 0) return (void *)gl_shim_BindTexture;
    if (strcmp(procname, "glDeleteTextures") == 0) return (void *)gl_shim_DeleteTextures;
    if (strcmp(procname, "glTexParameteri") == 0) return (void *)gl_shim_TexParameteri;
    if (strcmp(procname, "glTexImage2D") == 0) return (void *)gl_shim_TexImage2D;
    if (strcmp(procname, "glCompressedTexImage2D") == 0) return (void *)gl_shim_CompressedTexImage2D;
    if (strcmp(procname, "glTexSubImage2D") == 0) return (void *)gl_shim_TexSubImage2D;
    if (strcmp(procname, "glDrawElements") == 0) return (void *)gl_shim_DrawElements;
    if (strcmp(procname, "glDrawArrays") == 0) return (void *)gl_shim_DrawArrays;
    if (strcmp(procname, "glVertexAttribPointer") == 0) return (void *)gl_shim_VertexAttribPointer;
    if (strcmp(procname, "glEnableVertexAttribArray") == 0) return (void *)gl_shim_EnableVertexAttribArray;
    if (strcmp(procname, "glDisableVertexAttribArray") == 0) return (void *)gl_shim_DisableVertexAttribArray;
    if (strcmp(procname, "glBindVertexArray") == 0 || strcmp(procname, "glBindVertexArrayOES") == 0) return (void *)gl_shim_BindVertexArray;
    if (strcmp(procname, "glGetString") == 0) return (void *)gl_shim_GetString;
    if (strcmp(procname, "glGetStringi") == 0) return (void *)gl_shim_GetStringi;
    if (strcmp(procname, "glGetIntegerv") == 0) return (void *)gl_shim_GetIntegerv;
    if (strcmp(procname, "glDrawBuffers") == 0) return (void *)gl_shim_DrawBuffers;
    if (strcmp(procname, "glInvalidateFramebuffer") == 0) return (void *)gl_shim_InvalidateFramebuffer;
    if (strcmp(procname, "glDiscardFramebufferEXT") == 0) return (void *)gl_shim_DiscardFramebufferEXT;
    if (strcmp(procname, "glTexStorage2D") == 0) return (void *)gl_shim_TexStorage2D;
    if (strcmp(procname, "glTexImage3D") == 0) return (void *)gl_shim_TexImage3D;
    if (strcmp(procname, "glTexSubImage3D") == 0) return (void *)gl_shim_TexSubImage3D;
    if (strcmp(procname, "glRenderbufferStorageMultisample") == 0) return (void *)gl_shim_RenderbufferStorageMultisample;
    if (strcmp(procname, "glFenceSync") == 0) return (void *)gl_shim_FenceSync;
    if (strcmp(procname, "glDeleteSync") == 0) return (void *)gl_shim_DeleteSync;
    if (strcmp(procname, "glClientWaitSync") == 0) return (void *)gl_shim_ClientWaitSync;
    if (strcmp(procname, "glWaitSync") == 0) return (void *)gl_shim_WaitSync;
    if (strcmp(procname, "glReadBuffer") == 0) return (void *)gl_shim_ReadBuffer;
    if (strcmp(procname, "glVertexAttribDivisor") == 0) return (void *)gl_shim_VertexAttribDivisor;
    if (strcmp(procname, "glVertexAttribIPointer") == 0) return (void *)gl_shim_VertexAttribIPointer;
    if (strcmp(procname, "glProgramBinary") == 0 || strcmp(procname, "glProgramBinaryOES") == 0) return (void *)gl_shim_ProgramBinary;
    if (strcmp(procname, "glGetProgramBinary") == 0 || strcmp(procname, "glGetProgramBinaryOES") == 0) return (void *)gl_shim_GetProgramBinary;
    if (strcmp(procname, "glProgramParameteri") == 0) return (void *)gl_shim_ProgramParameteri;
    if (strcmp(procname, "glGetShaderPrecisionFormat") == 0) return (void *)gl_shim_GetShaderPrecisionFormat;
    if (strcmp(procname, "glDetachShader") == 0) return (void *)gl_shim_DetachShader;
    if (strcmp(procname, "glValidateProgram") == 0) return (void *)gl_shim_ValidateProgram;
    if (strcmp(procname, "glGetActiveUniformBlockiv") == 0) return (void *)gl_shim_GetActiveUniformBlockiv;
    if (strcmp(procname, "glGetActiveUniformBlockName") == 0) return (void *)gl_shim_GetActiveUniformBlockName;
    if (strcmp(procname, "glGetActiveUniformsiv") == 0) return (void *)gl_shim_GetActiveUniformsiv;
    if (strcmp(procname, "glGetUniformIndices") == 0) return (void *)gl_shim_GetUniformIndices;
    if (strcmp(procname, "glGetUniformiv") == 0) return (void *)gl_shim_GetUniformiv;
    if (strcmp(procname, "glGetIntegeri_v") == 0) return (void *)gl_shim_GetIntegeri_v;
    if (strcmp(procname, "glGetInternalformativ") == 0) return (void *)gl_shim_GetInternalformativ;
    if (strcmp(procname, "glGetRenderbufferParameteriv") == 0) return (void *)gl_shim_GetRenderbufferParameteriv;
    if (strcmp(procname, "glGetTexParameteriv") == 0 || strcmp(procname, "glGetTextureParameteriv") == 0) return (void *)gl_shim_GetTexParameteriv;
    if (strcmp(procname, "glUniform1uiv") == 0) return (void *)gl_shim_Uniform1uiv;
    if (strcmp(procname, "glUniform2uiv") == 0) return (void *)gl_shim_Uniform2uiv;
    if (strcmp(procname, "glUniform3uiv") == 0) return (void *)gl_shim_Uniform3uiv;
    if (strcmp(procname, "glUniform4uiv") == 0) return (void *)gl_shim_Uniform4uiv;
    if (strcmp(procname, "glCompressedTexSubImage2D") == 0) return (void *)gl_shim_CompressedTexSubImage2D;
    if (strcmp(procname, "glCompressedTexSubImage3D") == 0) return (void *)gl_shim_CompressedTexSubImage3D;
    if (strcmp(procname, "glCopyBufferSubData") == 0) return (void *)gl_shim_CopyBufferSubData;
    if (strcmp(procname, "glFramebufferTexture2D") == 0) return (void *)gl_shim_FramebufferTexture2D;
    if (strcmp(procname, "glFramebufferRenderbuffer") == 0) return (void *)gl_shim_FramebufferRenderbuffer;
    if (strcmp(procname, "glFramebufferTextureLayer") == 0 || strcmp(procname, "glFramebufferTexture3D") == 0) return (void *)gl_shim_FramebufferTextureLayer;
    if (strcmp(procname, "glTexStorage3D") == 0 || strcmp(procname, "glTexStorage3DEXT") == 0) return (void *)gl_shim_TexStorage3D;
    if (strcmp(procname, "glTexStorage2DEXT") == 0) return (void *)gl_shim_TexStorage2D;
    if (strcmp(procname, "glTexImage3DOES") == 0) return (void *)gl_shim_TexImage3D;
    if (strcmp(procname, "glTexSubImage3DOES") == 0) return (void *)gl_shim_TexSubImage3D;
    if (strcmp(procname, "glGenVertexArraysOES") == 0) return (void *)glGenVertexArrays;
    if (strcmp(procname, "glDeleteVertexArraysOES") == 0) return (void *)glDeleteVertexArrays;
    if (strcmp(procname, "glIsVertexArray") == 0) return (void *)gl_shim_IsVertexArray;
    if (strcmp(procname, "glDrawBuffersEXT") == 0 || strcmp(procname, "glDrawBuffersNV") == 0) return (void *)gl_shim_DrawBuffers;
    if (strcmp(procname, "glReadBufferNV") == 0) return (void *)gl_shim_ReadBuffer;
    if (strcmp(procname, "glBlitFramebufferNV") == 0) return (void *)glBlitFramebuffer;
    if (strcmp(procname, "glRenderbufferStorageMultisampleEXT") == 0 ||
        strcmp(procname, "glRenderbufferStorageMultisampleIMG") == 0 ||
        strcmp(procname, "glRenderbufferStorageMultisampleNV") == 0 ||
        strcmp(procname, "glRenderbufferStorageMultisampleAPPLE") == 0) return (void *)gl_shim_RenderbufferStorageMultisample;
    if (strcmp(procname, "glGenTransformFeedbacks") == 0) return (void *)gl_shim_GenDummy;
    if (strcmp(procname, "glDeleteTransformFeedbacks") == 0 ||
        strcmp(procname, "glBindTransformFeedback") == 0 ||
        strcmp(procname, "glBeginTransformFeedback") == 0 ||
        strcmp(procname, "glEndTransformFeedback") == 0 ||
        strcmp(procname, "glTransformFeedbackVaryings") == 0) return (void *)gl_shim_nop_void;
    void *p = vglGetProcAddress(procname);
    if (!p) {
        LOGW("[EGL] UNRESOLVED glProc(\"%s\") -> NULL", procname);
    }
    return p;
}

EGLDisplay egl_shim_GetDisplay(void *display_id) {
    (void)display_id;
    LOGI("[EGL] eglGetDisplay(%p)", display_id);
    return (EGLDisplay)0x5050;
}

EGLBoolean egl_shim_Initialize(EGLDisplay dpy, EGLint *major, EGLint *minor) {
    (void)dpy;
    LOGI("[EGL] eglInitialize(%p)", dpy);
    egl_shim_ensure_vgl_init();
    if (major) *major = 1;
    if (minor) *minor = 4;
    return EGL_TRUE;
}

EGLBoolean egl_shim_Terminate(EGLDisplay dpy) { (void)dpy; return EGL_TRUE; }

const char *egl_shim_QueryString(EGLDisplay dpy, EGLint name) {
    (void)dpy;
    switch (name) {
        case EGL_VENDOR: return "vitaGL";
        case EGL_VERSION: return "1.4 vitaGL";
        case EGL_EXTENSIONS: return "EGL_KHR_create_context EGL_KHR_image_base EGL_KHR_gl_texture_2D_image";
        case EGL_CLIENT_APIS: return "OpenGL_ES";
        default: return "";
    }
}

EGLBoolean egl_shim_ChooseConfig(EGLDisplay dpy, const EGLint *attrib_list, EGLConfig *configs,
                                 EGLint config_size, EGLint *num_config) {
    (void)dpy; (void)attrib_list;
    if (configs && config_size > 0) configs[0] = (EGLConfig)0x5353;
    if (num_config) *num_config = 1;
    return EGL_TRUE;
}

EGLBoolean egl_shim_GetConfigAttrib(EGLDisplay dpy, EGLConfig config, EGLint attribute, EGLint *value) {
    (void)dpy; (void)config;
    if (!value) return EGL_FALSE;
    switch (attribute) {
        case EGL_RED_SIZE:
        case EGL_GREEN_SIZE:
        case EGL_BLUE_SIZE:
        case EGL_ALPHA_SIZE:
        case EGL_STENCIL_SIZE:
            *value = 8; break;
        case EGL_BUFFER_SIZE:
            *value = 32; break;
        case EGL_DEPTH_SIZE:
            *value = 24; break;
        case EGL_SURFACE_TYPE:
            *value = EGL_WINDOW_BIT | 0x0001; break; // | EGL_PBUFFER_BIT
        case EGL_RENDERABLE_TYPE:
            *value = EGL_OPENGL_ES2_BIT | 0x0040; // | EGL_OPENGL_ES3_BIT_KHR
            break;
        case EGL_CONFIG_ID:
            *value = 1; break;
        case EGL_CONFIG_CAVEAT:
            *value = EGL_NONE; break;
        case EGL_COLOR_BUFFER_TYPE:
            *value = EGL_RGB_BUFFER; break;
        case EGL_NATIVE_VISUAL_ID:
            *value = 1; break;
        default:
            *value = 0; break;
    }
    return EGL_TRUE;
}

EGLSurface egl_shim_CreateWindowSurface(EGLDisplay dpy, EGLConfig config, void *win, const EGLint *attrib_list) {
    (void)dpy; (void)config; (void)win; (void)attrib_list;
    LOGI("[EGL] eglCreateWindowSurface(win=%p)", win);
    egl_shim_ensure_vgl_init();
    g_cur_surf = (EGLSurface)0x5252;
    return g_cur_surf;
}

EGLSurface egl_shim_CreatePbufferSurface(EGLDisplay dpy, EGLConfig config, const EGLint *attrib_list) {
    (void)dpy; (void)config; (void)attrib_list;
    return (EGLSurface)0x5253;
}

EGLBoolean egl_shim_DestroySurface(EGLDisplay dpy, EGLSurface surface) { (void)dpy; (void)surface; return EGL_TRUE; }

EGLBoolean egl_shim_QuerySurface(EGLDisplay dpy, EGLSurface surface, EGLint attribute, EGLint *value) {
    (void)dpy; (void)surface;
    if (!value) return EGL_FALSE;
    switch (attribute) {
        case EGL_WIDTH: *value = g_disp_w; break;
        case EGL_HEIGHT: *value = g_disp_h; break;
        case EGL_CONFIG_ID: *value = 1; break;
        case EGL_RENDER_BUFFER: *value = EGL_BACK_BUFFER; break;
        default: *value = 0; break;
    }
    return EGL_TRUE;
}

EGLContext egl_shim_CreateContext(EGLDisplay dpy, EGLConfig config, EGLContext share_context, const EGLint *attrib_list) {
    (void)dpy; (void)config; (void)share_context; (void)attrib_list;
    LOGI("[EGL] eglCreateContext(share=%p)", share_context);
    egl_shim_ensure_vgl_init();
    diag_register_thread();
    diag_op(1, 0, 0);
    g_gl_thread_id = sceKernelGetThreadId();
    g_unity_gl_started = 1;
    g_cur_ctx = (EGLContext)0x5151;
    return g_cur_ctx;
}

EGLBoolean egl_shim_DestroyContext(EGLDisplay dpy, EGLContext ctx) { (void)dpy; (void)ctx; return EGL_TRUE; }

EGLBoolean egl_shim_MakeCurrent(EGLDisplay dpy, EGLSurface draw, EGLSurface read, EGLContext ctx) {
    (void)dpy; (void)read;
    g_cur_surf = draw;
    g_cur_ctx = ctx;
    return EGL_TRUE;
}

EGLContext egl_shim_GetCurrentContext(void) { return g_cur_ctx; }
EGLSurface egl_shim_GetCurrentSurface(EGLint readdraw) { (void)readdraw; return g_cur_surf; }
EGLBoolean egl_shim_SwapInterval(EGLDisplay dpy, EGLint interval) {
    (void)dpy;
    vglWaitVblankStart(interval > 0 ? GL_TRUE : GL_FALSE);
    return EGL_TRUE;
}
static uint64_t g_last_fps_us      = 0;
static uint64_t g_win_max_frame_us = 0;
static uint32_t g_last_fps_frame   = 0;
static uint32_t g_last_fps_draws   = 0;
static uint32_t g_last_fps_rebased = 0;
static uint32_t g_last_fps_rc_hit  = 0;
static uint32_t g_last_fps_rc_miss = 0;
static uint32_t g_last_fps_rc_dyn  = 0;
static uint32_t g_last_fps_shd_m   = 0;

// Cached HUD metrics refreshed every 2s
static float    g_hud_fps          = 0.0f;
static float    g_hud_avg_ms       = 0.0f;
static float    g_hud_max_ms       = 0.0f;
static uint32_t g_hud_draws_pf     = 0;
static uint32_t g_hud_lpddr_mb     = 0;
static uint32_t g_hud_cdram_mb     = 0;
static uint32_t g_hud_heap_mb      = 0;

// Claim a slot before the syscall so even a failed pin is attempted only once.
static void pin_swap_thread_once(SceUID tid) {
    static SceUID handled[16];
    for (unsigned i = 0; i < sizeof(handled) / sizeof(handled[0]); i++) {
        SceUID seen = __atomic_load_n(&handled[i], __ATOMIC_ACQUIRE);
        if (seen == tid) return;
        if (seen == 0) {
            SceUID empty = 0;
            if (__atomic_compare_exchange_n(&handled[i], &empty, tid, 0,
                                            __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
                // Main game thread (IMPL00001) owns Core 0 exclusively; keep separate GL render thread on Core 1.
                int gl_mask = (tid == g_main_thread_id) ? SCE_KERNEL_CPU_MASK_USER_0 : SCE_KERNEL_CPU_MASK_USER_1;
                int rc = sceKernelChangeThreadCpuAffinityMask(tid, gl_mask);
                LOGI("[AFFINITY] tid=0x%x role=GL mask=0x%x rc=0x%x",
                     (unsigned)tid, gl_mask, (unsigned)rc);
                return;
            }
            if (empty == tid) return;
        }
    }
}

EGLBoolean egl_shim_SwapBuffers(EGLDisplay dpy, EGLSurface surface) {
    (void)dpy; (void)surface;
    diag_register_thread();
    g_gl_thread_id = sceKernelGetThreadId();
    if (g_cfg_thread_affinity) pin_swap_thread_once(g_gl_thread_id);
    uint32_t idx = ++g_swap_cnt;
    g_vita3k_new_tex_in_scene = 0;
    uint64_t now = sceKernelGetProcessTimeWide();
    static uint32_t hitch_prev_draws;
    static uint64_t hitch_io, hitch_tex, hitch_ds, hitch_shader, hitch_draw, hitch_swap, hitch_prev_entry;
    uint32_t draws_this_frame = g_draw_cnt - g_prev_frame_draws;
    g_prev_frame_draws = g_draw_cnt;
    g_last_frame_draws = draws_this_frame;
    uint64_t obb_now_b = bionic_io_get_obb_read_bytes();
    uint64_t obb_delta_b = (obb_now_b >= g_prev_frame_obb_b) ? (obb_now_b - g_prev_frame_obb_b) : 0ULL;
    g_prev_frame_obb_b = obb_now_b;
    uint32_t tex_now_u = __atomic_load_n(&g_lp_tex_uploads, __ATOMIC_RELAXED);
    uint32_t tex_delta_u = tex_now_u - g_prev_frame_tex_u;
    g_prev_frame_tex_u = tex_now_u;
    uint64_t cur_frame_us = (g_prev_swap_us > 0 && now > g_prev_swap_us) ? (now - g_prev_swap_us) : 0ULL;
    BionicObbIoStats hitch_obb;
    bionic_io_get_obb_stats(&hitch_obb);
    uint64_t hitch_tex_now = __atomic_load_n(&g_lp_tex_total_us, __ATOMIC_RELAXED);
    uint64_t hitch_ds_now = __atomic_load_n(&g_lp_tex_ds_cpu_us, __ATOMIC_RELAXED);
    uint64_t hitch_shader_now = __atomic_load_n(&g_lp_shd_us, __ATOMIC_RELAXED);
    uint64_t hitch_frame_us = hitch_prev_entry && now > hitch_prev_entry ? now - hitch_prev_entry : 0;
    hitch_prev_entry = now;
    if (hitch_frame_us >= 100000 && hitch_prev_draws >= 60) {
        LOGI("[HITCH] swap=%u frame_ms=%.2f prev_drw=%u obb_ms=%.2f tex_ms=%.2f astc_ms=%.2f shader_ms=%.2f draw_ms=%.2f swap_ms=%.2f scope=completed_processwide",
             idx, (double)hitch_frame_us / 1000.0, hitch_prev_draws,
             (double)(hitch_obb.read_us - hitch_io) / 1000.0,
             (double)(hitch_tex_now - hitch_tex) / 1000.0,
             (double)(hitch_ds_now - hitch_ds) / 1000.0,
             (double)(hitch_shader_now - hitch_shader) / 1000.0,
             (double)(g_perf_draw_us - hitch_draw) / 1000.0,
             (double)(g_perf_swap_us - hitch_swap) / 1000.0);
    }
    hitch_prev_draws = draws_this_frame;
    hitch_io = hitch_obb.read_us; hitch_tex = hitch_tex_now; hitch_ds = hitch_ds_now;
    hitch_shader = hitch_shader_now; hitch_draw = g_perf_draw_us; hitch_swap = g_perf_swap_us;
    int vid_playing = video_vita_is_playing();
    int active_load_frame = (obb_delta_b >= 128ULL * 1024ULL) || (tex_delta_u >= 3u) || (cur_frame_us >= 180000ULL);
    if (active_load_frame && draws_this_frame < 20) {
        g_load_activity_until_us = now + 550000ULL;
        g_empty_frames = 0;
    } else if (draws_this_frame >= 20 ||
               (draws_this_frame >= 3 && !active_load_frame && now >= g_load_activity_until_us)) {
        if (g_load_ui_active) {
            LOGI("[LOAD-UI] Hiding loading overlay (game active at swap=%u, drw=%u, vid=%d)",
                 (unsigned)idx, (unsigned)draws_this_frame, vid_playing);
            g_load_ui_active = 0;
        }
        g_empty_frames = 0;
        g_load_tex_uploads = 0;
    } else {
        if (draws_this_frame <= 1 && !vid_playing) g_empty_frames++;
        else g_empty_frames = 0;
    }

    if (idx == 1) {
        g_last_fps_us = now;
        g_prev_swap_us = now;
        g_last_fps_frame = 1;
        g_last_fps_draws = g_draw_cnt;
        g_last_fps_rebased = g_rebased_draws;
        g_last_fps_rc_hit = g_rebase_cache_hits;
        g_last_fps_rc_miss = g_rebase_cache_misses;
        g_last_fps_rc_dyn = g_rebase_dyn_skips;
        g_last_fps_shd_m = g_shader_cache_misses;
        uint64_t boot_us = (now > g_boot_start_us) ? (now - g_boot_start_us) : 0;
        LOGI("[EGL] eglSwapBuffers #1 (shaders=%u, progs=%u, draws=%u)",
             g_shader_cmp_cnt, g_prog_link_cnt, g_draw_cnt);
        LOGI("[SHADER] Boot-to-frame1 summary: progs=%u hits=%u misses=%u shader_ms=%.1f boot_ms=%.1f",
             g_prog_link_cnt, g_shader_cache_hits, g_shader_cache_misses,
             (double)g_shader_link_total_us / 1000.0, (double)boot_us / 1000.0);
        if (g_draw_cnt == 0) {
            VitaOverlaySavedState st;
            capture_overlay_state(&st);
            char detail[96];
            snprintf(detail, sizeof(detail), "SHADERS: %u  (CACHED: %u  NEW: %u)",
                     (unsigned)g_prog_link_cnt, (unsigned)g_shader_cache_hits, (unsigned)g_shader_cache_misses);
            draw_boot_screen(0.95f, "STARTING IMPLOSION", detail, &st);
            test_harness_before_swap(idx);
            return EGL_TRUE;
        }
    } else {
        uint64_t frame_us = (now > g_prev_swap_us) ? (now - g_prev_swap_us) : 0;
        if (frame_us > g_win_max_frame_us) g_win_max_frame_us = frame_us;
        if (frame_us > g_lp_win_max_block_us) g_lp_win_max_block_us = frame_us;
        loadprof_tick(now, "swap", draws_this_frame);

        // Time-based 2.0-second telemetry window (works cleanly at any real-HW FPS)
        uint64_t dt_us = (now > g_last_fps_us) ? (now - g_last_fps_us) : 1;
        if (dt_us >= 2000000ULL) {
            uint32_t dframes = idx - g_last_fps_frame;
            if (dframes == 0) dframes = 1;
            double fps = (double)dframes * 1000000.0 / (double)dt_us;
            double avg_ms = (double)dt_us / ((double)dframes * 1000.0);
            double max_ms = (double)g_win_max_frame_us / 1000.0;
            uint32_t ddraws = g_draw_cnt - g_last_fps_draws;
            uint32_t drw_pf = ddraws / dframes;
            uint32_t dreb = g_rebased_draws - g_last_fps_rebased;
            uint32_t dhit = g_rebase_cache_hits - g_last_fps_rc_hit;
            uint32_t dmiss = g_rebase_cache_misses - g_last_fps_rc_miss;
            uint32_t ddyn = g_rebase_dyn_skips - g_last_fps_rc_dyn;
            uint32_t dshdm = g_shader_cache_misses - g_last_fps_shd_m;

            SceKernelFreeMemorySizeInfo mi;
            memset(&mi, 0, sizeof(mi));
            mi.size = sizeof(mi);
            sceKernelGetFreeMemorySize(&mi);
            // Throttle mallinfo() full-heap freelist walk to once every 10s (5 windows) to avoid Cortex-A9 spikes
            static uint32_t s_perf_win_cnt = 0;
            static uint32_t s_cached_heap_u_mb = 0;
            static uint32_t s_cached_heap_f_mb = 0;
            if ((s_perf_win_cnt++ % 5u) == 0u) {
                struct mallinfo heap = mallinfo();
                s_cached_heap_u_mb = (uint32_t)((size_t)heap.uordblks / (1024 * 1024));
                s_cached_heap_f_mb = (uint32_t)((size_t)heap.fordblks / (1024 * 1024));
            }
            uint32_t lpddr_mb = (uint32_t)(mi.size_user / (1024 * 1024));
            uint32_t cdram_mb = (uint32_t)(mi.size_cdram / (1024 * 1024));
            uint32_t heap_u_mb = s_cached_heap_u_mb;
            uint32_t heap_f_mb = s_cached_heap_f_mb;
            uint32_t vgl_ram_mb  = (uint32_t)(vglMemFree(VGL_MEM_RAM) / (1024 * 1024));
            uint32_t vgl_vram_mb = (uint32_t)(vglMemFree(VGL_MEM_VRAM) / (1024 * 1024));
            if (!g_is_vita3k && vgl_vram_mb > 140u) {
                g_is_vita3k = 1;
                LOGI("[VGL-ENV] Vita3K detected (vgl_vram=%uMB > 140MB); enabling VKTextureCache staging-ring flush guard", vgl_vram_mb);
            }
            if (g_cfg_pool_telemetry)
                LOGI("[POOL] swap=%u ram_kb=%u vram_kb=%u phycont_kb=%u external_kb=%u sys_phycont_kb=%u",
                     idx, (unsigned)(vglMemFree(VGL_MEM_RAM) / 1024),
                     (unsigned)(vglMemFree(VGL_MEM_VRAM) / 1024),
                     (unsigned)(vglMemFree(VGL_MEM_PHYCONT) / 1024),
                     (unsigned)(vglMemFree(VGL_MEM_EXTERNAL) / 1024),
                     (unsigned)(mi.size_phycont / 1024));

            diag_snapshot(vglMemFree(VGL_MEM_RAM)/1024, vglMemFree(VGL_MEM_VRAM)/1024, vglMemFree(VGL_MEM_PHYCONT)/1024, mi.size_user/1024, mi.size_cdram/1024, mi.size_phycont/1024, heap_u_mb, heap_f_mb);
            if (g_cfg_threads_telemetry) diag_threads_window();
            unsigned gc_events, alloc_failures;
            vgl_diagnostics_window(&gc_events, &alloc_failures);
            if (g_cfg_vgl_diagnostics) LOGI("[VGL] swap=%u forced_gc=%u alloc_fail=%u", idx, gc_events, alloc_failures);
            static uint64_t last_cpu_us = 0, last_swap_us = 0, last_draw_us = 0;
            static uint32_t last_st_skip = 0;
            double cpu_ms = (double)(g_perf_cpu_us - last_cpu_us) / (1000.0 * dframes);
            double swap_ms = (double)(g_perf_swap_us - last_swap_us) / (1000.0 * dframes);
            double draw_us = (double)(g_perf_draw_us - last_draw_us) / dframes;
            uint32_t dst_skip = g_gl_state_skipped - last_st_skip;
            last_cpu_us = g_perf_cpu_us; last_swap_us = g_perf_swap_us; last_draw_us = g_perf_draw_us; last_st_skip = g_gl_state_skipped;
            LOGI("[PERF] swap=%u res=%dx%d fps=%.1f avg=%.1fms max=%.1fms drw/f=%u rebased=%u(hit=%u,dyn=%u,miss=%u,ebo=%uKB) shd_miss=%u st_skip=%u sys_lpddr=%uMB sys_cdram=%uMB vgl_ram=%uMB vgl_vram=%uMB heap_used=%uMB heap_free=%uMB tex_ds=%u(%uKB_saved) cpu_ms=%.2f swap_ms=%.2f draw_us=%.1f",
                 idx, g_disp_w, g_disp_h, fps, avg_ms, max_ms, drw_pf,
                 dreb, dhit, ddyn, dmiss, (unsigned)(g_rebase_ebo_bytes / 1024u), dshdm, dst_skip,
                 lpddr_mb, cdram_mb, vgl_ram_mb, vgl_vram_mb, heap_u_mb, heap_f_mb,
                 g_tex_downscaled_cnt, (unsigned)(g_tex_bytes_saved / 1024ULL), cpu_ms, swap_ms, draw_us);
            {
                unsigned fds, maps, ebos = 0, tombstones = 0, rebase = 0, rings = 0, vbuf = 0;
                uint32_t mb_cnt = 0, mb_kb = 0, mb_pk_kb = 0, mb_fb = 0;
                bionic_io_resource_counts(&fds, &maps);
                dynlib_get_mb_stats(&mb_cnt, &mb_kb, &mb_pk_kb, &mb_fb);
                for (int i = 0; i < EBO_GEN_SLOTS; ++i) {
                    if (g_ebo_gen[i].ebo == EBO_TOMBSTONE) ++tombstones;
                    else if (g_ebo_gen[i].ebo) ++ebos;
                }
                for (int i = 0; i < REBASE_CACHE_SLOTS; ++i) rebase += !!g_rebase_cache[i].valid;
                for (int i = 0; i < BUF_RING_SLOTS; ++i) rings += !!g_buf_ring[i].buf;
                for (int i = 0; i < VRAM_BUF_SLOTS; ++i) vbuf += !!g_vram_bufs[i].buf;
                LOGI("[RES] swap=%u tracked_fds_approx=%u mmap=%u/4096 mb=%u(%uKB,pk=%uKB,fb=%u) ebo=%u/4096 tomb=%u rebase=%u/1024 ring=%u/%u(ovf=%u) vbuf=%u/2048 heap_used=%uMB heap_free=%uMB vgl_ram=%uMB vgl_vram=%uMB heap_sample_age_windows=%u",
                     idx, fds, maps, mb_cnt, mb_kb, mb_pk_kb, mb_fb, ebos, tombstones, rebase, rings, (unsigned)BUF_RING_SLOTS, g_buf_ring_overflows, vbuf,
                     heap_u_mb, heap_f_mb, vgl_ram_mb, vgl_vram_mb, (s_perf_win_cnt - 1u) % 5u);
                ebo_gen_rehash_if_needed(tombstones);
            }
            {
                int top = 0;
                for (int i = 1; i < 16; i++)
                    if (g_rebase_offenders[i].misses > g_rebase_offenders[top].misses) top = i;
                RebaseOffender *o = &g_rebase_offenders[top];
                LOGI("[REBASE] swap=%u miss_reason=new:%u,evicted:%u,gen:%u,stream:%u,no_gpu:%u top_approx=ebo:%u,count:%d,offset:%u,events:%u",
                     idx, g_rebase_reasons[0], g_rebase_reasons[1], g_rebase_reasons[2],
                     g_rebase_reasons[3], g_rebase_reasons[4], o->ebo, (int)o->count,
                     (unsigned)o->off, o->misses);
                memset(g_rebase_reasons, 0, sizeof(g_rebase_reasons));
                memset(g_rebase_offenders, 0, sizeof(g_rebase_offenders));
            }
            {
                static uint32_t s_vram_prev_mb = 9999u;
                static uint32_t s_vram_min_mb  = 9999u;
                static uint32_t s_vram_win_cnt = 0;
                int big_delta = (s_vram_prev_mb == 9999u) ||
                                (vgl_vram_mb + 6u <= s_vram_prev_mb) ||
                                (vgl_vram_mb >= s_vram_prev_mb + 12u) ||
                                (vgl_vram_mb < s_vram_min_mb);
                if (big_delta || (s_vram_win_cnt % 5u) == 0u) {
                    if (vgl_vram_mb < s_vram_min_mb) s_vram_min_mb = vgl_vram_mb;
                    vram_log_breakdown(big_delta ? "change" : "periodic", vgl_vram_mb, vgl_ram_mb);
                }
                s_vram_prev_mb = vgl_vram_mb;
                s_vram_win_cnt++;
            }
            impl_log_flush();

            g_hud_fps = (float)fps;
            g_hud_avg_ms = (float)avg_ms;
            g_hud_max_ms = (float)max_ms;
            g_hud_draws_pf = drw_pf;
            g_hud_lpddr_mb = lpddr_mb;
            g_hud_cdram_mb = cdram_mb;
            g_hud_heap_mb = heap_u_mb;

            g_last_fps_us = now;
            g_last_fps_frame = idx;
            g_last_fps_draws = g_draw_cnt;
            g_last_fps_rebased = g_rebased_draws;
            g_last_fps_rc_hit = g_rebase_cache_hits;
            g_last_fps_rc_miss = g_rebase_cache_misses;
            g_last_fps_rc_dyn = g_rebase_dyn_skips;
            g_last_fps_shd_m = g_shader_cache_misses;
            g_win_max_frame_us = 0;
        }
    }

    // L5/P3: draw animated Implosion loading banner during empty black frames or active asset loads
    // (works even when Unity keeps rendering a 4..18 draw UI/title backdrop while loading!)
    if (g_cfg_loading_overlay && idx >= 10 &&
        ((g_empty_frames >= 12 && !vid_playing) || (draws_this_frame < 20 && now < g_load_activity_until_us))) {
        if (now > g_last_load_ovl_us && (now - g_last_load_ovl_us) >= 140000ULL) {
            g_last_load_ovl_us = now;
            g_load_anim_step++;
        }
        if (!g_load_ui_active) {
            g_load_ui_active = 1;
            LOGI("[LOAD-UI] Showing loading overlay (transition swap=%u, empty=%u, drw=%u, obb=%uMB)",
                 (unsigned)idx, (unsigned)g_empty_frames, (unsigned)draws_this_frame,
                 (unsigned)(obb_now_b / (1024ULL * 1024ULL)));
        }
        VitaOverlaySavedState st;
        capture_overlay_state(&st);
        vita_overlay_draw_loading_banner(g_load_anim_step, g_load_tex_uploads,
                                         (uint32_t)(obb_now_b / (1024ULL * 1024ULL)), 0, &st);
    }

    {
        char broken_name[64];
        uint64_t broken_us = 0;
        if (bionic_io_get_recent_broken_asset(broken_name, sizeof(broken_name), &broken_us) &&
            now >= broken_us && (now - broken_us) < 15000000ULL) {
            VitaOverlaySavedState st;
            capture_overlay_state(&st);
            vita_overlay_draw_obb_error_banner(broken_name, &st);
        }
    }

    if (g_show_perf_hud) {
        VitaOverlaySavedState st;
        capture_overlay_state(&st);
        vita_overlay_draw_perf_hud(g_hud_fps, g_hud_avg_ms, g_hud_max_ms,
                                   g_hud_draws_pf, g_hud_lpddr_mb, g_hud_cdram_mb,
                                   g_hud_heap_mb, &st);
    }

    if (g_menu_open) {
        VitaOverlaySavedState st;
        capture_overlay_state(&st);
        VitaConfigMenuState ms;
        ms.selected                = g_menu_selected;
        ms.unlock_full_version     = g_cfg_unlock_full_version;
        ms.unlock_all_progress     = g_cfg_unlock_all_progress;
        ms.unlock_all_skills_stats = g_cfg_unlock_all_skills_stats;
        ms.no_skill_cooldown       = g_cfg_no_skill_cooldown;
        ms.no_skill_energy_cost    = g_cfg_no_skill_energy;
        ms.one_hit_kill            = g_cfg_one_hit_kill;
        ms.show_fps                = g_show_perf_hud;
        ms.fps_cap                 = g_cfg_fps_cap;
        ms.loading_overlay         = g_cfg_loading_overlay;
        ms.boot_screen             = g_cfg_boot_screen;
        ms.saved_flash             = (now < g_menu_saved_until_us) ? 1 : 0;
        vita_overlay_draw_config_menu(&ms, &st);
    }

    test_harness_before_swap(idx);
    uint64_t swap_entry_us = sceKernelGetProcessTimeWide();
    if (g_perf_swap_return_us) g_perf_cpu_us += swap_entry_us - g_perf_swap_return_us;
    diag_op(1, idx, 0);
    vglSwapBuffers(GL_FALSE);
    g_perf_swap_return_us = sceKernelGetProcessTimeWide();
    __atomic_add_fetch(&g_completed_swaps, 1u, __ATOMIC_RELAXED);
    diag_swap_complete();
    g_perf_swap_us += g_perf_swap_return_us - swap_entry_us;
    // Deletion is deferred by vitaGL for in-flight GPU work. Rate limit to avoid
    // recreating the cache on every frame when all pools are under pressure.
    static uint64_t last_trim_us;
    if (g_cfg_cache_trim_kb && g_rebase_ebo_bytes &&
        g_perf_swap_return_us - last_trim_us >= 10000000ULL &&
        vglMemFree(VGL_MEM_RAM) < (size_t)g_cfg_cache_trim_kb * 1024u &&
        vglMemFree(VGL_MEM_VRAM) < (size_t)g_cfg_cache_trim_kb * 1024u &&
        vglMemFree(VGL_MEM_PHYCONT) < (size_t)g_cfg_cache_trim_kb * 1024u) {
        unsigned bytes = g_rebase_ebo_bytes, entries = 0;
        for (int i = 0; i < REBASE_CACHE_SLOTS; ++i) {
            EboRebaseRec *e = &g_rebase_cache[i];
            if (!e->valid) continue;
            EboGenRec *rec = ebo_find(e->ebo);
            if (rec && rec->cached_cnt) --rec->cached_cnt;
            rebase_history_remember(e, 1);
            if (e->rebased_ebo) glDeleteBuffers(1, &e->rebased_ebo);
            e->valid = 0; e->rebased_ebo = 0; e->bytes = 0;
            ++entries;
        }
        g_rebase_ebo_bytes = 0;
        last_trim_us = g_perf_swap_return_us;
        LOGI("[CACHE-TRIM] swap=%u entries=%u bytes=%u deferred=1", idx, entries, bytes);
    }

    // Reclaim oversized transient texture decode/conversion scratch buffers after 120 idle swaps
    // (frees 1-5 MB of Newlib heap once stage loading finishes; lazily re-allocated on next load).
    if (g_cfg_scratch_trim && (g_ds_scratch_cap > 256u * 1024u || g_conv_scratch_cap > 256u * 1024u)) {
        static uint32_t s_last_tex_u = 0;
        static uint32_t s_idle_swaps = 0;
        uint32_t cur_tex_u = __atomic_load_n(&g_lp_tex_uploads, __ATOMIC_RELAXED);
        if (cur_tex_u == s_last_tex_u) {
            if (++s_idle_swaps >= 120u) {
                size_t freed_b = 0;
                if (g_ds_scratch && g_ds_scratch_cap > 256u * 1024u) {
                    freed_b += g_ds_scratch_cap;
                    free(g_ds_scratch);
                    g_ds_scratch = NULL;
                    g_ds_scratch_cap = 0;
                }
                if (g_conv_scratch && g_conv_scratch_cap > 256u * 1024u) {
                    freed_b += g_conv_scratch_cap;
                    free(g_conv_scratch);
                    g_conv_scratch = NULL;
                    g_conv_scratch_cap = 0;
                }
                if (freed_b > 0) {
                    LOGI("[SCRATCH-TRIM] swap=%u freed=%uKB", idx, (unsigned)(freed_b / 1024u));
                }
                s_idle_swaps = 0;
            }
        } else {
            s_last_tex_u = cur_tex_u;
            s_idle_swaps = 0;
        }
    }

    if (g_cfg_fps_cap == 30) {
        uint64_t after = sceKernelGetProcessTimeWide();
        uint64_t elapsed = (after > g_prev_swap_us) ? (after - g_prev_swap_us) : 0;
        if (elapsed < 33000ULL) {
            sceKernelDelayThread((SceUInt)(33000ULL - elapsed));
        }
    }
    g_prev_swap_us = sceKernelGetProcessTimeWide();
    return EGL_TRUE;
}
EGLint egl_shim_GetError(void) { return EGL_SUCCESS; }

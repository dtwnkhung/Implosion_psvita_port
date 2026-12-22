#ifndef IMPLOSION_VITA_OVERLAY_H
#define IMPLOSION_VITA_OVERLAY_H

#include <stdint.h>
#include <vitaGL.h>

#ifdef __cplusplus
extern "C" {
#endif

// Saved Unity GL state needed for 100% non-destructive overlay rendering
typedef struct {
    GLuint    program;
    GLuint    draw_fbo;
    GLint     vp_x, vp_y;
    GLsizei   vp_w, vp_h;
    GLint     sc_x, sc_y;
    GLsizei   sc_w, sc_h;
    uint8_t   scissor_en;
    uint8_t   depth_en;
    uint8_t   depth_mask;
    uint8_t   cull_en;
    uint8_t   blend_en;
    uint8_t   stencil_en;
    uint8_t   color_mask[4];
    GLenum    blend_src_rgb, blend_dst_rgb;
    GLenum    blend_src_a,   blend_dst_a;
    GLuint    vao;
    GLuint    array_buf;
    GLuint    ebo;
    uint32_t  attrib_en_mask;
    GLuint    attrib_vbo[2];
    GLint     attrib_size[2];
    GLenum    attrib_type[2];
    GLboolean attrib_norm[2];
    GLsizei   attrib_stride[2];
    uintptr_t attrib_off[2];
} VitaOverlaySavedState;

// Compile tiny built-in 2D color shader (must be called once right after vitaGL init)
void vita_overlay_init(void);
void vita_overlay_set_viewport(int w, int h);

// Full-screen boot / loading progress screen (clears screen + draws progress + swaps)
void vita_overlay_draw_boot_screen(float progress01, const char *stage_line, const char *detail_line,
                                   const VitaOverlaySavedState *saved);

// Plain black frame + swap: used instead of the boot screen when boot_screen=0
void vita_overlay_draw_black_frame(const VitaOverlaySavedState *saved);

// Sleek bottom-center shader compilation progress toast (draws on top of current FBO 0; optional swap)
void vita_overlay_draw_shader_banner(uint32_t progs_done, uint32_t hits, uint32_t misses,
                                     uint32_t last_ms, int do_swap,
                                     const VitaOverlaySavedState *saved);

// Sleek bottom-center animated loading indicator during black asset/scene transitions (L5)
void vita_overlay_draw_loading_banner(uint32_t anim_step, uint32_t tex_cnt, uint32_t obb_mb,
                                      int do_swap, const VitaOverlaySavedState *saved);

// Compact top-left performance HUD (drawn right before vglSwapBuffers; does NOT swap itself)
void vita_overlay_draw_perf_hud(float fps, float avg_ms, float max_ms,
                                uint32_t draws_per_frame, uint32_t free_lpddr_mb,
                                uint32_t free_cdram_mb, uint32_t heap_used_mb,
                                const VitaOverlaySavedState *saved);

// Clear bottom-center warning when an OBB split asset is incomplete in a mirror OBB (does NOT swap itself)
void vita_overlay_draw_obb_error_banner(const char *asset_name, const VitaOverlaySavedState *saved);

#define VITA_MENU_ROWS 10

// In-game PS Vita config & unlock menu (opened with L+R+START; drawn right before vglSwapBuffers)
typedef struct {
    int selected;
    int unlock_full_version;
    int unlock_all_progress;
    int unlock_all_skills_stats;
    int no_skill_cooldown;
    int no_skill_energy_cost;
    int one_hit_kill;
    int show_fps;
    int fps_cap;
    int loading_overlay;
    int boot_screen;
    int saved_flash;
} VitaConfigMenuState;

void vita_overlay_draw_config_menu(const VitaConfigMenuState *m, const VitaOverlaySavedState *saved);

#ifdef __cplusplus
}
#endif

#endif // IMPLOSION_VITA_OVERLAY_H

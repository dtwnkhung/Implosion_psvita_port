#include "reimpl/vita_overlay.h"
#include "reimpl/logger.h"

#include <ctype.h>
#include <stdio.h>
#include <string.h>

#define OVL_SCREEN_W 960.0f
#define OVL_SCREEN_H 544.0f
#define OVL_MAX_VERTS 16384

typedef struct {
    float   x, y, z, w;
    uint8_t r, g, b, a;
} OvlVert;

static OvlVert g_verts[OVL_MAX_VERTS];
static int     g_nverts = 0;
static GLuint  g_ovl_prog = 0;
static GLuint  g_ovl_vbo  = 0;
static GLint   g_loc_pos  = 0;
static GLint   g_loc_col  = 1;
static int     g_ovl_ready = 0;
static GLsizei g_ovl_vp_w  = 960;
static GLsizei g_ovl_vp_h  = 544;

// Compact 5x7 uppercase bitmap font (ASCII 32..95, 5 columns per char, bit 0 = top row)
static const uint8_t g_font5x7[64][5] = {
    {0x00,0x00,0x00,0x00,0x00}, // ' ' 32
    {0x00,0x00,0x5F,0x00,0x00}, // '!' 33
    {0x00,0x07,0x00,0x07,0x00}, // '"' 34
    {0x14,0x7F,0x14,0x7F,0x14}, // '#' 35
    {0x24,0x2A,0x7F,0x2A,0x12}, // '$' 36
    {0x23,0x13,0x08,0x64,0x62}, // '%' 37
    {0x36,0x49,0x55,0x22,0x50}, // '&' 38
    {0x00,0x05,0x03,0x00,0x00}, // ''' 39
    {0x00,0x1C,0x22,0x41,0x00}, // '(' 40
    {0x00,0x41,0x22,0x1C,0x00}, // ')' 41
    {0x14,0x08,0x3E,0x08,0x14}, // '*' 42
    {0x08,0x08,0x3E,0x08,0x08}, // '+' 43
    {0x00,0x50,0x30,0x00,0x00}, // ',' 44
    {0x08,0x08,0x08,0x08,0x08}, // '-' 45
    {0x00,0x60,0x60,0x00,0x00}, // '.' 46
    {0x20,0x10,0x08,0x04,0x02}, // '/' 47
    {0x3E,0x51,0x49,0x45,0x3E}, // '0' 48
    {0x00,0x42,0x7F,0x40,0x00}, // '1' 49
    {0x42,0x61,0x51,0x49,0x46}, // '2' 50
    {0x21,0x41,0x45,0x4B,0x31}, // '3' 51
    {0x18,0x14,0x12,0x7F,0x10}, // '4' 52
    {0x27,0x45,0x45,0x45,0x39}, // '5' 53
    {0x3C,0x4A,0x49,0x49,0x30}, // '6' 54
    {0x01,0x71,0x09,0x05,0x03}, // '7' 55
    {0x36,0x49,0x49,0x49,0x36}, // '8' 56
    {0x06,0x49,0x49,0x29,0x1E}, // '9' 57
    {0x00,0x36,0x36,0x00,0x00}, // ':' 58
    {0x00,0x56,0x36,0x00,0x00}, // ';' 59
    {0x08,0x14,0x22,0x41,0x00}, // '<' 60
    {0x14,0x14,0x14,0x14,0x14}, // '=' 61
    {0x00,0x41,0x22,0x14,0x08}, // '>' 62
    {0x02,0x01,0x51,0x09,0x06}, // '?' 63
    {0x32,0x49,0x79,0x41,0x3E}, // '@' 64
    {0x7E,0x11,0x11,0x11,0x7E}, // 'A' 65
    {0x7F,0x49,0x49,0x49,0x36}, // 'B' 66
    {0x3E,0x41,0x41,0x41,0x22}, // 'C' 67
    {0x7F,0x41,0x41,0x22,0x1C}, // 'D' 68
    {0x7F,0x49,0x49,0x49,0x41}, // 'E' 69
    {0x7F,0x09,0x09,0x09,0x01}, // 'F' 70
    {0x3E,0x41,0x49,0x49,0x7A}, // 'G' 71
    {0x7F,0x08,0x08,0x08,0x7F}, // 'H' 72
    {0x00,0x41,0x7F,0x41,0x00}, // 'I' 73
    {0x20,0x40,0x41,0x3F,0x01}, // 'J' 74
    {0x7F,0x08,0x14,0x22,0x41}, // 'K' 75
    {0x7F,0x40,0x40,0x40,0x40}, // 'L' 76
    {0x7F,0x02,0x0C,0x02,0x7F}, // 'M' 77
    {0x7F,0x04,0x08,0x10,0x7F}, // 'N' 78
    {0x3E,0x41,0x41,0x41,0x3E}, // 'O' 79
    {0x7F,0x09,0x09,0x09,0x06}, // 'P' 80
    {0x3E,0x41,0x51,0x21,0x5E}, // 'Q' 81
    {0x7F,0x09,0x19,0x29,0x46}, // 'R' 82
    {0x46,0x49,0x49,0x49,0x31}, // 'S' 83
    {0x01,0x01,0x7F,0x01,0x01}, // 'T' 84
    {0x3F,0x40,0x40,0x40,0x3F}, // 'U' 85
    {0x1F,0x20,0x40,0x20,0x1F}, // 'V' 86
    {0x3F,0x40,0x38,0x40,0x3F}, // 'W' 87
    {0x63,0x14,0x08,0x14,0x63}, // 'X' 88
    {0x07,0x08,0x70,0x08,0x07}, // 'Y' 89
    {0x61,0x51,0x49,0x45,0x43}, // 'Z' 90
    {0x00,0x7F,0x41,0x41,0x00}, // '[' 91
    {0x02,0x04,0x08,0x10,0x20}, // '\' 92
    {0x00,0x41,0x41,0x7F,0x00}, // ']' 93
    {0x04,0x02,0x01,0x02,0x04}, // '^' 94
    {0x40,0x40,0x40,0x40,0x40}, // '_' 95
};

static const char *k_ovl_vs =
    "attribute highp vec4 a_pos;\n"
    "attribute lowp vec4 a_col;\n"
    "varying lowp vec4 v_col;\n"
    "void main() {\n"
    "    gl_Position = a_pos;\n"
    "    v_col = a_col;\n"
    "}\n";

static const char *k_ovl_fs =
    "precision mediump float;\n"
    "varying lowp vec4 v_col;\n"
    "void main() {\n"
    "    gl_FragColor = v_col;\n"
    "}\n";

void vita_overlay_set_viewport(int w, int h) {
    if (w > 0 && h > 0) {
        g_ovl_vp_w = (GLsizei)w;
        g_ovl_vp_h = (GLsizei)h;
    }
}

void vita_overlay_init(void) {
    if (g_ovl_ready) return;
    GLuint vs = glCreateShader(GL_VERTEX_SHADER);
    GLuint fs = glCreateShader(GL_FRAGMENT_SHADER);
    glShaderSource(vs, 1, &k_ovl_vs, NULL);
    glCompileShader(vs);
    glShaderSource(fs, 1, &k_ovl_fs, NULL);
    glCompileShader(fs);
    GLuint p = glCreateProgram();
    glAttachShader(p, vs);
    glAttachShader(p, fs);
    glBindAttribLocation(p, 0, "a_pos");
    glBindAttribLocation(p, 1, "a_col");
    glLinkProgram(p);
    GLint ok = 0;
    glGetProgramiv(p, GL_LINK_STATUS, &ok);
    glDeleteShader(vs);
    glDeleteShader(fs);
    if (ok) {
        g_ovl_prog = p;
        g_loc_pos = glGetAttribLocation(p, "a_pos");
        g_loc_col = glGetAttribLocation(p, "a_col");
        if (g_loc_pos < 0) g_loc_pos = 0;
        if (g_loc_col < 0) g_loc_col = 1;
        glGenBuffers(1, &g_ovl_vbo);
        g_ovl_ready = 1;
        LOGI("[OVL] Overlay 2D shader initialized (prog=%u, vbo=%u, loc_pos=%d, loc_col=%d)",
             g_ovl_prog, g_ovl_vbo, (int)g_loc_pos, (int)g_loc_col);
    } else {
        glDeleteProgram(p);
        LOGW("[OVL] Overlay 2D shader link failed");
    }
}

static inline float px_to_ndc_x(float x) { return (x / OVL_SCREEN_W) * 2.0f - 1.0f; }
static inline float px_to_ndc_y(float y) { return 1.0f - (y / OVL_SCREEN_H) * 2.0f; }

static void ovl_rect(float x, float y, float w, float h, uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
    if (g_nverts + 6 > OVL_MAX_VERTS) return;
    float x0 = px_to_ndc_x(x),     x1 = px_to_ndc_x(x + w);
    float y0 = px_to_ndc_y(y),     y1 = px_to_ndc_y(y + h);
    OvlVert *v = &g_verts[g_nverts];
    v[0] = (OvlVert){ x0, y0, 0.0f, 1.0f, r, g, b, a };
    v[1] = (OvlVert){ x1, y0, 0.0f, 1.0f, r, g, b, a };
    v[2] = (OvlVert){ x1, y1, 0.0f, 1.0f, r, g, b, a };
    v[3] = (OvlVert){ x0, y0, 0.0f, 1.0f, r, g, b, a };
    v[4] = (OvlVert){ x1, y1, 0.0f, 1.0f, r, g, b, a };
    v[5] = (OvlVert){ x0, y1, 0.0f, 1.0f, r, g, b, a };
    g_nverts += 6;
}

static void ovl_rect_grad_v(float x, float y, float w, float h,
                            uint8_t r0, uint8_t g0, uint8_t b0, uint8_t a0,
                            uint8_t r1, uint8_t g1, uint8_t b1, uint8_t a1) {
    if (g_nverts + 6 > OVL_MAX_VERTS) return;
    float x0 = px_to_ndc_x(x), x1 = px_to_ndc_x(x + w);
    float y0 = px_to_ndc_y(y), y1 = px_to_ndc_y(y + h);
    OvlVert *v = &g_verts[g_nverts];
    v[0] = (OvlVert){ x0, y0, 0.0f, 1.0f, r0, g0, b0, a0 };
    v[1] = (OvlVert){ x1, y0, 0.0f, 1.0f, r0, g0, b0, a0 };
    v[2] = (OvlVert){ x1, y1, 0.0f, 1.0f, r1, g1, b1, a1 };
    v[3] = (OvlVert){ x0, y0, 0.0f, 1.0f, r0, g0, b0, a0 };
    v[4] = (OvlVert){ x1, y1, 0.0f, 1.0f, r1, g1, b1, a1 };
    v[5] = (OvlVert){ x0, y1, 0.0f, 1.0f, r1, g1, b1, a1 };
    g_nverts += 6;
}

static void ovl_text(float x, float y, float scale, const char *txt,
                     uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
    if (!txt) return;
    float cx = x;
    for (const char *p = txt; *p; p++) {
        int ch = toupper((unsigned char)*p);
        if (ch >= 32 && ch <= 95) {
            const uint8_t *cols = g_font5x7[ch - 32];
            for (int col = 0; col < 5; col++) {
                uint8_t bits = cols[col];
                if (!bits) continue;
                int row = 0;
                while (row < 7) {
                    if (bits & (1u << row)) {
                        int run = 1;
                        while (row + run < 7 && (bits & (1u << (row + run)))) run++;
                        ovl_rect(cx + col * scale, y + row * scale, scale, run * scale, r, g, b, a);
                        row += run;
                    } else {
                        row++;
                    }
                }
            }
        }
        cx += 6.0f * scale;
    }
}

static float ovl_text_width(const char *txt, float scale) {
    if (!txt || !txt[0]) return 0.0f;
    size_t len = strlen(txt);
    return (float)len * 6.0f * scale - scale;
}

static void ovl_flush(const VitaOverlaySavedState *saved, int clear_first) {
    if (!g_ovl_ready || g_nverts <= 0) return;

    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glBindVertexArray(0);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_CULL_FACE);
    glDisable(GL_STENCIL_TEST);
    glDepthMask(GL_FALSE);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

    if (clear_first) {
        glClearColor(0.03f, 0.06f, 0.12f, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT);
    }
    // Set viewport AFTER glClear (so scene_reset has started the GXM scene and set is_rendering_display=GL_TRUE)
    glViewport(0, 0, g_ovl_vp_w, g_ovl_vp_h);

    glUseProgram(g_ovl_prog);
    if (saved) {
        uint32_t m = saved->attrib_en_mask;
        for (int a = 0; a < 16; a++) {
            if ((m & (1u << a)) && a != g_loc_pos && a != g_loc_col) {
                glDisableVertexAttribArray((GLuint)a);
            }
        }
    }
    glBindBuffer(GL_ARRAY_BUFFER, g_ovl_vbo);
    glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)(g_nverts * (int)sizeof(OvlVert)), g_verts, GL_DYNAMIC_DRAW);
    glEnableVertexAttribArray((GLuint)g_loc_pos);
    glEnableVertexAttribArray((GLuint)g_loc_col);
    glVertexAttribPointer((GLuint)g_loc_pos, 4, GL_FLOAT, GL_FALSE, sizeof(OvlVert), (const void *)0);
    glVertexAttribPointer((GLuint)g_loc_col, 4, GL_UNSIGNED_BYTE, GL_TRUE, sizeof(OvlVert), (const void *)16);
    glDrawArrays(GL_TRIANGLES, 0, g_nverts);

    // Strictly restore ALL tracked Unity GL state
    if (saved) {
        if (g_loc_pos >= 2) glDisableVertexAttribArray((GLuint)g_loc_pos);
        if (g_loc_col >= 2) glDisableVertexAttribArray((GLuint)g_loc_col);
        for (int a = 0; a < 2; a++) {
            glBindBuffer(GL_ARRAY_BUFFER, saved->attrib_vbo[a]);
            if (saved->attrib_size[a] > 0) {
                glVertexAttribPointer((GLuint)a, saved->attrib_size[a], saved->attrib_type[a],
                                      saved->attrib_norm[a], saved->attrib_stride[a],
                                      (const void *)saved->attrib_off[a]);
            }
            if (saved->attrib_en_mask & (1u << a)) glEnableVertexAttribArray((GLuint)a);
            else glDisableVertexAttribArray((GLuint)a);
        }
        for (int a = 2; a < 16; a++) {
            if (saved->attrib_en_mask & (1u << a)) glEnableVertexAttribArray((GLuint)a);
        }
        glBindBuffer(GL_ARRAY_BUFFER, saved->array_buf);
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, saved->ebo);
        glBindVertexArray(saved->vao);
        glUseProgram(saved->program);
        glBindFramebuffer(GL_FRAMEBUFFER, saved->draw_fbo);
        glViewport(saved->vp_x, saved->vp_y, saved->vp_w, saved->vp_h);
        glScissor(saved->sc_x, saved->sc_y, saved->sc_w, saved->sc_h);
        if (saved->scissor_en) glEnable(GL_SCISSOR_TEST); else glDisable(GL_SCISSOR_TEST);
        if (saved->depth_en)   glEnable(GL_DEPTH_TEST);   else glDisable(GL_DEPTH_TEST);
        if (saved->cull_en)    glEnable(GL_CULL_FACE);    else glDisable(GL_CULL_FACE);
        if (saved->stencil_en) glEnable(GL_STENCIL_TEST); else glDisable(GL_STENCIL_TEST);
        glDepthMask(saved->depth_mask ? GL_TRUE : GL_FALSE);
        glColorMask(saved->color_mask[0], saved->color_mask[1], saved->color_mask[2], saved->color_mask[3]);
        if (saved->blend_en) glEnable(GL_BLEND); else glDisable(GL_BLEND);
        glBlendFuncSeparate(saved->blend_src_rgb, saved->blend_dst_rgb, saved->blend_src_a, saved->blend_dst_a);
    } else {
        glBindBuffer(GL_ARRAY_BUFFER, 0);
        glDisableVertexAttribArray((GLuint)g_loc_pos);
        glDisableVertexAttribArray((GLuint)g_loc_col);
        glUseProgram(0);
    }
    g_nverts = 0;
}

void vita_overlay_draw_boot_screen(float progress01, const char *stage_line, const char *detail_line,
                                   const VitaOverlaySavedState *saved) {
    if (!g_ovl_ready) return;
    if (progress01 < 0.0f) progress01 = 0.0f;
    if (progress01 > 1.0f) progress01 = 1.0f;
    g_nverts = 0;

    // Deep dark sci-fi metallic gradient background
    ovl_rect_grad_v(0, 0, 960, 544, 6, 12, 24, 255, 12, 24, 42, 255);
    // Subtle horizon glow band
    ovl_rect_grad_v(0, 175, 960, 120, 12, 28, 52, 0, 20, 64, 110, 90);
    ovl_rect_grad_v(0, 295, 960, 120, 20, 64, 110, 90, 10, 20, 38, 0);

    // Top & bottom thin accent rules
    ovl_rect(80, 68, 800, 2, 48, 168, 255, 160);
    ovl_rect(80, 474, 800, 2, 48, 168, 255, 110);

    // Title: IMPLOSION / NEVER LOSE HOPE
    const char *title = "IMPLOSION";
    float tw = ovl_text_width(title, 6.0f);
    ovl_text((960.0f - tw) * 0.5f + 2.0f, 152.0f, 6.0f, title, 16, 80, 140, 220);
    ovl_text((960.0f - tw) * 0.5f, 150.0f, 6.0f, title, 232, 244, 255, 255);

    const char *sub = "NEVER LOSE HOPE  -  PS VITA";
    float sw = ovl_text_width(sub, 2.5f);
    ovl_text((960.0f - sw) * 0.5f, 212.0f, 2.5f, sub, 90, 195, 255, 240);

    // Progress bar frame (centered)
    float bx = 180.0f, by = 320.0f, bw = 600.0f, bh = 22.0f;
    ovl_rect(bx - 2, by - 2, bw + 4, bh + 4, 72, 180, 255, 200);
    ovl_rect(bx, by, bw, bh, 10, 20, 36, 255);
    float fill_w = (bw - 4.0f) * progress01;
    if (fill_w > 2.0f) {
        ovl_rect_grad_v(bx + 2, by + 2, fill_w, bh - 4, 96, 224, 255, 255, 24, 128, 220, 255);
    }

    // Percentage + stage label
    char pct_buf[32];
    snprintf(pct_buf, sizeof(pct_buf), "%d%%", (int)(progress01 * 100.0f + 0.5f));
    ovl_text(bx + bw + 14.0f, by + 4.0f, 2.0f, pct_buf, 160, 228, 255, 255);

    if (stage_line && stage_line[0]) {
        float lw = ovl_text_width(stage_line, 2.2f);
        ovl_text((960.0f - lw) * 0.5f, 286.0f, 2.2f, stage_line, 220, 238, 255, 255);
    }
    if (detail_line && detail_line[0]) {
        float dw = ovl_text_width(detail_line, 1.8f);
        ovl_text((960.0f - dw) * 0.5f, 360.0f, 1.8f, detail_line, 130, 185, 225, 230);
    }

    const char *hint = "PRESS L+R+START IN-GAME FOR VITA MENU  |  L+R+SELECT FOR FPS HUD";
    float hw = ovl_text_width(hint, 1.45f);
    ovl_text((960.0f - hw) * 0.5f, 444.0f, 1.45f, hint, 120, 170, 210, 220);

    ovl_flush(saved, 1);
    vglSwapBuffers(GL_FALSE);
    glFinish();
}

void vita_overlay_draw_black_frame(const VitaOverlaySavedState *saved) {
    if (!g_ovl_ready) return;
    g_nverts = 0;
    ovl_rect(0.0f, 0.0f, 960.0f, 544.0f, 0, 0, 0, 255);
    ovl_flush(saved, 1);
    vglSwapBuffers(GL_FALSE);
    glFinish();
}

void vita_overlay_draw_shader_banner(uint32_t progs_done, uint32_t hits, uint32_t misses,
                                     uint32_t last_ms, int do_swap,
                                     const VitaOverlaySavedState *saved) {
    if (!g_ovl_ready) return;
    g_nverts = 0;

    float px = 190.0f, py = 446.0f, pw = 580.0f, ph = 66.0f;
    ovl_rect(px - 2, py - 2, pw + 4, ph + 4, 60, 180, 255, 210);
    ovl_rect(px, py, pw, ph, 8, 16, 30, 232);

    char line1[96];
    snprintf(line1, sizeof(line1), "COMPILING SHADERS: %u  (NEW:%u CACHED:%u %uMS)",
             (unsigned)progs_done, (unsigned)misses, (unsigned)hits, (unsigned)last_ms);
    float w1 = ovl_text_width(line1, 1.7f);
    ovl_text(px + (pw - w1) * 0.5f, py + 12.0f, 1.7f, line1, 224, 242, 255, 255);

    // Animated / proportional bar (Chapter 1 uses ~24 programs, overall ~64)
    float frac = (float)progs_done / 24.0f;
    if (frac > 1.0f) frac = 1.0f;
    float bx = px + 24.0f, by = py + 38.0f, bw = pw - 48.0f, bh = 14.0f;
    ovl_rect(bx, by, bw, bh, 18, 36, 60, 255);
    ovl_rect_grad_v(bx + 1, by + 1, (bw - 2.0f) * frac, bh - 2.0f,
                    90, 220, 255, 255, 30, 130, 220, 255);

    ovl_flush(saved, 0);
    if (do_swap) {
        vglSwapBuffers(GL_FALSE);
    }
}

static void ovl_tri(float x0, float y0, float x1, float y1, float x2, float y2,
                    uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
    if (g_nverts + 3 > OVL_MAX_VERTS) return;
    OvlVert *v = &g_verts[g_nverts];
    v[0] = (OvlVert){ px_to_ndc_x(x0), px_to_ndc_y(y0), 0.0f, 1.0f, r, g, b, a };
    v[1] = (OvlVert){ px_to_ndc_x(x1), px_to_ndc_y(y1), 0.0f, 1.0f, r, g, b, a };
    v[2] = (OvlVert){ px_to_ndc_x(x2), px_to_ndc_y(y2), 0.0f, 1.0f, r, g, b, a };
    g_nverts += 3;
}

static void ovl_diamond(float cx, float cy, float rx, float ry,
                        uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
    ovl_tri(cx, cy - ry, cx + rx, cy, cx, cy + ry, r, g, b, a);
    ovl_tri(cx, cy - ry, cx, cy + ry, cx - rx, cy, r, g, b, a);
}

void vita_overlay_draw_loading_banner(uint32_t anim_step, uint32_t tex_cnt, uint32_t obb_mb,
                                      int do_swap, const VitaOverlaySavedState *saved) {
    if (!g_ovl_ready) return;
    g_nverts = 0;

    // P3 sci-fi loading pill: left Implosion Warmech emblem, center status+bar, right rotating spinner
    float px = 210.0f, py = 440.0f, pw = 540.0f, ph = 72.0f;
    ovl_rect(px - 2.0f, py - 2.0f, pw + 4.0f, ph + 4.0f, 56, 188, 255, 225);
    ovl_rect_grad_v(px, py, pw, ph, 10, 20, 38, 246, 5, 11, 22, 248);

    // Subtle metallic corner ticks
    ovl_rect(px, py, 14.0f, 2.0f, 150, 240, 255, 255);
    ovl_rect(px + pw - 14.0f, py, 14.0f, 2.0f, 150, 240, 255, 255);
    ovl_rect(px, py + ph - 2.0f, 14.0f, 2.0f, 150, 240, 255, 255);
    ovl_rect(px + pw - 14.0f, py + ph - 2.0f, 14.0f, 2.0f, 150, 240, 255, 255);

    // Left: Implosion Warmech hex/diamond core emblem with pulsing inner energy core
    float ex = px + 38.0f, ey = py + ph * 0.5f;
    static const uint8_t k_pulse[8] = { 130, 165, 205, 245, 255, 235, 195, 155 };
    uint8_t core_hi = k_pulse[anim_step & 7u];
    ovl_diamond(ex, ey, 21.0f, 21.0f, 44, 155, 230, 255);
    ovl_diamond(ex, ey, 16.0f, 16.0f, 8, 18, 34, 255);
    ovl_diamond(ex, ey, 9.5f, 9.5f, (uint8_t)(core_hi / 2), core_hi, 255, 255);
    ovl_diamond(ex, ey, 4.0f, 4.0f, 235, 252, 255, 255);
    ovl_rect(ex - 25.0f, ey - 1.5f, 6.0f, 3.0f, 75, 200, 255, 230);
    ovl_rect(ex + 19.0f, ey - 1.5f, 6.0f, 3.0f, 75, 200, 255, 230);

    // Right: Rotating 8-node radial spinner (clearly animates every tick)
    float sx = px + pw - 38.0f, sy = py + ph * 0.5f;
    static const float k_dir8[8][2] = {
        {  0.000f, -1.000f }, {  0.707f, -0.707f },
        {  1.000f,  0.000f }, {  0.707f,  0.707f },
        {  0.000f,  1.000f }, { -0.707f,  0.707f },
        { -1.000f,  0.000f }, { -0.707f, -0.707f }
    };
    int sp_head = (int)(anim_step & 7u);
    for (int i = 0; i < 8; i++) {
        int dist = (sp_head - i + 8) & 7;
        uint8_t r = 20, g = 46, b = 78, a = 170;
        float sz = 5.0f;
        if (dist == 0)      { r = 225; g = 250; b = 255; a = 255; sz = 7.0f; }
        else if (dist == 1) { r = 105; g = 228; b = 255; a = 248; sz = 6.2f; }
        else if (dist == 2) { r = 54;  g = 172; b = 235; a = 225; sz = 5.6f; }
        else if (dist == 3) { r = 30;  g = 108; b = 175; a = 195; sz = 5.2f; }
        float nx = sx + k_dir8[i][0] * 16.5f - sz * 0.5f;
        float ny = sy + k_dir8[i][1] * 16.5f - sz * 0.5f;
        ovl_rect(nx, ny, sz, sz, r, g, b, a);
    }
    ovl_diamond(sx, sy, 4.5f, 4.5f, 70, 195, 255, 225);

    // Center: Status text + animated 10-segment cyan scanner bar
    float cx_left = px + 76.0f;
    float cw = pw - 152.0f;

    const char *dots = (anim_step % 4u == 0u) ? "" :
                       (anim_step % 4u == 1u) ? "." :
                       (anim_step % 4u == 2u) ? ".." : "...";
    char line1[96];
    if (tex_cnt > 0 || obb_mb > 0) {
        snprintf(line1, sizeof(line1), "LOADING%-3s  ASSETS:%uMB  TEX:%u",
                 dots, (unsigned)obb_mb, (unsigned)tex_cnt);
    } else {
        snprintf(line1, sizeof(line1), "LOADING%-3s", dots);
    }
    float w1 = ovl_text_width(line1, 1.75f);
    ovl_text(cx_left + (cw - w1) * 0.5f, py + 14.0f, 1.75f, line1, 228, 244, 255, 255);

    const int segs = 10;
    float bx = cx_left + 8.0f, by = py + 43.0f, bw = cw - 16.0f, bh = 13.0f;
    float gap = 5.0f;
    float sw = (bw - gap * (segs - 1)) / (float)segs;
    int head = (int)(anim_step % (uint32_t)segs);
    for (int i = 0; i < segs; i++) {
        int dist = (head - i + segs) % segs;
        uint8_t r = 20, g = 42, b = 70, a = 225;
        if (dist == 0)      { r = 150; g = 242; b = 255; a = 255; }
        else if (dist == 1) { r = 74;  g = 196; b = 252; a = 248; }
        else if (dist == 2) { r = 38;  g = 128; b = 200; a = 235; }
        ovl_rect(bx + (float)i * (sw + gap), by, sw, bh, r, g, b, a);
    }

    ovl_flush(saved, 0);
    if (do_swap) {
        vglSwapBuffers(GL_FALSE);
    }
}

void vita_overlay_draw_perf_hud(float fps, float avg_ms, float max_ms,
                                uint32_t draws_per_frame, uint32_t free_lpddr_mb,
                                uint32_t free_cdram_mb, uint32_t heap_used_mb,
                                const VitaOverlaySavedState *saved) {
    if (!g_ovl_ready) return;
    g_nverts = 0;

    char l1[96], l2[96];
    snprintf(l1, sizeof(l1), "FPS:%4.1f  MS:%4.1f (MAX:%4.1f)  DRW:%u",
             fps, avg_ms, max_ms, (unsigned)draws_per_frame);
    snprintf(l2, sizeof(l2), "RAM:%uMB  VRAM:%uMB  HEAP:%uMB",
             (unsigned)free_lpddr_mb, (unsigned)free_cdram_mb, (unsigned)heap_used_mb);

    float sc = 1.6f;
    float w1 = ovl_text_width(l1, sc);
    float w2 = ovl_text_width(l2, sc);
    float bw = (w1 > w2 ? w1 : w2) + 16.0f;
    float bh = 38.0f;

    ovl_rect(10, 8, bw, bh, 6, 12, 22, 185);
    ovl_rect(10, 8, bw, 2, 56, 192, 255, 210);
    uint8_t fr = (fps >= 28.0f) ? 90 : 255;
    uint8_t fg = (fps >= 28.0f) ? 255 : 160;
    uint8_t fb = (fps >= 28.0f) ? 140 : 80;
    ovl_text(18, 14, sc, l1, fr, fg, fb, 255);
    ovl_text(18, 29, sc, l2, 180, 220, 255, 245);

    ovl_flush(saved, 0);
}

void vita_overlay_draw_obb_error_banner(const char *asset_name, const VitaOverlaySavedState *saved) {
    if (!g_ovl_ready || !asset_name || !asset_name[0]) return;
    g_nverts = 0;

    float px = 140.0f, py = 370.0f, pw = 680.0f, ph = 58.0f;
    ovl_rect(px - 2.0f, py - 2.0f, pw + 4.0f, ph + 4.0f, 255, 160, 40, 235);
    ovl_rect(px, py, pw, ph, 38, 10, 12, 238);

    char l1[96];
    snprintf(l1, sizeof(l1), "OBB ASSET INCOMPLETE: %.48s", asset_name);
    const char *l2 = "MISSING SHARD IN MIRROR OBB - CLEAN OBB REQUIRED";

    float w1 = ovl_text_width(l1, 1.8f);
    float w2 = ovl_text_width(l2, 1.4f);
    ovl_text(px + (pw - w1) * 0.5f, py + 11.0f, 1.8f, l1, 255, 215, 110, 255);
    ovl_text(px + (pw - w2) * 0.5f, py + 34.0f, 1.4f, l2, 225, 225, 230, 245);

    ovl_flush(saved, 0);
}

void vita_overlay_draw_config_menu(const VitaConfigMenuState *m, const VitaOverlaySavedState *saved) {
    if (!g_ovl_ready || !m) return;
    g_nverts = 0;

    // Dimmed full-screen backdrop
    ovl_rect(0.0f, 0.0f, 960.0f, 544.0f, 4, 8, 16, 175);

    // Centered sci-fi modal frame (VITA_MENU_ROWS options)
    float px = 120.0f, py = 26.0f, pw = 720.0f, ph = 492.0f;
    ovl_rect(px - 2.0f, py - 2.0f, pw + 4.0f, ph + 4.0f, 56, 188, 255, 235);
    ovl_rect_grad_v(px, py, pw, ph, 10, 20, 38, 246, 6, 12, 24, 248);

    // Header bar
    ovl_rect_grad_v(px, py, pw, 44.0f, 18, 42, 74, 255, 12, 26, 48, 255);
    ovl_rect(px, py + 44.0f, pw, 2.0f, 64, 196, 255, 220);

    const char *title = "IMPLOSION: NEVER LOSE HOPE";
    float tw = ovl_text_width(title, 2.15f);
    ovl_text(px + (pw - tw) * 0.5f, py + 13.5f, 2.15f, title, 232, 246, 255, 255);

    static const char *k_labels[VITA_MENU_ROWS] = {
        "UNLOCK FULL VERSION (NO TRIAL)",
        "UNLOCK ALL STAGES & WARMECHS",
        "UNLOCK ALL SKILLS & MAX STATS",
        "NO SKILL COOLDOWN",
        "NO SKILL ENERGY COST",
        "ONE HIT KILL",
        "SHOW FPS / RAM HUD",
        "FPS CAP",
        "PORT LOADING BANNER",
        "PORT BOOT SCREEN (NEXT LAUNCH)"
    };
    const char *vals[VITA_MENU_ROWS] = {
        m->unlock_full_version     ? "ON"     : "OFF",
        m->unlock_all_progress     ? "ON"     : "OFF",
        m->unlock_all_skills_stats ? "ON"     : "OFF",
        m->no_skill_cooldown       ? "ON"     : "OFF",
        m->no_skill_energy_cost    ? "ON"     : "OFF",
        m->one_hit_kill            ? "ON"     : "OFF",
        m->show_fps                ? "ON"     : "OFF",
        (m->fps_cap == 30)         ? "30 FPS" : "60 FPS",
        m->loading_overlay         ? "ON"     : "OFF",
        m->boot_screen             ? "ON"     : "OFF"
    };
    int active[VITA_MENU_ROWS] = {
        m->unlock_full_version != 0,
        m->unlock_all_progress != 0,
        m->unlock_all_skills_stats != 0,
        m->no_skill_cooldown != 0,
        m->no_skill_energy_cost != 0,
        m->one_hit_kill != 0,
        m->show_fps != 0,
        m->fps_cap == 30,
        m->loading_overlay != 0,
        m->boot_screen != 0
    };

    float row_y0 = py + 56.0f;
    float row_h  = 32.0f;
    float row_gap = 4.0f;
    for (int i = 0; i < VITA_MENU_ROWS; i++) {
        float ry = row_y0 + (float)i * (row_h + row_gap);
        int sel = (m->selected == i);
        if (sel) {
            ovl_rect(px + 20.0f, ry, pw - 40.0f, row_h, 24, 72, 118, 235);
            ovl_rect(px + 20.0f, ry, 5.0f, row_h, 96, 232, 255, 255);
            ovl_rect(px + 20.0f, ry, pw - 40.0f, 1.5f, 80, 210, 255, 200);
            ovl_rect(px + 20.0f, ry + row_h - 1.5f, pw - 40.0f, 1.5f, 80, 210, 255, 200);
        } else {
            ovl_rect(px + 20.0f, ry, pw - 40.0f, row_h, 12, 24, 42, 195);
        }

        uint8_t lr = sel ? 245 : 195;
        uint8_t lg = sel ? 252 : 215;
        uint8_t lb = sel ? 255 : 235;
        ovl_text(px + 38.0f, ry + 9.5f, 1.8f, k_labels[i], lr, lg, lb, 255);

        // Right-aligned status pill
        float pill_w = 112.0f, pill_h = 26.0f;
        float pill_x = px + pw - 20.0f - pill_w - 14.0f;
        float pill_y = ry + (row_h - pill_h) * 0.5f;
        if (active[i]) {
            ovl_rect(pill_x, pill_y, pill_w, pill_h, 24, 126, 86, 245);
            ovl_rect(pill_x, pill_y, pill_w, 2.0f, 110, 255, 185, 235);
        } else {
            ovl_rect(pill_x, pill_y, pill_w, pill_h, 38, 48, 66, 230);
            ovl_rect(pill_x, pill_y, pill_w, 2.0f, 95, 115, 145, 200);
        }
        float vw = ovl_text_width(vals[i], 1.75f);
        ovl_text(pill_x + (pill_w - vw) * 0.5f, pill_y + 7.0f, 1.75f, vals[i],
                 active[i] ? 235 : 185, active[i] ? 255 : 200, active[i] ? 242 : 215, 255);
    }

    // Footer bar + saved indicator
    ovl_rect(px + 20.0f, py + ph - 58.0f, pw - 40.0f, 1.5f, 48, 140, 200, 150);
    if (m->saved_flash) {
        const char *sv = "SAVED TO CONFIG.INI  (APPLIED LIVE)";
        float sw = ovl_text_width(sv, 1.55f);
        ovl_text(px + (pw - sw) * 0.5f, py + ph - 48.0f, 1.55f, sv, 110, 255, 175, 255);
    } else {
        const char *note = "CHANGES SAVE AUTOMATICALLY TO CONFIG.INI";
        float nw = ovl_text_width(note, 1.45f);
        ovl_text(px + (pw - nw) * 0.5f, py + ph - 48.0f, 1.45f, note, 130, 185, 220, 225);
    }

    const char *ctrl = "DPAD: MOVE    X / L-R: TOGGLE    O / L+R+START: CLOSE";
    float cw = ovl_text_width(ctrl, 1.5f);
    ovl_text(px + (pw - cw) * 0.5f, py + ph - 24.0f, 1.5f, ctrl, 200, 232, 255, 245);

    ovl_flush(saved, 0);
}

#ifdef IMPL_TEST_HARNESS

#include "reimpl/test_harness.h"
#include "reimpl/egl_shim.h"
#include "reimpl/logger.h"
#include "loader/so_util.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <psp2/io/fcntl.h>
#include <psp2/io/stat.h>
#include <psp2/kernel/processmgr.h>
#include <vitaGL.h>

#define REPLAY_PATH    "ux0:data/implosion/replay.txt"
#define HEARTBEAT_PATH "ux0:data/implosion/heartbeat.txt"
#define CAP_DIR        "ux0:data/implosion/cap"
#define MAX_EVENTS     512

typedef enum {
    EV_TOUCH = 1,
    EV_BTN,
    EV_STICK,
    EV_CAP,
    EV_QUIT,
    EV_LOADSCENE,
    EV_UNLOAD,
} EventKind;

typedef enum {
    ANCHOR_ABS = 0,
    ANCHOR_MENU = 1,    // M+<delta> after "Start Menu: Presenter On"
    ANCHOR_TIMEOUT = 2, // T+<delta> after "Show timeout confirm flyout"
} FrameAnchor;

typedef struct {
    FrameAnchor anchor;
    int32_t offset;
} FrameSpec;

typedef struct {
    EventKind kind;
    FrameSpec f0;
    FrameSpec f1;
    float x, y;
    uint32_t buttons;
    uint8_t lx, ly, rx, ry;
    int32_t scene_idx;
    char name[64];
    int done;
} ReplayEvent;

static ReplayEvent g_events[MAX_EVENTS];
static int g_event_cnt = 0;
static int g_inited = 0;
static volatile uint32_t g_cur_swap = 0;
static volatile int32_t g_menu_frame = -1;
static volatile int32_t g_timeout_frame = -1;
static volatile int32_t g_pending_scene_idx = -1;
static volatile int32_t g_pending_unload = 0;
static char g_pending_scene_name[64];
static char g_cur_stage[64] = "boot";

static void write_heartbeat(const char *phase, const char *stage, uint32_t swap_idx, int done) {
    SceUID fd = sceIoOpen(HEARTBEAT_PATH, SCE_O_WRONLY | SCE_O_CREAT | SCE_O_TRUNC, 0777);
    if (fd < 0) return;
    char buf[192];
    int n = snprintf(buf, sizeof(buf), "swap=%u menu=%d phase=%s stage=%s done=%d\n",
                     (unsigned)swap_idx, (int)g_menu_frame,
                     phase ? phase : "run",
                     (stage && stage[0]) ? stage : "boot",
                     done ? 1 : 0);
    if (n > 0) {
        if (n >= (int)sizeof(buf)) n = (int)sizeof(buf) - 1;
        sceIoWrite(fd, buf, (SceSize)n);
    }
    sceIoClose(fd);
}

static FrameSpec parse_frame_spec(const char *tok) {
    FrameSpec fs;
    fs.anchor = ANCHOR_ABS;
    fs.offset = 0;
    if (!tok || !tok[0]) return fs;
    if ((tok[0] == 'M' || tok[0] == 'm') && tok[1] == '+') {
        fs.anchor = ANCHOR_MENU;
        fs.offset = atoi(tok + 2);
    } else if ((tok[0] == 'T' || tok[0] == 't') && tok[1] == '+') {
        fs.anchor = ANCHOR_TIMEOUT;
        fs.offset = atoi(tok + 2);
    } else {
        fs.anchor = ANCHOR_ABS;
        fs.offset = atoi(tok);
    }
    return fs;
}

static int resolve_frame(const FrameSpec *fs, uint32_t *out_frame) {
    if (fs->anchor == ANCHOR_ABS) {
        *out_frame = (fs->offset > 0) ? (uint32_t)fs->offset : 0;
        return 1;
    }
    if (fs->anchor == ANCHOR_MENU) {
        int32_t base = g_menu_frame;
        if (base < 0) return 0;
        int32_t v = base + fs->offset;
        *out_frame = (v > 0) ? (uint32_t)v : 0;
        return 1;
    }
    if (fs->anchor == ANCHOR_TIMEOUT) {
        int32_t base = g_timeout_frame;
        if (base < 0) return 0;
        int32_t v = base + fs->offset;
        *out_frame = (v > 0) ? (uint32_t)v : 0;
        return 1;
    }
    return 0;
}

static uint32_t parse_buttons(const char *s) {
    uint32_t mask = 0;
    char buf[128];
    strncpy(buf, s, sizeof(buf) - 1);
    buf[sizeof(buf) - 1] = '\0';
    char *p = buf;
    while (*p) {
        char *sep = strchr(p, '+');
        if (sep) *sep = '\0';
        if (strcasecmp(p, "CROSS") == 0)         mask |= SCE_CTRL_CROSS;
        else if (strcasecmp(p, "CIRCLE") == 0)   mask |= SCE_CTRL_CIRCLE;
        else if (strcasecmp(p, "SQUARE") == 0)   mask |= SCE_CTRL_SQUARE;
        else if (strcasecmp(p, "TRIANGLE") == 0) mask |= SCE_CTRL_TRIANGLE;
        else if (strcasecmp(p, "UP") == 0)       mask |= SCE_CTRL_UP;
        else if (strcasecmp(p, "DOWN") == 0)     mask |= SCE_CTRL_DOWN;
        else if (strcasecmp(p, "LEFT") == 0)     mask |= SCE_CTRL_LEFT;
        else if (strcasecmp(p, "RIGHT") == 0)    mask |= SCE_CTRL_RIGHT;
        else if (strcasecmp(p, "L") == 0)        mask |= SCE_CTRL_LTRIGGER;
        else if (strcasecmp(p, "R") == 0)        mask |= SCE_CTRL_RTRIGGER;
        else if (strcasecmp(p, "START") == 0)    mask |= SCE_CTRL_START;
        else if (strcasecmp(p, "SELECT") == 0)   mask |= SCE_CTRL_SELECT;
        if (!sep) break;
        p = sep + 1;
    }
    return mask;
}

void test_harness_init(void) {
    if (g_inited) return;
    g_inited = 1;

    FILE *f = fopen(REPLAY_PATH, "r");
    if (!f) {
        LOGI("[REPLAY] No %s found; test harness idle", REPLAY_PATH);
        return;
    }

    char line[256];
    while (fgets(line, sizeof(line), f) && g_event_cnt < MAX_EVENTS) {
        char *p = line;
        while (*p && isspace((unsigned char)*p)) p++;
        if (*p == '\0' || *p == '#') continue;

        char cmd[32], t1[32], t2[32], t3[64], t4[32], t5[32], t6[32];
        ReplayEvent ev;
        memset(&ev, 0, sizeof(ev));

        if (sscanf(p, "%31s", cmd) != 1) continue;
        if (strcasecmp(cmd, "touch") == 0) {
            float x = 0, y = 0;
            if (sscanf(p, "%*s %31s %31s %f %f", t1, t2, &x, &y) == 4) {
                ev.kind = EV_TOUCH;
                ev.f0 = parse_frame_spec(t1);
                ev.f1 = parse_frame_spec(t2);
                ev.x = x;
                ev.y = y;
                g_events[g_event_cnt++] = ev;
            }
        } else if (strcasecmp(cmd, "btn") == 0) {
            if (sscanf(p, "%*s %31s %31s %63s", t1, t2, t3) == 3) {
                ev.kind = EV_BTN;
                ev.f0 = parse_frame_spec(t1);
                ev.f1 = parse_frame_spec(t2);
                ev.buttons = parse_buttons(t3);
                g_events[g_event_cnt++] = ev;
            }
        } else if (strcasecmp(cmd, "stick") == 0) {
            int lx = 128, ly = 128, rx = 128, ry = 128;
            if (sscanf(p, "%*s %31s %31s %d %d %d %d", t1, t2, &lx, &ly, &rx, &ry) == 6) {
                ev.kind = EV_STICK;
                ev.f0 = parse_frame_spec(t1);
                ev.f1 = parse_frame_spec(t2);
                ev.lx = (uint8_t)lx; ev.ly = (uint8_t)ly;
                ev.rx = (uint8_t)rx; ev.ry = (uint8_t)ry;
                g_events[g_event_cnt++] = ev;
            }
        } else if (strcasecmp(cmd, "cap") == 0) {
            if (sscanf(p, "%*s %31s %63s", t1, t3) == 2) {
                ev.kind = EV_CAP;
                ev.f0 = parse_frame_spec(t1);
                ev.f1 = ev.f0;
                snprintf(ev.name, sizeof(ev.name), "%s", t3);
                g_events[g_event_cnt++] = ev;
            }
        } else if (strcasecmp(cmd, "loadscene") == 0) {
            int sidx = -1;
            t3[0] = '\0';
            if (sscanf(p, "%*s %31s %d %63s", t1, &sidx, t3) >= 2 && sidx >= 0) {
                ev.kind = EV_LOADSCENE;
                ev.f0 = parse_frame_spec(t1);
                ev.f1 = ev.f0;
                ev.scene_idx = sidx;
                snprintf(ev.name, sizeof(ev.name), "%s", t3[0] ? t3 : "scene");
                g_events[g_event_cnt++] = ev;
            }
        } else if (strcasecmp(cmd, "unload") == 0) {
            if (sscanf(p, "%*s %31s", t1) == 1) {
                ev.kind = EV_UNLOAD;
                ev.f0 = parse_frame_spec(t1);
                ev.f1 = ev.f0;
                g_events[g_event_cnt++] = ev;
            }
        } else if (strcasecmp(cmd, "quit") == 0) {
            if (sscanf(p, "%*s %31s", t1) == 1) {
                ev.kind = EV_QUIT;
                ev.f0 = parse_frame_spec(t1);
                ev.f1 = ev.f0;
                g_events[g_event_cnt++] = ev;
            }
        }
        (void)t4; (void)t5; (void)t6;
    }
    fclose(f);
    sceIoRemove(REPLAY_PATH);
    LOGI("[REPLAY] Loaded %d script events from %s (auto-deleted replay.txt)", g_event_cnt, REPLAY_PATH);
    write_heartbeat("init", "boot", 0, 0);
}

void test_harness_on_log(const char *msg) {
    if (!msg) return;
    if (g_menu_frame < 0 && strstr(msg, "Start Menu: Presenter On") != NULL) {
        g_menu_frame = (int32_t)g_cur_swap;
        LOGI("[REPLAY] Anchor M set at swap=%d", (int)g_menu_frame);
        if (g_event_cnt > 0) write_heartbeat("menu", "menu", g_cur_swap, 0);
    }
    if (g_timeout_frame < 0 && strstr(msg, "Show timeout confirm flyout") != NULL) {
        g_timeout_frame = (int32_t)g_cur_swap;
        LOGI("[REPLAY] Anchor T set at swap=%d", (int)g_timeout_frame);
    }
}

void test_harness_apply_ctrl(SceCtrlData *pad) {
    if (!g_inited) test_harness_init();
    if (!pad || g_event_cnt == 0) return;

    uint32_t frame = g_cur_swap;
    for (int i = 0; i < g_event_cnt; i++) {
        ReplayEvent *ev = &g_events[i];
        if (ev->kind != EV_BTN && ev->kind != EV_STICK) continue;
        uint32_t f0 = 0, f1 = 0;
        if (!resolve_frame(&ev->f0, &f0) || !resolve_frame(&ev->f1, &f1)) continue;
        if (frame >= f0 && frame <= f1) {
            if (ev->kind == EV_BTN) {
                pad->buttons |= ev->buttons;
            } else if (ev->kind == EV_STICK) {
                pad->lx = ev->lx;
                pad->ly = ev->ly;
                pad->rx = ev->rx;
                pad->ry = ev->ry;
            }
        }
    }
}

void test_harness_apply_touch(SceTouchData *td, float max_x, float max_y) {
    if (!g_inited) test_harness_init();
    if (!td || g_event_cnt == 0) return;

    uint32_t frame = g_cur_swap;
    for (int i = 0; i < g_event_cnt; i++) {
        ReplayEvent *ev = &g_events[i];
        if (ev->kind != EV_TOUCH) continue;
        uint32_t f0 = 0, f1 = 0;
        if (!resolve_frame(&ev->f0, &f0) || !resolve_frame(&ev->f1, &f1)) continue;
        if (frame >= f0 && frame <= f1) {
            td->reportNum = 1;
            td->report[0].id = 0;
            float rx = (ev->x / 960.0f) * max_x;
            float ry = (ev->y / 544.0f) * max_y;
            if (rx < 0.0f) rx = 0.0f;
            if (ry < 0.0f) ry = 0.0f;
            if (rx > max_x) rx = max_x;
            if (ry > max_y) ry = max_y;
            td->report[0].x = (uint16_t)(rx + 0.5f);
            td->report[0].y = (uint16_t)(ry + 0.5f);
            break;
        }
    }
}

static void dump_framebuffer_ppm(const char *name, uint32_t swap_idx) {
    const int W = egl_shim_get_display_width();
    const int H = egl_shim_get_display_height();
    size_t rgba_sz = (size_t)W * (size_t)H * 4;
    uint8_t *rgba = (uint8_t *)malloc(rgba_sz);
    if (!rgba) {
        LOGE("[CAP] Failed to allocate %u B for %s", (unsigned)rgba_sz, name);
        return;
    }
    memset(rgba, 0, rgba_sz);

    GLint prev_fbo = 0;
    glGetIntegerv(GL_FRAMEBUFFER_BINDING, &prev_fbo);
    if (prev_fbo != 0) glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glFinish();
    glReadPixels(0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
    if (prev_fbo != 0) glBindFramebuffer(GL_FRAMEBUFFER, (GLuint)prev_fbo);

    sceIoMkdir("ux0:data", 0777);
    sceIoMkdir("ux0:data/implosion", 0777);
    sceIoMkdir(CAP_DIR, 0777);

    char path[160];
    snprintf(path, sizeof(path), "%s/%s.ppm", CAP_DIR, name);
    SceUID fd = sceIoOpen(path, SCE_O_WRONLY | SCE_O_CREAT | SCE_O_TRUNC, 0777);
    if (fd < 0) {
        LOGE("[CAP] Failed to open %s (rc=0x%08x)", path, (unsigned)fd);
        free(rgba);
        return;
    }

    int ds = (W >= 640 && H >= 360) ? 2 : 1;
    int out_w = W / ds;
    int out_h = H / ds;
    size_t rgb_sz = (size_t)out_w * (size_t)out_h * 3;
    uint8_t *out_rgb = (uint8_t *)malloc(rgb_sz);
    if (!out_rgb) {
        LOGE("[CAP] Failed to allocate %u B RGB for %s", (unsigned)rgb_sz, name);
        sceIoClose(fd);
        free(rgba);
        return;
    }

    uint32_t nonblack = 0;
    uint64_t luma_sum = 0;
    // OpenGL glReadPixels returns bottom-to-top rows; flip to top-to-bottom for P6 PPM
    uint8_t *dst = out_rgb;
    for (int oy = 0; oy < out_h; oy++) {
        int sy0 = H - 1 - oy * ds;
        int sy1 = (ds == 2 && sy0 > 0) ? (sy0 - 1) : sy0;
        const uint8_t *row0 = rgba + (size_t)sy0 * (size_t)W * 4;
        const uint8_t *row1 = rgba + (size_t)sy1 * (size_t)W * 4;
        for (int ox = 0; ox < out_w; ox++) {
            uint8_t r, g, b;
            if (ds == 2) {
                int sx = ox * 2;
                const uint8_t *p00 = row0 + (size_t)sx * 4;
                const uint8_t *p01 = p00 + 4;
                const uint8_t *p10 = row1 + (size_t)sx * 4;
                const uint8_t *p11 = p10 + 4;
                r = (uint8_t)(((unsigned)p00[0] + p01[0] + p10[0] + p11[0] + 2u) >> 2);
                g = (uint8_t)(((unsigned)p00[1] + p01[1] + p10[1] + p11[1] + 2u) >> 2);
                b = (uint8_t)(((unsigned)p00[2] + p01[2] + p10[2] + p11[2] + 2u) >> 2);
            } else {
                const uint8_t *p00 = row0 + (size_t)ox * 4;
                r = p00[0]; g = p00[1]; b = p00[2];
            }
            dst[0] = r; dst[1] = g; dst[2] = b;
            if ((r | g | b) != 0) nonblack++;
            luma_sum += (uint64_t)r + (uint64_t)g + (uint64_t)b;
            dst += 3;
        }
    }

    char hdr[64];
    int hlen = snprintf(hdr, sizeof(hdr), "P6\n%d %d\n255\n", out_w, out_h);
    sceIoWrite(fd, hdr, (SceSize)hlen);
    sceIoWrite(fd, out_rgb, (SceSize)rgb_sz);
    sceIoClose(fd);
    free(out_rgb);
    free(rgba);

    double avg = (double)luma_sum / (double)((uint64_t)out_w * (uint64_t)out_h * 3ULL);
    LOGI("[CAP] Saved %s (%dx%d, frame=%u, nonblack=%u/%u, avg_luma=%.1f)",
         path, out_w, out_h, swap_idx, nonblack, (unsigned)(out_w * out_h), avg);
}

void test_harness_before_swap(uint32_t swap_idx) {
    g_cur_swap = swap_idx;
    if (!g_inited) test_harness_init();
    if (g_event_cnt == 0) return;

    if ((swap_idx % 60u) == 0u) {
        write_heartbeat("run", g_cur_stage, swap_idx, 0);
    }

    int should_quit = 0;
    for (int i = 0; i < g_event_cnt; i++) {
        ReplayEvent *ev = &g_events[i];
        if (ev->done) continue;
        uint32_t f0 = 0;
        if (!resolve_frame(&ev->f0, &f0)) continue;
        if (ev->kind == EV_CAP && swap_idx >= f0) {
            ev->done = 1;
            snprintf(g_cur_stage, sizeof(g_cur_stage), "%s", ev->name);
            egl_shim_log_vram_snap(ev->name);
            dump_framebuffer_ppm(ev->name, swap_idx);
            write_heartbeat("cap", ev->name, swap_idx, 0);
        } else if (ev->kind == EV_LOADSCENE && swap_idx >= f0) {
            ev->done = 1;
            snprintf(g_pending_scene_name, sizeof(g_pending_scene_name), "%s", ev->name);
            if (strcmp(ev->name, "blank") != 0) {
                snprintf(g_cur_stage, sizeof(g_cur_stage), "%s", ev->name);
            }
            write_heartbeat("loadscene", ev->name, swap_idx, 0);
            __atomic_store_n(&g_pending_scene_idx, ev->scene_idx, __ATOMIC_RELEASE);
        } else if (ev->kind == EV_UNLOAD && swap_idx >= f0) {
            ev->done = 1;
            __atomic_store_n(&g_pending_unload, 1, __ATOMIC_RELEASE);
        } else if (ev->kind == EV_QUIT && swap_idx >= f0) {
            ev->done = 1;
            should_quit = 1;
        }
    }

    if (should_quit) {
        LOGI("[REPLAY] Reached quit frame=%u, exiting cleanly", swap_idx);
        write_heartbeat("quit", g_cur_stage, swap_idx, 1);
        impl_log_close();
        sceKernelExitProcess(0);
    }
}

void test_harness_tick_main_thread(const void *il2cpp_mod_ptr) {
    int32_t do_unload = __atomic_exchange_n(&g_pending_unload, 0, __ATOMIC_ACQ_REL);
    int32_t sidx = __atomic_exchange_n(&g_pending_scene_idx, -1, __ATOMIC_ACQ_REL);
    if ((sidx < 0 && !do_unload) || !il2cpp_mod_ptr) return;

    const so_module *il2cpp = (const so_module *)il2cpp_mod_ptr;
    typedef void *(*fn_domain_get_t)(void);
    typedef void *(*fn_thread_attach_t)(void *);
    typedef void **(*fn_get_asms_t)(void *, size_t *);
    typedef void *(*fn_asm_img_t)(void *);
    typedef void *(*fn_cls_from_name_t)(void *, const char *, const char *);
    typedef void *(*fn_cls_methods_t)(void *, void **);
    typedef const char *(*fn_meth_name_t)(void *);
    typedef uint32_t (*fn_meth_pcnt_t)(void *);
    typedef void *(*fn_meth_param_t)(void *, uint32_t);
    typedef int (*fn_type_type_t)(void *);
    typedef void *(*fn_cls_get_type_t)(void *);
    typedef void *(*fn_type_get_obj_t)(void *);
    typedef void *(*fn_string_new_t)(const char *);
    typedef void *(*fn_invoke_t)(void *, void *, void **, void **);

    static int s_resolved = 0;
    static void *s_load_scene_method = NULL;
    static void *s_unload_unused_method = NULL;
    static void *s_gc_collect_method = NULL;
    static void *s_find_obj_method = NULL;
    static void *s_cls_gdm = NULL;
    static void *s_cls_gcfg = NULL;
    static void *s_gdm_get_mission_lvl = NULL;
    static void *s_gdm_get_mission = NULL;
    static void *s_gcfg_set_mission = NULL;
    static void *s_gcfg_set_startpt = NULL;
    static void *s_gcfg_set_warmech = NULL;
    static void *s_gcfg_prep_manip = NULL;
    static fn_invoke_t s_invoke = NULL;
    static fn_domain_get_t s_domain_get = NULL;
    static fn_thread_attach_t s_thread_attach = NULL;
    static fn_cls_get_type_t s_cls_get_type = NULL;
    static fn_type_get_obj_t s_type_get_obj = NULL;
    static fn_string_new_t s_string_new = NULL;

    if (!s_resolved) {
        s_resolved = 1;
        s_domain_get    = (fn_domain_get_t)so_symbol((so_module *)il2cpp, "il2cpp_domain_get");
        s_thread_attach = (fn_thread_attach_t)so_symbol((so_module *)il2cpp, "il2cpp_thread_attach");
        s_cls_get_type  = (fn_cls_get_type_t)so_symbol((so_module *)il2cpp, "il2cpp_class_get_type");
        s_type_get_obj  = (fn_type_get_obj_t)so_symbol((so_module *)il2cpp, "il2cpp_type_get_object");
        s_string_new    = (fn_string_new_t)so_symbol((so_module *)il2cpp, "il2cpp_string_new");
        fn_get_asms_t      fn_asms  = (fn_get_asms_t)so_symbol((so_module *)il2cpp, "il2cpp_domain_get_assemblies");
        fn_asm_img_t       fn_img   = (fn_asm_img_t)so_symbol((so_module *)il2cpp, "il2cpp_assembly_get_image");
        fn_cls_from_name_t fn_cls   = (fn_cls_from_name_t)so_symbol((so_module *)il2cpp, "il2cpp_class_from_name");
        fn_cls_methods_t   fn_meths = (fn_cls_methods_t)so_symbol((so_module *)il2cpp, "il2cpp_class_get_methods");
        fn_meth_name_t     fn_mname = (fn_meth_name_t)so_symbol((so_module *)il2cpp, "il2cpp_method_get_name");
        fn_meth_pcnt_t     fn_pcnt  = (fn_meth_pcnt_t)so_symbol((so_module *)il2cpp, "il2cpp_method_get_param_count");
        fn_meth_param_t    fn_param = (fn_meth_param_t)so_symbol((so_module *)il2cpp, "il2cpp_method_get_param");
        fn_type_type_t     fn_ttype = (fn_type_type_t)so_symbol((so_module *)il2cpp, "il2cpp_type_get_type");
        s_invoke = (fn_invoke_t)so_symbol((so_module *)il2cpp, "il2cpp_runtime_invoke");

        if (!s_domain_get || !fn_asms || !fn_img || !fn_cls || !fn_meths || !fn_mname || !fn_pcnt || !fn_param || !fn_ttype || !s_invoke) {
            LOGE("[TOUR] Missing IL2CPP reflection exports!");
            return;
        }
        void *dom = s_domain_get();
        if (s_thread_attach && dom) s_thread_attach(dom);
        size_t nasm = 0;
        void **asms = fn_asms(dom, &nasm);
        for (size_t i = 0; i < nasm; i++) {
            void *img = fn_img(asms[i]);
            if (!img) continue;
            if (!s_load_scene_method) {
                void *cls = fn_cls(img, "UnityEngine.SceneManagement", "SceneManager");
                if (cls) {
                    void *iter = NULL, *m = NULL;
                    while ((m = fn_meths(cls, &iter)) != NULL) {
                        const char *mn = fn_mname(m);
                        if (mn && strcmp(mn, "LoadScene") == 0 && fn_pcnt(m) == 1u) {
                            void *pt = fn_param(m, 0);
                            if (pt && fn_ttype(pt) == 0x08) {
                                s_load_scene_method = m;
                                break;
                            }
                        }
                    }
                }
            }
            if (!s_unload_unused_method) {
                void *cls = fn_cls(img, "UnityEngine", "Resources");
                if (cls) {
                    void *iter = NULL, *m = NULL;
                    while ((m = fn_meths(cls, &iter)) != NULL) {
                        const char *mn = fn_mname(m);
                        if (mn && strcmp(mn, "UnloadUnusedAssets") == 0 && fn_pcnt(m) == 0u) {
                            s_unload_unused_method = m;
                            break;
                        }
                    }
                }
            }
            if (!s_find_obj_method) {
                void *cls = fn_cls(img, "UnityEngine", "Object");
                if (cls) {
                    void *iter = NULL, *m = NULL;
                    while ((m = fn_meths(cls, &iter)) != NULL) {
                        const char *mn = fn_mname(m);
                        if (mn && strcmp(mn, "FindObjectOfType") == 0 && fn_pcnt(m) == 1u) {
                            s_find_obj_method = m;
                            break;
                        }
                    }
                }
            }
            if (!s_gc_collect_method) {
                void *cls = fn_cls(img, "System", "GC");
                if (cls) {
                    void *iter = NULL, *m = NULL;
                    while ((m = fn_meths(cls, &iter)) != NULL) {
                        const char *mn = fn_mname(m);
                        if (mn && strcmp(mn, "Collect") == 0 && fn_pcnt(m) == 0u) {
                            s_gc_collect_method = m;
                            break;
                        }
                    }
                }
            }
            if (!s_cls_gdm) {
                void *cls = fn_cls(img, "Rayark.Implosion", "GameDataManager");
                if (cls) {
                    s_cls_gdm = cls;
                    void *iter = NULL, *m = NULL;
                    while ((m = fn_meths(cls, &iter)) != NULL) {
                        const char *mn = fn_mname(m);
                        if (!mn || fn_pcnt(m) != 1u) continue;
                        if (strcmp(mn, "GetMissionFromLevel") == 0) s_gdm_get_mission_lvl = m;
                        else if (strcmp(mn, "GetMission") == 0) s_gdm_get_mission = m;
                    }
                }
            }
            if (!s_cls_gcfg) {
                void *cls = fn_cls(img, "Rayark.Implosion", "GameConfig");
                if (cls) {
                    s_cls_gcfg = cls;
                    void *iter = NULL, *m = NULL;
                    while ((m = fn_meths(cls, &iter)) != NULL) {
                        const char *mn = fn_mname(m);
                        if (!mn || fn_pcnt(m) != 1u) continue;
                        if (strcmp(mn, "set_Mission") == 0) s_gcfg_set_mission = m;
                        else if (strcmp(mn, "set_MissionStartingPoint") == 0) s_gcfg_set_startpt = m;
                        else if (strcmp(mn, "set_SelectedWarmech") == 0) s_gcfg_set_warmech = m;
                    }
                }
            }
            if (!s_gcfg_prep_manip) {
                void *cls = fn_cls(img, "Rayark.Implosion.MissionSetup", "GameConfigSetter");
                if (cls) {
                    void *iter = NULL, *m = NULL;
                    while ((m = fn_meths(cls, &iter)) != NULL) {
                        const char *mn = fn_mname(m);
                        if (mn && strcmp(mn, "PreparePlayerLoadContextManipulators") == 0 && fn_pcnt(m) == 1u) {
                            s_gcfg_prep_manip = m;
                            break;
                        }
                    }
                }
            }
        }
        LOGI("[TOUR] Resolved LoadScene=%p Unload=%p FindObj=%p GDM=%p(getLvl=%p) GCfg=%p(setM=%p,setWM=%p,prep=%p)",
             s_load_scene_method, s_unload_unused_method, s_find_obj_method,
             s_cls_gdm, s_gdm_get_mission_lvl, s_cls_gcfg, s_gcfg_set_mission, s_gcfg_set_warmech, s_gcfg_prep_manip);
    }

    if (!s_invoke) return;
    if (s_thread_attach && s_domain_get) s_thread_attach(s_domain_get());

    if (do_unload) {
        void *exc = NULL;
        if (s_unload_unused_method) {
            s_invoke(s_unload_unused_method, NULL, NULL, &exc);
            LOGI("[TOUR] Resources.UnloadUnusedAssets() exc=%p at swap=%u", exc, (unsigned)g_cur_swap);
        }
        if (s_gc_collect_method) {
            exc = NULL;
            s_invoke(s_gc_collect_method, NULL, NULL, &exc);
        }
        impl_log_flush();
    }

    if (sidx >= 0 && s_load_scene_method) {
        // Sync GameConfig.Mission for playable stages (idx >= 8, excluding rank/menu scenes)
        if (sidx >= 8 && sidx != 56 && sidx != 57 && sidx != 68 &&
            s_find_obj_method && s_cls_get_type && s_type_get_obj && s_string_new &&
            s_cls_gdm && s_cls_gcfg && s_gcfg_set_mission && g_pending_scene_name[0]) {
            void *exc = NULL;
            void *gdm_type = s_type_get_obj(s_cls_get_type(s_cls_gdm));
            void *gcfg_type = s_type_get_obj(s_cls_get_type(s_cls_gcfg));
            void *a_gdm[1] = { gdm_type };
            void *a_gcfg[1] = { gcfg_type };
            void *gdm_obj = s_invoke(s_find_obj_method, NULL, a_gdm, &exc);
            void *gcfg_obj = s_invoke(s_find_obj_method, NULL, a_gcfg, &exc);
            if (gdm_obj && gcfg_obj) {
                void *name_str = s_string_new(g_pending_scene_name);
                void *a_str[1] = { name_str };
                void *mission = NULL;
                if (s_gdm_get_mission_lvl) {
                    exc = NULL;
                    mission = s_invoke(s_gdm_get_mission_lvl, gdm_obj, a_str, &exc);
                }
                if (!mission && s_gdm_get_mission) {
                    exc = NULL;
                    mission = s_invoke(s_gdm_get_mission, gdm_obj, a_str, &exc);
                }
                if (mission) {
                    void *exc_wm = NULL, *exc_sp = NULL, *exc_pm = NULL;
                    const char *wm_id = (g_pending_scene_name[0] == 'J') ? "jonathan" : "avalon";
                    if (s_gcfg_set_warmech) {
                        void *wm_str = s_string_new(wm_id);
                        void *a_wm[1] = { wm_str };
                        s_invoke(s_gcfg_set_warmech, gcfg_obj, a_wm, &exc_wm);
                    }
                    void *a_m[1] = { mission };
                    exc = NULL;
                    s_invoke(s_gcfg_set_mission, gcfg_obj, a_m, &exc);
                    if (s_gcfg_set_startpt) {
                        int32_t sp_new = 0; // MissionStartingPoint.New
                        void *a_sp[1] = { &sp_new };
                        s_invoke(s_gcfg_set_startpt, gcfg_obj, a_sp, &exc_sp);
                    }
                    if (s_gcfg_prep_manip) {
                        void *a_pm[1] = { gcfg_obj };
                        s_invoke(s_gcfg_prep_manip, NULL, a_pm, &exc_pm);
                    }
                    LOGI("[TOUR] Synced GameConfig.Mission=%p wm=%s for %s (exc=%p/%p/%p/%p)",
                         mission, wm_id, g_pending_scene_name, exc_wm, exc, exc_sp, exc_pm);
                } else {
                    LOGW("[TOUR] Mission lookup returned NULL for %s (gdm=%p gcfg=%p)",
                         g_pending_scene_name, gdm_obj, gcfg_obj);
                }
            } else {
                LOGW("[TOUR] FindObjectOfType failed: gdm=%p gcfg=%p", gdm_obj, gcfg_obj);
            }
        }

        int32_t arg_idx = sidx;
        void *args[1] = { &arg_idx };
        void *exc = NULL;
        LOGI("[TOUR] >>> Loading scene idx=%d (%s) at swap=%u", (int)sidx, g_pending_scene_name, (unsigned)g_cur_swap);
        impl_log_flush();
        s_invoke(s_load_scene_method, NULL, args, &exc);
        LOGI("[TOUR] <<< LoadScene(idx=%d, %s) returned exc=%p", (int)sidx, g_pending_scene_name, exc);
        write_heartbeat("loaded", g_pending_scene_name, g_cur_swap, 0);
        impl_log_flush();
    }
}

#endif // IMPL_TEST_HARNESS

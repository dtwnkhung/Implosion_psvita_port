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
    EV_DUMPSTATS,
    EV_FILLRAGE,
    EV_SAVEPROFILE,
    EV_TESTBF,
    EV_TESTOHK,
    EV_DUMPINPUT,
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
    char extra[32];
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
static volatile int32_t g_pending_dumpstats = 0;
static volatile int32_t g_pending_fillrage = 0;
static volatile int32_t g_pending_saveprofile = 0;
static volatile int32_t g_pending_testbf = 0;
static volatile int32_t g_pending_testohk = 0;
static volatile int32_t g_pending_dumpinput = 0;
static char g_pending_scene_name[64];
static char g_pending_scene_wm[32];
static char g_pending_dump_tag[64];
static char g_pending_ohk_tag[64];
static char g_pending_input_tag[64];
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
            t4[0] = '\0';
            if (sscanf(p, "%*s %31s %d %63s %31s", t1, &sidx, t3, t4) >= 2 && sidx >= 0) {
                ev.kind = EV_LOADSCENE;
                ev.f0 = parse_frame_spec(t1);
                ev.f1 = ev.f0;
                ev.scene_idx = sidx;
                snprintf(ev.name, sizeof(ev.name), "%s", t3[0] ? t3 : "scene");
                snprintf(ev.extra, sizeof(ev.extra), "%s", t4);
                g_events[g_event_cnt++] = ev;
            }
        } else if (strcasecmp(cmd, "unload") == 0) {
            if (sscanf(p, "%*s %31s", t1) == 1) {
                ev.kind = EV_UNLOAD;
                ev.f0 = parse_frame_spec(t1);
                ev.f1 = ev.f0;
                g_events[g_event_cnt++] = ev;
            }
        } else if (strcasecmp(cmd, "dumpstats") == 0) {
            t3[0] = '\0';
            if (sscanf(p, "%*s %31s %63s", t1, t3) >= 1) {
                ev.kind = EV_DUMPSTATS;
                ev.f0 = parse_frame_spec(t1);
                ev.f1 = ev.f0;
                snprintf(ev.name, sizeof(ev.name), "%s", t3[0] ? t3 : "stats");
                g_events[g_event_cnt++] = ev;
            }
        } else if (strcasecmp(cmd, "fillrage") == 0) {
            if (sscanf(p, "%*s %31s", t1) == 1) {
                ev.kind = EV_FILLRAGE;
                ev.f0 = parse_frame_spec(t1);
                ev.f1 = ev.f0;
                g_events[g_event_cnt++] = ev;
            }
        } else if (strcasecmp(cmd, "saveprofile") == 0) {
            if (sscanf(p, "%*s %31s", t1) == 1) {
                ev.kind = EV_SAVEPROFILE;
                ev.f0 = parse_frame_spec(t1);
                ev.f1 = ev.f0;
                g_events[g_event_cnt++] = ev;
            }
        } else if (strcasecmp(cmd, "testbf") == 0) {
            if (sscanf(p, "%*s %31s", t1) == 1) {
                ev.kind = EV_TESTBF;
                ev.f0 = parse_frame_spec(t1);
                ev.f1 = ev.f0;
                g_events[g_event_cnt++] = ev;
            }
        } else if (strcasecmp(cmd, "testohk") == 0) {
            t3[0] = '\0';
            if (sscanf(p, "%*s %31s %63s", t1, t3) >= 1) {
                ev.kind = EV_TESTOHK;
                ev.f0 = parse_frame_spec(t1);
                ev.f1 = ev.f0;
                snprintf(ev.name, sizeof(ev.name), "%s", t3[0] ? t3 : "ohk");
                g_events[g_event_cnt++] = ev;
            }
        } else if (strcasecmp(cmd, "dumpinput") == 0) {
            t3[0] = '\0';
            if (sscanf(p, "%*s %31s %63s", t1, t3) >= 1) {
                ev.kind = EV_DUMPINPUT;
                ev.f0 = parse_frame_spec(t1);
                ev.f1 = ev.f0;
                snprintf(ev.name, sizeof(ev.name), "%s", t3[0] ? t3 : "inp");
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
            snprintf(g_pending_scene_wm, sizeof(g_pending_scene_wm), "%s", ev->extra);
            if (strcmp(ev->name, "blank") != 0) {
                snprintf(g_cur_stage, sizeof(g_cur_stage), "%s", ev->name);
            }
            write_heartbeat("loadscene", ev->name, swap_idx, 0);
            __atomic_store_n(&g_pending_scene_idx, ev->scene_idx, __ATOMIC_RELEASE);
        } else if (ev->kind == EV_UNLOAD && swap_idx >= f0) {
            ev->done = 1;
            __atomic_store_n(&g_pending_unload, 1, __ATOMIC_RELEASE);
        } else if (ev->kind == EV_DUMPSTATS && swap_idx >= f0) {
            ev->done = 1;
            snprintf(g_pending_dump_tag, sizeof(g_pending_dump_tag), "%s", ev->name);
            __atomic_store_n(&g_pending_dumpstats, 1, __ATOMIC_RELEASE);
        } else if (ev->kind == EV_FILLRAGE && swap_idx >= f0) {
            ev->done = 1;
            __atomic_store_n(&g_pending_fillrage, 1, __ATOMIC_RELEASE);
        } else if (ev->kind == EV_SAVEPROFILE && swap_idx >= f0) {
            ev->done = 1;
            __atomic_store_n(&g_pending_saveprofile, 1, __ATOMIC_RELEASE);
        } else if (ev->kind == EV_TESTBF && swap_idx >= f0) {
            ev->done = 1;
            __atomic_store_n(&g_pending_testbf, 1, __ATOMIC_RELEASE);
        } else if (ev->kind == EV_TESTOHK && swap_idx >= f0) {
            ev->done = 1;
            snprintf(g_pending_ohk_tag, sizeof(g_pending_ohk_tag), "%s", ev->name);
            __atomic_store_n(&g_pending_testohk, 1, __ATOMIC_RELEASE);
        } else if (ev->kind == EV_DUMPINPUT && swap_idx >= f0) {
            ev->done = 1;
            snprintf(g_pending_input_tag, sizeof(g_pending_input_tag), "%s", ev->name);
            __atomic_store_n(&g_pending_dumpinput, 1, __ATOMIC_RELEASE);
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

static void th_il2cpp_str_ascii(const void *s, char *out, size_t out_sz) {
    if (!out || out_sz == 0) return;
    out[0] = '\0';
    if (!s) return;
    int32_t len = *(const int32_t *)((const uint8_t *)s + 0x08);
    if (len <= 0 || len > 256) return;
    const uint16_t *chars = (const uint16_t *)((const uint8_t *)s + 0x0c);
    size_t n = ((size_t)len < out_sz - 1) ? (size_t)len : (out_sz - 1);
    for (size_t i = 0; i < n; i++) out[i] = (chars[i] < 128u) ? (char)chars[i] : '?';
    out[n] = '\0';
}

void test_harness_tick_main_thread(const void *il2cpp_mod_ptr) {
    int32_t do_unload = __atomic_exchange_n(&g_pending_unload, 0, __ATOMIC_ACQ_REL);
    int32_t do_dump   = __atomic_exchange_n(&g_pending_dumpstats, 0, __ATOMIC_ACQ_REL);
    int32_t do_rage   = __atomic_exchange_n(&g_pending_fillrage, 0, __ATOMIC_ACQ_REL);
    int32_t do_save   = __atomic_exchange_n(&g_pending_saveprofile, 0, __ATOMIC_ACQ_REL);
    int32_t do_testbf = __atomic_exchange_n(&g_pending_testbf, 0, __ATOMIC_ACQ_REL);
    int32_t do_ohk    = __atomic_exchange_n(&g_pending_testohk, 0, __ATOMIC_ACQ_REL);
    int32_t do_inp    = __atomic_exchange_n(&g_pending_dumpinput, 0, __ATOMIC_ACQ_REL);
    int32_t sidx = __atomic_exchange_n(&g_pending_scene_idx, -1, __ATOMIC_ACQ_REL);
    if ((sidx < 0 && !do_unload && !do_dump && !do_rage && !do_save && !do_testbf && !do_ohk && !do_inp) || !il2cpp_mod_ptr) return;

    const so_module *il2cpp = (const so_module *)il2cpp_mod_ptr;
    typedef void *(*fn_domain_get_t)(void);
    typedef void *(*fn_thread_attach_t)(void *);
    typedef void **(*fn_get_asms_t)(void *, size_t *);
    typedef void *(*fn_asm_img_t)(void *);
    typedef void *(*fn_cls_from_name_t)(void *, const char *, const char *);
    typedef void *(*fn_cls_methods_t)(void *, void **);
    typedef void *(*fn_cls_mfromname_t)(void *, const char *, int);
    typedef const char *(*fn_meth_name_t)(void *);
    typedef uint32_t (*fn_meth_pcnt_t)(void *);
    typedef void *(*fn_meth_param_t)(void *, uint32_t);
    typedef int (*fn_type_type_t)(void *);
    typedef void *(*fn_cls_get_type_t)(void *);
    typedef void *(*fn_type_get_obj_t)(void *);
    typedef void *(*fn_string_new_t)(const char *);
    typedef void *(*fn_invoke_t)(void *, void *, void **, void **);
    typedef void *(*fn_unbox_t)(void *);

    static int s_resolved = 0;
    static void *s_load_scene_method = NULL;
    static void *s_unload_unused_method = NULL;
    static void *s_gc_collect_method = NULL;
    static void *s_find_obj_method = NULL;
    static void *s_find_objs_method = NULL;
    static void *s_cls_gdm = NULL;
    static void *s_cls_gcfg = NULL;
    static void *s_cls_udm = NULL;
    static void *s_cls_pca = NULL;
    static void *s_cls_wma = NULL;
    static void *s_cls_sc  = NULL;
    static void *s_cls_env = NULL;
    static void *s_cls_bf  = NULL;
    static void *s_cls_ms  = NULL;
    static void *s_cls_cpm = NULL;
    static void *s_cls_cppm = NULL;
    static void *s_cls_hurtable = NULL;
    static void *s_cls_hurtargs = NULL;
    static void *s_cls_layerinfo = NULL;
    static void *s_cls_comp = NULL;
    static void *s_cls_go = NULL;
    static void *s_cls_uobj = NULL;
    static void *s_cls_uinput = NULL;
    static void *s_gdm_get_mission_lvl = NULL;
    static void *s_gdm_get_mission = NULL;
    static void *s_gcfg_set_mission = NULL;
    static void *s_gcfg_set_startpt = NULL;
    static void *s_gcfg_set_warmech = NULL;
    static void *s_gcfg_prep_manip = NULL;
    static fn_invoke_t s_invoke = NULL;
    static fn_unbox_t  s_unbox  = NULL;
    static fn_cls_mfromname_t s_mfromname = NULL;
    static void *(*s_obj_new)(void *) = NULL;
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
        s_unbox         = (fn_unbox_t)so_symbol((so_module *)il2cpp, "il2cpp_object_unbox");
        s_mfromname     = (fn_cls_mfromname_t)so_symbol((so_module *)il2cpp, "il2cpp_class_get_method_from_name");
        s_obj_new       = (void *(*)(void *))so_symbol((so_module *)il2cpp, "il2cpp_object_new");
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
            if (!s_find_obj_method || !s_find_objs_method) {
                void *cls = fn_cls(img, "UnityEngine", "Object");
                if (cls) {
                    if (!s_cls_uobj) s_cls_uobj = cls;
                    void *iter = NULL, *m = NULL;
                    while ((m = fn_meths(cls, &iter)) != NULL) {
                        const char *mn = fn_mname(m);
                        if (!mn || fn_pcnt(m) != 1u) continue;
                        if (!s_find_obj_method && strcmp(mn, "FindObjectOfType") == 0) {
                            s_find_obj_method = m;
                        } else if (!s_find_objs_method && strcmp(mn, "FindObjectsOfType") == 0) {
                            s_find_objs_method = m;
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
            if (!s_cls_udm) s_cls_udm = fn_cls(img, "Rayark.Implosion", "UserDataManager");
            if (!s_cls_pca) s_cls_pca = fn_cls(img, "", "PCAbility");
            if (!s_cls_wma) s_cls_wma = fn_cls(img, "", "WarmechAbility");
            if (!s_cls_sc)  s_cls_sc  = fn_cls(img, "Rayark.Implosion", "SkillController");
            if (!s_cls_env) s_cls_env = fn_cls(img, "System", "Environment");
            if (!s_cls_bf)  s_cls_bf  = fn_cls(img, "System.Runtime.Serialization.Formatters.Binary", "BinaryFormatter");
            if (!s_cls_ms)  s_cls_ms  = fn_cls(img, "System.IO", "MemoryStream");
            if (!s_cls_cpm) s_cls_cpm = fn_cls(img, "Rayark.Implosion.CheckPoint", "CheckPointManager");
            if (!s_cls_cppm) s_cls_cppm = fn_cls(img, "Rayark.Implosion.CheckPoint", "CheckPointPersistenceManager");
            if (!s_cls_hurtable) s_cls_hurtable = fn_cls(img, "Rayark.Implosion", "Hurtable");
            if (!s_cls_hurtargs) s_cls_hurtargs = fn_cls(img, "Rayark.Implosion", "HurtArgs");
            if (!s_cls_layerinfo) s_cls_layerinfo = fn_cls(img, "", "LayerInfo");
            if (!s_cls_comp) s_cls_comp = fn_cls(img, "UnityEngine", "Component");
            if (!s_cls_go) s_cls_go = fn_cls(img, "UnityEngine", "GameObject");
            if (!s_cls_uinput) s_cls_uinput = fn_cls(img, "UnityEngine", "Input");
        }
        LOGI("[TOUR] Resolved LoadScene=%p Unload=%p FindObj=%p GDM=%p GCfg=%p UDM=%p PCA=%p WMA=%p SC=%p",
             s_load_scene_method, s_unload_unused_method, s_find_obj_method,
             s_cls_gdm, s_cls_gcfg, s_cls_udm, s_cls_pca, s_cls_wma, s_cls_sc);
    }

    if (!s_invoke) return;
    if (s_thread_attach && s_domain_get) s_thread_attach(s_domain_get());

    if (do_testbf && s_cls_env && s_cls_bf && s_cls_ms && s_mfromname && s_obj_new && s_string_new && s_unbox) {
        void *exc = NULL;
        void *m_getenv = s_mfromname(s_cls_env, "GetEnvironmentVariable", 1);
        void *k_mrs = s_string_new("MONO_REFLECTION_SERIALIZER");
        void *k_mxs = s_string_new("MONO_XMLSERIALIZER_THS");
        void *a_env[1] = { k_mrs };
        void *v_mrs = m_getenv ? s_invoke(m_getenv, NULL, a_env, &exc) : NULL;
        char buf[64]; th_il2cpp_str_ascii(v_mrs, buf, sizeof(buf));
        void *exc2 = NULL;
        void *a_env2[1] = { k_mxs };
        void *v_mxs = m_getenv ? s_invoke(m_getenv, NULL, a_env2, &exc2) : NULL;
        char buf2[64]; th_il2cpp_str_ascii(v_mxs, buf2, sizeof(buf2));
        LOGI("[PROBE:BF] MONO_REFLECTION_SERIALIZER='%s'(exc=%p) MONO_XMLSERIALIZER_THS='%s'(exc=%p)",
             buf, exc, buf2, exc2);

        // Also test real game CheckPointManager.SaveCheckPoint("J01S04_02") -> ReadCheckPoint -> ClearCheckPoint!
        if (s_cls_cpm && s_cls_cppm) {
            void *m_savecp = s_mfromname(s_cls_cpm, "SaveCheckPoint", 1);
            void *m_exists = s_mfromname(s_cls_cpm, "CheckPointExists", 0);
            void *m_clear  = s_mfromname(s_cls_cpm, "ClearCheckPoint", 0);
            void *m_inst   = s_mfromname(s_cls_cppm, "get_Instance", 0);
            void *m_readcp = s_mfromname(s_cls_cppm, "ReadCheckPoint", 0);
            void *exc_s = NULL, *exc_e = NULL, *exc_r = NULL, *exc_c = NULL;
            void *st_str = s_string_new("J01S04_02");
            void *a_st[1] = { st_str };
            if (m_savecp) s_invoke(m_savecp, NULL, a_st, &exc_s);
            void *r_ex = m_exists ? s_invoke(m_exists, NULL, NULL, &exc_e) : NULL;
            int ex_flag = r_ex ? (int)(*(uint8_t *)s_unbox(r_ex)) : -1;
            void *inst = m_inst ? s_invoke(m_inst, NULL, NULL, &exc_r) : NULL;
            void *cp_data = (inst && m_readcp) ? s_invoke(m_readcp, inst, NULL, &exc_r) : NULL;
            if (m_clear) s_invoke(m_clear, NULL, NULL, &exc_c);
            LOGI("[PROBE:CP] CheckPointManager.SaveCheckPoint(J01S04_02) exc=%p exists=%d(exc=%p) ReadCheckPoint=%p(exc=%p) Clear exc=%p",
                 exc_s, ex_flag, exc_e, cp_data, exc_r, exc_c);
        }

        // Also exercise BinaryFormatter.Serialize(MemoryStream, UserProfile) -> reproduces exact checkpoint path!
        void *bf = s_obj_new(s_cls_bf);
        void *ms = s_obj_new(s_cls_ms);
        void *bf_ctor = s_mfromname(s_cls_bf, ".ctor", 0);
        void *ms_ctor = s_mfromname(s_cls_ms, ".ctor", 0);
        void *bf_ser  = s_mfromname(s_cls_bf, "Serialize", 2);
        void *ms_len  = s_mfromname(s_cls_ms, "get_Length", 0);
        void *exc_bf = NULL, *exc_ms = NULL, *exc_ser = NULL;
        if (bf && bf_ctor) s_invoke(bf_ctor, bf, NULL, &exc_bf);
        if (ms && ms_ctor) s_invoke(ms_ctor, ms, NULL, &exc_ms);
        // Serialize a real UserProfile (or test object) using BinaryFormatter!
        void *target_obj = k_mrs;
        if (s_find_obj_method && s_cls_udm && s_cls_get_type && s_type_get_obj) {
            void *exc2 = NULL;
            void *udm_t = s_type_get_obj(s_cls_get_type(s_cls_udm));
            void *au[1] = { udm_t };
            void *udm = s_invoke(s_find_obj_method, NULL, au, &exc2);
            void *m_gp = s_mfromname(s_cls_udm, "get_UserProfile", 0);
            void *prof = (udm && m_gp) ? s_invoke(m_gp, udm, NULL, &exc2) : NULL;
            if (prof) target_obj = prof;
        }
        if (bf && ms && bf_ser && target_obj) {
            void *as[2] = { ms, target_obj };
            s_invoke(bf_ser, bf, as, &exc_ser);
            void *rlen = ms_len ? s_invoke(ms_len, ms, NULL, &exc) : NULL;
            int64_t blen = rlen ? *(int64_t *)s_unbox(rlen) : -1;
            LOGI("[PROBE:BF] BinaryFormatter.Serialize(MemoryStream, obj=%p) bytes=%lld exc=%p (ctor=%p/%p)",
                 target_obj, (long long)blen, exc_ser, exc_bf, exc_ms);
        }
        impl_log_flush();
    }

    if (do_ohk && s_find_objs_method && s_cls_hurtable && s_cls_hurtargs && s_cls_layerinfo &&
        s_cls_comp && s_cls_go && s_cls_uobj && s_cls_get_type && s_type_get_obj && s_mfromname && s_obj_new && s_unbox) {
        void *exc = NULL;
        void *ht_t = s_type_get_obj(s_cls_get_type(s_cls_hurtable));
        void *a_ht[1] = { ht_t };
        uint8_t *arr = (uint8_t *)s_invoke(s_find_objs_method, NULL, a_ht, &exc);
        void *m_li_inst = s_mfromname(s_cls_layerinfo, "get_Instance", 0);
        uint8_t *li = m_li_inst ? (uint8_t *)s_invoke(m_li_inst, NULL, NULL, &exc) : NULL;
        uint32_t friendly_mask = li ? (*(uint32_t *)(li + 0x38) | *(uint32_t *)(li + 0x48)) : 0u;
        uint32_t enemy_mask    = li ? *(uint32_t *)(li + 0x58) : 0u;
        void *m_get_go    = s_mfromname(s_cls_comp, "get_gameObject", 0);
        void *m_get_layer = s_mfromname(s_cls_go, "get_layer", 0);
        void *m_get_tag   = s_mfromname(s_cls_go, "get_tag", 0);
        void *m_get_name  = s_mfromname(s_cls_uobj, "get_name", 0);
        void *m_hurt1     = s_mfromname(s_cls_hurtable, "Hurt", 1);
        void *m_ha_ctor   = s_mfromname(s_cls_hurtargs, ".ctor", 0);
        int32_t cnt = arr ? *(int32_t *)(arr + 0x0c) : 0;
        LOGI("[PROBE:OHK:%s] Found %d Hurtable(s) (friendly_mask=0x%x enemy_mask=0x%x)",
             g_pending_ohk_tag, (int)cnt, (unsigned)friendly_mask, (unsigned)enemy_mask);

        int tested_player = 0, tested_ally = 0, tested_enemy = 0;
        for (int32_t i = 0; i < cnt && i < 64; i++) {
            uint8_t *ht = *(uint8_t **)(arr + 0x10 + (uint32_t)i * 4u);
            if (!ht || *(void **)(ht + 0x08) == NULL) continue;
            uint8_t *health = *(uint8_t **)(ht + 0x1c);
            void *go = m_get_go ? s_invoke(m_get_go, ht, NULL, &exc) : NULL;
            void *rlayer = (go && m_get_layer) ? s_invoke(m_get_layer, go, NULL, &exc) : NULL;
            int32_t layer = rlayer ? *(int32_t *)s_unbox(rlayer) : -1;
            void *rtag = (go && m_get_tag) ? s_invoke(m_get_tag, go, NULL, &exc) : NULL;
            void *rname = (go && m_get_name) ? s_invoke(m_get_name, go, NULL, &exc) : NULL;
            char tag[32], gname[64];
            th_il2cpp_str_ascii(rtag, tag, sizeof(tag));
            th_il2cpp_str_ascii(rname, gname, sizeof(gname));
            float hp_before = health ? *(float *)(health + 0x38) : -1.0f;
            float max_hp    = health ? *(float *)(health + 0x30) : -1.0f;
            uint32_t bit = (layer >= 0) ? (1u << ((uint32_t)layer & 31u)) : 0u;
            int is_p1 = (li && (bit & *(uint32_t *)(li + 0x38)) != 0) || strcmp(tag, "Player") == 0;
            int is_p2 = (li && (bit & *(uint32_t *)(li + 0x48)) != 0);
            int is_pe = (li && (bit & enemy_mask) != 0);
            LOGI("[PROBE:OHK:%s]   [%d] name=%s layer=%d tag=%s P1=%d P2=%d PE=%d hp=%.1f/%.1f",
                 g_pending_ohk_tag, (int)i, gname, (int)layer, tag, is_p1, is_p2, is_pe, hp_before, max_hp);

            if (!health || hp_before <= 0.0f || !m_hurt1 || !m_ha_ctor) continue;
            int kind = 0; // 1=player, 2=ally, 3=enemy
            if (is_p1 && !tested_player) { kind = 1; tested_player = 1; }
            else if (is_p2 && !is_p1 && !tested_ally) { kind = 2; tested_ally = 1; }
            else if (is_pe && !is_p1 && !is_p2 && !tested_enemy) { kind = 3; tested_enemy = 1; }
            if (!kind) continue;

            uint8_t *ha = (uint8_t *)s_obj_new(s_cls_hurtargs);
            if (!ha) continue;
            exc = NULL;
            s_invoke(m_ha_ctor, ha, NULL, &exc);
            float test_dmg = (kind == 3) ? 1.0f : 10.0f;
            *(float *)(ha + 0x34) = test_dmg;
            void *ah[1] = { ha };
            exc = NULL;
            s_invoke(m_hurt1, ht, ah, &exc);
            float hp_after = *(float *)(health + 0x38);
            float out_dmg  = *(float *)(ha + 0x4c);
            LOGI("[PROBE:OHK:%s]   HIT %s (%s): in_dmg=%.1f out_dmg=%.1f hp=%.1f -> %.1f (dead=%d, exc=%p)",
                 g_pending_ohk_tag,
                 kind == 1 ? "PLAYER" : (kind == 2 ? "ALLY" : "ENEMY"),
                 gname, test_dmg, out_dmg, hp_before, hp_after, (hp_after <= 0.0f) ? 1 : 0, exc);
        }
        impl_log_flush();
    }

    if (do_inp && s_cls_uinput && s_mfromname && s_unbox) {
        void *m_gki  = s_mfromname(s_cls_uinput, "GetKeyInt", 1);
        void *m_any  = s_mfromname(s_cls_uinput, "get_anyKey", 0);
        void *m_tcnt = s_mfromname(s_cls_uinput, "get_touchCount", 0);
        void *exc = NULL;
        int anyk = 0, tcnt = 0;
        if (m_any) {
            void *r = s_invoke(m_any, NULL, NULL, &exc);
            if (r) anyk = (int)(*(uint8_t *)s_unbox(r));
        }
        if (m_tcnt) {
            void *r = s_invoke(m_tcnt, NULL, NULL, &exc);
            if (r) tcnt = *(int32_t *)s_unbox(r);
        }
        // UnityEngine.KeyCode: JoystickButton0..11 = 330..341, Joystick1Button0..11 = 350..361
        // SHIELD 1P mapping: 0=A(Cross), 1=B(Circle), 2=X(Square), 3=Y(Triangle), 4=L1, 5=R1, 10=Start, 11=Select
        int k_a = 0, k_b = 0, k_x = 0, k_y = 0, k_l1 = 0, k_r1 = 0, k_st = 0, k_sel = 0;
        int j_l1 = 0, j_r1 = 0, j_st = 0;
        if (m_gki) {
            const int codes[11] = { 350, 351, 352, 353, 354, 355, 360, 361, 334, 335, 340 };
            int vals[11] = {0};
            for (int i = 0; i < 11; i++) {
                int32_t kc = codes[i];
                void *a[1] = { &kc };
                exc = NULL;
                void *r = s_invoke(m_gki, NULL, a, &exc);
                vals[i] = r ? (int)(*(uint8_t *)s_unbox(r)) : -1;
            }
            k_a = vals[0]; k_b = vals[1]; k_x = vals[2]; k_y = vals[3];
            k_l1 = vals[4]; k_r1 = vals[5]; k_st = vals[6]; k_sel = vals[7];
            j_l1 = vals[8]; j_r1 = vals[9]; j_st = vals[10];
        }
        LOGI("[PROBE:INPUT:%s] swap=%u anyKey=%d touch=%d J1[A=%d B=%d X=%d Y=%d L1=%d R1=%d START=%d SEL=%d] AnyJoy[L1=%d R1=%d START=%d]",
             g_pending_input_tag, (unsigned)g_cur_swap, anyk, tcnt,
             k_a, k_b, k_x, k_y, k_l1, k_r1, k_st, k_sel, j_l1, j_r1, j_st);
        impl_log_flush();
    }

    if (do_save && s_find_obj_method && s_cls_udm && s_cls_get_type && s_type_get_obj && s_mfromname) {
        void *exc = NULL;
        void *udm_t = s_type_get_obj(s_cls_get_type(s_cls_udm));
        void *a[1] = { udm_t };
        void *udm = s_invoke(s_find_obj_method, NULL, a, &exc);
        void *m_save = s_mfromname(s_cls_udm, "SaveLocal", 0);
        if (udm && m_save) {
            exc = NULL;
            s_invoke(m_save, udm, NULL, &exc);
            LOGI("[PROBE] UserDataManager.SaveLocal() called exc=%p", exc);
        } else {
            LOGW("[PROBE] SaveLocal unavailable udm=%p m=%p", udm, m_save);
        }
        impl_log_flush();
    }

    if (do_rage && s_find_obj_method && s_cls_sc && s_cls_get_type && s_type_get_obj && s_mfromname && s_unbox) {
        void *exc = NULL;
        void *sc_t = s_type_get_obj(s_cls_get_type(s_cls_sc));
        void *a[1] = { sc_t };
        void *sc = s_invoke(s_find_obj_method, NULL, a, &exc);
        void *m_getmax = s_mfromname(s_cls_sc, "get_MaxRage", 0);
        void *m_setcur = s_mfromname(s_cls_sc, "set_CurrentRage", 1);
        if (sc && m_getmax && m_setcur) {
            void *box_max = s_invoke(m_getmax, sc, NULL, &exc);
            float max_r = box_max ? *(float *)s_unbox(box_max) : 500.0f;
            void *ar[1] = { &max_r };
            exc = NULL;
            s_invoke(m_setcur, sc, ar, &exc);
            LOGI("[PROBE] SkillController.CurrentRage set to %.1f exc=%p", max_r, exc);
        } else {
            LOGW("[PROBE] fillrage unavailable sc=%p", sc);
        }
        impl_log_flush();
    }

    if (do_dump && s_find_obj_method && s_cls_get_type && s_type_get_obj && s_mfromname && s_unbox) {
        LOGI("[PROBE:%s] === LIVE TRAINER / STATS / SKILLS DUMP (swap=%u) ===",
             g_pending_dump_tag, (unsigned)g_cur_swap);
        // 1. UserProfile summary
        if (s_cls_udm) {
            void *exc = NULL;
            void *udm_t = s_type_get_obj(s_cls_get_type(s_cls_udm));
            void *a[1] = { udm_t };
            void *udm = s_invoke(s_find_obj_method, NULL, a, &exc);
            void *m_gp = s_mfromname(s_cls_udm, "get_UserProfile", 0);
            void *prof = (udm && m_gp) ? s_invoke(m_gp, udm, NULL, &exc) : NULL;
            if (prof) {
                uint8_t *warmeches = *(uint8_t **)((uint8_t *)prof + 0x1c);
                if (warmeches) {
                    uint8_t *items = *(uint8_t **)(warmeches + 0x08);
                    int32_t wcnt = *(int32_t *)(warmeches + 0x0c);
                    for (int32_t i = 0; items && i < wcnt && i < 8; i++) {
                        uint8_t *wp = *(uint8_t **)(items + 0x10 + (uint32_t)i * 4u);
                        if (!wp) continue;
                        char wname[32]; th_il2cpp_str_ascii(*(void **)(wp + 0x08), wname, sizeof(wname));
                        int32_t exp = *(int32_t *)(wp + 0x0c);
                        int32_t lvl = *(int32_t *)(wp + 0x10);
                        uint8_t *cfg = *(uint8_t **)(wp + 0x18);
                        uint8_t *arr = cfg ? *(uint8_t **)(cfg + 0x08) : NULL;
                        int32_t alen = arr ? *(int32_t *)(arr + 0x0c) : 0;
                        char slots_buf[320]; slots_buf[0] = '\0';
                        size_t pos = 0;
                        for (int32_t s = 0; arr && s < alen && s < 8; s++) {
                            char sid[64]; th_il2cpp_str_ascii(*(void **)(arr + 0x10 + (uint32_t)s * 4u), sid, sizeof(sid));
                            pos += (size_t)snprintf(slots_buf + pos, sizeof(slots_buf) - pos, "%s%d:%s",
                                                    s ? "," : "", (int)s, sid[0] ? sid : "<empty>");
                            if (pos >= sizeof(slots_buf) - 1) break;
                        }
                        LOGI("[PROBE:%s] Profile WM[%d]=%s lv=%d exp=%d slots=[%s]",
                             g_pending_dump_tag, (int)i, wname, (int)lvl, (int)exp, slots_buf);
                    }
                }
                uint8_t *inv = *(uint8_t **)((uint8_t *)prof + 0x24);
                uint8_t *inv_arr = inv ? *(uint8_t **)(inv + 0x08) : NULL;
                int32_t ic[5] = {0,0,0,0,0};
                if (inv_arr && *(int32_t *)(inv_arr + 0x0c) >= 5) {
                    for (int st = 0; st < 5; st++) {
                        uint8_t *cont = *(uint8_t **)(inv_arr + 0x10 + (uint32_t)st * 4u);
                        uint8_t *lst = cont ? *(uint8_t **)(cont + 0x08) : NULL;
                        ic[st] = lst ? *(int32_t *)(lst + 0x0c) : 0;
                    }
                }
                LOGI("[PROBE:%s] Inventory counts: Lambda=%d Alpha=%d Beta=%d Gamma=%d Jonathan=%d",
                     g_pending_dump_tag, (int)ic[0], (int)ic[1], (int)ic[2], (int)ic[3], (int)ic[4]);
            }
        }
        // 2. Live gameplay PCAbility / WarmechAbility
        if (s_cls_pca && s_cls_wma) {
            void *exc = NULL;
            void *pca_t = s_type_get_obj(s_cls_get_type(s_cls_pca));
            void *a[1] = { pca_t };
            void *pca = s_invoke(s_find_obj_method, NULL, a, &exc);
            void *m_gwma = s_mfromname(s_cls_pca, "get_WarmechAbility", 0);
            void *wma = (pca && m_gwma) ? s_invoke(m_gwma, pca, NULL, &exc) : NULL;
            if (wma) {
                char wid[32] = "?";
                void *m_id = s_mfromname(s_cls_wma, "get_ID", 0);
                if (m_id) th_il2cpp_str_ascii(s_invoke(m_id, wma, NULL, &exc), wid, sizeof(wid));
                #define RD_I32(mn) ({ void *_m = s_mfromname(s_cls_wma, mn, 0); void *_r = _m ? s_invoke(_m, wma, NULL, &exc) : NULL; _r ? *(int32_t *)s_unbox(_r) : -1; })
                #define RD_F32(mn) ({ void *_m = s_mfromname(s_cls_wma, mn, 0); void *_r = _m ? s_invoke(_m, wma, NULL, &exc) : NULL; _r ? *(float *)s_unbox(_r) : -1.0f; })
                int32_t lv = RD_I32("get_Level");
                int32_t dash = RD_I32("get_MaxDashCount");
                float atk = RD_F32("get_MainWeaponDamage");
                float base_atk = RD_F32("get_WarmechBaseAttackDamage");
                float endur = RD_F32("get_Endurance");
                float hp = RD_F32("get_Health");
                float armor = RD_F32("get_Armor");
                float shield = RD_F32("get_MaxShield");
                float rage = RD_F32("get_MaxRage");
                float rage_rate = RD_F32("get_RageChargeRateCoefficient");
                float spd = RD_F32("get_GroundSpeedCoefficient");
                float heal = RD_F32("get_HealingEffectCoefficient");
                #undef RD_I32
                #undef RD_F32
                char sk_buf[96] = "";
                void *m_sk = s_mfromname(s_cls_wma, "get_Skills", 0);
                uint8_t *sk_arr = m_sk ? (uint8_t *)s_invoke(m_sk, wma, NULL, &exc) : NULL;
                int32_t sk_len = sk_arr ? *(int32_t *)(sk_arr + 0x0c) : 0;
                size_t sp = 0;
                for (int32_t k = 0; sk_arr && k < sk_len && k < 8; k++) {
                    int32_t sid = *(int32_t *)(sk_arr + 0x10 + (uint32_t)k * 4u);
                    sp += (size_t)snprintf(sk_buf + sp, sizeof(sk_buf) - sp, "%s%d", k ? "," : "", (int)sid);
                }
                LOGI("[PROBE:%s] WarmechAbility id=%s lv=%d ATK=%.1f(base=%.1f) END=%.1f HP=%.1f ARMOR=%.1f SHIELD=%.1f RAGE=%.1f(x%.2f) DASH=%d SPD=%.2f HEAL=%.2f skills(%d)=[%s]",
                     g_pending_dump_tag, wid, (int)lv, atk, base_atk, endur, hp, armor, shield, rage, rage_rate, (int)dash, spd, heal, (int)sk_len, sk_buf);
            }
        }
        // 3. Live gameplay SkillController
        if (s_cls_sc) {
            void *exc = NULL;
            void *sc_t = s_type_get_obj(s_cls_get_type(s_cls_sc));
            void *a[1] = { sc_t };
            void *sc = s_invoke(s_find_obj_method, NULL, a, &exc);
            if (sc) {
                void *m_ns = s_mfromname(s_cls_sc, "get_NumberOfSuperAttacks", 0);
                void *m_hs = s_mfromname(s_cls_sc, "HasSkill", 1);
                void *m_hr = s_mfromname(s_cls_sc, "HasEnoughRage", 1);
                void *m_cd = s_mfromname(s_cls_sc, "GetNormalizedCoolDown", 1);
                void *m_cr = s_mfromname(s_cls_sc, "get_CurrentRage", 0);
                void *m_mr = s_mfromname(s_cls_sc, "get_MaxRage", 0);
                void *r_ns = m_ns ? s_invoke(m_ns, sc, NULL, &exc) : NULL;
                int32_t nsup = r_ns ? *(int32_t *)s_unbox(r_ns) : -1;
                int hs[3] = {-1,-1,-1};
                int hr[3] = {-1,-1,-1};
                float cd[3] = {-1.0f,-1.0f,-1.0f};
                for (int k = 0; k < 3 && k < nsup; k++) {
                    int32_t idx = k;
                    void *ak[1] = { &idx };
                    if (m_hs) {
                        void *rk = s_invoke(m_hs, sc, ak, &exc);
                        hs[k] = rk ? (int)(*(uint8_t *)s_unbox(rk)) : -1;
                    }
                    if (m_hr && hs[k] == 1) {
                        void *rk = s_invoke(m_hr, sc, ak, &exc);
                        hr[k] = rk ? (int)(*(uint8_t *)s_unbox(rk)) : -1;
                    }
                    if (m_cd && hs[k] == 1) {
                        void *rk = s_invoke(m_cd, sc, ak, &exc);
                        cd[k] = rk ? *(float *)s_unbox(rk) : -1.0f;
                    }
                }
                void *r_cr = m_cr ? s_invoke(m_cr, sc, NULL, &exc) : NULL;
                void *r_mr = m_mr ? s_invoke(m_mr, sc, NULL, &exc) : NULL;
                float cr = r_cr ? *(float *)s_unbox(r_cr) : -1.0f;
                float mr = r_mr ? *(float *)s_unbox(r_mr) : -1.0f;
                LOGI("[PROBE:%s] SkillController slots=%d HasSkill=[%d,%d,%d] HasRage=[%d,%d,%d] CD=[%.2f,%.2f,%.2f] rage=%.1f/%.1f",
                     g_pending_dump_tag, (int)nsup, hs[0], hs[1], hs[2], hr[0], hr[1], hr[2], cd[0], cd[1], cd[2], cr, mr);
            }
        }
        impl_log_flush();
    }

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
                    const char *wm_id = g_pending_scene_wm[0]
                        ? g_pending_scene_wm
                        : ((g_pending_scene_name[0] == 'J') ? "jonathan" : "avalon");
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

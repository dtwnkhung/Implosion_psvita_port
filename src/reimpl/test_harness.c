#ifdef IMPL_TEST_HARNESS

#include "reimpl/test_harness.h"
#include "reimpl/egl_shim.h"
#include "reimpl/logger.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <psp2/io/fcntl.h>
#include <psp2/io/stat.h>
#include <psp2/kernel/processmgr.h>
#include <vitaGL.h>

#define REPLAY_PATH "ux0:data/implosion/replay.txt"
#define CAP_DIR     "ux0:data/implosion/cap"
#define MAX_EVENTS  256

typedef enum {
    EV_TOUCH = 1,
    EV_BTN,
    EV_STICK,
    EV_CAP,
    EV_QUIT,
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
    char name[64];
    int done;
} ReplayEvent;

static ReplayEvent g_events[MAX_EVENTS];
static int g_event_cnt = 0;
static int g_inited = 0;
static volatile uint32_t g_cur_swap = 0;
static volatile int32_t g_menu_frame = -1;
static volatile int32_t g_timeout_frame = -1;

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
    LOGI("[REPLAY] Loaded %d script events from %s", g_event_cnt, REPLAY_PATH);
}

void test_harness_on_log(const char *msg) {
    if (!msg) return;
    if (g_menu_frame < 0 && strstr(msg, "Start Menu: Presenter On") != NULL) {
        g_menu_frame = (int32_t)g_cur_swap;
        LOGI("[REPLAY] Anchor M set at swap=%d", (int)g_menu_frame);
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

    char hdr[64];
    int hlen = snprintf(hdr, sizeof(hdr), "P6\n%d %d\n255\n", W, H);
    sceIoWrite(fd, hdr, (SceSize)hlen);

    uint8_t row_rgb[960 * 3];
    uint32_t nonblack = 0;
    uint64_t luma_sum = 0;
    // OpenGL glReadPixels returns bottom-to-top rows; flip to top-to-bottom for P6 PPM
    for (int y = H - 1; y >= 0; y--) {
        const uint8_t *src = rgba + (size_t)y * (size_t)W * 4;
        uint8_t *dst = row_rgb;
        for (int x = 0; x < W; x++) {
            uint8_t r = src[0], g = src[1], b = src[2];
            dst[0] = r; dst[1] = g; dst[2] = b;
            if ((r | g | b) != 0) nonblack++;
            luma_sum += (uint64_t)r + (uint64_t)g + (uint64_t)b;
            src += 4;
            dst += 3;
        }
        sceIoWrite(fd, row_rgb, (SceSize)(W * 3));
    }
    sceIoClose(fd);
    free(rgba);

    double avg = (double)luma_sum / (double)((uint64_t)W * (uint64_t)H * 3ULL);
    LOGI("[CAP] Saved %s (frame=%u, nonblack=%u/%u, avg_luma=%.1f)",
         path, swap_idx, nonblack, (unsigned)(W * H), avg);
}

void test_harness_before_swap(uint32_t swap_idx) {
    g_cur_swap = swap_idx;
    if (!g_inited) test_harness_init();
    if (g_event_cnt == 0) return;

    int should_quit = 0;
    for (int i = 0; i < g_event_cnt; i++) {
        ReplayEvent *ev = &g_events[i];
        if (ev->done) continue;
        uint32_t f0 = 0;
        if (!resolve_frame(&ev->f0, &f0)) continue;
        if (ev->kind == EV_CAP && swap_idx >= f0) {
            ev->done = 1;
            dump_framebuffer_ppm(ev->name, swap_idx);
        } else if (ev->kind == EV_QUIT && swap_idx >= f0) {
            ev->done = 1;
            should_quit = 1;
        }
    }

    if (should_quit) {
        LOGI("[REPLAY] Reached quit frame=%u, exiting cleanly", swap_idx);
        impl_log_close();
        sceKernelExitProcess(0);
    }
}

#endif // IMPL_TEST_HARNESS

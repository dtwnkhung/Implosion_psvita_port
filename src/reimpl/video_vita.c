#include "reimpl/hang_diag.h"
#include <psp2/kernel/cpu.h>
#include "reimpl/video_vita.h"
#include "reimpl/egl_shim.h"
#include "reimpl/logger.h"

#include <malloc.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <psp2/audioout.h>
#include <psp2/avplayer.h>
#include <psp2/io/fcntl.h>
#include <psp2/io/stat.h>
#include <psp2/kernel/processmgr.h>
#include <psp2/kernel/sysmem.h>
#include <psp2/kernel/threadmgr.h>
#include <psp2/sysmodule.h>
#if defined(__ARM_NEON) || defined(__ARM_NEON__)
#include <arm_neon.h>
#endif

#define MAX_VIDEO_PLAYERS   4
#define MAX_TEX_ALLOCS      32
#define VIDEO_OBJ_MAGIC     0x56494450u /* 'VIDP' */
#define DEFAULT_OUT_W       512
#define DEFAULT_OUT_H       288

// ---------------------------------------------------------------------------
// Minimal ZIP Central Directory lookup for STORED .mp4 entries inside OBB
// ---------------------------------------------------------------------------
typedef struct {
    char     name[96];
    uint64_t data_offset;
    uint64_t data_size;
} ObbMovieEntry;

#define MAX_OBB_MOVIES 48
static ObbMovieEntry g_obb_movies[MAX_OBB_MOVIES];
static int           g_obb_movie_count = 0;
static int           g_obb_indexed     = 0;
static char          g_obb_path[256]   = DATA_PATH "main.200463000.com.rayark.implosion.obb";

static uint16_t rd16(const uint8_t *p) { return (uint16_t)(p[0] | ((uint16_t)p[1] << 8)); }
static uint32_t rd32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static void index_obb_movies_once(void) {
    if (g_obb_indexed) return;
    g_obb_indexed = 1;

    SceUID fd = sceIoOpen(g_obb_path, SCE_O_RDONLY, 0);
    if (fd < 0) {
        LOGW("[VIDEO] Cannot open OBB \"%s\" (0x%08x) for movie index", g_obb_path, (unsigned)fd);
        return;
    }
    SceOff fsz = sceIoLseek(fd, 0, SCE_SEEK_END);
    if (fsz < 22) {
        sceIoClose(fd);
        return;
    }

    // Read tail (up to 65558 bytes) to locate ZIP End of Central Directory (PK\x05\x06)
    size_t tail_sz = (fsz > 65558) ? 65558 : (size_t)fsz;
    uint8_t *tail = (uint8_t *)malloc(tail_sz);
    if (!tail) {
        sceIoClose(fd);
        return;
    }
    int r = sceIoPread(fd, tail, tail_sz, fsz - (SceOff)tail_sz);
    int eocd_pos = -1;
    if (r == (int)tail_sz) {
        for (int i = (int)tail_sz - 22; i >= 0; i--) {
            if (tail[i] == 0x50 && tail[i + 1] == 0x4B && tail[i + 2] == 0x05 && tail[i + 3] == 0x06) {
                eocd_pos = i;
                break;
            }
        }
    }
    if (eocd_pos < 0) {
        free(tail);
        sceIoClose(fd);
        LOGW("[VIDEO] OBB EOCD not found");
        return;
    }
    uint32_t cd_size   = rd32(tail + eocd_pos + 12);
    uint32_t cd_offset = rd32(tail + eocd_pos + 16);
    free(tail);

    if (cd_size == 0 || cd_size > 16 * 1024 * 1024 || ((SceOff)cd_offset + (SceOff)cd_size) > fsz) {
        sceIoClose(fd);
        LOGW("[VIDEO] OBB CD invalid (off=%u sz=%u)", cd_offset, cd_size);
        return;
    }
    uint8_t *cd = (uint8_t *)malloc(cd_size);
    if (!cd) {
        sceIoClose(fd);
        return;
    }
    if (sceIoPread(fd, cd, cd_size, (SceOff)cd_offset) != (int)cd_size) {
        free(cd);
        sceIoClose(fd);
        return;
    }

    uint32_t pos = 0;
    while (pos + 46 <= cd_size && g_obb_movie_count < MAX_OBB_MOVIES) {
        if (rd32(cd + pos) != 0x02014B50u) break;
        uint16_t method    = rd16(cd + pos + 10);
        uint32_t uncomp_sz = rd32(cd + pos + 24);
        uint16_t name_len  = rd16(cd + pos + 28);
        uint16_t extra_len = rd16(cd + pos + 30);
        uint16_t comm_len  = rd16(cd + pos + 32);
        uint32_t lhdr_off  = rd32(cd + pos + 42);
        if (pos + 46 + name_len > cd_size) break;

        if (method == 0 && name_len >= 4 && name_len < sizeof(g_obb_movies[0].name)) {
            const char *nm = (const char *)(cd + pos + 46);
            if (strncasecmp(nm + name_len - 4, ".mp4", 4) == 0) {
                uint8_t lhdr[30];
                if (sceIoPread(fd, lhdr, 30, (SceOff)lhdr_off) == 30 && rd32(lhdr) == 0x04034B50u) {
                    uint16_t l_nlen = rd16(lhdr + 26);
                    uint16_t l_elen = rd16(lhdr + 28);
                    ObbMovieEntry *e = &g_obb_movies[g_obb_movie_count++];
                    memcpy(e->name, nm, name_len);
                    e->name[name_len] = '\0';
                    e->data_offset = (uint64_t)lhdr_off + 30ULL + (uint64_t)l_nlen + (uint64_t)l_elen;
                    e->data_size   = (uint64_t)uncomp_sz;
                }
            }
        }
        pos += 46u + name_len + extra_len + comm_len;
    }

    free(cd);
    sceIoClose(fd);
    LOGI("[VIDEO] Indexed %d STORED .mp4 movies from OBB", g_obb_movie_count);
}

static const ObbMovieEntry *find_obb_movie(const char *rel) {
    index_obb_movies_once();
    if (!rel || !rel[0]) return NULL;
    for (int i = 0; i < g_obb_movie_count; i++) {
        const char *en = g_obb_movies[i].name;
        if (strcasecmp(en, rel) == 0) return &g_obb_movies[i];
        if (strncasecmp(en, "assets/", 7) == 0 && strcasecmp(en + 7, rel) == 0) return &g_obb_movies[i];
        if (strncasecmp(en, "assets/movie/", 13) == 0 && strcasecmp(en + 13, rel) == 0) return &g_obb_movies[i];
        const char *slash = strrchr(en, '/');
        if (slash && strcasecmp(slash + 1, rel) == 0) return &g_obb_movies[i];
    }
    return NULL;
}

// ---------------------------------------------------------------------------
// SceAvPlayer memory & file replacement helpers
// ---------------------------------------------------------------------------
typedef struct {
    void   *ptr;
    SceUID  uid;
} TexMemRec;

static TexMemRec g_tex_recs[MAX_TEX_ALLOCS];
static SceKernelLwMutexWork g_tex_mtx;
static int g_tex_mtx_inited = 0;

static void ensure_tex_mtx(void) {
    if (!g_tex_mtx_inited) {
        sceKernelCreateLwMutex(&g_tex_mtx, "vid_tex_mtx", 0, 0, NULL);
        g_tex_mtx_inited = 1;
    }
}

static void log_video_mem(const char *stage, int id) {
    SceKernelFreeMemorySizeInfo info;
    memset(&info, 0, sizeof(info));
    info.size = sizeof(info);
    if (sceKernelGetFreeMemorySize(&info) >= 0) {
        LOGI("[VIDEO-MEM] %s id=%d lpddr=%uKB cdram=%uKB phycont=%uKB",
             stage, id,
             (unsigned)(info.size_user / 1024u),
             (unsigned)(info.size_cdram / 1024u),
             (unsigned)(info.size_phycont / 1024u));
    }
}

static void *avp_alloc(void *arg, uint32_t alignment, uint32_t size) {
    (void)arg;
    uint32_t a = 16;
    while (a < alignment && a < 4096u) a <<= 1;
    if (size == 0) size = 16;
    return memalign(a, size);
}

static void avp_free(void *arg, void *ptr) {
    (void)arg;
    free(ptr);
}

static void *avp_alloc_tex(void *arg, uint32_t alignment, uint32_t size) {
    (void)arg;
    ensure_tex_mtx();
    uint32_t align = alignment < 256 ? 256 : alignment;
    uint32_t alloc_sz = (size + align - 1u) & ~(align - 1u);
    if (alloc_sz < 4096u) alloc_sz = 4096u;
    // Align to 256 KB for CDRAM or 4 KB for LPDDR
    uint32_t cdram_sz = (alloc_sz + 0x3FFFFu) & ~0x3FFFFu;

    SceUID uid = sceKernelAllocMemBlock("avp_tex", SCE_KERNEL_MEMBLOCK_TYPE_USER_CDRAM_RW, cdram_sz, NULL);
    if (uid < 0) {
        uint32_t phy_sz = (alloc_sz + 0xFFFFFu) & ~0xFFFFFu;
        uid = sceKernelAllocMemBlock("avp_tex", SCE_KERNEL_MEMBLOCK_TYPE_USER_MAIN_PHYCONT_NC_RW, phy_sz, NULL);
    }
    if (uid < 0) {
        uint32_t rw_sz = (alloc_sz + 0xFFFu) & ~0xFFFu;
        uid = sceKernelAllocMemBlock("avp_tex", SCE_KERNEL_MEMBLOCK_TYPE_USER_RW, rw_sz, NULL);
    }
    if (uid < 0) {
        LOGW("[VIDEO] avp_alloc_tex(sz=%u) failed (0x%08x)", size, (unsigned)uid);
        return NULL;
    }
    void *base = NULL;
    if (sceKernelGetMemBlockBase(uid, &base) < 0 || !base) {
        sceKernelFreeMemBlock(uid);
        return NULL;
    }
    sceKernelLockLwMutex(&g_tex_mtx, 1, NULL);
    for (int i = 0; i < MAX_TEX_ALLOCS; i++) {
        if (!g_tex_recs[i].ptr) {
            g_tex_recs[i].ptr = base;
            g_tex_recs[i].uid = uid;
            break;
        }
    }
    sceKernelUnlockLwMutex(&g_tex_mtx, 1);
    return base;
}

static void avp_free_tex(void *arg, void *ptr) {
    (void)arg;
    if (!ptr) return;
    ensure_tex_mtx();
    SceUID uid = -1;
    sceKernelLockLwMutex(&g_tex_mtx, 1, NULL);
    for (int i = 0; i < MAX_TEX_ALLOCS; i++) {
        if (g_tex_recs[i].ptr == ptr) {
            uid = g_tex_recs[i].uid;
            g_tex_recs[i].ptr = NULL;
            g_tex_recs[i].uid = -1;
            break;
        }
    }
    sceKernelUnlockLwMutex(&g_tex_mtx, 1);
    if (uid >= 0) {
        sceKernelFreeMemBlock(uid);
    }
}

// Custom file replacement: supports both standalone files (data_offset == 0)
// and zero-copy STORED ranges inside the OBB! Thread-safe across SceAvPlayer's
// VideoDec/AudioDec/Demuxer threads via static lightweight mutex + refcount.
typedef struct {
    char     path[320];
    uint64_t data_offset;
    uint64_t data_size;
    SceUID   fd;
    int      open_refs;
} AvpFileCtx;

static SceKernelLwMutexWork g_file_mtx;
static int g_file_mtx_inited = 0;

static void ensure_file_mtx(void) {
    if (!g_file_mtx_inited) {
        sceKernelCreateLwMutex(&g_file_mtx, "avp_file_mtx", 0, 0, NULL);
        g_file_mtx_inited = 1;
    }
}

static inline int avp_valid(SceAvPlayerHandle h) {
    uint32_t u = (uint32_t)h;
    return u != 0u && u != 0xFFFFFFFFu && (u < 0x80000000u || u >= 0x81000000u);
}

static int avp_file_open(void *p, const char *filename) {
    (void)filename;
    AvpFileCtx *ctx = (AvpFileCtx *)p;
    if (!ctx) return -1;
    ensure_file_mtx();
    sceKernelLockLwMutex(&g_file_mtx, 1, NULL);
    if (ctx->fd < 0) {
        ctx->fd = sceIoOpen(ctx->path, SCE_O_RDONLY, 0);
        if (ctx->fd < 0) {
            LOGW("[VIDEO] avp_file_open(\"%s\") failed (0x%08x)", ctx->path, (unsigned)ctx->fd);
            sceKernelUnlockLwMutex(&g_file_mtx, 1);
            return -1;
        }
        if (ctx->data_size == 0) {
            SceOff sz = sceIoLseek(ctx->fd, 0, SCE_SEEK_END);
            if (sz > 0) ctx->data_size = (uint64_t)sz;
        }
    }
    ctx->open_refs++;
    sceKernelUnlockLwMutex(&g_file_mtx, 1);
    return 0;
}

static int avp_file_close(void *p) {
    AvpFileCtx *ctx = (AvpFileCtx *)p;
    if (!ctx) return 0;
    ensure_file_mtx();
    sceKernelLockLwMutex(&g_file_mtx, 1, NULL);
    if (ctx->open_refs > 0) ctx->open_refs--;
    if (ctx->open_refs <= 0 && ctx->fd >= 0) {
        sceIoClose(ctx->fd);
        ctx->fd = -1;
        ctx->open_refs = 0;
    }
    sceKernelUnlockLwMutex(&g_file_mtx, 1);
    return 0;
}

static void avp_file_force_close(AvpFileCtx *ctx) {
    if (!ctx) return;
    ensure_file_mtx();
    sceKernelLockLwMutex(&g_file_mtx, 1, NULL);
    if (ctx->fd >= 0) {
        sceIoClose(ctx->fd);
        ctx->fd = -1;
    }
    ctx->open_refs = 0;
    sceKernelUnlockLwMutex(&g_file_mtx, 1);
}

static int avp_file_read_offset(void *p, uint8_t *buffer, uint64_t position, uint32_t length) {
    AvpFileCtx *ctx = (AvpFileCtx *)p;
    if (!ctx || !buffer) return -1;
    if (position >= ctx->data_size) return 0;
    if (position + length > ctx->data_size) {
        length = (uint32_t)(ctx->data_size - position);
    }
    ensure_file_mtx();
    sceKernelLockLwMutex(&g_file_mtx, 1, NULL);
    int r = -1;
    if (ctx->fd >= 0) {
        SceOff target = (SceOff)(ctx->data_offset + position);
        if (sceIoLseek(ctx->fd, target, SCE_SEEK_SET) >= 0) {
            r = sceIoRead(ctx->fd, buffer, length);
        }
    }
    sceKernelUnlockLwMutex(&g_file_mtx, 1);
    return r;
}

static uint64_t avp_file_size(void *p) {
    AvpFileCtx *ctx = (AvpFileCtx *)p;
    return ctx ? ctx->data_size : 0ULL;
}

// ---------------------------------------------------------------------------
// Player instance state
// ---------------------------------------------------------------------------
typedef struct {
    uint32_t          magic;
    int               id;           // 1..MAX_VIDEO_PLAYERS (m_iAndroidMgrID)
    int               in_use;
    char              filename[256];
    int               looping;
    float             volume;
    volatile int      status;       // VitaVideoState
    volatile int      load_done;
    int               is_title_bg;
    int               using_fallback;
    int               avp_active;
    SceAvPlayerHandle avp;
    AvpFileCtx        fctx;

    // Video output dimensions & RGBA8888 staging buffer
    int               out_w;
    int               out_h;
    uint32_t          gl_tex_id;
    uint8_t          *rgba_buf;
    size_t            rgba_cap;
    int               frame_dirty;
    int               first_frame_signaled;
    uint64_t          first_frame_us;
    uint64_t          last_frame_ts;
    uint32_t          frames_decoded;
    uint32_t          duration_ms;
    uint32_t          pos_ms;
    uint64_t          play_start_us;
    uint64_t          load_time_us;

    // Optional cutscene audio pump thread
    SceUID            audio_tid;
    volatile int      audio_stop;
} VitaVideoPlayer;

static VitaVideoPlayer g_players[MAX_VIDEO_PLAYERS];
static int g_avplayer_mod_loaded = 0;

static int ensure_avplayer_module(void) {
    if (g_avplayer_mod_loaded > 0) return 0;
    if (g_avplayer_mod_loaded < 0) return -1;
    int rc = sceSysmoduleLoadModule(SCE_SYSMODULE_AVPLAYER);
    if (rc < 0 && (uint32_t)rc != 0x805A1004u /* already loaded */) {
        LOGW("[VIDEO] sceSysmoduleLoadModule(AVPLAYER) failed: 0x%08x", (unsigned)rc);
        g_avplayer_mod_loaded = -1;
        return -1;
    }
    LOGI("[VIDEO] SCE_SYSMODULE_AVPLAYER loaded (rc=0x%08x)", (unsigned)rc);
    g_avplayer_mod_loaded = 1;
    return 0;
}

static VitaVideoPlayer *player_from_obj(jobject obj) {
    if (!obj) return NULL;
    uintptr_t a = (uintptr_t)obj;
    if (a < (uintptr_t)&g_players[0] || a >= (uintptr_t)&g_players[MAX_VIDEO_PLAYERS]) return NULL;
    VitaVideoPlayer *vp = (VitaVideoPlayer *)obj;
    return (vp->magic == VIDEO_OBJ_MAGIC) ? vp : NULL;
}

static VitaVideoPlayer *player_from_id(int id) {
    if (id < 1 || id > MAX_VIDEO_PLAYERS) return NULL;
    VitaVideoPlayer *vp = &g_players[id - 1];
    return vp->in_use ? vp : NULL;
}

// Fast BT.601 NV12 -> RGBA8888 converter with optional vertical flip (Unity GL origin = bottom-left)
// and optional 2x box/nearest downsample when source width > 640 so texture stays <= 512..640 wide.
static inline uint8_t clamp_u8(int v) {
    if (v < 0) return 0;
    if (v > 255) return 255;
    return (uint8_t)v;
}

static SceKernelLwMutexWork g_rgba_mtx;
static volatile int g_rgba_mtx_state = 0;

static void rgba_lock(void) {
    int expected = 0;
    if (__atomic_compare_exchange_n(&g_rgba_mtx_state, &expected, 1, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
        sceKernelCreateLwMutex(&g_rgba_mtx, "vid_rgba_mtx", 0, 0, NULL);
        __atomic_store_n(&g_rgba_mtx_state, 2, __ATOMIC_RELEASE);
    } else {
        while (__atomic_load_n(&g_rgba_mtx_state, __ATOMIC_ACQUIRE) != 2) sceKernelDelayThread(100);
    }
    sceKernelLockLwMutex(&g_rgba_mtx, 1, NULL);
}

static void rgba_unlock(void) {
    sceKernelUnlockLwMutex(&g_rgba_mtx, 1);
}

static void release_rgba_buf(VitaVideoPlayer *vp) {
    if (!vp) return;
    rgba_lock();
    vp->frame_dirty = 0;
    if (vp->rgba_buf) {
        size_t freed = vp->rgba_cap;
        free(vp->rgba_buf);
        vp->rgba_buf = NULL;
        vp->rgba_cap = 0;
        rgba_unlock();
        LOGI("[VIDEO-MEM] released rgba_buf id=%d (%uKB)", vp->id, (unsigned)(freed / 1024u));
        return;
    }
    rgba_unlock();
}

static int ensure_rgba_buf(VitaVideoPlayer *vp, int w, int h) {
    size_t need = (size_t)w * (size_t)h * 4u;
    if (need > vp->rgba_cap) {
        uint8_t *nb = (uint8_t *)realloc(vp->rgba_buf, need);
        if (!nb) return -1;
        vp->rgba_buf = nb;
        vp->rgba_cap = need;
    }
    return 0;
}

static void convert_nv12_to_rgba(const uint8_t *nv12, int src_w, int src_h,
                                 uint8_t *dst, int dst_w, int dst_h) {
    // SceAvPlayer NV12 stride is 16-byte aligned width (typically equal to src_w for 16-aligned videos)
    int y_stride = (src_w + 15) & ~15;
    const uint8_t *y_plane  = nv12;
    const uint8_t *uv_plane = nv12 + (size_t)y_stride * (size_t)src_h;

    if (src_w == dst_w && src_h == dst_h && (dst_w & 1) == 0) {
        // Fast 1:1 path (NEON 16 pixels/iter when width % 16 == 0 reduces uncached CDRAM reads 16x)
        for (int dy = 0; dy < dst_h; dy++) {
            int sy = dst_h - 1 - dy; // Flip Y for Unity GL Texture2D (row 0 = bottom)
            const uint8_t *y_row  = y_plane + (size_t)sy * (size_t)y_stride;
            const uint8_t *uv_row = uv_plane + (size_t)(sy >> 1) * (size_t)y_stride;
            uint8_t *out = dst + (size_t)dy * (size_t)dst_w * 4u;
            int x = 0;
#if defined(__ARM_NEON) || defined(__ARM_NEON__)
            if ((dst_w & 15) == 0) {
                uint8x8_t y16  = vdup_n_u8(16);
                uint8x8_t a255 = vdup_n_u8(255);
                int16x8_t c128 = vdupq_n_s16(128);
                for (; x + 16 <= dst_w; x += 16) {
                    uint8x16_t y16_px = vld1q_u8(y_row + x);
                    uint8x8x2_t uv = vld2_u8(uv_row + x);
                    uint8x8x2_t uu = vzip_u8(uv.val[0], uv.val[0]);
                    uint8x8x2_t vv = vzip_u8(uv.val[1], uv.val[1]);

                    // Low 8 pixels
                    {
                        int16x8_t ys = vreinterpretq_s16_u16(vmovl_u8(vqsub_u8(vget_low_u8(y16_px), y16)));
                        int16x8_t us = vsubq_s16(vreinterpretq_s16_u16(vmovl_u8(uu.val[0])), c128);
                        int16x8_t vs = vsubq_s16(vreinterpretq_s16_u16(vmovl_u8(vv.val[0])), c128);
                        int16x8_t c  = vmulq_n_s16(ys, 75);
                        int16x8_t r16 = vqaddq_s16(c, vmulq_n_s16(vs, 102));
                        int16x8_t g16 = vqaddq_s16(c, vaddq_s16(vmulq_n_s16(us, -25), vmulq_n_s16(vs, -52)));
                        int16x8_t b16 = vqaddq_s16(c, vmulq_n_s16(us, 129));
                        uint8x8x4_t rgba;
                        rgba.val[0] = vqmovun_s16(vrshrq_n_s16(r16, 6));
                        rgba.val[1] = vqmovun_s16(vrshrq_n_s16(g16, 6));
                        rgba.val[2] = vqmovun_s16(vrshrq_n_s16(b16, 6));
                        rgba.val[3] = a255;
                        vst4_u8(out, rgba);
                    }
                    // High 8 pixels
                    {
                        int16x8_t ys = vreinterpretq_s16_u16(vmovl_u8(vqsub_u8(vget_high_u8(y16_px), y16)));
                        int16x8_t us = vsubq_s16(vreinterpretq_s16_u16(vmovl_u8(uu.val[1])), c128);
                        int16x8_t vs = vsubq_s16(vreinterpretq_s16_u16(vmovl_u8(vv.val[1])), c128);
                        int16x8_t c  = vmulq_n_s16(ys, 75);
                        int16x8_t r16 = vqaddq_s16(c, vmulq_n_s16(vs, 102));
                        int16x8_t g16 = vqaddq_s16(c, vaddq_s16(vmulq_n_s16(us, -25), vmulq_n_s16(vs, -52)));
                        int16x8_t b16 = vqaddq_s16(c, vmulq_n_s16(us, 129));
                        uint8x8x4_t rgba;
                        rgba.val[0] = vqmovun_s16(vrshrq_n_s16(r16, 6));
                        rgba.val[1] = vqmovun_s16(vrshrq_n_s16(g16, 6));
                        rgba.val[2] = vqmovun_s16(vrshrq_n_s16(b16, 6));
                        rgba.val[3] = a255;
                        vst4_u8(out + 32, rgba);
                    }
                    out += 64;
                }
            }
#endif
            for (; x < dst_w; x += 2) {
                int u = (int)uv_row[x + 0] - 128;
                int v = (int)uv_row[x + 1] - 128;
                int rv  = 409 * v + 128;
                int guv = -100 * u - 208 * v + 128;
                int bu  = 516 * u + 128;

                int y0 = (int)y_row[x + 0] - 16;
                int c0 = (y0 < 0 ? 0 : y0) * 298;
                out[0] = clamp_u8((c0 + rv) >> 8);
                out[1] = clamp_u8((c0 + guv) >> 8);
                out[2] = clamp_u8((c0 + bu) >> 8);
                out[3] = 255;

                int y1 = (int)y_row[x + 1] - 16;
                int c1 = (y1 < 0 ? 0 : y1) * 298;
                out[4] = clamp_u8((c1 + rv) >> 8);
                out[5] = clamp_u8((c1 + guv) >> 8);
                out[6] = clamp_u8((c1 + bu) >> 8);
                out[7] = 255;
                out += 8;
            }
        }
        return;
    }

    uint32_t x_step = ((uint32_t)src_w << 16) / (uint32_t)dst_w;
    for (int dy = 0; dy < dst_h; dy++) {
        // Flip Y for Unity GL Texture2D (row 0 = bottom of image)
        int sy = ((dst_h - 1 - dy) * src_h) / dst_h;
        const uint8_t *y_row  = y_plane + (size_t)sy * (size_t)y_stride;
        const uint8_t *uv_row = uv_plane + (size_t)(sy >> 1) * (size_t)y_stride;
        uint8_t *out = dst + (size_t)dy * (size_t)dst_w * 4u;

        uint32_t x_acc = 0;
        for (int dx = 0; dx < dst_w; dx++) {
            int sx = (int)(x_acc >> 16);
            x_acc += x_step;
            int y  = (int)y_row[sx] - 16;
            int uv_idx = (sx & ~1);
            int u  = (int)uv_row[uv_idx + 0] - 128;
            int v  = (int)uv_row[uv_idx + 1] - 128;
            int c  = (y < 0 ? 0 : y) * 298;
            out[0] = clamp_u8((c + 409 * v + 128) >> 8);
            out[1] = clamp_u8((c - 100 * u - 208 * v + 128) >> 8);
            out[2] = clamp_u8((c + 516 * u + 128) >> 8);
            out[3] = 255;
            out += 4;
        }
    }
}

// Static fallback background format ("VBG1" + uint32 w + uint32 h + uint32 flags + RGBA8888 pixels top-to-bottom)
static int load_static_fallback(VitaVideoPlayer *vp, const char *path) {
    SceUID fd = sceIoOpen(path, SCE_O_RDONLY, 0);
    if (fd < 0) return -1;
    uint32_t hdr[4];
    if (sceIoRead(fd, hdr, sizeof(hdr)) != sizeof(hdr) || hdr[0] != 0x31474256u /* 'VBG1' */) {
        sceIoClose(fd);
        return -1;
    }
    int w = (int)hdr[1];
    int h = (int)hdr[2];
    if (w <= 0 || h <= 0 || w > 960 || h > 544) {
        sceIoClose(fd);
        return -1;
    }
    if (ensure_rgba_buf(vp, w, h) < 0) {
        sceIoClose(fd);
        return -1;
    }
    size_t row_bytes = (size_t)w * 4u;
    // Read rows flipped vertically into GL bottom-to-top order
    for (int y = h - 1; y >= 0; y--) {
        if (sceIoRead(fd, vp->rgba_buf + (size_t)y * row_bytes, row_bytes) != (int)row_bytes) {
            sceIoClose(fd);
            return -1;
        }
    }
    sceIoClose(fd);
    vp->out_w = w;
    vp->out_h = h;
    vp->frame_dirty = 1;
    vp->using_fallback = 1;
    LOGI("[VIDEO] Loaded static fallback \"%s\" (%dx%d)", path, w, h);
    return 0;
}

static void generate_procedural_fallback(VitaVideoPlayer *vp) {
    int w = 256, h = 144;
    if (ensure_rgba_buf(vp, w, h) < 0) return;
    // Subtle dark metallic blue-slate gradient matching Implosion's sci-fi menu palette
    for (int y = 0; y < h; y++) {
        float fy = (float)y / (float)(h - 1);
        for (int x = 0; x < w; x++) {
            float fx = (float)x / (float)(w - 1);
            float dx = fx - 0.5f, dy = fy - 0.55f;
            float glow = 1.0f - (dx * dx * 2.2f + dy * dy * 2.8f);
            if (glow < 0.0f) glow = 0.0f;
            uint8_t r = clamp_u8((int)(8.0f + glow * 26.0f));
            uint8_t g = clamp_u8((int)(16.0f + glow * 44.0f));
            uint8_t b = clamp_u8((int)(28.0f + glow * 72.0f));
            uint8_t *p = vp->rgba_buf + ((size_t)y * (size_t)w + (size_t)x) * 4u;
            p[0] = r; p[1] = g; p[2] = b; p[3] = 255;
        }
    }
    vp->out_w = w;
    vp->out_h = h;
    vp->frame_dirty = 1;
    vp->using_fallback = 1;
}

// ---------------------------------------------------------------------------
// Cutscene audio pump thread (only opens sceAudioOut if stream has audio)
// ---------------------------------------------------------------------------
static int avp_audio_thread(SceSize args, void *argp) {
    diag_register_thread();
    (void)args;
    VitaVideoPlayer *vp = *(VitaVideoPlayer **)argp;
    int port = -1;
    uint32_t cur_sr = 0;
    int cur_ch = 0;
    uint32_t cur_aligned = 0;
    uint8_t *pcm_stage = (uint8_t *)memalign(64, 4096u * 4u);

    while (!vp->audio_stop && avp_valid(vp->avp)) {
        if (vp->status != VIDEO_STATE_PLAYING) {
            sceKernelDelayThread(10000);
            continue;
        }
        SceAvPlayerFrameInfo ainfo;
        memset(&ainfo, 0, sizeof(ainfo));
        if (sceAvPlayerGetAudioData(vp->avp, &ainfo) && ainfo.pData && ainfo.details.audio.size > 0) {
            uint32_t sr = ainfo.details.audio.sampleRate ? ainfo.details.audio.sampleRate : 48000;
            int ch = ainfo.details.audio.channelCount == 1 ? 1 : 2;
            uint32_t frames = ainfo.details.audio.size / (uint32_t)(ch * 2);
            if (frames < 64) frames = 64;
            if (frames > 4096) frames = 4096;
            uint32_t aligned_frames = (frames + 63u) & ~63u;
            if (aligned_frames > 4096) aligned_frames = 4096;
            if (port < 0 || sr != cur_sr || ch != cur_ch || aligned_frames != cur_aligned) {
                if (port >= 0) sceAudioOutReleasePort(port);
                int mode = (ch == 1) ? SCE_AUDIO_OUT_MODE_MONO : SCE_AUDIO_OUT_MODE_STEREO;
                port = sceAudioOutOpenPort(SCE_AUDIO_OUT_PORT_TYPE_BGM, aligned_frames, sr, mode);
                if (port >= 0) {
                    int vol = (int)(vp->volume * 32767.0f);
                    if (vol < 0) vol = 0;
                    if (vol > 32767) vol = 32767;
                    int vols[2] = { vol, vol };
                    sceAudioOutSetVolume(port, SCE_AUDIO_VOLUME_FLAG_L_CH | SCE_AUDIO_VOLUME_FLAG_R_CH, vols);
                    cur_sr = sr;
                    cur_ch = ch;
                    cur_aligned = aligned_frames;
                    LOGI("[VIDEO] Audio port opened (sr=%u, ch=%d, frames=%u)", sr, ch, aligned_frames);
                }
            }
            if (port >= 0 && pcm_stage) {
                uint32_t need_bytes = cur_aligned * (uint32_t)(cur_ch * 2);
                uint32_t copy_bytes = ainfo.details.audio.size;
                if (copy_bytes > need_bytes) copy_bytes = need_bytes;
                memcpy(pcm_stage, ainfo.pData, copy_bytes);
                if (copy_bytes < need_bytes) {
                    memset(pcm_stage + copy_bytes, 0, need_bytes - copy_bytes);
                }
                sceAudioOutOutput(port, pcm_stage);
            }
        } else {
            sceKernelDelayThread(5000);
        }
    }

    if (port >= 0) {
        sceAudioOutReleasePort(port);
        LOGI("[VIDEO] Audio port released");
    }
    free(pcm_stage);
    diag_unregister_thread();
    return 0;
}

static void stop_avplayer(VitaVideoPlayer *vp) {
    int was_active = vp->avp_active || avp_valid(vp->avp);
    vp->audio_stop = 1;
    if (vp->audio_tid >= 0) {
        SceUInt timeout = 500000;
        sceKernelWaitThreadEnd(vp->audio_tid, NULL, &timeout);
        sceKernelDeleteThread(vp->audio_tid);
        vp->audio_tid = -1;
    }
    if (avp_valid(vp->avp)) {
        sceAvPlayerStop(vp->avp);
        sceAvPlayerClose(vp->avp);
        vp->avp = 0;
    }
    avp_file_force_close(&vp->fctx);
    vp->avp_active = 0;
    if (was_active) log_video_mem("after_stop", vp->id);
}

static void normalize_movie_rel(const char *in, char *out, size_t out_sz) {
    const char *p = in ? in : "";
    const char *bang = strstr(p, "!/assets/");
    if (bang) p = bang + 9;
    if (strncmp(p, "file://", 7) == 0) p += 7;
    while (*p == '/') p++;
    if (strncasecmp(p, "assets/", 7) == 0) p += 7;
    snprintf(out, out_sz, "%s", p);
}

static int file_exists_size(const char *path, uint64_t *out_sz) {
    SceIoStat st;
    if (sceIoGetstat(path, &st) < 0) return 0;
    if (out_sz) *out_sz = (uint64_t)st.st_size;
    return st.st_size > 0;
}

static int try_open_avplayer(VitaVideoPlayer *vp, const char *rel) {
    if (!egl_shim_video_enabled()) {
        LOGI("[VIDEO] SceAvPlayer disabled by config.ini (video_enabled=0)");
        return -1;
    }
    if (ensure_avplayer_module() < 0) return -1;

    ensure_file_mtx();
    memset(&vp->fctx, 0, sizeof(vp->fctx));
    vp->fctx.fd = -1;

    // Priority 1: Pre-transcoded Vita MP4 in ux0:data/implosion/movie_vita/
    char cand[320];
    const char *base = strrchr(rel, '/');
    base = base ? (base + 1) : rel;
    uint64_t fsz = 0;

    snprintf(cand, sizeof(cand), DATA_PATH "movie_vita/%s", rel);
    if (file_exists_size(cand, &fsz)) {
        snprintf(vp->fctx.path, sizeof(vp->fctx.path), "%s", cand);
        vp->fctx.data_offset = 0;
        vp->fctx.data_size = fsz;
        LOGI("[VIDEO] Source (transcoded): %s (%llu bytes)", cand, (unsigned long long)fsz);
    } else {
        snprintf(cand, sizeof(cand), DATA_PATH "movie_vita/%s", base);
        if (file_exists_size(cand, &fsz)) {
            snprintf(vp->fctx.path, sizeof(vp->fctx.path), "%s", cand);
            vp->fctx.data_offset = 0;
            vp->fctx.data_size = fsz;
            LOGI("[VIDEO] Source (transcoded-base): %s (%llu bytes)", cand, (unsigned long long)fsz);
        } else {
            // Raw 720p moov-at-end OBB cutscenes require transcoded 512x288 faststart files in
            // ux0:data/implosion/movie_vita/ (generated by tools/transcode_movies.py) for reliable
            // SceAvPlayer decoding on real PS Vita (hw_run_2 confirmed 0 frames after 2s on raw OBB
            // L01S01.mp4). Only attempt zero-copy OBB streaming for titlescreen fallback; cutscenes
            // without a transcoded movie_vita file use graceful auto-END without stalling.
            if (!vp->is_title_bg) {
                LOGI("[VIDEO] No transcoded movie_vita/ file for cutscene \"%s\" -> graceful auto-END (run tools/transcode_movies.py --all to enable)", rel);
                return -1;
            }
            // Priority 2 (titlescreen): Direct STORED MP4 inside OBB (zero extraction!)
            const ObbMovieEntry *ent = find_obb_movie(rel);
            if (!ent) ent = find_obb_movie(base);
            if (!ent) {
                LOGW("[VIDEO] Movie \"%s\" not found in movie_vita/ or OBB", rel);
                return -1;
            }
            snprintf(vp->fctx.path, sizeof(vp->fctx.path), "%s", g_obb_path);
            vp->fctx.data_offset = ent->data_offset;
            vp->fctx.data_size   = ent->data_size;
            LOGI("[VIDEO] Source (OBB STORED): %s off=%llu sz=%llu",
                 ent->name, (unsigned long long)ent->data_offset, (unsigned long long)ent->data_size);
        }
    }

    SceAvPlayerInitData init;
    memset(&init, 0, sizeof(init));
    init.memoryReplacement.objectPointer     = vp;
    init.memoryReplacement.allocate          = avp_alloc;
    init.memoryReplacement.deallocate        = avp_free;
    init.memoryReplacement.allocateTexture   = avp_alloc_tex;
    init.memoryReplacement.deallocateTexture = avp_free_tex;
    // Use custom fileReplacement only when streaming a STORED entry from inside the OBB;
    // standalone files in movie_vita/ use SceAvPlayer's native OS file reader directly.
    if (vp->fctx.data_offset > 0) {
        init.fileReplacement.objectPointer   = &vp->fctx;
        init.fileReplacement.open            = avp_file_open;
        init.fileReplacement.close           = avp_file_close;
        init.fileReplacement.readOffset      = avp_file_read_offset;
        init.fileReplacement.size            = avp_file_size;
    }
    init.basePriority                        = 0xA0;
    init.numOutputVideoFrameBuffers          = 2;
    init.autoStart                           = SCE_FALSE;

    SceAvPlayerHandle h = sceAvPlayerInit(&init);
    if (!avp_valid(h)) {
        LOGW("[VIDEO] sceAvPlayerInit failed: 0x%08x", (unsigned)h);
        return -1;
    }
    // SceAvPlayer inspects the URL extension (.mp4) even with custom fileReplacement;
    // when streaming a STORED .mp4 directly out of the OBB, pass a virtual .mp4 path.
    char src_url[320];
    if (vp->fctx.data_offset > 0) {
        snprintf(src_url, sizeof(src_url), DATA_PATH "%s", rel);
    } else {
        snprintf(src_url, sizeof(src_url), "%s", vp->fctx.path);
    }
    int rc = sceAvPlayerAddSource(h, src_url);
    if (rc < 0) {
        LOGW("[VIDEO] sceAvPlayerAddSource(\"%s\") failed: 0x%08x", src_url, (unsigned)rc);
        sceAvPlayerClose(h);
        return -1;
    }
    sceAvPlayerSetLooping(h, vp->looping ? SCE_TRUE : SCE_FALSE);
    vp->avp = h;
    vp->avp_active = 1;
    vp->using_fallback = 0;

    // Query stream info if available immediately
    SceAvPlayerStreamInfo sinfo;
    memset(&sinfo, 0, sizeof(sinfo));
    if (sceAvPlayerGetStreamInfo(h, 0, &sinfo) == 0) {
        if (sinfo.duration > 0) vp->duration_ms = (uint32_t)sinfo.duration;
        if (sinfo.type == SCE_AVPLAYER_VIDEO && sinfo.details.video.width > 0) {
            int sw = (int)sinfo.details.video.width;
            int sh = (int)sinfo.details.video.height;
            vp->out_w = (sw > 512) ? DEFAULT_OUT_W : sw;
            vp->out_h = (sw > 512) ? DEFAULT_OUT_H : sh;
        }
    }

    // Start cutscene audio pump thread for non-title videos (titlescreen.mp4 has no audio track)
    if (!vp->is_title_bg) {
        vp->audio_stop = 0;
        vp->audio_tid = sceKernelCreateThread("avp_audio", avp_audio_thread, 0x10000100, 0x10000, 0, egl_shim_audio_cpu_mask(), NULL);
        if (vp->audio_tid >= 0) {
            VitaVideoPlayer *arg = vp;
            int rc = sceKernelStartThread(vp->audio_tid, sizeof(arg), &arg);
            if (rc < 0) {
                LOGE("[VIDEO] Failed to start audio thread: 0x%08x", (unsigned)rc);
                sceKernelDeleteThread(vp->audio_tid);
                vp->audio_tid = -1;
            }
        }
    }
    LOGI("[VIDEO] SceAvPlayer ready (handle=0x%08x, out=%dx%d, loop=%d)", (unsigned)h, vp->out_w, vp->out_h, vp->looping);
    log_video_mem("after_open", vp->id);
    return 0;
}

static void do_load_player(VitaVideoPlayer *vp) {
    if (!vp) return;
    stop_avplayer(vp);

    char rel[256];
    normalize_movie_rel(vp->filename, rel, sizeof(rel));
    vp->is_title_bg = (strcasestr(rel, "titlescreen") != NULL) ? 1 : 0;
    vp->out_w = DEFAULT_OUT_W;
    vp->out_h = DEFAULT_OUT_H;
    vp->frames_decoded = 0;
    vp->last_frame_ts = UINT64_MAX;
    vp->duration_ms = vp->is_title_bg ? 52000 : 10000;
    vp->pos_ms = 0;
    vp->load_time_us = sceKernelGetProcessTimeWide();

    LOGI("[VIDEO] Load(id=%d, file=\"%s\" -> rel=\"%s\", title_bg=%d)", vp->id, vp->filename, rel, vp->is_title_bg);

    int av_ok = (try_open_avplayer(vp, rel) == 0);
    if (vp->is_title_bg) {
        // Preload static fallback frame for titlescreen so the first frame is IMMEDIATELY visible
        // while SceAvPlayer warms up (and stays visible if SceAvPlayer cannot decode on Vita3K).
        rgba_lock();
        if (load_static_fallback(vp, DATA_PATH "movie_vita/titlescreen_bg.vbg") < 0) {
            generate_procedural_fallback(vp);
        }
        rgba_unlock();
        // Keep av_ok state: if avp succeeds and emits real frames, they will overwrite rgba_buf!
        vp->using_fallback = av_ok ? 0 : 1;
        vp->load_done = 1;
        vp->status = VIDEO_STATE_READY;
        return;
    }

    if (!av_ok) {
        // Cutscene unavailable on this environment -> fill rgba_buf with opaque black (never re-upload
        // stale titlescreen.mp4 pixels!) and deliver 1 clean black frame so EasyMovieTexture fires
        // OnVideoFirstFrameReady, then auto-END after 150 ms so Unity advances immediately.
        rgba_lock();
        if (ensure_rgba_buf(vp, vp->out_w, vp->out_h) == 0 && vp->rgba_buf) {
            size_t npx = (size_t)vp->out_w * (size_t)vp->out_h;
            uint32_t *p32 = (uint32_t *)vp->rgba_buf;
            for (size_t i = 0; i < npx; i++) p32[i] = 0xFF000000u; // opaque black RGBA
        }
        vp->frame_dirty = 1;
        rgba_unlock();
        vp->first_frame_signaled = 0;
        vp->using_fallback = 1;
        vp->load_done = 1;
        vp->status = VIDEO_STATE_READY;
        LOGW("[VIDEO] Cutscene \"%s\" SceAvPlayer unavailable -> graceful auto-END fallback", rel);
        return;
    }

    vp->load_done = 1;
    vp->status = VIDEO_STATE_READY;
}

// Thread-safe fallback cutscene auto-END transition (called from GetStatus / IsUpdateFrame / UpdateTexture
// so Unity's MediaPlayerCtrl.Update() always observes VIDEO_STATE_END even when avp == 0).
static void check_fallback_cutscene_end(VitaVideoPlayer *vp) {
    if (!vp || vp->is_title_bg || !vp->using_fallback || vp->status != VIDEO_STATE_PLAYING) return;
    // Wait until the black frame is uploaded AND MediaPlayerCtrl.Call_UpdateVideoTexture()
    // has observed IsUpdateFrame()==true (setting IsFrameReady=true) for >=150ms before entering END;
    // otherwise UIMovieView.<Play>c__Iterator0 can miss PLAYING+IsFrameReady and spin forever.
    if (vp->frame_dirty || !vp->first_frame_signaled || vp->first_frame_us == 0) return;
    uint64_t now = sceKernelGetProcessTimeWide();
    if (now > vp->first_frame_us && (now - vp->first_frame_us) >= 150000ULL) {
        LOGI("[VIDEO] Fallback cutscene auto-END (id=%d, file=\"%s\")", vp->id, vp->filename);
        vp->pos_ms = vp->duration_ms;
        vp->status = VIDEO_STATE_END;
    }
}

static void do_update_texture(VitaVideoPlayer *vp) {
    if (!vp) return;

    if (avp_valid(vp->avp) && vp->status == VIDEO_STATE_PLAYING) {
        SceAvPlayerFrameInfo vinfo;
        memset(&vinfo, 0, sizeof(vinfo));
        if (sceAvPlayerGetVideoData(vp->avp, &vinfo) && vinfo.pData &&
            vinfo.details.video.width > 0 && vinfo.details.video.height > 0) {
            if (vp->frames_decoded > 0 && vinfo.timeStamp != 0 && vinfo.timeStamp == vp->last_frame_ts) {
                // Same decoded frame already converted & uploaded (e.g. 24-30fps video on 60Hz render)
            } else {
                int sw = (int)vinfo.details.video.width;
                int sh = (int)vinfo.details.video.height;
                if (vp->frames_decoded == 0) {
                    LOGI("[VIDEO] First decoded SceAvPlayer frame! id=%d src=%dx%d -> out=%dx%d ts=%llu",
                         vp->id, sw, sh, vp->out_w, vp->out_h, (unsigned long long)vinfo.timeStamp);
                }
                rgba_lock();
                if (ensure_rgba_buf(vp, vp->out_w, vp->out_h) == 0) {
                    convert_nv12_to_rgba(vinfo.pData, sw, sh, vp->rgba_buf, vp->out_w, vp->out_h);
                    vp->last_frame_ts = vinfo.timeStamp;
                    vp->frame_dirty = 1;
                    vp->frames_decoded++;
                    vp->pos_ms = (uint32_t)vinfo.timeStamp;
                }
                rgba_unlock();
            }
        } else {
            uint64_t now = sceKernelGetProcessTimeWide();
            if (vp->frames_decoded > 0 && !sceAvPlayerIsActive(vp->avp)) {
                if (vp->looping) {
                    vp->last_frame_ts = UINT64_MAX;
                    sceAvPlayerJumpToTime(vp->avp, 0);
                    sceAvPlayerStart(vp->avp);
                } else {
                    LOGI("[VIDEO] Playback finished naturally (id=%d, frames=%u)", vp->id, vp->frames_decoded);
                    vp->status = VIDEO_STATE_END;
                }
            } else if (vp->frames_decoded == 0 && vp->play_start_us > 0 && (now - vp->play_start_us) > 2000000ULL) {
                // No frames after 2s (e.g. Vita3K stubbed AvPlayer or unsupported profile)
                if (vp->is_title_bg) {
                    LOGW("[VIDEO] SceAvPlayer produced 0 frames after 2s on titlescreen -> keeping static bg");
                    stop_avplayer(vp);
                    vp->using_fallback = 1;
                } else {
                    LOGW("[VIDEO] SceAvPlayer produced 0 frames after 2s on cutscene -> transitioning to END");
                    stop_avplayer(vp);
                    vp->status = VIDEO_STATE_END;
                }
            }
        }
    } else if (vp->using_fallback && !vp->is_title_bg && vp->status == VIDEO_STATE_PLAYING) {
        check_fallback_cutscene_end(vp);
    }

    rgba_lock();
    if (vp->frame_dirty && vp->gl_tex_id != 0 && vp->rgba_buf) {
        egl_shim_upload_video_rgba(vp->gl_tex_id, vp->out_w, vp->out_h, vp->rgba_buf);
        vp->frame_dirty = 0;
        static uint32_t upload_cnt = 0;
        if (++upload_cnt <= 8) {
            LOGI("[VIDEO] Uploaded RGBA frame #%u to GL tex=%u (%dx%d, decoded=%u, fallback=%d)",
                 upload_cnt, vp->gl_tex_id, vp->out_w, vp->out_h, vp->frames_decoded, vp->using_fallback);
        }
    }
    rgba_unlock();
}

// ---------------------------------------------------------------------------
// BlueDoveMediaRender native plugin callbacks (called on Unity GL render thread)
// ---------------------------------------------------------------------------
static void video_render_event_cb(int event_id) {
    if (event_id < 7000) return;
    int rel = event_id - 7000;
    int id  = rel / 10;
    int op  = rel % 10;
    VitaVideoPlayer *vp = player_from_id(id);
    if (!vp) return;

    switch (op) {
        case 1: // Load
            do_load_player(vp);
            break;
        case 2: // SetWindowSize (called right after SetUnityTexture)
            vp->frame_dirty = 1;
            do_update_texture(vp);
            break;
        case 3: // UpdateVideoTexture (called every frame during PLAYING)
            do_update_texture(vp);
            break;
        case 4: // UnLoad
            stop_avplayer(vp);
            release_rgba_buf(vp);
            vp->status = VIDEO_STATE_NOT_READY;
            vp->load_done = 0;
            break;
        case 5: // Destroy
            stop_avplayer(vp);
            release_rgba_buf(vp);
            vp->status = VIDEO_STATE_NOT_READY;
            vp->load_done = 0;
            vp->in_use = 0;
            break;
        default:
            break;
    }
}

void video_vita_init_ndk(void) {
    LOGI("[VIDEO] BlueDoveMediaRender InitNDK()");
}

void *video_vita_get_render_event_func(void) {
    return (void *)&video_render_event_cb;
}

int video_vita_is_playing(void) {
    for (int i = 0; i < MAX_VIDEO_PLAYERS; i++) {
        if (g_players[i].in_use && g_players[i].status == VIDEO_STATE_PLAYING) {
            if (g_players[i].frames_decoded > 0) return 1;
            if (g_players[i].is_title_bg && g_players[i].using_fallback) return 1;
        }
    }
    return 0;
}

// ---------------------------------------------------------------------------
// EasyMovieTexture JNI implementation
// ---------------------------------------------------------------------------
jobject video_vita_create_obj(void) {
    for (int i = 0; i < MAX_VIDEO_PLAYERS; i++) {
        if (!g_players[i].in_use) {
            VitaVideoPlayer *vp = &g_players[i];
            // Preserve reusable rgba_buf across reloads to avoid heap churn
            uint8_t *old_buf = vp->rgba_buf;
            size_t   old_cap = vp->rgba_cap;
            memset(vp, 0, sizeof(*vp));
            vp->magic     = VIDEO_OBJ_MAGIC;
            vp->id        = i + 1;
            vp->in_use    = 1;
            vp->volume    = 1.0f;
            vp->avp       = 0;
            vp->audio_tid = -1;
            vp->fctx.fd   = -1;
            vp->out_w     = DEFAULT_OUT_W;
            vp->out_h     = DEFAULT_OUT_H;
            vp->rgba_buf  = old_buf;
            vp->rgba_cap  = old_cap;
            LOGI("[VIDEO] new EasyMovieTexture() -> slot id=%d (%p)", vp->id, (void *)vp);
            return (jobject)vp;
        }
    }
    LOGW("[VIDEO] All %d player slots in use; reusing slot 1", MAX_VIDEO_PLAYERS);
    return (jobject)&g_players[0];
}

int video_vita_is_player_obj(jobject obj) {
    return player_from_obj(obj) != NULL;
}

jint video_vita_init_native(jobject obj) {
    VitaVideoPlayer *vp = player_from_obj(obj);
    int id = vp ? vp->id : 1;
    LOGI("[VIDEO] InitNative(obj=%p) -> id=%d", obj, id);
    return (jint)id;
}

void video_vita_set_split_obb(jobject obj, int is_split, const char *obb_path) {
    (void)obj;
    if (is_split && obb_path && obb_path[0]) {
        LOGI("[VIDEO] SetSplitOBB(true, \"%s\")", obb_path);
    }
}

void video_vita_set_filename(jobject obj, const char *filename) {
    VitaVideoPlayer *vp = player_from_obj(obj);
    if (!vp) return;
    snprintf(vp->filename, sizeof(vp->filename), "%s", filename ? filename : "");
    vp->load_done = 0;
    vp->status = VIDEO_STATE_NOT_READY;
    LOGI("[VIDEO] NDK_SetFileName(id=%d, \"%s\")", vp->id, vp->filename);
}

void video_vita_set_not_ready(jobject obj) {
    VitaVideoPlayer *vp = player_from_obj(obj);
    if (!vp) return;
    if (!vp->load_done) {
        vp->status = VIDEO_STATE_NOT_READY;
    }
}

jboolean video_vita_load(jobject obj) {
    VitaVideoPlayer *vp = player_from_obj(obj);
    if (!vp) return JNI_FALSE;
    do_load_player(vp);
    return JNI_TRUE;
}

void video_vita_set_looping(jobject obj, int looping) {
    VitaVideoPlayer *vp = player_from_obj(obj);
    if (!vp) return;
    vp->looping = looping ? 1 : 0;
    if (avp_valid(vp->avp)) {
        sceAvPlayerSetLooping(vp->avp, vp->looping ? SCE_TRUE : SCE_FALSE);
    }
}

jint video_vita_get_width(jobject obj) {
    VitaVideoPlayer *vp = player_from_obj(obj);
    return vp ? (jint)vp->out_w : DEFAULT_OUT_W;
}

jint video_vita_get_height(jobject obj) {
    VitaVideoPlayer *vp = player_from_obj(obj);
    return vp ? (jint)vp->out_h : DEFAULT_OUT_H;
}

void video_vita_set_unity_texture(jobject obj, jint tex_id) {
    VitaVideoPlayer *vp = player_from_obj(obj);
    if (!vp) return;
    vp->gl_tex_id = (uint32_t)tex_id;
    vp->last_frame_ts = UINT64_MAX;
    vp->frame_dirty = 1;
    LOGI("[VIDEO] SetUnityTexture(id=%d, glTex=%u)", vp->id, vp->gl_tex_id);
}

void video_vita_set_window_size(jobject obj) {
    VitaVideoPlayer *vp = player_from_obj(obj);
    if (vp) vp->frame_dirty = 1;
}

jboolean video_vita_is_update_frame(jobject obj) {
    VitaVideoPlayer *vp = player_from_obj(obj);
    if (!vp) return JNI_FALSE;
    check_fallback_cutscene_end(vp);
    if (vp->status == VIDEO_STATE_PLAYING && (avp_valid(vp->avp) || vp->frame_dirty || !vp->first_frame_signaled)) {
        if (!vp->first_frame_signaled) {
            vp->first_frame_signaled = 1;
            vp->first_frame_us = sceKernelGetProcessTimeWide();
        }
        return JNI_TRUE;
    }
    return JNI_FALSE;
}

void video_vita_update_texture(jobject obj) {
    do_update_texture(player_from_obj(obj));
}

jint video_vita_get_status(jobject obj) {
    VitaVideoPlayer *vp = player_from_obj(obj);
    if (!vp) return VIDEO_STATE_NOT_READY;
    check_fallback_cutscene_end(vp);
    return (jint)vp->status;
}

jint video_vita_get_seek_pos(jobject obj) {
    VitaVideoPlayer *vp = player_from_obj(obj);
    if (!vp) return 0;
    check_fallback_cutscene_end(vp);
    if (avp_valid(vp->avp)) {
        uint64_t t = sceAvPlayerCurrentTime(vp->avp);
        if (t > 0) vp->pos_ms = (uint32_t)t;
    }
    return (jint)vp->pos_ms;
}

void video_vita_set_seek_pos(jobject obj, jint ms) {
    VitaVideoPlayer *vp = player_from_obj(obj);
    if (!vp) return;
    vp->pos_ms = (ms > 0) ? (uint32_t)ms : 0u;
    vp->last_frame_ts = UINT64_MAX;
    if (avp_valid(vp->avp)) {
        sceAvPlayerJumpToTime(vp->avp, (uint64_t)vp->pos_ms);
    }
}

void video_vita_play(jobject obj, jint ms) {
    VitaVideoPlayer *vp = player_from_obj(obj);
    if (!vp) return;
    LOGI("[VIDEO] Play(id=%d, ms=%d, avp=0x%08x, fallback=%d)", vp->id, (int)ms, (unsigned)vp->avp, vp->using_fallback);
    if (avp_valid(vp->avp)) {
        if (ms > 0) sceAvPlayerJumpToTime(vp->avp, (uint64_t)ms);
        sceAvPlayerStart(vp->avp);
    }
    vp->play_start_us = sceKernelGetProcessTimeWide();
    vp->status = VIDEO_STATE_PLAYING;
    vp->last_frame_ts = UINT64_MAX;
    vp->frame_dirty = 1;
    vp->first_frame_signaled = 0;
    vp->first_frame_us = 0;
}

void video_vita_pause(jobject obj) {
    VitaVideoPlayer *vp = player_from_obj(obj);
    if (!vp) return;
    if (avp_valid(vp->avp)) sceAvPlayerPause(vp->avp);
    if (vp->status == VIDEO_STATE_PLAYING) vp->status = VIDEO_STATE_PAUSED;
}

void video_vita_replay(jobject obj) {
    VitaVideoPlayer *vp = player_from_obj(obj);
    if (!vp) return;
    if (avp_valid(vp->avp)) sceAvPlayerResume(vp->avp);
    vp->status = VIDEO_STATE_PLAYING;
}

void video_vita_stop(jobject obj) {
    VitaVideoPlayer *vp = player_from_obj(obj);
    if (!vp) return;
    if (avp_valid(vp->avp)) sceAvPlayerStop(vp->avp);
    vp->status = VIDEO_STATE_STOPPED;
}

void video_vita_reset(jobject obj) {
    VitaVideoPlayer *vp = player_from_obj(obj);
    if (!vp) return;
    stop_avplayer(vp);
    vp->status = VIDEO_STATE_NOT_READY;
    vp->load_done = 0;
}

void video_vita_unload(jobject obj) {
    VitaVideoPlayer *vp = player_from_obj(obj);
    if (!vp) return;
    LOGI("[VIDEO] UnLoad(id=%d)", vp->id);
    stop_avplayer(vp);
    release_rgba_buf(vp);
    vp->status = VIDEO_STATE_NOT_READY;
    vp->load_done = 0;
}

void video_vita_destroy(jobject obj) {
    VitaVideoPlayer *vp = player_from_obj(obj);
    if (!vp) return;
    LOGI("[VIDEO] Destroy(id=%d)", vp->id);
    stop_avplayer(vp);
    release_rgba_buf(vp);
    vp->status = VIDEO_STATE_NOT_READY;
    vp->load_done = 0;
    vp->in_use = 0;
}

void video_vita_set_volume(jobject obj, float vol) {
    VitaVideoPlayer *vp = player_from_obj(obj);
    if (vp) vp->volume = vol;
}

jint video_vita_get_duration(jobject obj) {
    VitaVideoPlayer *vp = player_from_obj(obj);
    return vp ? (jint)vp->duration_ms : 0;
}

jint video_vita_get_seek_percent(jobject obj) {
    VitaVideoPlayer *vp = player_from_obj(obj);
    if (!vp || vp->duration_ms == 0) return 0;
    return (jint)((vp->pos_ms * 100u) / vp->duration_ms);
}

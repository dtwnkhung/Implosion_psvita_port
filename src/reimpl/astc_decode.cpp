#include "reimpl/astc_decode.h"

#include <algorithm>
#include <cassert>
#include <cstring>
#include <iterator>
#include <stdlib.h>
#include <string>
#include <vector>

namespace basisu {
template <typename T>
inline T clamp(T v, T lo, T hi) {
    return (v < lo) ? lo : ((v > hi) ? hi : v);
}
template <typename T>
struct vector : public std::vector<T> {
    using std::vector<T>::vector;
    uint32_t size_u32() const { return static_cast<uint32_t>(this->size()); }
};
} // namespace basisu

#define BASISU_NOTE_UNUSED(x) ((void)(x))
#define BASISU_DISABLE_ANDROID_ASTC_DECOMP 0
#define BASISU_ASTC_HELPERS_IMPLEMENTATION
#include "../../third_party/astc_decode/basisu_astc_helpers.h"

namespace {

struct AstcFmtEntry {
    uint8_t bw;
    uint8_t bh;
};

// Khronos GL_KHR_texture_compression_astc_ldr order: 0x93B0..0x93BD (linear), 0x93D0..0x93DD (sRGB)
static const AstcFmtEntry k_astc_fmts[14] = {
    {  4,  4 }, // +0x0: 4x4
    {  5,  4 }, // +0x1: 5x4
    {  5,  5 }, // +0x2: 5x5
    {  6,  5 }, // +0x3: 6x5
    {  6,  6 }, // +0x4: 6x6
    {  8,  5 }, // +0x5: 8x5
    {  8,  6 }, // +0x6: 8x6
    {  8,  8 }, // +0x7: 8x8
    { 10,  5 }, // +0x8: 10x5
    { 10,  6 }, // +0x9: 10x6
    { 10,  8 }, // +0xA: 10x8
    { 10, 10 }, // +0xB: 10x10
    { 12, 10 }, // +0xC: 12x10
    { 12, 12 }, // +0xD: 12x12
};

static int g_tables_inited = 0;

// Reusable 16-row streaming accumulator for general block sizes / NPOT downscaling (~136 KB max)
static uint16_t *g_ring_rgba = nullptr;
static uint8_t  *g_ring_cnt  = nullptr;
static int       g_ring_w_cap = 0;

static bool ensure_ring_capacity(int nw) {
    if (nw <= g_ring_w_cap && g_ring_rgba && g_ring_cnt) return true;
    int new_cap = (nw < 512) ? 512 : nw;
    uint16_t *nr = (uint16_t *)realloc(g_ring_rgba, (size_t)16u * (size_t)new_cap * 4u * sizeof(uint16_t));
    if (!nr) return false;
    g_ring_rgba = nr;
    uint8_t *nc = (uint8_t *)realloc(g_ring_cnt, (size_t)16u * (size_t)new_cap * sizeof(uint8_t));
    if (!nc) return false;
    g_ring_cnt = nc;
    g_ring_w_cap = new_cap;
    return true;
}

static inline bool is_solid_ldr_void_extent(const uint8_t *blk, uint8_t *r, uint8_t *g, uint8_t *b, uint8_t *a) {
    // Fast-path for canonical all-1s LDR void-extent block:
    // bits 0..8 = 0x1FC, bit 9 = 0 (LDR), bits 10..11 = 0b11, bits 12..63 = all 1s.
    if (blk[0] == 0xFCu && blk[1] == 0xFDu &&
        blk[2] == 0xFFu && blk[3] == 0xFFu &&
        blk[4] == 0xFFu && blk[5] == 0xFFu &&
        blk[6] == 0xFFu && blk[7] == 0xFFu) {
        *r = blk[9];
        *g = blk[11];
        *b = blk[13];
        *a = blk[15];
        return true;
    }
    return false;
}

static inline void decode_one_block(
    const uint8_t *blk, int bw, int bh,
    astc_helpers::decode_mode mode,
    astc_helpers::log_astc_block &scratch_blk,
    uint8_t *blk_rgba)
{
    if (!astc_helpers::unpack_block(blk, scratch_blk, (uint32_t)bw, (uint32_t)bh, false) ||
        !astc_helpers::decode_block(scratch_blk, blk_rgba, (uint32_t)bw, (uint32_t)bh, mode)) {
        const int n = bw * bh;
        for (int i = 0; i < n; i++) {
            blk_rgba[i * 4 + 0] = 0xFFu;
            blk_rgba[i * 4 + 1] = 0x00u;
            blk_rgba[i * 4 + 2] = 0xFFu;
            blk_rgba[i * 4 + 3] = 0xFFu;
        }
    }
}

static inline void emit_ring_row(int oy, int nw, int ring_stride, uint8_t *dst_rgba, int *alpha_seen) {
    int slot = oy & 15;
    uint16_t *rr = g_ring_rgba + (size_t)slot * (size_t)ring_stride * 4u;
    uint8_t  *rc = g_ring_cnt  + (size_t)slot * (size_t)ring_stride;
    uint8_t  *out = dst_rgba + (size_t)oy * (size_t)nw * 4u;

    for (int ox = 0; ox < nw; ox++) {
        uint32_t cnt = rc[ox];
        if (cnt == 1u) {
            out[ox * 4 + 0] = (uint8_t)rr[ox * 4 + 0];
            out[ox * 4 + 1] = (uint8_t)rr[ox * 4 + 1];
            out[ox * 4 + 2] = (uint8_t)rr[ox * 4 + 2];
            uint8_t a = (uint8_t)rr[ox * 4 + 3];
            out[ox * 4 + 3] = a;
            if (a < 252u) *alpha_seen = 1;
        } else if (cnt == 4u) {
            out[ox * 4 + 0] = (uint8_t)((rr[ox * 4 + 0] + 2u) >> 2);
            out[ox * 4 + 1] = (uint8_t)((rr[ox * 4 + 1] + 2u) >> 2);
            out[ox * 4 + 2] = (uint8_t)((rr[ox * 4 + 2] + 2u) >> 2);
            uint8_t a = (uint8_t)((rr[ox * 4 + 3] + 2u) >> 2);
            out[ox * 4 + 3] = a;
            if (a < 252u) *alpha_seen = 1;
        } else if (cnt == 16u) {
            out[ox * 4 + 0] = (uint8_t)((rr[ox * 4 + 0] + 8u) >> 4);
            out[ox * 4 + 1] = (uint8_t)((rr[ox * 4 + 1] + 8u) >> 4);
            out[ox * 4 + 2] = (uint8_t)((rr[ox * 4 + 2] + 8u) >> 4);
            uint8_t a = (uint8_t)((rr[ox * 4 + 3] + 8u) >> 4);
            out[ox * 4 + 3] = a;
            if (a < 252u) *alpha_seen = 1;
        } else if (cnt > 0u) {
            uint32_t half = cnt >> 1;
            out[ox * 4 + 0] = (uint8_t)((rr[ox * 4 + 0] + half) / cnt);
            out[ox * 4 + 1] = (uint8_t)((rr[ox * 4 + 1] + half) / cnt);
            out[ox * 4 + 2] = (uint8_t)((rr[ox * 4 + 2] + half) / cnt);
            uint8_t a = (uint8_t)((rr[ox * 4 + 3] + half) / cnt);
            out[ox * 4 + 3] = a;
            if (a < 252u) *alpha_seen = 1;
        } else {
            out[ox * 4 + 0] = 0u;
            out[ox * 4 + 1] = 0u;
            out[ox * 4 + 2] = 0u;
            out[ox * 4 + 3] = 255u;
        }
    }
    memset(rr, 0, (size_t)nw * 4u * sizeof(uint16_t));
    memset(rc, 0, (size_t)nw * sizeof(uint8_t));
}

} // namespace

extern "C" int astc_get_format_info(uint32_t gl_fmt, int *out_bw, int *out_bh, int *out_srgb) {
    int idx = -1;
    int srgb = 0;
    if (gl_fmt >= 0x93B0u && gl_fmt <= 0x93BDu) {
        idx = (int)(gl_fmt - 0x93B0u);
        srgb = 0;
    } else if (gl_fmt >= 0x93D0u && gl_fmt <= 0x93DDu) {
        idx = (int)(gl_fmt - 0x93D0u);
        srgb = 1;
    } else {
        return 0;
    }
    if (out_bw)   *out_bw = (int)k_astc_fmts[idx].bw;
    if (out_bh)   *out_bh = (int)k_astc_fmts[idx].bh;
    if (out_srgb) *out_srgb = srgb;
    return 1;
}

extern "C" void astc_decode_init(void) {
    if (!g_tables_inited) {
        astc_helpers::init_tables();
        g_tables_inited = 1;
    }
}

extern "C" int astc_decode_and_downscale(
    const uint8_t *src, size_t src_sz,
    int src_w, int src_h,
    int bw, int bh, int is_srgb,
    int shift,
    uint8_t *dst_rgba,
    int *out_nw, int *out_nh,
    int *out_has_alpha)
{
    if (!src || !dst_rgba || src_w <= 0 || src_h <= 0 || bw < 4 || bh < 4 || bw > 12 || bh > 12) {
        return 0;
    }
    if (shift < 0) shift = 0;
    if (shift > 3) shift = 3;

    const int blocks_x = (src_w + bw - 1) / bw;
    const int blocks_y = (src_h + bh - 1) / bh;
    const size_t need_bytes = (size_t)blocks_x * (size_t)blocks_y * 16u;
    if (src_sz < need_bytes) return 0;

    astc_decode_init();

    int nw = src_w >> shift; if (nw < 1) nw = 1;
    int nh = src_h >> shift; if (nh < 1) nh = 1;
    if (out_nw) *out_nw = nw;
    if (out_nh) *out_nh = nh;

    const astc_helpers::decode_mode mode = is_srgb ? astc_helpers::cDecodeModeSRGB8 : astc_helpers::cDecodeModeLDR8;
    astc_helpers::log_astc_block scratch_blk;
    uint8_t blk_rgba[12 * 12 * 4];
    int alpha_seen = 0;

    // Fast path 1: full resolution (shift == 0, including mip-skipped ASTC textures)
    if (shift == 0) {
        for (int by = 0; by < blocks_y; by++) {
            const int sy0 = by * bh;
            const int valid_h = ((src_h - sy0) < bh) ? (src_h - sy0) : bh;
            for (int bx = 0; bx < blocks_x; bx++) {
                const uint8_t *blk = src + ((size_t)by * (size_t)blocks_x + (size_t)bx) * 16u;
                const int sx0 = bx * bw;
                const int valid_w = ((src_w - sx0) < bw) ? (src_w - sx0) : bw;
                uint8_t sr, sg, sb, sa;
                if (is_solid_ldr_void_extent(blk, &sr, &sg, &sb, &sa)) {
                    if (sa < 252u) alpha_seen = 1;
                    uint32_t px = (uint32_t)sr | ((uint32_t)sg << 8) | ((uint32_t)sb << 16) | ((uint32_t)sa << 24);
                    for (int ty = 0; ty < valid_h; ty++) {
                        uint32_t *row = (uint32_t *)(dst_rgba + ((size_t)(sy0 + ty) * (size_t)src_w + (size_t)sx0) * 4u);
                        for (int tx = 0; tx < valid_w; tx++) row[tx] = px;
                    }
                    continue;
                }
                decode_one_block(blk, bw, bh, mode, scratch_blk, blk_rgba);
                for (int ty = 0; ty < valid_h; ty++) {
                    const uint8_t *srow = blk_rgba + (size_t)ty * (size_t)bw * 4u;
                    uint8_t *drow = dst_rgba + ((size_t)(sy0 + ty) * (size_t)src_w + (size_t)sx0) * 4u;
                    memcpy(drow, srow, (size_t)valid_w * 4u);
                    if (!alpha_seen) {
                        for (int tx = 0; tx < valid_w; tx++) {
                            if (srow[tx * 4 + 3] < 252u) { alpha_seen = 1; break; }
                        }
                    }
                }
            }
        }
        if (out_has_alpha) *out_has_alpha = alpha_seen;
        return 1;
    }

    // Fast path 2: 4x4 blocks downscaled by 4x (shift == 2 -> 1 pixel per block, e.g. 2048x2048 -> 512x512)
    if (shift == 2 && bw == 4 && bh == 4 && (src_w & 3) == 0 && (src_h & 3) == 0) {
        for (int by = 0; by < blocks_y; by++) {
            uint8_t *drow = dst_rgba + (size_t)by * (size_t)nw * 4u;
            for (int bx = 0; bx < blocks_x; bx++) {
                const uint8_t *blk = src + ((size_t)by * (size_t)blocks_x + (size_t)bx) * 16u;
                uint8_t sr, sg, sb, sa;
                if (is_solid_ldr_void_extent(blk, &sr, &sg, &sb, &sa)) {
                    drow[bx * 4 + 0] = sr;
                    drow[bx * 4 + 1] = sg;
                    drow[bx * 4 + 2] = sb;
                    drow[bx * 4 + 3] = sa;
                    if (sa < 252u) alpha_seen = 1;
                    continue;
                }
                decode_one_block(blk, 4, 4, mode, scratch_blk, blk_rgba);
                uint32_t r = 0, g = 0, b = 0, a = 0;
                for (int i = 0; i < 16; i++) {
                    r += blk_rgba[i * 4 + 0];
                    g += blk_rgba[i * 4 + 1];
                    b += blk_rgba[i * 4 + 2];
                    a += blk_rgba[i * 4 + 3];
                }
                uint8_t oa = (uint8_t)((a + 8u) >> 4);
                drow[bx * 4 + 0] = (uint8_t)((r + 8u) >> 4);
                drow[bx * 4 + 1] = (uint8_t)((g + 8u) >> 4);
                drow[bx * 4 + 2] = (uint8_t)((b + 8u) >> 4);
                drow[bx * 4 + 3] = oa;
                if (oa < 252u) alpha_seen = 1;
            }
        }
        if (out_has_alpha) *out_has_alpha = alpha_seen;
        return 1;
    }

    // Fast path 3: 4x4 blocks downscaled by 2x (shift == 1 -> 2x2 output pixels per block, e.g. 1024x1024 -> 512x512)
    if (shift == 1 && bw == 4 && bh == 4 && (src_w & 3) == 0 && (src_h & 3) == 0) {
        for (int by = 0; by < blocks_y; by++) {
            uint8_t *drow0 = dst_rgba + ((size_t)(by * 2 + 0) * (size_t)nw) * 4u;
            uint8_t *drow1 = dst_rgba + ((size_t)(by * 2 + 1) * (size_t)nw) * 4u;
            for (int bx = 0; bx < blocks_x; bx++) {
                const uint8_t *blk = src + ((size_t)by * (size_t)blocks_x + (size_t)bx) * 16u;
                uint8_t sr, sg, sb, sa;
                if (is_solid_ldr_void_extent(blk, &sr, &sg, &sb, &sa)) {
                    uint32_t px = (uint32_t)sr | ((uint32_t)sg << 8) | ((uint32_t)sb << 16) | ((uint32_t)sa << 24);
                    uint32_t *q0 = (uint32_t *)(drow0 + (size_t)bx * 8u);
                    uint32_t *q1 = (uint32_t *)(drow1 + (size_t)bx * 8u);
                    q0[0] = px; q0[1] = px;
                    q1[0] = px; q1[1] = px;
                    if (sa < 252u) alpha_seen = 1;
                    continue;
                }
                decode_one_block(blk, 4, 4, mode, scratch_blk, blk_rgba);
                for (int qy = 0; qy < 2; qy++) {
                    uint8_t *dr = (qy == 0 ? drow0 : drow1) + (size_t)bx * 8u;
                    const uint8_t *p0 = blk_rgba + (size_t)(qy * 2) * 16u;
                    const uint8_t *p1 = p0 + 16u;
                    for (int qx = 0; qx < 2; qx++) {
                        const uint8_t *a0 = p0 + (size_t)qx * 8u;
                        const uint8_t *a1 = p1 + (size_t)qx * 8u;
                        dr[qx * 4 + 0] = (uint8_t)((a0[0] + a0[4] + a1[0] + a1[4] + 2u) >> 2);
                        dr[qx * 4 + 1] = (uint8_t)((a0[1] + a0[5] + a1[1] + a1[5] + 2u) >> 2);
                        dr[qx * 4 + 2] = (uint8_t)((a0[2] + a0[6] + a1[2] + a1[6] + 2u) >> 2);
                        uint8_t oa     = (uint8_t)((a0[3] + a0[7] + a1[3] + a1[7] + 2u) >> 2);
                        dr[qx * 4 + 3] = oa;
                        if (oa < 252u) alpha_seen = 1;
                    }
                }
            }
        }
        if (out_has_alpha) *out_has_alpha = alpha_seen;
        return 1;
    }

    // General streaming 16-row ring accumulator for all other block sizes (6x6, 8x8, etc.) and NPOT dims
    if (!ensure_ring_capacity(nw)) return 0;
    const int ring_stride = g_ring_w_cap;
    memset(g_ring_rgba, 0, (size_t)16u * (size_t)ring_stride * 4u * sizeof(uint16_t));
    memset(g_ring_cnt,  0, (size_t)16u * (size_t)ring_stride * sizeof(uint8_t));

    int next_emit_oy = 0;
    for (int by = 0; by < blocks_y; by++) {
        const int sy0 = by * bh;
        const int valid_h = ((src_h - sy0) < bh) ? (src_h - sy0) : bh;
        for (int bx = 0; bx < blocks_x; bx++) {
            const uint8_t *blk = src + ((size_t)by * (size_t)blocks_x + (size_t)bx) * 16u;
            const int sx0 = bx * bw;
            const int valid_w = ((src_w - sx0) < bw) ? (src_w - sx0) : bw;

            uint8_t sr, sg, sb, sa;
            if (is_solid_ldr_void_extent(blk, &sr, &sg, &sb, &sa)) {
                for (int ty = 0; ty < valid_h; ty++) {
                    int oy = (sy0 + ty) >> shift;
                    if (oy >= nh) oy = nh - 1;
                    int slot = oy & 15;
                    uint16_t *rr = g_ring_rgba + (size_t)slot * (size_t)ring_stride * 4u;
                    uint8_t  *rc = g_ring_cnt  + (size_t)slot * (size_t)ring_stride;
                    for (int tx = 0; tx < valid_w; tx++) {
                        int ox = (sx0 + tx) >> shift;
                        if (ox >= nw) ox = nw - 1;
                        rr[ox * 4 + 0] += sr;
                        rr[ox * 4 + 1] += sg;
                        rr[ox * 4 + 2] += sb;
                        rr[ox * 4 + 3] += sa;
                        rc[ox]++;
                    }
                }
                continue;
            }

            decode_one_block(blk, bw, bh, mode, scratch_blk, blk_rgba);
            for (int ty = 0; ty < valid_h; ty++) {
                int oy = (sy0 + ty) >> shift;
                if (oy >= nh) oy = nh - 1;
                int slot = oy & 15;
                uint16_t *rr = g_ring_rgba + (size_t)slot * (size_t)ring_stride * 4u;
                uint8_t  *rc = g_ring_cnt  + (size_t)slot * (size_t)ring_stride;
                const uint8_t *srow = blk_rgba + (size_t)ty * (size_t)bw * 4u;
                for (int tx = 0; tx < valid_w; tx++) {
                    int ox = (sx0 + tx) >> shift;
                    if (ox >= nw) ox = nw - 1;
                    const uint8_t *px = srow + (size_t)tx * 4u;
                    rr[ox * 4 + 0] += px[0];
                    rr[ox * 4 + 1] += px[1];
                    rr[ox * 4 + 2] += px[2];
                    rr[ox * 4 + 3] += px[3];
                    rc[ox]++;
                }
            }
        }

        int done_oy = ((by + 1) * bh) >> shift;
        if (done_oy >= nh) done_oy = nh - 1; // keep last row until loop ends in case NPOT tail shares it
        while (next_emit_oy < done_oy) {
            emit_ring_row(next_emit_oy, nw, ring_stride, dst_rgba, &alpha_seen);
            next_emit_oy++;
        }
    }
    while (next_emit_oy < nh) {
        emit_ring_row(next_emit_oy, nw, ring_stride, dst_rgba, &alpha_seen);
        next_emit_oy++;
    }

    if (out_has_alpha) *out_has_alpha = alpha_seen;
    return 1;
}

extern "C" void astc_pack_rgba_to_rgb565(const uint8_t *rgba, uint16_t *rgb565, int w, int h) {
    if (!rgba || !rgb565 || w <= 0 || h <= 0) return;
    // Zero-mean 4x4 Bayer dithering offsets for 5-bit (-3..+4) and 6-bit (-2..+1) channels.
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
    for (int y = 0; y < h; y++) {
        const int8_t *row_rb = bayer_rb[y & 3];
        const int8_t *row_g  = bayer_g[y & 3];
        size_t base = (size_t)y * (size_t)w;
        for (int x = 0; x < w; x++) {
            size_t i = base + (size_t)x;
            int r0 = (int)rgba[i * 4u + 0u];
            int g0 = (int)rgba[i * 4u + 1u];
            int b0 = (int)rgba[i * 4u + 2u];
            int maxc = r0 > g0 ? (r0 > b0 ? r0 : b0) : (g0 > b0 ? g0 : b0);
            int minc = r0 < g0 ? (r0 < b0 ? r0 : b0) : (g0 < b0 ? g0 : b0);
            if (maxc <= 5) {
                rgb565[i] = 0u;
                continue;
            }
            int drb = row_rb[x & 3];
            if (maxc < 24 && (maxc - minc) <= 4) {
                int lum = (r0 + g0 * 2 + b0 + 2) >> 2;
                int q = lum + drb;
                q = (q < 0) ? 0 : (q > 255 ? 255 : q);
                int q5 = q & 0xF8;
                rgb565[i] = (uint16_t)(((uint16_t)q5 << 8) | ((uint16_t)q5 << 3) | (uint16_t)(q5 >> 3));
                continue;
            }
            int dg  = row_g[x & 3];
            int r = r0 + drb;
            int g = g0 + dg;
            int b = b0 + drb;
            r = (r < 0) ? 0 : (r > 255 ? 255 : r);
            g = (g < 0) ? 0 : (g > 255 ? 255 : g);
            b = (b < 0) ? 0 : (b > 255 ? 255 : b);
            rgb565[i] = (uint16_t)(((uint16_t)(r & 0xF8) << 8) | ((uint16_t)(g & 0xFC) << 3) | (uint16_t)(b >> 3));
        }
    }
}

extern "C" void stb_compress_dxt_block(unsigned char *dest,
                                       const unsigned char *src_rgba_four_bytes_per_pixel,
                                       int alpha, int mode);

extern "C" void astc_pack_rgba_to_dxt(const uint8_t *rgba, uint8_t *dst_dxt, int w, int h, int is_dxt5) {
    if (!rgba || !dst_dxt || w < 4 || h < 4 || (w & 3) != 0 || (h & 3) != 0) return;
    const size_t row_stride = (size_t)w * 4u;
    const size_t blk_out_sz = is_dxt5 ? 16u : 8u;
    uint8_t blk[64];
    uint8_t *out = dst_dxt;
    for (int by = 0; by < h; by += 4) {
        const uint8_t *r0 = rgba + (size_t)by * row_stride;
        for (int bx = 0; bx < w; bx += 4) {
            const uint8_t *p = r0 + (size_t)bx * 4u;
            memcpy(blk +  0, p,                  16u);
            memcpy(blk + 16, p + row_stride,     16u);
            memcpy(blk + 32, p + row_stride * 2, 16u);
            memcpy(blk + 48, p + row_stride * 3, 16u);
            if (!is_dxt5) {
                // stb_dxt v1.09 requires constant alpha when alpha=0 for fast solid-block check
                for (int i = 3; i < 64; i += 4) blk[i] = 255u;
            }
            stb_compress_dxt_block(out, blk, is_dxt5 ? 1 : 0, 0 /* STB_DXT_NORMAL */);
            out += blk_out_sz;
        }
    }
}

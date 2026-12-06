#pragma once

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// Returns 1 if gl_fmt is a supported Khronos ASTC LDR format (0x93B0..0x93BD or 0x93D0..0x93DD)
// and fills block dimensions and sRGB flag; returns 0 otherwise.
int astc_get_format_info(uint32_t gl_fmt, int *out_bw, int *out_bh, int *out_srgb);

// Idempotently initializes ASTC dequantization tables.
void astc_decode_init(void);

// Decodes an ASTC LDR 2D image and downscales by 2^shift in a single streaming pass
// (no full-resolution intermediate RGBA buffer). dst_rgba must hold
// max(1, src_w >> shift) * max(1, src_h >> shift) * 4 bytes.
// Returns 1 on success, 0 on invalid arguments/truncated input.
int astc_decode_and_downscale(
    const uint8_t *src, size_t src_sz,
    int src_w, int src_h,
    int bw, int bh, int is_srgb,
    int shift,
    uint8_t *dst_rgba,
    int *out_nw, int *out_nh,
    int *out_has_alpha);

// Packs RGBA8888 into RGB565 with 4x4 ordered Bayer dithering to prevent 16-bit banding
// (safe in-place when (const void *)rgb565 == (const void *)rgba).
void astc_pack_rgba_to_rgb565(const uint8_t *rgba, uint16_t *rgb565, int w, int h);

// Packs RGBA8888 (w and h must be multiples of 4) into linear BC1/DXT1 (is_dxt5 == 0,
// 8 B/block) or BC3/DXT5 (is_dxt5 != 0, 16 B/block) for SGX543 hardware decompression.
// Mathematically safe in-place when dst_dxt == rgba.
void astc_pack_rgba_to_dxt(const uint8_t *rgba, uint8_t *dst_dxt, int w, int h, int is_dxt5);

#ifdef __cplusplus
}
#endif

// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP
// Portable PS4 video quality filters (header-only so host unit tests can
// verify exact pixel math without the OpenOrbis SDK):
//   - Bilinear H+V NV12 chroma upsampling (eliminates 2x2 blocky chroma edges)
//   - Halo-free 5-tap contrast-adaptive luma sharpening (CAS-lite)
//   - Single-pass bilinear 2:3 scaling for 720p -> 1080p (zero WC scanout readback)
#pragma once

#include <algorithm>
#include <cstdint>
#include <cstring>

#if defined(__SSE2__)
#include <emmintrin.h>
#endif

namespace xc::display::ps4 {

// Y factor, V->R, U->G, V->G, U->B, black level (1/256 fixed point).
struct ColorFactors {
    int y, rv, gu, gv, bu, bias;
};

constexpr ColorFactors kColorSets[4] = {
    {298, 459, -55, -137, 541, 16},  // BT.709 limited range
    {298, 409, -100, -208, 516, 16}, // BT.601 limited range
    {256, 403, -48, -120, 475, 0},   // BT.709 full range
    {256, 359, -88, -183, 454, 0},   // BT.601 full range
};

#if defined(__SSE2__)

struct ColorK {
    __m128i y_bias, k_y_r, k_y_b, k_y_gu, k_gv_0;
};

inline ColorK makeColorK(int set) {
    const ColorFactors& f = kColorSets[(set >= 0 && set < 4) ? set : 0];
    ColorK k;
    k.y_bias = _mm_set1_epi16(static_cast<short>(f.bias));
    k.k_y_r = _mm_set1_epi32((f.rv << 16) | (f.y & 0xFFFF));
    k.k_y_b = _mm_set1_epi32((f.bu << 16) | (f.y & 0xFFFF));
    k.k_y_gu = _mm_set1_epi32(((f.gu & 0xFFFF) << 16) | (f.y & 0xFFFF));
    k.k_gv_0 = _mm_set1_epi32(f.gv & 0xFFFF);
    return k;
}

// 8-pixel 16-bit SSE2 YUV -> A8B8G8R8 converter.
static inline void colorRgbEight(const ColorK& k, __m128i y16, __m128i u16, __m128i v16,
                                 __m128i& p_lo, __m128i& p_hi) {
    const __m128i uv_bias = _mm_set1_epi16(128);
    const __m128i zero16 = _mm_setzero_si128();
    const __m128i round = _mm_set1_epi32(128);
    const __m128i alpha = _mm_set1_epi16(static_cast<short>(0xFF00));

    __m128i c = _mm_max_epi16(_mm_sub_epi16(y16, k.y_bias), zero16);
    __m128i d = _mm_sub_epi16(u16, uv_bias);
    __m128i e = _mm_sub_epi16(v16, uv_bias);

    __m128i ce_lo = _mm_unpacklo_epi16(c, e);
    __m128i ce_hi = _mm_unpackhi_epi16(c, e);
    __m128i cd_lo = _mm_unpacklo_epi16(c, d);
    __m128i cd_hi = _mm_unpackhi_epi16(c, d);
    __m128i e0_lo = _mm_unpacklo_epi16(e, zero16);
    __m128i e0_hi = _mm_unpackhi_epi16(e, zero16);

    __m128i r_lo = _mm_srai_epi32(_mm_add_epi32(_mm_madd_epi16(ce_lo, k.k_y_r), round), 8);
    __m128i r_hi = _mm_srai_epi32(_mm_add_epi32(_mm_madd_epi16(ce_hi, k.k_y_r), round), 8);

    __m128i g_lo = _mm_srai_epi32(_mm_add_epi32(_mm_add_epi32(_mm_madd_epi16(cd_lo, k.k_y_gu),
                                                              _mm_madd_epi16(e0_lo, k.k_gv_0)), round), 8);
    __m128i g_hi = _mm_srai_epi32(_mm_add_epi32(_mm_add_epi32(_mm_madd_epi16(cd_hi, k.k_y_gu),
                                                              _mm_madd_epi16(e0_hi, k.k_gv_0)), round), 8);

    __m128i b_lo = _mm_srai_epi32(_mm_add_epi32(_mm_madd_epi16(cd_lo, k.k_y_b), round), 8);
    __m128i b_hi = _mm_srai_epi32(_mm_add_epi32(_mm_madd_epi16(cd_hi, k.k_y_b), round), 8);

    __m128i r16 = _mm_packs_epi32(r_lo, r_hi);
    __m128i g16 = _mm_packs_epi32(g_lo, g_hi);
    __m128i b16 = _mm_packs_epi32(b_lo, b_hi);

    __m128i r8 = _mm_packus_epi16(r16, r16);
    __m128i g8 = _mm_packus_epi16(g16, g16);
    __m128i b8 = _mm_packus_epi16(b16, b16);

    __m128i rg = _mm_unpacklo_epi8(r8, g8);
    __m128i ba = _mm_or_si128(_mm_unpacklo_epi8(b8, zero16), alpha);
    p_lo = _mm_unpacklo_epi16(rg, ba);
    p_hi = _mm_unpackhi_epi16(rg, ba);
}

// Bilinear H+V NV12 chroma upsampling for 8 pixels starting at even `x`.
// `uvCur` is the nearest chroma row; `uvNbr` is the adjacent chroma row
// (above for even luma rows, below for odd luma rows), already clamped.
static inline void unpackNv12UvBilinearEight(const uint8_t* uvCur, const uint8_t* uvNbr,
                                            int x, int width, __m128i& u16, __m128i& v16) {
    const __m128i cur = _mm_loadl_epi64(reinterpret_cast<const __m128i*>(uvCur + x));
    const __m128i nbr = _mm_loadl_epi64(reinterpret_cast<const __m128i*>(uvNbr + x));
    // Vertical 3:1 blend: (3*cur + nbr + 2) / 4
    const __m128i vCur = _mm_avg_epu8(cur, _mm_avg_epu8(cur, nbr));

    __m128i curNext;
    __m128i nbrNext;
    if (x + 8 < width) {
        curNext = _mm_loadl_epi64(reinterpret_cast<const __m128i*>(uvCur + x + 2));
        nbrNext = _mm_loadl_epi64(reinterpret_cast<const __m128i*>(uvNbr + x + 2));
    } else {
        // Last 8-pixel block: duplicate final UV pair [p1, p2, p3, p3] without OOB read.
        curNext = _mm_shufflelo_epi16(cur, _MM_SHUFFLE(3, 3, 2, 1));
        nbrNext = _mm_shufflelo_epi16(nbr, _MM_SHUFFLE(3, 3, 2, 1));
    }
    const __m128i vNext = _mm_avg_epu8(curNext, _mm_avg_epu8(curNext, nbrNext));
    // Horizontal midpoint for odd luma pixels.
    const __m128i vOdd = _mm_avg_epu8(vCur, vNext);
    // Interleave 4 even pairs and 4 odd pairs into 8 pixel UV pairs.
    const __m128i uvInter = _mm_unpacklo_epi16(vCur, vOdd);
    u16 = _mm_and_si128(uvInter, _mm_set1_epi16(0x00FF));
    v16 = _mm_srli_epi16(uvInter, 8);
}

// Halo-free 5-tap contrast-adaptive luma sharpening (CAS-lite).
// `sharp` is in [0, 256]; 0 bypasses sharpening entirely.
static inline __m128i sharpenLumaEight(const uint8_t* yPrev, const uint8_t* yCur, const uint8_t* yNext,
                                       int x, int width, int sharp) {
    const __m128i zero = _mm_setzero_si128();
    const __m128i cBytes = _mm_loadl_epi64(reinterpret_cast<const __m128i*>(yCur + x));
    const __m128i c16 = _mm_unpacklo_epi8(cBytes, zero);
    if (sharp <= 0) return c16;

    const __m128i uBytes = _mm_loadl_epi64(reinterpret_cast<const __m128i*>(yPrev + x));
    const __m128i dBytes = _mm_loadl_epi64(reinterpret_cast<const __m128i*>(yNext + x));
    __m128i lBytes;
    if (x > 0) {
        lBytes = _mm_loadl_epi64(reinterpret_cast<const __m128i*>(yCur + x - 1));
    } else {
        const __m128i maskFirst = _mm_setr_epi8(-1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0);
        lBytes = _mm_or_si128(_mm_slli_si128(cBytes, 1), _mm_and_si128(cBytes, maskFirst));
    }
    __m128i rBytes;
    if (x + 8 < width) {
        rBytes = _mm_loadl_epi64(reinterpret_cast<const __m128i*>(yCur + x + 1));
    } else {
        const __m128i maskLast = _mm_setr_epi8(0, 0, 0, 0, 0, 0, 0, -1, 0, 0, 0, 0, 0, 0, 0, 0);
        rBytes = _mm_or_si128(_mm_srli_si128(cBytes, 1), _mm_and_si128(cBytes, maskLast));
    }

    const __m128i u16 = _mm_unpacklo_epi8(uBytes, zero);
    const __m128i d16 = _mm_unpacklo_epi8(dBytes, zero);
    const __m128i l16 = _mm_unpacklo_epi8(lBytes, zero);
    const __m128i r16 = _mm_unpacklo_epi8(rBytes, zero);

    const __m128i sum4 = _mm_add_epi16(_mm_add_epi16(l16, r16), _mm_add_epi16(u16, d16));
    const __m128i avg = _mm_srli_epi16(_mm_add_epi16(sum4, _mm_set1_epi16(2)), 2);
    const __m128i detail = _mm_sub_epi16(c16, avg);

    // Gain <= 96 so |detail * gain| <= 255 * 96 = 24480 (zero signed int16 overflow).
    const int gain = (std::clamp(sharp, 0, 256) * 3) / 8;
    const __m128i delta = _mm_srai_epi16(_mm_mullo_epi16(detail, _mm_set1_epi16(static_cast<short>(gain))), 6);
    const __m128i cand = _mm_add_epi16(c16, delta);

    const __m128i nMin = _mm_min_epi16(c16, _mm_min_epi16(_mm_min_epi16(l16, r16), _mm_min_epi16(u16, d16)));
    const __m128i nMax = _mm_max_epi16(c16, _mm_max_epi16(_mm_max_epi16(l16, r16), _mm_max_epi16(u16, d16)));
    const __m128i haloMargin = _mm_set1_epi16(12);
    const __m128i loBound = _mm_max_epi16(zero, _mm_sub_epi16(nMin, haloMargin));
    const __m128i hiBound = _mm_min_epi16(_mm_set1_epi16(255), _mm_add_epi16(nMax, haloMargin));

    return _mm_min_epi16(hiBound, _mm_max_epi16(loBound, cand));
}

// Single-pass horizontal bilinear 2:3 scaler (8 A8B8G8R8 source -> 12 dest pixels).
// Preserves alpha = 0xFF and avoids duplicating pixels like nearest-neighbor shuffleScale32.
static inline void scale32BilinearPixels(__m128i p_lo, __m128i p_hi,
                                         __m128i& out0, __m128i& out1, __m128i& out2) {
    const __m128i p1233 = _mm_shuffle_epi32(p_lo, _MM_SHUFFLE(3, 3, 2, 1));
    const __m128i p5677 = _mm_shuffle_epi32(p_hi, _MM_SHUFFLE(3, 3, 2, 1));
    const __m128i midLo = _mm_avg_epu8(p_lo, p1233);  // [p01, p12, p23, p3]
    const __m128i midHi = _mm_avg_epu8(p_hi, p5677);  // [p45, p56, p67, p7]

    // out0 = [p0, p01, p1, p2]
    const __m128i pair0 = _mm_unpacklo_epi32(p_lo, midLo);            // [p0, p01, p1, p12]
    const __m128i p1_2 = _mm_shuffle_epi32(p_lo, _MM_SHUFFLE(2, 1, 2, 1));
    out0 = _mm_unpacklo_epi64(pair0, p1_2);

    // out1 = [p23, p3, p4, p45]
    const __m128i p23_3 = _mm_shuffle_epi32(midLo, _MM_SHUFFLE(3, 2, 3, 2));
    const __m128i p4_45 = _mm_unpacklo_epi32(p_hi, midHi);
    out1 = _mm_unpacklo_epi64(p23_3, p4_45);

    // out2 = [p5, p6, p67, p7]
    const __m128i p5_6 = _mm_shuffle_epi32(p_hi, _MM_SHUFFLE(2, 1, 2, 1));
    const __m128i p67_7 = _mm_shuffle_epi32(midHi, _MM_SHUFFLE(3, 2, 3, 2));
    out2 = _mm_unpacklo_epi64(p5_6, p67_7);
}

template <bool NonTemporal>
static inline void store128(uint32_t* dst, __m128i val) {
    if constexpr (NonTemporal) {
        _mm_stream_si128(reinterpret_cast<__m128i*>(dst), val);
    } else {
        _mm_storeu_si128(reinterpret_cast<__m128i*>(dst), val);
    }
}

template <bool NonTemporal = true>
static inline void convertNv12Row1080(const ColorK& k,
                                      const uint8_t* y, const uint8_t* uv,
                                      int strideY, int strideUV,
                                      int dy, int sharp,
                                      uint32_t* dstRow) {
    constexpr int kW = 1920;
    constexpr int kH = 1080;
    constexpr int kUvH = kH / 2;
    const uint8_t* yPrev = y + std::max(0, dy - 1) * strideY;
    const uint8_t* yCur = y + dy * strideY;
    const uint8_t* yNext = y + std::min(kH - 1, dy + 1) * strideY;

    const int uvIdx = dy >> 1;
    const int uvNbrIdx = (dy & 1) ? std::min(kUvH - 1, uvIdx + 1) : std::max(0, uvIdx - 1);
    const uint8_t* uvCur = uv + uvIdx * strideUV;
    const uint8_t* uvNbr = uv + uvNbrIdx * strideUV;

    for (int x = 0; x < kW; x += 8) {
        const __m128i y16 = sharpenLumaEight(yPrev, yCur, yNext, x, kW, sharp);
        __m128i u16, v16, p_lo, p_hi;
        unpackNv12UvBilinearEight(uvCur, uvNbr, x, kW, u16, v16);
        colorRgbEight(k, y16, u16, v16, p_lo, p_hi);
        store128<NonTemporal>(dstRow + x, p_lo);
        store128<NonTemporal>(dstRow + x + 4, p_hi);
    }
}

template <bool NonTemporal = true>
static inline void convertNv12SingleRow720to1080(const ColorK& k,
                                                const uint8_t* y, const uint8_t* uv,
                                                int strideY, int strideUV,
                                                int sy, int sharp,
                                                uint32_t* dstRow) {
    constexpr int kW = 1280;
    constexpr int kH = 720;
    constexpr int kUvH = kH / 2;
    const uint8_t* yPrev = y + std::max(0, sy - 1) * strideY;
    const uint8_t* yCur = y + sy * strideY;
    const uint8_t* yNext = y + std::min(kH - 1, sy + 1) * strideY;

    const int uvIdx = sy >> 1;
    const int uvNbrIdx = (sy & 1) ? std::min(kUvH - 1, uvIdx + 1) : std::max(0, uvIdx - 1);
    const uint8_t* uvCur = uv + uvIdx * strideUV;
    const uint8_t* uvNbr = uv + uvNbrIdx * strideUV;

    int dx = 0;
    for (int sx = 0; sx < kW; sx += 8, dx += 12) {
        const __m128i y16 = sharpenLumaEight(yPrev, yCur, yNext, sx, kW, sharp);
        __m128i u16, v16, p_lo, p_hi, out0, out1, out2;
        unpackNv12UvBilinearEight(uvCur, uvNbr, sx, kW, u16, v16);
        colorRgbEight(k, y16, u16, v16, p_lo, p_hi);
        scale32BilinearPixels(p_lo, p_hi, out0, out1, out2);
        store128<NonTemporal>(dstRow + dx, out0);
        store128<NonTemporal>(dstRow + dx + 4, out1);
        store128<NonTemporal>(dstRow + dx + 8, out2);
    }
}

// Converts two consecutive 720p source rows (sy0, sy1) and streams three 1080p
// output rows (sy0, avg(sy0, sy1), sy1) purely from registers (zero WC readback).
template <bool NonTemporal = true>
static inline void convertNv12TripleRow720to1080(const ColorK& k,
                                                 const uint8_t* y, const uint8_t* uv,
                                                 int strideY, int strideUV,
                                                 int sy0, int sy1, int sharp,
                                                 uint32_t* dstRow0, uint32_t* dstRow1, uint32_t* dstRow2) {
    constexpr int kW = 1280;
    constexpr int kH = 720;
    constexpr int kUvH = kH / 2;

    const uint8_t* y0Prev = y + std::max(0, sy0 - 1) * strideY;
    const uint8_t* y0Cur = y + sy0 * strideY;
    const uint8_t* y0Next = y + std::min(kH - 1, sy0 + 1) * strideY;
    const int uv0Idx = sy0 >> 1;
    const int uv0NbrIdx = (sy0 & 1) ? std::min(kUvH - 1, uv0Idx + 1) : std::max(0, uv0Idx - 1);
    const uint8_t* uv0Cur = uv + uv0Idx * strideUV;
    const uint8_t* uv0Nbr = uv + uv0NbrIdx * strideUV;

    const uint8_t* y1Prev = y + std::max(0, sy1 - 1) * strideY;
    const uint8_t* y1Cur = y + sy1 * strideY;
    const uint8_t* y1Next = y + std::min(kH - 1, sy1 + 1) * strideY;
    const int uv1Idx = sy1 >> 1;
    const int uv1NbrIdx = (sy1 & 1) ? std::min(kUvH - 1, uv1Idx + 1) : std::max(0, uv1Idx - 1);
    const uint8_t* uv1Cur = uv + uv1Idx * strideUV;
    const uint8_t* uv1Nbr = uv + uv1NbrIdx * strideUV;

    int dx = 0;
    for (int sx = 0; sx < kW; sx += 8, dx += 12) {
        const __m128i yA16 = sharpenLumaEight(y0Prev, y0Cur, y0Next, sx, kW, sharp);
        __m128i uA16, vA16, pALo, pAHi, a0, a1, a2;
        unpackNv12UvBilinearEight(uv0Cur, uv0Nbr, sx, kW, uA16, vA16);
        colorRgbEight(k, yA16, uA16, vA16, pALo, pAHi);
        scale32BilinearPixels(pALo, pAHi, a0, a1, a2);

        const __m128i yB16 = sharpenLumaEight(y1Prev, y1Cur, y1Next, sx, kW, sharp);
        __m128i uB16, vB16, pBLo, pBHi, b0, b1, b2;
        unpackNv12UvBilinearEight(uv1Cur, uv1Nbr, sx, kW, uB16, vB16);
        colorRgbEight(k, yB16, uB16, vB16, pBLo, pBHi);
        scale32BilinearPixels(pBLo, pBHi, b0, b1, b2);

        const __m128i m0 = _mm_avg_epu8(a0, b0);
        const __m128i m1 = _mm_avg_epu8(a1, b1);
        const __m128i m2 = _mm_avg_epu8(a2, b2);

        store128<NonTemporal>(dstRow0 + dx, a0);
        store128<NonTemporal>(dstRow0 + dx + 4, a1);
        store128<NonTemporal>(dstRow0 + dx + 8, a2);
        store128<NonTemporal>(dstRow1 + dx, m0);
        store128<NonTemporal>(dstRow1 + dx + 4, m1);
        store128<NonTemporal>(dstRow1 + dx + 8, m2);
        store128<NonTemporal>(dstRow2 + dx, b0);
        store128<NonTemporal>(dstRow2 + dx + 4, b1);
        store128<NonTemporal>(dstRow2 + dx + 8, b2);
    }
}

#endif  // __SSE2__

}  // namespace xc::display::ps4

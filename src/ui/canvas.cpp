// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP
#include <cstdint>
#include "ui/canvas.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#if defined(__ARM_NEON)
#include <arm_neon.h>
#endif

namespace xc::ui {

namespace {

inline int floorDiv(int a, int b) {
    int q = a / b;
    int r = a % b;
    if (r < 0) --q;
    return q;
}

constexpr float kPi = 3.14159265f;

Rect intersect(Rect a, Rect b) {
    int x0 = std::max(a.x, b.x), y0 = std::max(a.y, b.y);
    int x1 = std::min(a.x + a.w, b.x + b.w), y1 = std::min(a.y + a.h, b.y + b.h);
    return {x0, y0, std::max(0, x1 - x0), std::max(0, y1 - y0)};
}

inline uint32_t lerp8(uint32_t a, uint32_t b, uint32_t t /*0..255*/) { return a + (((b - a) * t + 128) >> 8); }

// Exact rounded division by 255 for v in [0, 65025] with zero integer division instruction.
inline uint32_t div255(uint32_t v) {
    const uint32_t t = v + 128u;
    return (t + (t >> 8)) >> 8;
}

inline uint32_t clampCoverage(float v) {
    if (v <= 0) return 0;
    if (v >= 1) return 255;
    return static_cast<uint32_t>(v * 255.0f + 0.5f);
}

constexpr int kMaxLutRadius = 32;

// Fast precomputed table for corner coverage: s_cornerLut.get(radius, ix, iy)
struct CornerCoverageLut {
    uint8_t table[kMaxLutRadius + 1][kMaxLutRadius * kMaxLutRadius];

    void init() {
        for (int r = 1; r <= kMaxLutRadius; ++r) {
            for (int iy = 0; iy < r; ++iy) {
                for (int ix = 0; ix < r; ++ix) {
                    float dx = ix + 0.5f;
                    float dy = iy + 0.5f;
                    float d = std::sqrt(dx * dx + dy * dy);
                    float v = r + 0.5f - d;
                    uint8_t cov = v <= 0.0f ? 0 : v >= 1.0f ? 255 : static_cast<uint8_t>(v * 255.0f + 0.5f);
                    table[r][iy * r + ix] = cov;
                }
            }
        }
    }

    uint32_t get(int radius, int ix, int iy) const {
        return table[radius][iy * radius + ix];
    }
};

static CornerCoverageLut s_cornerLut;
static bool s_lutInit = [] { s_cornerLut.init(); return true; }();

inline void blendPixelScalar(uint32_t& dst, Color src, uint32_t a) {
    if (a == 0) return;
    if (a >= 255) {
        dst = src | 0xFF000000u;
        return;
    }
    uint32_t d = dst;
    uint32_t dstA = d >> 24;
    if (dstA == 0) {
        dst = (a << 24) | (src & 0x00FFFFFFu);
        return;
    }
    uint32_t inv = 255 - a;
    if (dstA == 255) {
        uint32_t rb = (((src & 0x00FF00FFu) * a + (d & 0x00FF00FFu) * inv + 0x00800080u) >> 8) & 0x00FF00FFu;
        uint32_t g = (((src & 0x0000FF00u) * a + (d & 0x0000FF00u) * inv + 0x00008000u) >> 8) & 0x0000FF00u;
        dst = 0xFF000000u | rb | g;
        return;
    }
    uint32_t outA = a + ((dstA * inv + 127) >> 8);
    if (outA == 0) { dst = 0; return; }
    uint32_t dstWeight = (dstA * inv + 127) >> 8;
    uint32_t r = ((src & 0xFFu) * a + (d & 0xFFu) * dstWeight) / outA;
    uint32_t g = (((src >> 8) & 0xFFu) * a + ((d >> 8) & 0xFFu) * dstWeight) / outA;
    uint32_t b = (((src >> 16) & 0xFFu) * a + (((d >> 16) & 0xFFu) * dstWeight)) / outA;
    dst = (outA << 24) | ((b & 0xFFu) << 16) | ((g & 0xFFu) << 8) | (r & 0xFFu);
}

inline void blendSpanConstAlpha(uint32_t* __restrict__ row, int count, Color c, uint32_t a) {
    if (count <= 0 || a == 0) return;
    if (a >= 255) {
        std::fill_n(row, count, c | 0xFF000000u);
        return;
    }
    const uint32_t inv = 255u - a;
    int i = 0;
#if defined(__ARM_NEON)
    const uint16x8_t vSr = vdupq_n_u16(static_cast<uint16_t>((c & 0xFFu) * a + 128u));
    const uint16x8_t vSg = vdupq_n_u16(static_cast<uint16_t>(((c >> 8) & 0xFFu) * a + 128u));
    const uint16x8_t vSb = vdupq_n_u16(static_cast<uint16_t>(((c >> 16) & 0xFFu) * a + 128u));
    const uint8x8_t vInv = vdup_n_u8(static_cast<uint8_t>(inv));
    const uint8x8_t vFullA = vdup_n_u8(255u);
    for (; i + 8 <= count; i += 8) {
        uint8_t* ptr = reinterpret_cast<uint8_t*>(row + i);
        uint8x8x4_t d = vld4_u8(ptr);
        if (vget_lane_u64(vreinterpret_u64_u8(d.val[3]), 0) == 0xFFFFFFFFFFFFFFFFull) {
            uint8x8x4_t out;
            out.val[0] = vshrn_n_u16(vmlal_u8(vSr, d.val[0], vInv), 8);
            out.val[1] = vshrn_n_u16(vmlal_u8(vSg, d.val[1], vInv), 8);
            out.val[2] = vshrn_n_u16(vmlal_u8(vSb, d.val[2], vInv), 8);
            out.val[3] = vFullA;
            vst4_u8(ptr, out);
        } else {
            for (int k = 0; k < 8; ++k) blendPixelScalar(row[i + k], c, a);
        }
    }
#endif
    const uint32_t s_rb = (c & 0x00FF00FFu) * a + 0x00800080u;
    const uint32_t s_g = (c & 0x0000FF00u) * a + 0x00008000u;
    for (; i < count; ++i) {
        const uint32_t d = row[i];
        if ((d >> 24) == 255u) {
            const uint32_t rb = ((s_rb + (d & 0x00FF00FFu) * inv) >> 8) & 0x00FF00FFu;
            const uint32_t g = ((s_g + (d & 0x0000FF00u) * inv) >> 8) & 0x0000FF00u;
            row[i] = 0xFF000000u | rb | g;
        } else {
            blendPixelScalar(row[i], c, a);
        }
    }
}

}  // namespace

Rect Canvas::toBufRect(Rect r) const {
    if (scaleDiv_ <= 1) return r;
    const int x0 = floorDiv(r.x, scaleDiv_);
    const int y0 = floorDiv(r.y, scaleDiv_);
    int x1 = floorDiv(r.x + r.w, scaleDiv_);
    int y1 = floorDiv(r.y + r.h, scaleDiv_);
    if (r.w > 0 && x1 <= x0) x1 = x0 + 1;
    if (r.h > 0 && y1 <= y0) y1 = y0 + 1;
    return {x0, y0, std::max(0, x1 - x0), std::max(0, y1 - y0)};
}

void Canvas::setClip(Rect r) {
    clip_ = intersect(r, {0, 0, w_, h_});
    if (scaleDiv_ <= 1) {
        bufClip_ = clip_;
    } else {
        bufClip_ = intersect(toBufRect(clip_), {0, 0, bufW_, bufH_});
    }
}

inline void Canvas::blend(uint32_t& dst, Color src, uint32_t a) const {
    blendPixelScalar(dst, src, a);
}

void Canvas::clear(Color c) { std::fill(px_.begin(), px_.end(), c); }

void Canvas::clearTransparent() { std::fill(px_.begin(), px_.end(), 0u); }

void Canvas::clearRgba(Color c) { std::fill(px_.begin(), px_.end(), c); }

void Canvas::clearRect(Rect r) {
    if (scaleDiv_ > 1) r = toBufRect(r);
    Rect b = intersect(r, bufClip_);
    if (b.w <= 0 || b.h <= 0) return;
    for (int y = b.y; y < b.y + b.h; ++y) {
        std::memset(&px_[static_cast<size_t>(y) * bufW_ + b.x], 0, static_cast<size_t>(b.w) * sizeof(uint32_t));
    }
}

uint32_t Canvas::cornerCoverage(Rect r, int radius, int px, int py) {
    int left = r.x + radius, right = r.x + r.w - radius;
    int top = r.y + radius, bottom = r.y + r.h - radius;

    int ix = px < left ? (left - 1 - px) : px >= right ? (px - right) : -1;
    int iy = py < top ? (top - 1 - py) : py >= bottom ? (py - bottom) : -1;

    if (ix < 0 || iy < 0) return 255;

    if (radius > 0 && radius <= kMaxLutRadius && ix >= 0 && ix < radius && iy >= 0 && iy < radius) {
        return s_cornerLut.get(radius, ix, iy);
    }

    float dx = ix + 0.5f, dy = iy + 0.5f;
    float d2 = dx * dx + dy * dy;
    float rInner = radius - 0.5f;
    if (d2 <= rInner * rInner) return 255;
    float rOuter = radius + 0.5f;
    if (d2 >= rOuter * rOuter) return 0;

    return clampCoverage(radius + 0.5f - std::sqrt(d2));
}

void Canvas::fillRect(Rect r, Color c, int radius) {
    if (scaleDiv_ > 1) {
        r = toBufRect(r);
        if (radius > 0) radius = std::max(1, radius / scaleDiv_);
    }
    Rect b = intersect(r, bufClip_);
    uint32_t a = alphaOf(c);
    if (b.w <= 0 || b.h <= 0 || a == 0) return;
    radius = std::min(radius, std::min(r.w, r.h) / 2);
    const int bxEnd = b.x + b.w;
    const int leftEnd = std::clamp(r.x + radius, b.x, bxEnd);
    const int rightStart = std::clamp(r.x + r.w - radius, leftEnd, bxEnd);
    for (int y = b.y; y < b.y + b.h; ++y) {
        uint32_t* row = &px_[static_cast<size_t>(y) * bufW_];
        bool cornerRow = radius > 0 && (y < r.y + radius || y >= r.y + r.h - radius);
        if (!cornerRow) {
            blendSpanConstAlpha(&row[b.x], b.w, c, a);
        } else {
            for (int x = b.x; x < leftEnd; ++x) {
                const uint32_t cov = cornerCoverage(r, radius, x, y);
                if (cov) blend(row[x], c, div255(a * cov));
            }
            if (rightStart > leftEnd) {
                blendSpanConstAlpha(&row[leftEnd], rightStart - leftEnd, c, a);
            }
            for (int x = rightStart; x < bxEnd; ++x) {
                const uint32_t cov = cornerCoverage(r, radius, x, y);
                if (cov) blend(row[x], c, div255(a * cov));
            }
        }
    }
}

void Canvas::strokeRect(Rect r, Color c, int t, int radius) {
    if (scaleDiv_ > 1) {
        r = toBufRect(r);
        t = std::max(1, (t + scaleDiv_ / 2) / scaleDiv_);
        if (radius > 0) radius = std::max(1, radius / scaleDiv_);
    }
    Rect b = intersect(r, bufClip_);
    uint32_t a = alphaOf(c);
    if (b.w <= 0 || b.h <= 0 || a == 0 || t <= 0) return;

    radius = std::min(radius, std::min(r.w, r.h) / 2);
    if (radius <= 0) {
        // Fast exact 4-bar path for unrounded borders (zero cornerCoverage / div255)
        const int bxEnd = b.x + b.w;
        const int byEnd = b.y + b.h;
        const int topEnd = std::clamp(r.y + t, b.y, byEnd);
        const int botStart = std::clamp(r.y + r.h - t, topEnd, byEnd);
        for (int y = b.y; y < topEnd; ++y) {
            blendSpanConstAlpha(&px_[static_cast<size_t>(y) * bufW_ + b.x], b.w, c, a);
        }
        const int leftEnd = std::clamp(r.x + t, b.x, bxEnd);
        const int rightStart = std::clamp(r.x + r.w - t, leftEnd, bxEnd);
        for (int y = topEnd; y < botStart; ++y) {
            uint32_t* row = &px_[static_cast<size_t>(y) * bufW_];
            if (leftEnd > b.x) blendSpanConstAlpha(&row[b.x], leftEnd - b.x, c, a);
            if (bxEnd > rightStart) blendSpanConstAlpha(&row[rightStart], bxEnd - rightStart, c, a);
        }
        for (int y = botStart; y < byEnd; ++y) {
            blendSpanConstAlpha(&px_[static_cast<size_t>(y) * bufW_ + b.x], b.w, c, a);
        }
        return;
    }

    Rect inner{r.x + t, r.y + t, r.w - 2 * t, r.h - 2 * t};
    int innerRadius = (inner.w > 0 && inner.h > 0) ? std::min(std::max(0, radius - t), std::min(inner.w, inner.h) / 2) : 0;
    const int bxEnd = b.x + b.w;
    const int topCornerEnd = r.y + radius;
    const int botCornerStart = r.y + r.h - radius;
    const int leftCornerEnd = std::clamp(r.x + radius, b.x, bxEnd);
    const int rightCornerStart = std::clamp(r.x + r.w - radius, leftCornerEnd, bxEnd);
    const int leftBarEnd = std::clamp(r.x + t, b.x, bxEnd);
    const int rightBarStart = std::clamp(r.x + r.w - t, leftBarEnd, bxEnd);

    for (int y = b.y; y < b.y + b.h; ++y) {
        uint32_t* row = &px_[static_cast<size_t>(y) * bufW_];
        if (y >= topCornerEnd && y < botCornerStart) {
            // Pure vertical side bars (zero cornerCoverage!)
            if (leftBarEnd > b.x) blendSpanConstAlpha(&row[b.x], leftBarEnd - b.x, c, a);
            if (bxEnd > rightBarStart) blendSpanConstAlpha(&row[rightBarStart], bxEnd - rightBarStart, c, a);
            continue;
        }
        // Top/bottom corner band: left corner [b.x, leftCornerEnd), middle [leftCornerEnd, rightCornerStart), right corner [rightCornerStart, bxEnd)
        auto drawCornerSpan = [&](int xStart, int xEnd) {
            for (int x = xStart; x < xEnd; ++x) {
                const uint32_t outer = cornerCoverage(r, radius, x, y);
                uint32_t in = 0;
                if (x >= inner.x && x < inner.x + inner.w && y >= inner.y && y < inner.y + inner.h)
                    in = innerRadius ? cornerCoverage(inner, innerRadius, x, y) : 255u;
                const uint32_t cov = outer > in ? outer - in : 0u;
                if (cov) blend(row[x], c, div255(a * cov));
            }
        };
        if (leftCornerEnd > b.x) drawCornerSpan(b.x, leftCornerEnd);
        if (rightCornerStart > leftCornerEnd) {
            // Inside horizontal middle span: outer == 255 always; in == 255 iff y inside [inner.y, inner.y + inner.h)
            const bool inInnerY = (y >= inner.y && y < inner.y + inner.h && inner.w > 0);
            if (!inInnerY) {
                blendSpanConstAlpha(&row[leftCornerEnd], rightCornerStart - leftCornerEnd, c, a);
            }
        }
        if (bxEnd > rightCornerStart) drawCornerSpan(rightCornerStart, bxEnd);
    }
}

void Canvas::gradientV(Rect r, Color top, Color bottom) {
    if (scaleDiv_ > 1) r = toBufRect(r);
    Rect b = intersect(r, bufClip_);
    if (b.w <= 0 || b.h <= 0) return;
    for (int y = b.y; y < b.y + b.h; ++y) {
        uint32_t t = r.h > 1 ? static_cast<uint32_t>((y - r.y) * 255 / (r.h - 1)) : 0;
        Color c = 0;
        for (int s = 0; s < 32; s += 8) c |= lerp8((top >> s) & 0xFF, (bottom >> s) & 0xFF, t) << s;
        uint32_t a = alphaOf(c);
        if (a == 0) continue;
        uint32_t* row = &px_[static_cast<size_t>(y) * bufW_];
        blendSpanConstAlpha(&row[b.x], b.w, c, a);
    }
}

void Canvas::gradientH(Rect r, Color left, Color right) {
    if (scaleDiv_ > 1) r = toBufRect(r);
    Rect b = intersect(r, bufClip_);
    if (b.w <= 0 || b.h <= 0) return;
    struct ColData {
        uint32_t c;
        uint32_t a;
        uint32_t inv;
        uint32_t s_rb;
        uint32_t s_g;
    };
    ColData stackCols[2048];
    std::vector<ColData> heapCols;
    ColData* cols = b.w <= 2048 ? stackCols : (heapCols.resize(static_cast<size_t>(b.w)), heapCols.data());
    for (int x = b.x; x < b.x + b.w; ++x) {
        uint32_t t = r.w > 1 ? static_cast<uint32_t>((x - r.x) * 255 / (r.w - 1)) : 0;
        Color c = 0;
        for (int s = 0; s < 32; s += 8) c |= lerp8((left >> s) & 0xFF, (right >> s) & 0xFF, t) << s;
        const uint32_t a = alphaOf(c);
        cols[static_cast<size_t>(x - b.x)] = {
            c, a, 255 - a,
            (c & 0x00FF00FFu) * a + 0x00800080u,
            (c & 0x0000FF00u) * a + 0x00008000u,
        };
    }
    for (int y = b.y; y < b.y + b.h; ++y) {
        uint32_t* row = &px_[static_cast<size_t>(y) * bufW_ + b.x];
        for (int i = 0; i < b.w; ++i) {
            const ColData& cd = cols[i];
            if (cd.a == 0) continue;
            if (cd.a >= 255) {
                row[i] = cd.c | 0xFF000000u;
                continue;
            }
            const uint32_t d = row[i];
            if ((d >> 24) == 255) {
                const uint32_t rb = ((cd.s_rb + (d & 0x00FF00FFu) * cd.inv) >> 8) & 0x00FF00FFu;
                const uint32_t g = ((cd.s_g + (d & 0x0000FF00u) * cd.inv) >> 8) & 0x0000FF00u;
                row[i] = 0xFF000000u | rb | g;
            } else {
                blend(row[i], cd.c, cd.a);
            }
        }
    }
}

void Canvas::fillCircle(float cx, float cy, float radius, Color c) {
    uint32_t a = alphaOf(c);
    if (a == 0 || radius <= 0.0f) return;
    if (scaleDiv_ > 1) {
        const float inv = 1.0f / static_cast<float>(scaleDiv_);
        cx *= inv;
        cy *= inv;
        radius *= inv;
    }
    Rect r{static_cast<int>(cx - radius - 1), static_cast<int>(cy - radius - 1), static_cast<int>(radius * 2 + 3),
           static_cast<int>(radius * 2 + 3)};
    Rect b = intersect(r, bufClip_);
    if (b.w <= 0 || b.h <= 0) return;

    const float rOut = radius + 0.5f;
    const float rOut2 = rOut * rOut;
    const float rIn = std::max(0.0f, radius - 0.5f);
    const float rIn2 = rIn * rIn;
    const int bxEnd = b.x + b.w;

    for (int y = b.y; y < b.y + b.h; ++y) {
        const float dy = y + 0.5f - cy;
        const float dy2 = dy * dy;
        if (dy2 >= rOut2) continue;

        const float dxOut = std::sqrt(rOut2 - dy2);
        const int rowX0 = std::max(b.x, static_cast<int>(std::floor(cx - dxOut - 0.5f)));
        const int rowX1 = std::min(bxEnd, static_cast<int>(std::ceil(cx + dxOut - 0.5f)) + 1);
        if (rowX0 >= rowX1) continue;

        uint32_t* row = &px_[static_cast<size_t>(y) * bufW_];
        if (rIn > 0.0f && dy2 < rIn2) {
            const float dxIn = std::sqrt(rIn2 - dy2) - 1e-4f;
            if (dxIn > 0.0f) {
                const int inX0 = std::clamp(static_cast<int>(std::ceil(cx - dxIn - 0.5f)), rowX0, rowX1);
                const int inX1 = std::clamp(static_cast<int>(std::floor(cx + dxIn - 0.5f)) + 1, inX0, rowX1);
                for (int x = rowX0; x < inX0; ++x) {
                    const float dx = x + 0.5f - cx;
                    const float d2 = dx * dx + dy2;
                    if (d2 >= rOut2) continue;
                    const uint32_t cov = clampCoverage(rOut - std::sqrt(d2));
                    if (cov) blend(row[x], c, div255(a * cov));
                }
                if (inX1 > inX0) {
                    blendSpanConstAlpha(&row[inX0], inX1 - inX0, c, a);
                }
                for (int x = inX1; x < rowX1; ++x) {
                    const float dx = x + 0.5f - cx;
                    const float d2 = dx * dx + dy2;
                    if (d2 >= rOut2) continue;
                    const uint32_t cov = clampCoverage(rOut - std::sqrt(d2));
                    if (cov) blend(row[x], c, div255(a * cov));
                }
                continue;
            }
        }
        for (int x = rowX0; x < rowX1; ++x) {
            const float dx = x + 0.5f - cx;
            const float d2 = dx * dx + dy2;
            if (d2 >= rOut2) continue;
            const uint32_t cov = clampCoverage(rOut - std::sqrt(d2));
            if (cov) blend(row[x], c, div255(a * cov));
        }
    }
}

void Canvas::strokeCircle(float cx, float cy, float radius, float thickness, Color c) {
    uint32_t a = alphaOf(c);
    if (a == 0 || thickness <= 0.0f) return;
    if (scaleDiv_ > 1) {
        const float inv = 1.0f / static_cast<float>(scaleDiv_);
        cx *= inv;
        cy *= inv;
        radius *= inv;
        thickness = std::max(1.0f, thickness * inv);
    }
    const float outer = radius + thickness * 0.5f;
    const float inner = radius - thickness * 0.5f;
    Rect r{static_cast<int>(cx - outer - 1), static_cast<int>(cy - outer - 1), static_cast<int>(outer * 2 + 3),
           static_cast<int>(outer * 2 + 3)};
    Rect b = intersect(r, bufClip_);
    if (b.w <= 0 || b.h <= 0) return;

    const float rOut = outer + 0.5f;
    const float rOut2 = rOut * rOut;
    const float rHole = std::max(0.0f, inner - 0.5f);
    const float rHole2 = rHole * rHole;
    const int bxEnd = b.x + b.w;

    for (int y = b.y; y < b.y + b.h; ++y) {
        const float dy = y + 0.5f - cy;
        const float dy2 = dy * dy;
        if (dy2 >= rOut2) continue;
        const float dxOut = std::sqrt(rOut2 - dy2);
        const int rowX0 = std::max(b.x, static_cast<int>(std::floor(cx - dxOut - 0.5f)));
        const int rowX1 = std::min(bxEnd, static_cast<int>(std::ceil(cx + dxOut - 0.5f)) + 1);
        if (rowX0 >= rowX1) continue;

        int holeX0 = rowX1, holeX1 = rowX1;
        if (rHole > 0.0f && dy2 < rHole2) {
            const float dxHole = std::sqrt(rHole2 - dy2) - 1e-4f;
            if (dxHole > 0.0f) {
                holeX0 = std::clamp(static_cast<int>(std::ceil(cx - dxHole - 0.5f)), rowX0, rowX1);
                holeX1 = std::clamp(static_cast<int>(std::floor(cx + dxHole - 0.5f)) + 1, holeX0, rowX1);
            }
        }
        uint32_t* row = &px_[static_cast<size_t>(y) * bufW_];
        auto drawSpan = [&](int xStart, int xEnd) {
            for (int x = xStart; x < xEnd; ++x) {
                const float dx = x + 0.5f - cx;
                const float d2 = dx * dx + dy2;
                if (d2 >= rOut2 || (rHole > 0.0f && d2 <= rHole2)) continue;
                const float d = std::sqrt(d2);
                const uint32_t cov = std::min(clampCoverage(rOut - d), clampCoverage(d - inner + 0.5f));
                if (cov) blend(row[x], c, div255(a * cov));
            }
        };
        if (holeX1 > holeX0) {
            drawSpan(rowX0, holeX0);
            drawSpan(holeX1, rowX1);
        } else {
            drawSpan(rowX0, rowX1);
        }
    }
}

void Canvas::strokeArc(float cx, float cy, float radius, float thickness, float start, float sweep, Color c, bool fadeTail) {
    if (sweep >= 2 * kPi - 0.01f && !fadeTail) {
        strokeCircle(cx, cy, radius, thickness, c);
        return;
    }
    uint32_t a = alphaOf(c);
    if (a == 0 || thickness <= 0.0f) return;
    if (scaleDiv_ > 1) {
        const float inv = 1.0f / static_cast<float>(scaleDiv_);
        cx *= inv;
        cy *= inv;
        radius *= inv;
        thickness = std::max(1.0f, thickness * inv);
    }
    const float outer = radius + thickness * 0.5f;
    const float inner = radius - thickness * 0.5f;
    Rect r{static_cast<int>(cx - outer - 1), static_cast<int>(cy - outer - 1), static_cast<int>(outer * 2 + 3),
           static_cast<int>(outer * 2 + 3)};
    Rect b = intersect(r, bufClip_);
    if (b.w <= 0 || b.h <= 0) return;

    const float rOut = outer + 0.5f;
    const float rOut2 = rOut * rOut;
    const float rHole = std::max(0.0f, inner - 0.5f);
    const float rHole2 = rHole * rHole;
    start = std::fmod(start, 2 * kPi);
    if (start < 0) start += 2 * kPi;
    for (int y = b.y; y < b.y + b.h; ++y) {
        const float dy = y + 0.5f - cy;
        const float dy2 = dy * dy;
        if (dy2 >= rOut2) continue;
        uint32_t* row = &px_[static_cast<size_t>(y) * bufW_];
        for (int x = b.x; x < b.x + b.w; ++x) {
            const float dx = x + 0.5f - cx;
            const float d2 = dx * dx + dy2;
            if (d2 >= rOut2 || (rHole > 0.0f && d2 <= rHole2)) continue;
            const float d = std::sqrt(d2);
            const uint32_t cov = std::min(clampCoverage(rOut - d), clampCoverage(d - inner + 0.5f));
            if (!cov) continue;
            float ang = std::atan2(dy, dx);
            if (ang < 0) ang += 2 * kPi;
            float rel = ang - start;
            if (rel < 0) rel += 2 * kPi;
            if (rel > sweep) continue;
            uint32_t blendAlpha = div255(a * cov);
            if (fadeTail && sweep > 0.001f) {
                uint32_t fade = static_cast<uint32_t>(255 * (0.25f + 0.75f * rel / sweep));
                blendAlpha = div255(blendAlpha * fade);
            }
            blend(row[x], c, blendAlpha);
        }
    }
}

void Canvas::line(float x0, float y0, float x1, float y1, float thickness, Color c) {
    uint32_t a = alphaOf(c);
    if (a == 0 || thickness <= 0.0f) return;
    if (scaleDiv_ > 1) {
        const float inv = 1.0f / static_cast<float>(scaleDiv_);
        x0 *= inv;
        y0 *= inv;
        x1 *= inv;
        y1 *= inv;
        thickness = std::max(1.0f, thickness * inv);
    }
    const float half = thickness * 0.5f;
    Rect r{static_cast<int>(std::min(x0, x1) - half - 1), static_cast<int>(std::min(y0, y1) - half - 1),
           static_cast<int>(std::fabs(x1 - x0) + thickness + 3), static_cast<int>(std::fabs(y1 - y0) + thickness + 3)};
    Rect b = intersect(r, bufClip_);
    if (b.w <= 0 || b.h <= 0) return;

    const float vx = x1 - x0, vy = y1 - y0;
    const float len2 = vx * vx + vy * vy;
    const float rOut = half + 0.5f;
    const float rOut2 = rOut * rOut;
    const float rIn = std::max(0.0f, half - 0.5f);
    const float rIn2 = rIn * rIn;
    const float invLen2 = len2 > 1e-6f ? (1.0f / len2) : 0.0f;
    const bool useSpan = std::fabs(vy) > 1e-4f && len2 > 1e-6f;
    const float slopeX = useSpan ? (vx / vy) : 0.0f;
    const float spanPad = useSpan ? (rOut * (std::sqrt(len2) / std::fabs(vy)) + 1.0f) : 0.0f;
    const int bxEnd = b.x + b.w;

    for (int y = b.y; y < b.y + b.h; ++y) {
        const float py = y + 0.5f - y0;
        int rowX0 = b.x;
        int rowX1 = bxEnd;
        if (useSpan) {
            const float xLine = x0 + py * slopeX;
            rowX0 = std::max(b.x, static_cast<int>(std::floor(xLine - spanPad - 0.5f)));
            rowX1 = std::min(bxEnd, static_cast<int>(std::ceil(xLine + spanPad - 0.5f)) + 1);
            if (rowX0 >= rowX1) continue;
        }
        uint32_t* row = &px_[static_cast<size_t>(y) * bufW_];
        const float pyVy = py * vy;
        for (int x = rowX0; x < rowX1; ++x) {
            const float px = x + 0.5f - x0;
            const float t = invLen2 > 0.0f ? std::clamp((px * vx + pyVy) * invLen2, 0.0f, 1.0f) : 0.0f;
            const float dx = px - t * vx;
            const float dy = py - t * vy;
            const float d2 = dx * dx + dy * dy;
            if (d2 >= rOut2) continue;
            if (rIn > 0.0f && d2 <= rIn2) {
                blend(row[x], c, a);
            } else {
                const uint32_t cov = clampCoverage(rOut - std::sqrt(d2));
                if (cov) blend(row[x], c, div255(a * cov));
            }
        }
    }
}

void Canvas::reset(int w, int h, Color initialColor, int scaleDiv) {
    w_ = std::max(0, w);
    h_ = std::max(0, h);
    scaleDiv_ = scaleDiv > 1 ? scaleDiv : 1;
    bufW_ = (w_ + scaleDiv_ - 1) / scaleDiv_;
    bufH_ = (h_ + scaleDiv_ - 1) / scaleDiv_;
    const size_t count = static_cast<size_t>(bufW_) * static_cast<size_t>(bufH_);
    if (px_.capacity() < count) {
        px_.reserve(count);
    }
    px_.resize(count);
    if (count > 0) {
        if (initialColor == 0) {
            std::memset(px_.data(), 0, count * sizeof(uint32_t));
        } else {
            std::fill_n(px_.data(), count, initialColor);
        }
    }
    resetClip();
}

void Canvas::release() {
    w_ = 0;
    h_ = 0;
    scaleDiv_ = 1;
    bufW_ = 0;
    bufH_ = 0;
    std::vector<uint32_t>().swap(px_);
    resetClip();
}

void Canvas::drawImage(const Image& img, int x, int y, uint8_t opacity, int radius) {
    if (img.w <= 0 || img.h <= 0 || opacity == 0) return;
    if (img.px.size() < static_cast<size_t>(img.w) * static_cast<size_t>(img.h)) return;
    drawPixels(img.px.data(), img.w, img.h, img.opaque, x, y, opacity, radius);
}

void Canvas::drawCanvas(const Canvas& src, int x, int y, uint8_t opacity, int radius) {
    if (&src == this || src.bufW_ <= 0 || src.bufH_ <= 0 || opacity == 0) return;
    if (src.px_.size() < static_cast<size_t>(src.bufW_) * static_cast<size_t>(src.bufH_)) return;
    drawPixels(src.px_.data(), src.bufW_, src.bufH_, false, x, y, opacity, radius);
}

void Canvas::drawPixels(const uint32_t* srcPx, int srcW, int srcH, bool opaque, int x, int y, uint8_t opacity, int radius) {
    if (!srcPx || srcW <= 0 || srcH <= 0 || opacity == 0) return;
    if (scaleDiv_ <= 1) {
        Rect r{x, y, srcW, srcH};
        Rect b = intersect(r, bufClip_);
        if (b.w <= 0 || b.h <= 0) return;
        bool circle = radius < 0;
        if (circle) radius = std::min(srcW, srcH) / 2;
        radius = std::min(radius, std::min(srcW, srcH) / 2);
        const int bxEnd = b.x + b.w;
        const int leftEnd = std::clamp(x + radius, b.x, bxEnd);
        const int rightStart = std::clamp(x + srcW - radius, leftEnd, bxEnd);
        for (int yy = b.y; yy < b.y + b.h; ++yy) {
            uint32_t* __restrict__ row = &px_[static_cast<size_t>(yy) * bufW_];
            const uint32_t* __restrict__ src = &srcPx[static_cast<size_t>(yy - y) * srcW];
            bool cornerRow = radius > 0 && (circle || yy < y + radius || yy >= y + srcH - radius);
            if (!cornerRow && opaque) {
                if (opacity >= 255) {
                    std::memcpy(&row[b.x], &src[b.x - x], static_cast<size_t>(b.w) * sizeof(uint32_t));
                } else {
                    const uint32_t inv = 255u - opacity;
                    for (int xx = b.x; xx < bxEnd; ++xx) {
                        const uint32_t s = src[xx - x];
                        const uint32_t d = row[xx];
                        if ((d >> 24) == 255u) {
                            const uint32_t rb = (((s & 0x00FF00FFu) * opacity + (d & 0x00FF00FFu) * inv + 0x00800080u) >> 8) & 0x00FF00FFu;
                            const uint32_t g = (((s & 0x0000FF00u) * opacity + (d & 0x0000FF00u) * inv + 0x00008000u) >> 8) & 0x0000FF00u;
                            row[xx] = 0xFF000000u | rb | g;
                        } else {
                            blend(row[xx], s, opacity);
                        }
                    }
                }
                continue;
            }
            if (!cornerRow && opacity >= 255) {
                // Fast unrounded non-opaque full-opacity blit (zero div255; skips alpha==0, direct store alpha==255)
                for (int xx = b.x; xx < bxEnd; ++xx) {
                    const uint32_t s = src[xx - x];
                    const uint32_t a = s >> 24;
                    if (a == 255u) {
                        row[xx] = s;
                    } else if (a > 0u) {
                        const uint32_t d = row[xx];
                        if ((d >> 24) == 255u) {
                            const uint32_t inv = 255u - a;
                            const uint32_t rb = (((s & 0x00FF00FFu) * a + (d & 0x00FF00FFu) * inv + 0x00800080u) >> 8) & 0x00FF00FFu;
                            const uint32_t g = (((s & 0x0000FF00u) * a + (d & 0x0000FF00u) * inv + 0x00008000u) >> 8) & 0x0000FF00u;
                            row[xx] = 0xFF000000u | rb | g;
                        } else {
                            blend(row[xx], s, a);
                        }
                    }
                }
                continue;
            }
            if (cornerRow && !circle && opaque && opacity >= 255) {
                // Rounded opaque image: AA only the 2 corner spans, memcpy the middle span!
                for (int xx = b.x; xx < leftEnd; ++xx) {
                    const uint32_t cov = cornerCoverage(r, radius, xx, yy);
                    if (cov) blend(row[xx], src[xx - x], cov);
                }
                if (rightStart > leftEnd) {
                    std::memcpy(&row[leftEnd], &src[leftEnd - x], static_cast<size_t>(rightStart - leftEnd) * sizeof(uint32_t));
                }
                for (int xx = rightStart; xx < bxEnd; ++xx) {
                    const uint32_t cov = cornerCoverage(r, radius, xx, yy);
                    if (cov) blend(row[xx], src[xx - x], cov);
                }
                continue;
            }
            for (int xx = b.x; xx < bxEnd; ++xx) {
                uint32_t s = src[xx - x];
                uint32_t a = opaque ? opacity : (opacity >= 255 ? alphaOf(s) : div255(alphaOf(s) * opacity));
                if (a == 0u) continue;
                if (cornerRow && (circle || xx < x + radius || xx >= x + srcW - radius))
                    a = div255(a * cornerCoverage(r, radius, xx, yy));
                if (a) blend(row[xx], s, a);
            }
        }
        return;
    }

    Rect r = toBufRect({x, y, srcW, srcH});
    Rect b = intersect(r, bufClip_);
    if (b.w <= 0 || b.h <= 0) return;
    bool circle = radius < 0;
    int bradius = circle ? (std::min(r.w, r.h) / 2) : (radius > 0 ? std::max(1, radius / scaleDiv_) : 0);
    bradius = std::min(bradius, std::min(r.w, r.h) / 2);
    const int s = scaleDiv_;
    for (int yy = b.y; yy < b.y + b.h; ++yy) {
        uint32_t* row = &px_[static_cast<size_t>(yy) * bufW_];
        const int sy0 = std::clamp((yy - r.y) * s, 0, srcH - 1);
        const int sy1 = std::min(sy0 + 1, srcH - 1);
        const uint32_t* src0 = &srcPx[static_cast<size_t>(sy0) * srcW];
        const uint32_t* src1 = &srcPx[static_cast<size_t>(sy1) * srcW];
        bool cornerRow = bradius > 0 && (circle || yy < r.y + bradius || yy >= r.y + r.h - bradius);
        for (int xx = b.x; xx < b.x + b.w; ++xx) {
            const int sx0 = std::clamp((xx - r.x) * s, 0, srcW - 1);
            uint32_t pxSample;
            if (s == 2 && sx0 + 1 < srcW && sy0 + 1 < srcH) {
                // Fast 2x2 box filter for sharp, alias-free downsampling
                const uint32_t p00 = src0[sx0], p01 = src0[sx0 + 1];
                const uint32_t p10 = src1[sx0], p11 = src1[sx0 + 1];
                const uint32_t rb = (((p00 & 0x00FF00FFu) + (p01 & 0x00FF00FFu) +
                                      (p10 & 0x00FF00FFu) + (p11 & 0x00FF00FFu) + 0x00020002u) >> 2) & 0x00FF00FFu;
                const uint32_t ag = ((((p00 >> 8) & 0x00FF00FFu) + ((p01 >> 8) & 0x00FF00FFu) +
                                      ((p10 >> 8) & 0x00FF00FFu) + ((p11 >> 8) & 0x00FF00FFu) + 0x00020002u) >> 2) & 0x00FF00FFu;
                pxSample = rb | (ag << 8);
            } else {
                pxSample = src0[sx0];
            }
            if (!cornerRow && opaque && opacity >= 255) {
                row[xx] = pxSample | 0xFF000000u;
                continue;
            }
            uint32_t a = opaque ? opacity : div255(alphaOf(pxSample) * opacity);
            if (cornerRow && (circle || xx < r.x + bradius || xx >= r.x + r.w - bradius))
                a = div255(a * cornerCoverage(r, bradius, xx, yy));
            blend(row[xx], pxSample, a);
        }
    }
}

void Canvas::drawMask(const uint8_t* mask, int mw, int mh, int stride, int x, int y, Color c) {
    if (mw <= 0 || mh <= 0) return;
    uint32_t a = alphaOf(c);
    if (a == 0) return;
    if (scaleDiv_ <= 1) {
        Rect b = intersect({x, y, mw, mh}, bufClip_);
        if (b.w <= 0 || b.h <= 0) return;
        const uint32_t srcRb = c & 0x00FF00FFu;
        const uint32_t srcG = c & 0x0000FF00u;
        const uint32_t opaqueC = c | 0xFF000000u;
        if (a >= 255u) {
            for (int yy = b.y; yy < b.y + b.h; ++yy) {
                uint32_t* __restrict__ row = &px_[static_cast<size_t>(yy) * bufW_];
                const uint8_t* __restrict__ m = mask + static_cast<size_t>(yy - y) * stride;
                for (int xx = b.x; xx < b.x + b.w; ++xx) {
                    const uint32_t cov = m[xx - x];
                    if (cov == 0u) continue;
                    if (cov == 255u) {
                        row[xx] = opaqueC;
                    } else {
                        const uint32_t d = row[xx];
                        if ((d >> 24) == 255u) {
                            const uint32_t inv = 255u - cov;
                            const uint32_t rb = ((srcRb * cov + (d & 0x00FF00FFu) * inv + 0x00800080u) >> 8) & 0x00FF00FFu;
                            const uint32_t g = ((srcG * cov + (d & 0x0000FF00u) * inv + 0x00008000u) >> 8) & 0x0000FF00u;
                            row[xx] = 0xFF000000u | rb | g;
                        } else {
                            blend(row[xx], c, cov);
                        }
                    }
                }
            }
        } else {
            for (int yy = b.y; yy < b.y + b.h; ++yy) {
                uint32_t* __restrict__ row = &px_[static_cast<size_t>(yy) * bufW_];
                const uint8_t* __restrict__ m = mask + static_cast<size_t>(yy - y) * stride;
                for (int xx = b.x; xx < b.x + b.w; ++xx) {
                    const uint32_t cov = m[xx - x];
                    if (cov) blend(row[xx], c, div255(a * cov));
                }
            }
        }
        return;
    }

    Rect r = toBufRect({x, y, mw, mh});
    Rect b = intersect(r, bufClip_);
    if (b.w <= 0 || b.h <= 0) return;
    const int s = scaleDiv_;
    if (s == 2) {
        for (int yy = b.y; yy < b.y + b.h; ++yy) {
            uint32_t* row = &px_[static_cast<size_t>(yy) * bufW_];
            const int sy0 = (yy - r.y) << 1;
            if (sy0 < 0 || sy0 >= mh) continue;
            const uint8_t* m0 = mask + static_cast<size_t>(sy0) * stride;
            const uint8_t* m1 = (sy0 + 1 < mh) ? (m0 + stride) : nullptr;
            for (int xx = b.x; xx < b.x + b.w; ++xx) {
                const int sx0 = (xx - r.x) << 1;
                if (sx0 < 0 || sx0 >= mw) continue;
                uint32_t cov;
                if (m1 && sx0 + 1 < mw) {
                    cov = (static_cast<uint32_t>(m0[sx0]) + m0[sx0 + 1] + m1[sx0] + m1[sx0 + 1] + 2u) >> 2;
                } else if (sx0 + 1 < mw) {
                    cov = (static_cast<uint32_t>(m0[sx0]) + m0[sx0 + 1] + 1u) >> 1;
                } else if (m1) {
                    cov = (static_cast<uint32_t>(m0[sx0]) + m1[sx0] + 1u) >> 1;
                } else {
                    cov = m0[sx0];
                }
                if (cov) blend(row[xx], c, div255(a * cov));
            }
        }
        return;
    }
    for (int yy = b.y; yy < b.y + b.h; ++yy) {
        uint32_t* row = &px_[static_cast<size_t>(yy) * bufW_];
        const int sy0 = (yy - r.y) * s;
        const int syEnd = std::min(sy0 + s, mh);
        if (sy0 < 0 || sy0 >= mh) continue;
        for (int xx = b.x; xx < b.x + b.w; ++xx) {
            const int sx0 = (xx - r.x) * s;
            const int sxEnd = std::min(sx0 + s, mw);
            if (sx0 < 0 || sx0 >= mw) continue;
            uint32_t sum = 0;
            uint32_t cnt = 0;
            for (int sy = sy0; sy < syEnd; ++sy) {
                const uint8_t* mRow = mask + static_cast<size_t>(sy) * stride;
                for (int sx = sx0; sx < sxEnd; ++sx) {
                    sum += mRow[sx];
                    ++cnt;
                }
            }
            uint32_t cov = cnt ? (sum + cnt / 2) / cnt : 0;
            if (cov) blend(row[xx], c, div255(a * cov));
        }
    }
}

void Canvas::drawDiagonalSplit(const Image& leftColor, const Image& leftGray,
                               const Image& rightColor, const Image& rightGray,
                               float splitTopX, float splitBotX,
                               float leftSat, float rightSat,
                               float leftZoom, float rightZoom,
                               uint8_t leftDimAlpha, uint8_t rightDimAlpha,
                               Color dividerGlow, Color dividerCore) {
    if (bufW_ <= 0 || bufH_ <= 0) return;
    if (leftColor.w <= 0 || leftColor.h <= 0 || rightColor.w <= 0 || rightColor.h <= 0) return;
    const bool hasLeftGray = (leftGray.w == leftColor.w && leftGray.h == leftColor.h && leftGray.px.size() == leftColor.px.size());
    const bool hasRightGray = (rightGray.w == rightColor.w && rightGray.h == rightColor.h && rightGray.px.size() == rightColor.px.size());

    const float invScale = 1.0f / static_cast<float>(scaleDiv_);
    const float topX = splitTopX * invScale;
    const float botX = splitBotX * invScale;
    const float invBufH = bufH_ > 1 ? 1.0f / static_cast<float>(bufH_ - 1) : 0.0f;

    const int lSat = std::clamp(static_cast<int>(leftSat * 256.0f + 0.5f), 0, 256);
    const int rSat = std::clamp(static_cast<int>(rightSat * 256.0f + 0.5f), 0, 256);
    const uint32_t lKeep = 255u - leftDimAlpha;
    const uint32_t rKeep = 255u - rightDimAlpha;

    const float lZoom = std::max(1.0f, leftZoom);
    const float rZoom = std::max(1.0f, rightZoom);
    const float lStepX = (static_cast<float>(leftColor.w) / static_cast<float>(bufW_)) / lZoom;
    const float lStepY = (static_cast<float>(leftColor.h) / static_cast<float>(bufH_)) / lZoom;
    const float rStepX = (static_cast<float>(rightColor.w) / static_cast<float>(bufW_)) / rZoom;
    const float rStepY = (static_cast<float>(rightColor.h) / static_cast<float>(bufH_)) / rZoom;

    const float lAnchorX = static_cast<float>(leftColor.w) * 0.3380f;
    const float lAnchorY = static_cast<float>(leftColor.h) * 0.5050f;
    const float rAnchorX = static_cast<float>(rightColor.w) * 0.6418f;
    const float rAnchorY = static_cast<float>(rightColor.h) * 0.5050f;

    const float lStartX = lAnchorX - static_cast<float>(bufW_) * 0.3380f * lStepX;
    const float lStartY = lAnchorY - static_cast<float>(bufH_) * 0.5050f * lStepY;
    const float rStartX = rAnchorX - static_cast<float>(bufW_) * 0.6418f * rStepX;
    const float rStartY = rAnchorY - static_cast<float>(bufH_) * 0.5050f * rStepY;

    // Divider geometry in buffer pixels
    const float glowRadius = std::max(6.0f, 22.0f * invScale);
    const float coreRadius = std::max(1.0f, 2.2f * invScale);
    const float invGlow = 1.0f / glowRadius;
    const uint32_t glowA = alphaOf(dividerGlow);
    const uint32_t glowR = dividerGlow & 0xFFu;
    const uint32_t glowG = (dividerGlow >> 8) & 0xFFu;
    const uint32_t glowB = (dividerGlow >> 16) & 0xFFu;
    const uint32_t coreA = alphaOf(dividerCore);
    const uint32_t coreR = dividerCore & 0xFFu;
    const uint32_t coreG = (dividerCore >> 8) & 0xFFu;
    const uint32_t coreB = (dividerCore >> 16) & 0xFFu;

    const int lMaxX = leftColor.w - 1;
    const int lMaxY = leftColor.h - 1;
    const int rMaxX = rightColor.w - 1;
    const int rMaxY = rightColor.h - 1;

    // Dark floor color rgba(10, 12, 14) for dimAlpha blending
    constexpr uint32_t kDimR = 10u, kDimG = 12u, kDimB = 14u;
    const bool lBilinear = (leftColor.w < bufW_ || leftColor.h < bufH_);
    const bool rBilinear = (rightColor.w < bufW_ || rightColor.h < bufH_);

    auto finishPixel = [](uint32_t r, uint32_t g, uint32_t b, int sat, uint32_t dimKeep, uint32_t dimA,
                          bool useGray, uint32_t preLuma) -> uint32_t {
        if (sat < 256) {
            const uint32_t luma = useGray ? preLuma : ((54u * r + 183u * g + 19u * b) >> 8);
            const uint32_t inv = static_cast<uint32_t>(256 - sat);
            const uint32_t s = static_cast<uint32_t>(sat);
            r = (r * s + luma * inv) >> 8;
            g = (g * s + luma * inv) >> 8;
            b = (b * s + luma * inv) >> 8;
        }
        if (dimA > 0) {
            r = div255(r * dimKeep + kDimR * dimA);
            g = div255(g * dimKeep + kDimG * dimA);
            b = div255(b * dimKeep + kDimB * dimA);
        }
        return 0xFF000000u | (b << 16) | (g << 8) | r;
    };

    auto sampleNearest = [&](const Image& col, const Image& gray, bool hasGray, int sx, int sy, int sat,
                             uint32_t dimKeep, uint32_t dimA) -> uint32_t {
        const size_t idx = static_cast<size_t>(sy) * static_cast<size_t>(col.w) + static_cast<size_t>(sx);
        const uint32_t c = col.px[idx];
        return finishPixel(c & 0xFFu, (c >> 8) & 0xFFu, (c >> 16) & 0xFFu, sat, dimKeep, dimA,
                           hasGray, hasGray ? (gray.px[idx] & 0xFFu) : 0u);
    };

    auto sampleBilinear = [&](const Image& col, const Image& gray, bool hasGray, int sx0, int sx1, uint32_t fx,
                              int sy0, int sy1, uint32_t fy, int sat, uint32_t dimKeep, uint32_t dimA) -> uint32_t {
        const uint32_t ifx = 16u - fx;
        const uint32_t ify = 16u - fy;
        const uint32_t* row0 = col.px.data() + static_cast<size_t>(sy0) * static_cast<size_t>(col.w);
        const uint32_t* row1 = col.px.data() + static_cast<size_t>(sy1) * static_cast<size_t>(col.w);
        const uint32_t c00 = row0[sx0], c10 = row0[sx1];
        const uint32_t c01 = row1[sx0], c11 = row1[sx1];
        const uint32_t r = ((((c00 & 0xFFu) * ifx + (c10 & 0xFFu) * fx) >> 4) * ify +
                            (((c01 & 0xFFu) * ifx + (c11 & 0xFFu) * fx) >> 4) * fy) >> 4;
        const uint32_t g = (((((c00 >> 8) & 0xFFu) * ifx + ((c10 >> 8) & 0xFFu) * fx) >> 4) * ify +
                            ((((c01 >> 8) & 0xFFu) * ifx + ((c11 >> 8) & 0xFFu) * fx) >> 4) * fy) >> 4;
        const uint32_t b = (((((c00 >> 16) & 0xFFu) * ifx + ((c10 >> 16) & 0xFFu) * fx) >> 4) * ify +
                            ((((c01 >> 16) & 0xFFu) * ifx + ((c11 >> 16) & 0xFFu) * fx) >> 4) * fy) >> 4;
        uint32_t preLuma = 0;
        if (sat < 256 && hasGray) {
            const uint32_t* g0 = gray.px.data() + static_cast<size_t>(sy0) * static_cast<size_t>(gray.w);
            const uint32_t* g1 = gray.px.data() + static_cast<size_t>(sy1) * static_cast<size_t>(gray.w);
            preLuma = ((((g0[sx0] & 0xFFu) * ifx + (g0[sx1] & 0xFFu) * fx) >> 4) * ify +
                       (((g1[sx0] & 0xFFu) * ifx + (g1[sx1] & 0xFFu) * fx) >> 4) * fy) >> 4;
        }
        return finishPixel(r, g, b, sat, dimKeep, dimA, hasGray, preLuma);
    };

    // Precompute x-sample lookup tables (stack-allocated for <= 2048 width, zero per-frame heap alloc)
    int lStack0[2048], lStack1[2048], rStack0[2048], rStack1[2048];
    uint8_t lFracStack[2048], rFracStack[2048];
    std::vector<int> lHeap0, lHeap1, rHeap0, rHeap1;
    std::vector<uint8_t> lFracHeap, rFracHeap;
    int* lMapX0 = bufW_ <= 2048 ? lStack0 : (lHeap0.resize(static_cast<size_t>(bufW_)), lHeap0.data());
    int* lMapX1 = bufW_ <= 2048 ? lStack1 : (lHeap1.resize(static_cast<size_t>(bufW_)), lHeap1.data());
    uint8_t* lFracX = bufW_ <= 2048 ? lFracStack : (lFracHeap.resize(static_cast<size_t>(bufW_)), lFracHeap.data());
    int* rMapX0 = bufW_ <= 2048 ? rStack0 : (rHeap0.resize(static_cast<size_t>(bufW_)), rHeap0.data());
    int* rMapX1 = bufW_ <= 2048 ? rStack1 : (rHeap1.resize(static_cast<size_t>(bufW_)), rHeap1.data());
    uint8_t* rFracX = bufW_ <= 2048 ? rFracStack : (rFracHeap.resize(static_cast<size_t>(bufW_)), rFracHeap.data());
    for (int x = 0; x < bufW_; ++x) {
        const float lx = std::clamp(lStartX + static_cast<float>(x) * lStepX, 0.0f, static_cast<float>(lMaxX));
        const int lx0 = static_cast<int>(lx);
        lMapX0[x] = lx0;
        lMapX1[x] = std::min(lx0 + 1, lMaxX);
        lFracX[x] = static_cast<uint8_t>((lx - static_cast<float>(lx0)) * 16.0f + 0.5f);

        const float rx = std::clamp(rStartX + static_cast<float>(x) * rStepX, 0.0f, static_cast<float>(rMaxX));
        const int rx0 = static_cast<int>(rx);
        rMapX0[x] = rx0;
        rMapX1[x] = std::min(rx0 + 1, rMaxX);
        rFracX[x] = static_cast<uint8_t>((rx - static_cast<float>(rx0)) * 16.0f + 0.5f);
    }

    for (int y = 0; y < bufH_; ++y) {
        uint32_t* __restrict__ row = &px_[static_cast<size_t>(y) * static_cast<size_t>(bufW_)];
        const float tY = static_cast<float>(y) * invBufH;
        const float splitX = topX + (botX - topX) * tY;
        const float ly = std::clamp(lStartY + static_cast<float>(y) * lStepY, 0.0f, static_cast<float>(lMaxY));
        const int lsy0 = static_cast<int>(ly);
        const int lsy1 = std::min(lsy0 + 1, lMaxY);
        const uint32_t lfy = static_cast<uint32_t>((ly - static_cast<float>(lsy0)) * 16.0f + 0.5f);

        const float ry = std::clamp(rStartY + static_cast<float>(y) * rStepY, 0.0f, static_cast<float>(rMaxY));
        const int rsy0 = static_cast<int>(ry);
        const int rsy1 = std::min(rsy0 + 1, rMaxY);
        const uint32_t rfy = static_cast<uint32_t>((ry - static_cast<float>(rsy0)) * 16.0f + 0.5f);

        auto sampleLeftAt = [&](int x) -> uint32_t {
            if (lBilinear) {
                return sampleBilinear(leftColor, leftGray, hasLeftGray, lMapX0[x], lMapX1[x], lFracX[x],
                                      lsy0, lsy1, lfy, lSat, lKeep, leftDimAlpha);
            }
            return sampleNearest(leftColor, leftGray, hasLeftGray, lMapX0[x], lsy0, lSat, lKeep, leftDimAlpha);
        };
        auto sampleRightAt = [&](int x) -> uint32_t {
            if (rBilinear) {
                return sampleBilinear(rightColor, rightGray, hasRightGray, rMapX0[x], rMapX1[x], rFracX[x],
                                      rsy0, rsy1, rfy, rSat, rKeep, rightDimAlpha);
            }
            return sampleNearest(rightColor, rightGray, hasRightGray, rMapX0[x], rsy0, rSat, rKeep, rightDimAlpha);
        };

        const int pureLeftEnd = std::clamp(static_cast<int>(std::floor(splitX - glowRadius)), 0, bufW_);
        const int pureRightStart = std::clamp(static_cast<int>(std::ceil(splitX + glowRadius)), pureLeftEnd, bufW_);

        // Fast pure left span
        for (int x = 0; x < pureLeftEnd; ++x) {
            row[x] = sampleLeftAt(x);
        }

        // Diagonal seam & glow band
        for (int x = pureLeftEnd; x < pureRightStart; ++x) {
            const float dx = static_cast<float>(x) + 0.5f - splitX;
            uint32_t p;
            if (dx <= -1.0f) {
                p = sampleLeftAt(x);
            } else if (dx >= 1.0f) {
                p = sampleRightAt(x);
            } else {
                const uint32_t lp = sampleLeftAt(x);
                const uint32_t rp = sampleRightAt(x);
                const uint32_t wt = static_cast<uint32_t>(std::clamp((dx + 1.0f) * 0.5f, 0.0f, 1.0f) * 255.0f + 0.5f);
                const uint32_t rr = lerp8(lp & 0xFFu, rp & 0xFFu, wt);
                const uint32_t rg = lerp8((lp >> 8) & 0xFFu, (rp >> 8) & 0xFFu, wt);
                const uint32_t rb = lerp8((lp >> 16) & 0xFFu, (rp >> 16) & 0xFFu, wt);
                p = 0xFF000000u | (rb << 16) | (rg << 8) | rr;
            }
            const float adx = std::fabs(dx);
            if (adx < glowRadius) {
                uint32_t pr = p & 0xFFu;
                uint32_t pg = (p >> 8) & 0xFFu;
                uint32_t pb = (p >> 16) & 0xFFu;
                // Soft quadratic falloff outer glow (additive feel)
                const float gNorm = 1.0f - adx * invGlow;
                const uint32_t ga = div255(glowA * static_cast<uint32_t>(gNorm * gNorm * 255.0f));
                if (ga > 0) {
                    pr = std::min(255u, pr + div255(glowR * ga));
                    pg = std::min(255u, pg + div255(glowG * ga));
                    pb = std::min(255u, pb + div255(glowB * ga));
                }
                if (adx < coreRadius) {
                    const float cNorm = 1.0f - adx / coreRadius;
                    const uint32_t ca = div255(coreA * static_cast<uint32_t>(std::clamp(cNorm * 1.4f, 0.0f, 1.0f) * 255.0f));
                    const uint32_t cinv = 255u - ca;
                    pr = div255(coreR * ca + pr * cinv);
                    pg = div255(coreG * ca + pg * cinv);
                    pb = div255(coreB * ca + pb * cinv);
                }
                p = 0xFF000000u | (pb << 16) | (pg << 8) | pr;
            }
            row[x] = p;
        }

        // Fast pure right span
        for (int x = pureRightStart; x < bufW_; ++x) {
            row[x] = sampleRightAt(x);
        }
    }
}

}  // namespace xc::ui

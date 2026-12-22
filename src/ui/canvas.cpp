// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP
#include <cstdint>
#include "ui/canvas.h"

#include <algorithm>
#include <cmath>
#include <cstring>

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

    if (radius <= kMaxLutRadius) {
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
    uint32_t opaqueVal = c | 0xFF000000u;
    for (int y = b.y; y < b.y + b.h; ++y) {
        uint32_t* row = &px_[static_cast<size_t>(y) * bufW_];
        bool cornerRow = radius > 0 && (y < r.y + radius || y >= r.y + r.h - radius);
        if (!cornerRow) {
            if (a >= 255) {
                std::fill_n(&row[b.x], b.w, opaqueVal);
            } else {
                const uint32_t s_rb = (c & 0x00FF00FFu) * a + 0x00800080u;
                const uint32_t s_g = (c & 0x0000FF00u) * a + 0x00008000u;
                const uint32_t inv = 255 - a;
                for (int x = b.x; x < b.x + b.w; ++x) {
                    const uint32_t d = row[x];
                    if ((d >> 24) == 255) {
                        const uint32_t rb = ((s_rb + (d & 0x00FF00FFu) * inv) >> 8) & 0x00FF00FFu;
                        const uint32_t g = ((s_g + (d & 0x0000FF00u) * inv) >> 8) & 0x0000FF00u;
                        row[x] = 0xFF000000u | rb | g;
                    } else {
                        blend(row[x], c, a);
                    }
                }
            }
        } else {
            int leftEnd = std::min(b.x + b.w, r.x + radius);
            int rightStart = std::max(b.x, r.x + r.w - radius);
            for (int x = b.x; x < b.x + b.w; ++x) {
                uint32_t cov = 255;
                if (x < leftEnd || x >= rightStart) cov = cornerCoverage(r, radius, x, y);
                blend(row[x], c, (a * cov + 127) / 255);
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
    if (b.w <= 0 || b.h <= 0 || a == 0) return;
    Rect inner{r.x + t, r.y + t, r.w - 2 * t, r.h - 2 * t};
    int innerRadius = std::max(0, radius - t);

    int holeX0 = inner.x + innerRadius;
    int holeX1 = inner.x + inner.w - innerRadius;
    int holeY0 = inner.y + innerRadius;
    int holeY1 = inner.y + inner.h - innerRadius;

    for (int y = b.y; y < b.y + b.h; ++y) {
        uint32_t* row = &px_[static_cast<size_t>(y) * bufW_];
        bool inHoleY = (y >= holeY0 && y < holeY1 && holeX1 > holeX0);

        for (int x = b.x; x < b.x + b.w; ++x) {
            if (inHoleY && x == holeX0) {
                x = holeX1 - 1;
                continue;
            }
            uint32_t outer = radius == 0 ? 255 : cornerCoverage(r, radius, x, y);
            uint32_t in = 0;
            if (x >= inner.x && x < inner.x + inner.w && y >= inner.y && y < inner.y + inner.h)
                in = innerRadius ? cornerCoverage(inner, innerRadius, x, y) : 255;
            uint32_t cov = outer > in ? outer - in : 0;
            if (cov) blend(row[x], c, (a * cov + 127) / 255);
        }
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
        if (a >= 255) {
            std::fill_n(&row[b.x], b.w, c | 0xFF000000u);
        } else {
            uint32_t s_rb = (c & 0x00FF00FFu) * a + 0x00800080u;
            uint32_t s_g  = (c & 0x0000FF00u) * a + 0x00008000u;
            uint32_t inv  = 255 - a;
            for (int x = b.x; x < b.x + b.w; ++x) {
                uint32_t d = row[x];
                uint32_t rb = ((s_rb + (d & 0x00FF00FFu) * inv) >> 8) & 0x00FF00FFu;
                uint32_t g  = ((s_g  + (d & 0x0000FF00u) * inv) >> 8) & 0x0000FF00u;
                row[x] = 0xFF000000u | rb | g;
            }
        }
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
    if (scaleDiv_ > 1) {
        const float inv = 1.0f / static_cast<float>(scaleDiv_);
        cx *= inv;
        cy *= inv;
        radius *= inv;
    }
    Rect r{static_cast<int>(cx - radius - 1), static_cast<int>(cy - radius - 1), static_cast<int>(radius * 2 + 3),
           static_cast<int>(radius * 2 + 3)};
    Rect b = intersect(r, bufClip_);
    uint32_t a = alphaOf(c);
    for (int y = b.y; y < b.y + b.h; ++y)
        for (int x = b.x; x < b.x + b.w; ++x) {
            float dx = x + 0.5f - cx, dy = y + 0.5f - cy;
            uint32_t cov = clampCoverage(radius + 0.5f - std::sqrt(dx * dx + dy * dy));
            if (cov) blend(px_[static_cast<size_t>(y) * bufW_ + x], c, (a * cov + 127) / 255);
        }
}

void Canvas::strokeCircle(float cx, float cy, float radius, float thickness, Color c) {
    if (scaleDiv_ > 1) {
        const float inv = 1.0f / static_cast<float>(scaleDiv_);
        cx *= inv;
        cy *= inv;
        radius *= inv;
        thickness = std::max(1.0f, thickness * inv);
    }
    float outer = radius + thickness / 2, inner = radius - thickness / 2;
    Rect r{static_cast<int>(cx - outer - 1), static_cast<int>(cy - outer - 1), static_cast<int>(outer * 2 + 3),
           static_cast<int>(outer * 2 + 3)};
    Rect b = intersect(r, bufClip_);
    uint32_t a = alphaOf(c);
    for (int y = b.y; y < b.y + b.h; ++y)
        for (int x = b.x; x < b.x + b.w; ++x) {
            float dx = x + 0.5f - cx, dy = y + 0.5f - cy;
            float d = std::sqrt(dx * dx + dy * dy);
            uint32_t cov = std::min(clampCoverage(outer + 0.5f - d), clampCoverage(d - inner + 0.5f));
            if (!cov) continue;
            blend(px_[static_cast<size_t>(y) * bufW_ + x], c, (a * cov + 127) / 255);
        }
}

void Canvas::strokeArc(float cx, float cy, float radius, float thickness, float start, float sweep, Color c, bool fadeTail) {
    if (sweep >= 2 * kPi - 0.01f && !fadeTail) {
        strokeCircle(cx, cy, radius, thickness, c);
        return;
    }
    if (scaleDiv_ > 1) {
        const float inv = 1.0f / static_cast<float>(scaleDiv_);
        cx *= inv;
        cy *= inv;
        radius *= inv;
        thickness = std::max(1.0f, thickness * inv);
    }
    float outer = radius + thickness / 2, inner = radius - thickness / 2;
    Rect r{static_cast<int>(cx - outer - 1), static_cast<int>(cy - outer - 1), static_cast<int>(outer * 2 + 3),
           static_cast<int>(outer * 2 + 3)};
    Rect b = intersect(r, bufClip_);
    uint32_t a = alphaOf(c);
    start = std::fmod(start, 2 * kPi);
    if (start < 0) start += 2 * kPi;
    for (int y = b.y; y < b.y + b.h; ++y)
        for (int x = b.x; x < b.x + b.w; ++x) {
            float dx = x + 0.5f - cx, dy = y + 0.5f - cy;
            float d = std::sqrt(dx * dx + dy * dy);
            uint32_t cov = std::min(clampCoverage(outer + 0.5f - d), clampCoverage(d - inner + 0.5f));
            if (!cov) continue;
            float ang = std::atan2(dy, dx);
            if (ang < 0) ang += 2 * kPi;
            float rel = ang - start;
            if (rel < 0) rel += 2 * kPi;
            if (rel > sweep) continue;
            uint32_t blendAlpha = (a * cov + 127) / 255;
            if (fadeTail && sweep > 0.001f) {
                uint32_t fade = static_cast<uint32_t>(255 * (0.25f + 0.75f * rel / sweep));
                blendAlpha = (blendAlpha * fade) / 255;
            }
            blend(px_[static_cast<size_t>(y) * bufW_ + x], c, blendAlpha);
        }
}

void Canvas::line(float x0, float y0, float x1, float y1, float thickness, Color c) {
    if (scaleDiv_ > 1) {
        const float inv = 1.0f / static_cast<float>(scaleDiv_);
        x0 *= inv;
        y0 *= inv;
        x1 *= inv;
        y1 *= inv;
        thickness = std::max(1.0f, thickness * inv);
    }
    float half = thickness / 2;
    Rect r{static_cast<int>(std::min(x0, x1) - half - 1), static_cast<int>(std::min(y0, y1) - half - 1),
           static_cast<int>(std::fabs(x1 - x0) + thickness + 3), static_cast<int>(std::fabs(y1 - y0) + thickness + 3)};
    Rect b = intersect(r, bufClip_);
    float vx = x1 - x0, vy = y1 - y0, len2 = vx * vx + vy * vy;
    uint32_t a = alphaOf(c);
    for (int y = b.y; y < b.y + b.h; ++y)
        for (int x = b.x; x < b.x + b.w; ++x) {
            float px = x + 0.5f - x0, py = y + 0.5f - y0;
            float t = len2 > 0 ? std::clamp((px * vx + py * vy) / len2, 0.0f, 1.0f) : 0;
            float dx = px - t * vx, dy = py - t * vy;
            uint32_t cov = clampCoverage(half + 0.5f - std::sqrt(dx * dx + dy * dy));
            if (cov) blend(px_[static_cast<size_t>(y) * bufW_ + x], c, (a * cov + 127) / 255);
        }
}

void Canvas::drawImage(const Image& img, int x, int y, uint8_t opacity, int radius) {
    if (img.w <= 0 || img.h <= 0 || opacity == 0) return;
    if (scaleDiv_ <= 1) {
        Rect r{x, y, img.w, img.h};
        Rect b = intersect(r, bufClip_);
        if (b.w <= 0 || b.h <= 0) return;
        bool circle = radius < 0;
        if (circle) radius = std::min(img.w, img.h) / 2;
        radius = std::min(radius, std::min(img.w, img.h) / 2);
        for (int yy = b.y; yy < b.y + b.h; ++yy) {
            uint32_t* row = &px_[static_cast<size_t>(yy) * bufW_];
            const uint32_t* src = &img.px[static_cast<size_t>(yy - y) * img.w];
            bool cornerRow = radius > 0 && (circle || yy < y + radius || yy >= y + img.h - radius);
            if (!cornerRow && img.opaque) {
                if (opacity >= 255) {
                    std::memcpy(&row[b.x], &src[b.x - x], static_cast<size_t>(b.w) * sizeof(uint32_t));
                } else {
                    for (int xx = b.x; xx < b.x + b.w; ++xx) {
                        blend(row[xx], src[xx - x], opacity);
                    }
                }
                continue;
            }
            for (int xx = b.x; xx < b.x + b.w; ++xx) {
                uint32_t s = src[xx - x];
                uint32_t a = (alphaOf(s) * opacity + 127) / 255;
                if (cornerRow && (circle || xx < x + radius || xx >= x + img.w - radius))
                    a = a * cornerCoverage(r, radius, xx, yy) / 255;
                blend(row[xx], s, a);
            }
        }
        return;
    }

    Rect r = toBufRect({x, y, img.w, img.h});
    Rect b = intersect(r, bufClip_);
    if (b.w <= 0 || b.h <= 0) return;
    bool circle = radius < 0;
    int bradius = circle ? (std::min(r.w, r.h) / 2) : (radius > 0 ? std::max(1, radius / scaleDiv_) : 0);
    bradius = std::min(bradius, std::min(r.w, r.h) / 2);
    const int s = scaleDiv_;
    for (int yy = b.y; yy < b.y + b.h; ++yy) {
        uint32_t* row = &px_[static_cast<size_t>(yy) * bufW_];
        const int sy0 = std::clamp((yy - r.y) * s, 0, img.h - 1);
        const int sy1 = std::min(sy0 + 1, img.h - 1);
        const uint32_t* src0 = &img.px[static_cast<size_t>(sy0) * img.w];
        const uint32_t* src1 = &img.px[static_cast<size_t>(sy1) * img.w];
        bool cornerRow = bradius > 0 && (circle || yy < r.y + bradius || yy >= r.y + r.h - bradius);
        for (int xx = b.x; xx < b.x + b.w; ++xx) {
            const int sx0 = std::clamp((xx - r.x) * s, 0, img.w - 1);
            uint32_t pxSample;
            if (s == 2 && sx0 + 1 < img.w && sy0 + 1 < img.h) {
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
            if (!cornerRow && img.opaque && opacity >= 255) {
                row[xx] = pxSample | 0xFF000000u;
                continue;
            }
            uint32_t a = img.opaque ? opacity : (alphaOf(pxSample) * opacity + 127) / 255;
            if (cornerRow && (circle || xx < r.x + bradius || xx >= r.x + r.w - bradius))
                a = a * cornerCoverage(r, bradius, xx, yy) / 255;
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
        for (int yy = b.y; yy < b.y + b.h; ++yy) {
            uint32_t* row = &px_[static_cast<size_t>(yy) * bufW_];
            const uint8_t* m = mask + static_cast<size_t>(yy - y) * stride;
            for (int xx = b.x; xx < b.x + b.w; ++xx) {
                uint32_t cov = m[xx - x];
                if (cov) blend(row[xx], c, (a * cov + 127) / 255);
            }
        }
        return;
    }

    Rect r = toBufRect({x, y, mw, mh});
    Rect b = intersect(r, bufClip_);
    if (b.w <= 0 || b.h <= 0) return;
    const int s = scaleDiv_;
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
            if (cov) blend(row[xx], c, (a * cov + 127) / 255);
        }
    }
}

}  // namespace xc::ui

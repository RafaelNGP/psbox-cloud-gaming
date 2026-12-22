// SPDX-License-Identifier: GPL-3.0-or-later
// Tickers and other sideways-scrolling text: the interpolation model tears thin
// strokes that move fast. Where one horizontal shift explains a whole tile of
// two pictures, the in-between one is the newer picture shifted by half of it.
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <vector>

namespace xc::media {

constexpr int kScrollTileW = 160, kScrollTileH = 12, kScrollMax = 96;
constexpr int kScrollSearches = 48;  // full searches per picture, to bound the time

// Pixels of the tile that `cur` does not explain as `prev` moved right by `dx`,
// looking at every `step`th row. Within the range of the two neighbours counts
// too: scaled video scrolls by fractions of a pixel. Stops past `limit`.
inline int scrollMisses(const uint8_t* prev, size_t prevStride, const uint8_t* cur, size_t curStride, int x0, int x1,
                        int rows, int width, int dx, int limit, int step = 1) {
    const int from = std::max({x0, dx + 1, 0}), to = std::min({x1, width + dx - 1, width});
    int misses = 0;
    for (int r = step / 2; r < rows && misses <= limit; r += step) {
        const uint8_t* __restrict a = prev + r * prevStride - dx;
        const uint8_t* __restrict c = cur + r * curStride;
        uint8_t n = 0;  // a tile is narrower than 255
        for (int x = from; x < to; ++x) {
            const uint8_t lo = std::min(a[x], std::min(a[x - 1], a[x + 1]));
            const uint8_t hi = std::max(a[x], std::max(a[x - 1], a[x + 1]));
            const uint8_t over = c[x] > hi ? c[x] - hi : 0, under = lo > c[x] ? lo - c[x] : 0;
            n += static_cast<uint8_t>(over | under) > 20;
        }
        misses += n;
    }
    return misses;
}

// How far the tile is from `prev` moved by `dx`, to choose between shifts that
// the tolerant count cannot tell apart.
inline int scrollDifference(const uint8_t* prev, size_t prevStride, const uint8_t* cur, size_t curStride, int x0, int x1,
                            int rows, int width, int dx) {
    const int from = std::max({x0, dx + 1, 0}), to = std::min({x1, width + dx - 1, width});
    int sum = 0;
    for (int r = 0; r < rows; ++r)
        for (int x = from; x < to; ++x) sum += std::abs(prev[r * prevStride + x - dx] - cur[r * curStride + x]);
    return sum / std::max(to - from, 1) ;
}

struct ScrollTile {
    int x0, x1, y, rows, dx;
};

// The tiles one horizontal shift explains. `hint` keeps the last shift found,
// tried first.
inline std::vector<ScrollTile> findScroll(const uint8_t* prevY, size_t prevStride, const uint8_t* curY, size_t curStride,
                                          int width, int height, int& hint) {
    std::vector<ScrollTile> tiles;
    int searches = 0;
    // Each picture starts lower down, so a capped search reaches every strip.
    static int startStrip = 0;
    const int strips = (height + kScrollTileH - 1) / kScrollTileH;
    startStrip = (startStrip + strips / 4 + 1) % strips;
    for (int k = 0; k < strips; ++k) {
        const int y = (startStrip + k) % strips * kScrollTileH;
        const int rows = std::min(kScrollTileH, height - y);
        const uint8_t* a = prevY + y * prevStride;
        const uint8_t* c = curY + y * curStride;
        for (int x0 = 0; x0 < width; x0 += kScrollTileW) {
            const int x1 = std::min(x0 + kScrollTileW, width);
            const int area = (x1 - x0) * rows;
            const int still = scrollMisses(a, prevStride, c, curStride, x0, x1, rows, width, 0, area);
            // Hardly anything moved, or nearly everything did (a scene, not text).
            if (still < area / 50 || still > area * 3 / 5) continue;
            // Searched on every third row, then confirmed on all of them.
            const int limit = still / 24;
            int best = 0, bestMisses = limit + 1;
            auto consider = [&](int dx) {
                if (dx == 0 || std::abs(dx) > kScrollMax) return;
                // at least half of the tile must have a source
                if (std::min(x1, width + dx) - std::max(x0, dx) < (x1 - x0) / 2) return;
                const int m = scrollMisses(a, prevStride, c, curStride, x0, x1, rows, width, dx, bestMisses, 3);
                if (m < bestMisses) best = dx, bestMisses = m;
            };
            consider(hint);
            if (bestMisses > limit / 4 && searches < kScrollSearches && ++searches)
                for (int d = 2; d <= kScrollMax; ++d) consider(-d), consider(d);
            if (!best) continue;
            if (scrollMisses(a, prevStride, c, curStride, x0, x1, rows, width, best, still / 8) > still / 8) continue;
            int closest = scrollDifference(a, prevStride, c, curStride, x0, x1, rows, width, best);
            for (int d : {best - 1, best + 1}) {
                const int diff = scrollDifference(a, prevStride, c, curStride, x0, x1, rows, width, d);
                if (diff < closest) closest = diff, best = d;
            }
            hint = best;
            tiles.push_back({x0, x1, y, rows, best});
        }
    }
    return tiles;
}

// Rewrites those tiles of `mid`, luma and interleaved chroma.
inline void applyScroll(const std::vector<ScrollTile>& tiles, const uint8_t* curY, size_t curStride, const uint8_t* curUV,
                        size_t curUVStride, uint8_t* midY, size_t midStride, uint8_t* midUV, size_t midUVStride, int width) {
    for (const ScrollTile& t : tiles) {
        const int x0 = t.x0, x1 = t.x1, y = t.y, rows = t.rows, best = t.dx;
        const uint8_t* c = curY + y * curStride;
            const int half = best / 2;  // towards zero; the content is at x + half in `cur`
            for (int r = 0; r < rows; ++r) {
                uint8_t* m = midY + (y + r) * midStride;
                const uint8_t* s = c + r * curStride;
                const int odd = best % 2;  // -1, 0 or 1: an odd shift lands between two pixels
                for (int x = x0; x < x1; ++x)
                    m[x] = (s[std::clamp(x + half, 0, width - 1)] + s[std::clamp(x + half + odd, 0, width - 1)] + 1) / 2;
            }
            const int pairs = width / 2, uvHalf = half / 2;
            for (int r = y / 2; r < (y + rows) / 2; ++r) {
                uint8_t* m = midUV + r * midUVStride;
                const uint8_t* s = curUV + r * curUVStride;
                for (int x = x0 / 2; x < x1 / 2; ++x) {
                    const int from = std::clamp(x + uvHalf, 0, pairs - 1);
                    m[x * 2] = s[from * 2], m[x * 2 + 1] = s[from * 2 + 1];
                }
            }
    }
}

}  // namespace xc::media

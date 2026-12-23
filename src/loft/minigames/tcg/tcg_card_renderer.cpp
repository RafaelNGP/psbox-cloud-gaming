// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP

#include "loft/minigames/tcg/tcg_text.h"
#include "loft/minigames/tcg/tcg_card_renderer.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <list>
#include <memory>
#include <mutex>
#include <unordered_map>

#include "ui/image_cache.h"
#include "util/fs.h"

namespace xc::loft::tcg {
namespace {

constexpr float kPi = 3.14159265358979323846f;

template <typename Key, typename Val>
struct LruCache {
    size_t capacity = 128;
    std::list<std::pair<Key, Val>> items;
    std::unordered_map<Key, typename std::list<std::pair<Key, Val>>::iterator> index;

    bool get(const Key& key, Val& out) {
        auto it = index.find(key);
        if (it == index.end()) return false;
        items.splice(items.begin(), items, it->second);
        out = it->second->second;
        return true;
    }

    void put(const Key& key, Val val) {
        auto it = index.find(key);
        if (it != index.end()) {
            it->second->second = std::move(val);
            items.splice(items.begin(), items, it->second);
            return;
        }
        items.emplace_front(key, std::move(val));
        index[items.front().first] = items.begin();
        while (items.size() > capacity) {
            index.erase(items.back().first);
            items.pop_back();
        }
    }

    void clear() {
        index.clear();
        items.clear();
    }
};

struct RenderedCardKey {
    std::string id;
    const ui::Fonts* fontsPtr = nullptr;
    const char* langSentinel = nullptr;
    int w = 0, h = 0, rad = 0;
    int fontScaleQ = 100;
    int elementCost = 0, anyCost = 0;
    int overrideAtk = -1, overrideHp = -1, overrideMaxHp = -1;
    int defAtk = 0, defHp = 0, defCost = 0;
    uint32_t extraKeywords = 0;
    uint8_t flags = 0;  // bit0=fullArt, bit1=foil, bit2=compact, bit3=showHandCost

    bool operator==(const RenderedCardKey& o) const = default;
};

struct RenderedCardKeyHash {
    size_t operator()(const RenderedCardKey& k) const noexcept {
        size_t h = std::hash<std::string>{}(k.id);
        auto mix = [&](size_t v) { h ^= v + 0x9e3779b9u + (h << 6) + (h >> 2); };
        mix(reinterpret_cast<uintptr_t>(k.fontsPtr));
        mix(reinterpret_cast<uintptr_t>(k.langSentinel));
        mix(static_cast<size_t>(k.w * 4099 + k.h));
        mix(static_cast<size_t>(k.rad * 131 + k.fontScaleQ));
        mix(static_cast<size_t>((k.elementCost << 8) ^ k.anyCost));
        mix(static_cast<size_t>((k.overrideAtk + 2) * 257 + (k.overrideHp + 2) * 17 + (k.overrideMaxHp + 2)));
        mix(static_cast<size_t>((k.defAtk << 16) ^ (k.defHp << 8) ^ k.defCost));
        mix(static_cast<size_t>(k.extraKeywords));
        mix(static_cast<size_t>(k.flags));
        return h;
    }
};

struct RenderedCardLru {
    size_t capacity = 96;
    std::list<std::pair<RenderedCardKey, std::shared_ptr<ui::Image>>> items;
    std::unordered_map<RenderedCardKey,
                       std::list<std::pair<RenderedCardKey, std::shared_ptr<ui::Image>>>::iterator,
                       RenderedCardKeyHash> index;

    std::shared_ptr<const ui::Image> get(const RenderedCardKey& key) {
        auto it = index.find(key);
        if (it == index.end()) return nullptr;
        items.splice(items.begin(), items, it->second);
        return it->second->second;
    }

    void put(RenderedCardKey key, std::shared_ptr<ui::Image> val) {
        auto it = index.find(key);
        if (it != index.end()) {
            it->second->second = std::move(val);
            items.splice(items.begin(), items, it->second);
            return;
        }
        items.emplace_front(std::move(key), std::move(val));
        index[items.front().first] = items.begin();
        while (items.size() > capacity) {
            index.erase(items.back().first);
            items.pop_back();
        }
    }

    void clear() {
        index.clear();
        items.clear();
    }
};

struct ArtCacheState {
    std::mutex mutex;
    // Key: "<cardId>|<fa:0/1>" -> raw decoded image (or empty image if missing on disk)
    LruCache<std::string, std::shared_ptr<ui::Image>> rawCache{
#if defined(XC_TARGET_WEBOS)
        64
#else
        192
#endif
    };
    // Key: "<cardId>|<fa:0/1>|<w>x<h>" -> resized cover image
    LruCache<std::string, std::shared_ptr<ui::Image>> sizedCache{
#if defined(XC_TARGET_WEBOS)
        192
#else
        448
#endif
    };
    // Pre-rendered static TCG card faces (shadow/glow/foil/shield/dim composited live on top)
    RenderedCardLru renderedCards{
#if defined(XC_TARGET_WEBOS)
        96
#else
        192
#endif
    };
    // Spent/greyscale field energy icons (released with clearTcgArtCache)
    std::unordered_map<uint64_t, std::shared_ptr<ui::Image>> grayEnergyIcons;
};

ArtCacheState& artCache() {
    static ArtCacheState s;
    return s;
}

std::shared_ptr<ui::Image> loadRawCardArt(const TcgCatalog& catalog,
                                          const std::string& cardId,
                                          bool fullArt) {
    auto& cache = artCache();
    const std::string rawKey = cardId + (fullArt ? "|1" : "|0");
    {
        std::lock_guard<std::mutex> lock(cache.mutex);
        std::shared_ptr<ui::Image> hit;
        if (cache.rawCache.get(rawKey, hit)) {
            return hit;
        }
    }

    auto decoded = std::make_shared<ui::Image>();
    std::string path;
    if (cardId == "@back")
        path = platform::assetDir() + "/loft/tcg/card_back_astrolabe.png";
    else if (cardId.compare(0, 9, "@element/") == 0)
        path = platform::assetDir() + "/loft/tcg/set01/elements/" + cardId.substr(9) + ".png";
    else if (cardId.compare(0, 4, "@ui/") == 0)
        path = platform::assetDir() + "/loft/tcg/ui/" + cardId.substr(4) + ".png";
    else
        path = catalog.resolveCardArtPath(cardId, fullArt);
    if (!path.empty()) {
        std::string bytes;
        if (fs::readFile(path, bytes)) {
            ui::Image tmp;
            if (ui::decodeImage(bytes, tmp) && tmp.w > 0 && tmp.h > 0) {
                if (cardId == "@back") {
                    // Reframe the astrolabe inside its printed border before scaling or rotating.
                    const auto original = tmp.px;
                    const int offset = static_cast<int>(std::lround(tmp.h * 0.054));
                    for (int y = 0; y < tmp.h; ++y) {
                        const float v = (y + 0.5f) / tmp.h;
                        const float vertical = std::clamp(std::min((v - 0.055f) / 0.11f,
                                                                    (0.945f - v) / 0.11f), 0.f, 1.f);
                        for (int x = 0; x < tmp.w; ++x) {
                            const float edge = static_cast<float>(std::min(x, tmp.w - 1 - x)) / tmp.w;
                            const float weight = std::clamp((edge - 0.055f) / 0.035f, 0.f, 1.f);
                            const int sourceY = y - static_cast<int>(std::lround(offset * vertical * weight));
                            tmp.px[y * tmp.w + x] = original[sourceY * tmp.w + x];
                        }
                    }
                }
                *decoded = std::move(tmp);
            }
        }
    }
    std::lock_guard<std::mutex> lock(cache.mutex);
    cache.rawCache.put(rawKey, decoded);
    return decoded;
}

std::shared_ptr<const ui::Image> loadResizedCardArt(const TcgCatalog& catalog,
                                                    const std::string& cardId,
                                                    bool fullArt,
                                                    int targetW,
                                                    int targetH) {
    if (targetW <= 0 || targetH <= 0) return nullptr;
    auto& cache = artCache();
    const std::string rawKey = cardId + (fullArt ? "|1" : "|0");
    const std::string szKey = rawKey + "|" + std::to_string(targetW) + "x" + std::to_string(targetH);

    {
        std::lock_guard<std::mutex> lock(cache.mutex);
        std::shared_ptr<ui::Image> hit;
        if (cache.sizedCache.get(szKey, hit)) {
            return (hit && hit->w > 0) ? hit : nullptr;
        }
    }

    std::shared_ptr<ui::Image> rawImg = loadRawCardArt(catalog, cardId, fullArt);
    if (!rawImg || rawImg->w <= 0 || rawImg->h <= 0) {
        std::lock_guard<std::mutex> lock(cache.mutex);
        cache.sizedCache.put(szKey, std::make_shared<ui::Image>());
        return nullptr;
    }

    auto resized = std::make_shared<ui::Image>(ui::coverResize(*rawImg, targetW, targetH));
    {
        std::lock_guard<std::mutex> lock(cache.mutex);
        cache.sizedCache.put(szKey, resized);
    }
    return resized;
}

// Filled flat-top hexagon matching blueprint .cyber-hex: (25%,4%)-(75%,4%)-(98%,50%)-(75%,96%)-(25%,96%)-(2%,50%)
void fillHexagon(ui::Canvas& canvas, int cx, int cy, int rx, int ry, ui::Color col) {
    if (rx <= 0 || ry <= 0) return;
    for (int dy = -ry; dy <= ry; ++dy) {
        const float t = std::abs(static_cast<float>(dy)) / static_cast<float>(ry);
        // Width tapers smoothly from 100% at middle to 50% at top/bottom edges
        const float halfW = static_cast<float>(rx) * (1.0f - 0.5f * t);
        const int x0 = cx - static_cast<int>(std::lround(halfW));
        const int w = std::max(1, static_cast<int>(std::lround(halfW * 2.0f)));
        canvas.fillRect({x0, cy + dy, w, 1}, col);
    }
}

void strokeHexagon(ui::Canvas& canvas, int cx, int cy, int rx, int ry, float thickness, ui::Color col) {
    const float fx = static_cast<float>(cx);
    const float fy = static_cast<float>(cy);
    const float frx = static_cast<float>(rx);
    const float fry = static_cast<float>(ry);
    const std::array<std::pair<float, float>, 6> pts = {{
        {fx - frx * 0.50f, fy - fry},
        {fx + frx * 0.50f, fy - fry},
        {fx + frx,         fy},
        {fx + frx * 0.50f, fy + fry},
        {fx - frx * 0.50f, fy + fry},
        {fx - frx,         fy},
    }};
    for (size_t i = 0; i < 6; ++i) {
        const auto& a = pts[i];
        const auto& b = pts[(i + 1) % 6];
        canvas.line(a.first, a.second, b.first, b.second, thickness, col);
    }
}

void fillDiamond(ui::Canvas& canvas, int cx, int cy, int rx, int ry, ui::Color col) {
    if (rx <= 0 || ry <= 0) return;
    for (int dy = -ry; dy <= ry; ++dy) {
        const float t = 1.0f - std::abs(static_cast<float>(dy)) / static_cast<float>(ry);
        const int hw = std::max(0, static_cast<int>(std::lround(rx * t)));
        if (hw > 0) canvas.fillRect({cx - hw, cy + dy, hw * 2, 1}, col);
    }
}

void drawElementGlyph(ui::Canvas& canvas, int cx, int cy, int r, TcgElement elem, ui::Color col, ui::Color hi) {
    switch (elem) {
        case TcgElement::Fire: {
            fillDiamond(canvas, cx, cy, static_cast<int>(r * 0.72f), r, col);
            fillDiamond(canvas, cx, cy + r / 6, static_cast<int>(r * 0.42f), static_cast<int>(r * 0.62f), hi);
            break;
        }
        case TcgElement::Frost: {
            fillDiamond(canvas, cx, cy, static_cast<int>(r * 0.85f), r, col);
            canvas.line(static_cast<float>(cx - r), static_cast<float>(cy),
                        static_cast<float>(cx + r), static_cast<float>(cy), 2.0f, hi);
            canvas.line(static_cast<float>(cx), static_cast<float>(cy - r),
                        static_cast<float>(cx), static_cast<float>(cy + r), 2.0f, hi);
            canvas.fillCircle(static_cast<float>(cx), static_cast<float>(cy), std::max(2.0f, r * 0.25f), hi);
            break;
        }
        case TcgElement::Nature: {
            fillDiamond(canvas, cx, cy, static_cast<int>(r * 0.72f), r, col);
            canvas.line(static_cast<float>(cx), static_cast<float>(cy - r * 0.7f),
                        static_cast<float>(cx), static_cast<float>(cy + r * 0.85f), 2.2f, hi);
            canvas.line(static_cast<float>(cx), static_cast<float>(cy),
                        static_cast<float>(cx + r * 0.45f), static_cast<float>(cy - r * 0.3f), 1.8f, hi);
            canvas.line(static_cast<float>(cx), static_cast<float>(cy),
                        static_cast<float>(cx - r * 0.45f), static_cast<float>(cy - r * 0.3f), 1.8f, hi);
            break;
        }
        case TcgElement::Light: {
            fillDiamond(canvas, cx, cy, r, static_cast<int>(r * 0.35f), col);
            fillDiamond(canvas, cx, cy, static_cast<int>(r * 0.35f), r, col);
            canvas.fillCircle(static_cast<float>(cx), static_cast<float>(cy), std::max(2.5f, r * 0.36f), hi);
            break;
        }
        case TcgElement::Shadow: {
            canvas.fillCircle(static_cast<float>(cx), static_cast<float>(cy), static_cast<float>(r) * 0.85f, col);
            canvas.fillCircle(static_cast<float>(cx + r * 0.34f), static_cast<float>(cy - r * 0.10f),
                              static_cast<float>(r) * 0.66f, ui::rgba(14, 18, 34, 240));
            fillDiamond(canvas, cx + r / 2, cy, std::max(2, r / 3), std::max(2, r / 3), hi);
            break;
        }
    }
}

// Intersect a child clip rectangle with the canvas's active clip rectangle so nested clips never leak outside scroll views.
ui::Rect intersectClipRect(ui::Rect a, ui::Rect b) {
    if (b.w <= 0 || b.h <= 0) return a;
    const int x0 = std::max(a.x, b.x);
    const int y0 = std::max(a.y, b.y);
    const int x1 = std::min(a.x + a.w, b.x + b.w);
    const int y1 = std::min(a.y + a.h, b.y + b.h);
    return {x0, y0, std::max(0, x1 - x0), std::max(0, y1 - y0)};
}

// Rich illustrated procedural medieval fantasy fallback when a card's PNG isn't yet present on disk
void drawProceduralFantasyArt(ui::Canvas& canvas, const TcgCardDef& def, ui::Rect artRect, bool expanded) {
    const auto& ev = elementVisual(def.element);
    const ui::Rect prevClip = canvas.clip();
    const ui::Rect clippedArt = intersectClipRect(artRect, prevClip);
    if (clippedArt.w <= 0 || clippedArt.h <= 0) return;
    canvas.setClip(clippedArt);

    // 1. Deep elemental gradient sky
    canvas.gradientV(artRect, ev.dark, ev.mid);

    const int cx = artRect.x + artRect.w / 2;
    const int cy = artRect.y + (expanded ? (artRect.h * 42) / 100 : (artRect.h * 52) / 100);
    const int minDim = std::min(artRect.w, artRect.h);

    // 2. Moon / Sun celestial halo
    const int sunX = artRect.x + (artRect.w * 70) / 100;
    const int sunY = artRect.y + (artRect.h * (expanded ? 18 : 24)) / 100;
    canvas.fillCircle(static_cast<float>(sunX), static_cast<float>(sunY), minDim * 0.24f, ui::withAlpha(ev.light, 55));
    canvas.fillCircle(static_cast<float>(sunX), static_cast<float>(sunY), minDim * 0.13f, ui::withAlpha(ui::rgba(255, 255, 255), 115));

    // 3. Layered fantasy mountain & medieval fortress silhouettes
    const int horizonY = artRect.y + (artRect.h * (expanded ? 64 : 74)) / 100;
    const int peaks = 5;
    for (int i = 0; i < peaks; ++i) {
        const int px = artRect.x + (artRect.w * (i * 2 + 1)) / (peaks * 2);
        const int ph = (minDim * (22 + ((i * 19 + static_cast<int>(def.name.size())) % 20))) / 100;
        const int pw = artRect.w / 3;
        for (int dy = 0; dy < ph && horizonY - ph + dy < artRect.y + artRect.h; ++dy) {
            const int hw = (pw * dy) / std::max(1, ph);
            canvas.fillRect({px - hw, horizonY - ph + dy, hw * 2, 1}, ui::withAlpha(ev.dark, 225));
        }
    }
    canvas.fillRect({artRect.x, horizonY, artRect.w, std::max(1, artRect.y + artRect.h - horizonY)},
                    ui::withAlpha(ui::rgba(8, 12, 24), expanded ? 210 : 185));

    // Distant tower silhouette on expanded Full-Art
    if (expanded) {
        const int tx = artRect.x + (artRect.w * 14) / 100;
        const int ty = horizonY - (minDim * 22) / 100;
        const int tw = std::max(8, minDim / 12);
        const int th = horizonY - ty;
        canvas.fillRect({tx, ty, tw, th}, ui::rgba(10, 14, 26, 235));
        fillDiamond(canvas, tx + tw / 2, ty, tw * 3 / 4, tw, ui::rgba(10, 14, 26, 235));
    }

    // 4. Central hero silhouette / fantasy emblem
    const int heroR = std::max(14, (minDim * (expanded ? 30 : 34)) / 100);
    canvas.fillCircle(static_cast<float>(cx), static_cast<float>(cy), heroR * 1.25f, ui::withAlpha(ev.color, 65));

    if (def.isBasicEnergy()) {
        canvas.strokeCircle(static_cast<float>(cx), static_cast<float>(cy), heroR * 1.38f, 2.5f, ui::withAlpha(ev.color, 210));
        canvas.strokeCircle(static_cast<float>(cx), static_cast<float>(cy), heroR * 1.15f, 1.5f, ui::withAlpha(ev.light, 170));
        drawElementGlyph(canvas, cx, cy, heroR, def.element, ev.color, ui::rgba(255, 255, 255));
    } else if (def.kind == TcgCardKind::Equipment) {
        if (def.equipSlot == TcgEquipSlot::Armor) {
            // Medieval heater shield
            fillHexagon(canvas, cx, cy, heroR, static_cast<int>(heroR * 1.05f), ui::rgba(92, 58, 33));
            strokeHexagon(canvas, cx, cy, heroR, static_cast<int>(heroR * 1.05f), 2.5f, ev.light);
            fillHexagon(canvas, cx, cy, static_cast<int>(heroR * 0.72f), static_cast<int>(heroR * 0.76f), ev.color);
            canvas.fillCircle(static_cast<float>(cx), static_cast<float>(cy), heroR * 0.25f, ui::rgba(254, 240, 138));
        } else {
            // Runed medieval blade
            canvas.line(static_cast<float>(cx - heroR), static_cast<float>(cy + heroR),
                        static_cast<float>(cx + heroR), static_cast<float>(cy - heroR),
                        std::max(4.0f, heroR * 0.28f), ev.color);
            canvas.line(static_cast<float>(cx - heroR * 0.92f), static_cast<float>(cy + heroR * 0.92f),
                        static_cast<float>(cx + heroR * 0.95f), static_cast<float>(cy - heroR * 0.95f),
                        std::max(1.8f, heroR * 0.09f), ui::rgba(255, 255, 255));
            canvas.line(static_cast<float>(cx - heroR * 0.65f), static_cast<float>(cy + heroR * 0.20f),
                        static_cast<float>(cx - heroR * 0.15f), static_cast<float>(cy + heroR * 0.70f),
                        std::max(3.5f, heroR * 0.18f), ui::rgba(250, 204, 21));
            canvas.fillCircle(static_cast<float>(cx - heroR * 0.92f), static_cast<float>(cy + heroR * 0.92f),
                              std::max(3.0f, heroR * 0.18f), ui::rgba(250, 204, 21));
        }
    } else if (def.kind == TcgCardKind::Spell || def.kind == TcgCardKind::Field || def.kind == TcgCardKind::Trap) {
        canvas.strokeCircle(static_cast<float>(cx), static_cast<float>(cy), heroR * 1.05f, 2.5f, ev.light);
        strokeHexagon(canvas, cx, cy, heroR, heroR, 2.0f, ui::rgba(255, 255, 255, 210));
        canvas.fillCircle(static_cast<float>(cx), static_cast<float>(cy), heroR * 0.48f, ev.color);
        canvas.fillCircle(static_cast<float>(cx), static_cast<float>(cy), heroR * 0.24f, ui::rgba(255, 255, 255, 235));
    } else {
        // Stylized RPG creature crest (element-distinct wings / crystal / colossus / halo / cloak)
        if (def.element == TcgElement::Fire) {
            fillDiamond(canvas, cx - heroR / 2, cy - heroR / 5, heroR * 2 / 3, heroR / 2, ev.color);
            fillDiamond(canvas, cx + heroR / 2, cy - heroR / 5, heroR * 2 / 3, heroR / 2, ev.color);
            fillDiamond(canvas, cx, cy, heroR * 2 / 3, heroR, ev.light);
            canvas.fillCircle(static_cast<float>(cx - heroR / 4), static_cast<float>(cy - heroR / 5), std::max(2.0f, heroR * 0.11f), ui::rgba(254, 240, 138));
            canvas.fillCircle(static_cast<float>(cx + heroR / 4), static_cast<float>(cy - heroR / 5), std::max(2.0f, heroR * 0.11f), ui::rgba(254, 240, 138));
        } else if (def.element == TcgElement::Frost) {
            fillDiamond(canvas, cx, cy, static_cast<int>(heroR * 0.85f), static_cast<int>(heroR * 1.15f), ev.color);
            fillDiamond(canvas, cx, cy, static_cast<int>(heroR * 0.45f), static_cast<int>(heroR * 0.72f), ui::rgba(224, 242, 254));
            canvas.fillCircle(static_cast<float>(cx - heroR / 5), static_cast<float>(cy - heroR / 6), std::max(2.0f, heroR * 0.10f), ev.dark);
            canvas.fillCircle(static_cast<float>(cx + heroR / 5), static_cast<float>(cy - heroR / 6), std::max(2.0f, heroR * 0.10f), ev.dark);
        } else if (def.element == TcgElement::Nature) {
            canvas.fillCircle(static_cast<float>(cx), static_cast<float>(cy - heroR / 5), heroR * 0.85f, ev.mid);
            canvas.strokeCircle(static_cast<float>(cx), static_cast<float>(cy - heroR / 5), heroR * 0.85f, 2.0f, ev.light);
            canvas.fillRect({cx - heroR / 3, cy - heroR / 6, (heroR * 2) / 3, heroR}, ui::rgba(120, 53, 15), 4);
            canvas.fillCircle(static_cast<float>(cx - heroR / 5), static_cast<float>(cy - heroR / 4), std::max(2.0f, heroR * 0.10f), ui::rgba(254, 240, 138));
            canvas.fillCircle(static_cast<float>(cx + heroR / 5), static_cast<float>(cy - heroR / 4), std::max(2.0f, heroR * 0.10f), ui::rgba(254, 240, 138));
        } else if (def.element == TcgElement::Light) {
            canvas.fillCircle(static_cast<float>(cx), static_cast<float>(cy - heroR / 6), heroR * 0.95f, ui::withAlpha(ev.light, 70));
            fillDiamond(canvas, cx, cy, heroR, heroR / 2, ev.color);
            canvas.fillRect({cx - heroR / 7, cy - heroR * 2 / 3, (heroR * 2) / 7, (heroR * 4) / 3}, ui::rgba(255, 255, 255, 230), 3);
            canvas.fillRect({cx - heroR / 2, cy - heroR / 4, heroR, heroR / 4}, ui::rgba(255, 255, 255, 230), 3);
        } else {
            canvas.fillCircle(static_cast<float>(cx), static_cast<float>(cy), heroR * 0.88f, ui::rgba(30, 27, 75));
            canvas.strokeCircle(static_cast<float>(cx), static_cast<float>(cy), heroR * 0.88f, 2.2f, ev.color);
            canvas.fillCircle(static_cast<float>(cx - heroR / 4), static_cast<float>(cy - heroR / 6), std::max(2.0f, heroR * 0.12f), ui::rgba(244, 114, 182));
            canvas.fillCircle(static_cast<float>(cx + heroR / 4), static_cast<float>(cy - heroR / 6), std::max(2.0f, heroR * 0.12f), ui::rgba(244, 114, 182));
        }
    }

    // Floating sparks
    uint32_t h = 2166136261u;
    for (char ch : def.id) { h ^= static_cast<uint8_t>(ch); h *= 16777619u; }
    for (int i = 0; i < 8; ++i) {
        h ^= h << 13; h ^= h >> 17; h ^= h << 5;
        const int sx = artRect.x + 8 + static_cast<int>(h % static_cast<uint32_t>(std::max(1, artRect.w - 16)));
        const int sy = artRect.y + 8 + static_cast<int>((h >> 8) % static_cast<uint32_t>(std::max(1, artRect.h - 16)));
        canvas.fillCircle(static_cast<float>(sx), static_cast<float>(sy), 1.8f + (i % 2) * 1.0f, ui::withAlpha(ev.light, 175));
    }

    canvas.setClip(prevClip);
}

// Generic Independent Foil Holographic Layer (applied identically ON TOP of ANY rarity/variant!)
void drawFoilOverlay(ui::Canvas& canvas, ui::Rect inner, float nowSeconds) {
    if (inner.w <= 8 || inner.h <= 8) return;
    const ui::Rect prevClip = canvas.clip();
    const ui::Rect clippedInner = intersectClipRect(inner, prevClip);
    if (clippedInner.w <= 0 || clippedInner.h <= 0) return;
    canvas.setClip(clippedInner);

    // Animated diagonal holographic sweep (cyan -> magenta -> pale gold -> emerald -> violet)
    const float phase = std::fmod(nowSeconds * 0.42f, 1.0f);
    const float sweepPos = -0.35f + phase * 1.70f;
    static constexpr std::array<ui::Color, 5> kPrism = {{
        ui::rgba(56, 189, 248, 36),
        ui::rgba(244, 114, 182, 42),
        ui::rgba(254, 249, 195, 58),
        ui::rgba(52, 211, 153, 38),
        ui::rgba(192, 132, 252, 38),
    }};

    const float bandW = static_cast<float>(inner.w) * 0.11f;
    for (size_t i = 0; i < kPrism.size(); ++i) {
        const float off = (static_cast<float>(i) - 2.0f) * bandW * 0.85f;
        const float cx = static_cast<float>(inner.x) + sweepPos * static_cast<float>(inner.w) + off;
        canvas.line(cx - inner.h * 0.42f, static_cast<float>(inner.y),
                    cx + inner.h * 0.42f, static_cast<float>(inner.y + inner.h),
                    bandW, kPrism[i]);
    }

    // Subtle secondary diagonal sheen
    const float sheenX = static_cast<float>(inner.x) + std::fmod(nowSeconds * 0.25f + 0.5f, 1.0f) * inner.w;
    canvas.line(sheenX - inner.h * 0.35f, static_cast<float>(inner.y),
                sheenX + inner.h * 0.35f, static_cast<float>(inner.y + inner.h),
                std::max(4.0f, bandW * 0.35f), ui::rgba(255, 255, 255, 42));

    // Twinkling holographic star sparkles (concentrated in the upper/artwork zone to keep rules text crisp)
    static constexpr std::array<std::pair<float, float>, 6> kStars = {{
        {0.18f, 0.22f}, {0.79f, 0.17f}, {0.66f, 0.44f},
        {0.26f, 0.50f}, {0.84f, 0.36f}, {0.46f, 0.28f},
    }};
    for (size_t i = 0; i < kStars.size(); ++i) {
        const float pulse = 0.5f + 0.5f * std::sin(nowSeconds * 3.8f + static_cast<float>(i) * 1.45f);
        if (pulse < 0.25f) continue;
        const int sx = inner.x + static_cast<int>(kStars[i].first * inner.w);
        const int sy = inner.y + static_cast<int>(kStars[i].second * inner.h);
        const uint8_t a = static_cast<uint8_t>(pulse * 185.0f);
        const int sr = std::max(2, inner.w / 42);
        const ui::Color sc = (i % 2 == 0) ? ui::rgba(255, 255, 255, a) : ui::rgba(254, 240, 138, a);
        canvas.fillRect({sx - sr, sy, sr * 2 + 1, 1}, sc);
        canvas.fillRect({sx, sy - sr, 1, sr * 2 + 1}, sc);
        canvas.fillCircle(static_cast<float>(sx), static_cast<float>(sy), 1.3f, sc);
    }

    canvas.setClip(prevClip);
}

std::string stripKeywordPrefix(const TcgCardDef& def) {
    static constexpr const char* kPrefixes[] = {
        // PT-BR
        "Perfurar. ", "Furtivo. ", "Drenar. ", "Congelar. ", "Guardião. ", "Ímpeto. ",
        "Perfurar.",  "Furtivo.",  "Drenar.",  "Congelar.",  "Guardião.",  "Ímpeto.",
        // EN
        "Piercing. ", "Pierce. ", "Stealth. ", "Drain. ", "Lifesteal. ", "Freeze. ", "Guard. ", "Guardian. ", "Rush. ", "Haste. ",
        "Piercing.",  "Pierce.",  "Stealth.",  "Drain.",  "Lifesteal.",  "Freeze.",  "Guard.",  "Guardian.",  "Rush.",  "Haste.",
        // ES
        "Perforar. ", "Perforación. ", "Sigilo. ", "Drenaje. ", "Guardián. ",
        "Perforar.",  "Perforación.",  "Sigilo.",  "Drenaje.",  "Guardián.",
        // FR
        "Perçant. ", "Furtif. ", "Gel. ", "Gardien. ", "Élan. ",
        "Perçant.",  "Furtif.",  "Gel.",  "Gardien.",  "Élan.",
        // DE
        "Durchbruch. ", "Tarnung. ", "Heimlich. ", "Lebensentzug. ", "Entzug. ", "Einfrieren. ", "Wächter. ", "Ansturm. ", "Eile. ",
        "Durchbruch.",  "Tarnung.",  "Heimlich.",  "Lebensentzug.",  "Entzug.",  "Einfrieren.",  "Wächter.",  "Ansturm.",  "Eile.",
        // IT
        "Perforante. ", "Drenaggio. ", "Congelare. ", "Guardiano. ", "Impeto. ",
        "Perforante.",  "Drenaggio.",  "Congelare.",  "Guardiano.",  "Impeto.",
    };
    static constexpr const char* kPlainFreezeOnly[] = {
        "Congela por 1 turno qualquer criatura que o enfrente em batalha.",
        "Freezes any creature that battles it for 1 turn.",
        "Congela por 1 turno a cualquier criatura que luche contra ella.",
        "Gèle pendant 1 tour toute créature qui l'affronte.",
        "Friert jede Kreatur im Kampf für 1 Zug ein.",
        "Congela per 1 turno qualsiasi creatura che la affronta.",
    };
    std::string out = def.text;
    if (def.effectId == TcgEffectId::OnCombatFreeze) {
        for (const char* pf : kPlainFreezeOnly) {
            const size_t len = std::char_traits<char>::length(pf);
            if (out.size() == len && out.compare(0, len, pf) == 0) {
                return "";
            }
            if (out.size() > len && out.compare(0, len, pf) == 0 && out[len] == ' ') {
                out.erase(0, len + 1);
                break;
            }
        }
    }
    bool stripped = true;
    while (stripped) {
        stripped = false;
        for (const char* pfx : kPrefixes) {
            const size_t len = std::char_traits<char>::length(pfx);
            if (out.size() >= len && out.compare(0, len, pfx) == 0) {
                out.erase(0, len);
                while (!out.empty() && out.front() == ' ') out.erase(out.begin());
                stripped = true;
                break;
            }
        }
    }
    return out;
}

void drawRarityCornerMark(ui::Canvas& canvas,
                          const ui::Fonts& fonts,
                          int rightX,
                          int centerY,
                          int px,
                          TcgRarity rarity,
                          bool outlined) {
    const char* letter = "C";
    ui::Color col = ui::rgba(164, 176, 194, 240);
    switch (rarity) {
        case TcgRarity::Legendary: letter = "L"; col = ui::rgba(250, 190, 42, 255); break;
        case TcgRarity::Epic:      letter = "E"; col = ui::rgba(192, 128, 255, 255); break;
        case TcgRarity::Rare:      letter = "R"; col = ui::rgba(96, 172, 255, 255); break;
        case TcgRarity::Uncommon:  letter = tcgText("I"); col = ui::rgba(68, 218, 132, 255); break;
        case TcgRarity::Common:    letter = "C"; col = ui::rgba(164, 176, 194, 235); break;
    }
    const int lw = fonts.bold.measure(letter, px);
    const int lx = rightX - lw;
    const int ly = centerY - px / 2;
    const int dmR = std::max(3, px / 3);
    const int dmCx = lx - dmR - 4;
    fillDiamond(canvas, dmCx, centerY, dmR + 1, dmR + 1, ui::rgba(6, 10, 20, 220));
    fillDiamond(canvas, dmCx, centerY, dmR, dmR, col);
    if (outlined) {
        drawOutlinedText(canvas, fonts.bold, letter, lx, ly, px, col, ui::rgba(6, 10, 20, 235), 1);
    } else {
        fonts.bold.draw(canvas, letter, lx, ly, px, col);
    }
}

void drawStatPills(ui::Canvas& canvas,
                   const ui::Fonts& fonts,
                   const TcgCardDef& def,
                   ui::Rect box,
                   bool isFullArt,
                   bool compact,
                   int overrideAtk,
                   int overrideHp,
                   int overrideMaxHp) {
    const auto& ev = elementVisual(def.element);
    const int atkVal = (overrideAtk >= 0) ? overrideAtk : def.atk;
    const int hpVal = (overrideHp >= 0) ? overrideHp : def.hp;
    const bool showAtk = (def.kind == TcgCardKind::Creature) ? true : (def.kind == TcgCardKind::Equipment && atkVal != 0);
    const bool showHp  = (def.kind == TcgCardKind::Creature) ? true : (def.kind == TcgCardKind::Equipment && hpVal != 0);
    const int px = std::clamp((box.h * 82) / 100, compact ? 16 : 14, 72);
    const int pillRad = std::max(5, box.h / 5);
    const int outThick = (box.h >= 34) ? 2 : 1;

    // Approved Option 4A: Borderless transparent 50% ATK (PixelLab swords + coral-red) / 50% HP (PixelLab shield + sky-blue)!
    if (showAtk || showHp) {
        const ui::Color atkFg = ui::rgba(255, 122, 122);
        const bool damaged = (overrideMaxHp > 0 && overrideHp >= 0 && overrideHp < overrideMaxHp);
        const ui::Color hpFg = damaged ? ui::rgba(253, 224, 71) : ui::rgba(104, 204, 255);

        const std::string atkLbl = (def.kind == TcgCardKind::Equipment)
                                       ? ("+" + std::to_string(atkVal))
                                       : std::to_string(atkVal);
        const std::string hpLbl = (def.kind == TcgCardKind::Equipment)
                                      ? ("+" + std::to_string(hpVal))
                                      : std::to_string(hpVal);

        auto drawStatHalf = [&](ui::Rect half, const char* iconKey, ui::Color fg, const std::string& lbl) {
            int usePx = px;
            int useIconSz = std::clamp(box.h + 2, 16, 78);
            int gap = std::max(2, useIconSz / 6);
            while (usePx > 9 && (useIconSz + gap + fonts.bold.measure(lbl, usePx)) > half.w - 4) {
                --usePx;
                useIconSz = std::max(12, std::min(useIconSz, usePx + 3));
                gap = std::max(2, useIconSz / 6);
            }
            const auto ic = loadResizedCardArt(TcgCatalog::shared(), iconKey, false, useIconSz, useIconSz);
            const int tw = fonts.bold.measure(lbl, usePx);
            const int totalW = (ic ? useIconSz + gap : 0) + tw;
            const int startX = half.x + std::max(0, (half.w - totalW) / 2);
            int curX = startX;
            if (ic) {
                const int iy = half.y + (half.h - useIconSz) / 2;
                canvas.drawImage(*ic, curX, iy);
                curX += useIconSz + gap;
            }
            const int ty = fonts.bold.centeredY(half.y, half.h, usePx);
            if (isFullArt) {
                drawOutlinedText(canvas, fonts.bold, lbl, curX, ty, usePx, fg, ui::rgba(6, 10, 20, 245), outThick);
            } else {
                fonts.bold.draw(canvas, lbl, curX + 1, ty + 1, usePx, ui::rgba(4, 8, 16, 225));
                fonts.bold.draw(canvas, lbl, curX, ty, usePx, fg);
            }
        };

        if (showAtk && showHp) {
            const int halfW = box.w / 2;
            drawStatHalf({box.x, box.y, halfW, box.h}, "@ui/icon_atk", atkFg, atkLbl);
            drawStatHalf({box.x + halfW, box.y, box.w - halfW, box.h}, "@ui/icon_hp", hpFg, hpLbl);
        } else if (showAtk) {
            drawStatHalf(box, "@ui/icon_atk", atkFg, atkLbl);
        } else {
            drawStatHalf(box, "@ui/icon_hp", hpFg, hpLbl);
        }
        return;
    }

    // Non-stat cards (Spell / Field / Trap / special Energy)
    const char* kindUpper = tcgText("CARTA");
    if (def.kind == TcgCardKind::Spell)     kindUpper = tcgText("MAGIA");
    else if (def.kind == TcgCardKind::Field) kindUpper = tcgText("CAMPO");
    else if (def.kind == TcgCardKind::Trap)  kindUpper = tcgText("ARMADILHA");
    else if (def.kind == TcgCardKind::Energy) kindUpper = tcgText("ENERGIA");
    else if (def.kind == TcgCardKind::Equipment) kindUpper = tcgText("EQUIPAMENTO");

    const ui::Color bg = isFullArt ? ui::withAlpha(ev.dark, 150) : ui::rgba(255, 255, 255, 20);
    canvas.fillRect(box, bg, pillRad);
    canvas.strokeRect(box, ui::withAlpha(ev.color, isFullArt ? 235 : 200), isFullArt ? 2 : std::max(1, box.h / 26), pillRad);
    const std::string fitted = fonts.bold.fit(kindUpper, px, box.w - 8);
    const int tw = fonts.bold.measure(fitted, px);
    const int tx = box.x + std::max(4, (box.w - tw) / 2);
    const int ty = fonts.bold.centeredY(box.y, box.h, px);
    if (isFullArt) {
        drawOutlinedText(canvas, fonts.bold, fitted, tx, ty, px, ui::rgba(255, 255, 255), ui::rgba(6, 10, 20, 240), outThick);
    } else {
        fonts.bold.draw(canvas, fitted, tx, ty, px, ev.light);
    }
}

} // namespace

void drawOutlinedText(ui::Canvas& canvas,
                      const ui::Font& font,
                      const std::string& text,
                      int x,
                      int y,
                      int px,
                      ui::Color fg,
                      ui::Color outline,
                      int thickness) {
    if (text.empty()) return;
    const int t = std::clamp(thickness, 1, 3);
    for (int dy = -t; dy <= t; ++dy) {
        for (int dx = -t; dx <= t; ++dx) {
            if (dx == 0 && dy == 0) continue;
            if (t >= 2 && std::abs(dx) + std::abs(dy) > t + 1) continue;
            font.draw(canvas, text, x + dx, y + dy, px, outline);
        }
    }
    font.draw(canvas, text, x, y, px, fg);
}

void drawOutlinedTruncatedText(ui::Canvas& canvas,
                               const ui::Font& font,
                               const std::string& text,
                               int x,
                               int y,
                               int px,
                               int maxWidth,
                               ui::Color fg,
                               ui::Color outline,
                               int thickness) {
    if (text.empty() || maxWidth <= 0) return;
    const std::string fitted = font.fit(text, px, maxWidth);
    drawOutlinedText(canvas, font, fitted, x, y, px, fg, outline, thickness);
}

void drawTcgElementIcon(ui::Canvas& canvas, int cx, int cy, int radius, TcgElement element) {
    static const std::array<std::string, kElementCount> keys{
        "@element/fire", "@element/frost", "@element/nature", "@element/light", "@element/shadow"
    };
    const auto icon = loadResizedCardArt(TcgCatalog::shared(), keys[static_cast<size_t>(element)],
                                        false, radius * 2, radius * 2);
    if (icon) {
        canvas.drawImage(*icon, cx - radius, cy - radius);
    } else {
        const auto& ev = elementVisual(element);
        drawElementGlyph(canvas, cx, cy, radius, element, ui::rgba(255, 255, 255), ev.light);
    }
}

void drawTcgKeywordToken(ui::Canvas& canvas, int cx, int cy, int size, uint32_t keywords, bool focused) {
    const char* key = nullptr;
    if (keywords & kKwGuard) key = "@ui/token_guard";
    else if (keywords & kKwRush) key = "@ui/token_rush";
    else if (keywords & kKwPierce) key = "@ui/token_pierce";
    else if (keywords & kKwFreeze) key = "@ui/token_freeze";
    else if (keywords & kKwStealth) key = "@ui/token_stealth";
    else if (keywords & kKwLifesteal) key = "@ui/token_lifesteal";
    if (!key || size <= 0) return;

    const float r = static_cast<float>(size) * 0.5f;
    if (focused) {
        canvas.fillCircle(static_cast<float>(cx), static_cast<float>(cy), r + 5.0f, ui::rgba(253, 224, 71, 145));
        canvas.strokeCircle(static_cast<float>(cx), static_cast<float>(cy), r + 3.0f, 2.5f, ui::rgba(253, 224, 71, 255));
    }
    const auto tok = loadResizedCardArt(TcgCatalog::shared(), key, false, size, size);
    if (tok) {
        canvas.drawImage(*tok, cx - size / 2, cy - size / 2);
    } else {
        canvas.fillCircle(static_cast<float>(cx), static_cast<float>(cy), r, ui::rgba(180, 130, 48, 240));
    }
}

void drawTcgUiIcon(ui::Canvas& canvas, const char* name, int x, int y, int w, int h) {
    if (!name || w <= 0 || h <= 0) return;
    const auto ic = loadResizedCardArt(TcgCatalog::shared(), std::string("@ui/") + name, false, w, h);
    if (ic) canvas.drawImage(*ic, x, y);
}

void drawElementHexBadge(ui::Canvas& canvas,
                         const ui::Fonts& fonts,
                         int cx, int cy, int radius,
                         TcgElement elem,
                         const std::string& label,
                         bool spent) {
    const auto& ev = elementVisual(elem);
    if (!spent) {
        // Vivid glowing elemental aura + bright golden-white rim for READY available energy!
        fillHexagon(canvas, cx, cy, radius + 5, radius + 5, ui::withAlpha(ev.color, 52));
        fillHexagon(canvas, cx, cy, radius + 2, radius + 2, ui::withAlpha(ev.light, 120));
        fillHexagon(canvas, cx, cy, radius, radius, ev.color);
        strokeHexagon(canvas, cx, cy, radius, radius, 2.0f, ui::rgba(255, 248, 214, 245));
    } else {
        // Unmistakably dark, desaturated, spent energy state
        fillHexagon(canvas, cx, cy, radius, radius, ui::rgba(26, 32, 44, 232));
        strokeHexagon(canvas, cx, cy, radius, radius, 1.3f, ui::rgba(78, 88, 106, 145));
    }

    if (!label.empty()) {
        const int px = std::clamp(radius + 2, 11, 34);
        const int tw = fonts.bold.measure(label, px);
        const ui::Color ink = spent ? ui::rgba(110, 120, 138) : ui::rgba(255, 255, 255);
        fonts.bold.draw(canvas, label, cx - tw / 2, fonts.bold.centeredY(cy - radius, radius * 2, px), px, ink);
    } else {
        drawTcgElementIcon(canvas, cx, cy, std::max(4, radius - 2), elem);
        if (spent) {
            fillHexagon(canvas, cx, cy, radius - 1, radius - 1, ui::rgba(14, 18, 28, 165));
            const float d = static_cast<float>(radius) * 0.62f;
            canvas.line(static_cast<float>(cx) - d, static_cast<float>(cy) + d,
                        static_cast<float>(cx) + d, static_cast<float>(cy) - d,
                        2.0f, ui::rgba(148, 163, 184, 180));
        }
    }
}

void drawFieldEnergyIcon(ui::Canvas& canvas,
                         int cx, int cy, int diameter,
                         TcgElement elem,
                         bool spent) {
    if (diameter <= 0) return;
    const int d = std::max(12, diameter);
    const float r = static_cast<float>(d) * 0.5f;
    const int drawX = cx - d / 2;
    const int drawY = cy - d / 2;

    static const std::array<std::string, kElementCount> keys{
        "@element/fire", "@element/frost", "@element/nature", "@element/light", "@element/shadow"
    };
    const std::string& key = keys[static_cast<size_t>(elem)];

    // Subtle soft circular shadow underneath for crisp separation from the playmat (no frame/hexagon).
    canvas.fillCircle(static_cast<float>(cx) + 1.0f, static_cast<float>(cy) + 2.0f, r * 0.96f, ui::rgba(0, 0, 0, spent ? 95 : 135));

    const auto icon = loadResizedCardArt(TcgCatalog::shared(), key, false, d, d);
    if (!spent) {
        if (icon) {
            canvas.drawImage(*icon, drawX, drawY);
        } else {
            const auto& ev = elementVisual(elem);
            canvas.fillCircle(static_cast<float>(cx), static_cast<float>(cy), r * 0.92f, ev.color);
            drawElementGlyph(canvas, cx, cy, std::max(4, d / 2 - 2), elem, ui::rgba(255, 255, 255), ev.light);
        }
        return;
    }

    // Spent state: desaturated greyscale circular icon + bold diagonal slash.
    if (icon) {
        auto& cache = artCache();
        const uint64_t cacheKey = (static_cast<uint64_t>(static_cast<uint32_t>(elem)) << 32) | static_cast<uint32_t>(d);
        std::shared_ptr<ui::Image> grayImg;
        {
            std::lock_guard<std::mutex> lock(cache.mutex);
            auto it = cache.grayEnergyIcons.find(cacheKey);
            if (it != cache.grayEnergyIcons.end()) {
                grayImg = it->second;
            }
        }
        if (!grayImg) {
            auto g = std::make_shared<ui::Image>();
            g->w = icon->w;
            g->h = icon->h;
            g->px.resize(icon->px.size());
            for (size_t i = 0; i < icon->px.size(); ++i) {
                const ui::Color c = icon->px[i];
                const uint8_t a = static_cast<uint8_t>((c >> 24) & 0xFFu);
                const uint8_t rr = static_cast<uint8_t>(c & 0xFFu);
                const uint8_t gg = static_cast<uint8_t>((c >> 8) & 0xFFu);
                const uint8_t bb = static_cast<uint8_t>((c >> 16) & 0xFFu);
                const uint8_t lum = static_cast<uint8_t>(
                    std::clamp<int>((static_cast<int>(rr) * 77 + static_cast<int>(gg) * 150 + static_cast<int>(bb) * 29) >> 8, 0, 255));
                const uint8_t dim = static_cast<uint8_t>((lum * 165) / 255 + 24);
                g->px[i] = ui::rgba(dim, dim, std::min<uint8_t>(255, static_cast<uint8_t>(dim + 6)), static_cast<uint8_t>((a * 215) / 255));
            }
            std::lock_guard<std::mutex> lock(cache.mutex);
            cache.grayEnergyIcons[cacheKey] = g;
            grayImg = std::move(g);
        }
        canvas.drawImage(*grayImg, drawX, drawY);
    } else {
        canvas.fillCircle(static_cast<float>(cx), static_cast<float>(cy), r * 0.92f, ui::rgba(74, 82, 94, 220));
        drawElementGlyph(canvas, cx, cy, std::max(4, d / 2 - 2), elem, ui::rgba(148, 156, 168), ui::rgba(116, 124, 136));
    }

    // Diagonal slash across the circular icon (dark outline + silver/slate core).
    const float off = r * 0.68f;
    const float thick = std::max(3.0f, static_cast<float>(d) * 0.095f);
    canvas.line(static_cast<float>(cx) - off, static_cast<float>(cy) + off,
                static_cast<float>(cx) + off, static_cast<float>(cy) - off,
                thick + 2.5f, ui::rgba(10, 14, 22, 230));
    canvas.line(static_cast<float>(cx) - off, static_cast<float>(cy) + off,
                static_cast<float>(cx) + off, static_cast<float>(cy) - off,
                thick, ui::rgba(226, 232, 240, 240));
}

namespace {

void drawTcgCardStaticFace(ui::Canvas& canvas,
                           const ui::Fonts& fonts,
                           const TcgCatalog& catalog,
                           const TcgCardDef& def,
                           ui::Rect rect,
                           const TcgCardRenderOptions& opt) {
    const auto& ev = elementVisual(def.element);
    const auto& rv = rarityVisual(def.rarity);
    const bool showHandCost = opt.handElementCost >= 0;
    const int elementCost = showHandCost ? opt.handElementCost : def.elementCost;
    const int anyCost = showHandCost ? opt.handAnyCost : def.anyCost;
    const bool showPips = (elementCost + anyCost > 0) &&
                          (showHandCost || (!opt.compact && elementCost > 0 && anyCost > 0));
    const bool isBasicEnergy = def.isBasicEnergy();
    const bool isFullArt = opt.fullArt && !isBasicEnergy;
    const bool isFoil = opt.foil && !isFullArt;
    const float zoomScale = (!opt.compact && rect.h > 420) ? (static_cast<float>(rect.h) / 400.0f) : 1.0f;
    auto sc = [&](int base) { return std::max(1, static_cast<int>(std::lround(static_cast<float>(base) * zoomScale))); };

    const int scaledCorner = (zoomScale > 1.05f) ? sc(opt.cornerRadius) : opt.cornerRadius;
    const int rad = std::min(scaledCorner, std::min(rect.w, rect.h) / 10);
    const int borderThick = opt.compact ? 3 : sc(4);
    const int outThickBody = (zoomScale > 1.55f) ? 2 : 1;

    const ui::Color borderCol = isBasicEnergy ? ev.color : rv.border;
    const ui::Rect inner{rect.x + borderThick, rect.y + borderThick,
                         std::max(1, rect.w - borderThick * 2), std::max(1, rect.h - borderThick * 2)};

    const std::string setCode = def.setCode + "•#" + def.num + (isFullArt ? tcgText(" FA") : "");

    // =========================================================================
    // 1. POKEMON-STYLE BASIC ENERGY CARD (Clean iconic crest, ZERO text box!)
    // =========================================================================
    if (isBasicEnergy) {
        canvas.fillRect(rect, ui::rgba(9, 13, 26), rad);

        auto art = loadResizedCardArt(catalog, def.id, false, inner.w, inner.h);
        if (art) {
            canvas.drawImage(*art, inner.x, inner.y, 255, std::max(0, rad - borderThick));
        } else {
            drawProceduralFantasyArt(canvas, def, inner, false);
        }

        // Top & bottom subtle vignette strips for crisp title & minimal footer readability
        const int topBandH = std::max(28, (inner.h * 18) / 100);
        const int botBandH = std::max(20, (inner.h * 11) / 100);
        canvas.gradientV({inner.x, inner.y, inner.w, topBandH}, ui::rgba(8, 12, 24, 170), ui::rgba(8, 12, 24, 0));
        canvas.gradientV({inner.x, inner.y + inner.h - botBandH, inner.w, botBandH}, ui::rgba(8, 12, 24, 0), ui::rgba(8, 12, 24, 185));

        const int padX = std::max(6, inner.w / 24);
        const int iconR = std::clamp(inner.w / 16, 8, sc(14));
        drawTcgElementIcon(canvas, inner.x + inner.w - padX - iconR, inner.y + padX + iconR, iconR, def.element);

        const int microPx = opt.compact ? 9 : sc(11);
        const int namePx = opt.compact ? std::clamp(inner.w / 12, 11, 14) : std::clamp(inner.w / 13, 14, sc(19));
        drawOutlinedTruncatedText(canvas, fonts.bold, tcgText("ENERGIA"), inner.x + padX, inner.y + padX - 1,
                                  microPx, inner.w - padX * 2 - iconR * 2 - sc(6), ev.light, ui::rgba(6, 10, 20, 225), outThickBody);
        drawOutlinedTruncatedText(canvas, fonts.bold, ev.name, inner.x + padX, inner.y + padX + microPx + sc(2),
                                  namePx, inner.w - padX * 2 - iconR * 2 - sc(6), ui::rgba(255, 255, 255), ui::rgba(6, 10, 20, 235),
                                  opt.compact ? 1 : sc(1));

        // Clean minimal footer ONLY (Basic Energies are never Full-Art)
        const int footPx = opt.compact ? 9 : sc(11);
        const int footY = inner.y + inner.h - footPx - std::max(5, inner.h / 46);
        drawOutlinedText(canvas, fonts.semibold, setCode, inner.x + padX, footY, footPx,
                         ui::rgba(241, 245, 249, 230), ui::rgba(6, 10, 20, 225), outThickBody);
        if (isFoil) {
            const char* tag = tcgText("* FOIL");
            const int w = fonts.semibold.measure(tag, footPx);
            drawOutlinedText(canvas, fonts.semibold, tag, inner.x + inner.w - padX - w, footY, footPx,
                             ui::rgba(254, 240, 138, 245), ui::rgba(6, 10, 20, 225), outThickBody);
        }

        canvas.strokeRect(rect, borderCol, borderThick, rad);
        return;
    }

    // =========================================================================
    // 2. FULL-ART CHASE VARIANT (True edge-to-edge art + outlined typography, NEVER Foil!)
    // =========================================================================
    if (isFullArt) {
        canvas.fillRect(rect, ui::rgba(9, 13, 26), rad);

        auto art = loadResizedCardArt(catalog, def.id, true, inner.w, inner.h);
        if (art) {
            canvas.drawImage(*art, inner.x, inner.y, 255, std::max(0, rad - borderThick));
        } else {
            drawProceduralFantasyArt(canvas, def, inner, true);
        }

        const int padX = std::max(6, inner.w / 24);
        const int iconR = std::clamp(inner.w / 16, 7, sc(13));
        const int iconX = inner.x + inner.w - padX - iconR;
        const int topCy = inner.y + padX + iconR;
        drawTcgElementIcon(canvas, iconX, topCy, iconR, def.element);
        {
            const std::string costStr = std::to_string(elementCost + anyCost);
            const int cPx = std::clamp(iconR + 3, 10, sc(15));
            const int cw = fonts.bold.measure(costStr, cPx);
            drawOutlinedText(canvas, fonts.bold, costStr, iconX - cw / 2,
                             fonts.bold.centeredY(topCy - iconR, iconR * 2, cPx),
                             cPx, ui::rgba(255, 255, 255), ui::rgba(6, 10, 20, 245), 1);
        }
        int pipsReserveW = iconR * 2 + sc(6);
        if (elementCost + anyCost > 0) {
            const int dotR = opt.compact ? 2 : sc(3);
            const int step = opt.compact ? 7 : sc(10);
            int dx = iconX - iconR - (opt.compact ? 5 : sc(7));
            for (int i = 0; i < anyCost; ++i) {
                canvas.fillCircle(static_cast<float>(dx), static_cast<float>(topCy), static_cast<float>(dotR) + 1.2f * zoomScale, ui::rgba(6, 10, 20, 230));
                canvas.fillCircle(static_cast<float>(dx), static_cast<float>(topCy), static_cast<float>(dotR), ui::rgba(241, 245, 249, 245));
                dx -= step;
                pipsReserveW += step;
            }
            for (int i = 0; i < elementCost; ++i) {
                drawTcgElementIcon(canvas, dx, topCy, std::max(3, dotR + 1), def.element);
                dx -= step;
                pipsReserveW += step;
            }
            pipsReserveW += sc(4);
        }

        const int namePx = opt.compact ? std::clamp(inner.w / 14, 10, 13) : std::clamp(inner.w / 15, 13, sc(17));
        const int maxNameW = std::max(24, inner.w - padX * 2 - sc(4) - pipsReserveW);
        drawOutlinedTruncatedText(canvas, fonts.bold, def.name, inner.x + padX,
                                  fonts.bold.centeredY(inner.y + padX, iconR * 2, namePx),
                                  namePx, maxNameW, ui::rgba(255, 255, 255), ui::rgba(6, 10, 20, 245),
                                  opt.compact ? 1 : std::clamp(sc(2), 2, 3));

        // Bottom-anchored crisp outlined typography directly over edge-to-edge illustration
        const int footPx = opt.compact ? 9 : sc(10);
        const int footH = footPx + sc(4);
        const int footY = inner.y + inner.h - footH - sc(2);
        const int statH = opt.compact ? 22 : sc(32);
        const int statY = footY - statH - sc(4);

        const int subPx = opt.compact ? 10 : sc(12);
        const int typeRowH = opt.compact ? 16 : sc(19);
        const int bodyPx = opt.compact ? 10 : sc(12);
        const int lineStep = bodyPx + sc(3);
        const int flavPx = std::max(9, opt.compact ? 9 : sc(11));
        const int flavStep = flavPx + sc(3);
        const int topClearY = inner.y + padX + iconR * 2 + sc(6);
        const int maxTextBlockH = std::max(typeRowH + sc(4), std::min(statY - topClearY - sc(4), (inner.h * 34) / 100));

        const std::string cleanText = stripKeywordPrefix(def);
        std::vector<std::string> textLines;
        std::vector<std::string> flavLines;
        int remH = std::max(0, maxTextBlockH - typeRowH - sc(3));
        if (!cleanText.empty() && remH >= lineStep) {
            const int maxL = std::min(opt.compact ? 2 : 3, remH / lineStep);
            textLines = fonts.semibold.wrap(cleanText, bodyPx, inner.w - padX * 2 - sc(4), maxL);
            remH -= static_cast<int>(textLines.size()) * lineStep;
        }
        if (!def.flavor.empty() && !opt.compact && remH >= flavStep + sc(4)) {
            const int gap = textLines.empty() ? 0 : sc(2);
            const int maxF = std::min(2, (remH - gap) / flavStep);
            if (maxF >= 1) {
                flavLines = fonts.regular.wrap("\"" + def.flavor + "\"", flavPx, inner.w - padX * 2 - sc(4), maxF);
            }
        }

        const int blockH = typeRowH +
                           (textLines.empty() ? 0 : sc(3) + static_cast<int>(textLines.size()) * lineStep) +
                           (flavLines.empty() ? 0 : (textLines.empty() ? sc(3) : sc(2)) + static_cast<int>(flavLines.size()) * flavStep);
        int curY = std::max(topClearY, statY - sc(5) - blockH);

        const int gemCx = inner.x + padX + sc(5);
        const int gemCy = curY + typeRowH / 2;
        fillDiamond(canvas, gemCx, gemCy, sc(5), sc(6), ui::rgba(6, 10, 20, 235));
        fillDiamond(canvas, gemCx, gemCy, sc(3), sc(4), ev.color);
        const bool hasEffectTag = (def.kind == TcgCardKind::Creature) &&
                                  (def.effectId != TcgEffectId::None || def.effectiveKeywords() != 0);
        const std::string fullSub = hasEffectTag ? (def.subtype + tcgText(" • Efeito")) : def.subtype;
        drawOutlinedTruncatedText(canvas, fonts.bold, fullSub, inner.x + padX + sc(14),
                                  fonts.bold.centeredY(curY, typeRowH, subPx),
                                  subPx, std::max(24, inner.w - padX * 2 - sc(18)),
                                  ui::rgba(248, 250, 252), ui::rgba(6, 10, 20, 245), outThickBody);
        // Physical circular PixelLab keyword token(s) at bottom-right of artwork straddling the type line!
        const uint32_t effKwFa = def.effectiveKeywords() | opt.extraKeywords;
        if (effKwFa != 0 && inner.w >= 96) {
            const int tokSz = std::clamp(inner.w / 6, 20, sc(52));
            int tokCx = inner.x + inner.w - padX - tokSz / 2;
            const int tokCy = curY + typeRowH / 2 - sc(4);
            static constexpr uint32_t kOrder[] = {kKwGuard, kKwRush, kKwPierce, kKwFreeze, kKwStealth, kKwLifesteal};
            for (uint32_t bit : kOrder) {
                if (effKwFa & bit) {
                    drawTcgKeywordToken(canvas, tokCx, tokCy, tokSz, bit, false);
                    tokCx -= tokSz + sc(3);
                }
            }
        }
        curY += typeRowH + sc(3);

        for (const auto& l : textLines) {
            drawOutlinedText(canvas, fonts.semibold, l, inner.x + padX + 2, curY, bodyPx,
                             ui::rgba(255, 255, 255), ui::rgba(6, 10, 20, 245), outThickBody);
            curY += lineStep;
        }
        if (!flavLines.empty()) {
            curY += sc(2);
            for (const auto& l : flavLines) {
                drawOutlinedText(canvas, fonts.regular, l, inner.x + padX + 2, curY, flavPx,
                                 ui::rgba(226, 232, 240), ui::rgba(6, 10, 20, 240), outThickBody);
                curY += flavStep;
            }
        }

        drawStatPills(canvas, fonts, def, {inner.x + padX, statY, inner.w - padX * 2, statH},
                      true, opt.compact, opt.overrideAtk, opt.overrideHp, opt.overrideMaxHp);

        drawOutlinedText(canvas, fonts.semibold, setCode, inner.x + padX, footY, footPx,
                         ui::rgba(241, 245, 249), ui::rgba(6, 10, 20, 240), outThickBody);
        drawRarityCornerMark(canvas, fonts, inner.x + inner.w - padX, footY + footPx / 2, footPx, def.rarity, true);

        canvas.strokeRect(inner, ui::rgba(255, 255, 255, 85), 1, std::max(0, rad - borderThick));
        canvas.strokeRect(rect, borderCol, borderThick, rad);
        return;
    }

    // =========================================================================
    // 3. STANDARD HYBRID CARD (Expanded ~50% art + centered description block!)
    // =========================================================================
    canvas.fillRect(rect, ui::rgba(14, 20, 34), rad);
    canvas.gradientV(inner, ui::rgba(17, 24, 39), ui::rgba(11, 17, 32));

    const int pad = opt.compact ? 4 : sc(7);
    const int contentX = inner.x + pad;
    const int contentW = std::max(16, inner.w - pad * 2);
    const int contentY = inner.y + pad;
    const int contentH = std::max(24, inner.h - pad * 2);

    const int headerH = std::max(opt.compact ? 20 : sc(22), (contentH * 95) / 1000);
    const int artH    = std::max(38, (contentH * (opt.compact ? 49 : 50)) / 100);
    const int midBarH = std::max(opt.compact ? 17 : sc(18), (contentH * 75) / 1000);
    const int bodyH   = std::max(26, contentH - headerH - artH - midBarH);

    // 3a. Top Header Strip (touches art directly — ZERO gap!)
    const ui::Rect headerR{contentX, contentY, contentW, headerH};
    canvas.gradientH(headerR, ev.dark, ui::rgba(30, 41, 59));
    canvas.strokeRect(headerR, ui::rgba(255, 255, 255, 58), 1, 0);

    // Element icon on the right with exact cost number overlaid + small cost pips beside it
    const int iconR = std::clamp((headerH - sc(6)) / 2, 6, sc(13));
    const int iconX = headerR.x + headerR.w - sc(6) - iconR;
    const int hexCy = headerR.y + headerR.h / 2;
    drawTcgElementIcon(canvas, iconX, hexCy, iconR, def.element);
    {
        const std::string costStr = std::to_string(elementCost + anyCost);
        const int cPx = std::clamp(iconR + 3, 10, sc(15));
        const int cw = fonts.bold.measure(costStr, cPx);
        drawOutlinedText(canvas, fonts.bold, costStr, iconX - cw / 2,
                         fonts.bold.centeredY(hexCy - iconR, iconR * 2, cPx),
                         cPx, ui::rgba(255, 255, 255), ui::rgba(6, 10, 20, 245), 1);
    }
    int pipsReserveW = iconR * 2 + sc(8);
    if (elementCost + anyCost > 0) {
        const int dotR = opt.compact ? 2 : sc(3);
        const int step = opt.compact ? 7 : sc(9);
        int dx = iconX - iconR - (opt.compact ? 5 : sc(7));
        for (int i = 0; i < anyCost; ++i) {
            canvas.fillCircle(static_cast<float>(dx), static_cast<float>(hexCy), static_cast<float>(dotR), ui::rgba(203, 213, 225, 225));
            dx -= step;
            pipsReserveW += step;
        }
        for (int i = 0; i < elementCost; ++i) {
            drawTcgElementIcon(canvas, dx, hexCy, std::max(3, dotR + 1), def.element);
            dx -= step;
            pipsReserveW += step;
        }
        pipsReserveW += sc(4);
    }

    const int namePx = opt.compact ? std::clamp(headerH - 9, 10, 13) : std::clamp(headerH - sc(10), 12, sc(16));
    fonts.bold.drawTruncated(canvas, def.name, headerR.x + sc(7),
                             fonts.bold.centeredY(headerR.y, headerR.h, namePx),
                             namePx, std::max(24, headerR.w - sc(14) - pipsReserveW), ui::rgba(255, 255, 255));

    // 3b. Pure Unobstructed Artwork Window (~50% height)
    const ui::Rect artR{contentX, headerR.y + headerR.h, contentW, artH};
    auto art = loadResizedCardArt(catalog, def.id, false, artR.w, artR.h);
    if (art) {
        canvas.drawImage(*art, artR.x, artR.y, 255, 0);
    } else {
        drawProceduralFantasyArt(canvas, def, artR, false);
    }
    canvas.fillRect({artR.x, artR.y, 1, artR.h}, ui::rgba(255, 255, 255, 62));
    canvas.fillRect({artR.x + artR.w - 1, artR.y, 1, artR.h}, ui::rgba(255, 255, 255, 62));

    // 3c. Continuous Mid Type Bar (rarity badge removed — now a sleek detail in bottom-right corner!)
    const ui::Rect midR{contentX, artR.y + artR.h, contentW, midBarH};
    canvas.fillRect(midR, ui::rgba(15, 23, 42, 248), 0);
    canvas.strokeRect(midR, rv.border, 1, 0);

    const int midPx = opt.compact ? std::clamp(midBarH - 8, 9, 11) : std::clamp(midBarH - sc(8), 11, sc(13));

    // Element gem dot + subtype text (reserving room on right if keyword medallion token is present)
    const uint32_t effKw = def.effectiveKeywords() | opt.extraKeywords;
    const int tokReserve = (effKw != 0 && artR.w >= 96) ? (std::clamp(artR.w / 6, 20, sc(52)) + sc(4)) : 0;
    const int gemX = midR.x + sc(9);
    const int gemY = midR.y + midR.h / 2;
    fillDiamond(canvas, gemX, gemY, sc(4), sc(5), ev.color);
    const bool hasEffectTag = (def.kind == TcgCardKind::Creature) &&
                              (def.effectId != TcgEffectId::None || def.effectiveKeywords() != 0);
    const std::string fullSub = hasEffectTag ? (def.subtype + tcgText(" • Efeito")) : def.subtype;
    fonts.bold.drawTruncated(canvas, fullSub, midR.x + sc(17),
                             fonts.bold.centeredY(midR.y, midR.h, midPx),
                             midPx, std::max(20, midR.w - sc(24) - tokReserve), ui::rgba(241, 245, 249));

    // Physical circular PixelLab keyword medallion(s) at bottom-right of artwork straddling the type bar
    if (effKw != 0 && artR.w >= 96) {
        const int tokSz = std::clamp(artR.w / 6, 20, sc(52));
        int tokCx = artR.x + artR.w - sc(1) - tokSz / 2;
        const int tokCy = midR.y + midR.h / 2 - sc(5);
        static constexpr uint32_t kOrder[] = {kKwGuard, kKwRush, kKwPierce, kKwFreeze, kKwStealth, kKwLifesteal};
        for (uint32_t bit : kOrder) {
            if (effKw & bit) {
                drawTcgKeywordToken(canvas, tokCx, tokCy, tokSz, bit, false);
                tokCx -= tokSz + sc(3);
            }
        }
    }

    // 3d. Lower Rules Text (left-aligned, keyword prefix stripped!) + Option 4A ATK/HP + Border-Integrated Footer Capsules
    const ui::Rect bodyR{contentX, midR.y + midR.h, contentW, bodyH};
    canvas.fillRect(bodyR, ui::rgba(15, 23, 42, 252), 0);
    canvas.fillRect({bodyR.x, bodyR.y, 1, bodyR.h}, ui::rgba(255, 255, 255, 48));
    canvas.fillRect({bodyR.x + bodyR.w - 1, bodyR.y, 1, bodyR.h}, ui::rgba(255, 255, 255, 48));
    canvas.fillRect({bodyR.x, bodyR.y + bodyR.h - 1, bodyR.w, 1}, ui::rgba(255, 255, 255, 48));

    const int footPx = opt.compact ? 8 : sc(10);
    const int statH = std::clamp((bodyH * 30) / 100, opt.compact ? 22 : sc(24), std::max(sc(42), 76));
    // Lift ATK/HP only on large Inspector/Zoom cards; keep standard lower placement on grid cards.
    const int statLift = (rect.w >= 260) ? sc(24) : sc(15);
    const int statY = bodyR.y + bodyR.h - statH - statLift;

    const int padV = opt.compact ? 3 : sc(4);
    const int padH = opt.compact ? 7 : sc(9);
    const int freeTop = bodyR.y + padV;
    const int freeBot = statY - padV;
    const int freeH = std::max(0, freeBot - freeTop);
    const int maxTextW = std::max(20, bodyR.w - padH * 2);

    const int textPx = opt.compact ? std::clamp(rect.w / 15, 11, 14) : std::clamp(sc(12), 11, 24);
    const int lineStep = textPx + sc(3);
    const int flavPx = std::max(9, opt.compact ? std::clamp(rect.w / 17, 10, 12) : sc(11));
    const int flavStep = flavPx + sc(2);

    const std::string cleanText = stripKeywordPrefix(def);
    std::vector<std::string> textLines;
    std::vector<std::string> flavLines;
    const int maxTextLines = freeH / lineStep;
    if (!cleanText.empty() && maxTextLines >= 1) {
        textLines = fonts.regular.wrap(cleanText, textPx, maxTextW, maxTextLines);
    }
    const int usedTextH = static_cast<int>(textLines.size()) * lineStep;
    const int flavGap = textLines.empty() ? 0 : sc(3);
    if (!def.flavor.empty() && (!opt.compact || cleanText.empty())) {
        const int maxFlavLines = (freeH - usedTextH - flavGap) / flavStep;
        if (maxFlavLines >= 1) {
            flavLines = fonts.regular.wrap("\"" + def.flavor + "\"", flavPx, maxTextW, std::min(2, maxFlavLines));
        }
    }

    int blockMaxW = 0;
    for (const auto& l : textLines) blockMaxW = std::max(blockMaxW, fonts.regular.measure(l, textPx));
    for (const auto& l : flavLines) blockMaxW = std::max(blockMaxW, fonts.regular.measure(l, flavPx));
    const int textStartX = (opt.compact && blockMaxW > 0 && blockMaxW < maxTextW)
                               ? (bodyR.x + std::max(padH, (bodyR.w - blockMaxW) / 2))
                               : (bodyR.x + padH);

    const int totalBlockH = usedTextH + (flavLines.empty() ? 0 : flavGap + static_cast<int>(flavLines.size()) * flavStep);
    int ty = freeTop + std::max(0, (freeH - totalBlockH) / 2);

    for (const auto& l : textLines) {
        fonts.regular.draw(canvas, l, textStartX, ty, textPx, ui::rgba(226, 232, 240));
        ty += lineStep;
    }
    if (!flavLines.empty()) {
        ty += flavGap;
        for (const auto& l : flavLines) {
            fonts.regular.draw(canvas, l, textStartX, ty, flavPx, ui::rgba(148, 163, 184));
            ty += flavStep;
        }
    }

    drawStatPills(canvas, fonts, def, {bodyR.x + sc(6), statY, bodyR.w - sc(12), statH},
                  false, opt.compact, opt.overrideAtk, opt.overrideHp, opt.overrideMaxHp);

    // Set code (left) & Rarity detail (right) embedded directly on the INNER card border (bodyR bottom), NEVER touching outer border!
    if (bodyR.w >= 100) {
        const int capH = footPx + sc(5);
        const int capR = capH / 2;
        const int capY = bodyR.y + bodyR.h - capH / 2;
        const ui::Color capBg = ui::rgba(13, 20, 35, 252);
        const ui::Color capBd = ui::rgba(148, 163, 184, 130);

        // Left capsule: S01•#002
        const int setW = fonts.semibold.measure(setCode, footPx);
        const ui::Rect leftCap{bodyR.x + sc(8), capY, setW + sc(10), capH};
        canvas.fillRect(leftCap, capBg, capR);
        canvas.strokeRect(leftCap, capBd, 1, capR);
        fonts.semibold.draw(canvas, setCode, leftCap.x + sc(5), fonts.semibold.centeredY(leftCap.y, leftCap.h, footPx),
                            footPx, ui::rgba(186, 200, 220, 235));

        // Right capsule: ♦ L / ♦ R — mathematically centered inside the capsule!
        const char* rLet = "C";
        switch (def.rarity) {
            case TcgRarity::Legendary: rLet = "L"; break;
            case TcgRarity::Epic:      rLet = "E"; break;
            case TcgRarity::Rare:      rLet = "R"; break;
            case TcgRarity::Uncommon:  rLet = tcgText("I"); break;
            case TcgRarity::Common:    rLet = "C"; break;
        }
        const int dmR = std::max(3, footPx / 3);
        const int letW = fonts.bold.measure(rLet, footPx);
        const int contentW_rar = dmR * 2 + 4 + letW;
        const int rarCapW = contentW_rar + sc(12);
        const ui::Rect rightCap{bodyR.x + bodyR.w - sc(8) - rarCapW, capY, rarCapW, capH};
        canvas.fillRect(rightCap, capBg, capR);
        canvas.strokeRect(rightCap, capBd, 1, capR);
        const int contentRightX = rightCap.x + (rightCap.w + contentW_rar) / 2;
        drawRarityCornerMark(canvas, fonts, contentRightX, rightCap.y + rightCap.h / 2, footPx, def.rarity, false);
    }

    canvas.strokeRect(rect, borderCol, borderThick, rad);
}

}  // namespace

void drawTcgCard(ui::Canvas& canvas,
                 const ui::Fonts& fonts,
                 const TcgCatalog& catalog,
                 const TcgCardDef& def,
                 ui::Rect rect,
                 float nowSeconds,
                 const TcgCardRenderOptions& opt) {
    if (rect.w < 40 || rect.h < 56) return;

    const auto& ev = elementVisual(def.element);
    const auto& rv = rarityVisual(def.rarity);
    const bool showHandCost = opt.handElementCost >= 0;
    const int elementCost = showHandCost ? opt.handElementCost : def.elementCost;
    const int anyCost = showHandCost ? opt.handAnyCost : def.anyCost;
    const bool isBasicEnergy = def.isBasicEnergy();
    const bool isFullArt = opt.fullArt && !isBasicEnergy;
    const bool isFoil = opt.foil && !isFullArt;
    const float zoomScale = (!opt.compact && rect.h > 420) ? (static_cast<float>(rect.h) / 400.0f) : 1.0f;
    auto sc = [&](int base) { return std::max(1, static_cast<int>(std::lround(static_cast<float>(base) * zoomScale))); };

    const int scaledCorner = (zoomScale > 1.05f) ? sc(opt.cornerRadius) : opt.cornerRadius;
    const int rad = std::min(scaledCorner, std::min(rect.w, rect.h) / 10);
    const int borderThick = opt.compact ? 3 : sc(4);
    const ui::Color borderCol = isBasicEnergy ? ev.color : rv.border;
    const ui::Rect inner{rect.x + borderThick, rect.y + borderThick,
                         std::max(1, rect.w - borderThick * 2), std::max(1, rect.h - borderThick * 2)};

    // Soft drop shadow + focus/rarity glow (drawn outside rect)
    canvas.fillRect({rect.x + sc(4), rect.y + sc(7), rect.w, rect.h}, ui::rgba(0, 0, 0, 128), rad);
    if (opt.showGlow && (opt.focused || def.rarity >= TcgRarity::Rare || isFullArt)) {
        const ui::Color glowCol = opt.focused ? ui::rgba(250, 204, 21, 95) : ui::withAlpha(rv.border, 64);
        const int gw = sc(2);
        canvas.strokeRect({rect.x - gw, rect.y - gw, rect.w + gw * 2, rect.h + gw * 2},
                          glowCol, opt.focused ? sc(3) : sc(2), rad + gw);
    }

    // Cache static card face bitmap in bounded LRU for all standard/hand/board/grid/inspector cards
    if (static_cast<int64_t>(rect.w) * static_cast<int64_t>(rect.h) <= 360 * 500) {
        RenderedCardKey key;
        key.id = def.id;
        key.fontsPtr = &fonts;
        key.langSentinel = tcgText("ENERGIA");
        key.w = rect.w;
        key.h = rect.h;
        key.rad = rad;
        key.fontScaleQ = static_cast<int>(std::lround(fonts.scale() * 100.0f));
        key.elementCost = elementCost;
        key.anyCost = anyCost;
        key.overrideAtk = opt.overrideAtk;
        key.overrideHp = opt.overrideHp;
        key.overrideMaxHp = opt.overrideMaxHp;
        key.defAtk = def.atk;
        key.defHp = def.hp;
        key.defCost = def.cost;
        key.extraKeywords = opt.extraKeywords;
        key.flags = static_cast<uint8_t>((isFullArt ? 1u : 0u) |
                                         ((isFoil && isBasicEnergy) ? 2u : 0u) |
                                         (opt.compact ? 4u : 0u) |
                                         (showHandCost ? 8u : 0u));

        auto& cache = artCache();
        std::shared_ptr<const ui::Image> cachedFace;
        {
            std::lock_guard<std::mutex> lock(cache.mutex);
            cachedFace = cache.renderedCards.get(key);
        }
        if (!cachedFace) {
            ui::Canvas off(rect.w, rect.h, ui::rgba(9, 13, 26, 255));
            drawTcgCardStaticFace(off, fonts, catalog, def, {0, 0, rect.w, rect.h}, opt);
            auto img = std::make_shared<ui::Image>();
            img->w = rect.w;
            img->h = rect.h;
            img->opaque = true;
            img->px.assign(off.data(), off.data() + static_cast<size_t>(rect.w) * static_cast<size_t>(rect.h));
            std::lock_guard<std::mutex> lock(cache.mutex);
            cache.renderedCards.put(std::move(key), img);
            cachedFace = std::move(img);
        }
        canvas.drawImage(*cachedFace, rect.x, rect.y, 255, rad);
    } else {
        drawTcgCardStaticFace(canvas, fonts, catalog, def, rect, opt);
    }

    // Dynamic animated/stateful overlays on top of static card face
    if (isFoil) {
        drawFoilOverlay(canvas, inner, nowSeconds);
        canvas.strokeRect(rect, borderCol, borderThick, rad);
    }
    if (!isBasicEnergy && opt.shielded) {
        const float pulse = 0.5f + 0.5f * std::sin(nowSeconds * 4.5f);
        const int sw = sc(4);
        canvas.strokeRect({rect.x - sw, rect.y - sw, rect.w + sw * 2, rect.h + sw * 2},
                          ui::rgba(125, 211, 252, static_cast<uint8_t>(110 + pulse * 85.0f)), sc(3), rad + sw);
        canvas.strokeRect({rect.x - sc(2), rect.y - sc(2), rect.w + sc(4), rect.h + sc(4)},
                          ui::rgba(254, 240, 138, static_cast<uint8_t>(185 + pulse * 65.0f)), sc(2), rad + sc(2));
    }
    if (opt.dimmed) {
        canvas.fillRect(rect, ui::rgba(6, 10, 18, 135), rad);
    }
}

void drawTcgCardArtworkShowcase(ui::Canvas& canvas,
                                const ui::Fonts& /*fonts*/,
                                const TcgCatalog& catalog,
                                const TcgCardDef& def,
                                bool fullArt,
                                bool foil,
                                ui::Rect screenRect,
                                float nowSeconds) {
    if (screenRect.w < 64 || screenRect.h < 64) return;

    const auto& ev = elementVisual(def.element);
    const auto& rv = rarityVisual(def.rarity);
    const bool useFA = fullArt && !def.isBasicEnergy() && def.hasFullArt;
    const bool isFoil = foil && !useFA;

    // 1. Deep elemental base + smooth color-matched blurred artwork ambient backdrop
    canvas.gradientV(screenRect, ev.dark, ui::rgba(4, 7, 16));

    std::shared_ptr<ui::Image> rawImg = loadRawCardArt(catalog, def.id, useFA);
    bool resolvedFA = useFA;
    if ((!rawImg || rawImg->w <= 0 || rawImg->h <= 0) && useFA) {
        rawImg = loadRawCardArt(catalog, def.id, false);
        resolvedFA = false;
    }

    auto& cache = artCache();
    const std::string rawKey = def.id + (resolvedFA ? "|1" : "|0");

    if (rawImg && rawImg->w > 0 && rawImg->h > 0) {
        const std::string blurKey = rawKey + "|blur|" + std::to_string(screenRect.w) + "x" + std::to_string(screenRect.h);
        std::shared_ptr<const ui::Image> blurBg;
        {
            auto& cache = artCache();
            std::lock_guard<std::mutex> lock(cache.mutex);
            std::shared_ptr<ui::Image> hit;
            if (cache.sizedCache.get(blurKey, hit) && hit && hit->w > 0) {
                blurBg = hit;
            }
        }
        if (!blurBg) {
            ui::Image tiny = ui::coverResize(*rawImg, 36, 24);
            auto up = std::make_shared<ui::Image>(ui::coverResize(tiny, screenRect.w, screenRect.h));
            std::lock_guard<std::mutex> lock(cache.mutex);
            cache.sizedCache.put(blurKey, up);
            blurBg = up;
        }
        if (blurBg) {
            canvas.drawImage(*blurBg, screenRect.x, screenRect.y, 255, 0);
        }
    }

    canvas.fillRect(screenRect, ui::rgba(5, 9, 20, 162), 0);

    // 2. 100% Uncut Aspect-Preserved Artwork (fills ~95% screen height with ZERO crop!)
    const int availW = std::max(64, screenRect.w - 80);
    const int availH = std::max(64, screenRect.h - 48);

    ui::Rect artRect{};
    std::shared_ptr<const ui::Image> fitImg;
    if (rawImg && rawImg->w > 0 && rawImg->h > 0) {
        const double scale = std::min(static_cast<double>(availW) / static_cast<double>(rawImg->w),
                                      static_cast<double>(availH) / static_cast<double>(rawImg->h));
        const int fitW = std::max(1, static_cast<int>(std::lround(static_cast<double>(rawImg->w) * scale)));
        const int fitH = std::max(1, static_cast<int>(std::lround(static_cast<double>(rawImg->h) * scale)));
        artRect = {screenRect.x + (screenRect.w - fitW) / 2, screenRect.y + (screenRect.h - fitH) / 2, fitW, fitH};

        const std::string fitKey = rawKey + "|fit|" + std::to_string(fitW) + "x" + std::to_string(fitH);
        {
            std::lock_guard<std::mutex> lock(cache.mutex);
            std::shared_ptr<ui::Image> hit;
            if (cache.sizedCache.get(fitKey, hit) && hit && hit->w > 0) {
                fitImg = hit;
            }
        }
        if (!fitImg) {
            auto scaled = std::make_shared<ui::Image>(ui::coverResize(*rawImg, fitW, fitH));
            std::lock_guard<std::mutex> lock(cache.mutex);
            cache.sizedCache.put(fitKey, scaled);
            fitImg = scaled;
        }
    } else {
        const int fitH = availH;
        const int fitW = useFA ? ((fitH * 280) / 400) : std::min(availW, (fitH * 256) / 176);
        artRect = {screenRect.x + (screenRect.w - fitW) / 2, screenRect.y + (screenRect.h - fitH) / 2, fitW, fitH};
    }

    const int rad = 18;
    const ui::Color frameCol = def.isBasicEnergy() ? ev.color : rv.border;
    canvas.fillRect({artRect.x + 8, artRect.y + 12, artRect.w, artRect.h}, ui::rgba(0, 0, 0, 185), rad);
    canvas.strokeRect({artRect.x - 3, artRect.y - 3, artRect.w + 6, artRect.h + 6},
                      ui::withAlpha(frameCol, 85), 3, rad + 3);

    if (fitImg) {
        canvas.drawImage(*fitImg, artRect.x, artRect.y, 255, rad);
    } else {
        drawProceduralFantasyArt(canvas, def, artRect, useFA);
    }

    if (isFoil) {
        drawFoilOverlay(canvas, artRect, nowSeconds);
    }

    canvas.strokeRect(artRect, frameCol, 3, rad);
    canvas.strokeRect({artRect.x + 2, artRect.y + 2, std::max(1, artRect.w - 4), std::max(1, artRect.h - 4)},
                      ui::rgba(255, 255, 255, 70), 1, std::max(2, rad - 2));
}

void drawTcgCardBack(ui::Canvas& canvas,
                     const ui::Fonts& fonts,
                     ui::Rect rect,
                     float nowSeconds,
                     bool highlighted,
                     ui::Color accent) {
    if (rect.w < 24 || rect.h < 32) return;
    const int rad = std::min(12, std::min(rect.w, rect.h) / 10);
    if (rect.w <= rect.h) canvas.fillRect({rect.x + 3, rect.y + 5, rect.w, rect.h}, ui::rgba(0, 0, 0, 120), rad);
    if (rect.w > rect.h) {
        if (auto portrait = loadResizedCardArt(TcgCatalog::shared(), "@back", false, rect.h, rect.w)) {
            static thread_local ui::Image landscape;
            if (landscape.w != rect.w || landscape.h != rect.h) {
                landscape.w = rect.w;
                landscape.h = rect.h;
                landscape.px.resize(portrait->px.size());
                for (int y = 0; y < rect.h; ++y)
                    for (int x = 0; x < rect.w; ++x)
                        landscape.px[y * rect.w + x] = portrait->px[(rect.w - 1 - x) * rect.h + y];
            }
            canvas.drawImage(landscape, rect.x, rect.y, 255, rad);
            canvas.strokeRect(rect, highlighted ? ui::rgba(250, 204, 21) : accent, highlighted ? 3 : 1, rad);
            return;
        }
    }
    if (auto back = loadResizedCardArt(TcgCatalog::shared(), "@back", false, rect.w, rect.h)) {
        canvas.drawImage(*back, rect.x, rect.y, 255, rad);
        canvas.strokeRect(rect, highlighted ? ui::rgba(250, 204, 21) : accent, highlighted ? 3 : 1, rad);
        return;
    }
    canvas.fillRect(rect, ui::rgba(12, 18, 36), rad);

    const ui::Rect in{rect.x + 4, rect.y + 4, std::max(1, rect.w - 8), std::max(1, rect.h - 8)};
    canvas.gradientV(in, ui::rgba(18, 28, 58), ui::rgba(10, 15, 32));
    canvas.strokeRect(in, ui::rgba(217, 173, 56, 195), 2, std::max(2, rad - 2));

    const int cx = rect.x + rect.w / 2;
    const int cy = rect.y + rect.h / 2;
    const int r = std::max(10, std::min(rect.w, rect.h) / 4);
    const float pulse = 0.72f + 0.28f * std::sin(nowSeconds * 2.8f);
    const uint8_t ga = static_cast<uint8_t>(pulse * 120.0f);

    canvas.fillCircle(static_cast<float>(cx), static_cast<float>(cy), r * 1.35f, ui::withAlpha(accent, ga));
    strokeHexagon(canvas, cx, cy, r + 4, r + 4, 2.0f, ui::rgba(250, 204, 21, 210));
    fillHexagon(canvas, cx, cy, r - 2, r - 2, ui::rgba(15, 23, 42, 235));
    fillDiamond(canvas, cx, cy, r / 2, r * 2 / 3, accent);
    fillDiamond(canvas, cx, cy, r / 4, r / 3, ui::rgba(255, 255, 255, 235));

    if (rect.w >= 72) {
        const int px = std::clamp(rect.w / 10, 10, 15);
        const char* lbl = "PSBOX";
        const int lw = fonts.bold.measure(lbl, px);
        fonts.bold.draw(canvas, lbl, cx - lw / 2, rect.y + 12, px, ui::rgba(250, 204, 21, 220));
        const char* sub = "TCG";
        const int sw = fonts.bold.measure(sub, px);
        fonts.bold.draw(canvas, sub, cx - sw / 2, rect.y + rect.h - px - 12, px, ui::rgba(147, 197, 253, 215));
    }

    canvas.strokeRect(rect, highlighted ? ui::rgba(250, 204, 21) : ui::rgba(148, 163, 184, 180),
                      highlighted ? 3 : 2, rad);
}

void clearTcgArtCache() {
    auto& cache = artCache();
    std::lock_guard<std::mutex> lock(cache.mutex);
    cache.rawCache.clear();
    cache.sizedCache.clear();
    cache.renderedCards.clear();
    cache.grayEnergyIcons.clear();
}

} // namespace xc::loft::tcg

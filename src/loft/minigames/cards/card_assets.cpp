// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP

#include "loft/minigames/cards/card_assets.h"
#include "loft/loft_text.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <mutex>
#include <unordered_map>
#include <vector>

#include "loft/loft_renderer.h"
#include "platform/platform.h"
#include "ui/image_cache.h"
#include "ui/input_mode.h"
#include "util/fs.h"

namespace xc::loft::cards {
namespace {

struct CardAssetCache {
    std::mutex mutex;
    std::unordered_map<std::string, std::shared_ptr<ui::Image>> raw;
    std::unordered_map<std::string, std::shared_ptr<ui::Image>> scaled;
};

CardAssetCache& assetCache() {
    static CardAssetCache s;
    return s;
}

}  // namespace

void releaseCardAssetCaches() {
    auto& cache = assetCache();
    std::lock_guard<std::mutex> lock(cache.mutex);
    cache.raw.clear();
    cache.scaled.clear();
}

namespace {

std::string resolveCardAssetPath(const std::string& relPath) {
    const std::string base = platform::assetDir();
    const std::array<std::string, 4> candidates = {
        base + "/loft/cards/" + relPath,
        "assets/loft/cards/" + relPath,
        "../assets/loft/cards/" + relPath,
        "../../assets/loft/cards/" + relPath,
    };
    std::string probe;
    for (const auto& p : candidates) {
        if (fs::readFile(p, probe) && !probe.empty()) {
            return p;
        }
    }
    return "";
}

ui::Color unoTopColor(CardColor c) {
    switch (c) {
        case CardColor::Red:    return ui::rgba(235, 52, 56);
        case CardColor::Blue:   return ui::rgba(46, 122, 248);
        case CardColor::Green:  return ui::rgba(28, 192, 92);
        case CardColor::Yellow: return ui::rgba(248, 198, 26);
        case CardColor::Wild:   return ui::rgba(28, 36, 56);
    }
    return ui::rgba(28, 36, 56);
}

ui::Color unoBottomColor(CardColor c) {
    switch (c) {
        case CardColor::Red:    return ui::rgba(176, 22, 30);
        case CardColor::Blue:   return ui::rgba(22, 72, 192);
        case CardColor::Green:  return ui::rgba(14, 134, 60);
        case CardColor::Yellow: return ui::rgba(212, 148, 8);
        case CardColor::Wild:   return ui::rgba(14, 19, 32);
    }
    return ui::rgba(14, 19, 32);
}

// Draws a smooth tilted (-26 deg) inner oval inside `inner` rect for classic UM card styling.
void drawTiltedInnerOval(ui::Canvas& canvas, ui::Rect inner, ui::Color fillCol, ui::Color ringCol) {
    if (inner.w < 20 || inner.h < 28) return;
    const int s = canvas.scaleDiv();
    if (s > 1) {
        inner = {inner.x / s, inner.y / s, std::max(1, inner.w / s), std::max(1, inner.h / s)};
    }
    const float cx = static_cast<float>(inner.x) + static_cast<float>(inner.w) * 0.5f;
    const float cy = static_cast<float>(inner.y) + static_cast<float>(inner.h) * 0.5f;
    const float a = static_cast<float>(inner.w) * 0.42f;
    const float b = static_cast<float>(inner.h) * 0.44f;
    // Rotate by -26 degrees
    constexpr float kCos = 0.898794f;
    constexpr float kSin = -0.438371f;
    const float invA2 = 1.0f / std::max(1.0f, a * a);
    const float invB2 = 1.0f / std::max(1.0f, b * b);
    const float ringInner = 0.84f;

    const int x0 = std::max(0, inner.x + 2);
    const int x1 = std::min(canvas.bufferWidth() - 1, inner.x + inner.w - 3);
    const int y0 = std::max(0, inner.y + 2);
    const int y1 = std::min(canvas.bufferHeight() - 1, inner.y + inner.h - 3);
    uint32_t* dst = canvas.data();
    const int stride = canvas.bufferWidth();

    const uint8_t fr = static_cast<uint8_t>(fillCol & 0xFFu);
    const uint8_t fg = static_cast<uint8_t>((fillCol >> 8) & 0xFFu);
    const uint8_t fb = static_cast<uint8_t>((fillCol >> 16) & 0xFFu);
    const uint8_t fa = ui::alphaOf(fillCol);
    const uint8_t rr = static_cast<uint8_t>(ringCol & 0xFFu);
    const uint8_t rg = static_cast<uint8_t>((ringCol >> 8) & 0xFFu);
    const uint8_t rb = static_cast<uint8_t>((ringCol >> 16) & 0xFFu);
    const uint8_t ra = ui::alphaOf(ringCol);

    auto blend = [](uint32_t& px, uint8_t sr, uint8_t sg, uint8_t sb, uint8_t sa) {
        if (sa == 0) return;
        const uint8_t dr = static_cast<uint8_t>(px & 0xFFu);
        const uint8_t dg = static_cast<uint8_t>((px >> 8) & 0xFFu);
        const uint8_t db = static_cast<uint8_t>((px >> 16) & 0xFFu);
        const uint32_t inv = 255u - sa;
        const uint8_t nr = static_cast<uint8_t>((sr * sa + dr * inv + 127u) / 255u);
        const uint8_t ng = static_cast<uint8_t>((sg * sa + dg * inv + 127u) / 255u);
        const uint8_t nb = static_cast<uint8_t>((sb * sa + db * inv + 127u) / 255u);
        px = 0xFF000000u | (static_cast<uint32_t>(nb) << 16) | (static_cast<uint32_t>(ng) << 8) | nr;
    };

    for (int y = y0; y <= y1; ++y) {
        const float dy = (static_cast<float>(y) + 0.5f) - cy;
        for (int x = x0; x <= x1; ++x) {
            const float dx = (static_cast<float>(x) + 0.5f) - cx;
            const float rx = dx * kCos - dy * kSin;
            const float ry = dx * kSin + dy * kCos;
            const float d2 = rx * rx * invA2 + ry * ry * invB2;
            if (d2 <= 1.04f) {
                const float dist = std::sqrt(d2);
                if (dist <= ringInner) {
                    blend(dst[y * stride + x], fr, fg, fb, fa);
                } else if (dist <= 1.0f) {
                    blend(dst[y * stride + x], rr, rg, rb, ra);
                } else {
                    const float aa = std::clamp((1.04f - dist) / 0.04f, 0.0f, 1.0f);
                    blend(dst[y * stride + x], rr, rg, rb, static_cast<uint8_t>(ra * aa));
                }
            }
        }
    }
}

void drawShadowedText(ui::Canvas& canvas,
                      const ui::Font& font,
                      const std::string& txt,
                      int x,
                      int y,
                      int px,
                      ui::Color ink,
                      ui::Color shadow = ui::rgba(10, 14, 24, 210)) {
    font.draw(canvas, txt, x + 1, y + 2, px, shadow);
    font.draw(canvas, txt, x, y, px, ink);
}

std::string unoCornerSymbol(const Card& card) {
    switch (card.type) {
        case CardType::Number0_9:    return card.label();
        case CardType::Skip:         return "X";
        case CardType::Reverse:      return "<>";
        case CardType::DrawTwo:      return "+2";
        case CardType::WildChoice:   return loftContextText("Coringa (inicial)", "C");
        case CardType::WildDrawFour: return "+4";
    }
    return card.label();
}

} // namespace

std::shared_ptr<const ui::Image> getCardAsset(const std::string& relPath) {
    auto& c = assetCache();
    {
        std::lock_guard<std::mutex> lock(c.mutex);
        auto it = c.raw.find(relPath);
        if (it != c.raw.end()) return it->second;
    }

    auto img = std::make_shared<ui::Image>();
    const std::string fullPath = resolveCardAssetPath(relPath);
    if (!fullPath.empty()) {
        std::string bytes;
        if (fs::readFile(fullPath, bytes)) {
            ui::Image decoded;
            if (ui::decodeImage(bytes, decoded) && decoded.w > 0 && decoded.h > 0) {
                // The Poker felt has a gold border baked into the texture. Cache
                // only the plain weave so coverResize cannot expose it on tall panels.
                if (relPath == "poker/felt_mat.png" && decoded.w == 780 && decoded.h == 290) {
                    constexpr int insetX = 32, insetY = 24;
                    img->w = decoded.w - 2 * insetX;
                    img->h = decoded.h - 2 * insetY;
                    img->opaque = decoded.opaque;
                    img->px.reserve(img->w * img->h);
                    for (int y = 0; y < img->h; ++y) {
                        auto row = decoded.px.begin() + (y + insetY) * decoded.w + insetX;
                        img->px.insert(img->px.end(), row, row + img->w);
                    }
                } else {
                    *img = std::move(decoded);
                }
            }
        }
    }

    std::lock_guard<std::mutex> lock(c.mutex);
    c.raw[relPath] = img;
    return img;
}

std::shared_ptr<const ui::Image> getCardAssetScaled(const std::string& relPath, int w, int h) {
    if (w <= 0 || h <= 0) return nullptr;
    const std::string key = relPath + "|" + std::to_string(w) + "x" + std::to_string(h);
    auto& c = assetCache();
    {
        std::lock_guard<std::mutex> lock(c.mutex);
        auto it = c.scaled.find(key);
        if (it != c.scaled.end()) return it->second;
    }

    auto raw = getCardAsset(relPath);
    if (!raw || raw->w <= 0 || raw->h <= 0) return nullptr;

    auto resized = std::make_shared<ui::Image>(ui::coverResize(*raw, w, h));
    std::lock_guard<std::mutex> lock(c.mutex);
    c.scaled[key] = resized;
    return resized;
}

bool drawCardSpriteFit(ui::Canvas& canvas,
                       const std::string& relPath,
                       ui::Rect dstRect,
                       uint8_t opacity) {
    if (dstRect.w <= 0 || dstRect.h <= 0 || opacity == 0) return false;
    auto scaled = getCardAssetScaled(relPath, dstRect.w, dstRect.h);
    if (scaled && scaled->w > 0 && scaled->h > 0) {
        canvas.drawImage(*scaled, dstRect.x, dstRect.y, opacity, 0);
        return true;
    }
    return false;
}

namespace {
struct CasinoChipTier {
    int denom;
    const char* asset;
    ui::Color fallbackCol;
};

constexpr std::array<CasinoChipTier, 8> kCasinoChipTiers = {{
    {25000, "poker/chip_platinum.png", ui::rgba(203, 213, 225)},
    {5000,  "poker/chip_teal.png",     ui::rgba(20, 184, 166)},
    {1000,  "poker/chip_gold.png",     ui::rgba(234, 179, 8)},
    {500,   "poker/chip_purple.png",   ui::rgba(147, 51, 234)},
    {100,   "poker/chip_black.png",    ui::rgba(38, 42, 54)},
    {25,    "poker/chip_green.png",    ui::rgba(22, 163, 74)},
    {10,    "poker/chip_blue.png",     ui::rgba(37, 99, 235)},
    {5,     "poker/chip_red.png",      ui::rgba(220, 38, 38)},
}};
} // namespace

std::vector<ChipDenomCount> decomposeCasinoChips(int amount) {
    std::vector<ChipDenomCount> out;
    if (amount <= 0) return out;
    int rem = amount;
    for (int idx = 0; idx < static_cast<int>(kCasinoChipTiers.size()); ++idx) {
        const auto& t = kCasinoChipTiers[static_cast<size_t>(idx)];
        if (rem >= t.denom) {
            const int n = rem / t.denom;
            rem %= t.denom;
            out.push_back(ChipDenomCount{idx, t.denom, n, t.asset, t.fallbackCol});
        }
    }
    if (rem > 0) {
        constexpr int kRedIdx = 7;
        const auto& red = kCasinoChipTiers[kRedIdx];
        if (!out.empty() && out.back().tierIndex == kRedIdx) {
            out.back().count += 1;
        } else {
            out.push_back(ChipDenomCount{kRedIdx, red.denom, 1, red.asset, red.fallbackCol});
        }
    }
    return out;
}

const char* casinoChipAssetForTier(int tierIndex) {
    const int clamped = std::clamp(tierIndex, 0, static_cast<int>(kCasinoChipTiers.size()) - 1);
    return kCasinoChipTiers[static_cast<size_t>(clamped)].asset;
}

void drawCasinoChipStack(ui::Canvas& canvas,
                         int centerX,
                         int baseBottomY,
                         int amount,
                         int chipDiameter) {
    if (amount <= 0 || chipDiameter < 10) return;
    const auto parts = decomposeCasinoChips(amount);
    if (parts.empty()) return;

    const int gapX = std::max(8, chipDiameter - 4);
    const int totalSpan = static_cast<int>(parts.size() - 1) * gapX;
    const int startCx = centerX - totalSpan / 2;
    const int stepY = std::max(2, chipDiameter / 8);

    for (size_t cIdx = 0; cIdx < parts.size(); ++cIdx) {
        const auto& part = parts[cIdx];
        const int drawCount = std::min(10, part.count);
        const int cx = startCx + static_cast<int>(cIdx) * gapX;
        const int by = baseBottomY + ((parts.size() == 3 && cIdx == 1) ? 3 : 0);
        canvas.fillCircle(static_cast<float>(cx + 2), static_cast<float>(by - chipDiameter / 2 + 3),
                          static_cast<float>(chipDiameter) * 0.48f, ui::rgba(0, 0, 0, 115));

        for (int k = 0; k < drawCount; ++k) {
            const int yTop = by - chipDiameter - k * stepY;
            ui::Rect dst{cx - chipDiameter / 2, yTop, chipDiameter, chipDiameter};
            if (!drawCardSpriteFit(canvas, part.asset, dst, 255)) {
                canvas.fillCircle(static_cast<float>(cx), static_cast<float>(yTop + chipDiameter / 2),
                                  static_cast<float>(chipDiameter) * 0.46f, part.fallbackCol);
                canvas.fillCircle(static_cast<float>(cx), static_cast<float>(yTop + chipDiameter / 2),
                                  static_cast<float>(chipDiameter) * 0.30f, ui::rgba(250, 204, 21));
            }
        }
    }
}

void drawCasinoChipStackInRect(ui::Canvas& canvas,
                               ui::Rect bounds,
                               int amount,
                               int preferredDiameter,
                               bool alignRight) {
    if (amount <= 0 || bounds.w < 12 || bounds.h < 12) return;
    const auto parts = decomposeCasinoChips(amount);
    if (parts.empty()) return;

    const int nCols = static_cast<int>(parts.size());
    const int padX = 4;
    const int padY = 2;
    const int availW = std::max(1, bounds.w - padX * 2);
    const int availH = std::max(1, bounds.h - padY * 2);

    int chipD = std::clamp(preferredDiameter, 14, std::max(14, availH));
    int gapX = (nCols <= 1) ? 0 : std::max(10, chipD - 3);
    int totalW = chipD + (nCols - 1) * gapX;
    if (totalW > availW && nCols > 1) {
        // Compress spacing first, then shrink diameter if still tight
        const int minGap = std::max(8, chipD / 2);
        gapX = std::clamp((availW - chipD) / (nCols - 1), minGap, gapX);
        totalW = chipD + (nCols - 1) * gapX;
        if (totalW > availW) {
            chipD = std::max(14, availW / std::max(1, nCols));
            gapX = (nCols <= 1) ? 0 : std::max(6, (availW - chipD) / (nCols - 1));
            totalW = chipD + (nCols - 1) * gapX;
        }
    }

    const int maxExtraH = std::max(0, availH - chipD);
    int maxCnt = 1;
    for (const auto& p : parts) maxCnt = std::max(maxCnt, std::min(10, p.count));
    int stepY = std::max(2, chipD / 8);
    if (maxCnt > 1 && maxExtraH > 0) {
        stepY = std::clamp(maxExtraH / (maxCnt - 1), 2, stepY);
    }
    const int maxDrawPerCol = std::max(1, (maxExtraH / std::max(1, stepY)) + 1);

    int startX = bounds.x + padX + (availW - totalW) / 2;
    if (alignRight) {
        startX = bounds.x + bounds.w - 6 - totalW;
    }
    const int baseBottomY = bounds.y + bounds.h - padY;

    canvas.setClip(bounds);
    for (int cIdx = 0; cIdx < nCols; ++cIdx) {
        const auto& part = parts[static_cast<size_t>(cIdx)];
        const int drawCount = std::min({part.count, 10, maxDrawPerCol});
        const int cx = startX + chipD / 2 + cIdx * gapX;
        canvas.fillCircle(static_cast<float>(cx + 1), static_cast<float>(baseBottomY - chipD / 2 + 2),
                          static_cast<float>(chipD) * 0.48f, ui::rgba(0, 0, 0, 110));
        for (int k = 0; k < drawCount; ++k) {
            const int yTop = baseBottomY - chipD - k * stepY;
            ui::Rect dst{cx - chipD / 2, yTop, chipD, chipD};
            if (!drawCardSpriteFit(canvas, part.asset, dst, 255)) {
                canvas.fillCircle(static_cast<float>(cx), static_cast<float>(yTop + chipD / 2),
                                  static_cast<float>(chipD) * 0.46f, part.fallbackCol);
                canvas.fillCircle(static_cast<float>(cx), static_cast<float>(yTop + chipD / 2),
                                  static_cast<float>(chipD) * 0.30f, ui::rgba(250, 204, 21));
            }
        }
    }
    canvas.resetClip();
}

void drawDealerPuck(ui::Canvas& canvas,
                    const ui::Fonts& fonts,
                    int centerX,
                    int centerY,
                    int diameter) {
    canvas.fillCircle(static_cast<float>(centerX + 1), static_cast<float>(centerY + 2),
                      static_cast<float>(diameter) * 0.50f, ui::rgba(0, 0, 0, 120));
    ui::Rect dst{centerX - diameter / 2, centerY - diameter / 2, diameter, diameter};
    if (!drawCardSpriteFit(canvas, "poker/dealer_puck.png", dst, 255)) {
        canvas.fillCircle(static_cast<float>(centerX), static_cast<float>(centerY),
                          static_cast<float>(diameter) * 0.48f, ui::rgba(245, 240, 224));
        const auto dealer = loftContextText("Distribuidor (inicial)", "D");
        const int dw = fonts.bold.measure(dealer, 13);
        fonts.bold.draw(canvas, dealer, centerX - dw / 2, fonts.bold.centeredY(dst.y, dst.h, 13),
                        13, ui::rgba(15, 23, 42));
    }
}

void drawStylizedUnoCardFace(ui::Canvas& canvas,
                             const ui::Fonts& fonts,
                             ui::Rect box,
                             const Card& card,
                             bool playable,
                             bool focused,
                             bool dimUnplayable,
                             bool drawContent) {
    if (box.w <= 4 || box.h <= 4) return;
    const int rad = std::clamp(box.w / 8, 5, 14);

    // Drop shadow & golden focus glow
    if (focused) {
        canvas.fillRect({box.x - 5, box.y - 5, box.w + 10, box.h + 10}, ui::rgba(253, 224, 71, 215), rad + 4);
    } else {
        canvas.fillRect({box.x + 3, box.y + 5, box.w, box.h}, ui::rgba(0, 0, 0, 135), rad);
    }

    // Crisp warm-ivory card frame
    canvas.fillRect(box, ui::rgba(250, 251, 254), rad);
    const int border = std::max(3, box.w / 18);
    ui::Rect inner{box.x + border, box.y + border,
                   std::max(2, box.w - border * 2), std::max(2, box.h - border * 2)};
    const int innerRad = std::max(3, rad - 3);

    // Rich vertical gradient fill
    canvas.fillRect(inner, unoTopColor(card.color), innerRad);
    if (inner.h >= 16) {
        ui::Rect gradRect{inner.x + 1, inner.y + inner.h / 3, std::max(1, inner.w - 2), inner.h - inner.h / 3 - 2};
        canvas.gradientV(gradRect, ui::withAlpha(unoBottomColor(card.color), 40), unoBottomColor(card.color));
    }
    canvas.strokeRect(inner, ui::rgba(12, 16, 26, 95), 1, innerRad);

    if (drawContent && box.w >= 44) {
        // Classic tilted inner oval highlight
        const bool isWild = (card.color == CardColor::Wild);
        const ui::Color ovalFill = isWild ? ui::rgba(255, 255, 255, 26) : ui::rgba(255, 255, 255, 58);
        const ui::Color ovalRing = isWild ? ui::rgba(250, 204, 21, 210) : ui::rgba(255, 255, 255, 225);
        drawTiltedInnerOval(canvas, inner, ovalFill, ovalRing);

        const int cx = box.x + box.w / 2;
        const int cy = box.y + box.h / 2;
        const ui::Color cornerInk = ui::rgba(252, 253, 255);
        const ui::Color cornerShadow = (card.color == CardColor::Yellow)
                                           ? ui::rgba(92, 58, 4, 225)
                                           : ui::rgba(10, 14, 24, 220);

        // Center Graphical Emblem or Bold Extruded Number
        const int iconSz = std::clamp((box.w * 54) / 100, 24, 68);
        ui::Rect iconR{cx - iconSz / 2, cy - iconSz / 2, iconSz, iconSz};

        switch (card.type) {
            case CardType::Number0_9: {
                const std::string numStr = card.label();
                const int numPx = std::clamp((box.w * 42) / 100, 20, 48);
                const int nw = fonts.bold.measure(numStr, numPx);
                const int nx = cx - nw / 2;
                const int ny = fonts.bold.centeredY(box.y, box.h, numPx);
                fonts.bold.draw(canvas, numStr, nx + 2, ny + 3, numPx, cornerShadow);
                fonts.bold.draw(canvas, numStr, nx, ny, numPx, cornerInk);
                break;
            }
            case CardType::Skip:
                if (!drawCardSpriteFit(canvas, "um/action_skip.png", iconR, 255)) {
                    drawShadowedText(canvas, fonts.bold, loftText("PULAR"), cx - 20, cy - 10, 18, cornerInk, cornerShadow);
                }
                break;
            case CardType::Reverse:
                if (!drawCardSpriteFit(canvas, "um/action_reverse.png", iconR, 255)) {
                    drawShadowedText(canvas, fonts.bold, loftText("INV"), cx - 18, cy - 10, 18, cornerInk, cornerShadow);
                }
                break;
            case CardType::DrawTwo:
                if (!drawCardSpriteFit(canvas, "um/action_plus2.png", iconR, 255)) {
                    drawShadowedText(canvas, fonts.bold, "+2", cx - 14, cy - 12, 24, cornerInk, cornerShadow);
                }
                break;
            case CardType::WildChoice: {
                const int wSz = std::clamp((box.w * 60) / 100, 28, 74);
                drawCardSpriteFit(canvas, "um/wild_wheel.png", {cx - wSz / 2, cy - wSz / 2, wSz, wSz}, 255);
                break;
            }
            case CardType::WildDrawFour: {
                const int wSz = std::clamp((box.w * 64) / 100, 30, 78);
                drawCardSpriteFit(canvas, "um/wild_plus4.png", {cx - wSz / 2, cy - wSz / 2, wSz, wSz}, 255);
                break;
            }
        }

        // Top-left & Bottom-right corner indices
        const std::string cSym = unoCornerSymbol(card);
        const int cPx = std::clamp(box.w / 6, 12, 17);
        drawShadowedText(canvas, fonts.bold, cSym, inner.x + 5, inner.y + 3, cPx, cornerInk, cornerShadow);
        if (box.w >= 72) {
            const int cwSym = fonts.bold.measure(cSym, cPx);
            drawShadowedText(canvas, fonts.bold, cSym,
                             inner.x + inner.w - cwSym - 5,
                             inner.y + inner.h - cPx - 5,
                             cPx, cornerInk, cornerShadow);
        }
    }

    if (dimUnplayable && !playable) {
        canvas.fillRect(box, ui::rgba(6, 10, 18, 138), rad);
    } else if (playable) {
        canvas.strokeRect(box, focused ? ui::rgba(253, 224, 71, 255) : ui::rgba(255, 255, 255, 235), 2, rad);
    } else {
        canvas.strokeRect(box, ui::rgba(203, 213, 225, 180), 1, rad);
    }
}

void drawStylizedUnoCardBack(ui::Canvas& canvas,
                             const ui::Fonts& fonts,
                             ui::Rect box,
                             int stackLayers,
                             bool drawContent) {
    if (box.w <= 4 || box.h <= 4) return;
    const int rad = std::clamp(box.w / 8, 4, 14);

    // Optional 3D stacked deck edges underneath
    for (int s = stackLayers; s >= 1; --s) {
        ui::Rect layer{box.x + s * 3, box.y + s * 3, box.w, box.h};
        canvas.fillRect(layer, (s % 2 == 0) ? ui::rgba(203, 213, 225) : ui::rgba(148, 163, 184), rad);
        canvas.strokeRect(layer, ui::rgba(15, 23, 42, 180), 1, rad);
    }
    canvas.fillRect({box.x + 3, box.y + 5, box.w, box.h}, ui::rgba(0, 0, 0, 140), rad);

    if (drawContent && box.w >= 26) {
        if (auto art = getCardAssetScaled("um/card_back.png", box.w, box.h)) {
            canvas.drawImage(*art, box.x, box.y, 255, rad);
            canvas.strokeRect(box, ui::rgba(248, 250, 252, 220), 1, rad);
            return;
        }
    }

    canvas.fillRect(box, ui::rgba(248, 250, 252), rad);
    ui::Rect inner{box.x + 3, box.y + 3, std::max(2, box.w - 6), std::max(2, box.h - 6)};
    canvas.fillRect(inner, ui::rgba(15, 23, 42), std::max(2, rad - 2));
    canvas.strokeRect(inner, ui::rgba(232, 184, 62, 210), 1, std::max(2, rad - 2));
    if (drawContent && box.w >= 52) {
        const int uw = fonts.bold.measure(loftText("UM"), 20);
        fonts.bold.draw(canvas, loftText("UM"), box.x + (box.w - uw) / 2, fonts.bold.centeredY(box.y, box.h, 20),
                        20, ui::rgba(250, 204, 21));
    }
}

void drawUnoDirectionRing(ui::Canvas& canvas,
                          int cx,
                          int cy,
                          int rx,
                          int ry,
                          int direction,
                          ui::Color activeColor,
                          float nowSec) {
    // Subtle dotted/segmented glowing orbit around center piles indicating turn direction!
    const float dirSign = (direction >= 0) ? 1.0f : -1.0f;
    const float basePhase = nowSec * 0.85f * dirSign;
    constexpr int kDots = 36;
    for (int i = 0; i < kDots; ++i) {
        // Leave narrow gaps at top/bottom for banners/pills
        const float frac = static_cast<float>(i) / static_cast<float>(kDots);
        const float ang = frac * 6.2831853f;
        const float px = static_cast<float>(cx) + std::cos(ang) * static_cast<float>(rx);
        const float py = static_cast<float>(cy) + std::sin(ang) * static_cast<float>(ry);
        const float wave = 0.45f + 0.55f * std::sin((frac * 2.0f - basePhase) * 6.2831853f);
        const uint8_t alpha = static_cast<uint8_t>(std::clamp(28.0f + 95.0f * wave, 18.0f, 130.0f));
        canvas.fillCircle(px, py, (i % 9 == 0) ? 3.8f : 2.2f, ui::withAlpha(activeColor, alpha));
    }

    // Two orbiting directional arrowheads on the left & right flanks of the ring
    for (int aIdx = 0; aIdx < 2; ++aIdx) {
        const float ang = (aIdx == 0 ? 0.0f : 3.1415926f) + 0.18f * std::sin(nowSec * 2.2f);
        const float px = static_cast<float>(cx) + std::cos(ang) * static_cast<float>(rx);
        const float py = static_cast<float>(cy) + std::sin(ang) * static_cast<float>(ry);
        // Tangent vector along direction of play
        const float tx = -std::sin(ang) * dirSign;
        const float ty = std::cos(ang) * dirSign;
        const float nx = -ty;
        const float ny = tx;
        for (int s = 0; s < 7; ++s) {
            const float back = static_cast<float>(s) * 1.6f;
            const float spread = static_cast<float>(s) * 0.95f;
            canvas.fillCircle(px - tx * back + nx * spread, py - ty * back + ny * spread,
                              2.0f, ui::withAlpha(activeColor, 205));
            canvas.fillCircle(px - tx * back - nx * spread, py - ty * back - ny * spread,
                              2.0f, ui::withAlpha(activeColor, 205));
        }
    }
}

void drawDiegeticPromptTrigger(ui::Canvas& canvas,
                               const ui::Fonts& fonts,
                               ui::Rect r,
                               ui::PadButton padBtn,
                               bool isFaceButton,
                               const std::string& label,
                               const std::string& goldSuffix,
                               bool enabled,
                               bool focused,
                               ui::Color accentColor,
                               const char* trailingChipAsset) {
    if (r.w <= 8 || r.h <= 8) return;
    const int rad = r.h / 2;
    const ui::Color kGold = ui::rgba(250, 204, 21);
    const ui::Color kCream = ui::rgba(252, 246, 232);

    // Grounded drop shadow onto the wood/felt (no outer box container!)
    canvas.fillRect({r.x + 2, r.y + 5, r.w, r.h}, ui::rgba(0, 0, 0, enabled ? 145 : 85), rad);

    if (enabled && focused) {
        canvas.fillRect({r.x - 3, r.y - 3, r.w + 6, r.h + 6}, ui::withAlpha(kGold, 68), rad + 3);
    }

    // Smoked espresso/obsidian capsule body with subtle warm tint when focused
    const ui::Color bodyBg = !enabled
                                 ? ui::rgba(16, 14, 13, 128)
                                 : (focused ? ui::rgba(26, 20, 16, 238) : ui::rgba(14, 12, 11, 198));
    canvas.fillRect(r, bodyBg, rad);
    if (enabled && focused) {
        canvas.fillRect({r.x + 3, r.y + 3, r.w - 6, r.h - 6}, ui::withAlpha(accentColor, 46), std::max(4, rad - 3));
    }

    const ui::Color rimCol = !enabled
                                 ? ui::rgba(120, 113, 108, 95)
                                 : (focused ? kGold : ui::withAlpha(accentColor, 175));
    canvas.strokeRect(r, rimCol, (enabled && focused) ? 2 : 1, rad);

    // Left dynamic controller glyph or keyboard keycap
    const bool kb = ui::g_keyboardHints.load();
    const ui::GlyphStyle style = ui::g_glyphStyle.load();
    const int cy = r.y + r.h / 2;
    int contentX = r.x + 14;

    if (isFaceButton && !kb) {
        const float btnR = std::clamp(static_cast<float>(r.h) * 0.28f, 11.0f, 15.5f);
        const float btnCx = static_cast<float>(r.x + 12) + btnR;
        ui::drawFaceButton(canvas, fonts.bold, style, padBtn, btnCx, static_cast<float>(cy), btnR);
        contentX = static_cast<int>(std::lround(btnCx + btnR)) + 11;
    } else {
        std::string keyTxt = kb ? ui::keyLabelForButton(padBtn) : ui::shortButtonGlyph(style, padBtn);
        if (!kb && padBtn == ui::PadButton::Options) {
            keyTxt = (style == ui::GlyphStyle::Xbox) ? "Menu" : "OPTIONS";
        }
        const int keyPx = (r.h >= 46) ? 13 : 11;
        const int keyW = std::max(26, fonts.bold.measure(keyTxt, keyPx) + 14);
        const int keyH = std::min(r.h - 12, (r.h >= 46) ? 26 : 22);
        ui::Rect keyCap{r.x + 10, cy - keyH / 2, keyW, keyH};
        canvas.fillRect(keyCap, enabled ? ui::rgba(255, 248, 230, 34) : ui::rgba(255, 255, 255, 16), 8);
        canvas.strokeRect(keyCap, enabled ? ui::rgba(238, 206, 128, 170) : ui::rgba(148, 163, 184, 80), 1, 8);
        const int kw = fonts.bold.measure(keyTxt, keyPx);
        fonts.bold.draw(canvas, keyTxt, keyCap.x + (keyCap.w - kw) / 2,
                        fonts.bold.centeredY(keyCap.y, keyCap.h, keyPx), keyPx,
                        enabled ? kCream : ui::rgba(148, 163, 184, 150));
        contentX = keyCap.x + keyCap.w + 10;
    }

    // Optional trailing mini casino chip icon
    int rightLimit = r.x + r.w - 14;
    if (trailingChipAsset && enabled && r.h >= 44) {
        const int chipSz = std::min(28, r.h - 18);
        ui::Rect chipR{rightLimit - chipSz, cy - chipSz / 2, chipSz, chipSz};
        if (drawCardSpriteFit(canvas, trailingChipAsset, chipR, 255)) {
            rightLimit = chipR.x - 8;
        }
    }

    const int textPx = (r.h >= 50) ? 18 : ((r.h >= 40) ? 15 : 13);
    const ui::Color labelCol = !enabled ? ui::rgba(148, 163, 184, 135) : (focused ? ui::rgba(255, 255, 255) : kCream);

    if (goldSuffix.empty()) {
        fonts.bold.drawTruncated(canvas, label, contentX,
                                 fonts.bold.centeredY(r.y, r.h, textPx),
                                 textPx, std::max(24, rightLimit - contentX), labelCol);
    } else {
        const int lw = fonts.bold.measure(label, textPx);
        const int sw = fonts.bold.measure(goldSuffix, textPx);
        const int avail = std::max(24, rightLimit - contentX);
        if (lw + 8 + sw <= avail) {
            fonts.bold.draw(canvas, label, contentX, fonts.bold.centeredY(r.y, r.h, textPx), textPx, labelCol);
            fonts.bold.draw(canvas, goldSuffix, contentX + lw + 8,
                            fonts.bold.centeredY(r.y, r.h, textPx), textPx,
                            enabled ? kGold : ui::rgba(148, 163, 184, 135));
        } else {
            fonts.bold.drawTruncated(canvas, label + " " + goldSuffix, contentX,
                                     fonts.bold.centeredY(r.y, r.h, textPx),
                                     textPx, avail, enabled ? kGold : labelCol);
        }
    }
}

void drawCasinoChipMedallion(ui::Canvas& canvas,
                             const ui::Fonts& fonts,
                             ui::Rect r,
                             const char* chipAsset,
                             const std::string& label,
                             bool enabled,
                             bool focused,
                             ui::Color accentColor) {
    if (r.w <= 8 || r.h <= 8) return;
    const int rad = r.h / 2;
    const ui::Color kGold = ui::rgba(250, 204, 21);

    canvas.fillRect({r.x + 2, r.y + 4, r.w, r.h}, ui::rgba(0, 0, 0, enabled ? 135 : 75), rad);
    if (enabled && focused) {
        canvas.fillRect({r.x - 2, r.y - 2, r.w + 4, r.h + 4}, ui::withAlpha(kGold, 72), rad + 2);
    }
    canvas.fillRect(r, !enabled ? ui::rgba(18, 16, 15, 130)
                                : (focused ? ui::rgba(32, 24, 16, 242) : ui::rgba(18, 15, 13, 218)), rad);
    if (enabled && focused) {
        canvas.fillRect({r.x + 2, r.y + 2, r.w - 4, r.h - 4}, ui::withAlpha(accentColor, 42), std::max(3, rad - 2));
    }
    canvas.strokeRect(r, !enabled ? ui::rgba(100, 116, 139, 90)
                                  : (focused ? kGold : ui::rgba(214, 174, 88, 150)),
                      (enabled && focused) ? 2 : 1, rad);

    const int cy = r.y + r.h / 2;
    int tx = r.x + 12;
    if (chipAsset) {
        const int sz = std::min(28, r.h - 12);
        ui::Rect cr{r.x + 8, cy - sz / 2, sz, sz};
        if (drawCardSpriteFit(canvas, chipAsset, cr, enabled ? 255 : 110)) {
            tx = cr.x + cr.w + 7;
        }
    }
    const int px = 15;
    fonts.bold.drawTruncated(canvas, label, tx, fonts.bold.centeredY(r.y, r.h, px), px,
                             std::max(20, (r.x + r.w - 10) - tx),
                             !enabled ? ui::rgba(148, 163, 184, 130)
                                      : (focused ? ui::rgba(255, 255, 255) : ui::rgba(248, 242, 228)));
}

ui::Rect cardResultButton(int width, int height, bool exit) {
    return {width / 2 + (exit ? 244 : -44), height / 2 + 156, exit ? 246 : 264, 64};
}

void drawCardMatchResult(ui::Canvas& canvas, const ui::Fonts& fonts, bool poker, bool won,
                         const std::string& winner, int gold, bool exitFocused) {
    const int width = canvas.width();
    const int height = canvas.height();
    const ui::Rect panel{width / 2 - 560, height / 2 - 250, 1120, 500};
    const ui::Color brass = ui::rgba(225, 179, 91);
    const ui::Color accent = won ? ui::rgba(255, 213, 114) : ui::rgba(225, 175, 172);
    const ui::Color ink = ui::rgba(255, 245, 226);
    canvas.fillRect({0, 0, width, height}, ui::rgba(8, 7, 9, 190));
    canvas.fillRect({panel.x, panel.y + 12, panel.w, panel.h}, ui::rgba(0, 0, 0, 184), 30);
    canvas.fillRect(panel, poker ? ui::rgba(62, 34, 21) : ui::rgba(25, 36, 43), 30);
    canvas.strokeRect(panel, brass, 2, 30);

    const ui::Rect felt{panel.x + 20, panel.y + 20, 438, panel.h - 40};
    const char* backdrop = poker ? "poker/felt_mat.png" : "um/table_backdrop.png";
    if (auto art = getCardAssetScaled(backdrop, felt.w, felt.h))
        canvas.drawImage(*art, felt.x, felt.y, 255, 20);
    else
        canvas.fillRect(felt, poker ? ui::rgba(17, 69, 48) : ui::rgba(16, 57, 69), 20);
    canvas.fillRect(felt, ui::rgba(1, 8, 10, won ? 24 : 94), 20);
    canvas.strokeRect(felt, ui::withAlpha(brass, 180), 2, 20);

    if (poker) {
        drawCardSpriteFit(canvas, "poker/card_back.png", {felt.x + 102, felt.y + 102, 146, 204});
        drawCardSpriteFit(canvas, "poker/card_back.png", {felt.x + 172, felt.y + 78, 146, 204});
        drawCasinoChipStack(canvas, felt.x + 224, felt.y + 335, 740, 58);
    } else {
        drawStylizedUnoCardBack(canvas, fonts, {felt.x + 129, felt.y + 77, 180, 254}, 4);
        drawCardSpriteFit(canvas, "um/wild_wheel.png", {felt.x + 254, felt.y + 259, 92, 92});
    }

    const int x = panel.x + 516;
    fonts.semibold.draw(canvas, loftText(poker ? "POKER" : "UM"), x, panel.y + 63, 22, brass);
    fonts.bold.draw(canvas, loftText(won ? "Vitória" : "Derrota"), x, panel.y + 105, 66, accent);
    canvas.fillRect({x, panel.y + 197, 534, 1}, ui::withAlpha(brass, 150));
    if (!winner.empty())
        fonts.semibold.drawTruncated(canvas, std::string(loftText("Vencedor: ")) + winner, x,
                                     panel.y + 225, 28, 534, ink);
    if (gold > 0)
        fonts.bold.draw(canvas, loftFormatText("+%1 Gold", std::to_string(gold)), x, panel.y + 292, 27, brass);
    drawDiegeticPromptTrigger(canvas, fonts, cardResultButton(width, height, false),
                              ui::PadButton::Cross, true, loftText("Revanche"), "", true, !exitFocused, brass);
    drawDiegeticPromptTrigger(canvas, fonts, cardResultButton(width, height, true),
                              ui::PadButton::Circle, true, loftText("Voltar ao Loft"), "", true, exitFocused, accent);
}

} // namespace xc::loft::cards

// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP
// The in-app notices' look (ui/toast_view.h).
#include <cstddef>
#include "ui/toast_view.h"

#include <algorithm>

namespace xc::ui {

namespace {

constexpr int kPx = 24, kLineH = 34, kPadX = 28, kPadY = 16, kMaxTextW = 640, kGap = 12;
constexpr Color kPanel = rgba(40, 40, 40, 240);
constexpr Color kAccent = rgba(16, 124, 16);  // the app's green, down the left edge
constexpr Color kText = rgba(255, 255, 255);

std::vector<std::string> lines(const Fonts& fonts, const std::string& text) {
    return fonts.semibold.wrap(text, kPx, kMaxTextW, 3);
}

int widest(const Fonts& fonts, const std::vector<std::string>& ls) {
    int w = 0;
    for (const auto& l : ls) w = std::max(w, fonts.semibold.measure(l, kPx));
    return w;
}

}  // namespace

void drawToasts(Canvas& c, const Fonts& fonts, const std::vector<std::string>& texts, int right, int top) {
    int y = top;
    for (const auto& text : texts) {
        auto ls = lines(fonts, text);
        if (ls.empty()) continue;
        int w = widest(fonts, ls) + 2 * kPadX, h = static_cast<int>(ls.size()) * kLineH + 2 * kPadY;
        Rect r{right - w, y, w, h};
        c.fillRect({r.x + 4, r.y + 6, r.w, r.h}, rgba(0, 0, 0, 110), 18);  // shadow
        c.fillRect(r, kPanel, 18);
        c.fillRect({r.x, r.y + 14, 5, r.h - 28}, kAccent, 2);
        int ty = (ls.size() == 1) ? fonts.semibold.centeredY(r.y, r.h, kPx)
                                  : (r.y + (r.h - (static_cast<int>(ls.size() - 1) * kLineH + kPx)) / 2);
        for (const auto& l : ls) {
            fonts.semibold.draw(c, l, r.x + kPadX, ty, kPx, kText);
            ty += kLineH;
        }
        y += h + kGap;
    }
}

void renderToastPanel(Canvas& c, const Fonts& fonts, const std::vector<std::string>& texts) {
    // One opaque panel (an overlay is a single rectangle): the notices one
    // under the other, a thin line between them.
    std::vector<std::vector<std::string>> all;
    int w = 0, h = 2 * kPadY;
    for (const auto& text : texts) {
        auto ls = lines(fonts, text);
        if (ls.empty()) continue;
        w = std::max(w, widest(fonts, ls));
        h += static_cast<int>(ls.size()) * kLineH + (all.empty() ? 0 : kGap);
        all.push_back(std::move(ls));
    }
    c.reset(std::max(1, w + 2 * kPadX), std::max(1, h), rgba(30, 30, 30));
    c.fillRect({0, 0, 5, c.height()}, kAccent);
    int y = kPadY;
    for (size_t i = 0; i < all.size(); ++i) {
        if (i) {
            c.fillRect({kPadX, y + kGap / 2 - 1, c.width() - 2 * kPadX, 1}, rgba(255, 255, 255, 40));
            y += kGap;
        }
        for (const auto& l : all[i]) {
            fonts.semibold.draw(c, l, kPadX, y, kPx, kText);
            y += kLineH;
        }
    }
}

Canvas renderToastPanel(const Fonts& fonts, const std::vector<std::string>& texts) {
    Canvas c(0, 0);
    renderToastPanel(c, fonts, texts);
    return c;
}

void renderProgressPanel(Canvas& c, const Fonts& fonts, const std::string& title,
                         const std::string& subtitle, float progress, bool completed) {
    const float clamped = std::clamp(progress, 0.0f, 1.0f);
    const int pct = completed ? 100 : static_cast<int>(clamped * 100.0f + 0.5f);
    const std::string pctText = std::to_string(pct) + "%";

    const int titlePx = 20;
    const int subPx = 14;
    const int padX = fonts.scaleMetric(22);
    const int padY = fonts.scaleMetric(14);
    const int barH = fonts.scaleMetric(10);
    const int pctW = fonts.bold.measure("100%", titlePx);
    const int titleW = fonts.semibold.measure(title, titlePx);
    const int subW = fonts.regular.measure(subtitle, subPx);
    const int maxTextW = std::max(titleW + pctW + fonts.scaleMetric(28), subW);
    const int w = std::clamp(maxTextW + 2 * padX + 10, fonts.scaleMetric(480), fonts.scaleMetric(680));
    const int h = fonts.scaleMetric(92);

    c.reset(w, h, rgba(26, 28, 32, 242));
    c.strokeRect({0, 0, w, h}, rgba(255, 255, 255, 42), 1, 0);

    const Color accent = completed ? rgba(34, 197, 94) : kAccent;
    c.fillRect({0, 0, 5, h}, accent);

    const int contentX = padX + 3;
    const int contentW = w - contentX - padX;
    const int titleY = padY - fonts.scaleMetric(2);
    const int rightPctW = fonts.bold.measure(pctText, titlePx);
    const int titleMaxW = std::max(80, contentW - rightPctW - fonts.scaleMetric(14));
    fonts.semibold.drawTruncated(c, title, contentX, titleY, titlePx, titleMaxW, kText);
    fonts.bold.draw(c, pctText, contentX + contentW - rightPctW, titleY, titlePx,
                    completed ? rgba(74, 222, 128) : kText);

    const int barY = titleY + fonts.semibold.scaledPx(titlePx) + fonts.scaleMetric(10);
    const int barR = std::max(2, barH / 2);
    c.fillRect({contentX, barY, contentW, barH}, rgba(255, 255, 255, 28), barR);
    const int fillW = completed ? contentW : std::max(barH, static_cast<int>(contentW * clamped));
    if (clamped > 0.0f || completed) {
        c.fillRect({contentX, barY, std::min(fillW, contentW), barH}, rgba(34, 197, 94), barR);
        if (!completed && fillW > barH + 8) {
            const int hiW = std::min(fonts.scaleMetric(18), fillW - 4);
            c.fillRect({contentX + fillW - hiW - 2, barY + 1, hiW, std::max(2, barH - 2)},
                       rgba(134, 239, 172, 180), std::max(1, barR - 1));
        }
    }

    if (!subtitle.empty()) {
        const int subY = barY + barH + fonts.scaleMetric(8);
        fonts.regular.drawTruncated(c, subtitle, contentX, subY, subPx, contentW, rgba(185, 192, 200));
    }
}

Canvas renderProgressPanel(const Fonts& fonts, const std::string& title,
                           const std::string& subtitle, float progress, bool completed) {
    Canvas c(0, 0);
    renderProgressPanel(c, fonts, title, subtitle, progress, completed);
    return c;
}

}  // namespace xc::ui

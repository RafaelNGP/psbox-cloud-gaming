// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP
#include <cmath>
#include <cstddef>
#include <cstdint>
#include "ui/app_ui_internal.h"
#include "ui/cloud_time.h"
#include "ui/loft_multiplayer_compatibility.h"
#include "loft/loft_screen.h"

#include <algorithm>

namespace xc::ui {

void AppUi::drawPads(Canvas& c) {
    // Bottom left, on the line of the button hints (which are right-aligned).
    drawPadRow(c, fonts_.bold, compact43_ ? 276 : kMargin, kH - 26 - padIconHeight(48), 48, 16, pads_, kBg,
               fonts_.hasIcons ? &fonts_.icons : nullptr);
}

bool AppUi::needsRedraw(uint64_t nowMs) const {
    std::lock_guard<std::mutex> lock(mutex_);
    if (screen_ == Screen::Streaming) return false;
    if (screen_ == Screen::Loft) {
        const uint32_t interval = loft_ ? loft_->recommendedFrameIntervalMs() : 16u;
        return dirty_ || (nowMs - lastRender_ >= interval);
    }
    if (dirty_ || animating_) return true;
    if (mouseCursorVisible_ && nowMs >= mouseCursorVisibleUntil_) return true;
    // A desktop's toast came or went (the PS5 sends system notifications).
    if (platform::toastsEnabled() && platform::toasts().version(nowMs) != toastsDrawn_) return true;
    // Spinners keep moving (about 30 fps is enough).
    bool spinner = screen_ == Screen::Splash || screen_ == Screen::SignIn || screen_ == Screen::Launching ||
                   screen_ == Screen::Updating ||
                   (screen_ == Screen::Settings && ((tester_ == Tester::SignInCheck && signInCheck_.running) ||
                                                    (tester_ == Tester::NetworkTest && networkTest_.running)));
#if defined(XC_TARGET_WEBOS)
    constexpr uint64_t kSpinnerIntervalMs = 66;
#else
    constexpr uint64_t kSpinnerIntervalMs = 33;
#endif
    return spinner && nowMs - lastRender_ >= kSpinnerIntervalMs;
}

uint32_t AppUi::targetFrameIntervalMs() const {
    std::lock_guard<std::mutex> lock(mutex_);
    if (screen_ == Screen::Loft && loft_) {
        return loft_->recommendedFrameIntervalMs();
    }
    return 16u;
}

void AppUi::drawCentered(Canvas& c, const Font& f, const std::string& text, int y, int px, Color color) {
    f.draw(c, text, (kW - f.measure(text, px)) / 2, y, px, color);
}

void AppUi::drawBackground(Canvas& c) {
    c.gradientV({0, 0, kW, kH}, rgba(24, 28, 24), kBg);
}

void AppUi::drawLogo(Canvas& c, float cx, float cy, float r) { drawBrandMark(c, cx, cy, r); }

void AppUi::drawGamerscoreBadge(Canvas& c, float cx, float cy, float r) {
    // A filled disc with a "G" cut out of it, drawn from shapes (a letter of
    // the font never sits in the middle of a circle): a ring open at the
    // upper right, and its bar from the centre to the ring.
    c.fillCircle(cx, cy, r, kGray);
    const float ring = r * 0.56f, t = r * 0.24f;
    const float kGap = 0.95f;  // radians left open, above 3 o'clock
    c.strokeArc(cx, cy, ring, t, 0.0f, 6.2832f - kGap, kBg);
    c.line(cx + r * 0.05f, cy, cx + ring + t * 0.5f, cy, t, kBg);
}

// The account's cloud time (Xbox limits it each month since November 2026),
// under the brand name: the left side, the account's own (name, score, plan)
// being on the right. What is left of the month's hours and a bar; orange
// from 2 h left, red at none. An unlimited account says so; nothing when it
// is not known.
void AppUi::drawCloudTime(Canvas& c, int x, int y) {
#if defined(__ANDROID__)
    constexpr int kPx = 22, kLineH = 28;
    constexpr float kClockR = 10.0f;
    constexpr int kBarH = 6;
    constexpr int kPad = 26;
#else
    constexpr int kPx = 15, kLineH = 20;
    constexpr float kClockR = 7.0f;
    constexpr int kBarH = 4;
    constexpr int kPad = 20;
#endif
    const int ty = fonts_.semibold.centeredY(y, kLineH, kPx);
    const float iconY = y + kLineH / 2.0f;
    // A free account plays in sessions of a fixed length: "unlimited" would be wrong for it.
    if (freeTierSessionSeconds_ > 0 && isFreeAccountLocked()) {
        drawClockIcon(c, x + kClockR, iconY, kClockR, kGray);
        fonts_.semibold.draw(c, trf(Str::CloudTimeFreeTier, std::to_string(freeTierSessionSeconds_ / 60)), x + kPad, ty, kPx, kGray);
        return;
    }
    if (playtimeUnlimited_) {
        drawClockIcon(c, x + kClockR, iconY, kClockR, kGray);
        fonts_.semibold.draw(c, tr(Str::CloudTimeUnlimited), x + kPad, ty, kPx, kGray);
        return;
    }
    if (playtimeRemaining_ < 0) return;
    const Color col = playtimeRemaining_ <= 0      ? rgba(240, 100, 100)
                      : playtimeRemaining_ < 7260 ? rgba(255, 160, 40)
                                                   : kGray;
    drawClockIcon(c, x + kClockR, iconY, kClockR, col);
    int end = fonts_.semibold.draw(c, trf(Str::CloudTimeLeft, formatCloudTime(playtimeRemaining_)), x + kPad, ty, kPx, col);
    if (playtimeMax_ <= 0) return;
    end = fonts_.semibold.draw(c, " " + trf(Str::CloudTimeOf, formatCloudTime(playtimeMax_)), end, ty, kPx, kDim);
    // As wide as the brand name, or the line when that is longer.
#if defined(__ANDROID__)
    constexpr int kBrandPx = 30;
#else
    constexpr int kBrandPx = 22;
#endif
    const int w = std::max(fonts_.semibold.measure(tr(Str::CloudGaming), kBrandPx), end - x);
    const Rect bar{x, y + kLineH + 2, w, kBarH};
    c.fillRect(bar, rgba(255, 255, 255, 36), 2);
    const double f = std::clamp(static_cast<double>(playtimeRemaining_) / static_cast<double>(playtimeMax_), 0.0, 1.0);
    if (const int fw = static_cast<int>(w * f + 0.5); fw > 0) c.fillRect({x, bar.y, std::max(fw, 4), bar.h}, col, 2);
}

void AppUi::drawTopBar(Canvas& c) {
    const bool hasCloudTime = playtimeUnlimited_ || playtimeRemaining_ >= 0;
#if defined(__ANDROID__)
    constexpr int kLogoR = 30;
    constexpr int kBrandPx = 30;
    constexpr int kAvatar = 64;
    constexpr int kGamertagPx = 30;
    constexpr int kSubPlanPx = 16;
    constexpr int kSubBoxH = 24;
    constexpr int kSubGpPx = 18;
    constexpr int kLineY = 74, kLineH = 28, kLinePx = 22;
    constexpr float kBadgeR = 11.5f;
    constexpr int kBadgeMargin = 16;
#else
    constexpr int kLogoR = 22;
    constexpr int kBrandPx = 22;
    constexpr int kAvatar = 52;
    constexpr int kGamertagPx = 22;
    constexpr int kSubPlanPx = 11;
    constexpr int kSubBoxH = 16;
    constexpr int kSubGpPx = 14;
    constexpr int kLineY = 76, kLineH = 22, kLinePx = 17;
    constexpr float kBadgeR = 8.5f;
    constexpr int kBadgeMargin = 13;
#endif

    const int leftMargin = compact43_ ? 264 : kMargin;
    if (!compact43_) {
        drawLogo(c, leftMargin + kLogoR, 72, kLogoR);
        int brandX = leftMargin + kLogoR * 2 + 20;
        if (hasCloudTime) {
            fonts_.semibold.draw(c, tr(Str::CloudGaming), brandX, 42, kBrandPx, kWhite);
            drawCloudTime(c, brandX, 72);
        } else {
            fonts_.semibold.draw(c, tr(Str::CloudGaming), brandX, 58, kBrandPx, kWhite);
        }
    }

    // Avatar (and Settings touch button on single-screen touchscreen devices; hidden in compact 4:3 / dual-screen)
    const bool hasTouch = platform::hasTouchscreen() && !compact43_;
    const int rightEdge = compact43_ ? 1656 : (kW - kMargin);
    const int kAvatarRight = hasTouch ? (kW - 120) : rightEdge;
    int x = kAvatarRight - kAvatar;
    int avatarY = 72 - kAvatar / 2;
    if (auto pic = images_.get(gamerpicUrl_, kAvatar, kAvatar)) {
        c.drawImage(*pic, x, avatarY, 255, -1);
    } else {
        c.fillCircle(x + kAvatar / 2.0f, 72, kAvatar / 2.0f, kPanel);
    }

    // Dedicated Settings touch button, shown only on single-screen touchscreen devices
    if (hasTouch) {
        constexpr int kBtnSz = 52;
        Rect settingsBtn{kAvatarRight + (120 - kBtnSz) / 2, 46, kBtnSz, kBtnSz};
        c.fillRect(settingsBtn, rgba(255, 255, 255, 18), 26);
        c.strokeRect(settingsBtn, rgba(255, 255, 255, 45), 1, 26);
        float scx = settingsBtn.x + 26.0f, scy = settingsBtn.y + 26.0f;
        for (int a = 0; a < 6; ++a) {
            float angle = a * (3.14159265f / 3.0f);
            float ca = std::cos(angle), sa = std::sin(angle);
            c.line(scx + 7.0f * ca, scy + 7.0f * sa, scx + 14.0f * ca, scy + 14.0f * sa, 3.5f, kWhite);
        }
        c.strokeCircle(scx, scy, 9.5f, 3.5f, kWhite);
        c.fillCircle(scx, scy, 4.0f, rgba(20, 20, 20));
    }
    if (!gamertag_.empty()) {
        // The name; under it the gamerscore (its badge and the number, the
        // thousands grouped as the language writes them) and the Game Pass
        // plan, right-aligned to the picture as the Xbox app shows them.
        bool isFree = subscription_.empty() || (subscription_ != "GamePass" && xcloud::planTier(subscription_) == 0);
        bool second = !gamerscore_.empty() || !subscription_.empty() || isFree;
        int w = fonts_.semibold.measure(gamertag_, kGamertagPx);
        fonts_.semibold.draw(c, gamertag_, x - 16 - w, second ? (kGamertagPx == 30 ? 38 : 44) : 59, kGamertagPx, kWhite);
        int right = x - 16;
        const float midY = kLineY + kLineH / 2.0f;
        if (!subscription_.empty()) {
            // "GAME PASS", and the plan in an outlined box when it is known
            // ("GamePass": a member, the plan not known).
            int left = right;
            if (subscription_ != "GamePass") {
                std::string plan = subscription_;
                for (auto& ch : plan) ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
                int pw = fonts_.bold.measure(plan, kSubPlanPx);
                Rect box{right - pw - 10, static_cast<int>(midY) - kSubBoxH / 2, pw + 10, kSubBoxH};
                c.strokeRect(box, kGray, 1, 2);
                fonts_.bold.draw(c, plan, box.x + 5, fonts_.bold.centeredY(box.y, box.h, kSubPlanPx), kSubPlanPx, kGray);
                left = box.x - 6;
            }
            const char* gp = "GAME PASS";
            int gw = fonts_.semibold.measure(gp, kSubGpPx);
            fonts_.semibold.draw(c, gp, left - gw, fonts_.semibold.centeredY(kLineY, kLineH, kSubGpPx), kSubGpPx, kGray);
            right = left - gw - 16;
        } else if (isFree) {
            // "XBOX GAME PASS" and FREE in its box, as a plan's name is shown.
            const char* freeLabel = "FREE";
            int fw = fonts_.bold.measure(freeLabel, kSubPlanPx);
            Rect box{right - fw - 12, static_cast<int>(midY) - kSubBoxH / 2, fw + 12, kSubBoxH};
            c.fillRect(box, rgba(255, 255, 255, 20), 4);
            c.strokeRect(box, rgba(160, 160, 175, 180), 1, 4);
            fonts_.bold.draw(c, freeLabel, box.x + 6, fonts_.bold.centeredY(box.y, box.h, kSubPlanPx), kSubPlanPx, rgba(220, 225, 235, 255));
            const char* gp = "XBOX GAME PASS";
            int gw = fonts_.semibold.measure(gp, kSubGpPx);
            fonts_.semibold.draw(c, gp, box.x - 6 - gw, fonts_.semibold.centeredY(kLineY, kLineH, kSubGpPx), kSubGpPx, kGray);
            right = box.x - 6 - gw - 16;
        }
        if (!gamerscore_.empty()) {
            std::string n;
            const char* sep = language() == Language::English ? "," : ".";
            for (size_t i = 0; i < gamerscore_.size(); ++i) {
                if (i && (gamerscore_.size() - i) % 3 == 0) n += sep;
                n += gamerscore_[i];
            }
            int nw = fonts_.semibold.measure(n, kLinePx);
            int nx = right - nw;
            fonts_.semibold.draw(c, n, nx, fonts_.semibold.centeredY(kLineY, kLineH, kLinePx), kLinePx, kGray);
            drawGamerscoreBadge(c, nx - kBadgeMargin, midY, kBadgeR);
            right = nx - static_cast<int>(kBadgeR * 2.0f + 9.0f);
        }
    }
}

void AppUi::drawHints(Canvas& c, const std::vector<std::pair<int, const char*>>& hints) {
    if (!input::hasGamepad() && !g_keyboardHints) return;
    // Right-aligned PlayStation button glyphs with labels.
    int kPx = 22, kGap = 36;
    constexpr int kR = 14;
    if (fonts_.scale() > 1.0f && hints.size() >= 4) {
        kGap = hints.size() >= 6 ? 18 : 24;
        auto totalHintsW = [&](int px) {
            int total = 0;
            for (const auto& h : hints) {
                total += fonts_.semibold.measure(h.second, px) + 46 + kGap;
            }
            return total;
        };
        const int maxBudget = compact43_ ? (1368 - 220) : (kW - 2 * kMargin - 260);
        while (kPx > 16 && totalHintsW(kPx) > maxBudget) --kPx;
    }
    int x = compact43_ ? 1644 : (kW - kMargin);
    const int y = kH - 64;
    for (auto it = hints.rbegin(); it != hints.rend(); ++it) {
        int itemRightX = x;
        // With Circle confirming, the pad reports it as Cross (and the
        // other way round): the hints show the button to press.
        int icon = it->first;
        int w = fonts_.semibold.measure(it->second, kPx);
        x -= w;
        fonts_.semibold.draw(c, it->second, x, y, kPx, kGray);
        if (g_keyboardHints) {  // the keyboard's key, as a key cap
            const char* key = keyLabel(icon);
            int kw = fonts_.bold.measure(key, 15) + 18;
            Rect cap{x - 10 - kw, y + 1, kw, 26};
            c.fillRect(cap, rgba(255, 255, 255, 30), 6);
            c.strokeRect(cap, kGray, 2, 6);
            fonts_.bold.draw(c, key, cap.x + 9, fonts_.bold.centeredY(cap.y, cap.h, 15), 15, kWhite);
            hintRects_.push_back({it->first, Rect{cap.x - 12, y - 16, itemRightX - cap.x + 24, 60}});
            x = cap.x - kGap;
            continue;
        }
        if (circleConfirms_ && (icon == kIconCross || icon == kIconCircle))
            icon = icon == kIconCross ? kIconCircle : kIconCross;
        x -= 10 + 2 * kR;
        float cx = x + kR, cy = y + 13;
        const GlyphStyle style = g_glyphStyle;
        const bool xbox = style == GlyphStyle::Xbox;
        if (icon == kIconL2R2 || icon == kIconL1R1) {
            const char* l = buttonName(style, icon == kIconL1R1 ? PadButton::L1 : PadButton::L2);
            const char* r = buttonName(style, icon == kIconL1R1 ? PadButton::R1 : PadButton::R2);
            int lw = fonts_.bold.measure(l, 14) + 16;
            int rw = fonts_.bold.measure(r, 14) + 16;
            int sepW = fonts_.regular.measure("|", 14);
            constexpr int kPillGap = 6;
            int rightX = x + 2 * kR;
            Rect rPill{rightX - rw, static_cast<int>(cy) - 12, rw, 24};
            c.fillRect(rPill, rgba(255, 255, 255, 40), 8);
            fonts_.bold.draw(c, r, rPill.x + (rw - fonts_.bold.measure(r, 14)) / 2,
                             fonts_.bold.centeredY(rPill.y, rPill.h, 14), 14, kGray);
            int sepX = rPill.x - kPillGap - sepW;
            fonts_.regular.draw(c, "|", sepX, fonts_.regular.centeredY(static_cast<int>(cy) - 12, 24, 14), 14,
                                rgba(255, 255, 255, 120));
            Rect lPill{sepX - kPillGap - lw, static_cast<int>(cy) - 12, lw, 24};
            c.fillRect(lPill, rgba(255, 255, 255, 40), 8);
            fonts_.bold.draw(c, l, lPill.x + (lw - fonts_.bold.measure(l, 14)) / 2,
                             fonts_.bold.centeredY(lPill.y, lPill.h, 14), 14, kGray);
            x = lPill.x;
        } else if (icon == kIconDpadLR) {
            const char* l = "\xE2\x86\x90";
            const char* r = "\xE2\x86\x92";
            int lw = fonts_.bold.measure(l, 14) + 14;
            int rw = fonts_.bold.measure(r, 14) + 14;
            constexpr int kPillGap = 4;
            int rightX = x + 2 * kR;
            Rect rPill{rightX - rw, static_cast<int>(cy) - 12, rw, 24};
            c.fillRect(rPill, rgba(255, 255, 255, 40), 8);
            fonts_.bold.draw(c, r, rPill.x + (rw - fonts_.bold.measure(r, 14)) / 2,
                             fonts_.bold.centeredY(rPill.y, rPill.h, 14), 14, kGray);
            Rect lPill{rPill.x - kPillGap - lw, static_cast<int>(cy) - 12, lw, 24};
            c.fillRect(lPill, rgba(255, 255, 255, 40), 8);
            fonts_.bold.draw(c, l, lPill.x + (lw - fonts_.bold.measure(l, 14)) / 2,
                             fonts_.bold.centeredY(lPill.y, lPill.h, 14), 14, kGray);
            x = lPill.x;
        } else if (icon == kIconR3 || icon == kIconL3) {
            const char* label = buttonName(style, icon == kIconR3 ? PadButton::R3 : PadButton::L3);
            int pillW = fonts_.bold.measure(label, 14) + 16;
            int rightX = x + 2 * kR;
            Rect pill{rightX - pillW, static_cast<int>(cy) - 12, pillW, 24};
            c.fillRect(pill, rgba(255, 255, 255, 40), 8);
            fonts_.bold.draw(c, label, pill.x + (pillW - fonts_.bold.measure(label, 14)) / 2,
                             fonts_.bold.centeredY(pill.y, pill.h, 14), 14, kGray);
            x = pill.x;
        } else if (xbox && icon == kIconTouchpad) {  // View
            drawXboxViewButton(c, cx, cy, kR, kGray);
        } else if (xbox && icon == kIconOptions) {  // Menu
            drawXboxMenuButton(c, cx, cy, kR, kGray);
        } else if (icon == kIconTouchpad) {
            Rect pad{x - 18, static_cast<int>(cy) - 10, 2 * kR + 12, 20};
            c.fillRect(pad, rgba(255, 255, 255, 40), 6);
            c.strokeRect(pad, kGray, 2, 6);
            x -= 10;
        } else if (icon == kIconOptions) {
            drawPlayStationOptionsButton(c, cx, cy, kR, kGray);
        } else {
            drawFaceButton(c, fonts_.bold, icon, cx, cy, kR);
        }
        hintRects_.push_back({it->first, Rect{x - 12, y - 16, itemRightX - x + 24, 60}});
        x -= kGap;
    }
}

void AppUi::drawSpinner(Canvas& c, float cx, float cy, float r, uint64_t nowMs) {
    float t = static_cast<float>(nowMs % 1000) / 1000.0f * 6.2832f;
    c.strokeArc(cx, cy, r, r * 0.18f, t, 4.4f, kWhite, /*fadeTail=*/true);
}

void AppUi::drawToast(Canvas& c, uint64_t nowMs) {
    if (toast_.empty()) return;
    if (toastUntil_ == 0) toastUntil_ = nowMs + 3500;
    if (nowMs >= toastUntil_) {
        toast_.clear();
        return;
    }
    int w = fonts_.semibold.measure(toast_, 24) + 64;
    Rect r{(kW - w) / 2, kH - 150, w, 56};
    c.fillRect(r, rgba(40, 40, 40, 235), 28);
    int ty = fonts_.semibold.centeredY(r.y, r.h, 24);
    fonts_.semibold.draw(c, toast_, r.x + 32, ty, 24, kWhite);
    animating_ = true;
}

bool AppUi::drawHero(Canvas& c, uint64_t nowMs, const std::string& url, bool details) {
    if (url != heroUrl_) {
        // The previous art may only cross-fade into a new one that is already
        // there; it is never kept up while the new one downloads.
        prevHeroUrl_ = heroShownAt_ ? heroUrl_ : std::string();
        heroUrl_ = url;
        heroSince_ = nowMs;
        heroShownAt_ = 0;
    }
    auto current = heroUrl_.empty() ? nullptr : images_.get(heroUrl_, kW, kH);
    if (current) {
        if (!heroShownAt_) heroShownAt_ = nowMs;
        uint64_t age = nowMs - heroShownAt_;
        // Arrived at once (cached): cross-fade from the previous art. Arrived
        // later: fade in from the plain background.
        bool crossFade = heroShownAt_ - heroSince_ < 150 && !prevHeroUrl_.empty();
        auto previous = crossFade && age < kHeroFadeMs ? images_.get(prevHeroUrl_, kW, kH) : nullptr;
        if (previous) c.drawImage(*previous, 0, 0);
        uint8_t alpha = age >= kHeroFadeMs ? 255 : static_cast<uint8_t>(age * 255 / kHeroFadeMs);
        c.drawImage(*current, 0, 0, alpha);
        if (alpha < 255) animating_ = true;
    } else {
        prevHeroUrl_.clear();  // nothing on screen to fade from any more
    }
    // Darken towards the left (text) and the bottom (rows).
    c.gradientH({0, 0, details ? 1400 : 1200, kH}, rgba(0, 0, 0, details ? 240 : 225), rgba(0, 0, 0, 0));
    if (details) {
        c.gradientV({0, 640, kW, 440}, withAlpha(kBg, 0), withAlpha(kBg, 230));
    } else {
        c.gradientV({0, 360, kW, 420}, withAlpha(kBg, 0), kBg);
        c.fillRect({0, 780, kW, kH - 780}, kBg);
    }
    c.gradientV({0, 0, kW, 160}, rgba(0, 0, 0, 150), rgba(0, 0, 0, 0));
    return current != nullptr;
}

void AppUi::drawSplash(Canvas& c, uint64_t nowMs) {
    drawBackground(c);
    drawLogo(c, kW / 2.0f, 400, 64);
    drawCentered(c, fonts_.bold, tr(Str::AppName), 500, 52, kWhite);
    drawCentered(c, fonts_.regular, status_, 590, 28, kGray);
    drawSpinner(c, kW / 2.0f, 720, 26, nowMs);
}

void AppUi::drawSignIn(Canvas& c, uint64_t nowMs) {
    drawBackground(c);
    const int left = compact43_ ? 290 : 180;
    drawLogo(c, left + 26, 160, 26);
    fonts_.semibold.draw(c, tr(Str::AppName), left + 70, 144, 30, kWhite);
    fonts_.bold.draw(c, tr(Str::SignInTitle), left, 260, compact43_ ? 64 : 72, kWhite);
    fonts_.regular.draw(c, tr(Str::SignInStep1), left, 400, 32, kGray);
    std::string shortUrl = codeUrl_;
    for (const char* p : {"https://", "http://", "www."})
        if (shortUrl.rfind(p, 0) == 0) shortUrl = shortUrl.substr(std::string(p).size());
    fonts_.semibold.draw(c, shortUrl, left, 450, compact43_ ? 40 : 44, kWhite);
    fonts_.regular.draw(c, tr(Str::SignInStep2), left, 540, 32, kGray);

    // The code, letter by letter, in a panel.
    const int kPx = compact43_ ? 84 : 96;
    int letters = static_cast<int>(code_.size());
    int cell = compact43_ ? 72 : 82;
    Rect panel{left, 600, std::max(400, letters * cell + 64), 150};
    c.fillRect(panel, kPanel, 18);
    int x = panel.x + 32;
    for (char ch : code_) {
        std::string s(1, ch);
        fonts_.bold.draw(c, s, x + (cell - fonts_.bold.measure(s, kPx)) / 2, panel.y + (compact43_ ? 24 : 18), kPx, kWhite);
        x += cell;
    }
    if (caps_.openUrl && !code_.empty()) {
#if !defined(__ANDROID__)
        fonts_.regular.draw(c, tr(Str::SignInClickToCopy), left, 762, 22, kDim);
#endif
    }
    drawSpinner(c, left + 18, 885, 14, nowMs);
    fonts_.regular.draw(c, tr(Str::SignInWaiting), left + 48, 872, 26, kDim);

    if (!platform::dataDirWritable()) {
        std::string pathAndErr = platform::dataDir() + " (errno " + std::to_string(platform::dataDirErrno()) + ")";
        std::string warn1 = trf(Str::StorageNotWritable, pathAndErr);
        std::string warn2 = trf(Str::StorageFixHint, platform::dataDir());
        fonts_.semibold.draw(c, warn1, left, 935, 22, rgba(255, 160, 40));
        fonts_.regular.draw(c, warn2, left, 965, 20, kGray);
    }

    if (platform::hasTouchscreen()) {
        // Harmonized Xbox-styled primary action button for mobile/handheld browser sign-in
        Rect btnBox = compact43_ ? Rect{1110, 480, 520, 124} : Rect{1180, 480, 560, 124};
        c.fillRect(btnBox, kGreen, 24);
        c.strokeRect(btnBox, rgba(30, 215, 96, 140), 2, 24);

        const char* btnTxt = tr(Str::SignInOpenBrowser);
        int bw = fonts_.bold.measure(btnTxt, 28);
        fonts_.bold.draw(c, btnTxt, btnBox.x + (btnBox.w - bw) / 2,
                         btnBox.y + 24, 28, kWhite);

        const char* subTxt = tr(Str::SignInOpenBrowserHint);
        int sw = fonts_.regular.measure(subTxt, 18);
        fonts_.regular.draw(c, subTxt, btnBox.x + (btnBox.w - sw) / 2,
                            btnBox.y + btnBox.h - 32, 18, rgba(220, 245, 225));

        // Under the code panel: clean copy affordance badge matching app palette
        Rect copyBadge{left, 765, panel.w, 46};
        c.fillRect(copyBadge, rgba(28, 28, 34, 220), 12);
        c.strokeRect(copyBadge, rgba(255, 255, 255, 30), 1, 12);
        const char* copyMsg = tr(Str::SignInClickToCopy);
        int cw = fonts_.semibold.measure(copyMsg, 20);
        fonts_.semibold.draw(c, copyMsg, copyBadge.x + (copyBadge.w - cw) / 2,
                             fonts_.semibold.centeredY(copyBadge.y, copyBadge.h, 20), 20, kGray);
    } else {
        // QR code for the sign-in page with the device code prefilled (?otc=<code>).
        // Shown on consoles, desktop, and non-touch Android TV devices (e.g. Nvidia Shield / TV boxes).
        std::string target = codeUrl_.empty() ? "https://www.microsoft.com/link" : codeUrl_;
        if (!code_.empty() && target.find("otc=") == std::string::npos) {
            target += (target.find('?') == std::string::npos ? "?otc=" : "&otc=") + code_;
        }
        uint8_t qr[qrcodegen_BUFFER_LEN_MAX], tmp[qrcodegen_BUFFER_LEN_MAX];
        if (qrcodegen_encodeText(target.c_str(), tmp, qr, qrcodegen_Ecc_MEDIUM, qrcodegen_VERSION_MIN,
                                 qrcodegen_VERSION_MAX, qrcodegen_Mask_AUTO, true)) {
            int n = qrcodegen_getSize(qr);
            constexpr int kBox = 440;
            int module = (kBox - 60) / (n + 2);
            int size = module * (n + 2);
            Rect box{compact43_ ? 1200 : 1280, 300, size + 40, size + 40};
            c.fillRect(box, kWhite, 24);
            int ox = box.x + 20 + module, oy = box.y + 20 + module;
            for (int yy = 0; yy < n; ++yy)
                for (int xx = 0; xx < n; ++xx)
                    if (qrcodegen_getModule(qr, xx, yy)) c.fillRect({ox + xx * module, oy + yy * module, module, module}, kBg);
            int w = fonts_.regular.measure(tr(Str::SignInScan), 26);
            fonts_.regular.draw(c, tr(Str::SignInScan), box.x + (box.w - w) / 2, box.y + box.h + 24, 26, kGray);
        }
        if (caps_.openUrl) drawHints(c, {{kIconCross, tr(Str::OpenInBrowser)}});  // a desktop: the page in the browser
    }
}

void AppUi::drawTabs(Canvas& c) {
    // Centred pills in the top bar on 16:9, or left-aligned at x=264 on compact 4:3 so the
    // player profile (gamertag + gamerscore + plan) has full room on the right.
    const char* labels[4] = {tr(Str::TabGamePass), tr(Str::YourGames), tr(Str::TabConsoles), "Loft"};
    const int kPx = compact43_ ? 20 : 22;
    const int kPad = compact43_ ? 16 : 26;
    const int kGap = compact43_ ? 8 : 12;
    constexpr int kH = 44, kY = 50;
    const int tabCount = settings_.loftEnabled ? 4 : 3;
    int widths[4], total = 0;
    for (int i = 0; i < tabCount; ++i) {
        widths[i] = fonts_.semibold.measure(labels[i], kPx) + 2 * kPad;
        total += widths[i] + (i ? kGap : 0);
    }
    const bool hasShoulder = input::hasGamepad() || g_keyboardHints;
    int x = compact43_ ? (264 + (hasShoulder ? 52 : 0)) : ((kW - total) / 2);
    auto shoulder = [&](const char* name, int cx) {
        if (!hasShoulder) return;
        Rect r{cx - 22, kY + 8, 44, 28};
        c.fillRect(r, rgba(255, 255, 255, 40), 8);
        fonts_.bold.draw(c, name, cx - fonts_.bold.measure(name, 16) / 2, fonts_.bold.centeredY(r.y, r.h, 16), 16, kGray);
    };
    shoulder(g_keyboardHints ? "Q" : buttonName(g_glyphStyle, PadButton::L1), x - (compact43_ ? 30 : 40));
    for (int i = 0; i < tabCount; ++i) {
        bool on = (i < 3) && (static_cast<int>(tab_) == i);
        Rect r{x, kY, widths[i], kH};
        if (on) c.fillRect(r, kWhite, kH / 2);
        fonts_.semibold.draw(c, labels[i], x + kPad, fonts_.semibold.centeredY(kY, kH, kPx), kPx, on ? kBg : kGray);
        x += widths[i] + kGap;
    }
    shoulder(g_keyboardHints ? "E" : buttonName(g_glyphStyle, PadButton::R1), x - kGap + (compact43_ ? 30 : 40));

    // Subtle 1-click "Support" pill on 16:9 Home when online Loft snapshot is active
    homeSupportRect_ = {};
    if (screen_ == Screen::Home && !compact43_ && settings_.loftEnabled && !loftSnapshot_.isNull() &&
        (loftSnapshot_["stripeLiveCheckout"].asBool() || loftSnapshot_["stripeTestCheckout"].asBool())) {
        const int sx = x - kGap + (hasShoulder ? 84 : 26);
        const std::string lbl = std::string("★ ") + tr(Str::SupportProject);
        const int sPx = 17;
        const int sw = std::min(220, fonts_.semibold.measure(lbl, sPx) + 28);
        if (sx + sw < kW - 440) {
            homeSupportRect_ = {sx, kY + 4, sw, kH - 8};
            c.fillRect(homeSupportRect_, rgba(56, 42, 12, 175), homeSupportRect_.h / 2);
            c.strokeRect(homeSupportRect_, rgba(250, 204, 21, 160), 1, homeSupportRect_.h / 2);
            fonts_.semibold.drawTruncated(c, lbl, homeSupportRect_.x + 14,
                                          fonts_.semibold.centeredY(homeSupportRect_.y, homeSupportRect_.h, sPx),
                                          sPx, homeSupportRect_.w - 28, rgba(254, 240, 199));
        }
    }
}

void AppUi::drawCard(Canvas& c, const GameTile& t, int x, int y, bool focused, bool gamePassBadge) {
    if (auto img = images_.get(t.tileUrl, kCard, kCard)) {
        c.drawImage(*img, x, y, 255, 10);
    } else {
        c.fillRect({x, y, kCard, kCard}, kPlaceholder, 10);
        auto lines = fonts_.semibold.wrap(t.name, 22, kCard - 32, 3);
        const int placeholderStep = fonts_.scaleMetric(30);
        for (size_t k = 0; k < lines.size(); ++k)
            fonts_.semibold.draw(c, lines[k], x + 16, y + 16 + static_cast<int>(k) * placeholderStep, 22, kGray);
    }
    // Top-left: time played on this title, when recorded.
    uint64_t cardPlayedSec = 0;
    if (!t.productId.empty()) {
        auto it = settings_.titlePlaytime.find(t.productId);
        if (it != settings_.titlePlaytime.end()) cardPlayedSec = it->second;
    }
    if (!cardPlayedSec && !t.titleId.empty()) {
        auto it = settings_.titlePlaytime.find(t.titleId);
        if (it != settings_.titlePlaytime.end()) cardPlayedSec = it->second;
    }
    if (cardPlayedSec > 0) {
        std::string ptLabel = formatPlaytime(cardPlayedSec);
        int pw = std::min(kCard - 56, fonts_.bold.measure(ptLabel, 11) + 14);
        if (fonts_.bold.measure(ptLabel, 11) + 10 > pw) ptLabel = fonts_.bold.fit(ptLabel, 11, pw - 10);
        Rect ptBadge{x + 10, y + 10, pw, 22};
        c.fillRect(ptBadge, rgba(0, 0, 0, 215), 4);
        fonts_.bold.draw(c, ptLabel, ptBadge.x + (ptBadge.w - fonts_.bold.measure(ptLabel, 11)) / 2,
                         fonts_.bold.centeredY(ptBadge.y, ptBadge.h, 11), 11, kWhite);
    }
    // Top-right: Wishlist blue star when marked (or lock if unplayable and not wishlisted)
    bool isWishlisted = !t.productId.empty() && wishlist_.count(t.productId) > 0;
    if (isWishlisted) {
        c.fillCircle(x + kCard - 24, y + 24, 14, rgba(10, 20, 35, 230));
        c.strokeCircle(x + kCard - 24, y + 24, 14, 1.5f, rgba(40, 140, 255, 180));
        drawStar(c, x + kCard - 24, y + 24, 7.5f, rgba(50, 160, 255));
    }

    // Bottom-right: console badge and input badge.
    // Calculate rightBadgeLeft so bottom-left badges never overlap them.
    int rightEdge = x + kCard - 10;
    int rightBadgeLeft = rightEdge;
    if (const char* p = platformLabel(t.platform)) {
        int pTextW = fonts_.bold.measure(p, 11);
        int maxBadgeW = std::max(66, fonts_.scaleMetric(68));
        int pBadgeW = std::clamp(pTextW + 12, 54, maxBadgeW);
        Rect badge{rightBadgeLeft - pBadgeW, y + kCard - 34, pBadgeW, 24};
        c.fillRect(badge, rgba(0, 0, 0, 220), 4);
        fonts_.bold.draw(c, p, badge.x + (badge.w - pTextW) / 2,
                         fonts_.bold.centeredY(badge.y, badge.h, 11), 11, kWhite);
        rightBadgeLeft = badge.x - 4;
    }
    if (t.mouseKeyboard || fonts_.hasIcons) {
        constexpr int kInputW = 28;
        Rect k{rightBadgeLeft - kInputW, y + kCard - 34, kInputW, 24};
        c.fillRect(k, rgba(0, 0, 0, 220), 4);
        const char* glyph = t.mouseKeyboard ? kIconKeyboardMouse : kIconGamepad;
        if (fonts_.hasIcons) {
            int gw = fonts_.icons.measure(glyph, 18);
            int gx = k.x + (k.w - gw) / 2;
            fonts_.icons.draw(c, glyph, gx, k.y + 3, 18, kWhite);
        } else {
            int kw = 16, kh = kw * 10 / 24;
            int kx = k.x + (k.w - kw) / 2;
            int ky = k.y + (k.h - kh) / 2;
            drawKeyboardGlyph(c, kx, ky, kw, kWhite);
        }
        rightBadgeLeft = k.x - 6;
    }

    // Bottom-left: price badge, plan badge, or friends playing; bounded by rightBadgeLeft.
    int maxLeftW = std::max(40, rightBadgeLeft - (x + 10) - 4);
    const char* planBadge = planBadgeLabel(t.plan);
    uint8_t myPlan = xcloud::planTier(subscription_);
    bool otherPlan = planBadge && (!t.playable || (myPlan > 0 && !xcloud::planIncludes(myPlan, t.plan, isFreeGameLocked(t))));
    bool showPlan = otherPlan || (planBadge && searching_ && tab_ == Tab::GamePass && filterPlan_ > 0 && t.friends.empty());
    bool isF2P = isFreeGameLocked(t);
    bool effectivePlayable = isEffectivePlayableLocked(t);
    if (!effectivePlayable && !t.playable && (isF2P || t.purchasable)) {
        c.fillRect({x, y, kCard, kCard}, rgba(0, 0, 0, 70), 10);
        auto price = prices_.find(t.productId);
        bool free = isFreeGameLocked(t);
        std::string label = free                               ? tr(Str::Free)
                            : price != prices_.end()           ? price->second.now
                                                               : tr(Str::BuyBadge);
        int tw = fonts_.bold.measure(label, 11);
        int w = std::min(maxLeftW, 20 + tw + 8);
        if (w < 20 + tw + 8) {
            label = fonts_.bold.fit(label, 11, w - 22);
        }
        Rect badge{x + 10, y + kCard - 34, w, 24};
        c.fillRect(badge, rgba(16, 124, 16, 235), 4);
        drawBag(c, badge.x + 10, badge.y + badge.h / 2, kWhite, 0.52f);
        fonts_.bold.draw(c, label, badge.x + 18, fonts_.bold.centeredY(badge.y, badge.h, 11), 11, kWhite);
    } else if (!effectivePlayable) {
        c.fillRect({x, y, kCard, kCard}, rgba(0, 0, 0, 150), 10);
        drawLock(c, isWishlisted ? x + kCard - 54 : x + kCard - 34, isWishlisted ? y + 24 : y + 30);
        if (planBadge) {
            std::string pb = planBadge;
            int w = std::min(maxLeftW, fonts_.bold.measure(pb, 11) + 14);
            if (fonts_.bold.measure(pb, 11) + 10 > w) pb = fonts_.bold.fit(pb, 11, w - 10);
            Rect badge{x + 10, y + kCard - 34, w, 24};
            c.fillRect(badge, rgba(0, 0, 0, 220), 4);
            fonts_.bold.draw(c, pb, badge.x + (badge.w - fonts_.bold.measure(pb, 11)) / 2,
                             fonts_.bold.centeredY(badge.y, badge.h, 11), 11, kWhite);
        }
    } else if (showPlan) {
        std::string pb = planBadge;
        int w = std::min(maxLeftW, fonts_.bold.measure(pb, 11) + 14);
        if (fonts_.bold.measure(pb, 11) + 10 > w) pb = fonts_.bold.fit(pb, 11, w - 10);
        Rect badge{x + 10, y + kCard - 34, w, 24};
        c.fillRect(badge, rgba(0, 0, 0, 220), 4);
        fonts_.bold.draw(c, pb, badge.x + (badge.w - fonts_.bold.measure(pb, 11)) / 2,
                         fonts_.bold.centeredY(badge.y, badge.h, 11), 11, kWhite);
    } else if (!t.friends.empty()) {
        int numAvatars = std::min<int>(static_cast<int>(t.friends.size()), 2);
        int extraCount = static_cast<int>(t.friends.size()) - numAvatars;
        constexpr int kAvatarSz = 20;
        constexpr int kAvatarOverlap = 13;
        constexpr int kPillH = 26;
        constexpr int kPadX = 4;
        constexpr int kPadY = 3;

        int avatarsW = numAvatars == 1 ? kAvatarSz : (kAvatarSz + (numAvatars - 1) * kAvatarOverlap);
        std::string tagText;
        if (t.friends.size() == 1) {
            tagText = t.friends[0].gamertag;
        } else if (extraCount > 0) {
            tagText = "+" + std::to_string(extraCount);
        } else if (t.friends.size() == 2) {
            tagText = t.friends[0].gamertag;
        }

        int maxPillW = maxLeftW;
        int maxTextW = maxPillW - avatarsW - kPadX * 2 - 8;
        int textW = !tagText.empty() ? fonts_.semibold.measure(tagText, 12) + 6 : 0;
        if (textW > maxTextW && maxTextW > 15) {
            while (!tagText.empty() && fonts_.semibold.measure(tagText + "…", 12) + 6 > maxTextW) {
                tagText.pop_back();
            }
            tagText += "…";
            textW = fonts_.semibold.measure(tagText, 12) + 6;
        }

        int pillW = kPadX * 2 + avatarsW + textW;
        Rect pill{x + 10, y + kCard - 10 - kPillH, pillW, kPillH};
        c.fillRect(pill, rgba(0, 0, 0, 215), kPillH / 2);
        c.strokeRect(pill, rgba(255, 255, 255, 50), 1, kPillH / 2);

        int curX = pill.x + kPadX;
        int curY = pill.y + kPadY;
        for (int i = 0; i < numAvatars; ++i) {
            int ax = curX + i * kAvatarOverlap;
            const auto& friendInfo = t.friends[static_cast<size_t>(i)];
            if (auto pic = images_.get(friendInfo.gamerpicUrl, kAvatarSz, kAvatarSz)) {
                c.drawImage(*pic, ax, curY, 255, -1);
            } else {
                c.fillCircle(ax + kAvatarSz / 2.0f, curY + kAvatarSz / 2.0f, kAvatarSz / 2.0f, rgba(48, 56, 68, 255));
                if (!friendInfo.gamertag.empty()) {
                    std::string initial(1, static_cast<char>(std::toupper(static_cast<unsigned char>(friendInfo.gamertag[0]))));
                    int iw = fonts_.bold.measure(initial, 11);
                    int iy = fonts_.bold.centeredY(curY, kAvatarSz, 11);
                    fonts_.bold.draw(c, initial, ax + (kAvatarSz - iw) / 2, iy, 11, kWhite);
                }
            }
            c.strokeCircle(ax + kAvatarSz / 2.0f, curY + kAvatarSz / 2.0f, kAvatarSz / 2.0f, 1.2f, rgba(255, 255, 255, 200));
        }

        if (!tagText.empty()) {
            int tx = curX + avatarsW + 4;
            int ty = fonts_.semibold.centeredY(pill.y, pill.h, 12);
            if (extraCount > 0 && numAvatars == 2) {
                fonts_.bold.draw(c, tagText, tx, ty, 12, rgba(16, 124, 16, 255));
            } else {
                fonts_.semibold.draw(c, tagText, tx, ty, 12, kWhite);
            }
        }
    }
    if (focused) c.strokeRect({x - 7, y - 7, kCard + 14, kCard + 14}, kWhite, 4, 16);
}

void AppUi::drawGrid(Canvas& c, const std::vector<GameTile>& tiles, int x0, int y0, int cols, float scroll, int focus,
                     int clipTop) {
    int offset = static_cast<int>(std::lround(scroll));
    c.setClip({0, clipTop, kW, kH - clipTop});
    int firstRow = std::max(0, (clipTop - y0 + offset - kCard - 40) / kGridPitchY);
    size_t startIdx = static_cast<size_t>(firstRow) * static_cast<size_t>(cols);
    for (size_t i = startIdx; i < tiles.size(); ++i) {
        int col = static_cast<int>(i) % cols, row = static_cast<int>(i) / cols;
        int x = x0 + col * kCardPitch;
        int y = y0 + row * kGridPitchY - offset;
        if (y + kCard + 40 < clipTop) continue;
        if (y > kH) break;
        bool focused = static_cast<int>(i) == focus;
        drawCard(c, tiles[i], x, y, focused, false);
        auto name = fonts_.semibold.wrap(tiles[i].name, 20, kCard, 1);
        if (!name.empty()) fonts_.semibold.draw(c, name[0], x, y + kCard + 12, 20, focused ? kWhite : kGray);
    }
    c.clearClip();
    c.fillRect({0, 0, kW, clipTop}, kBg);
    c.gradientV({0, clipTop, kW, 12}, kBg, withAlpha(kBg, 0));
}

void AppUi::drawLibrary(Canvas& c, uint64_t nowMs) {
    drawBackground(c);
    const LibraryLayout& L = libraryLayout();
    const int kGridW = L.cols * kCardPitch - kCardGap;
    const int left = (kW - kGridW) / 2;
    const int clipTop = kLibraryTop - 10;
    int offset = static_cast<int>(std::lround(gridScroll_.value));
    c.setClip({0, clipTop, kW, kH - clipTop});
    // Each section has its heading in the grid: a title, the count, a line
    // of explanation (the games to buy have a bag).
    auto heading = [&](int section, const char* title, size_t count, const char* line, bool bag) {
        int hy = kLibraryTop + L.headerY[section] - offset;
        if (hy < clipTop - kSectionHeaderH || hy > kH) return;
        int x = left;
        if (bag) {
            drawBag(c, left + 14, hy + 30, kGreen);
            x += 40;
        }
        fonts_.bold.draw(c, title, x, hy + 8, 34, kWhite);
        int w = fonts_.bold.measure(title, 34);
        fonts_.semibold.draw(c, gamesCount(count), x + w + 20, hy + 20, 22, kDim);
        if (line) fonts_.regular.draw(c, line, x, hy + 52, 22, kGray);
    };
    if (!owned_.empty()) heading(0, tr(Str::YourGames), owned_.size(), nullptr, false);
    if (!purchasable_.empty()) heading(1, tr(Str::AvailableToBuy), purchasable_.size(), tr(Str::BuyToPlay), true);
    if (!hiddenTiles_.empty()) heading(2, tr(Str::HiddenSection), hiddenTiles_.size(), tr(Str::HiddenHint), false);
    int minRowY = clipTop - kLibraryTop + offset - kCard - 40;
    auto rowIt = std::lower_bound(L.rowY.begin(), L.rowY.end(), minRowY);
    int firstVisRow = static_cast<int>(rowIt - L.rowY.begin());
    auto tileIt = std::lower_bound(L.rowOf.begin(), L.rowOf.end(), firstVisRow);
    for (size_t i = static_cast<size_t>(tileIt - L.rowOf.begin()); i < L.rowOf.size(); ++i) {
        int y = kLibraryTop + L.rowY[static_cast<size_t>(L.rowOf[i])] - offset;
        if (y + kCard + 40 < clipTop) continue;
        if (y > kH) break;
        int x = left + L.colOf[i] * kCardPitch;
        const GameTile* t = libraryTile(static_cast<int>(i));
        bool focused = static_cast<int>(i) == gridFocus_;
        drawCard(c, *t, x, y, focused, false);
        if (hidden_.count(t->productId)) c.fillRect({x, y, kCard, kCard}, rgba(0, 0, 0, 120), 10);
        auto name = fonts_.semibold.wrap(t->name, 20, kCard, 1);
        if (!name.empty()) fonts_.semibold.draw(c, name[0], x, y + kCard + 12, 20, focused ? kWhite : kGray);
    }
    c.clearClip();
    c.fillRect({0, 0, kW, clipTop}, kBg);
    c.gradientV({0, clipTop, kW, 12}, kBg, withAlpha(kBg, 0));
    drawTopBar(c);
    drawTabs(c);
    if (owned_.empty() && purchasable_.empty() && hiddenTiles_.empty()) {
        if (!ownedKnown_) {
            drawSpinner(c, kW / 2.0f, 470, 26, nowMs);
            drawCentered(c, fonts_.semibold, tr(Str::LoadingGames), 530, 28, kGray);
            animating_ = true;
        } else {
            drawCentered(c, fonts_.semibold, tr(Str::NoGames), 500, 30, kGray);
        }
    }
    {
        drawLoadingBar(c, left, 112, 420, nowMs);
        // The order (the whole tab's), right-aligned under the tabs, with its button.
        Str sortName = librarySort_ == LibrarySort::AZ        ? Str::SortAZ
                       : librarySort_ == LibrarySort::Console ? Str::SortConsole
                                                              : Str::SortRecent;
        std::string label = trf(Str::SortLabel, tr(sortName));
        int w = fonts_.semibold.measure(label, 22);
        constexpr int kAvatar = 52;
        int right = compact43_ ? 1656 : (kW - kMargin - kAvatar - 16);
        fonts_.semibold.draw(c, label, right - w, fonts_.semibold.centeredY(112, 28, 22), 22, kGray);
    }
    c.gradientV({0, kH - 190, kW, 110}, withAlpha(kBg, 0), withAlpha(kBg, 245));
    c.fillRect({0, kH - 80, kW, 80}, withAlpha(kBg, 245));
    const GameTile* focus = libraryTile(gridFocus_);
    bool focusHidden = focus && hidden_.count(focus->productId);
    if (compact43_) {
        drawHints(c, {{kIconCross, tr(Str::Select)},
                      {kIconTriangle, tr(Str::TabSearch)},
                      {kIconR3, tr(Str::SortHint)},
                      {kIconOptions, tr(Str::Settings)}});
    } else {
        drawHints(c, {{kIconCross, tr(Str::Select)},
                      {kIconSquare, tr(focusHidden ? Str::Unhide : Str::Hide)},
                      {kIconTriangle, tr(Str::TabSearch)},
                      {kIconL3, tr(Str::RefreshLibrary)},
                      {kIconR3, tr(Str::SortHint)},
                      {kIconL2R2, tr(Str::Sections)},
                      {kIconOptions, tr(Str::Settings)}});
    }
    drawPads(c);
    drawToast(c, nowMs);
}

void AppUi::drawSearch(Canvas& c, uint64_t nowMs) {
    drawBackground(c);
    const int margin = compact43_ ? 264 : kMargin;
    const int kbW = kKeyCols * (kKeyW + kKeyGap) - kKeyGap;
    const int resultsX = compact43_ ? (margin + kbW + 32) : kResultsX;
    const int resultCols = compact43_ ? 2 : kResultCols;
    // Results on the right.
    drawGrid(c, results_, resultsX, kGridTop, resultCols, resultScroll_.value, searchOnKeys_ ? -1 : resultFocus_,
             kGridTop - 20);
    drawTopBar(c);
    drawTabs(c);
    const char* scope = tab_ == Tab::GamePass ? tr(Str::TabGamePass) : tr(Str::YourGames);
    bool filtering = anyFilter();
    if (query_.empty() && !filtering) {
        fonts_.semibold.draw(c, tr(Str::SearchHint), resultsX, 150, 26, kDim);
    } else if (results_.empty()) {
        const char* emptyMsg = (tab_ == Tab::Library && filterWishlist_) ? tr(Str::WishlistEmpty) : tr(Str::NoResults);
        fonts_.semibold.draw(c, emptyMsg, resultsX, 150, 26, kGray);
    } else {
        fonts_.semibold.draw(c, trf(Str::ResultsCount, std::to_string(results_.size())), resultsX, 150, 26, kGray);
    }
    drawLoadingBar(c, resultsX + 420, 150, 420, nowMs);

    // The query.
    Rect box{margin, 140, kbW, 76};
    c.fillRect(box, kPanel, 14);
    if (searchOnKeys_) c.strokeRect(box, rgba(255, 255, 255, 90), 2, 14);
    int tx = box.x + 24;
    if (query_.empty()) {
        fonts_.regular.draw(c, trf(Str::SearchIn, scope), tx, box.y + 22, 26, kDim);
    } else {
        fonts_.semibold.draw(c, query_, tx, box.y + 20, 30, kWhite);
        tx += fonts_.semibold.measure(query_, 30) + 4;
    }
    if (searchOnKeys_ && (nowMs / 530) % 2 == 0) c.fillRect({query_.empty() ? box.x + 20 : tx, box.y + 18, 3, 40}, kWhite);
    if (searchOnKeys_) animating_ = true;  // the caret blinks

    // The keys.
    for (int r = 0; r <= kKeyRows; ++r) {
        int n = r == kKeyRows ? 3 : kKeyCols;
        for (int k = 0; k < n; ++k) {
            int col = r == kKeyRows ? kWideCols[k] : k;
            int span = r == kKeyRows ? kWideSpan[k] : 1;
            Rect key{margin + col * (kKeyW + kKeyGap), kKeysY + r * (kKeyH + kKeyGap),
                     span * kKeyW + (span - 1) * kKeyGap, kKeyH};
            bool focused = searchOnKeys_ && keyRow_ == r && keyCol_ == k;
            c.fillRect(key, focused ? kWhite : kPanel, 10);
            std::string label = r == kKeyRows ? tr(k == 0 ? Str::KeySpace : k == 1 ? Str::KeyDelete : Str::KeyClear)
                                               : std::string(1, static_cast<char>(std::toupper(kKeys[r * kKeyCols + k])));
            int px = r == kKeyRows ? 22 : 28;
            int w = fonts_.semibold.measure(label, px);
            fonts_.semibold.draw(c, label, key.x + (key.w - w) / 2, fonts_.semibold.centeredY(key.y, kKeyH, px), px,
                                 focused ? kBg : kWhite);
        }
    }
    c.gradientV({0, kH - 190, kW, 110}, withAlpha(kBg, 0), withAlpha(kBg, 245));
    c.fillRect({0, kH - 80, kW, 80}, withAlpha(kBg, 245));
    // The filters, 3x3 grid under the keys: green when on; the lists with a chevron.
    const int gap = kChipGap, px = 18, fh = 48;
    const int fy0 = kKeysY + (kKeyRows + 1) * (kKeyH + kKeyGap) + 8;
    constexpr int kCols = 3;
    const int chipW = (kKeysW - gap * (kCols - 1)) / kCols;
    Rect openChip{};
    for (int row = 0; row < 3; ++row) {
        auto chips = filterRow(row);
        if (chips.empty()) continue;
        int fy = fy0 + row * (fh + 8);
        for (size_t k = 0; k < chips.size(); ++k) {
            Filter f = chips[k];
            bool on = filterOn(f);
            bool focused = searchOnKeys_ && keyRow_ == kKeyRows + 1 + row && keyCol_ == static_cast<int>(k);
            Rect chip{kMargin + static_cast<int>(k) * (chipW + gap), fy, chipW, fh};
            if (filterList_ == static_cast<int>(f)) openChip = chip;
            c.fillRect(chip, focused ? kWhite : on ? rgba(16, 124, 16, 255) : kPanel, fh / 2);
            if (on && focused) c.strokeRect({chip.x + 3, chip.y + 3, chip.w - 6, chip.h - 6}, kGreen, 3, fh / 2 - 3);
            Color text = focused ? kBg : kWhite;
            int room = chip.w - (isList(f) ? 56 : 20);
            int chipPx = px;
            while (chipPx > 13 && fonts_.semibold.measure(filterText(f), chipPx) > room) --chipPx;
            std::string label = fonts_.semibold.fit(filterText(f), chipPx, room);
            int tw = fonts_.semibold.measure(label, chipPx);
            int tx = chip.x + (chip.w - tw) / 2;
            fonts_.semibold.draw(c, label, tx, fonts_.semibold.centeredY(chip.y, chip.h, chipPx), chipPx, text);
            if (isList(f)) {  // a list: a chevron at the right
                float cx = static_cast<float>(chip.x + chip.w - 20), cy = static_cast<float>(chip.y + chip.h / 2);
                c.line(cx - 5, cy - 3, cx, cy + 2, 2.2f, text);
                c.line(cx, cy + 2, cx + 5, cy - 3, 2.2f, text);
            }
        }
    }
    if (filterList_ >= 0) {
        // The open list, above its chip (they are near the bottom); scrolls
        // past kVisible choices.
        Filter f = static_cast<Filter>(filterList_);
        auto options = filterOptions(f);
        int sel = filterSelected(f);
        constexpr int kItemH = 54, kVisible = 9;
        int n = static_cast<int>(options.size()), visible = std::min(n, kVisible);
        if (filterListIndex_ < filterListTop_) filterListTop_ = filterListIndex_;
        if (filterListIndex_ >= filterListTop_ + visible) filterListTop_ = filterListIndex_ - visible + 1;
        int listW = std::max(openChip.w, 460);
        Rect panel{openChip.x, openChip.y - 10 - (visible * kItemH + 16), listW, visible * kItemH + 16};
        panel.y = std::max(120, panel.y);
        c.fillRect({panel.x + 6, panel.y + 10, panel.w, panel.h}, rgba(0, 0, 0, 120), 18);  // shadow
        c.fillRect(panel, rgba(38, 38, 38, 250), 18);
        c.strokeRect(panel, rgba(255, 255, 255, 50), 2, 18);
        for (int k = 0; k < visible; ++k) {
            int i = filterListTop_ + k;
            Rect item{panel.x + 8, panel.y + 8 + k * kItemH, panel.w - 16, kItemH};
            bool on = i == filterListIndex_;
            if (on) c.fillRect(item, kWhite, 12);
            Color text = on ? kBg : (i == sel ? kWhite : kGray);
            std::string label = fonts_.semibold.fit(options[static_cast<size_t>(i)], 24, item.w - 70);
            fonts_.semibold.draw(c, label, item.x + 20, fonts_.semibold.centeredY(item.y, item.h, 24), 24, text);
            if (i == sel) {  // a check mark on the current choice
                float cx = static_cast<float>(item.x + item.w - 30), cy = static_cast<float>(item.y + item.h / 2);
                c.line(cx - 9, cy, cx - 3, cy + 6, 3, on ? kBg : kGreen);
                c.line(cx - 3, cy + 6, cx + 9, cy - 6, 3, on ? kBg : kGreen);
            }
        }
        if (filterListTop_ > 0) {  // more above / below
            float cx = static_cast<float>(panel.x + panel.w / 2), cy = static_cast<float>(panel.y - 12);
            c.line(cx - 9, cy + 4, cx, cy - 4, 3, kGray);
            c.line(cx, cy - 4, cx + 9, cy + 4, 3, kGray);
        }
        if (filterListTop_ + visible < n) {
            float cx = static_cast<float>(panel.x + panel.w / 2), cy = static_cast<float>(panel.y + panel.h + 12);
            c.line(cx - 9, cy - 4, cx, cy + 4, 3, kGray);
            c.line(cx, cy + 4, cx + 9, cy - 4, 3, kGray);
        }
    }
    if (filterList_ >= 0)
        drawHints(c, {{kIconCross, tr(Str::Select)}, {kIconCircle, tr(Str::Back)}});
    else if (searchOnKeys_)
        drawHints(c, {{kIconCross, tr(Str::KeyType)}, {kIconSquare, tr(Str::KeyDelete)}, {kIconCircle, tr(Str::Back)}});
    else
        drawHints(c, {{kIconCross, tr(Str::Select)}, {kIconSquare, tr(Str::KeyDelete)}, {kIconCircle, tr(Str::Back)}});
    drawToast(c, nowMs);
}

void AppUi::drawConsoles(Canvas& c, uint64_t nowMs) {
    drawBackground(c);
    drawTopBar(c);
    drawTabs(c);
    const int margin = compact43_ ? 264 : kMargin;
    const int rightEdge = compact43_ ? 1656 : (kW - kMargin);
    {
        constexpr int kGridW = kLibraryCols * kCardPitch - kCardGap;
        const int left = compact43_ ? margin : ((kW - kGridW) / 2);
        drawLoadingBar(c, left, 112, 420, nowMs);
    }
    fonts_.bold.draw(c, tr(Str::TabConsoles), margin, 170, 52, kWhite);
    fonts_.regular.drawTruncated(c, tr(Str::ConsolesHint), margin, 240, 26, rightEdge - margin, kGray);
    if (consoles_.empty()) {
        if (!consolesKnown_) {
            drawSpinner(c, kW / 2.0f, 520, 26, nowMs);
            drawCentered(c, fonts_.semibold, tr(Str::ConsolesLoading), 580, 28, kGray);
            animating_ = true;
            drawHints(c, {{kIconOptions, tr(Str::Settings)}, {kIconTouchpad, tr(Str::HoldSignOut)}});
        } else {
            // How a console shows up: three numbered steps, and Microsoft's
            // help on the phone.
            fonts_.bold.draw(c, tr(Str::NoConsoles), margin, 340, 40, kWhite);
            int y = 420;
            const int stepWrapW = compact43_ ? 760 : 980;
            const Str steps[] = {Str::ConsoleStep1, Str::ConsoleStep2, Str::ConsoleStep3};
            for (int i = 0; i < 3; ++i) {
                c.fillCircle(static_cast<float>(margin + 22), static_cast<float>(y + 20), 22, kGreen);
                std::string num = std::to_string(i + 1);
                fonts_.bold.draw(c, num, margin + 22 - fonts_.bold.measure(num, 24) / 2,
                                 fonts_.bold.centeredY(y - 2, 44, 24), 24, kWhite);
                for (const auto& line : fonts_.regular.wrap(tr(steps[i]), 28, stepWrapW, 2)) {
                    fonts_.regular.draw(c, line, margin + 70, y + 2, 28, kGray);
                    y += 40;
                }
                y += 34;
            }
            Rect box = drawQr(c, "https://support.xbox.com/help/games-apps/game-setup-and-play/how-to-use-remote-play",
                              rightEdge, 330, compact43_ ? 280 : 340);
            if (box.w > 0) {
                int w = fonts_.semibold.measure(tr(Str::ScanForHelp), 24);
                fonts_.semibold.draw(c, tr(Str::ScanForHelp), box.x + (box.w - w) / 2, box.y + box.h + 22, 24, kWhite);
            }
            drawHints(c, {{kIconCross, tr(Str::SearchAgain)},
                          {kIconOptions, tr(Str::Settings)},
                          {kIconTouchpad, tr(Str::HoldSignOut)}});
        }
        drawPads(c);
        return;
    }
    // One card per console: a drawn Xbox, its name, model and state.
    const int kCardW = compact43_ ? 430 : 480;
    constexpr int kCardH = 380, kTop = 320;
    const int kGap = compact43_ ? 32 : 40;
    for (size_t i = 0; i < consoles_.size(); ++i) {
        const ConsoleTile& con = consoles_[i];
        int x = margin + static_cast<int>(i) * (kCardW + kGap);
        if (x > rightEdge) break;
        bool focused = static_cast<int>(i) == consoleFocus_;
        Rect card{x, kTop, kCardW, kCardH};
        if (focused) c.strokeRect({card.x - 7, card.y - 7, card.w + 14, card.h + 14}, kWhite, 4, 22);
        c.fillRect(card, kPanel, 16);
        // The console: a Series X stands as a tower, the others lie flat.
        bool tower = con.type == "XboxSeriesX";
        Rect box = tower ? Rect{x + kCardW / 2 - 55, kTop + 40, 110, 170} : Rect{x + kCardW / 2 - 120, kTop + 90, 240, 70};
        c.fillRect(box, rgba(20, 20, 20), 12);
        c.strokeRect(box, rgba(70, 70, 70), 2, 12);
        bool on = con.power == "On";
        c.fillCircle(static_cast<float>(box.x + (tower ? box.w / 2 : 24)), static_cast<float>(box.y + (tower ? 22 : box.h / 2)),
                     tower ? 16.0f : 9.0f, on ? kGreen : rgba(90, 90, 90));
        std::string name = con.name.empty() ? "Xbox" : con.name;
        auto lines = fonts_.semibold.wrap(name, 30, kCardW - 48, 1);
        if (!lines.empty()) fonts_.semibold.draw(c, lines[0], x + 24, kTop + 236, 30, kWhite);
        std::string model = con.type == "XboxSeriesX"   ? "Xbox Series X"
                            : con.type == "XboxSeriesS" ? "Xbox Series S"
                            : con.type == "XboxOneX"    ? "Xbox One X"
                            : con.type == "XboxOneS"    ? "Xbox One S"
                            : con.type == "XboxOne"     ? "Xbox One"
                                                        : con.type;
        fonts_.regular.draw(c, model, x + 24, kTop + 284, 24, kGray);
        const char* state = on ? tr(Str::ConsoleOn)
                            : con.power == "ConnectedStandby" ? tr(Str::ConsoleSleeping)
                                                              : tr(Str::ConsoleOff);
        c.fillCircle(static_cast<float>(x + 32), static_cast<float>(kTop + 336), 6, on ? rgba(60, 200, 60) : kDim);
        fonts_.semibold.draw(c, state, x + 48, kTop + 322, 24, on ? kWhite : kGray);
    }
    drawHints(c, {{kIconCross, tr(Str::Play)},
                  {kIconTriangle, tr(Str::SearchAgain)},
                  {kIconOptions, tr(Str::Settings)},
                  {kIconTouchpad, tr(Str::HoldSignOut)}});
    drawPads(c);
    drawToast(c, nowMs);
}

void AppUi::drawHome(Canvas& c, uint64_t nowMs) {
    if (searching_) return drawSearch(c, nowMs);
    if (tab_ == Tab::Library) return drawLibrary(c, nowMs);
    if (tab_ == Tab::Consoles) return drawConsoles(c, nowMs);
    const GameTile* focus = focusedTile();
    c.clear(kBg);
    std::string hero;
    if (focus) {
        hero = focus->heroUrl;
        bool hadFocusHero = !hero.empty();
        if (hero.empty() && !focus->productId.empty()) {
            auto it = detailInfo_.find(focus->productId);
            if (it != detailInfo_.end() && !it->second.heroUrl.empty()) {
                hero = it->second.heroUrl;
            }
        }
        if (hero.empty()) {
            auto matchHero = [&](const GameTile& t) -> bool {
                if (t.heroUrl.empty()) return false;
                if (!focus->productId.empty() && !t.productId.empty()) {
                    return t.productId == focus->productId;
                }
                if (!focus->productId.empty() && t.productId == focus->productId) return true;
                if (!focus->titleId.empty() && t.titleId == focus->titleId) return true;
                if (!focus->xboxTitleId.empty() && t.xboxTitleId == focus->xboxTitleId) return true;
                return false;
            };
            const GameTile* matched = nullptr;
            for (const auto& r : rows_) {
                for (const auto& t : r.tiles) {
                    if (matchHero(t)) { matched = &t; break; }
                }
                if (matched) break;
            }
            if (!matched) {
                for (const auto& r : allRows_) {
                    for (const auto& t : r.tiles) {
                        if (matchHero(t)) { matched = &t; break; }
                    }
                    if (matched) break;
                }
            }
            if (!matched) {
                for (const auto* list : {&gamePassPool_, &libraryPool_, &allOwned_, &allPurchasable_}) {
                    for (const auto& t : *list) {
                        if (matchHero(t)) { matched = &t; break; }
                    }
                    if (matched) break;
                }
            }
            if (matched) {
                hero = matched->heroUrl;
                syncHeroToRowsLocked(matched->productId, matched->titleId, matched->heroUrl,
                                     matched->description, matched->publisher, matched->categories);
                hadFocusHero = true;
            }
        }
        if (!hadFocusHero && !hero.empty()) {
            syncHeroToRowsLocked(focus->productId, focus->titleId, hero);
        }
    }
    drawHero(c, nowMs, hero, false);

    if (rows_.empty()) {
        drawCentered(c, fonts_.semibold, tr(Str::NoGames), 500, 32, kGray);
        drawHints(c, {{kIconOptions, tr(Str::Settings)}, {kIconTouchpad, tr(Str::HoldSignOut)}});
        c.fillRect({0, 0, kW, 140}, kBg);
        c.gradientV({0, 140, kW, 16}, kBg, withAlpha(kBg, 0));
        drawTopBar(c);
        drawTabs(c);
        {
            constexpr int kGridW = kLibraryCols * kCardPitch - kCardGap;
            const int left = (kW - kGridW) / 2;
            drawLoadingBar(c, left, 112, 420, nowMs);
        }
        return;
    }

    if (compact43_) {
        // Native 4:3 compact Home layout (1440x1080 centered viewport -> 1:1 square pixels on 640x480):
        // shows 1 focused category at a time with 4 large, crisp game covers and large readable typography.
        constexpr int kLeft = 276;
        constexpr int kContentW = 1368;
        if (focus) {
            auto title = fonts_.bold.wrap(focus->name, 52, kContentW - 40, 1);
            if (!title.empty()) fonts_.bold.draw(c, title[0], kLeft, 178, 52, kWhite);
            std::string meta = focus->publisher;
            for (size_t i = 0; i < focus->categories.size() && i < 2; ++i)
                meta += (meta.empty() ? "" : "  \xE2\x80\xA2  ") + focus->categories[i];
            fonts_.regular.drawTruncated(c, meta, kLeft, 256, 24, kContentW - 40, kGray);
            auto desc = fonts_.regular.wrap(focus->description, 22, kContentW - 80, 2);
            const int descStep = fonts_.scaleMetric(32);
            for (size_t i = 0; i < desc.size(); ++i)
                fonts_.regular.draw(c, desc[i], kLeft, 304 + static_cast<int>(i) * descStep, 22, kGray);
        }

        const size_t rIdx = static_cast<size_t>(std::clamp(focusRow_, 0, static_cast<int>(rows_.size()) - 1));
        const GameRow& row = rows_[rIdx];
        const int curCol = std::clamp(focusCol_[rIdx], 0, std::max(0, static_cast<int>(row.tiles.size()) - 1));

        // Category header + (current / total) indicator
        fonts_.bold.draw(c, row.title, kLeft, 456, 34, kWhite);
        const int titleW = fonts_.bold.measure(row.title, 34);
        const std::string counter = std::to_string(rIdx + 1) + "/" + std::to_string(rows_.size());
        fonts_.semibold.draw(c, counter, kLeft + titleW + 20, 466, 24, kDim);

        // 4 large square covers (316x316, gap 28 -> 1348px wide, centered inside [276..1644])
        constexpr int kCard43 = 316;
        constexpr int kGap43 = 28;
        constexpr int kPitch43 = kCard43 + kGap43;
        constexpr int kVisible = 4;
        constexpr int kCardY = 520;
        const int nTiles = static_cast<int>(row.tiles.size());
        int startCol = 0;
        if (nTiles > kVisible) {
            startCol = std::clamp(curCol - 1, 0, nTiles - kVisible);
        }
        const int endCol = std::min(nTiles, startCol + kVisible);
        for (int col = startCol; col < endCol; ++col) {
            const int slot = col - startCol;
            const int x = kLeft + 10 + slot * kPitch43;
            const GameTile& t = row.tiles[static_cast<size_t>(col)];
            const bool isFocused = (col == curCol);
            if (auto img = images_.get(t.tileUrl, kCard43, kCard43)) {
                c.drawImage(*img, x, kCardY, 255, 16);
            } else {
                c.fillRect({x, kCardY, kCard43, kCard43}, kPanel, 16);
                auto wrapped = fonts_.semibold.wrap(t.name, 22, kCard43 - 24, 3);
                for (size_t li = 0; li < wrapped.size(); ++li)
                    fonts_.semibold.draw(c, wrapped[li], x + 12, kCardY + 24 + static_cast<int>(li) * 30, 22, kGray);
            }
            if (hidden_.count(t.productId)) c.fillRect({x, kCardY, kCard43, kCard43}, rgba(0, 0, 0, 120), 16);
            if (isFocused) c.strokeRect({x - 8, kCardY - 8, kCard43 + 16, kCard43 + 16}, kWhite, 6, 20);
            auto lbl = fonts_.semibold.wrap(t.name, 22, kCard43, 1);
            if (!lbl.empty())
                fonts_.semibold.draw(c, lbl[0], x, kCardY + kCard43 + 14, 22, isFocused ? kWhite : kGray);
        }

        c.fillRect({0, 0, kW, 140}, kBg);
        c.gradientV({0, 140, kW, 16}, kBg, withAlpha(kBg, 0));
        drawTopBar(c);
        drawTabs(c);
        drawLoadingBar(c, kLeft, 112, 420, nowMs);

        c.gradientV({0, kH - 160, kW, 80}, withAlpha(kBg, 0), withAlpha(kBg, 245));
        c.fillRect({0, kH - 80, kW, 80}, withAlpha(kBg, 245));
        drawHints(c, {{kIconCross, tr(Str::Select)},
                      {kIconTriangle, tr(Str::TabSearch)},
                      {kIconOptions, tr(Str::Settings)},
                      {kIconTouchpad, tr(Str::HoldSignOut)}});
        drawPads(c);
        drawToast(c, nowMs);
        return;
    }

    if (focus) {
        float heroAlpha = 1.0f;
        for (size_t r = 0; r < rows_.size(); ++r) {
            if (rows_[r].isGrid) {
                float dist = static_cast<float>(r) - rowY_.value;
                if (dist < 1.0f) heroAlpha = std::clamp(dist, 0.0f, 1.0f);
                break;
            }
        }
        if (heroAlpha > 0.05f) {
            Color titleColor = withAlpha(kWhite, static_cast<int>(255 * heroAlpha));
            Color grayColor = withAlpha(kGray, static_cast<int>(255 * heroAlpha));
            const int heroTitlePx = settings_.uiScale >= 2 ? 50 : (settings_.uiScale == 1 ? 54 : 60);
            auto title = fonts_.bold.wrap(focus->name, heroTitlePx, 1100, 1);
            if (!title.empty()) fonts_.bold.draw(c, title[0], kMargin, 190, heroTitlePx, titleColor);
            std::string meta = focus->publisher;
            for (size_t i = 0; i < focus->categories.size() && i < 2; ++i)
                meta += (meta.empty() ? "" : "  \xE2\x80\xA2  ") + focus->categories[i];
            fonts_.regular.drawTruncated(c, meta, kMargin, 272, 24, 960, grayColor);
            auto desc = fonts_.regular.wrap(focus->description, 22, 860, 2);
            const int descStep = fonts_.scaleMetric(32);
            for (size_t i = 0; i < desc.size(); ++i)
                fonts_.regular.draw(c, desc[i], kMargin, 318 + static_cast<int>(i) * descStep, 22, grayColor);
        }
    }

    constexpr int kGridW = kLibraryCols * kCardPitch - kCardGap;
    const int gridLeft = (kW - kGridW) / 2;
    int afterGridOffset = 0;
    constexpr int clipTop = 140;
    c.setClip({0, clipTop, kW, kH - 220});

    for (size_t r = 0; r < rows_.size(); ++r) {
        float rel = static_cast<float>(r) - rowY_.value;
        int y = kRowTop + static_cast<int>(std::lround(rel * kRowPitch)) + afterGridOffset;
        const GameRow& row = rows_[r];

        if (row.isGrid) {
            int offset = static_cast<int>(std::lround(rowScroll_[r].value));
            int hy = y - offset;
            int cardY = hy + 48;

            if (hy > 80 && hy < kH) {
                fonts_.bold.draw(c, row.title, gridLeft, hy + 8, 34, kWhite);
                int w = fonts_.bold.measure(row.title, 34);
                fonts_.semibold.draw(c, gamesCount(row.tiles.size()), gridLeft + w + 20, hy + 20, 22, kDim);
            }

            int firstGridRow = std::max(0, (clipTop - cardY - kCard - 40) / kGridPitchY);
            size_t startIdx = static_cast<size_t>(firstGridRow) * static_cast<size_t>(kLibraryCols);
            for (size_t i = startIdx; i < row.tiles.size(); ++i) {
                int c_col = static_cast<int>(i) % kLibraryCols;
                int c_row = static_cast<int>(i) / kLibraryCols;
                int cy = cardY + c_row * kGridPitchY;
                if (cy + kCard + 40 < clipTop) continue;
                if (cy > kH) break;
                int cx = gridLeft + c_col * kCardPitch;
                bool focused = static_cast<int>(r) == focusRow_ && static_cast<int>(i) == focusCol_[r];
                drawCard(c, row.tiles[i], cx, cy, focused, row.gamePassBadges);
                if (hidden_.count(row.tiles[i].productId)) c.fillRect({cx, cy, kCard, kCard}, rgba(0, 0, 0, 120), 10);
                auto name = fonts_.semibold.wrap(row.tiles[i].name, 20, kCard, 1);
                if (!name.empty()) fonts_.semibold.draw(c, name[0], cx, cy + kCard + 12, 20, focused ? kWhite : kGray);
            }

            int gridHeight = 48 + ((static_cast<int>(row.tiles.size()) + kLibraryCols - 1) / kLibraryCols) * kGridPitchY;
            afterGridOffset += gridHeight - offset - kRowPitch;
        } else {
            if (rel < -0.7f && afterGridOffset == 0) continue;
            if (y > kH && afterGridOffset == 0) break;
            fonts_.semibold.draw(c, row.title, kMargin, y, 30, kWhite);
            int cardY = y + 48;
            int scroll = static_cast<int>(std::lround(rowScroll_[r].value));
            int firstCol = std::max(0, scroll / kCardPitch - 1);
            for (size_t col = static_cast<size_t>(firstCol); col < row.tiles.size(); ++col) {
                int x = kMargin + static_cast<int>(col) * kCardPitch - scroll;
                if (x > kW) break;
                if (x + kCard < 0) continue;
                bool focused = static_cast<int>(r) == focusRow_ && static_cast<int>(col) == focusCol_[r];
                drawCard(c, row.tiles[col], x, cardY, focused, row.gamePassBadges);
                if (hidden_.count(row.tiles[col].productId)) c.fillRect({x, cardY, kCard, kCard}, rgba(0, 0, 0, 120), 10);
            }
        }
    }

    c.clearClip();
    c.fillRect({0, 0, kW, clipTop}, kBg);
    c.gradientV({0, clipTop, kW, 16}, kBg, withAlpha(kBg, 0));

    drawTopBar(c);
    drawTabs(c);
    {
        constexpr int kGridW = kLibraryCols * kCardPitch - kCardGap;
        const int left = (kW - kGridW) / 2;
        drawLoadingBar(c, left, 112, 420, nowMs);
    }

    // Fade the rows out under the button hints.
    c.gradientV({0, kH - 190, kW, 110}, withAlpha(kBg, 0), withAlpha(kBg, 245));
    c.fillRect({0, kH - 80, kW, 80}, withAlpha(kBg, 245));
    drawHints(c, {{kIconCross, tr(Str::Select)},
                  {kIconSquare, tr(focus && hidden_.count(focus->productId) ? Str::Unhide : Str::Hide)},
                  {kIconTriangle, tr(Str::TabSearch)},
                  {kIconL3, tr(Str::RefreshLibrary)},
                  {kIconOptions, tr(Str::Settings)},
                  {kIconTouchpad, tr(Str::HoldSignOut)}});
    drawPads(c);
    drawToast(c, nowMs);
}

void AppUi::drawDetails(Canvas& c, uint64_t nowMs) {
    const GameTile* g = &detail_;
    playRect_ = {};
    achRect_ = {};
    claimRect_ = {};
    c.clear(kBg);
    if (g->productId.empty() && g->titleId.empty()) return;
    const int margin = compact43_ ? 264 : kMargin;
    const int rightEdge = compact43_ ? 1656 : (kW - kMargin);
    const int kCover = compact43_ ? 340 : 420;
    const int textMaxW = compact43_ ? 920 : 960;
    const int descMaxW = compact43_ ? 880 : 880;
    // Without its hero art (games to buy, search results, or not downloaded
    // yet): the cover on the right, never another game's backdrop.
    const Rect cover{rightEdge - kCover, 170, kCover, kCover};
    if (!drawHero(c, nowMs, g->heroUrl, true)) {
        // No hero art (yet): the cover, until the art arrives and fades in.
        drawBackground(c);
        if (g->playable || !g->purchasable || isFreeGameLocked(*g)) {  // paid games show their QR code there instead
            if (auto img = images_.get(g->tileUrl, kCover, kCover)) c.drawImage(*img, cover.x, cover.y, 255, 16);
            else c.fillRect(cover, kPlaceholder, 16);
        }
    }
    drawTopBar(c);
    int y = compact43_ ? 190 : 260;
    const int detailTitlePx = compact43_ ? 52 : (settings_.uiScale >= 2 ? 54 : (settings_.uiScale == 1 ? 60 : 68));
    const int detailTitleStep = compact43_ ? 70 : (settings_.uiScale > 0 ? 86 : 82);
    for (const auto& line : fonts_.bold.wrap(g->name, detailTitlePx, textMaxW, 2)) {
        fonts_.bold.draw(c, line, margin, y, detailTitlePx, kWhite);
        y += detailTitleStep;
    }
    y += 6;
    const char* planName = planDisplayName(g->plan);
    std::string byLine;
    if (!g->publisher.empty()) byLine = trf(Str::PublisherBy, g->publisher);
    if (planName && g->playable)
        byLine += (byLine.empty() ? "" : "  \xE2\x80\xA2  ") + trf(Str::IncludedWithPlan, planName);
    if (!byLine.empty()) {
        fonts_.semibold.drawTruncated(c, byLine, margin, y, 26, textMaxW, kGray);
        y += fonts_.scaleMetric(40);
    }

    // Age rating & content descriptors (ClassInd, ESRB, PEGI)
    if (!g->ratingAge.empty()) {
        Color badgeBg = rgba(100, 100, 100);
        Color badgeFg = kWhite;
        if (g->ratingAge == "Livre" || g->ratingAge == "E" || g->ratingAge == "3+" || g->ratingAge == "0") {
            badgeBg = rgba(0, 160, 60);
        } else if (g->ratingAge == "10+" || g->ratingAge == "E10+" || g->ratingAge == "7+") {
            badgeBg = rgba(0, 120, 220);
        } else if (g->ratingAge == "12+") {
            badgeBg = rgba(230, 180, 0);
            badgeFg = rgba(20, 20, 20);
        } else if (g->ratingAge == "14+" || g->ratingAge == "T") {
            badgeBg = rgba(235, 100, 0);
        } else if (g->ratingAge == "16+" || g->ratingAge == "M") {
            badgeBg = rgba(210, 30, 30);
        } else if (g->ratingAge == "18+" || g->ratingAge == "AO") {
            badgeBg = rgba(30, 30, 30);
        }

        int textW = fonts_.bold.measure(g->ratingAge, 20);
        int badgeW = std::max(38, textW + 16);
        int badgeH = fonts_.scaleMetric(28);
        Rect badge{margin, y + 2, badgeW, badgeH};
        c.fillRect(badge, badgeBg, 6);
        if (badgeBg == rgba(30, 30, 30)) {
            c.strokeRect(badge, rgba(255, 255, 255, 160), 1, 6);
        }
        fonts_.bold.draw(c, g->ratingAge, badge.x + (badge.w - textW) / 2, fonts_.bold.centeredY(badge.y, badge.h, 20), 20, badgeFg);

        std::string descLine;
        if (!g->ratingSystem.empty()) descLine = g->ratingSystem;
        for (const auto& d : g->ratingDescriptors) {
            std::string next = (descLine.empty() ? "" : "  \xE2\x80\xA2  ") + d;
            if (fonts_.semibold.measure(descLine + next, 22) > 750) {
                descLine += " ...";
                break;
            }
            descLine += next;
        }
        if (!descLine.empty()) {
            fonts_.semibold.draw(c, descLine, badge.x + badge.w + 14, fonts_.semibold.centeredY(badge.y, badge.h, 22), 22, kDim);
        }
        y += fonts_.scaleMetric(38);
    }
    std::string cats;
    if (const char* p = platformLabel(g->platform)) cats = p;
    for (const auto& cat : g->categories) cats += (cats.empty() ? "" : "  \xE2\x80\xA2  ") + cat;
    if (g->mouseKeyboard) cats += std::string(cats.empty() ? "" : "  \xE2\x80\xA2  ") + tr(Str::MouseKeyboardSupport);
    if (!cats.empty()) {
        fonts_.regular.drawTruncated(c, cats, margin, y, 24, textMaxW, kDim);
        y += fonts_.scaleMetric(44);
    }
    const char* loftLabel = nullptr;
    Color loftBadgeBg = rgba(34, 41, 46, 245);
    Color loftBadgeFg = kWhite;
    switch (loftMultiplayerCompatibility(g->productId)) {
        case LoftMultiplayerStatus::Confirmed:
            loftLabel = tr(Str::LoftMultiplayerConfirmed);
            loftBadgeBg = rgba(17, 73, 45, 245);
            loftBadgeFg = rgba(190, 245, 216);
            break;
        case LoftMultiplayerStatus::Pending:
            loftLabel = tr(Str::LoftMultiplayerPending);
            break;
        case LoftMultiplayerStatus::ProfilePrompt:
            loftLabel = tr(Str::LoftMultiplayerProfilePrompt);
            loftBadgeBg = rgba(73, 49, 16, 245);
            loftBadgeFg = rgba(255, 226, 170);
            break;
        case LoftMultiplayerStatus::Unlisted:
            break;
    }
    if (loftLabel) {
        constexpr int fontPx = 21;
        constexpr int pad = 12;
        const int badgeW = std::min(textMaxW, fonts_.semibold.measure(loftLabel, fontPx) + 2 * pad);
        const int badgeH = fonts_.scaleMetric(34);
        c.fillRect({margin, y, badgeW, badgeH}, loftBadgeBg, 7);
        fonts_.semibold.drawTruncated(c, loftLabel, margin + pad, fonts_.semibold.centeredY(y, badgeH, fontPx),
                                      fontPx, badgeW - 2 * pad, loftBadgeFg);
        y += badgeH + 4;
    }
    y += 10;
    const bool isModernWarfareIII = g->titleId == "CALLOFDUTYMODERNWARFAREIII";
    bool isFreePlayer = isFreeAccountLocked();
    bool isF2P = isFreeGameLocked(*g);
    bool effectivePlayable = isEffectivePlayableLocked(*g);
    // Shorter for a free or purchasable game, whose page also has the hint and Play/price below.
    int descLines = !effectivePlayable && !g->playable && (isF2P || g->purchasable) ? 4 : 6;
    if (settings_.uiScale > 0) descLines = std::max(2, descLines - 1);
    if (loftLabel) descLines = std::max(2, descLines - 1);
    const int descStep = fonts_.scaleMetric(34);
    for (const auto& line : fonts_.regular.wrap(g->description, 24, descMaxW, descLines)) {
        fonts_.regular.draw(c, line, margin, y, 24, kGray);
        y += descStep;
    }
    if (!effectivePlayable && !g->playable && (isF2P || g->purchasable)) {
        // Free to play: "Get Free" button to claim license directly; Paid: price & store QR.
        int ty = y + 30;
        auto price = prices_.find(g->productId);
        bool free = isFreeGameLocked(*g);
        if (free) {
            // Free to play: "Get Free" button to claim license directly.
            fonts_.bold.draw(c, tr(Str::Free), margin, ty, 52, kWhite);
            ty += 84;
            fonts_.semibold.draw(c, tr(Str::FreeToPlay), margin, ty, 28, kWhite);
            ty += 48;
            for (const auto& line : fonts_.regular.wrap(tr(Str::FreeAcquireHint), 24, 820, 3)) {
                fonts_.regular.draw(c, line, margin, ty, 24, kGray);
                ty += 34;
            }
            const char* label = tr(Str::ClaimFree);
            int tw = fonts_.semibold.measure(label, 30);
            int btnW = std::max(320, tw + 64);
            Rect claimBtn{margin, ty + 30, btnW, 76};
            claimRect_ = claimBtn;
            if (detailButtonFocus_ == 0) {
                c.strokeRect({claimBtn.x - 7, claimBtn.y - 7, claimBtn.w + 14, claimBtn.h + 14}, kWhite, 4, 45);
            }
            c.fillRect(claimBtn, kGreen, 38);
            fonts_.semibold.draw(c, label, claimBtn.x + (claimBtn.w - tw) / 2, claimBtn.y + 22, 30, kWhite);
        } else if (price != prices_.end() && (!isModernWarfareIII || price->second.list > 0)) {
            // The price, and the regular one crossed out while on sale.
            int px = margin;
            fonts_.bold.draw(c, price->second.now, px, ty, 52, kWhite);
            px += fonts_.bold.measure(price->second.now, 52) + 24;
            if (!price->second.was.empty()) {
                int w = fonts_.semibold.measure(price->second.was, 30);
                fonts_.semibold.draw(c, price->second.was, px, ty + 14, 30, kDim);
                c.line(static_cast<float>(px), static_cast<float>(ty + 32), static_cast<float>(px + w),
                       static_cast<float>(ty + 32), 2, kDim);
            }
            ty += 84;
        }
        if (!free) {
            drawBag(c, margin + 12, ty + 16, kGreen);
            fonts_.semibold.draw(c, tr(Str::BuyToPlay), margin + 36, ty, 28, kWhite);
            ty += 48;
            for (const auto& line : fonts_.regular.wrap(tr(isModernWarfareIII ? Str::ModernWarfareIIICloudAccess : Str::BuyHint), 24, 820, 3)) {
                fonts_.regular.draw(c, line, margin, ty, 24, kGray);
                ty += 34;
            }
            std::string storeLocale;
            if (settings_.storeCountry == "br") storeLocale = "pt-BR/";
            else if (settings_.storeCountry == "jp") storeLocale = "ja-JP/";
            else if (settings_.storeCountry == "kr") storeLocale = "ko-KR/";
            else if (settings_.storeCountry == "pl") storeLocale = "pl-PL/";
            else if (settings_.storeCountry == "us") storeLocale = "en-US/";
            Rect box = drawQr(c, "https://www.xbox.com/" + storeLocale + "games/store/p/" + (isModernWarfareIII ? "9NLZZ74TFD7P" : g->productId),
                              rightEdge, 190, compact43_ ? 340 : 440);
            if (box.w > 0) {
                const char* scan = tr(Str::ScanToBuy);
                int w = fonts_.semibold.measure(scan, 26);
                fonts_.semibold.draw(c, scan, box.x + (box.w - w) / 2, box.y + box.h + 22, 26, kWhite);
            }
        }
        std::vector<Hint> hints;
        if (free) hints.push_back({kIconCross, tr(Str::ClaimFree)});
        hints.push_back({kIconOptions, tr(Str::GameSettings)});
        if (!compact43_) {
            hints.push_back({kIconTriangle, tr(favorites_.count(g->productId) ? Str::RemoveFavorite : Str::AddFavorite)});
            hints.push_back({kIconSquare, tr(hidden_.count(g->productId) ? Str::Unhide : Str::Hide)});
            if (!isAcquired(*g)) hints.push_back({kIconR3, tr(wishlist_.count(g->productId) ? Str::RemoveWishlist : Str::AddWishlist)});
            if (!g->xboxTitleId.empty()) hints.push_back({kIconL3, tr(Str::Achievements)});
        }
        hints.push_back({kIconCircle, tr(Str::Back)});
        drawHints(c, hints);
        drawToast(c, nowMs);
        return;
    }
    if (!effectivePlayable) {
        // Bought separately or outside the subscription: no Play button.
        std::string msg;
        if (isModernWarfareIII)
            msg = tr(Str::ModernWarfareIIICloudAccess);
        else if (isFreePlayer && !isF2P)
            msg = tr(Str::GamePassRequired);
        else
            msg = planName ? trf(Str::IncludedWithPlan, planName) : tr(Str::NotPlayable);

        const auto lines = fonts_.semibold.wrap(msg, 28, compact43_ ? 920 : 1040, 3);
        int textWidth = 0;
        for (const auto& line : lines) textWidth = std::max(textWidth, fonts_.semibold.measure(line, 28));
        Rect note{margin, std::max(y + 48, 620), std::max(560, textWidth + 124),
                  76 + 36 * std::max(0, static_cast<int>(lines.size()) - 1)};
        c.fillRect(note, rgba(255, 255, 255, 40), 38);
        drawLock(c, note.x + 52, note.y + note.h / 2);
        int textY = note.y + 22;
        for (const auto& line : lines) {
            fonts_.semibold.draw(c, line, note.x + 90, textY, 28, kGray);
            textY += 36;
        }

        int nextBadgeX = note.x + note.w + 24;
        uint64_t playedSeconds = 0;
        if (!g->productId.empty()) {
            auto it = settings_.titlePlaytime.find(g->productId);
            if (it != settings_.titlePlaytime.end()) playedSeconds = it->second;
        }
        if (!playedSeconds && !g->titleId.empty()) {
            auto it = settings_.titlePlaytime.find(g->titleId);
            if (it != settings_.titlePlaytime.end()) playedSeconds = it->second;
        }
        if (playedSeconds > 0 && nextBadgeX + 180 < rightEdge) {
            std::string playedText = trf(Str::PlaytimePlayed, formatPlaytime(playedSeconds));
            int pw = fonts_.semibold.measure(playedText, 24);
            Rect pill{nextBadgeX, note.y + 14, pw + 44, 48};
            c.fillRect(pill, rgba(0, 0, 0, 150), 24);
            fonts_.semibold.draw(c, playedText, pill.x + 22, pill.y + 12, 24, kWhite);
        }

        std::vector<Hint> hints = {
            {kIconOptions, tr(Str::GameSettings)},
        };
        if (!compact43_) {
            hints.push_back({kIconTriangle, tr(favorites_.count(g->productId) ? Str::RemoveFavorite : Str::AddFavorite)});
            hints.push_back({kIconSquare, tr(hidden_.count(g->productId) ? Str::Unhide : Str::Hide)});
            if (!isAcquired(*g)) hints.push_back({kIconR3, tr(wishlist_.count(g->productId) ? Str::RemoveWishlist : Str::AddWishlist)});
            if (!g->xboxTitleId.empty()) hints.push_back({kIconL3, tr(Str::Achievements)});
        }
        hints.push_back({kIconCircle, tr(Str::Back)});
        drawHints(c, hints);
        drawToast(c, nowMs);
        return;
    }
    bool hasAchievements = !g->xboxTitleId.empty();
    bool playFocused = (detailButtonFocus_ == 0);
    bool achFocused = (detailButtonFocus_ == 1 && hasAchievements);

    const bool opensLauncher = g->titleId == "CALLOFDUTYHQ";
    const auto playLabel = opensLauncher ? Str::OpenCallOfDutyLauncher : Str::Play;
    if (opensLauncher) {
        for (const auto& line : fonts_.regular.wrap(tr(Str::CallOfDutyLauncherAccess), 24, textMaxW, 2)) {
            fonts_.regular.draw(c, line, margin, y + 12, 24, kGray);
            y += fonts_.scaleMetric(30);
        }
    }
    int playW = std::max(300, 108 + fonts_.semibold.measure(tr(playLabel), 32) + 36);
    Rect play{margin, std::max(y + 48, 620), playW, 76};
    playRect_ = play;
    if (playFocused) {
        c.strokeRect({play.x - 7, play.y - 7, play.w + 14, play.h + 14}, kWhite, 4, 45);
        c.fillRect(play, kGreen, 38);
    } else {
        c.fillRect(play, rgba(16, 124, 65, 140), 38);
    }
    float tx = play.x + 70, ty = play.y + play.h / 2.0f;
    c.line(tx - 8, ty - 13, tx - 8, ty + 13, 4, kWhite);
    c.line(tx - 8, ty - 13, tx + 13, ty, 4, kWhite);
    c.line(tx - 8, ty + 13, tx + 13, ty, 4, kWhite);
    fonts_.semibold.draw(c, tr(playLabel), play.x + 108, fonts_.semibold.centeredY(play.y, play.h, 32), 32, kWhite);

    int nextBadgeX = play.x + play.w + 24;

    // Achievements button beside Play
    if (hasAchievements) {
        std::string achText = tr(Str::Achievements);
        auto it = achievements_.find(g->xboxTitleId);
        if (it != achievements_.end() && it->second.totalCount > 0) {
            const auto& ach = it->second;
            achText = std::to_string(ach.unlockedCount) + "/" + std::to_string(ach.totalCount) +
                      " (" + std::to_string(ach.unlockedGamerscore) + "/" + std::to_string(ach.totalGamerscore) + " G)";
        }
        int textW = fonts_.semibold.measure(achText, 26);
        int achW = std::max(240, textW + 80);
        Rect achBtn{nextBadgeX, play.y, achW, 76};
        achRect_ = achBtn;
        if (achFocused) {
            c.strokeRect({achBtn.x - 7, achBtn.y - 7, achBtn.w + 14, achBtn.h + 14}, kWhite, 4, 45);
            c.fillRect(achBtn, kGreen, 38);
        } else {
            c.fillRect(achBtn, rgba(255, 255, 255, 30), 38);
        }
        drawGamerscoreBadge(c, static_cast<float>(achBtn.x + 36), static_cast<float>(achBtn.y + 38), 13.0f);
        fonts_.semibold.draw(c, achText, achBtn.x + 60, achBtn.y + 22, 26, kWhite);
        nextBadgeX += achBtn.w + 24;
    }

    // The service's estimate of the wait to start it, beside Play.
    if (queueTitle_ == g->titleId && queueSeconds_ >= 0) {
        std::string wait = queueSeconds_ < 60 ? trf(Str::QueueSeconds, std::to_string(queueSeconds_))
                                              : trf(Str::QueueMinutes, std::to_string((queueSeconds_ + 59) / 60));
        int w = fonts_.regular.measure(wait, 26);
        Rect pill{nextBadgeX, play.y + 14, w + 44, 48};
        c.fillRect(pill, rgba(0, 0, 0, 150), 24);  // readable over any hero art
        fonts_.regular.draw(c, wait, pill.x + 22, pill.y + 10, 26, kWhite);
        nextBadgeX += pill.w + 16;
    }
    uint64_t playedSeconds = 0;
    if (!g->productId.empty()) {
        auto it = settings_.titlePlaytime.find(g->productId);
        if (it != settings_.titlePlaytime.end()) playedSeconds = it->second;
    }
    if (!playedSeconds && !g->titleId.empty()) {
        auto it = settings_.titlePlaytime.find(g->titleId);
        if (it != settings_.titlePlaytime.end()) playedSeconds = it->second;
    }
    if (playedSeconds > 0 && nextBadgeX + 180 < rightEdge) {
        std::string playedText = trf(Str::PlaytimePlayed, formatPlaytime(playedSeconds));
        int w = fonts_.semibold.measure(playedText, 24);
        Rect pill{nextBadgeX, play.y + 14, w + 44, 48};
        c.fillRect(pill, rgba(0, 0, 0, 150), 24);
        fonts_.semibold.draw(c, playedText, pill.x + 22, pill.y + 12, 24, kWhite);
        nextBadgeX += pill.w + 16;
    }
    std::vector<Hint> hints = {
        {kIconCross, tr(achFocused ? Str::Achievements : playLabel)},
        {kIconOptions, tr(Str::GameSettings)},
    };
    if (!compact43_) {
        hints.push_back({kIconTriangle, tr(favorites_.count(g->productId) ? Str::RemoveFavorite : Str::AddFavorite)});
        hints.push_back({kIconSquare, tr(hidden_.count(g->productId) ? Str::Unhide : Str::Hide)});
        if (!isAcquired(*g)) hints.push_back({kIconR3, tr(wishlist_.count(g->productId) ? Str::RemoveWishlist : Str::AddWishlist)});
    }
    hints.push_back({kIconCircle, tr(Str::Back)});
    drawHints(c, hints);
    drawToast(c, nowMs);
}

void AppUi::drawLaunching(Canvas& c, uint64_t nowMs) {
    c.clear(kBg);
    if (auto hero = images_.get(launching_.heroUrl, kW, kH)) c.drawImage(*hero, 0, 0);
    c.fillRect({0, 0, kW, kH}, rgba(0, 0, 0, 175));
    drawSpinner(c, kW / 2.0f, 420, 40, nowMs);
    drawCentered(c, fonts_.bold, launching_.name, 500, 48, kWhite);
    drawCentered(c, fonts_.semibold, tr(Str::GettingReady), 576, 30, kGray);
    drawCentered(c, fonts_.regular, status_, 630, 26, kDim);
    if (canEnterQueueLoft()) {
        c.fillRect({740, 700, 440, 60}, rgba(28, 52, 65, 240), 18);
        c.strokeRect({740, 700, 440, 60}, kGreen, 2, 18);
        drawCentered(c, fonts_.semibold, tr(Str::WaitInLoft), 717, 22, kWhite);
    }
    // Helpful tips rotating every ~7 seconds from when the launching screen opened.
    static constexpr Str kTips[] = {
        Str::TipTouchpadMenu,
        Str::TipKeyboardMouse,
        Str::TipFreeStore,
        Str::TipBugReportQr,
        Str::TipSupportKofi,
        Str::Tip120HzVideo,
        Str::TipAnalogDeadzone,
        Str::TipDualSenseMic,
        Str::TipTouchpadMouse,
        Str::TipGyroAiming,
        Str::TipFSRUpscaling,
        Str::TipCustomBitrate,
        Str::TipNativeTrophies,
        Str::TipPerGameTrophies,
        Str::TipSmartGlassWebUI,
        Str::TipClaimFreeStore,
        Str::TipButtonRemap,
        Str::TipInstantResume,
        Str::TipInGameMenu,
        Str::TipBackgroundSync,
        Str::TipVisitLoft,
    };
    constexpr size_t kTipCount = sizeof(kTips) / sizeof(kTips[0]);
    if (!launchingStartMs_) {
        launchingStartMs_ = nowMs;
        uint32_t titleHash = 2166136261u;
        for (char ch : launching_.name) {
            titleHash = (titleHash ^ static_cast<uint8_t>(ch)) * 16777619u;
        }
        launchingSeed_ = static_cast<size_t>(nowMs ^ titleHash);
    }
    uint64_t elapsedMs = nowMs >= launchingStartMs_ ? (nowMs - launchingStartMs_) : 0;
    size_t tipIndex = (launchingSeed_ + (elapsedMs / 7000)) % kTipCount;
    if (!settings_.loftEnabled && kTips[tipIndex] == Str::TipVisitLoft) tipIndex = (tipIndex + 1) % kTipCount;
    drawCentered(c, fonts_.regular, tr(kTips[tipIndex]), 900, 22, kDim);
    if (canEnterQueueLoft()) drawHints(c, {{kIconCross, tr(Str::WaitInLoft)}, {kIconCircle, tr(Str::Cancel)}});
    else drawHints(c, {{kIconCircle, tr(Str::Cancel)}});
}

void AppUi::drawError(Canvas& c) {
    drawBackground(c);
    int panelW = errorUrl_.empty() ? 1040 : 1300;
    int maxTextW = errorUrl_.empty() ? (panelW - 112) : (panelW - 460);
    auto lines = fonts_.regular.wrap(error_, 26, maxTextW, 8);
    int h = 132 + static_cast<int>(lines.size()) * 38 + 56;
    if (!errorUrl_.empty() && h < 460) h = 460;
    Rect panel{(kW - panelW) / 2, (kH - h) / 2 - 40, panelW, h};
    c.fillRect(panel, kPanel, 24);
    fonts_.bold.draw(c, tr(Str::ErrorTitle), panel.x + 56, panel.y + 52, 44, kWhite);
    int y = panel.y + 132;
    for (const auto& line : lines) {
        fonts_.regular.draw(c, line, panel.x + 56, y, 26, kGray);
        y += 38;
    }
    if (!errorUrl_.empty()) {
        y += 16;
        for (const auto& line : fonts_.regular.wrap(tr(Str::ScanQrToResolve), 24, maxTextW, 4)) {
            fonts_.regular.draw(c, line, panel.x + 56, y, 24, rgba(220, 220, 255));
            y += 34;
        }
        drawQr(c, errorUrl_, panel.x + panel.w - 56, panel.y + 56, 320, qrcodegen_Ecc_LOW);
    }
    if (!errorGame_.titleId.empty() || !errorGame_.productId.empty()) {
        bool free = (isFreeGameLocked(errorGame_) || errorGame_.freeInStore) && !errorGame_.playable;
        const char* acceptLabel = free ? tr(Str::ClaimFree) : tr(Str::TryAgain);
        drawHints(c, {{kIconCross, acceptLabel}, {kIconTriangle, tr(Str::ReportProblem)}, {kIconCircle, tr(Str::Back)}});
    }
    else if (regionRefused_)
        drawHints(c, {{kIconCross, tr(Str::TryAgain)}, {kIconSquare, tr(Str::TryOtherCountry)},
                      {kIconOptions, tr(Str::Settings)}, {kIconTriangle, tr(Str::ReportProblem)},
                      {kIconTouchpad, tr(Str::HoldSignOut)}});
    else if (!rows_.empty() || !owned_.empty())
        drawHints(c, {{kIconCross, tr(Str::TryAgain)}, {kIconSquare, tr(Str::OfflineMode)},
                      {kIconTriangle, tr(Str::ReportProblem)}, {kIconTouchpad, tr(Str::HoldSignOut)}});
    else
        drawHints(c, {{kIconCross, tr(Str::TryAgain)}, {kIconTriangle, tr(Str::ReportProblem)},
                      {kIconTouchpad, tr(Str::HoldSignOut)}});
}

void AppUi::drawReport(Canvas& c) {
    // A panel over the screen: the heading and what the QR code does on the
    // left, the code on the right (dense: about 1.8 KB, so large).
    c.fillRect({0, 0, kW, kH}, rgba(0, 0, 0, 170));
    constexpr int kPanelW = 1500, kPanelH = 720;
    Rect panel{(kW - kPanelW) / 2, (kH - kPanelH) / 2 - 30, kPanelW, kPanelH};
    c.fillRect({panel.x + 8, panel.y + 12, panel.w, panel.h}, rgba(0, 0, 0, 120), 26);
    c.fillRect(panel, kPanel, 24);
    c.strokeRect(panel, rgba(255, 255, 255, 50), 2, 24);
    Rect qr = drawQr(c, reportUrl_, panel.x + panel.w - 48, panel.y + 48, 600, qrcodegen_Ecc_LOW);
    int textW = (qr.w ? qr.x : panel.x + panel.w) - panel.x - 112;
    int y = panel.y + 56;
    for (const auto& line : fonts_.bold.wrap(reportHeading_, 40, textW, 3)) {
        fonts_.bold.draw(c, line, panel.x + 56, y, 40, kWhite);
        y += 54;
    }
    y += 24;
    for (Str s : {Str::ReportScan, Str::ReportIncludes}) {
        for (const auto& line : fonts_.regular.wrap(tr(s), 26, textW, 4)) {
            fonts_.regular.draw(c, line, panel.x + 56, y, 26, kGray);
            y += 38;
        }
        y += 20;
    }
    if (!reportDetail_.empty()) {
        y += 8;
        for (const auto& line : fonts_.regular.wrap(reportDetail_, 22, textW, 3)) {
            fonts_.regular.draw(c, line, panel.x + 56, y, 22, kWhite);
            y += 32;
        }
    }

    // Touch-only visual buttons (Android touchscreen)
    if (platform::hasTouchscreen()) {
        Rect closeBtn{panel.x + panel.w - 64, panel.y + 16, 48, 48};
        c.fillRect(closeBtn, rgba(255, 255, 255, 30), 12);
        int cw = fonts_.bold.measure("✕", 24);
        fonts_.bold.draw(c, "✕", closeBtn.x + (closeBtn.w - cw) / 2, fonts_.bold.centeredY(closeBtn.y, closeBtn.h, 24), 24, kWhite);

        Rect backBtn{panel.x + 56, panel.y + panel.h - 80, 220, 54};
        c.fillRect(backBtn, rgba(60, 60, 60, 220), 14);
        c.strokeRect(backBtn, rgba(255, 255, 255, 50), 1, 14);
        int bw = fonts_.semibold.measure(tr(Str::Back), 22);
        fonts_.semibold.draw(c, tr(Str::Back), backBtn.x + (backBtn.w - bw) / 2,
                             fonts_.semibold.centeredY(backBtn.y, backBtn.h, 22), 22, kWhite);

        Rect urlBtn{backBtn.x + backBtn.w + 20, backBtn.y, 340, 54};
        c.fillRect(urlBtn, rgba(16, 124, 65, 220), 14);
        c.strokeRect(urlBtn, rgba(30, 180, 90, 200), 1, 14);
        int uw = fonts_.semibold.measure(tr(Str::OpenInBrowser), 22);
        fonts_.semibold.draw(c, tr(Str::OpenInBrowser), urlBtn.x + (urlBtn.w - uw) / 2,
                             fonts_.semibold.centeredY(urlBtn.y, urlBtn.h, 22), 22, kWhite);
    }

    c.fillRect({0, kH - 80, kW, 80}, kBg);
    if (caps_.openUrl)  // a desktop: Cross opens the form in the browser
        drawHints(c, {{kIconCross, tr(Str::OpenInBrowser)}, {kIconCircle, tr(Str::Back)}});
    else
        drawHints(c, {{kIconCircle, tr(Str::Back)}});
}

void AppUi::drawCountryPicker(Canvas& c) {
    // Over the refused sign-in: the warning, then the countries.
    constexpr int kPanelW = 1100, kItemH = 58;
    auto warning = fonts_.regular.wrap(tr(Str::LoginCountryWarning), 26, kPanelW - 112, 6);
    int n = 1 + static_cast<int>(std::size(kLoginCountries));
    int listY = 124 + static_cast<int>(warning.size()) * 36 + 24;
    Rect panel = drawModal(c, kPanelW, listY + n * kItemH + 40, tr(Str::TryOtherCountry));
    int y = panel.y + 124;
    for (const auto& line : warning) {
        fonts_.regular.draw(c, line, panel.x + 56, y, 26, kGray);
        y += 36;
    }
    int sel = settingSelected(8);
    for (int i = 0; i < n; ++i) {
        Rect item{panel.x + 48, panel.y + listY + i * kItemH, panel.w - 96, kItemH};
        bool on = i == countryIndex_;
        if (on) c.fillRect(item, kWhite, 12);
        std::string label = i ? loginCountryName(kLoginCountries[i - 1]) : loginCountryOffText();
        fonts_.semibold.draw(c, label, item.x + 24, fonts_.semibold.centeredY(item.y, item.h, 26), 26,
                             on ? kBg : (i == sel ? kWhite : kGray));
        if (i == sel) {  // a check mark on the current choice
            float cx = static_cast<float>(item.x + item.w - 36), cy = static_cast<float>(item.y + item.h / 2);
            c.line(cx - 10, cy, cx - 3, cy + 7, 3, on ? kBg : kGreen);
            c.line(cx - 3, cy + 7, cx + 10, cy - 7, 3, on ? kBg : kGreen);
        }
    }
}

void AppUi::drawQuitPrompt(Canvas& c) {
    // As the update pop-up: the question, then Close and Cancel as buttons.
    constexpr int kButtonW = 300, kButtonH = 72, kPanelW = 2 * kButtonW + 24 + 112, kPanelH = 250;
    Rect panel = drawModal(c, kPanelW, kPanelH, tr(Str::QuitTitle));
    const char* labels[2] = {tr(Str::QuitConfirm), tr(Str::Cancel)};
    for (int i = 0; i < 2; ++i) {
        Rect b{panel.x + 56 + i * (kButtonW + 24), panel.y + panel.h - kButtonH - 44, kButtonW, kButtonH};
        bool on = i == promptFocus_;
        c.fillRect(b, on ? kWhite : rgba(255, 255, 255, 30), 14);
        int tw = fonts_.semibold.measure(labels[i], 28);
        fonts_.semibold.draw(c, labels[i], b.x + (b.w - tw) / 2, fonts_.semibold.centeredY(b.y, b.h, 28), 28,
                             on ? kBg : kWhite);
    }
    c.fillRect({0, kH - 80, kW, 80}, kBg);  // its own hints over drawModal's
    drawHints(c, {{kIconCross, tr(Str::Select)}, {kIconCircle, tr(Str::Cancel)}});
}

void AppUi::drawUpdatePrompt(Canvas& c) {
    c.fillRect({0, 0, kW, kH}, rgba(0, 0, 0, 160));
    constexpr int kPanelW = 960, kPanelH = 340, kButtonW = 260, kButtonH = 72;
    Rect panel{(kW - kPanelW) / 2, (kH - kPanelH) / 2 - 40, kPanelW, kPanelH};
    c.fillRect({panel.x + 8, panel.y + 12, panel.w, panel.h}, rgba(0, 0, 0, 120), 26);  // shadow
    c.fillRect(panel, kPanel, 24);
    c.strokeRect(panel, rgba(255, 255, 255, 50), 2, 24);
    fonts_.bold.draw(c, trf(Str::UpdateAvailable, updateAvailable_), panel.x + 56, panel.y + 48, 44, kWhite);
    auto lines = fonts_.regular.wrap(tr(Str::UpdatePrompt), 26, kPanelW - 112, 2);
    for (size_t i = 0; i < lines.size(); ++i)
        fonts_.regular.draw(c, lines[i], panel.x + 56, panel.y + 124 + static_cast<int>(i) * 36, 26, kGray);

    // 3 buttons: Update now (0), What's new (1), Not now (2)
    const char* labels[3] = {tr(Str::UpdateNow), tr(Str::WhatsNew), tr(Str::NotNow)};
    constexpr int kGap = (kPanelW - 112 - 3 * kButtonW) / 2;
    for (int i = 0; i < 3; ++i) {
        Rect b{panel.x + 56 + i * (kButtonW + kGap), panel.y + panel.h - kButtonH - 44, kButtonW, kButtonH};
        bool on = i == promptFocus_;
        c.fillRect(b, on ? kWhite : rgba(255, 255, 255, 30), 14);
        int tw = fonts_.semibold.measure(labels[i], 24);
        fonts_.semibold.draw(c, labels[i], b.x + (b.w - tw) / 2, fonts_.semibold.centeredY(b.y, b.h, 24), 24,
                             on ? kBg : kWhite);
    }
    c.fillRect({0, kH - 80, kW, 80}, kBg);  // the home screen's hints, under the pop-up's
    drawPads(c);
    drawHints(c, {
        {kIconCross, tr(Str::Select)},
        {kIconSquare, tr(Str::WhatsNew)},
        {kIconCircle, tr(Str::NotNow)}
    });
}

void AppUi::formatUpdateNotes() {
    updateNotesLines_.clear();
    std::string lang = languageCode(language());
    updateNotesLang_ = lang + "#" + std::to_string(settings_.uiScale);
    std::string raw = xc::app::filterReleaseNotes(updateNotes_, lang);
    if (raw.empty()) raw = updateNotes_;
    if (raw.empty()) raw = "No release notes provided.";

    constexpr int kModalW = 1200, kModalH = 740;
    int textW = kModalW - 128 - 28;
    int textH = kModalH - 175;

    size_t pos = 0;
    while (pos < raw.size()) {
        size_t next = raw.find('\n', pos);
        std::string rawLine = raw.substr(pos, next == std::string::npos ? std::string::npos : next - pos);
        if (!rawLine.empty() && rawLine.back() == '\r') rawLine.pop_back();

        if (rawLine.rfind("### ", 0) == 0) {
            std::string sub = rawLine.substr(4);
            auto wrapped = fonts_.semibold.wrap(sub, 22, textW, 4);
            for (const auto& w : wrapped) updateNotesLines_.push_back({w, false, true, false, false});
        } else if (rawLine.rfind("## ", 0) == 0) {
            std::string hdr = rawLine.substr(3);
            auto wrapped = fonts_.bold.wrap(hdr, 26, textW, 4);
            for (const auto& w : wrapped) updateNotesLines_.push_back({w, true, false, false, false});
        } else if (rawLine.rfind("# ", 0) == 0) {
            std::string hdr = rawLine.substr(2);
            auto wrapped = fonts_.bold.wrap(hdr, 28, textW, 4);
            for (const auto& w : wrapped) updateNotesLines_.push_back({w, true, false, false, false});
        } else if (rawLine.rfind("- ", 0) == 0 || rawLine.rfind("* ", 0) == 0) {
            std::string bullet = "•  " + rawLine.substr(2);
            auto wrapped = fonts_.regular.wrap(bullet, 22, textW, 6);
            for (size_t wi = 0; wi < wrapped.size(); ++wi) {
                updateNotesLines_.push_back({wrapped[wi], false, false, wi == 0, wi > 0});
            }
        } else if (!rawLine.empty()) {
            auto wrapped = fonts_.regular.wrap(rawLine, 22, textW, 8);
            for (const auto& w : wrapped) updateNotesLines_.push_back({w, false, false, false, false});
        } else {
            updateNotesLines_.push_back({"", false, false, false, false});
        }

        if (next == std::string::npos) break;
        pos = next + 1;
    }

    const int kLineH = fonts_.scaleMetric(32);
    int visibleLines = textH / kLineH;
    int totalLines = static_cast<int>(updateNotesLines_.size());
    updateNotesMaxScroll_ = std::max(0, totalLines - visibleLines);
    updateNotesScroll_ = std::clamp(updateNotesScroll_, 0, updateNotesMaxScroll_);
}

void AppUi::drawUpdateNotesModal(Canvas& c) {
    std::string currentLang = std::string(languageCode(language())) + "#" + std::to_string(settings_.uiScale);
    if (updateNotesLines_.empty() || updateNotesLang_ != currentLang) {
        formatUpdateNotes();
    }

    std::string title = tr(Str::WhatsNewTitle);
    if (!updateAvailable_.empty()) {
        title += " - " + updateAvailable_;
    }
    constexpr int kModalW = 1200, kModalH = 740;
    Rect panel = drawModal(c, kModalW, kModalH, title);

    int textX = panel.x + 64;
    int textY = panel.y + 115;
    int textH = panel.h - 175;

    const int kLineH = fonts_.scaleMetric(32);
    int visibleLines = textH / kLineH;
    int totalLines = static_cast<int>(updateNotesLines_.size());
    updateNotesScroll_ = std::clamp(updateNotesScroll_, 0, updateNotesMaxScroll_);

    c.fillRect({panel.x + 44, textY - 12, panel.w - 88, textH + 24}, rgba(18, 18, 18, 220), 12);
    c.strokeRect({panel.x + 44, textY - 12, panel.w - 88, textH + 24}, rgba(255, 255, 255, 25), 1, 12);

    int curY = textY;
    int endIdx = std::min(totalLines, updateNotesScroll_ + visibleLines);
    for (int i = updateNotesScroll_; i < endIdx; ++i) {
        const auto& fl = updateNotesLines_[static_cast<size_t>(i)];
        if (!fl.text.empty()) {
            if (fl.isHeader) {
                fonts_.bold.draw(c, fl.text, textX, curY, 26, kWhite);
            } else if (fl.isSubHeader) {
                fonts_.semibold.draw(c, fl.text, textX, curY, 22, rgba(120, 220, 120));
            } else if (fl.isBullet) {
                fonts_.regular.draw(c, fl.text, textX + 6, curY, 22, rgba(235, 235, 235));
            } else if (fl.isBulletContinuation) {
                fonts_.regular.draw(c, fl.text, textX + 28, curY, 22, rgba(235, 235, 235));
            } else {
                fonts_.regular.draw(c, fl.text, textX, curY, 22, kGray);
            }
        }
        curY += kLineH;
    }

    if (totalLines > visibleLines) {
        int barTrackX = panel.x + panel.w - 60;
        int barTrackY = textY - 4;
        int barTrackH = textH + 8;
        c.fillRect({barTrackX, barTrackY, 6, barTrackH}, rgba(255, 255, 255, 30), 3);
        float ratio = static_cast<float>(visibleLines) / totalLines;
        int thumbH = std::max(32, static_cast<int>(barTrackH * ratio));
        float scrollPct = updateNotesMaxScroll_ > 0 ? static_cast<float>(updateNotesScroll_) / updateNotesMaxScroll_ : 0.0f;
        int thumbY = barTrackY + static_cast<int>((barTrackH - thumbH) * scrollPct);
        c.fillRect({barTrackX, thumbY, 6, thumbH}, kWhite, 3);
    }

    c.fillRect({0, kH - 80, kW, 80}, kBg);
    drawPads(c);
    drawHints(c, {
        {kIconCircle, tr(Str::Back)}
    });
}

void AppUi::drawAchievementsModal(Canvas& c, uint64_t nowMs) {
    Rect panel = drawModal(c, 1180, 720, tr(Str::Achievements));

    auto it = achievements_.find(detail_.xboxTitleId);
    if (it == achievements_.end()) {
        drawSpinner(c, static_cast<float>(panel.x + panel.w / 2), static_cast<float>(panel.y + panel.h / 2), 24.0f, nowMs);
        animating_ = true;
        c.fillRect({0, kH - 80, kW, 80}, kBg);
        drawHints(c, {{kIconCircle, tr(Str::Back)}});
        return;
    }

    const auto& ach = it->second;
    if (ach.totalCount == 0) {
        std::string emptyStr = tr(Str::NoAchievements);
        int tw = fonts_.regular.measure(emptyStr, 28);
        fonts_.regular.draw(c, emptyStr, panel.x + (panel.w - tw) / 2, panel.y + panel.h / 2, 28, kDim);
        c.fillRect({0, kH - 80, kW, 80}, kBg);
        drawHints(c, {{kIconCircle, tr(Str::Back)}});
        return;
    }

    std::string summary = std::to_string(ach.unlockedCount) + " / " + std::to_string(ach.totalCount) +
                          " (" + std::to_string(ach.unlockedGamerscore) + " / " + std::to_string(ach.totalGamerscore) + " G)";
    int sw = fonts_.semibold.measure(summary, 24);
    fonts_.semibold.draw(c, summary, panel.x + panel.w - 56 - sw, panel.y + 56, 24, kWhite);

    int barX = panel.x + 56;
    int barY = panel.y + 104;
    int barW = panel.w - 112;
    int barH = 10;
    c.fillRect({barX, barY, barW, barH}, rgba(255, 255, 255, 30), 5);
    if (ach.totalCount > 0 && ach.unlockedCount > 0) {
        int fillW = std::clamp(static_cast<int>(barW * static_cast<float>(ach.unlockedCount) / ach.totalCount), 10, barW);
        c.fillRect({barX, barY, fillW, barH}, kGreen, 5);
    }

    constexpr int kRowH = 80;
    constexpr int kGap = 8;
    constexpr int kVisibleCount = 5;
    int y = barY + 22;

    int total = static_cast<int>(ach.items.size());
    int startIdx = std::clamp(achScroll_, 0, std::max(0, total - kVisibleCount));

    for (int i = startIdx; i < total && i < startIdx + kVisibleCount; ++i) {
        const auto& item = ach.items[i];
        Rect r{panel.x + 56, y, panel.w - 112, kRowH};
        c.fillRect(r, rgba(255, 255, 255, 14), 14);

        float cx = static_cast<float>(r.x + 36), cy = static_cast<float>(r.y + r.h / 2);
        if (item.unlocked) {
            c.fillCircle(cx, cy, 18.0f, kGreen);
            c.line(cx - 7, cy, cx - 2, cy + 6, 3.0f, kWhite);
            c.line(cx - 2, cy + 6, cx + 9, cy - 6, 3.0f, kWhite);
        } else {
            c.fillCircle(cx, cy, 18.0f, rgba(255, 255, 255, 20));
            c.strokeCircle(cx, cy - 3.0f, 4.0f, 2.0f, kDim);
            c.fillRect({static_cast<int>(cx) - 6, static_cast<int>(cy) - 2, 12, 10}, kDim, 2);
        }

        int textX = r.x + 72;
        int maxTextW = r.w - 200;
        const int nameY = settings_.uiScale > 0 ? (r.y + 11) : (r.y + 14);
        const int descY = settings_.uiScale > 0 ? (r.y + 46) : (r.y + 44);
        if (item.unlocked) {
            fonts_.semibold.drawTruncated(c, item.name, textX, nameY, 24, maxTextW, kWhite);
            std::string desc = fonts_.regular.fit(item.description, 20, maxTextW);
            fonts_.regular.draw(c, desc, textX, descY, 20, kGray);
        } else if (item.isSecret) {
            fonts_.semibold.drawTruncated(c, tr(Str::SecretAchievement), textX, nameY, 24, maxTextW, kDim);
            fonts_.regular.drawTruncated(c, tr(Str::AchievementLocked), textX, descY, 20, maxTextW, rgba(255, 255, 255, 90));
        } else {
            fonts_.semibold.drawTruncated(c, item.name, textX, nameY, 24, maxTextW, rgba(230, 230, 230));
            std::string desc = item.lockedDescription.empty() ? item.description : item.lockedDescription;
            desc = fonts_.regular.fit(desc, 20, maxTextW);
            fonts_.regular.draw(c, desc, textX, descY, 20, kDim);
        }

        std::string score = std::to_string(item.gamerscore) + " G";
        int scw = fonts_.semibold.measure(score, 22);
        Color scCol = item.unlocked ? rgba(110, 225, 120) : kDim;
        fonts_.semibold.draw(c, score, r.x + r.w - 28 - scw, fonts_.semibold.centeredY(r.y, r.h, 22), 22, scCol);

        y += kRowH + kGap;
    }

    if (total > kVisibleCount) {
        int trackH = kVisibleCount * (kRowH + kGap) - kGap;
        int trackY = barY + 22;
        int trackX = panel.x + panel.w - 40;
        c.fillRect({trackX, trackY, 4, trackH}, rgba(255, 255, 255, 20), 2);
        int thumbH = std::max(20, trackH * kVisibleCount / total);
        int thumbY = trackY + (trackH - thumbH) * startIdx / (total - kVisibleCount);
        c.fillRect({trackX, thumbY, 4, thumbH}, rgba(255, 255, 255, 120), 2);
    }

    c.fillRect({0, kH - 80, kW, 80}, kBg);
    drawHints(c, {{kIconCircle, tr(Str::Back)}});
}

void AppUi::drawLoftBackgroundProgress(Canvas& c, uint64_t nowMs) {
    if (!loading_ && !trophySyncing_) return;

    constexpr int x = 32;
    constexpr int w = 420;
    int y = 88;
    auto draw = [&](const std::string& label, size_t done, size_t total) {
        c.fillRect({x, y, w, 54}, rgba(15, 23, 42, 238), 10);
        drawProgressBar(c, x + 12, y + 8, w - 24, nowMs, label, done, total);
        y += 62;
    };
    if (loading_) draw(libraryProgressLabel(), loadingDone_, loadingTotal_);
    if (trophySyncing_) draw(trophySyncLabel_, trophySyncDone_, trophySyncTotal_);
}

void AppUi::render(Canvas& c, uint64_t nowMs) {
    std::lock_guard<std::mutex> lock(mutex_);
    hintRects_.clear();
    float dt = lastRender_ ? std::min(0.1f, (nowMs - lastRender_) / 1000.0f) : 0.0f;
    lastRender_ = nowMs;
    animating_ = rowY_.step(dt);
    for (auto& a : rowScroll_) animating_ |= a.step(dt);
    animating_ |= gridScroll_.step(dt);
    animating_ |= resultScroll_.step(dt);
    dirty_ = false;
    const bool clip43 = compact43_ && !(screen_ == Screen::Loft && loft_ && loft_->isFullFrameMinigame());
    if (clip43) c.setClip({240, 0, 1440, 1080});
    switch (screen_) {
        case Screen::Splash: drawSplash(c, nowMs); break;
        case Screen::SignIn: drawSignIn(c, nowMs); break;
        case Screen::Home: drawHome(c, nowMs); break;
        case Screen::Details:
            drawDetails(c, nowMs);
            if (gameSettingsOpen_) drawGameSettings(c);
            if (achievementsOpen_) drawAchievementsModal(c, nowMs);
            break;
        case Screen::Launching: drawLaunching(c, nowMs); break;
        case Screen::Error: drawError(c); break;
        case Screen::Settings: drawSettings(c); break;
        case Screen::Updating: drawUpdating(c, nowMs); break;
        case Screen::Loft:
            if (loft_) {
                loft_->update(nowMs);
                if (loft_->showsHomeOnTv() && (!lastLoftTvFrame_ || nowMs - lastLoftTvFrame_ >= 1000)) {
                    Canvas preview(kW, kH, kBg, 8);
                    drawHome(preview, nowMs);
                    hintRects_.clear();
                    Image frame;
                    frame.w = preview.bufferWidth();
                    frame.h = preview.bufferHeight();
                    frame.opaque = true;
                    frame.px.assign(preview.data(), preview.data() + frame.w * frame.h);
                    loft_->setTvFrame(std::move(frame));
                    lastLoftTvFrame_ = nowMs;
                }
                loft_->render(c, nowMs);
                drawLoftBackgroundProgress(c, nowMs);
                if (loftDuringLaunch_) {
                    using Mode = loft::LoftScreen::Mode;
                    const auto mode = loft_->mode();
                    const bool minigame = mode == Mode::UnoGame || mode == Mode::PokerGame ||
                                          mode == Mode::KartGame || mode == Mode::TcgGame;
                    const int x = minigame ? kW - 552 : kW / 2 - 260;
                    const int y = minigame ? 132 : 16;
                    c.fillRect({x, y, 520, 44}, rgba(15, 23, 42, 240), 12);
                    const int textW = std::min(488, fonts_.semibold.measure(status_, 19));
                    fonts_.semibold.drawTruncated(c, status_, x + (520 - textW) / 2,
                                                  fonts_.semibold.centeredY(y, 44, 19), 19, 488, kWhite);
                }
            }
            break;
        case Screen::Streaming: break;
    }
    if (screen_ == Screen::Home && updatePrompt_) {
        if (showingUpdateNotes_) drawUpdateNotesModal(c);
        else drawUpdatePrompt(c);
    }
    if (screen_ == Screen::Home && quitPrompt_) drawQuitPrompt(c);
    if (screen_ == Screen::Error && countryPickerOpen_) drawCountryPicker(c);
    if (reportOpen_) drawReport(c);
    if ((screen_ == Screen::Home && !updatePrompt_) || screen_ == Screen::Error) drawSignOutHold(c, nowMs);
    if (!toast_.empty()) animating_ = true;  // to expire it
    if (platform::toastsEnabled()) {
        // platform::notify() on a desktop: over everything, under the top bar's right side.
        toastsDrawn_ = platform::toasts().version(nowMs);
        drawToasts(c, fonts_, platform::toasts().visible(nowMs), kW - kMargin, 132);
    }
    if (mouseCursorVisible_ && nowMs >= mouseCursorVisibleUntil_) {
        mouseCursorVisible_ = false;
    }
    if (!hardwareCursor_ && mouseCursorVisible_ && screen_ != Screen::Streaming && screen_ != Screen::Splash) {
        drawMouseCursor(c, mouseCursorX_, mouseCursorY_);
    }
    if (queuedLoftFadeStart_ != 0) {
        const uint64_t elapsed = nowMs > queuedLoftFadeStart_ ? nowMs - queuedLoftFadeStart_ : 0;
        const int alpha = static_cast<int>(255 * std::min(elapsed, kQueuedLoftFadeMs) / kQueuedLoftFadeMs);
        c.fillRect({0, 0, c.width(), c.height()}, rgba(0, 0, 0, alpha));
    }
    if (clip43) c.resetClip();
}

namespace {
// Game-style arrowhead (tip at 0,0, no tail), rasterised once with 4x4 supersampling.
// The outline follows the distance to the edges, which also rounds the corners.
constexpr int kCurW = 44, kCurH = 56;  // mask size at Extra large text size
// The arrowhead as sharp corners, and the radius of the arc that replaces each one. The outline is
// drawn inward from this shape, so each radius must exceed kBorder for the white fill to round too.
struct CurPt {
    float x, y;
};
constexpr CurPt kCurCorners[] = {{0.f, 0.f}, {44.f, 40.2f}, {17.9f, 39.4f}, {0.f, 59.5f}};
constexpr float kCurRadius[] = {5.5f, 5.5f, 4.f, 5.5f};
constexpr float kBorder = 2.4f;

// Outline with circular corners, moved so the rounded tip sits at 0,0.
const std::vector<CurPt>& curPoly() {
    static const std::vector<CurPt> poly = [] {
        constexpr int n = 4, steps = 12;
        constexpr float kPi = 3.14159265f;
        std::vector<CurPt> out;
        for (int i = 0; i < n; ++i) {
            const CurPt v = kCurCorners[i], p = kCurCorners[(i + n - 1) % n], q = kCurCorners[(i + 1) % n];
            const float lp = std::hypot(p.x - v.x, p.y - v.y), lq = std::hypot(q.x - v.x, q.y - v.y);
            const CurPt a = {(p.x - v.x) / lp, (p.y - v.y) / lp}, b = {(q.x - v.x) / lq, (q.y - v.y) / lq};
            const float half = 0.5f * std::acos(a.x * b.x + a.y * b.y);
            const float r = kCurRadius[i], t = r / std::tan(half);  // corner to tangent point
            const float bl = std::hypot(a.x + b.x, a.y + b.y), d = r / std::sin(half);
            const CurPt o = {v.x + (a.x + b.x) / bl * d, v.y + (a.y + b.y) / bl * d};  // arc centre
            const float from = std::atan2(v.y + a.y * t - o.y, v.x + a.x * t - o.x);
            const float sweep =
                std::remainder(std::atan2(v.y + b.y * t - o.y, v.x + b.x * t - o.x) - from, 2 * kPi);
            for (int k = 0; k <= steps; ++k) {
                const float an = from + sweep * k / steps;
                out.push_back({o.x + r * std::cos(an), o.y + r * std::sin(an)});
            }
        }
        const CurPt tip = out[steps / 2];
        for (CurPt& c : out) c = {c.x - tip.x, c.y - tip.y};
        return out;
    }();
    return poly;
}

bool curInside(float x, float y) {
    const auto& p = curPoly();
    bool in = false;
    for (size_t i = 0, j = p.size() - 1; i < p.size(); j = i++) {
        if (((p[i].y > y) != (p[j].y > y)) && (x < (p[j].x - p[i].x) * (y - p[i].y) / (p[j].y - p[i].y) + p[i].x)) in = !in;
    }
    return in;
}

float curEdgeDist(float x, float y) {
    const auto& p = curPoly();
    float best = 1e9f;
    for (size_t i = 0, j = p.size() - 1; i < p.size(); j = i++) {
        const float ax = p[j].x, ay = p[j].y, dx = p[i].x - ax, dy = p[i].y - ay;
        const float len2 = dx * dx + dy * dy;
        const float t = len2 > 0.f ? std::clamp(((x - ax) * dx + (y - ay) * dy) / len2, 0.f, 1.f) : 0.f;
        best = std::min(best, std::hypot(x - (ax + t * dx), y - (ay + t * dy)));
    }
    return best;
}
}  // namespace

namespace {
struct CursorMasks {
    int w = 0, h = 0, margin = 0;  // the tip is at (margin, margin)
    std::vector<uint8_t> outline, fill;
};

CursorMasks rasteriseCursor(float scale) {
    CursorMasks m;
    m.margin = static_cast<int>(std::ceil(4.f * scale));
    m.w = static_cast<int>(std::ceil((kCurW + 4) * scale));
    m.h = static_cast<int>(std::ceil((kCurH + 4) * scale));
    m.outline.assign(m.w * m.h, 0);
    m.fill.assign(m.w * m.h, 0);
    constexpr int SS = 4;
    for (int y = 0; y < m.h; ++y) {
        for (int x = 0; x < m.w; ++x) {
            int outer = 0, inner = 0;
            for (int sy = 0; sy < SS; ++sy) {
                for (int sx = 0; sx < SS; ++sx) {
                    // Sample in unscaled cursor units.
                    const float px = (x + (sx + 0.5f) / SS - m.margin) / scale;
                    const float py = (y + (sy + 0.5f) / SS - m.margin) / scale;
                    if (!curInside(px, py)) continue;
                    ++outer;
                    if (curEdgeDist(px, py) >= kBorder) ++inner;
                }
            }
            m.outline[y * m.w + x] = static_cast<uint8_t>(255 * outer / (SS * SS));
            m.fill[y * m.w + x] = static_cast<uint8_t>(255 * inner / (SS * SS));
        }
    }
    return m;
}

// The cursor follows the text size setting; the polygon above is the Extra large size.
float cursorTextScale(int uiScale) { return app::uiScaleFactor(uiScale) / app::uiScaleFactor(2); }
}  // namespace

void AppUi::drawMouseCursor(Canvas& c, float cursorX, float cursorY) {
    static float s_scale = 0.f;
    static CursorMasks s_m;
    const float scale = cursorTextScale(settings_.uiScale);
    if (s_scale != scale) {
        s_scale = scale;
        s_m = rasteriseCursor(scale);
    }
    const int ix = static_cast<int>(std::round(cursorX)) - s_m.margin;
    const int iy = static_cast<int>(std::round(cursorY)) - s_m.margin;
    c.drawMask(s_m.outline.data(), s_m.w, s_m.h, s_m.w, ix + 3, iy + 3, rgba(0, 0, 0, 70));  // soft shadow
    c.drawMask(s_m.outline.data(), s_m.w, s_m.h, s_m.w, ix, iy, rgba(0, 0, 0, 240));
    c.drawMask(s_m.fill.data(), s_m.w, s_m.h, s_m.w, ix, iy, rgba(255, 255, 255, 255));
}

CursorImage AppUi::cursorImage(float pixelsPerUnit) {
    std::lock_guard<std::mutex> lock(mutex_);
    const float scale = cursorTextScale(settings_.uiScale) * pixelsPerUnit;
    const CursorMasks m = rasteriseCursor(scale);
    CursorImage img{m.w, m.h, m.margin, std::vector<uint32_t>(m.w * m.h, 0)};
    const int shadow = static_cast<int>(std::lround(3.f * scale));
    for (int y = 0; y < m.h; ++y) {
        for (int x = 0; x < m.w; ++x) {
            const int sx = x - shadow, sy = y - shadow;
            const float sh = sx >= 0 && sy >= 0 ? m.outline[sy * m.w + sx] / 255.f * (70.f / 255.f) : 0.f;
            const float line = m.outline[y * m.w + x] / 255.f * (240.f / 255.f);
            const float fill = m.fill[y * m.w + x] / 255.f;
            const float black = line + sh * (1.f - line);
            const float alpha = fill + black * (1.f - fill);
            if (alpha <= 0.f) continue;
            const auto v = static_cast<uint8_t>(std::lround(255.f * fill / alpha));
            img.px[y * m.w + x] = rgba(v, v, v, static_cast<uint8_t>(std::lround(255.f * alpha)));
        }
    }
    return img;
}


}  // namespace xc::ui

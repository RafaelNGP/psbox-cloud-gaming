// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP
#include <cmath>
#include <cstddef>
#include <cstdint>
#include "ui/app_ui_internal.h"
#include "gfn/gfn_client.h"
#include "ui/cloud_time.h"
#include "ui/image_cache.h"
#include "ui/loft_multiplayer_compatibility.h"
#include "loft/loft_renderer.h"
#include "loft/loft_screen.h"

#include <algorithm>
#include <map>

extern const unsigned char xc_icon_kbm_png[];
extern const std::size_t xc_icon_kbm_png_size;
extern const unsigned char xc_icon_star_png[];
extern const std::size_t xc_icon_star_png_size;
extern const unsigned char xc_icon_gear_png[];
extern const std::size_t xc_icon_gear_png_size;
extern const unsigned char xc_icon_store_steam_png[];
extern const std::size_t xc_icon_store_steam_png_size;
extern const unsigned char xc_icon_store_epic_png[];
extern const std::size_t xc_icon_store_epic_png_size;
extern const unsigned char xc_icon_store_ubisoft_png[];
extern const std::size_t xc_icon_store_ubisoft_png_size;
extern const unsigned char xc_icon_store_xbox_png[];
extern const std::size_t xc_icon_store_xbox_png_size;
extern const unsigned char xc_icon_store_ea_png[];
extern const std::size_t xc_icon_store_ea_png_size;
extern const unsigned char xc_icon_store_gog_png[];
extern const std::size_t xc_icon_store_gog_png_size;
extern const unsigned char xc_icon_store_battlenet_png[];
extern const std::size_t xc_icon_store_battlenet_png_size;
extern const unsigned char xc_icon_store_gaijin_png[];
extern const std::size_t xc_icon_store_gaijin_png_size;

namespace xc::ui {

namespace {
Image scaleImageBilinear(const Image& src, int dstH);

bool embeddedStoreIconBytes(const std::string& tok, const unsigned char*& outData, std::size_t& outSize) {
    if (tok == "steam") { outData = ::xc_icon_store_steam_png; outSize = ::xc_icon_store_steam_png_size; return true; }
    if (tok == "epic") { outData = ::xc_icon_store_epic_png; outSize = ::xc_icon_store_epic_png_size; return true; }
    if (tok == "ubisoft") { outData = ::xc_icon_store_ubisoft_png; outSize = ::xc_icon_store_ubisoft_png_size; return true; }
    if (tok == "xbox") { outData = ::xc_icon_store_xbox_png; outSize = ::xc_icon_store_xbox_png_size; return true; }
    if (tok == "ea") { outData = ::xc_icon_store_ea_png; outSize = ::xc_icon_store_ea_png_size; return true; }
    if (tok == "gog") { outData = ::xc_icon_store_gog_png; outSize = ::xc_icon_store_gog_png_size; return true; }
    if (tok == "battlenet") { outData = ::xc_icon_store_battlenet_png; outSize = ::xc_icon_store_battlenet_png_size; return true; }
    if (tok == "gaijin") { outData = ::xc_icon_store_gaijin_png; outSize = ::xc_icon_store_gaijin_png_size; return true; }
    return false;
}

bool drawTintedUiIcon(Canvas& c, float cx, float cy, int sizePx, Color tint,
                      const char* relName, const unsigned char* embData, std::size_t embSize,
                      bool& loaded, Image& src, std::map<std::pair<int, uint32_t>, Image>& cache) {
    if (!loaded) {
        loaded = true;
        std::string bytes;
        const std::string base = platform::assetDir();
        const std::string candidates[] = {
            base + "/icons/" + relName,
            std::string("assets/icons/") + relName,
            std::string("../assets/icons/") + relName,
            std::string("../../assets/icons/") + relName,
        };
        for (const auto& p : candidates) {
            if (platform::readFile(p, bytes) && !bytes.empty() && decodeImage(bytes, src) && src.w > 0 && src.h > 0) {
                break;
            }
        }
        if ((src.w <= 0 || src.h <= 0) && embData && embSize > 1) {
            bytes.assign(reinterpret_cast<const char*>(embData), embSize - 1);
            decodeImage(bytes, src);
        }
    }
    if (src.w <= 0 || src.h <= 0 || src.px.empty() || sizePx <= 0) return false;
    const auto key = std::make_pair(sizePx, static_cast<uint32_t>(tint));
    auto it = cache.find(key);
    if (it == cache.end()) {
        if (cache.size() >= 24) cache.clear();
        Image scaled = scaleImageBilinear(src, sizePx);
        const uint32_t cr = tint & 0xFFu;
        const uint32_t cg = (tint >> 8) & 0xFFu;
        const uint32_t cb = (tint >> 16) & 0xFFu;
        const uint32_t ca = (tint >> 24) & 0xFFu;
        for (auto& p : scaled.px) {
            const uint32_t pr = p & 0xFFu;
            const uint32_t pg = (p >> 8) & 0xFFu;
            const uint32_t pb = (p >> 16) & 0xFFu;
            const uint32_t pa = (p >> 24) & 0xFFu;
            if (pa == 0) continue;
            const uint32_t or_ = (pr * cr) / 255u;
            const uint32_t og = (pg * cg) / 255u;
            const uint32_t ob = (pb * cb) / 255u;
            const uint32_t oa = (pa * ca) / 255u;
            p = rgba(static_cast<uint8_t>(or_), static_cast<uint8_t>(og), static_cast<uint8_t>(ob), static_cast<uint8_t>(oa));
        }
        it = cache.emplace(key, std::move(scaled)).first;
    }
    c.drawImage(it->second,
                static_cast<int>(std::lround(cx - it->second.w * 0.5f)),
                static_cast<int>(std::lround(cy - it->second.h * 0.5f)));
    return true;
}

bool drawPixelStarIcon(Canvas& c, float cx, float cy, int sizePx, Color tint) {
    static std::mutex s_mu;
    static bool s_loaded = false;
    static Image s_src;
    static std::map<std::pair<int, uint32_t>, Image> s_cache;
    std::lock_guard<std::mutex> lock(s_mu);
    return drawTintedUiIcon(c, cx, cy, sizePx, tint, "star.png",
                            ::xc_icon_star_png, ::xc_icon_star_png_size, s_loaded, s_src, s_cache);
}

bool drawPixelGearIcon(Canvas& c, float cx, float cy, int sizePx, Color tint) {
    static std::mutex s_mu;
    static bool s_loaded = false;
    static Image s_src;
    static std::map<std::pair<int, uint32_t>, Image> s_cache;
    std::lock_guard<std::mutex> lock(s_mu);
    return drawTintedUiIcon(c, cx, cy, sizePx, tint, "gear.png",
                            ::xc_icon_gear_png, ::xc_icon_gear_png_size, s_loaded, s_src, s_cache);
}

// Localize raw UPPER_SNAKE_CASE shelf titles (e.g. ROLE_PLAYING, FIRST_PERSON_SHOOTER, FREE_TO_PLAY)
// even when coming from an older cache or after a live language change.
std::string displayRowTitle(const std::string& raw) {
    if (raw.empty()) return raw;
    bool allUpperToken = true;
    bool hasAlpha = false;
    for (unsigned char ch : raw) {
        if (ch >= 'A' && ch <= 'Z') {
            hasAlpha = true;
        } else if (ch == '_' || (ch >= '0' && ch <= '9')) {
            // valid enum char
        } else {
            allUpperToken = false;
            break;
        }
    }
    if (allUpperToken && hasAlpha) {
        std::string loc = localizeGenre(raw);
        if (!loc.empty()) return loc;
    }
    return raw;
}
}  // namespace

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
    if (screen_ == Screen::Onboarding) {
        if (dirty_ || animating_) return true;
        if (mouseCursorVisible_ && nowMs >= mouseCursorVisibleUntil_) return true;
        if (platform::toastsEnabled() && platform::toasts().version(nowMs) != toastsDrawn_) return true;
        return onboardingBg_.needsStep(nowMs);
    }
    if (dirty_ || animating_) return true;
    if (mouseCursorVisible_ && nowMs >= mouseCursorVisibleUntil_) return true;
    if (!toast_.empty() && (toastUntil_ == 0 || nowMs >= toastUntil_)) return true;
    if (screen_ == Screen::Home && searching_ && searchOnKeys_) {
        const bool caretOn = ((nowMs / kSearchCaretBlinkMs) % 2 == 0);
        if (caretOn != searchCaretVisible_) return true;
    }
    // A desktop's toast came or went (the PS5 sends system notifications).
    if (platform::toastsEnabled() && platform::toasts().version(nowMs) != toastsDrawn_) return true;
    // Spinners keep moving (about 30 fps is enough).
    bool gfnStoreBusy = false;
    if (screen_ == Screen::AccountCenter && gfnStoresModalOpen_) {
        if (accountStatus_.gfnStoreLink.active || accountStatus_.gfnStoreLink.busy) {
            gfnStoreBusy = true;
        } else {
            for (const auto& st : accountStatus_.gfnLinkedStoreDetails) {
                if (st.syncState == "SYNC_IN_PROGRESS") {
                    gfnStoreBusy = true;
                    break;
                }
            }
        }
    }
    const bool gfnBootConnecting = (screen_ == Screen::Home && isActiveMasterConnectingLocked());
    bool spinner = screen_ == Screen::Splash || screen_ == Screen::SignIn || screen_ == Screen::Launching ||
                   screen_ == Screen::Updating || gfnStoreBusy || gfnBootConnecting ||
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
    if (screen_ == Screen::Onboarding) {
        return animating_ ? 16u : onboardingBg_.recommendedIntervalMs();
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

void AppUi::drawPsboxLogo(Canvas& c, float cx, float cy, float r) {
    // Neutral PSBox emblem: dark slate rounded square with subtle cyan-blue rim
    // and stylized isometric cube + inner play chevron (distinct from Xbox sphere).
    const int s = static_cast<int>(std::lround(r * 2.0f));
    const int rad = std::max(6, static_cast<int>(std::lround(r * 0.44f)));
    Rect badge{static_cast<int>(std::lround(cx - r)), static_cast<int>(std::lround(cy - r)), s, s};
    c.fillRect(badge, rgba(22, 34, 48, 245), rad);
    c.strokeRect(badge, rgba(125, 211, 252, 165), std::max(1, static_cast<int>(std::lround(r * 0.07f))), rad);

    const float hr = r * 0.54f;
    const float stroke = std::max(1.8f, r * 0.11f);
    const Color rim = kWhite;
    const Color accent = rgba(56, 189, 248);

    // Outer hexagonal cube frame
    float vx[6], vy[6];
    for (int i = 0; i < 6; ++i) {
        float ang = (-90.0f + 60.0f * i) * 3.14159265f / 180.0f;
        vx[i] = cx + std::cos(ang) * hr;
        vy[i] = cy + std::sin(ang) * hr;
    }
    for (int i = 0; i < 6; ++i) {
        int j = (i + 1) % 6;
        c.line(vx[i], vy[i], vx[j], vy[j], stroke, rim);
    }
    // Inner cube Y-edges (subtle)
    c.line(cx, cy, vx[1], vy[1], stroke * 0.72f, rgba(125, 211, 252, 185));
    c.line(cx, cy, vx[5], vy[5], stroke * 0.72f, rgba(125, 211, 252, 185));
    c.line(cx, cy, vx[3], vy[3], stroke * 0.72f, rgba(125, 211, 252, 185));

    // Crisp center accent node
    c.fillCircle(cx, cy, r * 0.19f, accent);
    c.fillCircle(cx, cy, r * 0.08f, kWhite);
}

void AppUi::drawGfnLogo(Canvas& c, float cx, float cy, float r) {
    // Clean geometric GeForce NOW emblem in NVIDIA/GFN green (rgba(118, 185, 0)).
    const Color gfnGreen = rgba(118, 185, 0);
    const Color gfnBright = rgba(163, 230, 53);
    c.fillCircle(cx, cy, r, rgba(24, 38, 12, 240));
    const float thick = std::max(2.0f, r * 0.14f);
    c.strokeCircle(cx, cy, r * 0.92f, std::max(1.5f, r * 0.08f), rgba(118, 185, 0, 175));
    // Stylized layered open-eye spiral arcs evoking cloud streaming & GFN.
    c.strokeArc(cx, cy, r * 0.64f, thick, -2.55f, 3.85f, gfnGreen);
    c.strokeArc(cx + r * 0.04f, cy - r * 0.02f, r * 0.39f, thick * 0.88f, -1.75f, 3.45f, gfnBright);
    c.fillCircle(cx + r * 0.02f, cy, r * 0.15f, kWhite);
}

int AppUi::drawStoreBadge(Canvas& c, int rightOrLeftX, int y, int h, const std::string& storePlatform, bool alignLeft, int alpha) {
    const std::string tok = gfnStoreTokenLower(storePlatform);
    const int iconSz = std::max(20, h);
    const int bx = alignLeft ? rightOrLeftX : (rightOrLeftX - iconSz);

    // NVIDIA / F2P / GFN: crisp geometric emblem directly without any blocky box or text.
    if (tok == "f2p" || tok == "nvidia" || tok == "gfn") {
        drawGfnLogo(c, bx + iconSz * 0.5f, y + iconSz * 0.5f, iconSz * 0.46f);
        return iconSz;
    }

    // Crisp vector-rendered PNG store icon (assets/icons/store_<slug>.png), icon-only, no box, no text.
    static std::mutex s_storeIconMu;
    static std::map<std::string, Image> s_storeIcons;
    static std::map<std::pair<std::string, int>, Image> s_storeIconsScaled;
    const Image* customIconScaled = nullptr;
    {
        std::lock_guard<std::mutex> lock(s_storeIconMu);
        auto it = s_storeIcons.find(tok);
        if (it == s_storeIcons.end() && !tok.empty()) {
            Image img;
            const std::string base = platform::assetDir();
            const std::string candidates[] = {
                base + "/icons/store_" + tok + ".png",
                "assets/icons/store_" + tok + ".png",
                "../assets/icons/store_" + tok + ".png",
                "../../assets/icons/store_" + tok + ".png",
            };
            std::string bytes;
            bool loaded = false;
            for (const auto& path : candidates) {
                if (platform::readFile(path, bytes) && !bytes.empty() && decodeImage(bytes, img) && img.w > 0 && img.h > 0) {
                    loaded = true;
                    break;
                }
            }
            if (!loaded) {
                const unsigned char* embData = nullptr;
                std::size_t embSize = 0;
                if (embeddedStoreIconBytes(tok, embData, embSize) && embSize > 1) {
                    bytes.assign(reinterpret_cast<const char*>(embData), embSize - 1);
                    decodeImage(bytes, img);
                }
            }
            it = s_storeIcons.emplace(tok, std::move(img)).first;
        }
        if (it != s_storeIcons.end() && it->second.w > 0 && it->second.h > 0) {
            const auto skey = std::make_pair(tok, iconSz);
            auto sit = s_storeIconsScaled.find(skey);
            if (sit == s_storeIconsScaled.end()) {
                sit = s_storeIconsScaled.emplace(skey, scaleImageBilinear(it->second, iconSz)).first;
            }
            if (sit->second.w > 0 && sit->second.h > 0) customIconScaled = &sit->second;
        }
    }

    if (customIconScaled) {
        c.drawImage(*customIconScaled,
                    bx + (iconSz - customIconScaled->w) / 2,
                    y + (iconSz - customIconScaled->h) / 2,
                    static_cast<uint8_t>(std::clamp(alpha, 0, 255)));
        return iconSz;
    }

    // Minimal circular monogram fallback if a store has no dedicated icon.
    const char* monogram = "PC";
    if (tok == "steam") monogram = "S";
    else if (tok == "epic") monogram = "E";
    else if (tok == "ubisoft") monogram = "U";
    else if (tok == "xbox") monogram = "X";
    else if (tok == "ea") monogram = "EA";
    else if (tok == "gog") monogram = "G";
    else if (tok == "battlenet") monogram = "B";
    else if (tok == "gaijin") monogram = "GJ";
    const float r = iconSz * 0.45f;
    c.fillCircle(bx + iconSz * 0.5f, y + iconSz * 0.5f, r, rgba(28, 36, 48, (230 * alpha) / 255));
    c.strokeCircle(bx + iconSz * 0.5f, y + iconSz * 0.5f, r, 1.5f, rgba(226, 232, 240, (180 * alpha) / 255));
    const int mp = std::max(10, iconSz / 2 - 2);
    const int mw = fonts_.bold.measure(monogram, mp);
    fonts_.bold.draw(c, monogram, bx + (iconSz - mw) / 2, fonts_.bold.centeredY(y, iconSz, mp), mp, rgba(248, 250, 252, alpha));
    return iconSz;
}

int AppUi::drawProviderPill(Canvas& c, int x, int y, const GameTile& t, int height, int alpha) {
    const bool isGfn = (t.provider == provider::ProviderKind::GeForceNow);
    std::string label = isGfn ? std::string(tr(Str::GeForceNowName)) : std::string(tr(Str::XboxCloudName));
    const int fontPx = std::max(14, height - 12);
    const int tw = fonts_.semibold.measure(label, fontPx);
    const float iconR = static_cast<float>(height) * 0.34f;
    const int padL = static_cast<int>(iconR * 2.0f) + 18;
    const int pw = padL + tw + 16;
    const Color bg = isGfn ? rgba(22, 36, 12, (225 * alpha) / 255)
                           : rgba(12, 38, 18, (225 * alpha) / 255);
    const Color border = isGfn ? rgba(118, 185, 0, (175 * alpha) / 255)
                               : rgba(74, 222, 128, (150 * alpha) / 255);
    const Color fg = isGfn ? rgba(217, 249, 157, alpha)
                           : rgba(220, 252, 231, alpha);
    Rect pill{x, y, pw, height};
    c.fillRect(pill, bg, height / 2);
    c.strokeRect(pill, border, 1, height / 2);
    const float icx = static_cast<float>(x) + 10.0f + iconR;
    const float icy = static_cast<float>(y) + static_cast<float>(height) * 0.5f;
    if (isGfn) drawGfnLogo(c, icx, icy, iconR);
    else drawLogo(c, icx, icy, iconR);
    fonts_.semibold.draw(c, label, x + padL, fonts_.semibold.centeredY(y, height, fontPx), fontPx, fg);
    int totalW = pw;
    if (isGfn && !t.storePlatform.empty()) {
        totalW += 10 + drawStoreBadge(c, x + pw + 10, y, height, t.storePlatform, true, alpha);
    }
    return totalW;
}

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
    const bool hasGfnLimit = accountStatus_.gfnConnected && accountStatus_.gfnMaxSessionSeconds > 0;
    const bool showSessionRow = hasCloudTime || hasGfnLimit;
    if (!compact43_) {
        drawLogo(c, leftMargin + kLogoR, 72, kLogoR);
        int brandX = leftMargin + kLogoR * 2 + 20;
        if (showSessionRow) {
            fonts_.semibold.draw(c, tr(Str::CloudGaming), brandX, 40, kBrandPx, kWhite);
            int limitX = brandX;
            if (hasCloudTime) {
                drawCloudTime(c, limitX, 72);
                std::string est;
                if (freeTierSessionSeconds_ > 0 && isFreeAccountLocked())
                    est = trf(Str::CloudTimeFreeTier, std::to_string(freeTierSessionSeconds_ / 60));
                else if (playtimeUnlimited_)
                    est = tr(Str::CloudTimeUnlimited);
                else if (playtimeRemaining_ >= 0) {
                    est = trf(Str::CloudTimeLeft, formatCloudTime(playtimeRemaining_));
                    if (playtimeMax_ > 0) est += " " + trf(Str::CloudTimeOf, formatCloudTime(playtimeMax_));
                }
                limitX += 22 + fonts_.semibold.measure(est, 15) + 18;
            }
            if (hasGfnLimit) {
                const int mins = std::max(1, accountStatus_.gfnMaxSessionSeconds / 60);
                std::string gfnTxt = "GFN: " + (mins >= 60 && mins % 60 == 0
                                                    ? (std::to_string(mins / 60) + " h")
                                                    : (std::to_string(mins) + " min"));
                fonts_.semibold.draw(c, gfnTxt, limitX, fonts_.semibold.centeredY(72, 20, 15), 15, rgba(217, 249, 157));
            }
        } else {
            fonts_.semibold.draw(c, tr(Str::CloudGaming), brandX, 58, kBrandPx, kWhite);
        }
    }

    // Avatar (and Settings gear button on touch, mouse desktop, or webOS TV remote; hidden in compact 4:3 / dual-screen)
    const bool isWebOs = platform::platformName().find("webOS") != std::string::npos;
    const bool showGearBtn = (platform::hasTouchscreen() || caps_.desktopWindow || isWebOs) && !compact43_;
    const int rightEdge = compact43_ ? 1656 : (kW - kMargin);
    const int kAvatarRight = showGearBtn ? (kW - 120) : rightEdge;
    int x = kAvatarRight - kAvatar;
    int avatarY = 72 - kAvatar / 2;
    if (auto pic = images_.get(gamerpicUrl_, kAvatar, kAvatar)) {
        c.drawImage(*pic, x, avatarY, 255, -1);
    } else {
        c.fillCircle(x + kAvatar / 2.0f, 72, kAvatar / 2.0f, kPanel);
    }

    // Dedicated Settings gear button, shown on touch, desktop mouse, and LG webOS builds
    settingsGearRect_ = {};
    if (showGearBtn) {
        constexpr int kBtnSz = 52;
        settingsGearRect_ = {kAvatarRight + (120 - kBtnSz) / 2, 46, kBtnSz, kBtnSz};
        c.fillRect(settingsGearRect_, rgba(255, 255, 255, 18), 26);
        c.strokeRect(settingsGearRect_, rgba(255, 255, 255, 45), 1, 26);
        float scx = settingsGearRect_.x + 26.0f, scy = settingsGearRect_.y + 26.0f;
        if (!drawPixelGearIcon(c, scx, scy, 30, kWhite)) {
            for (int a = 0; a < 6; ++a) {
                float angle = a * (3.14159265f / 3.0f);
                float ca = std::cos(angle), sa = std::sin(angle);
                c.line(scx + 7.0f * ca, scy + 7.0f * sa, scx + 14.0f * ca, scy + 14.0f * sa, 3.5f, kWhite);
            }
            c.strokeCircle(scx, scy, 9.5f, 3.5f, kWhite);
            c.fillCircle(scx, scy, 4.0f, rgba(20, 20, 20));
        }
    }
    const std::string topName = effectiveLoftDisplayNameLocked();
    if (!gamertag_.empty()) {
        // The name; under it the gamerscore (its badge and the number, the
        // thousands grouped as the language writes them) and the Game Pass
        // plan, right-aligned to the picture as the Xbox app shows them.
        bool isFree = subscription_.empty() || (subscription_ != "GamePass" && xcloud::planTier(subscription_) == 0);
        bool second = !gamerscore_.empty() || !subscription_.empty() || isFree || accountStatus_.gfnConnected;
        int w = fonts_.semibold.measure(topName, kGamertagPx);
        fonts_.semibold.draw(c, topName, x - 16 - w, second ? (kGamertagPx == 30 ? 38 : 44) : 59, kGamertagPx, kWhite);
        int right = x - 16;
        const float midY = kLineY + kLineH / 2.0f;
        if (accountStatus_.gfnConnected) {
            std::string gfnBadge = "GFN";
            if (!accountStatus_.gfnTier.empty()) {
                std::string t = accountStatus_.gfnTier;
                for (auto& ch : t) ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
                gfnBadge += " " + t;
            }
            int pw = fonts_.bold.measure(gfnBadge, kSubPlanPx);
            Rect box{right - pw - 12, static_cast<int>(midY) - kSubBoxH / 2, pw + 12, kSubBoxH};
            c.fillRect(box, rgba(118, 185, 0, 35), 3);
            c.strokeRect(box, rgba(118, 185, 0, 190), 1, 3);
            fonts_.bold.draw(c, gfnBadge, box.x + 6, fonts_.bold.centeredY(box.y, box.h, kSubPlanPx), kSubPlanPx,
                             rgba(180, 240, 80));
            right = box.x - 10;
        }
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
    } else {
        // GFN-only or offline Loft: show effective PSBox display name and connected provider status pill
        int w = fonts_.semibold.measure(topName, kGamertagPx);
        fonts_.semibold.draw(c, topName, x - 16 - w, kGamertagPx == 30 ? 38 : 44, kGamertagPx, kWhite);
        std::string pill = providerStatusPillLocked();
        for (auto& ch : pill) ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
        int pw = fonts_.bold.measure(pill, kSubPlanPx);
        const float midY = kLineY + kLineH / 2.0f;
        Rect box{x - 16 - pw - 14, static_cast<int>(midY) - kSubBoxH / 2, pw + 14, kSubBoxH};
        const bool gfn = accountStatus_.gfnConnected;
        c.fillRect(box, gfn ? rgba(118, 185, 0, 35) : rgba(255, 255, 255, 20), 4);
        c.strokeRect(box, gfn ? rgba(118, 185, 0, 190) : rgba(160, 160, 175, 160), 1, 4);
        fonts_.bold.draw(c, pill, box.x + 7, fonts_.bold.centeredY(box.y, box.h, kSubPlanPx), kSubPlanPx,
                         gfn ? rgba(180, 240, 80) : kGray);
    }
}

void AppUi::drawHints(Canvas& c, const std::vector<std::pair<int, const char*>>& hints) {
    if (!input::hasGamepad() && !g_keyboardHints) return;
    // Right-aligned PlayStation button glyphs with labels.
    int kPx = 22, kGap = 36;
    constexpr int kR = 14;
    if (!hints.empty()) {
        auto totalHintsW = [&](int px, int gap) {
            int total = 0;
            for (const auto& h : hints) {
                int glyphW = 46;
                if (g_keyboardHints) {
                    glyphW = fonts_.bold.measure(keyLabel(h.first), 15) + 28;
                } else if (h.first == kIconL2R2 || h.first == kIconL1R1) {
                    glyphW = 92;
                } else if (h.first == kIconTouchpad) {
                    glyphW = 54;
                }
                total += fonts_.semibold.measure(h.second, px) + glyphW + gap;
            }
            return total;
        };
        // Reserve space for the 4 controller slot icons on the bottom-left (kMargin .. ~330).
        const int maxBudget = compact43_ ? (1368 - 220) : (kW - kMargin - 350);
        if (totalHintsW(kPx, kGap) > maxBudget) {
            kGap = hints.size() >= 7 ? 14 : (hints.size() >= 6 ? 18 : 24);
            while (kPx > 14 && totalHintsW(kPx, kGap) > maxBudget) --kPx;
        }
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
        const bool nintendo = style == GlyphStyle::Switch;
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
        } else if (nintendo && icon == kIconTouchpad) {  // Minus (-)
            drawSwitchMinusButton(c, cx, cy, kR, kGray);
        } else if (nintendo && icon == kIconOptions) {  // Plus (+)
            drawSwitchPlusButton(c, cx, cy, kR, kGray);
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
        toastUntil_ = 0;
        return;
    }
    const int maxToastW = compact43_ ? 1340 : 1720;
    const int px = fitFontPx(fonts_.semibold, toast_, 24, 15, maxToastW - 64);
    const std::string text = fonts_.semibold.fit(toast_, px, maxToastW - 64);
    const int w = std::min(maxToastW, fonts_.semibold.measure(text, px) + 64);
    const int h = std::max(56, fonts_.semibold.scaledPx(px) + 26);
    const ViewportBounds vp = uiViewportBounds(compact43_, 96, 40);
    Rect r{vp.centerX() - w / 2, kH - 96 - h, w, h};
    c.fillRect(r, rgba(40, 40, 40, 235), h / 2);
    int ty = fonts_.semibold.centeredY(r.y, r.h, px);
    fonts_.semibold.draw(c, text, r.x + (r.w - fonts_.semibold.measure(text, px)) / 2, ty, px, kWhite);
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
    // Strengthen gradients towards the left (text), top (2-row tabs), and bottom (rows).
    c.gradientH({0, 0, details ? 1450 : 1280, kH}, rgba(0, 0, 0, details ? 245 : 238), rgba(0, 0, 0, 0));
    if (details) {
        c.gradientV({0, 640, kW, 440}, withAlpha(kBg, 0), withAlpha(kBg, 235));
    } else {
        c.gradientV({0, 360, kW, 420}, withAlpha(kBg, 0), kBg);
        c.fillRect({0, 780, kW, kH - 780}, kBg);
    }
    c.gradientV({0, 0, kW, 180}, rgba(0, 0, 0, 175), rgba(0, 0, 0, 0));
    return current != nullptr;
}

void AppUi::drawSplash(Canvas& c, uint64_t nowMs) {
    drawBackground(c);
    const ViewportBounds vp = uiViewportBounds(compact43_, 120, 60);
    const int maxW = vp.contentW();
    drawLogo(c, static_cast<float>(vp.centerX()), 380, 64);
    const std::string appTitle = tr(Str::AppName);
    const int titlePx = fitFontPx(fonts_.bold, appTitle, compact43_ ? 46 : 52, 28, maxW);
    drawCentered(c, fonts_.bold, appTitle, 480, titlePx, kWhite);
    int statusY = 480 + lineStepPx(fonts_.bold, titlePx, 28);
    const int statusPx = compact43_ ? 24 : 28;
    const auto statusLines = fonts_.regular.wrap(status_, statusPx, maxW, 3);
    const int statusStep = lineStepPx(fonts_.regular, statusPx, 8);
    for (const auto& line : statusLines) {
        drawCentered(c, fonts_.regular, line, statusY, statusPx, kGray);
        statusY += statusStep;
    }
    drawSpinner(c, static_cast<float>(vp.centerX()), static_cast<float>(std::clamp(statusY + 56, 700, kH - 120)), 26, nowMs);
}

void AppUi::drawSignIn(Canvas& c, uint64_t nowMs) {
    drawBackground(c);
    signInBrowserBtn_ = {};
    signInCodeRect_ = {};

    const bool isGfn = (signInProvider_ == provider::ProviderKind::GeForceNow);
    const ViewportBounds vp = uiViewportBounds(compact43_, 180, 110);
    const int left = vp.contentLeft();
    const int colGap = compact43_ ? 56 : 80;
    const int qrTargetPx = compact43_ ? 280 : 420;
    const int qrColW = compact43_ ? 380 : 480;
    const int panelW = std::max(460, vp.contentW() - colGap - qrColW);
    const int qrColLeft = vp.contentRight() - qrColW;
    const int qrCenterX = qrColLeft + qrColW / 2;

    // Unified minimalist provider header
    const std::string hdrText = isGfn
                                    ? (gfnProvider_.empty()
                                           ? std::string(tr(Str::GeForceNowName))
                                           : (std::string(tr(Str::GeForceNowName)) + " • " + gfnProviderDisplayName(gfnProvider_)))
                                    : std::string(tr(Str::XboxCloudName));
    const int hdrY = compact43_ ? 148 : 126;
    const int hdrMaxW = std::max(120, panelW - 76);
    const int hdrPx = fitFontPx(fonts_.semibold, hdrText, 30, 18, hdrMaxW);
    if (isGfn) {
        drawGfnLogo(c, left + 26.0f, static_cast<float>(hdrY + fonts_.semibold.scaledPx(hdrPx) / 2), 26.0f);
    } else {
        drawLogo(c, left + 26.0f, static_cast<float>(hdrY + fonts_.semibold.scaledPx(hdrPx) / 2), 26.0f);
    }
    fonts_.semibold.drawTruncated(c, hdrText, left + 70, hdrY, hdrPx, hdrMaxW, kWhite);

    // Fluid left column: dynamic vertical flow prevents overlaps at 130% uiScale
    int y = std::max(200, hdrY + lineStepPx(fonts_.semibold, hdrPx, 36));
    const std::string headingRaw = tr(isGfn ? Str::GfnSignInTitle : Str::SignInTitle);
    const int titlePx = fitFontPx(fonts_.bold, headingRaw, compact43_ ? 50 : 62, 30, panelW);
    const std::string heading = fonts_.bold.fit(headingRaw, titlePx, panelW);
    fonts_.bold.draw(c, heading, left, y, titlePx, kWhite);
    y += lineStepPx(fonts_.bold, titlePx, 24);

    // Step 1: clean manual URL
    const int stepPx = compact43_ ? 25 : 29;
    const int stepStep = lineStepPx(fonts_.regular, stepPx, 6);
    for (const auto& line : fonts_.regular.wrap(tr(Str::SignInStep1), stepPx, panelW, 2)) {
        fonts_.regular.draw(c, line, left, y, stepPx, kGray);
        y += stepStep;
    }
    y += 8;

    const auto site = isGfn ? codeUrl_.substr(0, codeUrl_.find_first_of("?#")) : codeUrl_;
    std::string shortUrl = site;
    for (const char* p : {"https://", "http://", "www."})
        if (shortUrl.rfind(p, 0) == 0) shortUrl = shortUrl.substr(std::string(p).size());
    const int urlPx = fitFontPx(fonts_.semibold, shortUrl, compact43_ ? 30 : 36, 18, panelW);
    fonts_.semibold.drawTruncated(c, shortUrl, left, y, urlPx, panelW, kWhite);
    y += lineStepPx(fonts_.semibold, urlPx, 24);

    // Step 2: dark kPanel copyable device code box
    for (const auto& line : fonts_.regular.wrap(tr(Str::SignInStep2), stepPx, panelW, 2)) {
        fonts_.regular.draw(c, line, left, y, stepPx, kGray);
        y += stepStep;
    }
    y += 10;

    const int boxH = compact43_ ? 124 : 144;
    const int maxCodeW = std::max(120, panelW - 72);
    int codePx = compact43_ ? 64 : 80;
    int boxW = std::min(panelW, 400);
    int cell = compact43_ ? 68 : 82;
    const bool useCellLayout = (!isGfn && !code_.empty() && code_.size() <= 10);
    if (!code_.empty()) {
        if (!useCellLayout) {
            while (codePx > 24 && (fonts_.bold.measure(code_, codePx) > maxCodeW ||
                                   fonts_.bold.scaledPx(codePx) > boxH - 28)) {
                --codePx;
            }
            const int codeW = fonts_.bold.measure(code_, codePx);
            boxW = std::clamp(codeW + 84, std::min(panelW, 380), panelW);
        } else {
            const int nChars = std::max(1, static_cast<int>(code_.size()));
            cell = std::min(compact43_ ? 68 : 82, std::max(28, (panelW - 64) / nChars));
            auto allCharsFit = [&](int px) {
                if (fonts_.bold.scaledPx(px) > boxH - 28) return false;
                for (char ch : code_) {
                    if (fonts_.bold.measure(std::string_view(&ch, 1), px) > cell - 10) return false;
                }
                return true;
            };
            while (codePx > 24 && !allCharsFit(codePx)) --codePx;
            boxW = std::clamp(nChars * cell + 64, std::min(panelW, 380), panelW);
        }
    }
    Rect codeBox{left, y, boxW, boxH};
    signInCodeRect_ = codeBox;
    c.fillRect(codeBox, kPanel, 18);
    c.strokeRect(codeBox, rgba(255, 255, 255, 34), 1, 18);
    if (!code_.empty()) {
        if (!useCellLayout) {
            const int codeW = fonts_.bold.measure(code_, codePx);
            fonts_.bold.draw(c, code_, codeBox.x + (codeBox.w - codeW) / 2,
                             fonts_.bold.centeredY(codeBox.y, codeBox.h, codePx), codePx, kWhite);
        } else {
            const int totalCellsW = static_cast<int>(code_.size()) * cell;
            int x = codeBox.x + (codeBox.w - totalCellsW) / 2;
            for (char ch : code_) {
                std::string s(1, ch);
                fonts_.bold.draw(c, s, x + (cell - fonts_.bold.measure(s, codePx)) / 2,
                                 fonts_.bold.centeredY(codeBox.y, codeBox.h, codePx), codePx, kWhite);
                x += cell;
            }
        }
    }
    y = codeBox.y + codeBox.h + 12;

    if ((caps_.openUrl || platform::hasTouchscreen()) && !code_.empty()) {
        const bool showCopy =
#if !defined(__ANDROID__)
            true;
#else
            platform::hasTouchscreen();
#endif
        if (showCopy) {
            const char* copyTxt = tr(Str::SignInClickToCopy);
            const int copyPx = fitFontPx(fonts_.regular, copyTxt, 20, 14, panelW);
            fonts_.regular.drawTruncated(c, copyTxt, left, y, copyPx, panelW, kDim);
            y += lineStepPx(fonts_.regular, copyPx, 10);
        }
    }

    const bool showStorageWarn = (!isGfn && !platform::dataDirWritable());
    const char* waitStr = tr(isGfn ? Str::GfnWaitingAuth : Str::SignInWaiting);
    const int waitMaxW = std::max(120, panelW - 48);
    const int waitPx = fitFontPx(fonts_.regular, waitStr, 24, 16, waitMaxW);
    const int waitCapY = showStorageWarn ? (kH - 196) : (kH - 140);
    const int waitY = std::clamp(std::max(y + 18, 845), y + 12, std::max(y + 12, waitCapY));
    const float waitCenterY = static_cast<float>(waitY + fonts_.regular.scaledPx(waitPx) / 2);
    drawSpinner(c, left + 18.0f, waitCenterY, 14.0f, nowMs);
    fonts_.regular.drawTruncated(c, waitStr, left + 48, waitY, waitPx, waitMaxW, kDim);

    if (showStorageWarn) {
        std::string pathAndErr = platform::dataDir() + " (errno " + std::to_string(platform::dataDirErrno()) + ")";
        std::string warn1 = trf(Str::StorageNotWritable, pathAndErr);
        std::string warn2 = trf(Str::StorageFixHint, platform::dataDir());
        const int w1Px = fitFontPx(fonts_.semibold, warn1, 20, 14, panelW);
        int wy = waitY + lineStepPx(fonts_.regular, waitPx, 14);
        fonts_.semibold.drawTruncated(c, warn1, left, wy, w1Px, panelW, rgba(255, 160, 40));
        wy += lineStepPx(fonts_.semibold, w1Px, 4);
        const int w2Px = fitFontPx(fonts_.regular, warn2, 18, 13, panelW);
        fonts_.regular.drawTruncated(c, warn2, left, wy, w2Px, panelW, kGray);
    }

    // Unified right column: QR code + wrapped caption + browser pill strictly inside vp.contentRight()
    std::string qrTarget = codeUrl_;
    if (!isGfn) {
        if (qrTarget.empty()) qrTarget = "https://www.microsoft.com/link";
        if (!code_.empty() && qrTarget.find("otc=") == std::string::npos) {
            qrTarget += (qrTarget.find('?') == std::string::npos ? "?otc=" : "&otc=") + code_;
        }
    }
    const int qrTop = compact43_ ? 236 : 260;
    const int qrRightEdge = std::min(vp.contentRight(), qrCenterX + (qrTargetPx + 40) / 2);
    Rect qbox{};
    int ry = qrTop + qrTargetPx + 40;
    if (!qrTarget.empty()) {
        qbox = drawQr(c, qrTarget, qrRightEdge, qrTop, qrTargetPx);
        if (qbox.w > 0) {
            const int qcx = std::clamp(qbox.x + qbox.w / 2,
                                       qrColLeft + std::min(qrColW, qbox.w) / 2,
                                       vp.contentRight() - std::min(qrColW, qbox.w) / 2);
            ry = qbox.y + qbox.h + 18;
            const int scanPx = compact43_ ? 19 : 22;
            const int scanStep = lineStepPx(fonts_.regular, scanPx, 4);
            for (const auto& line : fonts_.regular.wrap(tr(Str::SignInScan), scanPx, qrColW, 3)) {
                const int lw = fonts_.regular.measure(line, scanPx);
                const int lx = std::clamp(qcx - lw / 2, qrColLeft, vp.contentRight() - lw);
                fonts_.regular.draw(c, line, lx, ry, scanPx, kGray);
                ry += scanStep;
            }
        }
    }

    if ((caps_.openUrl || platform::hasTouchscreen()) && !qrTarget.empty()) {
        const bool showOpened = (signInBrowserFeedbackUntilMs_ > nowMs);
        const int btnW = std::min(qrColW, compact43_ ? 360 : 380);
        const int btnH = 54;
        const int centerRef = (qbox.w > 0) ? (qbox.x + qbox.w / 2) : qrCenterX;
        const int btnX = std::clamp(centerRef - btnW / 2, qrColLeft, vp.contentRight() - btnW);
        const int btnY = qbox.w > 0 ? std::min(kH - 148, ry + 16) : 520;
        signInBrowserBtn_ = {btnX, btnY, btnW, btnH};
        c.fillRect(signInBrowserBtn_, showOpened ? rgba(22, 101, 52, 210) : rgba(255, 255, 255, 18), 14);
        c.strokeRect(signInBrowserBtn_, showOpened ? rgba(74, 222, 128, 220) : rgba(255, 255, 255, 58), 1, 14);
        const char* rawLbl = showOpened ? tr(Str::BrowserOpenedHint) : tr(Str::OpenInBrowser);
        const int btnPx = fitFontPx(fonts_.semibold, rawLbl, 21, 14, signInBrowserBtn_.w - 28);
        const std::string lbl = fonts_.semibold.fit(rawLbl, btnPx, signInBrowserBtn_.w - 28);
        const int lw = fonts_.semibold.measure(lbl, btnPx);
        fonts_.semibold.draw(c, lbl, signInBrowserBtn_.x + (signInBrowserBtn_.w - lw) / 2,
                             fonts_.semibold.centeredY(signInBrowserBtn_.y, signInBrowserBtn_.h, btnPx), btnPx, kWhite);
    }

    if ((caps_.openUrl || platform::hasTouchscreen()) && !qrTarget.empty()) {
        drawHints(c, {{kIconCross, tr(Str::OpenInBrowser)}, {kIconCircle, tr(Str::Back)}});
    } else {
        drawHints(c, {{kIconCircle, tr(Str::Back)}});
    }
    drawPads(c);
    drawToast(c, nowMs);
}

void AppUi::drawTabs(Canvas& c) {
    // Two-level navigation bar:
    //   Row 1 (Master Tabs, L2/R2): Xbox | GeForce NOW | Loft
    //   Row 2 (Sub-tabs, L1/R1):
    //     Xbox: Cloud Gaming | Own Games | My Consoles
    //     GeForce NOW: Catalog | My Library
    for (int i = 0; i < 3; ++i) {
        masterTabRects_[i] = {};
        subTabRects_[i] = {};
    }
    const bool hasShoulder = input::hasGamepad() || g_keyboardHints;
    auto shoulder = [&](const char* name, int cx, int y, int h) {
        if (!hasShoulder) return;
        Rect r{cx - 20, y + (h - 24) / 2, 40, 24};
        c.fillRect(r, rgba(255, 255, 255, 34), 7);
        fonts_.bold.draw(c, name, cx - fonts_.bold.measure(name, 14) / 2, fonts_.bold.centeredY(r.y, r.h, 14), 14, kGray);
    };

    // Row 1: Master Tabs (clean pills without status dots)
    const char* masterLabels[3] = {"Xbox", tr(Str::GeForceNowName), "Loft"};
    const int masterCount = settings_.loftEnabled ? 3 : 2;
    const int mPx = compact43_ ? 18 : 20;
    const int mPad = compact43_ ? 18 : 24;
    const int mGap = compact43_ ? 8 : 10;
    constexpr int mH = 38, mY = 30;
    int mWidths[3]{}, mTotal = 0;
    for (int i = 0; i < masterCount; ++i) {
        mWidths[i] = fonts_.bold.measure(masterLabels[i], mPx) + 2 * mPad;
        mTotal += mWidths[i] + (i ? mGap : 0);
    }
    int mx = compact43_ ? (264 + (hasShoulder ? 48 : 0)) : ((kW - mTotal) / 2);
    shoulder(g_keyboardHints ? "Z" : buttonName(g_glyphStyle, PadButton::L2), mx - 30, mY, mH);
    for (int i = 0; i < masterCount; ++i) {
        const bool on = (i < 2) && (static_cast<int>(masterTab_) == i);
        Rect r{mx, mY, mWidths[i], mH};
        masterTabRects_[i] = r;
        if (on) {
            c.fillRect(r, kWhite, mH / 2);
        } else {
            c.fillRect(r, rgba(255, 255, 255, 16), mH / 2);
        }
        fonts_.bold.draw(c, masterLabels[i], mx + mPad, fonts_.bold.centeredY(mY, mH, mPx), mPx, on ? kBg : kGray);
        mx += mWidths[i] + mGap;
    }
    shoulder(g_keyboardHints ? "C" : buttonName(g_glyphStyle, PadButton::R2), mx - mGap + 30, mY, mH);

    // Row 2: Sub-tabs of active Master Tab
    const bool isGfnMaster = (masterTab_ == MasterTab::GeForceNow);
    const char* gfnCatalogLabel = (language() == Language::PortugueseBR) ? "Catálogo"
                                : (language() == Language::Spanish) ? "Catálogo"
                                : (language() == Language::French) ? "Catalogue"
                                : (language() == Language::German) ? "Katalog"
                                : (language() == Language::Italian) ? "Catalogo"
                                : (language() == Language::Korean) ? "카탈로그"
                                : "Catalog";
    const char* subLabels[3] = {
        isGfnMaster ? gfnCatalogLabel : tr(Str::TabGamePass),
        tr(Str::YourGames),
        tr(Str::TabConsoles)
    };
    const int subCount = isGfnMaster ? 2 : 3;
    const int sPx = compact43_ ? 16 : 17;
    const int sPad = compact43_ ? 14 : 18;
    const int sGap = compact43_ ? 8 : 10;
    constexpr int sH = 32, sY = 76;
    int sWidths[3]{}, sTotal = 0;
    for (int i = 0; i < subCount; ++i) {
        sWidths[i] = fonts_.semibold.measure(subLabels[i], sPx) + 2 * sPad;
        sTotal += sWidths[i] + (i ? sGap : 0);
    }
    int sx = compact43_ ? (264 + (hasShoulder ? 48 : 0)) : ((kW - sTotal) / 2);
    shoulder(g_keyboardHints ? "Q" : buttonName(g_glyphStyle, PadButton::L1), sx - 28, sY, sH);
    for (int i = 0; i < subCount; ++i) {
        const bool on = (static_cast<int>(tab_) == i);
        Rect r{sx, sY, sWidths[i], sH};
        subTabRects_[i] = r;
        if (on) {
            Color activePill = isGfnMaster ? rgba(118, 185, 0, 220) : rgba(255, 255, 255, 42);
            c.fillRect(r, activePill, sH / 2);
            if (!isGfnMaster) c.strokeRect(r, rgba(255, 255, 255, 90), 1, sH / 2);
        }
        fonts_.semibold.draw(c, subLabels[i], sx + sPad, fonts_.semibold.centeredY(sY, sH, sPx), sPx, on ? kWhite : kDim);
        sx += sWidths[i] + sGap;
    }
    shoulder(g_keyboardHints ? "E" : buttonName(g_glyphStyle, PadButton::R1), sx - sGap + 28, sY, sH);
    homeSupportRect_ = {};
}

void AppUi::drawHomeSupportCta(Canvas&) {
    homeSupportRect_ = {};
}

void AppUi::drawCard(Canvas& c, const GameTile& t, int x, int y, bool focused, bool gamePassBadge) {
    if (t.isShowAllTile) {
        c.fillRect({x, y, kCard, kCard}, rgba(18, 34, 22, 240), 10);
        c.strokeRect({x, y, kCard, kCard}, rgba(118, 185, 0, focused ? 255 : 150), focused ? 3 : 2, 10);
        const int cx = x + kCard / 2;
        const int cy = y + kCard / 2 - 26;
        c.fillCircle(cx, cy, 32, rgba(118, 185, 0, focused ? 72 : 42));
        c.strokeCircle(cx, cy, 32, 2.0f, rgba(118, 185, 0, focused ? 255 : 190));
        c.fillRect({cx - 12, cy - 2, 24, 4}, kWhite, 2);
        c.fillRect({cx - 2, cy - 12, 4, 24}, kWhite, 2);
        const std::string lbl = fonts_.bold.fit(tr(Str::ShowAll), 22, kCard - 28);
        fonts_.bold.draw(c, lbl, cx - fonts_.bold.measure(lbl, 22) / 2, cy + 46, 22, kWhite);
        if (t.showAllTotalCount > 0) {
            const std::string countTxt = std::to_string(t.showAllTotalCount);
            const int cw = std::max(54, fonts_.semibold.measure(countTxt, 16) + 26);
            Rect pill{cx - cw / 2, cy + 80, cw, 26};
            c.fillRect(pill, rgba(118, 185, 0, 56), 13);
            c.strokeRect(pill, rgba(118, 185, 0, 145), 1, 13);
            fonts_.semibold.draw(c, countTxt, pill.x + (pill.w - fonts_.semibold.measure(countTxt, 16)) / 2,
                                 fonts_.semibold.centeredY(pill.y, pill.h, 16), 16, rgba(220, 252, 231));
        }
        if (focused) c.strokeRect({x - 5, y - 5, kCard + 10, kCard + 10}, kWhite, 4, 14);
        return;
    }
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
    const char* planBadge = planBadgeLabel(t.plan);
    uint8_t myPlan = xcloud::planTier(subscription_);
    bool otherPlan = planBadge && (!t.playable || (myPlan > 0 && !xcloud::planIncludes(myPlan, t.plan, isFreeGameLocked(t))));
    bool showPlan = otherPlan || (planBadge && searching_ && tab_ == Tab::GamePass && filterPlan_ > 0 && t.friends.empty());
    bool isF2P = isFreeGameLocked(t);
    bool effectivePlayable = isEffectivePlayableLocked(t);
    const bool isGfnBuyable = isGfnUnownedLocked(t);
    const bool showBuyOverlay = (!effectivePlayable && !t.playable && (isF2P || t.purchasable)) || isGfnBuyable;
    // Apply cover dimming BEFORE badges/icons so store logos, KBM/gamepad icons, and price tags remain crisp!
    if (isGfnBuyable) {
        c.fillRect({x, y, kCard, kCard}, rgba(0, 0, 0, 130), 10);
    } else if (showBuyOverlay) {
        c.fillRect({x, y, kCard, kCard}, rgba(0, 0, 0, 70), 10);
    } else if (!effectivePlayable) {
        c.fillRect({x, y, kCard, kCard}, rgba(0, 0, 0, 150), 10);
    }

    // Top-right: Wishlist blue star when marked (or lock if unplayable and not wishlisted)
    bool isWishlisted = !t.productId.empty() && wishlist_.count(t.productId) > 0;
    if (isWishlisted) {
        c.fillCircle(x + kCard - 24, y + 24, 14, rgba(10, 20, 35, 230));
        c.strokeCircle(x + kCard - 24, y + 24, 14, 1.5f, rgba(40, 140, 255, 180));
        if (!drawPixelStarIcon(c, x + kCard - 24.0f, y + 24.0f, 18, rgba(50, 160, 255))) {
            drawStar(c, x + kCard - 24, y + 24, 7.5f, rgba(50, 160, 255));
        }
    }
    if (isGfnBuyable) {
        drawLock(c, isWishlisted ? x + kCard - 58 : x + kCard - 34, isWishlisted ? y + 21 : y + 30);
    }

    // Bottom-right: clean icon-only store badge (GFN) or Xbox platform badge + input icon.
    // Calculate rightBadgeLeft so bottom-left badges never overlap them.
    int rightEdge = x + kCard - 8;
    int rightBadgeLeft = rightEdge;
    if (t.provider == provider::ProviderKind::GeForceNow) {
        const std::string storeTok = t.storePlatform.empty() ? "NVIDIA" : t.storePlatform;
        const int bw = drawStoreBadge(c, rightBadgeLeft, y + kCard - 42, 34, storeTok, false, 255);
        rightBadgeLeft -= bw + 6;
    } else if (const char* p = platformLabel(t.platform)) {
        const bool dual = accountStatus_.gfnConnected;
        int pTextW = fonts_.bold.measure(p, 11);
        int maxBadgeW = std::max(dual ? 78 : 66, fonts_.scaleMetric(dual ? 80 : 68));
        int pBadgeW = std::clamp(pTextW + 14, dual ? 56 : 50, maxBadgeW);
        Rect badge{rightBadgeLeft - pBadgeW, y + kCard - 34, pBadgeW, 24};
        c.fillRect(badge, dual ? rgba(12, 34, 18, 230) : rgba(0, 0, 0, 220), dual ? 5 : 4);
        if (dual) {
            c.strokeRect(badge, rgba(22, 163, 74, 185), 1, 5);
            fonts_.bold.draw(c, p, badge.x + (badge.w - pTextW) / 2,
                             fonts_.bold.centeredY(badge.y, badge.h, 11), 11, rgba(220, 252, 231));
        } else {
            fonts_.bold.draw(c, p, badge.x + (badge.w - pTextW) / 2,
                             fonts_.bold.centeredY(badge.y, badge.h, 11), 11, kWhite);
        }
        rightBadgeLeft = badge.x - 6;
    } else if (accountStatus_.gfnConnected) {
        const int bw = drawStoreBadge(c, rightBadgeLeft, y + kCard - 42, 34, "xbox", false, 255);
        rightBadgeLeft -= bw + 6;
    }
    if (t.mouseKeyboard) {
        ensureKbmIconLoaded();
        if (kbmIconBadge_.w > 0 && kbmIconBadge_.h > 0) {
            const int kx = rightBadgeLeft - kbmIconBadge_.w;
            const int ky = y + kCard - 8 - kbmIconBadge_.h - 5;
            c.drawImage(kbmIconBadge_, kx, ky);
            rightBadgeLeft = kx - 6;
        } else if (fonts_.hasIcons) {
            int gw = fonts_.icons.measure(kIconKeyboardMouse, 22);
            int gx = rightBadgeLeft - gw;
            int gy = y + kCard - 36;
            fonts_.icons.draw(c, kIconKeyboardMouse, gx + 1, gy + 1, 22, rgba(0, 0, 0, 200));
            fonts_.icons.draw(c, kIconKeyboardMouse, gx, gy, 22, kWhite);
            rightBadgeLeft = gx - 6;
        } else {
            int kw = 22, kh = kw * 10 / 24;
            int kx = rightBadgeLeft - kw;
            int ky = y + kCard - 16 - kh;
            drawKeyboardGlyph(c, kx, ky, kw, kWhite);
            rightBadgeLeft = kx - 6;
        }
    } else if (fonts_.hasIcons) {
        int gw = fonts_.icons.measure(kIconGamepad, 22);
        int gx = rightBadgeLeft - gw;
        int gy = y + kCard - 36;
        fonts_.icons.draw(c, kIconGamepad, gx + 1, gy + 1, 22, rgba(0, 0, 0, 200));
        fonts_.icons.draw(c, kIconGamepad, gx, gy, 22, kWhite);
        rightBadgeLeft = gx - 6;
    }

    // Bottom-left: price badge, plan badge, or friends playing; bounded by rightBadgeLeft.
    int maxLeftW = std::max(40, rightBadgeLeft - (x + 10) - 4);
    if (showBuyOverlay) {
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
                utf8PopBack(tagText);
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
    if (isActiveMasterDisconnectedLocked()) {
        drawTopBar(c);
        drawTabs(c);
        const bool isGfn = (masterTab_ == MasterTab::GeForceNow);
        const bool isConnecting = isActiveMasterConnectingLocked();
        const int cx = kW / 2;
        if (isGfn) drawGfnLogo(c, static_cast<float>(cx), 390.0f, 44.0f);
        else drawLogo(c, static_cast<float>(cx), 390.0f, 44.0f);
        drawCentered(c, fonts_.bold, tr(isGfn ? Str::GeForceNowName : Str::XboxCloudName), 458, 42, kWhite);
        drawCentered(c, fonts_.regular, tr(isConnecting ? Str::Connecting : Str::AccountDisconnected), 516, 24,
                     isConnecting ? rgba(217, 249, 157) : kGray);
        const int bw = 340, bh = 62;
        if (isConnecting) {
            masterConnectBtn_ = {};
            Rect disabledBtn{cx - bw / 2, 574, bw, bh};
            c.fillRect(disabledBtn, rgba(255, 255, 255, 14), bh / 2);
            c.strokeRect(disabledBtn, rgba(255, 255, 255, 42), 1, bh / 2);
            drawSpinner(c, static_cast<float>(disabledBtn.x + 36), static_cast<float>(disabledBtn.y + bh / 2), 13.0f, nowMs);
            const std::string lbl = fonts_.bold.fit(tr(Str::Connecting), 24, bw - 84);
            const int textAreaX = disabledBtn.x + 56;
            const int textAreaW = bw - 72;
            fonts_.bold.draw(c, lbl, textAreaX + (textAreaW - fonts_.bold.measure(lbl, 24)) / 2,
                             fonts_.bold.centeredY(disabledBtn.y, bh, 24), 24, kGray);
            drawHints(c, {{kIconL2R2, tr(Str::Sections)}, {kIconOptions, tr(Str::Settings)}});
        } else {
            masterConnectBtn_ = {cx - bw / 2, 574, bw, bh};
            c.fillRect(masterConnectBtn_, isGfn ? rgba(118, 185, 0, 230) : kGreen, bh / 2);
            c.strokeRect({masterConnectBtn_.x - 4, masterConnectBtn_.y - 4, masterConnectBtn_.w + 8, masterConnectBtn_.h + 8}, kWhite, 3, bh / 2 + 4);
            const std::string lbl = fonts_.bold.fit(tr(Str::ConnectAccount), 24, bw - 36);
            fonts_.bold.draw(c, lbl, masterConnectBtn_.x + (bw - fonts_.bold.measure(lbl, 24)) / 2,
                             fonts_.bold.centeredY(masterConnectBtn_.y, bh, 24), 24, kWhite);
            drawHints(c, {{kIconCross, tr(Str::ConnectAccount)}, {kIconL2R2, tr(Str::Sections)}, {kIconOptions, tr(Str::Settings)}});
        }
        drawPads(c);
        drawToast(c, nowMs);
        return;
    }
    const LibraryLayout& L = libraryLayout();
    const int kGridW = L.cols * kCardPitch - kCardGap;
    const int left = (kW - kGridW) / 2;
    const int clipTop = kLibraryTop - 10;
    int offset = static_cast<int>(std::lround(gridScroll_.value));
    c.setClip({0, clipTop, kW, kH - clipTop});
    // Each section has its heading in the grid: a title, the count, a line
    // of explanation (the games to buy have a bag).
    int activeSection = -1;
    size_t activePos = 0;
    if (gridFocus_ >= 0) {
        const size_t f = static_cast<size_t>(gridFocus_);
        if (f < owned_.size()) {
            activeSection = 0;
            activePos = f;
        } else if (f < owned_.size() + purchasable_.size()) {
            activeSection = 1;
            activePos = f - owned_.size();
        } else if (f < owned_.size() + purchasable_.size() + hiddenTiles_.size()) {
            activeSection = 2;
            activePos = f - owned_.size() - purchasable_.size();
        }
    }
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
        const std::string countLbl = (section == activeSection && count > 0)
                                         ? (std::to_string(activePos + 1) + " / " + std::to_string(count))
                                         : gamesCount(count);
        fonts_.semibold.draw(c, countLbl, x + w + 20, hy + 20, 22, kDim);
        if (line) fonts_.regular.draw(c, line, x, hy + 52, 22, kGray);
    };
    if (!owned_.empty()) {
        heading(0, tr(Str::YourGames), owned_.size(), nullptr, false);
    } else if (masterTab_ == MasterTab::GeForceNow && (!purchasable_.empty() || !hiddenTiles_.empty())) {
        heading(0, tr(Str::YourGames), 0, tr(Str::GfnOwnedEmptyHint), false);
    }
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
                      {kIconTouchpad, tr(Str::SupportProject)},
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
    const bool isGfnSearch = (accountStatusInitialized_ && masterTab_ == MasterTab::GeForceNow && filterProvider_ == 0) ||
                             (filterProvider_ == 2);
    const char* scope = isGfnSearch
                            ? (tab_ == Tab::Library ? tr(Str::YourGames) : tr(Str::GeForceNowName))
                            : (tab_ == Tab::GamePass ? tr(Str::TabGamePass) : tr(Str::YourGames));
    bool filtering = anyFilter();
    if (query_.empty() && !filtering) {
        fonts_.semibold.draw(c, tr(Str::SearchHint), resultsX, 150, 26, kDim);
    } else if (results_.empty()) {
        const char* emptyMsg = (tab_ == Tab::Library && filterWishlist_) ? tr(Str::WishlistEmpty) : tr(Str::NoResults);
        fonts_.semibold.draw(c, emptyMsg, resultsX, 150, 26, kGray);
    } else {
        std::string header = trf(Str::ResultsCount, std::to_string(results_.size()));
        if (!browseCategoryTitle_.empty()) header = browseCategoryTitle_ + "  \xE2\x80\xA2  " + header;
        if (!searchOnKeys_) {
            header += "  (" + std::to_string(resultFocus_ + 1) + " / " + std::to_string(results_.size()) + ")";
        }
        fonts_.semibold.draw(c, header, resultsX, 150, 26, kGray);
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
    const bool caretOn = searchOnKeys_ && (ui::reduceMotion() || ((nowMs / kSearchCaretBlinkMs) % 2 == 0));
    if (caretOn) c.fillRect({query_.empty() ? box.x + 20 : tx, box.y + 18, 3, 40}, kWhite);
    searchCaretVisible_ = caretOn;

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
    Rect openChip{};
    for (int row = 0; row < 3; ++row) {
        auto chips = filterRow(row);
        if (chips.empty()) continue;
        const int cols = std::max(3, static_cast<int>(chips.size()));
        const int chipW = (kKeysW - gap * (cols - 1)) / cols;
        int fy = fy0 + row * (fh + 8);
        for (size_t k = 0; k < chips.size(); ++k) {
            Filter f = chips[k];
            bool on = filterOn(f);
            bool focused = searchOnKeys_ && keyRow_ == kKeyRows + 1 + row && keyCol_ == static_cast<int>(k);
            Rect chip{margin + static_cast<int>(k) * (chipW + gap), fy, chipW, fh};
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
        if (!xboxConnectedForUiLocked()) {
            emptyHomeCenterBtn_ = {margin, 400, 380, 66};
            fonts_.bold.draw(c, tr(Str::XboxCloudName), margin, 330, 36, kWhite);
            fonts_.regular.draw(c, tr(Str::AccountDisconnected), margin, 375, 24, kGray);
            emptyHomeCenterBtn_.y = 430;
            c.fillRect(emptyHomeCenterBtn_, kGreen, 14);
            c.strokeRect(emptyHomeCenterBtn_, kWhite, 2, 14);
            std::string lbl = fonts_.semibold.fit(tr(Str::OpenAccountCenter), 24, emptyHomeCenterBtn_.w - 28);
            fonts_.semibold.draw(c, lbl, emptyHomeCenterBtn_.x + (emptyHomeCenterBtn_.w - fonts_.semibold.measure(lbl, 24)) / 2,
                                 fonts_.semibold.centeredY(emptyHomeCenterBtn_.y, emptyHomeCenterBtn_.h, 24), 24, kWhite);
            drawHints(c, {{kIconCross, tr(Str::OpenAccountCenter)}, {kIconOptions, tr(Str::Settings)}});
            drawPads(c);
            drawToast(c, nowMs);
            return;
        }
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
    const int count = static_cast<int>(consoles_.size());
    const int startIdx = consoleScrollStart(consoleFocus_, count, margin, rightEdge, kCardW, kGap);
    const int visibleSlots = std::max(1, (std::max(kCardW, rightEdge - margin) + kGap) / (kCardW + kGap));
    const int endIdx = std::min(count, startIdx + visibleSlots);
    for (int idx = startIdx; idx < endIdx; ++idx) {
        const ConsoleTile& con = consoles_[static_cast<size_t>(idx)];
        int x = margin + (idx - startIdx) * (kCardW + kGap);
        bool focused = idx == consoleFocus_;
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
    if (count > visibleSlots) {
        const std::string pageStr = std::to_string(std::clamp(consoleFocus_ + 1, 1, count)) + " / " + std::to_string(count);
        const int pw = fonts_.semibold.measure(pageStr, 22);
        fonts_.semibold.draw(c, pageStr, rightEdge - pw, kTop + kCardH + 24, 22, kDim);
    }
    drawHints(c, {{kIconCross, tr(Str::Play)},
                  {kIconTriangle, tr(Str::SearchAgain)},
                  {kIconL2R2, tr(Str::Sections)},
                  {kIconOptions, tr(Str::Settings)}});
    drawPads(c);
    drawToast(c, nowMs);
}

void AppUi::drawHome(Canvas& c, uint64_t nowMs) {
    masterConnectBtn_ = {};
    if (searching_) return drawSearch(c, nowMs);
    if (tab_ == Tab::Library) return drawLibrary(c, nowMs);
    if (tab_ == Tab::Consoles) return drawConsoles(c, nowMs);
    if (isActiveMasterDisconnectedLocked()) {
        drawBackground(c);
        drawTopBar(c);
        drawTabs(c);
        const bool isGfn = (masterTab_ == MasterTab::GeForceNow);
        const bool isConnecting = isActiveMasterConnectingLocked();
        const int cx = kW / 2;
        if (isGfn) drawGfnLogo(c, static_cast<float>(cx), 390.0f, 44.0f);
        else drawLogo(c, static_cast<float>(cx), 390.0f, 44.0f);
        drawCentered(c, fonts_.bold, tr(isGfn ? Str::GeForceNowName : Str::XboxCloudName), 458, 42, kWhite);
        drawCentered(c, fonts_.regular, tr(isConnecting ? Str::Connecting : Str::AccountDisconnected), 516, 24,
                     isConnecting ? rgba(217, 249, 157) : kGray);
        const int bw = 340, bh = 62;
        if (isConnecting) {
            masterConnectBtn_ = {};
            Rect disabledBtn{cx - bw / 2, 574, bw, bh};
            c.fillRect(disabledBtn, rgba(255, 255, 255, 14), bh / 2);
            c.strokeRect(disabledBtn, rgba(255, 255, 255, 42), 1, bh / 2);
            drawSpinner(c, static_cast<float>(disabledBtn.x + 36), static_cast<float>(disabledBtn.y + bh / 2), 13.0f, nowMs);
            const std::string lbl = fonts_.bold.fit(tr(Str::Connecting), 24, bw - 84);
            const int textAreaX = disabledBtn.x + 56;
            const int textAreaW = bw - 72;
            fonts_.bold.draw(c, lbl, textAreaX + (textAreaW - fonts_.bold.measure(lbl, 24)) / 2,
                             fonts_.bold.centeredY(disabledBtn.y, bh, 24), 24, kGray);
            drawHints(c, {{kIconL2R2, tr(Str::Sections)}, {kIconOptions, tr(Str::Settings)}});
        } else {
            masterConnectBtn_ = {cx - bw / 2, 574, bw, bh};
            c.fillRect(masterConnectBtn_, isGfn ? rgba(118, 185, 0, 230) : kGreen, bh / 2);
            c.strokeRect({masterConnectBtn_.x - 4, masterConnectBtn_.y - 4, masterConnectBtn_.w + 8, masterConnectBtn_.h + 8}, kWhite, 3, bh / 2 + 4);
            const std::string lbl = fonts_.bold.fit(tr(Str::ConnectAccount), 24, bw - 36);
            fonts_.bold.draw(c, lbl, masterConnectBtn_.x + (bw - fonts_.bold.measure(lbl, 24)) / 2,
                             fonts_.bold.centeredY(masterConnectBtn_.y, bh, 24), 24, kWhite);
            drawHints(c, {{kIconCross, tr(Str::ConnectAccount)}, {kIconL2R2, tr(Str::Sections)}, {kIconOptions, tr(Str::Settings)}});
        }
        drawPads(c);
        drawToast(c, nowMs);
        return;
    }
    const GameTile* focus = focusedTile();
    c.clear(kBg);
    std::string hero;
    if (focus && !focus->isShowAllTile) {
        hero = focus->heroUrl;
        bool hadFocusHero = !hero.empty();
        if (hero.empty() && !focus->productId.empty()) {
            auto it = detailInfo_.find(focus->productId);
            if (it != detailInfo_.end() && !it->second.heroUrl.empty()) {
                hero = it->second.heroUrl;
            }
        }
        if (hero.empty()) {
            const std::string focusKey =
                !focus->productId.empty() ? focus->productId
                                          : (!focus->titleId.empty() ? focus->titleId : focus->xboxTitleId);
            const bool alreadyMissed = !focusKey.empty() && focusKey == heroLookupMissKey_ &&
                                       heroLookupEpoch_ == heroLookupMissEpoch_;
            if (!alreadyMissed) {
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
                    heroLookupMissKey_.clear();
                } else if (!focusKey.empty()) {
                    heroLookupMissKey_ = focusKey;
                    heroLookupMissEpoch_ = heroLookupEpoch_;
                }
            }
        }
        if (!hadFocusHero && !hero.empty()) {
            syncHeroToRowsLocked(focus->productId, focus->titleId, hero);
        }
    }
    drawHero(c, nowMs, hero, false);

    if (rows_.empty()) {
        emptyHomeCenterBtn_ = {};
        emptyHomeLoftBtn_ = {};
        if (!accountStatus_.xboxConnected && !accountStatus_.gfnConnected && !loading_) {
            drawCentered(c, fonts_.semibold, tr(Str::OnboardingSubtitle), 420, 28, kGray);
            const int bw = 360, bh = 68, gap = 28;
            const int totalW = settings_.loftEnabled ? (bw * 2 + gap) : bw;
            const int bx = (kW - totalW) / 2;
            const int by = 500;
            emptyHomeCenterBtn_ = {bx, by, bw, bh};
            const bool f0 = (emptyHomeFocus_ == 0 || !settings_.loftEnabled);
            c.fillRect(emptyHomeCenterBtn_, f0 ? kGreen : rgba(255, 255, 255, 22), 14);
            if (f0) c.strokeRect({bx - 4, by - 4, bw + 8, bh + 8}, kWhite, 3, 18);
            std::string cLbl = fonts_.semibold.fit(tr(Str::OpenAccountCenter), 24, bw - 32);
            fonts_.semibold.draw(c, cLbl, bx + (bw - fonts_.semibold.measure(cLbl, 24)) / 2,
                                 fonts_.semibold.centeredY(by, bh, 24), 24, kWhite);
            if (settings_.loftEnabled) {
                const int lx = bx + bw + gap;
                emptyHomeLoftBtn_ = {lx, by, bw, bh};
                const bool f1 = (emptyHomeFocus_ == 1);
                c.fillRect(emptyHomeLoftBtn_, f1 ? rgba(59, 130, 246, 220) : rgba(255, 255, 255, 22), 14);
                if (f1) c.strokeRect({lx - 4, by - 4, bw + 8, bh + 8}, kWhite, 3, 18);
                std::string lLbl = fonts_.semibold.fit("PSBox Loft", 24, bw - 32);
                fonts_.semibold.draw(c, lLbl, lx + (bw - fonts_.semibold.measure(lLbl, 24)) / 2,
                                     fonts_.semibold.centeredY(by, bh, 24), 24, kWhite);
            }
            drawHints(c, {{kIconCross, tr(Str::Select)}, {kIconL2R2, tr(Str::Sections)}, {kIconOptions, tr(Str::Settings)}});
        } else {
            drawCentered(c, fonts_.semibold, tr(Str::NoGames), 500, 32, kGray);
            drawHints(c, {{kIconL2R2, tr(Str::Sections)}, {kIconOptions, tr(Str::Settings)}});
        }
        c.fillRect({0, 0, kW, 140}, kBg);
        c.gradientV({0, 140, kW, 16}, kBg, withAlpha(kBg, 0));
        drawTopBar(c);
        drawTabs(c);
        {
            constexpr int kGridW = kLibraryCols * kCardPitch - kCardGap;
            const int left = (kW - kGridW) / 2;
            drawLoadingBar(c, left, 112, 420, nowMs);
        }
        drawPads(c);
        drawToast(c, nowMs);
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
                meta += (meta.empty() ? "" : "  \xE2\x80\xA2  ") + localizeGenre(focus->categories[i]);
            int metaX = kLeft;
            int metaW = kContentW - 40;
            if (accountStatus_.gfnConnected || focus->provider == provider::ProviderKind::GeForceNow) {
                int pillW = drawProviderPill(c, kLeft, 253, *focus, 30);
                metaX += pillW + 16;
                metaW = std::max(120, metaW - pillW - 16);
            }
            if (isGfnUnownedLocked(*focus)) {
                const char* lockLbl = tr(isFreeGameLocked(*focus) ? Str::Free : Str::BuyBadge);
                const int lw = std::max(96, 30 + fonts_.bold.measure(lockLbl, 14) + 14);
                Rect lp{metaX, 253, lw, 30};
                c.fillRect(lp, rgba(48, 36, 12, 220), 15);
                c.strokeRect(lp, rgba(253, 224, 71, 180), 1, 15);
                drawBag(c, lp.x + 14, lp.y + 15, rgba(253, 224, 71), 0.50f);
                fonts_.bold.draw(c, lockLbl, lp.x + 25, fonts_.bold.centeredY(lp.y, lp.h, 14), 14, rgba(253, 224, 71));
                metaX += lw + 14;
                metaW = std::max(120, metaW - lw - 14);
            }
            fonts_.regular.drawTruncated(c, meta, metaX, 256, 24, metaW, kGray);
            auto desc = fonts_.regular.wrap(focus->description, 22, kContentW - 80, 2);
            const int descStep = fonts_.scaleMetric(32);
            for (size_t i = 0; i < desc.size(); ++i)
                fonts_.regular.draw(c, desc[i], kLeft, 304 + static_cast<int>(i) * descStep, 22, kGray);
        }

        const size_t rIdx = static_cast<size_t>(std::clamp(focusRow_, 0, static_cast<int>(rows_.size()) - 1));
        const GameRow& row = rows_[rIdx];
        const int curCol = std::clamp(focusCol_[rIdx], 0, std::max(0, static_cast<int>(row.tiles.size()) - 1));

        // Category header + (current / total) indicator
        const std::string rowTitle = displayRowTitle(row.title);
        fonts_.bold.draw(c, rowTitle, kLeft, 456, 34, kWhite);
        const int titleW = fonts_.bold.measure(rowTitle, 34);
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
            if (t.isShowAllTile) {
                c.fillRect({x, kCardY, kCard43, kCard43}, rgba(18, 34, 22, 240), 16);
                c.strokeRect({x, kCardY, kCard43, kCard43}, rgba(118, 185, 0, isFocused ? 255 : 150), isFocused ? 3 : 2, 16);
                const int cx = x + kCard43 / 2;
                const int cy = kCardY + kCard43 / 2 - 28;
                c.fillCircle(cx, cy, 38, rgba(118, 185, 0, isFocused ? 72 : 42));
                c.strokeCircle(cx, cy, 38, 2.5f, rgba(118, 185, 0, isFocused ? 255 : 190));
                c.fillRect({cx - 14, cy - 2, 28, 4}, kWhite, 2);
                c.fillRect({cx - 2, cy - 14, 4, 28}, kWhite, 2);
                const std::string saLbl = fonts_.bold.fit(tr(Str::ShowAll), 26, kCard43 - 32);
                fonts_.bold.draw(c, saLbl, cx - fonts_.bold.measure(saLbl, 26) / 2, cy + 54, 26, kWhite);
                if (t.showAllTotalCount > 0) {
                    const std::string cnt = std::to_string(t.showAllTotalCount);
                    const int cw = std::max(60, fonts_.semibold.measure(cnt, 18) + 28);
                    Rect pill{cx - cw / 2, cy + 94, cw, 30};
                    c.fillRect(pill, rgba(118, 185, 0, 56), 15);
                    c.strokeRect(pill, rgba(118, 185, 0, 145), 1, 15);
                    fonts_.semibold.draw(c, cnt, pill.x + (pill.w - fonts_.semibold.measure(cnt, 18)) / 2,
                                         fonts_.semibold.centeredY(pill.y, pill.h, 18), 18, rgba(220, 252, 231));
                }
                if (isFocused) c.strokeRect({x - 8, kCardY - 8, kCard43 + 16, kCard43 + 16}, kWhite, 6, 20);
                continue;
            }
            if (auto img = images_.get(t.tileUrl, kCard43, kCard43)) {
                c.drawImage(*img, x, kCardY, 255, 16);
            } else {
                c.fillRect({x, kCardY, kCard43, kCard43}, kPanel, 16);
                auto wrapped = fonts_.semibold.wrap(t.name, 22, kCard43 - 24, 3);
                for (size_t li = 0; li < wrapped.size(); ++li)
                    fonts_.semibold.draw(c, wrapped[li], x + 12, kCardY + 24 + static_cast<int>(li) * 30, 22, kGray);
            }
            const bool isGfnBuy43 = isGfnUnownedLocked(t);
            if (isGfnBuy43) c.fillRect({x, kCardY, kCard43, kCard43}, rgba(0, 0, 0, 130), 16);
            if (hidden_.count(t.productId)) c.fillRect({x, kCardY, kCard43, kCard43}, rgba(0, 0, 0, 120), 16);
            const bool isWishlisted43 = !t.productId.empty() && wishlist_.count(t.productId) > 0;
            if (isWishlisted43) {
                c.fillCircle(x + kCard43 - 24, kCardY + 24, 14, rgba(10, 20, 35, 230));
                c.strokeCircle(x + kCard43 - 24, kCardY + 24, 14, 1.5f, rgba(40, 140, 255, 180));
                if (!drawPixelStarIcon(c, x + kCard43 - 24.0f, kCardY + 24.0f, 18, rgba(50, 160, 255))) {
                    drawStar(c, x + kCard43 - 24, kCardY + 24, 7.5f, rgba(50, 160, 255));
                }
            }
            if (isGfnBuy43) {
                drawLock(c, isWishlisted43 ? x + kCard43 - 58 : x + kCard43 - 34, isWishlisted43 ? kCardY + 21 : kCardY + 30);
            }
            if (t.provider == provider::ProviderKind::GeForceNow) {
                drawStoreBadge(c, x + kCard43 - 10, kCardY + kCard43 - 50, 40,
                               t.storePlatform.empty() ? "NVIDIA" : t.storePlatform, false, 255);
            } else if (accountStatus_.gfnConnected) {
                drawStoreBadge(c, x + kCard43 - 10, kCardY + kCard43 - 50, 40, "xbox", false, 255);
            }
            if (isGfnBuy43) {
                auto price = prices_.find(t.productId);
                std::string label = isFreeGameLocked(t) ? std::string(tr(Str::Free))
                                  : price != prices_.end() ? price->second.now
                                                           : std::string(tr(Str::BuyBadge));
                int tw = fonts_.bold.measure(label, 14);
                int bw = std::min(kCard43 - 76, 26 + tw + 12);
                if (bw < 26 + tw + 12) label = fonts_.bold.fit(label, 14, bw - 30);
                Rect pBadge{x + 12, kCardY + kCard43 - 42, bw, 30};
                c.fillRect(pBadge, rgba(16, 124, 16, 235), 6);
                drawBag(c, pBadge.x + 13, pBadge.y + pBadge.h / 2, kWhite, 0.62f);
                fonts_.bold.draw(c, label, pBadge.x + 24, fonts_.bold.centeredY(pBadge.y, pBadge.h, 14), 14, kWhite);
            }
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
                      {kIconL2R2, tr(Str::Sections)},
                      {kIconOptions, tr(Str::Settings)}});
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
            const std::string heroHeading = focus->isShowAllTile ? displayRowTitle(focus->name) : focus->name;
            auto title = fonts_.bold.wrap(heroHeading, heroTitlePx, 1100, 1);
            if (!title.empty()) fonts_.bold.draw(c, title[0], kMargin, 206, heroTitlePx, titleColor);
            if (focus->isShowAllTile) {
                std::string meta = tr(Str::ShowAll);
                if (focus->showAllTotalCount > 0) meta += "  \xE2\x80\xA2  " + gamesCount(focus->showAllTotalCount);
                fonts_.regular.drawTruncated(c, meta, kMargin, 288, 24, 960, grayColor);
            } else {
                std::string meta = focus->publisher;
                for (size_t i = 0; i < focus->categories.size() && i < 2; ++i)
                    meta += (meta.empty() ? "" : "  \xE2\x80\xA2  ") + localizeGenre(focus->categories[i]);
                int metaX = kMargin;
                int metaW = 960;
                if (accountStatus_.gfnConnected || focus->provider == provider::ProviderKind::GeForceNow) {
                    int pillW = drawProviderPill(c, kMargin, 285, *focus, 30, static_cast<int>(255 * heroAlpha));
                    metaX += pillW + 16;
                    metaW = std::max(120, metaW - pillW - 16);
                }
                if (isGfnUnownedLocked(*focus)) {
                    const int alpha = static_cast<int>(255 * heroAlpha);
                    const char* lockLbl = tr(isFreeGameLocked(*focus) ? Str::Free : Str::BuyBadge);
                    const int lw = std::max(96, 30 + fonts_.bold.measure(lockLbl, 14) + 14);
                    Rect lp{metaX, 285, lw, 30};
                    c.fillRect(lp, rgba(48, 36, 12, static_cast<int>(220 * heroAlpha)), 15);
                    c.strokeRect(lp, rgba(253, 224, 71, static_cast<int>(180 * heroAlpha)), 1, 15);
                    drawBag(c, lp.x + 14, lp.y + 15, rgba(253, 224, 71, alpha), 0.50f);
                    fonts_.bold.draw(c, lockLbl, lp.x + 25, fonts_.bold.centeredY(lp.y, lp.h, 14), 14, rgba(253, 224, 71, alpha));
                    metaX += lw + 14;
                    metaW = std::max(120, metaW - lw - 14);
                }
                fonts_.regular.drawTruncated(c, meta, metaX, 288, 24, metaW, grayColor);
                auto desc = fonts_.regular.wrap(focus->description, 22, 860, 2);
                const int descStep = fonts_.scaleMetric(32);
                for (size_t i = 0; i < desc.size(); ++i)
                    fonts_.regular.draw(c, desc[i], kMargin, 334 + static_cast<int>(i) * descStep, 22, grayColor);
            }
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
                const std::string rowTitle = displayRowTitle(row.title);
                fonts_.bold.draw(c, rowTitle, gridLeft, hy + 8, 34, kWhite);
                int w = fonts_.bold.measure(rowTitle, 34);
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
            const std::string rowTitle = displayRowTitle(row.title);
            fonts_.semibold.draw(c, rowTitle, kMargin, y, 30, kWhite);
            if (static_cast<int>(r) == focusRow_ && !row.tiles.empty()) {
                const bool hasShowAll = row.tiles.back().isShowAllTile;
                const size_t realCount = hasShowAll ? (row.tiles.size() - 1) : row.tiles.size();
                const int curCol = focusCol_[r];
                const std::string posLabel = (hasShowAll && static_cast<size_t>(curCol) >= realCount)
                                                 ? std::string(tr(Str::ShowAll))
                                                 : (std::to_string(curCol + 1) + " / " + std::to_string(realCount));
                const int titleW = fonts_.semibold.measure(rowTitle, 30);
                fonts_.semibold.draw(c, posLabel, kMargin + titleW + 18, y + 7, 21, kDim);
            }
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
    std::vector<Hint> homeHints = {{kIconCross, tr(Str::Select)}};
    if (!focus || !focus->isShowAllTile)
        homeHints.push_back({kIconSquare, tr(focus && hidden_.count(focus->productId) ? Str::Unhide : Str::Hide)});
    homeHints.push_back({kIconTriangle, tr(Str::TabSearch)});
    homeHints.push_back({kIconL3, tr(Str::RefreshLibrary)});
    homeHints.push_back({kIconL2R2, tr(Str::Sections)});
    homeHints.push_back({kIconTouchpad, tr(Str::SupportProject)});
    homeHints.push_back({kIconOptions, tr(Str::Settings)});
    drawHints(c, homeHints);
    drawPads(c);
    drawToast(c, nowMs);
}

void AppUi::drawDetails(Canvas& c, uint64_t nowMs) {
    const GameTile* g = &detail_;
    playRect_ = {};
    achRect_ = {};
    claimRect_ = {};
    detailStoreRect_ = {};
    detailOwnRect_ = {};
    detailFavRect_ = {};
    detailSettingsRect_ = {};
    c.clear(kBg);
    if (g->productId.empty() && g->titleId.empty()) return;
    const int margin = compact43_ ? 264 : kMargin;
    const int rightEdge = compact43_ ? 1656 : (kW - kMargin);
    const int kCover = compact43_ ? 340 : 420;
    const int textMaxW = compact43_ ? 920 : 960;
    const int descMaxW = compact43_ ? 880 : 880;
    // Without its hero art (games to buy, search results, or not downloaded
    // yet): the cover on the right, never another game's backdrop.
    const bool isGfnBuyableCover = isGfnUnownedLocked(*g);
    const Rect cover{rightEdge - kCover, 170, kCover, kCover};
    if (!drawHero(c, nowMs, g->heroUrl, true)) {
        // No hero art (yet): the cover, until the art arrives and fades in.
        drawBackground(c);
        if (!isGfnBuyableCover && (g->playable || !g->purchasable || isFreeGameLocked(*g))) {  // paid games show their QR code there instead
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
    if (accountStatus_.gfnConnected || g->provider == provider::ProviderKind::GeForceNow) {
        drawProviderPill(c, margin, y + 2, *g, fonts_.scaleMetric(32));
        y += fonts_.scaleMetric(44);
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
    for (const auto& cat : g->categories) cats += (cats.empty() ? "" : "  \xE2\x80\xA2  ") + localizeGenre(cat);
    if (g->mouseKeyboard) cats += std::string(cats.empty() ? "" : "  \xE2\x80\xA2  ") + tr(Str::MouseKeyboardSupport);
    if (!cats.empty()) {
        int catX = margin;
        if (g->mouseKeyboard) {
            ensureKbmIconLoaded();
            if (kbmIconDetail_.w > 0 && kbmIconDetail_.h > 0) {
                const int iconY = y + std::max(0, (fonts_.scaleMetric(30) - kbmIconDetail_.h) / 2);
                c.drawImage(kbmIconDetail_, catX, iconY);
                catX += kbmIconDetail_.w + 10;
            }
        }
        fonts_.regular.drawTruncated(c, cats, catX, y, 24, std::max(1, textMaxW - (catX - margin)), kDim);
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
    const bool isGfnBuyable = isGfnUnownedLocked(*g);
    // Shorter for a free or purchasable game, whose page also has the hint and Play/price below.
    int descLines = ((!effectivePlayable && !g->playable && (isF2P || g->purchasable)) || isGfnBuyable) ? 3 : 6;
    if (settings_.uiScale > 0) descLines = std::max(2, descLines - 1);
    if (loftLabel) descLines = std::max(2, descLines - 1);
    const int descStep = fonts_.scaleMetric(34);
    for (const auto& line : fonts_.regular.wrap(g->description, 24, descMaxW, descLines)) {
        fonts_.regular.draw(c, line, margin, y, 24, kGray);
        y += descStep;
    }
    if (g->provider == provider::ProviderKind::XboxCloud && !effectivePlayable && !g->playable &&
        (isF2P || g->purchasable)) {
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
        if (g->provider == provider::ProviderKind::GeForceNow) {
            msg = tr(g->purchasable ? Str::BuyToPlay : Str::NotPlayable);
            msg += std::string(" • ") + (g->storePlatform.empty() ? tr(Str::GeForceNowName) : g->storePlatform);
        } else if (isModernWarfareIII)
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
    const bool isGfnDetail = (g->provider == provider::ProviderKind::GeForceNow);
    const bool gfnManuallyOwned = isGfnDetail && !g->productId.empty() && gfnOwned_.count(g->productId) > 0;
    const bool showGfnOwnToggle = isGfnDetail && (isGfnBuyable || gfnManuallyOwned);
    const bool hasAchievements = !isGfnDetail && !g->xboxTitleId.empty();
    const bool hasMultiStore = isGfnDetail && g->storeVariants.size() > 1;
    const bool playFocused = (detailButtonFocus_ == 0);
    const bool achFocused = (detailButtonFocus_ == 1 && hasAchievements);
    const bool storeFocused = (detailButtonFocus_ == 1 && hasMultiStore);
    const int ownFocusIdx = (hasAchievements || hasMultiStore) ? 2 : 1;
    const bool ownFocused = showGfnOwnToggle && (detailButtonFocus_ == ownFocusIdx);
    const int favFocusIdx = ownFocusIdx + (showGfnOwnToggle ? 1 : 0);
    const int setFocusIdx = favFocusIdx + 1;
    const Color playAccent = isGfnDetail ? rgba(118, 185, 0) : kGreen;
    const Color playDim = isGfnDetail ? rgba(82, 130, 0, 175) : rgba(16, 124, 65, 140);

    // For unowned purchasable GFN titles: show regional price, "Buy to play" + store name,
    // and store QR code so the user is never misled into thinking an unowned game is already owned.
    if (isGfnBuyable) {
        int ty = y + 18;
        if (auto price = prices_.find(g->productId); price != prices_.end() && !price->second.now.empty()) {
            int px = margin;
            fonts_.bold.draw(c, price->second.now, px, ty, 48, kWhite);
            px += fonts_.bold.measure(price->second.now, 48) + 22;
            if (!price->second.was.empty()) {
                int w = fonts_.semibold.measure(price->second.was, 28);
                fonts_.semibold.draw(c, price->second.was, px, ty + 14, 28, kDim);
                c.line(static_cast<float>(px), static_cast<float>(ty + 30), static_cast<float>(px + w),
                       static_cast<float>(ty + 30), 2, kDim);
            }
            ty += 66;
        }
        drawBag(c, margin + 12, ty + 15, rgba(118, 185, 0));
        std::string buyLine = std::string(tr(Str::BuyToPlay));
        if (!g->storePlatform.empty()) {
            buyLine += "  \xE2\x80\xA2  ";
            buyLine += gfnStoreDisplayName(g->storePlatform);
        }
        fonts_.semibold.draw(c, buyLine, margin + 36, ty, 26, kWhite);
        y = ty + 42;
        const std::string storeDisplay = g->storePlatform.empty() ? std::string("PC") : gfnStoreDisplayName(g->storePlatform);
        const std::string notOwnedNotice = trf(Str::GfnNotOwnedNotice, storeDisplay);
        for (const auto& line : fonts_.regular.wrap(notOwnedNotice, 21, textMaxW, 2)) {
            fonts_.regular.draw(c, line, margin, y, 21, rgba(253, 224, 71));
            y += fonts_.scaleMetric(28);
        }

        std::string storeUrl;
        const std::string storeTok = gfnStoreTokenLower(g->storePlatform);
        if (!storeTok.empty()) {
            if (auto it = gfnStoreUrls_.find(g->productId + "|" + storeTok);
                it != gfnStoreUrls_.end() && !it->second.empty()) {
                storeUrl = it->second;
            }
        }
        if (storeUrl.empty()) {
            if (auto it = gfnStoreUrls_.find(g->productId); it != gfnStoreUrls_.end() && !it->second.empty()) {
                storeUrl = it->second;
            } else {
                for (const auto& sv : g->storeVariants) {
                    if (sv.store == g->storePlatform && !sv.storeUrl.empty()) {
                        storeUrl = sv.storeUrl;
                        break;
                    }
                }
            }
            if (storeUrl.empty()) {
                storeUrl = gfn::buildGfnStorePurchaseUrl(g->name, g->storePlatform, settings_.storeCountry);
            }
        }
        Rect box = drawQr(c, storeUrl, rightEdge, 190, compact43_ ? 320 : 400);
        if (box.w > 0) {
            const char* scan = tr(Str::ScanToBuy);
            int sw = fonts_.semibold.measure(scan, 24);
            fonts_.semibold.draw(c, scan, box.x + (box.w - sw) / 2, box.y + box.h + 18, 24, kWhite);
        }
    }

    const bool opensLauncher = g->titleId == "CALLOFDUTYHQ";
    const auto playLabel = isGfnBuyable ? Str::GfnAlreadyOwnLaunch
                                        : (opensLauncher ? Str::OpenCallOfDutyLauncher : Str::Play);
    if (opensLauncher) {
        for (const auto& line : fonts_.regular.wrap(tr(Str::CallOfDutyLauncherAccess), 24, textMaxW, 2)) {
            fonts_.regular.draw(c, line, margin, y + 12, 24, kGray);
            y += fonts_.scaleMetric(30);
        }
    }
    const int playTextPx = isGfnBuyable ? 24 : 32;
    const int playTextW = fonts_.semibold.measure(tr(playLabel), playTextPx);
    int playW = isGfnBuyable ? std::max(270, 60 + playTextW + 32)
                             : std::max(300, 108 + playTextW + 36);
    const int playH = isGfnBuyable ? 64 : 76;
    const int playY = std::min(std::max(y + 24, isGfnBuyable ? 680 : 620), kH - 108 - playH);
    Rect play{margin, playY, playW, playH};
    playRect_ = play;
    if (isGfnBuyable) {
        // Muted neutral button with padlock (NOT bright green "Play") for users who already own it on an unsynced PC store.
        if (playFocused) {
            c.strokeRect({play.x - 6, play.y - 6, play.w + 12, play.h + 12}, kWhite, 3, 38);
            c.fillRect(play, rgba(55, 62, 72, 235), 32);
        } else {
            c.fillRect(play, rgba(36, 40, 48, 210), 32);
            c.strokeRect(play, rgba(255, 255, 255, 75), 1, 32);
        }
        const int contentW = 24 + 14 + playTextW;
        const int startX = play.x + (play.w - contentW) / 2;
        drawLock(c, startX + 12, play.y + play.h / 2 - 4);
        fonts_.semibold.draw(c, tr(playLabel), startX + 24 + 14,
                             fonts_.semibold.centeredY(play.y, play.h, playTextPx), playTextPx, kWhite);
    } else {
        if (playFocused) {
            c.strokeRect({play.x - 7, play.y - 7, play.w + 14, play.h + 14}, kWhite, 4, 45);
            c.fillRect(play, playAccent, 38);
        } else {
            c.fillRect(play, playDim, 38);
        }
        float tx = play.x + 70, ty = play.y + play.h / 2.0f;
        c.line(tx - 8, ty - 13, tx - 8, ty + 13, 4, kWhite);
        c.line(tx - 8, ty - 13, tx + 13, ty, 4, kWhite);
        c.line(tx - 8, ty + 13, tx + 13, ty, 4, kWhite);
        fonts_.semibold.draw(c, tr(playLabel), play.x + 108, fonts_.semibold.centeredY(play.y, play.h, 32), 32, kWhite);
    }

    int nextBadgeX = play.x + play.w + 20;

    // Quick GFN Store / Variant selector (< Steam / Epic / GOG >) beside Play
    if (hasMultiStore) {
        std::string curStore = g->storePlatform.empty() ? std::string("STEAM") : g->storePlatform;
        std::string selectorText = "\xE2\x80\xB9  " + curStore + "  \xE2\x80\xBA";
        int sw = std::max(176, fonts_.semibold.measure(selectorText, 24) + 52);
        Rect sBtn{nextBadgeX, play.y + (play.h - 60) / 2, sw, 60};
        detailStoreRect_ = sBtn;
        c.fillRect(sBtn, storeFocused ? rgba(118, 185, 0, 55) : rgba(255, 255, 255, 24), 30);
        if (storeFocused) {
            c.strokeRect({sBtn.x - 5, sBtn.y - 5, sBtn.w + 10, sBtn.h + 10}, kWhite, 3, 35);
        } else {
            c.strokeRect(sBtn, rgba(255, 255, 255, 65), 1, 30);
        }
        int tw = fonts_.semibold.measure(selectorText, 24);
        fonts_.semibold.draw(c, selectorText, sBtn.x + (sBtn.w - tw) / 2,
                             fonts_.semibold.centeredY(sBtn.y, sBtn.h, 24), 24, kWhite);
        nextBadgeX += sBtn.w + 16;
    }

    // Achievements button beside Play (Xbox only)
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
        nextBadgeX += achBtn.w + 18;
    }

    // GFN "+ My games" / "In my games ✓" ownership toggle button
    if (showGfnOwnToggle) {
        const char* ownLabel = tr(gfnManuallyOwned ? Str::GfnUnmarkOwned : Str::GfnMarkOwned);
        int ow = std::max(180, fonts_.semibold.measure(ownLabel, 22) + 44);
        Rect ownBtn{nextBadgeX, play.y + (play.h - 60) / 2, ow, 60};
        if (ownBtn.x + ownBtn.w <= rightEdge) {
            detailOwnRect_ = ownBtn;
            c.fillRect(ownBtn, gfnManuallyOwned ? rgba(22, 101, 52, 210) : rgba(255, 255, 255, 24), 30);
            if (ownFocused) c.strokeRect({ownBtn.x - 5, ownBtn.y - 5, ownBtn.w + 10, ownBtn.h + 10}, kWhite, 3, 35);
            else c.strokeRect(ownBtn, gfnManuallyOwned ? rgba(74, 222, 128, 200) : rgba(255, 255, 255, 65), 1, 30);
            int tw = fonts_.semibold.measure(ownLabel, 22);
            fonts_.semibold.draw(c, ownLabel, ownBtn.x + (ownBtn.w - tw) / 2,
                                 fonts_.semibold.centeredY(ownBtn.y, ownBtn.h, 22), 22, kWhite);
            nextBadgeX += ownBtn.w + 16;
        }
    }

    // Clean accessible Favorite & Per-Game Settings circular action pills beside Play
    {
        const bool isFav = favorites_.count(g->productId) > 0;
        Rect favBtn{nextBadgeX, play.y + (play.h - 60) / 2, 60, 60};
        if (favBtn.x + favBtn.w <= rightEdge) {
            detailFavRect_ = favBtn;
            const bool fOn = (detailButtonFocus_ == favFocusIdx);
            c.fillRect(favBtn, isFav ? rgba(217, 119, 6, 175) : rgba(255, 255, 255, 24), 30);
            if (fOn) c.strokeRect({favBtn.x - 5, favBtn.y - 5, favBtn.w + 10, favBtn.h + 10}, kWhite, 3, 35);
            else c.strokeRect(favBtn, isFav ? rgba(251, 191, 36, 200) : rgba(255, 255, 255, 60), 1, 30);
            if (!drawPixelStarIcon(c, favBtn.x + 30.0f, favBtn.y + 30.0f, 28, isFav ? rgba(254, 240, 138) : kWhite)) {
                drawStar(c, favBtn.x + 30.0f, favBtn.y + 30.0f, 13.0f, isFav ? rgba(254, 240, 138) : kWhite);
            }
            nextBadgeX += 72;
        }
        Rect setBtn{nextBadgeX, play.y + (play.h - 60) / 2, 60, 60};
        if (setBtn.x + setBtn.w <= rightEdge) {
            detailSettingsRect_ = setBtn;
            const bool sOn = (detailButtonFocus_ == setFocusIdx);
            c.fillRect(setBtn, rgba(255, 255, 255, 24), 30);
            if (sOn) c.strokeRect({setBtn.x - 5, setBtn.y - 5, setBtn.w + 10, setBtn.h + 10}, kWhite, 3, 35);
            else c.strokeRect(setBtn, rgba(255, 255, 255, 60), 1, 30);
            const float gcx = setBtn.x + 30.0f, gcy = setBtn.y + 30.0f;
            if (!drawPixelGearIcon(c, gcx, gcy, 30, kWhite)) {
                for (int a = 0; a < 6; ++a) {
                    const float ang = a * (3.14159265f / 3.0f);
                    c.line(gcx + 8.0f * std::cos(ang), gcy + 8.0f * std::sin(ang),
                           gcx + 14.0f * std::cos(ang), gcy + 14.0f * std::sin(ang), 3.2f, kWhite);
                }
                c.strokeCircle(gcx, gcy, 9.5f, 3.0f, kWhite);
                c.fillCircle(gcx, gcy, 4.0f, rgba(24, 28, 30));
            }
            nextBadgeX += 76;
        }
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
    const Str crossHint = achFocused   ? Str::Achievements
                        : storeFocused ? Str::Select
                        : ownFocused   ? (gfnManuallyOwned ? Str::GfnUnmarkOwned : Str::GfnMarkOwned)
                                       : playLabel;
    std::vector<Hint> hints = {
        {kIconCross, tr(crossHint)},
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

void AppUi::ensureLaunchingAvatarLoaded() const {
    if (launchingAvatarReady_) return;
    launchingAvatarReady_ = true;
    launchingSofaId_ = "sofa_leather";
    launchingSofaPrimary_ = 0;
    launchingSofaSecondary_ = 0;
    auto pickSofaFromMap = [&](const loft::LoftMap& map) {
        for (const auto& item : map.placedItems()) {
            if (loft::isSofaId(item.catalogId)) {
                launchingSofaId_ = item.catalogId;
                launchingSofaPrimary_ = item.appearance ? item.appearance->primary : item.primaryColor;
                launchingSofaSecondary_ = item.appearance ? item.appearance->secondary : item.secondaryColor;
                break;
            }
        }
    };
    auto pickSofaFromSnapshot = [&](const json::Value& snap) {
        const auto& placements = snap["placements"];
        if (!placements.isArray()) return;
        for (const auto& row : placements.items()) {
            if (!row.isObject()) continue;
            std::string catId;
            Color prim = 0;
            Color sec = 0;
            loft::decodeFurnitureVariantKey(row["item"].str(), catId, prim, sec);
            if (loft::isSofaId(catId)) {
                launchingSofaId_ = catId;
                launchingSofaPrimary_ = prim;
                launchingSofaSecondary_ = sec;
                break;
            }
        }
    };
    loft::AvatarConfig cfg;
    if (loft_ && loft_->isOpened()) {
        cfg = loft_->map().avatarConfig();
        pickSofaFromMap(loft_->map());
    } else if (onlineLoft_ && !loftSnapshot_.isNull()) {
        if (loftSnapshot_["avatarConfig"].isObject()) {
            cfg = loft::LoftMap::avatarFromJson(loftSnapshot_["avatarConfig"]);
        } else if (loft_) {
            cfg = loft_->map().avatarConfig();
        }
        pickSofaFromSnapshot(loftSnapshot_);
    } else if (loft_) {
        cfg = loft_->map().avatarConfig();
        pickSofaFromMap(loft_->map());
    } else {
        const std::string path = resolvedLoftProfilePathLocked();
        if (!path.empty()) {
            loft::LoftMap tmp;
            if (tmp.loadFromFile(path)) {
                cfg = tmp.avatarConfig();
                pickSofaFromMap(tmp);
            }
        }
    }
    launchingAvatarImg_ = loft::LoftRenderer::renderAvatarSprite(cfg, loft::Facing::Down, 96, /*sitting=*/true);
}

void AppUi::drawLaunching(Canvas& c, uint64_t nowMs, bool forTvPreview) {
    if (!forTvPreview) launchingLoftRect_ = {};
    c.clear(kBg);
    if (auto hero = images_.get(launching_.heroUrl, kW, kH)) c.drawImage(*hero, 0, 0);
    c.fillRect({0, 0, kW, kH}, rgba(0, 0, 0, forTvPreview ? 185 : 175));
    if (forTvPreview) {
        drawSpinner(c, kW / 2.0f, 326, 52, nowMs);
        drawCentered(c, fonts_.bold, launching_.name, 434, 68, kWhite);
        drawCentered(c, fonts_.semibold, tr(Str::GettingReady), 532, 42, kGray);
        drawCentered(c, fonts_.semibold, status_, 612, 42, rgba(187, 247, 208, 255));
        return;
    }
    const bool showQueueLoft = canEnterQueueLoft();
    const int yShift = showQueueLoft ? -56 : 0;
    drawSpinner(c, kW / 2.0f, static_cast<float>(396 + yShift), 40, nowMs);
    drawCentered(c, fonts_.bold, launching_.name, 474 + yShift, 48, kWhite);
    drawCentered(c, fonts_.semibold, tr(Str::GettingReady), 548 + yShift, 30, kGray);
    drawCentered(c, fonts_.regular, status_, 602 + yShift, 26, kDim);
    if (showQueueLoft) {
        ensureLaunchingAvatarLoaded();
        const int cx = kW / 2;

        // Soft ground shadow directly on the darkened hero art (no banner card or inner box).
        c.fillRect({cx - 78, 706, 156, 16}, rgba(0, 0, 0, 75), 8);
        c.fillRect({cx - 56, 709, 112, 10}, rgba(0, 0, 0, 95), 5);

        // Real Loft pixel-art sofa sprite + player's seated avatar + tiny glowing handheld.
        loft::LoftRenderer::drawSofaFrontSprite(
            c, {cx - 74, 650, 148, 64},
            launchingSofaId_, launchingSofaPrimary_, launchingSofaSecondary_);
        const int bobY = static_cast<int>(std::lround(std::sin(static_cast<double>(nowMs) * 0.0045) * 1.8));
        if (launchingAvatarImg_.w > 0 && launchingAvatarImg_.h > 0) {
            c.drawImage(launchingAvatarImg_, cx - launchingAvatarImg_.w / 2, 608 + bobY, 255, 0);
        }
        const int hx = cx - 12, hy = 670 + bobY;
        c.fillRect({hx, hy, 24, 14}, rgba(34, 40, 52, 255), 3);
        const bool pulse = ((nowMs / 400) % 2) == 0;
        c.fillRect({hx + 6, hy + 2, 12, 10}, pulse ? rgba(74, 222, 128, 240) : rgba(56, 189, 248, 240), 1);
        c.fillRect({hx + 2, hy + 6, 2, 2}, rgba(220, 225, 230, 255), 0);
        c.fillRect({hx + 20, hy + 5, 2, 2}, rgba(248, 113, 113, 255), 0);
        animating_ = true;

        // Standard PSBox pill button centered directly below the floating sofa/avatar.
        constexpr int by = 734, bh = 62;
        const char* lbl = tr(Str::WaitInLoft);
        const int lblW = fonts_.bold.measure(lbl, 25);
        int kw = 0;
        int glyphBlockW = 0;
        const char* key = nullptr;
        if (g_keyboardHints) {
            key = keyLabel(kIconCross);
            kw = fonts_.bold.measure(key, 15) + 18;
            glyphBlockW = kw + 14;
        } else if (input::hasGamepad()) {
            glyphBlockW = 28 + 14;
        }
        const int bw = std::clamp(lblW + glyphBlockW + 76, 320, 740);
        const int bx = cx - bw / 2;
        Rect pill{bx, by, bw, bh};
        c.fillRect(pill, rgba(255, 255, 255, 34), bh / 2);
        c.strokeRect(pill, kWhite, 3, bh / 2);

        const int startX = bx + (bw - (glyphBlockW + lblW)) / 2;
        int labelX = startX;
        if (g_keyboardHints && key) {
            Rect cap{startX, by + (bh - 28) / 2, kw, 28};
            c.fillRect(cap, rgba(255, 255, 255, 40), 6);
            c.strokeRect(cap, kWhite, 2, 6);
            fonts_.bold.draw(c, key, cap.x + 9, fonts_.bold.centeredY(cap.y, cap.h, 15), 15, kWhite);
            labelX = startX + kw + 14;
        } else if (input::hasGamepad()) {
            drawFaceButton(c, fonts_.bold, circleConfirms_ ? kIconCircle : kIconCross,
                           static_cast<float>(startX + 14), static_cast<float>(by + bh / 2), 14.0f);
            labelX = startX + 28 + 14;
        }
        fonts_.bold.draw(c, lbl, labelX, fonts_.bold.centeredY(by, bh, 25), 25, kWhite);

        // Unconstrained centered subtitle below the pill button.
        int subY = 816;
        for (const auto& line : fonts_.regular.wrap(tr(Str::WaitInLoftSubtitle), 21, compact43_ ? 1080 : 1400, 2)) {
            drawCentered(c, fonts_.regular, line, subY, 21, rgba(215, 224, 236, 225));
            subY += 28;
        }

        const int hitX = std::min(bx, cx - 80);
        const int hitR = std::max(bx + bw, cx + 80);
        launchingLoftRect_ = {hitX, 608, hitR - hitX, (by + bh) - 608};
    }
    // Helpful tips filtered dynamically for the active platform, rotating every ~7 seconds.
    const std::string platName = platform::platformName();
    const bool isPs5 = platform::isPS5();
    const bool isPs4 = platform::isPS4();
    const bool isAndroid = (platName.find("Android") != std::string::npos);
    const bool isWebOs = (platName.find("webOS") != std::string::npos);
    const bool isSwitch = (platName.find("Switch") != std::string::npos);
    const bool isDesktop = !isPs5 && !isPs4 && !isAndroid && !isWebOs && !isSwitch;

    const bool showSwitchGfnDisclaimer = isSwitch && (launching_.provider == provider::ProviderKind::GeForceNow);
    int disclaimerBottomY = 0;
    if (showSwitchGfnDisclaimer) {
        const int maxW = compact43_ ? 1080 : 1480;
        const auto dLines = fonts_.regular.wrap(tr(Str::SwitchGfnKbmDisclaimer), 19, maxW, 2);
        int widestLine = 0;
        for (const auto& line : dLines) {
            widestLine = std::max(widestLine, fonts_.regular.measure(line, 19));
        }
        const int dw = std::min(maxW + 48, widestLine + 56);
        const int dh = 18 + static_cast<int>(dLines.size()) * 26;
        const int dy = showQueueLoft ? 874 : 700;
        Rect dPill{(kW - dw) / 2, dy, dw, dh};
        c.fillRect(dPill, rgba(245, 158, 11, 24), 16);
        c.strokeRect(dPill, rgba(251, 191, 36, 115), 1, 16);
        int ly = dy + 9;
        for (const auto& line : dLines) {
            drawCentered(c, fonts_.regular, line, ly, 19, rgba(253, 230, 138, 240));
            ly += 26;
        }
        disclaimerBottomY = dy + dh;
    }

    std::vector<Str> tips;
    tips.reserve(24);
    if (caps_.touchpad) {
        tips.push_back(Str::TipTouchpadMenu);
        tips.push_back(Str::TipTouchpadMouse);
        tips.push_back(Str::TipInGameMenu);
    }
    if (isPs5) {
        tips.push_back(Str::TipDualSenseMic);
        tips.push_back(Str::TipGyroAiming);
        tips.push_back(Str::TipKeyboardMouse);
    } else if (isPs4) {
        tips.push_back(Str::TipKeyboardMouse);
    }
    if (isAndroid) {
        tips.push_back(Str::TipAndroidDualScreen);
    }
    if (isWebOs) {
        tips.push_back(Str::TipWebOsRemote);
    }
    if (isDesktop) {
        tips.push_back(Str::TipDesktopShortcuts);
        tips.push_back(Str::TipKeyboardMouse);
    }
    if (caps_.highRefresh) tips.push_back(Str::Tip120HzVideo);
    if (caps_.upscalers) tips.push_back(Str::TipFSRUpscaling);
    if (caps_.trophies) {
        tips.push_back(Str::TipNativeTrophies);
        tips.push_back(Str::TipPerGameTrophies);
    }
    if (input::hasGamepad()) {
        tips.push_back(Str::TipAnalogDeadzone);
        tips.push_back(Str::TipButtonRemap);
    }
    tips.push_back(Str::TipFreeStore);
    tips.push_back(Str::TipClaimFreeStore);
    tips.push_back(Str::TipBugReportQr);
    tips.push_back(Str::TipSupportKofi);
    tips.push_back(Str::TipCustomBitrate);
    tips.push_back(Str::TipSmartGlassWebUI);
    tips.push_back(Str::TipInstantResume);
    tips.push_back(Str::TipBackgroundSync);
    if (settings_.loftEnabled) tips.push_back(Str::TipVisitLoft);

    if (!launchingStartMs_) {
        launchingStartMs_ = nowMs;
        uint32_t titleHash = 2166136261u;
        for (char ch : launching_.name) {
            titleHash = (titleHash ^ static_cast<uint8_t>(ch)) * 16777619u;
        }
        launchingSeed_ = static_cast<size_t>(nowMs ^ titleHash);
    }
    uint64_t elapsedMs = nowMs >= launchingStartMs_ ? (nowMs - launchingStartMs_) : 0;
    size_t tipIndex = tips.empty() ? 0 : (launchingSeed_ + (elapsedMs / 7000)) % tips.size();
    if (!tips.empty()) {
        if (showSwitchGfnDisclaimer && showQueueLoft) {
            const int tipY = disclaimerBottomY + 26;
            if (tipY <= 964) drawCentered(c, fonts_.regular, tr(tips[tipIndex]), tipY, 22, kDim);
        } else {
            drawCentered(c, fonts_.regular, tr(tips[tipIndex]), showQueueLoft ? 924 : 900, 22, kDim);
        }
    }
    drawHints(c, {{kIconCircle, tr(Str::Cancel)}});
}

void AppUi::drawError(Canvas& c) {
    drawBackground(c);
    const ViewportBounds vp = uiViewportBounds(compact43_, 180, 60);
    const int panelW = std::min(errorUrl_.empty() ? 1040 : 1300, vp.contentW());
    const int qrSize = compact43_ ? 250 : 320;
    const int maxTextW = errorUrl_.empty() ? (panelW - 112) : std::max(240, panelW - qrSize - 152);
    const int errTitlePx = fitFontPx(fonts_.bold, tr(Str::ErrorTitle), compact43_ ? 38 : 44, 24, maxTextW);
    const int bodyPx = compact43_ ? 22 : 25;
    const int bodyStep = lineStepPx(fonts_.regular, bodyPx, 6);
    const int scanPx = compact43_ ? 20 : 23;
    const int scanStep = lineStepPx(fonts_.regular, scanPx, 6);
    auto lines = fonts_.regular.wrap(error_, bodyPx, maxTextW, 8);
    std::vector<std::string> qrLines;
    if (!errorUrl_.empty()) {
        qrLines = fonts_.regular.wrap(tr(Str::ScanQrToResolve), scanPx, maxTextW, 4);
    }
    int h = 52 + lineStepPx(fonts_.bold, errTitlePx, 20) + static_cast<int>(lines.size()) * bodyStep + 56;
    if (!qrLines.empty()) h += 16 + static_cast<int>(qrLines.size()) * scanStep;
    if (!errorUrl_.empty() && h < qrSize + 152) h = qrSize + 152;
    h = std::min(h, kH - 144);
    const int py = std::clamp((kH - h) / 2 - 28, 40, std::max(40, kH - 104 - h));
    Rect panel{vp.centerX() - panelW / 2, py, panelW, h};
    c.fillRect(panel, kPanel, 24);
    fonts_.bold.drawTruncated(c, tr(Str::ErrorTitle), panel.x + 56, panel.y + 44, errTitlePx, maxTextW, kWhite);
    int y = panel.y + 44 + lineStepPx(fonts_.bold, errTitlePx, 20);
    for (const auto& line : lines) {
        if (y + bodyStep > panel.y + panel.h - 28) break;
        fonts_.regular.draw(c, line, panel.x + 56, y, bodyPx, kGray);
        y += bodyStep;
    }
    if (!errorUrl_.empty()) {
        y += 14;
        for (const auto& line : qrLines) {
            if (y + scanStep > panel.y + panel.h - 24) break;
            fonts_.regular.draw(c, line, panel.x + 56, y, scanPx, rgba(220, 220, 255));
            y += scanStep;
        }
        drawQr(c, errorUrl_, panel.x + panel.w - 48, panel.y + 52, qrSize, qrcodegen_Ecc_LOW);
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
    const ViewportBounds vp = uiViewportBounds(compact43_, 120, 50);
    const int kPanelW = std::min(compact43_ ? 1340 : 1500, vp.contentW());
    const int kPanelH = 720;
    const int qrSize = compact43_ ? 400 : 600;
    Rect panel{vp.centerX() - kPanelW / 2, (kH - kPanelH) / 2 - 30, kPanelW, kPanelH};
    c.fillRect({panel.x + 8, panel.y + 12, panel.w, panel.h}, rgba(0, 0, 0, 120), 26);
    c.fillRect(panel, kPanel, 24);
    c.strokeRect(panel, rgba(255, 255, 255, 50), 2, 24);
    Rect qr = drawQr(c, reportUrl_, panel.x + panel.w - 48, panel.y + 48, qrSize, qrcodegen_Ecc_LOW);
    int textW = std::max(240, (qr.w ? qr.x : panel.x + panel.w) - panel.x - 112);
    int y = panel.y + 48;
    const int headPx = compact43_ ? 34 : 40;
    const int headStep = lineStepPx(fonts_.bold, headPx, 10);
    for (const auto& line : fonts_.bold.wrap(reportHeading_, headPx, textW, 3)) {
        fonts_.bold.draw(c, line, panel.x + 56, y, headPx, kWhite);
        y += headStep;
    }
    y += 18;
    const int bodyPx = compact43_ ? 22 : 25;
    const int bodyStep = lineStepPx(fonts_.regular, bodyPx, 6);
    for (Str s : {Str::ReportScan, Str::ReportIncludes}) {
        for (const auto& line : fonts_.regular.wrap(tr(s), bodyPx, textW, 4)) {
            if (y + bodyStep > panel.y + panel.h - 104) break;
            fonts_.regular.draw(c, line, panel.x + 56, y, bodyPx, kGray);
            y += bodyStep;
        }
        y += 14;
    }
    if (!reportDetail_.empty()) {
        y += 6;
        const int detPx = compact43_ ? 19 : 22;
        const int detStep = lineStepPx(fonts_.regular, detPx, 6);
        for (const auto& line : fonts_.regular.wrap(reportDetail_, detPx, textW, 3)) {
            if (y + detStep > panel.y + panel.h - 104) break;
            fonts_.regular.draw(c, line, panel.x + 56, y, detPx, kWhite);
            y += detStep;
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
        const int bPx = fitFontPx(fonts_.semibold, tr(Str::Back), 22, 14, backBtn.w - 24);
        const std::string bLbl = fonts_.semibold.fit(tr(Str::Back), bPx, backBtn.w - 24);
        int bw = fonts_.semibold.measure(bLbl, bPx);
        fonts_.semibold.draw(c, bLbl, backBtn.x + (backBtn.w - bw) / 2,
                             fonts_.semibold.centeredY(backBtn.y, backBtn.h, bPx), bPx, kWhite);

        Rect urlBtn{backBtn.x + backBtn.w + 20, backBtn.y, std::min(340, std::max(180, textW - backBtn.w - 20)), 54};
        c.fillRect(urlBtn, rgba(16, 124, 65, 220), 14);
        c.strokeRect(urlBtn, rgba(30, 180, 90, 200), 1, 14);
        const int uPx = fitFontPx(fonts_.semibold, tr(Str::OpenInBrowser), 22, 14, urlBtn.w - 24);
        const std::string uLbl = fonts_.semibold.fit(tr(Str::OpenInBrowser), uPx, urlBtn.w - 24);
        int uw = fonts_.semibold.measure(uLbl, uPx);
        fonts_.semibold.draw(c, uLbl, urlBtn.x + (urlBtn.w - uw) / 2,
                             fonts_.semibold.centeredY(urlBtn.y, urlBtn.h, uPx), uPx, kWhite);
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
        const int bPx = fitFontPx(fonts_.semibold, labels[i], 28, 16, b.w - 24);
        const std::string lbl = fonts_.semibold.fit(labels[i], bPx, b.w - 24);
        int tw = fonts_.semibold.measure(lbl, bPx);
        fonts_.semibold.draw(c, lbl, b.x + (b.w - tw) / 2, fonts_.semibold.centeredY(b.y, b.h, bPx), bPx,
                             on ? kBg : kWhite);
    }
    c.fillRect({0, kH - 80, kW, 80}, kBg);  // its own hints over drawModal's
    drawHints(c, {{kIconCross, tr(Str::Select)}, {kIconCircle, tr(Str::Cancel)}});
}

void AppUi::drawGfnUnownedConfirmModal(Canvas& c) {
    const int kPanelW = compact43_ ? 1020 : 1120;
    const std::string storeDisplay = detail_.storePlatform.empty() ? std::string("PC") : gfnStoreDisplayName(detail_.storePlatform);
    const std::string body = trf(Str::GfnUnownedLaunchBody, detail_.name, storeDisplay);
    auto lines = fonts_.regular.wrap(body, 25, kPanelW - 112, 6);
    const int bodyH = static_cast<int>(lines.size()) * 36;
    const int kPanelH = std::max(340, 128 + bodyH + 148);
    Rect panel = drawModal(c, kPanelW, kPanelH, tr(Str::GfnUnownedLaunchTitle));
    gfnUnownedConfirmPanelRect_ = panel;

    int y = panel.y + 124;
    for (const auto& line : lines) {
        fonts_.regular.draw(c, line, panel.x + 56, y, 25, kGray);
        y += 36;
    }

    constexpr int kBtnW = 320, kBtnH = 68, kBtnGap = 28;
    const int totalW = 2 * kBtnW + kBtnGap;
    const int startX = panel.x + (panel.w - totalW) / 2;
    const int btnY = panel.y + panel.h - kBtnH - 44;
    const char* labels[2] = {tr(Str::GfnUnownedLaunchConfirm), tr(Str::Cancel)};
    for (int i = 0; i < 2; ++i) {
        Rect b{startX + i * (kBtnW + kBtnGap), btnY, kBtnW, kBtnH};
        gfnUnownedConfirmBtnRects_[i] = b;
        const bool on = (i == gfnUnownedConfirmFocus_);
        c.fillRect(b, on ? kWhite : rgba(255, 255, 255, 30), 14);
        const int bPx = fitFontPx(fonts_.semibold, labels[i], 26, 16, b.w - 28);
        const std::string lbl = fonts_.semibold.fit(labels[i], bPx, b.w - 28);
        fonts_.semibold.draw(c, lbl, b.x + (b.w - fonts_.semibold.measure(lbl, bPx)) / 2,
                             fonts_.semibold.centeredY(b.y, b.h, bPx), bPx, on ? kBg : kWhite);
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
    const std::string updTitle = trf(Str::UpdateAvailable, updateAvailable_);
    const int titlePx = fitFontPx(fonts_.bold, updTitle, 44, 24, kPanelW - 112);
    fonts_.bold.drawTruncated(c, updTitle, panel.x + 56, panel.y + 44, titlePx, kPanelW - 112, kWhite);
    const int bodyStep = lineStepPx(fonts_.regular, 25, 6);
    auto lines = fonts_.regular.wrap(tr(Str::UpdatePrompt), 25, kPanelW - 112, 2);
    int py = panel.y + 44 + lineStepPx(fonts_.bold, titlePx, 16);
    for (size_t i = 0; i < lines.size(); ++i)
        fonts_.regular.draw(c, lines[i], panel.x + 56, py + static_cast<int>(i) * bodyStep, 25, kGray);

    // 3 buttons: Update now (0), What's new (1), Not now (2)
    const char* labels[3] = {tr(Str::UpdateNow), tr(Str::WhatsNew), tr(Str::NotNow)};
    constexpr int kGap = (kPanelW - 112 - 3 * kButtonW) / 2;
    for (int i = 0; i < 3; ++i) {
        Rect b{panel.x + 56 + i * (kButtonW + kGap), panel.y + panel.h - kButtonH - 44, kButtonW, kButtonH};
        bool on = i == promptFocus_;
        c.fillRect(b, on ? kWhite : rgba(255, 255, 255, 30), 14);
        const int bPx = fitFontPx(fonts_.semibold, labels[i], 24, 15, b.w - 24);
        const std::string lbl = fonts_.semibold.fit(labels[i], bPx, b.w - 24);
        int tw = fonts_.semibold.measure(lbl, bPx);
        fonts_.semibold.draw(c, lbl, b.x + (b.w - tw) / 2, fonts_.semibold.centeredY(b.y, b.h, bPx), bPx,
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
    if (screen_ != Screen::Onboarding && onboardingBg_.isLoaded()) {
        onboardingBg_.release();
    }
    const bool clip43 = compact43_ && !(screen_ == Screen::Loft && loft_ && loft_->isFullFrameMinigame());
    if (clip43) c.setClip({240, 0, 1440, 1080});
    switch (screen_) {
        case Screen::Splash: drawSplash(c, nowMs); break;
        case Screen::SignIn: drawSignIn(c, nowMs); break;
        case Screen::Onboarding: drawOnboarding(c, nowMs); break;
        case Screen::AccountCenter: drawAccountCenter(c, nowMs); break;
        case Screen::Home: drawHome(c, nowMs); break;
        case Screen::Details:
            drawDetails(c, nowMs);
            if (gameSettingsOpen_) drawGameSettings(c);
            if (achievementsOpen_) drawAchievementsModal(c, nowMs);
            if (gfnUnownedConfirmOpen_) drawGfnUnownedConfirmModal(c);
            break;
        case Screen::Launching: drawLaunching(c, nowMs); break;
        case Screen::Error: drawError(c); break;
        case Screen::Settings: drawSettings(c); break;
        case Screen::Updating: drawUpdating(c, nowMs); break;
        case Screen::Loft:
            if (loft_) {
                loft_->update(nowMs);
                const uint64_t tvRefreshMs = loftDuringLaunch_ ? 500 : 1000;
                if (loft_->showsHomeOnTv() && (!lastLoftTvFrame_ || nowMs - lastLoftTvFrame_ >= tvRefreshMs)) {
                    Canvas preview(kW, kH, kBg, loftDuringLaunch_ ? 2 : 8);
                    if (loftDuringLaunch_) {
                        drawLaunching(preview, nowMs, /*forTvPreview=*/true);
                    } else {
                        drawHome(preview, nowMs);
                        hintRects_.clear();
                    }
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
    if (!toast_.empty()) {
        if (toastUntil_ == 0) toastUntil_ = nowMs + 3500;
        if (nowMs >= toastUntil_) {
            toast_.clear();
            toastUntil_ = 0;
        }
    }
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
    m.outline.assign(static_cast<size_t>(m.w) * m.h, 0);
    m.fill.assign(static_cast<size_t>(m.w) * m.h, 0);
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
            m.outline[static_cast<size_t>(y) * m.w + x] = static_cast<uint8_t>(255 * outer / (SS * SS));
            m.fill[static_cast<size_t>(y) * m.w + x] = static_cast<uint8_t>(255 * inner / (SS * SS));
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
    CursorImage img{m.w, m.h, m.margin, std::vector<uint32_t>(static_cast<size_t>(m.w) * m.h, 0)};
    const int shadow = static_cast<int>(std::lround(3.f * scale));
    for (int y = 0; y < m.h; ++y) {
        for (int x = 0; x < m.w; ++x) {
            const int sx = x - shadow, sy = y - shadow;
            const float sh = sx >= 0 && sy >= 0 ? m.outline[static_cast<size_t>(sy) * m.w + sx] / 255.f * (70.f / 255.f) : 0.f;
            const float line = m.outline[static_cast<size_t>(y) * m.w + x] / 255.f * (240.f / 255.f);
            const float fill = m.fill[static_cast<size_t>(y) * m.w + x] / 255.f;
            const float black = line + sh * (1.f - line);
            const float alpha = fill + black * (1.f - fill);
            if (alpha <= 0.f) continue;
            const auto v = static_cast<uint8_t>(std::lround(255.f * fill / alpha));
            img.px[static_cast<size_t>(y) * m.w + x] = rgba(v, v, v, static_cast<uint8_t>(std::lround(255.f * alpha)));
        }
    }
    return img;
}

namespace {
Color lerpColor(Color a, Color b, float t) {
    t = std::clamp(t, 0.0f, 1.0f);
    const uint32_t ti = static_cast<uint32_t>(t * 255.0f + 0.5f);
    auto ch = [&](int shift) -> uint8_t {
        const uint32_t av = (a >> shift) & 0xFFu;
        const uint32_t bv = (b >> shift) & 0xFFu;
        return static_cast<uint8_t>(av + (((static_cast<int>(bv) - static_cast<int>(av)) * static_cast<int>(ti)) / 255));
    };
    return rgba(ch(0), ch(8), ch(16), ch(24));
}
}  // namespace

namespace {
Image scaleImageBilinear(const Image& src, int dstH) {
    if (src.w <= 0 || src.h <= 0 || dstH <= 0) return {};
    const int dstW = std::max(1, static_cast<int>(std::lround(static_cast<double>(src.w) * dstH / src.h)));
    Image out;
    out.w = dstW;
    out.h = dstH;
    out.opaque = false;
    out.px.resize(static_cast<size_t>(dstW) * dstH, 0);
    for (int dy = 0; dy < dstH; ++dy) {
        const float sy = (dy + 0.5f) * static_cast<float>(src.h) / static_cast<float>(dstH) - 0.5f;
        const int y0 = std::clamp(static_cast<int>(std::floor(sy)), 0, src.h - 1);
        const int y1 = std::min(y0 + 1, src.h - 1);
        const float fy = std::clamp(sy - static_cast<float>(y0), 0.0f, 1.0f);
        for (int dx = 0; dx < dstW; ++dx) {
            const float sx = (dx + 0.5f) * static_cast<float>(src.w) / static_cast<float>(dstW) - 0.5f;
            const int x0 = std::clamp(static_cast<int>(std::floor(sx)), 0, src.w - 1);
            const int x1 = std::min(x0 + 1, src.w - 1);
            const float fx = std::clamp(sx - static_cast<float>(x0), 0.0f, 1.0f);
            const uint32_t c00 = src.px[static_cast<size_t>(y0) * src.w + x0];
            const uint32_t c10 = src.px[static_cast<size_t>(y0) * src.w + x1];
            const uint32_t c01 = src.px[static_cast<size_t>(y1) * src.w + x0];
            const uint32_t c11 = src.px[static_cast<size_t>(y1) * src.w + x1];
            // Premultiplied interpolation prevents dark outlines from bleeding halos.
            const float a00 = ((c00 >> 24) & 0xFF) / 255.0f;
            const float a10 = ((c10 >> 24) & 0xFF) / 255.0f;
            const float a01 = ((c01 >> 24) & 0xFF) / 255.0f;
            const float a11 = ((c11 >> 24) & 0xFF) / 255.0f;
            const float aTop = a00 + (a10 - a00) * fx;
            const float aBot = a01 + (a11 - a01) * fx;
            const float a = aTop + (aBot - aTop) * fy;
            if (a < 0.01f) continue;
            auto samplePm = [&](int shift) -> uint32_t {
                const float v00 = ((c00 >> shift) & 0xFF) * a00;
                const float v10 = ((c10 >> shift) & 0xFF) * a10;
                const float v01 = ((c01 >> shift) & 0xFF) * a01;
                const float v11 = ((c11 >> shift) & 0xFF) * a11;
                const float top = v00 + (v10 - v00) * fx;
                const float bot = v01 + (v11 - v01) * fx;
                return static_cast<uint32_t>(std::clamp(std::lround((top + (bot - top) * fy) / a), 0l, 255l));
            };
            const uint32_t outA = static_cast<uint32_t>(std::clamp(std::lround(a * 255.0f), 0l, 255l));
            out.px[static_cast<size_t>(dy) * dstW + dx] =
                (outA << 24) | (samplePm(16) << 16) | (samplePm(8) << 8) | samplePm(0);
        }
    }
    return out;
}
}  // namespace

void AppUi::ensureKbmIconLoaded() const {
    if (kbmIconLoaded_) return;
    kbmIconLoaded_ = true;

    Image decoded;
    bool ok = false;
    const std::string base = platform::assetDir();
    const std::string candidates[] = {
        base + "/icons/kbm.png",
        "assets/icons/kbm.png",
        "../assets/icons/kbm.png",
        "../../assets/icons/kbm.png",
    };
    std::string bytes;
    for (const auto& p : candidates) {
        if (platform::readFile(p, bytes) && !bytes.empty() && decodeImage(bytes, decoded) && decoded.w > 0 && decoded.h > 0) {
            ok = true;
            break;
        }
    }
    if (!ok && ::xc_icon_kbm_png_size > 1) {
        bytes.assign(reinterpret_cast<const char*>(::xc_icon_kbm_png), ::xc_icon_kbm_png_size - 1);
        ok = decodeImage(bytes, decoded) && decoded.w > 0 && decoded.h > 0;
    }
    if (ok) {
        kbmIconBadge_ = scaleImageBilinear(decoded, 22);
        kbmIconDetail_ = scaleImageBilinear(decoded, 22);
    }
}

void AppUi::drawOnboarding(Canvas& c, uint64_t nowMs) {
    onboardingBg_.ensureLoaded();
    onboardingBg_.step(onboardingFocus_, nowMs);
    onboardingRects_.clear();

    // Smooth exponential ease-out transition between 0.0 (Xbox) and 1.0 (GeForce NOW)
    const float target = (onboardingFocus_ == 0) ? 0.0f : 1.0f;
    if (onboardingAnimLastMs_ == 0) {
        onboardingAnimT_ = target;
    } else if (nowMs > onboardingAnimLastMs_) {
        const float dt = std::min(0.05f, static_cast<float>(nowMs - onboardingAnimLastMs_) / 1000.0f);
        const float alpha = 1.0f - std::exp(-11.0f * dt);
        onboardingAnimT_ += (target - onboardingAnimT_) * alpha;
    }
    onboardingAnimLastMs_ = nowMs;
    if (std::fabs(target - onboardingAnimT_) > 0.002f) {
        animating_ = true;
        dirty_ = true;
    } else {
        onboardingAnimT_ = target;
    }

    const float e = onboardingAnimT_ * onboardingAnimT_ * (3.0f - 2.0f * onboardingAnimT_);
    const float splitTopX = (0.62f - 0.18f * e) * static_cast<float>(kW);
    const float splitBotX = (0.54f - 0.18f * e) * static_cast<float>(kW);
    onboardingSplitTopX_ = splitTopX;
    onboardingSplitBotX_ = splitBotX;

    const float leftSat = 1.0f - e;
    const float rightSat = e;
    const float leftZoom = 1.0f + 0.045f * (1.0f - e);
    const float rightZoom = 1.0f + 0.045f * e;
    const uint8_t leftDim = static_cast<uint8_t>(14.0f + 108.0f * e);
    const uint8_t rightDim = static_cast<uint8_t>(14.0f + 108.0f * (1.0f - e));
    const float glowPulse = 0.90f + 0.10f * std::sin(onboardingBg_.phaseSeconds() * 2.0f);
    const Color dividerGlow = lerpColor(
        rgba(34, 211, 102, static_cast<uint8_t>(165.0f * glowPulse)),
        rgba(118, 185, 0, static_cast<uint8_t>(175.0f * glowPulse)), e);
    const Color dividerCore = rgba(215, 255, 200, 240);

    c.drawDiagonalSplit(onboardingBg_.leftColor(), onboardingBg_.leftGray(),
                        onboardingBg_.rightColor(), onboardingBg_.rightGray(),
                        splitTopX, splitBotX,
                        leftSat, rightSat,
                        leftZoom, rightZoom,
                        leftDim, rightDim,
                        dividerGlow, dividerCore);

    // Subtle top and bottom dark vignettes for crisp typography legibility
    c.gradientV({0, 0, kW, 250}, rgba(6, 8, 10, 225), rgba(6, 8, 10, 0));
    c.gradientV({0, kH - 220, kW, 220}, rgba(6, 8, 10, 0), rgba(6, 8, 10, 225));

    // Top-center brand header (no emblem above title on any platform)
    auto drawOutlinedCentered = [&](const Font& f, const std::string& text, int centerX, int y, int px,
                                    Color color, uint8_t shadowAlpha) {
        const int tx = centerX - f.measure(text, px) / 2;
        const Color outlineCol = rgba(0, 0, 0, static_cast<uint8_t>((shadowAlpha * 3) / 4));
        const Color dropCol = rgba(0, 0, 0, shadowAlpha);
        f.draw(c, text, tx - 2, y, px, outlineCol);
        f.draw(c, text, tx + 2, y, px, outlineCol);
        f.draw(c, text, tx, y - 2, px, outlineCol);
        f.draw(c, text, tx, y + 2, px, outlineCol);
        f.draw(c, text, tx - 1, y - 1, px, outlineCol);
        f.draw(c, text, tx + 1, y - 1, px, outlineCol);
        f.draw(c, text, tx - 1, y + 1, px, outlineCol);
        f.draw(c, text, tx + 1, y + 1, px, outlineCol);
        f.draw(c, text, tx, y + 3, px, dropCol);
        f.draw(c, text, tx + 2, y + 4, px, dropCol);
        f.draw(c, text, tx, y, px, color);
    };
    const ViewportBounds vp = uiViewportBounds(compact43_, 100, 50);
    const int cx = vp.centerX();
    const int maxHeaderW = vp.contentW();
    const int hdrTitlePx = fitFontPx(fonts_.bold, tr(Str::OnboardingTitle), compact43_ ? 44 : 54, 24, maxHeaderW);
    drawOutlinedCentered(fonts_.bold, tr(Str::OnboardingTitle), cx, 54, hdrTitlePx, kWhite, 210);
    const int hdrSubY = 54 + lineStepPx(fonts_.bold, hdrTitlePx, 10);
    const int hdrSubPx = fitFontPx(fonts_.regular, tr(Str::OnboardingSubtitle), compact43_ ? 24 : 30, 16, maxHeaderW);
    drawOutlinedCentered(fonts_.regular, tr(Str::OnboardingSubtitle), cx, hdrSubY, hdrSubPx,
                         rgba(225, 235, 230), 190);

    // Lock provider emblems dead-center inside the two artwork energy orbs!
    struct SideSpec {
        float orbX;
        float orbY;
        float focus;  // 1.0 focused, 0.0 unfocused
        Str title;
        Str sub;
        Color glowPill;
        bool isGfn;
    };
    const SideSpec sides[2] = {
        {649.0f, 545.0f, 1.0f - e, Str::XboxCloudName, Str::OnboardingXboxSubtitle,
         rgba(16, 124, 16, 232), false},
        {1232.0f, 545.0f, e, Str::GeForceNowName, Str::OnboardingGfnSubtitle,
         rgba(118, 185, 0, 232), true},
    };

    for (int i = 0; i < 2; ++i) {
        const auto& s = sides[i];
        const bool isFocused = (onboardingFocus_ == i);
        const float emblemR = (s.isGfn ? 42.0f : 44.0f) + 12.0f * s.focus;

        // Clean hit-test rect around each orb + label column
        onboardingRects_.push_back({static_cast<int>(s.orbX) - 280, 260, 560, 680});

        // Delicate soft rim inside the orb (NO opaque dark disc covering the energy sphere)
        if (s.isGfn) {
            c.fillCircle(s.orbX, s.orbY, emblemR + 6.0f, rgba(8, 14, 10, static_cast<uint8_t>(60.0f + 50.0f * s.focus)));
            drawGfnLogo(c, s.orbX, s.orbY, emblemR);
        } else {
            c.fillCircle(s.orbX, s.orbY, emblemR + 5.0f, rgba(6, 26, 14, static_cast<uint8_t>(55.0f + 25.0f * s.focus)));
            drawLogo(c, s.orbX, s.orbY, emblemR);
        }

        // Crisp outlined/shadowed typography directly over the artwork, safeguarded to viewport & center gap
        const int maxColW = compact43_ ? 500 : 550;
        const int baseTitlePx = static_cast<int>(std::lround((compact43_ ? 34.0f : 38.0f) + 6.0f * s.focus));
        const int titlePx = fitFontPx(fonts_.bold, tr(s.title), baseTitlePx, 22, maxColW);
        const std::string titleTxt = fonts_.bold.fit(tr(s.title), titlePx, maxColW);
        const uint8_t titleAlpha = static_cast<uint8_t>(190.0f + 65.0f * s.focus);
        const uint8_t titleShadow = static_cast<uint8_t>(165.0f + 70.0f * s.focus);
        const int titleY = 656;
        drawOutlinedCentered(fonts_.bold, titleTxt, static_cast<int>(std::lround(s.orbX)), titleY,
                             titlePx, withAlpha(kWhite, titleAlpha), titleShadow);

        int subPx = compact43_ ? 18 : 22;
        while (subPx > 15 && fonts_.regular.wrap(tr(s.sub), subPx, maxColW, 4).size() > 3) {
            --subPx;
        }
        const auto subLines = fonts_.regular.wrap(tr(s.sub), subPx, maxColW, 3);
        const uint8_t subAlpha = static_cast<uint8_t>(170.0f + 85.0f * s.focus);
        const uint8_t subShadow = static_cast<uint8_t>(155.0f + 75.0f * s.focus);
        const int subStep = lineStepPx(fonts_.regular, subPx, 4);
        int subY = titleY + lineStepPx(fonts_.bold, titlePx, 10);
        for (const auto& line : subLines) {
            drawOutlinedCentered(fonts_.regular, line, static_cast<int>(std::lround(s.orbX)), subY,
                                 subPx, withAlpha(rgba(232, 240, 236), subAlpha), subShadow);
            subY += subStep;
        }

        const int ctaBasePx = isFocused ? (compact43_ ? 20 : 23) : (compact43_ ? 18 : 20);
        const int ctaPx = fitFontPx(fonts_.semibold, tr(Str::ConnectAccount), ctaBasePx, 14, maxColW - 56);
        const std::string ctaLbl = fonts_.semibold.fit(tr(Str::ConnectAccount), ctaPx, maxColW - 56);
        const int cw = fonts_.semibold.measure(ctaLbl, ctaPx);
        const int minPillW = static_cast<int>(std::lround(204.0f + 44.0f * s.focus));
        const int pillW = std::clamp(cw + 56, minPillW, maxColW - 16);
        const int pillH = std::max(static_cast<int>(std::lround(48.0f + 8.0f * s.focus)),
                                   fonts_.semibold.scaledPx(ctaPx) + 22);
        const int pillY = std::clamp(std::max(824, subY + 14), 790, kH - 148);
        Rect pill{static_cast<int>(std::lround(s.orbX)) - pillW / 2, pillY, pillW, pillH};
        if (isFocused) {
            c.fillRect(pill, s.glowPill, pillH / 2);
            c.strokeRect({pill.x - 3, pill.y - 3, pill.w + 6, pill.h + 6}, kWhite, 3, pillH / 2 + 3);
        } else {
            c.fillRect(pill, rgba(16, 20, 18, 165), pillH / 2);
            c.strokeRect(pill, rgba(255, 255, 255, 68), 1, pillH / 2);
        }
        fonts_.semibold.draw(c, ctaLbl, pill.x + (pill.w - cw) / 2,
                             fonts_.semibold.centeredY(pill.y, pill.h, ctaPx), ctaPx,
                             isFocused ? kWhite : rgba(215, 220, 220));
    }

    drawHints(c, {{kIconDpadLR, tr(Str::Adjust)}, {kIconCross, tr(Str::Select)}});
    drawPads(c);
}

namespace {
constexpr int kAcctClipTop = 186;
inline int acctClipBottom(int scaleChoice) {
    return kH - (scaleChoice >= 2 ? 120 : (scaleChoice == 1 ? 108 : 96));
}
inline int acctRowH(int scaleChoice) {
    return scaleChoice >= 2 ? 62 : (scaleChoice == 1 ? 58 : 54);
}
constexpr int kAcctRowGap = 12;
constexpr int kAcctCardGap = 24;
constexpr int kAcctHeaderH = 82;
constexpr int kAcctCardPadBottom = 24;
constexpr int kAcctColGap = 40;

int calcAcctCardHeight(size_t rowCount, int rowH) {
    if (rowCount == 0) return kAcctHeaderH + kAcctCardPadBottom;
    return kAcctHeaderH + static_cast<int>(rowCount) * rowH + static_cast<int>(rowCount - 1) * kAcctRowGap + kAcctCardPadBottom;
}
}  // namespace

float AppUi::accountCenterMaxScrollLocked() const {
    const int rowH = acctRowH(settings_.uiScale);
    const int leftH = calcAcctCardHeight(accountCenterLeftRowsLocked().size(), rowH);
    const int rightH = calcAcctCardHeight(accountCenterRightRowsLocked().size(), rowH);
    int totalH;
    if (compact43_) {
        totalH = leftH + kAcctCardGap + rightH;
    } else {
        totalH = std::max(leftH, rightH);
    }
    const int viewportH = acctClipBottom(settings_.uiScale) - kAcctClipTop;
    return std::max(0.0f, static_cast<float>(totalH + 16) - static_cast<float>(viewportH));
}

void AppUi::ensureAccountCenterFocusVisibleLocked() {
    const auto visibleRows = visibleAccountCenterRowsLocked();
    if (visibleRows.empty()) {
        accountCenterScrollY_ = 0.0f;
        return;
    }
    const float maxScroll = accountCenterMaxScrollLocked();
    if (maxScroll <= 1.0f) {
        accountCenterScrollY_ = 0.0f;
        return;
    }
    const int idx = std::clamp(accountCenterFocus_, 0, static_cast<int>(visibleRows.size()) - 1);
    const int rowId = visibleRows[static_cast<size_t>(idx)];
    const int rowH = acctRowH(settings_.uiScale);
    const auto leftRows = accountCenterLeftRowsLocked();
    const auto rightRows = accountCenterRightRowsLocked();
    const int leftH = calcAcctCardHeight(leftRows.size(), rowH);
    const int rightH = calcAcctCardHeight(rightRows.size(), rowH);
    const int listTop = kAcctClipTop + 8;

    float top = static_cast<float>(listTop);
    float topAnchor = top;
    auto findIdx = [](const std::vector<int>& v, int id) -> int {
        for (size_t i = 0; i < v.size(); ++i)
            if (v[i] == id) return static_cast<int>(i);
        return -1;
    };
    if (int li = findIdx(leftRows, rowId); li >= 0) {
        top = static_cast<float>(listTop + kAcctHeaderH + li * (rowH + kAcctRowGap));
        topAnchor = (li == 0) ? static_cast<float>(listTop) : top;
    } else if (int ri = findIdx(rightRows, rowId); ri >= 0) {
        const int cardY = compact43_ ? (listTop + leftH + kAcctCardGap) : listTop;
        top = static_cast<float>(cardY + kAcctHeaderH + ri * (rowH + kAcctRowGap));
        topAnchor = (ri == 0) ? static_cast<float>(cardY) : top;
    }
    const float bot = top + static_cast<float>(rowH);
    const int clipBottom = acctClipBottom(settings_.uiScale);
    const float visTop = static_cast<float>(kAcctClipTop + 12);
    const float visBot = static_cast<float>(clipBottom - 16);
    if (topAnchor - accountCenterScrollY_ < visTop) {
        accountCenterScrollY_ = topAnchor - visTop;
    } else if (bot - accountCenterScrollY_ > visBot) {
        accountCenterScrollY_ = bot - visBot;
    }
    accountCenterScrollY_ = std::clamp(accountCenterScrollY_, 0.0f, maxScroll);
}

void AppUi::drawAccountCenter(Canvas& c, uint64_t nowMs) {
    drawBackground(c);
    drawTopBar(c);
    accountCenterRects_.clear();
    accountCenterBackBtn_ = {};

    const int margin = compact43_ ? 264 : kMargin;
    const int totalW = compact43_ ? 1392 : (kW - 2 * kMargin);
    const bool hasTouch = platform::hasTouchscreen() && !compact43_;
    if (hasTouch) {
        accountCenterBackBtn_ = {margin, 94, 52, 52};
        c.fillRect(accountCenterBackBtn_, rgba(255, 255, 255, 22), 16);
        c.strokeRect(accountCenterBackBtn_, rgba(255, 255, 255, 50), 1, 16);
        float bx = accountCenterBackBtn_.x + accountCenterBackBtn_.w / 2.0f;
        float by = accountCenterBackBtn_.y + accountCenterBackBtn_.h / 2.0f;
        c.line(bx + 4.0f, by - 9.0f, bx - 4.0f, by, 3.0f, kWhite);
        c.line(bx - 4.0f, by, bx + 4.0f, by + 9.0f, 3.0f, kWhite);
    }
    fonts_.bold.draw(c, tr(Str::AccountCenter), hasTouch ? (margin + 72) : margin, 114, 46, kWhite);

    const int rowH = acctRowH(settings_.uiScale);
    const auto leftRows = accountCenterLeftRowsLocked();
    const auto rightRows = accountCenterRightRowsLocked();
    const int leftRawH = calcAcctCardHeight(leftRows.size(), rowH);
    const int rightRawH = calcAcctCardHeight(rightRows.size(), rowH);

    // Equal height side-by-side cards in 16:9 for clean symmetry
    const int sideCardH = compact43_ ? 0 : std::max({leftRawH, rightRawH, 420});
    const int xboxCardH = compact43_ ? leftRawH : sideCardH;
    const int gfnCardH = compact43_ ? rightRawH : sideCardH;
    const int cardW = compact43_ ? totalW : (totalW - kAcctColGap) / 2;

    const int clipBottom = acctClipBottom(settings_.uiScale);
    const float maxScroll = accountCenterMaxScrollLocked();
    accountCenterScrollY_ = std::clamp(accountCenterScrollY_, 0.0f, maxScroll);
    const int scrollPx = static_cast<int>(std::lround(accountCenterScrollY_));

    const auto visibleRows = visibleAccountCenterRowsLocked();
    const int focusedRow = (!visibleRows.empty() && accountCenterFocus_ >= 0 &&
                            accountCenterFocus_ < static_cast<int>(visibleRows.size()))
                               ? visibleRows[static_cast<size_t>(accountCenterFocus_)]
                               : -1;

    c.setClip({margin - 8, kAcctClipTop, totalW + 16, clipBottom - kAcctClipTop});

    auto drawStatusPill = [&](const Rect& card, const std::string& text, bool connected, Color dotCol) {
        constexpr int kPx = 17;
        const int maxPillTextW = std::min(card.w / 2 - 20, 390);
        const std::string fit = fonts_.semibold.fit(text, kPx, std::max(80, maxPillTextW));
        const int tw = fonts_.semibold.measure(fit, kPx);
        const int pw = tw + 36;
        const int ph = 32;
        Rect pill{card.x + card.w - 24 - pw, card.y + 24, pw, ph};
        c.fillRect(pill, connected ? rgba(22, 163, 74, 48) : rgba(255, 255, 255, 16), ph / 2);
        c.strokeRect(pill, connected ? rgba(74, 222, 128, 120) : rgba(255, 255, 255, 34), 1, ph / 2);
        c.fillCircle(static_cast<float>(pill.x + 14), static_cast<float>(pill.y + pill.h / 2), 4.5f, dotCol);
        fonts_.semibold.draw(c, fit, pill.x + 25, fonts_.semibold.centeredY(pill.y, pill.h, kPx),
                             kPx, connected ? rgba(220, 252, 231) : kGray);
    };

    auto drawRow = [&](int rowId, const Rect& r, const std::string& label, const std::string& value,
                       bool cycleable, int style, Color accentTint) {
        if (r.y + r.h > kAcctClipTop && r.y < clipBottom) {
            Rect hit{r.x, std::max(r.y, kAcctClipTop), r.w, 0};
            hit.h = std::min(r.y + r.h, clipBottom) - hit.y;
            if (hit.h > 0) accountCenterRects_.push_back({rowId, hit});
        }
        const bool on = (rowId == focusedRow);
        Color bg;
        if (style == 2) {
            bg = on ? rgba(220, 38, 38, 250) : rgba(185, 28, 28, 190);
        } else if (style == 1) {
            bg = on ? withAlpha(accentTint, 215) : withAlpha(accentTint, 110);
        } else {
            bg = on ? rgba(255, 255, 255, 36) : rgba(255, 255, 255, 14);
        }
        c.fillRect(r, bg, 12);
        if (on) {
            c.strokeRect({r.x - 4, r.y - 4, r.w + 8, r.h + 8}, kWhite, 3, 16);
        } else if (style == 1) {
            c.strokeRect(r, withAlpha(accentTint, 145), 1, 12);
        }
        const int ty = fonts_.semibold.centeredY(r.y, r.h, kSettingsRowPx);
        if (style == 2) {
            std::string fitLbl = fonts_.bold.fit(label, kSettingsRowPx, r.w - 40);
            int lw = fonts_.bold.measure(fitLbl, kSettingsRowPx);
            fonts_.bold.draw(c, fitLbl, r.x + (r.w - lw) / 2, ty, kSettingsRowPx, kWhite);
            return;
        }
        const int maxLblW = value.empty() ? (r.w - 104) : (r.w / 2 + 20);
        const int endX = fonts_.semibold.drawTruncated(c, label, r.x + 24, ty, kSettingsRowPx, maxLblW, kWhite);
        if (!value.empty()) {
            const int maxVw = std::max(72, r.x + r.w - 24 - endX - 18);
            std::string v = (cycleable && on && accountCenterEditing_) ? ("\xE2\x80\xB9  " + value + "  \xE2\x80\xBA") : value;
            if (fonts_.regular.measure(v, kSettingsRowPx) > maxVw) v = fonts_.regular.fit(v, kSettingsRowPx, maxVw);
            const int vw = fonts_.regular.measure(v, kSettingsRowPx);
            fonts_.regular.draw(c, v, r.x + r.w - 24 - vw, fonts_.regular.centeredY(r.y, r.h, kSettingsRowPx),
                                kSettingsRowPx, (on && accountCenterEditing_) ? rgba(134, 239, 172) : (on ? kWhite : kGray));
        } else {
            const bool showPrompt = on && (g_keyboardHints || input::hasGamepad());
            const int pillW = showPrompt ? 42 : 24;
            const int pillH = 22;
            const int pillX = r.x + r.w - 18 - pillW;
            const int pillY = r.y + (r.h - pillH) / 2;
            c.fillRect({pillX, pillY, pillW, pillH},
                       on ? rgba(24, 28, 32) : rgba(255, 255, 255, 22), 6);
            c.strokeRect({pillX, pillY, pillW, pillH},
                         on ? rgba(74, 222, 128) : rgba(255, 255, 255, 55), 1, 6);
            if (showPrompt) {
                if (g_keyboardHints) {
                    fonts_.bold.draw(c, "OK", pillX + 4, fonts_.bold.centeredY(pillY, pillH, 10), 10, rgba(74, 222, 128));
                } else {
                    drawFaceButton(c, fonts_.bold, circleConfirms_ ? kIconCircle : kIconCross,
                                   static_cast<float>(pillX + 12), static_cast<float>(pillY + pillH / 2), 7.5f);
                }
            }
            const float acx = static_cast<float>(pillX + pillW - 11);
            const float acy = static_cast<float>(pillY + pillH / 2);
            const Color arrowCol = on ? rgba(74, 222, 128) : rgba(215, 215, 215);
            c.line(acx - 2.0f, acy - 4.0f, acx + 2.5f, acy, 2.0f, arrowCol);
            c.line(acx + 2.5f, acy, acx - 2.0f, acy + 4.0f, 2.0f, arrowCol);
        }
    };

    auto currentSettingVal = [&](int settingRow) -> std::string {
        const auto opts = settingOptions(settingRow);
        const int sel = settingSelected(settingRow);
        if (sel >= 0 && sel < static_cast<int>(opts.size())) return opts[static_cast<size_t>(sel)];
        return "";
    };

    const int listTop = kAcctClipTop + 8 - scrollPx;
    const int xboxCardX = margin;
    const int xboxCardY = listTop;
    const int gfnCardX = compact43_ ? margin : (margin + cardW + kAcctColGap);
    const int gfnCardY = compact43_ ? (listTop + xboxCardH + kAcctCardGap) : listTop;

    // Left Column: Xbox Cloud Gaming
    {
        Rect card{xboxCardX, xboxCardY, cardW, xboxCardH};
        c.fillRect(card, rgba(255, 255, 255, 10), 20);
        c.strokeRect(card, rgba(255, 255, 255, 26), 1, 20);
        c.fillRect({card.x, card.y + 22, 4, 36}, kGreen, 2);
        drawLogo(c, static_cast<float>(card.x + 42), static_cast<float>(card.y + 40), 17.0f);
        fonts_.bold.drawTruncated(c, tr(Str::XboxCloudName), card.x + 70, card.y + 25, 26, card.w / 2 - 40, kWhite);
        std::string st = accountStatus_.xboxConnected
                             ? ((!accountStatus_.xboxGamertag.empty() ? accountStatus_.xboxGamertag : accountStatus_.xboxXuid) +
                                (accountStatus_.xboxSubscription.empty() ? "" : " • " + accountStatus_.xboxSubscription))
                             : tr(Str::AccountDisconnected);
        drawStatusPill(card, st, accountStatus_.xboxConnected, accountStatus_.xboxConnected ? rgba(74, 222, 128) : kGray);

        int ry = card.y + kAcctHeaderH;
        for (int rowId : leftRows) {
            int yPos = ry;
            if (rowId == 1 && !compact43_) {
                yPos = card.y + card.h - kAcctCardPadBottom - rowH;  // Pin Disconnect cleanly to card bottom
            }
            Rect rr{card.x + 24, yPos, card.w - 48, rowH};
            switch (rowId) {
                case 0:
                    drawRow(0, rr, tr(Str::ConnectAccount), "", false, 1, kGreen);
                    break;
                case 10:
                    drawRow(10, rr, tr(Str::Region), currentSettingVal(2), true, 0, kGreen);
                    break;
                case 11:
                    drawRow(11, rr, tr(Str::LoginCountry), currentSettingVal(8), true, 0, kGreen);
                    break;
                case 12:
                    drawRow(12, rr, tr(Str::StoreCountry), currentSettingVal(27), true, 0, kGreen);
                    break;
                case 13:
                    drawRow(13, rr, tr(Str::CheckSignIn), "", false, 0, kGreen);
                    break;
                case 1: {
                    const bool confirm = (accountCenterDisconnectConfirmRow_ == 1);
                    drawRow(1, rr, tr(confirm ? Str::ConfirmDisconnect : Str::DisconnectAccount), "", false, 2,
                            confirm ? rgba(220, 38, 38) : rgba(185, 28, 28));
                    break;
                }
                default: break;
            }
            ry += rowH + kAcctRowGap;
        }
    }

    // Right Column: GeForce NOW
    {
        const Color gfnGreen = rgba(118, 185, 0);
        Rect card{gfnCardX, gfnCardY, cardW, gfnCardH};
        c.fillRect(card, rgba(255, 255, 255, 10), 20);
        c.strokeRect(card, rgba(255, 255, 255, 26), 1, 20);
        c.fillRect({card.x, card.y + 22, 4, 36}, gfnGreen, 2);
        drawGfnLogo(c, static_cast<float>(card.x + 42), static_cast<float>(card.y + 40), 17.0f);
        fonts_.bold.drawTruncated(c, tr(Str::GeForceNowName), card.x + 70, card.y + 25, 26, card.w / 2 - 40, kWhite);
        const std::string gfnProv = !accountStatus_.gfnProviderName.empty() ? accountStatus_.gfnProviderName : std::string("NVIDIA");
        const bool gfnConnecting = (!accountStatus_.gfnConnected && accountStatus_.gfnConnecting);
        std::string st = accountStatus_.gfnConnected
                             ? ((!accountStatus_.gfnDisplayName.empty() ? (accountStatus_.gfnDisplayName + " (" + gfnProv + ")") : gfnProv) +
                                " • " + (!accountStatus_.gfnTier.empty() ? accountStatus_.gfnTier : std::string("Free")) +
                                " (" + std::to_string(std::max(1, accountStatus_.gfnMaxSessionSeconds / 60)) + " min)")
                             : tr(gfnConnecting ? Str::Connecting : Str::AccountDisconnected);
        drawStatusPill(card, st, accountStatus_.gfnConnected,
                       accountStatus_.gfnConnected ? rgba(163, 230, 53) : (gfnConnecting ? rgba(253, 224, 71) : kGray));

        int ry = card.y + kAcctHeaderH;
        for (int rowId : rightRows) {
            int yPos = ry;
            if (rowId == 6 && !compact43_) {
                yPos = card.y + card.h - kAcctCardPadBottom - rowH;  // Pin Disconnect cleanly to card bottom
            }
            Rect rr{card.x + 24, yPos, card.w - 48, rowH};
            switch (rowId) {
                case 2:
                    if (gfnConnecting) {
                        drawRow(2, rr, tr(Str::Connecting), "", false, 0, kGray);
                    } else {
                        drawRow(2, rr, tr(accountStatus_.gfnConnected || accountStatus_.gfnNeedsReauth ? Str::ReconnectAccount : Str::ConnectAccount),
                                "", false, accountStatus_.gfnConnected ? 0 : 1, gfnGreen);
                    }
                    break;
                case 5:
                    drawRow(5, rr, tr(Str::GfnProviderLabel), gfnProviderDisplayName(gfnProvider_), true, 0, gfnGreen);
                    break;
                case 3:
                    drawRow(3, rr, tr(Str::GfnRegionLabel), gfnRegion_.empty() ? "Auto" : gfnRegion_, true, 0, gfnGreen);
                    break;
                case 4: {
                    const auto enabledList = parseGfnStoreCsv(gfnPreferredStore_);
                    std::string storeSummary = enabledList.empty() ? std::string(tr(Str::GfnStoreAll)) : "";
                    if (!enabledList.empty()) {
                        for (size_t si = 0; si < enabledList.size(); ++si) {
                            if (si) storeSummary += ", ";
                            storeSummary += gfnStoreDisplayName(enabledList[si]);
                        }
                    }
                    drawRow(4, rr, tr(Str::GfnStoreFilterLabel), storeSummary, false, 0, gfnGreen);
                    break;
                }
                case 6: {
                    const bool confirm = (accountCenterDisconnectConfirmRow_ == 6);
                    drawRow(6, rr, tr(confirm ? Str::ConfirmDisconnect : Str::DisconnectAccount), "", false, 2,
                            confirm ? rgba(220, 38, 38) : rgba(185, 28, 28));
                    break;
                }
                default: break;
            }
            ry += rowH + kAcctRowGap;
        }
    }

    c.resetClip();

    if (maxScroll > 1.0f) {
        const int trackH = clipBottom - kAcctClipTop - 16;
        const int trackX = margin + totalW + 16;
        const int trackY = kAcctClipTop + 8;
        c.fillRect({trackX, trackY, 6, trackH}, rgba(255, 255, 255, 22), 3);
        const float viewFrac = static_cast<float>(clipBottom - kAcctClipTop) / static_cast<float>(clipBottom - kAcctClipTop + maxScroll);
        const int thumbH = std::max(44, static_cast<int>(std::lround(trackH * std::clamp(viewFrac, 0.1f, 1.0f))));
        const int thumbY = trackY + static_cast<int>(std::lround((accountCenterScrollY_ / maxScroll) * (trackH - thumbH)));
        c.fillRect({trackX, thumbY, 6, thumbH}, rgba(255, 255, 255, 110), 3);
    }

    // Contextual description/hint box for the focused Account Center option (same style as Settings).
    if (focusedRow >= 0 && !gfnStoresModalOpen_) {
        Str descId = Str::Count;
        switch (focusedRow) {
            case 0: descId = Str::AcctDescConnectXbox; break;
            case 10: descId = Str::AcctDescXboxRegion; break;
            case 11: descId = Str::AcctDescLoginCountry; break;
            case 12: descId = Str::AcctDescStoreCountry; break;
            case 13: descId = Str::AcctDescCheckSignIn; break;
            case 1: descId = Str::AcctDescDisconnectXbox; break;
            case 2: descId = Str::AcctDescConnectGfn; break;
            case 5: descId = Str::AcctDescGfnProvider; break;
            case 3: descId = Str::AcctDescGfnRegion; break;
            case 4: descId = Str::AcctDescGfnStores; break;
            case 6: descId = Str::AcctDescDisconnectGfn; break;
            default: break;
        }
        if (descId != Str::Count) {
            const int hintBoxH = 54;
            const int hintBoxY = kH - 80 - hintBoxH - 12;
            Rect hintBox{margin, hintBoxY, totalW, hintBoxH};
            c.fillRect(hintBox, rgba(255, 255, 255, 14), 12);
            c.strokeRect(hintBox, rgba(255, 255, 255, 32), 1, 12);
            fonts_.regular.drawTruncated(c, tr(descId), hintBox.x + 22,
                                         fonts_.regular.centeredY(hintBox.y, hintBox.h, 20),
                                         20, hintBox.w - 44, kGray);
        }
    }

    if (accountCenterEditing_) {
        drawHints(c, {{kIconDpadLR, tr(Str::Adjust)}, {kIconCross, tr(Str::Select)}, {kIconCircle, tr(Str::Back)}});
    } else {
        drawHints(c, {{kIconCross, tr(Str::Select)}, {kIconDpadLR, tr(Str::Sections)}, {kIconCircle, tr(Str::Back)}});
    }
    drawPads(c);
    if (gfnStoresModalOpen_) drawGfnStoresModal(c, nowMs);
    if (oskMode_ != OskMode::None) drawOskModal(c, nowMs);
    drawToast(c, nowMs);
}

void AppUi::drawGfnStoresModal(Canvas& c, uint64_t nowMs) {
    gfnStoresModalRects_.clear();
    gfnStoresToggleRects_.clear();
    gfnStoresLinkRects_.clear();
    gfnStoresSyncRects_.clear();
    gfnStoresUnlinkRects_.clear();
    gfnStoresRefreshAllRect_ = {};
    gfnStoresChallengeOpenRect_ = {};
    gfnStoresChallengeCancelRect_ = {};

    c.fillRect({0, 0, kW, kH}, rgba(0, 0, 0, 175));
    constexpr int kCount = static_cast<int>(std::size(kGfnStoreChoices));
    const int mw = compact43_ ? 1080 : 1060;
    const int rowH = 54;
    const int rowGap = 7;
    const int mh = 108 + kCount * rowH + (kCount - 1) * rowGap + 74;
    const int mx = (kW - mw) / 2;
    const int my = (kH - mh) / 2 - 20;
    gfnStoresModalBoxRect_ = {mx, my, mw, mh};
    c.fillRect(gfnStoresModalBoxRect_, rgba(24, 28, 34, 252), 20);
    c.strokeRect(gfnStoresModalBoxRect_, rgba(118, 185, 0, 145), 2, 20);

    // Header
    fonts_.bold.draw(c, tr(Str::GfnStoresTitle), mx + 36, my + 24, 30, kWhite);

    int linkableTotal = accountStatus_.gfnLinkableStoreCount > 0 ? accountStatus_.gfnLinkableStoreCount : 0;
    int linkedCount = 0;
    int syncedTotal = accountStatus_.gfnSyncedGamesTotal;
    int summedSynced = 0;
    int computedLinkable = 0;
    for (int i = 0; i < kCount; ++i) {
        const std::string slug = gfnStoreTokenLower(kGfnStoreChoices[i]);
        const auto* detail = findGfnStoreDetail(accountStatus_, slug);
        const bool linkable = detail ? detail->linkingSupported : gfnStoreDefaultLinkable(slug);
        if (linkable) ++computedLinkable;
        if (linkable && isGfnStoreLinkedStatus(accountStatus_, slug)) ++linkedCount;
        if (detail && detail->syncedGames > 0) summedSynced += detail->syncedGames;
    }
    if (linkableTotal <= 0) linkableTotal = computedLinkable > 0 ? computedLinkable : 7;
    if (syncedTotal <= 0 && summedSynced > 0) syncedTotal = summedSynced;

    std::string summaryTxt = trf(Str::GfnStoresConnectedSummary, std::to_string(linkedCount), std::to_string(linkableTotal));
    if (syncedTotal > 0) {
        summaryTxt += "  •  " + trf(Str::GfnStoreSyncedCount, std::to_string(syncedTotal));
    }
    {
        const int sw = fonts_.semibold.measure(summaryTxt, 16) + 28;
        Rect pill{mx + mw - 36 - sw, my + 26, sw, 32};
        c.fillRect(pill, linkedCount > 0 ? rgba(118, 185, 0, 42) : rgba(255, 255, 255, 18), 16);
        c.strokeRect(pill, linkedCount > 0 ? rgba(163, 230, 53, 145) : rgba(255, 255, 255, 55), 1, 16);
        fonts_.semibold.draw(c, summaryTxt, pill.x + 14, fonts_.semibold.centeredY(pill.y, pill.h, 16), 16,
                             linkedCount > 0 ? rgba(217, 249, 157) : kGray);
    }

    const auto& link = accountStatus_.gfnStoreLink;
    if (link.active) {
        const std::string storeLabel = gfnStoreDisplayName(link.store);
        const int topY = my + 96;
        c.fillRect({mx + 32, topY - 12, mw - 64, 1}, rgba(255, 255, 255, 28));

        // Store badge + heading
        const int bsz = drawStoreBadge(c, mx + 44, topY + 8, 36, link.store, true, 255);
        fonts_.bold.draw(c, storeLabel + " — " + tr(Str::GfnStoreLinkAccount),
                         mx + 44 + bsz + 14, fonts_.bold.centeredY(topY + 8, 36, 24), 24, kWhite);

        const bool isLoopback = (link.mode == "loopback");
        const std::string qrTarget = !link.verificationUriComplete.empty() ? link.verificationUriComplete : link.verificationUri;
        const bool showDevice = !isLoopback && (!link.userCode.empty() || !qrTarget.empty());
        const bool canOpenBrowser = (caps_.openUrl || platform::hasTouchscreen()) && !qrTarget.empty();

        if (showDevice) {
            const int leftX = mx + 48;
            const int leftW = mw - 420;
            const std::string uriShown = link.verificationUri.empty() ? std::string("geforcenow.com/connect") : link.verificationUri;
            const std::string hint = trf(Str::GfnStoreLinkCodeHint, uriShown);
            fonts_.regular.drawTruncated(c, hint, leftX, topY + 72, 20, leftW, kGray);

            if (!link.userCode.empty()) {
                Rect codeBox{leftX, topY + 114, std::min(leftW, 420), 84};
                c.fillRect(codeBox, rgba(16, 24, 16, 225), 14);
                c.strokeRect(codeBox, rgba(118, 185, 0, 180), 2, 14);
                const int cw = fonts_.bold.measure(link.userCode, 40);
                fonts_.bold.draw(c, link.userCode, codeBox.x + (codeBox.w - cw) / 2,
                                 fonts_.bold.centeredY(codeBox.y, codeBox.h, 40), 40, rgba(217, 249, 157));
            }

            // Spinner + status text
            drawSpinner(c, static_cast<float>(leftX + 18), static_cast<float>(topY + 236), 14.0f, nowMs);
            const std::string stMsg = link.cancelling
                                          ? std::string(tr(Str::GfnStoreCancelling))
                                          : (!link.statusText.empty() ? link.statusText : std::string(tr(Str::GfnStoreLinkingWait)));
            fonts_.regular.drawTruncated(c, stMsg, leftX + 44, topY + 224, 19, leftW - 44, kWhite);

            // Buttons row
            const int btnY = topY + 292;
            int bx = leftX;
            if (canOpenBrowser) {
                const std::string openLbl = tr(Str::OpenInBrowser);
                const int bw = std::max(220, fonts_.semibold.measure(openLbl, 18) + 40);
                gfnStoresChallengeOpenRect_ = {bx, btnY, bw, 48};
                const bool f0 = (gfnStoresChallengeFocus_ == 0);
                c.fillRect(gfnStoresChallengeOpenRect_, f0 ? rgba(118, 185, 0, 210) : rgba(118, 185, 0, 56), 10);
                c.strokeRect(gfnStoresChallengeOpenRect_, f0 ? kWhite : rgba(163, 230, 53, 180), f0 ? 2 : 1, 10);
                const int lw = fonts_.semibold.measure(openLbl, 18);
                fonts_.semibold.draw(c, openLbl, bx + (bw - lw) / 2,
                                     fonts_.semibold.centeredY(btnY, 48, 18), 18, f0 ? rgba(12, 20, 8) : kWhite);
                bx += bw + 16;
            }
            {
                const std::string cancelLbl = link.cancelling ? std::string(tr(Str::GfnStoreCancelling)) : std::string(tr(Str::Cancel));
                const int cw = std::max(150, fonts_.semibold.measure(cancelLbl, 18) + 40);
                gfnStoresChallengeCancelRect_ = {bx, btnY, cw, 48};
                const bool f1 = !canOpenBrowser || (gfnStoresChallengeFocus_ == 1);
                c.fillRect(gfnStoresChallengeCancelRect_, f1 ? rgba(220, 38, 38, 195) : rgba(255, 255, 255, 24), 10);
                c.strokeRect(gfnStoresChallengeCancelRect_, f1 ? kWhite : rgba(255, 255, 255, 80), f1 ? 2 : 1, 10);
                const int lw = fonts_.semibold.measure(cancelLbl, 18);
                fonts_.semibold.draw(c, cancelLbl, bx + (cw - lw) / 2,
                                     fonts_.semibold.centeredY(btnY, 48, 18), 18, kWhite);
            }

            if (!qrTarget.empty()) {
                drawQr(c, qrTarget, mx + mw - 48, topY + 64, 290);
            }
        } else {
            // Desktop loopback (or generic wait) state
            drawSpinner(c, static_cast<float>(mx + mw / 2), static_cast<float>(topY + 150), 34.0f, nowMs);
            const std::string waitTxt = link.cancelling ? std::string(tr(Str::GfnStoreCancelling))
                                                        : std::string(tr(Str::GfnStoreLinkingWait));
            const int ww = fonts_.semibold.measure(waitTxt, 24);
            fonts_.semibold.draw(c, waitTxt, mx + (mw - ww) / 2, topY + 216, 24, kWhite);
            if (!link.statusText.empty()) {
                const std::string fit = fonts_.regular.fit(link.statusText, 18, mw - 120);
                const int fw = fonts_.regular.measure(fit, 18);
                fonts_.regular.draw(c, fit, mx + (mw - fw) / 2, topY + 256, 18, kGray);
            }
            const int btnY = topY + 320;
            const std::string cancelLbl = link.cancelling ? std::string(tr(Str::GfnStoreCancelling)) : std::string(tr(Str::Cancel));
            const int cw = std::max(180, fonts_.semibold.measure(cancelLbl, 19) + 48);
            const int openW = canOpenBrowser ? std::max(240, fonts_.semibold.measure(tr(Str::OpenInBrowser), 19) + 40) : 0;
            const int totalBtnsW = canOpenBrowser ? (openW + 16 + cw) : cw;
            int bx = mx + (mw - totalBtnsW) / 2;
            if (canOpenBrowser) {
                const std::string openLbl = tr(Str::OpenInBrowser);
                gfnStoresChallengeOpenRect_ = {bx, btnY, openW, 50};
                const bool f0 = (gfnStoresChallengeFocus_ == 0);
                c.fillRect(gfnStoresChallengeOpenRect_, f0 ? rgba(118, 185, 0, 210) : rgba(118, 185, 0, 56), 10);
                c.strokeRect(gfnStoresChallengeOpenRect_, f0 ? kWhite : rgba(163, 230, 53, 180), f0 ? 2 : 1, 10);
                const int lw = fonts_.semibold.measure(openLbl, 19);
                fonts_.semibold.draw(c, openLbl, bx + (openW - lw) / 2,
                                     fonts_.semibold.centeredY(btnY, 50, 19), 19, f0 ? rgba(12, 20, 8) : kWhite);
                bx += openW + 16;
            }
            gfnStoresChallengeCancelRect_ = {bx, btnY, cw, 50};
            const bool f1 = !canOpenBrowser || (gfnStoresChallengeFocus_ == 1);
            c.fillRect(gfnStoresChallengeCancelRect_, f1 ? rgba(220, 38, 38, 195) : rgba(255, 255, 255, 24), 10);
            c.strokeRect(gfnStoresChallengeCancelRect_, f1 ? kWhite : rgba(255, 255, 255, 80), f1 ? 2 : 1, 10);
            const int lw = fonts_.semibold.measure(cancelLbl, 19);
            fonts_.semibold.draw(c, cancelLbl, bx + (cw - lw) / 2,
                                 fonts_.semibold.centeredY(btnY, 50, 19), 19, kWhite);
        }

        drawHints(c, {{kIconCross, tr(Str::Select)}, {kIconCircle, tr(Str::Cancel)}});
        return;
    }

    // Subtitle / error / busy / sign-in banner
    if (!link.error.empty()) {
        fonts_.regular.drawTruncated(c, link.error, mx + 36, my + 66, 17, mw - 72, rgba(252, 165, 165));
    } else if (link.busy && !link.active) {
        drawSpinner(c, static_cast<float>(mx + 46), static_cast<float>(my + 75), 8.0f, nowMs);
        const std::string busyMsg = !link.statusText.empty() ? link.statusText : std::string(tr(Str::GfnStoreSyncing));
        fonts_.regular.drawTruncated(c, busyMsg, mx + 64, my + 66, 17, mw - 100, rgba(253, 224, 71));
    } else if (accountStatusInitialized_ && !accountStatus_.gfnConnected) {
        fonts_.regular.drawTruncated(c, tr(Str::GfnStoreSignInRequired), mx + 36, my + 66, 17, mw - 72, rgba(253, 224, 71));
    } else {
        fonts_.regular.drawTruncated(c, tr(Str::AcctDescGfnStores), mx + 36, my + 66, 17, mw - 72, kGray);
    }

    int ry = my + 104;
    for (int i = 0; i < kCount; ++i) {
        const char* tok = kGfnStoreChoices[i];
        const std::string slug = gfnStoreTokenLower(tok);
        const auto* detail = findGfnStoreDetail(accountStatus_, slug);
        const bool enabled = isGfnStoreEnabledInCsv(gfnPreferredStore_, tok);
        const bool linked = detail ? detail->linked : isGfnStoreLinked(accountStatus_.gfnLinkedStores, slug);
        const bool linkable = detail ? detail->linkingSupported : gfnStoreDefaultLinkable(slug);
        const bool syncable = detail ? (detail->linkingSupported && detail->syncSupported) : gfnStoreDefaultSyncable(slug);
        const bool rowBusyFromLink = link.busy && !link.active &&
                                     (link.store.empty() || gfnStoreTokenLower(link.store) == slug);
        const bool syncing = (detail && detail->syncState == "SYNC_IN_PROGRESS") || rowBusyFromLink;
        const int syncedGames = detail ? detail->syncedGames : 0;
        const std::string userDisplay = detail ? detail->userDisplayName : std::string();
        const std::string storeName = (detail && !detail->displayName.empty()) ? detail->displayName : std::string(gfnStoreDisplayName(tok));
        const bool rowFocused = (i == gfnStoresModalFocus_);

        Rect rr{mx + 32, ry, mw - 64, rowH};
        gfnStoresModalRects_.push_back({i, rr});

        c.fillRect(rr, rowFocused ? rgba(255, 255, 255, 30) : rgba(255, 255, 255, 12), 12);
        if (rowFocused) c.strokeRect({rr.x - 2, rr.y - 2, rr.w + 4, rr.h + 4}, rgba(255, 255, 255, 160), 2, 14);

        // Catalog filter toggle box (col 0)
        Rect cb{rr.x + 14, rr.y + (rr.h - 26) / 2, 26, 26};
        gfnStoresToggleRects_.push_back({i, cb});
        c.fillRect(cb, enabled ? rgba(118, 185, 0, 235) : rgba(255, 255, 255, 18), 6);
        c.strokeRect(cb, (rowFocused && gfnStoresModalCol_ == 0) ? kWhite
                                                                 : (enabled ? rgba(163, 230, 53) : rgba(255, 255, 255, 70)),
                     (rowFocused && gfnStoresModalCol_ == 0) ? 2 : 1, 6);
        if (enabled) {
            fonts_.bold.draw(c, "✓", cb.x + 6, fonts_.bold.centeredY(cb.y, cb.h, 17), 17, rgba(16, 28, 8));
        }

        // Store icon + name
        const int badgeW = drawStoreBadge(c, rr.x + 54, rr.y + (rr.h - 28) / 2, 28, tok, true, 255);
        const int nameX = rr.x + 54 + badgeW + 12;
        fonts_.semibold.drawTruncated(c, storeName, nameX, fonts_.semibold.centeredY(rr.y, rr.h, 18), 18, 136, kWhite);

        // Right-side action buttons
        int rightCursor = rr.x + rr.w - 14;
        if (linkable) {
            if (!linked) {
                const std::string btnLbl = tr(Str::GfnStoreLinkAccount);
                const int bw = fonts_.semibold.measure(btnLbl, 15) + 24;
                Rect linkBtn{rightCursor - bw, rr.y + (rr.h - 32) / 2, bw, 32};
                gfnStoresLinkRects_.push_back({i, linkBtn});
                const bool colFocus = rowFocused && gfnStoresModalCol_ >= 1;
                c.fillRect(linkBtn, colFocus ? rgba(118, 185, 0, 200) : rgba(118, 185, 0, 48), 9);
                c.strokeRect(linkBtn, colFocus ? kWhite : rgba(163, 230, 53, 175), colFocus ? 2 : 1, 9);
                fonts_.semibold.draw(c, btnLbl, linkBtn.x + 12, fonts_.semibold.centeredY(linkBtn.y, linkBtn.h, 15), 15,
                                     colFocus ? rgba(12, 20, 8) : rgba(217, 249, 157));
                rightCursor = linkBtn.x - 10;
            } else {
                const int unlinkCol = syncable ? 2 : 1;
                const bool confirmingUnlink = (gfnStoresUnlinkConfirmStore_ == slug);
                const std::string unlinkLbl = confirmingUnlink ? std::string(tr(Str::GfnStoreUnlinkConfirm))
                                                               : std::string(tr(Str::GfnStoreUnlink));
                const int uw = fonts_.semibold.measure(unlinkLbl, 15) + 22;
                Rect unlinkBtn{rightCursor - uw, rr.y + (rr.h - 32) / 2, uw, 32};
                gfnStoresUnlinkRects_.push_back({i, unlinkBtn});
                const bool uFocus = rowFocused && gfnStoresModalCol_ == unlinkCol;
                c.fillRect(unlinkBtn,
                           confirmingUnlink ? rgba(220, 38, 38, 220)
                                            : (uFocus ? rgba(220, 38, 38, 150) : rgba(255, 255, 255, 16)),
                           9);
                c.strokeRect(unlinkBtn,
                             uFocus ? kWhite
                                    : (confirmingUnlink ? rgba(252, 165, 165) : rgba(255, 255, 255, 65)),
                             uFocus ? 2 : 1, 9);
                fonts_.semibold.draw(c, unlinkLbl, unlinkBtn.x + 11, fonts_.semibold.centeredY(unlinkBtn.y, unlinkBtn.h, 15), 15,
                                     (confirmingUnlink || uFocus) ? kWhite : kGray);
                rightCursor = unlinkBtn.x - 8;

                if (syncable) {
                    const std::string syncLbl = syncing ? std::string(tr(Str::GfnStoreSyncing)) : std::string(tr(Str::GfnStoreResync));
                    const int sw = fonts_.semibold.measure(syncLbl, 15) + 22;
                    Rect syncBtn{rightCursor - sw, rr.y + (rr.h - 32) / 2, sw, 32};
                    gfnStoresSyncRects_.push_back({i, syncBtn});
                    const bool sFocus = rowFocused && gfnStoresModalCol_ == 1;
                    c.fillRect(syncBtn, sFocus ? rgba(118, 185, 0, 200) : rgba(118, 185, 0, 36), 9);
                    c.strokeRect(syncBtn, sFocus ? kWhite : rgba(163, 230, 53, 140), sFocus ? 2 : 1, 9);
                    fonts_.semibold.draw(c, syncLbl, syncBtn.x + 11, fonts_.semibold.centeredY(syncBtn.y, syncBtn.h, 15), 15,
                                         sFocus ? rgba(12, 20, 8) : rgba(217, 249, 157));
                    rightCursor = syncBtn.x - 12;
                }
            }
        }

        // Status column between store name and action buttons
        const int statusX = rr.x + 236;
        const int maxStatusW = std::max(60, rightCursor - statusX - 8);
        if (!linkable) {
            fonts_.semibold.drawTruncated(c, tr(Str::GfnStoreCatalogOnly), statusX,
                                          fonts_.semibold.centeredY(rr.y, rr.h, 16), 16, maxStatusW, kDim);
        } else if (syncing) {
            drawSpinner(c, static_cast<float>(statusX + 10), static_cast<float>(rr.y + rr.h / 2), 9.0f, nowMs);
            fonts_.semibold.drawTruncated(c, tr(Str::GfnStoreSyncing), statusX + 26,
                                          fonts_.semibold.centeredY(rr.y, rr.h, 16), 16, std::max(40, maxStatusW - 26),
                                          rgba(253, 224, 71));
        } else if (linked) {
            std::string stTxt = tr(Str::GfnStoreLinked);
            if (!userDisplay.empty()) stTxt += " • " + userDisplay;
            if (syncedGames > 0) stTxt += " • " + trf(Str::GfnStoreSyncedCount, std::to_string(syncedGames));
            else if (!syncable) stTxt += " • " + std::string(tr(Str::GfnStoreLinkOnly));
            fonts_.semibold.drawTruncated(c, stTxt, statusX, fonts_.semibold.centeredY(rr.y, rr.h, 16),
                                          16, maxStatusW, rgba(134, 239, 172));
        } else {
            fonts_.semibold.drawTruncated(c, tr(Str::GfnStoreNotLinked), statusX,
                                          fonts_.semibold.centeredY(rr.y, rr.h, 16), 16, maxStatusW, kDim);
        }

        ry += rowH + rowGap;
    }

    // Global "Resync all & refresh library" button
    ry += 5;
    gfnStoresRefreshAllRect_ = {mx + 32, ry, mw - 64, 48};
    const bool modalBusy = link.busy && !link.active;
    const bool refreshFocused = (gfnStoresModalFocus_ == kCount) && !modalBusy;
    c.fillRect(gfnStoresRefreshAllRect_,
               modalBusy ? rgba(255, 255, 255, 14)
                         : (refreshFocused ? rgba(118, 185, 0, 210) : rgba(118, 185, 0, 40)),
               12);
    c.strokeRect(gfnStoresRefreshAllRect_,
                 modalBusy ? rgba(255, 255, 255, 42)
                           : (refreshFocused ? kWhite : rgba(163, 230, 53, 160)),
                 refreshFocused ? 2 : 1, 12);
    {
        const std::string refLbl = tr(modalBusy ? Str::GfnStoreSyncing : Str::GfnStoreResyncAll);
        const int rw = fonts_.semibold.measure(refLbl, 18);
        fonts_.semibold.draw(c, refLbl, gfnStoresRefreshAllRect_.x + (gfnStoresRefreshAllRect_.w - rw) / 2,
                             fonts_.semibold.centeredY(gfnStoresRefreshAllRect_.y, gfnStoresRefreshAllRect_.h, 18),
                             18, modalBusy ? kGray : (refreshFocused ? rgba(12, 20, 8) : rgba(217, 249, 157)));
    }

    drawHints(c, {{kIconCross, tr(Str::Select)},
                  {kIconDpadLR, tr(Str::Adjust)},
                  {kIconTriangle, tr(Str::GfnStoreLinkAccount)},
                  {kIconCircle, tr(Str::Back)}});
}

void AppUi::drawOskModal(Canvas& c, uint64_t nowMs) {
    (void)nowMs;
    c.fillRect({0, 0, kW, kH}, rgba(0, 0, 0, 175));
    const Rect modal = oskModalRect();
    const int mx = modal.x, my = modal.y, mw = modal.w, mh = modal.h;
    c.fillRect({mx, my, mw, mh}, rgba(30, 32, 38, 250), 22);
    c.strokeRect({mx, my, mw, mh}, rgba(255, 255, 255, 70), 2, 22);

    const char* prompt = tr(Str::OskPromptDisplayName);
    fonts_.bold.draw(c, prompt, mx + 44, my + 34, 30, kWhite);

    Rect box{mx + 44, my + 90, mw - 88, 66};
    c.fillRect(box, rgba(16, 18, 22, 255), 14);
    c.strokeRect(box, rgba(255, 255, 255, 90), 2, 14);
    std::string shown = oskBuffer_;
    while (fonts_.semibold.measure(shown + "_", 26) > box.w - 36 && !shown.empty()) {
        shown.erase(shown.begin());
    }
    fonts_.semibold.draw(c, shown + "_", box.x + 18, fonts_.semibold.centeredY(box.y, box.h, 26), 26, kWhite);

    for (int r = 0; r < kOskCharRows; ++r) {
        for (int col = 0; col < kOskCharCols; ++col) {
            Rect kr = oskCharRect(r, col);
            oskCharRects_[r][col] = kr;
            const bool on = (oskKeyRow_ == r && oskKeyCol_ == col);
            c.fillRect(kr, on ? rgba(255, 255, 255, 42) : rgba(255, 255, 255, 18), 12);
            if (on) c.strokeRect({kr.x - 3, kr.y - 3, kr.w + 6, kr.h + 6}, kWhite, 3, 15);
            const char* ch = oskCharAt(r, col, oskShift_);
            int cw = fonts_.bold.measure(ch, 26);
            fonts_.bold.draw(c, ch, kr.x + (kr.w - cw) / 2, fonts_.bold.centeredY(kr.y, kr.h, 26), 26, kWhite);
        }
    }

    const char* actLabels[kOskActionCols] = {
        tr(Str::KeySpace), tr(Str::KeyDelete), tr(Str::KeyClear), tr(Str::SaveLabel), tr(Str::CancelLabel),
        oskShift_ ? "ABC" : "abc"
    };
    for (int col = 0; col < kOskActionCols; ++col) {
        Rect ar = oskActionRect(col);
        oskActionRects_[col] = ar;
        const bool on = (oskKeyRow_ == kOskCharRows && oskKeyCol_ == col);
        Color bg = (col == 3) ? (on ? rgba(22, 163, 74, 245) : rgba(16, 124, 16, 195))
                 : (col == 4) ? (on ? rgba(220, 38, 38, 250) : rgba(185, 28, 28, 195))
                 : (col == 5 && oskShift_) ? (on ? rgba(59, 130, 246, 245) : rgba(59, 130, 246, 195))
                                           : (on ? rgba(255, 255, 255, 40) : rgba(255, 255, 255, 20));
        c.fillRect(ar, bg, 12);
        if (on) c.strokeRect({ar.x - 3, ar.y - 3, ar.w + 6, ar.h + 6}, kWhite, 3, 15);
        std::string lbl = fonts_.semibold.fit(actLabels[col], 22, ar.w - 16);
        int lw = fonts_.semibold.measure(lbl, 22);
        fonts_.semibold.draw(c, lbl, ar.x + (ar.w - lw) / 2, fonts_.semibold.centeredY(ar.y, ar.h, 22), 22, kWhite);
    }

    drawHints(c, {{kIconCross, tr(Str::Select)}, {kIconCircle, tr(Str::CancelLabel)}});
}

}  // namespace xc::ui

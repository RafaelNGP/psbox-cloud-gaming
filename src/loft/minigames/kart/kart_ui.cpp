// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP

#include "loft/minigames/kart/kart_ui.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>

#include "loft/loft_renderer.h"

namespace xc::loft::kart {
namespace {

constexpr int kIntW = 425;
constexpr int kIntH = 226;
constexpr int kScale = 4; // 425*4 = 1700, 226*4 = 904
constexpr int kHorizonY = 86;
constexpr float kCamBackDist = 44.0f;
constexpr float kCamHeight = 28.0f;
constexpr float kFocalLen = 155.0f;

constexpr ui::Color kTextPrimary = ui::rgba(248, 250, 252);
constexpr ui::Color kTextSecondary = ui::rgba(203, 213, 225);
constexpr ui::Color kTextDim = ui::rgba(148, 163, 184);
constexpr ui::Color kGold = ui::rgba(250, 204, 21);
constexpr ui::Color kGoldBg = ui::rgba(250, 204, 21, 36);
constexpr ui::Color kGoldBorder = ui::rgba(250, 204, 21, 185);
constexpr ui::Color kEmerald = ui::rgba(16, 185, 129);
constexpr ui::Color kEmeraldBorder = ui::rgba(16, 185, 129, 185);
constexpr ui::Color kDanger = ui::rgba(239, 68, 68);
constexpr ui::Color kPinkNeon = ui::rgba(236, 72, 153);
constexpr ui::Color kBorderMuted = ui::rgba(71, 85, 105, 195);
constexpr ui::Color kScrim = ui::rgba(6, 10, 18, 178);

struct KartClipGuard {
    ui::Canvas& canvas;
    ui::Rect prev;
    explicit KartClipGuard(ui::Canvas& c, ui::Rect r) : canvas(c), prev(c.clip()) {
        int x0 = std::max(prev.x, r.x);
        int y0 = std::max(prev.y, r.y);
        int x1 = std::min(prev.x + prev.w, r.x + r.w);
        int y1 = std::min(prev.y + prev.h, r.y + r.h);
        canvas.setClip({x0, y0, std::max(0, x1 - x0), std::max(0, y1 - y0)});
    }
    ~KartClipGuard() { canvas.setClip(prev); }
};

bool pointInRect(int x, int y, ui::Rect r) {
    return x >= r.x && y >= r.y && x < r.x + r.w && y < r.y + r.h;
}

ui::Rect kartViewportRect(int cw, int ch) {
    const int w = std::min(1700, cw - 80);
    const int h = std::min(904, ch - 160);
    return {(cw - w) / 2, 88 + std::max(0, (ch - 160 - h) / 2), w, h};
}

ui::Rect finishModalRect(ui::Rect box) {
    const int mw = std::min(740, box.w - 40);
    const int mh = std::min(468, box.h - 40);
    return {box.x + (box.w - mw) / 2, box.y + (box.h - mh) / 2, mw, mh};
}

ui::Rect pauseModalRect(ui::Rect box) {
    const int mw = std::min(480, box.w - 40);
    const int mh = std::min(340, box.h - 40);
    return {box.x + (box.w - mw) / 2, box.y + (box.h - mh) / 2, mw, mh};
}

inline uint32_t lerpColor(uint32_t a, uint32_t b, int t256) {
    const int inv = 256 - t256;
    const uint32_t r = (((a & 0xFFu) * inv) + ((b & 0xFFu) * t256)) >> 8;
    const uint32_t g = ((((a >> 8) & 0xFFu) * inv) + (((b >> 8) & 0xFFu) * t256)) >> 8;
    const uint32_t bl = ((((a >> 16) & 0xFFu) * inv) + (((b >> 16) & 0xFFu) * t256)) >> 8;
    return 0xFF000000u | (bl << 16) | (g << 8) | r;
}

std::string formatClock(float sec) {
    const int tenths = std::max(0, static_cast<int>(std::floor(sec * 10.0f)));
    const int mins = tenths / 600;
    const int secs = (tenths / 10) % 60;
    const int d = tenths % 10;
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%02d:%02d.%d", mins, secs, d);
    return std::string(buf);
}

void drawBananaGraphic(ui::Canvas& canvas, float cx, float cy, float size) {
    const float r = std::max(4.0f, size * 0.45f);
    canvas.fillCircle(cx, cy + r * 0.15f, r, ui::rgba(250, 204, 21));
    canvas.fillCircle(cx + r * 0.16f, cy - r * 0.24f, r * 0.72f, ui::rgba(20, 26, 40, 220));
    canvas.fillCircle(cx, cy + r * 0.18f, r * 0.88f, ui::rgba(250, 204, 21));
    canvas.fillCircle(cx + r * 0.22f, cy - r * 0.30f, r * 0.65f, ui::rgba(16, 22, 34, 0));
    // Crescent banana body with brown stem
    canvas.fillRect({static_cast<int>(cx - r * 0.72f), static_cast<int>(cy - r * 0.05f),
                     static_cast<int>(std::max(4.0f, r * 1.45f)), static_cast<int>(std::max(3.0f, r * 0.56f))},
                    ui::rgba(253, 224, 71), static_cast<int>(std::max(2.0f, r * 0.28f)));
    canvas.fillRect({static_cast<int>(cx - r * 0.58f), static_cast<int>(cy + r * 0.18f),
                     static_cast<int>(std::max(4.0f, r * 1.16f)), static_cast<int>(std::max(2.0f, r * 0.35f))},
                    ui::rgba(234, 179, 8), 2);
    canvas.fillRect({static_cast<int>(cx - r * 0.15f), static_cast<int>(cy - r * 0.55f),
                     static_cast<int>(std::max(2.0f, r * 0.32f)), static_cast<int>(std::max(3.0f, r * 0.42f))},
                    ui::rgba(120, 53, 15), 1);
}

void drawGreenShellGraphic(ui::Canvas& canvas, float cx, float cy, float size) {
    const float r = std::max(4.0f, size * 0.46f);
    canvas.fillCircle(cx, cy, r, ui::rgba(22, 163, 74));
    canvas.strokeCircle(cx, cy, r, std::max(1.5f, r * 0.22f), ui::rgba(241, 245, 249));
    canvas.fillCircle(cx - r * 0.22f, cy - r * 0.22f, r * 0.32f, ui::rgba(74, 222, 128));
    canvas.fillRect({static_cast<int>(cx - r * 0.55f), static_cast<int>(cy + r * 0.24f),
                     static_cast<int>(std::max(4.0f, r * 1.10f)), static_cast<int>(std::max(2.0f, r * 0.26f))},
                    ui::rgba(254, 240, 138), 2);
}

} // namespace

void KartUi::startNewRace(const AvatarConfig& playerAvatar,
                          const std::string& playerName,
                          uint32_t seed) {
    playerAvatar_ = playerAvatar;
    playerName_ = playerName.empty() ? "Player" : playerName;
    baseSeed_ = (seed != 0u) ? seed : 0x4B415254u;

    engine_.startNewRace(playerAvatar_, playerName_, baseSeed_, 3, 4);
    started_ = true;
    paused_ = false;
    exitRequested_ = false;
    pauseFocusBtn_ = 0;
    finishFocusBtn_ = 0;
    postFinishLockSec_ = 0.0f;
    goBannerTimer_ = 0.0f;
    rouletteTimer_ = 0.0f;
    pendingInput_ = KartInput{};

    mode7Fb_.assign(static_cast<size_t>(kIntW * kIntH), 0xFF000000u);
    rebuildAvatarCache();
}

void KartUi::rebuildAvatarCache() {
    const int n = std::min(engine_.numRacers(), 6);
    for (int i = 0; i < n; ++i) {
        const auto& k = engine_.kart(i);
        for (int f = 0; f < 4; ++f) {
            cachedAvatarFacings_[static_cast<size_t>(i)][static_cast<size_t>(f)] =
                LoftRenderer::renderAvatarSprite(k.avatar, static_cast<Facing>(f), 64);
        }
    }
}

void KartUi::triggerRematch() {
    ++rematchCounter_;
    const uint32_t nextSeed = baseSeed_ + rematchCounter_ * 0x9E3779B9u;
    startNewRace(playerAvatar_, playerName_, nextSeed);
}

void KartUi::update(float dtSeconds) {
    if (!started_) return;
    const float dt = std::clamp(dtSeconds, 0.0f, 0.05f);
    if (dt <= 0.0f) return;

    if (paused_) return;

    const RacePhase prevPhase = engine_.phase();
    const KartItem prevHeld = engine_.playerKart().heldItem;

    engine_.step(dt, pendingInput_);
    pendingInput_.useItem = false;

    if (prevPhase == RacePhase::Countdown && engine_.phase() == RacePhase::Racing) {
        goBannerTimer_ = 1.10f;
    }
    if (prevPhase != RacePhase::Finished && engine_.phase() == RacePhase::Finished) {
        postFinishLockSec_ = 0.60f;
        finishFocusBtn_ = 0;
    }

    if (engine_.phase() == RacePhase::Finished && postFinishLockSec_ > 0.0f) {
        postFinishLockSec_ = std::max(0.0f, postFinishLockSec_ - dt);
    }
    if (goBannerTimer_ > 0.0f) {
        goBannerTimer_ = std::max(0.0f, goBannerTimer_ - dt);
    }
    if (prevHeld == KartItem::None && engine_.playerKart().heldItem != KartItem::None) {
        rouletteTimer_ = 0.70f;
    }
    if (rouletteTimer_ > 0.0f) {
        rouletteTimer_ = std::max(0.0f, rouletteTimer_ - dt);
    }
}

void KartUi::handleInput(const ui::NavInput& nav) {
    if (!started_) return;

    if (nav.back || nav.esc) {
        if (paused_) {
            paused_ = false;
        } else {
            exitRequested_ = true;
        }
        return;
    }

    if (engine_.isFinished()) {
        pendingInput_ = KartInput{};
        if (nav.left || nav.right || nav.up || nav.down) {
            finishFocusBtn_ = 1 - finishFocusBtn_;
        } else if (nav.triangle) {
            triggerRematch();
        } else if (nav.accept && postFinishLockSec_ <= 0.0f) {
            if (finishFocusBtn_ == 0) {
                triggerRematch();
            } else {
                exitRequested_ = true;
            }
        }
        return;
    }

    if (nav.options) {
        paused_ = !paused_;
        pauseFocusBtn_ = 0;
        pendingInput_ = KartInput{};
        return;
    }

    if (paused_) {
        pendingInput_ = KartInput{};
        if (nav.up) {
            pauseFocusBtn_ = (pauseFocusBtn_ + 2) % 3;
        } else if (nav.down) {
            pauseFocusBtn_ = (pauseFocusBtn_ + 1) % 3;
        } else if (nav.accept) {
            if (pauseFocusBtn_ == 0) {
                paused_ = false;
            } else if (pauseFocusBtn_ == 1) {
                triggerRematch();
            } else {
                exitRequested_ = true;
            }
        }
        return;
    }

    // Continuous driving inputs (gamepad + PC keyboard)
    float steer = 0.0f;
    if (std::fabs(nav.stickX) >= 0.08f) {
        steer = std::clamp(nav.stickX, -1.0f, 1.0f);
    } else if (std::fabs(nav.rawLX) >= 0.15f) {
        steer = std::clamp(nav.rawLX, -1.0f, 1.0f);
    } else {
        const float r = (nav.rightHeld || nav.right) ? 1.0f : 0.0f;
        const float l = (nav.leftHeld || nav.left) ? 1.0f : 0.0f;
        steer = r - l;
    }

    const bool accel = nav.acceptHeld || (nav.r2Analog > 0.20f) || (nav.stickY < -0.35f) ||
                       nav.upHeld || nav.up;
    const bool brake = nav.squareHeld || (nav.l2Analog > 0.20f) || (nav.stickY > 0.35f) ||
                       nav.downHeld || nav.down;

    pendingInput_.steer = steer;
    pendingInput_.accelerate = accel;
    pendingInput_.brakeOrReverse = brake;
    if (nav.triangle || nav.r1 || nav.l1 || nav.accept) {
        pendingInput_.useItem = true;
    }
}

bool KartUi::handlePointer(int x, int y, bool clicked, int /*wheelDelta*/) {
    if (!started_) return false;

    const ui::Rect box = kartViewportRect(1920, 1080);

    if (paused_) {
        const ui::Rect modal = pauseModalRect(box);
        if (!pointInRect(x, y, modal)) {
            if (clicked) paused_ = false;
            return true;
        }
        for (int i = 0; i < 3; ++i) {
            ui::Rect row{modal.x + 28, modal.y + 96 + i * 72, modal.w - 56, 56};
            if (pointInRect(x, y, row)) {
                pauseFocusBtn_ = i;
                if (clicked) {
                    if (i == 0) paused_ = false;
                    else if (i == 1) triggerRematch();
                    else exitRequested_ = true;
                }
                return true;
            }
        }
        return true;
    }

    if (engine_.isFinished()) {
        const ui::Rect modal = finishModalRect(box);
        const int btnW = (modal.w - 76) / 2;
        ui::Rect rematchBtn{modal.x + 28, modal.y + modal.h - 74, btnW, 48};
        ui::Rect exitBtn{rematchBtn.x + btnW + 20, modal.y + modal.h - 74, btnW, 48};
        if (pointInRect(x, y, rematchBtn)) {
            finishFocusBtn_ = 0;
            if (clicked) triggerRematch();
            return true;
        }
        if (pointInRect(x, y, exitBtn)) {
            finishFocusBtn_ = 1;
            if (clicked) exitRequested_ = true;
            return true;
        }
        return true;
    }

    return pointInRect(x, y, box);
}

bool KartUi::consumeExitRequest() {
    const bool r = exitRequested_;
    exitRequested_ = false;
    return r;
}

bool KartUi::consumePendingWinGold(int& outGold) {
    outGold = engine_.consumePendingWinGold();
    return outGold > 0;
}

void KartUi::render(ui::Canvas& canvas, const ui::Fonts& fonts, float nowSeconds) const {
    if (!started_) return;

    const int cw = canvas.width();
    const int ch = canvas.height();
    const ui::Rect box = kartViewportRect(cw, ch);

    canvas.fillRect({0, 0, cw, ch}, kScrim);
    canvas.fillRect({box.x + 4, box.y + 8, box.w, box.h}, ui::rgba(0, 0, 0, 150), 16);

    const KartState& player = engine_.playerKart();
    const float camTheta = player.heading;
    const float fwdX = std::cos(camTheta);
    const float fwdY = std::sin(camTheta);
    const float rightX = -fwdY;
    const float rightY = fwdX;
    const float camX = player.x - fwdX * kCamBackDist;
    const float camY = player.y - fwdY * kCamBackDist;

    if (mode7Fb_.size() < static_cast<size_t>(kIntW * kIntH)) {
        mode7Fb_.assign(static_cast<size_t>(kIntW * kIntH), 0xFF000000u);
    }

    // 1. Top 38%: SNES Parallax Sky, Clouds & Two-Layer Horizon Hills
    const uint32_t skyTop = ui::rgba(38, 110, 218);
    const uint32_t skyBot = ui::rgba(176, 226, 252);
    for (int sy = 0; sy < kHorizonY; ++sy) {
        const int t256 = (sy * 256) / std::max(1, kHorizonY - 1);
        const uint32_t rowSky = lerpColor(skyTop, skyBot, t256);
        uint32_t* dst = &mode7Fb_[static_cast<size_t>(sy) * static_cast<size_t>(kIntW)];
        for (int sx = 0; sx < kIntW; ++sx) {
            dst[sx] = rowSky;
        }
    }

    // Soft clouds drifting with camera heading
    const uint32_t cloudWhite = ui::rgba(246, 251, 255);
    const uint32_t cloudShade = ui::rgba(216, 236, 252);
    for (int c = 0; c < 5; ++c) {
        const float rawCx = static_cast<float>(c) * 102.0f - camTheta * 52.0f + 40.0f;
        const float wrapW = static_cast<float>(kIntW + 96);
        const int cx = static_cast<int>(std::fmod(std::fmod(rawCx, wrapW) + wrapW, wrapW)) - 48;
        const int cy = 14 + (c % 3) * 12;
        const int rw = 24 + (c % 2) * 10;
        const int rh = 7 + (c % 2) * 2;
        for (int dy = -rh; dy <= rh; ++dy) {
            const int py = cy + dy;
            if (py < 0 || py >= kHorizonY - 12) continue;
            const float normY = static_cast<float>(dy) / static_cast<float>(rh);
            const int halfSpan = static_cast<int>(static_cast<float>(rw) * std::sqrt(std::max(0.0f, 1.0f - normY * normY)));
            const uint32_t col = (dy > rh / 2) ? cloudShade : cloudWhite;
            uint32_t* dst = &mode7Fb_[static_cast<size_t>(py) * static_cast<size_t>(kIntW)];
            const int x0 = std::max(0, cx - halfSpan);
            const int x1 = std::min(kIntW - 1, cx + halfSpan);
            for (int px = x0; px <= x1; ++px) {
                dst[px] = col;
            }
        }
    }

    // Far & near horizon hills
    const uint32_t farHillCol = ui::rgba(76, 128, 152);
    const uint32_t nearHillCol = ui::rgba(50, 134, 72);
    const uint32_t horizonLineCol = ui::rgba(196, 236, 254);
    for (int sx = 0; sx < kIntW; ++sx) {
        const float u = static_cast<float>(sx) / static_cast<float>(kIntW);
        const int farH = static_cast<int>(11.0f + 6.5f * std::sin(u * 9.5f + camTheta * 2.0f) +
                                          3.5f * std::cos(u * 21.0f + camTheta * 2.0f));
        const int nearH = static_cast<int>(6.0f + 4.5f * std::sin(u * 15.0f + camTheta * 4.0f));
        for (int sy = std::max(0, kHorizonY - farH); sy < kHorizonY; ++sy) {
            mode7Fb_[static_cast<size_t>(sy) * static_cast<size_t>(kIntW) + static_cast<size_t>(sx)] = farHillCol;
        }
        for (int sy = std::max(0, kHorizonY - nearH); sy < kHorizonY; ++sy) {
            mode7Fb_[static_cast<size_t>(sy) * static_cast<size_t>(kIntW) + static_cast<size_t>(sx)] = nearHillCol;
        }
        mode7Fb_[static_cast<size_t>(kHorizonY - 1) * static_cast<size_t>(kIntW) + static_cast<size_t>(sx)] = horizonLineCol;
    }

    // 2. Bottom 62%: Mode-7 Perspective Scanline Ground Renderer
    constexpr float R = KartEngine::trackCenterRadius();
    constexpr float W = KartEngine::trackHalfWidth();
    constexpr float rInBar = KartEngine::trackInnerBarrierRadius();
    constexpr float rOutBar = KartEngine::trackOuterBarrierRadius();
    constexpr float rRoadMin2 = (R - W - 8.0f) * (R - W - 8.0f);
    constexpr float rRoadMax2 = (R + W + 8.0f) * (R + W + 8.0f);
    constexpr float rBarInMin2 = (rInBar - 7.0f) * (rInBar - 7.0f);
    constexpr float rBarInMax2 = (rInBar + 7.0f) * (rInBar + 7.0f);
    constexpr float rBarOutMin2 = (rOutBar - 7.0f) * (rOutBar - 7.0f);
    constexpr float rBarOutMax2 = (rOutBar + 7.0f) * (rOutBar + 7.0f);

    const uint32_t colAsphaltA = ui::rgba(74, 80, 92);
    const uint32_t colAsphaltB = ui::rgba(66, 72, 84);
    const uint32_t colCenterDash = ui::rgba(232, 236, 242);
    const uint32_t colCurbRed = ui::rgba(224, 46, 46);
    const uint32_t colCurbWhite = ui::rgba(244, 246, 250);
    const uint32_t colGrassInA = ui::rgba(46, 162, 68);
    const uint32_t colGrassInB = ui::rgba(58, 182, 80);
    const uint32_t colGrassOutA = ui::rgba(36, 132, 56);
    const uint32_t colGrassOutB = ui::rgba(44, 148, 66);
    const uint32_t colBarYellow = ui::rgba(245, 196, 24);
    const uint32_t colBarDark = ui::rgba(32, 38, 52);
    const uint32_t colCheckWhite = ui::rgba(248, 250, 252);
    const uint32_t colCheckDark = ui::rgba(22, 26, 36);
    const uint32_t fogCol = skyBot;

    const float uLeft = (0.5f - static_cast<float>(kIntW) * 0.5f) / kFocalLen;
    for (int sy = kHorizonY; sy < kIntH; ++sy) {
        const float dy = static_cast<float>(sy - kHorizonY) + 0.5f;
        const float dist = (kCamHeight * kFocalLen) / dy;
        const int fog256 = std::clamp(static_cast<int>((1.0f - dy / 22.0f) * 218.0f), 0, 218);

        float wx = camX + dist * (fwdX + uLeft * rightX);
        float wy = camY + dist * (fwdY + uLeft * rightY);
        const float stepWx = (dist / kFocalLen) * rightX;
        const float stepWy = (dist / kFocalLen) * rightY;

        uint32_t* dst = &mode7Fb_[static_cast<size_t>(sy) * static_cast<size_t>(kIntW)];
        for (int sx = 0; sx < kIntW; ++sx) {
            const float r2 = wx * wx + wy * wy;
            uint32_t pxCol;

            if (r2 >= rRoadMin2 && r2 <= rRoadMax2) {
                const float r = std::sqrt(r2);
                const float d = std::fabs(r - R);
                if (d <= W - 6.0f) {
                    if (wx > 0.0f && std::fabs(wy) < 10.0f) {
                        const int cx = static_cast<int>(std::floor(wx / 6.0f));
                        const int cy = static_cast<int>(std::floor(wy / 6.0f));
                        pxCol = ((cx ^ cy) & 1) ? colCheckWhite : colCheckDark;
                    } else if (d < 2.6f) {
                        const float ang = std::atan2(wy, wx);
                        const int dash = static_cast<int>(std::floor((ang + kPi) * 24.0f)) & 1;
                        if (dash) {
                            pxCol = colCenterDash;
                        } else {
                            const int gx = static_cast<int>(std::floor(wx / 8.0f));
                            const int gy = static_cast<int>(std::floor(wy / 8.0f));
                            pxCol = ((gx ^ gy) & 1) ? colAsphaltA : colAsphaltB;
                        }
                    } else {
                        const int gx = static_cast<int>(std::floor(wx / 8.0f));
                        const int gy = static_cast<int>(std::floor(wy / 8.0f));
                        pxCol = ((gx ^ gy) & 1) ? colAsphaltA : colAsphaltB;
                    }
                } else if (d <= W + 6.0f) {
                    const float ang = std::atan2(wy, wx);
                    const int stripe = static_cast<int>(std::floor((ang + kPi) * 28.0f)) & 1;
                    pxCol = stripe ? colCurbRed : colCurbWhite;
                } else {
                    const int ix = static_cast<int>(std::floor(wx / 18.0f));
                    const int iy = static_cast<int>(std::floor(wy / 18.0f));
                    pxCol = ((ix ^ iy) & 1) ? colGrassInA : colGrassInB;
                }
            } else if ((r2 >= rBarInMin2 && r2 <= rBarInMax2) || (r2 >= rBarOutMin2 && r2 <= rBarOutMax2)) {
                const float ang = std::atan2(wy, wx);
                const int stripe = static_cast<int>(std::floor((ang + kPi) * 32.0f)) & 1;
                pxCol = stripe ? colBarYellow : colBarDark;
            } else if (r2 > rBarInMax2 && r2 < rBarOutMin2) {
                const int ix = static_cast<int>(std::floor(wx / 18.0f));
                const int iy = static_cast<int>(std::floor(wy / 18.0f));
                pxCol = ((ix ^ iy) & 1) ? colGrassInA : colGrassInB;
            } else {
                const int ix = static_cast<int>(std::floor(wx / 22.0f));
                const int iy = static_cast<int>(std::floor(wy / 22.0f));
                pxCol = ((ix ^ iy) & 1) ? colGrassOutA : colGrassOutB;
            }

            dst[sx] = (fog256 > 0) ? lerpColor(pxCol, fogCol, fog256) : pxCol;
            wx += stepWx;
            wy += stepWy;
        }
    }

    // 3. Blit internal Mode-7 framebuffer to Canvas::data() (integer 4x fast path or general scaled fallback)
    {
        uint32_t* canvasPx = canvas.data();
        const int stride = canvas.width();
        const ui::Rect clip = canvas.clip();
        const int dstX0 = std::max(box.x, clip.x);
        const int dstY0 = std::max(box.y, clip.y);
        const int dstX1 = std::min(box.x + box.w, clip.x + clip.w);
        const int dstY1 = std::min(box.y + box.h, clip.y + clip.h);

        if (dstX1 > dstX0 && dstY1 > dstY0) {
            if (box.w == kIntW * kScale && box.h == kIntH * kScale && dstX0 == box.x && dstX1 == box.x + box.w) {
                for (int sy = 0; sy < kIntH; ++sy) {
                    const int outY = box.y + sy * kScale;
                    if (outY + kScale <= dstY0 || outY >= dstY1) continue;
                    const uint32_t* srcRow = &mode7Fb_[static_cast<size_t>(sy) * static_cast<size_t>(kIntW)];
                    const int firstY = std::max(outY, dstY0);
                    const int lastY = std::min(outY + kScale, dstY1);
                    uint32_t* baseRow = canvasPx + static_cast<size_t>(firstY) * static_cast<size_t>(stride) +
                                        static_cast<size_t>(box.x);
                    for (int sx = 0; sx < kIntW; ++sx) {
                        const uint32_t p = srcRow[sx];
                        uint32_t* dst4 = baseRow + sx * kScale;
                        dst4[0] = p;
                        dst4[1] = p;
                        dst4[2] = p;
                        dst4[3] = p;
                    }
                    const size_t rowBytes = static_cast<size_t>(box.w) * sizeof(uint32_t);
                    for (int ry = firstY + 1; ry < lastY; ++ry) {
                        uint32_t* dupRow = canvasPx + static_cast<size_t>(ry) * static_cast<size_t>(stride) +
                                           static_cast<size_t>(box.x);
                        std::memcpy(dupRow, baseRow, rowBytes);
                    }
                }
            } else {
                for (int dy = dstY0; dy < dstY1; ++dy) {
                    const int sy = ((dy - box.y) * kIntH) / std::max(1, box.h);
                    const uint32_t* srcRow = &mode7Fb_[static_cast<size_t>(sy) * static_cast<size_t>(kIntW)];
                    uint32_t* dstRow = canvasPx + static_cast<size_t>(dy) * static_cast<size_t>(stride);
                    for (int dx = dstX0; dx < dstX1; ++dx) {
                        const int sx = ((dx - box.x) * kIntW) / std::max(1, box.w);
                        dstRow[dx] = srcRow[sx];
                    }
                }
            }
        }
    }

    // 4. Far-to-Near 3D Billboard Sprites inside clipped viewport
    {
        KartClipGuard vpClip(canvas, box);
        const float scaleX = static_cast<float>(box.w) / static_cast<float>(kIntW);
        const float scaleY = static_cast<float>(box.h) / static_cast<float>(kIntH);

        enum class BillboardKind : uint8_t { ItemBox, Banana, Shell, Kart };
        struct Billboard {
            BillboardKind kind;
            int index;
            float depth;
            int screenX;
            int groundY;
            float pxPerWorld;
        };
        std::vector<Billboard> billboards;
        billboards.reserve(32);

        auto project = [&](float wx, float wy, BillboardKind kind, int idx) {
            const float dx = wx - camX;
            const float dy = wy - camY;
            const float depth = dx * fwdX + dy * fwdY;
            if (depth <= 6.0f || depth > 640.0f) return;
            const float lat = dx * rightX + dy * rightY;
            const float sxInt = static_cast<float>(kIntW) * 0.5f + (lat / depth) * kFocalLen;
            const float syInt = static_cast<float>(kHorizonY) + (kCamHeight * kFocalLen) / depth;
            const int screenX = box.x + static_cast<int>(std::lround(sxInt * scaleX));
            const int groundY = box.y + static_cast<int>(std::lround(syInt * scaleY));
            const float pxPerWorld = (kFocalLen / depth) * scaleX;
            if (screenX < box.x - 160 || screenX > box.x + box.w + 160) return;
            billboards.push_back(Billboard{kind, idx, depth, screenX, groundY, pxPerWorld});
        };

        for (int i = 0; i < static_cast<int>(engine_.itemBoxes().size()); ++i) {
            const auto& b = engine_.itemBoxes()[static_cast<size_t>(i)];
            if (b.active) project(b.x, b.y, BillboardKind::ItemBox, i);
        }
        for (int i = 0; i < static_cast<int>(engine_.bananas().size()); ++i) {
            const auto& b = engine_.bananas()[static_cast<size_t>(i)];
            project(b.x, b.y, BillboardKind::Banana, i);
        }
        for (int i = 0; i < static_cast<int>(engine_.shells().size()); ++i) {
            const auto& s = engine_.shells()[static_cast<size_t>(i)];
            project(s.x, s.y, BillboardKind::Shell, i);
        }
        for (int i = 0; i < engine_.numRacers(); ++i) {
            const auto& k = engine_.kart(i);
            project(k.x, k.y, BillboardKind::Kart, i);
        }

        std::sort(billboards.begin(), billboards.end(), [](const Billboard& a, const Billboard& b) {
            return a.depth > b.depth;
        });

        for (const auto& bb : billboards) {
            switch (bb.kind) {
                case BillboardKind::ItemBox: {
                    const int sz = std::clamp(static_cast<int>(std::lround(bb.pxPerWorld * 15.0f)), 10, 96);
                    const int bob = static_cast<int>(std::lround(std::sin(nowSeconds * 4.2f + static_cast<float>(bb.index) * 1.1f) *
                                                                static_cast<float>(sz) * 0.14f));
                    // Ground shadow
                    canvas.fillRect({bb.screenX - sz / 2, bb.groundY - std::max(2, sz / 8), sz, std::max(3, sz / 4)},
                                    ui::rgba(0, 0, 0, 95), std::max(2, sz / 8));
                    const ui::Rect boxR{bb.screenX - sz / 2, bb.groundY - sz - std::max(6, sz / 4) + bob, sz, sz};
                    const int phase = (static_cast<int>(nowSeconds * 4.0f) + bb.index) % 3;
                    const ui::Color faceCol = (phase == 0) ? ui::rgba(250, 204, 21, 228)
                                              : (phase == 1) ? ui::rgba(56, 189, 248, 228)
                                                             : ui::rgba(244, 114, 182, 228);
                    canvas.fillRect(boxR, faceCol, std::max(2, sz / 6));
                    canvas.strokeRect(boxR, ui::rgba(255, 255, 255, 235), std::max(1, sz / 14), std::max(2, sz / 6));
                    if (sz >= 16) {
                        const int qPx = std::clamp(sz - 6, 10, 48);
                        const int qw = fonts.bold.measure("?", qPx);
                        fonts.bold.draw(canvas, "?", boxR.x + (boxR.w - qw) / 2,
                                        fonts.bold.centeredY(boxR.y, boxR.h, qPx), qPx, ui::rgba(15, 23, 42));
                    }
                    break;
                }

                case BillboardKind::Banana: {
                    const float sz = std::clamp(bb.pxPerWorld * 12.0f, 8.0f, 68.0f);
                    canvas.fillCircle(static_cast<float>(bb.screenX), static_cast<float>(bb.groundY),
                                      sz * 0.42f, ui::rgba(0, 0, 0, 95));
                    drawBananaGraphic(canvas, static_cast<float>(bb.screenX),
                                      static_cast<float>(bb.groundY) - sz * 0.34f, sz);
                    break;
                }

                case BillboardKind::Shell: {
                    const float sz = std::clamp(bb.pxPerWorld * 12.0f, 8.0f, 68.0f);
                    canvas.fillCircle(static_cast<float>(bb.screenX), static_cast<float>(bb.groundY),
                                      sz * 0.44f, ui::rgba(0, 0, 0, 105));
                    drawGreenShellGraphic(canvas, static_cast<float>(bb.screenX),
                                          static_cast<float>(bb.groundY) - sz * 0.34f, sz);
                    break;
                }

                case BillboardKind::Kart: {
                    const KartState& k = engine_.kart(bb.index);
                    const int kartW = std::clamp(static_cast<int>(std::lround(bb.pxPerWorld * 23.0f)), 18, 184);
                    const int kartH = std::clamp(static_cast<int>(std::lround(bb.pxPerWorld * 18.0f)), 14, 144);
                    const int leanPx = k.isPlayer ? static_cast<int>(std::lround(k.steerVisual * static_cast<float>(kartW) * 0.08f)) : 0;

                    // Contact shadow
                    canvas.fillRect({bb.screenX - kartW / 2 - 4, bb.groundY - std::max(3, kartH / 6),
                                     kartW + 8, std::max(5, kartH / 3)},
                                    ui::rgba(0, 0, 0, 118), std::max(3, kartH / 6));

                    // Rear tires + front inset tires
                    const int tireW = std::max(4, kartW / 5);
                    const int tireH = std::max(5, static_cast<int>(static_cast<float>(kartH) * 0.46f));
                    const int chassisY = bb.groundY - kartH;
                    canvas.fillRect({bb.screenX - kartW / 2, bb.groundY - tireH, tireW, tireH}, ui::rgba(20, 24, 32), 3);
                    canvas.fillRect({bb.screenX + kartW / 2 - tireW, bb.groundY - tireH, tireW, tireH}, ui::rgba(20, 24, 32), 3);

                    // Main chassis & team-colored wing
                    const ui::Rect bodyR{bb.screenX - kartW * 3 / 8, chassisY + kartH / 4, kartW * 3 / 4, kartH * 5 / 8};
                    canvas.fillRect(bodyR, k.kartColor, std::max(3, kartH / 6));
                    canvas.strokeRect(bodyR, ui::rgba(255, 255, 255, 130), 1, std::max(3, kartH / 6));

                    // Rear spoiler & exhaust pipes
                    const ui::Rect wingR{bb.screenX - kartW * 2 / 5 + leanPx / 2, chassisY + kartH / 10,
                                         kartW * 4 / 5, std::max(3, kartH / 5)};
                    canvas.fillRect(wingR, k.kartColor, 2);
                    canvas.fillRect({bb.screenX - kartW / 6, bb.groundY - std::max(3, kartH / 4),
                                     kartW / 3, std::max(3, kartH / 5)},
                                    ui::rgba(52, 60, 74), 2);

                    if (k.speed > 40.0f) {
                        const int puffTick = static_cast<int>(nowSeconds * 16.0f + static_cast<float>(k.index)) & 1;
                        const float puffR = std::max(2.0f, static_cast<float>(kartW) * 0.055f);
                        const ui::Color puffCol = puffTick ? ui::rgba(226, 232, 240, 150) : ui::rgba(251, 146, 60, 175);
                        canvas.fillCircle(static_cast<float>(bb.screenX - kartW / 8),
                                          static_cast<float>(bb.groundY - 2), puffR, puffCol);
                        canvas.fillCircle(static_cast<float>(bb.screenX + kartW / 8),
                                          static_cast<float>(bb.groundY - 2), puffR, puffCol);
                    }

                    // Determine facing for cached 64x64 avatar sprite
                    Facing avFacing = Facing::Up;
                    if (k.spinTimer > 0.0f) {
                        static constexpr std::array<Facing, 4> kSpinCycle = {{
                            Facing::Down, Facing::Left, Facing::Up, Facing::Right
                        }};
                        const int step = static_cast<int>(k.spinVisualAngle / (kPi * 0.5f)) & 3;
                        avFacing = kSpinCycle[static_cast<size_t>(step)];
                    } else {
                        const float rel = KartEngine::wrapAnglePi(k.heading - camTheta);
                        if (std::fabs(rel) < kPi * 0.25f) {
                            avFacing = Facing::Up;
                        } else if (rel >= kPi * 0.25f && rel < kPi * 0.75f) {
                            avFacing = Facing::Right;
                        } else if (rel <= -kPi * 0.25f && rel > -kPi * 0.75f) {
                            avFacing = Facing::Left;
                        } else {
                            avFacing = Facing::Down;
                        }
                    }

                    const ui::Image& avImg = cachedAvatarFacings_[static_cast<size_t>(k.index)][static_cast<size_t>(avFacing)];
                    const int avSz = std::clamp(static_cast<int>(std::lround(static_cast<float>(kartW) * 0.72f)), 14, 132);
                    const ui::Rect avDst{
                        bb.screenX - avSz / 2 + leanPx,
                        chassisY - avSz * 3 / 4,
                        avSz,
                        avSz
                    };
                    LoftRenderer::drawScaledSubImage(canvas, avImg, {12, 4, 40, 40}, avDst, 255);

                    // Floating opponent rank tag when reasonably close
                    if (!k.isPlayer && bb.depth < 280.0f && kartW >= 26) {
                        const std::string tag = "#" + std::to_string(k.place);
                        const int tw = fonts.bold.measure(tag, 12) + 12;
                        ui::Rect tagR{bb.screenX - tw / 2, avDst.y - 22, tw, 18};
                        canvas.fillRect(tagR, ui::rgba(10, 15, 25, 195), 9);
                        canvas.strokeRect(tagR, ui::withAlpha(k.kartColor, 220), 1, 9);
                        fonts.bold.draw(canvas, tag, tagR.x + 6, fonts.bold.centeredY(tagR.y, tagR.h, 12), 12, kTextPrimary);
                    }
                    break;
                }
            }
        }
    }

    // Crisp SNES viewport bezel
    canvas.strokeRect(box, ui::rgba(250, 204, 21, 175), 2, 16);

    // 5. SNES HUD Panels
    // 5a. Top-Left Rank, Lap & Clock
    {
        ui::Rect rankCard{box.x + 20, box.y + 16, 256, 108};
        canvas.fillRect(rankCard, ui::rgba(10, 15, 25, 208), 14);
        canvas.strokeRect(rankCard, kBorderMuted, 1, 14);

        const ui::Color rankCol = (player.place == 1) ? kGold
                                  : (player.place == 2) ? ui::rgba(226, 232, 240)
                                  : (player.place == 3) ? ui::rgba(251, 146, 60)
                                                        : kTextDim;
        const std::string rankTxt = std::to_string(player.place) + "o / " + std::to_string(engine_.numRacers());
        fonts.bold.draw(canvas, rankTxt, rankCard.x + 16, rankCard.y + 10, 34, rankCol);

        const int displayLap = std::min(engine_.totalLaps(), player.completedLaps + 1);
        const std::string lapTxt = "Volta " + std::to_string(displayLap) + " / " + std::to_string(engine_.totalLaps());
        fonts.semibold.draw(canvas, lapTxt, rankCard.x + 16, rankCard.y + 52, 18, kTextPrimary);

        const std::string timeTxt = formatClock(engine_.raceElapsedSec());
        fonts.regular.draw(canvas, timeTxt, rankCard.x + 16, rankCard.y + 78, 16, kTextSecondary);
    }

    // 5b. Top-Center Item Roulette Slot
    {
        ui::Rect itemBox{box.x + (box.w - 122) / 2, box.y + 16, 122, 114};
        const bool hasItem = (player.heldItem != KartItem::None);
        canvas.fillRect(itemBox, ui::rgba(10, 15, 25, 215), 14);
        canvas.strokeRect(itemBox, hasItem ? kGoldBorder : kBorderMuted, hasItem ? 2 : 1, 14);

        fonts.semibold.draw(canvas, "ITEM", itemBox.x + 42, itemBox.y + 8, 12, kTextDim);

        KartItem shown = player.heldItem;
        if (hasItem && rouletteTimer_ > 0.0f) {
            shown = ((static_cast<int>(rouletteTimer_ * 18.0f) & 1) == 0) ? KartItem::Banana : KartItem::ForwardShell;
        }

        const float icx = static_cast<float>(itemBox.x + itemBox.w / 2);
        const float icy = static_cast<float>(itemBox.y + 58);
        if (shown == KartItem::Banana) {
            drawBananaGraphic(canvas, icx, icy, 46.0f);
            fonts.semibold.draw(canvas, "Banana [E]", itemBox.x + 22, itemBox.y + 89, 13, kGold);
        } else if (shown == KartItem::ForwardShell) {
            drawGreenShellGraphic(canvas, icx, icy, 44.0f);
            fonts.semibold.draw(canvas, "Casco [E]", itemBox.x + 26, itemBox.y + 89, 13, kEmerald);
        } else {
            fonts.regular.draw(canvas, "Vazio", itemBox.x + 41, itemBox.y + 52, 14, kTextDim);
        }
    }

    // 5c. Top-Right Circular Minimap
    {
        ui::Rect mapCard{box.x + box.w - 196, box.y + 16, 176, 176};
        canvas.fillRect(mapCard, ui::rgba(10, 15, 25, 208), 16);
        canvas.strokeRect(mapCard, kBorderMuted, 1, 16);

        const float mcx = static_cast<float>(mapCard.x + mapCard.w / 2);
        const float mcy = static_cast<float>(mapCard.y + mapCard.h / 2);
        const float mapScale = 70.0f / KartEngine::trackOuterBarrierRadius();

        canvas.strokeCircle(mcx, mcy, KartEngine::trackCenterRadius() * mapScale, 14.0f, ui::rgba(71, 85, 105, 195));
        canvas.strokeCircle(mcx, mcy, KartEngine::trackCenterRadius() * mapScale, 1.5f, ui::rgba(226, 232, 240, 120));

        // Finish line tick at theta = 0 (3 o'clock)
        const float finX0 = mcx + (KartEngine::trackCenterRadius() - KartEngine::trackHalfWidth()) * mapScale;
        const float finX1 = mcx + (KartEngine::trackCenterRadius() + KartEngine::trackHalfWidth()) * mapScale;
        canvas.line(finX0, mcy, finX1, mcy, 3.0f, kTextPrimary);

        for (const auto& b : engine_.bananas()) {
            canvas.fillCircle(mcx + b.x * mapScale, mcy + b.y * mapScale, 2.5f, kGold);
        }
        for (const auto& s : engine_.shells()) {
            canvas.fillCircle(mcx + s.x * mapScale, mcy + s.y * mapScale, 3.0f, kEmerald);
        }
        for (int i = engine_.numRacers() - 1; i >= 0; --i) {
            const auto& k = engine_.kart(i);
            const float kx = mcx + k.x * mapScale;
            const float ky = mcy + k.y * mapScale;
            if (k.isPlayer) {
                canvas.fillCircle(kx, ky, 6.0f, kTextPrimary);
                canvas.fillCircle(kx, ky, 4.2f, k.kartColor);
            } else {
                canvas.fillCircle(kx, ky, 3.8f, k.kartColor);
            }
        }
    }

    // 5d. Bottom-Right Speedometer & Reverse Indicator
    {
        ui::Rect spdCard{box.x + box.w - 310, box.y + box.h - 114, 290, 96};
        canvas.fillRect(spdCard, ui::rgba(10, 15, 25, 208), 14);
        canvas.strokeRect(spdCard, kBorderMuted, 1, 14);

        const int kmh = static_cast<int>(std::lround(std::fabs(player.speed) * 0.65f));
        const std::string spdTxt = std::to_string(kmh) + " km/h";
        fonts.bold.draw(canvas, spdTxt, spdCard.x + 18, spdCard.y + 14, 30,
                        player.offRoad ? ui::rgba(251, 146, 60) : kTextPrimary);

        if (player.speed < -1.0f) {
            ui::Rect reBadge{spdCard.x + spdCard.w - 64, spdCard.y + 16, 48, 28};
            canvas.fillRect(reBadge, ui::rgba(239, 68, 68, 56), 8);
            canvas.strokeRect(reBadge, kDanger, 1, 8);
            fonts.bold.draw(canvas, "RE", reBadge.x + 12, fonts.bold.centeredY(reBadge.y, reBadge.h, 15), 15, kDanger);
        } else if (player.offRoad) {
            fonts.semibold.draw(canvas, "GRAMA", spdCard.x + spdCard.w - 76, spdCard.y + 22, 13, ui::rgba(251, 146, 60));
        }

        fonts.regular.draw(canvas, "W/R2 Gas  •  S/L2 Re  •  A/D Virar", spdCard.x + 18, spdCard.y + 60, 13, kTextDim);
    }

    // 5e. Spinout / Wrong-Way / Countdown / GO! Banners
    if (engine_.isCountdown()) {
        const int num = engine_.countdownNumber();
        const std::string cnt = std::to_string(num);
        ui::Rect badge{box.x + box.w / 2 - 90, box.y + box.h / 2 - 110, 180, 126};
        canvas.fillRect(badge, ui::rgba(10, 15, 25, 224), 22);
        canvas.strokeRect(badge, (num == 1) ? kEmeraldBorder : kGoldBorder, 2, 22);
        const int nw = fonts.bold.measure(cnt, 68);
        fonts.bold.draw(canvas, cnt, badge.x + (badge.w - nw) / 2, badge.y + 18, 68,
                        (num == 1) ? kEmerald : kGold);
        const char* sub = "PREPARE-SE!";
        const int sw = fonts.semibold.measure(sub, 14);
        fonts.semibold.draw(canvas, sub, badge.x + (badge.w - sw) / 2, badge.y + 96, 14, kTextSecondary);
    } else if (goBannerTimer_ > 0.0f) {
        ui::Rect badge{box.x + box.w / 2 - 105, box.y + 150, 210, 56};
        canvas.fillRect(badge, ui::rgba(16, 185, 129, 224), 28);
        canvas.strokeRect(badge, kTextPrimary, 2, 28);
        const int gw = fonts.bold.measure("GO!", 30);
        fonts.bold.draw(canvas, "GO!", badge.x + (badge.w - gw) / 2,
                        fonts.bold.centeredY(badge.y, badge.h, 30), 30, ui::rgba(15, 23, 42));
    }

    if (engine_.isRacing() && player.spinTimer > 0.0f) {
        ui::Rect warn{box.x + box.w / 2 - 110, box.y + 150, 220, 42};
        canvas.fillRect(warn, ui::rgba(239, 68, 68, 215), 21);
        const int ww = fonts.bold.measure("DERRAPOU!", 18);
        fonts.bold.draw(canvas, "DERRAPOU!", warn.x + (warn.w - ww) / 2,
                        fonts.bold.centeredY(warn.y, warn.h, 18), 18, kTextPrimary);
    } else if (engine_.isRacing()) {
        const float pr = std::hypot(player.x, player.y);
        if (pr > 1.0f) {
            const float tx = -player.y / pr;
            const float ty = player.x / pr;
            const float dot = std::cos(player.heading) * tx + std::sin(player.heading) * ty;
            if (dot < -0.45f) {
                ui::Rect warn{box.x + box.w / 2 - 120, box.y + 150, 240, 42};
                canvas.fillRect(warn, ui::rgba(239, 68, 68, 220), 21);
                const int ww = fonts.bold.measure("CONTRA-MAO!", 18);
                fonts.bold.draw(canvas, "CONTRA-MAO!", warn.x + (warn.w - ww) / 2,
                                fonts.bold.centeredY(warn.y, warn.h, 18), 18, kTextPrimary);
            }
        }
    }

    // 6. Pause Modal
    if (paused_ && !engine_.isFinished()) {
        canvas.fillRect(box, kScrim, 16);
        const ui::Rect modal = pauseModalRect(box);
        canvas.fillRect(modal, ui::rgba(15, 23, 42, 246), 18);
        canvas.strokeRect(modal, kPinkNeon, 2, 18);
        fonts.bold.draw(canvas, "PSBox Kart — Pausado", modal.x + 28, modal.y + 24, 24, kTextPrimary);

        static constexpr std::array<const char*, 3> kPauseItems = {{
            "Continuar Corrida", "Reiniciar Corrida", "Sair ao Loft"
        }};
        for (int i = 0; i < 3; ++i) {
            ui::Rect row{modal.x + 28, modal.y + 84 + i * 74, modal.w - 56, 56};
            const bool sel = (pauseFocusBtn_ == i);
            canvas.fillRect(row, sel ? ui::rgba(236, 72, 153, 52) : ui::rgba(255, 255, 255, 16), 12);
            canvas.strokeRect(row, sel ? kPinkNeon : kBorderMuted, sel ? 2 : 1, 12);
            fonts.semibold.draw(canvas, kPauseItems[static_cast<size_t>(i)], row.x + 20,
                                fonts.semibold.centeredY(row.y, row.h, 18), 18,
                                sel ? kTextPrimary : kTextSecondary);
        }
    }

    // 7. Finish Podium Modal
    if (engine_.isFinished()) {
        canvas.fillRect(box, kScrim, 16);
        const ui::Rect modal = finishModalRect(box);
        const bool won = (player.place == 1);
        canvas.fillRect(modal, ui::rgba(13, 21, 35, 248), 20);
        canvas.strokeRect(modal, won ? kGoldBorder : kEmeraldBorder, 2, 20);

        const std::string title = won ? "VITORIA! 1o Lugar! (+5 Gold)"
                                      : ("Corrida Finalizada — " + std::to_string(player.place) + "o Lugar");
        fonts.bold.draw(canvas, title, modal.x + 28, modal.y + 24, 26, won ? kGold : kTextPrimary);
        fonts.regular.draw(canvas, "Classificacao final da pista circular (3 voltas)", modal.x + 28, modal.y + 58, 15, kTextDim);

        // Sort standings by place
        std::vector<int> byRank;
        byRank.reserve(static_cast<size_t>(engine_.numRacers()));
        for (int i = 0; i < engine_.numRacers(); ++i) byRank.push_back(i);
        std::sort(byRank.begin(), byRank.end(), [&](int a, int b) {
            return engine_.kart(a).place < engine_.kart(b).place;
        });

        for (int r = 0; r < static_cast<int>(byRank.size()); ++r) {
            const KartState& k = engine_.kart(byRank[static_cast<size_t>(r)]);
            ui::Rect row{modal.x + 28, modal.y + 96 + r * 66, modal.w - 56, 56};
            canvas.fillRect(row, k.isPlayer ? kGoldBg : ui::rgba(255, 255, 255, 14), 12);
            canvas.strokeRect(row, k.isPlayer ? kGoldBorder : kBorderMuted, 1, 12);

            const std::string posTxt = "#" + std::to_string(k.place);
            fonts.bold.draw(canvas, posTxt, row.x + 14, fonts.bold.centeredY(row.y, row.h, 20), 20,
                            (k.place == 1) ? kGold : kTextPrimary);

            const ui::Image& avFace = cachedAvatarFacings_[static_cast<size_t>(k.index)][static_cast<size_t>(Facing::Down)];
            LoftRenderer::drawScaledSubImage(canvas, avFace, {14, 6, 36, 36},
                                             {row.x + 62, row.y + 8, 40, 40}, 255);

            const std::string label = k.name + (k.isPlayer ? " (Voce)" : " (Bot)");
            fonts.semibold.draw(canvas, label, row.x + 114, fonts.semibold.centeredY(row.y, row.h, 18), 18,
                                k.isPlayer ? kTextPrimary : kTextSecondary);

            const std::string finTxt = k.finished ? formatClock(k.finishTimeSec) : "Em pista";
            const int fw = fonts.semibold.measure(finTxt, 16);
            fonts.semibold.draw(canvas, finTxt, row.x + row.w - fw - 18,
                                fonts.semibold.centeredY(row.y, row.h, 16), 16, kTextSecondary);
        }

        const int btnW = (modal.w - 76) / 2;
        ui::Rect rematchBtn{modal.x + 28, modal.y + modal.h - 74, btnW, 48};
        ui::Rect exitBtn{rematchBtn.x + btnW + 20, modal.y + modal.h - 74, btnW, 48};

        const bool f0 = (finishFocusBtn_ == 0);
        const bool f1 = (finishFocusBtn_ == 1);
        canvas.fillRect(rematchBtn, f0 ? ui::rgba(16, 185, 129, 64) : ui::rgba(255, 255, 255, 16), 12);
        canvas.strokeRect(rematchBtn, f0 ? kEmerald : kBorderMuted, f0 ? 2 : 1, 12);
        const char* rTxt = "Nova Corrida [X]";
        const int rw = fonts.bold.measure(rTxt, 18);
        fonts.bold.draw(canvas, rTxt, rematchBtn.x + (rematchBtn.w - rw) / 2,
                        fonts.bold.centeredY(rematchBtn.y, rematchBtn.h, 18), 18, kTextPrimary);

        canvas.fillRect(exitBtn, f1 ? ui::rgba(239, 68, 68, 56) : ui::rgba(255, 255, 255, 16), 12);
        canvas.strokeRect(exitBtn, f1 ? kDanger : kBorderMuted, f1 ? 2 : 1, 12);
        const char* eTxt = "Sair ao Loft [O]";
        const int ew = fonts.bold.measure(eTxt, 18);
        fonts.bold.draw(canvas, eTxt, exitBtn.x + (exitBtn.w - ew) / 2,
                        fonts.bold.centeredY(exitBtn.y, exitBtn.h, 18), 18, kTextPrimary);
    }
}

} // namespace xc::loft::kart

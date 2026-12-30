// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP
#include "ui/onboarding_animator.h"

#include "platform/platform.h"
#include "ui/image_cache.h"
#include "util/fs.h"
#include "util/log.h"

#include <algorithm>
#include <cmath>
#include <mutex>
#include <string>

namespace xc::ui {

namespace {

std::mutex g_videoFactoryMutex;
LoopVideoFactory g_videoFactory;

constexpr float kPi = 3.14159265358979323846f;
constexpr float kTwoPi = 6.28318530717958647692f;

inline uint8_t clampByte(int v) {
    return static_cast<uint8_t>(v < 0 ? 0 : (v > 255 ? 255 : v));
}

Image makeFallbackBackdrop(bool isGfn) {
    Image img;
    img.w = 640;
    img.h = 360;
    img.opaque = true;
    img.px.resize(static_cast<size_t>(img.w) * img.h);
    const float ox = isGfn ? img.w * 0.6418f : img.w * 0.3380f;
    const float oy = img.h * 0.5050f;
    for (int y = 0; y < img.h; ++y) {
        for (int x = 0; x < img.w; ++x) {
            const float dx = (x - ox) / (img.w * 0.35f);
            const float dy = (y - oy) / (img.h * 0.45f);
            const float d = std::sqrt(dx * dx + dy * dy);
            const float glow = std::max(0.0f, 1.0f - d);
            const float g2 = glow * glow;
            uint32_t r, g, b;
            if (isGfn) {
                r = static_cast<uint32_t>(std::clamp(14.0f + g2 * 76.0f, 0.0f, 255.0f));
                g = static_cast<uint32_t>(std::clamp(18.0f + g2 * 138.0f, 0.0f, 255.0f));
                b = static_cast<uint32_t>(std::clamp(16.0f + g2 * 16.0f, 0.0f, 255.0f));
            } else {
                r = static_cast<uint32_t>(std::clamp(8.0f + g2 * 30.0f, 0.0f, 255.0f));
                g = static_cast<uint32_t>(std::clamp(22.0f + g2 * 145.0f, 0.0f, 255.0f));
                b = static_cast<uint32_t>(std::clamp(12.0f + g2 * 56.0f, 0.0f, 255.0f));
            }
            img.px[static_cast<size_t>(y) * img.w + x] =
                rgba(static_cast<uint8_t>(r), static_cast<uint8_t>(g), static_cast<uint8_t>(b));
        }
    }
    return img;
}

// High-quality 2x2 box/bilinear downsample to a fixed target resolution.
Image resizeCoverOpaque(const Image& src, int dstW, int dstH) {
    Image out;
    if (src.w <= 0 || src.h <= 0 || dstW <= 0 || dstH <= 0) return out;
    out.w = dstW;
    out.h = dstH;
    out.opaque = true;
    out.px.resize(static_cast<size_t>(dstW) * static_cast<size_t>(dstH));

    // Exact 2x downsample fast path (1920x1080 -> 960x540): crisp 2x2 box average.
    if (src.w == dstW * 2 && src.h == dstH * 2) {
        for (int y = 0; y < dstH; ++y) {
            const uint32_t* r0 = src.px.data() + static_cast<size_t>(y * 2) * src.w;
            const uint32_t* r1 = r0 + src.w;
            uint32_t* dst = out.px.data() + static_cast<size_t>(y) * dstW;
            for (int x = 0; x < dstW; ++x) {
                const uint32_t c00 = r0[x * 2];
                const uint32_t c10 = r0[x * 2 + 1];
                const uint32_t c01 = r1[x * 2];
                const uint32_t c11 = r1[x * 2 + 1];
                const uint32_t r = ((c00 & 0xFFu) + (c10 & 0xFFu) + (c01 & 0xFFu) + (c11 & 0xFFu) + 2u) >> 2;
                const uint32_t g = (((c00 >> 8) & 0xFFu) + ((c10 >> 8) & 0xFFu) + ((c01 >> 8) & 0xFFu) +
                                    ((c11 >> 8) & 0xFFu) + 2u) >> 2;
                const uint32_t b = (((c00 >> 16) & 0xFFu) + ((c10 >> 16) & 0xFFu) + ((c01 >> 16) & 0xFFu) +
                                    ((c11 >> 16) & 0xFFu) + 2u) >> 2;
                dst[x] = 0xFF000000u | (b << 16) | (g << 8) | r;
            }
        }
        return out;
    }

    for (int y = 0; y < dstH; ++y) {
        const float sy = (y + 0.5f) * static_cast<float>(src.h) / static_cast<float>(dstH) - 0.5f;
        const int y0 = std::clamp(static_cast<int>(std::floor(sy)), 0, src.h - 1);
        const int y1 = std::min(y0 + 1, src.h - 1);
        const uint32_t fy = static_cast<uint32_t>(std::clamp(sy - static_cast<float>(y0), 0.0f, 1.0f) * 256.0f + 0.5f);
        const uint32_t ify = 256u - fy;
        const uint32_t* row0 = src.px.data() + static_cast<size_t>(y0) * src.w;
        const uint32_t* row1 = src.px.data() + static_cast<size_t>(y1) * src.w;
        uint32_t* dst = out.px.data() + static_cast<size_t>(y) * dstW;
        for (int x = 0; x < dstW; ++x) {
            const float sx = (x + 0.5f) * static_cast<float>(src.w) / static_cast<float>(dstW) - 0.5f;
            const int x0 = std::clamp(static_cast<int>(std::floor(sx)), 0, src.w - 1);
            const int x1 = std::min(x0 + 1, src.w - 1);
            const uint32_t fx = static_cast<uint32_t>(std::clamp(sx - static_cast<float>(x0), 0.0f, 1.0f) * 256.0f + 0.5f);
            const uint32_t ifx = 256u - fx;
            const uint32_t c00 = row0[x0], c10 = row0[x1], c01 = row1[x0], c11 = row1[x1];
            auto blendCh = [&](int shift) -> uint32_t {
                const uint32_t t = (((c00 >> shift) & 0xFFu) * ifx + ((c10 >> shift) & 0xFFu) * fx) >> 8;
                const uint32_t b = (((c01 >> shift) & 0xFFu) * ifx + ((c11 >> shift) & 0xFFu) * fx) >> 8;
                return (t * ify + b * fy) >> 8;
            };
            dst[x] = 0xFF000000u | (blendCh(16) << 16) | (blendCh(8) << 8) | blendCh(0);
        }
    }
    return out;
}

inline void addGlowRgb(uint32_t& px, int addR, int addG, int addB) {
    const int r = static_cast<int>(px & 0xFFu) + addR;
    const int g = static_cast<int>((px >> 8) & 0xFFu) + addG;
    const int b = static_cast<int>((px >> 16) & 0xFFu) + addB;
    px = 0xFF000000u | (static_cast<uint32_t>(clampByte(b)) << 16) |
         (static_cast<uint32_t>(clampByte(g)) << 8) | static_cast<uint32_t>(clampByte(r));
}

}  // namespace

void setOnboardingVideoFactory(LoopVideoFactory factory) {
    std::lock_guard<std::mutex> lock(g_videoFactoryMutex);
    g_videoFactory = std::move(factory);
}

std::unique_ptr<LoopVideoSource> createOnboardingVideo(const std::string& path, double targetFps) {
    LoopVideoFactory factory;
    {
        std::lock_guard<std::mutex> lock(g_videoFactoryMutex);
        factory = g_videoFactory;
    }
    if (!factory) return nullptr;
    return factory(path, targetFps);
}

void OnboardingAnimator::ensureLoaded() {
    if (loaded_) return;
    loaded_ = true;

    const std::string base = platform::assetDir();
    auto candidatePaths = [&](const char* fileName) -> std::vector<std::string> {
        return {
            base + "/ui/" + fileName,
            std::string("assets/ui/") + fileName,
            std::string("../assets/ui/") + fileName,
            std::string("../../assets/ui/") + fileName,
        };
    };

    auto tryLoadArt = [&](const char* fileName, bool isGfn) -> Image {
        std::string bytes;
        for (const auto& p : candidatePaths(fileName)) {
            if (platform::readFile(p, bytes) && !bytes.empty()) {
                Image decoded;
                if (decodeImage(bytes, decoded) && decoded.w > 0 && decoded.h > 0) {
                    return decoded;
                }
            }
        }
        return makeFallbackBackdrop(isGfn);
    };

    auto tryLoadVideo = [&](const char* fileName, const char* label) -> std::unique_ptr<LoopVideoSource> {
        for (const auto& p : candidatePaths(fileName)) {
            if (!fs::isFile(p)) continue;
            auto vid = createOnboardingVideo(p, 24.0);
            if (vid) {
                XC_LOGI("onboarding %s background: looping H.264 video active (%dx%d @ %.1f fps)",
                        label, vid->width(), vid->height(), vid->fps());
                return vid;
            }
            XC_LOGW("onboarding %s background: failed to open %s, using procedural fallback", label, p.c_str());
        }
        return nullptr;
    };

    Image xboxFull = tryLoadArt("onboarding_xbox.jpg", false);
    Image gfnFull = tryLoadArt("onboarding_gfn.jpg", true);
    // Keep compact 960x540 base color pairs in RAM (bilinear-upscaled smoothly by
    // Canvas::drawDiagonalSplit, which also computes exact Rec.709 grayscale inline
    // from the active color/video frame). Frees 100% on leaving Screen::Onboarding.
    xboxColor_ = resizeCoverOpaque(xboxFull, kProcW, kProcH);
    gfnColor_ = resizeCoverOpaque(gfnFull, kProcW, kProcH);

    xboxVideo_ = tryLoadVideo("onboarding_xbox.h264", "Xbox");
    gfnVideo_ = tryLoadVideo("onboarding_gfn.h264", "GeForce NOW");

    if (!xboxVideo_) prepareXboxProcedural();
    if (!gfnVideo_) prepareGfnProcedural();
}

void OnboardingAnimator::initFromImagesForTest(Image xboxArt, Image gfnArt,
                                               std::unique_ptr<LoopVideoSource> xboxVideo,
                                               std::unique_ptr<LoopVideoSource> gfnVideo) {
    release();
    loaded_ = true;
    Image xSrc = xboxArt.w > 0 && xboxArt.h > 0 ? std::move(xboxArt) : makeFallbackBackdrop(false);
    Image gSrc = gfnArt.w > 0 && gfnArt.h > 0 ? std::move(gfnArt) : makeFallbackBackdrop(true);
    xboxColor_ = (xSrc.w == kProcW && xSrc.h == kProcH) ? std::move(xSrc) : resizeCoverOpaque(xSrc, kProcW, kProcH);
    gfnColor_ = (gSrc.w == kProcW && gSrc.h == kProcH) ? std::move(gSrc) : resizeCoverOpaque(gSrc, kProcW, kProcH);
    xboxVideo_ = std::move(xboxVideo);
    gfnVideo_ = std::move(gfnVideo);
    if (!xboxVideo_) prepareXboxProcedural();
    if (!gfnVideo_) prepareGfnProcedural();
}

void OnboardingAnimator::prepareXboxProcedural() {
    xboxProcFrame_ = xboxColor_;
    const size_t n = static_cast<size_t>(kProcW) * static_cast<size_t>(kProcH);
    xboxCloudMask_.assign(n, 0);
    xboxMistGlow_.assign(n, 0);

    const float ox = static_cast<float>(kProcW) * 0.3380f;
    const float oy = static_cast<float>(kProcH) * 0.5050f;
    constexpr float kOrbInnerR = 66.0f;   // 132px in 1080p: orb locked rock-solid under Xbox logo
    constexpr float kOrbOuterR = 104.0f;  // 208px in 1080p: full cloud displacement outside
    constexpr float kInvBand = 1.0f / (kOrbOuterR - kOrbInnerR);

    for (int y = 0; y < kProcH; ++y) {
        const float dy = static_cast<float>(y) - oy;
        for (int x = 0; x < kProcW; ++x) {
            const size_t idx = static_cast<size_t>(y) * kProcW + x;
            const float dx = static_cast<float>(x) - ox;
            const float dist = std::sqrt(dx * dx + dy * dy);
            float t = std::clamp((dist - kOrbInnerR) * kInvBand, 0.0f, 1.0f);
            t = t * t * (3.0f - 2.0f * t);
            const uint8_t mask = static_cast<uint8_t>(t * 255.0f + 0.5f);
            xboxCloudMask_[idx] = mask;

            const uint32_t c = xboxColor_.px[idx];
            const int r = static_cast<int>(c & 0xFFu);
            const int g = static_cast<int>((c >> 8) & 0xFFu);
            const int b = static_cast<int>((c >> 16) & 0xFFu);
            const int greenExcess = std::max(0, g - ((r + b) >> 1));
            const int energy = (greenExcess * 5) / 2 + (g >> 2);
            xboxMistGlow_[idx] = static_cast<uint8_t>((std::min(255, energy) * mask) >> 8);
        }
    }
}

void OnboardingAnimator::prepareGfnProcedural() {
    gfnProcFrame_ = gfnColor_;
    const size_t n = static_cast<size_t>(kProcW) * static_cast<size_t>(kProcH);
    gfnTraceMask_.assign(n, 0);
    gfnDistMap_.assign(n, 0);
    gfnAngleMap_.assign(n, 0);
    gfnHexSheen_.assign(n, 0);

    const float cx = static_cast<float>(kProcW) * 0.6418f;
    const float cy = static_cast<float>(kProcH) * 0.5050f;

    for (int y = 0; y < kProcH; ++y) {
        const float dy = static_cast<float>(y) - cy;
        for (int x = 0; x < kProcW; ++x) {
            const size_t idx = static_cast<size_t>(y) * kProcW + x;
            const float dx = static_cast<float>(x) - cx;
            const float dist = std::sqrt(dx * dx + dy * dy);
            gfnDistMap_[idx] = static_cast<uint8_t>(std::clamp(dist * 0.62f, 0.0f, 255.0f));

            const float ang = std::atan2(dy, dx) + kPi;  // [0, 2*pi]
            const int bin = static_cast<int>(ang * (64.0f / kTwoPi)) & 63;
            gfnAngleMap_[idx] = static_cast<uint8_t>(bin);

            const uint32_t c = gfnColor_.px[idx];
            const int r = static_cast<int>(c & 0xFFu);
            const int g = static_cast<int>((c >> 8) & 0xFFu);
            const int b = static_cast<int>((c >> 16) & 0xFFu);
            // Isolate bright lime-green circuit traces directly from the artwork:
            // dark metallic hexagons have r ~= g ~= b while circuit traces have g >> b and g > r.
            const int nonGreen = std::max(b, (r * 3) >> 2);
            const int limeExcess = std::max(0, g - nonGreen - 8);
            const int traceVal = std::clamp((limeExcess * 11) >> 2, 0, 255);
            gfnTraceMask_[idx] = static_cast<uint8_t>(traceVal);

            // Identify dark metallic hex bevel highlights for the subtle metallic sweep.
            const int luma = (54 * r + 183 * g + 19 * b) >> 8;
            if (traceVal < 28 && luma > 22 && luma < 115) {
                gfnHexSheen_[idx] = static_cast<uint8_t>(std::clamp((luma - 18) * 3, 0, 255));
            }
        }
    }
}

void OnboardingAnimator::renderXboxProcedural(float tSec) {
    if (xboxColor_.w != kProcW || xboxColor_.h != kProcH) return;
    xboxProcFrame_.w = kProcW;
    xboxProcFrame_.h = kProcH;
    xboxProcFrame_.opaque = true;
    xboxProcFrame_.px.resize(static_cast<size_t>(kProcW) * kProcH);

    // 1. Precompute 1D smooth fluid displacement & mist shimmer tables (zero per-pixel trig).
    int rowDx16[kProcH];
    int rowMist[kProcH];
    for (int y = 0; y < kProcH; ++y) {
        const float yf = static_cast<float>(y);
        const float dx = std::sin(yf * 0.019f + tSec * 0.85f) * 5.2f +
                         std::sin(yf * 0.043f - tSec * 0.52f) * 2.4f;
        rowDx16[y] = static_cast<int>(dx * 16.0f);
        const float mw = std::sin(yf * 0.025f - tSec * 0.95f) * 0.6f +
                         std::cos(yf * 0.055f + tSec * 0.62f) * 0.4f;
        rowMist[y] = static_cast<int>(mw * 128.0f);
    }
    int colDy16[kProcW];
    int colMist[kProcW];
    for (int x = 0; x < kProcW; ++x) {
        const float xf = static_cast<float>(x);
        const float dy = std::sin(xf * 0.015f - tSec * 0.72f) * 4.0f +
                         std::cos(xf * 0.034f + tSec * 0.48f) * 1.9f;
        colDy16[x] = static_cast<int>(dy * 16.0f);
        const float mw = std::cos(xf * 0.018f + tSec * 0.78f) * 0.6f +
                         std::sin(xf * 0.041f - tSec * 0.51f) * 0.4f;
        colMist[x] = static_cast<int>(mw * 128.0f);
    }

    const uint32_t* basePx = xboxColor_.px.data();
    uint32_t* outPx = xboxProcFrame_.px.data();
    const uint8_t* cloudMask = xboxCloudMask_.data();
    const uint8_t* mistGlow = xboxMistGlow_.data();
    constexpr int kMaxX16 = (kProcW - 2) * 16;
    constexpr int kMaxY16 = (kProcH - 2) * 16;

    for (int y = 0; y < kProcH; ++y) {
        const int rDx = rowDx16[y];
        const int rM = rowMist[y];
        const size_t rowOff = static_cast<size_t>(y) * kProcW;
        for (int x = 0; x < kProcW; ++x) {
            const size_t idx = rowOff + x;
            const int mask = cloudMask[idx];
            if (mask == 0) {
                outPx[idx] = basePx[idx];
                continue;
            }
            const int sx16 = std::clamp((x << 4) + ((rDx * mask) >> 8), 0, kMaxX16);
            const int sy16 = std::clamp((y << 4) + ((colDy16[x] * mask) >> 8), 0, kMaxY16);
            const int sx0 = sx16 >> 4;
            const int sy0 = sy16 >> 4;
            const uint32_t fx = static_cast<uint32_t>(sx16 & 15);
            const uint32_t fy = static_cast<uint32_t>(sy16 & 15);
            const uint32_t ifx = 16u - fx;
            const uint32_t ify = 16u - fy;

            const uint32_t* s0 = basePx + static_cast<size_t>(sy0) * kProcW + sx0;
            const uint32_t c00 = s0[0], c10 = s0[1];
            const uint32_t c01 = s0[kProcW], c11 = s0[kProcW + 1];

            const uint32_t rTop = (c00 & 0xFFu) * ifx + (c10 & 0xFFu) * fx;
            const uint32_t rBot = (c01 & 0xFFu) * ifx + (c11 & 0xFFu) * fx;
            int r = static_cast<int>((rTop * ify + rBot * fy + 128u) >> 8);

            const uint32_t gTop = ((c00 >> 8) & 0xFFu) * ifx + ((c10 >> 8) & 0xFFu) * fx;
            const uint32_t gBot = ((c01 >> 8) & 0xFFu) * ifx + ((c11 >> 8) & 0xFFu) * fx;
            int g = static_cast<int>((gTop * ify + gBot * fy + 128u) >> 8);

            const uint32_t bTop = ((c00 >> 16) & 0xFFu) * ifx + ((c10 >> 16) & 0xFFu) * fx;
            const uint32_t bBot = ((c01 >> 16) & 0xFFu) * ifx + ((c11 >> 16) & 0xFFu) * fx;
            int b = static_cast<int>((bTop * ify + bBot * fy + 128u) >> 8);

            // Subtle emerald volumetric mist shimmer along the painted cloud tendrils.
            const int mg = mistGlow[idx];
            if (mg > 8) {
                const int wave = (rM + colMist[x]) >> 1;  // -128..+128
                const int delta = (mg * wave) >> 10;      // roughly -28..+28
                r += (delta * 3) >> 3;
                g += delta;
                b += delta >> 1;
            }
            outPx[idx] = 0xFF000000u | (static_cast<uint32_t>(clampByte(b)) << 16) |
                         (static_cast<uint32_t>(clampByte(g)) << 8) | static_cast<uint32_t>(clampByte(r));
        }
    }

    // 2. Swaying upper-left volumetric god rays aligned with the artwork's light shafts.
    constexpr float kRayDirX = 0.766f;
    constexpr float kRayDirY = 0.643f;
    constexpr float kRayPerpX = -kRayDirY;
    constexpr float kRayPerpY = kRayDirX;
    struct RaySpec {
        float offset;
        float halfWidth;
        float speed;
        float swayAmp;
        float phase;
        float intensity;
    };
    const RaySpec rays[4] = {
        {-115.0f, 34.0f, 0.45f, 14.0f, 0.0f, 20.0f},
        {-48.0f,  46.0f, 0.36f, 18.0f, 1.9f, 24.0f},
        {24.0f,   40.0f, 0.52f, 15.0f, 3.6f, 22.0f},
        {96.0f,   32.0f, 0.41f, 12.0f, 5.1f, 16.0f},
    };
    float rayCenter[4], rayInvW[4], rayStr[4];
    for (int i = 0; i < 4; ++i) {
        rayCenter[i] = rays[i].offset + std::sin(tSec * rays[i].speed + rays[i].phase) * rays[i].swayAmp;
        rayInvW[i] = 1.0f / rays[i].halfWidth;
        const float breath = 0.65f + 0.35f * std::sin(tSec * (rays[i].speed * 1.45f) + rays[i].phase * 1.3f);
        rayStr[i] = rays[i].intensity * breath;
    }
    const int rayMaxX = static_cast<int>(kProcW * 0.66f);
    const int rayMaxY = static_cast<int>(kProcH * 0.86f);
    for (int y = 0; y < rayMaxY; ++y) {
        const float yf = static_cast<float>(y);
        uint32_t* row = outPx + static_cast<size_t>(y) * kProcW;
        for (int x = 0; x < rayMaxX; ++x) {
            const float xf = static_cast<float>(x);
            const float along = xf * kRayDirX + yf * kRayDirY;
            if (along < 0.0f || along > 560.0f) continue;
            const float fadeAlong = 1.0f - (along / 560.0f);
            const float perp = xf * kRayPerpX + yf * kRayPerpY;
            float sum = 0.0f;
            for (int i = 0; i < 4; ++i) {
                const float d = std::fabs(perp - rayCenter[i]) * rayInvW[i];
                if (d < 1.0f) {
                    const float w = 1.0f - d;
                    sum += w * w * rayStr[i];
                }
            }
            if (sum > 0.5f) {
                const int boost = static_cast<int>(sum * fadeAlong * fadeAlong);
                if (boost > 0) addGlowRgb(row[x], (boost * 55) >> 7, boost, (boost * 80) >> 7);
            }
        }
    }

    // 3. Breathing emerald orb glow + subtle rotating rim caustic locked to (324.5, 272.7).
    const float ox = static_cast<float>(kProcW) * 0.3380f;
    const float oy = static_cast<float>(kProcH) * 0.5050f;
    const float orbPulse = 0.5f + 0.36f * std::sin(tSec * 1.65f) + 0.14f * std::sin(tSec * 2.95f + 0.8f);
    const float causticCos = std::cos(tSec * 0.65f);
    const float causticSin = std::sin(tSec * 0.65f);
    constexpr int kGlowR = 122;
    const int x0 = std::max(0, static_cast<int>(ox) - kGlowR);
    const int x1 = std::min(kProcW - 1, static_cast<int>(ox) + kGlowR);
    const int y0 = std::max(0, static_cast<int>(oy) - kGlowR);
    const int y1 = std::min(kProcH - 1, static_cast<int>(oy) + kGlowR);
    for (int y = y0; y <= y1; ++y) {
        const float dy = static_cast<float>(y) - oy;
        uint32_t* row = outPx + static_cast<size_t>(y) * kProcW;
        for (int x = x0; x <= x1; ++x) {
            const float dx = static_cast<float>(x) - ox;
            const float r2 = dx * dx + dy * dy;
            if (r2 > static_cast<float>(kGlowR * kGlowR) || r2 < 16.0f) continue;
            const float dist = std::sqrt(r2);
            // Outer breathing emerald halo around the sphere
            float aura = std::max(0.0f, 1.0f - dist / static_cast<float>(kGlowR));
            aura = aura * aura * (14.0f + 22.0f * orbPulse);
            // Crisp glass rim shimmer hugging r ~= 60px
            const float rimD = std::fabs(dist - 60.0f) / 14.0f;
            float rim = 0.0f;
            if (rimD < 1.0f) {
                const float invR = 1.0f / dist;
                const float rotDot = (dx * causticCos + dy * causticSin) * invR;
                const float arc = std::max(0.0f, rotDot * rotDot * 1.4f - 0.35f);
                const float w = 1.0f - rimD;
                rim = w * w * (12.0f + 28.0f * arc) * (0.7f + 0.3f * orbPulse);
            }
            const int boost = static_cast<int>(aura + rim);
            if (boost > 0) addGlowRgb(row[x], (boost * 68) >> 7, boost, (boost * 86) >> 7);
        }
    }

    // 4. Drifting luminous emerald dust motes in the light beam & surrounding mist.
    constexpr int kParticles = 28;
    for (int i = 0; i < kParticles; ++i) {
        const float seed = static_cast<float>(i);
        const float period = 7.0f + std::fmod(seed * 2.37f, 6.5f);
        const float life = std::fmod(tSec / period + seed * 0.173f, 1.0f);
        const float fade = std::sin(life * kPi);
        const float baseX = 45.0f + std::fmod(seed * 137.5f, 520.0f);
        const float baseY = 120.0f + std::fmod(seed * 89.3f, 360.0f);
        const float px = baseX + life * 72.0f + std::sin(tSec * 0.9f + seed * 1.7f) * 14.0f;
        const float py = baseY - life * 88.0f + std::cos(tSec * 0.7f + seed * 2.3f) * 9.0f;
        if (px < 4.0f || px >= kProcW * 0.64f || py < 4.0f || py >= kProcH - 4.0f) continue;

        const float rad = 1.6f + std::fmod(seed * 0.73f, 2.2f);
        const int ir = static_cast<int>(std::ceil(rad));
        const int cxI = static_cast<int>(px);
        const int cyI = static_cast<int>(py);
        const float amp = (42.0f + std::fmod(seed * 19.0f, 36.0f)) * fade * fade;
        for (int dy = -ir; dy <= ir; ++dy) {
            const int yy = cyI + dy;
            if (yy < 0 || yy >= kProcH) continue;
            uint32_t* row = outPx + static_cast<size_t>(yy) * kProcW;
            for (int dx = -ir; dx <= ir; ++dx) {
                const int xx = cxI + dx;
                if (xx < 0 || xx >= kProcW) continue;
                const float d = std::sqrt(static_cast<float>(dx * dx + dy * dy)) / rad;
                if (d >= 1.0f) continue;
                const float w = 1.0f - d;
                const int gAdd = static_cast<int>(amp * w * w);
                if (gAdd > 0) addGlowRgb(row[xx], (gAdd * 92) >> 7, gAdd, (gAdd * 102) >> 7);
            }
        }
    }
}

void OnboardingAnimator::renderGfnProcedural(float tSec) {
    if (gfnColor_.w != kProcW || gfnColor_.h != kProcH) return;
    gfnProcFrame_.w = kProcW;
    gfnProcFrame_.h = kProcH;
    gfnProcFrame_.opaque = true;
    gfnProcFrame_.px.resize(static_cast<size_t>(kProcW) * kProcH);

    // 1. Precompute 256 x 64 polar energy wave LUT (outward pulses racing along real traces).
    int16_t pulseLut[256][64];
    float hexWave6[64];
    float hexWave12[64];
    for (int a = 0; a < 64; ++a) {
        const float ang = static_cast<float>(a) * (kTwoPi / 64.0f);
        hexWave6[a] = std::sin(ang * 6.0f + tSec * 0.65f) * 0.55f;
        hexWave12[a] = std::cos(ang * 12.0f - tSec * 1.15f) * 0.40f;
    }
    for (int d = 0; d < 256; ++d) {
        const float df = static_cast<float>(d);
        const float breath = std::sin(tSec * 1.85f - df * 0.032f) * 14.0f;
        for (int a = 0; a < 64; ++a) {
            // Primary outward energy surge
            const float p1 = std::sin(df * 0.088f - tSec * 3.15f + hexWave6[a]);
            const float crest1 = std::max(0.0f, p1);
            const float sharp1 = crest1 * crest1 * crest1;
            // Fast secondary data-packet ripple
            const float p2 = std::sin(df * 0.175f - tSec * 5.40f + hexWave12[a]);
            const float crest2 = std::max(0.0f, p2);
            const float sharp2 = crest2 * crest2 * crest2 * crest2;
            const float total = breath + sharp1 * 92.0f + sharp2 * 56.0f - 14.0f;
            pulseLut[d][a] = static_cast<int16_t>(std::clamp(total, -24.0f, 150.0f));
        }
    }

    // Metallic sheen diagonal sweep across the dark hex grid every ~9 seconds.
    const float sweepPhase = std::fmod(tSec * 0.22f, 1.9f) - 0.45f;  // [-0.45 .. 1.45]
    const float sweepPos = sweepPhase * static_cast<float>(kProcW + kProcH);
    constexpr float kInvSweepW = 1.0f / 110.0f;

    const uint32_t* basePx = gfnColor_.px.data();
    uint32_t* outPx = gfnProcFrame_.px.data();
    const uint8_t* traceMask = gfnTraceMask_.data();
    const uint8_t* distMap = gfnDistMap_.data();
    const uint8_t* angleMap = gfnAngleMap_.data();
    const uint8_t* hexSheen = gfnHexSheen_.data();

    for (int y = 0; y < kProcH; ++y) {
        const size_t rowOff = static_cast<size_t>(y) * kProcW;
        const float yDiag = static_cast<float>(y) * 0.72f;
        for (int x = 0; x < kProcW; ++x) {
            const size_t idx = rowOff + x;
            const uint32_t c = basePx[idx];
            const int mask = traceMask[idx];
            if (mask > 0) {
                const int boost = (pulseLut[distMap[idx]][angleMap[idx]] * mask) >> 8;
                int r = static_cast<int>(c & 0xFFu) + ((boost * 88) >> 7);
                int g = static_cast<int>((c >> 8) & 0xFFu) + boost;
                int b = static_cast<int>((c >> 16) & 0xFFu) + ((boost * 34) >> 7);
                outPx[idx] = 0xFF000000u | (static_cast<uint32_t>(clampByte(b)) << 16) |
                             (static_cast<uint32_t>(clampByte(g)) << 8) | static_cast<uint32_t>(clampByte(r));
            } else {
                const int sheen = hexSheen[idx];
                if (sheen > 0) {
                    const float diagDist = std::fabs((static_cast<float>(x) + yDiag) - sweepPos) * kInvSweepW;
                    if (diagDist < 1.0f) {
                        const float w = 1.0f - diagDist;
                        const int add = static_cast<int>(w * w * static_cast<float>(sheen) * 0.11f);
                        if (add > 0) {
                            uint32_t p = c;
                            addGlowRgb(p, (add * 90) >> 7, add, (add * 78) >> 7);
                            outPx[idx] = p;
                            continue;
                        }
                    }
                }
                outPx[idx] = c;
            }
        }
    }

    // 2. Pulsing & counter-rotating core energy ring locked to (616.1, 272.7).
    const float cx = static_cast<float>(kProcW) * 0.6418f;
    const float cy = static_cast<float>(kProcH) * 0.5050f;
    const float corePulse = 0.5f + 0.38f * std::sin(tSec * 2.1f) + 0.12f * std::sin(tSec * 4.2f);
    const float rot1Cos = std::cos(tSec * 0.95f);
    const float rot1Sin = std::sin(tSec * 0.95f);
    const float rot2Cos = std::cos(-tSec * 0.62f);
    const float rot2Sin = std::sin(-tSec * 0.62f);

    constexpr int kCoreR = 82;
    const int x0 = std::max(0, static_cast<int>(cx) - kCoreR);
    const int x1 = std::min(kProcW - 1, static_cast<int>(cx) + kCoreR);
    const int y0 = std::max(0, static_cast<int>(cy) - kCoreR);
    const int y1 = std::min(kProcH - 1, static_cast<int>(cy) + kCoreR);
    for (int y = y0; y <= y1; ++y) {
        const float dy = static_cast<float>(y) - cy;
        uint32_t* row = outPx + static_cast<size_t>(y) * kProcW;
        for (int x = x0; x <= x1; ++x) {
            const float dx = static_cast<float>(x) - cx;
            const float r2 = dx * dx + dy * dy;
            // Keep inner core disc (r < 28) clean behind the GFN emblem.
            if (r2 < 28.0f * 28.0f || r2 > static_cast<float>(kCoreR * kCoreR)) continue;
            const float dist = std::sqrt(r2);
            const float invR = 1.0f / dist;
            const float nx = dx * invR;
            const float ny = dy * invR;

            float boost = 0.0f;
            // Main glowing ring band around r ~= 48px
            const float ringD = std::fabs(dist - 48.0f) / 14.0f;
            if (ringD < 1.0f) {
                const float w = 1.0f - ringD;
                const float dot1 = nx * rot1Cos + ny * rot1Sin;
                const float arc1 = std::max(0.0f, dot1 * dot1 * 2.0f - 0.85f);
                boost += w * w * (18.0f * corePulse + 42.0f * arc1);
            }
            // Outer counter-rotating segmented ring around r ~= 64px
            const float outerD = std::fabs(dist - 64.0f) / 10.0f;
            if (outerD < 1.0f) {
                const float w = 1.0f - outerD;
                const float dot2 = nx * rot2Cos + ny * rot2Sin;
                const float perp2 = -nx * rot2Sin + ny * rot2Cos;
                const float quad = std::max(0.0f, std::fabs(dot2 * perp2) * 3.0f - 0.65f);
                boost += w * w * (26.0f * quad) * (0.65f + 0.35f * corePulse);
            }
            const int bInt = static_cast<int>(boost);
            if (bInt > 0) addGlowRgb(row[x], (bInt * 88) >> 7, bInt, (bInt * 28) >> 7);
        }
    }
}

bool OnboardingAnimator::needsStep(uint64_t nowMs) const {
    if (!loaded_) return true;
    if (!haveLastStep_ || nowMs < lastStepMs_) return true;
    return (nowMs - lastStepMs_) >= adaptiveIntervalMs_;
}

uint32_t OnboardingAnimator::recommendedIntervalMs() const {
    return adaptiveIntervalMs_;
}

bool OnboardingAnimator::step(int focusedSide, uint64_t nowMs) {
    if (!loaded_) ensureLoaded();
    focusedSide = (focusedSide == 1) ? 1 : 0;

    const bool focusChanged = (lastFocusedSide_ != focusedSide);
    if (focusChanged) {
        if (lastFocusedSide_ == 0 && xboxVideo_) xboxVideo_->onPause();
        if (lastFocusedSide_ == 1 && gfnVideo_) gfnVideo_->onPause();
        lastFocusedSide_ = focusedSide;
    }

    const bool needInitialFrame = (stepCount_[focusedSide] == 0);
    if (!focusChanged && !needInitialFrame && haveLastStep_ && nowMs >= lastStepMs_ &&
        (nowMs - lastStepMs_) < adaptiveIntervalMs_) {
        return false;
    }

    const uint64_t t0Us = platform::nowUs();
    if (!haveLastPhase_ || nowMs < lastPhaseMs_) {
        lastPhaseMs_ = nowMs;
        haveLastPhase_ = true;
    }
    const float dtSec = std::clamp(static_cast<float>(nowMs - lastPhaseMs_) / 1000.0f, 0.0f, 0.1f);
    lastPhaseMs_ = nowMs;
    phaseSec_ += dtSec;
    if (!focusChanged && !needInitialFrame) {
        sidePhaseSec_[focusedSide] += dtSec;
    }

    const LoopVideoSource* activeVideo = nullptr;
    bool producedFrame = true;
    if (focusedSide == 0) {
        if (xboxVideo_) {
            const uint64_t prevDecoded = xboxVideo_->decodedFrameCount();
            const bool wasReady = xboxVideoReady_;
            if (xboxVideo_->advance(nowMs, xboxVideoFrame_)) {
                xboxVideoReady_ = true;
                activeVideo = xboxVideo_.get();
                producedFrame = focusChanged || !wasReady || (xboxVideo_->decodedFrameCount() != prevDecoded);
            } else {
                // Runtime decode failure: fall back cleanly to procedural animation.
                XC_LOGW("onboarding Xbox video decode stopped; falling back to procedural animation");
                xboxVideo_->release();
                xboxVideo_.reset();
                xboxVideoFrame_ = {};
                xboxVideoReady_ = false;
                prepareXboxProcedural();
                renderXboxProcedural(sidePhaseSec_[0]);
            }
        } else {
            renderXboxProcedural(sidePhaseSec_[0]);
        }
    } else {
        if (gfnVideo_) {
            const uint64_t prevDecoded = gfnVideo_->decodedFrameCount();
            const bool wasReady = gfnVideoReady_;
            if (gfnVideo_->advance(nowMs, gfnVideoFrame_)) {
                gfnVideoReady_ = true;
                activeVideo = gfnVideo_.get();
                producedFrame = focusChanged || !wasReady || (gfnVideo_->decodedFrameCount() != prevDecoded);
            } else {
                XC_LOGW("onboarding GeForce NOW video decode stopped; falling back to procedural animation");
                gfnVideo_->release();
                gfnVideo_.reset();
                gfnVideoFrame_ = {};
                gfnVideoReady_ = false;
                prepareGfnProcedural();
                renderGfnProcedural(sidePhaseSec_[1]);
            }
        } else {
            renderGfnProcedural(sidePhaseSec_[1]);
        }
    }

    const uint64_t elapsedUs = platform::nowUs() - t0Us;
    const uint32_t costMs = static_cast<uint32_t>(elapsedUs / 1000u);
    uint32_t targetIntervalMs = kBaseIntervalMs;
#if !defined(XC_TARGET_WEBOS)
    if (activeVideo && activeVideo->fps() > 0.0) {
        const uint32_t videoMs = static_cast<uint32_t>(std::round(1000.0 / activeVideo->fps()));
        targetIntervalMs = std::clamp(videoMs, 33u, 83u);
    }
#else
    (void)activeVideo;
#endif
    // Keep UI snappy on slower CPUs by skipping background ticks if a step exceeds budget.
    adaptiveIntervalMs_ = std::clamp(std::max(targetIntervalMs, costMs * 2u), targetIntervalMs, 125u);
    if (!producedFrame) {
        return false;
    }
    haveLastStep_ = true;
    lastStepMs_ = nowMs;
    ++stepCount_[focusedSide];
    return true;
}

const Image& OnboardingAnimator::leftColor() const {
    if (xboxVideo_ && xboxVideoReady_ && xboxVideoFrame_.w > 0 && xboxVideoFrame_.h > 0) {
        return xboxVideoFrame_;
    }
    if (stepCount_[0] > 0 && xboxProcFrame_.w > 0 && xboxProcFrame_.h > 0) {
        return xboxProcFrame_;
    }
    return xboxColor_;
}

const Image& OnboardingAnimator::rightColor() const {
    if (gfnVideo_ && gfnVideoReady_ && gfnVideoFrame_.w > 0 && gfnVideoFrame_.h > 0) {
        return gfnVideoFrame_;
    }
    if (stepCount_[1] > 0 && gfnProcFrame_.w > 0 && gfnProcFrame_.h > 0) {
        return gfnProcFrame_;
    }
    return gfnColor_;
}

void OnboardingAnimator::release() {
    if (xboxVideo_) {
        xboxVideo_->release();
        xboxVideo_.reset();
    }
    if (gfnVideo_) {
        gfnVideo_->release();
        gfnVideo_.reset();
    }
    xboxVideoFrame_ = {};
    gfnVideoFrame_ = {};
    xboxVideoReady_ = false;
    gfnVideoReady_ = false;

    xboxColor_ = {};
    gfnColor_ = {};

    xboxProcFrame_ = {};
    std::vector<uint8_t>().swap(xboxCloudMask_);
    std::vector<uint8_t>().swap(xboxMistGlow_);

    gfnProcFrame_ = {};
    std::vector<uint8_t>().swap(gfnTraceMask_);
    std::vector<uint8_t>().swap(gfnDistMap_);
    std::vector<uint8_t>().swap(gfnAngleMap_);
    std::vector<uint8_t>().swap(gfnHexSheen_);

    loaded_ = false;
    haveLastStep_ = false;
    haveLastPhase_ = false;
    lastFocusedSide_ = -1;
    lastStepMs_ = 0;
    lastPhaseMs_ = 0;
    adaptiveIntervalMs_ = kBaseIntervalMs;
    phaseSec_ = 0.0f;
    sidePhaseSec_[0] = 0.0f;
    sidePhaseSec_[1] = 0.0f;
    stepCount_[0] = 0;
    stepCount_[1] = 0;
}

size_t OnboardingAnimator::estimatedBytes() const {
    return xboxColor_.bytes() + gfnColor_.bytes() +
           xboxVideoFrame_.bytes() + gfnVideoFrame_.bytes() +
           xboxProcFrame_.bytes() +
           xboxCloudMask_.capacity() + xboxMistGlow_.capacity() +
           gfnProcFrame_.bytes() +
           gfnTraceMask_.capacity() + gfnDistMap_.capacity() +
           gfnAngleMap_.capacity() + gfnHexSheen_.capacity();
}

}  // namespace xc::ui

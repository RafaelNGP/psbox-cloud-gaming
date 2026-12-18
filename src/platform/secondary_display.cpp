// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP
#include "platform/secondary_display.h"

#include <atomic>
#include <cstring>
#include <deque>
#include <mutex>
#include <vector>

namespace xc::platform {

namespace {
std::atomic<bool> g_attached{false};
std::atomic<bool> g_hadAttached{false};
std::atomic<uint64_t> g_gen{0};
std::atomic<bool> g_active{false};
std::atomic<int> g_width{0};
std::atomic<int> g_height{0};

std::mutex g_frameMu;
std::vector<uint32_t> g_pixels;

std::mutex g_touchMu;
std::deque<SecondaryTouchEvent> g_touches;

std::mutex g_imeMu;
bool g_imeActive = false;
std::string g_imeInitial;
int g_imeMaxLen = 500;
bool g_imeDirty = false;
std::string g_imeText;
bool g_imeSubmitted = false;
}  // namespace

bool isSecondaryDisplayAttached() {
    return g_attached.load(std::memory_order_acquire);
}

bool hadSecondaryDisplay() {
    return g_hadAttached.load(std::memory_order_acquire);
}

void setSecondaryDisplayAttached(bool attached) {
    g_attached.store(attached, std::memory_order_release);
    if (attached) {
        g_hadAttached.store(true, std::memory_order_release);
    } else {
        clearSecondaryTouches();
    }
}

void publishSecondaryFrame(const uint32_t* rgba, int w, int h) {
    if (!rgba || w <= 0 || h <= 0) return;
    const size_t count = static_cast<size_t>(w) * static_cast<size_t>(h);
    {
        std::lock_guard<std::mutex> lock(g_frameMu);
        if (g_pixels.size() != count) g_pixels.resize(count);
        std::memcpy(g_pixels.data(), rgba, count * sizeof(uint32_t));
    }
    g_width.store(w, std::memory_order_relaxed);
    g_height.store(h, std::memory_order_relaxed);
    g_active.store(true, std::memory_order_relaxed);
    uint64_t next = g_gen.fetch_add(1, std::memory_order_acq_rel) + 1;
    if (next == 0) g_gen.fetch_add(1, std::memory_order_acq_rel);
}

void clearSecondaryFrame() {
    g_active.store(false, std::memory_order_release);
}

uint64_t secondaryFrameGeneration() {
    if (!g_active.load(std::memory_order_acquire)) return 0;
    return g_gen.load(std::memory_order_acquire);
}

void secondaryFrameSize(int& outW, int& outH) {
    outW = g_width.load(std::memory_order_relaxed);
    outH = g_height.load(std::memory_order_relaxed);
}

bool copySecondaryFrame(uint32_t* dstRgba, int dstW, int dstH) {
    if (!dstRgba || dstW <= 0 || dstH <= 0 || !g_active.load(std::memory_order_acquire)) return false;
    std::lock_guard<std::mutex> lock(g_frameMu);
    const int srcW = g_width.load(std::memory_order_relaxed);
    const int srcH = g_height.load(std::memory_order_relaxed);
    if (srcW != dstW || srcH != dstH) return false;
    const size_t count = static_cast<size_t>(srcW) * static_cast<size_t>(srcH);
    if (g_pixels.size() < count) return false;
    std::memcpy(dstRgba, g_pixels.data(), count * sizeof(uint32_t));
    return true;
}

void pushSecondaryTouch(SecondaryTouchEvent ev) {
    std::lock_guard<std::mutex> lock(g_touchMu);
    if (g_touches.size() >= 64) g_touches.pop_front();
    g_touches.push_back(ev);
}

bool popSecondaryTouch(SecondaryTouchEvent& out) {
    std::lock_guard<std::mutex> lock(g_touchMu);
    if (g_touches.empty()) return false;
    out = g_touches.front();
    g_touches.pop_front();
    return true;
}

void clearSecondaryTouches() {
    std::lock_guard<std::mutex> lock(g_touchMu);
    g_touches.clear();
}

void setSecondaryImeRequest(bool active, const std::string& initialText, int maxLen) {
    std::lock_guard<std::mutex> lock(g_imeMu);
    g_imeActive = active;
    if (active) {
        g_imeInitial = initialText;
        g_imeMaxLen = maxLen > 0 ? maxLen : 500;
        g_imeDirty = false;
        g_imeSubmitted = false;
    } else {
        g_imeInitial.clear();
        g_imeDirty = false;
        g_imeSubmitted = false;
    }
}

bool isSecondaryImeRequested() {
    std::lock_guard<std::mutex> lock(g_imeMu);
    return g_imeActive;
}

std::string secondaryImeInitialText() {
    std::lock_guard<std::mutex> lock(g_imeMu);
    return g_imeInitial;
}

int secondaryImeMaxLen() {
    std::lock_guard<std::mutex> lock(g_imeMu);
    return g_imeMaxLen;
}

void pushSecondaryImeText(const std::string& text, bool submitted) {
    std::lock_guard<std::mutex> lock(g_imeMu);
    g_imeText = text;
    g_imeSubmitted = g_imeSubmitted || submitted;
    g_imeDirty = true;
}

bool pollSecondaryImeText(std::string& outText, bool& outSubmitted) {
    std::lock_guard<std::mutex> lock(g_imeMu);
    if (!g_imeDirty) return false;
    outText = g_imeText;
    outSubmitted = g_imeSubmitted;
    g_imeDirty = false;
    g_imeSubmitted = false;
    return true;
}

}  // namespace xc::platform

// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP
// Platform-neutral triple-buffered reusable overlay pool for async-present
// displays (used by display_ps4.cpp and verified by host unit tests).
#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <new>
#include <vector>

namespace xc::display {

struct PooledOverlay {
    std::vector<uint32_t> px;
    int x = 0, y = 0, w = 0, h = 0;
    uint8_t alpha = 255;
};

// Keeps up to 3 reusable overlay buffers so:
//   1. The writer (main thread) copies pixels into a free pooled slot outside
//      activeMutex_, so the presenter never blocks on a multi-megabyte memcpy.
//   2. Because the pool retains a shared_ptr to every slot, a presenter thread
//      dropping its read-only snapshot never runs ~PooledOverlay() / munmap().
//   3. Clearing the overlay hides it without freeing pooled capacity;
//      releaseUnused() / releaseAll() reclaim buffers on stream exit / shutdown.
class OverlayPool {
public:
    static constexpr size_t kSlots = 3;

    std::shared_ptr<const PooledOverlay> snapshot() const {
        std::lock_guard<std::mutex> lock(activeMutex_);
        return active_;
    }

    void clear() {
        std::lock_guard<std::mutex> lock(activeMutex_);
        active_.reset();
    }

    bool update(const uint32_t* pixels, int x, int y, int w, int h, uint8_t opacity) {
        if (!pixels || w <= 0 || h <= 0 || opacity == 0) {
            clear();
            return true;
        }
        const size_t pixelCount = static_cast<size_t>(w) * static_cast<size_t>(h);
        std::lock_guard<std::mutex> writeLock(writeMutex_);

        std::shared_ptr<PooledOverlay> target;
        {
            std::lock_guard<std::mutex> lock(activeMutex_);
            size_t bestIdx = kSlots;
            size_t firstFreeIdx = kSlots;
            size_t firstEmptyIdx = kSlots;
            for (size_t i = 0; i < kSlots; ++i) {
                if (!slots_[i]) {
                    if (firstEmptyIdx == kSlots) firstEmptyIdx = i;
                    continue;
                }
                if (slots_[i] == active_ || slots_[i].use_count() != 1) continue;
                if (firstFreeIdx == kSlots) firstFreeIdx = i;
                if (slots_[i]->px.capacity() >= pixelCount) {
                    bestIdx = i;
                    break;
                }
            }
            if (bestIdx < kSlots) {
                // Synchronize with the reader's release decrement in ~shared_ptr()
                // (use_count() itself is a relaxed load).
                std::atomic_thread_fence(std::memory_order_acquire);
                target = slots_[bestIdx];
            } else if (firstFreeIdx < kSlots) {
                std::atomic_thread_fence(std::memory_order_acquire);
                target = slots_[firstFreeIdx];
            } else if (firstEmptyIdx < kSlots) {
                try {
                    slots_[firstEmptyIdx] = std::make_shared<PooledOverlay>();
                    target = slots_[firstEmptyIdx];
                } catch (const std::bad_alloc&) {
                    return false;
                }
            } else {
                try {
                    target = std::make_shared<PooledOverlay>();
                } catch (const std::bad_alloc&) {
                    return false;
                }
            }
        }

        try {
            if (target->px.capacity() < pixelCount) {
                target->px.reserve(pixelCount);
            }
            target->px.assign(pixels, pixels + pixelCount);
        } catch (const std::bad_alloc&) {
            return false;
        }
        target->x = x;
        target->y = y;
        target->w = w;
        target->h = h;
        target->alpha = opacity;

        {
            std::lock_guard<std::mutex> lock(activeMutex_);
            active_ = std::move(target);
        }
        return true;
    }

    // Clear active overlay and release any pooled slots not held by a live reader.
    void releaseUnused() {
        std::lock_guard<std::mutex> writeLock(writeMutex_);
        std::lock_guard<std::mutex> lock(activeMutex_);
        active_.reset();
        for (auto& s : slots_) {
            if (s && s.use_count() == 1) {
                std::atomic_thread_fence(std::memory_order_acquire);
                s.reset();
            }
        }
    }

    // Drop all pooled references (call on display shutdown).
    void releaseAll() {
        std::lock_guard<std::mutex> writeLock(writeMutex_);
        std::lock_guard<std::mutex> lock(activeMutex_);
        active_.reset();
        for (auto& s : slots_) s.reset();
    }

    size_t allocatedSlotCount() const {
        std::lock_guard<std::mutex> lock(activeMutex_);
        size_t n = 0;
        for (const auto& s : slots_) {
            if (s) ++n;
        }
        return n;
    }

private:
    mutable std::mutex activeMutex_;
    std::mutex writeMutex_;
    std::array<std::shared_ptr<PooledOverlay>, kSlots> slots_{};
    std::shared_ptr<PooledOverlay> active_;
};

}  // namespace xc::display

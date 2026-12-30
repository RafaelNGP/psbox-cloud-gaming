// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP
// Platform-neutral policy, surface validation, and output-slot lease ledger
// for the PS4 libSceVideodec2 hardware decoder (kept header-only so host unit
// tests can verify it without the OpenOrbis SDK).
#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>

namespace xc::media {

constexpr size_t kPs4VdecOutputSlots = 6;
constexpr int32_t kPs4VdecDefaultDpb = 6;    // covers GFN 4-ref (DPB 5) upfront without mid-stream realloc
constexpr int32_t kPs4VdecCpuPriority = 480; // matches XCloud4 (480) / OpenNOW-PS4 (490), avoiding 720p starvation at 700

inline int32_t computePs4DpbFrames(uint32_t maxNumRefFrames, uint32_t maxDecFrameBuffering) {
    const int32_t fromRefs = static_cast<int32_t>(std::min<uint32_t>(maxNumRefFrames, 15u)) + 1;
    const int32_t fromBuf = static_cast<int32_t>(std::min<uint32_t>(maxDecFrameBuffering, 16u));
    return std::clamp<int32_t>(std::max<int32_t>({4, fromRefs, fromBuf}), 4, 16);
}

// Initial-IDR and error-recovery gate for PS4 libSceVideodec2:
// - Starts awaitingIdr = true so a freshly created decoder (stream start or
//   live SW -> HW switch) never feeds an orphaned P-frame into sceVideodec2Decode
//   (avoiding initial 0x811d0100 errors and unnecessary decoder recreates).
// - Distinguishes soft error-frame drops (wait for next IDR) from hard decode
//   failures (schedule clean DeleteDecoder + CreateDecoder on next IDR).
struct Ps4IdrGate {
    bool awaitingIdr = true;
    bool needRecreateOnIdr = false;
    bool hasStarted = false;

    enum class Action : uint8_t {
        Decode = 0,
        SkipNonIdr = 1,
        RecreateThenDecode = 2,
    };

    Action evaluate(bool hasIdr) const {
        if (!awaitingIdr) return Action::Decode;
        if (!hasIdr) return Action::SkipNonIdr;
        return needRecreateOnIdr ? Action::RecreateThenDecode : Action::Decode;
    }

    void markIdrAccepted() {
        awaitingIdr = false;
        needRecreateOnIdr = false;
        hasStarted = true;
    }

    void onErrorFrame() {
        awaitingIdr = true;
    }

    void onHardError() {
        needRecreateOnIdr = true;
        awaitingIdr = true;
    }

    // Fresh decoder created (e.g. SPS-driven reconfigure): DPB is empty so the
    // next submitted AU must be an IDR, and no further recreate is needed.
    void onRecreated() {
        awaitingIdr = true;
        needRecreateOnIdr = false;
    }
};

struct Ps4VdecOutputSurface {
    const void* frameBuffer = nullptr;
    size_t frameBufferSize = 0;
    uint32_t frameFormat = 0; // 0 = linear NV12
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t pitchBytes = 0;
};

inline bool validatePs4OutputSurface(const Ps4VdecOutputSurface& s,
                                     const void* const* slotAddrs,
                                     const size_t* slotSizes,
                                     size_t slotCount,
                                     size_t& outMatchedSlot) {
    if (!slotAddrs || !slotSizes || slotCount == 0) return false;
    if (s.frameFormat != 0) return false;
    if (s.width < 16 || s.height < 16 || s.width > 4096 || s.height > 2176) return false;
    if (s.pitchBytes < s.width || (s.pitchBytes & 1u) != 0) return false;

    size_t matched = SIZE_MAX;
    if (s.frameBuffer != nullptr) {
        for (size_t i = 0; i < slotCount; ++i) {
            if (slotAddrs[i] == s.frameBuffer) {
                matched = i;
                break;
            }
        }
        if (matched == SIZE_MAX) return false;
    } else {
        if (outMatchedSlot >= slotCount || slotAddrs[outMatchedSlot] == nullptr) return false;
        matched = outMatchedSlot;
    }

    const size_t slotCap = slotSizes[matched];
    if (slotCap == 0) return false;
    const size_t cap = (s.frameBufferSize != 0) ? std::min(s.frameBufferSize, slotCap) : slotCap;

    const uint64_t lumaBytes = static_cast<uint64_t>(s.pitchBytes) * static_cast<uint64_t>(s.height);
    const uint64_t chromaRows = (static_cast<uint64_t>(s.height) + 1ULL) / 2ULL;
    const uint64_t chromaBytes = static_cast<uint64_t>(s.pitchBytes) * chromaRows;
    const uint64_t totalBytes = lumaBytes + chromaBytes;
    if (totalBytes > static_cast<uint64_t>(cap)) return false;

    outMatchedSlot = matched;
    return true;
}

class Ps4VdecSlotLedger {
public:
    enum class State : uint8_t {
        Free = 0,
        InDecoder = 1,
        Presented = 2,
    };

    struct Slot {
        State state = State::Free;
        uint32_t presentRefs = 0;
        uint64_t pts = 0;
        uint64_t offerSeq = 0;
    };

    size_t acquireFreeSlot() {
        for (size_t step = 0; step < kPs4VdecOutputSlots; ++step) {
            const size_t idx = (nextCursor_ + step) % kPs4VdecOutputSlots;
            if (slots_[idx].state == State::Free && slots_[idx].presentRefs == 0) {
                nextCursor_ = (idx + 1) % kPs4VdecOutputSlots;
                return idx;
            }
        }
        return SIZE_MAX;
    }

    void markOffered(size_t slot, uint64_t pts) {
        if (slot >= kPs4VdecOutputSlots) return;
        slots_[slot].state = State::InDecoder;
        slots_[slot].pts = pts;
        slots_[slot].offerSeq = ++seqCounter_;
    }

    void rollbackUnaccepted(size_t slot) {
        if (slot >= kPs4VdecOutputSlots) return;
        if (slots_[slot].state == State::InDecoder && slots_[slot].presentRefs == 0) {
            slots_[slot].state = State::Free;
            slots_[slot].pts = 0;
            slots_[slot].offerSeq = 0;
        }
    }

    bool markPresented(size_t slot, uint64_t& outPts) {
        if (slot >= kPs4VdecOutputSlots) return false;
        outPts = slots_[slot].pts;
        slots_[slot].state = State::Presented;
        ++slots_[slot].presentRefs;
        return true;
    }

    size_t oldestInDecoderSlot() const {
        size_t best = SIZE_MAX;
        uint64_t bestSeq = UINT64_MAX;
        for (size_t i = 0; i < kPs4VdecOutputSlots; ++i) {
            if (slots_[i].state == State::InDecoder && slots_[i].presentRefs == 0 &&
                slots_[i].offerSeq < bestSeq) {
                best = i;
                bestSeq = slots_[i].offerSeq;
            }
        }
        return best;
    }

    bool releasePresented(size_t slot) {
        if (slot >= kPs4VdecOutputSlots || slots_[slot].presentRefs == 0) return false;
        --slots_[slot].presentRefs;
        if (slots_[slot].presentRefs == 0 && slots_[slot].state == State::Presented) {
            slots_[slot].state = State::Free;
            slots_[slot].pts = 0;
            slots_[slot].offerSeq = 0;
            return true;
        }
        return false;
    }

    void releaseDecoderOwned() {
        for (auto& s : slots_) {
            if (s.state == State::InDecoder && s.presentRefs == 0) {
                s.state = State::Free;
                s.pts = 0;
                s.offerSeq = 0;
            }
        }
    }

    void releaseErrorSlot(size_t slot) {
        if (slot >= kPs4VdecOutputSlots) return;
        if (slots_[slot].presentRefs == 0) {
            slots_[slot].state = State::Free;
            slots_[slot].pts = 0;
            slots_[slot].offerSeq = 0;
        }
    }

    bool anyPresented() const {
        for (const auto& s : slots_) {
            if (s.presentRefs > 0) return true;
        }
        return false;
    }

    size_t freeCount() const {
        size_t n = 0;
        for (const auto& s : slots_) {
            if (s.state == State::Free && s.presentRefs == 0) ++n;
        }
        return n;
    }

    size_t inDecoderCount() const {
        size_t n = 0;
        for (const auto& s : slots_) {
            if (s.state == State::InDecoder) ++n;
        }
        return n;
    }

    size_t presentedCount() const {
        size_t n = 0;
        for (const auto& s : slots_) {
            if (s.presentRefs > 0) ++n;
        }
        return n;
    }

    const Slot& slot(size_t idx) const { return slots_[idx]; }

private:
    std::array<Slot, kPs4VdecOutputSlots> slots_{};
    size_t nextCursor_ = 0;
    uint64_t seqCounter_ = 0;
};

} // namespace xc::media

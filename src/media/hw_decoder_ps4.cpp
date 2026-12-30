// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP
#include "media/hw_decoder.h"
#include "media/ps4_hwdec_policy.h"
#include "platform/ps4/video_color_ps4.h"
#include "util/log.h"

extern "C" {
#include "platform/ps4/xcloud4/stream_color_policy.h"
#include "platform/ps4/xcloud4/stream_sps.h"
}

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <cstdint>
#include <mutex>
#include <unistd.h>
#include <unordered_map>

extern "C" {
int sceSysmoduleLoadModule(uint32_t id);
int sceSysmoduleLoadModuleInternal(uint32_t id);
int sceKernelLoadStartModule(const char* path, size_t argc, const void* argv, uint32_t flags, void* opt, int* res);
size_t sceKernelGetDirectMemorySize();
int sceKernelAllocateDirectMemory(int64_t searchStart, int64_t searchEnd, size_t length, size_t alignment,
                                  int memoryType, int64_t* physicalAddress);
int sceKernelReleaseDirectMemory(int64_t physicalAddress, size_t length);
int sceKernelMapDirectMemory(void** address, size_t length, int protection, int flags, int64_t physicalAddress,
                             size_t alignment);
int sceKernelMapNamedFlexibleMemory(void** address, size_t length, int protection, int flags, const char* name);
int sceKernelMunmap(void* address, size_t length);

// PS4 libSceVideodec2 ABI structures (verified against Orbis/Videodec2.h & XCloud4)
struct Vdec2DecoderConfig {
    uint64_t thisSize;
    uint32_t resourceType;
    uint32_t codecType;
    uint32_t profile;
    uint32_t maxLevel;
    int32_t maxFrameWidth;
    int32_t maxFrameHeight;
    int32_t maxDpbFrameCount;
    uint32_t decodePipelineDepth;
    void* computeQueue;
    uint64_t cpuAffinityMask;
    int32_t cpuThreadPriority;
    bool optimizeProgressiveVideo;
    bool checkMemoryType;
    uint8_t reserved0;
    uint8_t reserved1;
    void* extraConfigInfo;
};

struct Vdec2DecoderMemory {
    uint64_t thisSize;
    uint64_t cpuMemorySize;
    void* cpuMemory;
    uint64_t gpuMemorySize;
    void* gpuMemory;
    uint64_t cpuGpuMemorySize;
    void* cpuGpuMemory;
    uint64_t maxFrameBufferSize;
    uint32_t frameBufferAlignment;
    uint32_t reserved0;
};

struct Vdec2ComputeConfig {
    uint64_t thisSize;
    uint16_t computePipeId;
    uint16_t computeQueueId;
    bool checkMemoryType;
    uint8_t reserved0;
    uint16_t reserved1;
};

struct Vdec2ComputeMemory {
    uint64_t thisSize;
    uint64_t cpuGpuMemorySize;
    void* cpuGpuMemory;
};

struct Vdec2Input {
    uint64_t thisSize;
    const void* auData;
    uint64_t auSize;
    uint64_t ptsData;
    uint64_t dtsData;
    uint64_t attachedData;
};

struct Vdec2Frame {
    uint64_t thisSize;
    void* frameBuffer;
    uint64_t frameBufferSize;
    bool isAccepted;
    uint8_t reserved0[7];
};

struct Vdec2Output {
    uint64_t thisSize;
    bool isValid;
    bool isErrorFrame;
    uint8_t pictureCount;
    uint8_t reserved0;
    uint32_t codecType;
    uint32_t frameWidth;
    uint32_t framePitch;
    uint32_t frameHeight;
    uint32_t reserved1;
    void* frameBuffer;
    uint64_t frameBufferSize;
    uint32_t frameFormat;
    uint32_t pitchBytes;
};

static_assert(sizeof(Vdec2DecoderConfig) == 72, "PS4 OrbisVideodec2DecoderConfigInfo must be 72 bytes");
static_assert(sizeof(Vdec2DecoderMemory) == 72, "PS4 OrbisVideodec2DecoderMemoryInfo must be 72 bytes");
static_assert(sizeof(Vdec2ComputeConfig) == 16, "PS4 OrbisVideodec2ComputeConfigInfo must be 16 bytes");
static_assert(sizeof(Vdec2ComputeMemory) == 24, "PS4 OrbisVideodec2ComputeMemoryInfo must be 24 bytes");
static_assert(sizeof(Vdec2Input) == 48, "PS4 OrbisVideodec2InputData must be 48 bytes");
static_assert(sizeof(Vdec2Frame) == 32, "PS4 OrbisVideodec2FrameBuffer must be 32 bytes");
static_assert(sizeof(Vdec2Output) == 56, "PS4 OrbisVideodec2OutputInfo must be 56 bytes");

// PS4 libSceVideodec2 native functions linked via -lSceVideodec2
int sceVideodec2QueryComputeMemoryInfo(Vdec2ComputeMemory* mem);
int sceVideodec2AllocateComputeQueue(const Vdec2ComputeConfig* cfg, const Vdec2ComputeMemory* mem, void** queue);
int sceVideodec2ReleaseComputeQueue(void* queue);
int sceVideodec2QueryDecoderMemoryInfo(const Vdec2DecoderConfig* cfg, Vdec2DecoderMemory* mem);
int sceVideodec2CreateDecoder(const Vdec2DecoderConfig* cfg, const Vdec2DecoderMemory* mem, void** decoder);
int sceVideodec2DeleteDecoder(void* decoder);
int sceVideodec2Decode(void* decoder, const Vdec2Input* input, Vdec2Frame* frame, Vdec2Output* output);
int sceVideodec2Flush(void* decoder, Vdec2Frame* frame, Vdec2Output* output);
}

namespace xc::media {

namespace {

constexpr uint32_t kVideodecModule = 0x00CF; // SCE_SYSMODULE_VIDEODEC2
constexpr int kMemoryTypeOnion = 0;          // Coherent CPU+GPU (WB_ONION)
constexpr int kMemoryTypeGarlic = 3;         // GPU Direct Memory (WC_GARLIC)
constexpr int kProtectionRw = 0x33;          // CPU RW | GPU RW
constexpr size_t kInputRingSlots = 8;
constexpr size_t kInputSlotBytes = 2u << 20; // 2 MB per input slot
constexpr size_t kOutputRingSlots = kPs4VdecOutputSlots;

inline size_t alignUp(size_t n, size_t align) {
    if (align < 0x4000) align = 0x4000;
    return (n + align - 1) & ~(align - 1);
}

inline size_t align16k(size_t n) {
    return alignUp(n, 0x4000);
}

struct DirectMem {
    void* addr = nullptr;
    int64_t phys = 0;
    size_t size = 0;
};

struct FlexibleMem {
    void* addr = nullptr;
    size_t size = 0;
};

DirectMem allocDirect(size_t size, int memoryType, const char* label, size_t alignment = 0x4000) {
    DirectMem mem{};
    if (size == 0) return mem;
    if (alignment < 0x4000) alignment = 0x4000;
    mem.size = alignUp(size, alignment);
    int rc = sceKernelAllocateDirectMemory(0, static_cast<int64_t>(sceKernelGetDirectMemorySize()),
                                           mem.size, alignment, memoryType, &mem.phys);
    if (rc != 0) {
        XC_LOGW("hwdec: %s: allocate %zu bytes failed: 0x%08x", label, mem.size, static_cast<unsigned>(rc));
        mem.size = 0;
        return mem;
    }
    rc = sceKernelMapDirectMemory(&mem.addr, mem.size, kProtectionRw, 0, mem.phys, alignment);
    if (rc != 0 || !mem.addr) {
        XC_LOGW("hwdec: %s: map %zu bytes failed: 0x%08x", label, mem.size, static_cast<unsigned>(rc));
        sceKernelReleaseDirectMemory(mem.phys, mem.size);
        mem.addr = nullptr;
        mem.phys = 0;
        mem.size = 0;
        return mem;
    }
    std::memset(mem.addr, 0, mem.size);
    return mem;
}

void freeDirect(DirectMem& mem) {
    if (mem.addr && mem.size > 0) {
        sceKernelMunmap(mem.addr, mem.size);
    }
    if (mem.size > 0) {
        sceKernelReleaseDirectMemory(mem.phys, mem.size);
    }
    mem.addr = nullptr;
    mem.phys = 0;
    mem.size = 0;
}

void freeFlexible(FlexibleMem& mem) {
    if (mem.addr && mem.size > 0) {
        sceKernelMunmap(mem.addr, mem.size);
    }
    mem.addr = nullptr;
    mem.size = 0;
}

struct DecoderAllocations {
    DirectMem computeBuf;
    DirectMem decCpuDirect;
    FlexibleMem decCpuFlex;
    DirectMem decGpu;
    DirectMem decCpuGpu;
    DirectMem inputBufs[kInputRingSlots];
    DirectMem frameBufs[kOutputRingSlots];
    size_t inputSlot = 0;
    // Strict depth-2 slot lease ledger: tracks Offered/InDecoder vs Presented slots
    // with explicit refcount release from asyncPresentLoop (no blind overwrites).
    Ps4VdecSlotLedger ledger;
    // Wait for an IDR before the first decode (e.g. live SW -> HW switch mid-GOP)
    // and after decode errors; hard errors schedule DeleteDecoder + CreateDecoder on IDR.
    Ps4IdrGate idrGate;
    // The decoder as created, to re-create it once the stream's SPS is known.
    Vdec2DecoderConfig cfg{};
    Vdec2DecoderMemory mem{};
    X4StreamSps sps{};
    bool haveSps = false;
};

static std::mutex s_allocMutex;
static std::condition_variable s_slotCv;
static std::unordered_map<const HwDecoder*, DecoderAllocations> s_allocations;

static bool waitPresenterIdle(std::unique_lock<std::mutex>& lock, const DecoderAllocations& a, int maxMs = 200) {
    return s_slotCv.wait_for(lock, std::chrono::milliseconds(maxMs),
                             [&]() { return !a.ledger.anyPresented(); });
}

void freeAllAllocations(DecoderAllocations& a) {
    for (auto& fb : a.frameBufs) freeDirect(fb);
    for (auto& ib : a.inputBufs) freeDirect(ib);
    freeDirect(a.decCpuGpu);
    freeDirect(a.decGpu);
    freeFlexible(a.decCpuFlex);
    freeDirect(a.decCpuDirect);
    freeDirect(a.computeBuf);
}

} // namespace

void HwDecoder::releasePicture(const uint8_t* data) {
    if (!data) return;
    bool notify = false;
    {
        std::lock_guard<std::mutex> lock(s_allocMutex);
        for (auto& kv : s_allocations) {
            DecoderAllocations& a = kv.second;
            for (size_t i = 0; i < kOutputRingSlots; ++i) {
                if (a.frameBufs[i].addr == data) {
                    if (a.ledger.releasePresented(i) || !a.ledger.anyPresented()) {
                        notify = true;
                    }
                    break;
                }
            }
        }
    }
    if (notify) s_slotCv.notify_all();
}

HwDecoder::~HwDecoder() {
    bool presentedBusy = false;
    {
        std::unique_lock<std::mutex> lock(s_allocMutex);
        auto it = s_allocations.find(this);
        if (it != s_allocations.end()) {
            presentedBusy = !waitPresenterIdle(lock, it->second, 250);
        }
    }
    int delRc = 0;
    if (decoder_) {
        delRc = sceVideodec2DeleteDecoder(decoder_);
        decoder_ = nullptr;
    }
    int relRc = 0;
    if (computeQueue_) {
        relRc = sceVideodec2ReleaseComputeQueue(computeQueue_);
        computeQueue_ = nullptr;
    }
    {
        std::lock_guard<std::mutex> lock(s_allocMutex);
        auto it = s_allocations.find(this);
        if (it != s_allocations.end()) {
            if (delRc == 0) it->second.ledger.releaseDecoderOwned();
            const bool anyPresented = presentedBusy || it->second.ledger.anyPresented();
            if (!anyPresented && delRc == 0 && relRc == 0) {
                freeAllAllocations(it->second);
            } else {
                // Quarantine allocations rather than unmapping memory a live GPU/decoder
                // or presenter might still touch (XCloud4 / OpenNOW-PS4 retention policy).
                XC_LOGW("hwdec: retaining direct/flexible allocations (delRc=0x%08x relRc=0x%08x presented=%d)",
                        static_cast<unsigned>(delRc), static_cast<unsigned>(relRc), anyPresented ? 1 : 0);
            }
            s_allocations.erase(it);
        }
    }
    frameBuffer_ = nullptr;
    frameBufferSize_ = 0;
}

bool HwDecoder::init(int maxWidth, int maxHeight) {
    if (decoder_) return true;

    int rc = sceSysmoduleLoadModule(kVideodecModule);
    XC_LOGI("hwdec: sceSysmoduleLoadModule(VIDEODEC2) -> 0x%08x", static_cast<unsigned>(rc));
    if (rc < 0 && rc != static_cast<int>(0x80020002) && rc != static_cast<int>(0x8002000e)) {
        return false;
    }

    if (rc != 0) {
        for (const char* sprx : {
            "/system/common/lib/libSceVdecCore.sprx",
            "/system/common/lib/libSceVdecSavc.sprx",
            "/system/common/lib/libSceVdecSavc2.sprx",
            "/system/common/lib/libSceVdecwrap.sprx"
        }) {
            int res = 0;
            int mrc = sceKernelLoadStartModule(sprx, 0, nullptr, 0, nullptr, &res);
            XC_LOGI("hwdec: load %s -> 0x%08x", sprx, static_cast<unsigned>(mrc));
        }
    }

    sceSysmoduleLoadModuleInternal(0x80000015);

    DecoderAllocations allocs{};
    auto rollback = [&]() {
        if (decoder_) {
            sceVideodec2DeleteDecoder(decoder_);
            decoder_ = nullptr;
        }
        if (computeQueue_) {
            sceVideodec2ReleaseComputeQueue(computeQueue_);
            computeQueue_ = nullptr;
        }
        freeAllAllocations(allocs);
        frameBuffer_ = nullptr;
        frameBufferSize_ = 0;
    };

    // Query and allocate compute queue memory
    Vdec2ComputeMemory computeMem{};
    computeMem.thisSize = sizeof(computeMem);
    rc = sceVideodec2QueryComputeMemoryInfo(&computeMem);
    XC_LOGI("hwdec: compute memory query: rc=0x%08x, %llu bytes", static_cast<unsigned>(rc),
            static_cast<unsigned long long>(computeMem.cpuGpuMemorySize));
    if (rc != 0 || computeMem.cpuGpuMemorySize == 0) {
        return false;
    }

    size_t computeBytes = align16k(computeMem.cpuGpuMemorySize);
    allocs.computeBuf = allocDirect(computeBytes, kMemoryTypeOnion, "compute queue");
    if (!allocs.computeBuf.addr) {
        return false;
    }
    computeMem.cpuGpuMemory = allocs.computeBuf.addr;

    // Allocate compute queue across pipes 0..4 (checkMemoryType = false per XCloud4)
    void* queue = nullptr;
    for (uint16_t pipe = 0; pipe < 5; ++pipe) {
        Vdec2ComputeConfig compCfg{};
        compCfg.thisSize = sizeof(compCfg);
        compCfg.computePipeId = pipe;
        compCfg.computeQueueId = 0;
        compCfg.checkMemoryType = false;

        rc = sceVideodec2AllocateComputeQueue(&compCfg, &computeMem, &queue);
        XC_LOGI("hwdec: compute queue pipe %u queue 0: rc=0x%08x, queue=%p", pipe, static_cast<unsigned>(rc), queue);
        if (rc == 0 && queue) break;
    }
    if (!queue) {
        XC_LOGW("hwdec: failed to allocate compute queue on all pipes");
        rollback();
        return false;
    }
    computeQueue_ = queue;

    // Query decoder memory requirements with fallback profile/level presets
    struct Preset {
        uint32_t profile;
        uint32_t maxLevel;
        int32_t dpbFrames;
        uint32_t height;
    };
    const uint32_t codedHeight = static_cast<uint32_t>(maxHeight);
    const uint32_t altHeight = (maxHeight == 1088) ? 1080u : codedHeight;
    const Preset presets[] = {
        {100, 42, kPs4VdecDefaultDpb, codedHeight}, // High L4.2, DPB 6 (covers GFN 4-ref + xCloud)
        {100, 51, kPs4VdecDefaultDpb, codedHeight}, // High L5.1, DPB 6
        {100, 42, 4, codedHeight},                  // Fallback DPB 4
        {100, 51, 4, codedHeight},                  // Fallback L5.1 DPB 4
        {100, 42, 4, altHeight},                    // Fallback if firmware rejects 1088 at Level 4.2
        {66,  31, 4, altHeight},                    // Baseline Profile, Level 3.1
    };

    Vdec2DecoderConfig decCfg{};
    Vdec2DecoderMemory decMem{};
    bool queryOk = false;
    for (const auto& p : presets) {
        std::memset(&decCfg, 0, sizeof(decCfg));
        decCfg.thisSize = sizeof(decCfg);
        decCfg.resourceType = 1; // standard
        decCfg.codecType = 1;    // H.264 (AVC)
        decCfg.profile = p.profile;
        decCfg.maxLevel = p.maxLevel;
        decCfg.maxFrameWidth = maxWidth;
        decCfg.maxFrameHeight = p.height;
        decCfg.maxDpbFrameCount = p.dpbFrames;
        // Depth 2: the decoder works on the next access unit while the last picture is
        // handed out. XCloud4 measured 1080p at about 58 fps with it; depth 1 was
        // decode-bound at 1080p (17-31 ms per frame in #309).
        decCfg.decodePipelineDepth = 2;
        decCfg.computeQueue = computeQueue_;
        // Any of the title's cores (0x20 put the decoder's own threads on xcloud_vdec's core).
        decCfg.cpuAffinityMask = 0x3F;
        decCfg.cpuThreadPriority = kPs4VdecCpuPriority;
        decCfg.optimizeProgressiveVideo = true;
        decCfg.checkMemoryType = false;

        std::memset(&decMem, 0, sizeof(decMem));
        decMem.thisSize = sizeof(decMem);
        rc = sceVideodec2QueryDecoderMemoryInfo(&decCfg, &decMem);
        if (rc == 0) {
            queryOk = true;
            break;
        }
        XC_LOGW("hwdec: QueryDecoderMemoryInfo(profile=%u, level=%u, h=%u) failed: 0x%08x",
                p.profile, p.maxLevel, p.height, static_cast<unsigned>(rc));
    }
    if (!queryOk) {
        rollback();
        return false;
    }
    XC_LOGI("hwdec: decoder memory query: cpu=%llu gpu=%llu cpuGpu=%llu maxFrame=%llu align=%u",
            static_cast<unsigned long long>(decMem.cpuMemorySize),
            static_cast<unsigned long long>(decMem.gpuMemorySize),
            static_cast<unsigned long long>(decMem.cpuGpuMemorySize),
            static_cast<unsigned long long>(decMem.maxFrameBufferSize),
            decMem.frameBufferAlignment);

    if (decMem.cpuMemorySize > 0) {
        // Direct Onion memory first, as v1.5.5's main build and XCloud4 do: flexible memory
        // is the app's scarce pool (about 265 MB left during a stream), only a fallback here.
        size_t cpuBytes = align16k(decMem.cpuMemorySize);
        allocs.decCpuDirect = allocDirect(cpuBytes, kMemoryTypeOnion, "decoder cpu");
        if (allocs.decCpuDirect.addr) {
            decMem.cpuMemory = allocs.decCpuDirect.addr;
            decMem.cpuMemorySize = allocs.decCpuDirect.size;
            XC_LOGI("hwdec: decoder cpu %zu bytes allocated in direct Onion memory", cpuBytes);
        } else {
            void* cpuMem = nullptr;
            rc = sceKernelMapNamedFlexibleMemory(&cpuMem, cpuBytes, kProtectionRw, 0, "PSBoxVdecCpu");
            if (rc != 0 || !cpuMem) {
                XC_LOGW("hwdec: decoder cpu: flexible memory failed too: 0x%08x", static_cast<unsigned>(rc));
                rollback();
                return false;
            }
            std::memset(cpuMem, 0, cpuBytes);
            decMem.cpuMemory = cpuMem;
            decMem.cpuMemorySize = cpuBytes;
            allocs.decCpuFlex = {cpuMem, cpuBytes};
            XC_LOGI("hwdec: decoder cpu %zu bytes allocated in flexible memory", cpuBytes);
        }
    }

    if (decMem.gpuMemorySize > 0) {
        allocs.decGpu = allocDirect(decMem.gpuMemorySize, kMemoryTypeGarlic, "decoder gpu");
        if (!allocs.decGpu.addr) {
            rollback();
            return false;
        }
        decMem.gpuMemory = allocs.decGpu.addr;
        decMem.gpuMemorySize = allocs.decGpu.size;
    }

    if (decMem.cpuGpuMemorySize > 0) {
        allocs.decCpuGpu = allocDirect(decMem.cpuGpuMemorySize, kMemoryTypeOnion, "decoder cpu+gpu");
        if (!allocs.decCpuGpu.addr) {
            rollback();
            return false;
        }
        decMem.cpuGpuMemory = allocs.decCpuGpu.addr;
        decMem.cpuGpuMemorySize = allocs.decCpuGpu.size;
    }

    for (size_t i = 0; i < kInputRingSlots; ++i) {
        allocs.inputBufs[i] = allocDirect(kInputSlotBytes, kMemoryTypeOnion, "input au ring");
        if (!allocs.inputBufs[i].addr) {
            rollback();
            return false;
        }
    }

    const size_t minCodedFrameBytes = static_cast<size_t>(maxWidth) * maxHeight * 3 / 2 + 64;
    size_t rawFrameSize = std::max<size_t>(static_cast<size_t>(decMem.maxFrameBufferSize), minCodedFrameBytes);
    size_t fbAlign = std::max<size_t>(decMem.frameBufferAlignment, 0x4000);
    frameBufferSize_ = alignUp(rawFrameSize, fbAlign);
    for (size_t i = 0; i < kOutputRingSlots; ++i) {
        allocs.frameBufs[i] = allocDirect(frameBufferSize_, kMemoryTypeOnion, "frame buffer ring", fbAlign);
        if (!allocs.frameBufs[i].addr) {
            rollback();
            return false;
        }
    }
    frameBuffer_ = static_cast<uint8_t*>(allocs.frameBufs[0].addr);

    rc = sceVideodec2CreateDecoder(&decCfg, &decMem, &decoder_);
    XC_LOGI("hwdec: sceVideodec2CreateDecoder -> 0x%08x", static_cast<unsigned>(rc));
    if (rc != 0 || !decoder_) {
        decoder_ = nullptr;
        rollback();
        return false;
    }

    allocs.cfg = decCfg;
    allocs.mem = decMem;
    {
        std::lock_guard<std::mutex> lock(s_allocMutex);
        s_allocations[this] = allocs;
    }

    XC_LOGI("hwdec: PS4 decoder running (%zu input slots, %zu output slots of %zu bytes)",
            kInputRingSlots, kOutputRingSlots, frameBufferSize_);
    return true;
}

namespace {

// True when an Annex B access unit holds an IDR slice (NAL type 5).
// The SPS NAL of an Annex B access unit (from its header byte to the next start code),
// as XCloud4's parser takes it; false when the access unit carries none.
bool findSps(const uint8_t* p, size_t n, const uint8_t*& sps, size_t& spsLen) {
    for (size_t i = 0; i + 3 < n; ++i) {
        if (p[i] != 0 || p[i + 1] != 0 || p[i + 2] != 1) continue;
        if ((p[i + 3] & 0x1F) != 7) {
            i += 2;
            continue;
        }
        size_t begin = i + 3, end = n;
        for (size_t j = begin + 1; j + 2 < n; ++j)
            if (p[j] == 0 && p[j + 1] == 0 && (p[j + 2] == 1 || (p[j + 2] == 0 && j + 3 < n && p[j + 3] == 1))) {
                end = j;
                break;
            }
        sps = p + begin;
        spsLen = end - begin;
        return true;
    }
    return false;
}

bool hasIdrSlice(const uint8_t* p, size_t n) {
    for (size_t i = 0; i + 3 < n; ++i) {
        if (p[i] == 0 && p[i + 1] == 0 && p[i + 2] == 1) {
            uint8_t type = p[i + 3] & 0x1F;
            if (type == 5) return true;
            i += 2;
        }
    }
    return false;
}

}  // namespace

static bool recreateDecoderSafe(void*& decoder, DecoderAllocations& a,
                                const Vdec2DecoderConfig& targetCfg,
                                std::unique_lock<std::mutex>& lock) {
    if (!waitPresenterIdle(lock, a, 200)) {
        XC_LOGW("hwdec: presenter still holds output slot(s); deferring decoder recreate");
        return false;
    }
    if (decoder) {
        int delRc = sceVideodec2DeleteDecoder(decoder);
        if (delRc != 0) {
            XC_LOGE("hwdec: sceVideodec2DeleteDecoder failed: 0x%08x; retaining memory safely",
                    static_cast<unsigned>(delRc));
            decoder = nullptr;
            return false;
        }
        decoder = nullptr;
        a.ledger.releaseDecoderOwned();
    }
    void* fresh = nullptr;
    int rc = sceVideodec2CreateDecoder(&targetCfg, &a.mem, &fresh);
    if (rc == 0 && fresh) {
        decoder = fresh;
        a.cfg = targetCfg;
        return true;
    }
    XC_LOGW("hwdec: create decoder (depth %u, %d refs, level %u, %dx%d) failed: 0x%08x",
            targetCfg.decodePipelineDepth, targetCfg.maxDpbFrameCount,
            targetCfg.maxLevel, targetCfg.maxFrameWidth, targetCfg.maxFrameHeight,
            static_cast<unsigned>(rc));
    const bool sameCfg = (std::memcmp(&targetCfg, &a.cfg, sizeof(targetCfg)) == 0);
    if (!sameCfg) {
        fresh = nullptr;
        rc = sceVideodec2CreateDecoder(&a.cfg, &a.mem, &fresh);
        if (rc == 0 && fresh) {
            decoder = fresh;
            XC_LOGI("hwdec: restored previous decoder (depth %u, %d refs)",
                    a.cfg.decodePipelineDepth, a.cfg.maxDpbFrameCount);
            return true;
        }
        XC_LOGE("hwdec: failed to restore previous decoder: 0x%08x", static_cast<unsigned>(rc));
    }
    decoder = nullptr;
    return false;
}

// The stream's SPS: pick the colour conversion, and re-create the decoder for the
// stream's resolution and references (XCloud4's live_h264.c / stream_profile.c policy):
// pipeline depth 1 up to 720p (one frame less of delay), 2 above (1080p60 needs it), and
// enough reference frames for the SPS. Only when the new configuration fits the memory
// already given to the decoder; if the new decoder fails, the old configuration returns.
static bool reconfigureForSps(void*& decoder, DecoderAllocations& a, size_t frameBufferSize,
                              const X4StreamSps& sps, std::unique_lock<std::mutex>& lock) {
    const unsigned w = sps.visible_width, h = sps.visible_height;
    const unsigned matrix = x4_stream_color_resolve(sps.matrix_coefficients, w, h, 0);
    xc::display::ps4::setVideoColor(matrix == 6, sps.full_range != 0);

    const uint32_t depth = (w > 1280 || h > 720) ? 2u : 1u;
    const int32_t dpb = computePs4DpbFrames(sps.max_num_ref_frames, sps.max_dec_frame_buffering);
    const uint32_t wantProfile = (sps.profile_idc <= 100) ? std::max<uint32_t>(a.cfg.profile, sps.profile_idc) : a.cfg.profile;
    const uint32_t wantLevel = std::max<uint32_t>(a.cfg.maxLevel, sps.level_idc);
    const int32_t wantW = std::max<int32_t>(a.cfg.maxFrameWidth, static_cast<int32_t>((w + 15u) & ~15u));
    const int32_t wantH = std::max<int32_t>(a.cfg.maxFrameHeight, static_cast<int32_t>((h + 15u) & ~15u));
    XC_LOGI("hwdec: SPS profile %u level %u, %ux%u, %u refs, matrix %u (%s), %s range",
            sps.profile_idc, sps.level_idc, w, h, sps.max_num_ref_frames, sps.matrix_coefficients,
            matrix == 6 ? "BT.601" : "BT.709", sps.full_range ? "full" : "limited");
    if (depth == a.cfg.decodePipelineDepth && dpb <= a.cfg.maxDpbFrameCount &&
        wantProfile <= a.cfg.profile && wantLevel <= a.cfg.maxLevel &&
        wantW <= a.cfg.maxFrameWidth && wantH <= a.cfg.maxFrameHeight) {
        return false;
    }

    Vdec2DecoderConfig cfg = a.cfg;
    cfg.profile = wantProfile;
    cfg.maxLevel = wantLevel;
    cfg.maxFrameWidth = wantW;
    cfg.maxFrameHeight = wantH;
    cfg.decodePipelineDepth = depth;
    cfg.maxDpbFrameCount = std::max(dpb, a.cfg.maxDpbFrameCount);
    Vdec2DecoderMemory need{};
    need.thisSize = sizeof(need);
    int rc = sceVideodec2QueryDecoderMemoryInfo(&cfg, &need);
    if (rc != 0 || need.cpuMemorySize > a.mem.cpuMemorySize || need.gpuMemorySize > a.mem.gpuMemorySize ||
        need.cpuGpuMemorySize > a.mem.cpuGpuMemorySize || need.maxFrameBufferSize > frameBufferSize) {
        XC_LOGW("hwdec: keeping depth %u / %d references / level %u: the SPS's configuration (depth %u, %d, level %u) %s",
                a.cfg.decodePipelineDepth, a.cfg.maxDpbFrameCount, a.cfg.maxLevel,
                depth, cfg.maxDpbFrameCount, cfg.maxLevel,
                rc != 0 ? "was refused" : "needs more memory than the decoder has");
        return false;
    }
    if (recreateDecoderSafe(decoder, a, cfg, lock)) {
        XC_LOGI("hwdec: decoder re-created for the stream: depth %u, %d references, level %u",
                a.cfg.decodePipelineDepth, a.cfg.maxDpbFrameCount, a.cfg.maxLevel);
        return true;
    }
    return false;
}

bool HwDecoder::decode(const uint8_t* data, size_t len, uint64_t pts, Picture& out) {
    out = Picture{};
    if (!data || len == 0 || !frameBuffer_) return false;

    void* inBuf = nullptr;
    void* outBuf = nullptr;
    size_t outBufSize = frameBufferSize_;
    size_t outSlotUsed = SIZE_MAX;
    void* localDecoder = nullptr;
    {
        std::unique_lock<std::mutex> lock(s_allocMutex);
        auto it = s_allocations.find(this);
        if (it == s_allocations.end() || len > it->second.inputBufs[0].size) {
            return false;
        }
        DecoderAllocations& a = it->second;
        const uint8_t* spsNal = nullptr;
        size_t spsLen = 0;
        if (findSps(data, len, spsNal, spsLen)) {
            X4StreamSps sps{};
            int spsRc = x4_stream_sps_parse(spsNal, spsLen, &sps);
            if (spsRc == 0 && (!a.haveSps || !x4_stream_sps_compatible(&sps, &a.sps))) {
                a.sps = sps;
                a.haveSps = true;
                if (reconfigureForSps(decoder_, a, frameBufferSize_, sps, lock)) {
                    a.idrGate.onRecreated();
                }
                if (!decoder_) {
                    XC_LOGE("hwdec: no decoder after re-creating it");
                    a.idrGate.onHardError();
                    out.error = true;
                    return false;
                }
            } else if (spsRc != 0) {
                static int spsLogged = 0;
                if (spsLogged++ < 3) XC_LOGW("hwdec: SPS not parsed (%s)", x4_stream_sps_error_name(spsRc));
            }
        }
        const Ps4IdrGate::Action gateAct = a.idrGate.evaluate(hasIdrSlice(data, len));
        if (gateAct == Ps4IdrGate::Action::SkipNonIdr) {
            out.pending = true;
            out.requestKeyframe = true;
            out.error = false;
            return false;
        }
        if (gateAct == Ps4IdrGate::Action::RecreateThenDecode) {
            if (!recreateDecoderSafe(decoder_, a, a.cfg, lock) || !decoder_) {
                out.error = true;
                return false;
            }
            a.idrGate.onRecreated();
        }
        if (!decoder_) {
            out.error = true;
            return false;
        }
        outSlotUsed = a.ledger.acquireFreeSlot();
        if (outSlotUsed == SIZE_MAX) {
            s_slotCv.wait_for(lock, std::chrono::milliseconds(50), [&]() {
                return a.ledger.freeCount() > 0;
            });
            outSlotUsed = a.ledger.acquireFreeSlot();
            if (outSlotUsed == SIZE_MAX) {
                static int blockedLogged = 0;
                if (blockedLogged++ < 10) {
                    XC_LOGW("hwdec: all %zu output slots busy (inDec=%zu, pres=%zu); blocking frame safely",
                            kOutputRingSlots, a.ledger.inDecoderCount(), a.ledger.presentedCount());
                }
                out.pending = true;
                if (a.idrGate.awaitingIdr) out.requestKeyframe = true;
                out.error = false;
                return false;
            }
        }
        if (a.idrGate.awaitingIdr) {
            const bool firstIdr = !a.idrGate.hasStarted;
            a.idrGate.markIdrAccepted();
            XC_LOGI("hwdec: %s", firstIdr ? "initial IDR received, starting hardware decode"
                                          : "IDR received, decoding again");
        }
        size_t inSlot = a.inputSlot;
        a.inputSlot = (inSlot + 1) % kInputRingSlots;
        inBuf = a.inputBufs[inSlot].addr;
        std::memcpy(inBuf, data, len);

        outBuf = a.frameBufs[outSlotUsed].addr;
        outBufSize = a.frameBufs[outSlotUsed].size;
        a.ledger.markOffered(outSlotUsed, pts);
        localDecoder = decoder_;
    }

    Vdec2Input input{};
    input.thisSize = sizeof(input);
    input.auData = inBuf;
    input.auSize = len;
    input.ptsData = pts;
    input.dtsData = pts;

    Vdec2Frame frame{};
    frame.thisSize = sizeof(frame);
    frame.frameBuffer = outBuf;
    frame.frameBufferSize = outBufSize;

    Vdec2Output output{};
    output.thisSize = sizeof(output);

    int decodeRc = sceVideodec2Decode(localDecoder, &input, &frame, &output);

    static int logged = 0;
    if ((decodeRc != 0 || output.isValid || output.isErrorFrame) && logged < 12) {
        ++logged;
        XC_LOGI("hwdec: PS4 decode 0x%08x: accepted %d valid %d errFrame %d pictures %u, %ux%u pitch %u (%u bytes), format %u, buf %p",
                static_cast<unsigned>(decodeRc), static_cast<int>(frame.isAccepted),
                static_cast<int>(output.isValid), static_cast<int>(output.isErrorFrame),
                static_cast<unsigned>(output.pictureCount),
                output.frameWidth, output.frameHeight, output.framePitch, output.pitchBytes,
                output.frameFormat, output.frameBuffer);
    }

    std::lock_guard<std::mutex> lock(s_allocMutex);
    auto it = s_allocations.find(this);
    if (it == s_allocations.end()) return false;
    DecoderAllocations& a = it->second;

    const void* slotAddrs[kOutputRingSlots];
    size_t slotSizes[kOutputRingSlots];
    for (size_t i = 0; i < kOutputRingSlots; ++i) {
        slotAddrs[i] = a.frameBufs[i].addr;
        slotSizes[i] = a.frameBufs[i].size;
    }

    auto findSlotByAddr = [&](const void* addr) -> size_t {
        if (!addr) return SIZE_MAX;
        for (size_t i = 0; i < kOutputRingSlots; ++i) {
            if (slotAddrs[i] == addr) return i;
        }
        return SIZE_MAX;
    };

    // Case A: clean error frame returned with a valid buffer -> drop corrupt picture and wait for IDR
    if (decodeRc == 0 && output.isValid && output.isErrorFrame) {
        size_t errSlot = findSlotByAddr(output.frameBuffer);
        if (errSlot != SIZE_MAX) a.ledger.releaseErrorSlot(errSlot);
        if (!frame.isAccepted && errSlot != outSlotUsed) a.ledger.rollbackUnaccepted(outSlotUsed);
        static int errFramesLogged = 0;
        if (errFramesLogged++ < 20) {
            XC_LOGW("hwdec: error frame returned (accepted=%d); dropping and waiting for IDR",
                    static_cast<int>(frame.isAccepted));
        }
        a.idrGate.onErrorFrame();
        out.error = true;
        return false;
    }

    // Case B: hard decode failure -> never call sceVideodec2Reset(); schedule clean recreate on next IDR
    if (decodeRc != 0 || output.isErrorFrame) {
        if (!frame.isAccepted) a.ledger.rollbackUnaccepted(outSlotUsed);
        static int resetsLogged = 0;
        if (resetsLogged++ < 20) {
            XC_LOGW("hwdec: decode 0x%08x%s; scheduling clean recreate on next IDR",
                    static_cast<unsigned>(decodeRc), output.isErrorFrame ? " (error frame)" : "");
        }
        a.idrGate.onHardError();
        out.error = true;
        return false;
    }

    if (!output.isValid || output.pictureCount == 0) {
        if (!frame.isAccepted) a.ledger.rollbackUnaccepted(outSlotUsed);
        out.pending = true;
        return false;
    }

    size_t matchedSlot = (output.frameBuffer == nullptr) ? a.ledger.oldestInDecoderSlot() : SIZE_MAX;
    if (output.frameBuffer == nullptr && matchedSlot == SIZE_MAX) matchedSlot = outSlotUsed;
    const Ps4VdecOutputSurface surface{
        output.frameBuffer,
        static_cast<size_t>(output.frameBufferSize),
        output.frameFormat,
        output.frameWidth,
        output.frameHeight,
        output.pitchBytes ? output.pitchBytes : (output.framePitch ? output.framePitch : output.frameWidth)
    };
    if (!validatePs4OutputSurface(surface, slotAddrs, slotSizes, kOutputRingSlots, matchedSlot)) {
        if (!frame.isAccepted) a.ledger.rollbackUnaccepted(outSlotUsed);
        static int invalidSurfLogged = 0;
        if (invalidSurfLogged++ < 20) {
            XC_LOGE("hwdec: invalid output surface (buf=%p size=%llu fmt=%u %ux%u pitch=%u); scheduling recreate on IDR",
                    output.frameBuffer, static_cast<unsigned long long>(output.frameBufferSize),
                    output.frameFormat, output.frameWidth, output.frameHeight, surface.pitchBytes);
        }
        a.idrGate.onHardError();
        out.error = true;
        return false;
    }
    if (!frame.isAccepted && matchedSlot != outSlotUsed) {
        a.ledger.rollbackUnaccepted(outSlotUsed);
    }

    uint64_t picPts = pts;
    a.ledger.markPresented(matchedSlot, picPts);

    out.data = static_cast<const uint8_t*>(slotAddrs[matchedSlot]);
    out.size = output.frameBufferSize ? std::min<size_t>(output.frameBufferSize, slotSizes[matchedSlot]) : slotSizes[matchedSlot];
    out.width = output.frameWidth;
    out.height = output.frameHeight;
    out.pitch = output.framePitch ? output.framePitch : output.frameWidth;
    out.pitchBytes = surface.pitchBytes;
    out.format = output.frameFormat;
    out.pts = picPts;
    out.error = false;
    return true;
}

bool HwDecoder::supportsQhd() { return false; }
bool HwDecoder::ensureConfig(int, int, uint32_t, uint32_t) { return ready(); }

} // namespace xc::media

// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP
#include "media/hw_decoder.h"

#include "platform/platform.h"
#include "util/log.h"

#include <algorithm>
#include <cstdlib>
#include <cstdint>
#include <cstring>
#include <ctime>
#include <iterator>

extern "C" {
int sceSysmoduleLoadModule(uint32_t id);
size_t sceKernelGetDirectMemorySize();
int sceKernelAllocateDirectMemory(int64_t searchStart, int64_t searchEnd, size_t length, size_t alignment,
                                  int memoryType, int64_t* physicalAddress);
int sceKernelMapDirectMemory(void** address, size_t length, int protection, int flags, int64_t physicalAddress,
                             size_t alignment);
int sceKernelMapNamedFlexibleMemory(void** address, size_t length, int protection, int flags, const char* name);

// libSceVideodec2 as the PS5 lays it out (not the PS4's: 32-bit flags, no
// extra-config pointer), after BlackBearReloaded's ProsperoLight (GPL-3.0)
// and its ps5-hardware-video-decoding-research.
struct Vdec2DecoderConfig {
    uint64_t size;
    uint32_t resourceType, codecType, profile, maxLevel;
    int32_t maxWidth, maxHeight, maxDpbFrames;
    uint32_t pipelineDepth;
    uint64_t computeQueue, cpuAffinity;
    int32_t cpuPriority;
    uint32_t optimizeProgressive, checkMemoryType, reserved;
};
struct Vdec2DecoderMemory {
    uint64_t size, cpuSize;
    void* cpu;
    uint64_t gpuSize;
    void* gpu;
    uint64_t cpuGpuSize;
    void* cpuGpu;
    uint64_t maxFrameSize;
    uint32_t frameAlignment, reserved;
};
struct Vdec2ComputeConfig {
    uint64_t size;
    uint16_t pipeId, queueId;
    uint8_t checkMemoryType, reserved0;
    uint16_t reserved1;
};
struct Vdec2ComputeMemory {
    uint64_t size, cpuGpuSize;
    void* cpuGpu;
};
struct Vdec2Input {
    uint64_t size;
    void* au;
    uint64_t auSize, pts, dts, attached;
};
struct Vdec2Frame {
    uint64_t size;
    void* buffer;
    uint64_t bufferSize;
    uint32_t accepted, reserved;
};
struct Vdec2Output {
    uint64_t size;
    uint8_t valid, error, pictureCount, padding;
    uint32_t codec, width, pitch, height, reserved;
    void* buffer;
    uint64_t bufferSize;
    uint32_t frameFormat, pitchBytes;
};

int sceVideodec2QueryComputeMemoryInfo(Vdec2ComputeMemory* memory);
int sceVideodec2AllocateComputeQueue(const Vdec2ComputeConfig* config, const Vdec2ComputeMemory* memory,
                                     void** queue);
int sceVideodec2ReleaseComputeQueue(void* queue);
int sceVideodec2QueryDecoderMemoryInfo(const Vdec2DecoderConfig* config, Vdec2DecoderMemory* memory);
int sceVideodec2CreateDecoder(const Vdec2DecoderConfig* config, const Vdec2DecoderMemory* memory, void** decoder);
int sceVideodec2DeleteDecoder(void* decoder);
int sceVideodec2Decode(void* decoder, Vdec2Input* input, Vdec2Frame* frame, Vdec2Output* output);
int sceVideodec2Flush(void* decoder, Vdec2Frame* frame, Vdec2Output* output);
int sceVideodec2Reset(void* decoder);
}

namespace xc::media {

namespace {

constexpr uint32_t kVideodecModule = 207;
constexpr int kDirectType = 12;  // the PS5's decoder memory type
constexpr int kCpuGpuRw = 0x33, kGpuRwCpuWrite = 0x32;

size_t align16k(size_t n) { return (n + 0x3FFF) & ~static_cast<size_t>(0x3FFF); }

void* directMemory(size_t size, int protection) {
    int64_t start = 0;
    int rc = sceKernelAllocateDirectMemory(0, static_cast<int64_t>(sceKernelGetDirectMemorySize()), size, 0x4000,
                                           kDirectType, &start);
    void* addr = nullptr;
    if (rc == 0) rc = sceKernelMapDirectMemory(&addr, size, protection, 0, start, 0x4000);
    if (rc != 0) {
        XC_LOGE("hwdec: direct memory %zu: 0x%08x", size, static_cast<unsigned>(rc));
        return nullptr;
    }
    return addr;
}

// The decoder's memory, kept for the next decoder: nothing is ever unmapped
// (a picture on its way to the screen may still point into it), so each
// decoder made again (the in-game switch, a new stream) used to leave ~58 MB
// behind. One decoder at a time takes it; a second one alive at once (the
// "hwdecode" probe) maps its own, as before.
struct Kept {
    void* p = nullptr;
    size_t size = 0;
};
struct Pool {
    Kept compute, cpu, gpu, cpuGpu, frame;
    bool inUse = false;
    size_t mapped = 0;  // all it ever mapped
} g_pool;

void* keptDirect(Kept& k, size_t size, int protection, bool& reused) {
    if (k.p && k.size >= size) return k.p;
    reused = false;
    void* p = directMemory(size, protection);
    if (p) k = {p, size}, g_pool.mapped += size;  // a bigger one: the old stays mapped (sizes never change in a run)
    return p;
}

void* keptFlexible(Kept& k, size_t size, bool& reused) {
    if (k.p && k.size >= size) return k.p;
    reused = false;
    void* p = nullptr;
    int rc = sceKernelMapNamedFlexibleMemory(&p, size, 0x03, 0, "PSBoxVdecCpu");
    if (rc != 0) {
        XC_LOGE("hwdec: flexible memory %zu: 0x%08x", size, static_cast<unsigned>(rc));
        return nullptr;
    }
    k = {p, size}, g_pool.mapped += size;
    return p;
}

}  // namespace

HwDecoder::~HwDecoder() {
    if (decoder_) sceVideodec2DeleteDecoder(decoder_);
    if (computeQueue_) sceVideodec2ReleaseComputeQueue(computeQueue_);
    if (ownsPool_) g_pool.inUse = false;  // its memory stays mapped, for the next decoder
}

bool HwDecoder::init(int maxWidth, int maxHeight) {
    if (decoder_) return true;
    if (!ownsPool_ && !g_pool.inUse) ownsPool_ = g_pool.inUse = true;
    bool reused = true;
    auto direct = [&](Kept& k, size_t size, int protection) {
        return ownsPool_ ? keptDirect(k, size, protection, reused) : directMemory(size, protection);
    };
    int rc = sceSysmoduleLoadModule(kVideodecModule);
    XC_LOGI("hwdec: sysmodule %u -> 0x%08x", kVideodecModule, static_cast<unsigned>(rc));
    if (rc != 0 && rc != static_cast<int>(0x80020063)) return false;

    // A GPU compute queue for the decoder's own work.
    Vdec2ComputeMemory compute{};
    compute.size = sizeof compute;
    rc = sceVideodec2QueryComputeMemoryInfo(&compute);
    size_t computeSize = align16k(compute.cpuGpuSize);
    XC_LOGI("hwdec: compute memory 0x%08x: %zu bytes", static_cast<unsigned>(rc), computeSize);
    if (rc != 0 || computeSize == 0) {
        // Prospero native compute memory size: 0x498000 bytes
        computeSize = 0x498000;
        XC_LOGI("hwdec: using Prospero compute size fallback %zu bytes", computeSize);
    }
    compute.cpuGpu = direct(g_pool.compute, computeSize, kCpuGpuRw);
    compute.cpuGpuSize = computeSize;
    if (!compute.cpuGpu) return false;

    void* queue = nullptr;
    const Tuning tune = tuning();
    XC_LOGI("hwdec: setup pipe %d queue %d cpu priority %d affinity 0x%llx optimizeProgressive %d resourceType %d",
            tune.pipe, tune.queue, tune.cpuPriority, static_cast<unsigned long long>(tune.cpuAffinity),
            tune.optimizeProgressive, tune.resourceType);
    const uint16_t defaultOrder[] = {1, 2, 3, 4, 0};
    const uint16_t chosen[] = {static_cast<uint16_t>(tune.pipe)};
    const bool fixedPipe = tune.pipe >= 0;
    const uint16_t* order = fixedPipe ? chosen : defaultOrder;
    const size_t orderCount = fixedPipe ? 1 : std::size(defaultOrder);
    for (size_t i = 0; i < orderCount; ++i) {
        const uint16_t pipe = order[i];
        Vdec2ComputeConfig computeConfig{};
        computeConfig.size = sizeof computeConfig;
        computeConfig.pipeId = pipe;
        computeConfig.queueId = static_cast<uint16_t>(tune.queue);
        rc = sceVideodec2AllocateComputeQueue(&computeConfig, &compute, &queue);
        XC_LOGI("hwdec: compute queue pipe %u -> 0x%08x (queue=%p)", pipe, static_cast<unsigned>(rc), queue);
        if (rc == 0 && queue) {
            computeQueue_ = queue;
            break;
        }
    }
    if (!computeQueue_) return false;

    // H.264 High up to level 4.2 (1080p60 stream), DPB depth 2 for ultra-low latency; fallback to 5.1 / 4.
    struct Preset {
        uint32_t profile;
        uint32_t maxLevel;
        int32_t dpbFrames;
    };
    const Preset presets[] = {
        {100, 42, 2},
        {100, 51, 4},
    };
    Vdec2DecoderConfig config{};
    Vdec2DecoderMemory memory{};
    for (const auto& p : presets) {
        config = Vdec2DecoderConfig{};
        config.size = sizeof config;
        config.resourceType = static_cast<uint32_t>(tune.resourceType);  // 1 shipped
        config.codecType = 1;
        config.profile = p.profile;
        config.maxLevel = p.maxLevel;
        config.maxWidth = maxWidth;
        config.maxHeight = maxHeight;
        config.maxDpbFrames = p.dpbFrames;
        config.pipelineDepth = 1;
        config.computeQueue = reinterpret_cast<uint64_t>(computeQueue_);
        config.cpuPriority = tune.cpuPriority;  // 700 shipped: SCE_KERNEL_PRIO_FIFO_DEFAULT
        config.cpuAffinity = tune.cpuAffinity;  // 0 shipped: any core
        config.optimizeProgressive = static_cast<uint32_t>(tune.optimizeProgressive);
        memory = Vdec2DecoderMemory{};
        memory.size = sizeof memory;
        rc = sceVideodec2QueryDecoderMemoryInfo(&config, &memory);
        XC_LOGI("hwdec: query profile=%u level=%u dpb=%d -> 0x%08x: cpu %llu, gpu %llu, cpu+gpu %llu, frame %llu",
                p.profile, p.maxLevel, p.dpbFrames, static_cast<unsigned>(rc),
                static_cast<unsigned long long>(memory.cpuSize),
                static_cast<unsigned long long>(memory.gpuSize), static_cast<unsigned long long>(memory.cpuGpuSize),
                static_cast<unsigned long long>(memory.maxFrameSize));
        if (rc == 0) break;
    }
    if (rc != 0) return false;
    size_t cpuSize = align16k(memory.cpuSize);
    if (ownsPool_) {
        memory.cpu = keptFlexible(g_pool.cpu, cpuSize, reused);
        if (!memory.cpu) return false;
    } else {
        rc = sceKernelMapNamedFlexibleMemory(&memory.cpu, cpuSize, 0x03, 0, "PSBoxVdecCpu");
        if (rc != 0) {
            XC_LOGE("hwdec: flexible memory %zu: 0x%08x", cpuSize, static_cast<unsigned>(rc));
            return false;
        }
    }
    memory.gpuSize = align16k(memory.gpuSize);
    memory.gpu = direct(g_pool.gpu, memory.gpuSize, kGpuRwCpuWrite);
    if (memory.cpuGpuSize) {
        memory.cpuGpuSize = align16k(memory.cpuGpuSize);
        memory.cpuGpu = direct(g_pool.cpuGpu, memory.cpuGpuSize, kCpuGpuRw);
    }
    // The frame the decoder writes when the display's video slots are not
    // used (Output); CPU-readable while the picture is copied from it.
    frameBufferSize_ = align16k(memory.maxFrameSize);
    frameAlignment_ = memory.frameAlignment;
    frameBuffer_ = static_cast<uint8_t*>(direct(g_pool.frame, frameBufferSize_, kCpuGpuRw));
    if (!memory.gpu || (memory.cpuGpuSize && !memory.cpuGpu) || !frameBuffer_) return false;
    if (ownsPool_)
        XC_LOGI("hwdec: memory %s (%zu MB mapped in all)", reused ? "kept from the last decoder" : "mapped, kept for the next one",
                g_pool.mapped >> 20);
    else
        XC_LOGW("hwdec: another decoder holds the kept memory: this one maps its own");
    rc = sceVideodec2CreateDecoder(&config, &memory, &decoder_);
    XC_LOGI("hwdec: create decoder 0x%08x", static_cast<unsigned>(rc));
    if (rc != 0) {
        decoder_ = nullptr;
        return false;
    }
    maxWidth_ = config.maxWidth;
    maxHeight_ = config.maxHeight;
    maxLevel_ = config.maxLevel;
    maxDpbFrames_ = config.maxDpbFrames;
    return true;
}

bool HwDecoder::supportsQhd() { return true; }
void HwDecoder::releasePicture(const uint8_t*) {}

bool HwDecoder::ensureConfig(int width, int height, uint32_t levelIdc, uint32_t maxNumRefFrames) {
    if (!decoder_ || !computeQueue_) return false;
    if (width <= 0 || height <= 0) return true;
    const int32_t wantW = std::max<int32_t>(maxWidth_, (width + 15) & ~15);
    const int32_t wantH = std::max<int32_t>(maxHeight_, (height + 15) & ~15);
    // Clamp level into [42, 52] (Level 4.2 = 1080p60, 5.1 = 1440p60, 5.2 = 1440p120 / 4K60).
    const uint32_t wantLevel = std::clamp<uint32_t>(std::max<uint32_t>(maxLevel_, levelIdc), 42u, 52u);
    const int32_t wantDpb = std::clamp<int32_t>(
        std::max<int32_t>(maxDpbFrames_, static_cast<int32_t>(maxNumRefFrames) + 1), 2, 16);

    if (wantW <= maxWidth_ && wantH <= maxHeight_ && wantLevel <= maxLevel_ && wantDpb <= maxDpbFrames_) {
        return true;
    }

    XC_LOGI("hwdec: SPS requires %dx%d level %u dpb %d (current %dx%d level %u dpb %d); reconfiguring",
            wantW, wantH, wantLevel, wantDpb, maxWidth_, maxHeight_, maxLevel_, maxDpbFrames_);

    const Tuning tune = tuning();
    const uint32_t levelCandidates[] = {wantLevel, 52u, 51u};
    Vdec2DecoderConfig config{};
    Vdec2DecoderMemory memory{};
    int rc = -1;
    for (uint32_t lvl : levelCandidates) {
        if (lvl < wantLevel && lvl != 51u) continue;
        config = Vdec2DecoderConfig{};
        config.size = sizeof config;
        config.resourceType = static_cast<uint32_t>(tune.resourceType);
        config.codecType = 1;
        config.profile = 100;  // High profile (superset of Main/Baseline)
        config.maxLevel = lvl;
        config.maxWidth = wantW;
        config.maxHeight = wantH;
        config.maxDpbFrames = wantDpb;
        config.pipelineDepth = 1;
        config.computeQueue = reinterpret_cast<uint64_t>(computeQueue_);
        config.cpuPriority = tune.cpuPriority;
        config.cpuAffinity = tune.cpuAffinity;
        config.optimizeProgressive = static_cast<uint32_t>(tune.optimizeProgressive);
        memory = Vdec2DecoderMemory{};
        memory.size = sizeof memory;
        rc = sceVideodec2QueryDecoderMemoryInfo(&config, &memory);
        XC_LOGI("hwdec: reconfig query %dx%d level=%u dpb=%d -> 0x%08x: cpu %llu, gpu %llu, cpu+gpu %llu, frame %llu",
                wantW, wantH, lvl, wantDpb, static_cast<unsigned>(rc),
                static_cast<unsigned long long>(memory.cpuSize),
                static_cast<unsigned long long>(memory.gpuSize),
                static_cast<unsigned long long>(memory.cpuGpuSize),
                static_cast<unsigned long long>(memory.maxFrameSize));
        if (rc == 0) break;
    }
    if (rc != 0) return false;

    bool reused = true;
    auto direct = [&](Kept& k, size_t size, int protection) {
        return ownsPool_ ? keptDirect(k, size, protection, reused) : directMemory(size, protection);
    };
    size_t cpuSize = align16k(memory.cpuSize);
    if (ownsPool_) {
        memory.cpu = keptFlexible(g_pool.cpu, cpuSize, reused);
        if (!memory.cpu) return false;
    } else {
        rc = sceKernelMapNamedFlexibleMemory(&memory.cpu, cpuSize, 0x03, 0, "PSBoxVdecCpu");
        if (rc != 0) return false;
    }
    memory.gpuSize = align16k(memory.gpuSize);
    memory.gpu = direct(g_pool.gpu, memory.gpuSize, kGpuRwCpuWrite);
    if (memory.cpuGpuSize) {
        memory.cpuGpuSize = align16k(memory.cpuGpuSize);
        memory.cpuGpu = direct(g_pool.cpuGpu, memory.cpuGpuSize, kCpuGpuRw);
    }
    size_t newFrameSize = align16k(memory.maxFrameSize);
    uint8_t* newFrameBuf = static_cast<uint8_t*>(direct(g_pool.frame, newFrameSize, kCpuGpuRw));
    if (!memory.gpu || (memory.cpuGpuSize && !memory.cpuGpu) || !newFrameBuf) return false;

    // Delete old decoder before creating the new one on the same computeQueue_ / memory pool.
    sceVideodec2DeleteDecoder(decoder_);
    decoder_ = nullptr;
    rc = sceVideodec2CreateDecoder(&config, &memory, &decoder_);
    XC_LOGI("hwdec: recreated decoder 0x%08x (%dx%d level %u dpb %d, frame %zu bytes)",
            static_cast<unsigned>(rc), config.maxWidth, config.maxHeight, config.maxLevel,
            config.maxDpbFrames, newFrameSize);
    if (rc != 0 || !decoder_) {
        decoder_ = nullptr;
        return false;
    }
    frameBufferSize_ = newFrameSize;
    frameAlignment_ = memory.frameAlignment;
    frameBuffer_ = newFrameBuf;
    maxWidth_ = config.maxWidth;
    maxHeight_ = config.maxHeight;
    maxLevel_ = config.maxLevel;
    maxDpbFrames_ = config.maxDpbFrames;
    return true;
}

bool HwDecoder::decode(const uint8_t* data, size_t len, uint64_t pts, Picture& out) {
    if (!decoder_) return false;
    Vdec2Input in{sizeof(Vdec2Input), const_cast<uint8_t*>(data), len, pts, pts, 0};
    // The picture into the display's next video slot (no CPU copy there),
    // once the GPU is done reading it; else into the decoder's own buffer.
    uint8_t* outBuf = frameBuffer_;
    size_t outSize = frameBufferSize_;
    const Output& o = output();
    const auto aligned = [this](const uint8_t* p) {
        return frameAlignment_ == 0 || reinterpret_cast<uintptr_t>(p) % frameAlignment_ == 0;
    };
    const bool slots = ownsPool_ && o.enabled && o.buffers[0] && o.buffers[1] && o.size >= frameBufferSize_ &&
                       aligned(o.buffers[0]) && aligned(o.buffers[1]);
    static int slotsLogged = -1;
    if (slotsLogged != static_cast<int>(slots)) {
        slotsLogged = static_cast<int>(slots);
        XC_LOGI("hwdec: pictures into %s", slots ? "the display's video slots (no CPU copy)" : "the decoder's own buffer");
    }
    if (slots) {
        outBuf = o.buffers[nextOutput_];
        outSize = o.size;
        if (o.beforeWrite) o.beforeWrite(outBuf);
    }
    Vdec2Frame frame{sizeof(Vdec2Frame), outBuf, outSize, 0, 0};
    Vdec2Output info{};
    info.size = sizeof info;
    // This thread's CPU time across the call too: equal to the wall time when
    // the library decodes on the calling thread, near zero when it waits.
    timespec c0{}, c1{};
    const bool cpuClock = clock_gettime(CLOCK_THREAD_CPUTIME_ID, &c0) == 0;
    uint64_t t0 = platform::nowUs();
    int rc = sceVideodec2Decode(decoder_, &in, &frame, &info);
    uint64_t tDecode = platform::nowUs() - t0;
    int64_t cpuUs = -1;
    if (cpuClock && clock_gettime(CLOCK_THREAD_CPUTIME_ID, &c1) == 0)
        cpuUs = (static_cast<int64_t>(c1.tv_sec) - c0.tv_sec) * 1000000 + (c1.tv_nsec - c0.tv_nsec) / 1000;
    bool flushed = false;
    uint64_t tFlush = 0;
    // Depth 1: a picture not out yet is flushed out.
    if (rc == 0 && !info.valid) {
        flushed = true;
        uint64_t tf0 = platform::nowUs();
        info = Vdec2Output{};
        info.size = sizeof info;
        rc = sceVideodec2Flush(decoder_, &frame, &info);
        tFlush = platform::nowUs() - tf0;
    }
    timing_ = {tDecode, tFlush, flushed, cpuUs};
    static int logged = 0;
    if (logged < 15) {
        ++logged;
        XC_LOGI("hwdec: decode 0x%08x: valid %u error %u (decode %llu us, flush %llu us, flushed=%d), %ux%u pitch %u (%u bytes), "
                "%llu bytes at %s",
                static_cast<unsigned>(rc), info.valid, info.error,
                static_cast<unsigned long long>(tDecode), static_cast<unsigned long long>(tFlush), flushed ? 1 : 0,
                info.width, info.height, info.pitch, info.pitchBytes,
                static_cast<unsigned long long>(info.bufferSize),
                info.buffer == outBuf ? "our buffer" : "another address");
    }
    if (rc != 0) {
        int resetRc = sceVideodec2Reset(decoder_);
        static int resetsLogged = 0;
        if (resetsLogged++ < 20) {
            XC_LOGW("hwdec: decode 0x%08x; sceVideodec2Reset -> 0x%08x (waiting for IDR)",
                    static_cast<unsigned>(rc), static_cast<unsigned>(resetRc));
        }
        out.error = true;
        return false;
    }
    if (!info.valid) return false;
    if (slots) nextOutput_ ^= 1;  // the next picture into the other slot
    out.data = static_cast<const uint8_t*>(info.buffer);
    out.size = info.bufferSize;
    out.width = info.width;
    out.height = info.height;
    out.pitch = info.pitch;
    out.pitchBytes = info.pitchBytes;
    out.format = info.frameFormat;
    out.error = info.error != 0;
    out.pts = pts;
    return true;
}

}  // namespace xc::media

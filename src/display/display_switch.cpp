// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP
// Nintendo Switch dual display backend (Tegra X1 / Horizon OS):
//   1. deko3d GPU renderer (preferGpu=true, real Switch / Ryujinx):
//      - Zero-copy AV_PIX_FMT_NVTEGRA (NVDEC block-linear & pitch-linear) NV12 -> RGB shader
//      - GPU-accelerated software YUV420P / NV12 / NV21 shader (zero CPU YUV->RGB conversion)
//      - GPU luma-only unsharp mask sharpening (setSharpness) + 32-row padding edge clamp
//      - GPU bilinear scaling for UI (Home, Loft, TCG, Kart) + dynamic dock/undock swapchain
//      - Hardware alpha-blended Overlay pass (always crisp at native swapchain resolution)
//   2. Linear libnx Framebuffer + ARM64 NEON backend (preferGpu=false, Eden-safe & fallback):
//      - 3-slot lock-free presentation + nwindowSetCrop() hardware VI scaling
//      - ARM64 NEON BT.709 limited-range YUV420P & NV12/NV21 -> RGBA8888 converters
//      - Native-resolution Overlay compositor with crisp 2x2 bilinear scaling
#include "display/display.h"
#include "display/gpu.h"
#include "util/log.h"

#include <arm_neon.h>
#include <deko3d.hpp>
#include <switch.h>

extern "C" {
#include <libavutil/frame.h>
#include <libavutil/hwcontext.h>
#include <libavutil/hwcontext_nvtegra.h>
#include <libavutil/nvtegra.h>
#include <libavutil/pixdesc.h>
#include <libavutil/pixfmt.h>
}

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <thread>
#include <vector>

namespace xc::display {

namespace {

constexpr uint32_t kFbNum = 3;
constexpr uint32_t kCodeSize = 96u * 1024u;
constexpr uint32_t kCmdSize = 64u * 1024u;
constexpr uint32_t kDataSize = 0x1000u;

// data_memblock_ offsets (uniforms 256B aligned, descriptors 64B aligned).
constexpr uint32_t kVideoUboOff = 0x000u;
constexpr uint32_t kRgbaUboOff  = 0x100u;
constexpr uint32_t kOvUboOff    = 0x200u;
constexpr uint32_t kSamplerOff  = 0x300u;
constexpr uint32_t kImageOff    = 0x400u;  // 5 image descriptors (5 * 32 = 160 bytes)
constexpr uint32_t kVtxOff      = 0x600u;  // fullscreen quad
constexpr uint32_t kVideoVtxOff = 0x700u;  // aspect-adjusted video quad
constexpr uint32_t kOvVtxOff    = 0x800u;  // overlay quad

constexpr uint32_t kImgVideo0 = 0;
constexpr uint32_t kImgVideo1 = 1;
constexpr uint32_t kImgVideo2 = 2;
constexpr uint32_t kImgUi     = 3;
constexpr uint32_t kImgOv     = 4;
constexpr uint32_t kNumImages = 5;

constexpr uint32_t alignUp(uint32_t v, uint32_t a) {
    return (v + a - 1u) & ~(a - 1u);
}

struct Vertex {
    float pos[3];
    float uv[2];
};

constexpr Vertex kFullQuad[4] = {
    {{-1.0f, +1.0f, 0.0f}, {0.0f, 0.0f}},
    {{-1.0f, -1.0f, 0.0f}, {0.0f, 1.0f}},
    {{+1.0f, -1.0f, 0.0f}, {1.0f, 1.0f}},
    {{+1.0f, +1.0f, 0.0f}, {1.0f, 0.0f}},
};

// Matches switch/shaders/video_fsh.glsl VideoParams (std140).
struct VideoParams {
    alignas(16) float yuvmat_col0[4];
    alignas(16) float yuvmat_col1[4];
    alignas(16) float yuvmat_col2[4];
    alignas(16) float offsetMode[4];  // xyz = YUV offset, w = 0(NV12)/1(YUV420P)/2(NV21)
    alignas(16) float uvRect[4];      // xy = origin offset, zw = visible luma UV scale
    alignas(16) float sharpData[4];   // x = strength, y = overshoot, zw = luma texel size
    alignas(16) float chromaData[4];  // xy = max chroma UV, zw = visible chroma UV scale
};
static_assert(sizeof(VideoParams) == 112, "std140 VideoParams size mismatch");

// Matches switch/shaders/rgba_fsh.glsl RgbaParams (std140).
struct RgbaParams {
    alignas(16) float uvScale[4];  // xy = visW/texW, visH/texH, z = opacity (0..1), w = 0
};
static_assert(sizeof(RgbaParams) == 16, "std140 RgbaParams size mismatch");

// Column-major YUV->RGB matrices.
constexpr float kBt601Lim[9] = {1.1644f, 1.1644f, 1.1644f, 0.0f, -0.3917f, 2.0172f, 1.5960f, -0.8129f, 0.0f};
constexpr float kBt601Full[9] = {1.0f, 1.0f, 1.0f, 0.0f, -0.3441f, 1.7720f, 1.4020f, -0.7141f, 0.0f};
constexpr float kBt709Lim[9] = {1.1644f, 1.1644f, 1.1644f, 0.0f, -0.2132f, 2.1124f, 1.7927f, -0.5329f, 0.0f};
constexpr float kBt709Full[9] = {1.0f, 1.0f, 1.0f, 0.0f, -0.1873f, 1.8556f, 1.5748f, -0.4681f, 0.0f};
constexpr float kBt2020Lim[9] = {1.1644f, 1.1644f, 1.1644f, 0.0f, -0.1874f, 2.1418f, 1.6781f, -0.6505f, 0.0f};
constexpr float kBt2020Full[9] = {1.0f, 1.0f, 1.0f, 0.0f, -0.1646f, 1.8814f, 1.4746f, -0.5714f, 0.0f};

const float* colorMatrix(int space, bool full) {
    switch (space) {
        case AVCOL_SPC_SMPTE170M:
        case AVCOL_SPC_BT470BG:
            return full ? kBt601Full : kBt601Lim;
        case AVCOL_SPC_BT2020_NCL:
        case AVCOL_SPC_BT2020_CL:
            return full ? kBt2020Full : kBt2020Lim;
        case AVCOL_SPC_BT709:
        default:
            return full ? kBt709Full : kBt709Lim;
    }
}

// Reusable pitch-linear GPU texture for UI, Overlay, and SW video planes.
struct LinearTexture {
    dk::MemBlock mem;
    dk::Image img;
    dk::ImageDescriptor desc{};
    void* cpu = nullptr;
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t strideBytes = 0;
    uint32_t texelBytes = 0;
    DkImageFormat format = DkImageFormat_None;

    void reset() {
        mem = nullptr;
        cpu = nullptr;
        width = height = strideBytes = texelBytes = 0;
        format = DkImageFormat_None;
    }

    bool ensure(dk::Device& dev, uint32_t w, uint32_t h, DkImageFormat fmt, uint32_t bpp) {
        if (w == 0 || h == 0) return false;
        const uint32_t wantStride = alignUp(w * bpp, DK_IMAGE_LINEAR_STRIDE_ALIGNMENT);
        if (mem && width == w && height == h && strideBytes == wantStride &&
            texelBytes == bpp && format == fmt) {
            return true;
        }
        reset();
        dk::ImageLayout layout;
        dk::ImageLayoutMaker{dev}
            .setFlags(DkImageFlags_UsageLoadStore | DkImageFlags_Usage2DEngine | DkImageFlags_PitchLinear)
            .setFormat(fmt)
            .setDimensions(w, h)
            .setPitchStride(wantStride)
            .initialize(layout);
        const uint32_t memSize = alignUp(static_cast<uint32_t>(layout.getSize()), DK_MEMBLOCK_ALIGNMENT);
        mem = dk::MemBlockMaker{dev, memSize}
                  .setFlags(DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached | DkMemBlockFlags_Image)
                  .create();
        if (!mem) return false;
        cpu = mem.getCpuAddr();
        img.initialize(layout, mem, 0);
        desc.initialize(img);
        width = w;
        height = h;
        strideBytes = wantStride;
        texelBytes = bpp;
        format = fmt;
        return true;
    }

    void uploadRows(const uint8_t* src, uint32_t srcStride, uint32_t copyBytes, uint32_t rows) const {
        if (!cpu || !src) return;
        const uint32_t maxRows = std::min(rows, height);
        const uint32_t maxBytes = std::min(copyBytes, strideBytes);
        auto* dst = static_cast<uint8_t*>(cpu);
        if (srcStride == strideBytes && maxBytes == strideBytes) {
            std::memcpy(dst, src, static_cast<size_t>(strideBytes) * maxRows);
            return;
        }
        for (uint32_t r = 0; r < maxRows; ++r) {
            std::memcpy(dst + static_cast<size_t>(r) * strideBytes,
                        src + static_cast<size_t>(r) * srcStride,
                        maxBytes);
        }
    }
};

struct NvTegraMapping {
    uint32_t handle = 0;
    void* cpuAddr = nullptr;
    uint32_t size = 0;
    uint32_t lumaOff = 0;
    uint32_t chromaOff = 0;
    dk::MemBlock mem;
    dk::Image luma;
    dk::Image chroma;
    dk::ImageDescriptor lumaDesc{};
    dk::ImageDescriptor chromaDesc{};
};

// Lock order (strict, acyclic):
//   g_frameMutex -> g_fbMutex -> g_swapMutex
//   g_frameMutex -> g_swapMutex   (present(), setStreamingMode())
//   g_fbMutex    -> g_swapMutex   (pump() snapshot, setStreamingMode())
//   g_swapMutex only              (setOverlay(), idleWait())
//   g_fbMutex only                (init(), shutdown(), physicalSize(), presentRgbaDirect())
std::recursive_mutex g_frameMutex;
std::mutex g_swapMutex;
std::mutex g_fbMutex;
std::condition_variable g_wakeCv;
std::thread::id g_mainThreadId{};

// Active backend selector (atomic for lock-free reads from decoder / caps).
std::atomic<bool> g_useDeko3d{false};

// Linear Framebuffer + NEON state (guarded by g_fbMutex).
bool g_fbReady = false;
Framebuffer g_fb{};
int g_cropW = 1920;
int g_cropH = 1080;

// deko3d state (guarded by g_fbMutex).
bool g_dkReady = false;
bool g_loggedFirstFrame = false;
bool g_loggedNvTegraSurface = false;
NWindow* g_win = nullptr;
dk::Device g_dev;
dk::Queue g_queue;
dk::CmdBuf g_cmdbuf;
dk::Swapchain g_swapchain;
dk::MemBlock g_fbMem;
dk::Image g_fbs[kFbNum];
dk::MemBlock g_cmdMem;
dk::MemBlock g_dataMem;
dk::MemBlock g_codeMem;
void* g_dataCpu = nullptr;
DkGpuAddr g_dataGpu = 0;
dk::Shader g_quadVsh;
dk::Shader g_videoFsh;
dk::Shader g_rgbaFsh;
dk::SamplerDescriptor g_samplerDesc{};
int g_fbMode = -1;
int g_fbW = 1280;
int g_fbH = 720;

// Reusable textures (guarded by g_fbMutex).
LinearTexture g_uiTex;
LinearTexture g_ovTex;
LinearTexture g_vidY;
LinearTexture g_vidU;
LinearTexture g_vidV;
LinearTexture g_vidUv;
bool g_ovTexValid = false;

// NVTEGRA zero-copy layout & imported surface cache (guarded by g_fbMutex).
int g_nvFrameW = 0, g_nvFrameH = 0;
uint32_t g_nvLumaW = 0, g_nvLumaH = 0;
uint32_t g_nvChromaW = 0, g_nvChromaH = 0;
bool g_nvLinear = false;
dk::ImageLayout g_nvLumaLayout;
dk::ImageLayout g_nvChromaLayout;
std::vector<NvTegraMapping> g_nvMappings;

// Frame slots.
enum class FrameKind { None, Rgba, Yuv420, Nv12, DirectVideo };
struct FrontFrame {
    FrameKind kind = FrameKind::None;
    int width = 0;
    int height = 0;
    bool isNv21 = false;
    std::vector<uint32_t> rgba;
    std::vector<uint8_t> y;
    std::vector<uint8_t> u;
    std::vector<uint8_t> v;
    int strideY = 0;
    int strideU = 0;
    int strideV = 0;
    AVFrame* nvtegraFrame = nullptr;

    void releaseNvFrame() {
        if (nvtegraFrame) {
            av_frame_free(&nvtegraFrame);
            nvtegraFrame = nullptr;
        }
    }
    void clearBuffers() {
        kind = FrameKind::None;
        width = height = strideY = strideU = strideV = 0;
        isNv21 = false;
        std::vector<uint32_t>().swap(rgba);
        std::vector<uint8_t>().swap(y);
        std::vector<uint8_t>().swap(u);
        std::vector<uint8_t>().swap(v);
        releaseNvFrame();
    }
};

struct OverlayState {
    bool active = false;
    int x = 0, y = 0, w = 0, h = 0;
    uint8_t opacity = 255;
    std::vector<uint32_t> pixels;
};

FrontFrame g_back;               // guarded by g_frameMutex
FrontFrame g_pending;            // guarded by g_swapMutex
FrontFrame g_presenting;         // guarded by g_fbMutex
AVFrame* g_stagedNvTegra = nullptr;  // guarded by g_frameMutex
bool g_hasPending = false;       // guarded by g_swapMutex
const uint32_t* g_directRgba = nullptr;  // guarded by g_frameMutex
int g_directW = 0, g_directH = 0;
OverlayState g_overlayStaging;   // guarded by g_swapMutex
OverlayState g_overlayActive;    // guarded by g_fbMutex
bool g_overlayDirty = false;     // guarded by g_swapMutex

std::atomic<bool> g_streamingMode{false};
std::atomic<bool> g_uiFullFrame{false};
std::atomic<int> g_streamAspect{0};
std::atomic<int> g_safeL{0}, g_safeT{0}, g_safeR{0}, g_safeB{0};
std::atomic<int> g_sharpness{0};  // 0..256
int g_physW = 1280;
int g_physH = 720;

void refreshPhysicalSizeLocked() {
    const int mode = appletGetOperationMode();
    const bool docked = (mode == AppletOperationMode_Console);
    g_physW = docked ? 1920 : 1280;
    g_physH = docked ? 1080 : 720;
}

bool createSwapchainLocked() {
    dk::ImageLayout fbLayout;
    dk::ImageLayoutMaker{g_dev}
        .setFlags(DkImageFlags_UsageRender | DkImageFlags_UsagePresent | DkImageFlags_HwCompression)
        .setFormat(DkImageFormat_RGBA8_Unorm)
        .setDimensions(static_cast<uint32_t>(g_fbW), static_cast<uint32_t>(g_fbH))
        .initialize(fbLayout);
    const uint32_t fbSize = alignUp(static_cast<uint32_t>(fbLayout.getSize()),
                                    std::max<uint32_t>(static_cast<uint32_t>(fbLayout.getAlignment()), DK_MEMBLOCK_ALIGNMENT));
    g_fbMem = dk::MemBlockMaker{g_dev, kFbNum * fbSize}
                  .setFlags(DkMemBlockFlags_GpuCached | DkMemBlockFlags_Image)
                  .create();
    if (!g_fbMem) {
        XC_LOGE("switch display: deko3d fb memblock failed (%dx%d)", g_fbW, g_fbH);
        return false;
    }
    const DkImage* swapImgs[kFbNum];
    for (uint32_t i = 0; i < kFbNum; ++i) {
        g_fbs[i].initialize(fbLayout, g_fbMem, i * fbSize);
        swapImgs[i] = &g_fbs[i];
    }
    g_swapchain = dk::SwapchainMaker{g_dev, g_win, swapImgs, kFbNum}.create();
    if (!g_swapchain) {
        XC_LOGE("switch display: deko3d swapchain create failed (%dx%d)", g_fbW, g_fbH);
        g_fbMem = nullptr;
        return false;
    }
    XC_LOGI("switch display: deko3d initialized (%dx%d %s, %u fb)",
            g_fbW, g_fbH, g_fbMode == AppletOperationMode_Console ? "docked" : "handheld", kFbNum);
    return true;
}

void destroySwapchainLocked() {
    if (g_dev && g_queue) g_queue.waitIdle();
    g_swapchain = nullptr;
    g_fbMem = nullptr;
}

void maybeRebuildSwapchainLocked() {
    const int mode = appletGetOperationMode();
    if (mode == g_fbMode) return;
    const int w = (mode == AppletOperationMode_Console) ? 1920 : 1280;
    const int h = (mode == AppletOperationMode_Console) ? 1080 : 720;
    g_fbMode = mode;
    g_physW = w;
    g_physH = h;
    if (w == g_fbW && h == g_fbH) return;
    XC_LOGI("switch display: mode changed -> rebuilding deko3d swapchain %dx%d", w, h);
    destroySwapchainLocked();
    g_fbW = w;
    g_fbH = h;
    createSwapchainLocked();
}

void clearNvMappingsLocked() {
    if (g_dev && g_queue) g_queue.waitIdle();
    g_nvMappings.clear();
    g_nvFrameW = g_nvFrameH = 0;
    g_nvLumaW = g_nvLumaH = g_nvChromaW = g_nvChromaH = 0;
}

bool loadShaderLocked(dk::Shader& shader, const char* path, uint32_t offset) {
    FILE* f = std::fopen(path, "rb");
    if (!f) {
        XC_LOGE("switch display: failed to open shader %s", path);
        return false;
    }
    std::fseek(f, 0, SEEK_END);
    const long sz = std::ftell(f);
    std::rewind(f);
    if (sz <= 0 || offset + static_cast<uint32_t>(sz) > kCodeSize) {
        XC_LOGE("switch display: invalid shader size %ld for %s", sz, path);
        std::fclose(f);
        return false;
    }
    void* dst = static_cast<uint8_t*>(g_codeMem.getCpuAddr()) + offset;
    const size_t rd = std::fread(dst, 1, static_cast<size_t>(sz), f);
    std::fclose(f);
    if (rd != static_cast<size_t>(sz)) {
        XC_LOGE("switch display: short read for shader %s", path);
        return false;
    }
    dk::ShaderMaker{g_codeMem, offset}.initialize(shader);
    return true;
}

void computeVideoQuadLocked(int vidW, int vidH, Vertex out[4]) {
    const int aspectMode = g_streamAspect.load(std::memory_order_relaxed);
    float x0 = -1.0f, x1 = 1.0f, y0 = 1.0f, y1 = -1.0f;
    float u0 = 0.0f, u1 = 1.0f, v0 = 0.0f, v1 = 1.0f;
    if (vidW > 0 && vidH > 0 && g_fbW > 0 && g_fbH > 0 && aspectMode != 1) {
        const float srcA = static_cast<float>(vidW) / static_cast<float>(vidH);
        const float dstA = static_cast<float>(g_fbW) / static_cast<float>(g_fbH);
        if (aspectMode == 0) {
            if (srcA > dstA * 1.01f) {
                const float s = dstA / srcA;
                y0 = s;
                y1 = -s;
            } else if (srcA < dstA * 0.99f) {
                const float s = srcA / dstA;
                x0 = -s;
                x1 = s;
            }
        } else if (aspectMode == 2) {
            if (srcA > dstA * 1.01f) {
                const float half = 0.5f * (dstA / srcA);
                u0 = 0.5f - half;
                u1 = 0.5f + half;
            } else if (srcA < dstA * 0.99f) {
                const float half = 0.5f * (srcA / dstA);
                v0 = 0.5f - half;
                v1 = 0.5f + half;
            }
        }
    }
    out[0] = {{x0, y0, 0.0f}, {u0, v0}};
    out[1] = {{x0, y1, 0.0f}, {u0, v1}};
    out[2] = {{x1, y1, 0.0f}, {u1, v1}};
    out[3] = {{x1, y0, 0.0f}, {u1, v0}};
}

void computeOverlayQuad(const OverlayState& ov, Vertex out[4]) {
    const float fx0 = (static_cast<float>(ov.x) / static_cast<float>(kWidth)) * 2.0f - 1.0f;
    const float fx1 = (static_cast<float>(ov.x + ov.w) / static_cast<float>(kWidth)) * 2.0f - 1.0f;
    const float fy0 = 1.0f - (static_cast<float>(ov.y) / static_cast<float>(kHeight)) * 2.0f;
    const float fy1 = 1.0f - (static_cast<float>(ov.y + ov.h) / static_cast<float>(kHeight)) * 2.0f;
    out[0] = {{fx0, fy0, 0.0f}, {0.0f, 0.0f}};
    out[1] = {{fx0, fy1, 0.0f}, {0.0f, 1.0f}};
    out[2] = {{fx1, fy1, 0.0f}, {1.0f, 1.0f}};
    out[3] = {{fx1, fy0, 0.0f}, {1.0f, 0.0f}};
}

void fillSharpness(VideoParams& vp, uint32_t lumaTexW, uint32_t lumaTexH) {
    const int amount = std::clamp(g_sharpness.load(std::memory_order_relaxed), 0, 256);
    const float t = static_cast<float>(amount) / 256.0f;
    vp.sharpData[0] = t * 1.8f;           // unsharp strength
    vp.sharpData[1] = 0.015f + t * 0.035f;  // overshoot clamp
    vp.sharpData[2] = lumaTexW ? (1.0f / static_cast<float>(lumaTexW)) : 0.0f;
    vp.sharpData[3] = lumaTexH ? (1.0f / static_cast<float>(lumaTexH)) : 0.0f;
}

void fillColorParams(VideoParams& vp, int space, bool full, float mode) {
    const float* m = colorMatrix(space, full);
    for (int i = 0; i < 3; ++i) {
        vp.yuvmat_col0[i] = m[i];
        vp.yuvmat_col1[i] = m[3 + i];
        vp.yuvmat_col2[i] = m[6 + i];
    }
    vp.offsetMode[0] = full ? 0.0f : (16.0f / 255.0f);
    vp.offsetMode[1] = 128.0f / 255.0f;
    vp.offsetMode[2] = 128.0f / 255.0f;
    vp.offsetMode[3] = mode;
}

void bindCommonQuadPipelineLocked() {
    dk::RasterizerState raster;
    raster.setCullMode(DkFace_None);
    dk::DepthStencilState ds;
    ds.setDepthTestEnable(false);
    ds.setDepthWriteEnable(false);
    dk::ColorWriteState cw;
    g_cmdbuf.bindRasterizerState(raster);
    g_cmdbuf.bindDepthStencilState(ds);
    g_cmdbuf.bindColorWriteState(cw);
    g_cmdbuf.bindVtxAttribState({
        DkVtxAttribState{0, 0, offsetof(Vertex, pos), DkVtxAttribSize_3x32, DkVtxAttribType_Float, 0},
        DkVtxAttribState{0, 0, offsetof(Vertex, uv), DkVtxAttribSize_2x32, DkVtxAttribType_Float, 0},
    });
    g_cmdbuf.bindVtxBufferState({DkVtxBufferState{sizeof(Vertex), 0}});
}

void drawOverlayPassLocked(const DkImageDescriptor* ovDesc) {
    if (!g_overlayActive.active || !g_ovTexValid || !ovDesc || g_overlayActive.opacity == 0) return;
    dk::BlendState blend;
    blend.setColorBlendOp(DkBlendOp_Add);
    blend.setSrcColorBlendFactor(DkBlendFactor_SrcAlpha);
    blend.setDstColorBlendFactor(DkBlendFactor_InvSrcAlpha);
    blend.setAlphaBlendOp(DkBlendOp_Add);
    blend.setSrcAlphaBlendFactor(DkBlendFactor_One);
    blend.setDstAlphaBlendFactor(DkBlendFactor_InvSrcAlpha);
    dk::ColorState cs;
    cs.setBlendEnable(0, true);
    g_cmdbuf.bindBlendStates(0, {blend});
    g_cmdbuf.bindColorState(cs);
    g_cmdbuf.bindShaders(DkStageFlag_GraphicsMask, {&g_quadVsh, &g_rgbaFsh});
    g_cmdbuf.bindTextures(DkStage_Fragment, 0, {dkMakeTextureHandle(kImgOv, 0)});
    g_cmdbuf.bindUniformBuffer(DkStage_Fragment, 0, g_dataGpu + kOvUboOff, 256);
    g_cmdbuf.bindVtxBuffer(0, g_dataGpu + kOvVtxOff, sizeof(Vertex) * 4);
    g_cmdbuf.draw(DkPrimitive_Quads, 4, 1, 0, 0);
}

void finishFrameLocked(int slot, int srcW, int srcH) {
    g_queue.submitCommands(g_cmdbuf.finishList());
    g_queue.presentImage(g_swapchain, slot);
    g_queue.waitIdle();
    if (!g_loggedFirstFrame && srcW > 0 && srcH > 0) {
        g_loggedFirstFrame = true;
        XC_LOGI("switch display: deko3d presented first frame (%dx%d -> %dx%d)",
                srcW, srcH, g_fbW, g_fbH);
    }
}

void uploadOverlayIfNeededLocked() {
    if (!g_overlayActive.active || g_overlayActive.w <= 0 || g_overlayActive.h <= 0 ||
        g_overlayActive.pixels.empty()) {
        g_ovTexValid = false;
        return;
    }
    const uint32_t w = static_cast<uint32_t>(g_overlayActive.w);
    const uint32_t h = static_cast<uint32_t>(g_overlayActive.h);
    if (!g_ovTex.ensure(g_dev, w, h, DkImageFormat_RGBA8_Unorm, 4)) {
        g_ovTexValid = false;
        return;
    }
    g_ovTex.uploadRows(reinterpret_cast<const uint8_t*>(g_overlayActive.pixels.data()), w * 4, w * 4, h);
    g_ovTexValid = true;
}

void presentRgbaGpuLocked(const uint32_t* pixels, int w, int h) {
    if (!pixels || w <= 0 || h <= 0 || !g_dkReady) return;
    maybeRebuildSwapchainLocked();
    if (!g_swapchain) return;

    const uint32_t uw = static_cast<uint32_t>(w);
    const uint32_t uh = static_cast<uint32_t>(h);
    if (!g_uiTex.ensure(g_dev, uw, uh, DkImageFormat_RGBA8_Unorm, 4)) return;
    g_uiTex.uploadRows(reinterpret_cast<const uint8_t*>(pixels), uw * 4, uw * 4, uh);

    RgbaParams rp{};
    rp.uvScale[0] = 1.0f;
    rp.uvScale[1] = 1.0f;
    rp.uvScale[2] = 1.0f;
    rp.uvScale[3] = 0.0f;
    std::memcpy(static_cast<uint8_t*>(g_dataCpu) + kRgbaUboOff, &rp, sizeof(rp));

    const int slot = g_queue.acquireImage(g_swapchain);
    g_cmdbuf.clear();
    g_cmdbuf.addMemory(g_cmdMem, 0, kCmdSize);

    g_cmdbuf.pushData(g_dataGpu + kSamplerOff, &g_samplerDesc, sizeof(DkSamplerDescriptor));
    g_cmdbuf.pushData(g_dataGpu + kImageOff + kImgUi * sizeof(DkImageDescriptor),
                      &g_uiTex.desc, sizeof(DkImageDescriptor));

    dk::ImageView view{g_fbs[slot]};
    g_cmdbuf.bindRenderTargets({&view});
    const int sl = std::clamp(g_safeL.load(std::memory_order_relaxed), 0, g_fbW / 4);
    const int st = std::clamp(g_safeT.load(std::memory_order_relaxed), 0, g_fbH / 4);
    const int sr = std::clamp(g_safeR.load(std::memory_order_relaxed), 0, g_fbW / 4);
    const int sb = std::clamp(g_safeB.load(std::memory_order_relaxed), 0, g_fbH / 4);
    const bool hasSafe = (sl | st | sr | sb) != 0;
    const uint32_t safeW = static_cast<uint32_t>(std::max(64, g_fbW - sl - sr));
    const uint32_t safeH = static_cast<uint32_t>(std::max(64, g_fbH - st - sb));
    g_cmdbuf.clearColor(0, DkColorMask_RGBA, 0.0f, 0.0f, 0.0f, 1.0f);
    g_cmdbuf.setViewports(0, {{static_cast<float>(hasSafe ? sl : 0), static_cast<float>(hasSafe ? st : 0),
                               static_cast<float>(hasSafe ? safeW : static_cast<uint32_t>(g_fbW)),
                               static_cast<float>(hasSafe ? safeH : static_cast<uint32_t>(g_fbH)), 0.0f, 1.0f}});
    g_cmdbuf.setScissors(0, {{static_cast<uint32_t>(hasSafe ? sl : 0), static_cast<uint32_t>(hasSafe ? st : 0),
                              hasSafe ? safeW : static_cast<uint32_t>(g_fbW),
                              hasSafe ? safeH : static_cast<uint32_t>(g_fbH)}});

    dk::ColorState cs;
    g_cmdbuf.bindColorState(cs);
    g_cmdbuf.bindShaders(DkStageFlag_GraphicsMask, {&g_quadVsh, &g_rgbaFsh});
    bindCommonQuadPipelineLocked();

    g_cmdbuf.bindSamplerDescriptorSet(g_dataGpu + kSamplerOff, 1);
    g_cmdbuf.bindImageDescriptorSet(g_dataGpu + kImageOff, kNumImages);
    g_cmdbuf.barrier(DkBarrier_None, DkInvalidateFlags_Image | DkInvalidateFlags_Descriptors);

    g_cmdbuf.bindTextures(DkStage_Fragment, 0, {dkMakeTextureHandle(kImgUi, 0)});
    g_cmdbuf.bindUniformBuffer(DkStage_Fragment, 0, g_dataGpu + kRgbaUboOff, 256);
    g_cmdbuf.bindVtxBuffer(0, g_dataGpu + kVtxOff, sizeof(kFullQuad));
    g_cmdbuf.draw(DkPrimitive_Quads, 4, 1, 0, 0);

    finishFrameLocked(slot, w, h);
}

bool ensureNvTegraLayoutsLocked(AVFrame* frame, bool isLinear) {
    const uint32_t yw = std::max<uint32_t>(static_cast<uint32_t>(frame->linesize[0]), static_cast<uint32_t>(frame->width));
    const uint32_t yh = alignUp(static_cast<uint32_t>(frame->height), 32u);
    const uint32_t cw = std::max<uint32_t>(static_cast<uint32_t>(frame->linesize[1]) / 2u, static_cast<uint32_t>(frame->width) / 2u);
    const uint32_t ch = alignUp(static_cast<uint32_t>(frame->height + 1) / 2u, 16u);
    if (frame->width == g_nvFrameW && frame->height == g_nvFrameH &&
        yw == g_nvLumaW && yh == g_nvLumaH && cw == g_nvChromaW && ch == g_nvChromaH &&
        isLinear == g_nvLinear) {
        return true;
    }
    clearNvMappingsLocked();
    g_nvFrameW = frame->width;
    g_nvFrameH = frame->height;
    g_nvLumaW = yw;
    g_nvLumaH = yh;
    g_nvChromaW = cw;
    g_nvChromaH = ch;
    g_nvLinear = isLinear;

    const uint32_t flags = DkImageFlags_UsageLoadStore | DkImageFlags_Usage2DEngine | DkImageFlags_UsageVideo |
                           (isLinear ? DkImageFlags_PitchLinear : DkImageFlags_CustomTileSize);
    dk::ImageLayoutMaker lumaMaker{g_dev};
    lumaMaker.setFlags(flags).setFormat(DkImageFormat_R8_Unorm).setDimensions(g_nvLumaW, g_nvLumaH);
    dk::ImageLayoutMaker chromaMaker{g_dev};
    chromaMaker.setFlags(flags).setFormat(DkImageFormat_RG8_Unorm).setDimensions(g_nvChromaW, g_nvChromaH);
    if (isLinear) {
        lumaMaker.setPitchStride(static_cast<uint32_t>(frame->linesize[0]));
        chromaMaker.setPitchStride(static_cast<uint32_t>(frame->linesize[1]));
    } else {
        lumaMaker.setTileSize(DkTileSize_TwoGobs);
        chromaMaker.setTileSize(DkTileSize_TwoGobs);
    }
    lumaMaker.initialize(g_nvLumaLayout);
    chromaMaker.initialize(g_nvChromaLayout);
    XC_LOGI("switch display: deko3d NVTEGRA layouts %s vis=%dx%d luma=%ux%u chroma=%ux%u",
            isLinear ? "pitch" : "block", g_nvFrameW, g_nvFrameH,
            g_nvLumaW, g_nvLumaH, g_nvChromaW, g_nvChromaH);
    return true;
}

NvTegraMapping* mapNvTegraFrameLocked(AVFrame* frame, void* base, uint32_t handle, uint32_t size) {
    const uintptr_t baseAddr = reinterpret_cast<uintptr_t>(base);
    const uintptr_t yAddr = reinterpret_cast<uintptr_t>(frame->data[0]);
    const uintptr_t uvAddr = reinterpret_cast<uintptr_t>(frame->data[1]);
    if (yAddr < baseAddr || uvAddr <= yAddr || uvAddr >= baseAddr + size) {
        XC_LOGW("switch display: NVTEGRA planes outside backing map");
        return nullptr;
    }
    const uint32_t yOff = static_cast<uint32_t>(yAddr - baseAddr);
    const uint32_t uvOff = static_cast<uint32_t>(uvAddr - baseAddr);
    for (auto& m : g_nvMappings) {
        if (m.handle == handle && m.cpuAddr == base && m.size == size &&
            m.lumaOff == yOff && m.chromaOff == uvOff) {
            return &m;
        }
    }
    NvTegraMapping m;
    m.handle = handle;
    m.cpuAddr = base;
    m.size = size;
    m.lumaOff = yOff;
    m.chromaOff = uvOff;
    m.mem = dk::MemBlockMaker{g_dev, size}
                .setFlags(DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached | DkMemBlockFlags_Image)
                .setStorage(base)
                .create();
    if (!m.mem) {
        XC_LOGE("switch display: deko3d import NVTEGRA memblock failed (size=%u)", size);
        return nullptr;
    }
    m.luma.initialize(g_nvLumaLayout, m.mem, yOff);
    m.chroma.initialize(g_nvChromaLayout, m.mem, uvOff);
    m.lumaDesc.initialize(m.luma);
    m.chromaDesc.initialize(m.chroma);
    g_nvMappings.push_back(std::move(m));
    XC_LOGI("switch display: mapped NVTEGRA surface handle=%u size=%u yOff=%u uvOff=%u (total=%zu)",
            handle, size, yOff, uvOff, g_nvMappings.size());
    return &g_nvMappings.back();
}

void drawVideoQuadLocked(int vidW, int vidH, const VideoParams& vp,
                         const DkImageDescriptor* d0,
                         const DkImageDescriptor* d1,
                         const DkImageDescriptor* d2) {
    Vertex vidQuad[4];
    computeVideoQuadLocked(vidW, vidH, vidQuad);
    std::memcpy(static_cast<uint8_t*>(g_dataCpu) + kVideoUboOff, &vp, sizeof(vp));
    std::memcpy(static_cast<uint8_t*>(g_dataCpu) + kVideoVtxOff, vidQuad, sizeof(vidQuad));

    if (g_overlayActive.active && g_ovTexValid) {
        RgbaParams op{};
        op.uvScale[0] = 1.0f;
        op.uvScale[1] = 1.0f;
        op.uvScale[2] = static_cast<float>(g_overlayActive.opacity) / 255.0f;
        op.uvScale[3] = 0.0f;
        Vertex ovQuad[4];
        computeOverlayQuad(g_overlayActive, ovQuad);
        std::memcpy(static_cast<uint8_t*>(g_dataCpu) + kOvUboOff, &op, sizeof(op));
        std::memcpy(static_cast<uint8_t*>(g_dataCpu) + kOvVtxOff, ovQuad, sizeof(ovQuad));
    }

    const int slot = g_queue.acquireImage(g_swapchain);
    g_cmdbuf.clear();
    g_cmdbuf.addMemory(g_cmdMem, 0, kCmdSize);

    g_cmdbuf.pushData(g_dataGpu + kSamplerOff, &g_samplerDesc, sizeof(DkSamplerDescriptor));
    g_cmdbuf.pushData(g_dataGpu + kImageOff + kImgVideo0 * sizeof(DkImageDescriptor), d0, sizeof(DkImageDescriptor));
    g_cmdbuf.pushData(g_dataGpu + kImageOff + kImgVideo1 * sizeof(DkImageDescriptor), d1, sizeof(DkImageDescriptor));
    g_cmdbuf.pushData(g_dataGpu + kImageOff + kImgVideo2 * sizeof(DkImageDescriptor), d2 ? d2 : d1, sizeof(DkImageDescriptor));
    if (g_overlayActive.active && g_ovTexValid) {
        g_cmdbuf.pushData(g_dataGpu + kImageOff + kImgOv * sizeof(DkImageDescriptor),
                          &g_ovTex.desc, sizeof(DkImageDescriptor));
    }

    dk::ImageView view{g_fbs[slot]};
    g_cmdbuf.bindRenderTargets({&view});
    g_cmdbuf.setViewports(0, {{0.0f, 0.0f, static_cast<float>(g_fbW), static_cast<float>(g_fbH), 0.0f, 1.0f}});
    g_cmdbuf.setScissors(0, {{0, 0, static_cast<uint32_t>(g_fbW), static_cast<uint32_t>(g_fbH)}});
    g_cmdbuf.clearColor(0, DkColorMask_RGBA, 0.0f, 0.0f, 0.0f, 1.0f);

    dk::ColorState cs;
    g_cmdbuf.bindColorState(cs);
    g_cmdbuf.bindShaders(DkStageFlag_GraphicsMask, {&g_quadVsh, &g_videoFsh});
    bindCommonQuadPipelineLocked();

    g_cmdbuf.bindSamplerDescriptorSet(g_dataGpu + kSamplerOff, 1);
    g_cmdbuf.bindImageDescriptorSet(g_dataGpu + kImageOff, kNumImages);
    g_cmdbuf.barrier(DkBarrier_None, DkInvalidateFlags_Image | DkInvalidateFlags_Descriptors);

    g_cmdbuf.bindTextures(DkStage_Fragment, 0, {
        dkMakeTextureHandle(kImgVideo0, 0),
        dkMakeTextureHandle(kImgVideo1, 0),
        dkMakeTextureHandle(kImgVideo2, 0),
    });
    g_cmdbuf.bindUniformBuffer(DkStage_Fragment, 0, g_dataGpu + kVideoUboOff, 256);
    g_cmdbuf.bindVtxBuffer(0, g_dataGpu + kVideoVtxOff, sizeof(vidQuad));
    g_cmdbuf.draw(DkPrimitive_Quads, 4, 1, 0, 0);

    drawOverlayPassLocked(&g_ovTex.desc);
    finishFrameLocked(slot, vidW, vidH);
}

void presentNvTegraLocked(AVFrame* frame) {
    if (!frame || frame->format != AV_PIX_FMT_NVTEGRA || !g_dkReady) return;
    maybeRebuildSwapchainLocked();
    if (!g_swapchain) return;

    AVNVTegraMap* map = av_nvtegra_frame_get_fbuf_map(frame);
    if (!map) return;
    void* base = av_nvtegra_map_get_addr(map);
    const uint32_t handle = av_nvtegra_map_get_handle(map);
    const uint32_t size = av_nvtegra_map_get_size(map);
    if (!base || !size) return;

    if (!g_loggedNvTegraSurface) {
        g_loggedNvTegraSurface = true;
        XC_LOGI("switch display: NVTEGRA surface layout=%s vis=%dx%d linesize=[%d,%d] size=%u",
                map->is_linear ? "pitch-linear" : "block-linear",
                frame->width, frame->height, frame->linesize[0], frame->linesize[1], size);
    }

    if (!ensureNvTegraLayoutsLocked(frame, map->is_linear)) return;
    NvTegraMapping* m = mapNvTegraFrameLocked(frame, base, handle, size);
    if (!m) return;

    // NVTEGRA frames frequently mislabel limited range as JPEG; match Green-NX.
    const bool full = false;
    VideoParams vp{};
    fillColorParams(vp, frame->colorspace, full, 0.0f);
    const float uScale = g_nvLumaW ? (static_cast<float>(frame->width) / static_cast<float>(g_nvLumaW)) : 1.0f;
    const float vScale = g_nvLumaH ? (static_cast<float>(frame->height) / static_cast<float>(g_nvLumaH)) : 1.0f;
    const float cuScale = g_nvChromaW ? (static_cast<float>(frame->width / 2) / static_cast<float>(g_nvChromaW)) : 1.0f;
    const float cvScale = g_nvChromaH ? (static_cast<float>(frame->height / 2) / static_cast<float>(g_nvChromaH)) : 1.0f;
    vp.uvRect[0] = 0.0f;
    vp.uvRect[1] = 0.0f;
    vp.uvRect[2] = uScale;
    vp.uvRect[3] = vScale;
    fillSharpness(vp, g_nvLumaW, g_nvLumaH);
    const float cpx = g_nvChromaW ? (0.5f / static_cast<float>(g_nvChromaW)) : 0.0f;
    const float cpy = g_nvChromaH ? (0.5f / static_cast<float>(g_nvChromaH)) : 0.0f;
    vp.chromaData[0] = std::max(0.0f, cuScale - cpx);
    vp.chromaData[1] = std::max(0.0f, cvScale - cpy);
    vp.chromaData[2] = cuScale;
    vp.chromaData[3] = cvScale;

    drawVideoQuadLocked(frame->width, frame->height, vp, &m->lumaDesc, &m->chromaDesc, &m->chromaDesc);
}

void presentSwVideoLocked(const FrontFrame& f) {
    if (!g_dkReady || f.width <= 0 || f.height <= 0 || f.y.empty()) return;
    maybeRebuildSwapchainLocked();
    if (!g_swapchain) return;

    const uint32_t uw = static_cast<uint32_t>(f.width);
    const uint32_t uh = static_cast<uint32_t>(f.height);
    const uint32_t cw = std::max<uint32_t>(1u, uw / 2u);
    const uint32_t ch = std::max<uint32_t>(1u, uh / 2u);

    if (!g_vidY.ensure(g_dev, uw, uh, DkImageFormat_R8_Unorm, 1)) return;
    g_vidY.uploadRows(f.y.data(), static_cast<uint32_t>(f.strideY), uw, uh);

    VideoParams vp{};
    fillColorParams(vp, AVCOL_SPC_BT709, false,
                    f.kind == FrameKind::Yuv420 ? 1.0f : (f.isNv21 ? 2.0f : 0.0f));
    vp.uvRect[0] = 0.0f;
    vp.uvRect[1] = 0.0f;
    vp.uvRect[2] = 1.0f;
    vp.uvRect[3] = 1.0f;
    fillSharpness(vp, uw, uh);
    vp.chromaData[0] = 1.0f - (0.5f / static_cast<float>(cw));
    vp.chromaData[1] = 1.0f - (0.5f / static_cast<float>(ch));
    vp.chromaData[2] = 1.0f;
    vp.chromaData[3] = 1.0f;

    if (f.kind == FrameKind::Yuv420) {
        if (f.u.empty() || f.v.empty()) return;
        if (!g_vidU.ensure(g_dev, cw, ch, DkImageFormat_R8_Unorm, 1) ||
            !g_vidV.ensure(g_dev, cw, ch, DkImageFormat_R8_Unorm, 1)) {
            return;
        }
        g_vidU.uploadRows(f.u.data(), static_cast<uint32_t>(f.strideU), cw, ch);
        g_vidV.uploadRows(f.v.data(), static_cast<uint32_t>(f.strideV), cw, ch);
        drawVideoQuadLocked(f.width, f.height, vp, &g_vidY.desc, &g_vidU.desc, &g_vidV.desc);
    } else {
        if (f.u.empty()) return;
        if (!g_vidUv.ensure(g_dev, cw, ch, DkImageFormat_RG8_Unorm, 2)) return;
        g_vidUv.uploadRows(f.u.data(), static_cast<uint32_t>(f.strideU), cw * 2u, ch);
    drawVideoQuadLocked(f.width, f.height, vp, &g_vidY.desc, &g_vidUv.desc, &g_vidUv.desc);
    }
}

// --- Linear libnx Framebuffer + ARM64 NEON backend (Eden-safe & fallback) ---

inline uint8_t clampByte(int v) {
    return static_cast<uint8_t>(v < 0 ? 0 : (v > 255 ? 255 : v));
}

inline uint32_t yuvPixelBt709Lim(int y, int u, int v) {
    const int c = y - 16;
    const int d = u - 128;
    const int e = v - 128;
    const int y298 = 298 * c + 128;
    const uint32_t r = clampByte((y298 + 459 * e) >> 8);
    const uint32_t g = clampByte((y298 - 55 * d - 136 * e) >> 8);
    const uint32_t b = clampByte((y298 + 541 * d) >> 8);
    return 0xFF000000u | (b << 16) | (g << 8) | r;
}

inline void yuv8ToRgbaNeon(const uint8x8_t y8, const uint8x8_t u8, const uint8x8_t v8, uint32_t* dst) {
    const int16x8_t c = vsubq_s16(vreinterpretq_s16_u16(vmovl_u8(y8)), vdupq_n_s16(16));
    const int16x8_t d = vsubq_s16(vreinterpretq_s16_u16(vmovl_u8(u8)), vdupq_n_s16(128));
    const int16x8_t e = vsubq_s16(vreinterpretq_s16_u16(vmovl_u8(v8)), vdupq_n_s16(128));

    const int16x4_t cLo = vget_low_s16(c);
    const int16x4_t cHi = vget_high_s16(c);
    const int16x4_t dLo = vget_low_s16(d);
    const int16x4_t dHi = vget_high_s16(d);
    const int16x4_t eLo = vget_low_s16(e);
    const int16x4_t eHi = vget_high_s16(e);

    const int32x4_t k128 = vdupq_n_s32(128);
    const int32x4_t yLo = vaddq_s32(vmull_s16(cLo, vdup_n_s16(298)), k128);
    const int32x4_t yHi = vaddq_s32(vmull_s16(cHi, vdup_n_s16(298)), k128);

    const int32x4_t rLo = vmlal_s16(yLo, eLo, vdup_n_s16(459));
    const int32x4_t rHi = vmlal_s16(yHi, eHi, vdup_n_s16(459));
    const int32x4_t gLo = vmlsl_s16(vmlsl_s16(yLo, dLo, vdup_n_s16(55)), eLo, vdup_n_s16(136));
    const int32x4_t gHi = vmlsl_s16(vmlsl_s16(yHi, dHi, vdup_n_s16(55)), eHi, vdup_n_s16(136));
    const int32x4_t bLo = vmlal_s16(yLo, dLo, vdup_n_s16(541));
    const int32x4_t bHi = vmlal_s16(yHi, dHi, vdup_n_s16(541));

    uint8x8x4_t out;
    out.val[0] = vqmovun_s16(vcombine_s16(vshrn_n_s32(rLo, 8), vshrn_n_s32(rHi, 8)));
    out.val[1] = vqmovun_s16(vcombine_s16(vshrn_n_s32(gLo, 8), vshrn_n_s32(gHi, 8)));
    out.val[2] = vqmovun_s16(vcombine_s16(vshrn_n_s32(bLo, 8), vshrn_n_s32(bHi, 8)));
    out.val[3] = vdup_n_u8(255);
    vst4_u8(reinterpret_cast<uint8_t*>(dst), out);
}

void yuv420ToRgbaNeon1to1(const uint8_t* yPlane, const uint8_t* uPlane, const uint8_t* vPlane,
                          int strideY, int strideU, int strideV,
                          uint32_t* dst, uint32_t dstStridePx, int w, int h) {
    for (int row = 0; row < h; ++row) {
        const uint8_t* yRow = yPlane + static_cast<size_t>(row) * strideY;
        const uint8_t* uRow = uPlane + static_cast<size_t>(row >> 1) * strideU;
        const uint8_t* vRow = vPlane + static_cast<size_t>(row >> 1) * strideV;
        uint32_t* out = dst + static_cast<size_t>(row) * dstStridePx;
        int x = 0;
        for (; x + 8 <= w; x += 8) {
            const uint8x8_t y8 = vld1_u8(yRow + x);
            uint32_t u4 = 0, v4 = 0;
            std::memcpy(&u4, uRow + (x >> 1), 4);
            std::memcpy(&v4, vRow + (x >> 1), 4);
            const uint8x8_t uTmp = vreinterpret_u8_u32(vdup_n_u32(u4));
            const uint8x8_t vTmp = vreinterpret_u8_u32(vdup_n_u32(v4));
            yuv8ToRgbaNeon(y8, vzip1_u8(uTmp, uTmp), vzip1_u8(vTmp, vTmp), out + x);
        }
        for (; x < w; ++x) {
            out[x] = yuvPixelBt709Lim(yRow[x], uRow[x >> 1], vRow[x >> 1]);
        }
    }
}

void nv12ToRgbaNeon1to1(const uint8_t* yPlane, const uint8_t* uvPlane,
                        int strideY, int strideUV,
                        uint32_t* dst, uint32_t dstStridePx, int w, int h, bool isNv21) {
    for (int row = 0; row < h; ++row) {
        const uint8_t* yRow = yPlane + static_cast<size_t>(row) * strideY;
        const uint8_t* uvRow = uvPlane + static_cast<size_t>(row >> 1) * strideUV;
        uint32_t* out = dst + static_cast<size_t>(row) * dstStridePx;
        int x = 0;
        for (; x + 8 <= w; x += 8) {
            const uint8x8_t y8 = vld1_u8(yRow + x);
            const uint8x8_t uvRaw = vld1_u8(uvRow + x);
            const uint8x8_t c0 = vtrn1_u8(uvRaw, uvRaw);
            const uint8x8_t c1 = vtrn2_u8(uvRaw, uvRaw);
            yuv8ToRgbaNeon(y8, isNv21 ? c1 : c0, isNv21 ? c0 : c1, out + x);
        }
        for (; x < w; ++x) {
            const int uvIdx = (x & ~1);
            const int u = uvRow[uvIdx + (isNv21 ? 1 : 0)];
            const int v = uvRow[uvIdx + (isNv21 ? 0 : 1)];
            out[x] = yuvPixelBt709Lim(yRow[x], u, v);
        }
    }
}

void computeVideoDstRect(int srcW, int srcH, int dstW, int dstH,
                         int& outX, int& outY, int& outW, int& outH,
                         int& cropX, int& cropY, int& cropW, int& cropH) {
    outX = 0; outY = 0; outW = dstW; outH = dstH;
    cropX = 0; cropY = 0; cropW = srcW; cropH = srcH;
    const int aspectMode = g_streamAspect.load(std::memory_order_relaxed);
    if (srcW <= 0 || srcH <= 0 || dstW <= 0 || dstH <= 0 || aspectMode == 1) return;
    const float srcA = static_cast<float>(srcW) / static_cast<float>(srcH);
    const float dstA = static_cast<float>(dstW) / static_cast<float>(dstH);
    if (aspectMode == 0) {
        if (srcA > dstA * 1.01f) {
            outH = std::max(1, static_cast<int>(dstW / srcA + 0.5f));
            outY = (dstH - outH) / 2;
        } else if (srcA < dstA * 0.99f) {
            outW = std::max(1, static_cast<int>(dstH * srcA + 0.5f));
            outX = (dstW - outW) / 2;
        }
    } else if (aspectMode == 2) {
        if (srcA > dstA * 1.01f) {
            cropW = std::max(1, static_cast<int>(srcH * dstA + 0.5f));
            cropX = (srcW - cropW) / 2;
        } else if (srcA < dstA * 0.99f) {
            cropH = std::max(1, static_cast<int>(srcW / dstA + 0.5f));
            cropY = (srcH - cropH) / 2;
        }
    }
}

void clearFbRectBlack(uint32_t* dst, uint32_t dstStridePx, int dstW, int dstH,
                      int rx, int ry, int rw, int rh) {
    if (rx == 0 && ry == 0 && rw == dstW && rh == dstH) return;
    for (int y = 0; y < dstH; ++y) {
        uint32_t* row = dst + static_cast<size_t>(y) * dstStridePx;
        if (y < ry || y >= ry + rh) {
            std::memset(row, 0, static_cast<size_t>(dstW) * 4);
        } else {
            if (rx > 0) std::memset(row, 0, static_cast<size_t>(rx) * 4);
            const int rightX = rx + rw;
            if (rightX < dstW) std::memset(row + rightX, 0, static_cast<size_t>(dstW - rightX) * 4);
        }
    }
}

void yuv420ToRgbaScaled(const uint8_t* yPlane, const uint8_t* uPlane, const uint8_t* vPlane,
                        int strideY, int strideU, int strideV, int srcW, int srcH,
                        uint32_t* dst, uint32_t dstStridePx, int dstW, int dstH) {
    int rx, ry, rw, rh, cx, cy, cw, ch;
    computeVideoDstRect(srcW, srcH, dstW, dstH, rx, ry, rw, rh, cx, cy, cw, ch);
    clearFbRectBlack(dst, dstStridePx, dstW, dstH, rx, ry, rw, rh);
    std::vector<int> xMap(static_cast<size_t>(rw));
    for (int x = 0; x < rw; ++x) {
        xMap[static_cast<size_t>(x)] = cx + static_cast<int>((static_cast<int64_t>(x) * cw) / rw);
    }
    for (int y = 0; y < rh; ++y) {
        const int sy = cy + static_cast<int>((static_cast<int64_t>(y) * ch) / rh);
        const uint8_t* yRow = yPlane + static_cast<size_t>(sy) * strideY;
        const uint8_t* uRow = uPlane + static_cast<size_t>(sy >> 1) * strideU;
        const uint8_t* vRow = vPlane + static_cast<size_t>(sy >> 1) * strideV;
        uint32_t* out = dst + static_cast<size_t>(ry + y) * dstStridePx + rx;
        for (int x = 0; x < rw; ++x) {
            const int sx = xMap[static_cast<size_t>(x)];
            out[x] = yuvPixelBt709Lim(yRow[sx], uRow[sx >> 1], vRow[sx >> 1]);
        }
    }
}

void nv12ToRgbaScaled(const uint8_t* yPlane, const uint8_t* uvPlane,
                      int strideY, int strideUV, int srcW, int srcH,
                      uint32_t* dst, uint32_t dstStridePx, int dstW, int dstH, bool isNv21) {
    int rx, ry, rw, rh, cx, cy, cw, ch;
    computeVideoDstRect(srcW, srcH, dstW, dstH, rx, ry, rw, rh, cx, cy, cw, ch);
    clearFbRectBlack(dst, dstStridePx, dstW, dstH, rx, ry, rw, rh);
    std::vector<int> xMap(static_cast<size_t>(rw));
    for (int x = 0; x < rw; ++x) {
        xMap[static_cast<size_t>(x)] = cx + static_cast<int>((static_cast<int64_t>(x) * cw) / rw);
    }
    const int uOff = isNv21 ? 1 : 0;
    const int vOff = isNv21 ? 0 : 1;
    for (int y = 0; y < rh; ++y) {
        const int sy = cy + static_cast<int>((static_cast<int64_t>(y) * ch) / rh);
        const uint8_t* yRow = yPlane + static_cast<size_t>(sy) * strideY;
        const uint8_t* uvRow = uvPlane + static_cast<size_t>(sy >> 1) * strideUV;
        uint32_t* out = dst + static_cast<size_t>(ry + y) * dstStridePx + rx;
        for (int x = 0; x < rw; ++x) {
            const int sx = xMap[static_cast<size_t>(x)];
            const int uvIdx = sx & ~1;
            out[x] = yuvPixelBt709Lim(yRow[sx], uvRow[uvIdx + uOff], uvRow[uvIdx + vOff]);
        }
    }
}

void rgbaBilinearBlit(const uint32_t* src, int srcW, int srcH,
                      uint32_t* dst, uint32_t dstStridePx, int dstX, int dstY, int dstW, int dstH,
                      int fullDstW, int fullDstH, bool alphaBlend, uint8_t opacity) {
    if (!src || srcW <= 0 || srcH <= 0 || dstW <= 0 || dstH <= 0 || opacity == 0) return;
    const int xStart = std::max(0, dstX);
    const int yStart = std::max(0, dstY);
    const int xEnd = std::min(fullDstW, dstX + dstW);
    const int yEnd = std::min(fullDstH, dstY + dstH);
    if (xStart >= xEnd || yStart >= yEnd) return;

    // Fast 1:1 path.
    if (srcW == dstW && srcH == dstH) {
        for (int y = yStart; y < yEnd; ++y) {
            const uint32_t* sRow = src + static_cast<size_t>(y - dstY) * srcW;
            uint32_t* dRow = dst + static_cast<size_t>(y) * dstStridePx;
            if (!alphaBlend && opacity == 255) {
                std::memcpy(dRow + xStart, sRow + (xStart - dstX), static_cast<size_t>(xEnd - xStart) * 4);
                continue;
            }
            for (int x = xStart; x < xEnd; ++x) {
                const uint32_t sp = sRow[x - dstX];
                const uint32_t sa = (sp >> 24) & 0xFFu;
                const uint32_t a = (sa * opacity + 127u) / 255u;
                if (a == 0) continue;
                if (a == 255) {
                    dRow[x] = sp | 0xFF000000u;
                } else {
                    const uint32_t dp = dRow[x];
                    const uint32_t inv = 255u - a;
                    const uint32_t r = (((sp & 0xFFu) * a) + ((dp & 0xFFu) * inv) + 127u) / 255u;
                    const uint32_t g = ((((sp >> 8) & 0xFFu) * a) + (((dp >> 8) & 0xFFu) * inv) + 127u) / 255u;
                    const uint32_t b = ((((sp >> 16) & 0xFFu) * a) + (((dp >> 16) & 0xFFu) * inv) + 127u) / 255u;
                    dRow[x] = 0xFF000000u | (b << 16) | (g << 8) | r;
                }
            }
        }
        return;
    }

    // Crisp 2x2 bilinear scaling path (16.16 fixed point).
    const int64_t xStep = (static_cast<int64_t>(srcW) << 16) / dstW;
    const int64_t yStep = (static_cast<int64_t>(srcH) << 16) / dstH;
    for (int y = yStart; y < yEnd; ++y) {
        const int64_t syFx = static_cast<int64_t>(y - dstY) * yStep;
        const int sy0 = std::clamp<int>(static_cast<int>(syFx >> 16), 0, srcH - 1);
        const int sy1 = std::min(sy0 + 1, srcH - 1);
        const uint32_t fy = static_cast<uint32_t>((syFx >> 8) & 0xFFu);
        const uint32_t iy = 256u - fy;
        const uint32_t* sRow0 = src + static_cast<size_t>(sy0) * srcW;
        const uint32_t* sRow1 = src + static_cast<size_t>(sy1) * srcW;
        uint32_t* dRow = dst + static_cast<size_t>(y) * dstStridePx;
        for (int x = xStart; x < xEnd; ++x) {
            const int64_t sxFx = static_cast<int64_t>(x - dstX) * xStep;
            const int sx0 = std::clamp<int>(static_cast<int>(sxFx >> 16), 0, srcW - 1);
            const int sx1 = std::min(sx0 + 1, srcW - 1);
            const uint32_t fx = static_cast<uint32_t>((sxFx >> 8) & 0xFFu);
            const uint32_t ix = 256u - fx;

            const uint32_t p00 = sRow0[sx0], p10 = sRow0[sx1];
            const uint32_t p01 = sRow1[sx0], p11 = sRow1[sx1];
            const uint32_t w00 = ix * iy, w10 = fx * iy, w01 = ix * fy, w11 = fx * fy;
            const uint32_t sr = ((p00 & 0xFFu) * w00 + (p10 & 0xFFu) * w10 + (p01 & 0xFFu) * w01 + (p11 & 0xFFu) * w11) >> 16;
            const uint32_t sg = (((p00 >> 8) & 0xFFu) * w00 + ((p10 >> 8) & 0xFFu) * w10 + ((p01 >> 8) & 0xFFu) * w01 + ((p11 >> 8) & 0xFFu) * w11) >> 16;
            const uint32_t sb = (((p00 >> 16) & 0xFFu) * w00 + ((p10 >> 16) & 0xFFu) * w10 + ((p01 >> 16) & 0xFFu) * w01 + ((p11 >> 16) & 0xFFu) * w11) >> 16;
            if (!alphaBlend && opacity == 255) {
                dRow[x] = 0xFF000000u | (sb << 16) | (sg << 8) | sr;
            } else {
                const uint32_t sa = (((p00 >> 24) & 0xFFu) * w00 + ((p10 >> 24) & 0xFFu) * w10 + ((p01 >> 24) & 0xFFu) * w01 + ((p11 >> 24) & 0xFFu) * w11) >> 16;
                const uint32_t a = (sa * opacity + 127u) / 255u;
                if (a == 0) continue;
                if (a == 255) {
                    dRow[x] = 0xFF000000u | (sb << 16) | (sg << 8) | sr;
                } else {
                    const uint32_t dp = dRow[x];
                    const uint32_t inv = 255u - a;
                    const uint32_t r = (sr * a + (dp & 0xFFu) * inv + 127u) / 255u;
                    const uint32_t g = (sg * a + ((dp >> 8) & 0xFFu) * inv + 127u) / 255u;
                    const uint32_t b = (sb * a + ((dp >> 16) & 0xFFu) * inv + 127u) / 255u;
                    dRow[x] = 0xFF000000u | (b << 16) | (g << 8) | r;
                }
            }
        }
    }
}

void setCropLocked(int w, int h) {
    w = std::clamp(w, 1, static_cast<int>(kWidth));
    h = std::clamp(h, 1, static_cast<int>(kHeight));
    if (w != g_cropW || h != g_cropH) {
        g_cropW = w;
        g_cropH = h;
        nwindowSetCrop(g_win, 0, 0, w, h);
    }
}

void blendOverlayFbLocked(uint32_t* dst, uint32_t dstStridePx, int dstW, int dstH) {
    if (!g_overlayActive.active || g_overlayActive.opacity == 0 ||
        g_overlayActive.w <= 0 || g_overlayActive.h <= 0 || g_overlayActive.pixels.empty()) {
        return;
    }
    const int ox = static_cast<int>((static_cast<int64_t>(g_overlayActive.x) * dstW) / kWidth);
    const int oy = static_cast<int>((static_cast<int64_t>(g_overlayActive.y) * dstH) / kHeight);
    const int ow = std::max(1, static_cast<int>((static_cast<int64_t>(g_overlayActive.w) * dstW + kWidth / 2) / kWidth));
    const int oh = std::max(1, static_cast<int>((static_cast<int64_t>(g_overlayActive.h) * dstH + kHeight / 2) / kHeight));
    rgbaBilinearBlit(g_overlayActive.pixels.data(), g_overlayActive.w, g_overlayActive.h,
                     dst, dstStridePx, ox, oy, ow, oh, dstW, dstH, true, g_overlayActive.opacity);
}

bool initFramebufferLocked() {
    Result rc = nwindowSetDimensions(g_win, kWidth, kHeight);
    if (R_FAILED(rc)) {
        XC_LOGW("switch display: nwindowSetDimensions returned 0x%x", rc);
    }
    rc = framebufferCreate(&g_fb, g_win, kWidth, kHeight, PIXEL_FORMAT_RGBA_8888, kFbNum);
    if (R_FAILED(rc)) {
        XC_LOGE("switch display: framebufferCreate failed (0x%x)", rc);
        return false;
    }
    rc = framebufferMakeLinear(&g_fb);
    if (R_FAILED(rc)) {
        XC_LOGE("switch display: framebufferMakeLinear failed (0x%x)", rc);
        framebufferClose(&g_fb);
        return false;
    }
    g_fbMode = appletGetOperationMode();
    refreshPhysicalSizeLocked();
    g_cropW = -1;
    g_cropH = -1;
    setCropLocked(g_physW, g_physH);

    u32 stride = 0;
    uint32_t* dst = reinterpret_cast<uint32_t*>(framebufferBegin(&g_fb, &stride));
    if (dst) {
        const uint32_t stridePx = stride / 4;
        for (int y = 0; y < g_physH; ++y) {
            uint32_t* row = dst + static_cast<size_t>(y) * stridePx;
            for (int x = 0; x < g_physW; ++x) row[x] = 0xFF170D08u;
        }
        framebufferEnd(&g_fb);
    }
    g_loggedFirstFrame = false;
    g_fbReady = true;
    g_useDeko3d.store(false, std::memory_order_release);
    XC_LOGI("switch display: Framebuffer+NEON initialized (%dx%d %s, %u fb)",
            g_physW, g_physH, g_fbMode == AppletOperationMode_Console ? "docked" : "handheld", kFbNum);
    return true;
}

void presentRgbaFbLocked(const uint32_t* pixels, int w, int h) {
    if (!pixels || w <= 0 || h <= 0 || !g_fbReady) return;
    refreshPhysicalSizeLocked();
    const bool directCopy = (w <= static_cast<int>(kWidth) && h <= static_cast<int>(kHeight));
    const int dstW = directCopy ? w : static_cast<int>(kWidth);
    const int dstH = directCopy ? h : static_cast<int>(kHeight);
    setCropLocked(dstW, dstH);

    u32 stride = 0;
    uint32_t* dst = reinterpret_cast<uint32_t*>(framebufferBegin(&g_fb, &stride));
    if (!dst) return;
    const uint32_t dstStridePx = stride / 4;
    const int physW = std::max(1, g_physW);
    const int physH = std::max(1, g_physH);
    const int sl = std::clamp((g_safeL.load(std::memory_order_relaxed) * dstW) / physW, 0, dstW / 4);
    const int st = std::clamp((g_safeT.load(std::memory_order_relaxed) * dstH) / physH, 0, dstH / 4);
    const int sr = std::clamp((g_safeR.load(std::memory_order_relaxed) * dstW) / physW, 0, dstW / 4);
    const int sb = std::clamp((g_safeB.load(std::memory_order_relaxed) * dstH) / physH, 0, dstH / 4);
    if ((sl | st | sr | sb) != 0) {
        const int safeW = std::max(64, dstW - sl - sr);
        const int safeH = std::max(64, dstH - st - sb);
        for (int row = 0; row < dstH; ++row) {
            uint32_t* r = dst + static_cast<size_t>(row) * dstStridePx;
            std::fill(r, r + dstW, 0xFF000000u);
        }
        rgbaBilinearBlit(pixels, w, h, dst, dstStridePx, sl, st, safeW, safeH, dstW, dstH, false, 255);
    } else if (directCopy) {
        const size_t copyBytes = static_cast<size_t>(w) * 4;
        for (int row = 0; row < h; ++row) {
            std::memcpy(dst + static_cast<size_t>(row) * dstStridePx,
                        pixels + static_cast<size_t>(row) * w, copyBytes);
        }
    } else {
        rgbaBilinearBlit(pixels, w, h, dst, dstStridePx, 0, 0, dstW, dstH, dstW, dstH, false, 255);
    }
    framebufferEnd(&g_fb);
    if (!g_loggedFirstFrame) {
        g_loggedFirstFrame = true;
        XC_LOGI("switch display: Framebuffer+NEON presented first UI frame (%dx%d -> %dx%d)",
                w, h, dstW, dstH);
    }
}

void presentVideoFbLocked(const FrontFrame& f) {
    if (!g_fbReady || f.width <= 0 || f.height <= 0 || f.y.empty()) return;
    refreshPhysicalSizeLocked();
    const bool hasOv = g_overlayActive.active && g_overlayActive.opacity > 0 &&
                       g_overlayActive.w > 0 && g_overlayActive.h > 0 && !g_overlayActive.pixels.empty();
    int dstW = f.width;
    int dstH = f.height;
    if (hasOv || f.width > static_cast<int>(kWidth) || f.height > static_cast<int>(kHeight) ||
        g_streamAspect.load(std::memory_order_relaxed) == 2) {
        dstW = std::min(g_physW, static_cast<int>(kWidth));
        dstH = std::min(g_physH, static_cast<int>(kHeight));
    }
    setCropLocked(dstW, dstH);

    u32 stride = 0;
    uint32_t* dst = reinterpret_cast<uint32_t*>(framebufferBegin(&g_fb, &stride));
    if (!dst) return;
    const uint32_t dstStridePx = stride / 4;
    if (f.kind == FrameKind::Yuv420 && !f.u.empty() && !f.v.empty()) {
        if (f.width == dstW && f.height == dstH && g_streamAspect.load(std::memory_order_relaxed) != 2) {
            yuv420ToRgbaNeon1to1(f.y.data(), f.u.data(), f.v.data(),
                                 f.strideY, f.strideU, f.strideV,
                                 dst, dstStridePx, dstW, dstH);
        } else {
            yuv420ToRgbaScaled(f.y.data(), f.u.data(), f.v.data(),
                               f.strideY, f.strideU, f.strideV, f.width, f.height,
                               dst, dstStridePx, dstW, dstH);
        }
    } else if (f.kind == FrameKind::Nv12 && !f.u.empty()) {
        if (f.width == dstW && f.height == dstH && g_streamAspect.load(std::memory_order_relaxed) != 2) {
            nv12ToRgbaNeon1to1(f.y.data(), f.u.data(), f.strideY, f.strideU,
                               dst, dstStridePx, dstW, dstH, f.isNv21);
        } else {
            nv12ToRgbaScaled(f.y.data(), f.u.data(), f.strideY, f.strideU, f.width, f.height,
                             dst, dstStridePx, dstW, dstH, f.isNv21);
        }
    }
    if (hasOv) blendOverlayFbLocked(dst, dstStridePx, dstW, dstH);
    framebufferEnd(&g_fb);
    if (!g_loggedFirstFrame) {
        g_loggedFirstFrame = true;
        XC_LOGI("switch display: Framebuffer+NEON presented first video frame (%s %dx%d -> %dx%d)",
                f.kind == FrameKind::Nv12 ? (f.isNv21 ? "NV21" : "NV12") : "YUV420P",
                f.width, f.height, dstW, dstH);
    }
}

bool initDeko3dLocked() {
    g_dev = dk::DeviceMaker{}.create();
    if (!g_dev) {
        XC_LOGE("switch display: dk::DeviceMaker failed");
        return false;
    }
    g_queue = dk::QueueMaker{g_dev}.setFlags(DkQueueFlags_Graphics).create();
    g_cmdbuf = dk::CmdBufMaker{g_dev}.create();

    g_fbMode = appletGetOperationMode();
    refreshPhysicalSizeLocked();
    g_fbW = g_physW;
    g_fbH = g_physH;
    if (!createSwapchainLocked()) return false;

    g_cmdMem = dk::MemBlockMaker{g_dev, kCmdSize}
                   .setFlags(DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached)
                   .create();
    g_dataMem = dk::MemBlockMaker{g_dev, kDataSize}
                    .setFlags(DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached)
                    .create();
    g_codeMem = dk::MemBlockMaker{g_dev, kCodeSize}
                    .setFlags(DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached | DkMemBlockFlags_Code)
                    .create();
    if (!g_cmdMem || !g_dataMem || !g_codeMem) {
        XC_LOGE("switch display: deko3d memblock allocation failed");
        destroySwapchainLocked();
        return false;
    }
    g_dataCpu = g_dataMem.getCpuAddr();
    g_dataGpu = g_dataMem.getGpuAddr();

    if (!loadShaderLocked(g_quadVsh, "romfs:/shaders/quad_vsh.dksh", 0x00000u) ||
        !loadShaderLocked(g_videoFsh, "romfs:/shaders/video_fsh.dksh", 0x08000u) ||
        !loadShaderLocked(g_rgbaFsh, "romfs:/shaders/rgba_fsh.dksh", 0x10000u)) {
        destroySwapchainLocked();
        return false;
    }

    std::memcpy(static_cast<uint8_t*>(g_dataCpu) + kVtxOff, kFullQuad, sizeof(kFullQuad));

    dk::Sampler sampler;
    sampler.setFilter(DkFilter_Linear, DkFilter_Linear);
    sampler.setWrapMode(DkWrapMode_ClampToEdge, DkWrapMode_ClampToEdge, DkWrapMode_ClampToEdge);
    g_samplerDesc.initialize(sampler);

    g_loggedFirstFrame = false;
    g_loggedNvTegraSurface = false;
    g_dkReady = true;
    g_useDeko3d.store(true, std::memory_order_release);

    // Clear initial swapchain frame to dark slate.
    const int slot = g_queue.acquireImage(g_swapchain);
    g_cmdbuf.clear();
    g_cmdbuf.addMemory(g_cmdMem, 0, kCmdSize);
    dk::ImageView view{g_fbs[slot]};
    g_cmdbuf.bindRenderTargets({&view});
    const int sl = std::clamp(g_safeL.load(std::memory_order_relaxed), 0, g_fbW / 4);
    const int st = std::clamp(g_safeT.load(std::memory_order_relaxed), 0, g_fbH / 4);
    const int sr = std::clamp(g_safeR.load(std::memory_order_relaxed), 0, g_fbW / 4);
    const int sb = std::clamp(g_safeB.load(std::memory_order_relaxed), 0, g_fbH / 4);
    const bool hasSafe = (sl | st | sr | sb) != 0;
    const uint32_t safeW = static_cast<uint32_t>(std::max(64, g_fbW - sl - sr));
    const uint32_t safeH = static_cast<uint32_t>(std::max(64, g_fbH - st - sb));
    g_cmdbuf.clearColor(0, DkColorMask_RGBA, 0.0f, 0.0f, 0.0f, 1.0f);
    g_cmdbuf.setViewports(0, {{static_cast<float>(hasSafe ? sl : 0), static_cast<float>(hasSafe ? st : 0),
                               static_cast<float>(hasSafe ? safeW : static_cast<uint32_t>(g_fbW)),
                               static_cast<float>(hasSafe ? safeH : static_cast<uint32_t>(g_fbH)), 0.0f, 1.0f}});
    g_cmdbuf.setScissors(0, {{static_cast<uint32_t>(hasSafe ? sl : 0), static_cast<uint32_t>(hasSafe ? st : 0),
                              hasSafe ? safeW : static_cast<uint32_t>(g_fbW),
                              hasSafe ? safeH : static_cast<uint32_t>(g_fbH)}});
    g_queue.submitCommands(g_cmdbuf.finishList());
    g_queue.presentImage(g_swapchain, slot);
    g_queue.waitIdle();
    return true;
}

}  // namespace

// Zero-copy hand-off called by src/media/decoder.cpp on Switch when FFmpeg
// outputs an AV_PIX_FMT_NVTEGRA hardware frame. Only active when deko3d is on;
// otherwise returns false so decoder.cpp transfers to NV12 for Framebuffer+NEON.
bool switchUseDeko3d() {
    return g_useDeko3d.load(std::memory_order_acquire);
}

bool stageSwitchNvTegraFrame(void* avFrame) {
    if (!g_useDeko3d.load(std::memory_order_acquire) || !avFrame) return false;
    auto* src = static_cast<AVFrame*>(avFrame);
    if (src->format != AV_PIX_FMT_NVTEGRA) return false;
    AVFrame* ref = av_frame_alloc();
    if (!ref) return false;
    if (av_frame_ref(ref, src) != 0) {
        av_frame_free(&ref);
        return false;
    }
    std::lock_guard<std::recursive_mutex> fl(g_frameMutex);
    if (g_stagedNvTegra) av_frame_free(&g_stagedNvTegra);
    g_stagedNvTegra = ref;
    return true;
}

std::recursive_mutex& frameMutex() { return g_frameMutex; }

bool init(bool preferGpu) {
    std::lock_guard<std::mutex> pl(g_fbMutex);
    if (g_dkReady || g_fbReady) return true;
    g_mainThreadId = std::this_thread::get_id();
    g_win = nwindowGetDefault();
    if (!g_win) {
        XC_LOGE("switch display: nwindowGetDefault() returned null");
        return false;
    }

    if (preferGpu) {
        if (initDeko3dLocked()) return true;
        XC_LOGW("switch display: deko3d init failed, falling back to Framebuffer+NEON");
        // Clean up any partial deko3d objects before opening the linear framebuffer.
        g_swapchain = nullptr;
        g_cmdbuf = nullptr;
        g_queue = nullptr;
        g_codeMem = nullptr;
        g_cmdMem = nullptr;
        g_dataMem = nullptr;
        g_fbMem = nullptr;
        g_dev = nullptr;
        g_dataCpu = nullptr;
        g_dataGpu = 0;
        g_dkReady = false;
        g_useDeko3d.store(false, std::memory_order_release);
    }
    return initFramebufferLocked();
}

void shutdown() {
    {
        std::lock_guard<std::recursive_mutex> fl(g_frameMutex);
        std::lock_guard<std::mutex> sl(g_swapMutex);
        g_back.clearBuffers();
        g_pending.clearBuffers();
        if (g_stagedNvTegra) av_frame_free(&g_stagedNvTegra);
        g_hasPending = false;
    }
    std::lock_guard<std::mutex> pl(g_fbMutex);
    g_useDeko3d.store(false, std::memory_order_release);
    if (g_dkReady) {
        if (g_dev && g_queue) g_queue.waitIdle();
        g_presenting.clearBuffers();
        clearNvMappingsLocked();
        g_uiTex.reset();
        g_ovTex.reset();
        g_vidY.reset();
        g_vidU.reset();
        g_vidV.reset();
        g_vidUv.reset();
        g_ovTexValid = false;
        g_swapchain = nullptr;
        g_cmdbuf = nullptr;
        g_queue = nullptr;
        g_codeMem = nullptr;
        g_cmdMem = nullptr;
        g_dataMem = nullptr;
        g_fbMem = nullptr;
        g_dev = nullptr;
        g_dataCpu = nullptr;
        g_dataGpu = 0;
        g_dkReady = false;
    }
    if (g_fbReady) {
        g_presenting.clearBuffers();
        framebufferClose(&g_fb);
        g_fbReady = false;
    }
    g_win = nullptr;
}

void drawRgba(const uint32_t* pixels, int w, int h) {
    if (!pixels || w <= 0 || h <= 0) return;
    std::lock_guard<std::recursive_mutex> lock(g_frameMutex);
    if (std::this_thread::get_id() == g_mainThreadId) {
        g_directRgba = pixels;
        g_directW = w;
        g_directH = h;
        g_back.kind = FrameKind::None;
        g_back.releaseNvFrame();
        return;
    }
    g_directRgba = nullptr;
    g_back.releaseNvFrame();
    g_back.kind = FrameKind::Rgba;
    g_back.width = w;
    g_back.height = h;
    const size_t n = static_cast<size_t>(w) * static_cast<size_t>(h);
    g_back.rgba.assign(pixels, pixels + n);
}

bool drawYuv420(const uint8_t* y, const uint8_t* u, const uint8_t* v,
                int strideY, int strideU, int strideV, int width, int height, bool) {
    if (!y || !u || !v || width <= 0 || height <= 0 || strideY < width) return false;
    std::lock_guard<std::recursive_mutex> lock(g_frameMutex);
    const int cw = width / 2;
    const int ch = height / 2;
    g_back.releaseNvFrame();
    g_back.kind = FrameKind::Yuv420;
    g_back.width = width;
    g_back.height = height;
    g_back.strideY = width;
    g_back.strideU = cw;
    g_back.strideV = cw;
    g_back.y.resize(static_cast<size_t>(width) * height);
    g_back.u.resize(static_cast<size_t>(cw) * ch);
    g_back.v.resize(static_cast<size_t>(cw) * ch);
    for (int row = 0; row < height; ++row) {
        std::memcpy(g_back.y.data() + static_cast<size_t>(row) * width,
                    y + static_cast<size_t>(row) * strideY, static_cast<size_t>(width));
    }
    for (int row = 0; row < ch; ++row) {
        std::memcpy(g_back.u.data() + static_cast<size_t>(row) * cw,
                    u + static_cast<size_t>(row) * strideU, static_cast<size_t>(cw));
        std::memcpy(g_back.v.data() + static_cast<size_t>(row) * cw,
                    v + static_cast<size_t>(row) * strideV, static_cast<size_t>(cw));
    }
    return true;
}

bool drawNv12(const uint8_t* y, const uint8_t* uv, int strideY, int strideUV,
              int width, int height, bool, bool isNv21) {
    if (!y || !uv || width <= 0 || height <= 0 || strideY < width || strideUV < width) return false;
    std::lock_guard<std::recursive_mutex> lock(g_frameMutex);
    const int ch = height / 2;
    g_back.releaseNvFrame();
    g_back.kind = FrameKind::Nv12;
    g_back.isNv21 = isNv21;
    g_back.width = width;
    g_back.height = height;
    g_back.strideY = width;
    g_back.strideU = width;
    g_back.strideV = 0;
    g_back.y.resize(static_cast<size_t>(width) * height);
    g_back.u.resize(static_cast<size_t>(width) * ch);
    g_back.v.clear();
    for (int row = 0; row < height; ++row) {
        std::memcpy(g_back.y.data() + static_cast<size_t>(row) * width,
                    y + static_cast<size_t>(row) * strideY, static_cast<size_t>(width));
    }
    for (int row = 0; row < ch; ++row) {
        std::memcpy(g_back.u.data() + static_cast<size_t>(row) * width,
                    uv + static_cast<size_t>(row) * strideUV, static_cast<size_t>(width));
    }
    return true;
}

bool drawDirectVideo(int width, int height) {
    if (width <= 0 || height <= 0) return false;
    std::lock_guard<std::recursive_mutex> lock(g_frameMutex);
    if (!g_stagedNvTegra) return false;
    g_back.releaseNvFrame();
    g_back.nvtegraFrame = g_stagedNvTegra;
    g_stagedNvTegra = nullptr;
    g_back.kind = FrameKind::DirectVideo;
    g_back.width = width;
    g_back.height = height;
    return true;
}

bool videoSlots(size_t, uint8_t* out[2]) {
    out[0] = out[1] = nullptr;
    return false;
}
void waitVideoSlot(const uint8_t*) {}

void present() {
    if (std::this_thread::get_id() == g_mainThreadId) {
        const uint32_t* directPtr = nullptr;
        int directW = 0, directH = 0;
        {
            std::lock_guard<std::recursive_mutex> fl(g_frameMutex);
            if (g_directRgba) {
                directPtr = g_directRgba;
                directW = g_directW;
                directH = g_directH;
                g_directRgba = nullptr;
            }
        }
        if (directPtr) {
            {
                std::lock_guard<std::recursive_mutex> fl(g_frameMutex);
                std::lock_guard<std::mutex> sl(g_swapMutex);
                g_hasPending = false;
                g_pending.clearBuffers();
            }
            std::lock_guard<std::mutex> pl(g_fbMutex);
            g_presenting.clearBuffers();
            if (g_dkReady) presentRgbaGpuLocked(directPtr, directW, directH);
            else if (g_fbReady) presentRgbaFbLocked(directPtr, directW, directH);
            return;
        }
    }
    bool notify = false;
    {
        std::lock_guard<std::recursive_mutex> fl(g_frameMutex);
        std::lock_guard<std::mutex> sl(g_swapMutex);
        std::swap(g_pending, g_back);
        g_hasPending = true;
        notify = true;
    }
    if (notify) g_wakeCv.notify_one();
}

void pump() {
    std::lock_guard<std::mutex> pl(g_fbMutex);
    if (!g_dkReady && !g_fbReady) return;
    bool hasWork = false;
    bool ovDirty = false;
    {
        std::lock_guard<std::mutex> sl(g_swapMutex);
        if (g_hasPending || g_overlayDirty) {
            if (g_hasPending) {
                std::swap(g_presenting, g_pending);
                g_hasPending = false;
            }
            if (g_overlayDirty) {
                g_overlayActive = g_overlayStaging;
                g_overlayDirty = false;
                ovDirty = true;
            }
            hasWork = true;
        }
    }
    if (!hasWork) return;
    if (ovDirty && g_dkReady) uploadOverlayIfNeededLocked();

    if (g_presenting.kind == FrameKind::Rgba && !g_presenting.rgba.empty()) {
        if (g_dkReady) presentRgbaGpuLocked(g_presenting.rgba.data(), g_presenting.width, g_presenting.height);
        else presentRgbaFbLocked(g_presenting.rgba.data(), g_presenting.width, g_presenting.height);
        return;
    }
    if (g_presenting.kind == FrameKind::DirectVideo && g_presenting.nvtegraFrame) {
        if (g_dkReady) presentNvTegraLocked(g_presenting.nvtegraFrame);
        return;
    }
    if ((g_presenting.kind == FrameKind::Yuv420 || g_presenting.kind == FrameKind::Nv12) &&
        !g_presenting.y.empty()) {
        if (g_dkReady) presentSwVideoLocked(g_presenting);
        else presentVideoFbLocked(g_presenting);
        return;
    }
}

void idleWait(uint32_t ms) {
    if (ms == 0) return;
    std::unique_lock<std::mutex> lock(g_swapMutex);
    g_wakeCv.wait_for(lock, std::chrono::milliseconds(std::clamp<uint32_t>(ms, 1u, 16u)),
                      [] { return g_hasPending || g_overlayDirty; });
}

void setOverlay(const uint32_t* pixels, int x, int y, int w, int h, uint8_t opacity) {
    std::lock_guard<std::mutex> sl(g_swapMutex);
    if (!pixels || w <= 0 || h <= 0) {
        g_overlayStaging.active = false;
        g_overlayDirty = true;
        g_wakeCv.notify_one();
        return;
    }
    g_overlayStaging.active = true;
    g_overlayStaging.x = x;
    g_overlayStaging.y = y;
    g_overlayStaging.w = w;
    g_overlayStaging.h = h;
    g_overlayStaging.opacity = opacity;
    const size_t n = static_cast<size_t>(w) * static_cast<size_t>(h);
    g_overlayStaging.pixels.assign(pixels, pixels + n);
    g_overlayDirty = true;
    g_wakeCv.notify_one();
}

void setSharpness(int amount) { g_sharpness.store(std::clamp(amount, 0, 256), std::memory_order_relaxed); }
void setDeband(int) {}
void setUpscaler(int) {}
void setStreamAspect(int mode) { g_streamAspect.store(mode, std::memory_order_relaxed); }
void setSafeAreaInsets(int left, int top, int right, int bottom) {
    g_safeL.store(std::max(0, left), std::memory_order_relaxed);
    g_safeT.store(std::max(0, top), std::memory_order_relaxed);
    g_safeR.store(std::max(0, right), std::memory_order_relaxed);
    g_safeB.store(std::max(0, bottom), std::memory_order_relaxed);
}
void setStreamingMode(bool active) {
    g_streamingMode.store(active, std::memory_order_release);
    {
        std::lock_guard<std::recursive_mutex> fl(g_frameMutex);
        std::lock_guard<std::mutex> sl(g_swapMutex);
        g_directRgba = nullptr;
        g_hasPending = false;
        g_back.clearBuffers();
        g_pending.clearBuffers();
        if (g_stagedNvTegra) av_frame_free(&g_stagedNvTegra);
        if (!active) {
            g_overlayStaging.active = false;
            g_overlayDirty = false;
        }
    }
    {
        std::lock_guard<std::mutex> pl(g_fbMutex);
        std::lock_guard<std::mutex> sl(g_swapMutex);
        g_presenting.clearBuffers();
        clearNvMappingsLocked();
        g_loggedNvTegraSurface = false;
        if (!active) {
            g_overlayActive.active = false;
            g_overlayActive.pixels.clear();
        }
    }
}
void setUiFullFrame(bool full) { g_uiFullFrame.store(full, std::memory_order_relaxed); }
void physicalSize(int& outW, int& outH) {
    std::lock_guard<std::mutex> pl(g_fbMutex);
    refreshPhysicalSizeLocked();
    outW = g_physW;
    outH = g_physH;
}
void setRestore(bool) {}
void setLegacyPrecision(bool) {}
void setChromaGuide(bool) {}
void setOverlayRefreshAlways(bool) {}
DisplayCaps caps() {
    DisplayCaps c{};
    c.sharpen = g_useDeko3d.load(std::memory_order_relaxed);
    return c;
}
void setSwapImages(int) {}
void setLowLatencyPresent(bool) {}
void setPresentWait(bool) {}
bool setHighRefresh(bool) { return false; }
bool canSwitchRefresh() { return false; }
bool bringUpTest(int) { return false; }
uint64_t lastPresentId() { return 0; }
bool lastShown(uint64_t&, uint64_t&) { return false; }
bool readBackRgb(std::vector<uint8_t>&, int&, int&) { return false; }

}  // namespace xc::display

namespace xc::display::gpu {

void setPresentationMode(DisplayPresentationMode) {}
void setSafeAreaInsets(int left, int top, int right, int bottom) {
    g_safeL.store(std::max(0, left), std::memory_order_relaxed);
    g_safeT.store(std::max(0, top), std::memory_order_relaxed);
    g_safeR.store(std::max(0, right), std::memory_order_relaxed);
    g_safeB.store(std::max(0, bottom), std::memory_order_relaxed);
}
bool recreateSurface() { return true; }

}  // namespace xc::display::gpu

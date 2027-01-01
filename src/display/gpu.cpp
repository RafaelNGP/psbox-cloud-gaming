// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP
#include <cstdint>
#include "display/gpu.h"

#include "platform/platform.h"
#include "util/fs.h"
#include "util/log.h"

#define VK_NO_PROTOTYPES
#include <vulkan/vulkan.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <mutex>
#include <string>

#include "display/shaders/a4k_d2s.spv.h"
#include "display/shaders/a4k_r_conv0.spv.h"
#include "display/shaders/a4k_r_conv1.spv.h"
#include "display/shaders/a4k_r_conv2.spv.h"
#include "display/shaders/a4k_r_conv3.spv.h"
#include "display/shaders/a4k_s_conv0.spv.h"
#include "display/shaders/a4k_s_conv1.spv.h"
#include "display/shaders/a4k_s_conv2.spv.h"
#include "display/shaders/a4k_s_conv3.spv.h"
#include "display/shaders/easu.spv.h"
#include "display/shaders/rcas.spv.h"
#include "display/shaders/yuv2rgb.spv.h"
#include "display/shaders/nv122rgb.spv.h"
#include "display/shaders/nv212rgb.spv.h"
#include "display/shaders/nv12_direct.spv.h"

#ifdef __APPLE__
#define XC_WEAK __attribute__((weak_import))
#else
#define XC_WEAK __attribute__((weak))
#endif
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"

// RADV on the PS5 is linked in whole (no loader): its ICD entry point resolves
// the rest. Weak so the desktop build links without it and supplies SDL's
// vkGetInstanceProcAddr through Wsi instead.
extern "C" VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vk_icdGetInstanceProcAddr(VkInstance instance, const char* name)
    XC_WEAK;
// RADV with tools/ps5/patches (weak: absent from an unpatched RADV or desktop).
extern "C" int wsi_videoout_set_high_refresh(bool on) XC_WEAK;
extern "C" int wsi_videoout_set_flip_rate(int rate) XC_WEAK;

namespace xc::display::gpu {

namespace {

#define XC_VK_GLOBAL(X) X(CreateInstance) X(EnumerateInstanceExtensionProperties)

#define XC_VK_INSTANCE(X)                                                                                    \
    X(DestroyInstance) X(DestroySurfaceKHR)                                                                  \
    X(EnumeratePhysicalDevices) X(GetPhysicalDeviceProperties) X(GetPhysicalDeviceQueueFamilyProperties)     \
    X(GetPhysicalDeviceMemoryProperties) X(GetPhysicalDeviceFeatures) X(CreateDevice) X(GetDeviceProcAddr)   \
    X(EnumerateDeviceExtensionProperties)                                                                    \
    X(GetPhysicalDeviceDisplayPropertiesKHR) X(GetDisplayModePropertiesKHR) X(CreateDisplayPlaneSurfaceKHR)  \
    X(GetPhysicalDeviceSurfaceSupportKHR) X(GetPhysicalDeviceSurfaceCapabilitiesKHR)                         \
    X(GetPhysicalDeviceSurfaceFormatsKHR) X(GetPhysicalDeviceSurfacePresentModesKHR)

#define XC_VK_DEVICE(X)                                                                                      \
    X(DestroyDevice) X(GetDeviceQueue) X(DeviceWaitIdle)                                                     \
    X(CreateSwapchainKHR) X(DestroySwapchainKHR) X(GetSwapchainImagesKHR)                                    \
    X(AcquireNextImageKHR) X(QueuePresentKHR)                                                                \
    X(CreateSemaphore) X(DestroySemaphore) X(CreateFence) X(DestroyFence) X(WaitForFences) X(ResetFences)    \
    X(CreateCommandPool) X(DestroyCommandPool) X(AllocateCommandBuffers)                                     \
    X(BeginCommandBuffer) X(EndCommandBuffer) X(ResetCommandBuffer) X(QueueSubmit)                           \
    X(CmdPipelineBarrier) X(CmdPipelineBarrier2) X(CmdClearColorImage)                                        \
    X(CreateBuffer) X(DestroyBuffer) X(GetBufferMemoryRequirements) X(BindBufferMemory) X(CreateImage)       \
    X(DestroyImage) X(GetImageMemoryRequirements) X(BindImageMemory) X(AllocateMemory) X(FreeMemory)         \
    X(MapMemory) X(CreateImageView) X(DestroyImageView) X(CreateSampler) X(DestroySampler)                   \
    X(CreateShaderModule) X(DestroyShaderModule)                                                             \
    X(CreateDescriptorSetLayout) X(DestroyDescriptorSetLayout)                                               \
    X(CreatePipelineLayout) X(DestroyPipelineLayout)                                                         \
    X(CreateComputePipelines) X(DestroyPipeline)                                                             \
    X(CreatePipelineCache) X(GetPipelineCacheData) X(DestroyPipelineCache)                                   \
    X(CreateDescriptorPool) X(DestroyDescriptorPool) X(AllocateDescriptorSets) X(UpdateDescriptorSets)       \
    X(CmdBindPipeline) X(CmdBindDescriptorSets) X(CmdPushConstants) X(CmdDispatch)                           \
    X(CmdCopyBufferToImage) X(CmdCopyImageToBuffer) X(CmdCopyImage) X(CmdBlitImage)

#define XC_VK_DECLARE(name) PFN_vk##name vk##name = nullptr;
XC_VK_GLOBAL(XC_VK_DECLARE)
XC_VK_INSTANCE(XC_VK_DECLARE)
XC_VK_DEVICE(XC_VK_DECLARE)

// Collision-proof local definitions for VK_KHR_present_mode_fifo_latest_ready /
// VK_EXT_present_mode_fifo_latest_ready so PS5 RADV, Android NDK, and older
// Vulkan headers compile cleanly without macro/typedef collisions.
constexpr VkPresentModeKHR kPresentModeFifoLatestReady = static_cast<VkPresentModeKHR>(1000361000);
constexpr VkStructureType kStructureTypePresentModeFifoLatestReadyFeatures =
    static_cast<VkStructureType>(1000361000);
constexpr const char* kExtFifoLatestReadyKhr = "VK_KHR_present_mode_fifo_latest_ready";
constexpr const char* kExtFifoLatestReadyExt = "VK_EXT_present_mode_fifo_latest_ready";
struct PresentModeFifoLatestReadyFeatures {
    VkStructureType sType;
    void* pNext;
    VkBool32 presentModeFifoLatestReady;
};

constexpr uint32_t kUiW = 1920, kUiH = 1080;  // the menus' canvas, and the overlay's

struct Image {
    VkImage image = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    VkImageView view = VK_NULL_HANDLE;
    uint32_t w = 0, h = 0;
};

struct Buffer {
    VkBuffer buffer = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    uint8_t* map = nullptr;
    size_t size = 0;
};

struct Pipeline {
    VkDescriptorSetLayout setLayout = VK_NULL_HANDLE;
    VkPipelineLayout layout = VK_NULL_HANDLE;
    VkPipeline pipeline = VK_NULL_HANDLE;
};

struct State {
    bool ready = false;
    Wsi wsi{};
    PFN_vkGetInstanceProcAddr getProc = nullptr;
    VkInstance instance = VK_NULL_HANDLE;
    VkPhysicalDevice physical = VK_NULL_HANDLE;
    VkPhysicalDeviceMemoryProperties memory{};
    VkDevice device = VK_NULL_HANDLE;
    uint32_t family = 0;
    VkQueue queue = VK_NULL_HANDLE;
    VkSurfaceKHR surface = VK_NULL_HANDLE;
    VkSwapchainKHR swapchain = VK_NULL_HANDLE;
    VkFormat swapFormat = VK_FORMAT_B8G8R8A8_UNORM;
    VkExtent2D extent{3840, 2160};
    uint32_t boxW = 3840, boxH = 2160;  // largest 16:9 box inside extent
    uint32_t refreshMilliHz = 60000;
    VkImage images[8]{};
    VkImageView views[8]{};
    uint32_t imageCount = 0;
    bool mailboxActive = false;
    bool suboptimalExpected = false;  // preTransform != currentTransform (e.g. rotated Android display)
    bool needSwapchain = false;
    bool needSurface = false;
    VkCommandPool pool = VK_NULL_HANDLE;
    VkCommandBuffer cmd = VK_NULL_HANDLE;
    VkSemaphore acquired = VK_NULL_HANDLE, rendered = VK_NULL_HANDLE;
    VkFence fence = VK_NULL_HANDLE;
    bool fencePending = false;
    bool presentId = false, presentWait = false;
    bool fifoLatestReady = false;
    bool sync2 = false;
    uint64_t presented = 0;  // the last present id

    VkPipelineCache pipelineCache = VK_NULL_HANDLE;
    VkSampler nearest = VK_NULL_HANDLE, linear = VK_NULL_HANDLE;
    Pipeline yuv, nv12, nv21, nv12Direct, easu, rcas;
    // Anime4K x2 (S): four convolutions at the picture's size, then the
    // depth-to-space into the 2x image (or straight into upscaled when the
    // display box is already 2x); in place of EASU when chosen.
    Pipeline a4kConv[4], a4kD2s;
    VkDescriptorSet a4kConvSets[4]{}, a4kD2sSet = VK_NULL_HANDLE, easuA4kSet = VK_NULL_HANDLE;
    bool a4kPipelinesAttempted = false;
    bool a4kReady = false;
    // Anime4K Restore (S): four convolutions that clean compression artefacts
    // off the picture before it is upscaled (FSR or Anime4K), in place.
    Pipeline restoreConv[4];
    VkDescriptorSet restoreSets[4]{};
    bool restoreReady = false;
    VkDescriptorPool descriptors = VK_NULL_HANDLE;
    VkDescriptorSet yuvSet = VK_NULL_HANDLE, nv12Set = VK_NULL_HANDLE, nv21Set = VK_NULL_HANDLE, easuVideoSet = VK_NULL_HANDLE, easuUiSet = VK_NULL_HANDLE;
    VkDescriptorSet rcasSets[8]{};
    VkDescriptorSet rcasVideoDirectSets[8]{};
    VkDescriptorSet nv12DirectSets[8]{};

    Image luma, chromaU, chromaV, chromaUV, rgb;  // the video picture, at its size
    Image features[2];                  // Anime4K's feature maps, ping-ponged
    Image a4k;                          // 2x intermediate when the display box != 2x stream
    Image ui, upscaled, overlay;
    Buffer staging;         // this frame's planes or canvas
    Buffer overlayStaging;  // the overlay, when it changed
    Buffer readback;
    // The decoder's pictures (videoSlots() / videoSlots3()), used in turn: the slot
    // the frame being recorded reads, the one in flight, and (on SDL) the mailbox slot.
    static constexpr int kMaxVideoSlots = 3;
    Buffer videoSlot[kMaxVideoSlots];
    int recordingSlot = -1, inflightSlot = -1;

    // The frame being drawn: acquired image, recorded command buffer.
    bool frameOpen = false;
    uint32_t frameIndex = 0;
    uint32_t lastPresented = UINT32_MAX;
};
State g;

// The overlay, as setOverlay() left it (any thread).
struct OverlayRect {
    int x = 0, y = 0, w = 0, h = 0;
    bool empty() const { return w <= 0 || h <= 0; }
};

OverlayRect unionOverlayRect(OverlayRect a, OverlayRect b) {
    if (a.empty()) return b;
    if (b.empty()) return a;
    const int x0 = std::max(0, std::min(a.x, b.x));
    const int y0 = std::max(0, std::min(a.y, b.y));
    const int x1 = std::min(static_cast<int>(kUiW), std::max(a.x + a.w, b.x + b.w));
    const int y1 = std::min(static_cast<int>(kUiH), std::max(a.y + a.h, b.y + b.h));
    if (x1 <= x0 || y1 <= y0) return {};
    return {x0, y0, x1 - x0, y1 - y0};
}

std::mutex g_overlayMutex;
std::vector<uint32_t> g_overlayPixels(kUiW* kUiH, 0);
bool g_overlayDirty = false, g_overlayShown = false;
OverlayRect g_overlayPrevRect{};
OverlayRect g_overlayDirtyRect{};
bool g_overlayImageInit = false;
std::atomic<int> g_sharpness{0};
std::atomic<int> g_deband{1};
std::atomic<int> g_upscaler{0};  // 0 FSR (EASU), 1 Anime4K
std::atomic<bool> g_restore{false};  // Anime4K Restore before the upscale
std::atomic<bool> g_chromaGuide{true};
std::atomic<bool> g_overlayRefreshAlways{false};  // measurements: the hidden overlay cleared and sent again, as before  // colour edges follow the brightness edges (guidedChroma in the shaders)
std::atomic<bool> g_legacy8{false};  // measurements: rounded to 8 bits between the passes, no dither
// The picture between the passes: 16-bit float, rounded to the swapchain's 8
// bits once, at the end (rcas.comp), with a dither.
constexpr VkFormat kPictureFormat = VK_FORMAT_R16G16B16A16_SFLOAT;
uint32_t g_frame = 0;
uint32_t g_swapImages = 3;
std::atomic<bool> g_mailbox{false};  // setMailbox(): any thread; the next frame rebuilds the swapchain
bool g_mailboxBuilt = false;         // what the swapchain was built with
bool g_noPresentWait = true;
// The longest a frame waits for the GPU or a free swapchain image (250 ms).
constexpr uint64_t kGpuWaitNs = 250'000'000ull;
uint32_t g_gpuTimeouts = 0;
PFN_vkWaitForPresentKHR vkWaitForPresentKHR = nullptr;
// The last frame known on the screen: its present id and when (us).
std::atomic<uint64_t> g_shownId{0}, g_shownAtUs{0};
// How long acquiring waited for the display to free an image (FIFO: the
// frame before went on screen), plus fence and present waits, logged every 600 frames.
uint64_t g_acquireWaitUs = 0, g_acquireWaitMaxUs = 0, g_acquires = 0;
uint64_t g_fenceWaitUs = 0, g_fenceWaitMaxUs = 0;
uint64_t g_presentWaitUs = 0, g_presentWaitMaxUs = 0;

bool fail(const char* step, VkResult r) {
    // Acquire, submit and present fail every frame when they fail at all:
    // the first ones, then one in 600 (10 s).
    static std::atomic<uint64_t> failures{0};
    uint64_t n = failures++;
    if (n < 10 || n % 600 == 0) XC_LOGE("gpu: %s failed (%d), failure %llu", step, static_cast<int>(r),
                                        static_cast<unsigned long long>(n + 1));
    return false;
}

struct Viewport {
    int32_t x = 0, y = 0;
    uint32_t w = 3840, h = 2160;
};
Viewport g_viewport{};
DisplayPresentationMode g_presMode = DisplayPresentationMode::Standard;
std::atomic<int> g_streamAspect{0};       // 0 = 16:9, 1 = Stretch, 2 = Zoom
std::atomic<bool> g_streamingMode{false}; // true during game stream, false in UI/Loft
std::atomic<bool> g_uiFullFrame{false};   // true during 16:9 full-frame minigames (Kart/UNO/Poker/TCG)

struct GpuSafeArea {
    uint32_t left = 0, top = 0, right = 0, bottom = 0;
} g_safeArea{};

void updateBox() {
    uint32_t prevW = g.boxW;
    uint32_t prevH = g.boxH;
    uint32_t safeX = g_safeArea.left;
    uint32_t safeY = g_safeArea.top;
    uint32_t safeW = (g.extent.width > (g_safeArea.left + g_safeArea.right))
                     ? (g.extent.width - g_safeArea.left - g_safeArea.right) : g.extent.width;
    uint32_t safeH = (g.extent.height > (g_safeArea.top + g_safeArea.bottom))
                     ? (g.extent.height - g_safeArea.top - g_safeArea.bottom) : g.extent.height;

    const bool streaming = g_streamingMode.load(std::memory_order_relaxed);
    const bool uiFull = g_uiFullFrame.load(std::memory_order_relaxed);
    const int aspect = g_streamAspect.load(std::memory_order_relaxed);
    // On compact non-16:9 handhelds (e.g. 640x480 4:3 Anbernic RG DS), fill 100% of the
    // display in UI/Home/Loft room (with 4:3 crop -> 1:1 square pixels).
    // streamAspect (Stretch/Zoom) applies ONLY during video streaming — never to 16:9
    // full-frame minigames (Kart/UNO/Poker/TCG) where it would crop/distort the HUD.
    const bool compactNon16x9 = (safeW <= 960 && safeW * 9 < safeH * 16);
    const bool fillFull = (!streaming && !uiFull && compactNon16x9) || (streaming && aspect != 0);

    if (g_presMode == DisplayPresentationMode::TopScreenOnly) {
        // Upper screen / Top half: presentation split in half (e.g. clamshell foldables or dual-screen presentation)
        uint32_t halfH = safeH / 2;
        g.boxW = safeW;
        g.boxH = halfH;
        if (!fillFull) {
            if (g.boxW * 9 > g.boxH * 16) g.boxW = std::max(1u, (g.boxH * 16 + 4) / 9);
            else if (g.boxH * 16 > g.boxW * 9) g.boxH = std::max(1u, (g.boxW * 9 + 8) / 16);
        }

        g_viewport.x = static_cast<int32_t>(safeX + (safeW - g.boxW) / 2);
        g_viewport.y = static_cast<int32_t>(safeY + (halfH - g.boxH) / 2);
        g_viewport.w = g.boxW;
        g_viewport.h = g.boxH;
    } else {
        g.boxW = safeW;
        g.boxH = safeH;
        if (!fillFull) {
            if (g.boxW * 9 > g.boxH * 16) g.boxW = std::max(1u, (g.boxH * 16 + 4) / 9);
            else if (g.boxH * 16 > g.boxW * 9) g.boxH = std::max(1u, (g.boxW * 9 + 8) / 16);
        }

        g_viewport.x = static_cast<int32_t>(safeX + (safeW - g.boxW) / 2);
        g_viewport.y = static_cast<int32_t>(safeY + (safeH - g.boxH) / 2);
        g_viewport.w = g.boxW;
        g_viewport.h = g.boxH;
    }
    if (g.ready && g.upscaled.image && (g.boxW != prevW || g.boxH != prevH || g.boxW != g.upscaled.w || g.boxH != g.upscaled.h)) {
        g.needSwapchain = true;
    }
}

// --- device -------------------------------------------------------------------

bool createInstance() {
    g.getProc = g.wsi.getInstanceProcAddr ? reinterpret_cast<PFN_vkGetInstanceProcAddr>(g.wsi.getInstanceProcAddr)
                                          : vk_icdGetInstanceProcAddr;
    if (!g.getProc) {
        XC_LOGE("gpu: no vkGetInstanceProcAddr");
        return false;
    }
#define XC_VK_LOAD_GLOBAL(name) vk##name = reinterpret_cast<PFN_vk##name>(g.getProc(VK_NULL_HANDLE, "vk" #name));
    XC_VK_GLOBAL(XC_VK_LOAD_GLOBAL)
    if (!vkCreateInstance || !vkEnumerateInstanceExtensionProperties) {
        XC_LOGE("gpu: no vkCreateInstance");
        return false;
    }
    const char* const ps5Names[] = {VK_KHR_SURFACE_EXTENSION_NAME, VK_KHR_DISPLAY_EXTENSION_NAME};
    const char* const* extNames = ps5Names;
    uint32_t extCount = 2;
    if (g.wsi.createSurface) {
        extNames = g.wsi.extensions;
        extCount = g.wsi.extensionCount;
    } else {
        VkExtensionProperties ext[64];
        uint32_t n = 64;
        bool display = false;
        if (vkEnumerateInstanceExtensionProperties(nullptr, &n, ext) >= VK_SUCCESS)
            for (uint32_t i = 0; i < n; ++i) display |= std::strcmp(ext[i].extensionName, VK_KHR_DISPLAY_EXTENSION_NAME) == 0;
        if (!display) {
            XC_LOGE("gpu: VK_KHR_display is not reported");
            return false;
        }
    }
    uint32_t loaderVersion = VK_API_VERSION_1_0;
    auto enumerateInstanceVersion =
        reinterpret_cast<PFN_vkEnumerateInstanceVersion>(g.getProc(VK_NULL_HANDLE, "vkEnumerateInstanceVersion"));
    if (enumerateInstanceVersion && enumerateInstanceVersion(&loaderVersion) != VK_SUCCESS) {
        loaderVersion = VK_API_VERSION_1_0;
    }
    VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO};
    app.pApplicationName = "PSBox Cloud Gaming";
    app.apiVersion = std::min(std::max(loaderVersion, static_cast<uint32_t>(VK_API_VERSION_1_0)),
                              static_cast<uint32_t>(VK_API_VERSION_1_3));
    VkInstanceCreateInfo info{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
    info.pApplicationInfo = &app;
    info.enabledExtensionCount = extCount;
    info.ppEnabledExtensionNames = extNames;
    VkResult r = vkCreateInstance(&info, nullptr, &g.instance);
    if (r != VK_SUCCESS) return fail("vkCreateInstance", r);
#define XC_VK_LOAD_INSTANCE(name) vk##name = reinterpret_cast<PFN_vk##name>(g.getProc(g.instance, "vk" #name));
    XC_VK_INSTANCE(XC_VK_LOAD_INSTANCE)
    if (!vkEnumeratePhysicalDevices || !vkCreateDevice) return false;
    if (g.wsi.createSurface) {
        if (!g.wsi.createSurface(g.wsi.user, g.instance, &g.surface) || !g.surface) {
            XC_LOGE("gpu: window surface creation failed");
            return false;
        }
        return true;
    }
    return vkCreateDisplayPlaneSurfaceKHR != nullptr;
}

bool createDevice() {
    VkPhysicalDevice devs[8]{};
    uint32_t devCount = 8;
    VkResult r = vkEnumeratePhysicalDevices(g.instance, &devCount, devs);
    if ((r != VK_SUCCESS && r != VK_INCOMPLETE) || devCount == 0) return fail("vkEnumeratePhysicalDevices", r);

    int bestScore = -1;
    uint32_t bestFamily = UINT32_MAX;
    for (uint32_t d = 0; d < devCount; ++d) {
        VkPhysicalDevice dev = devs[d];
        VkPhysicalDeviceProperties props{};
        vkGetPhysicalDeviceProperties(dev, &props);
        if (props.deviceType == VK_PHYSICAL_DEVICE_TYPE_CPU) continue;
        VkPhysicalDeviceFeatures supported{};
        vkGetPhysicalDeviceFeatures(dev, &supported);
        if (!supported.shaderStorageImageWriteWithoutFormat) continue;
        uint32_t count = 0;
        bool hasSwapchain = false;
        if (vkEnumerateDeviceExtensionProperties(dev, nullptr, &count, nullptr) == VK_SUCCESS && count > 0) {
            std::vector<VkExtensionProperties> ext(count);
            if (vkEnumerateDeviceExtensionProperties(dev, nullptr, &count, ext.data()) >= VK_SUCCESS) {
                for (uint32_t i = 0; i < count; ++i)
                    hasSwapchain |= std::strcmp(ext[i].extensionName, VK_KHR_SWAPCHAIN_EXTENSION_NAME) == 0;
            }
        }
        if (!hasSwapchain) continue;
        VkQueueFamilyProperties families[16]{};
        uint32_t qCount = 16;
        vkGetPhysicalDeviceQueueFamilyProperties(dev, &qCount, families);
        uint32_t fam = UINT32_MAX;
        for (uint32_t i = 0; i < qCount; ++i) {
            if ((families[i].queueFlags & (VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT)) !=
                (VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT))
                continue;
            if (g.surface) {
                VkBool32 surfOk = VK_FALSE;
                if (vkGetPhysicalDeviceSurfaceSupportKHR(dev, i, g.surface, &surfOk) != VK_SUCCESS || !surfOk) continue;
            }
            fam = i;
            break;
        }
        if (fam == UINT32_MAX) continue;
        int score = props.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU     ? 4
                  : props.deviceType == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU   ? 3
                  : props.deviceType == VK_PHYSICAL_DEVICE_TYPE_VIRTUAL_GPU      ? 2
                                                                                 : 1;
        if (score > bestScore) {
            bestScore = score;
            g.physical = dev;
            bestFamily = fam;
        }
    }
    if (!g.physical || bestFamily == UINT32_MAX) {
        XC_LOGE("gpu: no Vulkan graphics+compute device with storage image writes");
        return false;
    }
    g.family = bestFamily;

    VkPhysicalDeviceProperties props;
    vkGetPhysicalDeviceProperties(g.physical, &props);
    XC_LOGI("gpu: %s, Vulkan %u.%u.%u", props.deviceName, VK_API_VERSION_MAJOR(props.apiVersion),
            VK_API_VERSION_MINOR(props.apiVersion), VK_API_VERSION_PATCH(props.apiVersion));
    vkGetPhysicalDeviceMemoryProperties(g.physical, &g.memory);
    VkQueueFamilyProperties families[16];
    uint32_t n = 16;
    vkGetPhysicalDeviceQueueFamilyProperties(g.physical, &n, families);
    // What the driver offers for hardware video decoding (Vulkan Video).
    // VK_QUEUE_VIDEO_DECODE_BIT_KHR by value: older Vulkan headers (Ubuntu 22.04's) do not have the name.
    constexpr VkQueueFlags kQueueVideoDecode = 0x00000020;
    for (uint32_t i = 0; i < n; ++i)
        XC_LOGI("gpu: queue family %u: flags 0x%x, %u queue(s)%s", i, families[i].queueFlags, families[i].queueCount,
                (families[i].queueFlags & kQueueVideoDecode) ? " (video decode)" : "");
    const char* fifoLatestReadyExtName = nullptr;
    {
        uint32_t count = 0;
        std::string video;
        std::vector<VkExtensionProperties> ext;
        if (vkEnumerateDeviceExtensionProperties(g.physical, nullptr, &count, nullptr) == VK_SUCCESS && count > 0) {
            ext.resize(count);
            if (vkEnumerateDeviceExtensionProperties(g.physical, nullptr, &count, ext.data()) < VK_SUCCESS) count = 0;
        } else {
            count = 0;
        }
        for (uint32_t i = 0; i < count; ++i) {
            const char* name = ext[i].extensionName;
            if (std::strcmp(name, VK_KHR_PRESENT_WAIT_EXTENSION_NAME) == 0) g.presentWait = true;
            if (std::strcmp(name, VK_KHR_PRESENT_ID_EXTENSION_NAME) == 0) g.presentId = true;
            if (std::strcmp(name, kExtFifoLatestReadyKhr) == 0) {
                fifoLatestReadyExtName = kExtFifoLatestReadyKhr;
            } else if (!fifoLatestReadyExtName && std::strcmp(name, kExtFifoLatestReadyExt) == 0) {
                fifoLatestReadyExtName = kExtFifoLatestReadyExt;
            }
            if (std::strstr(name, "video") || std::strstr(name, "present") || std::strstr(name, "swapchain") ||
                std::strstr(name, "display"))
                video += std::string(" ") + name;
        }
        g.fifoLatestReady = (fifoLatestReadyExtName != nullptr);
        XC_LOGI("gpu: %u device extensions; video/present/swapchain/display:%s", count,
                video.empty() ? " none" : video.c_str());
    }
    const float priority = 1.0f;
    VkDeviceQueueCreateInfo queue{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
    queue.queueFamilyIndex = g.family;
    queue.queueCount = 1;
    queue.pQueuePriorities = &priority;
    VkPhysicalDeviceVulkan13Features v13{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
    v13.synchronization2 = VK_TRUE;
    VkPhysicalDeviceFeatures features{};
    features.shaderStorageImageWriteWithoutFormat = VK_TRUE;
    // Present ids and waiting for them: frames are submitted only once the
    // one before is on the screen (FIFO would otherwise queue two), and that
    // moment is the frame's display time.
    g.presentWait = g.presentWait && g.presentId;
    VkPhysicalDevicePresentIdFeaturesKHR presentIdFeature{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PRESENT_ID_FEATURES_KHR};
    presentIdFeature.presentId = VK_TRUE;
    VkPhysicalDevicePresentWaitFeaturesKHR presentWaitFeature{
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PRESENT_WAIT_FEATURES_KHR};
    presentWaitFeature.presentWait = VK_TRUE;
    PresentModeFifoLatestReadyFeatures fifoLatestReadyFeature{
        kStructureTypePresentModeFifoLatestReadyFeatures, nullptr, VK_TRUE};
    const char* fifoExtSelected = fifoLatestReadyExtName;
    g.sync2 = (props.apiVersion >= VK_API_VERSION_1_3);
    auto tryCreateDevice = [&](bool withSync2, bool withPresentWait, bool withFifoLatestReady) -> VkResult {
        const char* devExt[4]{};
        uint32_t extCount = 0;
        devExt[extCount++] = VK_KHR_SWAPCHAIN_EXTENSION_NAME;
        void* pNext = nullptr;
        if (withFifoLatestReady && fifoExtSelected) {
            devExt[extCount++] = fifoExtSelected;
            fifoLatestReadyFeature.pNext = pNext;
            pNext = &fifoLatestReadyFeature;
        }
        if (withPresentWait) {
            devExt[extCount++] = VK_KHR_PRESENT_ID_EXTENSION_NAME;
            devExt[extCount++] = VK_KHR_PRESENT_WAIT_EXTENSION_NAME;
            presentIdFeature.pNext = pNext;
            presentWaitFeature.pNext = &presentIdFeature;
            pNext = &presentWaitFeature;
        }
        VkDeviceCreateInfo info{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
        if (withSync2) {
            v13.pNext = pNext;
            info.pNext = &v13;
        } else {
            info.pNext = pNext;
        }
        info.queueCreateInfoCount = 1;
        info.pQueueCreateInfos = &queue;
        info.enabledExtensionCount = extCount;
        info.ppEnabledExtensionNames = devExt;
        info.pEnabledFeatures = &features;
        return vkCreateDevice(g.physical, &info, nullptr, &g.device);
    };
    r = tryCreateDevice(g.sync2, g.presentWait, g.fifoLatestReady);
    if (r != VK_SUCCESS && g.fifoLatestReady) {
        g.fifoLatestReady = false;
        r = tryCreateDevice(g.sync2, g.presentWait, false);
    }
    if (r != VK_SUCCESS && g.presentWait) {
        g.presentWait = false;
        r = tryCreateDevice(g.sync2, false, false);
    }
    if (r != VK_SUCCESS && g.sync2) {
        g.sync2 = false;
        r = tryCreateDevice(false, false, false);
    }
    if (r != VK_SUCCESS) return fail("vkCreateDevice", r);
#define XC_VK_LOAD_DEVICE(name) vk##name = reinterpret_cast<PFN_vk##name>(vkGetDeviceProcAddr(g.device, "vk" #name));
    XC_VK_DEVICE(XC_VK_LOAD_DEVICE)
    g.sync2 = g.sync2 && (vkCmdPipelineBarrier2 != nullptr);
    if (!g.sync2 && !vkCmdPipelineBarrier) {
        XC_LOGE("gpu: neither vkCmdPipelineBarrier2 nor vkCmdPipelineBarrier available");
        return false;
    }
    vkGetDeviceQueue(g.device, g.family, 0, &g.queue);
    if (g.presentWait) {
        vkWaitForPresentKHR = reinterpret_cast<PFN_vkWaitForPresentKHR>(vkGetDeviceProcAddr(g.device, "vkWaitForPresentKHR"));
        g.presentWait = vkWaitForPresentKHR != nullptr;
    }
    XC_LOGI("gpu: synchronization2 %s", g.sync2 ? "on (Vulkan 1.3)" : "off (Vulkan 1.0 barrier fallback)");
    XC_LOGI("gpu: present wait %s%s", g.presentWait ? "on" : "off",
            g.presentWait && g_noPresentWait ? " (measuring only)" : "");
    return true;
}

bool buildSwapchain(bool first, VkSwapchainKHR oldSwapchain = VK_NULL_HANDLE) {
    VkSurfaceCapabilitiesKHR caps{};
    VkResult capRes = vkGetPhysicalDeviceSurfaceCapabilitiesKHR(g.physical, g.surface, &caps);
    if (capRes != VK_SUCCESS) {
        if (capRes == VK_ERROR_SURFACE_LOST_KHR && g.wsi.createSurface) g.needSurface = true;
        return fail("vkGetPhysicalDeviceSurfaceCapabilitiesKHR", capRes);
    }
    if (g.wsi.createSurface) {
        uint32_t w = caps.currentExtent.width, h = caps.currentExtent.height;
        if ((w == UINT32_MAX || h == UINT32_MAX || w == 0 || h == 0) && g.wsi.getExtent)
            g.wsi.getExtent(g.wsi.user, w, h);
        if (w == UINT32_MAX || h == UINT32_MAX) w = 1600, h = 900;
        if (w == 0 || h == 0) return false;
        g.extent.width = std::clamp(w, caps.minImageExtent.width, std::max(caps.minImageExtent.width, caps.maxImageExtent.width));
        g.extent.height = std::clamp(h, caps.minImageExtent.height, std::max(caps.minImageExtent.height, caps.maxImageExtent.height));
    }
    updateBox();
    if (first) {
        VkPresentModeKHR modes[16]{};
        uint32_t count = 16;
        std::string list;
        if (vkGetPhysicalDeviceSurfacePresentModesKHR(g.physical, g.surface, &count, modes) >= VK_SUCCESS) {
            for (uint32_t i = 0; i < count; ++i) list += " " + std::to_string(static_cast<int>(modes[i]));
        }
        XC_LOGI("gpu: present modes:%s (0 immediate, 1 mailbox, 2 fifo, 3 fifo relaxed, 1000361000 fifo latest ready); %u..%u images",
                list.c_str(), caps.minImageCount, caps.maxImageCount);
    }
    const VkImageUsageFlags usage =
        VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    if ((caps.supportedUsageFlags & usage) != usage) {
        XC_LOGE("gpu: the surface can't take storage writes (usage 0x%x)", caps.supportedUsageFlags);
        return false;
    }
    g.swapFormat = VK_FORMAT_B8G8R8A8_UNORM;
    VkColorSpaceKHR colorSpace = VK_COLOR_SPACE_SRGB_NONLINEAR_KHR;
    if (vkGetPhysicalDeviceSurfaceFormatsKHR) {
        VkSurfaceFormatKHR formats[32]{};
        uint32_t fcount = 32;
        if (vkGetPhysicalDeviceSurfaceFormatsKHR(g.physical, g.surface, &fcount, formats) >= VK_SUCCESS && fcount > 0) {
            bool found = false;
            for (uint32_t i = 0; i < fcount; ++i) {
                if (formats[i].format == VK_FORMAT_B8G8R8A8_UNORM || formats[i].format == VK_FORMAT_R8G8B8A8_UNORM) {
                    g.swapFormat = formats[i].format;
                    colorSpace = formats[i].colorSpace;
                    found = true;
                    if (formats[i].format == VK_FORMAT_B8G8R8A8_UNORM) break;
                }
            }
            if (!found) {
                XC_LOGE("gpu: surface offers neither BGRA8 nor RGBA8 UNORM");
                return false;
            }
        }
    }
    uint32_t minImages = std::max(caps.minImageCount, g_swapImages);
    if (caps.maxImageCount > 0 && minImages > caps.maxImageCount) minImages = caps.maxImageCount;
    VkCompositeAlphaFlagBitsKHR alpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
    for (VkCompositeAlphaFlagBitsKHR a :
         {VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR, VK_COMPOSITE_ALPHA_PRE_MULTIPLIED_BIT_KHR,
          VK_COMPOSITE_ALPHA_POST_MULTIPLIED_BIT_KHR, VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR}) {
        if (caps.supportedCompositeAlpha & a) {
            alpha = a;
            break;
        }
    }
    VkSwapchainCreateInfoKHR info{VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR};
    info.surface = g.surface;
    // Two images: one on the screen, one being drawn. With three, FIFO kept
    // two finished frames queued and the one shown was ~33 ms old.
    info.minImageCount = minImages;
    info.imageFormat = g.swapFormat;
    info.imageColorSpace = colorSpace;
    info.imageExtent = g.extent;
    info.imageArrayLayers = 1;
    info.imageUsage = usage;
    info.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
    info.preTransform = (caps.supportedTransforms & VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR)
                            ? VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR
                            : caps.currentTransform;
    g.suboptimalExpected = (info.preTransform != caps.currentTransform);
    if (g.suboptimalExpected) {
        XC_LOGI("gpu: swapchain preTransform=0x%x != currentTransform=0x%x; ignoring steady-state VK_SUBOPTIMAL_KHR",
                static_cast<unsigned>(info.preTransform), static_cast<unsigned>(caps.currentTransform));
    }
    info.compositeAlpha = alpha;
    info.presentMode = VK_PRESENT_MODE_FIFO_KHR;
    const bool mailboxWanted = g_mailbox;
    if (mailboxWanted) {
        VkPresentModeKHR modes[16]{};
        uint32_t count = 16;
        bool hasMailbox = false;
        bool hasFifoLatestReady = false;
        if (vkGetPhysicalDeviceSurfacePresentModesKHR(g.physical, g.surface, &count, modes) >= VK_SUCCESS) {
            for (uint32_t i = 0; i < count; ++i) {
                if (modes[i] == VK_PRESENT_MODE_MAILBOX_KHR) hasMailbox = true;
                if (modes[i] == kPresentModeFifoLatestReady) hasFifoLatestReady = true;
            }
        }
        if (hasMailbox) {
            info.presentMode = VK_PRESENT_MODE_MAILBOX_KHR;
        } else if (g.fifoLatestReady && hasFifoLatestReady) {
            info.presentMode = kPresentModeFifoLatestReady;
        }
    }
    if (first || mailboxWanted != g_mailboxBuilt) {
        const char* modeName = info.presentMode == VK_PRESENT_MODE_MAILBOX_KHR
                                   ? "mailbox"
                                   : (info.presentMode == kPresentModeFifoLatestReady ? "fifo_latest_ready" : "fifo");
        XC_LOGI("gpu: present mode %s", modeName);
    }
    g_mailboxBuilt = mailboxWanted;
    g.mailboxActive = (info.presentMode == VK_PRESENT_MODE_MAILBOX_KHR ||
                       info.presentMode == kPresentModeFifoLatestReady);
    info.clipped = VK_TRUE;
    info.oldSwapchain = oldSwapchain;
    VkResult r = vkCreateSwapchainKHR(g.device, &info, nullptr, &g.swapchain);
    if (r != VK_SUCCESS) {
        if ((r == VK_ERROR_SURFACE_LOST_KHR || r == VK_ERROR_NATIVE_WINDOW_IN_USE_KHR) && g.wsi.createSurface)
            g.needSurface = true;
        return fail("vkCreateSwapchainKHR", r);
    }
    g.imageCount = 8;
    r = vkGetSwapchainImagesKHR(g.device, g.swapchain, &g.imageCount, g.images);
    if (r != VK_SUCCESS && r != VK_INCOMPLETE) return fail("vkGetSwapchainImagesKHR", r);
    for (uint32_t i = 0; i < g.imageCount; ++i) {
        VkImageViewCreateInfo view{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        view.image = g.images[i];
        view.viewType = VK_IMAGE_VIEW_TYPE_2D;
        view.format = g.swapFormat;
        view.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        r = vkCreateImageView(g.device, &view, nullptr, &g.views[i]);
        if (r != VK_SUCCESS) return fail("swapchain image view", r);
    }
    return true;
}

bool createSwapchain() {
    if (!g.wsi.createSurface) {
        VkDisplayPropertiesKHR display;
        uint32_t n = 1;
        VkResult r = vkGetPhysicalDeviceDisplayPropertiesKHR(g.physical, &n, &display);
        if ((r != VK_SUCCESS && r != VK_INCOMPLETE) || n == 0) return fail("vkGetPhysicalDeviceDisplayPropertiesKHR", r);
        VkDisplayModePropertiesKHR modes[4];
        n = 4;
        r = vkGetDisplayModePropertiesKHR(g.physical, display.display, &n, modes);
        if ((r != VK_SUCCESS && r != VK_INCOMPLETE) || n == 0) return fail("vkGetDisplayModePropertiesKHR", r);
        g.extent = display.physicalResolution;
        g.refreshMilliHz = modes[0].parameters.refreshRate;
        XC_LOGI("gpu: display %ux%u at %.3f Hz", g.extent.width, g.extent.height, g.refreshMilliHz / 1000.0);

        VkDisplaySurfaceCreateInfoKHR surface{VK_STRUCTURE_TYPE_DISPLAY_SURFACE_CREATE_INFO_KHR};
        surface.displayMode = modes[0].displayMode;
        surface.transform = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR;
        surface.alphaMode = VK_DISPLAY_PLANE_ALPHA_OPAQUE_BIT_KHR;
        surface.imageExtent = g.extent;
        r = vkCreateDisplayPlaneSurfaceKHR(g.instance, &surface, nullptr, &g.surface);
        if (r != VK_SUCCESS) return fail("vkCreateDisplayPlaneSurfaceKHR", r);
    }
    VkBool32 supported = VK_FALSE;
    vkGetPhysicalDeviceSurfaceSupportKHR(g.physical, g.family, g.surface, &supported);
    if (!supported) {
        XC_LOGE("gpu: queue family %u does not support surface presentation", g.family);
        return false;
    }
    if (!buildSwapchain(true)) return false;
    if (g.wsi.createSurface) XC_LOGI("gpu: window swapchain %ux%u (16:9 box %ux%u)", g.extent.width, g.extent.height, g.boxW, g.boxH);
    return true;
}

bool createCommands() {
    VkCommandPoolCreateInfo pool{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    pool.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    pool.queueFamilyIndex = g.family;
    VkResult r = vkCreateCommandPool(g.device, &pool, nullptr, &g.pool);
    if (r != VK_SUCCESS) return fail("vkCreateCommandPool", r);
    VkCommandBufferAllocateInfo alloc{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    alloc.commandPool = g.pool;
    alloc.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    alloc.commandBufferCount = 1;
    r = vkAllocateCommandBuffers(g.device, &alloc, &g.cmd);
    if (r != VK_SUCCESS) return fail("vkAllocateCommandBuffers", r);
    VkSemaphoreCreateInfo sem{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
    VkFenceCreateInfo fence{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    if (vkCreateSemaphore(g.device, &sem, nullptr, &g.acquired) != VK_SUCCESS ||
        vkCreateSemaphore(g.device, &sem, nullptr, &g.rendered) != VK_SUCCESS ||
        vkCreateFence(g.device, &fence, nullptr, &g.fence) != VK_SUCCESS) {
        XC_LOGE("gpu: semaphores / fence");
        return false;
    }
    return true;
}

// --- resources ----------------------------------------------------------------

bool allocate(const VkMemoryRequirements& req, VkMemoryPropertyFlags want, VkDeviceMemory& out) {
    for (uint32_t i = 0; i < g.memory.memoryTypeCount; ++i) {
        if (!(req.memoryTypeBits & (1u << i)) || (g.memory.memoryTypes[i].propertyFlags & want) != want) continue;
        VkMemoryAllocateInfo info{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        info.allocationSize = req.size;
        info.memoryTypeIndex = i;
        return vkAllocateMemory(g.device, &info, nullptr, &out) == VK_SUCCESS;
    }
    return false;
}

bool createBuffer(Buffer& b, size_t size, VkBufferUsageFlags usage) {
    VkBufferCreateInfo info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    info.size = size;
    info.usage = usage;
    if (vkCreateBuffer(g.device, &info, nullptr, &b.buffer) != VK_SUCCESS) return false;
    VkMemoryRequirements req;
    vkGetBufferMemoryRequirements(g.device, b.buffer, &req);
    const VkMemoryPropertyFlags host = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    if (!((usage & VK_BUFFER_USAGE_TRANSFER_DST_BIT) &&
          allocate(req, host | VK_MEMORY_PROPERTY_HOST_CACHED_BIT, b.memory)) &&
        !allocate(req, host, b.memory))
        return false;
    vkBindBufferMemory(g.device, b.buffer, b.memory, 0);
    void* map = nullptr;
    if (vkMapMemory(g.device, b.memory, 0, VK_WHOLE_SIZE, 0, &map) != VK_SUCCESS || !map) return false;
    b.map = static_cast<uint8_t*>(map);
    b.size = size;
    return true;
}

// The video slot holding p, or -1.
int slotOf(const uint8_t* p) {
    for (int i = 0; i < State::kMaxVideoSlots; ++i) {
        const Buffer& b = g.videoSlot[i];
        if (b.map && p >= b.map && p < b.map + b.size) return i;
    }
    return -1;
}

bool createImage(Image& img, VkFormat format, uint32_t w, uint32_t h, VkImageUsageFlags usage) {
    VkImageCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    info.imageType = VK_IMAGE_TYPE_2D;
    info.format = format;
    info.extent = {w, h, 1};
    info.mipLevels = 1;
    info.arrayLayers = 1;
    info.samples = VK_SAMPLE_COUNT_1_BIT;
    info.tiling = VK_IMAGE_TILING_OPTIMAL;
    info.usage = usage;
    info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    if (vkCreateImage(g.device, &info, nullptr, &img.image) != VK_SUCCESS) return false;
    VkMemoryRequirements req;
    vkGetImageMemoryRequirements(g.device, img.image, &req);
    if (!allocate(req, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, img.memory)) return false;
    vkBindImageMemory(g.device, img.image, img.memory, 0);
    VkImageViewCreateInfo view{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    view.image = img.image;
    view.viewType = VK_IMAGE_VIEW_TYPE_2D;
    view.format = format;
    view.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    if (vkCreateImageView(g.device, &view, nullptr, &img.view) != VK_SUCCESS) return false;
    img.w = w;
    img.h = h;
    return true;
}

void destroyImage(Image& img) {
    if (img.view) vkDestroyImageView(g.device, img.view, nullptr);
    if (img.image) vkDestroyImage(g.device, img.image, nullptr);
    if (img.memory) vkFreeMemory(g.device, img.memory, nullptr);
    img = Image{};
}

void destroyBuffer(Buffer& b) {
    if (b.buffer) vkDestroyBuffer(g.device, b.buffer, nullptr);
    if (b.memory) vkFreeMemory(g.device, b.memory, nullptr);
    b = Buffer{};
}

void destroyPipeline(Pipeline& p) {
    if (p.pipeline) vkDestroyPipeline(g.device, p.pipeline, nullptr);
    if (p.layout) vkDestroyPipelineLayout(g.device, p.layout, nullptr);
    if (p.setLayout) vkDestroyDescriptorSetLayout(g.device, p.setLayout, nullptr);
    p = Pipeline{};
}

std::string pipelineCachePath() {
    const std::string dir = platform::dataDir();
    return dir.empty() ? std::string{} : (dir + "/vk_pipeline_cache.bin");
}

void initPipelineCache() {
    if (!vkCreatePipelineCache) return;
    std::string blob;
    const std::string path = pipelineCachePath();
    if (!path.empty()) {
        if (!fs::readFile(path, blob) || blob.size() > (32u << 20)) blob.clear();
    }
    VkPipelineCacheCreateInfo ci{VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO};
    ci.initialDataSize = blob.size();
    ci.pInitialData = blob.empty() ? nullptr : blob.data();
    VkResult r = vkCreatePipelineCache(g.device, &ci, nullptr, &g.pipelineCache);
    if (r != VK_SUCCESS && !blob.empty()) {
        blob.clear();
        ci.initialDataSize = 0;
        ci.pInitialData = nullptr;
        r = vkCreatePipelineCache(g.device, &ci, nullptr, &g.pipelineCache);
    }
    if (r == VK_SUCCESS && g.pipelineCache != VK_NULL_HANDLE) {
        XC_LOGI("gpu: pipeline cache %s (%zu bytes)", blob.empty() ? "created" : "loaded", blob.size());
    } else {
        g.pipelineCache = VK_NULL_HANDLE;
    }
}

void savePipelineCache() {
    if (!g.pipelineCache || !vkGetPipelineCacheData) return;
    const std::string path = pipelineCachePath();
    if (path.empty()) return;
    size_t bytes = 0;
    if (vkGetPipelineCacheData(g.device, g.pipelineCache, &bytes, nullptr) != VK_SUCCESS ||
        bytes == 0 || bytes > (32u << 20)) {
        return;
    }
    std::string out(bytes, '\0');
    if (vkGetPipelineCacheData(g.device, g.pipelineCache, &bytes, out.data()) != VK_SUCCESS || bytes == 0) {
        return;
    }
    out.resize(bytes);
    fs::writeFileAtomic(path, out);
}

bool createPipeline(Pipeline& p, const uint32_t* code, size_t bytes, const VkDescriptorSetLayoutBinding* bindings,
                    uint32_t bindingCount, uint32_t pushBytes) {
    VkDescriptorSetLayoutCreateInfo set{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    set.bindingCount = bindingCount;
    set.pBindings = bindings;
    if (vkCreateDescriptorSetLayout(g.device, &set, nullptr, &p.setLayout) != VK_SUCCESS) return false;
    VkPushConstantRange push{VK_SHADER_STAGE_COMPUTE_BIT, 0, pushBytes};
    VkPipelineLayoutCreateInfo layout{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    layout.setLayoutCount = 1;
    layout.pSetLayouts = &p.setLayout;
    layout.pushConstantRangeCount = pushBytes ? 1 : 0;
    layout.pPushConstantRanges = &push;
    if (vkCreatePipelineLayout(g.device, &layout, nullptr, &p.layout) != VK_SUCCESS) return false;
    VkShaderModuleCreateInfo module{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    module.codeSize = bytes;
    module.pCode = code;
    VkShaderModule shader = VK_NULL_HANDLE;
    if (vkCreateShaderModule(g.device, &module, nullptr, &shader) != VK_SUCCESS) return false;
    VkComputePipelineCreateInfo info{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
    info.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};
    info.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
    info.stage.module = shader;
    info.stage.pName = "main";
    info.layout = p.layout;
    VkResult r = vkCreateComputePipelines(g.device, g.pipelineCache, 1, &info, nullptr, &p.pipeline);
    if (vkDestroyShaderModule) vkDestroyShaderModule(g.device, shader, nullptr);
    return r == VK_SUCCESS;
}

VkDescriptorSetLayoutBinding binding(uint32_t index, VkDescriptorType type) {
    return {index, type, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
}

VkDescriptorSet allocateSet(const Pipeline& p) {
    VkDescriptorSetAllocateInfo info{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    info.descriptorPool = g.descriptors;
    info.descriptorSetCount = 1;
    info.pSetLayouts = &p.setLayout;
    VkDescriptorSet set = VK_NULL_HANDLE;
    vkAllocateDescriptorSets(g.device, &info, &set);
    return set;
}

void writeSampled(VkDescriptorSet set, uint32_t index, VkImageView view, VkSampler sampler) {
    VkDescriptorImageInfo image{sampler, view, VK_IMAGE_LAYOUT_GENERAL};
    VkWriteDescriptorSet w{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
    w.dstSet = set;
    w.dstBinding = index;
    w.descriptorCount = 1;
    w.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    w.pImageInfo = &image;
    vkUpdateDescriptorSets(g.device, 1, &w, 0, nullptr);
}

void writeStorage(VkDescriptorSet set, uint32_t index, VkImageView view) {
    VkDescriptorImageInfo image{VK_NULL_HANDLE, view, VK_IMAGE_LAYOUT_GENERAL};
    VkWriteDescriptorSet w{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
    w.dstSet = set;
    w.dstBinding = index;
    w.descriptorCount = 1;
    w.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
    w.pImageInfo = &image;
    vkUpdateDescriptorSets(g.device, 1, &w, 0, nullptr);
}

void bindSwapchainSets() {
    writeStorage(g.easuUiSet, 1, g.upscaled.view);
    writeStorage(g.easuVideoSet, 1, g.upscaled.view);
    if (g.a4kReady) {
        writeStorage(g.easuA4kSet, 1, g.upscaled.view);
        if (g.a4k.view) {
            bool direct = (g.rgb.w * 2 == g.boxW && g.rgb.h * 2 == g.boxH);
            writeStorage(g.a4kD2sSet, 2, direct ? g.upscaled.view : g.a4k.view);
        }
    }
    for (uint32_t i = 0; i < g.imageCount; ++i) {
        writeStorage(g.rcasSets[i], 0, g.upscaled.view);
        writeSampled(g.rcasSets[i], 1, g.overlay.view, g.linear);
        writeStorage(g.rcasSets[i], 2, g.views[i]);
    }
    for (uint32_t i = 0; i < g.imageCount; ++i) {
        if (g.rcasVideoDirectSets[i] && g.rgb.view) {
            writeStorage(g.rcasVideoDirectSets[i], 0, g.rgb.view);
            writeSampled(g.rcasVideoDirectSets[i], 1, g.overlay.view, g.linear);
            writeStorage(g.rcasVideoDirectSets[i], 2, g.views[i]);
        }
        if (g.nv12DirectSets[i] && g.luma.view && g.chromaUV.view) {
            writeSampled(g.nv12DirectSets[i], 0, g.luma.view, g.linear);
            writeSampled(g.nv12DirectSets[i], 1, g.chromaUV.view, g.linear);
            writeStorage(g.nv12DirectSets[i], 2, g.views[i]);
            writeSampled(g.nv12DirectSets[i], 3, g.overlay.view, g.linear);
        }
    }
}

bool createPipelines() {
    initPipelineCache();
    VkSamplerCreateInfo s{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    s.addressModeU = s.addressModeV = s.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    s.magFilter = s.minFilter = VK_FILTER_NEAREST;
    if (vkCreateSampler(g.device, &s, nullptr, &g.nearest) != VK_SUCCESS) return false;
    s.magFilter = s.minFilter = VK_FILTER_LINEAR;
    if (vkCreateSampler(g.device, &s, nullptr, &g.linear) != VK_SUCCESS) return false;

    const VkDescriptorType sampled = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, storage = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
    const VkDescriptorSetLayoutBinding yuv[] = {binding(0, sampled), binding(1, sampled), binding(2, sampled),
                                                binding(3, storage)};
    const VkDescriptorSetLayoutBinding nv12[] = {binding(0, sampled), binding(1, sampled), binding(2, storage)};
    const VkDescriptorSetLayoutBinding nv12DirectBindings[] = {binding(0, sampled), binding(1, sampled),
                                                             binding(2, storage), binding(3, sampled)};
    const VkDescriptorSetLayoutBinding easu[] = {binding(0, sampled), binding(1, storage)};
    const VkDescriptorSetLayoutBinding rcas[] = {binding(0, storage), binding(1, sampled), binding(2, storage)};
    if (!createPipeline(g.yuv, kShader_yuv2rgb, sizeof kShader_yuv2rgb, yuv, 4, 28) ||
        !createPipeline(g.nv12, kShader_nv122rgb, sizeof kShader_nv122rgb, nv12, 3, 28) ||
        !createPipeline(g.nv21, kShader_nv212rgb, sizeof kShader_nv212rgb, nv12, 3, 28) ||
        !createPipeline(g.nv12Direct, kShader_nv12_direct, sizeof kShader_nv12_direct, nv12DirectBindings, 4, 44) ||
        !createPipeline(g.easu, kShader_easu, sizeof kShader_easu, easu, 2, 68) ||
        !createPipeline(g.rcas, kShader_rcas, sizeof kShader_rcas, rcas, 3, 48)) {
        XC_LOGE("gpu: the FSR pipelines");
        return false;
    }
    // Anime4K/Restore CNN pipelines are compiled lazily on first use (ensureAnime4kPipelines).
    g.a4kPipelinesAttempted = false;
    g.a4kReady = false;
    g.restoreReady = false;
    savePipelineCache();
    const VkDescriptorPoolSize sizes[] = {{sampled, 80}, {storage, 80}};
    VkDescriptorPoolCreateInfo pool{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    pool.maxSets = 64;
    pool.poolSizeCount = 2;
    pool.pPoolSizes = sizes;
    if (vkCreateDescriptorPool(g.device, &pool, nullptr, &g.descriptors) != VK_SUCCESS) return false;
    g.yuvSet = allocateSet(g.yuv);
    g.nv12Set = allocateSet(g.nv12);
    g.nv21Set = allocateSet(g.nv21);
    g.easuVideoSet = allocateSet(g.easu);
    g.easuUiSet = allocateSet(g.easu);
    for (uint32_t i = 0; i < 8; ++i) g.rcasSets[i] = allocateSet(g.rcas);
    for (uint32_t i = 0; i < 8; ++i) g.rcasVideoDirectSets[i] = allocateSet(g.rcas);
    for (uint32_t i = 0; i < 8; ++i) g.nv12DirectSets[i] = allocateSet(g.nv12Direct);

    // The images every frame uses; the video's come with its first picture.
    const VkImageUsageFlags upload = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    if (!createImage(g.ui, VK_FORMAT_R8G8B8A8_UNORM, kUiW, kUiH, upload | VK_IMAGE_USAGE_TRANSFER_SRC_BIT) ||
        !createImage(g.overlay, VK_FORMAT_R8G8B8A8_UNORM, kUiW, kUiH, upload) ||
        !createImage(g.upscaled, kPictureFormat, g.boxW, g.boxH,
                     VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT) ||
        !createBuffer(g.staging, kUiW * kUiH * 4, VK_BUFFER_USAGE_TRANSFER_SRC_BIT) ||
        !createBuffer(g.overlayStaging, kUiW * kUiH * 4, VK_BUFFER_USAGE_TRANSFER_SRC_BIT)) {
        XC_LOGE("gpu: images and buffers");
        return false;
    }
    writeSampled(g.easuUiSet, 0, g.ui.view, g.linear);
    bindSwapchainSets();
    std::memset(g.overlayStaging.map, 0, g.overlayStaging.size);
    {
        std::lock_guard<std::mutex> lock(g_overlayMutex);
        g_overlayImageInit = false;
        g_overlayDirty = true;  // the first frame clears the overlay image
        g_overlayDirtyRect = {0, 0, static_cast<int>(kUiW), static_cast<int>(kUiH)};
    }
    return true;
}

bool recreateSwapchain() {
    if (!g.wsi.createSurface) return false;
    if (!g.surface) {
        g.needSurface = true;
        return false;
    }
    uint32_t w = 0, h = 0;
    if (g.wsi.getExtent) {
        g.wsi.getExtent(g.wsi.user, w, h);
        if (w == 0 || h == 0) {
            g.needSwapchain = true;
            return false;
        }
    }
    vkDeviceWaitIdle(g.device);
    g.fencePending = false;
    g.frameOpen = false;
    g.lastPresented = UINT32_MAX;
    g.presented = 0;
    g_shownId = 0;
    for (uint32_t i = 0; i < g.imageCount; ++i) {
        if (g.views[i]) vkDestroyImageView(g.device, g.views[i], nullptr);
        g.views[i] = VK_NULL_HANDLE;
    }
    g.imageCount = 0;
    VkSwapchainKHR oldSc = g.swapchain;
    g.swapchain = VK_NULL_HANDLE;
    destroyImage(g.upscaled);
    destroyBuffer(g.readback);
    const bool built = buildSwapchain(false, oldSc);
    if (oldSc) vkDestroySwapchainKHR(g.device, oldSc, nullptr);
    if (!built) {
        g.needSwapchain = true;
        return false;
    }
    if (!createImage(g.upscaled, kPictureFormat, g.boxW, g.boxH,
                     VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT)) {
        g.needSwapchain = true;
        return false;
    }
    bindSwapchainSets();
    g.needSwapchain = false;
    return true;
}

bool doRecreateSurface() {
    if (!g.wsi.createSurface) return false;
    static uint64_t s_lastFailUs = 0;
    const uint64_t nowUs = platform::nowUs();
    if (s_lastFailUs && nowUs - s_lastFailUs < 100'000ull) {
        g.needSurface = true;
        return false;
    }
    uint32_t w = 0, h = 0;
    if (g.wsi.getExtent) {
        g.wsi.getExtent(g.wsi.user, w, h);
        if (w == 0 || h == 0) {
            g.needSurface = true;
            return false;
        }
    }
    vkDeviceWaitIdle(g.device);
    g.fencePending = false;
    g.frameOpen = false;
    g.lastPresented = UINT32_MAX;
    g.presented = 0;
    g_shownId = 0;
    for (uint32_t i = 0; i < g.imageCount; ++i) {
        if (g.views[i]) vkDestroyImageView(g.device, g.views[i], nullptr);
        g.views[i] = VK_NULL_HANDLE;
    }
    g.imageCount = 0;
    if (g.swapchain) {
        vkDestroySwapchainKHR(g.device, g.swapchain, nullptr);
        g.swapchain = VK_NULL_HANDLE;
    }
    destroyImage(g.upscaled);
    destroyBuffer(g.readback);
    if (g.surface) {
        vkDestroySurfaceKHR(g.instance, g.surface, nullptr);
        g.surface = VK_NULL_HANDLE;
    }
    if (!g.wsi.createSurface(g.wsi.user, g.instance, &g.surface) || !g.surface) {
        XC_LOGE("gpu: recreateSurface: window surface creation failed");
        g.needSurface = true;
        s_lastFailUs = platform::nowUs();
        return false;
    }
    VkBool32 supported = VK_FALSE;
    vkGetPhysicalDeviceSurfaceSupportKHR(g.physical, g.family, g.surface, &supported);
    if (!supported) {
        XC_LOGE("gpu: queue family %u does not support surface presentation", g.family);
        if (g.surface) {
            vkDestroySurfaceKHR(g.instance, g.surface, nullptr);
            g.surface = VK_NULL_HANDLE;
        }
        g.needSurface = true;
        s_lastFailUs = platform::nowUs();
        return false;
    }
    if (!buildSwapchain(false)) {
        XC_LOGE("gpu: recreateSurface: buildSwapchain failed");
        if (g.surface) {
            vkDestroySurfaceKHR(g.instance, g.surface, nullptr);
            g.surface = VK_NULL_HANDLE;
        }
        g.needSurface = true;
        s_lastFailUs = platform::nowUs();
        return false;
    }
    if (!createImage(g.upscaled, kPictureFormat, g.boxW, g.boxH,
                     VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT)) {
        XC_LOGE("gpu: recreateSurface: createImage upscaled failed");
        g.needSurface = true;
        s_lastFailUs = platform::nowUs();
        return false;
    }
    bindSwapchainSets();
    g.needSwapchain = false;
    g.needSurface = false;
    s_lastFailUs = 0;
    XC_LOGI("gpu: surface recreated successfully (%ux%u)", g.extent.width, g.extent.height);
    return true;
}

// The video's images, at the picture's size (made again when it changes).
bool videoImages(uint32_t w, uint32_t h) {
    if (g.luma.w == w && g.luma.h == h) return true;
    vkDeviceWaitIdle(g.device);
    destroyImage(g.luma);
    destroyImage(g.chromaU);
    destroyImage(g.chromaV);
    destroyImage(g.chromaUV);
    destroyImage(g.rgb);
    destroyImage(g.features[0]);
    destroyImage(g.features[1]);
    destroyImage(g.a4k);
    const VkImageUsageFlags upload = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    uint32_t cw = (w + 1) / 2, ch = (h + 1) / 2;
    if (!createImage(g.luma, VK_FORMAT_R8_UNORM, w, h, upload) ||
        !createImage(g.chromaU, VK_FORMAT_R8_UNORM, cw, ch, upload) ||
        !createImage(g.chromaV, VK_FORMAT_R8_UNORM, cw, ch, upload) ||
        !createImage(g.chromaUV, VK_FORMAT_R8G8_UNORM, cw, ch, upload) ||
        !createImage(g.rgb, kPictureFormat, w, h,
                     VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT)) {
        XC_LOGE("gpu: video images %ux%u", w, h);
        return false;
    }
    writeSampled(g.yuvSet, 0, g.luma.view, g.linear);  // deband samples between pixels
    writeSampled(g.yuvSet, 1, g.chromaU.view, g.linear);
    writeSampled(g.yuvSet, 2, g.chromaV.view, g.linear);
    writeStorage(g.yuvSet, 3, g.rgb.view);
    writeSampled(g.nv12Set, 0, g.luma.view, g.linear);
    writeSampled(g.nv12Set, 1, g.chromaUV.view, g.linear);
    writeStorage(g.nv12Set, 2, g.rgb.view);
    writeSampled(g.nv21Set, 0, g.luma.view, g.linear);
    writeSampled(g.nv21Set, 1, g.chromaUV.view, g.linear);
    writeStorage(g.nv21Set, 2, g.rgb.view);
    writeSampled(g.easuVideoSet, 0, g.rgb.view, g.linear);
    for (uint32_t i = 0; i < g.imageCount; ++i) {
        if (g.rcasVideoDirectSets[i]) {
            writeStorage(g.rcasVideoDirectSets[i], 0, g.rgb.view);
            writeSampled(g.rcasVideoDirectSets[i], 1, g.overlay.view, g.linear);
            writeStorage(g.rcasVideoDirectSets[i], 2, g.views[i]);
        }
        if (g.nv12DirectSets[i] && g.views[i]) {
            writeSampled(g.nv12DirectSets[i], 0, g.luma.view, g.linear);
            writeSampled(g.nv12DirectSets[i], 1, g.chromaUV.view, g.linear);
            writeStorage(g.nv12DirectSets[i], 2, g.views[i]);
            writeSampled(g.nv12DirectSets[i], 3, g.overlay.view, g.linear);
        }
    }
    XC_LOGI("gpu: video images %ux%u", w, h);
    return true;
}

void ensureAnime4kPipelines() {
    if (g.a4kPipelinesAttempted) return;
    g.a4kPipelinesAttempted = true;
    const uint64_t t0 = platform::nowMs();
    const VkDescriptorType sampled = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, storage = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
    const VkDescriptorSetLayoutBinding conv[] = {binding(0, storage), binding(1, storage)};
    const VkDescriptorSetLayoutBinding d2s[] = {binding(0, storage), binding(1, sampled), binding(2, storage)};
    const uint32_t* code[4] = {kShader_a4k_s_conv0, kShader_a4k_s_conv1, kShader_a4k_s_conv2, kShader_a4k_s_conv3};
    const size_t bytes[4] = {sizeof kShader_a4k_s_conv0, sizeof kShader_a4k_s_conv1, sizeof kShader_a4k_s_conv2,
                             sizeof kShader_a4k_s_conv3};
    g.a4kReady = createPipeline(g.a4kD2s, kShader_a4k_d2s, sizeof kShader_a4k_d2s, d2s, 3, 0);
    for (int i = 0; i < 4 && g.a4kReady; ++i) g.a4kReady = createPipeline(g.a4kConv[i], code[i], bytes[i], conv, 2, 0);
    const uint32_t* rcode[4] = {kShader_a4k_r_conv0, kShader_a4k_r_conv1, kShader_a4k_r_conv2, kShader_a4k_r_conv3};
    const size_t rbytes[4] = {sizeof kShader_a4k_r_conv0, sizeof kShader_a4k_r_conv1, sizeof kShader_a4k_r_conv2,
                              sizeof kShader_a4k_r_conv3};
    g.restoreReady = g.a4kReady;  // it uses the same feature maps
    for (int i = 0; i < 4 && g.restoreReady; ++i)
        g.restoreReady = createPipeline(g.restoreConv[i], rcode[i], rbytes[i], conv, 2, 0);
    if (g.a4kReady) {
        for (int i = 0; i < 4; ++i) g.a4kConvSets[i] = allocateSet(g.a4kConv[i]);
        g.a4kD2sSet = allocateSet(g.a4kD2s);
        g.easuA4kSet = allocateSet(g.easu);
    } else {
        destroyPipeline(g.a4kD2s);
        for (int i = 0; i < 4; ++i) destroyPipeline(g.a4kConv[i]);
    }
    if (g.restoreReady) {
        for (int i = 0; i < 4; ++i) g.restoreSets[i] = allocateSet(g.restoreConv[i]);
    } else {
        for (int i = 0; i < 4; ++i) destroyPipeline(g.restoreConv[i]);
    }
    if (g.a4kReady || g.restoreReady) {
        savePipelineCache();
        XC_LOGI("gpu: lazy-compiled Anime4K/Restore pipelines in %llu ms (a4k=%d restore=%d)",
                static_cast<unsigned long long>(platform::nowMs() - t0),
                g.a4kReady ? 1 : 0, g.restoreReady ? 1 : 0);
    } else {
        XC_LOGD("gpu: no Anime4K pipelines; FSR only");
    }
}

// Lazily allocates Anime4K/Restore FP16 images (~66 MB for features[0..1],
// ~33 MB for 2x a4k at 1080p) only when those shaders are actually enabled.
void ensureAnime4kImages(uint32_t w, uint32_t h, bool needRestore, bool needA4k) {
    if (!needRestore && !needA4k) return;
    ensureAnime4kPipelines();
    const bool wantFeatures = (needRestore && g.restoreReady) || (needA4k && g.a4kReady);
    const bool wantA4k = (needA4k && g.a4kReady);
    const bool hasFeatures = (g.features[0].w == w && g.features[0].h == h &&
                              g.features[1].w == w && g.features[1].h == h);
    const bool hasA4k = (g.a4k.w == w * 2 && g.a4k.h == h * 2);
    if ((!wantFeatures || hasFeatures) && (!wantA4k || hasA4k)) return;

    vkDeviceWaitIdle(g.device);
    if (wantFeatures && !hasFeatures) {
        destroyImage(g.features[0]);
        destroyImage(g.features[1]);
        if (!createImage(g.features[0], VK_FORMAT_R16G16B16A16_SFLOAT, w, h, VK_IMAGE_USAGE_STORAGE_BIT) ||
            !createImage(g.features[1], VK_FORMAT_R16G16B16A16_SFLOAT, w, h, VK_IMAGE_USAGE_STORAGE_BIT)) {
            XC_LOGD("gpu: no Anime4K feature maps; FSR only");
            destroyImage(g.features[0]);
            destroyImage(g.features[1]);
            g.restoreReady = false;
            g.a4kReady = false;
            return;
        }
        if (g.restoreReady) {
            const VkImageView rin[4] = {g.rgb.view, g.features[0].view, g.features[1].view, g.features[0].view};
            const VkImageView rout[4] = {g.features[0].view, g.features[1].view, g.features[0].view, g.rgb.view};
            for (int i = 0; i < 4; ++i) {
                writeStorage(g.restoreSets[i], 0, rin[i]);
                writeStorage(g.restoreSets[i], 1, rout[i]);
            }
        }
        if (g.a4kReady) {
            const VkImageView in[4] = {g.rgb.view, g.features[0].view, g.features[1].view, g.features[0].view};
            const VkImageView out[4] = {g.features[0].view, g.features[1].view, g.features[0].view, g.features[1].view};
            for (int i = 0; i < 4; ++i) {
                writeStorage(g.a4kConvSets[i], 0, in[i]);
                writeStorage(g.a4kConvSets[i], 1, out[i]);
            }
        }
    }
    if (wantA4k && !hasA4k) {
        destroyImage(g.a4k);
        if (!createImage(g.a4k, kPictureFormat, w * 2, h * 2,
                         VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT)) {
            XC_LOGD("gpu: no Anime4K 2x map; FSR only");
            destroyImage(g.a4k);
            g.a4kReady = false;
            return;
        }
        const bool direct = (w * 2 == g.boxW && h * 2 == g.boxH);
        writeStorage(g.a4kD2sSet, 0, g.features[1].view);
        writeSampled(g.a4kD2sSet, 1, g.rgb.view, g.linear);
        writeStorage(g.a4kD2sSet, 2, direct ? g.upscaled.view : g.a4k.view);
        writeSampled(g.easuA4kSet, 0, g.a4k.view, g.linear);
        writeStorage(g.easuA4kSet, 1, g.upscaled.view);
    }
    XC_LOGI("gpu: lazy-allocated %s images (%ux%u)", wantA4k ? "Anime4K+Restore" : "Restore", w, h);
}

// --- frames -------------------------------------------------------------------

// Every image stays in GENERAL; the barriers only order the work across compute, copy and blit.
void barrier(VkImage image, VkImageLayout from, VkImageLayout to) {
    if (g.sync2 && vkCmdPipelineBarrier2) {
        VkImageMemoryBarrier2 b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2};
        b.srcStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_COPY_BIT | VK_PIPELINE_STAGE_2_BLIT_BIT;
        b.srcAccessMask = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT | VK_ACCESS_2_TRANSFER_WRITE_BIT;
        b.dstStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_COPY_BIT | VK_PIPELINE_STAGE_2_BLIT_BIT;
        b.dstAccessMask = VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT |
                          VK_ACCESS_2_SHADER_SAMPLED_READ_BIT | VK_ACCESS_2_TRANSFER_READ_BIT;
        b.oldLayout = from;
        b.newLayout = to;
        b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        b.image = image;
        b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        VkDependencyInfo dep{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
        dep.imageMemoryBarrierCount = 1;
        dep.pImageMemoryBarriers = &b;
        vkCmdPipelineBarrier2(g.cmd, &dep);
        return;
    }
    VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    b.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;
    b.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_READ_BIT;
    b.oldLayout = from;
    b.newLayout = to;
    b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.image = image;
    b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    const VkPipelineStageFlags stages = VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT;
    vkCmdPipelineBarrier(g.cmd, stages, stages, 0, 0, nullptr, 0, nullptr, 1, &b);
}

// Everything before (copies, dispatches) done and visible to what follows.
void memoryBarrier() {
    if (g.sync2 && vkCmdPipelineBarrier2) {
        VkMemoryBarrier2 b{VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};
        b.srcStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_COPY_BIT | VK_PIPELINE_STAGE_2_BLIT_BIT;
        b.srcAccessMask = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT | VK_ACCESS_2_TRANSFER_WRITE_BIT;
        b.dstStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_COPY_BIT | VK_PIPELINE_STAGE_2_BLIT_BIT;
        b.dstAccessMask = VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT |
                          VK_ACCESS_2_SHADER_SAMPLED_READ_BIT | VK_ACCESS_2_TRANSFER_READ_BIT;
        VkDependencyInfo dep{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
        dep.memoryBarrierCount = 1;
        dep.pMemoryBarriers = &b;
        vkCmdPipelineBarrier2(g.cmd, &dep);
        return;
    }
    VkMemoryBarrier b{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    b.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;
    b.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_READ_BIT;
    const VkPipelineStageFlags stages = VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT;
    vkCmdPipelineBarrier(g.cmd, stages, stages, 0, 1, &b, 0, nullptr, 0, nullptr);
}

void copyToImage(const Buffer& src, size_t offset, uint32_t rowTexels, const Image& dst) {
    barrier(dst.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL);
    VkBufferImageCopy copy{};
    copy.bufferOffset = offset;
    copy.bufferRowLength = rowTexels;
    copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    copy.imageExtent = {dst.w, dst.h, 1};
    vkCmdCopyBufferToImage(g.cmd, src.buffer, dst.image, VK_IMAGE_LAYOUT_GENERAL, 1, &copy);
}

uint32_t asBits(float f) {
    uint32_t u;
    std::memcpy(&u, &f, 4);
    return u;
}

// Waits for the previous frame, acquires an image and starts recording.
bool beginFrame(bool wait) {
    if (!g.ready) return false;
    if (g.fencePending) {
        // The previous frame's GPU work, a few ms at most: bounded, so a hung
        // GPU or display costs this frame (drawn on a later call) instead of
        // freezing the video thread and, through the frame mutex, the app.
        const uint64_t f0 = platform::nowUs();
        const VkResult fr = vkWaitForFences(g.device, 1, &g.fence, VK_TRUE, kGpuWaitNs);
        const uint64_t fWaited = platform::nowUs() - f0;
        g_fenceWaitUs += fWaited;
        g_fenceWaitMaxUs = std::max(g_fenceWaitMaxUs, fWaited);
        if (fr == VK_TIMEOUT) {
            if (g_gpuTimeouts++ % 60 == 0) XC_LOGW("gpu: the previous frame is still not done after 250 ms (%u times)", g_gpuTimeouts);
            return false;
        }
        g.fencePending = false;
    }
    if (g.frameOpen) return true;  // drawn twice without a present: draw over it
    g.recordingSlot = -1;
    if (g.wsi.getExtent) {
        uint32_t w = 0, h = 0;
        g.wsi.getExtent(g.wsi.user, w, h);
        if (w == 0 || h == 0) return false;
        if (w != g.extent.width || h != g.extent.height) g.needSwapchain = true;
    }
    if (g_mailbox != g_mailboxBuilt) g.needSwapchain = true;  // setMailbox() changed it
    if (g.upscaled.image && (g.boxW != g.upscaled.w || g.boxH != g.upscaled.h)) g.needSwapchain = true;
    if (!g.surface) g.needSurface = true;
    if (!g.swapchain) g.needSwapchain = true;

    if (g.needSurface && g.wsi.createSurface) {
        if (!doRecreateSurface()) return false;
    }
    if (g.needSwapchain && !recreateSwapchain()) return false;
    if (!g.swapchain || g.imageCount == 0) return false;
    if (g.presentWait && g.presented) {
        if (!g_noPresentWait) {
            // The frame before on the screen first (at most 50 ms, then go on).
            if (vkWaitForPresentKHR(g.device, g.swapchain, g.presented, 50'000'000ull) == VK_SUCCESS) {
                g_shownAtUs = platform::nowUs();
                g_shownId = g.presented;
            }
        } else {
            // Not pacing (for comparison): the newest frame already shown.
            for (uint64_t id = g.presented; id > g_shownId; --id)
                if (vkWaitForPresentKHR(g.device, g.swapchain, id, 0) == VK_SUCCESS) {
                    g_shownAtUs = platform::nowUs();
                    g_shownId = id;
                    break;
                }
        }
    }
    uint64_t t0 = platform::nowUs();
    VkResult r = vkAcquireNextImageKHR(g.device, g.swapchain, wait ? kGpuWaitNs : 0, g.acquired, VK_NULL_HANDLE,
                                       &g.frameIndex);
    if ((r == VK_ERROR_OUT_OF_DATE_KHR || r == VK_ERROR_SURFACE_LOST_KHR) && g.wsi.createSurface) {
        if (r == VK_ERROR_SURFACE_LOST_KHR) {
            XC_LOGW("gpu: acquire returned VK_ERROR_SURFACE_LOST_KHR; recreating surface");
            g.needSurface = true;
            if (!doRecreateSurface()) return false;
        } else {
            g.needSwapchain = true;
            if (!recreateSwapchain()) return false;
        }
        if (!g.swapchain || g.imageCount == 0) return false;
        r = vkAcquireNextImageKHR(g.device, g.swapchain, wait ? kGpuWaitNs : 0, g.acquired, VK_NULL_HANDLE,
                                  &g.frameIndex);
    }
    if (r == VK_ERROR_SURFACE_LOST_KHR && g.wsi.createSurface) {
        g.needSurface = true;
        return false;
    }
    if (r == VK_TIMEOUT && wait && g_gpuTimeouts++ % 60 == 0)
        XC_LOGW("gpu: no free image after 250 ms (%u times)", g_gpuTimeouts);
    if (r == VK_NOT_READY || r == VK_TIMEOUT) return false;
    if (r == VK_SUBOPTIMAL_KHR) {
        if (!g.suboptimalExpected) {
            g.needSwapchain = true;
        } else if (g.wsi.getExtent) {
            uint32_t w = 0, h = 0;
            g.wsi.getExtent(g.wsi.user, w, h);
            if ((w > 0 && h > 0) && (w != g.extent.width || h != g.extent.height)) {
                g.needSwapchain = true;
            }
        }
    }
    uint64_t waited = platform::nowUs() - t0;
    g_acquireWaitUs += waited;
    g_acquireWaitMaxUs = std::max(g_acquireWaitMaxUs, waited);
    if (++g_acquires == 600) {
        XC_LOGI("gpu: %u-image swapchain, last 600 frames waited %.2f ms on average (max %.2f) for a free image, fence %.2f/%.2f ms, present %.2f/%.2f ms",
                g.imageCount, g_acquireWaitUs / 600000.0, g_acquireWaitMaxUs / 1000.0,
                g_fenceWaitUs / 600000.0, g_fenceWaitMaxUs / 1000.0,
                g_presentWaitUs / 600000.0, g_presentWaitMaxUs / 1000.0);
        g_acquires = g_acquireWaitUs = g_acquireWaitMaxUs = 0;
        g_fenceWaitUs = g_fenceWaitMaxUs = 0;
        g_presentWaitUs = g_presentWaitMaxUs = 0;
    }
    if (r != VK_SUCCESS && r != VK_SUBOPTIMAL_KHR) return fail("vkAcquireNextImageKHR", r);
    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkResetCommandBuffer(g.cmd, 0);
    vkBeginCommandBuffer(g.cmd, &begin);
    g.frameOpen = true;
    return true;
}

// `input` (the RGB picture, w x h) upscaled with EASU, sharpened with RCAS,
// the overlay on top, into the acquired image.
// Anime4K Restore on the RGB picture, in place.
void recordRestore(uint32_t w, uint32_t h) {
    if (!g.restoreReady || g.features[0].w != w || g.features[0].h != h) return;
    barrier(g.features[0].image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL);
    barrier(g.features[1].image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL);
    for (int i = 0; i < 4; ++i) {
        vkCmdBindPipeline(g.cmd, VK_PIPELINE_BIND_POINT_COMPUTE, g.restoreConv[i].pipeline);
        vkCmdBindDescriptorSets(g.cmd, VK_PIPELINE_BIND_POINT_COMPUTE, g.restoreConv[i].layout, 0, 1, &g.restoreSets[i],
                                0, nullptr);
        vkCmdDispatch(g.cmd, (w + 7) / 8, (h + 7) / 8, 1);
        memoryBarrier();
    }
}

// Anime4K x2 into `upscaled` when the 16:9 display box is 2x the stream, else
// into `g.a4k` (2*w x 2*h) so EASU scales that 2x image to the display box.
bool recordAnime4K(uint32_t w, uint32_t h, bool& direct) {
    if (!g.a4kReady || g.features[0].w != w || g.features[0].h != h || g.a4k.w != w * 2) return false;
    direct = (w * 2 == g.boxW && h * 2 == g.boxH);
    barrier(g.features[0].image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL);
    barrier(g.features[1].image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL);
    for (int i = 0; i < 4; ++i) {
        vkCmdBindPipeline(g.cmd, VK_PIPELINE_BIND_POINT_COMPUTE, g.a4kConv[i].pipeline);
        vkCmdBindDescriptorSets(g.cmd, VK_PIPELINE_BIND_POINT_COMPUTE, g.a4kConv[i].layout, 0, 1, &g.a4kConvSets[i], 0,
                                nullptr);
        vkCmdDispatch(g.cmd, (w + 7) / 8, (h + 7) / 8, 1);
        memoryBarrier();
    }
    barrier(direct ? g.upscaled.image : g.a4k.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL);
    vkCmdBindPipeline(g.cmd, VK_PIPELINE_BIND_POINT_COMPUTE, g.a4kD2s.pipeline);
    vkCmdBindDescriptorSets(g.cmd, VK_PIPELINE_BIND_POINT_COMPUTE, g.a4kD2s.layout, 0, 1, &g.a4kD2sSet, 0, nullptr);
    vkCmdDispatch(g.cmd, (w * 2 + 7) / 8, (h * 2 + 7) / 8, 1);
    memoryBarrier();
    return true;
}

void recordUpscale(VkDescriptorSet easuSet, uint32_t w, uint32_t h, int sharpness, bool overlay, bool ai = false) {
    bool direct = false;
    const bool video = easuSet != g.easuUiSet;
    const bool legacy8 = video && g_legacy8;
    if (ai && recordAnime4K(w, h, direct)) {
        if (!direct) {
            easuSet = g.easuA4kSet;
            w *= 2, h *= 2;
        }
    }
    const bool directVideo1to1 = (video && w == g.boxW && h == g.boxH);
    // Downscale fast path (e.g. 720p -> 480p on compact handhelds): skip FSR EASU + RCAS
    // 16-bit float passes and blit g.rgb directly to the swapchain with linear filtering.
    // Cuts >65% GPU/RAM bandwidth on shared-memory SoCs (RK3568) while preserving 16:9 / Stretch / Zoom.
    if (video && !overlay && !legacy8 && !ai && !direct && w >= g.boxW && h >= g.boxH && g.boxW > 0 && g.boxH > 0) {
        barrier(g.images[g.frameIndex], VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
        if (g_viewport.x > 0 || g_viewport.y > 0 || g_viewport.w < g.extent.width || g_viewport.h < g.extent.height) {
            VkClearColorValue black{{0.0f, 0.0f, 0.0f, 1.0f}};
            VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
            vkCmdClearColorImage(g.cmd, g.images[g.frameIndex], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &black, 1, &range);
        }
        int32_t sx0 = 0, sy0 = 0, sx1 = static_cast<int32_t>(w), sy1 = static_cast<int32_t>(h);
        if (g_streamAspect.load(std::memory_order_relaxed) == 2) {
            float srcAspect = static_cast<float>(w) / static_cast<float>(h);
            float dstAspect = static_cast<float>(g.boxW) / static_cast<float>(g.boxH);
            if (srcAspect > dstAspect + 0.01f) {
                int32_t cropW = static_cast<int32_t>(std::lround(static_cast<float>(h) * dstAspect));
                sx0 = std::max<int32_t>(0, (static_cast<int32_t>(w) - cropW) / 2);
                sx1 = std::min<int32_t>(static_cast<int32_t>(w), sx0 + cropW);
            } else if (dstAspect > srcAspect + 0.01f) {
                int32_t cropH = static_cast<int32_t>(std::lround(static_cast<float>(w) / dstAspect));
                sy0 = std::max<int32_t>(0, (static_cast<int32_t>(h) - cropH) / 2);
                sy1 = std::min<int32_t>(static_cast<int32_t>(h), sy0 + cropH);
            }
        }
        VkImageBlit blit{};
        blit.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        blit.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        blit.srcOffsets[0] = {sx0, sy0, 0};
        blit.srcOffsets[1] = {sx1, sy1, 1};
        blit.dstOffsets[0] = {g_viewport.x, g_viewport.y, 0};
        blit.dstOffsets[1] = {g_viewport.x + static_cast<int32_t>(g_viewport.w),
                              g_viewport.y + static_cast<int32_t>(g_viewport.h), 1};
        vkCmdBlitImage(g.cmd, g.rgb.image, VK_IMAGE_LAYOUT_GENERAL, g.images[g.frameIndex],
                       VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &blit, VK_FILTER_LINEAR);
        barrier(g.images[g.frameIndex], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR);
        return;
    }
    if (!direct && !directVideo1to1) {
        if (w == g.boxW && h == g.boxH) {
            // 1:1 match: copy RGB/UI directly to upscaled, bypassing EASU computation.
            VkImage srcImage = (easuSet == g.easuUiSet) ? g.ui.image : g.rgb.image;
            barrier(g.upscaled.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL);
            VkImageCopy copyRegion{};
            copyRegion.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
            copyRegion.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
            copyRegion.extent = {w, h, 1};
            if (video) {
                vkCmdCopyImage(g.cmd, srcImage, VK_IMAGE_LAYOUT_GENERAL,
                               g.upscaled.image, VK_IMAGE_LAYOUT_GENERAL, 1, &copyRegion);
            } else {
                // The menus are 8-bit: a copy can't change the format, a blit can.
                VkImageBlit blit{};
                blit.srcSubresource = copyRegion.srcSubresource;
                blit.dstSubresource = copyRegion.dstSubresource;
                blit.srcOffsets[1] = {static_cast<int32_t>(w), static_cast<int32_t>(h), 1};
                blit.dstOffsets[1] = blit.srcOffsets[1];
                vkCmdBlitImage(g.cmd, srcImage, VK_IMAGE_LAYOUT_GENERAL, g.upscaled.image, VK_IMAGE_LAYOUT_GENERAL, 1,
                               &blit, VK_FILTER_NEAREST);
            }
            memoryBarrier();
        } else {
            // EASU constants (FsrEasuCon): supports 16:9, Stretch (fill), and Zoom (centered crop).
            float ow = static_cast<float>(g.boxW), oh = static_cast<float>(g.boxH);
            float iw = static_cast<float>(w), ih = static_cast<float>(h);
            float scaleX = iw / ow, scaleY = ih / oh;
            float offX = 0.5f * scaleX - 0.5f, offY = 0.5f * scaleY - 0.5f;
            if (video && g_streamAspect.load(std::memory_order_relaxed) == 2 && oh > 0.0f && ih > 0.0f) {
                float srcAspect = iw / ih;
                float dstAspect = ow / oh;
                if (srcAspect > dstAspect + 0.01f) {
                    // Crop left/right edges evenly to fill 4:3 without stretching
                    float cropW = ih * dstAspect;
                    scaleX = cropW / ow;
                    offX = (iw - cropW) * 0.5f + 0.5f * scaleX - 0.5f;
                } else if (dstAspect > srcAspect + 0.01f) {
                    // Crop top/bottom evenly to fill ultrawide without stretching
                    float cropH = iw / dstAspect;
                    scaleY = cropH / oh;
                    offY = (ih - cropH) * 0.5f + 0.5f * scaleY - 0.5f;
                }
            } else if (!video && !g_uiFullFrame.load(std::memory_order_relaxed) && g.boxW <= 960 && g.boxW * 9 < g.boxH * 16 && oh > 0.0f && ih > 0.0f) {
                // Compact 4:3 UI/Loft mode: present the centered 4:3 slice (1440x1080 logical)
                // with 1:1 square pixels so fonts, game covers, and Loft sprites are never squashed.
                float srcAspect = iw / ih;
                float dstAspect = ow / oh;
                if (srcAspect > dstAspect + 0.01f) {
                    float cropW = ih * dstAspect;
                    scaleX = cropW / ow;
                    offX = (iw - cropW) * 0.5f + 0.5f * scaleX - 0.5f;
                }
            }
            uint32_t easu[17] = {asBits(scaleX), asBits(scaleY), asBits(offX), asBits(offY),
                                 asBits(1.0f / iw), asBits(1.0f / ih), asBits(1.0f / iw), asBits(-1.0f / ih),
                                 asBits(-1.0f / iw), asBits(2.0f / ih), asBits(1.0f / iw), asBits(2.0f / ih),
                                 asBits(0.0f / iw), asBits(4.0f / ih), 0, 0, legacy8 ? 1u : 0u};
            barrier(g.upscaled.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL);
            vkCmdBindPipeline(g.cmd, VK_PIPELINE_BIND_POINT_COMPUTE, g.easu.pipeline);
            vkCmdBindDescriptorSets(g.cmd, VK_PIPELINE_BIND_POINT_COMPUTE, g.easu.layout, 0, 1, &easuSet, 0, nullptr);
            vkCmdPushConstants(g.cmd, g.easu.layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof easu, easu);
            vkCmdDispatch(g.cmd, (g.boxW + 7) / 8, (g.boxH + 7) / 8, 1);
            memoryBarrier();
        }
    }

    // RCAS (FsrRcasCon): sharpness in stops, 0 = the most.
    float stops = sharpness >= 256 ? 0.2f : sharpness >= 176 ? 0.5f : sharpness > 0 ? 1.0f : 2.0f;
    float linear = std::exp2(-stops);
    struct {
        uint32_t con[4];
        uint32_t sharpen;
        float opacity;
        float dither;  // the video only: the menus are 8-bit already
        uint32_t quant8;
        int32_t vpX, vpY, vpW, vpH;
    } rcas{{asBits(linear), 0, 0, 0}, sharpness > 0 ? 1u : 0u, overlay ? 1.0f : 0.0f,
           video && !legacy8 ? 1.0f : 0.0f, legacy8 ? 1u : 0u,
           g_viewport.x, g_viewport.y, static_cast<int32_t>(g_viewport.w), static_cast<int32_t>(g_viewport.h)};
    barrier(g.images[g.frameIndex], VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL);
    vkCmdBindPipeline(g.cmd, VK_PIPELINE_BIND_POINT_COMPUTE, g.rcas.pipeline);
    const VkDescriptorSet* rcasSetsToBind = (directVideo1to1 && g.rcasVideoDirectSets[g.frameIndex])
                                                ? &g.rcasVideoDirectSets[g.frameIndex]
                                                : &g.rcasSets[g.frameIndex];
    vkCmdBindDescriptorSets(g.cmd, VK_PIPELINE_BIND_POINT_COMPUTE, g.rcas.layout, 0, 1, rcasSetsToBind, 0,
                            nullptr);
    vkCmdPushConstants(g.cmd, g.rcas.layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof rcas, &rcas);
    vkCmdDispatch(g.cmd, (g.extent.width + 7) / 8, (g.extent.height + 7) / 8, 1);
    barrier(g.images[g.frameIndex], VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR);
}

// The overlay image, when setOverlay() changed it.
void recordOverlay(bool& shown) {
    std::lock_guard<std::mutex> lock(g_overlayMutex);
    shown = g_overlayShown;
    if (!g_overlayDirty) return;
    const OverlayRect r = g_overlayDirtyRect;
    const bool fullUpload = !g_overlayImageInit ||
                            (r.x == 0 && r.y == 0 && r.w == static_cast<int>(kUiW) && r.h == static_cast<int>(kUiH));
    if (fullUpload) {
        std::memcpy(g.overlayStaging.map, g_overlayPixels.data(), g.overlayStaging.size);
        copyToImage(g.overlayStaging, 0, kUiW, g.overlay);
        g_overlayImageInit = true;
    } else if (!r.empty()) {
        const size_t rowBytes = static_cast<size_t>(r.w) * sizeof(uint32_t);
        for (int row = 0; row < r.h; ++row) {
            const uint32_t* src = g_overlayPixels.data() + static_cast<size_t>(r.y + row) * kUiW + r.x;
            std::memcpy(g.overlayStaging.map + static_cast<size_t>(row) * rowBytes, src, rowBytes);
        }
        // Preserve untouched regions of g.overlay across tiled GPUs (never UNDEFINED).
        barrier(g.overlay.image, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL);
        VkBufferImageCopy copy{};
        copy.bufferOffset = 0;
        copy.bufferRowLength = static_cast<uint32_t>(r.w);
        copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        copy.imageOffset = {r.x, r.y, 0};
        copy.imageExtent = {static_cast<uint32_t>(r.w), static_cast<uint32_t>(r.h), 1};
        vkCmdCopyBufferToImage(g.cmd, g.overlayStaging.buffer, g.overlay.image, VK_IMAGE_LAYOUT_GENERAL, 1, &copy);
    }
    g_overlayDirty = false;
    g_overlayDirtyRect = {};
}

}  // namespace

bool init(const Wsi& wsi) {
    if (g.ready) return true;
    g.wsi = wsi;
    uint64_t t0 = platform::nowMs();
    if (!createInstance() || !createDevice() || !createSwapchain() || !createCommands() || !createPipelines()) {
        shutdown();
        return false;
    }
    g.ready = true;
    XC_LOGI("gpu: ready in %llu ms", static_cast<unsigned long long>(platform::nowMs() - t0));
    return true;
}

void shutdown() {
    if (g.device) {
        if (vkDeviceWaitIdle) vkDeviceWaitIdle(g.device);
        for (Image* img : {&g.luma, &g.chromaU, &g.chromaV, &g.chromaUV, &g.rgb, &g.features[0], &g.features[1], &g.a4k, &g.ui,
                           &g.upscaled, &g.overlay})
            destroyImage(*img);
        for (Buffer* buf : {&g.staging, &g.overlayStaging, &g.readback}) destroyBuffer(*buf);
        for (Buffer& slot : g.videoSlot) destroyBuffer(slot);
        if (g.descriptors && vkDestroyDescriptorPool) vkDestroyDescriptorPool(g.device, g.descriptors, nullptr);
        for (Pipeline* p : {&g.yuv, &g.nv12, &g.nv21, &g.nv12Direct, &g.easu, &g.rcas, &g.a4kD2s}) destroyPipeline(*p);
        for (int i = 0; i < 4; ++i) {
            destroyPipeline(g.a4kConv[i]);
            destroyPipeline(g.restoreConv[i]);
        }
        if (g.pipelineCache && vkDestroyPipelineCache) vkDestroyPipelineCache(g.device, g.pipelineCache, nullptr);
        if (g.nearest && vkDestroySampler) vkDestroySampler(g.device, g.nearest, nullptr);
        if (g.linear && vkDestroySampler) vkDestroySampler(g.device, g.linear, nullptr);
        if (g.acquired && vkDestroySemaphore) vkDestroySemaphore(g.device, g.acquired, nullptr);
        if (g.rendered && vkDestroySemaphore) vkDestroySemaphore(g.device, g.rendered, nullptr);
        if (g.fence && vkDestroyFence) vkDestroyFence(g.device, g.fence, nullptr);
        if (g.pool && vkDestroyCommandPool) vkDestroyCommandPool(g.device, g.pool, nullptr);
        for (uint32_t i = 0; i < g.imageCount; ++i)
            if (g.views[i] && vkDestroyImageView) vkDestroyImageView(g.device, g.views[i], nullptr);
        if (g.swapchain && vkDestroySwapchainKHR) vkDestroySwapchainKHR(g.device, g.swapchain, nullptr);
        if (vkDestroyDevice) vkDestroyDevice(g.device, nullptr);
    }
    if (g.instance) {
        if (g.surface && vkDestroySurfaceKHR) vkDestroySurfaceKHR(g.instance, g.surface, nullptr);
        if (vkDestroyInstance) vkDestroyInstance(g.instance, nullptr);
    }
    g = State{};
    g_shownId = 0, g_shownAtUs = 0;
    g_acquires = g_acquireWaitUs = g_acquireWaitMaxUs = 0;
    g_fenceWaitUs = g_fenceWaitMaxUs = 0;
    g_presentWaitUs = g_presentWaitMaxUs = 0;
    {
        std::lock_guard<std::mutex> lock(g_overlayMutex);
        g_overlayImageInit = false;
        g_overlayPrevRect = {};
        g_overlayDirtyRect = {0, 0, static_cast<int>(kUiW), static_cast<int>(kUiH)};
    }
}

bool ready() { return g.ready; }

bool videoSlots(size_t bytes, uint8_t* out[2]) {
    out[0] = out[1] = nullptr;
    if (!g.ready) return false;
    for (int i = 0; i < 2; ++i) {
        Buffer& b = g.videoSlot[i];
        // Made once, kept for the app's life: a decoder holds their addresses.
        if (b.map && b.size >= bytes) continue;
        if (b.map) return false;  // smaller than asked: not remade under a decoder
        if (!createBuffer(b, bytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT)) {
            XC_LOGW("gpu: no video slot of %zu bytes", bytes);
            return false;
        }
    }
    out[0] = g.videoSlot[0].map;
    out[1] = g.videoSlot[1].map;
    return true;
}

bool videoSlots3(size_t bytes, uint8_t* out[3]) {
    out[0] = out[1] = out[2] = nullptr;
    if (!g.ready) return false;
    for (int i = 0; i < 3; ++i) {
        Buffer& b = g.videoSlot[i];
        if (b.map && b.size >= bytes) continue;
        if (b.map) return false;
        if (!createBuffer(b, bytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT)) {
            XC_LOGW("gpu: no 3-slot video buffer of %zu bytes (slot %d)", bytes, i);
            return false;
        }
    }
    out[0] = g.videoSlot[0].map;
    out[1] = g.videoSlot[1].map;
    out[2] = g.videoSlot[2].map;
    return true;
}

bool waitVideoSlotReady(const uint8_t* p) {
    const int slot = slotOf(p);
    if (slot < 0 || !g.fencePending || g.inflightSlot != slot) return true;
    // The frame in flight still copies from this slot (frames came at once):
    // its GPU work first, bounded as in beginFrame().
    if (vkWaitForFences(g.device, 1, &g.fence, VK_TRUE, kGpuWaitNs) == VK_SUCCESS) {
        g.fencePending = false;
        g.inflightSlot = -1;
        return true;
    }
    return false;
}

void waitVideoSlot(const uint8_t* p) {
    (void)waitVideoSlotReady(p);
}

bool drawYuv420(const uint8_t* y, const uint8_t* u, const uint8_t* v, int strideY, int strideU, int strideV,
                int width, int height, bool wait) {
    if (width <= 0 || height <= 0) return false;
    size_t ySize = static_cast<size_t>(strideY) * height, cSize = static_cast<size_t>(strideU) * ((height + 1) / 2);
    size_t vSize = static_cast<size_t>(strideV) * ((height + 1) / 2);
    const int slot = slotOf(y);
    const bool fromSlot = (slot >= 0 && slotOf(y + ySize - 1) == slot && slotOf(u) == slot &&
                           slotOf(u + cSize - 1) == slot && slotOf(v) == slot && slotOf(v + vSize - 1) == slot);
    if (!fromSlot && ySize + cSize + vSize > g.staging.size) return false;
    if (!beginFrame(wait)) return false;
    if (!videoImages(static_cast<uint32_t>(width), static_cast<uint32_t>(height))) return false;
    ensureAnime4kImages(static_cast<uint32_t>(width), static_cast<uint32_t>(height), g_restore, g_upscaler == 1);
    if (fromSlot) {
        const Buffer& b = g.videoSlot[slot];
        copyToImage(b, static_cast<size_t>(y - b.map), static_cast<uint32_t>(strideY), g.luma);
        copyToImage(b, static_cast<size_t>(u - b.map), static_cast<uint32_t>(strideU), g.chromaU);
        copyToImage(b, static_cast<size_t>(v - b.map), static_cast<uint32_t>(strideV), g.chromaV);
        g.recordingSlot = slot;
    } else {
        std::memcpy(g.staging.map, y, ySize);
        std::memcpy(g.staging.map + ySize, u, cSize);
        std::memcpy(g.staging.map + ySize + cSize, v, vSize);
        copyToImage(g.staging, 0, static_cast<uint32_t>(strideY), g.luma);
        copyToImage(g.staging, ySize, static_cast<uint32_t>(strideU), g.chromaU);
        copyToImage(g.staging, ySize + cSize, static_cast<uint32_t>(strideV), g.chromaV);
    }
    bool overlay = false;
    recordOverlay(overlay);
    barrier(g.rgb.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL);
    memoryBarrier();  // the planes copied
    vkCmdBindPipeline(g.cmd, VK_PIPELINE_BIND_POINT_COMPUTE, g.yuv.pipeline);
    vkCmdBindDescriptorSets(g.cmd, VK_PIPELINE_BIND_POINT_COMPUTE, g.yuv.layout, 0, 1, &g.yuvSet, 0, nullptr);
    // Deband: low smooths steps up to ~2 code values in one pass, high up
    // to ~4 in two (libplacebo's defaults are close to low).
    int deband = g_deband;
    struct {
        uint32_t iterations;
        float threshold, radius, grain;
        uint32_t frame, quant8, chromaGuide;
    } yuvPc{deband >= 2 ? 2u : deband == 1 ? 1u : 0u, deband >= 2 ? 0.016f : 0.008f, 16.0f,
            0.0f, ++g_frame, g_legacy8 ? 1u : 0u, g_chromaGuide ? 1u : 0u};
    vkCmdPushConstants(g.cmd, g.yuv.layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof yuvPc, &yuvPc);
    vkCmdDispatch(g.cmd, (g.rgb.w + 7) / 8, (g.rgb.h + 7) / 8, 1);
    memoryBarrier();
    if (g_restore) recordRestore(g.rgb.w, g.rgb.h);
    recordUpscale(g.easuVideoSet, g.rgb.w, g.rgb.h, g_sharpness, overlay, g_upscaler == 1);
    return true;
}

bool drawNv12(const uint8_t* y, const uint8_t* uv, int strideY, int strideUV,
              int width, int height, bool wait, bool isNv21) {
    if (!y || !uv || width <= 0 || height <= 0 || strideY < width || strideUV < width) return false;
    size_t ySize = static_cast<size_t>(strideY) * height;
    size_t uvSize = static_cast<size_t>(strideUV) * ((height + 1) / 2);
    const int slot = slotOf(y);
    const bool fromSlot = (slot >= 0 && slotOf(uv + uvSize - 1) == slot && slotOf(y + ySize - 1) == slot);
    if (!fromSlot && ySize + uvSize > g.staging.size) return false;
    if (!beginFrame(wait)) return false;
    if (!videoImages(static_cast<uint32_t>(width), static_cast<uint32_t>(height))) return false;
    ensureAnime4kImages(static_cast<uint32_t>(width), static_cast<uint32_t>(height), g_restore, g_upscaler == 1);
    // A picture the decoder wrote into a video slot is copied to
    // the images from there: no CPU copy.
    if (fromSlot) {
        const Buffer& b = g.videoSlot[slot];
        copyToImage(b, static_cast<size_t>(y - b.map), static_cast<uint32_t>(strideY), g.luma);
        copyToImage(b, static_cast<size_t>(uv - b.map), static_cast<uint32_t>(strideUV / 2), g.chromaUV);
        g.recordingSlot = slot;
    } else {
        std::memcpy(g.staging.map, y, ySize);
        std::memcpy(g.staging.map + ySize, uv, uvSize);
        copyToImage(g.staging, 0, static_cast<uint32_t>(strideY), g.luma);
        copyToImage(g.staging, ySize, static_cast<uint32_t>(strideUV / 2), g.chromaUV);
    }
    bool overlay = false;
    recordOverlay(overlay);
    // Fused single-pass NV12/NV21 -> swapchain downscale (e.g. 720p -> 480p on compact handhelds):
    // skips intermediate FP16 g.rgb write/read (~884 MB/s DRAM @ 720p60) and vkCmdBlitImage,
    // preserving 16:9 letterbox, Stretch, Zoom, and overlay compositing identically in one compute pass.
    if (!g_legacy8 && g_upscaler != 1 && !g_restore && g_deband == 0 && g_sharpness == 0 &&
        g.luma.w >= g.boxW && g.luma.h >= g.boxH && g.boxW > 0 && g.boxH > 0 &&
        g.nv12Direct.pipeline && g.nv12DirectSets[g.frameIndex]) {
        static bool loggedDirect = false;
        if (!loggedDirect) {
            loggedDirect = true;
            XC_LOGI("gpu: fused nv12Direct active (%ux%u -> %ux%u, overlay=%d)",
                    g.luma.w, g.luma.h, g.boxW, g.boxH, overlay ? 1 : 0);
        }
        const float fw = static_cast<float>(g.luma.w);
        const float fh = static_cast<float>(g.luma.h);
        float sx0 = 0.0f, sy0 = 0.0f, sw = fw, sh = fh;
        if (g_streamAspect.load(std::memory_order_relaxed) == 2) {
            const float srcAspect = fw / fh;
            const float dstAspect = static_cast<float>(g.boxW) / static_cast<float>(g.boxH);
            if (srcAspect > dstAspect + 0.01f) {
                sw = fh * dstAspect;
                sx0 = std::max(0.0f, (fw - sw) * 0.5f);
            } else if (dstAspect > srcAspect + 0.01f) {
                sh = fw / dstAspect;
                sy0 = std::max(0.0f, (fh - sh) * 0.5f);
            }
        }
        struct {
            int32_t vpX, vpY, vpW, vpH;
            float sx0, sy0, sw, sh;
            uint32_t swapUV;
            float dither;
            float overlayOpacity;
        } directPc{g_viewport.x, g_viewport.y, static_cast<int32_t>(g_viewport.w), static_cast<int32_t>(g_viewport.h),
                   sx0, sy0, sw, sh, isNv21 ? 1u : 0u, 1.0f, overlay ? 1.0f : 0.0f};
        memoryBarrier();  // make plane/overlay copies visible to compute sampled reads
        barrier(g.images[g.frameIndex], VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL);
        vkCmdBindPipeline(g.cmd, VK_PIPELINE_BIND_POINT_COMPUTE, g.nv12Direct.pipeline);
        vkCmdBindDescriptorSets(g.cmd, VK_PIPELINE_BIND_POINT_COMPUTE, g.nv12Direct.layout, 0, 1,
                                &g.nv12DirectSets[g.frameIndex], 0, nullptr);
        vkCmdPushConstants(g.cmd, g.nv12Direct.layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof directPc, &directPc);
        vkCmdDispatch(g.cmd, (g.extent.width + 7) / 8, (g.extent.height + 7) / 8, 1);
        barrier(g.images[g.frameIndex], VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR);
        return true;
    }
    barrier(g.rgb.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL);
    memoryBarrier();  // the planes copied
    const Pipeline& pipe = isNv21 ? g.nv21 : g.nv12;
    const VkDescriptorSet& dset = isNv21 ? g.nv21Set : g.nv12Set;
    vkCmdBindPipeline(g.cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipe.pipeline);
    vkCmdBindDescriptorSets(g.cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipe.layout, 0, 1, &dset, 0, nullptr);
    int deband = g_deband;
    struct {
        uint32_t iterations;
        float threshold, radius, grain;
        uint32_t frame, quant8, chromaGuide;
    } yuvPc{deband >= 2 ? 2u : deband == 1 ? 1u : 0u, deband >= 2 ? 0.016f : 0.008f, 16.0f,
            0.0f, ++g_frame, g_legacy8 ? 1u : 0u, g_chromaGuide ? 1u : 0u};
    vkCmdPushConstants(g.cmd, pipe.layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof yuvPc, &yuvPc);
    vkCmdDispatch(g.cmd, (g.rgb.w + 7) / 8, (g.rgb.h + 7) / 8, 1);
    memoryBarrier();
    if (g_restore) recordRestore(g.rgb.w, g.rgb.h);
    recordUpscale(g.easuVideoSet, g.rgb.w, g.rgb.h, g_sharpness, overlay, g_upscaler == 1);
    return true;
}

bool drawRgba(const uint32_t* pixels, int w, int h) {
    if (!g.ready) return false;
    const uint32_t uw = (w > 0 && static_cast<uint32_t>(w) <= kUiW) ? static_cast<uint32_t>(w) : kUiW;
    const uint32_t uh = (h > 0 && static_cast<uint32_t>(h) <= kUiH) ? static_cast<uint32_t>(h) : kUiH;
    if (g.ui.w != uw || g.ui.h != uh) {
        if (g.fencePending) {
            vkWaitForFences(g.device, 1, &g.fence, VK_TRUE, kGpuWaitNs);
            g.fencePending = false;
        }
        vkDeviceWaitIdle(g.device);
        destroyImage(g.ui);
        const VkImageUsageFlags upload = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
        if (!createImage(g.ui, VK_FORMAT_R8G8B8A8_UNORM, uw, uh, upload | VK_IMAGE_USAGE_TRANSFER_SRC_BIT)) return false;
        writeSampled(g.easuUiSet, 0, g.ui.view, g.linear);
        XC_LOGI("gpu: resized UI texture to %ux%u", uw, uh);
    }
    if (!beginFrame(true)) return false;
    std::memcpy(g.staging.map, pixels, static_cast<size_t>(uw) * uh * 4);
    copyToImage(g.staging, 0, uw, g.ui);
    memoryBarrier();
    // The menus' text and edges: a light RCAS after EASU.
    recordUpscale(g.easuUiSet, uw, uh, 96, false);
    return true;
}

void present() {
    if (!g.frameOpen || !g.swapchain || g.frameIndex >= g.imageCount) return;
    g.frameOpen = false;
    vkEndCommandBuffer(g.cmd);
    VkPipelineStageFlags wait = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
    VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    submit.waitSemaphoreCount = 1;
    submit.pWaitSemaphores = &g.acquired;
    submit.pWaitDstStageMask = &wait;
    submit.commandBufferCount = 1;
    submit.pCommandBuffers = &g.cmd;
    submit.signalSemaphoreCount = 1;
    submit.pSignalSemaphores = &g.rendered;
    vkResetFences(g.device, 1, &g.fence);
    VkResult r = vkQueueSubmit(g.queue, 1, &submit, g.fence);
    if (r != VK_SUCCESS) {
        fail("vkQueueSubmit", r);
        return;
    }
    g.fencePending = true;
    g.inflightSlot = g.recordingSlot;
    VkPresentInfoKHR present{VK_STRUCTURE_TYPE_PRESENT_INFO_KHR};
    uint64_t id = g.presented + 1;
    VkPresentIdKHR presentId{VK_STRUCTURE_TYPE_PRESENT_ID_KHR};
    presentId.swapchainCount = 1;
    presentId.pPresentIds = &id;
    if (g.presentWait) present.pNext = &presentId;
    present.waitSemaphoreCount = 1;
    present.pWaitSemaphores = &g.rendered;
    present.swapchainCount = 1;
    present.pSwapchains = &g.swapchain;
    present.pImageIndices = &g.frameIndex;
    const uint64_t p0 = platform::nowUs();
    r = vkQueuePresentKHR(g.queue, &present);
    const uint64_t pWaited = platform::nowUs() - p0;
    g_presentWaitUs += pWaited;
    g_presentWaitMaxUs = std::max(g_presentWaitMaxUs, pWaited);
    if (r == VK_ERROR_OUT_OF_DATE_KHR) {
        g.needSwapchain = true;
    } else if (r == VK_SUBOPTIMAL_KHR) {
        if (!g.suboptimalExpected) {
            g.needSwapchain = true;
        } else if (g.wsi.getExtent) {
            uint32_t w = 0, h = 0;
            g.wsi.getExtent(g.wsi.user, w, h);
            if ((w > 0 && h > 0) && (w != g.extent.width || h != g.extent.height)) {
                g.needSwapchain = true;
            }
        }
    } else if (r == VK_ERROR_SURFACE_LOST_KHR && g.wsi.createSurface) {
        XC_LOGW("gpu: present returned VK_ERROR_SURFACE_LOST_KHR; marking needSurface");
        g.needSurface = true;
        g.needSwapchain = true;
    } else if (r != VK_SUCCESS) {
        fail("vkQueuePresentKHR", r);
    }
    g.lastPresented = g.frameIndex;
    g.presented = id;
    if (!g.presentWait) {
        g_shownAtUs = platform::nowUs();
        g_shownId = id;
    }
}

void setOverlay(const uint32_t* pixels, int x, int y, int w, int h, uint8_t opacity) {
    std::lock_guard<std::mutex> lock(g_overlayMutex);
    const bool show = pixels && w > 0 && h > 0;
    // Nothing shown and nothing to show: the pixels are already clear. The stream's screen
    // says "no overlay" again every second, and each time 8 MB were cleared here and 8 MB
    // more copied to the GPU by the video thread on its next picture.
    if (!show && !g_overlayShown && !g_overlayRefreshAlways) return;
    g_overlayShown = show;
    if (!g_overlayShown) {
        if (!g_overlayPrevRect.empty()) {
            const size_t rowBytes = static_cast<size_t>(g_overlayPrevRect.w) * sizeof(uint32_t);
            for (int row = 0; row < g_overlayPrevRect.h; ++row) {
                uint32_t* dst = g_overlayPixels.data() + static_cast<size_t>(g_overlayPrevRect.y + row) * kUiW +
                                g_overlayPrevRect.x;
                std::memset(dst, 0, rowBytes);
            }
            g_overlayDirtyRect = unionOverlayRect(g_overlayDirtyRect, g_overlayPrevRect);
            g_overlayPrevRect = {};
        } else {
            g_overlayDirtyRect = {0, 0, static_cast<int>(kUiW), static_cast<int>(kUiH)};
            std::fill(g_overlayPixels.begin(), g_overlayPixels.end(), 0u);
        }
        g_overlayDirty = true;
        return;
    }
    const int x0 = std::max(0, x);
    const int y0 = std::max(0, y);
    const int x1 = std::min(static_cast<int>(kUiW), x + w);
    const int y1 = std::min(static_cast<int>(kUiH), y + h);
    const OverlayRect nextRect = (x1 > x0 && y1 > y0) ? OverlayRect{x0, y0, x1 - x0, y1 - y0} : OverlayRect{};
    if (x == 0 && y == 0 && w == static_cast<int>(kUiW) && h == static_cast<int>(kUiH) && opacity == 255) {
        // Fast path: fullscreen 1:1 RGBA overlay at full opacity (e.g. touch controls).
        // Direct memcpy bypasses 8.3 MB redundant zeroing and 2M arithmetic loop iterations.
        std::memcpy(g_overlayPixels.data(), pixels, kUiW * kUiH * sizeof(uint32_t));
        g_overlayDirtyRect = nextRect;
    } else {
        if (!g_overlayPrevRect.empty()) {
            const size_t rowBytes = static_cast<size_t>(g_overlayPrevRect.w) * sizeof(uint32_t);
            for (int row = 0; row < g_overlayPrevRect.h; ++row) {
                uint32_t* dst = g_overlayPixels.data() + static_cast<size_t>(g_overlayPrevRect.y + row) * kUiW +
                                g_overlayPrevRect.x;
                std::memset(dst, 0, rowBytes);
            }
        }
        // Alpha carries the opacity (times the pixel's own): RCAS / nv12Direct mix by it.
        for (int row = 0; row < h; ++row) {
            int sy = y + row;
            if (sy < 0 || sy >= static_cast<int>(kUiH)) continue;
            for (int col = 0; col < w; ++col) {
                int sx = x + col;
                if (sx < 0 || sx >= static_cast<int>(kUiW)) continue;
                uint32_t p = pixels[static_cast<size_t>(row) * w + col];
                uint32_t alpha = (p >> 24) * opacity / 255;
                g_overlayPixels[static_cast<size_t>(sy) * kUiW + sx] = (p & 0x00FFFFFFu) | (alpha << 24);
            }
        }
        g_overlayDirtyRect = unionOverlayRect(g_overlayDirtyRect, unionOverlayRect(g_overlayPrevRect, nextRect));
    }
    g_overlayPrevRect = nextRect;
    g_overlayDirty = true;
}

void setSharpness(int amount) { g_sharpness = std::clamp(amount, 0, 256); }

void setDeband(int level) { g_deband = std::clamp(level, 0, 2); }

void setUpscaler(int mode) { g_upscaler = std::clamp(mode, 0, 1); }

void setRestore(bool on) { g_restore = on; }

void setLegacyPrecision(bool on) { g_legacy8 = on; }
void setChromaGuide(bool on) { g_chromaGuide = on; }
void setOverlayRefreshAlways(bool on) { g_overlayRefreshAlways = on; }

void setPresentWait(bool on) { g_noPresentWait = !on; }

uint64_t lastPresentId() { return g.presented; }

bool isMailboxActive() { return g.ready && g.mailboxActive; }
bool hasPresentWait() { return g.ready && g.presentWait; }

bool lastShown(uint64_t& id, uint64_t& atUs) {
    // What reached the screen since the last look, asked now without
    // waiting (the thread that presents calls this, as beginFrame does).
    if (g.ready && g.presentWait && g.swapchain && g.presented > g_shownId) {
        for (uint64_t p = g.presented; p > g_shownId; --p)
            if (vkWaitForPresentKHR(g.device, g.swapchain, p, 0) == VK_SUCCESS) {
                g_shownAtUs = platform::nowUs();
                g_shownId = p;
                break;
            }
    }
    id = g_shownId;
    atUs = g_shownAtUs;
    return id != 0;
}

bool setHighRefresh(bool on) {
    if (!wsi_videoout_set_high_refresh) return false;
    if (on && wsi_videoout_set_flip_rate) wsi_videoout_set_flip_rate(0);
    int rc = wsi_videoout_set_high_refresh(on);
    if (rc == 0) XC_LOGI("gpu: output at %s Hz (VRR flip rate unpegged)", on ? "119.88" : "59.94");
    else XC_LOGW("gpu: %s Hz refused (%d)", on ? "119.88" : "59.94", rc);
    return rc == 0;
}

bool canSwitchRefresh() { return wsi_videoout_set_high_refresh != nullptr; }

void setSwapImages(int count) { g_swapImages = static_cast<uint32_t>(std::clamp(count, 2, 5)); }

void setMailbox(bool on) { g_mailbox = on; }

bool readBack(std::vector<uint8_t>& rgb, int& width, int& height) {
    if (!g.ready || g.lastPresented == UINT32_MAX) return false;
    if (g.fencePending) {
        if (vkWaitForFences(g.device, 1, &g.fence, VK_TRUE, 1'000'000'000ull) == VK_TIMEOUT) return false;
        g.fencePending = false;
    }
    size_t bytes = static_cast<size_t>(g.boxW) * g.boxH * 4;
    if ((!g.readback.buffer || g.readback.size < bytes) &&
        (destroyBuffer(g.readback), !createBuffer(g.readback, bytes, VK_BUFFER_USAGE_TRANSFER_DST_BIT)))
        return false;
    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkResetCommandBuffer(g.cmd, 0);
    vkBeginCommandBuffer(g.cmd, &begin);
    VkImage image = g.images[g.lastPresented];
    barrier(image, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR, VK_IMAGE_LAYOUT_GENERAL);
    VkBufferImageCopy copy{};
    copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    copy.imageOffset = {static_cast<int32_t>((g.extent.width - g.boxW) / 2),
                        static_cast<int32_t>((g.extent.height - g.boxH) / 2), 0};
    copy.imageExtent = {g.boxW, g.boxH, 1};
    vkCmdCopyImageToBuffer(g.cmd, image, VK_IMAGE_LAYOUT_GENERAL, g.readback.buffer, 1, &copy);
    barrier(image, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR);
    vkEndCommandBuffer(g.cmd);
    VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    submit.commandBufferCount = 1;
    submit.pCommandBuffers = &g.cmd;
    vkResetFences(g.device, 1, &g.fence);
    if (vkQueueSubmit(g.queue, 1, &submit, g.fence) != VK_SUCCESS) return false;
    g.inflightSlot = g.recordingSlot;
    if (vkWaitForFences(g.device, 1, &g.fence, VK_TRUE, 1'000'000'000ull) == VK_TIMEOUT) {
        g.fencePending = true;  // still the GPU's: the next frame waits for it
        return false;
    }
    width = static_cast<int>(g.boxW);
    height = static_cast<int>(g.boxH);
    rgb.resize(static_cast<size_t>(width) * height * 3);
    const uint8_t* p = g.readback.map;
    const bool bgra = g.swapFormat == VK_FORMAT_B8G8R8A8_UNORM;
    for (size_t i = 0, n = static_cast<size_t>(width) * height; i < n; ++i) {
        rgb[i * 3] = p[i * 4 + (bgra ? 2 : 0)];
        rgb[i * 3 + 1] = p[i * 4 + 1];
        rgb[i * 3 + 2] = p[i * 4 + (bgra ? 0 : 2)];
    }
    return true;
}

void probe(int frames) {
    if (!g.ready) return;
    uint64_t start = 0;
    int shown = 0;
    for (int f = 0; f < frames; ++f) {
        if (f == 10) start = platform::nowUs();
        if (!beginFrame(true)) break;
        barrier(g.images[g.frameIndex], VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL);
        // Green, cycling through its shades: the TV shows the GPU is presenting.
        float t = static_cast<float>(f % 60) / 60.0f;
        VkClearColorValue color{{0.05f, 0.25f + 0.5f * t, 0.10f, 1.0f}};
        VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        vkCmdClearColorImage(g.cmd, g.images[g.frameIndex], VK_IMAGE_LAYOUT_GENERAL, &color, 1, &range);
        barrier(g.images[g.frameIndex], VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR);
        present();
        ++shown;
    }
    if (shown > 10) {
        double seconds = (platform::nowUs() - start) / 1e6;
        double expected = (shown - 10) * 1000.0 / g.refreshMilliHz;
        XC_LOGI("gpu: probe presented %d frames; the last %d in %.3f s (%.3f s at the refresh)", shown, shown - 10,
                seconds, expected);
    }
}

void setPresentationMode(DisplayPresentationMode mode) {
    g_presMode = mode;
    updateBox();
}

void setSafeAreaInsets(int left, int top, int right, int bottom) {
    g_safeArea.left = static_cast<uint32_t>(std::max(0, left));
    g_safeArea.top = static_cast<uint32_t>(std::max(0, top));
    g_safeArea.right = static_cast<uint32_t>(std::max(0, right));
    g_safeArea.bottom = static_cast<uint32_t>(std::max(0, bottom));
    updateBox();
}

void setStreamAspect(int mode) {
    int clamped = std::clamp(mode, 0, 2);
    if (g_streamAspect.exchange(clamped, std::memory_order_relaxed) != clamped) {
        updateBox();
    }
}

void setStreamingMode(bool active) {
    if (g_streamingMode.exchange(active, std::memory_order_relaxed) != active) {
        updateBox();
    }
}

void setUiFullFrame(bool full) {
    if (g_uiFullFrame.exchange(full, std::memory_order_relaxed) != full) {
        updateBox();
    }
}

void currentExtent(uint32_t& outW, uint32_t& outH) {
    if (g.ready) {
        outW = g.extent.width;
        outH = g.extent.height;
    } else {
        outW = 0;
        outH = 0;
    }
}

bool recreateSurface() {
    return doRecreateSurface();
}

}  // namespace xc::display::gpu

#pragma GCC diagnostic pop

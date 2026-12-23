// SPDX-License-Identifier: GPL-3.0-or-later
// See frame_interp.h. The caller's thread copies each picture into a surface the
// model and the display read directly; one thread interpolates.
#include "media/frame_interp.h"

#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <pthread.h>
#include <thread>
#include <vector>

#include <dispatch/dispatch.h>

#import <CoreMedia/CoreMedia.h>
#import <CoreVideo/CoreVideo.h>
#import <Foundation/Foundation.h>
#import <QuartzCore/QuartzCore.h>
#import <VideoToolbox/VideoToolbox.h>

#include "media/interp_hooks.h"
#include "media/scroll_fix.h"
#include "util/log.h"

namespace xc::media {

namespace {

using Clock = std::chrono::steady_clock;

constexpr int kWindow = 30;
constexpr uint32_t kTicks30 = 3000;
constexpr uint32_t kGap = 7500;  // one missed frame is still bridged, a longer step is not
constexpr int kStatic = 6;       // a pixel that changed this little is taken as it is

struct Frame {
    CVPixelBufferRef buffer = nullptr;
    int width = 0, height = 0;
    bool follows = false;  // the next picture after the one pushed before it
    bool active = false;   // the stream is at 30 fps
    double decodedAt = 0;
};

void copyRows(uint8_t* to, size_t toStride, const uint8_t* from, size_t fromStride, size_t row, int rows) {
    for (int r = 0; r < rows; ++r) std::memcpy(to + r * toStride, from + r * fromStride, row);
}

uint8_t* base(CVPixelBufferRef b, int plane) { return static_cast<uint8_t*>(CVPixelBufferGetBaseAddressOfPlane(b, plane)); }
size_t pitch(CVPixelBufferRef b, int plane) { return CVPixelBufferGetBytesPerRowOfPlane(b, plane); }

CVPixelBufferPoolRef makePool(int w, int h) {
    NSDictionary* a = @{
        (id)kCVPixelBufferWidthKey : @(w),
        (id)kCVPixelBufferHeightKey : @(h),
        (id)kCVPixelBufferPixelFormatTypeKey : @(kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange),
        (id)kCVPixelBufferIOSurfacePropertiesKey : @{},
        (id)kCVPixelBufferMetalCompatibilityKey : @YES,
    };
    CVPixelBufferPoolRef pool = nullptr;
    CVPixelBufferPoolCreate(nullptr, nullptr, (__bridge CFDictionaryRef)a, &pool);
    return pool;
}

}  // namespace

struct FrameInterpolator::Impl {
    // Caller's thread only.
    uint32_t lastRtp = 0;
    uint32_t steps[kWindow] = {};
    uint64_t pushes = 0;
    uint32_t stepSum = 0;
    bool active = false;
    CVPixelBufferPoolRef inPool = nullptr;
    int inW = 0, inH = 0;

    std::mutex m;
    std::condition_variable cv;
    bool stop = false;
    Frame input;  // newest wins: a late interpolator skips
    int skipped = 0, gaps = 0;

    // Interpolation thread only.
    id processor = nil;
    CVPixelBufferPoolRef midPool = nullptr;
    int width = 0, height = 0;
    Frame prev;
    int64_t index = 0;
    int made = 0, bypassed = 0;
    double sumMs = 0, maxMs = 0;
    int scrollHint = 0;
    size_t scrollTiles = 0;
    Clock::time_point statsAt = Clock::now();

    std::thread thread;

    void endSession() {
        if (@available(macOS 26.0, *)) {
            if (processor) [(VTFrameProcessor*)processor endSession];
        }
        processor = nil;
        if (midPool) CVPixelBufferPoolRelease(midPool);
        midPool = nullptr;
        width = height = 0;
    }

    API_AVAILABLE(macos(26.0)) bool startSession(int w, int h) {
        endSession();
        width = w, height = h;  // also on failure: no retry at every frame
        VTLowLatencyFrameInterpolationConfiguration* c =
            [[VTLowLatencyFrameInterpolationConfiguration alloc] initWithFrameWidth:w frameHeight:h numberOfInterpolatedFrames:1];
        if (!c) {
            XC_LOGW("interp: %dx%d not supported", w, h);
            return false;
        }
        VTFrameProcessor* p = [[VTFrameProcessor alloc] init];
        NSError* err = nil;
        if (![p startSessionWithConfiguration:c error:&err]) {
            XC_LOGW("interp: session failed: %s", err.localizedDescription.UTF8String);
            return false;
        }
        processor = p;
        midPool = makePool(w, h);
        XC_LOGI("interp: session ready for %dx%d", w, h);
        return midPool != nullptr;
    }

    // Where the two real pictures agree (HUD, thin text, a still background)
    // the in-between one takes them unchanged instead of the model's guess,
    // which makes fine detail wobble.
    void keepStatic(CVPixelBufferRef a, CVPixelBufferRef c, CVPixelBufferRef m) {
        for (int plane = 0; plane < 2; ++plane) {
            const int rows = plane ? height / 2 : height;
            for (int r = 0; r < rows; ++r) {
                const uint8_t* __restrict x0 = base(a, plane) + r * pitch(a, plane);
                const uint8_t* __restrict x1 = base(c, plane) + r * pitch(c, plane);
                uint8_t* __restrict out = base(m, plane) + r * pitch(m, plane);
                for (int x = 0; x < width; ++x) out[x] = std::abs(x0[x] - x1[x]) <= kStatic ? x1[x] : out[x];
            }
        }
    }

    // The picture halfway between `prev` and `f`; null when it can't be made.
    CVPixelBufferRef interpolate(const Frame& f) {
        if (@available(macOS 26.0, *)) {
            if (f.width != width || f.height != height) {
                if (!startSession(f.width, f.height)) return nullptr;
            }
            if (!processor || !prev.buffer || prev.width != f.width || prev.height != f.height) return nullptr;
            CVPixelBufferRef mid = nullptr;
            CVPixelBufferPoolCreatePixelBuffer(nullptr, midPool, &mid);
            if (!mid) return nullptr;
            const auto t0 = Clock::now();
            CVPixelBufferRef a = prev.buffer, c = f.buffer;
            CVPixelBufferLockBaseAddress(a, kCVPixelBufferLock_ReadOnly);
            CVPixelBufferLockBaseAddress(c, kCVPixelBufferLock_ReadOnly);
            // The scroll search needs only the two real pictures: beside the model.
            static const bool scroll = !std::getenv("XC_NO_SCROLL_FIX");
            __block std::vector<ScrollTile> tiles;
            dispatch_group_t search = dispatch_group_create();
            if (scroll) {
                const int w = width, h = height;
                int* hint = &scrollHint;
                dispatch_group_async(search, dispatch_get_global_queue(QOS_CLASS_USER_INTERACTIVE, 0), ^{
                    tiles = findScroll(base(a, 0), pitch(a, 0), base(c, 0), pitch(c, 0), w, h, *hint);
                });
            }
            ++index;
            VTFrameProcessorFrame* fa =
                [[VTFrameProcessorFrame alloc] initWithBuffer:a presentationTimeStamp:CMTimeMake(index * 2 - 2, 60)];
            VTFrameProcessorFrame* fc = [[VTFrameProcessorFrame alloc] initWithBuffer:c presentationTimeStamp:CMTimeMake(index * 2, 60)];
            VTFrameProcessorFrame* fm =
                [[VTFrameProcessorFrame alloc] initWithBuffer:mid presentationTimeStamp:CMTimeMake(index * 2 - 1, 60)];
            VTLowLatencyFrameInterpolationParameters* params =
                [[VTLowLatencyFrameInterpolationParameters alloc] initWithSourceFrame:fc
                                                                        previousFrame:fa
                                                                   interpolationPhase:@[ @0.5f ]
                                                                    destinationFrames:@[ fm ]];
            NSError* err = nil;
            const bool ok = params && [(VTFrameProcessor*)processor processWithParameters:params error:&err];
            dispatch_group_wait(search, DISPATCH_TIME_FOREVER);
            if (ok) {
                CVPixelBufferLockBaseAddress(mid, 0);
                keepStatic(a, c, mid);
                applyScroll(tiles, base(c, 0), pitch(c, 0), base(c, 1), pitch(c, 1), base(mid, 0), pitch(mid, 0), base(mid, 1),
                            pitch(mid, 1), width);
                CVPixelBufferUnlockBaseAddress(mid, 0);
                scrollTiles += tiles.size();
            } else {
                static int logged = 0;
                if (logged++ < 5) XC_LOGW("interp: failed: %s", err ? err.localizedDescription.UTF8String : "bad parameters");
                CVPixelBufferRelease(mid);
                mid = nullptr;
            }
            CVPixelBufferUnlockBaseAddress(a, kCVPixelBufferLock_ReadOnly);
            CVPixelBufferUnlockBaseAddress(c, kCVPixelBufferLock_ReadOnly);
            const double ms = std::chrono::duration<double, std::milli>(Clock::now() - t0).count();
            sumMs += ms;
            maxMs = std::max(maxMs, ms);
            made += ok;
            return mid;
        }
        return nullptr;
    }

    void summary() {
        if (Clock::now() - statsAt < std::chrono::seconds(10)) return;
        int skippedNow, gapsNow;
        {
            std::lock_guard<std::mutex> lock(m);
            skippedNow = std::exchange(skipped, 0);
            gapsNow = std::exchange(gaps, 0);
        }
        XC_LOGI("interp: 10 s: %d made (%.1f/%.1f ms), %d bypassed for input, %d skipped, %d game frames missed, %zu scroll tiles",
                made, made ? sumMs / made : 0.0, maxMs, bypassed, skippedNow, gapsNow, scrollTiles);
        made = bypassed = 0;
        sumMs = maxMs = 0;
        scrollTiles = 0;
        statsAt = Clock::now();
    }

    void loop() {
        pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE, 0);
        for (;;) {
            Frame f;
            {
                std::unique_lock<std::mutex> lock(m);
                cv.wait(lock, [&] { return stop || input.buffer; });
                if (stop) break;
                f = std::exchange(input, Frame{});
            }
            @autoreleasepool {
                const bool bypass = interpNowMs() < g_interpBypassUntil.load(std::memory_order_relaxed);
                bypassed += bypass && f.active;
                if (f.active && f.follows && !bypass && g_videoSink.show) {
                    if (CVPixelBufferRef mid = interpolate(f)) {
                        if (g_videoSink.show) g_videoSink.show(mid, false, f.decodedAt);
                        CVPixelBufferRelease(mid);
                    }
                }
                if (g_videoSink.show) g_videoSink.show(f.buffer, true, f.decodedAt);
            }
            if (prev.buffer) CVPixelBufferRelease(prev.buffer);
            prev = f;
            summary();
        }
        if (prev.buffer) CVPixelBufferRelease(prev.buffer);
        endSession();
    }
};

FrameInterpolator::FrameInterpolator(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {
    impl_->thread = std::thread([this] { impl_->loop(); });
}

FrameInterpolator::~FrameInterpolator() {
    {
        std::lock_guard<std::mutex> lock(impl_->m);
        impl_->stop = true;
    }
    impl_->cv.notify_all();
    impl_->thread.join();
    if (impl_->input.buffer) CVPixelBufferRelease(impl_->input.buffer);
    if (impl_->inPool) CVPixelBufferPoolRelease(impl_->inPool);
    if (g_videoSink.stop) g_videoSink.stop();
}

bool FrameInterpolator::supported() {
    if (@available(macOS 26.0, *)) return VTLowLatencyFrameInterpolationConfiguration.isSupported;
    return false;
}

std::unique_ptr<FrameInterpolator> FrameInterpolator::create() {
    if (!g_videoSink.show || !supported()) return nullptr;
    const char* force = std::getenv("XC_FRAME_INTERP");
    if (force && force[0] == '1') g_interpWanted = true;
    return std::unique_ptr<FrameInterpolator>(new FrameInterpolator(std::make_unique<Impl>()));
}

bool FrameInterpolator::push(const uint8_t* y, const uint8_t* uv, int strideY, int strideUV, int width, int height, uint32_t rtp) {
    Impl& d = *impl_;
    if (!g_interpWanted.load(std::memory_order_relaxed)) {
        if (d.pushes) {  // switched off: give the screen back
            d.pushes = 0, d.stepSum = 0, d.active = false;
            std::fill(std::begin(d.steps), std::end(d.steps), 0u);
            if (g_videoSink.stop) g_videoSink.stop();
        }
        return false;
    }
    if ((width & 1) || (height & 1) || g_videoSinkBroken.load(std::memory_order_relaxed)) return false;
    const uint32_t step = rtp - d.lastRtp;
    d.lastRtp = rtp;
    // Capped so that one pause in the stream does not swing the mean.
    const uint32_t capped = std::min(step, 2 * kGap);
    uint32_t& slot = d.steps[d.pushes % kWindow];
    d.stepSum += capped - slot;
    slot = capped;
    ++d.pushes;
    const uint32_t mean = d.stepSum / kWindow;
    // Once on, only a 60 fps stream turns it off: a game that dips below 30
    // for a second would otherwise jump by the whole delay, off and on.
    const bool active = d.pushes >= kWindow && (d.active ? mean > 2400 : mean > 2700 && mean < 3500);
    if (active != d.active) XC_LOGI("interp: %s (mean frame step %u)", active ? "active" : "passing through", mean);
    if (d.pushes % 300 == 0) XC_LOGI("interp: mean frame step %u, %s", mean, active ? "active" : "passing through");
    d.active = active;
    if (width != d.inW || height != d.inH) {
        if (d.inPool) CVPixelBufferPoolRelease(d.inPool);
        d.inPool = makePool(width, height);
        d.inW = width, d.inH = height;
    }
    Frame f;
    CVPixelBufferPoolCreatePixelBuffer(nullptr, d.inPool, &f.buffer);
    if (!f.buffer) return false;
    f.width = width, f.height = height;
    f.active = active;
    f.follows = step < kGap;
    f.decodedAt = CACurrentMediaTime();
    CVPixelBufferLockBaseAddress(f.buffer, 0);
    copyRows(base(f.buffer, 0), pitch(f.buffer, 0), y, strideY, width, height);
    copyRows(base(f.buffer, 1), pitch(f.buffer, 1), uv, strideUV, width, height / 2);
    CVPixelBufferUnlockBaseAddress(f.buffer, 0);
    {
        std::lock_guard<std::mutex> lock(d.m);
        if (d.input.buffer) {  // the one before was never taken
            CVPixelBufferRelease(d.input.buffer);
            f.follows = false;
            ++d.skipped;
        }
        d.input = f;
        d.gaps += step >= kTicks30 * 3 / 2;
    }
    d.cv.notify_all();
    return true;
}

}  // namespace xc::media

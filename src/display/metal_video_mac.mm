// SPDX-License-Identifier: GPL-3.0-or-later
// See metal_video_mac.h.
#include "display/metal_video_mac.h"

// The display link is macOS 14; install() checks before anything uses it.
#pragma clang diagnostic ignored "-Wunguarded-availability-new"

#include <atomic>
#include <cstring>
#include <deque>
#include <mutex>
#include <thread>
#include <vector>

#import <Cocoa/Cocoa.h>
#import <CoreVideo/CoreVideo.h>
#import <Metal/Metal.h>
#import <QuartzCore/CAMetalDisplayLink.h>
#import <QuartzCore/QuartzCore.h>

#include <SDL3/SDL.h>

#include "media/interp_hooks.h"
#include "util/log.h"

namespace {

struct Shot {
    CVPixelBufferRef buffer;
    bool real;
    double decodedAt;  // CACurrentMediaTime()
};

std::mutex g_m;
std::deque<Shot> g_queue;
CVPixelBufferRef g_last = nullptr;  // for redraws when only the overlay changes
struct Over {
    std::vector<uint32_t> pixels;
    int x = 0, y = 0, w = 0, h = 0;
    float alpha = 0;
    bool changed = false;
} g_over;
std::atomic<bool> g_wanted{false};  // video is coming
std::atomic<bool> g_running{false};
std::atomic<uint64_t> g_presented{0}, g_handed{0};

// Since the last summary.
int g_shown = 0, g_dropped = 0, g_reals = 0;
double g_sum = 0, g_max = 0, g_since = 0;

NSString* const kShader = @R"(
#include <metal_stdlib>
using namespace metal;
struct V { float4 pos [[position]]; float2 uv; };
vertex V xcVertex(uint i [[vertex_id]], constant float4& r [[buffer(0)]]) {
    float2 c = float2(i & 1, i >> 1);
    V v;
    v.pos = float4(mix(r.x, r.z, c.x), mix(r.y, r.w, c.y), 0, 1);
    v.uv = c;
    return v;
}
fragment float4 nv12(V v [[stage_in]], texture2d<float> y [[texture(0)]], texture2d<float> uv [[texture(1)]]) {
    constexpr sampler s(filter::linear, address::clamp_to_edge);
    float l = (y.sample(s, v.uv).r - 16.0 / 255) * (255.0 / 219);  // BT.709, video range
    float2 c = (uv.sample(s, v.uv).rg - 128.0 / 255) * (255.0 / 224);
    return float4(l + 1.5748 * c.y, l - 0.1873 * c.x - 0.4681 * c.y, l + 1.8556 * c.x, 1);
}
fragment float4 rgba(V v [[stage_in]], texture2d<float> t [[texture(0)]], constant float& a [[buffer(0)]]) {
    constexpr sampler s(filter::linear, address::clamp_to_edge);
    float4 p = t.sample(s, v.uv);
    return float4(p.rgb, p.a * a);
}
)";

}  // namespace

@interface XCVideoView : NSView <CAMetalDisplayLinkDelegate>
@end

@implementation XCVideoView {
@public
    CAMetalLayer* metal;
    id<MTLDevice> device;
    id<MTLCommandQueue> commands;
    id<MTLRenderPipelineState> videoPipe, overlayPipe;
    id<MTLTexture> overlayTex;
    CVMetalTextureCacheRef cache;
    CGRect overlayRect;  // in 1920x1080
    float overlayAlpha;
}

- (NSView*)hitTest:(NSPoint)p {
    return nil;  // the mouse stays SDL's
}

- (void)layout {
    [super layout];
    const CGFloat scale = self.window ? self.window.backingScaleFactor : 2;
    metal.drawableSize = CGSizeMake(self.bounds.size.width * scale, self.bounds.size.height * scale);
}

- (void)setFrameSize:(NSSize)size {
    [super setFrameSize:size];
    [self setNeedsLayout:YES];
}

- (void)metalDisplayLink:(CAMetalDisplayLink*)link needsUpdate:(CAMetalDisplayLinkUpdate*)update {
    @autoreleasepool {
        Shot next{};
        bool overlayChanged = false;
        {
            std::lock_guard<std::mutex> lock(g_m);
            if (!g_queue.empty()) {
                next = g_queue.front();
                g_queue.pop_front();
                if (g_last) CVPixelBufferRelease(g_last);
                g_last = CVPixelBufferRetain(next.buffer);
            }
            if (g_over.changed) {
                g_over.changed = false;
                overlayChanged = true;
                if (g_over.pixels.empty()) {
                    overlayTex = nil;
                } else {
                    if (!overlayTex || static_cast<int>(overlayTex.width) != g_over.w ||
                        static_cast<int>(overlayTex.height) != g_over.h) {
                        MTLTextureDescriptor* d = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatRGBA8Unorm
                                                                                                     width:g_over.w
                                                                                                    height:g_over.h
                                                                                                 mipmapped:NO];
                        overlayTex = [device newTextureWithDescriptor:d];
                    }
                    if (overlayTex) {
                        [overlayTex replaceRegion:MTLRegionMake2D(0, 0, g_over.w, g_over.h)
                                      mipmapLevel:0
                                        withBytes:g_over.pixels.data()
                                      bytesPerRow:g_over.w * 4];
                    }
                    overlayRect = CGRectMake(g_over.x, g_over.y, g_over.w, g_over.h);
                    overlayAlpha = g_over.alpha;
                }
            }
            if (!next.buffer && overlayChanged && g_last) next = {CVPixelBufferRetain(g_last), false, 0};
        }
        if (!next.buffer) return;
        const size_t w = CVPixelBufferGetWidth(next.buffer), h = CVPixelBufferGetHeight(next.buffer);
        CVMetalTextureRef y = nullptr, uv = nullptr;
        CVMetalTextureCacheCreateTextureFromImage(nullptr, cache, next.buffer, nullptr, MTLPixelFormatR8Unorm, w, h, 0, &y);
        CVMetalTextureCacheCreateTextureFromImage(nullptr, cache, next.buffer, nullptr, MTLPixelFormatRG8Unorm, w / 2, h / 2, 1,
                                                  &uv);
        CVPixelBufferRef held = next.buffer;
        if (!y || !uv) {
            if (y) CFRelease(y);
            if (uv) CFRelease(uv);
            CVPixelBufferRelease(held);
            return;
        }
        id<CAMetalDrawable> drawable = update.drawable;
        MTLRenderPassDescriptor* pass = [MTLRenderPassDescriptor renderPassDescriptor];
        pass.colorAttachments[0].texture = drawable.texture;
        pass.colorAttachments[0].loadAction = MTLLoadActionClear;
        pass.colorAttachments[0].clearColor = MTLClearColorMake(0, 0, 0, 1);
        pass.colorAttachments[0].storeAction = MTLStoreActionStore;
        id<MTLCommandBuffer> cb = [commands commandBuffer];
        id<MTLRenderCommandEncoder> enc = [cb renderCommandEncoderWithDescriptor:pass];
        const float dw = drawable.texture.width, dh = drawable.texture.height;
        // 16:9 logical space, letterboxed; the picture fills it.
        const float fit = std::min(dw / 1920.f, dh / 1080.f);
        const float sx = 1920.f * fit / dw, sy = 1080.f * fit / dh;
        // left, top, right, bottom in clip space
        float r[4] = {-sx, sy, sx, -sy};
        [enc setRenderPipelineState:videoPipe];
        [enc setVertexBytes:r length:sizeof r atIndex:0];
        [enc setFragmentTexture:CVMetalTextureGetTexture(y) atIndex:0];
        [enc setFragmentTexture:CVMetalTextureGetTexture(uv) atIndex:1];
        [enc drawPrimitives:MTLPrimitiveTypeTriangleStrip vertexStart:0 vertexCount:4];
        if (overlayTex) {
            auto cx = [&](double x) { return static_cast<float>(-sx + 2 * sx * x / 1920); };
            auto cy = [&](double v) { return static_cast<float>(sy - 2 * sy * v / 1080); };
            float o[4] = {cx(overlayRect.origin.x), cy(overlayRect.origin.y), cx(CGRectGetMaxX(overlayRect)),
                          cy(CGRectGetMaxY(overlayRect))};
            [enc setRenderPipelineState:overlayPipe];
            [enc setVertexBytes:o length:sizeof o atIndex:0];
            [enc setFragmentTexture:overlayTex atIndex:0];
            [enc setFragmentBytes:&overlayAlpha length:sizeof overlayAlpha atIndex:0];
            [enc drawPrimitives:MTLPrimitiveTypeTriangleStrip vertexStart:0 vertexCount:4];
        }
        [enc endEncoding];
        if (next.decodedAt > 0) {  // a new picture, not a redraw for the overlay
            const double decodedAt = next.decodedAt;
            const bool real = next.real;
            [drawable addPresentedHandler:^(id<MTLDrawable> d) {
                const double at = d.presentedTime;
                if (at <= 0) return;  // never reached the screen
                ++xc::media::g_videoOnScreen;
                if (!real) return;
                std::lock_guard<std::mutex> lock(g_m);
                const double ms = (at - decodedAt) * 1000;
                g_sum += ms, g_max = std::max(g_max, ms), ++g_reals;
            }];
        }
        [cb addCompletedHandler:^(id<MTLCommandBuffer>) {
            CFRelease(y);
            CFRelease(uv);
            CVPixelBufferRelease(held);
        }];
        [cb presentDrawable:drawable];
        [cb commit];
        ++g_presented;
        std::lock_guard<std::mutex> lock(g_m);
        ++g_shown;
        const double now = CACurrentMediaTime();
        if (!g_since) g_since = now;
        if (now - g_since >= 10) {
            XC_LOGI("video layer: 10 s: %d pictures, %d dropped, decoded to on screen %.1f/%.1f ms avg/max", g_shown, g_dropped,
                    g_reals ? g_sum / g_reals : 0.0, g_max);
            g_shown = g_dropped = g_reals = 0;
            g_sum = g_max = 0;
            g_since = now;
        }
    }
}
@end

namespace xc::display::metalvideo {

namespace {

XCVideoView* g_view = nil;
std::thread g_thread;
bool g_failed = false;
XCVideoView* g_ready = nil;  // built by install(), attached on the first picture

void giveUp(const char* why) {
    XC_LOGW("video layer: %s; using SDL, without interpolation", why);
    g_failed = true;
    media::g_videoSinkBroken = true;
    if (g_view) g_view.hidden = YES;
}

bool build(XCVideoView* v) {
    v->device = MTLCreateSystemDefaultDevice();
    if (!v->device) return false;
    NSError* err = nil;
    id<MTLLibrary> lib = [v->device newLibraryWithSource:kShader options:nil error:&err];
    if (!lib) {
        XC_LOGW("video layer: shaders: %s", err.localizedDescription.UTF8String);
        return false;
    }
    MTLRenderPipelineDescriptor* p = [[MTLRenderPipelineDescriptor alloc] init];
    p.vertexFunction = [lib newFunctionWithName:@"xcVertex"];
    p.fragmentFunction = [lib newFunctionWithName:@"nv12"];
    p.colorAttachments[0].pixelFormat = MTLPixelFormatBGRA8Unorm;
    v->videoPipe = [v->device newRenderPipelineStateWithDescriptor:p error:&err];
    p.fragmentFunction = [lib newFunctionWithName:@"rgba"];
    p.colorAttachments[0].blendingEnabled = YES;
    p.colorAttachments[0].sourceRGBBlendFactor = MTLBlendFactorSourceAlpha;
    p.colorAttachments[0].destinationRGBBlendFactor = MTLBlendFactorOneMinusSourceAlpha;
    p.colorAttachments[0].sourceAlphaBlendFactor = MTLBlendFactorOne;
    p.colorAttachments[0].destinationAlphaBlendFactor = MTLBlendFactorOneMinusSourceAlpha;
    v->overlayPipe = [v->device newRenderPipelineStateWithDescriptor:p error:&err];
    v->commands = [v->device newCommandQueue];
    CVMetalTextureCacheCreate(nullptr, nullptr, v->device, nullptr, &v->cache);
    return v->videoPipe && v->overlayPipe && v->commands && v->cache;
}

void attach(SDL_Window* window) {
    NSWindow* ns = (__bridge NSWindow*)SDL_GetPointerProperty(SDL_GetWindowProperties(window),
                                                             SDL_PROP_WINDOW_COCOA_WINDOW_POINTER, nullptr);
    if (!ns) return;
    if (g_thread.joinable()) {
        g_running = false;
        g_thread.join();
    }
    XCVideoView* v = g_ready;
    v.frame = ns.contentView.bounds;
    CAMetalLayer* l = [CAMetalLayer layer];
    l.device = v->device;
    l.pixelFormat = MTLPixelFormatBGRA8Unorm;
    l.framebufferOnly = YES;
    l.maximumDrawableCount = 2;  // no third picture waiting for the screen
    CGColorSpaceRef srgb = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    l.colorspace = srgb;
    CGColorSpaceRelease(srgb);
    v->metal = l;
    v.layer = l;
    v.wantsLayer = YES;
    v.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
    v.hidden = YES;
    [ns.contentView addSubview:v];
    [v layoutSubtreeIfNeeded];
    [v layout];
    g_view = v;
    g_running = true;
    g_thread = std::thread([v, l] {
        [NSThread currentThread].qualityOfService = NSQualityOfServiceUserInteractive;
        CAMetalDisplayLink* link = [[CAMetalDisplayLink alloc] initWithMetalLayer:l];
        link.delegate = v;
        link.preferredFrameLatency = 1;
        [link addToRunLoop:[NSRunLoop currentRunLoop] forMode:NSDefaultRunLoopMode];
        while (g_running) {
            @autoreleasepool {
                [[NSRunLoop currentRunLoop] runMode:NSDefaultRunLoopMode beforeDate:[NSDate dateWithTimeIntervalSinceNow:0.05]];
            }
        }
        [link invalidate];
    });
    XC_LOGI("video layer: ready");
}

void show(void* buffer, bool real, double decodedAt) {
    std::lock_guard<std::mutex> lock(g_m);
    // More than the pair in waiting means the display is behind: the oldest goes.
    while (g_queue.size() >= 2) {
        CVPixelBufferRelease(g_queue.front().buffer);
        g_queue.pop_front();
        ++g_dropped;
    }
    g_queue.push_back({CVPixelBufferRetain(static_cast<CVPixelBufferRef>(buffer)), real, decodedAt});
    ++g_handed;
    g_wanted = true;
}

void stop() {
    std::lock_guard<std::mutex> lock(g_m);
    g_wanted = false;
    for (Shot& p : g_queue) CVPixelBufferRelease(p.buffer);
    g_queue.clear();
    if (g_last) CVPixelBufferRelease(g_last);
    g_last = nullptr;
}

}  // namespace

void mainTick(SDL_Window* window, bool sdlHasScreen) {
    if (g_failed || !window) return;
    if (!g_view) {
        if (!g_wanted || !g_ready) return;
        attach(window);
        if (!g_view) return;
    }
    static bool menu = false;
    if (sdlHasScreen) menu = true;
    // A menu stays in front until the next picture arrives.
    if (menu) {
        std::lock_guard<std::mutex> lock(g_m);
        if (!g_queue.empty() && !sdlHasScreen) menu = false;
    }
    const BOOL hide = !g_wanted || menu;
    if (g_view.hidden != hide) g_view.hidden = hide;
    // Pictures arriving but none drawn for two seconds would be a black screen.
    static uint64_t seenPresented = 0, seenHanded = 0;
    static double movedAt = 0;
    const double now = CACurrentMediaTime();
    // A window nobody can see draws nothing, and that is no fault.
    const bool unseen = !(g_view.window.occlusionState & NSWindowOcclusionStateVisible);
    if (hide || unseen || g_presented != seenPresented || !movedAt) {
        seenPresented = g_presented, seenHanded = g_handed, movedAt = now;
    } else if (now - movedAt > 2 && g_handed > seenHanded + 30) {
        giveUp("nothing drawn for 2 s");
    }
}

bool covering() { return g_view && !g_view.hidden; }

void setOverlay(const uint32_t* pixels, int x, int y, int w, int h, uint8_t opacity) {
    std::lock_guard<std::mutex> lock(g_m);
    if (pixels && w > 0 && h > 0) {
        g_over.pixels.assign(pixels, pixels + static_cast<size_t>(w) * h);
        g_over.x = x, g_over.y = y, g_over.w = w, g_over.h = h;
        g_over.alpha = opacity / 255.f;
    } else {
        if (g_over.pixels.empty()) return;
        g_over.pixels.clear();
    }
    g_over.changed = true;
}

void install() {
    if (@available(macOS 14.0, *)) {
        // Built now, so that a failure leaves the ordinary path in place.
        XCVideoView* v = [[XCVideoView alloc] initWithFrame:NSMakeRect(0, 0, 16, 9)];
        if (!build(v)) {
            XC_LOGW("video layer: unavailable; no interpolation");
            return;
        }
        g_ready = v;
        media::g_videoSink = {&show, &stop};
        XC_LOGI("video layer: shaders ready");
    }
}

void shutdown() {
    media::g_videoSink = {};
    stop();
    g_running = false;
    if (g_thread.joinable()) g_thread.join();
    if (g_view) {
        g_view.hidden = YES;
        [g_view removeFromSuperview];
        if (g_view->cache) {
            CFRelease(g_view->cache);
            g_view->cache = nullptr;
        }
        g_view->overlayTex = nil;
        g_view = nil;
    }
    if (g_ready) {
        if (g_ready->cache) {
            CFRelease(g_ready->cache);
            g_ready->cache = nullptr;
        }
        g_ready->overlayTex = nil;
        g_ready = nil;
    }
}

}  // namespace xc::display::metalvideo

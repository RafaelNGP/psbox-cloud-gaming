// SPDX-License-Identifier: GPL-3.0-or-later
// H.264 on Apple's hardware video decoder (VideoToolbox), for the macOS desktop
// build. One access unit (Annex B) in, one NV12 picture out, synchronously:
// the stream has no B-frames, so output order is decode order. The pictures
// are CPU-mapped (unified memory on Apple Silicon) and valid until the next
// decode() call, which is the contract the other backends keep.
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <deque>
#include <vector>

#include <CoreFoundation/CoreFoundation.h>
#include <CoreMedia/CoreMedia.h>
#include <CoreVideo/CoreVideo.h>
#include <TargetConditionals.h>
#include <VideoToolbox/VideoToolbox.h>

#include "media/hw_decoder.h"
#include "util/log.h"

namespace xc::media {

namespace {

struct Nal {
    const uint8_t* p;
    size_t n;
    int type;
};

// Splits an Annex B buffer (00 00 01 / 00 00 00 01 start codes) into NAL units.
void splitAnnexB(const uint8_t* d, size_t len, std::vector<Nal>& out) {
    size_t i = 0;
    long start = -1;
    auto close = [&](size_t end) {
        if (start < 0) return;
        size_t s = static_cast<size_t>(start);
        while (end > s && d[end - 1] == 0) --end;  // trailing zero bytes belong to the next start code
        if (end > s) out.push_back({d + s, end - s, d[s] & 0x1F});
    };
    while (i + 3 <= len) {
        if (d[i] == 0 && d[i + 1] == 0 && d[i + 2] == 1) {
            close(i);
            start = static_cast<long>(i + 3);
            i += 3;
        } else {
            ++i;
        }
    }
    close(len);
}

struct Impl {
    VTDecompressionSessionRef session = nullptr;
    CMVideoFormatDescriptionRef fmt = nullptr;
    std::vector<uint8_t> sps, pps;
    // The pictures handed out lately, base addresses locked. The caller shows a picture on
    // another thread after decode() returned (no copy), so one stays valid for the next
    // kKeep decodes (~65 ms at 60 fps) instead of until the next call: releasing it at once
    // let VideoToolbox recycle the buffer under the presenter (blinking frames).
    static constexpr size_t kKeep = 4;
    std::deque<CVPixelBufferRef> held;
    int maxW = 0, maxH = 0;
    bool loggedFirst = false;
    bool needIdr = false;

    void releaseOldest() {
        CVPixelBufferRef b = held.front();
        held.pop_front();
        CVPixelBufferUnlockBaseAddress(b, kCVPixelBufferLock_ReadOnly);
        CVPixelBufferRelease(b);
    }
    void unlockHeld() {
        while (!held.empty()) releaseOldest();
    }
    void destroySession() {
        if (session) {
            VTDecompressionSessionWaitForAsynchronousFrames(session);
            VTDecompressionSessionInvalidate(session);
            CFRelease(session);
            session = nullptr;
        }
        if (fmt) {
            CFRelease(fmt);
            fmt = nullptr;
        }
    }
    ~Impl() {
        unlockHeld();
        destroySession();
    }

    bool makeFmt(CMVideoFormatDescriptionRef& out) {
        const uint8_t* sets[2] = {sps.data(), pps.data()};
        const size_t sizes[2] = {sps.size(), pps.size()};
        OSStatus st = CMVideoFormatDescriptionCreateFromH264ParameterSets(kCFAllocatorDefault, 2, sets, sizes, 4, &out);
        if (st != noErr) XC_LOGW("hw_decoder_vt: format description failed (%d)", static_cast<int>(st));
        return st == noErr;
    }

    // Swaps in new parameter sets without touching the session when VideoToolbox
    // accepts them (same size and profile: the stream re-sends SPS/PPS and may
    // change VUI/timing). Returns false when a new session is needed.
    bool tryHotSwap() {
        if (!session || !fmt) return false;
        CMVideoFormatDescriptionRef nf = nullptr;
        if (!makeFmt(nf)) return false;
        if (VTDecompressionSessionCanAcceptFormatDescription(session, nf)) {
            CFRelease(fmt);
            fmt = nf;
            return true;
        }
        CFRelease(nf);
        return false;
    }

    bool createSession() {
        destroySession();
        OSStatus st = noErr;
        if (!makeFmt(fmt)) return false;
        CFMutableDictionaryRef spec = CFDictionaryCreateMutable(kCFAllocatorDefault, 0, &kCFTypeDictionaryKeyCallBacks,
                                                                &kCFTypeDictionaryValueCallBacks);
#if !TARGET_OS_IPHONE
        CFDictionarySetValue(spec, kVTVideoDecoderSpecification_EnableHardwareAcceleratedVideoDecoder, kCFBooleanTrue);
#endif

        int32_t pf = kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange;  // NV12, limited range
        CFNumberRef pfNum = CFNumberCreate(kCFAllocatorDefault, kCFNumberSInt32Type, &pf);
        CFDictionaryRef iosurf = CFDictionaryCreate(kCFAllocatorDefault, nullptr, nullptr, 0, &kCFTypeDictionaryKeyCallBacks,
                                                    &kCFTypeDictionaryValueCallBacks);
        CFMutableDictionaryRef dest = CFDictionaryCreateMutable(kCFAllocatorDefault, 0, &kCFTypeDictionaryKeyCallBacks,
                                                                &kCFTypeDictionaryValueCallBacks);
        CFDictionarySetValue(dest, kCVPixelBufferPixelFormatTypeKey, pfNum);
        CFDictionarySetValue(dest, kCVPixelBufferIOSurfacePropertiesKey, iosurf);

        st = VTDecompressionSessionCreate(kCFAllocatorDefault, fmt, spec, dest, nullptr, &session);
        CFRelease(pfNum);
        CFRelease(iosurf);
        CFRelease(dest);
        CFRelease(spec);
        if (st != noErr) {
            XC_LOGW("hw_decoder_vt: VTDecompressionSessionCreate failed (%d)", static_cast<int>(st));
            session = nullptr;
            CFRelease(fmt);
            fmt = nullptr;
            return false;
        }
        VTSessionSetProperty(session, kVTDecompressionPropertyKey_RealTime, kCFBooleanTrue);
        CMVideoDimensions dim = CMVideoFormatDescriptionGetDimensions(fmt);
#if !TARGET_OS_IPHONE
        CFTypeRef usingHw = nullptr;
        bool hw = VTSessionCopyProperty(session, kVTDecompressionPropertyKey_UsingHardwareAcceleratedVideoDecoder,
                                        kCFAllocatorDefault, &usingHw) == noErr &&
                  usingHw == kCFBooleanTrue;
        if (usingHw) CFRelease(usingHw);
#else
        bool hw = true;
#endif
        XC_LOGI("hw_decoder_vt: session ready for %dx%d (VideoToolbox, %s decoder)", dim.width, dim.height,
                hw ? "hardware" : "SOFTWARE");
        return true;
    }
};

Impl* impl(void* p) { return static_cast<Impl*>(p); }

}  // namespace

HwDecoder::~HwDecoder() {
    delete impl(decoder_);
    decoder_ = nullptr;
}

bool HwDecoder::init(int maxWidth, int maxHeight) {
    if (decoder_) return true;
    auto* i = new Impl();
    i->maxW = maxWidth;
    i->maxH = maxHeight;
    decoder_ = i;
    XC_LOGI("hw_decoder_vt: VideoToolbox H.264 decoder armed (session starts at the first SPS/PPS)");
    return true;
}

bool HwDecoder::supportsQhd() { return true; }

// The session is made from the stream's own SPS/PPS and remade when they change,
// so there is nothing to size in advance.
bool HwDecoder::ensureConfig(int width, int height, uint32_t, uint32_t) { return decoder_ && width <= 4096 && height <= 4096; }

bool HwDecoder::decode(const uint8_t* data, size_t len, uint64_t pts, Picture& out) {
    out = Picture{};
    timing_ = Timing{};
    if (!decoder_) return false;
    Impl* d = impl(decoder_);
    const auto t0 = std::chrono::steady_clock::now();

    std::vector<Nal> nals;
    splitAnnexB(data, len, nals);

    // Parameter sets: (re)make the session when they change.
    bool paramsChanged = false;
    std::vector<uint8_t> avcc;  // the slices, 4-byte length prefixed
    avcc.reserve(len + 16);
    for (const Nal& n : nals) {
        if (n.type == 7) {
            if (d->sps.size() != n.n || std::memcmp(d->sps.data(), n.p, n.n) != 0) {
                d->sps.assign(n.p, n.p + n.n);
                paramsChanged = true;
            }
        } else if (n.type == 8) {
            if (d->pps.size() != n.n || std::memcmp(d->pps.data(), n.p, n.n) != 0) {
                d->pps.assign(n.p, n.p + n.n);
                paramsChanged = true;
            }
        } else if (n.type == 9) {
            continue;  // access unit delimiter
        } else {
            const uint32_t be = __builtin_bswap32(static_cast<uint32_t>(n.n));
            const uint8_t* b = reinterpret_cast<const uint8_t*>(&be);
            avcc.insert(avcc.end(), b, b + 4);
            avcc.insert(avcc.end(), n.p, n.p + n.n);
        }
    }
    bool hasIdr = false;
    for (const Nal& n : nals) hasIdr |= (n.type == 5);
    if (paramsChanged && !d->sps.empty() && !d->pps.empty()) {
        if (d->tryHotSwap()) {
            XC_LOGI("hw_decoder_vt: parameter sets changed, session kept");
        } else {
            if (!d->createSession()) {
                out.error = true;
                return false;
            }
            d->needIdr = !hasIdr;  // a new session cannot start on a P-frame
        }
    }
    if (d->needIdr) {
        if (!hasIdr) {
            out.pending = true;  // wait for the key frame the caller asked for
            return false;
        }
        d->needIdr = false;
    }
    if (!d->session) {
        out.pending = true;  // no SPS/PPS seen yet: wait for the first key frame
        return false;
    }
    if (avcc.empty()) {
        out.pending = true;  // parameter sets only
        return false;
    }

    CMBlockBufferRef block = nullptr;
    OSStatus st = CMBlockBufferCreateWithMemoryBlock(kCFAllocatorDefault, nullptr, avcc.size(), kCFAllocatorDefault, nullptr, 0,
                                                     avcc.size(), kCMBlockBufferAssureMemoryNowFlag, &block);
    if (st == noErr) st = CMBlockBufferReplaceDataBytes(avcc.data(), block, 0, avcc.size());
    CMSampleBufferRef sample = nullptr;
    if (st == noErr) {
        const size_t sz = avcc.size();
        st = CMSampleBufferCreateReady(kCFAllocatorDefault, block, d->fmt, 1, 0, nullptr, 1, &sz, &sample);
    }
    if (block) CFRelease(block);
    if (st != noErr || !sample) {
        out.error = true;
        return false;
    }

    __block CVPixelBufferRef result = nullptr;
    __block OSStatus cbStatus = noErr;
    VTDecodeInfoFlags infoFlags = 0;
    st = VTDecompressionSessionDecodeFrameWithOutputHandler(
        d->session, sample, 0, &infoFlags,
        ^(OSStatus status, VTDecodeInfoFlags, CVImageBufferRef image, CMTime, CMTime) {
            cbStatus = status;
            if (status == noErr && image) result = CVPixelBufferRetain(image);
        });
    if (st == noErr) st = VTDecompressionSessionWaitForAsynchronousFrames(d->session);
    CFRelease(sample);

    if (st != noErr || cbStatus != noErr || !result) {
        if (result) CVPixelBufferRelease(result);
        static int logged = 0;
        if (logged++ < 10)
            XC_LOGW("hw_decoder_vt: decode failed (call %d, frame %d)", static_cast<int>(st), static_cast<int>(cbStatus));
        // A dead session (e.g. after sleep) is rebuilt from the next key frame's parameter sets.
        if (st == kVTInvalidSessionErr || st == kVTVideoDecoderMalfunctionErr || st == kVTVideoDecoderBadDataErr) {
            d->destroySession();
            d->sps.clear();
            d->pps.clear();
        }
        out.error = true;
        return false;
    }

    if (CVPixelBufferLockBaseAddress(result, kCVPixelBufferLock_ReadOnly) != kCVReturnSuccess ||
        !CVPixelBufferIsPlanar(result) || CVPixelBufferGetPlaneCount(result) != 2) {
        CVPixelBufferRelease(result);
        out.error = true;
        return false;
    }
    d->held.push_back(result);
    while (d->held.size() > Impl::kKeep) d->releaseOldest();

    out.data = static_cast<const uint8_t*>(CVPixelBufferGetBaseAddressOfPlane(result, 0));
    out.pitchBytes = static_cast<uint32_t>(CVPixelBufferGetBytesPerRowOfPlane(result, 0));
    out.uv = static_cast<const uint8_t*>(CVPixelBufferGetBaseAddressOfPlane(result, 1));
    out.uvPitchBytes = static_cast<int>(CVPixelBufferGetBytesPerRowOfPlane(result, 1));
    out.width = static_cast<uint32_t>(CVPixelBufferGetWidth(result));
    out.height = static_cast<uint32_t>(CVPixelBufferGetHeight(result));
    out.visibleHeight = static_cast<int>(out.height);
    out.pitch = out.pitchBytes;
    out.size = static_cast<size_t>(out.pitchBytes) * out.height;
    out.pts = pts;
    out.isYuv420p = false;
    out.nv21 = false;

    if (!d->loggedFirst) {
        d->loggedFirst = true;
        XC_LOGI("hw_decoder_vt: first picture %ux%u (pitch %u)", out.width, out.height, out.pitchBytes);
    }
    timing_.decodeUs = static_cast<uint64_t>(
        std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - t0).count());
    return true;
}

void HwDecoder::releasePicture(const uint8_t*) {}

}  // namespace xc::media

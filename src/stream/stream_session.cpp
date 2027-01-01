// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP
#include <cstdint>
#include "stream/stream_session.h"

#include "stream/gfn_input.h"
#include "stream/h264_receiver.h"
#include "stream/net_diag.h"
#include "stream/rtcp_reporter.h"
#include "stream/video_repair.h"

#include "platform/platform.h"
#include "util/json.h"
#include "util/log.h"

#include <rtc/rtc.hpp>

#include "net/socket.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <charconv>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <mutex>
#include <optional>
#include <set>
#include <sstream>
#include <thread>
#include <vector>

namespace xc::stream {

namespace {

// Fixed values the xbox.com web client sends.
constexpr const char* kControlAccessKey = "4BDB3609-C1F1-4195-9B37-FEFF45DA8B8E";
constexpr const char* kHandshakeId = "be0bfc6d-1e83-4c8a-90ed-fa8601c5a179";
constexpr const char* kClientAppInstallId = "c97d7ee0-73b2-4239-bf1d-9d805a338429";
// SystemUiType of the system UIs this client draws itself.
constexpr int kShowVirtualKeyboard = 10;

// libdatachannel's name for one of its states ("checking", "srflx"...), for the log.
template <class T>
std::string named(const T& value) {
    std::ostringstream out;
    out << value;
    return out.str();
}

std::string uuid4() {
    uint8_t b[16];
    platform::randomBytes(b, sizeof b);
    b[6] = static_cast<uint8_t>((b[6] & 0x0f) | 0x40);
    b[8] = static_cast<uint8_t>((b[8] & 0x3f) | 0x80);
    char s[37];
    std::snprintf(s, sizeof s, "%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x", b[0], b[1],
                  b[2], b[3], b[4], b[5], b[6], b[7], b[8], b[9], b[10], b[11], b[12], b[13], b[14], b[15]);
    return s;
}

std::vector<std::string> midsInOrder(const std::string& sdp) {
    std::vector<std::string> mids;
    size_t pos = 0;
    while ((pos = sdp.find("a=mid:", pos)) != std::string::npos) {
        pos += 6;
        size_t end = sdp.find_first_of("\r\n", pos);
        mids.push_back(sdp.substr(pos, end - pos));
    }
    return mids;
}

bool parseRtxApt(const std::vector<std::string>& fmtps, int& outApt) {
    for (const auto& line : fmtps) {
        std::string lower = line;
        for (char& ch : lower) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
        size_t pos = 0;
        while ((pos = lower.find("apt=", pos)) != std::string::npos) {
            const bool boundary = (pos == 0 || lower[pos - 1] == ';' || lower[pos - 1] == ' ' || lower[pos - 1] == '\t');
            pos += 4;
            if (!boundary) continue;
            int apt = -1;
            const char* begin = lower.data() + pos;
            const char* end = lower.data() + lower.size();
            const auto [ptr, ec] = std::from_chars(begin, end, apt);
            if (ec == std::errc{} && ptr != begin && apt >= 0) {
                outApt = apt;
                return true;
            }
        }
    }
    return false;
}

void initRtcLogging() {
    static std::once_flag once;
    std::call_once(once, [] {
        rtc::InitLogger(rtc::LogLevel::Warning, [](rtc::LogLevel level, std::string message) {
            // libjuice emits EBADF (errno=9) while closing sockets on teardown;
            // downgrade it to warning so it does not pollute error reports.
            if (level <= rtc::LogLevel::Error &&
                message.find("poll failed, errno=9") == std::string::npos)
                XC_LOGE("rtc: %s", message.c_str());
            else
                XC_LOGW("rtc: %s", message.c_str());
        });
    });
}

}  // namespace

bool decodeTeredo(const std::string& ipv6, std::string& ipv4, int& port) {
    in6_addr a{};
    if (!net::parseIpv6Address(ipv6, &a)) return false;
    const uint8_t* b = a.s6_addr;
    if (!(b[0] == 0x20 && b[1] == 0x01 && b[2] == 0x00 && b[3] == 0x00)) return false;
    // Bytes 10-11: obfuscated (inverted) port; 12-15: inverted client IPv4.
    port = static_cast<uint16_t>(~((b[10] << 8) | b[11]));
    char s[16];
    std::snprintf(s, sizeof s, "%u.%u.%u.%u", b[12] ^ 0xff, b[13] ^ 0xff, b[14] ^ 0xff, b[15] ^ 0xff);
    ipv4 = s;
    return true;
}

struct StreamSession::Impl {
    IStreamSignaling& signaling;
    StreamTransportConfig transportCfg;
    StreamCallbacks cb;
    StreamOptions opt;

    std::shared_ptr<rtc::PeerConnection> pc;
    std::shared_ptr<rtc::DataChannel> chat, control, controlPartial, cursorChannel, input, inputReliable, message;
    std::vector<std::shared_ptr<rtc::DataChannel>> extraChannels;
    std::shared_ptr<rtc::Track> audio, video;

    std::mutex mutex;
    std::condition_variable cv;
    std::vector<rtc::Candidate> localCandidates;
    bool gatheringDone = false;
    bool handshakeDone = false;
    bool hasRemoteApplication = false;
    bool failed = false;
    std::string failReason;

    std::mutex gfnInputMutex;
    GfnInputEncoder gfnInput;
    GfnGamepadBurstLimiter gfnPadLimiter;
    uint64_t gfnPadSentCount = 0;
    uint64_t gfnPadThrottledCount = 0;
    uint64_t gfnPadEdgeCount = 0;
    uint64_t gfnPadReinforceCount = 0;
    uint64_t gfnPadBufferedDrops = 0;
    uint64_t gfnPadStatsLogMs = 0;
    bool gfnPadSeqWrapLogged = false;

    std::atomic<bool> open{false};
    std::atomic<bool> resolutionPending{false};  // 1440: asked at the first video frame
    std::atomic<bool> firstVideoSeen{false};
    std::atomic<bool> keyframePending{false};    // deferred from H264Receiver to avoid mSslMutex re-entrancy
    std::atomic<bool> closedNotified{false};
    std::atomic<uint32_t> inputSequence{1};
    uint64_t lastKeepaliveMs = 0;
    uint64_t lastGfnInputHeartbeatMs = 0;
    std::atomic<uint64_t> lastGfnCursorCaptureMs{0};
    uint64_t gfnStreamStartMs = 0;
    std::atomic<uint64_t> gfnHandshakeAtUs{0};
    uint32_t gfnQosSequence = 0;
    std::atomic<int> gfnPreHandshakeLogs{0};
    std::atomic<int> gfnPadSendLogs{0};
    std::atomic<int> gfnMouseSendLogs{0};
    std::atomic<int> xcloudMouseSendLogs{0};
    std::atomic<int> gfnKeySendLogs{0};
    std::atomic<int> gfnCursorEventLogs{0};
    std::atomic<uint32_t> gfnUnhandledControlLogs{0};
    std::atomic<bool> gfnRemoteCursorVisible{false};
    std::atomic<bool> keepaliveInFlight{false};
    std::mutex keepaliveMutex;
    std::condition_variable keepaliveCv;
    bool keepaliveWorkerStarted = false;
    bool keepaliveRequested = false;
    bool keepaliveStop = false;
    platform::Thread keepaliveThread;
    uint64_t lastKeyframeMs = 0;
    VideoReceiveStats videoStats;
    std::shared_ptr<RtcpReporter> videoReporter;
    std::shared_ptr<RtcpReporter> audioReporter;
    std::shared_ptr<TwccTracker> twccTracker;
    int videoTwccExtId = 0;
    int audioTwccExtId = 0;
    std::weak_ptr<H264Receiver> videoReceiver;  // owned by the video track
    std::string remoteOfferSdp;
    media::VideoCodec videoCodecSelected = media::VideoCodec::H264;
    std::vector<uint8_t> videoKeptMediaPts;
    bool videoRepairConfigured = false;
    struct RttProbeState {
        std::atomic<int> cachedRttMs{-1};
        std::atomic<bool> inFlight{false};
        std::atomic<bool> cancelled{false};
        std::mutex mutex;
        std::condition_variable cv;
        bool workerStarted = false;
        bool requested = false;
        std::weak_ptr<rtc::PeerConnection> weakPc;
        std::weak_ptr<H264Receiver> weakRx;
        std::function<std::optional<int>()> testProbe;
    };
    std::shared_ptr<RttProbeState> rttState = std::make_shared<RttProbeState>();
    std::mutex rttProbeTestMutex;
    std::function<std::optional<int>()> rttProbeForTest;
    std::atomic<bool> hasRttProbeForTest{false};
    std::atomic<uint64_t> lastRttProbeMs{0};
    std::atomic<bool> rttProbeStarted{false};
    std::atomic<bool> closed{false};
    // The video receiver (a media handler, which libdatachannel may still be
    // running after the session is gone) reaches the session through this.
    struct Guard {
        std::mutex mutex;
        Impl* self = nullptr;
    };
    std::shared_ptr<Guard> guard = std::make_shared<Guard>();
    std::atomic<int> otherInputReports{0};
    // Controllers: which slots are attached; what each sent last and when
    // (sendGamepad's thread). A pad that didn't change is sent again only
    // every kPadRepeatMs, not at the input loop's rate.
    static constexpr uint64_t kPadRepeatMs = 50;
    std::atomic<uint32_t> padsAttached{0};
    GamepadFrame lastPad[4];
    uint64_t lastPadMs[4] = {};
    // After the picture stopped for a while (a lag spike), the server may
    // keep receiving the pad and ignore it: the pads are announced again.
    std::atomic<uint64_t> lastVideoMs{0};
    std::atomic<bool> padsStale{false};
    bool loggedFirstView = false;
    bool loggedFirstMenu = false;

    Impl(IStreamSignaling& s, StreamCallbacks c, StreamOptions o)
        : signaling(s), transportCfg(s.transportConfig()), cb(std::move(c)), opt(std::move(o)) {}

    double nowMs() const { return stream::clockMs(); }

    void fail(const std::string& reason, bool recoverable = true,
              SessionEndCause cause = SessionEndCause::Other) {
        {
            std::lock_guard<std::mutex> lock(mutex);
            if (!failed) {
                failed = true;
                failReason = reason;
            }
        }
        cv.notify_all();
        open = false;
        if (!closedNotified.exchange(true)) {
            XC_LOGW("stream closed: %s", reason.c_str());
            if (cb.closed) cb.closed(reason, recoverable, cause);
        }
    }

    static void sendText(const std::shared_ptr<rtc::DataChannel>& ch, const std::string& text) {
        // The web client sends its JSON as binary (TextEncoder) messages.
        if (!ch || !ch->isOpen()) return;
        try {
            ch->send(reinterpret_cast<const rtc::byte*>(text.data()), text.size());
        } catch (const std::exception& e) {
            XC_LOGW("send on %s: %s", ch->label().c_str(), e.what());
        }
    }

    static bool sendBinary(const std::shared_ptr<rtc::DataChannel>& ch, const uint8_t* data, size_t size) {
        if (!ch || !ch->isOpen() || !data || size == 0) return false;
        try {
            // libdatachannel returns false for a buffered send. It has still
            // accepted the packet, so the next report needs a new sequence.
            ch->send(reinterpret_cast<const rtc::byte*>(data), size);
            return true;
        } catch (const std::exception& e) {
            XC_LOGW("send on %s: %s", ch->label().c_str(), e.what());
            return false;
        }
    }

    static void sendBinary(const std::shared_ptr<rtc::DataChannel>& ch, const std::vector<uint8_t>& data) {
        sendBinary(ch, data.data(), data.size());
    }

    static std::string asText(const rtc::message_variant& m) {
        if (auto s = std::get_if<std::string>(&m)) return *s;
        const auto& b = std::get<rtc::binary>(m);
        return std::string(reinterpret_cast<const char*>(b.data()), b.size());
    }

    // --- message channel -----------------------------------------------------

    std::shared_ptr<rtc::DataChannel> snapshotInput() {
        std::lock_guard<std::mutex> lock(mutex);
        return input;
    }

    std::shared_ptr<rtc::DataChannel> snapshotInputReliable() {
        std::lock_guard<std::mutex> lock(mutex);
        return inputReliable ? inputReliable : input;
    }

    std::shared_ptr<rtc::DataChannel> snapshotControl() {
        std::lock_guard<std::mutex> lock(mutex);
        return control;
    }

    std::shared_ptr<rtc::DataChannel> snapshotControlPartial() {
        std::lock_guard<std::mutex> lock(mutex);
        return controlPartial;
    }

    std::shared_ptr<rtc::DataChannel> snapshotMessage() {
        std::lock_guard<std::mutex> lock(mutex);
        return message;
    }

    std::shared_ptr<rtc::Track> snapshotVideo() {
        std::lock_guard<std::mutex> lock(mutex);
        return video;
    }

    std::shared_ptr<rtc::Track> snapshotAudio() {
        std::lock_guard<std::mutex> lock(mutex);
        return audio;
    }

    std::string messageEnvelope(const std::string& target, const json::Value& content) {
        json::Value v = json::Value::object();
        v.set("type", "Message");
        v.set("content", content.dump());
        v.set("id", uuid4());
        v.set("target", target);
        v.set("cv", "");
        return v.dump();
    }

    void completeTransaction(const std::string& id, const json::Value& content) {
        json::Value v = json::Value::object();
        v.set("type", "TransactionComplete");
        v.set("content", content.dump());
        v.set("id", id);
        v.set("cv", "");
        sendText(snapshotMessage(), v.dump());
    }

    void cancelTransaction(const std::string& id) {
        json::Value v = json::Value::object();
        v.set("type", "ReceiverCancel");
        v.set("id", id);
        v.set("cv", "");
        sendText(snapshotMessage(), v.dump());
    }

    void sendDimensionsForAlias(const std::string& alias) {
        auto msgCh = snapshotMessage();
        int w = 1920, h = 1080;
        if (alias == "1440") {
            w = 2560;
            h = 1440;
        } else if (alias == "720" || alias == "720HQ") {
            w = 1280;
            h = 720;
        }
        json::Value dims = json::Value::object();
        // horizontal / vertical: the screen's physical size in millimetres,
        // as the web client derives it (a 19" 16:9 panel's).
        dims.set("horizontal", 423);
        dims.set("vertical", 238);
        dims.set("preferredWidth", w);
        dims.set("preferredHeight", h);
        dims.set("safeAreaLeft", 0);
        dims.set("safeAreaTop", 0);
        dims.set("safeAreaRight", w);
        dims.set("safeAreaBottom", h);
        dims.set("supportsCustomResolution", true);
        sendText(msgCh, messageEnvelope("/streaming/characteristics/dimensionschanged", dims));
    }

    void sendResolution(const std::string& alias) {
        // The HQ tiers and 1440 need Game Pass Ultimate in a market where
        // they're enabled; elsewhere the service ignores them and keeps what
        // it had (1080 at the start). 720: the plain tier first, then:
        // measured, "720" switches in a few seconds, "720HQ" is ignored in Brazil.
        // 1440 alone, as the xbox.com client sends it (never 1080 before it).
        opt.resolutionAlias = alias;
        bool midStream = false;
        {
            std::lock_guard<std::mutex> lock(mutex);
            midStream = handshakeDone;
        }
        if (midStream) {
            sendDimensionsForAlias(alias);
        }
        std::string base = alias;
        if (base.size() > 2 && base.compare(base.size() - 2, 2, "HQ") == 0) base.resize(base.size() - 2);
        // The user's own Xbox offers every tier on any plan: just the one asked for.
        if (signaling.isHome() || opt.tierSequence == "hq" || opt.tierSequence == "late") base = alias;
        // 1080HQ alone too, as the xbox.com client sends it: a plain "1080"
        // first pins the plain tier. Measured 2026-11-10 in a Fortnite match
        // (Brazil): 1080 then 1080HQ ~11.3 Mbps p50, QP ~28; 1080HQ alone
        // ~16.4 Mbps, QP ~26 (2 sessions each). 720 keeps the plain tier first.
        // Note: 720p -> 1080HQ/1440 upshifts are staged by StreamPlayer (plain
        // "1080" first, then HQ once 1920x1080 frames arrive) because sending
        // "1080HQ" immediately while still in 720p cancels xCloud's upshift.
        if (alias == "1080HQ" && opt.tierSequence != "plain") base = alias;
        auto send = [this](const std::string& a) {
            json::Value res = json::Value::object();
            res.set("message", "userRequestedResolutionUpdate");
            res.set("resolutionAlias", a);
            sendText(snapshotControl(), res.dump());
            XC_LOGI("requested stream resolution %s", a.c_str());
        };
        send(base);
        if (alias != base) send(alias);
        if (midStream) requestKeyframe();
    }

    void sendClientConfig() {
        auto msgCh = snapshotMessage();
        json::Value ver = json::Value::array();
        ver.push(0);
        ver.push(2);
        ver.push(0);
        json::Value ui = json::Value::object();
        ui.set("version", ver);
        json::Value systemUis = json::Value::array();
        if (cb.textInput) systemUis.push(kShowVirtualKeyboard);
        ui.set("systemUis", systemUis);
        sendText(msgCh, messageEnvelope("/streaming/systemUi/configuration", ui));

        json::Value install = json::Value::object();
        install.set("clientAppInstallId", kClientAppInstallId);
        sendText(msgCh, messageEnvelope("/streaming/properties/clientappinstallidchanged", install));

        json::Value orientation = json::Value::object();
        orientation.set("orientation", 0);
        sendText(msgCh, messageEnvelope("/streaming/characteristics/orientationchanged", orientation));

        json::Value touch = json::Value::object();
        touch.set("touchInputEnabled", false);
        sendText(msgCh, messageEnvelope("/streaming/characteristics/touchinputenabledchanged", touch));

        sendText(msgCh, messageEnvelope("/streaming/characteristics/clientdevicecapabilities", json::Value::object()));

        // The picture's size, as the web client sends its video element's:
        // a 1440p tier needs a 1440p one (the display itself is 4K), 720p needs 1280x720.
        sendDimensionsForAlias(opt.resolutionAlias);

        // Last of the web client's handshake: the title isn't constrained.
        json::Value constrain = json::Value::object();
        constrain.set("constrain", false);
        json::Value tx = json::Value::object();
        tx.set("type", "TransactionStart");
        tx.set("content", constrain.dump());
        tx.set("id", uuid4());
        tx.set("target", "/streaming/title/constrain");
        tx.set("cv", "");
        sendText(msgCh, tx.dump());
    }

    void sendGamepadChanged(int index, bool added) {
        if (index >= 0 && index < 32) {
            if (added) padsAttached |= 1u << index;
            else padsAttached &= ~(1u << index);
        }
        json::Value v = json::Value::object();
        v.set("message", "gamepadChanged");
        v.set("gamepadIndex", index);
        v.set("wasAdded", added);
        sendText(snapshotControl(), v.dump());
    }

    void onHandshakeAck() {
        XC_LOGI("message channel handshake complete");
        json::Value auth = json::Value::object();
        auth.set("message", "authorizationRequest");
        auth.set("accessKey", kControlAccessKey);
        sendText(snapshotControl(), auth.dump());
        // Same sequence as the web client: reset slot 0, then attach the pad.
        sendGamepadChanged(0, true);
        sendGamepadChanged(0, false);
        sendGamepadChanged(0, true);
        // 1440 once the picture is running (the first video frame), as the
        // xbox.com client sends it; the other tiers right away.
        if (opt.tierSequence == "none")
            XC_LOGI("stream resolution: none requested (tierseq=none)");
        else if ((opt.resolutionAlias == "1440" && !signaling.isHome()) || opt.tierSequence == "late")
            resolutionPending = true;
        else if (!opt.resolutionAlias.empty())
            sendResolution(opt.resolutionAlias);


        // PSBox sends gamepad and KBM reports only (no native xCloud touch
        // packets), so announce 0 touch points by default like desktop
        // xbox.com/play. Announcing touch + toggling touchInputEnabled breaks
        // cross-platform games like Genshin Impact on the naming screen (#757).
        sendBinary(snapshotInput(), clientMetadataReport(0, nowMs(), static_cast<uint8_t>(std::getenv("XC_TOUCH_POINTS") ? std::atoi(std::getenv("XC_TOUCH_POINTS")) : 0)));
        sendClientConfig();
        {
            std::lock_guard<std::mutex> lock(mutex);
            handshakeDone = true;
        }
        open = true;
        cv.notify_all();
    }

    void onMessageChannel(const rtc::message_variant& m) {
        std::string text = asText(m);
        auto j = json::parse(text);
        if (!j) {
            XC_LOGW("message channel: unparsable %s", text.substr(0, 200).c_str());
            return;
        }
        std::string type = (*j)["type"].str();
        if (type == "HandshakeAck") {
            onHandshakeAck();
            return;
        }
        if (type == "SenderCancel") {
            XC_LOGI("message channel: the server withdrew %s", (*j)["id"].str().c_str());
            if (cb.textInputCancelled) cb.textInputCancelled((*j)["id"].str());
            return;
        }
        if (type != "Message" && type != "TransactionStart") {
            XC_LOGD("message channel: %s", text.substr(0, 300).c_str());
            return;
        }
        std::string target = (*j)["target"].str();
        std::string id = (*j)["id"].str();
        XC_LOGI("message %s %s", type.c_str(), target.c_str());
        if (target == "/streaming/properties/titleinfo") {
            auto info = json::parse((*j)["content"].str());
            if (info && (*info)["focused"].isBool() && cb.titleFocus) cb.titleFocus((*info)["focused"].asBool());
        }
        if (target == "/streaming/sessionLifetimeManagement/serverInitiatedDisconnect") {
            std::string body = (*j)["content"].str();
            XC_LOGW("server disconnect: %s", body.substr(0, 300).c_str());
            completeTransaction(id, json::Value(""));
            // A warning shares this message with the real kicks: the session
            // goes on (the xbox.com client only shows a notice).
            auto content = json::parse(body);
            std::string reason = content ? (*content)["reason"].str() : std::string();
            if (reason == "WarningForBeingIdle") {
                if (cb.idleWarning) cb.idleWarning(static_cast<int>((*content)["secondsUntilKick"].asInt(120)));
            } else if (reason == "KickForClosedGame") {
                // The game itself quit (or failed to start) on the server.
                char hr[16];
                std::snprintf(hr, sizeof hr, "0x%08X", static_cast<unsigned>((*content)["hr"].asInt()));
                fail(std::string("the game closed on the server (") + hr + ")", false);
            } else {
                fail(reason.empty() ? "the server ended the session" : "the server ended the session (" + reason + ")",
                     false, streamingTimeEndCause(reason));
            }
        } else if (target == "/streaming/systemUi/messages/ShowVirtualKeyboard" && cb.textInput) {
            auto content = json::parse((*j)["content"].str());
            TextInputRequest req;
            req.id = id;
            if (content) {
                req.title = (*content)["TitleText"].str();
                req.description = (*content)["DescriptionText"].str();
                req.defaultText = (*content)["DefaultText"].str();
                req.inputScope = static_cast<int>((*content)["InputScope"].asInt());
                req.maxLength = static_cast<int>((*content)["MaxLength"].asInt());
            }
            XC_LOGI("the game asks for text (scope %d, up to %d characters)", req.inputScope, req.maxLength);
            cb.textInput(req);
        } else if (target == "/streaming/systemUi/messages/ShowMessageDialog") {
            // No dialog UI yet: log it and pick the first (default) button.
            auto content = json::parse((*j)["content"].str());
            if (content)
                XC_LOGW("server dialog: %s / %s", (*content)["TitleText"].str().c_str(),
                        (*content)["ContentText"].str().c_str());
            json::Value result = json::Value::object();
            result.set("Result", 0);
            completeTransaction(id, result);
        }
    }

    // --- set-up ---------------------------------------------------------------

    std::shared_ptr<rtc::DataChannel> makeChannel(const char* label, const char* protocol,
                                                  bool unordered = false,
                                                  std::optional<unsigned int> maxRetransmits = std::nullopt) {
        rtc::DataChannelInit init;
        init.protocol = protocol;
        init.reliability.unordered = unordered;
        init.reliability.maxRetransmits = maxRetransmits;
        auto ch = pc->createDataChannel(label, init);
        ch->onOpen([label] { XC_LOGI("data channel %s open", label); });
        ch->onClosed([this, label] {
            XC_LOGI("data channel %s closed", label);
            // The voice "chat" channel is optional (Xbox closes it on accounts/titles
            // without chat support); never tear down an active stream when only chat closes.
            if (open && std::string_view(label) != "chat") fail(std::string("data channel ") + label + " closed");
        });
        return ch;
    }

    static std::string hexPreview(const uint8_t* data, size_t len, size_t maxBytes = 16) {
        if (!data || len == 0) return "";
        const size_t n = std::min(len, maxBytes);
        std::string out;
        out.reserve(n * 3);
        static constexpr char kHex[] = "0123456789abcdef";
        for (size_t i = 0; i < n; ++i) {
            if (i) out.push_back(' ');
            out.push_back(kHex[(data[i] >> 4) & 0xFu]);
            out.push_back(kHex[data[i] & 0xFu]);
        }
        if (len > n) out += " ...";
        return out;
    }

    uint64_t gfnTimestampUs() const {
        const uint64_t now = platform::nowUs();
        const uint64_t base = gfnHandshakeAtUs.load(std::memory_order_acquire);
        return (base > 0 && now >= base) ? (now - base) : 0u;
    }

    void onNvstCursorMessage(const rtc::message_variant& m) {
        bool parsed = false;
        bool visible = false;
        if (const auto* text = std::get_if<std::string>(&m)) {
            if (auto j = json::parse(*text)) {
                const std::string t = (*j)["type"].str();
                if ((*j)["visible"].isBool()) {
                    visible = (*j)["visible"].asBool();
                    parsed = true;
                } else if ((*j)["cursorId"].isNumber()) {
                    visible = (*j)["cursorId"].asInt(0) != 0;
                    parsed = true;
                } else if (t == "hide" || t == "hidden" || t == "none") {
                    visible = false;
                    parsed = true;
                } else if (t == "show" || t == "predefined" || t == "custom") {
                    visible = true;
                    parsed = true;
                }
            }
            if (gfnCursorEventLogs.fetch_add(1, std::memory_order_relaxed) < 8) {
                XC_LOGI("GFN cursor_channel text (%zu B, parsed=%d visible=%d): %s",
                        text->size(), parsed ? 1 : 0, visible ? 1 : 0, text->substr(0, 120).c_str());
            }
        } else if (const auto* bytes = std::get_if<rtc::binary>(&m); bytes && !bytes->empty()) {
            const auto* d = reinterpret_cast<const uint8_t*>(bytes->data());
            if (bytes->size() >= 4) {
                const uint16_t code = static_cast<uint16_t>(d[0]) | (static_cast<uint16_t>(d[1]) << 8);
                if (code == 0x010Fu && bytes->size() >= 6) {
                    const uint32_t cursorId = (bytes->size() >= 8)
                        ? (static_cast<uint32_t>(d[4]) |
                           (static_cast<uint32_t>(d[5]) << 8) |
                           (static_cast<uint32_t>(d[6]) << 16) |
                           (static_cast<uint32_t>(d[7]) << 24))
                        : (static_cast<uint32_t>(d[4]) | (static_cast<uint32_t>(d[5]) << 8));
                    visible = (cursorId != 0);
                    parsed = true;
                } else if (code == 0x0110u) {
                    visible = true;
                    parsed = true;
                }
            }
            if (gfnCursorEventLogs.fetch_add(1, std::memory_order_relaxed) < 8) {
                XC_LOGI("GFN cursor_channel bin (%zu B, parsed=%d visible=%d): [%s]",
                        bytes->size(), parsed ? 1 : 0, visible ? 1 : 0,
                        hexPreview(d, bytes->size()).c_str());
            }
        }
        if (parsed && gfnRemoteCursorVisible.exchange(visible, std::memory_order_acq_rel) != visible) {
            XC_LOGI("GFN remote cursor %s", visible ? "visible" : "hidden");
            if (cb.remoteCursor) cb.remoteCursor(visible);
        }
    }

    void onNvstControl(const rtc::message_variant& m) {
        const auto* bytes = std::get_if<rtc::binary>(&m);
        if (!bytes) return;
        const auto* raw = reinterpret_cast<const uint8_t*>(bytes->data());
        bool handled = false;
        if (bytes->size() >= 4) {
            const uint16_t code = static_cast<uint16_t>(raw[0]) | (static_cast<uint16_t>(raw[1]) << 8);
            if (code == 0x010Fu || code == 0x0110u) {
                onNvstCursorMessage(m);
                handled = true;
            }
        }
        forEachControlEvent(raw, bytes->size(),
                            [this, &handled](const Vibration& v) {
            handled = true;
            if (cb.vibration) cb.vibration(v);
        },
                            [this, &handled](uint16_t code, uint32_t value) {
            handled = true;
            if (code == 0x0109) {
                XC_LOGI("GFN server ended session (0x%08x)", static_cast<unsigned>(value));
                fail("GeForce NOW server ended the session", false);
            } else {
                XC_LOGI("GFN session time warning (0x%04x): %u", static_cast<unsigned>(code),
                        static_cast<unsigned>(value));
            }
        });
        if (!handled && bytes->size() >= 2 &&
            gfnUnhandledControlLogs.fetch_add(1, std::memory_order_relaxed) < 16) {
            const uint16_t code = static_cast<uint16_t>(raw[0]) | (static_cast<uint16_t>(raw[1]) << 8);
            XC_LOGI("GFN control unhandled msg (code=0x%04x, %zu B): [%s]",
                    static_cast<unsigned>(code), bytes->size(),
                    hexPreview(raw, bytes->size(), 32u).c_str());
        }
    }

    void sendGfnQos() {
        if (!open || !transportCfg.clientOpensInput) return;
        const auto ch = snapshotControlPartial();
        if (!ch || !ch->isOpen()) return;
        const uint64_t nowMs = platform::nowMs();
        const auto packet = nvstQosPacket(gfnQosSequence + 1, nowMs - gfnStreamStartMs);
        if (sendBinary(ch, packet.data(), packet.size())) {
            if (++gfnQosSequence == 1) XC_LOGI("GFN NVST QoS 0x0207 first report sent");
        }
        // Periodically assert cursor capture (0x0308 = 1) every 1 s (matches OpenNOW-PS5)
        // so external launchers (Battle.net, EA, Steam) composite their cursor in the video.
        uint64_t prevCapMs = lastGfnCursorCaptureMs.load(std::memory_order_acquire);
        if (nowMs >= prevCapMs + 1000 &&
            lastGfnCursorCaptureMs.compare_exchange_strong(prevCapMs, nowMs, std::memory_order_acq_rel)) {
            const auto cmd = nvstCursorCaptureCommand(true);
            sendBinary(ch, cmd.data(), cmd.size());
        }
    }

    void openNvstInput(const std::string& offer) {
        // A GFN seat offers SCTP, but expects its input channels to be opened
        // locally. The reliable one delivers the input protocol version (0x0e
        // or 0x020e) and expects the client to echo the handshake packet back.
        const std::string attr = "a=ri.partialReliableThresholdMs:";
        auto pos = offer.find(attr);
        int lifetimeMs = 0;
        if (pos != std::string::npos) {
            std::from_chars(offer.data() + pos + attr.size(), offer.data() + offer.size(), lifetimeMs);
        }
        if (lifetimeMs <= 0 || lifetimeMs > 65535) {
            lifetimeMs = signaling.partialReliableThresholdMs();
        }
        if (lifetimeMs <= 0 || lifetimeMs > 65535) {
            lifetimeMs = 300;
        }
        rtc::DataChannelInit partial;
        partial.reliability.unordered = true;
        partial.reliability.maxPacketLifeTime = std::chrono::milliseconds(lifetimeMs);
        auto relCh = makeChannel("input_channel_v1", "");
        auto partialCh = pc->createDataChannel("input_channel_partially_reliable", partial);
        auto controlPartialCh = pc->createDataChannel("control_channel_partially_reliable", partial);
        // Intentionally do NOT open "cursor_channel" without a local PNG cursor renderer
        // (matches OpenNOW-PS5): opening cursor_channel tells GFN to offload cursor sprites
        // out of the H.264 video stream, making the remote cursor invisible. Keeping it closed
        // with 0x0308=1 makes GFN composite the cursor directly into the video stream.
        {
            std::lock_guard<std::mutex> lock(mutex);
            inputReliable = relCh;
            input = partialCh;
            controlPartial = controlPartialCh;
            cursorChannel.reset();
            gfnStreamStartMs = platform::nowMs();
            lastGfnCursorCaptureMs.store(0, std::memory_order_release);
        }
        controlPartialCh->onOpen([this] {
            XC_LOGI("data channel control_channel_partially_reliable open");
            const auto cmd = nvstCursorCaptureCommand(true);
            sendBinary(snapshotControlPartial(), cmd.data(), cmd.size());
            lastGfnCursorCaptureMs.store(platform::nowMs(), std::memory_order_release);
            XC_LOGI("GFN cursor capture 0x0308=1 sent on control_channel_partially_reliable");
        });
        controlPartialCh->onClosed([] { XC_LOGI("data channel control_channel_partially_reliable closed"); });
        controlPartialCh->onMessage([this](rtc::message_variant m) { onNvstControl(m); });
        partialCh->onOpen([] { XC_LOGI("data channel input_channel_partially_reliable open"); });
        partialCh->onClosed([this] {
            XC_LOGI("data channel input_channel_partially_reliable closed");
            if (open) fail("data channel input_channel_partially_reliable closed");
        });
        partialCh->onMessage([this](rtc::message_variant m) { onNvstControl(m); });
        relCh->onMessage([this](rtc::message_variant m) {
            auto bytes = std::get_if<rtc::binary>(&m);
            if (!bytes) {
                if (gfnPreHandshakeLogs.fetch_add(1, std::memory_order_relaxed) < 8) {
                    XC_LOGI("GFN input_channel_v1 text msg: %s", asText(m).substr(0, 120).c_str());
                }
                return;
            }
            auto data = reinterpret_cast<const uint8_t*>(bytes->data());
            bool handshake = false;
            uint16_t protoVer = 2;
            uint16_t wireMask = 0;
            {
                std::lock_guard<std::mutex> lock(gfnInputMutex);
                handshake = gfnInput.acceptHandshake(data, bytes->size());
                if (handshake) {
                    gfnPadLimiter.reset();
                    gfnPadStatsLogMs = platform::nowMs();
                }
                protoVer = gfnInput.protocolVersion();
                wireMask = gfnInput.wireConnectedMask(0);
            }
            if (handshake) {
                gfnHandshakeAtUs.store(platform::nowUs(), std::memory_order_release);
                auto rel = snapshotInputReliable();
                // NVST WebRTC requires echoing the handshake packet back on
                // input_channel_v1 before the server accepts input events.
                sendBinary(rel, data, bytes->size());
                // Signal controller haptics enabled (type 13) right after handshake.
                std::vector<uint8_t> hapticsPkt;
                {
                    std::lock_guard<std::mutex> lock(gfnInputMutex);
                    hapticsPkt = gfnInput.encodeHapticsEnabled(true, gfnTimestampUs());
                }
                sendBinary(rel, hapticsPkt);
                XC_LOGI("GFN input handshake accepted (v%u, %zu bytes [%s], wireMask=0x%04x), echoed + haptics=1",
                        static_cast<unsigned>(protoVer), bytes->size(),
                        hexPreview(data, bytes->size()).c_str(),
                        static_cast<unsigned>(wireMask));
                {
                    std::lock_guard<std::mutex> lock(mutex);
                    if (closed || failed) return;
                    open = true;
                    handshakeDone = true;
                }
                cv.notify_all();
            } else {
                if (!open.load(std::memory_order_acquire) &&
                    gfnPreHandshakeLogs.fetch_add(1, std::memory_order_relaxed) < 8) {
                    XC_LOGW("GFN input_channel_v1 unrecognized pre-handshake msg (%zu B): [%s]",
                            bytes->size(), hexPreview(data, bytes->size()).c_str());
                }
                onNvstControl(m);
            }
        });
    }

    void attachVideoTrackCallbacks(const std::shared_ptr<rtc::Track>& track,
                                   media::VideoCodec codec = media::VideoCodec::H264) {
        guard->self = this;
        auto rx = std::make_shared<H264Receiver>(
            [g = guard] {
                std::lock_guard<std::mutex> lock(g->mutex);
                if (!g->self || !g->self->open) return;
                // Defer control data-channel send outside DtlsTransport::ReadCallback
                // (which holds mSslMutex in MbedTLS).
                g->self->keyframePending.store(true, std::memory_order_relaxed);
            },
            videoStats, 90, codec);
        rx->setSimulatedLoss(opt.simulatedVideoLoss);
        this->videoReceiver = rx;
        videoReporter = std::make_shared<RtcpReporter>(90000, opt.maxBitrate);
        rx->addToChain(videoReporter);
        track->setMediaHandler(rx);
        track->onFrame([this, weakRx = std::weak_ptr<H264Receiver>(rx)](rtc::binary data, rtc::FrameInfo info) {
            static thread_local bool s_netPinned = false;
            if (!s_netPinned) {
                platform::setThreadAffinity(platform::ThreadRole::Network, "xcloud_net");
                s_netPinned = true;
            }
            firstVideoSeen.store(true, std::memory_order_relaxed);
            uint64_t now = platform::nowMs();
            uint64_t last = lastVideoMs.exchange(now);
            if (last && now - last >= 1500) {
                XC_LOGI("picture back after %llu ms: announcing the controllers again",
                        static_cast<unsigned long long>(now - last));
                padsStale = true;
            }
            if (cb.video) {
                auto lockedRx = weakRx.lock();
                cb.video(reinterpret_cast<const uint8_t*>(data.data()), data.size(), info.timestamp,
                         lockedRx ? lockedRx->firstPacketUs(info.timestamp) : 0);
            }
        });
    }

    void configureVideoRepairAndFilter(const std::string& sdp, media::VideoCodec codec,
                                       const std::vector<uint8_t>& fallbackPts, bool requireFidSsrc) {
        RtxFecNegotiation neg = parseAnswerRtxAndFlexFec(sdp, codec, requireFidSsrc);
        if (neg.mediaPts.empty() && !fallbackPts.empty()) {
            neg.mediaPts = fallbackPts;
            if (neg.mediaPt == 0) neg.mediaPt = neg.mediaPts.front();
        }
        XC_LOGI("sdp %s: repair codec=%s mediaPts=%zu (primary=%u) rtx=%s (pt=%u ssrc=%u) flexfec=%s (pt=%u ssrc=%u)",
                requireFidSsrc ? "answer" : "remote-offer",
                media::videoCodecName(codec),
                neg.mediaPts.size(), static_cast<unsigned>(neg.mediaPt),
                neg.rtxAccepted ? "accepted" : "no", static_cast<unsigned>(neg.rtxPt), neg.rtxSsrc,
                neg.fecAccepted ? "accepted" : "no", static_cast<unsigned>(neg.fecPt), neg.fecSsrc);
        if (auto rx = videoReceiver.lock()) {
            rx->configureRepair(neg);
            rx->setPrimaryFilter(neg.mediaPts, neg.mediaSsrc);
        }
        if (videoReporter && (neg.mediaSsrc != 0 || !neg.mediaPts.empty() || neg.mediaPt != 0)) {
            if (!neg.mediaPts.empty()) {
                videoReporter->setPrimaryFilter(neg.mediaSsrc, neg.mediaPts);
            } else {
                videoReporter->setPrimaryFilter(neg.mediaSsrc, neg.mediaPt);
            }
        }
        const int vTwcc = parseTwccExtIdForMedia(sdp, "video", /*requireRtcpFb=*/true);
        const int aTwcc = parseTwccExtIdForMedia(sdp, "audio", /*requireRtcpFb=*/false);
        if (vTwcc > 0) {
            std::shared_ptr<TwccTracker> tracker;
            std::shared_ptr<RtcpReporter> vRep;
            std::shared_ptr<RtcpReporter> aRep;
            {
                std::lock_guard<std::mutex> lock(mutex);
                if (!twccTracker) twccTracker = std::make_shared<TwccTracker>();
                tracker = twccTracker;
                videoTwccExtId = vTwcc;
                audioTwccExtId = aTwcc;
                vRep = videoReporter;
                aRep = audioReporter;
            }
            if (vRep) vRep->setTwcc(tracker, vTwcc, /*emitFeedback=*/true);
            if (aRep && aTwcc > 0) aRep->setTwcc(tracker, aTwcc, /*emitFeedback=*/false);
            XC_LOGI("sdp %s: TWCC enabled (videoExt=%d audioExt=%d)",
                    requireFidSsrc ? "answer" : "remote-offer", vTwcc, aTwcc);
        }
        videoRepairConfigured = true;
    }

    void createPeer() {
        initRtcLogging();
        XC_LOGI("webrtc: createPeer starting (remoteOffersFirst=%d, requiresXboxHandshake=%d)",
                transportCfg.remoteOffersFirst ? 1 : 0, transportCfg.requiresXboxHandshake ? 1 : 0);
        if (std::string res = platform::diagnostics(); !res.empty()) XC_LOGI("webrtc: resources before the peer: %s", res.c_str());
        rtc::Configuration config;
        config.disableAutoNegotiation = true;
        for (const auto& ice : transportCfg.iceServers) {
            for (const auto& url : ice.urls) {
                if (url.empty()) continue;
                try {
                    rtc::IceServer srv(url);
                    if (!ice.username.empty()) srv.username = ice.username;
                    if (!ice.credential.empty()) srv.password = ice.credential;
                    config.iceServers.push_back(std::move(srv));
                } catch (const std::exception& e) {
                    XC_LOGW("ignoring ICE server %s: %s", url.c_str(), e.what());
                }
            }
        }
    std::shared_ptr<rtc::PeerConnection> pcSnap;
        try {
            pcSnap = std::make_shared<rtc::PeerConnection>(config);
        } catch (const std::exception& e) {
            XC_LOGE("webrtc: PeerConnection failed to create: %s", e.what());
            if (std::string res = platform::diagnostics(); !res.empty()) XC_LOGE("webrtc: resources at the failure: %s", res.c_str());
            fail(std::string("WebRTC peer creation failed: ") + e.what());
            return;
        }
        {
            std::lock_guard<std::mutex> lock(mutex);
            pc = pcSnap;
        }
        XC_LOGI("webrtc: PeerConnection created");
        if (std::string res = platform::diagnostics(); !res.empty()) XC_LOGI("webrtc: resources after the peer: %s", res.c_str());

        pc->onLocalCandidate([this](rtc::Candidate c) {
            // Its type and transport only: the address stays out of the log.
            XC_LOGI("webrtc: local ICE candidate: %s %s", named(c.type()).c_str(),
                    c.transportType() == rtc::Candidate::TransportType::Udp ? "udp" : "tcp");
            std::lock_guard<std::mutex> lock(mutex);
            localCandidates.push_back(std::move(c));
        });
        pc->onGatheringStateChange([this](rtc::PeerConnection::GatheringState s) {
            XC_LOGI("webrtc: ICE gathering %s", named(s).c_str());
            if (s == rtc::PeerConnection::GatheringState::Complete) {
                {
                    std::lock_guard<std::mutex> lock(mutex);
                    gatheringDone = true;
                }
                cv.notify_all();
            }
        });
        pc->onIceStateChange([](rtc::PeerConnection::IceState s) { XC_LOGI("webrtc: ICE state %s", named(s).c_str()); });
        pc->onStateChange([this](rtc::PeerConnection::State s) {
            XC_LOGI("peer connection state: %d (%s)", static_cast<int>(s), named(s).c_str());
            if (s == rtc::PeerConnection::State::Connected) {
                if (!transportCfg.requiresXboxHandshake && !hasRemoteApplication) {
                    {
                        std::lock_guard<std::mutex> lock(mutex);
                        handshakeDone = true;
                    }
                    open = true;
                    cv.notify_all();
                }
                if (netdiag::enabled()) {
                    // The pair is read off this thread: the ICE agent may be busy on it.
                    try {
                        std::thread([w = std::weak_ptr<rtc::PeerConnection>(pc)] {
                            std::this_thread::sleep_for(std::chrono::milliseconds(500));
                            auto p = w.lock();
                            if (!p) return;
                            rtc::Candidate local, remote;
                            if (!p->getSelectedCandidatePair(&local, &remote)) {
                                XC_LOGW("netdiag: no selected candidate pair");
                                return;
                            }
                            // The local side by port only: a reflexive candidate would be the home's address.
                            XC_LOGI("netdiag: stream path: local port %u -> server %s:%u",
                                    static_cast<unsigned>(local.port().value_or(0)), remote.address().value_or("?").c_str(),
                                    static_cast<unsigned>(remote.port().value_or(0)));
                            if (auto port = local.port()) netdiag::watchSocket(*port);
                        }).detach();
                    } catch (const std::exception& e) {
                        XC_LOGW("netdiag: failed to spawn probe thread (%s)", e.what());
                    }
                }
            }
            if (s == rtc::PeerConnection::State::Failed) fail("WebRTC connection failed");
            if (s == rtc::PeerConnection::State::Disconnected) fail("WebRTC connection lost");
        });

        if (transportCfg.remoteOffersFirst) {
            pc->onDataChannel([this](std::shared_ptr<rtc::DataChannel> ch) {
                if (!ch) return;
                const std::string label = ch->label();
                XC_LOGI("server opened data channel: %s", label.c_str());

                const bool isInput = (label == "input_channel_partially_reliable" ||
                                      label == "input_channel_v1" ||
                                      label == "input");
                const bool isPartialControl = label == "control_channel_partially_reliable";
                const bool isControl = (isPartialControl || label == "control" || label == "controlV1" ||
                                        label == "control_channel" || label == "nvst_control");
                const bool isMessage = (label == "message");

                if (isInput && transportCfg.clientOpensInput) return;
                if (isInput) {
                    {
                        std::lock_guard<std::mutex> lock(mutex);
                        const bool isPrimary = (label == "input_channel_partially_reliable") || !input;
                        if (isPrimary) input = ch;
                        if (label == "input_channel_v1" || !inputReliable) inputReliable = ch;
                    }

                    ch->onMessage([this](rtc::message_variant m) {
                        if (!transportCfg.requiresXboxHandshake) return onNvstControl(m);
                        auto b = std::get_if<rtc::binary>(&m);
                        if (!b) return;
                        auto* d = reinterpret_cast<const uint8_t*>(b->data());
                        Vibration v;
                        if (parseVibration(d, b->size(), v) && cb.vibration) {
                            cb.vibration(v);
                        }
                    });

                    auto onInputOpen = [this, label] {
                        XC_LOGI("data channel %s open", label.c_str());
                        if (!transportCfg.requiresXboxHandshake) {
                            {
                                std::lock_guard<std::mutex> lock(mutex);
                                handshakeDone = true;
                            }
                            open = true;
                            cv.notify_all();
                        }
                    };
                    ch->onOpen(onInputOpen);
                    if (ch->isOpen()) onInputOpen();

                    ch->onClosed([this, weak = std::weak_ptr<rtc::DataChannel>(ch), label] {
                        XC_LOGI("data channel %s closed", label.c_str());
                        auto currentInput = snapshotInput();
                        if (open && currentInput && weak.lock() == currentInput) {
                            fail(std::string("data channel ") + label + " closed");
                        }
                    });
                } else if (isControl) {
                    {
                        std::lock_guard<std::mutex> lock(mutex);
                        auto& slot = isPartialControl ? controlPartial : control;
                        if (slot) extraChannels.push_back(ch);
                        else slot = ch;
                    }
                    ch->onOpen([label] { XC_LOGI("data channel %s open", label.c_str()); });
                    ch->onClosed([label] { XC_LOGI("data channel %s closed", label.c_str()); });
                    ch->onMessage([this](rtc::message_variant m) {
                        if (!transportCfg.requiresXboxHandshake) return onNvstControl(m);
                        XC_LOGD("control: %s", asText(m).substr(0, 300).c_str());
                    });
                } else if (isMessage) {
                    {
                        std::lock_guard<std::mutex> lock(mutex);
                        message = ch;
                    }
                    ch->onOpen([this, label] {
                        XC_LOGI("data channel %s open", label.c_str());
                        if (transportCfg.requiresXboxHandshake) {
                            json::Value hs = json::Value::object();
                            hs.set("type", "Handshake");
                            hs.set("version", "messageV1");
                            hs.set("id", kHandshakeId);
                            hs.set("cv", "0");
                            sendText(snapshotMessage(), hs.dump());
                        }
                    });
                    ch->onClosed([this, label] {
                        XC_LOGI("data channel %s closed", label.c_str());
                        if (open && transportCfg.requiresXboxHandshake) {
                            fail(std::string("data channel ") + label + " closed");
                        }
                    });
                    ch->onMessage([this](rtc::message_variant m) {
                        if (transportCfg.requiresXboxHandshake) {
                            onMessageChannel(m);
                        } else {
                            XC_LOGD("message: %s", asText(m).substr(0, 300).c_str());
                        }
                    });
                } else {
                    {
                        std::lock_guard<std::mutex> lock(mutex);
                        extraChannels.push_back(ch);
                    }
                    ch->onOpen([label] { XC_LOGI("data channel %s open", label.c_str()); });
                    ch->onClosed([label] { XC_LOGI("data channel %s closed", label.c_str()); });
                    ch->onMessage([label](rtc::message_variant m) {
                        if (auto b = std::get_if<rtc::binary>(&m)) {
                            XC_LOGD("aux channel %s: %zu bytes", label.c_str(), b->size());
                        } else {
                            XC_LOGD("aux channel %s: %s", label.c_str(), asText(m).substr(0, 200).c_str());
                        }
                    });
                }
            });

            pc->onTrack([this](std::shared_ptr<rtc::Track> track) {
                if (!track) return;
                auto desc = track->description();
                const std::string mediaType = desc.type();
                const std::string mid = desc.mid();
                XC_LOGI("server track: type=%s mid=%s", mediaType.c_str(), mid.c_str());

                if (mediaType == "video" || mid.find("video") != std::string::npos) {
                    // Select H.265/HEVC when allowed and offered by the server; otherwise H.264.
                    // Strip RED, ULPFEC, unselected codecs, and any orphaned RTX payload types
                    // whose apt= did not belong to the selected primary codec.
                    std::vector<int> h264Pts;
                    std::vector<int> hevcPts;
                    std::vector<int> flexFecPts;
                    std::vector<int> rtxPts;
                    std::vector<int> toRemove;
                    for (int pt : desc.payloadTypes()) {
                        const auto* rtpMap = desc.rtpMap(pt);
                        if (!rtpMap) continue;
                        std::string fmt = rtpMap->format;
                        for (char& ch : fmt) ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
                        if (fmt == "H264") {
                            h264Pts.push_back(pt);
                        } else if (fmt == "H265" || fmt == "HEVC") {
                            hevcPts.push_back(pt);
                        } else if (fmt == "FLEXFEC-03") {
                            flexFecPts.push_back(pt);
                        } else if (fmt == "RTX") {
                            rtxPts.push_back(pt);
                        } else {
                            toRemove.push_back(pt);
                        }
                    }
                    media::VideoCodec chosenCodec = media::VideoCodec::H264;
                    std::set<int> keptPrimaryPts;
                    std::vector<uint8_t> keptMediaPts;
                    if (opt.allowHevc && !hevcPts.empty()) {
                        chosenCodec = media::VideoCodec::Hevc;
                        for (int pt : hevcPts) {
                            keptPrimaryPts.insert(pt);
                            if (pt >= 0 && pt < 128) keptMediaPts.push_back(static_cast<uint8_t>(pt));
                        }
                        toRemove.insert(toRemove.end(), h264Pts.begin(), h264Pts.end());
                    } else if (!h264Pts.empty()) {
                        chosenCodec = media::VideoCodec::H264;
                        for (int pt : h264Pts) {
                            keptPrimaryPts.insert(pt);
                            if (pt >= 0 && pt < 128) keptMediaPts.push_back(static_cast<uint8_t>(pt));
                        }
                        toRemove.insert(toRemove.end(), hevcPts.begin(), hevcPts.end());
                    } else {
                        fail("GeForce NOW did not offer a supported video codec (H.264/H.265)", false);
                        return;
                    }
                    (void)flexFecPts;
                    for (int pt : rtxPts) {
                        const auto* rtpMap = desc.rtpMap(pt);
                        int apt = -1;
                        if (!rtpMap || !parseRtxApt(rtpMap->fmtps, apt) || keptPrimaryPts.count(apt) == 0) {
                            toRemove.push_back(pt);
                        }
                    }
                    if (!toRemove.empty()) {
                        for (int pt : toRemove) desc.removeRtpMap(pt);
                        track->setDescription(std::move(desc));
                        XC_LOGI("video track: kept %s, stripped %zu unselected/orphaned payload types",
                                media::videoCodecName(chosenCodec), toRemove.size());
                    } else {
                        XC_LOGI("video track: kept %s", media::videoCodecName(chosenCodec));
                    }
                    if (cb.videoCodec) cb.videoCodec(chosenCodec);
                    std::string remoteOfferSnap;
                    {
                        std::lock_guard<std::mutex> lock(mutex);
                        video = track;
                        videoCodecSelected = chosenCodec;
                        videoKeptMediaPts = keptMediaPts;
                        remoteOfferSnap = remoteOfferSdp;
                    }
                    attachVideoTrackCallbacks(track, chosenCodec);
                    if (!remoteOfferSnap.empty()) {
                        configureVideoRepairAndFilter(remoteOfferSnap, chosenCodec, keptMediaPts,
                                                      /*requireFidSsrc=*/false);
                    }
                } else if (mediaType == "audio" || mid.find("audio") != std::string::npos) {
                    // Keep standard stereo Opus only; strip RED / multiopus / CN /
                    // telephone-event / RTX payload types so non-Opus RTP payloads
                    // never reach FFmpeg's Opus decoder.
                    std::set<int> keptAudioPts;
                    std::vector<int> removeAudioPts;
                    for (int pt : desc.payloadTypes()) {
                        const auto* rtpMap = desc.rtpMap(pt);
                        if (!rtpMap) continue;
                        std::string fmt = rtpMap->format;
                        for (char& ch : fmt) ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
                        if (fmt == "OPUS") {
                            keptAudioPts.insert(pt);
                        } else {
                            removeAudioPts.push_back(pt);
                        }
                    }
                    if (!keptAudioPts.empty() && !removeAudioPts.empty()) {
                        for (int pt : removeAudioPts) desc.removeRtpMap(pt);
                        track->setDescription(std::move(desc));
                        XC_LOGI("audio track: kept Opus (%zu PT), stripped %zu non-Opus payload types",
                                keptAudioPts.size(), removeAudioPts.size());
                    }
                    auto aRep = std::make_shared<RtcpReporter>(48000, 0);
                    std::shared_ptr<TwccTracker> trackerSnap;
                    int aTwccSnap = 0;
                    {
                        std::lock_guard<std::mutex> lock(mutex);
                        audio = track;
                        audioReporter = aRep;
                        trackerSnap = twccTracker;
                        aTwccSnap = audioTwccExtId;
                    }
                    if (trackerSnap && aTwccSnap > 0) {
                        aRep->setTwcc(trackerSnap, aTwccSnap, /*emitFeedback=*/false);
                    }
                    auto audioDepacketizer = std::make_shared<rtc::OpusRtpDepacketizer>();
                    audioDepacketizer->addToChain(aRep);
                    track->setMediaHandler(audioDepacketizer);
                    track->onFrame([this, keptAudioPts](rtc::binary data, rtc::FrameInfo info) {
                        if (!keptAudioPts.empty() && !keptAudioPts.count(static_cast<int>(info.payloadType))) {
                            return;
                        }
                        static thread_local bool s_audioNetPinned = false;
                        if (!s_audioNetPinned) {
                            platform::setThreadAffinity(platform::ThreadRole::Network, "xcloud_net");
                            s_audioNetPinned = true;
                        }
                        if (cb.audio) cb.audio(reinterpret_cast<const uint8_t*>(data.data()), data.size(), info.timestamp);
                    });
                }
            });
            XC_LOGI("webrtc: createPeer completed (server-offer mode)");
            return;
        }

        // Same channels, in the same order, as the web client.
        // Input channel is configured unordered and unreliable (0 retransmissions)
        // to eliminate Head-of-Line Blocking input latency under network jitter/loss.
        try {
            chat = makeChannel("chat", "chatV1");
            chat->onMessage([](rtc::message_variant m) { XC_LOGI("chat channel: %s", asText(m).c_str()); });
            control = makeChannel("control", "controlV1");
            input = makeChannel("input", "1.0", /*unordered=*/true, /*maxRetransmits=*/0);
            message = makeChannel("message", "messageV1");
        } catch (const std::exception& e) {
            XC_LOGE("webrtc: createDataChannel failed: %s", e.what());
            fail(std::string("WebRTC channel creation failed: ") + e.what());
            return;
        }

        message->onOpen([this] {
            XC_LOGI("data channel message open: sending handshake");
            json::Value hs = json::Value::object();
            hs.set("type", "Handshake");
            hs.set("version", "messageV1");
            hs.set("id", kHandshakeId);
            hs.set("cv", "0");
            sendText(snapshotMessage(), hs.dump());
        });
        message->onMessage([this](rtc::message_variant m) { onMessageChannel(m); });
        control->onMessage([](rtc::message_variant m) { XC_LOGD("control: %s", asText(m).substr(0, 300).c_str()); });
        input->onMessage([this](rtc::message_variant m) {
            auto b = std::get_if<rtc::binary>(&m);
            if (!b) return;
            auto* d = reinterpret_cast<const uint8_t*>(b->data());
            Vibration v;
            uint32_t w, h;
            if (parseVibration(d, b->size(), v)) {
                if (cb.vibration) cb.vibration(v);
            } else if (parseServerMetadata(d, b->size(), w, h)) {
                XC_LOGI("server video size %ux%u", w, h);
            } else if (b->size() >= 2 && ++otherInputReports <= 5) {
                XC_LOGI("input channel: report type %u, %zu bytes", d[0], b->size());
            }
        });

        // Audio: sendrecv like the browser (the send side carries chat).
        rtc::Description::Audio a("0", rtc::Description::Direction::SendRecv);
        a.addOpusCodec(111, "minptime=10;useinbandfec=1;stereo=1");
        a.addSSRC(kMicSsrc, "audio");
        audio = pc->addTrack(a);

        auto audioDepacketizer = std::make_shared<rtc::OpusRtpDepacketizer>();
        audioDepacketizer->addToChain(std::make_shared<RtcpReporter>(48000, 0));

        auto rtpConfig = std::make_shared<rtc::RtpPacketizationConfig>(
            kMicSsrc, "audio", 111, rtc::OpusRtpPacketizer::DefaultClockRate);
        auto audioPacketizer = std::make_shared<rtc::OpusRtpPacketizer>(rtpConfig);
        audioDepacketizer->addToChain(audioPacketizer);

        audio->setMediaHandler(audioDepacketizer);
        audio->onFrame([this](rtc::binary data, rtc::FrameInfo info) {
            static thread_local bool s_audioNetPinned = false;
            if (!s_audioNetPinned) {
                platform::setThreadAffinity(platform::ThreadRole::Network, "xcloud_net");
                s_audioNetPinned = true;
            }
            if (cb.audio) cb.audio(reinterpret_cast<const uint8_t*>(data.data()), data.size(), info.timestamp);
        });

        // Video: H.264 only.
        rtc::Description::Video v("1", rtc::Description::Direction::RecvOnly);
        if (platform::isPS4()) {
            // On PS4, prefer High@L4.2 (1080p60 with 8x8 transform + CABAC) before
            // Main and Constrained Baseline so libSceVideodec2 receives sharp
            // GeForce NOW / xCloud encodes without exceeding L4.2 DPB bounds.
            v.addH264Codec(100, "level-asymmetry-allowed=1;packetization-mode=1;profile-level-id=64002a;max-fs=8704;max-mbps=522240");
            v.addH264Codec(101, "level-asymmetry-allowed=1;packetization-mode=1;profile-level-id=4d002a;max-fs=8704;max-mbps=522240");
            v.addH264Codec(102, "level-asymmetry-allowed=0;packetization-mode=1;profile-level-id=42e02a;max-fs=8704;max-mbps=522240");
            v.addH264Codec(104, "level-asymmetry-allowed=1;packetization-mode=1;profile-level-id=42e01f");
            v.addH264Codec(106, "level-asymmetry-allowed=1;packetization-mode=1;profile-level-id=42001f");
        } else if (platform::platformName() == "webOS") {
            // On LG webOS TVs, Starfish HW H.264 supports High@L4.2 (1080p60) with
            // 8x8 transform + CABAC; offer High@L4.2 first for sharper image quality
            // while staying within L4.2 (1080p60) DPB/macroblock bounds.
            v.addH264Codec(100, "level-asymmetry-allowed=1;packetization-mode=1;profile-level-id=64002a;max-fs=8704;max-mbps=522240");
            v.addH264Codec(101, "level-asymmetry-allowed=1;packetization-mode=1;profile-level-id=4d002a;max-fs=8704;max-mbps=522240");
            v.addH264Codec(102, "level-asymmetry-allowed=0;packetization-mode=1;profile-level-id=42e02a;max-fs=8704;max-mbps=522240");
            v.addH264Codec(104, "level-asymmetry-allowed=1;packetization-mode=1;profile-level-id=42e01f");
            v.addH264Codec(106, "level-asymmetry-allowed=1;packetization-mode=1;profile-level-id=42001f");
        } else {
            // High profile (0x64): enables 8x8 integer transform and improved quantization matrices.
            // Level 5.1 (0x33) allows 1440p60; level 4.2 (0x2a) is xCloud's standard 1080p60 ceiling.
            v.addH264Codec(100, "level-asymmetry-allowed=1;packetization-mode=1;profile-level-id=640033");
            v.addH264Codec(101, "level-asymmetry-allowed=1;packetization-mode=1;profile-level-id=64002a");
            // Main profile at level 5.1 (0x33): fallback if server doesn't negotiate High profile.
            v.addH264Codec(102, "level-asymmetry-allowed=1;packetization-mode=1;profile-level-id=4d0033");
            v.addH264Codec(104, "level-asymmetry-allowed=1;packetization-mode=1;profile-level-id=42e01f");
            v.addH264Codec(106, "level-asymmetry-allowed=1;packetization-mode=1;profile-level-id=42001f");
        }
        video = pc->addTrack(v);
        // Our jitter buffer (NACK, whole frames only) in place of
        // H264RtpDepacketizer, which hands over frames with holes in them.
        attachVideoTrackCallbacks(video);
        XC_LOGI("webrtc: createPeer completed");
    }

    bool waitFor(const std::function<bool()>& pred, int timeoutMs) {
        std::unique_lock<std::mutex> lock(mutex);
        return cv.wait_for(lock, std::chrono::milliseconds(timeoutMs), [&] { return failed || pred(); }) && !failed;
    }

    void addRemoteCandidate(const std::string& candidate, const std::string& mid) {
        std::string c = candidate;
        while (!c.empty() && (c.back() == ' ' || c.back() == '\r' || c.back() == '\n')) c.pop_back();
        try {
            pc->addRemoteCandidate(rtc::Candidate(c, mid));
            XC_LOGD("remote candidate added");  // not its address
        } catch (const std::exception& e) {
            XC_LOGW("ignoring a remote candidate: %s", e.what());
        }
    }

    void addRemoteCandidatesList(const std::vector<xcloud::IceCandidate>& theirs, const std::string& bundleMid) {
        size_t total = 0, nHost = 0, nSrflx = 0, nRelay = 0, nTeredo = 0;
        for (const auto& c : theirs) {
            if (c.candidate.find("end-of-candidates") != std::string::npos) continue;
            std::string mid = c.sdpMid.empty() ? bundleMid : c.sdpMid;
            std::vector<std::string> parts;
            size_t p = 0;
            while (p < c.candidate.size()) {
                size_t e = c.candidate.find(' ', p);
                if (e == std::string::npos) e = c.candidate.size();
                parts.push_back(c.candidate.substr(p, e - p));
                p = e + 1;
            }
            ++total;
            for (size_t i = 0; i + 1 < parts.size(); ++i) {
                if (parts[i] == "typ") {
                    if (parts[i + 1] == "host") ++nHost;
                    else if (parts[i + 1] == "srflx") ++nSrflx;
                    else if (parts[i + 1] == "relay") ++nRelay;
                    break;
                }
            }
            std::string ipv4;
            int port = 0;
            if (parts.size() > 4 && decodeTeredo(parts[4], ipv4, port)) {
                ++nTeredo;
                XC_LOGI("teredo candidate -> port %d (and 9002)", port);
                addRemoteCandidate("a=candidate:10 1 UDP 1 " + ipv4 + " 9002 typ host", mid);
                addRemoteCandidate("a=candidate:11 1 UDP 1 " + ipv4 + " " + std::to_string(port) + " typ host", mid);
            }
            addRemoteCandidate(c.candidate, mid);
        }
        if (total > 0) {
            XC_LOGI("webrtc: received %zu remote ICE candidate(s) (host=%zu srflx=%zu relay=%zu teredo=%zu)",
                    total, nHost, nSrflx, nRelay, nTeredo);
        }
    }

    std::vector<xcloud::IceCandidate> collectLocalCandidates(const std::string& sdp) {
        std::vector<std::string> mids = midsInOrder(sdp);
        std::vector<xcloud::IceCandidate> mine;
        std::lock_guard<std::mutex> lock(mutex);
        for (const auto& c : localCandidates) {
            xcloud::IceCandidate ic;
            ic.candidate = std::string(c);
            ic.sdpMid = c.mid();
            for (size_t i = 0; i < mids.size(); ++i)
                if (mids[i] == ic.sdpMid) ic.sdpMLineIndex = static_cast<int>(i);
            mine.push_back(std::move(ic));
        }
        return mine;
    }

    bool startServerOffer(std::string& err) {
        std::string remoteOffer;
        const uint64_t offerTimeoutMs =
            (opt.connectTimeoutMs > 0 && opt.connectTimeoutMs < 5000)
                ? static_cast<uint64_t>(opt.connectTimeoutMs)
                : std::max<uint64_t>(60000u, static_cast<uint64_t>(opt.connectTimeoutMs) * 2u);
        const uint64_t hbIntervalMs = opt.keepaliveIntervalMs > 0
                                          ? static_cast<uint64_t>(opt.keepaliveIntervalMs)
                                          : 5000u;
        const uint64_t offerStartMs = platform::nowMs();
        uint64_t lastOfferHbMs = offerStartMs;
        while (remoteOffer.empty() && !closed.load(std::memory_order_acquire)) {
            if (!signaling.pollSdpAnswer(remoteOffer, err)) return false;
            if (!remoteOffer.empty()) break;
            const uint64_t now = platform::nowMs();
            if (now - offerStartMs >= offerTimeoutMs) break;
            if (now - lastOfferHbMs >= hbIntervalMs) {
                lastOfferHbMs = now;
                std::string hbErr;
                if (!signaling.keepalive(hbErr)) {
                    err = hbErr.empty() ? "GeForce NOW signaling session ended" : hbErr;
                    return false;
                }
            }
            const int sleepMs = static_cast<int>(std::min<uint64_t>(200u, std::max<uint64_t>(10u, hbIntervalMs / 2u)));
            platform::sleepMs(sleepMs);
        }
        if (remoteOffer.empty()) {
            err = "timed out waiting for server SDP offer";
            return false;
        }
        hasRemoteApplication = (remoteOffer.find("m=application") != std::string::npos);
        bool offerHasCandidates = false;
        {
            std::lock_guard<std::mutex> lock(mutex);
            remoteOfferSdp = remoteOffer;
            videoRepairConfigured = false;
        }
        try {
            rtc::Description offerDesc(remoteOffer, rtc::Description::Type::Offer);
            offerHasCandidates = !offerDesc.candidates().empty();
            if (hasRemoteApplication && transportCfg.clientOpensInput) openNvstInput(remoteOffer);
            pc->setRemoteDescription(offerDesc);
        } catch (const std::exception& e) {
            err = std::string("remote SDP offer rejected: ") + e.what();
            return false;
        }
        if (!videoRepairConfigured && videoReceiver.lock()) {
            media::VideoCodec codecSnap = media::VideoCodec::H264;
            std::vector<uint8_t> ptsSnap;
            {
                std::lock_guard<std::mutex> lock(mutex);
                codecSnap = videoCodecSelected;
                ptsSnap = videoKeptMediaPts;
            }
            configureVideoRepairAndFilter(remoteOffer, codecSnap, ptsSnap, /*requireFidSsrc=*/false);
        }

        try {
            pc->setLocalDescription(rtc::Description::Type::Answer);
        } catch (const std::exception& e) {
            err = std::string("setLocalDescription(Answer) failed: ") + e.what();
            return false;
        }

        if (!waitFor([this] { return gatheringDone; }, 10000)) {
            size_t count = 0;
            {
                std::lock_guard<std::mutex> lock(mutex);
                count = localCandidates.size();
            }
            XC_LOGW("ICE gathering did not complete; continuing with %zu candidates", count);
        }

        auto local = pc->localDescription();
        if (!local) {
            err = "no local SDP answer";
            return false;
        }
        std::string answer = std::string(*local);
        if (!signaling.sendSdpAnswer(answer, err)) return false;

        auto mine = collectLocalCandidates(answer);
        XC_LOGI("sending %zu local ICE candidates", mine.size());
        if (!signaling.sendIceCandidates(mine, err)) return false;

        std::vector<std::string> remoteMids = midsInOrder(remoteOffer);
        std::string bundleMid = remoteMids.empty() ? "0" : remoteMids.front();

        // Continue pumping trickle ICE candidates and signaling heartbeats until
        // the WebRTC + input handshake finishes (instead of breaking after a
        // single 50 ms empty poll).
        std::vector<xcloud::IceCandidate> theirs;
        const uint64_t connectStartMs = platform::nowMs();
        const uint64_t connectDeadlineMs = connectStartMs + static_cast<uint64_t>(std::max(1000, opt.connectTimeoutMs));
        uint64_t lastConnectHbMs = connectStartMs;
        for (;;) {
            {
                std::lock_guard<std::mutex> lock(mutex);
                if (handshakeDone || failed || closed.load(std::memory_order_acquire)) break;
            }
            std::vector<xcloud::IceCandidate> batch;
            if (!signaling.pollIceCandidates(batch, err)) return false;
            if (!batch.empty()) {
                addRemoteCandidatesList(batch, bundleMid);
                theirs.insert(theirs.end(), batch.begin(), batch.end());
            }
            {
                std::lock_guard<std::mutex> lock(mutex);
                if (handshakeDone || failed || closed.load(std::memory_order_acquire)) break;
            }
            const uint64_t now = platform::nowMs();
            if (now >= connectDeadlineMs) break;
            if (now - lastConnectHbMs >= hbIntervalMs) {
                lastConnectHbMs = now;
                std::string hbErr;
                if (!signaling.keepalive(hbErr)) {
                    err = hbErr.empty() ? "GeForce NOW signaling session ended" : hbErr;
                    return false;
                }
            }
            const int waitSliceMs = static_cast<int>(std::min<uint64_t>(50u, connectDeadlineMs - now));
            if (waitFor([this] { return handshakeDone || closed.load(std::memory_order_acquire); }, waitSliceMs)) {
                break;
            }
        }
        {
            std::lock_guard<std::mutex> lock(mutex);
            if (!handshakeDone) {
                if (failed) err = failReason;
                else if (theirs.empty() && !offerHasCandidates) err = "the server sent no ICE candidates";
                else err = "timed out connecting the stream";
                return false;
            }
        }
        lastKeepaliveMs = lastKeyframeMs = platform::nowMs();
        return true;
    }

    bool start(std::string& err) {
        transportCfg = signaling.transportConfig();
        netdiag::refresh();
        XC_LOGI("webrtc: start() calling createPeer");
        createPeer();
        if (!pc || failed) {
            std::lock_guard<std::mutex> lock(mutex);
            err = failReason.empty() ? "WebRTC PeerConnection initialization failed" : failReason;
            return false;
        }
        if (transportCfg.remoteOffersFirst) {
            return startServerOffer(err);
        }
        XC_LOGI("webrtc: calling pc->setLocalDescription");
        try {
            pc->setLocalDescription(rtc::Description::Type::Offer);
        } catch (const std::exception& e) {
            err = std::string("setLocalDescription failed: ") + e.what();
            return false;
        }
        XC_LOGI("webrtc: setLocalDescription returned; waiting for ICE gathering");
        if (!waitFor([this] { return gatheringDone; }, 10000)) {
            size_t count = 0;
            {
                std::lock_guard<std::mutex> lock(mutex);
                count = localCandidates.size();
            }
            XC_LOGW("ICE gathering did not complete; continuing with %zu candidates", count);
        }

        auto local = pc->localDescription();
        if (!local) {
            err = "no local SDP offer";
            return false;
        }
        std::string offer = std::string(*local);
        if (opt.sdpVideoBitrateKbps > 0) {
            if (patchSdpVideoBandwidth(offer, opt.sdpVideoBitrateKbps)) {
                XC_LOGI("sdp offer: applied video b=AS:%u kbps", opt.sdpVideoBitrateKbps);
            }
        }
        RtxFecOffer rtxFecOffer{};
        if (patchOfferWithRtxAndFlexFec(offer, rtxFecOffer)) {
            XC_LOGI("sdp offer: advertised RTX (%zu H.264 pairs) + FlexFEC-03 (pt=%u)",
                    rtxFecOffer.rtxPairs.size(), static_cast<unsigned>(rtxFecOffer.fecPt));
        }
        // No a=imageattr: the xbox.com client adds one only to *limit* a
        // device to 1080p; a 1440p-capable one sends the plain offer.
        XC_LOGD("local offer:\n%s", offer.c_str());
        if (!signaling.sendSdpOffer(offer, err)) return false;

        std::string answer;
        for (int i = 0; i < 60 && answer.empty(); ++i) {
            if (!signaling.pollSdpAnswer(answer, err)) return false;
            if (answer.empty()) platform::sleepMs(500);
        }
        if (answer.empty()) {
            err = "timed out waiting for the SDP answer";
            return false;
        }
        const auto ansBw = inspectSdpVideoBandwidth(answer);
        if (ansBw.asLines > 0) {
            XC_LOGI("sdp answer: video b=AS:%u kbps (lines=%u)", ansBw.firstAsKbps, ansBw.asLines);
        }
        configureVideoRepairAndFilter(answer, media::VideoCodec::H264, {}, /*requireFidSsrc=*/true);
        XC_LOGD("remote answer:\n%s", answer.c_str());
        for (size_t p = answer.find("a=rtpmap:"); p != std::string::npos; p = answer.find("a=rtpmap:", p + 1))
            XC_LOGI("answer %s", answer.substr(p, answer.find_first_of("\r\n", p) - p).c_str());
        try {
            pc->setRemoteDescription(rtc::Description(answer, rtc::Description::Type::Answer));
        } catch (const std::exception& e) {
            err = std::string("remote SDP rejected: ") + e.what();
            return false;
        }

        // Local candidates -> signaling, with their m-line index in our offer.
        auto mine = collectLocalCandidates(offer);
        XC_LOGI("sending %zu local ICE candidates", mine.size());
        if (!signaling.sendIceCandidates(mine, err)) return false;

        std::vector<xcloud::IceCandidate> theirs;
        for (int i = 0; i < 30 && theirs.empty(); ++i) {
            if (!signaling.pollIceCandidates(theirs, err)) return false;
            if (theirs.empty()) platform::sleepMs(1000);
        }
        if (theirs.empty()) {
            err = "the server sent no ICE candidates";
            return false;
        }
        std::vector<std::string> remoteMids = midsInOrder(answer);
        std::string bundleMid = remoteMids.empty() ? "0" : remoteMids.front();
        addRemoteCandidatesList(theirs, bundleMid);

        if (!waitFor([this] { return handshakeDone; }, opt.connectTimeoutMs)) {
            std::lock_guard<std::mutex> lock(mutex);
            err = failed ? failReason : "timed out connecting the stream";
            return false;
        }
        lastKeepaliveMs = lastKeyframeMs = platform::nowMs();
        return true;
    }

    void requestKeyframe(bool sendRtcpPli = true) {
        if (!transportCfg.requiresXboxHandshake) {
            signaling.sendKeyframeRequest();
            if (sendRtcpPli) {
                auto videoSnap = snapshotVideo();
                if (videoSnap && videoSnap->isOpen()) {
                    try {
                        videoSnap->requestKeyframe();
                    } catch (const std::exception& e) {
                        XC_LOGW("RTCP PLI keyframe request failed: %s", e.what());
                    }
                }
            }
            return;
        }
        json::Value v = json::Value::object();
        v.set("message", "videoKeyframeRequested");
        v.set("ifrRequested", true);
        sendText(snapshotControl(), v.dump());
    }

    void flushPendingControl() {
        if (!open) return;
        if (firstVideoSeen.load(std::memory_order_relaxed) && resolutionPending.exchange(false)) {
            sendResolution(opt.resolutionAlias);
        }
        if (keyframePending.exchange(false)) {
            try {
                // H264Receiver already emitted RTCP PLI when setting keyframePending;
                // flush only the signaling / control-channel keyframe request here.
                requestKeyframe(/*sendRtcpPli=*/false);
            } catch (const std::exception& e) {
                XC_LOGW("deferred keyframe request: %s", e.what());
            }
        }
    }

    void maybeProbeRtt(uint64_t now) {
        if (closed.load(std::memory_order_acquire)) return;
        const uint64_t prevMs = lastRttProbeMs.load(std::memory_order_relaxed);
        if (rttProbeStarted.load(std::memory_order_relaxed) && now - prevMs < 1000) return;
        if (rttState->inFlight.exchange(true, std::memory_order_acq_rel)) return;
        lastRttProbeMs.store(now, std::memory_order_relaxed);
        rttProbeStarted.store(true, std::memory_order_relaxed);

        std::function<std::optional<int>()> testProbe;
        if (hasRttProbeForTest.load(std::memory_order_acquire)) {
            std::lock_guard<std::mutex> lock(rttProbeTestMutex);
            testProbe = rttProbeForTest;
        }
        std::shared_ptr<RttProbeState> state = rttState;
        bool startWorker = false;
        {
            std::lock_guard<std::mutex> lock(state->mutex);
            if (state->cancelled.load(std::memory_order_acquire)) {
                state->inFlight.store(false, std::memory_order_release);
                return;
            }
            state->weakPc = pc;
            state->weakRx = videoReceiver;
            state->testProbe = std::move(testProbe);
            state->requested = true;
            if (!state->workerStarted) {
                state->workerStarted = true;
                startWorker = true;
            }
        }
        if (!startWorker) {
            state->cv.notify_one();
            return;
        }

        try {
            std::thread([state]() mutable {
                for (;;) {
                    std::weak_ptr<rtc::PeerConnection> weakPc;
                    std::weak_ptr<H264Receiver> weakRx;
                    std::function<std::optional<int>()> probe;
                    {
                        std::unique_lock<std::mutex> lock(state->mutex);
                        state->cv.wait(lock, [&] {
                            return state->cancelled.load(std::memory_order_acquire) || state->requested;
                        });
                        if (state->cancelled.load(std::memory_order_acquire)) {
                            state->requested = false;
                            state->workerStarted = false;
                            state->inFlight.store(false, std::memory_order_release);
                            return;
                        }
                        state->requested = false;
                        weakPc = state->weakPc;
                        weakRx = state->weakRx;
                        probe = std::move(state->testProbe);
                        state->testProbe = nullptr;
                    }

                    struct FlagReset {
                        std::shared_ptr<RttProbeState> s;
                        ~FlagReset() { s->inFlight.store(false, std::memory_order_release); }
                    } reset{state};

                    std::optional<int> measured;
                    try {
                        if (probe) {
                            measured = probe();
                        } else if (auto p = weakPc.lock()) {
                            if (auto rtt = p->rtt()) {
                                measured = static_cast<int>(rtt->count());
                            }
                        }
                    } catch (const std::exception&) {
                    }
                    if (state->cancelled.load(std::memory_order_acquire)) return;
                    const int ms = measured ? *measured : -1;
                    state->cachedRttMs.store(ms, std::memory_order_relaxed);
                    if (ms >= 0) {
                        if (auto rx = weakRx.lock()) rx->setRttMs(ms);
                    }
                }
            }).detach();
        } catch (...) {
            std::lock_guard<std::mutex> lock(state->mutex);
            state->workerStarted = false;
            state->requested = false;
            state->inFlight.store(false, std::memory_order_release);
        }
    }

    void tick(const std::function<void(const char*)>& checkpoint) {
        if (closed.load(std::memory_order_acquire)) return;
        uint64_t now = platform::nowMs();
        if (!open) {
            if (hasRttProbeForTest.load(std::memory_order_acquire)) {
                maybeProbeRtt(now);
            }
            return;
        }
        if (checkpoint) checkpoint("session.tick: pending data-channel control");
        tickVideoReceiver();
        flushPendingControl();
        if (checkpoint) checkpoint("session.tick: RTT probe");
        maybeProbeRtt(now);
        if (transportCfg.clientOpensInput && now - lastGfnInputHeartbeatMs >= 2000) {
            const auto heartbeat = GfnInputEncoder::encodeHeartbeat();
            sendBinary(snapshotInputReliable(), heartbeat.data(), heartbeat.size());
            lastGfnInputHeartbeatMs = now;
        }
        const uint64_t keepaliveIntervalMs =
            opt.keepaliveIntervalMs > 0
                ? static_cast<uint64_t>(opt.keepaliveIntervalMs)
                : (transportCfg.clientOpensInput ? 5000u : 30000u);
        if (now - lastKeepaliveMs >= keepaliveIntervalMs) {
            if (checkpoint) checkpoint("session.tick: schedule keepalive");
            lastKeepaliveMs = now;
            // Only this thread starts one. While the last one is still out
            // (a slow network), none more; once it is done, its thread is
            // joined before the next is started: never a new std::thread
            // moved onto one still joinable (std::terminate), as checking
            // and then exchanging the flag allowed when the thread ended in
            // between.
            if (!keepaliveInFlight.exchange(true, std::memory_order_acq_rel)) {
                bool startWorker = false;
                {
                    std::lock_guard<std::mutex> lock(keepaliveMutex);
                    if (keepaliveStop || closed.load(std::memory_order_acquire)) {
                        keepaliveInFlight.store(false, std::memory_order_release);
                    } else {
                        keepaliveRequested = true;
                        if (!keepaliveWorkerStarted) {
                            keepaliveWorkerStarted = true;
                            startWorker = true;
                        }
                    }
                }
                if (startWorker) {
                    if (keepaliveThread.joinable()) keepaliveThread.join();
                    if (!platform::startThread(keepaliveThread, [this] {
                            for (;;) {
                                {
                                    std::unique_lock<std::mutex> lock(keepaliveMutex);
                                    keepaliveCv.wait(lock, [&] { return keepaliveStop || keepaliveRequested; });
                                    if (keepaliveStop) {
                                        keepaliveRequested = false;
                                        keepaliveWorkerStarted = false;
                                        keepaliveInFlight.store(false, std::memory_order_release);
                                        return;
                                    }
                                    keepaliveRequested = false;
                                }
                                std::string err;
                                if (!signaling.keepalive(err)) {
                                    XC_LOGW("%s", err.c_str());
                                    if (transportCfg.clientOpensInput && !closed.load(std::memory_order_acquire)) {
                                        fail(err.empty() ? "GeForce NOW signaling session ended" : err, false);
                                    }
                                }
                                keepaliveInFlight.store(false, std::memory_order_release);
                            }
                        }, 512u << 10)) {
                        XC_LOGW("stream: failed to start keepalive worker thread");
                        std::lock_guard<std::mutex> lock(keepaliveMutex);
                        keepaliveWorkerStarted = false;
                        keepaliveRequested = false;
                        keepaliveInFlight.store(false, std::memory_order_release);
                    }
                } else {
                    keepaliveCv.notify_one();
                }
            }
        }
        if (opt.keyframeIntervalSec > 0 && now - lastKeyframeMs >= static_cast<uint64_t>(opt.keyframeIntervalSec) * 1000u) {
            if (checkpoint) checkpoint("session.tick: send periodic keyframe request");
            lastKeyframeMs = now;
            requestKeyframe();
        }
    }

    // Before the session goes: no callback of libdatachannel's (they hold
    // `this`) may run any more. Each reset waits for a call in progress.
    void stopKeepaliveWorker() {
        {
            std::lock_guard<std::mutex> lock(keepaliveMutex);
            keepaliveStop = true;
            keepaliveRequested = false;
        }
        keepaliveCv.notify_all();
    }

    void tickVideoReceiver() {
        if (closed.load(std::memory_order_acquire) || !open) return;
        std::shared_ptr<rtc::Track> videoSnap;
        {
            std::lock_guard<std::mutex> lock(mutex);
            videoSnap = video;
        }
        if (!videoSnap || !videoSnap->isOpen()) return;
        if (auto rx = videoReceiver.lock()) {
            rx->onTimer(platform::nowMs());
        }
    }

    void detach() {
        if (auto rx = videoReceiver.lock()) rx->clearSendCallback();
        stopKeepaliveWorker();
        if (keepaliveThread.joinable()) {  // after close(): tick() starts no other
            keepaliveThread.join();
        }
        {
            std::lock_guard<std::mutex> lock(guard->mutex);
            guard->self = nullptr;
        }
        std::shared_ptr<rtc::PeerConnection> pcSnap;
        std::shared_ptr<rtc::DataChannel> chSnap[7];
        std::vector<std::shared_ptr<rtc::DataChannel>> extraSnap;
        std::shared_ptr<rtc::Track> trackSnap[2];
        {
            std::lock_guard<std::mutex> lock(mutex);
            pcSnap = pc;
            chSnap[0] = std::move(chat);
            chSnap[1] = std::move(control);
            chSnap[2] = std::move(input);
            chSnap[3] = std::move(inputReliable);
            chSnap[4] = std::move(message);
            chSnap[5] = std::move(controlPartial);
            chSnap[6] = std::move(cursorChannel);
            extraSnap = std::move(extraChannels);
            trackSnap[0] = std::move(audio);
            trackSnap[1] = std::move(video);
        }
        try {
            if (pcSnap) pcSnap->resetCallbacks();
            for (const auto& ch : chSnap)
                if (ch) ch->resetCallbacks();
            for (const auto& ch : extraSnap)
                if (ch) ch->resetCallbacks();
            for (const auto& track : trackSnap)
                if (track) {
                    track->onFrame(nullptr);
                    track->resetCallbacks();
                }
        } catch (const std::exception& e) {
            XC_LOGW("detaching the session: %s", e.what());
        }
    }

    void close() {
        closed.store(true, std::memory_order_release);
        if (auto rx = videoReceiver.lock()) rx->clearSendCallback();
        stopKeepaliveWorker();
        {
            std::lock_guard<std::mutex> lock(rttState->mutex);
            rttState->cancelled.store(true, std::memory_order_release);
            rttState->requested = false;
            rttState->testProbe = nullptr;
            rttState->weakPc.reset();
            rttState->weakRx.reset();
        }
        rttState->cv.notify_all();
        open = false;
        netdiag::stopWatch();
        std::shared_ptr<rtc::PeerConnection> pcSnap;
        {
            std::lock_guard<std::mutex> lock(mutex);
            pcSnap = pc;
        }
        if (pcSnap) {
            try {
                pcSnap->close();
            } catch (const std::exception& e) {
                XC_LOGW("closing peer connection: %s", e.what());
            }
        }
    }

    ~Impl() {
        stopKeepaliveWorker();
        if (keepaliveThread.joinable()) {
            keepaliveThread.join();
        }
    }
};

StreamSession::StreamSession(IStreamSignaling& signaling, StreamCallbacks callbacks, StreamOptions options)
    : impl_(std::make_unique<Impl>(signaling, std::move(callbacks), std::move(options))) {}

StreamSession::StreamSession(xcloud::GssvClient& gssv, StreamCallbacks callbacks, StreamOptions options)
    : StreamSession(static_cast<IStreamSignaling&>(gssv), std::move(callbacks), std::move(options)) {}

StreamSession::~StreamSession() {
    impl_->closedNotified = true;  // no callback while tearing down
    impl_->close();
    impl_->detach();
}

bool StreamSession::start(std::string& err) {
    // libdatachannel reports set-up failures (e.g. no usable socket) by throwing.
    try {
        return impl_->start(err);
    } catch (const std::exception& e) {
        err = std::string("WebRTC: ") + e.what();
    } catch (...) {
        err = "WebRTC: unknown error";
    }
    impl_->close();
    return false;
}
bool StreamSession::isOpen() const { return impl_->open; }

void StreamSession::sendMouse(const MouseFrame& frame) {
    if (!impl_->open) return;
    auto inputSnap = impl_->snapshotInput();
    if (!impl_->transportCfg.requiresXboxHandshake) {
        std::vector<RoutedInputPacket> pkts;
        uint16_t protoVer = 2;
        {
            std::lock_guard<std::mutex> lock(impl_->gfnInputMutex);
            pkts = impl_->gfnInput.encodeMouseRouted(frame, impl_->gfnTimestampUs());
            protoVer = impl_->gfnInput.protocolVersion();
        }
        auto reliable = impl_->snapshotInputReliable();
        const bool prOpen = inputSnap && inputSnap != reliable && inputSnap->isOpen();
        for (const auto& p : pkts) {
            auto& target = (p.partiallyReliable && prOpen) ? inputSnap : reliable;
            Impl::sendBinary(target, p.bytes);
        }
        if (!pkts.empty() && impl_->gfnMouseSendLogs.fetch_add(1, std::memory_order_relaxed) < 3) {
            XC_LOGI("GFN mouse send #%d (proto=v%u dx=%d dy=%d btn=0x%02x wheel=%d pkts=%zu pr=%d)",
                    impl_->gfnMouseSendLogs.load(std::memory_order_relaxed),
                    static_cast<unsigned>(protoVer), frame.dx, frame.dy,
                    static_cast<unsigned>(frame.buttons), frame.wheelY, pkts.size(), prOpen ? 1 : 0);
        }
        return;
    }
    Impl::sendBinary(inputSnap, mouseReport(impl_->inputSequence++, impl_->nowMs(), {frame}));
    if (impl_->xcloudMouseSendLogs.fetch_add(1, std::memory_order_relaxed) < 5) {
        XC_LOGI("xCloud mouse send #%d (dx=%d dy=%d btn=0x%02x wheel=%d)",
                impl_->xcloudMouseSendLogs.load(std::memory_order_relaxed),
                frame.dx, frame.dy, static_cast<unsigned>(frame.buttons), frame.wheelY);
    }
}

void StreamSession::sendMouseAbsolute(int x, int y, int width, int height) {
    if (!impl_->open || impl_->transportCfg.requiresXboxHandshake) return;
    std::vector<uint8_t> pkt;
    {
        std::lock_guard<std::mutex> lock(impl_->gfnInputMutex);
        pkt = impl_->gfnInput.encodeMouseAbsolute(x, y, width, height, impl_->gfnTimestampUs());
    }
    auto inputSnap = impl_->snapshotInput();
    auto reliable = impl_->snapshotInputReliable();
    auto& target = (inputSnap && inputSnap != reliable && inputSnap->isOpen()) ? inputSnap : reliable;
    Impl::sendBinary(target, pkt);
    if (impl_->gfnMouseSendLogs.fetch_add(1, std::memory_order_relaxed) < 3) {
        XC_LOGI("GFN mouse abs send (%d,%d in %dx%d, %zu B)", x, y, width, height, pkt.size());
    }
}

void StreamSession::sendKeys(const std::vector<KeyFrame>& keys) {
    if (!impl_->open || keys.empty()) return;
    if (!impl_->transportCfg.requiresXboxHandshake) {
        std::vector<std::vector<uint8_t>> pkts;
        uint16_t protoVer = 2;
        {
            std::lock_guard<std::mutex> lock(impl_->gfnInputMutex);
            pkts = impl_->gfnInput.encodeKeys(keys, impl_->gfnTimestampUs());
            protoVer = impl_->gfnInput.protocolVersion();
        }
        auto ch = impl_->snapshotInputReliable();
        for (const auto& p : pkts) Impl::sendBinary(ch, p);
        if (!pkts.empty() && impl_->gfnKeySendLogs.fetch_add(1, std::memory_order_relaxed) < 3) {
            XC_LOGI("GFN key send #%d (proto=v%u vk=0x%02x scan=0x%02x down=%d pkts=%zu)",
                    impl_->gfnKeySendLogs.load(std::memory_order_relaxed),
                    static_cast<unsigned>(protoVer), static_cast<unsigned>(keys[0].vk),
                    static_cast<unsigned>(GfnInputEncoder::vkToPs2Scancode(keys[0].vk)),
                    keys[0].pressed ? 1 : 0, pkts.size());
        }
        return;
    }
    Impl::sendBinary(impl_->snapshotInput(), keyboardReport(impl_->inputSequence++, impl_->nowMs(), keys));
}

void StreamSession::sendGamepad(const GamepadFrame& frame) {
    if (!impl_->open) return;
    Impl& d = *impl_;
    d.flushPendingControl();
    if (d.transportCfg.requiresXboxHandshake && d.padsStale.exchange(false)) {
        uint32_t attached = d.padsAttached;
        for (int i = 0; i < 4; ++i)
            if (attached & (1u << i)) d.sendGamepadChanged(i, true);
        for (auto& ms : d.lastPadMs) ms = 0;  // and every pad's state right away
    }
    uint64_t now = platform::nowMs();
    if (!d.transportCfg.requiresXboxHandshake) {
        auto inputSnap = d.snapshotInput();
        auto reliable = d.snapshotInputReliable();
        const bool partial = inputSnap && inputSnap != reliable && inputSnap->isOpen();
        if (!partial) inputSnap = reliable;
        std::vector<uint8_t> pkt;
        uint16_t protoVer = 2;
        uint16_t wireMask = 0;
        uint16_t seqBefore = 0;
        uint16_t seqAfter = 0;
        bool wrapped = false;
        bool logStats = false;
        uint64_t sSent = 0, sEdges = 0, sReinf = 0, sThrot = 0, sBufDrop = 0;
        size_t bufferedNow = 0;
        {
            std::lock_guard<std::mutex> lock(d.gfnInputMutex);
            const auto decision = d.gfnPadLimiter.evaluate(frame.index, frame, now);
            if (decision == GfnGamepadBurstLimiter::Decision::Skip) return;
            if (decision == GfnGamepadBurstLimiter::Decision::Throttle) {
                ++d.gfnPadThrottledCount;
                return;
            }
            if (decision == GfnGamepadBurstLimiter::Decision::Send && inputSnap) {
                bufferedNow = inputSnap->bufferedAmount();
                if (bufferedNow > 32768) {
                    ++d.gfnPadBufferedDrops;
                    return;
                }
            }
            seqBefore = d.gfnInput.padSequence(frame.index);
            pkt = d.gfnInput.encodeGamepad(frame, d.gfnTimestampUs(), partial);
            seqAfter = d.gfnInput.padSequence(frame.index);
            if (partial && seqBefore == 0xFFFFu && seqAfter == 1u && !d.gfnPadSeqWrapLogged) {
                d.gfnPadSeqWrapLogged = true;
                wrapped = true;
            }
            protoVer = d.gfnInput.protocolVersion();
            wireMask = d.gfnInput.wireConnectedMask(frame.index);
            ++d.gfnPadSentCount;
            if (decision == GfnGamepadBurstLimiter::Decision::SendEdge) ++d.gfnPadEdgeCount;
            if (decision == GfnGamepadBurstLimiter::Decision::SendReinforce) ++d.gfnPadReinforceCount;
            if (d.gfnPadStatsLogMs == 0) d.gfnPadStatsLogMs = now;
            if (now >= d.gfnPadStatsLogMs && (now - d.gfnPadStatsLogMs) >= 120000) {
                sSent = d.gfnPadSentCount;
                sEdges = d.gfnPadEdgeCount;
                sReinf = d.gfnPadReinforceCount;
                sThrot = d.gfnPadThrottledCount;
                sBufDrop = d.gfnPadBufferedDrops;
                d.gfnPadSentCount = d.gfnPadEdgeCount = d.gfnPadReinforceCount = 0;
                d.gfnPadThrottledCount = d.gfnPadBufferedDrops = 0;
                d.gfnPadStatsLogMs = now;
                logStats = true;
            }
        }
        if (inputSnap) bufferedNow = inputSnap->bufferedAmount();
        if (wrapped) {
            XC_LOGW("GFN gamepad sequence wrapped 0xFFFF -> 1 (slot=%u)", static_cast<unsigned>(frame.index));
        }
        Impl::sendBinary(inputSnap, pkt);
        if (d.gfnPadSendLogs.fetch_add(1, std::memory_order_relaxed) < 3) {
            XC_LOGI("GFN gamepad send #%d (slot=%u wireMask=0x%04x btn=0x%04x proto=v%u partial=%d bytes=%zu)",
                    d.gfnPadSendLogs.load(std::memory_order_relaxed),
                    static_cast<unsigned>(frame.index), static_cast<unsigned>(wireMask),
                    static_cast<unsigned>(frame.buttons), static_cast<unsigned>(protoVer),
                    partial ? 1 : 0, pkt.size());
        }
        if (logStats) {
            XC_LOGI("GFN gamepad stats (120s): sent=%llu edges=%llu reinforce=%llu throttled=%llu bufDrop=%llu buffered=%zu seq=%u",
                    static_cast<unsigned long long>(sSent),
                    static_cast<unsigned long long>(sEdges),
                    static_cast<unsigned long long>(sReinf),
                    static_cast<unsigned long long>(sThrot),
                    static_cast<unsigned long long>(sBufDrop),
                    bufferedNow, static_cast<unsigned>(seqAfter));
        }
        return;
    }
    if (frame.index < 4) {
        uint64_t& lastMs = d.lastPadMs[frame.index];
        if (lastMs && frame == d.lastPad[frame.index] && now - lastMs < Impl::kPadRepeatMs) return;
        d.lastPad[frame.index] = frame;
        lastMs = now;
    }
    if (!d.loggedFirstView && (frame.buttons & stream::kView)) {
        d.loggedFirstView = true;
        XC_LOGI("input: first kView sent (pad %u)", frame.index);
    }
    if (!d.loggedFirstMenu && (frame.buttons & stream::kMenu)) {
        d.loggedFirstMenu = true;
        XC_LOGI("input: first kMenu sent (pad %u)", frame.index);
    }
    auto inputSnap = d.snapshotInput();
    uint8_t reportBuf[stream::kGamepadReportSize];
    size_t reportLen = stream::writeGamepadReport(reportBuf, sizeof(reportBuf), d.inputSequence++, d.nowMs(), frame);
    Impl::sendBinary(inputSnap, reportBuf, reportLen);
}

void StreamSession::sendAudio(const uint8_t* opus, size_t size, uint32_t timestamp) {
    if (!impl_ || !impl_->open || !opus || size == 0) return;
    auto audioSnap = impl_->snapshotAudio();
    if (!audioSnap) return;
    try {
        rtc::FrameInfo info(timestamp);
        audioSnap->sendFrame(reinterpret_cast<const rtc::byte*>(opus), size, info);
    } catch (const std::exception&) {
    }
}

void StreamSession::setTouchEnabled(bool on) {
    if (!impl_->open || !impl_->transportCfg.requiresXboxHandshake) return;
    json::Value touch = json::Value::object();
    touch.set("touchInputEnabled", on);
    Impl::sendText(impl_->snapshotMessage(), impl_->messageEnvelope("/streaming/characteristics/touchinputenabledchanged", touch));
}

void StreamSession::setGamepadConnected(int index, bool connected) {
    if (!impl_->open) return;
    XC_LOGI("gamepad %d %s", index, connected ? "attached" : "detached");
    if (!impl_->transportCfg.requiresXboxHandshake) {
        std::lock_guard<std::mutex> lock(impl_->gfnInputMutex);
        impl_->gfnInput.setGamepadConnected(index, connected);
        return;
    }
    impl_->sendGamepadChanged(index, connected);
}

void StreamSession::requestKeyframe() {
    try {
        impl_->requestKeyframe();
    } catch (const std::exception& e) {
        XC_LOGW("keyframe request: %s", e.what());
    }
}
void StreamSession::reportFrame(const FrameMetadata& frame) {
    if (!impl_->open || !impl_->transportCfg.requiresXboxHandshake) return;
    impl_->flushPendingControl();
    Impl::sendBinary(impl_->snapshotInput(), metadataReport(impl_->inputSequence++, impl_->nowMs(), {frame}));
}

double StreamSession::clockMs() const { return stream::clockMs(); }

void StreamSession::simulateDrop() {
    XC_LOGW("test: dropping the connection");
    if (impl_->pc) impl_->pc->close();
}

void StreamSession::setRttProbeForTest(std::function<std::optional<int>()> probe) {
    std::lock_guard<std::mutex> lock(impl_->rttProbeTestMutex);
    impl_->hasRttProbeForTest.store(static_cast<bool>(probe), std::memory_order_release);
    impl_->rttProbeForTest = std::move(probe);
    impl_->rttProbeStarted.store(false, std::memory_order_relaxed);
}

void StreamSession::setVideoReceiverForTest(std::weak_ptr<H264Receiver> receiver) {
    impl_->videoReceiver = std::move(receiver);
}

double clockMs() {
    static const auto epoch = std::chrono::steady_clock::now();
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - epoch).count();
}

void StreamSession::completeTextInput(const std::string& id, const std::string& text) {
    json::Value v = json::Value::object();
    v.set("Text", text);
    impl_->completeTransaction(id, v);
}

void StreamSession::cancelTextInput(const std::string& id) { impl_->cancelTransaction(id); }

void StreamSession::requestResolution(const std::string& alias) { impl_->sendResolution(alias); }

void StreamSession::setMaxBitrate(uint32_t bps) {
    impl_->opt.maxBitrate = bps;
    if (impl_->videoReporter) {
        impl_->videoReporter->setMaxBitrate(bps);
    }
}

void StreamSession::tick(const std::function<void(const char*)>& checkpoint) { impl_->tick(checkpoint); }
void StreamSession::tickVideoReceiver() { impl_->tickVideoReceiver(); }
void StreamSession::sendGfnQos() { impl_->sendGfnQos(); }
void StreamSession::close() { impl_->close(); }
int StreamSession::rttMs() const {
    const int ms = impl_->rttState->cachedRttMs.load(std::memory_order_relaxed);
    if (ms >= 0) {
        if (auto rx = impl_->videoReceiver.lock()) rx->setRttMs(ms);  // its loss wait follows it
    }
    return ms;
}

const VideoReceiveStats& StreamSession::videoStats() const {
    if (impl_->videoReporter) {
        impl_->videoStats.receiveRate = impl_->videoReporter->receiveRate();
        impl_->videoStats.estimate = impl_->videoReporter->estimate();
    }
    return impl_->videoStats;
}

}  // namespace xc::stream

// SPDX-License-Identifier: GPL-3.0-or-later
#include "app/loft_rtc.h"

#include "app/app_state.h"
#include "app/worker_internal.h"
#include "app/crash_guard.h"
#include "app/loft_presence.h"
#if defined(__linux__) && !defined(__ANDROID__)
#include "platform/linux/loft_linux_transcoder.h"
#endif
#include "app/stream_player.h"
#include "app/shell.h"
#include "app/web_server.h"
#include "app/web_server_gamepad.h"
#include "display/display.h"
#include "input/controller.h"
#include "input/kbm.h"
#include "input/keyboard_nav.h"
#include "loft/loft_screen.h"
#include "media/audio_out.h"
#include "media/decoder.h"
#include "media/loft_music.h"
#include "platform/platform.h"
#include "platform/secondary_display.h"
#include "stream/loft_peer.h"
#include "stream/video_stats.h"
#include "ui/app_ui.h"
#include "ui/font.h"
#include "util/log.h"

#include <algorithm>
#include <atomic>
#include <cinttypes>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <utility>
#include <vector>

namespace xc::app {
namespace {

struct GuestPackets {
    std::mutex mutex;
    std::deque<std::vector<uint8_t>> video;
    std::deque<std::vector<uint8_t>> audio;
    unsigned droppedVideo = 0;
    bool videoNeedsIdr = false;
    bool awaitingPreviewIdr = false;

    void discardUntilKeyframe(bool preview = false) {
        std::lock_guard<std::mutex> lock(mutex);
        video.clear();
        audio.clear();
        droppedVideo = 0;
        videoNeedsIdr = true;
        awaitingPreviewIdr = preview;
    }

    void push(bool isVideo, const uint8_t* data, size_t size) {
        if (!size || size > 4 * 1024 * 1024) return;
        std::lock_guard<std::mutex> lock(mutex);
        auto& queue = isVideo ? video : audio;
        if (queue.size() >= 12) {
            if (isVideo) {
                ++droppedVideo;
                queue.clear();
                videoNeedsIdr = true;
            } else {
                queue.pop_front();
            }
        }
        if (isVideo && videoNeedsIdr) {
            bool idr = false;
            for (size_t i = 2; i + 1 < size; ++i) {
                if (data[i - 2] == 0 && data[i - 1] == 0 && data[i] == 1 &&
                    (data[i + 1] & 31) == 5) {
                    idr = true;
                    break;
                }
            }
            if (!idr) return;
            if (awaitingPreviewIdr) {
                // The previous fullscreen profile may still have RTP in flight.
                // The preview encoder includes its SPS with each IDR.
                media::H264BitstreamParser parser;
                parser.parseAccessUnitQp(data, size);
                const auto* sps = parser.lastSps();
                if (!sps || sps->codedWidth > 320 || sps->codedHeight > 192) return;
                awaitingPreviewIdr = false;
            }
            videoNeedsIdr = false;
        }
        queue.emplace_back(data, data + size);
    }
};

struct GuestPlayback {
    std::unique_ptr<ui::StreamMenu> menu;
    input::ControllerState previousPad;
    media::LoftMusicStreamGuard musicGuard;
    media::VideoDecoder video;
    media::AudioDecoder audio;
    std::vector<float> pcm;
    bool sound = false;
    bool hasPresented = false;
    uint64_t startedAt = 0;
    uint64_t initialPackets = 0;
    uint64_t initialFrames = 0;
    uint64_t initialLost = 0;
    uint64_t initialRecovered = 0;
    uint64_t initialKeyframeRequests = 0;
    uint64_t lastKeyframe = 0;

    GuestPlayback() {
#ifdef __ANDROID__
        constexpr bool preferHardware = true;
#else
        constexpr bool preferHardware = false;
#endif
        if (!video.init(2, preferHardware)) throw std::runtime_error("guest video initialization failed");
        sound = audio.init() && media::audioStart();
        display::setStreamingMode(true);
    }
    ~GuestPlayback() {
        display::setOverlay(nullptr, 0, 0, 0, 0, 0);
        display::setStreamingMode(false);
        if (sound) media::audioStop();
        platform::clearSecondaryTouches();
    }
};

std::shared_ptr<stream::LoftPeer> mediaHost;
std::atomic<bool> keyframeRequested{false};
std::atomic<bool> streamEnded{false};
std::atomic<bool> guestTvOpen{false};
std::atomic<bool> guestBackRequested{false};
std::atomic<bool> hostHasInput{false};
std::atomic<uint64_t> guestWatchAt{0};
std::atomic<unsigned> requestedVideoProfile{0};
std::atomic<bool> hostGameEnded{false};
constexpr unsigned kPreviewProfile = 0x2000000u;
#if defined(__linux__) && !defined(__ANDROID__)
std::shared_ptr<LoftLinuxTranscoder> guestEncoder;
#endif
[[maybe_unused]] int guestVideoHeight(unsigned profile) {
    switch (profile & 0xff) {
        case 1: return 720;
        case 2: return 1440;
        default: return 1080;
    }
}
std::mutex guestPadMutex;
input::ControllerState guestPad;
uint64_t guestPadAt = 0;

struct PeerPresence {
    loft::LoftPeerAvatar avatar;
    uint64_t revision = 0;
    bool hasPosition = false;
};

std::mutex peerPresenceMutex;
PeerPresence peerPresence;
// This is sent on the existing lossy input channel. Keep only the latest snapshot.
constexpr size_t kMaxTvStateBytes = 8192;
std::mutex guestTvStateMutex;
std::string pendingGuestTvState;
constexpr float kWalkCycle = 6.28318530718f;
constexpr size_t kMaxPeerNameBytes = 48;
constexpr size_t kMaxPeerAppearanceBytes = 512;

loft::AvatarConfig readPeerAppearance(const json::Value& value) {
    auto config = loft::LoftMap::avatarFromJson(value);
    const loft::AvatarConfig defaults;
    const auto validStyle = [](const char* category, std::string& style, const std::string& fallback) {
        if (!loft::findAvatarOption(category, style)) style = fallback;
    };
    if (config.bodyType != "male" && config.bodyType != "female") config.bodyType = defaults.bodyType;
    validStyle("hair", config.hairStyle, defaults.hairStyle);
    validStyle("eye", config.eyeStyle, defaults.eyeStyle);
    validStyle("mouth", config.mouthStyle, defaults.mouthStyle);
    validStyle("outfit", config.outfitStyle, defaults.outfitStyle);
    validStyle("pants", config.pantsStyle, defaults.pantsStyle);
    validStyle("shoe", config.shoeStyle, defaults.shoeStyle);
    validStyle("accessory", config.accessoryStyle, defaults.accessoryStyle);
    return config;
}

bool receivePeerPresence(const uint8_t* data, size_t size) {
    // Gamepad reports are always exactly eight bytes.
    if (!size || size == 8) return false;
    if (data[0] == 'A') {
        if (size <= 1 || size > kMaxPeerAppearanceBytes) return true;
        const auto value = json::parse(std::string_view(reinterpret_cast<const char*>(data + 1), size - 1));
        if (value && value->isObject()) {
            auto config = readPeerAppearance(*value);
            std::lock_guard lock(peerPresenceMutex);
            if (!(peerPresence.avatar.config == config)) {
                peerPresence.avatar.config = std::move(config);
                ++peerPresence.revision;
            }
        }
        return true;
    }

    const bool hasPose = data[0] == 'P';
    const size_t headerSize = hasPose ? 9 : 6;
    if (!hasPose && data[0] != 'L') return false;
    if (size < headerSize || size > headerSize + kMaxPeerNameBytes + (hasPose ? 0 : 1) ||
        data[1] > 3) return true;

    const int x = data[2] * 256 + data[3];
    const int y = data[4] * 256 + data[5];
    if (x > 4096 || y > 4096) return true;
    auto name = loftTrimCollapsed(
        std::string_view(reinterpret_cast<const char*>(data + headerSize), size - headerSize), kMaxPeerNameBytes);
    const auto facing = static_cast<loft::Facing>(data[1]);
    const bool moving = hasPose && (data[6] & 1);
    const bool sitting = hasPose && (data[6] & 2);
    const float animPhase = hasPose ? (data[7] * 256 + data[8]) * (kWalkCycle / 65535.0f) : 0.0f;
    std::lock_guard lock(peerPresenceMutex);
    auto& avatar = peerPresence.avatar;
    if (peerPresence.hasPosition && avatar.name == name && avatar.x == x && avatar.y == y &&
        avatar.facing == facing && avatar.moving == moving && avatar.sitting == sitting &&
        avatar.animPhase == animPhase) return true;
    avatar.name = std::move(name);
    avatar.x = static_cast<float>(x);
    avatar.y = static_cast<float>(y);
    avatar.facing = facing;
    avatar.moving = moving;
    avatar.sitting = sitting;
    avatar.animPhase = animPhase;
    peerPresence.hasPosition = true;
    ++peerPresence.revision;
    return true;
}

bool guestWatching() {
    const auto now = platform::nowMs();
    const auto watch = guestWatchAt.load();
    return watch && now >= watch && now - watch < 1500;
}

class Room {
public:
    void create(std::string passcode, bool friendsOnly = false);
    void join(std::string invite, std::string passcode);
    void joinFriend(std::string xuid);
    bool idle() const { return phase_ == Phase::Idle && !request_.joinable() && closeCode_.empty(); }
    bool acceptingFriends() const { return friendsOnly_ && phase_ != Phase::Connected; }
    void close();
    void watch();
    void tick();
    bool drawGuest(const ui::Fonts& fonts);
    bool watching() const { return playback_ != nullptr; }

private:
    enum class Phase { Idle, Offer, Creating, Joining, Answer, SendingAnswer, Waiting, Connected };
    Phase phase_ = Phase::Idle;
    bool hosting_ = false;
    bool friendsOnly_ = false;
    bool answerApplied_ = false;
    uint64_t nextPreview_ = 0;
    std::unique_ptr<media::VideoDecoder> previewDecoder_;
    unsigned activeVideoProfile_ = 0;
    uint8_t watchProfile_[4] = {1, 0, 0, 0};
    bool waitForExitRelease_ = false;
    uint64_t deadline_ = 0;
    uint64_t nextPoll_ = 0;
    uint64_t nextPresence_ = 0;
    uint64_t nextAppearance_ = 0;
    uint64_t nextTvState_ = 0;
    std::string lastTvState_;
    uint64_t lastRemotePresence_ = 0;
    std::string code_;
    std::string passcode_;
    std::string targetFriend_;
    std::shared_ptr<stream::LoftPeer> peer_;
    std::shared_ptr<GuestPackets> packets_;
    std::unique_ptr<GuestPlayback> playback_;
    platform::Thread request_;
    std::atomic<bool> ready_{false};
    json::Value response_;
    std::string requestAction_;
    std::string closeCode_;
    json::Value roomSnapshot_;

    void request(const char* action, const std::string& sdp = {});
    void status(const std::string& message = {});
    void stopWatching();
    void reset();
};

Room& room() {
    // App shutdown may terminate while a bounded signaling request is in flight.
    static Room* instance = new Room;
    return *instance;
}

void Room::status(const std::string& message) {
    if (g_ui) {
        if (auto* loft = g_ui->loftScreen()) {
            loft->setLoftRoomStatus(friendsOnly_ ? "" : code_, hosting_, message,
                                    friendsOnly_ && !code_.empty());
        }
    }
}

void Room::request(const char* action, const std::string& sdp) {
    if (request_.joinable()) return;
    requestAction_ = action;
    json::Value payload = json::Value::object();
    payload.set("action", action);
    if (!code_.empty()) payload.set("code", code_);
    if (!passcode_.empty() && (requestAction_ == "create" || requestAction_ == "join")) {
        payload.set("passcode", std::move(passcode_));
        passcode_.clear();
    }
    if (requestAction_ == "close") payload.set("code", closeCode_);
    if (!sdp.empty()) payload.set(requestAction_ == "create" ? "offer" : "answer", sdp);
    if (requestAction_ == "create") {
        payload.set("room", roomSnapshot_);
        if (friendsOnly_) payload.set("friendsOnly", true);
    }
    if (requestAction_ == "join_friend") payload.set("friend", targetFriend_);
    ready_.store(false, std::memory_order_relaxed);
    if (!platform::startThread(request_, [this, payload = std::move(payload)] {
        response_ = requestLoftRtc(payload);
        ready_.store(true, std::memory_order_release);
    })) throw std::runtime_error("signaling worker unavailable");
}

void Room::reset() {
    auto oldHost = std::atomic_exchange(&mediaHost, std::shared_ptr<stream::LoftPeer>{});
#if defined(__linux__) && !defined(__ANDROID__)
    std::atomic_store(&guestEncoder, std::shared_ptr<LoftLinuxTranscoder>{});
#endif
    requestedVideoProfile.store(0);
    activeVideoProfile_ = 0;
    if (oldHost) {
        guestWatchAt.store(0);
        hostHasInput.store(false);
        std::lock_guard<std::mutex> lock(guestPadMutex);
        guestPadAt = 0;
    }
    if (g_ui) {
        if (auto* loft = g_ui->loftScreen()) loft->clearLoftPeerAvatar();
    }
    {
        std::lock_guard lock(peerPresenceMutex);
        peerPresence = {};
    }
    lastRemotePresence_ = 0;
    nextPresence_ = nextAppearance_ = nextTvState_ = 0;
    lastTvState_.clear();
    {
        std::lock_guard lock(guestTvStateMutex);
        pendingGuestTvState.clear();
    }
    if (!hosting_ && g_ui) {
        if (auto* loft = g_ui->loftScreen()) loft->setLoftGuestRoom({});
    }
    if (!code_.empty()) closeCode_ = std::move(code_);
    code_.clear();
    passcode_.clear();
    targetFriend_.clear();
    phase_ = Phase::Idle;
    hosting_ = false;
    friendsOnly_ = false;
    answerApplied_ = false;
    previewDecoder_.reset();
    peer_.reset();
    packets_.reset();
    playback_.reset();
    guestTvOpen.store(false);
}

void Room::create(std::string passcode, bool friendsOnly) {
    if (phase_ != Phase::Idle || request_.joinable()) return;
    auto* loft = g_ui && g_ui->screen() == ui::Screen::Loft ? g_ui->loftScreen() : nullptr;
    if (!loft || !loft->isOpened()) {
        status("Abra o Loft antes de criar uma sala.");
        return;
    }
    roomSnapshot_ = loft->loftRoomPublicSnapshot();
    stream::LoftPeerCallbacks callbacks;
    callbacks.input = [](const uint8_t* data, size_t size) {
        if (!std::atomic_load(&mediaHost)) return;
        if (receivePeerPresence(data, size)) return;
        if (size == 1 && data[0] == 2) {
            const auto previous = requestedVideoProfile.exchange(kPreviewProfile);
            guestWatchAt.store(platform::nowMs());
            if (previous != kPreviewProfile) keyframeRequested.store(true);
            return;
        }
        if (size == 1 && data[0] == 0) {
            guestWatchAt.store(0);
            return;
        }
        if (size == 4 && data[0] == 1 && data[1] <= 2 &&
            (data[2] == 0 || data[2] == 30 || data[2] == 60 || data[2] == 120) && data[3] <= 50) {
            const unsigned profile = 0x1000000u | (unsigned(data[3]) << 16) |
                                     (unsigned(data[2]) << 8) | unsigned(data[1]);
            const auto now = platform::nowMs();
            const auto previous = guestWatchAt.exchange(now);
            if (requestedVideoProfile.exchange(profile) != profile || !previous || now - previous >= 1500)
                keyframeRequested.store(true);
            return;
        }
        if (size != 8 || requestedVideoProfile.load() == kPreviewProfile || !hostHasInput.load() || !guestWatching()) return;
        input::ControllerState pad;
        pad.connected = true;
        pad.btnA = data[0] & 1; pad.btnB = data[0] & 2;
        pad.btnX = data[0] & 4; pad.btnY = data[0] & 8;
        pad.btnL1 = data[0] & 16; pad.btnR1 = data[0] & 32;
        pad.btnL3 = data[0] & 64; pad.btnR3 = data[0] & 128;
        pad.dpadUp = data[1] & 1; pad.dpadDown = data[1] & 2;
        pad.dpadLeft = data[1] & 4; pad.dpadRight = data[1] & 8;
        pad.btnOptions = data[1] & 16; pad.btnTouchpad = data[1] & 32;
        const auto axis = [&](int index) { return (int(data[index]) - 127) / 127.0f; };
        if (data[2] > 254 || data[3] > 254 || data[4] > 254 || data[5] > 254) return;
        pad.leftStickX = axis(2); pad.leftStickY = axis(3);
        pad.rightStickX = axis(4); pad.rightStickY = axis(5);
        pad.triggerL2 = data[6] / 255.0f; pad.triggerR2 = data[7] / 255.0f;
        std::lock_guard<std::mutex> lock(guestPadMutex);
        guestPad = pad;
        guestPadAt = platform::nowMs();
    };
    callbacks.requestKeyframe = [] { keyframeRequested.store(true); };
    try {
        peer_ = std::make_shared<stream::LoftPeer>(true, std::move(callbacks));
        peer_->startOffer();
        passcode_ = std::move(passcode);
        hosting_ = true;
        friendsOnly_ = friendsOnly;
        phase_ = Phase::Offer;
        deadline_ = platform::nowMs() + 30000;
    } catch (...) {
        reset();
        status("WebRTC: offer unavailable");
    }
}

void Room::join(std::string invite, std::string passcode) {
    if (phase_ != Phase::Idle || request_.joinable()) return;
    try {
        code_ = std::move(invite);
        passcode_ = std::move(passcode);
        phase_ = Phase::Joining;
        deadline_ = platform::nowMs() + 30000;
        request("join");
    } catch (...) {
        reset();
        status("WebRTC: invitation unavailable");
    }
}

void Room::joinFriend(std::string xuid) {
    if (!idle()) return;
    try {
        targetFriend_ = std::move(xuid);
        phase_ = Phase::Joining;
        deadline_ = platform::nowMs() + 30000;
        request("join_friend");
    } catch (...) {
        reset();
        status("WebRTC: invitation unavailable");
    }
}

void Room::close() {
    reset();
    status();
}

void Room::watch() {
    if (hosting_ || phase_ != Phase::Connected || playback_) return;
    crash::setStep("loft.tv.open");
    try {
        packets_->discardUntilKeyframe();
        {
            std::lock_guard<std::mutex> lock(g_settingsMutex);
            watchProfile_[1] = g_settings.resolution == "720p" ? 1 : g_settings.resolution == "1440p" ? 2 : 0;
            watchProfile_[2] = static_cast<uint8_t>(std::clamp(g_settings.fpsLimit, 0, 120));
            watchProfile_[3] = static_cast<uint8_t>(std::clamp(g_settings.maxBitrateMbps, 0, 50));
        }
        playback_ = std::make_unique<GuestPlayback>();
        const auto& stats = peer_->videoReceiveStats();
        playback_->startedAt = platform::nowMs();
        playback_->initialPackets = stats.packets.load();
        playback_->initialFrames = stats.framesOut.load();
        playback_->initialLost = stats.lost.load();
        playback_->initialRecovered = stats.recovered.load();
        playback_->initialKeyframeRequests = stats.keyframeRequests.load();
        guestBackRequested.store(false);
        guestTvOpen.store(true);
        platform::clearSecondaryFrame();
        peer_->requestVideoKeyframe();
        status();
    } catch (...) {
        playback_.reset();
        guestTvOpen.store(false);
        status("WebRTC: TV unavailable");
    }
}

void Room::stopWatching() {
    packets_->discardUntilKeyframe(true);
    const uint8_t stop = 0;
    try { peer_->sendInput(&stop, 1); } catch (...) {}
    playback_.reset();
    previewDecoder_.reset();
    nextPreview_ = 0;
    guestTvOpen.store(false);
    if (g_ui) g_ui->invalidate();
    waitForExitRelease_ = true;
}

void Room::tick() {
    const auto now = platform::nowMs();
    try {
        if (request_.joinable() && ready_.load(std::memory_order_acquire)) {
            request_.join();
            auto reply = std::move(response_);
            if (phase_ == Phase::Idle) {
                if ((requestAction_ == "create" || requestAction_ == "join_friend") && reply["ok"].asBool())
                    closeCode_ = reply["code"].str();
            } else {
                if (!reply["ok"].asBool()) throw std::runtime_error("invitation or signaling unavailable");
                if (phase_ == Phase::Creating) {
                    code_ = reply["code"].str();
                    if (code_.empty()) throw std::runtime_error("signaling returned no invite");
                    phase_ = Phase::Waiting;
                    deadline_ = now + 600000;
                    if (std::getenv("PSBOX_LOFT_PILOT_HOST")) {
                        std::fprintf(stdout, "Loft invite: %s\n", code_.c_str());
                        std::fflush(stdout);
                    }
                    status();
                } else if (phase_ == Phase::Joining) {
                    if (requestAction_ == "join_friend") {
                        code_ = reply["code"].str();
                        if (code_.empty()) throw std::runtime_error("friend room unavailable");
                    }
                    packets_ = std::make_shared<GuestPackets>();
                    stream::LoftPeerCallbacks callbacks;
                    callbacks.input = [](const uint8_t* d, size_t n) {
                        if (n == 1 && d[0] == 3) {
                            hostGameEnded.store(true);
                        } else if (n > 1 && n <= kMaxTvStateBytes && d[0] == 'T') {
                            std::lock_guard lock(guestTvStateMutex);
                            pendingGuestTvState.assign(reinterpret_cast<const char*>(d + 1), n - 1);
                        } else {
                            receivePeerPresence(d, n);
                        }
                    };
                    callbacks.video = [packets = packets_](const uint8_t* d, size_t n, uint32_t) { packets->push(true, d, n); };
                    callbacks.audio = [packets = packets_](const uint8_t* d, size_t n, uint32_t) { packets->push(false, d, n); };
                    peer_ = std::make_shared<stream::LoftPeer>(false, std::move(callbacks));
                    roomSnapshot_ = reply["room"];
                    if (!roomSnapshot_["placements"].isArray()) throw std::runtime_error("host room unavailable");
                    peer_->acceptOffer(reply["offer"].str());
                    phase_ = Phase::Answer;
                } else if (phase_ == Phase::SendingAnswer) {
                    phase_ = Phase::Waiting;
                    status();
                } else if (phase_ == Phase::Waiting && hosting_ && !reply["answer"].str().empty()) {
                    peer_->acceptAnswer(reply["answer"].str());
                    answerApplied_ = true;
                    deadline_ = now + 20000;
                }
            }
        }
        if (phase_ == Phase::Idle) {
            if (!request_.joinable() && !closeCode_.empty()) {
                request("close");
                closeCode_.clear();
            }
            return;
        }
        if (peer_ && peer_->failed()) throw std::runtime_error("direct connection failed");
        if (phase_ != Phase::Connected && now >= deadline_) throw std::runtime_error("connection timed out");
        if (phase_ == Phase::Offer || phase_ == Phase::Answer) {
            const auto sdp = peer_->localDescription();
            if (!sdp.empty()) {
                request(hosting_ ? "create" : "answer", sdp);
                phase_ = hosting_ ? Phase::Creating : Phase::SendingAnswer;
            }
        }
        if (phase_ == Phase::Waiting && peer_->connected()) {
            phase_ = Phase::Connected;
            if (hosting_) {
                streamEnded.store(false);
                std::atomic_store(&mediaHost, peer_);
                keyframeRequested.store(true);
            } else {
                if (g_ui) {
                    if (auto* loft = g_ui->loftScreen()) loft->setLoftGuestRoom(roomSnapshot_);
                }
            }
        }
        if (phase_ == Phase::Connected && now >= nextPresence_ && g_ui &&
            (g_ui->screen() == ui::Screen::Loft || (hosting_ && g_ui->isLoftTvActive()))) {
            nextPresence_ = now + 50;
            if (auto* loft = g_ui->loftScreen(); loft && loft->isOpened()) {
                const auto& avatar = loft->visualLoftAvatar();
                const int x = std::clamp(static_cast<int>(avatar.x()), 0, 4096);
                const int y = std::clamp(static_cast<int>(avatar.y()), 0, 4096);
                const auto phase = static_cast<unsigned>(
                    std::clamp(avatar.animPhase() / kWalkCycle, 0.0f, 1.0f) * 65535.0f);
                const auto flags = static_cast<uint8_t>(avatar.isMoving() | (avatar.isSitting() << 1));
                const auto name = loftTrimCollapsed(g_ui->gamertag(), kMaxPeerNameBytes);
                std::vector<uint8_t> position{
                    'P', static_cast<uint8_t>(avatar.facing()), static_cast<uint8_t>(x >> 8), static_cast<uint8_t>(x),
                    static_cast<uint8_t>(y >> 8), static_cast<uint8_t>(y), flags,
                    static_cast<uint8_t>(phase >> 8), static_cast<uint8_t>(phase)};
                position.insert(position.end(), name.begin(), name.end());
                peer_->sendInput(position.data(), position.size());
                if (now >= nextAppearance_) {
                    const auto appearance = "A" + loft->map().avatarJson().dump();
                    peer_->sendInput(reinterpret_cast<const uint8_t*>(appearance.data()), appearance.size());
                    nextAppearance_ = now + 1000;
                }
                if (hosting_) {
                    auto state = "T" + loft->loftTvState().dump();
                    if (state.size() <= kMaxTvStateBytes && (state != lastTvState_ || now >= nextTvState_)) {
                        peer_->sendInput(reinterpret_cast<const uint8_t*>(state.data()), state.size());
                        lastTvState_ = std::move(state);
                        nextTvState_ = now + 1000;
                    }
                } else {
                    std::string state;
                    {
                        std::lock_guard lock(guestTvStateMutex);
                        state.swap(pendingGuestTvState);
                    }
                    if (!state.empty() && state != lastTvState_) {
                        if (const auto decoded = json::parse(state); decoded && decoded->isObject() &&
                            loft->setLoftGuestTvState(*decoded)) {
                            lastTvState_ = std::move(state);
                            if (g_ui->screen() == ui::Screen::Loft) g_ui->invalidate();
                        }
                    }
                }
                PeerPresence remote;
                {
                    std::lock_guard lock(peerPresenceMutex);
                    if (peerPresence.hasPosition && peerPresence.revision != lastRemotePresence_) {
                        remote = peerPresence;
                    }
                }
                if (remote.hasPosition) {
                    lastRemotePresence_ = remote.revision;
                    loft->setLoftPeerAvatar(std::move(remote.avatar));
                    if (g_ui->screen() == ui::Screen::Loft) g_ui->invalidate();
                }
            }
        }
        if (!hosting_ && phase_ == Phase::Connected) {
            if (hostGameEnded.exchange(false)) {
                playback_.reset();
                previewDecoder_.reset();
                guestTvOpen.store(false);
                if (g_ui) {
                    if (auto* loft = g_ui->loftScreen()) loft->setLoftGuestTvFrame({});
                    g_ui->invalidate();
                }
            }
            if (!playback_ && now >= nextPreview_) {
                nextPreview_ = now + 100;
                const uint8_t preview = 2;
                peer_->sendInput(&preview, 1);
                std::deque<std::vector<uint8_t>> frames;
                {
                    std::lock_guard lock(packets_->mutex);
                    frames.swap(packets_->video);
                    packets_->audio.clear();
                }
                if (!frames.empty()) {
                    if (!previewDecoder_) {
                        previewDecoder_ = std::make_unique<media::VideoDecoder>();
                        if (!previewDecoder_->init(1, false)) previewDecoder_.reset();
                    }
                    media::Picture picture;
                    bool decoded = false;
                    for (const auto& frame : frames)
                        if (previewDecoder_) decoded = previewDecoder_->decode(frame.data(), frame.size(), picture);
                    if (decoded && picture.format == media::Picture::Format::Yuv420p && picture.width <= 320 && picture.height <= 180) {
                        ui::Image image;
                        image.w = 80;
                        image.h = 45;
                        image.opaque = true;
                        image.px.resize(image.w * image.h);
                        for (int y = 0; y < image.h; ++y) {
                            for (int x = 0; x < image.w; ++x) {
                                const int sx = x * picture.width / image.w;
                                const int sy = y * picture.height / image.h;
                                const int luma = std::max(0, int(picture.y[sy * picture.strideY + sx]) - 16);
                                const int u = int(picture.u[(sy / 2) * picture.strideU + sx / 2]) - 128;
                                const int v = int(picture.v[(sy / 2) * picture.strideV + sx / 2]) - 128;
                                const auto channel = [](int value) { return static_cast<uint8_t>(std::clamp(value / 256, 0, 255)); };
                                image.px[y * image.w + x] = ui::rgba(channel(298 * luma + 459 * v),
                                    channel(298 * luma - 55 * u - 136 * v), channel(298 * luma + 541 * u));
                            }
                        }
                        if (g_ui) {
                            if (auto* loft = g_ui->loftScreen()) loft->setLoftGuestTvFrame(std::move(image));
                            g_ui->invalidate();
                        }
                    }
                }
            }
        }

        if (hosting_ && phase_ == Phase::Connected) {
            if (streamEnded.exchange(false)) {
                const uint8_t stopped = 3;
                peer_->sendInput(&stopped, 1);
                activeVideoProfile_ = 0;
#if defined(__linux__) && !defined(__ANDROID__)
                std::atomic_store(&guestEncoder, std::shared_ptr<LoftLinuxTranscoder>{});
#endif
            }
#if defined(__linux__) && !defined(__ANDROID__)
            const unsigned profile = guestWatching() && g_ui && g_ui->screen() == ui::Screen::Streaming
                ? requestedVideoProfile.load() : 0;
            if (profile != activeVideoProfile_) {
                std::atomic_store(&guestEncoder, std::shared_ptr<LoftLinuxTranscoder>{});
                activeVideoProfile_ = profile;
                if (profile) {
                    const int height = profile == kPreviewProfile ? 90 : guestVideoHeight(profile);
                    const int fpsLimit = (profile >> 8) & 0xff;
                    const int bandwidth = (profile >> 16) & 0xff;
                    const int fps = fpsLimit ? std::min(fpsLimit, 60) : 60;
                    const int kbps = profile == kPreviewProfile ? 250 : bandwidth ? bandwidth * 1000 : height <= 720 ? 5500 : 9500;
                    auto encoder = std::make_shared<LoftLinuxTranscoder>(height * 16 / 9 & ~1, height, fps, kbps,
                        [peer = std::weak_ptr<stream::LoftPeer>(peer_)](const uint8_t* data, size_t size, uint32_t ts) {
                            if (auto live = peer.lock(); live && guestWatching()) {
                                try { live->sendVideo(data, size, ts); }
                                catch (...) { streamEnded.store(true); }
                            }
                        });
                    if (!encoder->healthy()) throw std::runtime_error("guest video encoder unavailable");
                    std::atomic_store(&guestEncoder, std::move(encoder));
                    XC_LOGI("Loft TV: dedicated guest video at %dp, %d fps, %d kbps", height, fps, kbps);
                    keyframeRequested.store(true);
                }
            }
#endif
            if (keyframeRequested.load()) {
                std::lock_guard<std::mutex> lock(g_playerMutex);
                if (g_player && g_player->running()) {
                    g_player->requestKeyframe();
                    keyframeRequested.store(false);
                }
            }
        }
        if (hosting_ && phase_ == Phase::Waiting && !answerApplied_ &&
            !request_.joinable() && now >= nextPoll_) {
            request("poll");
            nextPoll_ = now + 1000;
        }
    } catch (const std::exception& error) {
        reset();
        status(std::string("WebRTC: ") + error.what());
    }
}

bool Room::drawGuest(const ui::Fonts& fonts) {
    if (!playback_ && !waitForExitRelease_) return false;
    crash::heartbeat();
    crash::setStep("loft.tv.frame");
    if (waitForExitRelease_) {
        shell::pumpEvents();
        input::ControllerState pad;
        input::poll(pad);
        platform::clearSecondaryTouches();
        waitForExitRelease_ = pad.btnOptions || pad.btnTouchpad || pad.btnNexus || pad.btnA || pad.btnB;
        return true;
    }
    shell::pumpEvents();
    input::ControllerState pad;
    input::poll(pad);
    auto& playback = *playback_;
    const auto previous = std::exchange(playback.previousPad, pad);
    const bool startSelect = pad.btnOptions && pad.btnTouchpad;
    const auto keyboard = input::kbmPoll();
    const auto pressed = [&](uint8_t vk) {
        return std::any_of(keyboard.keys.begin(), keyboard.keys.end(), [vk](const auto& key) {
            return key.pressed && key.vk == vk;
        });
    };
    const bool toggleMenu = (pad.btnNexus && !previous.btnNexus) ||
                            (startSelect && !(previous.btnOptions && previous.btnTouchpad)) ||
                            pressed(input::kVkAppMenu);
    const bool escape = pressed(0x1b) || pressed(input::kVkAndroidBack);
    platform::clearSecondaryTouches();
    const bool backRequested = guestBackRequested.exchange(false);
    if (backRequested || (escape && !playback.menu)) {
        stopWatching();
        return true;
    }
    const bool menuWasOpen = bool(playback.menu);
    if (toggleMenu) {
        if (playback.menu) {
            playback.menu.reset();
            display::setOverlay(nullptr, 0, 0, 0, 0, 0);
        } else {
            playback.menu = std::make_unique<ui::StreamMenu>(fonts);
            playback.menu->setLoftGuest(true);
            playback.menu->open(watchProfile_[1], false, 0, 1, 0, false, false, false, 2, 15,
                                input::circleConfirms());
            playback.menu->setTab(ui::MenuTab::General);
        }
    } else if (playback.menu) {
        ui::NavInput nav{};
        nav.accept = (pad.btnA && !previous.btnA) || pressed(0x0d);
        nav.back = escape || (pad.btnB && !previous.btnB);
        nav.nowMs = platform::nowMs();
        const auto action = playback.menu->handle(nav);
        if (action == ui::MenuAction::Leave) {
            stopWatching();
            return true;
        }
        if (action == ui::MenuAction::Close) {
            playback.menu.reset();
            display::setOverlay(nullptr, 0, 0, 0, 0, 0);
        }
    }
    if (bool(playback.menu) != menuWasOpen) {
        const int x = ui::StreamMenu::kMenuX;
        const int y = ui::StreamMenu::kMenuY;
        if (playback.menu) {
            const auto menu = playback.menu->renderMenu({});
            display::setOverlay(menu.data(), x, y, menu.width(), menu.height(), 235);
            if (!playback.hasPresented) {
                ui::Canvas waiting(display::kWidth, display::kHeight);
                waiting.clear(ui::rgba(8, 10, 13));
                const auto count = static_cast<size_t>(menu.width()) * menu.height();
                const ui::Image panel{menu.width(), menu.height(), false, {menu.data(), menu.data() + count}};
                waiting.drawImage(panel, x, y);
                display::drawRgba(waiting.data());
                display::present();
            }
        } else if (!playback.hasPresented) {
            ui::Canvas waiting(display::kWidth, display::kHeight);
            waiting.clear(ui::rgba(8, 10, 13));
            display::drawRgba(waiting.data());
            display::present();
        }
    }
    if (menuWasOpen || playback.menu || startSelect || pad.btnNexus) pad = {};
    const auto axis = [](float value) { return static_cast<uint8_t>(127 + std::clamp(value, -1.0f, 1.0f) * 127); };
    const auto trigger = [](float value) { return static_cast<uint8_t>(std::clamp(value, 0.0f, 1.0f) * 255); };
    const uint8_t input[8] = {
        static_cast<uint8_t>(pad.btnA | (pad.btnB << 1) | (pad.btnX << 2) | (pad.btnY << 3) |
                             (pad.btnL1 << 4) | (pad.btnR1 << 5) | (pad.btnL3 << 6) | (pad.btnR3 << 7)),
        static_cast<uint8_t>(pad.dpadUp | (pad.dpadDown << 1) | (pad.dpadLeft << 2) | (pad.dpadRight << 3) |
                             (pad.btnOptions << 4) | (pad.btnTouchpad << 5)),
        axis(pad.leftStickX), axis(pad.leftStickY), axis(pad.rightStickX), axis(pad.rightStickY),
        trigger(pad.triggerL2), trigger(pad.triggerR2),
    };
    try {
        peer_->sendInput(watchProfile_, sizeof(watchProfile_));
        peer_->sendInput(input, sizeof(input));
    } catch (...) { close(); return false; }
    std::deque<std::vector<uint8_t>> video, audio;
    unsigned dropped = 0;
    {
        std::lock_guard<std::mutex> lock(packets_->mutex);
        video.swap(packets_->video);
        audio.swap(packets_->audio);
        dropped = std::exchange(packets_->droppedVideo, 0);
    }
    for (const auto& packet : audio) {
        if (!playback_->sound) break;
        playback_->pcm.clear();
        if (playback_->audio.decode(packet.data(), packet.size(), playback_->pcm))
            media::audioPush(playback_->pcm.data(), playback_->pcm.size() / media::AudioDecoder::kChannels);
    }
    const auto now = platform::nowMs();
    if (dropped && now - playback_->lastKeyframe >= 1000) {
        XC_LOGW("Loft guest: %u video queue overflows; requesting keyframe", dropped);
        playback_->lastKeyframe = now;
        peer_->requestVideoKeyframe();
    }
    // Decode every reference frame in order and present only the newest one.
    // Drawing every frame in a burst blocks the guest UI and compounds the backlog.
    media::Picture picture;
    bool decoded = false;
    for (const auto& frame : video) {
        decoded = playback_->video.decode(frame.data(), frame.size(), picture);
    }
    if (decoded) {
        bool drawn = picture.format == media::Picture::Format::Nv12
            ? display::drawNv12(picture.y, picture.u, picture.strideY, picture.strideU,
                                picture.width, picture.height, false, picture.nv21)
            : display::drawYuv420(picture.y, picture.u, picture.v, picture.strideY, picture.strideU,
                                  picture.strideV, picture.width, picture.height, false);
        if (drawn) {
            display::present();
            if (!playback_->hasPresented) {
                XC_LOGI("Loft guest: presenting video %dx%d", picture.width, picture.height);
                playback_->hasPresented = true;
            }
        }
    }
    playback_->video.releaseHwOutput();
    if (!playback_->hasPresented && now - playback_->startedAt >= 10000) {
        const auto& stats = peer_->videoReceiveStats();
        XC_LOGW("Loft guest: no picture after 10 s (RTP %" PRIu64 " received, %" PRIu64
                " lost, %" PRIu64 " recovered, %" PRIu64 " complete frames, %" PRIu64 " keyframe requests)",
                stats.packets.load() - playback_->initialPackets, stats.lost.load() - playback_->initialLost,
                stats.recovered.load() - playback_->initialRecovered, stats.framesOut.load() - playback_->initialFrames,
                stats.keyframeRequests.load() - playback_->initialKeyframeRequests);
        stopWatching();
        status("WebRTC: TV unavailable");
        return true;
    }
    if (video.empty()) platform::sleepMs(4);
    return true;
}

} // namespace

void tickLoftRtc() {
    enum class Command { None, Create, Join, JoinFriend, Close, Watch };
    static Command command = Command::None;
    static std::string invite;
    static std::string passcode;
    struct FriendRequests {
        platform::Thread worker;
        std::atomic<bool> ready{false};
        json::Value reply;
        std::string action;
        std::string account;
        std::optional<bool> requested;
        std::optional<bool> allowed;
        bool refresh = true;
        uint64_t retryAt = 0;
        uint64_t listenAt = 0;
    };
    // Signaling workers may still be in a bounded request when the application stops.
    static auto& friends = *new FriendRequests;
    auto& rtc = room();
    auto* loft = g_ui && (g_ui->screen() == ui::Screen::Loft || g_ui->isLoftTvActive())
        ? g_ui->loftScreen() : nullptr;
    if (loft && !loft->onCreateLoftRoom) {
        loft->onCreateLoftRoom = [](std::string password) { passcode = std::move(password); command = Command::Create; };
        loft->onJoinLoftRoom = [](std::string code, std::string password) {
            invite = std::move(code);
            passcode = std::move(password);
            command = Command::Join;
        };
        loft->onLeaveLoftRoom = [] { command = Command::Close; };
        loft->onWatchLoftTv = [] { command = Command::Watch; };
        loft->onRefreshLoftFriends = [] { friends.refresh = true; friends.retryAt = 0; };
        loft->onJoinLoftFriend = [](std::string xuid) {
            invite = std::move(xuid);
            command = Command::JoinFriend;
        };
        loft->onAllowLoftFriendsChanged = [](bool allow) {
            friends.requested = allow;
            friends.retryAt = 0;
        };
    }
    const auto now = platform::nowMs();
    std::string xuid;
    {
        std::lock_guard lock(g_argMutex);
        xuid = g_xuid;
    }
    if (xuid != friends.account && !friends.worker.joinable()) {
        if (!friends.account.empty()) rtc.close();
        friends.account = xuid;
        friends.allowed.reset();
        friends.requested.reset();
        friends.refresh = true;
        friends.retryAt = friends.listenAt = 0;
        if (loft) {
            loft->setAllowLoftFriends(false);
            loft->setLoftFriends({});
        }
    }
    if (friends.worker.joinable() && friends.ready.load(std::memory_order_acquire)) {
        friends.worker.join();
        if (friends.account == xuid && loft && friends.reply["ok"].asBool()) {
            if (friends.action == "visit_preference") {
                friends.allowed = friends.reply["allow"].asBool();
                if (!friends.requested) loft->setAllowLoftFriends(*friends.allowed);
            } else {
                std::vector<loft::LoftFriendVisit> rows;
                for (const auto& row : friends.reply["friends"].items()) {
                    const auto friendXuid = row["xuid"].str();
                    if (friendXuid.empty() || row["gamertag"].asString().empty()) continue;
                    rows.push_back({friendXuid, row["gamertag"].str(), readPeerAppearance(row["avatar"]),
                                    row["online"].asBool(), row["joinable"].asBool()});
                }
                loft->setLoftFriends(std::move(rows));
            }
        } else if (loft && friends.action == "visit_preference" && !friends.requested) {
            loft->setAllowLoftFriends(friends.allowed.value_or(false));
        }
        friends.reply = {};
    }
    if (loft && !friends.worker.joinable() && now >= friends.retryAt && !xuid.empty() && loftRtcAccountReady()) {
        json::Value payload = json::Value::object();
        std::string action;
        if (friends.requested.has_value() || !friends.allowed.has_value()) {
            action = "visit_preference";
            if (friends.requested) payload.set("allow", *std::exchange(friends.requested, std::nullopt));
        } else if (friends.refresh || *friends.allowed || loft->mode() == loft::LoftScreen::Mode::Multiplayer) {
            action = "friends";
            friends.refresh = false;
        }
        if (!action.empty()) {
            friends.action = action;
            friends.retryAt = now + (action == "friends" ? 30000 : 5000);
            payload.set("action", action);
            friends.ready.store(false, std::memory_order_relaxed);
            platform::startThread(friends.worker, [payload = std::move(payload)] {
                friends.reply = requestLoftRtc(payload);
                friends.ready.store(true, std::memory_order_release);
            });
        }
    }
    if (rtc.acceptingFriends() &&
        (!loft || !(friends.requested.value_or(friends.allowed.value_or(false))) ||
         command == Command::JoinFriend || command == Command::Join || command == Command::Create)) {
        rtc.close();
    }
    if (rtc.idle() || command == Command::Close || command == Command::Watch) {
        switch (std::exchange(command, Command::None)) {
            case Command::None: break;
            case Command::Create: rtc.create(std::move(passcode)); break;
            case Command::Join: rtc.join(std::move(invite), std::move(passcode)); break;
            case Command::JoinFriend: rtc.joinFriend(std::move(invite)); break;
            case Command::Close: rtc.close(); break;
            case Command::Watch: rtc.watch(); break;
        }
    }
    if (loft && rtc.idle() && command == Command::None && now >= friends.listenAt &&
        friends.requested.value_or(friends.allowed.value_or(false)) && loftRtcAccountReady()) {
        friends.listenAt = now + 5000;
        rtc.create({}, true);
    }
    rtc.tick();
}

bool drawLoftRtcGuest(const ui::Fonts& fonts) { return room().drawGuest(fonts); }

bool isLoftRtcGuestWatching() { return guestTvOpen.load(); }

bool requestLoftRtcGuestBack() {
    if (!guestTvOpen.load()) return false;
    guestBackRequested.store(true);
    return true;
}

void shareLoftVideo(const uint8_t* data, std::size_t size, uint32_t timestamp) {
#if defined(__linux__) && !defined(__ANDROID__)
    if (auto encoder = std::atomic_load(&guestEncoder); encoder && guestWatching()) {
        if (!encoder->push(data, size, timestamp)) keyframeRequested.store(true);
    }
#else
    if (auto host = std::atomic_load(&mediaHost); host && guestWatching()) {
        try { host->sendVideo(data, size, timestamp); } catch (...) { streamEnded.store(true); }
    }
#endif
}

void shareLoftAudio(const uint8_t* data, std::size_t size, uint32_t timestamp) {
    if (auto host = std::atomic_load(&mediaHost); host && guestWatching()) {
        try { host->sendAudio(data, size, timestamp); } catch (...) { streamEnded.store(true); }
    }
}

void endLoftHostStream() {
    hostHasInput.store(false);
    guestWatchAt.store(0);
    streamEnded.store(true);
}

void noteLoftHostInput(const input::ControllerState& pad) {
    if (pad.btnA || pad.btnB || pad.btnX || pad.btnY || pad.btnOptions ||
        pad.dpadUp || pad.dpadDown || pad.dpadLeft || pad.dpadRight)
        hostHasInput.store(true);
}

bool loftRemoteP2Active() {
    return std::atomic_load(&mediaHost) && requestedVideoProfile.load() != kPreviewProfile &&
           hostHasInput.load() && guestWatching();
}

input::ControllerState loftRemoteP2State() {
    std::lock_guard<std::mutex> lock(guestPadMutex);
    if (!guestPadAt || platform::nowMs() - guestPadAt >= 350) return {};
    return guestPad;
}

} // namespace xc::app

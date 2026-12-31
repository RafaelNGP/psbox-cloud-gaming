// SPDX-License-Identifier: GPL-3.0-or-later
#include "app/loft_rtc.h"
#include "app/loft_rtc_events.h"
#include "loft/loft_text.h"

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
#include "loft/minigames/kart/kart_room.h"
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
#include "util/poll_policy.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cinttypes>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <thread>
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

constexpr int kMaxVisitors = 9;
// Media callbacks run on codec threads. Publish immutable sets of active viewers.
using Viewers = std::vector<std::shared_ptr<stream::LoftPeer>>;
std::shared_ptr<const Viewers> mediaViewers;
std::shared_ptr<stream::LoftPeer> mediaHost;
std::atomic<bool> keyframeRequested{false};
std::atomic<bool> streamEnded{false};
std::atomic<uint64_t> lastHostFrameMs{0};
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

constexpr size_t kMaxTvStateBytes = 8192;
constexpr size_t kMaxRoomPacket = 32768; // the negotiated LoftPeer input limit
struct RoomInbox {
    std::string control, home, game;
};
// The callbacks retain only this inbox. Packets in flight on a retired
// connection cannot be mistaken for a new occupant of the same seat.
struct Inbox {
    std::mutex mutex;
    PeerPresence presence;
    RoomInbox room;
    std::string tvState;
    std::atomic<uint64_t> watchAt{0};
    std::atomic<unsigned> profile{0};
    std::atomic<bool> controlsP2{false};
};

struct Link {
    std::shared_ptr<Inbox> inbox = std::make_shared<Inbox>();
    std::shared_ptr<stream::LoftPeer> peer;
    std::string offerId, visitor, attempt;
    uint64_t revision = 0, deadline = 0;
    bool answered = false, connected = false;
};

bool receiveRoomPacket(Inbox& inbox, const uint8_t* bytes, size_t size, bool guest) {
    if (!size) return false;
    const auto type = bytes[0];
    if (type != 'J' && type != 'V' && type != 'W') return false;
    if (size == 8) return false; // streaming controller packet
    std::lock_guard lock(inbox.mutex);
    auto& roomInbox = inbox.room;
    if (type == 'J' && size > 1 && size <= kMaxRoomPacket)
        roomInbox.control.assign(reinterpret_cast<const char*>(bytes + 1), size - 1);
    if (type == 'V' && guest && size == 7201)
        roomInbox.home.assign(reinterpret_cast<const char*>(bytes), size);
    if (type == 'W' && size == 28801)
        roomInbox.game.assign(reinterpret_cast<const char*>(bytes), size);
    return true;
}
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

bool receivePeerPresence(Inbox& inbox, const uint8_t* data, size_t size) {
    auto& peerPresence = inbox.presence;
    // Gamepad reports are always exactly eight bytes.
    if (!size || size == 8) return false;
    if (data[0] == 'A') {
        if (size <= 1 || size > kMaxPeerAppearanceBytes) return true;
        const auto value = json::parse(std::string_view(reinterpret_cast<const char*>(data + 1), size - 1));
        if (value && value->isObject()) {
            auto config = readPeerAppearance(*value);
            std::lock_guard lock(inbox.mutex);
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
    std::lock_guard lock(inbox.mutex);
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
    bool activeOpenRoom() const { return hosting_ && !friendsOnly_ && !code_.empty() && phase_ != Phase::Idle; }
    bool hasActiveHostRoom() const { return hosting_ && !code_.empty() && phase_ != Phase::Idle; }
    uint64_t createRetryAfterUntil() const { return createRetryAfterUntil_; }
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
    // One offer is kept warm for the next join. Its id, not the slot
    // number, identifies the connection across leave/rejoin races.
    std::array<std::unique_ptr<Link>,kMaxVisitors+1> visitors_;
    std::unique_ptr<Link> offer_;
    Link guest_;
    int nextOfferId_ = 1, guestSlot_ = 1;
    bool publishOffer_ = false, star_ = false;
    std::vector<std::string> drops_;
    size_t submittedDrops_ = 0;
    std::string closingOffer_;
    void prepareOffer(uint64_t now);
    void updateVisitors(const json::Value& reply, uint64_t now);
    void disconnect(int slot, bool left);
    void tickVisitors(uint64_t now);
    void exchangeState(uint64_t now);
    void selectViewers(uint64_t now);
    uint64_t nextPreview_ = 0;
    std::unique_ptr<media::VideoDecoder> previewDecoder_;
    unsigned activeVideoProfile_ = 0;
    uint8_t watchProfile_[4] = {1, 0, 0, 0};
    bool waitForExitRelease_ = false;
    uint64_t deadline_ = 0;
    uint64_t nextPoll_ = 0;
    uint64_t nextPresence_ = 0, nextRoomSync_ = 0, nextRoomHome_ = 0;
    uint64_t nextAppearance_ = 0;
    uint64_t nextTvState_ = 0;
    uint64_t guestLiveUntil_ = 0;
    std::string lastTvState_;
    using Failure = loft_rtc::Failure;
    using Notice = loft::LoftScreen::RoomNotice;
    std::string attempt_;
    uint64_t started_ = 0;
    // Metrics are best-effort and independent of the signaling and media paths.
    struct Report {
        json::Value payload;
        uint64_t due;
        uint64_t generation;
        std::string visitor;
        bool host;
    };
    uint64_t generation_ = 0;
    std::deque<Report> reports_;
    platform::Thread reporter_;
    std::atomic<bool> reportReady_{false};
    bool remoteLeft_ = false;
    void report(const char* event, const Link* link = nullptr);
    void pumpReports(uint64_t now);
    void failed(Failure reason);
    void notify(Notice notice, const std::string& name);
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
    int emptyPollStreak_ = 0;
    int pollErrorStreak_ = 0;
    uint64_t createRetryAfterUntil_ = 0;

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

void Room::notify(Notice notice, const std::string& name) {
    if (!g_ui || !g_ui->loftScreen()) return;
    g_ui->loftScreen()->notifyLoftRoom(notice,name);
    g_ui->invalidate();
}

void Room::report(const char* event, const Link* link) {
    const auto& attempt = link ? link->attempt : attempt_;
    if (attempt.empty() || reports_.size() >= 32) return;
    const auto now = platform::nowMs();
    // Allow an explicit exit from the other client to arrive before classifying a drop.
    const bool dropped = std::string_view(event) == "interrupted";
    reports_.push_back({loft_rtc::event(attempt,event,now-started_),now+(dropped ? 500 : 0),
                        generation_,link ? link->visitor : std::string{},hosting_});
}

void Room::pumpReports(uint64_t now) {
    if (reporter_.joinable()) {
        if (!reportReady_.load(std::memory_order_acquire)) return;
        reporter_.join();
        auto done = std::move(reports_.front());
        reports_.pop_front();
        if (done.generation == generation_ && done.payload["event"].str() == "interrupted" &&
            g_ui && g_ui->loftScreen()) {
            if (done.host) {
                g_ui->loftScreen()->notifyLoftRoom(remoteLeft_ ? Notice::Left : Notice::Interrupted,done.visitor);
            } else {
                g_ui->loftScreen()->showToast(loft::loftText(remoteLeft_ ? "A sala foi encerrada pelo anfitrião."
                                                                      : loft_rtc::failureText(Failure::Interrupted)));
            }
            g_ui->invalidate();
        }
    }
    if (reports_.empty() || reports_.front().due > now) return;
    reportReady_.store(false,std::memory_order_relaxed);
    if (!platform::startThread(reporter_,[this,payload=reports_.front().payload] {
        try { remoteLeft_ = requestLoftRtc(payload)["left"].asBool(); }
        catch (...) { remoteLeft_ = false; }
        reportReady_.store(true,std::memory_order_release);
    })) reports_.pop_front();
}

void Room::failed(Failure reason) {
    const bool connected = phase_ == Phase::Connected;
    const bool host = hosting_;
    const bool silent = friendsOnly_ && !connected;
    const bool deferred = connected && !attempt_.empty() && reports_.size() < 32;
    if (connected) {
        reason = Failure::Interrupted;
        report("interrupted");
    } else if (!host) {
        report(reason == Failure::Timeout ? "timeout" :
               reason == Failure::Negotiation ? "negotiation" : "signaling");
    }
    reset();
    status(silent || deferred ? "" : loft::loftText(loft_rtc::failureText(reason)));
    if (g_ui) g_ui->invalidate();
}

void Room::request(const char* action, const std::string& sdp) {
    if (request_.joinable()) return;
    requestAction_ = action;
    json::Value payload = json::Value::object();
    payload.set("action", action);
    if (!code_.empty()) payload.set("code", code_);
    if (!passcode_.empty() && (requestAction_ == "create" || requestAction_ == "join")) {
        payload.set("passcode", passcode_);
    }
    if (requestAction_ == "close") {
        payload.set("code", closeCode_);
        if (!closingOffer_.empty()) payload.set("offerId", closingOffer_);
    }
    if (requestAction_ == "join" || requestAction_ == "join_friend" || requestAction_ == "create")
        payload.set("multi", true);
    if (requestAction_ == "answer") {
        if (!guest_.offerId.empty()) payload.set("offerId",guest_.offerId);
        payload.set("answer",sdp);
    }
    if (requestAction_ == "poll" && star_) {
        auto answered = json::Value::array();
        for (const auto& link : visitors_) if (link && link->answered) answered.push(link->offerId);
        payload.set("answered",std::move(answered));
        auto drops = json::Value::array();
        submittedDrops_ = std::min(drops_.size(),size_t(kMaxVisitors));
        for (size_t i=0; i<submittedDrops_; ++i) drops.push(drops_[i]);
        payload.set("drop",std::move(drops));
    }
    if ((requestAction_ == "create" || requestAction_ == "poll") && offer_ && !sdp.empty()) {
        payload.set("offerId", offer_->offerId);
        payload.set("offer", sdp);
    }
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
    std::atomic_store(&mediaViewers, std::shared_ptr<const Viewers>{});
    auto oldHost = std::atomic_exchange(&mediaHost, std::shared_ptr<stream::LoftPeer>{});
#if defined(__linux__) && !defined(__ANDROID__)
    std::atomic_store(&guestEncoder, std::shared_ptr<LoftLinuxTranscoder>{});
#endif
    requestedVideoProfile.store(0);
    activeVideoProfile_ = 0;
    if (oldHost || hosting_) {
        guestWatchAt.store(0);
        hostHasInput.store(false);
        std::lock_guard<std::mutex> lock(guestPadMutex);
        guestPadAt = 0;
    }
    if (g_ui) {
        if (auto* loft = g_ui->loftScreen()) loft->clearLoftPeerAvatar();
    }
    closingOffer_ = guest_.offerId;
    guest_ = {};
    for (auto& visitor : visitors_) {
        if (visitor) visitor->inbox->controlsP2.store(false);
        visitor.reset();
    }
    offer_.reset();
    nextOfferId_ = guestSlot_ = 1;
    star_ = false;
    drops_.clear();
    submittedDrops_ = 0;
    publishOffer_ = false;
    nextPoll_ = nextPresence_ = nextAppearance_ = nextTvState_ = 0;
    nextRoomSync_ = nextRoomHome_ = 0;
    emptyPollStreak_ = 0;
    pollErrorStreak_ = 0;
    lastTvState_.clear();
    guestLiveUntil_ = 0;
    hostGameEnded.store(false);
    if (!hosting_ && g_ui) {
        if (auto* loft = g_ui->loftScreen()) loft->setLoftGuestRoom({});
    }
    if (!code_.empty()) closeCode_ = std::move(code_);
    code_.clear();
    passcode_.clear();
    targetFriend_.clear();
    phase_ = Phase::Idle;
    attempt_.clear();
    hosting_ = false;
    friendsOnly_ = false;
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
        status(loft::loftText("Abra o Loft antes de criar uma sala."));
        return;
    }
    roomSnapshot_ = loft->loftRoomPublicSnapshot();
    hosting_ = true;
    friendsOnly_ = friendsOnly;
    ++generation_;
    try {
        prepareOffer(platform::nowMs());
        passcode_ = std::move(passcode);
        phase_ = Phase::Offer;
        deadline_ = offer_->deadline;
    } catch (...) {
        failed(Failure::Negotiation);
    }
}

void Room::prepareOffer(uint64_t now) {
    auto offer = std::make_unique<Link>();
    offer->offerId = std::to_string(nextOfferId_++);
    offer->deadline = now + 30000;
    stream::LoftPeerCallbacks callbacks;
    callbacks.input = [inbox=offer->inbox](const uint8_t* data, size_t size) {
        if (receiveRoomPacket(*inbox,data,size,false) || receivePeerPresence(*inbox,data,size)) return;
        if (size == 1 && data[0] == 2) {
            const auto previous = inbox->profile.exchange(kPreviewProfile);
            inbox->watchAt.store(platform::nowMs());
            if (previous != kPreviewProfile) keyframeRequested.store(true);
            return;
        }
        if (size == 1 && data[0] == 0) {
            inbox->watchAt.store(0);
            return;
        }
        if (size == 4 && data[0] == 1 && data[1] <= 2 &&
            (data[2] == 0 || data[2] == 30 || data[2] == 60 || data[2] == 120) && data[3] <= 50) {
            const unsigned profile = 0x1000000u | (unsigned(data[3]) << 16) |
                                     (unsigned(data[2]) << 8) | unsigned(data[1]);
            const auto now = platform::nowMs();
            const auto previous = inbox->watchAt.exchange(now);
            if (inbox->profile.exchange(profile) != profile || !previous || now - previous >= 1500)
                keyframeRequested.store(true);
            return;
        }
        if (size != 8 || !inbox->controlsP2.load() || requestedVideoProfile.load() == kPreviewProfile || !hostHasInput.load() || !guestWatching()) return;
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
    offer->peer = std::make_shared<stream::LoftPeer>(true, std::move(callbacks));
    offer->peer->startOffer();
    offer_ = std::move(offer);
    publishOffer_ = true;
}

void Room::join(std::string invite, std::string passcode) {
    if (phase_ != Phase::Idle || request_.joinable()) return;
    try {
        code_ = std::move(invite);
        passcode_ = std::move(passcode);
        phase_ = Phase::Joining;
        ++generation_;
        started_ = platform::nowMs();
        deadline_ = started_ + 30000;
        request("join");
    } catch (...) {
        failed(Failure::Signaling);
    }
}

void Room::joinFriend(std::string xuid) {
    if (!idle()) return;
    try {
        targetFriend_ = std::move(xuid);
        phase_ = Phase::Joining;
        ++generation_;
        started_ = platform::nowMs();
        deadline_ = started_ + 30000;
        request("join_friend");
    } catch (...) {
        failed(Failure::Signaling);
    }
}

void Room::close() {
    if (hosting_) {
        for (auto& link : visitors_) if (link && link->connected) report("left", link.get());
    } else if (phase_ == Phase::Connected) report("left");
    else if (!hosting_) report("cancelled");
    reset();
    status();
}

void Room::watch() {
    if (hosting_ || phase_ != Phase::Connected || playback_) return;
    if (hostGameEnded.load() || platform::nowMs() >= guestLiveUntil_) {
        status(loft::loftText("O host ainda não iniciou a transmissão"));
        return;
    }
    crash::setStep("loft.tv.open");
    try {
        packets_->discardUntilKeyframe();
        {
            std::lock_guard<std::mutex> lock(g_settingsMutex);
            watchProfile_[1] = g_settings.resolution == "720p" ? 1 : g_settings.resolution == "1440p" ? 2 : 0;
            watchProfile_[2] = static_cast<uint8_t>(std::clamp(g_settings.fpsLimit, 0, 120));
            watchProfile_[3] = static_cast<uint8_t>(std::clamp(g_settings.maxBitrateMbps, 0, 75));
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
        status(loft::loftText("A TV do Loft está indisponível."));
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

void Room::disconnect(int slot, bool left) {
    auto link = std::move(visitors_[slot]);
    if (!link) return;
    link->inbox->controlsP2.store(false);
    if (!left) drops_.push_back(link->offerId);
    if (g_ui) {
        if (auto* loft = g_ui->loftScreen()) {
            loft->setLoftPeerAvatar(std::nullopt,slot);
            loft->setRoomOfferId(slot,0);
        }
    }
    if (link->connected && !left && !link->attempt.empty())
        report("interrupted",link.get());
    else
        notify(link->connected ? (left ? Notice::Left : Notice::Interrupted) : Notice::Failed, link->visitor);
    nextPoll_ = 0;
    emptyPollStreak_ = 0;
}

void Room::updateVisitors(const json::Value& reply, uint64_t now) {
    json::Value legacy;
    // Private friend rooms and older servers return one answer without a roster.
    if (!star_) {
        if (reply["answer"].asString().empty() && reply["guestName"].asString().empty()) return;
        auto row = reply;
        row.set("slot",1);
        row.set("offerId","1");
        legacy = json::Value::array();
        legacy.push(std::move(row));
    }
    const auto& peers = star_ ? reply["peers"] : legacy;
    if (!peers.isArray()) throw std::runtime_error("invalid room roster");
    drops_.erase(drops_.begin(),drops_.begin()+submittedDrops_);
    submittedDrops_ = 0;
    std::array<bool,kMaxVisitors+1> seen{};
    for (const auto& row : peers.items()) {
        const auto slot = row["slot"].asInt();
        if (slot < 1 || slot > kMaxVisitors || seen[slot]) continue;
        const auto id = row["offerId"].str();
        auto& link = visitors_[slot];
        if (link && link->offerId != id) disconnect(int(slot),true);
        if (!link) {
            // A delayed poll can still name an offer we already retired.
            if (!offer_ || id != offer_->offerId) continue;
            link = std::move(offer_);
            link->deadline = now + 30000;
            link->visitor = loftTrimCollapsed(row["guestName"].str(),kMaxPeerNameBytes);
            link->attempt = row["attempt"].str();
            notify(Notice::Joining,link->visitor);
        }
        seen[slot] = true;
        if (!link->answered && !row["answer"].asString().empty()) {
            try {
                link->peer->acceptAnswer(row["answer"].str());
                link->answered = true;
            } catch (...) {
                disconnect(int(slot),false);
            }
        }
    }
    for (int slot=1; slot<=kMaxVisitors; ++slot) {
        if (visitors_[slot] && !seen[slot]) disconnect(slot,true);
    }
    if (!star_) return;
    // A visitor can join and leave before the first poll observes them.
    // Never reuse an SDP after it may have been disclosed to another client.
    if (offer_ && reply["pendingOfferId"].str() != offer_->offerId && (!publishOffer_ || reply["needOffer"].asBool()))
        offer_.reset();
    if (offer_ && reply["pendingOfferId"].str() == offer_->offerId) publishOffer_ = false;
    if (reply["needOffer"].asBool() && !offer_) {
        try { prepareOffer(now); } catch (...) { return; }
        nextPoll_ = 0;
        emptyPollStreak_ = 0;
    }
    if (!peers.items().empty()) emptyPollStreak_ = 0;
}

void Room::tickVisitors(uint64_t now) {
    int count = 0;
    bool hasConnecting = false;
    for (int slot=1; slot<=kMaxVisitors; ++slot) {
        auto& link = visitors_[slot];
        if (!link) continue;
        if (link->peer->failed() || (!link->connected && now >= link->deadline)) {
            disconnect(slot,false);
            continue;
        }
        if (!link->connected && link->answered && link->peer->connected()) {
            link->connected = true;
            if (g_ui) {
                if (auto* loft = g_ui->loftScreen())
                    loft->setRoomOfferId(slot,std::atoi(link->offerId.c_str()));
            }
            notify(Notice::Joined,link->visitor);
            if (phase_ != Phase::Connected) streamEnded.store(false);
            keyframeRequested.store(true);
            nextPresence_ = nextRoomSync_ = nextAppearance_ = nextTvState_ = 0;
        }
        if (link->connected) {
            ++count;
        } else {
            hasConnecting = true;
        }
    }
    if (!star_ && !count && !offer_ && !visitors_[1]) {
        reset();
        status();
        return;
    }
    if (count) {
        phase_ = Phase::Connected;
        deadline_ = now + 600000;
        emptyPollStreak_ = 0;
    } else if (phase_ == Phase::Connected) {
        phase_ = Phase::Waiting;
        activeVideoProfile_ = 0;
#if defined(__linux__) && !defined(__ANDROID__)
        std::atomic_store(&guestEncoder,std::shared_ptr<LoftLinuxTranscoder>{});
#endif
    }
    selectViewers(now);
    if (request_.joinable() || (!star_ && count)) return;
    if (offer_ && (offer_->peer->failed() || (publishOffer_ && now >= offer_->deadline))) {
        drops_.push_back(offer_->offerId);
        offer_.reset();
    }
    std::string sdp;
    if (offer_ && publishOffer_) sdp = offer_->peer->localDescription();
    if (now < nextPoll_ || (publishOffer_ && offer_ && sdp.empty() && drops_.empty())) return;
    const bool hasPendingWork = hasConnecting || (publishOffer_ && offer_) || !drops_.empty();
    const uint64_t pollBaseMs = util::roomPollBaseMs(count, kMaxVisitors, hasPendingWork, emptyPollStreak_);
    if (count == 0 && !hasPendingWork) {
        emptyPollStreak_ = std::min(emptyPollStreak_ + 1, 16);
    } else {
        emptyPollStreak_ = 0;
    }
    request("poll",sdp);
    nextPoll_ = now + util::jitteredMs(pollBaseMs);
}

void Room::selectViewers(uint64_t now) {
    // A single upstream encoder and P2 controller are shared by the room.
    // A background TV preview must never override a foreground viewer's profile.
    Link* primary = nullptr;
    unsigned profile = 0;
    uint64_t last = 0;
    const auto watching = [now](const Link& l) {
        const auto t = l.inbox->watchAt.load();
        return l.connected && t && now >= t && now-t < 1500;
    };
    for (auto& link : visitors_) {
        if (!link || !watching(*link)) continue;
        const auto p = link->inbox->profile.load();
        if (p && (!primary || (profile == kPreviewProfile && p != kPreviewProfile))) {
            primary = link.get();
            profile = p;
            last = link->inbox->watchAt.load();
        }
    }
    Viewers viewers;
    for (const auto& link : visitors_) {
        if (!link) continue;
        link->inbox->controlsP2.store(link.get() == primary && profile != kPreviewProfile);
        if (watching(*link) && (link->inbox->profile.load() == kPreviewProfile) == (profile == kPreviewProfile))
            viewers.push_back(link->peer);
    }
    const auto old = std::atomic_load(&mediaViewers);
    if (old ? *old != viewers : !viewers.empty())
        std::atomic_store(&mediaViewers,std::make_shared<const Viewers>(std::move(viewers)));
    const auto target = primary ? primary->peer : std::shared_ptr<stream::LoftPeer>{};
    if (std::atomic_load(&mediaHost) != target) {
        std::atomic_store(&mediaHost,target);
        std::lock_guard lock(guestPadMutex);
        guestPadAt = 0;
    }
    guestWatchAt.store(last);
    requestedVideoProfile.store(profile);
}

void Room::exchangeState(uint64_t now) {
    auto* loft = g_ui->loftScreen();
    if (!loft || !loft->isOpened()) return;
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
    std::string appearance, tv, home;
    if (now >= nextAppearance_) {
        appearance = "A" + loft->map().avatarJson().dump();
        nextAppearance_ = now + 1000;
    }
    if (hosting_) {
        auto snapshot = loft->loftTvState();
        const auto frame = lastHostFrameMs.load();
        snapshot.set("broadcasting", frame && frame + 3000 > now &&
                     g_ui->screen() == ui::Screen::Streaming && g_ui->isLoftTvActive());
        auto state = "T" + snapshot.dump();
        if (state.size() <= kMaxTvStateBytes && (state != lastTvState_ || now >= nextTvState_)) {
            lastTvState_ = state;
            tv = std::move(state);
            nextTvState_ = now + 1000;
        }
        if (now >= nextRoomHome_ && g_ui->screen() == ui::Screen::Loft) {
            nextRoomHome_ = now + 1000;
            home = loft->roomHomePreview();
        }
    }
    const bool sync = now >= nextRoomSync_;
    if (sync) nextRoomSync_ = now + (loft->needsFastRoomSync() ? 50 : 150);
    const auto preview = loft->takeMatchPreview();
    auto exchange = [&](Link& link, int role) {
        RoomInbox inbox;
        PeerPresence remote;
        std::string state;
        {
            std::lock_guard lock(link.inbox->mutex);
            std::swap(inbox,link.inbox->room);
            state.swap(link.inbox->tvState);
            if (link.inbox->presence.hasPosition && link.inbox->presence.revision != link.revision)
                remote = link.inbox->presence;
        }
        if (remote.hasPosition) {
            link.revision = remote.revision;
            if (hosting_ && link.visitor.empty()) link.visitor = remote.avatar.name;
            if (hosting_ && !link.visitor.empty()) remote.avatar.name = link.visitor;
            loft->setLoftPeerAvatar(std::move(remote.avatar),role);
            if (g_ui->screen() == ui::Screen::Loft) g_ui->invalidate();
        }
        if (!hosting_ && !state.empty()) {
            if (const auto decoded = json::parse(state); decoded && decoded->isObject() &&
                loft->setLoftGuestTvState(*decoded)) {
                // Renew even if the TV configuration is unchanged. Control packets can be lost.
                if (loft->guestBroadcastActive()) guestLiveUntil_ = now + 4500;
                else if (guestLiveUntil_) hostGameEnded.store(true);
                if (g_ui->screen() == ui::Screen::Loft) g_ui->invalidate();
            }
        }
        if (!inbox.control.empty()) {
            if (const auto parsed = json::parse(inbox.control); parsed && parsed->isObject())
                loft->receiveRoomMessage(*parsed,role);
        }
        if (!inbox.home.empty()) loft->receiveRoomPreview(inbox.home);
        // Non-UM match previews have a single explicit grant. Do not broadcast them.
        if (!inbox.game.empty() && role <= 1) loft->receiveRoomPreview(inbox.game);
        if (!inbox.home.empty() || !inbox.game.empty() || !inbox.control.empty()) g_ui->invalidate();
        auto send = [&](const std::string& packet) {
            if (!packet.empty() && packet.size() <= kMaxRoomPacket)
                link.peer->sendInput(reinterpret_cast<const uint8_t*>(packet.data()),packet.size());
        };
        link.peer->sendInput(position.data(),position.size());
        send(appearance);
        if (sync) send(loft->roomMessage(role));
        send(tv);
        send(home);
        if (role <= 1) send(preview);
    };
    if (!hosting_) exchange(guest_,0);
    else for (int slot=1; slot<=kMaxVisitors; ++slot) {
        if (!visitors_[slot] || !visitors_[slot]->connected) continue;
        try { exchange(*visitors_[slot],slot); }
        catch (...) { disconnect(slot,false); }
    }
}

void Room::tick() {
    const auto now = platform::nowMs();
    pumpReports(now);
    try {
        if (request_.joinable() && ready_.load(std::memory_order_acquire)) {
            request_.join();
            auto reply = std::move(response_);
            if (phase_ == Phase::Idle) {
                if ((requestAction_ == "create" || requestAction_ == "join_friend") && reply["ok"].asBool())
                    closeCode_ = reply["code"].str();
            } else {
                if (!reply["ok"].asBool()) {
                    const int http = int(reply["httpStatus"].asInt());
                    // A brief signaling outage must not tear down established direct connections.
                    if (requestAction_ == "poll" && (!http || http >= 500 || http == 429 || http == 408)) {
                        pollErrorStreak_ = std::min(pollErrorStreak_ + 1, 6);
                        const int retryAfterSec = static_cast<int>(reply["retryAfterSec"].asInt(0));
                        const uint64_t backoffMs = util::errorBackoffMs(
                            pollErrorStreak_, 2000ULL, 60000ULL, http, retryAfterSec);
                        nextPoll_ = now + util::jitteredMs(backoffMs);
                    } else {
                        if (requestAction_ == "create") {
                            const int retryAfterSec = static_cast<int>(reply["retryAfterSec"].asInt(0));
                            if (http == 429 || retryAfterSec > 0) {
                                const uint64_t waitMs = util::errorBackoffMs(1, 5000ULL, 120000ULL, http, retryAfterSec);
                                createRetryAfterUntil_ = std::max(createRetryAfterUntil_, now + util::jitteredMs(waitMs));
                            }
                        }
                        failed(loft_rtc::signalingFailure(http,phase_ == Phase::Joining));
                        return;
                    }
                } else if (requestAction_ == "poll") {
                    pollErrorStreak_ = 0;
                    updateVisitors(reply,now);
                } else if (phase_ == Phase::Creating) {
                    code_ = reply["code"].str();
                    if (code_.empty()) throw std::runtime_error("signaling returned no invite");
                    phase_ = Phase::Waiting;
                    passcode_.clear();
                    star_ = reply["multi"].asBool();
                    publishOffer_ = false;
                    emptyPollStreak_ = 0;
                    pollErrorStreak_ = 0;
                    createRetryAfterUntil_ = 0;
                    deadline_ = now + 600000;
                    if (std::getenv("PSBOX_LOFT_PILOT_HOST")) {
                        std::fprintf(stdout, "Loft invite: %s\n", code_.c_str());
                        std::fflush(stdout);
                    }
                    status();
                } else if (phase_ == Phase::Joining && reply["waiting"].asBool()) {
                    nextPoll_ = now + util::jitteredMs(1250ULL);
                } else if (phase_ == Phase::Joining) {
                    attempt_ = reply["attempt"].str();
                    guestSlot_ = static_cast<int>(reply["slot"].asInt(1));
                    if (guestSlot_ < 1 || guestSlot_ > kMaxVisitors) throw std::runtime_error("invalid room slot");
                    guest_.offerId = reply["offerId"].str();
                    passcode_.clear();
                    if (requestAction_ == "join_friend") {
                        code_ = reply["code"].str();
                        if (code_.empty()) throw std::runtime_error("friend room unavailable");
                    }
                    if (g_ui && g_ui->loftScreen()) {
                        auto name = reply["hostName"].str();
                        if (name.empty()) name = reply["room"]["gamertag"].str();
                        g_ui->loftScreen()->setLoftRoomConnecting(loftTrimCollapsed(name,kMaxPeerNameBytes));
                        g_ui->invalidate();
                    }
                    packets_ = std::make_shared<GuestPackets>();
                    stream::LoftPeerCallbacks callbacks;
                    callbacks.input = [inbox=guest_.inbox](const uint8_t* d, size_t n) {
                        if (receiveRoomPacket(*inbox, d, n, true)) return;
                        if (n == 1 && d[0] == 3) {
                            hostGameEnded.store(true);
                        } else if (n > 1 && n <= kMaxTvStateBytes && d[0] == 'T') {
                            std::lock_guard lock(inbox->mutex);
                            inbox->tvState.assign(reinterpret_cast<const char*>(d + 1), n - 1);
                        } else {
                            receivePeerPresence(*inbox, d, n);
                        }
                    };
                    callbacks.video = [packets = packets_](const uint8_t* d, size_t n, uint32_t) { packets->push(true, d, n); };
                    callbacks.audio = [packets = packets_](const uint8_t* d, size_t n, uint32_t) { packets->push(false, d, n); };
                    peer_ = std::make_shared<stream::LoftPeer>(false, std::move(callbacks));
                    guest_.peer = peer_;
                    roomSnapshot_ = reply["room"];
                    if (!roomSnapshot_["placements"].isArray()) throw std::runtime_error("host room unavailable");
                    peer_->acceptOffer(reply["offer"].str());
                    phase_ = Phase::Answer;
                } else if (phase_ == Phase::SendingAnswer) {
                    // An accepted SDP answer does not mean the data channel opened.
                    phase_ = Phase::Waiting;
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
        if (peer_ && peer_->failed()) { failed(Failure::Negotiation); return; }
        if (phase_ != Phase::Connected && now >= deadline_) {
            failed(hosting_ && phase_ == Phase::Waiting ? Failure::Expired : Failure::Timeout);
            return;
        }
        if (phase_ == Phase::Joining && !request_.joinable() && now >= nextPoll_)
            request(targetFriend_.empty() ? "join" : "join_friend");
        if (phase_ == Phase::Offer || phase_ == Phase::Answer) {
            const auto sdp = (hosting_ ? offer_->peer : peer_)->localDescription();
            if (!sdp.empty()) {
                request(hosting_ ? "create" : "answer", sdp);
                phase_ = hosting_ ? Phase::Creating : Phase::SendingAnswer;
            }
        }
        if (hosting_ && (phase_ == Phase::Waiting || phase_ == Phase::Connected)) {
            tickVisitors(now);
        } else if (phase_ == Phase::Waiting && peer_->connected()) {
            phase_ = Phase::Connected;
            report("connected");
            status();
            if (g_ui) {
                if (auto* loft = g_ui->loftScreen()) {
                    loft->setLoftGuestRoom(roomSnapshot_);
                    loft->setLocalRoomRole(guestSlot_);
                    loft->setRoomOfferId(guestSlot_,std::atoi(guest_.offerId.c_str()));
                }
            }
        }
        if (phase_ == Phase::Connected && now >= nextPresence_ && g_ui &&
            (g_ui->screen() == ui::Screen::Loft || (hosting_ && g_ui->isLoftTvActive()))) {
            nextPresence_ = now + 50;
            exchangeState(now);
        }
        if (!hosting_ && phase_ == Phase::Connected) {
            if (hostGameEnded.exchange(false) || (guestLiveUntil_ && now >= guestLiveUntil_)) {
                guestLiveUntil_ = 0;
                nextPreview_ = 0;
                playback_.reset();
                previewDecoder_.reset();
                guestTvOpen.store(false);
                if (g_ui) {
                    if (auto* loft = g_ui->loftScreen()) loft->endGuestBroadcast();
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
                for (const auto& link : visitors_) {
                    if (link && link->connected) {
                        try { link->peer->sendInput(&stopped, 1); } catch (...) {}
                    }
                }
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
                        [](const uint8_t* data, size_t size, uint32_t ts) {
                            if (const auto peers = std::atomic_load(&mediaViewers); peers && guestWatching()) {
                                for (const auto& live : *peers) {
                                    try { live->sendVideo(data, size, ts); } catch (...) {}
                                }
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
    } catch (const std::exception&) {
        failed(peer_ ? Failure::Negotiation : Failure::Signaling);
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
        status(loft::loftText("A TV do Loft está indisponível."));
        return true;
    }
    if (video.empty()) platform::sleepMs(4);
    return true;
}

} // namespace

struct KartOnlineP2pSession {
    struct HostLink {
        std::string xuid;
        int seat = -1;
        std::shared_ptr<stream::LoftPeer> peer;
        bool offerSent = false;
        bool answerApplied = false;
    };
    std::mutex mutex;
    std::atomic<bool> active{false};
    bool isHost = false;
    int mySeat = 0;
    std::string matchId;
    uint64_t gen = 0;
    uint64_t lastTickMs = 0;
    uint64_t lastSyncMs = 0;
    uint64_t lastSignalMs = 0;
    uint64_t startedAtMs = 0;
    uint64_t nextSignalMs = 0;
    int signalPollCount = 0;
    int signalErrorStreak = 0;
    bool signalTimedOut = false;
    int64_t hostRev = 0;
    loft::kart::KartEngine hostEngine;
    std::array<loft::kart::KartInput, loft::kart::kMaxRacers> hostInputs{};
    std::vector<HostLink> hostLinks;
    std::shared_ptr<stream::LoftPeer> guestPeer;
    bool offerApplied = false;
    bool answerSent = false;
    bool signalInFlight = false;
    std::string pendingSnapshotJson;
    bool hasPendingSnapshot = false;
    std::array<std::optional<loft::kart::KartInput>, loft::kart::kMaxRacers> rxInputs{};
    loft::kart::KartInput localGuestInput{};

    void stop() {
        std::vector<HostLink> localLinks;
        std::shared_ptr<stream::LoftPeer> localGuest;
        {
            std::lock_guard<std::mutex> lock(mutex);
            active.store(false, std::memory_order_release);
            ++gen;
            localLinks = std::move(hostLinks);
            hostLinks.clear();
            localGuest = std::move(guestPeer);
            pendingSnapshotJson.clear();
            hasPendingSnapshot = false;
            signalInFlight = false;
            offerApplied = false;
            answerSent = false;
            startedAtMs = 0;
            nextSignalMs = 0;
            signalPollCount = 0;
            signalErrorStreak = 0;
            signalTimedOut = false;
            rxInputs.fill(std::nullopt);
            hostInputs.fill(loft::kart::KartInput{});
        }
        // Destroy peers outside mutex to avoid ABBA deadlock against libdatachannel input callbacks.
        localLinks.clear();
        localGuest.reset();
    }
};

KartOnlineP2pSession g_kartP2p;

void sendKartSignalAsync(loft::LoftScreen* loft, json::Value payload, std::function<void(json::Value)> onReply) {
    if (!loft || (!loft->kartSettlementWriter && !loft->onlineWriter)) {
        if (onReply) onReply({});
        return;
    }
    auto writer = loft->kartSettlementWriter ? loft->kartSettlementWriter : loft->onlineWriter;
    auto req = json::Value::object();
    req.set("kartOnline", std::move(payload));
    try {
        std::thread([writer = std::move(writer), req = std::move(req), cb = std::move(onReply)]() mutable {
            json::Value reply;
            try { reply = writer(std::move(req)); } catch (...) {}
            if (cb) cb(std::move(reply));
        }).detach();
    } catch (...) {
        if (onReply) onReply({});
    }
}

void bindAndTickKartOnlineP2p(loft::LoftScreen* loft, uint64_t nowMs) {
    if (!loft) {
        if (g_kartP2p.active) g_kartP2p.stop();
        return;
    }
    if (!loft->kartOnlineP2pStart) {
        loft->kartOnlineP2pStart = [loft](const std::string& matchId, bool isHost, int mySeat,
                                          const std::vector<std::pair<std::string, std::string>>& racers,
                                          const loft::kart::KartRaceConfig& cfg) {
            g_kartP2p.stop();
            std::lock_guard<std::mutex> lock(g_kartP2p.mutex);
            g_kartP2p.active = true;
            g_kartP2p.isHost = isHost;
            g_kartP2p.mySeat = mySeat;
            g_kartP2p.matchId = matchId;
            g_kartP2p.lastTickMs = platform::nowMs();
            g_kartP2p.startedAtMs = g_kartP2p.lastTickMs;
            g_kartP2p.lastSyncMs = 0;
            g_kartP2p.lastSignalMs = 0;
            g_kartP2p.nextSignalMs = 0;
            g_kartP2p.signalPollCount = 0;
            g_kartP2p.signalErrorStreak = 0;
            g_kartP2p.signalTimedOut = false;
            g_kartP2p.hostRev = 0;
            const uint64_t gen = g_kartP2p.gen;
            if (isHost) {
                g_kartP2p.hostEngine.startNewRace(cfg);
                for (size_t i = 0; i < racers.size() && i < static_cast<size_t>(loft::kart::kMaxRacers); ++i) {
                    const int seat = static_cast<int>(i);
                    if (seat == mySeat) continue;
                    KartOnlineP2pSession::HostLink link;
                    link.xuid = racers[i].first;
                    link.seat = seat;
                    stream::LoftPeerCallbacks cbs;
                    cbs.input = [gen, seat](const uint8_t* data, size_t size) {
                        if (!data || !size || size > 1024) return;
                        auto parsed = json::parse(std::string_view(reinterpret_cast<const char*>(data), size));
                        if (!parsed || !parsed->isObject()) return;
                        loft::kart::KartInput in;
                        in.steer = std::clamp(static_cast<float>((*parsed)["st"].asInt(0)) * 0.01f, -1.0f, 1.0f);
                        const int fl = static_cast<int>((*parsed)["fl"].asInt(0));
                        in.accelerate = (fl & 1) != 0;
                        in.brakeOrReverse = (fl & 2) != 0;
                        in.drift = (fl & 4) != 0;
                        in.useItem = (fl & 8) != 0;
                        std::lock_guard<std::mutex> lk(g_kartP2p.mutex);
                        if (g_kartP2p.active && g_kartP2p.gen == gen && seat >= 0 && seat < loft::kart::kMaxRacers) {
                            g_kartP2p.rxInputs[static_cast<size_t>(seat)] = in;
                        }
                    };
                    link.peer = std::make_shared<stream::LoftPeer>(true, std::move(cbs));
                    link.peer->startOffer();
                    g_kartP2p.hostLinks.push_back(std::move(link));
                }
            } else {
                stream::LoftPeerCallbacks cbs;
                cbs.input = [gen](const uint8_t* data, size_t size) {
                    if (!data || !size || size > 32768) return;
                    std::lock_guard<std::mutex> lk(g_kartP2p.mutex);
                    if (g_kartP2p.active && g_kartP2p.gen == gen) {
                        g_kartP2p.pendingSnapshotJson.assign(reinterpret_cast<const char*>(data), size);
                        g_kartP2p.hasPendingSnapshot = true;
                    }
                };
                g_kartP2p.guestPeer = std::make_shared<stream::LoftPeer>(false, std::move(cbs));
            }
            (void)loft;
        };
        loft->kartOnlineP2pInput = [](const loft::kart::KartInput& in) {
            std::lock_guard<std::mutex> lock(g_kartP2p.mutex);
            if (!g_kartP2p.active.load(std::memory_order_acquire)) return;
            if (g_kartP2p.isHost) {
                if (g_kartP2p.mySeat >= 0 && g_kartP2p.mySeat < loft::kart::kMaxRacers) {
                    g_kartP2p.hostInputs[static_cast<size_t>(g_kartP2p.mySeat)] = in;
                }
            } else {
                g_kartP2p.localGuestInput = in;
            }
        };
        loft->kartOnlineP2pStop = []() {
            g_kartP2p.stop();
        };
    }

    if (!g_kartP2p.active.load(std::memory_order_acquire)) return;
    if (loft->mode() != loft::LoftScreen::Mode::KartGame) {
        g_kartP2p.stop();
        return;
    }

    std::string snapToApply;
    int seatForSnap = 0;
    std::string matchId;
    uint64_t gen = 0;
    bool isHost = false;
    bool needSignalPoll = false;
    std::vector<std::pair<std::string, std::string>> offersToSend;
    std::string answerToSend;
    std::vector<std::shared_ptr<stream::LoftPeer>> sendTargets;
    std::string broadcastJson;
    std::shared_ptr<stream::LoftPeer> guestSendPeer;
    std::string guestInputJson;

    {
        std::lock_guard<std::mutex> lock(g_kartP2p.mutex);
        if (!g_kartP2p.active.load(std::memory_order_acquire)) return;
        isHost = g_kartP2p.isHost;
        matchId = g_kartP2p.matchId;
        gen = g_kartP2p.gen;
        seatForSnap = g_kartP2p.mySeat;

        if (isHost) {
            const float dt = g_kartP2p.lastTickMs > 0
                                 ? std::min(0.05f, static_cast<float>(nowMs - g_kartP2p.lastTickMs) * 0.001f)
                                 : 0.016f;
            g_kartP2p.lastTickMs = nowMs;
            for (int s = 0; s < loft::kart::kMaxRacers; ++s) {
                if (g_kartP2p.rxInputs[static_cast<size_t>(s)]) {
                    g_kartP2p.hostInputs[static_cast<size_t>(s)] = *g_kartP2p.rxInputs[static_cast<size_t>(s)];
                    g_kartP2p.rxInputs[static_cast<size_t>(s)].reset();
                }
            }
            if (!g_kartP2p.hostEngine.isFinished()) {
                g_kartP2p.hostEngine.step(dt, g_kartP2p.hostInputs);
            }
            if (nowMs - g_kartP2p.lastSyncMs >= 50) {
                g_kartP2p.lastSyncMs = nowMs;
                broadcastJson = loft::kart::KartRoom::project(g_kartP2p.hostEngine, ++g_kartP2p.hostRev, -1).dump();
                snapToApply = broadcastJson;
                for (auto& lk : g_kartP2p.hostLinks) {
                    if (lk.peer && lk.peer->connected()) sendTargets.push_back(lk.peer);
                }
            }
            for (auto& lk : g_kartP2p.hostLinks) {
                if (!lk.offerSent && lk.peer) {
                    const auto sdp = lk.peer->localDescription();
                    if (!sdp.empty()) {
                        lk.offerSent = true;
                        offersToSend.emplace_back(lk.xuid, sdp);
                    }
                }
                if (!lk.answerApplied) needSignalPoll = true;
            }
        } else {
            if (g_kartP2p.hasPendingSnapshot) {
                snapToApply = std::move(g_kartP2p.pendingSnapshotJson);
                g_kartP2p.hasPendingSnapshot = false;
            }
            if (g_kartP2p.guestPeer && g_kartP2p.offerApplied && !g_kartP2p.answerSent) {
                const auto sdp = g_kartP2p.guestPeer->localDescription();
                if (!sdp.empty()) {
                    g_kartP2p.answerSent = true;
                    answerToSend = sdp;
                }
            }
            if (!g_kartP2p.offerApplied) needSignalPoll = true;
            if (g_kartP2p.guestPeer && g_kartP2p.guestPeer->connected() && nowMs - g_kartP2p.lastSyncMs >= 50) {
                g_kartP2p.lastSyncMs = nowMs;
                auto inObj = json::Value::object();
                const auto& in = g_kartP2p.localGuestInput;
                inObj.set("st", static_cast<int>(std::lround(std::clamp(in.steer, -1.0f, 1.0f) * 100.0f)));
                const int fl = (in.accelerate ? 1 : 0) | (in.brakeOrReverse ? 2 : 0) |
                               (in.drift ? 4 : 0) | (in.useItem ? 8 : 0);
                inObj.set("fl", fl);
                guestInputJson = inObj.dump();
                guestSendPeer = g_kartP2p.guestPeer;
            }
        }

        bool logSignalTimeout = false;
        if (needSignalPoll && !g_kartP2p.signalTimedOut) {
            if (util::kartP2pSignalExpired(g_kartP2p.startedAtMs, nowMs)) {
                g_kartP2p.signalTimedOut = true;
                needSignalPoll = false;
                logSignalTimeout = true;
            } else if (!g_kartP2p.signalInFlight && nowMs >= g_kartP2p.nextSignalMs) {
                g_kartP2p.lastSignalMs = nowMs;
                const uint64_t intervalMs = util::kartP2pSignalIntervalMs(g_kartP2p.signalPollCount++);
                g_kartP2p.nextSignalMs = nowMs + util::jitteredMs(intervalMs);
                g_kartP2p.signalInFlight = true;
            } else {
                needSignalPoll = false;
            }
        } else {
            needSignalPoll = false;
        }
        if (logSignalTimeout) {
            XC_LOGW("kart p2p: signaling deadline reached (%llu ms); stopping rtc_poll",
                    static_cast<unsigned long long>(util::kKartP2pSignalDeadlineMs));
        }
    }

    // Out-of-lock network sends & UI snapshot apply
    for (const auto& [toXuid, sdp] : offersToSend) {
        auto req = json::Value::object();
        req.set("op", "rtc_offer");
        req.set("matchId", matchId);
        req.set("toXuid", toXuid);
        req.set("sdp", sdp);
        sendKartSignalAsync(loft, std::move(req), nullptr);
    }
    if (!answerToSend.empty()) {
        auto req = json::Value::object();
        req.set("op", "rtc_answer");
        req.set("matchId", matchId);
        req.set("sdp", answerToSend);
        sendKartSignalAsync(loft, std::move(req), nullptr);
    }
    if (needSignalPoll) {
        auto req = json::Value::object();
        req.set("op", "rtc_poll");
        req.set("matchId", matchId);
        sendKartSignalAsync(loft, std::move(req), [gen](json::Value reply) {
            struct PendingAnswer {
                std::string xuid;
                std::shared_ptr<stream::LoftPeer> peer;
                std::string sdp;
            };
            std::vector<PendingAnswer> answers;
            std::shared_ptr<stream::LoftPeer> guestOfferPeer;
            std::string guestOfferSdp;
            {
                std::lock_guard<std::mutex> lk(g_kartP2p.mutex);
                if (!g_kartP2p.active.load(std::memory_order_acquire) || g_kartP2p.gen != gen) return;
                g_kartP2p.signalInFlight = false;
                if (reply.isNull() || reply.has("error")) {
                    g_kartP2p.signalErrorStreak = std::min(g_kartP2p.signalErrorStreak + 1, 5);
                    const int http = static_cast<int>(reply["httpStatus"].asInt(0));
                    const int retryAfter = static_cast<int>(reply["retryAfterSec"].asInt(0));
                    const uint64_t backoffMs = util::errorBackoffMs(
                        g_kartP2p.signalErrorStreak, 1000ULL, 15000ULL, http, retryAfter);
                    const uint64_t retryAt = platform::nowMs() + util::jitteredMs(backoffMs);
                    g_kartP2p.nextSignalMs = std::max(g_kartP2p.nextSignalMs, retryAt);
                } else {
                    g_kartP2p.signalErrorStreak = 0;
                }
                if (g_kartP2p.isHost) {
                    if (reply["rtcAnswers"].isObject()) {
                        for (const auto& link : g_kartP2p.hostLinks) {
                            if (link.answerApplied || !link.peer) continue;
                            const auto& ans = reply["rtcAnswers"][link.xuid];
                            if (ans.isObject() && ans["sdp"].isString()) {
                                answers.push_back({link.xuid, link.peer, ans["sdp"].str()});
                            }
                        }
                    }
                } else if (!g_kartP2p.offerApplied && g_kartP2p.guestPeer) {
                    const auto& off = reply["rtcOffer"];
                    if (off.isObject() && off["sdp"].isString()) {
                        guestOfferPeer = g_kartP2p.guestPeer;
                        guestOfferSdp = off["sdp"].str();
                    }
                }
            }
            // Invoke libdatachannel outside mutex to avoid ABBA deadlocks with callbacks.
            std::vector<std::string> appliedXuids;
            for (auto& a : answers) {
                try {
                    a.peer->acceptAnswer(a.sdp);
                    appliedXuids.push_back(std::move(a.xuid));
                } catch (...) {}
            }
            bool appliedOffer = false;
            if (guestOfferPeer && !guestOfferSdp.empty()) {
                try {
                    guestOfferPeer->acceptOffer(guestOfferSdp);
                    appliedOffer = true;
                } catch (...) {}
            }
            if (!appliedXuids.empty() || appliedOffer) {
                std::lock_guard<std::mutex> lk(g_kartP2p.mutex);
                if (!g_kartP2p.active.load(std::memory_order_acquire) || g_kartP2p.gen != gen) return;
                for (const auto& xuid : appliedXuids) {
                    for (auto& link : g_kartP2p.hostLinks) {
                        if (link.xuid == xuid) {
                            link.answerApplied = true;
                            break;
                        }
                    }
                }
                if (appliedOffer) g_kartP2p.offerApplied = true;
            }
        });
    }
    if (!broadcastJson.empty()) {
        const auto* bytes = reinterpret_cast<const uint8_t*>(broadcastJson.data());
        for (const auto& peer : sendTargets) {
            try { peer->sendInput(bytes, broadcastJson.size()); } catch (...) {}
        }
    }
    if (guestSendPeer && !guestInputJson.empty()) {
        try {
            guestSendPeer->sendInput(reinterpret_cast<const uint8_t*>(guestInputJson.data()), guestInputJson.size());
        } catch (...) {}
    }
    if (!snapToApply.empty()) {
        auto parsed = json::parse(snapToApply);
        if (parsed && parsed->isObject()) {
            loft->applyKartOnlineSnapshot(*parsed, seatForSnap);
        }
    }
}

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
        int errorStreak = 0;
        int listenErrorStreak = 0;
        std::set<std::string> seenPendingRequests;
        std::set<std::string> seenInvites;
    };
    struct FriendActionItem {
        std::string action;
        std::string account;
        std::string friendXuid;
        std::string friendName;
        json::Value payload;
    };
    struct FriendActionRunner {
        std::mutex mutex;
        std::deque<FriendActionItem> queue;
        platform::Thread worker;
        std::atomic<bool> ready{false};
        FriendActionItem current;
        json::Value reply;
        std::string pendingInviteXuid;
        std::string pendingInviteName;
        std::string pendingInviteAccount;
    };
    // Signaling workers may still be in a bounded request when the application stops.
    static auto& friends = *new FriendRequests;
    static auto& friendActions = *new FriendActionRunner;
    auto& rtc = room();
    auto* loft = g_ui && (g_ui->screen() == ui::Screen::Loft || g_ui->isLoftTvActive())
        ? g_ui->loftScreen() : nullptr;
    auto enqueueFriendAction = [&](std::string action, json::Value payload,
                                   std::string friendXuid = {}, std::string friendName = {}) {
        const std::string acc = activeLoftAccountId();
        if (acc.empty()) return;
        payload.set("action", action);
        std::lock_guard<std::mutex> lock(friendActions.mutex);
        friendActions.queue.push_back({std::move(action), acc, std::move(friendXuid),
                                       std::move(friendName), std::move(payload)});
    };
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
        loft->onInviteLoftFriend = [&rtc, enqueueFriendAction](std::string friendXuid, std::string friendName) {
            if (rtc.activeOpenRoom()) {
                json::Value payload = json::Value::object();
                payload.set("friend", friendXuid);
                enqueueFriendAction("invite_friend", std::move(payload), std::move(friendXuid), std::move(friendName));
            } else {
                friendActions.pendingInviteXuid = std::move(friendXuid);
                friendActions.pendingInviteName = std::move(friendName);
                friendActions.pendingInviteAccount = activeLoftAccountId();
                passcode.clear();
                command = Command::Create;
            }
        };
        loft->onSearchLoftPlayers = [enqueueFriendAction](std::string query) {
            json::Value payload = json::Value::object();
            payload.set("query", std::move(query));
            enqueueFriendAction("search_players", std::move(payload));
        };
        loft->onAddLoftFriend = [enqueueFriendAction](std::string targetXuid) {
            json::Value payload = json::Value::object();
            payload.set("friend", targetXuid);
            enqueueFriendAction("add_friend", std::move(payload), std::move(targetXuid));
        };
        loft->onRespondLoftFriend = [enqueueFriendAction](std::string fromXuid, bool accept) {
            json::Value payload = json::Value::object();
            payload.set("friend", fromXuid);
            payload.set("accept", accept);
            enqueueFriendAction("respond_friend", std::move(payload), std::move(fromXuid));
        };
        loft->onAllowLoftFriendsChanged = [](bool allow) {
            friends.requested = allow;
            friends.retryAt = 0;
        };
    }
    const auto now = platform::nowMs();
    const std::string xuid = activeLoftAccountId();
    const bool xboxFriends = !xuid.empty() && xuid.rfind("gfn-", 0) != 0;
    if (xuid != friends.account && !friends.worker.joinable()) {
        if (!friends.account.empty()) rtc.close();
        friends.account = xuid;
        friends.allowed.reset();
        friends.requested.reset();
        friends.refresh = true;
        friends.retryAt = friends.listenAt = 0;
        friends.errorStreak = 0;
        friends.listenErrorStreak = 0;
        friends.seenPendingRequests.clear();
        friends.seenInvites.clear();
        friendActions.pendingInviteXuid.clear();
        friendActions.pendingInviteName.clear();
        friendActions.pendingInviteAccount.clear();
        if (loft) {
            loft->setAllowLoftFriends(false);
            loft->setLoftFriends({});
        }
    }
    if (friendActions.worker.joinable() && friendActions.ready.load(std::memory_order_acquire)) {
        friendActions.worker.join();
        const auto doneItem = std::move(friendActions.current);
        auto reply = std::move(friendActions.reply);
        friendActions.reply = {};
        if (loft && doneItem.account == xuid) {
            const bool ok = reply["ok"].asBool();
            if (doneItem.action == "search_players") {
                if (ok) {
                    std::vector<loft::LoftPlayerSearchResult> results;
                    for (const auto& row : reply["players"].items()) {
                        loft::LoftPlayerSearchResult r;
                        r.xuid = row["xuid"].str();
                        r.name = row["name"].str();
                        if (r.xuid.empty() || r.name.empty()) continue;
                        r.avatar = readPeerAppearance(row["avatar"]);
                        r.online = row["online"].asBool();
                        r.lastSeenSec = row["lastSeenSec"].asInt(0);
                        r.relation = row["relation"].str("none");
                        results.push_back(std::move(r));
                    }
                    loft->setLoftPlayerSearchResults(std::move(results));
                } else {
                    loft->setLoftPlayerSearchResults({}, loft::loftText("Não foi possível buscar jogadores agora."));
                }
            } else if (doneItem.action == "add_friend") {
                if (ok) {
                    const std::string st = reply["status"].str();
                    loft->notifyLoftFriendActionResult(true, st == "accepted"
                        ? loft::loftText("Agora vocês são amigos!")
                        : loft::loftText("Pedido de amizade enviado!"));
                    friends.refresh = true;
                    friends.retryAt = 0;
                } else {
                    loft->notifyLoftFriendActionResult(false, loft::loftText("Não foi possível enviar o pedido."));
                }
            } else if (doneItem.action == "respond_friend") {
                if (ok) {
                    const bool accepted = reply["accepted"].asBool();
                    loft->notifyLoftFriendActionResult(true, accepted
                        ? loft::loftText("Pedido de amizade aceito!")
                        : loft::loftText("Pedido de amizade rejeitado."));
                    friends.refresh = true;
                    friends.retryAt = 0;
                } else {
                    loft->notifyLoftFriendActionResult(false, loft::loftText("Não foi possível responder ao pedido."));
                }
            } else if (doneItem.action == "invite_friend") {
                if (ok) {
                    const std::string target = doneItem.friendName.empty() ? std::string("amigo") : doneItem.friendName;
                    loft->notifyLoftFriendActionResult(true, loft::loftFormatText("Convite enviado para %1!", target));
                } else {
                    loft->notifyLoftFriendActionResult(false, loft::loftText("Não foi possível enviar o convite."));
                }
            }
        }
    }
    if (!friendActions.worker.joinable() && !xuid.empty() && loftRtcAccountReady()) {
        bool have = false;
        {
            std::lock_guard<std::mutex> lock(friendActions.mutex);
            if (!friendActions.queue.empty()) {
                friendActions.current = std::move(friendActions.queue.front());
                friendActions.queue.pop_front();
                have = true;
            }
        }
        if (have) {
            auto payload = friendActions.current.payload;
            friendActions.ready.store(false, std::memory_order_relaxed);
            platform::startThread(friendActions.worker, [payload = std::move(payload)] {
                friendActions.reply = requestLoftRtc(payload);
                friendActions.ready.store(true, std::memory_order_release);
            });
        }
    }
    if (!friendActions.pendingInviteXuid.empty() && friendActions.pendingInviteAccount == xuid && rtc.activeOpenRoom()) {
        json::Value payload = json::Value::object();
        payload.set("friend", friendActions.pendingInviteXuid);
        enqueueFriendAction("invite_friend", std::move(payload),
                            std::exchange(friendActions.pendingInviteXuid, {}),
                            std::exchange(friendActions.pendingInviteName, {}));
        friendActions.pendingInviteAccount.clear();
    }
    if (friends.worker.joinable() && friends.ready.load(std::memory_order_acquire)) {
        friends.worker.join();
        if (friends.account == xuid && loft && friends.reply["ok"].asBool()) {
            friends.errorStreak = 0;
            if (friends.action == "visit_preference") {
                friends.allowed = friends.reply["allow"].asBool();
                if (!friends.requested) loft->setAllowLoftFriends(*friends.allowed);
            } else {
                std::vector<loft::LoftFriendVisit> rows;
                for (const auto& row : friends.reply["friends"].items()) {
                    const auto friendXuid = row["xuid"].str();
                    if (friendXuid.empty() || row["gamertag"].asString().empty()) continue;
                    loft::LoftFriendVisit item;
                    item.xuid = friendXuid;
                    item.gamertag = row["gamertag"].str();
                    item.avatar = readPeerAppearance(row["avatar"]);
                    item.online = row["online"].asBool();
                    item.joinable = row["joinable"].asBool();
                    item.lastSeenSec = row["lastSeenSec"].asInt(0);
                    item.pendingIncoming = row["pendingIncoming"].asBool();
                    item.invitedYou = row["invitedYou"].asBool();
                    item.inRoom = row["inRoom"].asBool();
                    if (item.pendingIncoming && friends.seenPendingRequests.insert(item.xuid).second) {
                        loft->notifyLoftFriendActionResult(true,
                            loft::loftFormatText("Novo pedido de amizade de %1!", item.gamertag));
                    }
                    if (item.invitedYou && friends.seenInvites.insert(item.xuid).second) {
                        loft->notifyLoftFriendActionResult(true,
                            loft::loftFormatText("%1 convidou você para o Loft!", item.gamertag));
                    } else if (!item.invitedYou) {
                        friends.seenInvites.erase(item.xuid);
                    }
                    rows.push_back(std::move(item));
                }
                loft->setLoftFriends(std::move(rows));
            }
        } else {
            if (friends.account == xuid) {
                friends.errorStreak = std::min(friends.errorStreak + 1, 5);
                const int http = static_cast<int>(friends.reply["httpStatus"].asInt(0));
                const int retryAfter = static_cast<int>(friends.reply["retryAfterSec"].asInt(0));
                const uint64_t backoffMs = util::errorBackoffMs(
                    friends.errorStreak, 5000ULL, 120000ULL, http, retryAfter);
                friends.retryAt = std::max(friends.retryAt, now + util::jitteredMs(backoffMs));
            }
            if (loft && friends.action == "visit_preference" && !friends.requested) {
                loft->setAllowLoftFriends(friends.allowed.value_or(false));
            }
        }
        friends.reply = {};
    }
    if (loft && !friends.worker.joinable() && now >= friends.retryAt && !xuid.empty() && loftRtcAccountReady()) {
        json::Value payload = json::Value::object();
        std::string action;
        if (xboxFriends && (friends.requested.has_value() || !friends.allowed.has_value())) {
            action = "visit_preference";
            if (friends.requested) payload.set("allow", *std::exchange(friends.requested, std::nullopt));
        } else if (friends.refresh || (xboxFriends && friends.allowed.value_or(false)) ||
                   loft->mode() == loft::LoftScreen::Mode::Multiplayer) {
            action = "friends";
            friends.refresh = false;
        }
        if (!action.empty()) {
            friends.action = action;
            const uint64_t baseMs = action == "friends"
                ? (loft->mode() == loft::LoftScreen::Mode::Multiplayer ? 10000ULL : 30000ULL)
                : 5000ULL;
            friends.retryAt = now + util::jitteredMs(baseMs);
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
    if (rtc.hasActiveHostRoom()) {
        friends.listenErrorStreak = 0;
    }
    friends.listenAt = std::max(friends.listenAt, rtc.createRetryAfterUntil());
    if (loft && xboxFriends && rtc.idle() && command == Command::None && now >= friends.listenAt &&
        friends.requested.value_or(friends.allowed.value_or(false)) && loftRtcAccountReady()) {
        friends.listenErrorStreak = std::min(friends.listenErrorStreak + 1, 4);
        const uint64_t listenBackoffMs = util::errorBackoffMs(friends.listenErrorStreak, 5000ULL, 60000ULL, 0, 0);
        friends.listenAt = now + util::jitteredMs(listenBackoffMs);
        rtc.create({}, true);
    }
    rtc.tick();
    bindAndTickKartOnlineP2p(loft, now);
}

bool drawLoftRtcGuest(const ui::Fonts& fonts) { return room().drawGuest(fonts); }

bool isLoftRtcGuestWatching() { return guestTvOpen.load(); }

bool isLoftRtcHostActive() {
    const auto viewers = std::atomic_load(&mediaViewers);
    return viewers && !viewers->empty();
}

bool requestLoftRtcGuestBack() {
    if (!guestTvOpen.load()) return false;
    guestBackRequested.store(true);
    return true;
}

void shareLoftVideo(const uint8_t* data, std::size_t size, uint32_t timestamp) {
    if (size) lastHostFrameMs.store(platform::nowMs());
#if defined(__linux__) && !defined(__ANDROID__)
    if (auto encoder = std::atomic_load(&guestEncoder); encoder && guestWatching()) {
        if (!encoder->push(data, size, timestamp)) keyframeRequested.store(true);
    }
#else
    if (const auto peers = std::atomic_load(&mediaViewers); peers && guestWatching()) {
        for (const auto& host : *peers) {
            try { host->sendVideo(data, size, timestamp); } catch (...) {}
        }
    }
#endif
}

void shareLoftAudio(const uint8_t* data, std::size_t size, uint32_t timestamp) {
    if (const auto peers = std::atomic_load(&mediaViewers); peers && guestWatching()) {
        for (const auto& host : *peers) {
            try { host->sendAudio(data, size, timestamp); } catch (...) {}
        }
    }
}

void endLoftHostStream() {
    lastHostFrameMs.store(0);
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

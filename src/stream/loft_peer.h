// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>

namespace xc::stream {

struct VideoReceiveStats;

struct LoftPeerCallbacks {
    std::function<void(const uint8_t*, size_t, uint32_t)> video;
    std::function<void(const uint8_t*, size_t, uint32_t)> audio;
    std::function<void(const uint8_t*, size_t)> input;
    std::function<void()> requestKeyframe;
};

// The caller exchanges SDP using its authenticated signaling service. Media is
// H.264 Annex B (90 kHz RTP clock) and Opus (48 kHz). Input snapshots are opaque
// here; the host owns the player-slot assignment.
class LoftPeer {
public:
    LoftPeer(bool host, LoftPeerCallbacks callbacks, std::string stunUrl = "stun:stun.l.google.com:19302");
    ~LoftPeer();
    LoftPeer(const LoftPeer&) = delete;
    LoftPeer& operator=(const LoftPeer&) = delete;

    void startOffer();
    void acceptOffer(std::string sdp);
    void acceptAnswer(std::string sdp);
    std::string localDescription() const;

    bool connected() const;
    bool failed() const;
    const VideoReceiveStats& videoReceiveStats() const;
    void sendVideo(const uint8_t* data, size_t size, uint32_t rtpTimestamp);
    void sendAudio(const uint8_t* data, size_t size, uint32_t rtpTimestamp);
    void sendInput(const uint8_t* data, size_t size);
    void requestVideoKeyframe();

private:
    struct State;
    std::shared_ptr<State> state_;
};

} // namespace xc::stream

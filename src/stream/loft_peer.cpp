// SPDX-License-Identifier: GPL-3.0-or-later
#include "stream/loft_peer.h"

#include "stream/h264_receiver.h"

#include <rtc/rtc.hpp>
#include <rtc/plihandler.hpp>

#include <atomic>
#include <mutex>
#include <stdexcept>
#include <utility>

namespace xc::stream {
namespace {

constexpr char kInputChannel[] = "loft-p2";
// One 160x90 RGB565 preview plus its type byte. The application validates
// each message independently and retains at most one preview per source.
constexpr size_t kMaxInputSize = 32768;
constexpr size_t kMaxSdpSize = 32768;
constexpr uint32_t kVideoSsrc = 42;

rtc::Description parseDescription(const std::string& sdp, const char* type) {
    if (sdp.empty() || sdp.size() > kMaxSdpSize) {
        throw std::invalid_argument("Invalid Loft SDP size");
    }
    rtc::Description description(sdp, type);
    const auto candidates = description.candidates();
    if (candidates.empty()) throw std::invalid_argument("No direct ICE candidates");
    for (const auto& candidate : candidates) {
        if (candidate.type() == rtc::Candidate::Type::Relayed) {
            throw std::invalid_argument("Loft does not accept relayed ICE candidates");
        }
    }
    return description;
}

rtc::Configuration peerConfig(const std::string& stunUrl) {
    rtc::Configuration config;
    if (!stunUrl.empty()) {
        rtc::IceServer server(stunUrl);
        if (server.type != rtc::IceServer::Type::Stun) {
            throw std::invalid_argument("Loft requires a STUN server");
        }
        config.iceServers.push_back(std::move(server));
    }
    config.disableAutoNegotiation = true;
    config.maxMessageSize = kMaxInputSize;
    return config;
}

} // namespace

struct LoftPeer::State {
    State(bool host, LoftPeerCallbacks callbacks, const std::string& stunUrl)
        : host(host), callbacks(std::move(callbacks)), peer(peerConfig(stunUrl)) {}

    const bool host;
    const LoftPeerCallbacks callbacks;
    rtc::PeerConnection peer;
    std::atomic<bool> closing{false};
    std::atomic<bool> direct{false};
    std::atomic<bool> rejected{false};
    mutable std::mutex channelMutex;
    std::shared_ptr<rtc::DataChannel> inputChannel;
    std::shared_ptr<rtc::Track> videoTrack;
    std::shared_ptr<rtc::Track> audioTrack;
    const std::shared_ptr<VideoReceiveStats> videoStats = std::make_shared<VideoReceiveStats>();

    std::shared_ptr<rtc::DataChannel> input() const {
        std::lock_guard lock(channelMutex);
        return inputChannel;
    }

    void setInput(std::shared_ptr<rtc::DataChannel> channel) {
        std::lock_guard lock(channelMutex);
        if (!inputChannel) inputChannel = std::move(channel);
    }
};

LoftPeer::LoftPeer(bool host, LoftPeerCallbacks callbacks, std::string stunUrl)
    : state_(std::make_shared<State>(host, std::move(callbacks), stunUrl)) {
    const std::weak_ptr<State> weak = state_;
    state_->peer.onStateChange([weak](rtc::PeerConnection::State status) {
        if (const auto self = weak.lock()) {
            if (status != rtc::PeerConnection::State::Connected) {
                self->direct.store(false);
                return;
            }
            rtc::Candidate local, remote;
            const bool direct = self->peer.getSelectedCandidatePair(&local, &remote) &&
                local.type() != rtc::Candidate::Type::Relayed &&
                remote.type() != rtc::Candidate::Type::Relayed;
            self->direct.store(direct);
            if (!direct) self->rejected.store(true);
        }
    });
    if (!host) {
        state_->peer.onDataChannel([weak](std::shared_ptr<rtc::DataChannel> channel) {
            if (const auto self = weak.lock(); self && channel->label() == kInputChannel) {
                channel->onMessage([weak](rtc::binary data) {
                    if (const auto state = weak.lock(); state && state->direct && !state->closing &&
                        !data.empty() && data.size() <= kMaxInputSize && state->callbacks.input) {
                        state->callbacks.input(reinterpret_cast<const uint8_t*>(data.data()), data.size());
                    }
                }, [](std::string) {});
                self->setInput(std::move(channel));
            }
        });
        state_->peer.onTrack([weak](std::shared_ptr<rtc::Track> track) {
            const auto self = weak.lock();
            if (!self) return;
            const bool isVideo = track->mid() == "video";
            if (!isVideo && track->mid() != "audio") return;
            if (isVideo) {
                // Keep the statistics alive for as long as libdatachannel
                // may keep the receiver alive during track teardown.
                const auto stats = self->videoStats;
                auto receiver = std::shared_ptr<H264Receiver>(
                    new H264Receiver({}, *stats), [stats](H264Receiver* handler) { delete handler; });
                receiver->addToChain(std::make_shared<rtc::RtcpReceivingSession>());
                track->setMediaHandler(receiver);
            } else {
                track->setMediaHandler(std::make_shared<rtc::OpusRtpDepacketizer>());
            }
            track->onFrame([weak, isVideo](rtc::binary data, rtc::FrameInfo info) {
                if (const auto self = weak.lock(); self && self->direct && !self->closing) {
                    const auto& cb = isVideo ? self->callbacks.video : self->callbacks.audio;
                    if (cb) cb(reinterpret_cast<const uint8_t*>(data.data()), data.size(), info.timestamp);
                }
            });
            std::lock_guard lock(self->channelMutex);
            (isVideo ? self->videoTrack : self->audioTrack) = std::move(track);
        });
        return;
    }

    rtc::DataChannelInit inputOptions;
    inputOptions.reliability.maxRetransmits = 0;
    auto channel = state_->peer.createDataChannel(kInputChannel, inputOptions);
    channel->onMessage([weak](rtc::binary data) {
        if (const auto self = weak.lock(); self && self->direct && !self->closing &&
            !data.empty() && data.size() <= kMaxInputSize && self->callbacks.input) {
            self->callbacks.input(reinterpret_cast<const uint8_t*>(data.data()), data.size());
        }
    }, [](std::string) {});
    state_->setInput(std::move(channel));

    constexpr uint8_t videoPayload = 96;
    rtc::Description::Video video("video", rtc::Description::Direction::SendOnly);
    video.addH264Codec(videoPayload, "level-asymmetry-allowed=1;packetization-mode=1;profile-level-id=640033");
    video.addSSRC(kVideoSsrc, "loft-video");
    state_->videoTrack = state_->peer.addTrack(video);
    auto videoConfig = std::make_shared<rtc::RtpPacketizationConfig>(kVideoSsrc, "loft-video", videoPayload, 90000);
    auto videoPacketizer = std::make_shared<rtc::H264RtpPacketizer>(
        rtc::NalUnit::Separator::StartSequence, videoConfig);
    videoPacketizer->addToChain(std::make_shared<rtc::RtcpSrReporter>(videoConfig));
    videoPacketizer->addToChain(std::make_shared<rtc::RtcpNackResponder>());
    videoPacketizer->addToChain(std::make_shared<rtc::PliHandler>([weak] {
        if (const auto self = weak.lock(); self && self->callbacks.requestKeyframe && !self->closing) {
            self->callbacks.requestKeyframe();
        }
    }));
    state_->videoTrack->setMediaHandler(videoPacketizer);

    constexpr uint8_t audioPayload = 111;
    constexpr uint32_t audioSsrc = 43;
    rtc::Description::Audio audio("audio", rtc::Description::Direction::SendOnly);
    audio.addOpusCodec(audioPayload, "minptime=10;useinbandfec=1;stereo=1");
    audio.addSSRC(audioSsrc, "loft-audio");
    state_->audioTrack = state_->peer.addTrack(audio);
    auto audioConfig = std::make_shared<rtc::RtpPacketizationConfig>(audioSsrc, "loft-audio", audioPayload, 48000);
    auto audioPacketizer = std::make_shared<rtc::OpusRtpPacketizer>(audioConfig);
    audioPacketizer->addToChain(std::make_shared<rtc::RtcpSrReporter>(audioConfig));
    state_->audioTrack->setMediaHandler(audioPacketizer);
}

LoftPeer::~LoftPeer() {
    state_->closing.store(true);
    state_->peer.resetCallbacks();
    state_->peer.close();
}

void LoftPeer::startOffer() {
    if (!state_->host) throw std::logic_error("Only the host creates a Loft offer");
    state_->peer.setLocalDescription(rtc::Description::Type::Offer);
}

void LoftPeer::acceptOffer(std::string sdp) {
    if (state_->host) throw std::logic_error("Only the guest accepts a Loft offer");
    state_->peer.setRemoteDescription(parseDescription(sdp, "offer"));
    state_->peer.setLocalDescription(rtc::Description::Type::Answer);
}

void LoftPeer::acceptAnswer(std::string sdp) {
    if (!state_->host) throw std::logic_error("Only the host accepts a Loft answer");
    auto answer = parseDescription(sdp, "answer");
    // libdatachannel indexes incoming RTCP by the SSRCs in the remote
    // description. A recvonly answer declares no stream SSRC, so associate
    // our video SSRC with its MID locally for feedback demultiplexing.
    for (int index = 0; index < answer.mediaCount(); ++index) {
        const auto entry = answer.media(index);
        const auto media = std::get_if<rtc::Description::Media*>(&entry);
        if (media && (*media)->mid() == "video") (*media)->addSSRC(kVideoSsrc, "loft-video");
    }
    state_->peer.setRemoteDescription(std::move(answer));
}

std::string LoftPeer::localDescription() const {
    if (state_->peer.gatheringState() != rtc::PeerConnection::GatheringState::Complete) return {};
    const auto description = state_->peer.localDescription();
    return description ? std::string(*description) : std::string{};
}

bool LoftPeer::connected() const {
    const auto channel = state_->input();
    return state_->direct && !state_->closing && channel && channel->isOpen();
}

bool LoftPeer::failed() const {
    const auto status = state_->peer.state();
    return state_->rejected || status == rtc::PeerConnection::State::Failed ||
        status == rtc::PeerConnection::State::Closed || status == rtc::PeerConnection::State::Disconnected;
}

const VideoReceiveStats& LoftPeer::videoReceiveStats() const {
    return *state_->videoStats;
}

void LoftPeer::sendVideo(const uint8_t* data, size_t size, uint32_t timestamp) {
    if (state_->host && state_->direct && size && state_->videoTrack->isOpen()) {
        state_->videoTrack->sendFrame(reinterpret_cast<const rtc::byte*>(data), size, rtc::FrameInfo(timestamp));
    }
}

void LoftPeer::sendAudio(const uint8_t* data, size_t size, uint32_t timestamp) {
    if (state_->host && state_->direct && size && state_->audioTrack->isOpen()) {
        state_->audioTrack->sendFrame(reinterpret_cast<const rtc::byte*>(data), size, rtc::FrameInfo(timestamp));
    }
}

void LoftPeer::sendInput(const uint8_t* data, size_t size) {
    if (!state_->direct || !size || size > kMaxInputSize) return;
    const auto channel = state_->input();
    if (channel && channel->isOpen() && channel->bufferedAmount() < (size <= 512 ? 32768 : 1024)) {
        channel->send(reinterpret_cast<const rtc::byte*>(data), size);
    }
}

void LoftPeer::requestVideoKeyframe() {
    if (state_->host || !state_->direct) return;
    std::shared_ptr<rtc::Track> video;
    {
        std::lock_guard lock(state_->channelMutex);
        video = state_->videoTrack;
    }
    if (video && video->isOpen()) video->requestKeyframe();
}

} // namespace xc::stream

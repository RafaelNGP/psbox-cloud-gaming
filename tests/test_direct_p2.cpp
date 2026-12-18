// SPDX-License-Identifier: GPL-3.0-or-later
#include "stream/input_packet.h"
#include "stream/loft_peer.h"

#include <rtc/rtc.hpp>

#include <atomic>
#include <chrono>
#include <future>
#include <iostream>
#include <stdexcept>
#include <thread>

namespace {
using namespace std::chrono_literals;
constexpr uint8_t kPlayerTwoIndex = 1;

void require(bool condition, const char* error) {
    if (!condition) throw std::runtime_error(error);
}

void waitUntil(const auto& condition, const char* error) {
    const auto deadline = std::chrono::steady_clock::now() + 5s;
    while (!condition()) {
        require(std::chrono::steady_clock::now() < deadline, error);
        std::this_thread::sleep_for(5ms);
    }
}

std::string gatheredDescription(xc::stream::LoftPeer& peer) {
    std::string offer;
    waitUntil([&] {
        offer = peer.localDescription();
        return !offer.empty();
    }, "ICE gathering timed out");
    return offer;
}

struct Received {
    std::promise<std::pair<std::vector<uint8_t>, uint32_t>> video;
    std::promise<std::pair<std::vector<uint8_t>, uint32_t>> audio;
    std::atomic<uint32_t> sequence{0};
    std::promise<std::vector<uint8_t>> pressed;
    std::promise<std::vector<uint8_t>> released;
    std::promise<void> keyframeRequested;
    std::atomic<bool> keyframeSeen{false};
};

void runDirectP2Probe() {
    const auto received = std::make_shared<Received>();
    auto videoReceived = received->video.get_future();
    auto audioReceived = received->audio.get_future();
    auto pressed = received->pressed.get_future();
    auto released = received->released.get_future();
    auto keyframeRequested = received->keyframeRequested.get_future();

    xc::stream::LoftPeer guest(false, {
        .video = [received](const uint8_t* data, size_t len, uint32_t ts) {
            received->video.set_value({std::vector<uint8_t>(data, data + len), ts});
        },
        .audio = [received](const uint8_t* data, size_t len, uint32_t ts) {
            received->audio.set_value({std::vector<uint8_t>(data, data + len), ts});
        },
    }, "");
    xc::stream::LoftPeer host(true, {
        .input = [received](const uint8_t* data, size_t len) {
            if (len != 1) return;
            const uint32_t sequence = ++received->sequence;
            if (sequence > 2) return;
            xc::stream::GamepadFrame pad;
            pad.index = kPlayerTwoIndex;
            pad.buttons = data[0] == 1 ? xc::stream::kA : 0;
            auto report = xc::stream::gamepadReport(sequence, 0.0, pad);
            (sequence == 1 ? received->pressed : received->released).set_value(std::move(report));
        },
        .requestKeyframe = [received] {
            if (!received->keyframeSeen.exchange(true)) received->keyframeRequested.set_value();
        },
    }, "");

    host.startOffer();
    guest.acceptOffer(gatheredDescription(host));
    host.acceptAnswer(gatheredDescription(guest));
    waitUntil([&] { return guest.connected() && host.connected(); },
              "Direct WebRTC negotiation failed");

    const uint8_t down = 1;
    const uint8_t up = 0;
    guest.sendInput(&down, 1);
    require(pressed.wait_for(5s) == std::future_status::ready, "host did not receive controller press");
    guest.sendInput(&up, 1);
    require(released.wait_for(5s) == std::future_status::ready, "host did not receive controller release");

    // Send an inter frame before the first keyframe. The guest must withhold
    // it rather than pass it on to the decoder with missing references.
    const std::vector<uint8_t> interFrame{0, 0, 0, 1, 0x41, 0x80};
    host.sendVideo(interFrame.data(), interFrame.size(), 88500);
    require(videoReceived.wait_for(100ms) == std::future_status::timeout,
            "guest received video before a keyframe");

    // Synthetic SPS/PPS and an IDR large enough to exercise RTP fragmentation.
    // These are never decoded.
    std::vector<uint8_t> videoSample{
        0, 0, 0, 1, 0x67, 0x64, 0, 0x33,
        0, 0, 0, 1, 0x68, 0xee, 0x3c, 0x80,
        0, 0, 0, 1, 0x65, 0x80,
    };
    videoSample.resize(2200, 0xab);
    const std::vector<uint8_t> audioSample{0xf8, 0xff, 0xfe};
    host.sendVideo(videoSample.data(), videoSample.size(), 90000);
    host.sendAudio(audioSample.data(), audioSample.size(), 48000);

    require(videoReceived.wait_for(5s) == std::future_status::ready &&
                videoReceived.get() == std::pair{videoSample, uint32_t{90000}},
            "guest did not receive the complete H.264 sample");
    require(audioReceived.wait_for(5s) == std::future_status::ready &&
                audioReceived.get() == std::pair{audioSample, uint32_t{48000}},
            "guest did not receive the Opus sample");
    guest.requestVideoKeyframe();
    require(keyframeRequested.wait_for(5s) == std::future_status::ready,
            "guest PLI did not reach the host");
    const auto pressedReport = pressed.get();
    const auto releasedReport = released.get();
    require(pressedReport[15] == kPlayerTwoIndex && pressedReport[16] == xc::stream::kA &&
                releasedReport[15] == kPlayerTwoIndex && releasedReport[16] == 0,
            "input did not encode a press and release for the second controller");
}

} // namespace

int main() {
    try {
        runDirectP2Probe();
        rtc::Cleanup().get();
        std::cout << "Direct WebRTC: H.264 and Opus received; slot 1 press and release encoded\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "Direct P2 probe failed: " << error.what() << '\n';
        return 1;
    }
}

// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP
// NVST binary input encoder / rumble decoder for GeForce NOW WebRTC data channels
// (input_channel_v1 / input_channel_partially_reliable).
#pragma once

#include "input/controller.h"
#include "stream/input_packet.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <vector>

namespace xc::stream {

enum class NvstEventType : uint32_t {
    Heartbeat       = 0x00000002u,
    KeyDown         = 0x00000003u,
    KeyUp           = 0x00000004u,
    MouseAbsolute   = 0x00000005u,
    MouseMove       = 0x00000007u,
    MouseButtonDown = 0x00000008u,
    MouseButtonUp   = 0x00000009u,
    MouseWheel      = 0x0000000Au,
    Controller      = 0x0000000Cu,
    Rumble          = 0x0000000Du,
    Haptics         = 0x0000000Du,
    LockKeys        = 0x00000013u,
};

// Sizes of the v2 payloads, before any negotiated v3 envelope.
constexpr size_t kNvstHeartbeatPacketSize  = 4;
constexpr size_t kNvstControllerPacketSize = 38;
constexpr size_t kNvstMouseAbsPacketSize   = 26;
constexpr size_t kNvstMouseMovePacketSize  = 22;
constexpr size_t kNvstMouseBtnPacketSize   = 18;
constexpr size_t kNvstMouseWheelPacketSize = 22;
constexpr size_t kNvstKeyPacketSize        = 18;
constexpr size_t kNvstHapticsPacketSize    = 6;
constexpr size_t kNvstRumbleHeaderSize     = 16;
constexpr size_t kNvstRumbleMinPacketSize  = kNvstRumbleHeaderSize + 6;

struct RoutedInputPacket {
    std::vector<uint8_t> bytes;
    bool partiallyReliable = false;
};

std::array<uint8_t, 56> nvstQosPacket(uint32_t sequence, uint64_t elapsedMs);
std::array<uint8_t, 5> nvstCursorCaptureCommand(bool enable = true);
void forEachControlEvent(const uint8_t* data, size_t len,
                         const std::function<void(const Vibration&)>& rumble,
                         const std::function<void(uint16_t, uint32_t)>& sessionCommand);

class GfnGamepadBurstLimiter {
public:
    static constexpr uint64_t kAnalogMinIntervalMs = 16;
    static constexpr uint64_t kEdgeReinforceMs = 20;
    static constexpr uint64_t kActiveKeepaliveMs = 50;
    static constexpr uint64_t kIdleKeepaliveMs = 200;

    enum class Decision { Skip, Throttle, Send, SendEdge, SendReinforce, SendKeepalive };

    void reset();
    Decision evaluate(int slot, const GamepadFrame& frame, uint64_t nowMs);

private:
    struct WireState {
        uint16_t buttons = 0;
        uint8_t lTrig = 0, rTrig = 0;
        int16_t lx = 0, ly = 0, rx = 0, ry = 0;
        bool operator==(const WireState& o) const {
            return buttons == o.buttons && lTrig == o.lTrig && rTrig == o.rTrig &&
                   lx == o.lx && ly == o.ly && rx == o.rx && ry == o.ry;
        }
        bool operator!=(const WireState& o) const { return !(*this == o); }
        bool isNeutral() const {
            return buttons == 0 && lTrig == 0 && rTrig == 0 && lx == 0 && ly == 0 && rx == 0 && ry == 0;
        }
    };
    struct Slot {
        bool initialized = false;
        WireState lastSent{};
        uint64_t lastSentMs = 0;
        uint64_t reinforceAtMs = 0;
    };
    Slot slots_[4]{};
    static WireState quantize(const GamepadFrame& f);
};

class GfnInputEncoder {
public:
    GfnInputEncoder() = default;

    void reset();
    bool acceptHandshake(const uint8_t* data, size_t len);
    uint16_t protocolVersion() const { return protocol_; }
    uint16_t padSequence(int slot) const { return (slot >= 0 && slot < 4) ? padSequence_[slot] : 0u; }

    void setGamepadConnected(int index, bool connected);
    uint16_t connectedMask() const { return connectedMask_; }
    // Wire bitmap at offset 8 of Controller (12): low nibble = connected slots,
    // high nibble (bit i+8) = Xbox/XInput device identity (e.g. 0x0101 for slot 0).
    uint16_t wireConnectedMask(int activeSlot = -1) const;

    std::vector<uint8_t> encodeGamepad(const GamepadFrame& frame, uint64_t timestampUs = 0,
                                      bool partiallyReliable = true);
    std::vector<uint8_t> encodeControllerState(const input::ControllerState& state, int index = 0,
                                               uint64_t timestampUs = 0);
    std::vector<RoutedInputPacket> encodeMouseRouted(const MouseFrame& frame, uint64_t timestampUs = 0);
    std::vector<std::vector<uint8_t>> encodeMouse(const MouseFrame& frame, uint64_t timestampUs = 0);
    std::vector<uint8_t> encodeMouseAbsolute(int x, int y, int width, int height, uint64_t timestampUs = 0);
    std::vector<uint8_t> encodeKey(const KeyFrame& frame, uint64_t timestampUs = 0);
    std::vector<std::vector<uint8_t>> encodeKeys(const std::vector<KeyFrame>& keys, uint64_t timestampUs = 0);
    std::vector<uint8_t> encodeHapticsEnabled(bool enabled, uint64_t timestampUs = 0);
    static std::array<uint8_t, kNvstHeartbeatPacketSize> encodeHeartbeat();

    static uint16_t vkToPs2Scancode(uint8_t vk);
    static bool decodeVibration(const uint8_t* data, size_t len, Vibration& out);
    static uint32_t mapGamepadButtons(uint16_t xcButtons);
    static GamepadFrame toGamepadFrame(const input::ControllerState& state, int index = 0);

private:
    std::vector<uint8_t> wrap(std::vector<uint8_t> packet, uint64_t timestampUs, int pad = -1);

    uint16_t protocol_ = 2;
    uint16_t padSequence_[4] = {1, 1, 1, 1};
    uint16_t connectedMask_ = 0x0001u;
    uint8_t lastMouseButtons_ = 0;
    uint8_t modifierMask_ = 0;
    uint16_t modifierKeyBits_ = 0;
};

}  // namespace xc::stream

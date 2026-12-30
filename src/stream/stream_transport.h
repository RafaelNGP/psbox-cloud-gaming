// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP
// Provider-agnostic WebRTC signaling & transport configuration abstraction
// shared across xCloud (GssvClient), GeForce NOW (GfnSessionClient),
// StreamSession, and StreamPlayer.
#pragma once

#include "xcloud/provider.h"

#include <cstdint>
#include <string>
#include <vector>

namespace xc::xcloud {

struct IceCandidate {
    std::string candidate;
    std::string sdpMid;
    int sdpMLineIndex = 0;
};

}  // namespace xc::xcloud

namespace xc::stream {

struct IceServerConfig {
    std::vector<std::string> urls;
    std::string username;
    std::string credential;
};

struct StreamTransportConfig {
    std::string resolutionAlias = "1080HQ";  // "720HQ" / "1080HQ" / "1440"
    uint32_t defaultMaxBitrate = 25000000u;
    bool remoteOffersFirst = false;          // true for GFN server-offer WebRTC
    bool clientOpensInput = false;         // NVST input channels are opened by the client
    bool requiresXboxHandshake = true;       // false for GFN NVST channels
    bool supportsReconnect = true;           // true for Xbox; false or session-poll for GFN
    std::string regionName;                  // human-readable region / zone name
    std::vector<IceServerConfig> iceServers;
};

class IStreamSignaling {
public:
    virtual ~IStreamSignaling() = default;
    virtual provider::ProviderKind provider() const = 0;
    virtual bool isHome() const { return false; }
    virtual const std::string& activeSessionId() const = 0;
    virtual StreamTransportConfig transportConfig() const = 0;
    virtual bool sendSdpOffer(const std::string& sdp, std::string& err) = 0;
    virtual bool pollSdpAnswer(std::string& answer, std::string& err) = 0;
    virtual bool sendSdpAnswer(const std::string& answer, std::string& err) {
        (void)answer;
        (void)err;
        return false;
    }
    virtual bool sendIceCandidates(const std::vector<xcloud::IceCandidate>& cands, std::string& err) = 0;
    virtual bool pollIceCandidates(std::vector<xcloud::IceCandidate>& out, std::string& err) = 0;
    virtual bool pollSessionAlive(bool& shouldWait, std::string& err) {
        shouldWait = false;
        return keepalive(err);
    }
    virtual bool keepalive(std::string& err) = 0;
    virtual int partialReliableThresholdMs() const { return 300; }
    virtual bool sendKeyframeRequest() { return false; }
    virtual void setReconnectResolutionAlias(const std::string&) {}
    virtual void stopSession() = 0;
};

}  // namespace xc::stream

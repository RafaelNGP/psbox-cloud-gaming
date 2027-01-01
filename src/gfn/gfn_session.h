// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP
// GeForce NOW CloudMatch v2 session lifecycle + WSS WebRTC signaling client
// implementing xc::stream::IStreamSignaling.
#pragma once

#include "auth/gfn_auth.h"
#include "net/websocket.h"
#include "stream/stream_transport.h"
#include "xcloud/provider.h"

#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace xc::gfn {

// Returns 1 when the m=video section of `answerSdp` negotiates H265/HEVC, 0 otherwise (H.264).
int gfnBitstreamFormatForSdp(const std::string& answerSdp);
// Rewrites the m=video section of a GFN WebRTC SDP answer to enforce `maxBitrateKbps`
// (via b=AS and x-google-{min,start,max}-bitrate fmtp hints so libwebrtc does not fall
// back to its ~2.5 Mbps default when transport-cc is absent), strip unsupported
// transport-cc / TWCC headers (libdatachannel only sends RTCP REMB), and ensure
// goog-remb feedback is advertised on H.264/H.265/AV1 video payload types.
std::string patchGfnVideoAnswerSdp(const std::string& answerSdp, uint32_t maxBitrateKbps);
// Maps a PSBox UI language code ("ko", "pt-BR", "es", "fr", "de", "it", "en")
// to GFN CloudMatch languageCode ("ko_KR", "pt_BR", ...) and keyboardLayout ("ko-KR", "pt-BR", ...).
std::string gfnLanguageCodeForUi(const std::string& uiLang);
std::string gfnKeyboardLayoutForUi(const std::string& uiLang);

inline constexpr uint64_t kPersistedGfnSessionMaxAgeMs = 12ULL * 3600ULL * 1000ULL;

struct PersistedGfnSession {
    std::string sessionId;
    std::string appId;
    std::string productId;
    std::string gameName;
    std::string tileUrl;
    std::string userId;
    std::string providerName;
    std::string controlBase;
    std::string regionalBase;
    uint64_t savedAtEpochMs = 0;
};

struct DiscoveredGfnSession {
    std::string sessionId;
    std::string appId;
    std::string title;
    std::string controlBase;
    std::string regionalBase;
    int status = -1;
    int queuePosition = -1;
    bool ready = false;
};

uint64_t gfnCurrentEpochMs();
bool isPersistedGfnSessionExpired(const PersistedGfnSession& s, uint64_t nowEpochMs,
                                  uint64_t maxAgeMs = kPersistedGfnSessionMaxAgeMs);
bool savePersistedGfnSession(const std::string& path, const PersistedGfnSession& s);
bool loadPersistedGfnSession(const std::string& path, PersistedGfnSession& out);
void clearPersistedGfnSession(const std::string& path);
bool isGfnSessionLimitExceededError(const std::string& rawError);

struct GfnSessionConfig {
    std::string accessToken;
    std::string authScheme = "GFNJWT";
    std::string streamingBaseUrl = "https://prod.cloudmatchbeta.nvidiagrid.net";
    std::string vpcId;
    provider::GfnTier tier = provider::GfnTier::Free;
    int requestedWidth = 1920;
    int requestedHeight = 1080;
    int requestedFps = 60;
    uint32_t requestedMaxBitrate = 25000000u;
    std::string deviceId;
    std::string deviceOs = "LINUX";
    std::string clientVersion = "2.0.87.131";
    std::string clientType = "BROWSER";
    std::string clientId = "ec7e38d4-03af-4b58-b131-cfb0495903ab";
    std::string languageCode = "en_US";
    std::string keyboardLayout = "en-US";
    net::WebSocketClient::TransportFactory wsTransportFactory;
    bool accountLinked = false;
};

class GfnSessionClient final : public stream::IStreamSignaling {
public:
    explicit GfnSessionClient(GfnSessionConfig cfg = {});
    GfnSessionClient(const auth::GfnProfile& profile, const auth::GfnEndpoints& endpoints,
                     std::string regionOverride = {});
    ~GfnSessionClient() override;

    GfnSessionClient(const GfnSessionClient&) = delete;
    GfnSessionClient& operator=(const GfnSessionClient&) = delete;

    // CloudMatch /v2/session lifecycle
    bool discoverActiveSessions(std::vector<DiscoveredGfnSession>& out, std::string& err);
    bool startSession(const std::string& appId, std::string& err, const std::string& title = {});
    bool pollSessionStatus(std::string& err);
    bool claimResumeSession(const std::string& appId, std::string& err, const std::string& title = {});
    void attachSession(const std::string& sessionId, const std::string& controlBase,
                       const std::string& regionalBase);
    void detachSession();
    bool terminateRemoteSession(const std::string& sessionId, const std::string& controlBase,
                                const std::string& regionalBase, std::string& err);
    std::string activeControlBase() const;
    std::string activeRegionalBase() const;
    int sessionStatus() const { return sessionStatus_; }
    bool requiresResumeClaim() const { return sessionStatus_ >= 2 && sessionStatus_ <= 5; }
    int mediaPort() const;
    std::string remoteDeviceId() const;
    bool isTakenOverByOtherDevice(int prevMediaPort) const;

    void updateCredentials(const auth::GfnProfile& profile);
    void setResolution(int width, int height, int fps);
    void setMaxBitrate(uint32_t bps);
    void setAccountLinked(bool linked);
    void setLanguage(const std::string& uiLang);
    void setWsTransportFactory(net::WebSocketClient::TransportFactory factory);

    // Status & queue inspection (used by worker_stream.cpp and tests)
    int lastStatus() const { return lastStatus_; }
    int queuePosition() const { return queuePosition_; }
    int queueEtaSeconds() const { return queueEtaSeconds_; }
    bool isReady() const { return ready_; }
    bool isFailed() const { return failed_; }
    const std::string& errorMessage() const { return errorMessage_; }
    const std::string& wsUrl() const { return wsUrl_; }
    const std::vector<stream::IceServerConfig>& iceServers() const { return iceServers_; }
    const GfnSessionConfig& config() const { return cfg_; }

    // IStreamSignaling interface
    provider::ProviderKind provider() const override { return provider::ProviderKind::GeForceNow; }
    bool isHome() const override { return false; }
    const std::string& activeSessionId() const override { return sessionId_; }
    stream::StreamTransportConfig transportConfig() const override;
    bool sendSdpOffer(const std::string& sdp, std::string& err) override;
    bool pollSdpAnswer(std::string& answer, std::string& err) override;
    bool sendSdpAnswer(const std::string& answer, std::string& err) override;
    bool sendIceCandidates(const std::vector<xcloud::IceCandidate>& cands, std::string& err) override;
    bool pollIceCandidates(std::vector<xcloud::IceCandidate>& out, std::string& err) override;
    bool pollSessionAlive(bool& shouldWait, std::string& err) override;
    bool keepalive(std::string& err) override;
    int partialReliableThresholdMs() const override;
    bool sendKeyframeRequest() override;
    void stopSession() override;

private:
    std::vector<std::pair<std::string, std::string>> buildHeaders(bool includeContentType = true,
                                                                  bool serverInfo = false) const;
    std::string sessionUrl() const;
    void applySessionJson(const std::string& body, const std::string& polledHost = {});
    bool sendPeerMessage(const std::string& payload, std::string& err);
    bool ensureWsConnected(std::string& err);
    bool pumpWsMessage(int timeoutMs, std::string& err);

    GfnSessionConfig cfg_;
    std::string userInfoUrl_, userInfoToken_;
    mutable std::mutex mutex_;
    std::string sessionId_;
    std::string controlBase_;
    std::string regionalBase_;
    int lastStatus_ = 0;
    int sessionStatus_ = -1;
    int queuePosition_ = -1;
    int initialQueuePosition_ = -1;
    int lowestQueuePosition_ = -1;
    int pendingSpikePosition_ = -1;
    int pendingSpikeCount_ = 0;
    int queueEtaSeconds_ = -1;
    int lastLoggedQueuePos_ = -1;
    std::string lastLoggedControlHost_;
    std::string lastLoggedStateKey_;
    bool ready_ = false;
    bool failed_ = false;
    std::string errorMessage_;

    std::string wsHost_;
    std::string wsUrl_;
    std::vector<stream::IceServerConfig> iceServers_;

    mutable std::mutex wsMutex_;
    std::unique_ptr<net::WebSocketClient> ws_;
    bool wsTerminated_ = false;
    uint64_t lastHbSentMs_ = 0;
    int64_t ackId_ = 0, peerId_ = 0, remoteId_ = 1;
    std::string peerName_;
    struct RemoteInput {
        int partialReliableMs = 300;
        uint32_t hidDeviceMask = 0;
        uint32_t gamepadMask = 1;
        uint32_t hidMask = 0;
    } remoteInput_;
    std::string mediaIp_;
    int mediaPort_ = 0;
    std::string remoteDeviceId_;
    std::string pendingRemoteOffer_;
    std::vector<xcloud::IceCandidate> pendingRemoteIce_;
};

}  // namespace xc::gfn

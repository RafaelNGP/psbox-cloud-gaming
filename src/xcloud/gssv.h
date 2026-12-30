// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP
// Client for the xCloud game-streaming service ("gssv"): login, title list,
// and the session lifecycle (provision -> connect -> SDP/ICE -> keepalive).
//
// There is no public documentation; these are the endpoints the xbox.com/play
// web client uses, as also implemented by open-source clients. The service may
// change them, so every response is checked defensively.
#pragma once

#include <cstdint>
#include "auth/xbox_live.h"
#include "stream/stream_transport.h"

#include <string>
#include <vector>

namespace xc::xcloud {

struct Region {
    std::string name;
    std::string baseUri;  // https://<region>.core.gssv-play-prod.xboxlive.com
    bool isDefault = false;
};

struct GssvLogin {
    std::string gsToken;
    std::string market;
    int64_t expiresAt = 0;  // unix seconds
    std::vector<Region> regions;

    const Region* defaultRegion() const;
};

struct Title {
    std::string titleId;    // gssv id used to start a session
    std::string productId;  // Microsoft Store "big id", used for names/art
    std::string name;       // filled in by hydrateTitles()
    std::string imageUrl;   // box art / tile
    bool hasEntitlement = false;
    std::string xboxTitleId;  // Xbox Live title id (titlehub)
    bool isFreeInStore = false;
    std::vector<std::string> alternateProductIds;
    // Playable through a subscription (the title's userPrograms has one
    // besides F2P, such as CALLISTO for Game Pass). Entitled but not this:
    // the account's own game, bought or free-to-play.
    bool viaSubscription = false;
    // Playable through the free tier with ads (userPrograms has FERDINAND):
    // no subscription, sessions of maxSessionSeconds.
    bool freeTier = false;
    int maxSessionSeconds = 0;  // details.maxSessionLengthInSeconds (0: not said)
    // The cloud streams it with native mouse and keyboard (its
    // supportedInputTypes has "MKB").
    bool mouseKeyboard = false;
    // The device kinds Xbox licenses the title for (details.allowedDeviceTypes: XBOXONE, SCARLETT,
    // SAMSUNGTV...). Empty = no restriction. A restricted title refuses a session from other kinds.
    std::vector<std::string> allowedDeviceTypes;
};

// One of the user's own consoles (xhome offering), from /v6/servers/home.
struct Console {
    std::string serverId;    // what a home session is started with
    std::string deviceName;  // the name the user gave it
    std::string consoleType;  // e.g. "XboxSeriesX"
    std::string powerState;   // "On", "ConnectedStandby", "Off"...
    std::string playPath;     // "Direct" (same network) or "Relay"...
    bool outOfHomeWarning = false, wirelessWarning = false;
};

enum class SessionState { Unknown, Provisioning, WaitingForResources, ReadyToConnect, Provisioned, Failed };

struct SessionStatus {
    SessionState state = SessionState::Unknown;
    std::string raw;          // state string as sent by the service
    std::string errorCode;    // when Failed
    std::string errorMessage;
};

// Stream resolution the service is asked for. It decides from the device the
// client claims to be: a Windows desktop gets 1080p, other devices 720p.
// P1080HQ: 1080p as a Samsung TV (Tizen) asks for it, which the service
// streams at a higher bitrate (Better xCloud's "1080p (HQ)").
enum class Resolution { P1080, P720, P1440, P1080HQ };

// Some titles are licensed only for certain device kinds (allowedDeviceTypes without a PC/phone,
// e.g. Killer Instinct 2 Classic): the play session is then refused with DeviceTypeNotAllowed. The
// kind is set by the authenticated client (a real console or Samsung TV app), not by what we send,
// so it can't be lifted from here; this only recognises the refusal, to explain it.
bool isDeviceTypeRefusal(const std::string& sessionError);

// "Sign in as another country": xCloud is offered by country, which the
// login (/v2/login/user) decides from where the request comes from. With one
// of these chosen, that request alone says it comes from an address in the
// country (X-Forwarded-For), as Better xCloud does (its list, MIT licence,
// (c) redphx). Off unless the user picks one, after the login was refused.
// The country codes ("br", "jp", "kr", "pl", "us"); nullptr for "" or an
// unknown one.
const char* loginCountryAddress(const std::string& country);

// For errors (and so the log): an answer's code and message fields only,
// never the rest of its body (it may echo ids, addresses, SDP).
std::string errorFields(const std::string& body);

class GssvClient : public stream::IStreamSignaling {
public:
    // `offering` is "xgpuweb" (Game Pass cloud) or "xhome" (own console).
    explicit GssvClient(std::string offering = "xgpuweb") : offering_(std::move(offering)) {}

    bool login(const auth::XblToken& gssvXsts, std::string& err);
    // Sign in as `country` (loginCountryAddress); "" is the console's own.
    // Set before each sign-in: it also forgets the last login's status.
    void setLoginCountry(const std::string& country) {
        loginCountry_ = country;
        loginStatus_ = 0;
        invalidCountry_ = false;
    }
    int loginStatus() const { return loginStatus_; }
    bool invalidCountry() const { return invalidCountry_; }
    const GssvLogin& session() const { return login_; }
    void setRegion(const Region& r) { region_ = r; }
    void setResolution(Resolution r) { resolution_ = r; }
    void setReconnectResolutionAlias(const std::string& alias) override;
    void setPreviewFeatures(bool preview) { previewFeatures_ = preview; }
    bool previewFeatures() const { return previewFeatures_; }
    Resolution resolution() const { return resolution_; }
    const Region& region() const { return region_; }
    provider::ProviderKind provider() const override {
        return isHome() ? provider::ProviderKind::XboxHome : provider::ProviderKind::XboxCloud;
    }
    bool isHome() const override { return offering_ == "xhome"; }

    bool checkPreviewRequest();

    // Titles available to stream (entitled + Game Pass) and recently played.
    bool listTitles(std::vector<Title>& out, std::string& err, bool recentOnly = false);
    // Fills name/imageUrl from the public Microsoft Store display catalog.
    bool hydrateTitles(std::vector<Title>& titles, const std::string& market, const std::string& lang,
                       std::string& err);

    // The account's consoles that can stream (xhome offering).
    bool listConsoles(std::vector<Console>& out, std::string& err);

    // --- Session lifecycle -------------------------------------------------
    // `titleId` for a cloud game; for the xhome offering, the console's serverId.
    // `status`: the answer's HTTP status (0: none), e.g. 401 for a token refused.
    bool startSession(const std::string& titleId, const std::string& locale, std::string& err, int* status = nullptr);
    const std::string& activeSessionPath() const { return sessionPath_; }
    const std::string& activeSessionId() const override { return sessionPath_; }
    stream::StreamTransportConfig transportConfig() const override;
    bool hasSession() const { return !sessionPath_.empty(); }
    bool sessionState(SessionStatus& out, std::string& err);
    bool pollSessionAlive(bool& shouldWait, std::string& err) override;
    // Before a session: the estimated wait to start `titleId` (xCloud title
    // id), in seconds; -1 unknown.
    int titleWaitSeconds(const std::string& titleId);
    // Required in ReadyToConnect for cloud sessions: an MSA token for the
    // console-transfer purpose (see AuthManager::consoleTransferToken).
    bool connect(const std::string& msaTransferToken, std::string& err);
    bool sendSdpOffer(const std::string& sdp, std::string& err) override;
    // Returns true with an empty `answer` while the service has not replied.
    bool pollSdpAnswer(std::string& answer, std::string& err) override;
    bool sendIceCandidates(const std::vector<IceCandidate>& candidates, std::string& err) override;
    bool pollIceCandidates(std::vector<IceCandidate>& out, std::string& err) override;
    bool keepalive(std::string& err) override;
    void stopSession() override;

private:
    std::string url(const std::string& path) const;
    std::string sessionUrl(const std::string& suffix) const;

    std::string offering_;
    std::string loginCountry_;
    int loginStatus_ = 0;
    bool invalidCountry_ = false;
    Resolution resolution_ = Resolution::P1080;
    GssvLogin login_;
    Region region_;
    std::string sessionPath_;
    bool previewFeatures_ = true;
};

const char* toString(SessionState s);

}  // namespace xc::xcloud

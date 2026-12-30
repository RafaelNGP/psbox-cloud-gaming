// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP
// Lightweight embedded HTTP server (port 8080) for remote configuration,
// live search typing, and log download via mobile browser / QR code.
#pragma once

#include <cstddef>
#include "input/controller.h"
#include "platform/platform.h"
#include "util/json.h"

#include <atomic>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include "net/socket.h"

namespace xc::app {

struct WebServerHooks {
    std::function<void(json::Value& root)> getSettings;
    std::function<bool(const json::Value& root)> updateSettings;
    std::function<std::string()> getSearchQuery;
    std::function<void(const std::string& query)> setSearchQuery;
    std::function<void(const std::string* query, const std::string* tab, const json::Value* filters)> setSearchParams;
    std::function<void(std::string& outQuery, std::string& outTab, json::Value& outFilters)> getSearchParams;
    std::function<bool()> isStreaming;
    std::function<void(int playerIndex, const input::ControllerState& state)> injectGamepad;
    std::function<void(json::Value& stats)> getTelemetry;
    std::function<void(json::Value& streamMenu)> getStreamMenuState;
    std::function<bool(const json::Value& update)> updateStreamMenu;
    std::function<void(const std::string& action)> streamAction;
    std::function<void(json::Value& out)> getMinigameState;
    std::function<bool(const json::Value& body)> minigameAction;
    std::function<bool(const std::string& cardId, bool foil, bool fullArt, int atk, int hp, int maxHp, std::string& outPng)> renderTcgCardPng;
    std::function<int(const std::string& action)> companionAction;
    std::function<void(json::Value& out, bool forceRefresh)> getAchievements;
    std::function<std::string(const std::string& xboxTitleId, const std::string& achId)> getAchievementIconUrl;
    std::function<void(json::Value& out)> getAccounts;
    std::function<bool(const std::string& action, const json::Value& body, std::string& err)> accountAction;
};
void setWebServerHooks(WebServerHooks hooks);

// Virtual gamepad input query:
// playerIndex: 0..3 (Player 1..4)
// outState: contains current active buttons/axes (resets to neutral after ~2000ms of inactivity)
// isConnected: true if any report/keepalive received within ~4000ms
bool virtualGamepadState(int playerIndex, input::ControllerState& outState, bool& isConnected);
void setVirtualGamepad(int playerIndex, const input::ControllerState& state);
void touchVirtualGamepad(int playerIndex);
void switchVirtualGamepadSlot(int newSlot);
uint64_t virtualGamepadActiveAt(int playerIndex);
void resetVirtualGamepads();
const char* webServerIndexHtml();
const char* webServerGenerativeUiHtml();

namespace ws {

enum class Opcode : uint8_t {
    Continuation = 0x0,
    Text = 0x1,
    Binary = 0x2,
    Close = 0x8,
    Ping = 0x9,
    Pong = 0xA,
};

struct Frame {
    bool fin = true;
    Opcode opcode = Opcode::Text;
    std::vector<uint8_t> payload;
};

std::string computeAccept(const std::string& key);
std::vector<uint8_t> makeFrame(Opcode opcode, const uint8_t* data, size_t len, bool fin = true);
std::vector<uint8_t> makeTextFrame(const std::string& text);
std::vector<uint8_t> makeBinaryFrame(const uint8_t* data, size_t len);
std::vector<uint8_t> makePongFrame(const std::vector<uint8_t>& pingPayload);
std::vector<uint8_t> makeCloseFrame(uint16_t code = 1000);
bool parseFrame(const uint8_t* data, size_t len, Frame& outFrame, size_t& bytesConsumed);

}  // namespace ws

bool parseGamepadJson(const json::Value& val, int& outSlot, input::ControllerState& outState);

class WebServer {
public:
    static constexpr size_t kMaxHeaderBytes = 16384;
    static constexpr size_t kMaxBodyBytes = 65536;
    static constexpr int kMaxHttpClients = 12;
    static constexpr int kMaxWsClients = 4;
    static constexpr uint64_t kRequestTimeoutMs = 5000;
    static constexpr uint64_t kWsIdleTimeoutMs = 60000;

    WebServer();
    ~WebServer();

    void setRequestTimeoutMs(uint64_t ms) { requestTimeoutMs_ = ms; }
    bool start(uint16_t port = 8080);
    void stop();
    bool isRunning() const { return running_.load(); }
    uint16_t port() const { return port_; }
    std::string localIp() const;
    std::string url() const;
    // Authenticated QR code URL embedding the per-session pairing token (?token=...).
    std::string qrUrl(const std::string& path = "") const;
    // Per-session cryptographically random pairing token (raw & hyphen-grouped for TV display).
    std::string sessionToken() const;
    std::string pairingCode() const;
    bool isValidToken(std::string_view candidate) const;

    // One-shot OAuth callback registration for GOG library sync (GET /api/gog/callback).
    void registerGogOAuthCallback(std::string expectedState,
                                  std::function<void(const std::string& code, const std::string& error)> cb);
    void clearGogOAuthCallback();
    std::string gogOAuthRedirectUri() const;

    struct HttpRequest {
        std::string method;
        std::string path;
        std::string body;
        std::vector<std::pair<std::string, std::string>> headers;
        std::string remoteIp;
    };

    // Direct request handler for testing without networking
    struct HttpResponse {
        int status = 200;
        std::string contentType;
        std::string extraHeaders;
        std::string body;
    };
    HttpResponse handleRequest(const HttpRequest& req);
    HttpResponse handleRequest(const std::string& method, const std::string& path, const std::string& body);

private:
    struct RateBucket {
        uint64_t windowStartMs = 0;
        int count = 0;
    };

    void threadLoop();
    void handleClient(net::Socket clientFd, std::string remoteIp);
    void handleWebSocket(net::Socket wsFd);
    bool checkRateLimit(std::map<std::string, RateBucket>& table, const std::string& key, int maxCount, uint64_t windowMs);
    bool isAuthRateLimited(const std::string& remoteIp);
    void recordAuthFailure(const std::string& remoteIp);

    struct ClientTrackState {
        std::atomic<int> activeHttpClients{0};
        std::atomic<int> activeClientThreads{0};
        std::mutex httpClientsMutex;
        std::vector<net::Socket> httpClients;
    };

    std::atomic<bool> running_{false};
    std::shared_ptr<ClientTrackState> clientTrack_{std::make_shared<ClientTrackState>()};
    uint64_t requestTimeoutMs_ = kRequestTimeoutMs;
    uint16_t port_ = 8080;
    std::string sessionToken_;
    net::Socket listenFd_{};
    platform::Thread thread_{};
    std::mutex wsMutex_;
    std::vector<net::Socket> wsClients_;
    std::mutex rateMutex_;
    std::map<std::string, RateBucket> authFailBuckets_;
    std::map<std::string, RateBucket> taSearchBuckets_;
    std::mutex gogOAuthMutex_;
    std::string gogExpectedState_;
    std::function<void(const std::string& code, const std::string& error)> gogCallback_;
};

extern std::unique_ptr<WebServer> g_webServer;
void startWebServer(uint16_t port = 8080);
void stopWebServer();
std::string webServerUrl();
std::string webServerQrUrl(const std::string& path = "");
std::string webServerToken();
std::string webServerPairingCode();
std::string appendWebServerToken(const std::string& baseUrl);

}  // namespace xc::app

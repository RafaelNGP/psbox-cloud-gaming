// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP
// GeForce NOW OAuth2 device authorization, optional PKCE + token authentication and sealed persistence.
#pragma once

#include "xcloud/provider.h"

#include <atomic>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <vector>

namespace xc::auth {

struct GfnEndpoints {
    std::string providersUrl       = "https://pcs.geforcenow.com/v1/serviceUrls";
    std::string deviceUrl          = "https://login.nvidia.com/device/authorize";
    std::string authUrl; // Custom clients supporting authorization code + PKCE only.
    std::string tokenUrl           = "https://login.nvidia.com/token";
    std::string clientTokenUrl     = "https://login.nvidia.com/client_token";
    std::string userInfoUrl        = "https://login.nvidia.com/userinfo";
    std::string subscriptionUrl        = "https://mes.geforcenow.com/v4/subscriptions";
    std::string catalogGraphql         = "https://apps.gxn.nvidia.com/graphql";
    std::string catalogGraphqlFallback = "https://games.geforce.com/graphql";
    std::string alsBase                = "https://als.geforcenow.com";
    std::string alsClientId            = "gfn-pc";
    std::string cloudMatchBase         = "https://prod.cloudmatchbeta.nvidiagrid.net";
    std::string clientId           = "q61ddeJrVt7O90Nl-P-N7I36yctih4Ml6FyXLrb6j-U";  // overridable via env XC_GFN_CLIENT_ID / config / tests
    std::string scopes             = "openid consent email tk_client age";
    std::string consoleRedirectUri = "https://play.geforce.com/mall/redirect";
    std::string authScheme         = "GFNJWT";
};

struct GfnProfile {
    std::string userId;
    std::string displayName;
    std::string accessToken;
    std::string refreshToken;
    std::string idToken;
    std::string clientToken;
    std::string deviceId;
    std::string clientId;
    const std::string& streamingToken() const { return idToken.empty() ? accessToken : idToken; }
    std::string alsToken() const { return idToken.empty() ? accessToken : idToken; }
    int64_t expiresAt = 0;
    provider::GfnTier tier = provider::GfnTier::Free;
    std::string subscriptionName = "Free";
    std::string streamingBaseUrl = "https://prod.cloudmatchbeta.nvidiagrid.net";
    std::string vpcId;
    int maxSessionSeconds = 3600;
    std::string providerName;  // e.g. "ABYA", "NVIDIA" (from id_token idp_name claim)
    std::vector<std::string> linkedStores;
    std::vector<provider::GfnLinkedStoreInfo> linkedStoreDetails;
};

// Returns true for Alliance Partners whose GeForce NOW service has been
// formally discontinued and whose prod.<partner>.geforcenow.nvidiagrid.net
// DNS records are no longer active (KDDI/au, StarHub, Zain).
bool isDiscontinuedGfnPartnerCode(std::string_view codeOrName);
bool isDiscontinuedGfnPartnerHost(std::string_view urlOrHost);

// Returns true when two CloudMatch URLs/hosts belong to the same partner domain
// (e.g. prod.DIG -> latam-west.dig), and false for cross-partner fallbacks
// (e.g. prod.zai -> prod.cloudmatchbeta.nvidiagrid.net).
bool isSameGfnPartnerHost(std::string_view urlOrHostA, std::string_view urlOrHostB);

// Ordered CloudMatch base URL candidates to try for /v2/serverInfo and session
// allocation when a partner's primary DNS record is missing or discontinued
// (e.g. Digevo's prod.DIG -> latam-west.dig / latam-north.dig, or discontinued
// partners -> global CloudMatch). Non-nvidiagrid.net hosts (such as test mocks)
// are returned untouched as a single-element list.
std::vector<std::string> gfnCloudMatchCandidates(
    const std::string& primaryUrl,
    const std::string& globalFallback = "https://prod.cloudmatchbeta.nvidiagrid.net");

class GfnAuthManager {
public:
    explicit GfnAuthManager(std::string filePath, GfnEndpoints endpoints = {});
    ~GfnAuthManager();

    bool load();
    bool save() const;
    bool hasStoredAccount() const;
    bool signedIn() const;
    bool hasValidToken(int64_t now) const;
    const GfnProfile& profile() const { return profile_; }
    const GfnEndpoints& endpoints() const { return endpoints_; }

    bool signIn(const std::function<void(const std::string& code, const std::string& url)>& onCode,
                std::string& err, const std::atomic<bool>* cancel = nullptr,
                bool allowLoopback = true, const std::string& preferredProvider = {});
    bool profileMatchesProvider(const std::string& preferredProvider) const;
    bool signInWithCode(const std::string& authCode, const std::string& codeVerifier,
                        const std::string& redirectUri, std::string& err,
                        const std::atomic<bool>* cancel = nullptr);
    bool signInWithTokens(const std::string& accessToken, const std::string& refreshToken,
                          std::string& err);
    bool ensureFresh(std::string& err, bool forceRefresh = false);
    bool fetchEntitlements(std::string& err);
    bool refreshMembership(const std::string& vpcId);
    void setStreamingBaseUrl(std::string baseUrl);
    void setVpcId(std::string vpcId);
    void setLinkedStores(std::vector<std::string> stores);
    void setLinkedStoreDetails(std::vector<provider::GfnLinkedStoreInfo> details);
    int lastStatus() const { return lastStatus_; }
    bool lastAuthRejected() const { return lastAuthRejected_; }  // true on 400 invalid_grant / 401
    void signOut();

    // Thread-safe submission helpers used while signIn() is waiting (companion WebUI / OSK).
    void submitPendingCode(const std::string& authCode);
    void submitPendingTokens(const std::string& accessToken, const std::string& refreshToken);
    void clearPendingSubmission();

private:
    std::string effectiveClientId() const;
    bool hasValidIdToken(int64_t now) const;
    bool acquireClientToken();
    bool signInDevice(const std::function<void(const std::string&, const std::string&)>& onCode,
                      std::string& err, const std::atomic<bool>* cancel,
                      const std::string& preferredProvider = {});
    bool exchangeTokenForm(const std::vector<std::pair<std::string, std::string>>& fields,
                           std::string& err, bool preserveRefreshIfOmitted, std::string* oauthErrorOut = nullptr,
                           const std::atomic<bool>* cancel = nullptr, bool retryTransient = true);

    std::string filePath_;
    GfnEndpoints endpoints_;
    GfnProfile profile_;
    bool signedIn_ = false;
    mutable bool saved_ = true;
    int lastStatus_ = 0;
    bool lastAuthRejected_ = false;

    std::mutex pendingMutex_;
    std::string pendingCode_;
    std::string pendingAccessToken_;
    std::string pendingRefreshToken_;
};

}  // namespace xc::auth

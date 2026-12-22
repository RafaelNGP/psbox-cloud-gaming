// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP
// Dynamic multi-language FAQ store for PSBox Loft with local disk cache and embedded fallback.
#pragma once

#include "ui/strings.h"
#include "util/json.h"

#include <atomic>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace xc::loft {

struct FaqTranslation {
    std::string question;
    std::string answer;
};

struct FaqEntry {
    std::string slug;
    std::string category;
    int sortOrder = 0;
    int64_t updated = 0;
    std::map<std::string, FaqTranslation> translations;
};

struct ResolvedFaqEntry {
    std::string slug;
    std::string category;
    std::string question;
    std::string answer;
};

class LoftFaqStore {
public:
    using Fetch = std::function<json::Value(json::Value)>;

    LoftFaqStore();

    void setCachePathOverride(std::string path) { cachePathOverride_ = std::move(path); }
    std::string cachePath() const;

    // Loads cached FAQ from disk; falls back to embedded entries if cache missing/invalid.
    bool loadCache();
    // Applies a /v1/faq JSON payload, bumps version/etag, and persists atomically to disk.
    bool applyServerPayload(const json::Value& payload, const std::string& etag = "");

    // Syncs asynchronously only when force==true or serverVersion differs from current version.
    void syncIfNeeded(int64_t serverVersion, const Fetch& fetch, bool force = false);
    // Polls completed background fetch; returns true if entries changed.
    bool poll();

    int64_t version() const { return version_; }
    const std::string& etag() const { return etag_; }
    bool hasServerData() const { return hasServerData_; }
    bool isSyncing() const { return pending_ != nullptr; }
    std::string lastStatus() const { return lastStatus_; }

    std::vector<ResolvedFaqEntry> resolvedEntries(ui::Language lang) const;
    static std::vector<FaqEntry> embeddedFallbackEntries();

private:
    struct PendingFetch {
        std::atomic<bool> done{false};
        bool force = false;
        json::Value response;
    };

    bool parsePayloadInto(const json::Value& payload, std::vector<FaqEntry>& outEntries, int64_t& outVersion) const;
    void saveCache(const json::Value& payload) const;

    std::string cachePathOverride_;
    std::vector<FaqEntry> entries_;
    int64_t version_ = 0;
    std::string etag_;
    bool hasServerData_ = false;
    bool cacheLoaded_ = false;
    std::string lastStatus_;
    std::shared_ptr<PendingFetch> pending_;
};

} // namespace xc::loft

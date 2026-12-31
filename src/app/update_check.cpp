// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP
#include "app/update_check.h"

#include "net/http.h"
#include "platform/platform.h"
#include "util/json.h"

#include <cctype>
#include <cstdio>
#include <vector>
#if defined(__APPLE__)
#include <TargetConditionals.h>
#endif

namespace xc::app {

namespace {

constexpr const char* kLatestRelease = "https://api.github.com/repos/RafaelNGP/psbox-cloud-gaming/releases/latest";

// "v1.2.3" / "1.2" -> {1, 2, 3} / {1, 2, 0}; empty when it isn't a version.
std::vector<int> parts(const std::string& v) {
    size_t i = !v.empty() && (v[0] == 'v' || v[0] == 'V') ? 1 : 0;
    std::vector<int> out;
    while (out.size() < 3 && i < v.size() && v[i] >= '0' && v[i] <= '9') {
        int n = 0;
        while (i < v.size() && v[i] >= '0' && v[i] <= '9') n = n * 10 + (v[i++] - '0');
        out.push_back(n);
        if (i < v.size() && v[i] == '.') ++i;
    }
    if (!out.empty()) out.resize(3, 0);
    return out;
}

bool endsWith(const std::string& s, const std::string& suffix) {
    return s.size() >= suffix.size() && s.compare(s.size() - suffix.size(), suffix.size(), suffix) == 0;
}

bool containsPlatformTag(const std::string& name, const char* bracketed, const char* dotted,
                         const char* plainUpper, const char* plainLower) {
    if (bracketed && name.find(bracketed) != std::string::npos) return true;
    if (dotted && name.find(dotted) != std::string::npos) return true;
    if (plainUpper && name.find(plainUpper) != std::string::npos) return true;
    if (plainLower && name.find(plainLower) != std::string::npos) return true;
    return false;
}

bool isNamedPlatformAsset(const std::string& name, const char* bracketed, const char* dotted) {
    return (bracketed && name.find(bracketed) != std::string::npos) ||
           (dotted && name.find(dotted) != std::string::npos);
}

int scorePrimaryAsset(const std::string& name, UpdatePlatform platform) {
    switch (platform) {
    case UpdatePlatform::PS5:
        if (name == "PPSA99810.zip") return 3;
        if (isNamedPlatformAsset(name, "[PS5]", ".PS5.") && endsWith(name, ".zip")) return 2;
        if (containsPlatformTag(name, "[PS5]", ".PS5.", "PS5", "ps5") && endsWith(name, ".zip")) return 1;
        return 0;
    case UpdatePlatform::PS4:
        if (isNamedPlatformAsset(name, "[PS4]", ".PS4.") && endsWith(name, ".pkg")) return 2;
        if (containsPlatformTag(name, "[PS4]", ".PS4.", "PS4", "ps4") && endsWith(name, ".pkg")) return 1;
        return 0;
    case UpdatePlatform::MacOS:
        if (isNamedPlatformAsset(name, "[macOS]", ".macOS.") && endsWith(name, ".zip")) return 3;
        if (name.starts_with("PSBox-macOS-arm64-v") && endsWith(name, ".zip")) return 2;
        if (containsPlatformTag(name, "[macOS]", ".macOS.", "macOS", "macos") && endsWith(name, ".zip")) return 1;
        return 0;
    case UpdatePlatform::iOS:
        if (isNamedPlatformAsset(name, "[iOS]", ".iOS.") && endsWith(name, ".ipa")) return 3;
        if (name.starts_with("PSBox-iOS-arm64-") && endsWith(name, ".ipa")) return 2;
        if (containsPlatformTag(name, "[iOS]", ".iOS.", "iOS", "ios") && endsWith(name, ".ipa")) return 1;
        if (endsWith(name, ".ipa")) return 1;
        return 0;
    case UpdatePlatform::Linux:
        if (isNamedPlatformAsset(name, "[Linux]", ".Linux.") && endsWith(name, ".AppImage")) return 2;
        if (endsWith(name, ".AppImage")) return 1;
        return 0;
    case UpdatePlatform::Windows:
        if (isNamedPlatformAsset(name, "[Windows]", ".Windows.") && endsWith(name, ".zip")) return 2;
        if (containsPlatformTag(name, "[Windows]", ".Windows.", "Windows", "windows") && endsWith(name, ".zip"))
            return 1;
        return 0;
    case UpdatePlatform::Android:
        if (isNamedPlatformAsset(name, "[Android]", ".Android.") && endsWith(name, ".apk")) return 2;
        if (containsPlatformTag(name, "[Android]", ".Android.", "Android", "android") && endsWith(name, ".apk"))
            return 1;
        if (endsWith(name, ".apk")) return 1;
        return 0;
    case UpdatePlatform::Switch:
        if (isNamedPlatformAsset(name, "[Switch]", ".Switch.") && endsWith(name, ".nro")) return 3;
        if (containsPlatformTag(name, "[Switch]", ".Switch.", "Switch", "switch") && endsWith(name, ".nro"))
            return 2;
        if (endsWith(name, ".nro")) return 1;
        return 0;
    case UpdatePlatform::WebOS:
        if (isNamedPlatformAsset(name, "[webOS]", ".webOS.") && endsWith(name, ".ipk")) return 3;
        if (containsPlatformTag(name, "[webOS]", ".webOS.", "webOS", "webos") && endsWith(name, ".ipk"))
            return 2;
        if (endsWith(name, ".ipk")) return 1;
        return 0;
    }
    return 0;
}

int scoreSha256Asset(const std::string& name, UpdatePlatform platform) {
    if (!endsWith(name, ".sha256")) return 0;
    std::string base = name.substr(0, name.size() - 7);
    return scorePrimaryAsset(base, platform);
}

int scoreSigAsset(const std::string& name, UpdatePlatform platform) {
    if (!endsWith(name, ".sig")) return 0;
    std::string base = name.substr(0, name.size() - 4);
    return scorePrimaryAsset(base, platform);
}

}  // namespace

UpdatePlatform currentUpdatePlatform() {
    if (platform::isPS5()) return UpdatePlatform::PS5;
    if (platform::isPS4()) return UpdatePlatform::PS4;
#if defined(__SWITCH__)
    return UpdatePlatform::Switch;
#elif defined(XC_TARGET_WEBOS)
    return UpdatePlatform::WebOS;
#elif defined(__ANDROID__)
    return UpdatePlatform::Android;
#elif defined(_WIN32)
    return UpdatePlatform::Windows;
#elif defined(__APPLE__)
#if defined(TARGET_OS_IPHONE) && TARGET_OS_IPHONE
    return UpdatePlatform::iOS;
#else
    return UpdatePlatform::MacOS;
#endif
#else
    return UpdatePlatform::Linux;
#endif
}

bool isNewerVersion(const std::string& tag, const std::string& current) {
    auto a = parts(tag), b = parts(current);
    return !a.empty() && !b.empty() && a > b;
}

bool assetFilenameMatchesReleaseTag(const std::string& assetName, const std::string& tag) {
    auto tagParts = parts(tag);
    if (tagParts.empty() || assetName.empty()) return true;
    // Scan for an embedded version marker like "-v2.0.1", "_v2.0.1", or "_2.0.1_" (e.g. webOS .ipk).
    for (size_t i = 0; i + 2 < assetName.size(); ++i) {
        if (assetName[i] != '-' && assetName[i] != '_') continue;
        size_t verStart = i + 1;
        const bool hasV = (assetName[verStart] == 'v' || assetName[verStart] == 'V');
        if (hasV) ++verStart;
        if (verStart >= assetName.size() || !std::isdigit(static_cast<unsigned char>(assetName[verStart]))) continue;
        size_t j = verStart;
        int dots = 0;
        while (j < assetName.size() &&
               (std::isdigit(static_cast<unsigned char>(assetName[j])) || assetName[j] == '.')) {
            if (assetName[j] == '.') ++dots;
            ++j;
        }
        std::string candidate = assetName.substr(verStart, j - verStart);
        while (!candidate.empty() && candidate.back() == '.') {
            candidate.pop_back();
            --dots;
        }
        if (dots < 1) continue;
        // Without a leading 'v', require at least major.minor.patch (2 dots) and a clean boundary
        // so architecture/date tokens cannot match as versions.
        if (!hasV && dots < 2) continue;
        const size_t boundaryPos = verStart + candidate.size();
        if (boundaryPos < assetName.size()) {
            const char b = assetName[boundaryPos];
            if (b != '.' && b != '-' && b != '_') continue;
        }
        auto assetParts = parts(candidate);
        if (!assetParts.empty()) return assetParts == tagParts;
    }
    return true;
}

std::string contentVersionOf(const std::string& version) {
    auto p = parts(version);
    if (p.empty() || p[0] > 99 || p[1] > 9 || p[2] > 99) return {};
    char out[16];
    std::snprintf(out, sizeof out, "%02d.%d%02d.000", p[0], p[1], p[2]);
    return out;
}

bool selectReleaseAsset(const std::string& releaseJson, UpdatePlatform platform, Release& out, std::string& err) {
    auto j = json::parse(releaseJson);
    if (!j || (*j)["tag_name"].str().empty()) {
        err = "no release in the answer";
        return false;
    }
    out = {};
    out.tag = (*j)["tag_name"].str();
    out.notes = (*j)["body"].str();
    out.platform = platform;

    int bestPrimaryScore = 0;
    int bestShaScore = 0;
    int bestSigScore = 0;

    const auto& assets = (*j)["assets"];
    for (size_t i = 0; i < assets.size(); ++i) {
        const auto& a = assets[i];
        std::string name = a["name"].str();
        std::string label = a["label"].str();
        std::string url = a["browser_download_url"].str();
        if (name.empty() && label.empty()) continue;

        // Skip stale version-mismatched artifacts (e.g. a v2.0.1 APK attached to v2.0.2)
        // so the updater never prompts to install an older package or picks it over a matching one.
        const std::string& effectiveName = !name.empty() ? name : label;
        if (!assetFilenameMatchesReleaseTag(effectiveName, out.tag) ||
            (!label.empty() && !assetFilenameMatchesReleaseTag(label, out.tag))) {
            continue;
        }

        int pScore = scorePrimaryAsset(name, platform);
        if (pScore == 0 && !label.empty()) pScore = scorePrimaryAsset(label, platform);
        if (pScore > bestPrimaryScore) {
            bestPrimaryScore = pScore;
            out.zipUrl = url;
            out.zipSize = static_cast<long>(a["size"].asInt(-1));
            out.assetName = effectiveName;
            continue;
        }

        int shaScore = scoreSha256Asset(name, platform);
        if (shaScore == 0 && !label.empty()) shaScore = scoreSha256Asset(label, platform);
        if (shaScore > bestShaScore) {
            bestShaScore = shaScore;
            out.sha256Url = url;
            continue;
        }

        int sigScore = scoreSigAsset(name, platform);
        if (sigScore == 0 && !label.empty()) sigScore = scoreSigAsset(label, platform);
        if (sigScore > bestSigScore) {
            bestSigScore = sigScore;
            out.sigUrl = url;
            continue;
        }
    }
    return true;
}

bool findLatestRelease(Release& out, std::string& err, const std::string& feedUrl, UpdatePlatform platform) {
    net::Request req;
    req.url = feedUrl.empty() ? kLatestRelease : feedUrl;
    // A renamed repository answers 301: v1.6.3 and older never followed it and
    // stopped finding releases after the rename to psbox-cloud-gaming (#409).
    req.followRedirects = true;
    req.headers = {{"Accept", "application/vnd.github+json"}, {"User-Agent", "PSBox-Cloud-Gaming"}};
    req.timeoutMs = 10000;
    auto r = net::perform(req);
    if (!r.ok()) {
        err = r.status ? "HTTP " + std::to_string(r.status) : r.error;
        return false;
    }
    if (!selectReleaseAsset(r.body, platform, out, err)) {
        return false;
    }
    // If a custom test feed only provides PS5 assets (e.g. xcloud-cli self-update on a desktop host),
    // fall back to PS5 asset selection when no asset matched the host platform.
    if (!feedUrl.empty() && out.zipUrl.empty() && platform != UpdatePlatform::PS5) {
        Release ps5Out;
        std::string ps5Err;
        if (selectReleaseAsset(r.body, UpdatePlatform::PS5, ps5Out, ps5Err) && !ps5Out.zipUrl.empty()) {
            out = std::move(ps5Out);
        }
    }
    return true;
}

std::string filterReleaseNotes(const std::string& notes, const std::string& langCode) {
    if (notes.empty()) return {};

    struct Section {
        std::string tag;
        std::string content;
    };
    std::vector<Section> sections;

    size_t pos = 0;
    while (pos < notes.size()) {
        size_t commentStart = notes.find("<!--", pos);
        if (commentStart == std::string::npos) break;

        size_t commentEnd = notes.find("-->", commentStart + 4);
        if (commentEnd == std::string::npos) break;

        size_t p = commentStart + 4;
        while (p < commentEnd && (notes[p] == ' ' || notes[p] == '\t' || notes[p] == '\r' || notes[p] == '\n')) ++p;

        if (p + 4 <= commentEnd &&
            (notes[p] == 'L' || notes[p] == 'l') &&
            (notes[p+1] == 'A' || notes[p+1] == 'a') &&
            (notes[p+2] == 'N' || notes[p+2] == 'n') &&
            (notes[p+3] == 'G' || notes[p+3] == 'g')) {
            p += 4;
            while (p < commentEnd && (notes[p] == ' ' || notes[p] == '\t')) ++p;
            if (p < commentEnd && notes[p] == ':') {
                ++p;
                while (p < commentEnd && (notes[p] == ' ' || notes[p] == '\t')) ++p;
                size_t tagStart = p;
                while (p < commentEnd && notes[p] != ' ' && notes[p] != '\t' && notes[p] != '\r' && notes[p] != '\n' && notes[p] != '-') {
                    ++p;
                }
                if (p < commentEnd && notes[p] == '-' && p + 1 < commentEnd && notes[p+1] != '-') {
                    ++p;
                    while (p < commentEnd && notes[p] != ' ' && notes[p] != '\t' && notes[p] != '\r' && notes[p] != '\n' && notes[p] != '-') {
                        ++p;
                    }
                }
                std::string tag;
                for (size_t ti = tagStart; ti < p; ++ti) {
                    char c = notes[ti];
                    if (c == '_') c = '-';
                    tag += static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
                }

                if (!tag.empty()) {
                    if (!sections.empty()) {
                        sections.back().content = notes.substr(pos, commentStart - pos);
                    }
                    sections.push_back({tag, {}});
                    pos = commentEnd + 3;
                    continue;
                }
            }
        }
        pos = commentEnd + 3;
    }

    if (sections.empty()) {
        return notes;
    }

    sections.back().content = notes.substr(pos);

    auto trim = [](std::string s) -> std::string {
        while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r' || s.back() == '\n')) {
            s.pop_back();
        }
        size_t lead = 0;
        while (lead < s.size() && (s[lead] == ' ' || s[lead] == '\t' || s[lead] == '\r' || s[lead] == '\n')) {
            ++lead;
        }
        return lead > 0 ? s.substr(lead) : s;
    };

    for (auto& sec : sections) {
        sec.content = trim(sec.content);
    }

    std::string primaryCode;
    for (char c : langCode) {
        if (c == '-' || c == '_') break;
        primaryCode += static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    }
    std::string fullCode;
    for (char c : langCode) {
        if (c == '_') c = '-';
        fullCode += static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    }

    auto findSec = [&](const std::string& t) -> const Section* {
        for (const auto& sec : sections) {
            if (sec.tag == t) return &sec;
        }
        return nullptr;
    };

    if (!fullCode.empty()) {
        if (auto* s = findSec(fullCode)) return s->content;
    }
    if (!primaryCode.empty()) {
        if (auto* s = findSec(primaryCode)) return s->content;
    }
    if (auto* s = findSec("EN")) return s->content;
    if (auto* s = findSec("EN-US")) return s->content;

    return sections[0].content;
}

bool shouldRecheckUpdate(uint64_t nowMs, uint64_t lastAttemptMs, bool lastSucceeded, int consecutiveFailures) {
    if (lastAttemptMs == 0) return true;
    if (nowMs < lastAttemptMs) return false;
    const uint64_t elapsed = nowMs - lastAttemptMs;
    if (lastSucceeded) {
        constexpr uint64_t kSuccessIntervalMs = 6ULL * 3600ULL * 1000ULL;  // 6 hours
        return elapsed >= kSuccessIntervalMs;
    }
    const int exp = consecutiveFailures <= 1 ? 0 : (consecutiveFailures - 1 > 4 ? 4 : consecutiveFailures - 1);
    uint64_t backoffMs = (5ULL * 60ULL * 1000ULL) << exp;  // 5m, 10m, 20m, 40m, 80m -> capped at 60m
    constexpr uint64_t kMaxBackoffMs = 60ULL * 60ULL * 1000ULL;
    if (backoffMs > kMaxBackoffMs) backoffMs = kMaxBackoffMs;
    return elapsed >= backoffMs;
}

}  // namespace xc::app

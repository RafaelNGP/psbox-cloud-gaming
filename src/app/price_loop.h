// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP
#pragma once

#include "platform/platform.h"
#include "util/json.h"

#include <cmath>
#include <cstdio>
#include <cstdint>
#include <map>
#include <string>

namespace xc::app {

struct CachedPriceEntry {
    double list = 0;
    double msrp = 0;
    std::string cur;
    int64_t t = 0;
};

inline constexpr int64_t kPriceTtlSeconds = 24 * 3600;

void setPriceSyncPaused(bool paused);

inline void appendPriceNumber(std::string& out, double num) {
    char buf[32];
    if (std::isfinite(num) && num == std::floor(num) && std::fabs(num) < 9.007199254740992e15)
        std::snprintf(buf, sizeof buf, "%lld", static_cast<long long>(num));
    else
        std::snprintf(buf, sizeof buf, "%.17g", num);
    out += buf;
}

inline bool writePricesCacheFile(const std::string& path, const std::string& market, const std::string& language,
                                 const std::map<std::string, CachedPriceEntry>& cache) {
    std::string out;
    out.reserve(cache.size() * 88 + 96);
    out += "{\"entries\":{";
    bool first = true;
    for (const auto& [id, p] : cache) {
        if (!first) out += ',';
        first = false;
        out += '"';
        json::appendEscaped(out, id);
        out += "\":{\"cur\":\"";
        json::appendEscaped(out, p.cur);
        out += "\",\"list\":";
        appendPriceNumber(out, p.list);
        out += ",\"msrp\":";
        appendPriceNumber(out, p.msrp);
        out += ",\"t\":";
        char tbuf[32];
        std::snprintf(tbuf, sizeof tbuf, "%lld", static_cast<long long>(p.t));
        out += tbuf;
        out += '}';
    }
    out += "},\"language\":\"";
    json::appendEscaped(out, language);
    out += "\",\"market\":\"";
    json::appendEscaped(out, market);
    out += "\"}";
    return platform::writeFileAtomic(path, out);
}

inline bool readPricesCacheFile(const std::string& path, const std::string& market, const std::string& language,
                                int64_t now, std::map<std::string, CachedPriceEntry>& cache) {
    cache.clear();
    std::string text;
    if (!platform::readFile(path, text)) return false;
    auto saved = json::parse(text);
    std::string().swap(text);
    // Legacy caches have no market and cannot establish a regional offer.
    if (!saved || (*saved)["market"].str() != market || (*saved)["language"].str() != language) return false;
    for (const auto& [id, v] : (*saved)["entries"].members()) {
        int64_t ts = v["t"].asInt();
        if (now - ts > kPriceTtlSeconds) continue;
        double list = v["list"].asNumber();
        if (list < 0.005) continue;
        cache[id] = {list, v["msrp"].asNumber(), v["cur"].str(), ts};
    }
    return true;
}

}  // namespace xc::app

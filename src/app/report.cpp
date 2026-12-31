// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP
#include "app/report.h"
#include "net/http.h"
#include "platform/platform.h"
#include "util/json.h"
#include "util/fs.h"
#include <algorithm>
#include "util/log.h"

#include <cstdio>
#include <mutex>

#include <cctype>
#include <cstring>
#include <set>
#include <unordered_map>

namespace xc::app::report {

namespace {

constexpr const char* kForm =
    "https://github.com/RafaelNGP/psbox-cloud-gaming/issues/new?template=bug_report.yml";
constexpr const char* kSessionStart = "=== PSBox Cloud Gaming starting ===";

// A query value: unreserved characters and a few safe ones as they are,
// space as '+', the rest percent-encoded.
std::string encode(const std::string& s) {
    static const char* hex = "0123456789ABCDEF";
    std::string out;
    for (unsigned char c : s) {
        if (std::isalnum(c) || (c && std::strchr("-_.~:/@!$'()*,;", c))) out += static_cast<char>(c);
        else if (c == ' ') out += '+';
        else out += '%', out += hex[c >> 4], out += hex[c & 15];
    }
    return out;
}

bool isTokenChar(char c) { return std::isalnum(static_cast<unsigned char>(c)) || c == '-' || c == '_' || c == '.' || c == '='; }

bool iequalsAt(const std::string& s, size_t pos, std::string_view lit) {
    if (pos + lit.size() > s.size()) return false;
    for (size_t k = 0; k < lit.size(); ++k) {
        if (std::tolower(static_cast<unsigned char>(s[pos + k])) !=
            std::tolower(static_cast<unsigned char>(lit[k])))
            return false;
    }
    return true;
}

bool isValueStop(char c) {
    return std::isspace(static_cast<unsigned char>(c)) || c == '&' || c == '"' || c == '\'' ||
           c == ',' || c == ';' || c == ')' || c == '}' || c == ']' || c == '>';
}

}  // namespace

std::string sanitize(const std::string& text, const std::vector<std::string>& privateWords) {
    std::string s = text;
    for (const auto& w : privateWords) {
        if (w.size() < 3) continue;
        for (size_t at = s.find(w); at != std::string::npos; at = s.find(w, at + 6)) s.replace(at, w.size(), "<name>");
    }
    std::string out;
    out.reserve(s.size());
    static constexpr std::string_view kSecretKeys[] = {
        "authorization", "access_token", "refresh_token", "id_token",
        "accesstoken", "refreshtoken", "idtoken", "clienttoken", "client_token",
        "sessiontoken", "session_token", "xblauthorization", "psbox_token",
        "x-psbox-token", "x-auth-token", "token",
        "device_key", "code_verifier", "gfnjwt",
        "device_code", "user_code", "password", "secret", "set-cookie",
        "cookie", "xuid", "gamertag", "a=ice-pwd", "a=ice-ufrag",
    };
    for (size_t i = 0; i < s.size();) {
        // Bearer <token>
        if ((i == 0 || !std::isalnum(static_cast<unsigned char>(s[i - 1]))) && iequalsAt(s, i, "bearer ")) {
            out += "Bearer <token>";
            i += 7;
            while (i < s.size() && s[i] == ' ') ++i;
            while (i < s.size() && !isValueStop(s[i])) ++i;
            continue;
        }
        // GFNJWT <token>
        if ((i == 0 || !std::isalnum(static_cast<unsigned char>(s[i - 1]))) && iequalsAt(s, i, "gfnjwt ")) {
            out += "GFNJWT <token>";
            i += 7;
            while (i < s.size() && s[i] == ' ') ++i;
            while (i < s.size() && !isValueStop(s[i])) ++i;
            continue;
        }
        // ICE candidate:<...>
        if ((i == 0 || !std::isalnum(static_cast<unsigned char>(s[i - 1]))) && iequalsAt(s, i, "candidate:")) {
            out += "candidate:<redacted>";
            i += 10;
            while (i < s.size() && s[i] != '\n' && s[i] != '\r') ++i;
            continue;
        }
        // Sensitive key=value or key: value pairs (keeps key and surrounding context intact).
        if (i == 0 || (!std::isalnum(static_cast<unsigned char>(s[i - 1])) && s[i - 1] != '_')) {
            bool matchedKey = false;
            for (auto key : kSecretKeys) {
                if (!iequalsAt(s, i, key)) continue;
                size_t j = i + key.size();
                if (j < s.size() && (s[j] == '"' || s[j] == '\'')) ++j;
                while (j < s.size() && s[j] == ' ') ++j;
                if (j >= s.size() || (s[j] != '=' && s[j] != ':')) continue;
                char sep = s[j++];
                while (j < s.size() && s[j] == ' ') ++j;
                char quote = (j < s.size() && (s[j] == '"' || s[j] == '\'')) ? s[j++] : '\0';
                // Skip value up to closing quote or delimiter.
                if (quote) {
                    while (j < s.size() && s[j] != quote && s[j] != '\n') ++j;
                    if (j < s.size() && s[j] == quote) ++j;
                } else {
                    if (key == "authorization" &&
                        (iequalsAt(s, j, "bearer ") || iequalsAt(s, j, "basic ") ||
                         iequalsAt(s, j, "xbl3.0 ") || iequalsAt(s, j, "gfnjwt "))) {
                        while (j < s.size() && !isValueStop(s[j])) ++j;
                        while (j < s.size() && s[j] == ' ') ++j;
                    }
                    while (j < s.size() && !isValueStop(s[j])) ++j;
                }
                out.append(s, i, key.size());
                out += sep;
                out += "<redacted>";
                i = j;
                matchedKey = true;
                break;
            }
            if (matchedKey) continue;
        }
        // Strip URL query strings (keep scheme://host/path for debugging, hide ?params).
        if (iequalsAt(s, i, "https://") || iequalsAt(s, i, "http://")) {
            size_t j = i;
            size_t q = std::string::npos;
            while (j < s.size() && !std::isspace(static_cast<unsigned char>(s[j])) &&
                   s[j] != '"' && s[j] != '\'' && s[j] != ')' && s[j] != '>' && s[j] != ',') {
                if (s[j] == '?' && q == std::string::npos) q = j;
                ++j;
            }
            if (q != std::string::npos) {
                out.append(s, i, q - i);
                out += "?<redacted>";
                i = j;
                continue;
            }
        }
        // Redact OS username in /home/<user>/, /Users/<user>/, or \Users\<user>\.
        if (iequalsAt(s, i, "/home/") || iequalsAt(s, i, "/users/") || iequalsAt(s, i, "\\users\\")) {
            size_t prefixLen = iequalsAt(s, i, "/home/") ? 6 : 7;
            char slash = s[i];
            size_t u = i + prefixLen;
            size_t end = u;
            while (end < s.size() && s[end] != '/' && s[end] != '\\' && !std::isspace(static_cast<unsigned char>(s[end])))
                ++end;
            if (end > u) {
                out.append(s, i, prefixLen);
                out += "<user>";
                i = end;
                if (i < s.size() && s[i] == slash) {
                    out += slash;
                    ++i;
                }
                continue;
            }
        }
        // A token: "eyJ..." (JWT) or what follows "XBL3.0 x=" (case-insensitive).
        if (s.compare(i, 3, "eyJ") == 0 || iequalsAt(s, i, "xbl3.0 x=")) {
            size_t j = i + (iequalsAt(s, i, "xbl3.0 x=") ? 9 : 3);
            while (j < s.size() && (isTokenChar(s[j]) || s[j] == ';')) ++j;
            out += "<token>";
            i = j;
            continue;
        }
        // An IPv4 address: four numbers with dots, not part of a longer number.
        if (std::isdigit(static_cast<unsigned char>(s[i])) && (i == 0 || !std::isalnum(static_cast<unsigned char>(s[i - 1])))) {
            size_t j = i;
            int parts = 0;
            while (parts < 4) {
                size_t k = j;
                while (k < s.size() && std::isdigit(static_cast<unsigned char>(s[k])) && k - j < 3) ++k;
                if (k == j) break;
                ++parts;
                j = k;
                if (parts < 4 && j < s.size() && s[j] == '.') ++j;
                else break;
            }
            if (parts == 4 && (j >= s.size() || !std::isdigit(static_cast<unsigned char>(s[j])))) {
                out += "<ip>";
                i = j;
                continue;
            }
        }
        // A long hexadecimal id (24+ digits).
        if (std::isxdigit(static_cast<unsigned char>(s[i])) && (i == 0 || !std::isalnum(static_cast<unsigned char>(s[i - 1])))) {
            size_t j = i;
            while (j < s.size() && std::isxdigit(static_cast<unsigned char>(s[j]))) ++j;
            if (j - i >= 24 && (j >= s.size() || !std::isalnum(static_cast<unsigned char>(s[j])))) {
                out += "<id>";
                i = j;
                continue;
            }
        }
        out += s[i++];
    }
    // E-mail addresses: the word around an '@' with a dot after it.
    for (size_t at = out.find('@'); at != std::string::npos; at = out.find('@', at + 1)) {
        size_t a = at, b = at + 1;
        while (a > 0 && (isTokenChar(out[a - 1]) || out[a - 1] == '+')) --a;
        while (b < out.size() && isTokenChar(out[b])) ++b;
        if (a < at && out.find('.', at) < b) {
            out.replace(a, b - a, "<email>");
            at = a;
        }
    }
    return out;
}

std::string logExcerpt(const std::string& logText, bool previousSession, size_t lastLines) {
    // The sessions' starts; the one wanted runs to the next (or the end).
    std::vector<size_t> starts;
    for (size_t at = logText.find(kSessionStart); at != std::string::npos; at = logText.find(kSessionStart, at + 1)) {
        size_t lineStart = logText.rfind('\n', at);
        starts.push_back(lineStart == std::string::npos ? 0 : lineStart + 1);
    }
    if (starts.empty()) starts.push_back(0);
    size_t idx = starts.size() - 1;
    if (previousSession) {
        if (starts.size() < 2) return {};
        idx = starts.size() - 2;
    }
    size_t from = starts[idx], to = idx + 1 < starts.size() ? starts[idx + 1] : logText.size();
    std::vector<std::string> lines;
    for (size_t at = from; at < to;) {
        size_t nl = logText.find('\n', at);
        if (nl == std::string::npos || nl > to) nl = to;
        if (nl > at) lines.push_back(logText.substr(at, nl - at));
        at = nl + 1;
    }
    // The first line (the version's start), warnings and errors, the game
    // sessions' summaries, and the
    // last lines; in order, each once, each at most 160 characters.
    std::set<size_t> keep;
    for (size_t i = 0; i < lines.size(); ++i)
        if (i == 0 || lines[i].find("[E]") != std::string::npos || lines[i].find("[W]") != std::string::npos ||
            lines[i].find("session summary:") != std::string::npos || lines[i].find("crash:") != std::string::npos ||
            lines[i].find("network test:") != std::string::npos || lines[i].find("sign-in check:") != std::string::npos ||
            lines[i].find("library delta:") != std::string::npos ||
            i + lastLines >= lines.size())
            keep.insert(i);
    std::string out;
    size_t last = 0;
    for (size_t i : keep) {
        if (!out.empty() && i > last + 1) out += "...\n";
        out += lines[i].substr(0, 160) + "\n";
        last = i;
    }
    return out;
}

std::string issueUrl(const Info& info, size_t maxLength) {
    std::string what = info.what;
    if (!info.crash.empty() && what.find(info.crash) == std::string::npos) {
        if (!what.empty()) what += "\n";
        what += info.crash;
    }
    if ((!info.crash.empty() || what.find("crash:") != std::string::npos) && !info.release.empty() &&
        what.find(info.release) == std::string::npos) {
        what += " (v" + info.release + ")";
    }
    std::string head = std::string(kForm) + "&title=" + encode(info.title) + "&what=" + encode(what);
    if (!info.platform.empty()) head += "&platform=" + encode(info.platform);
    head += "&release=" + encode(info.release) + "&firmware=" + encode(info.firmware) + "&log=";
    // The log's end matters most: whole lines are dropped from its start
    // until the link fits. Preserve the [Platform: ...] header if present.
    std::string log = info.log;
    std::string platHeader;
    if (log.rfind("[Platform:", 0) == 0) {
        size_t nl = log.find('\n');
        if (nl != std::string::npos) {
            platHeader = log.substr(0, nl + 1);
            log = log.substr(nl + 1);
        }
    } else if (!info.platform.empty()) {
        platHeader = "[Platform: " + info.platform + "]\n";
    }
    if (log.size() > maxLength) {
        size_t start = log.size() - maxLength;
        size_t nl = log.find('\n', start);
        if (nl != std::string::npos) {
            log = "...\n" + log.substr(nl + 1);
        } else {
            log = "...\n" + log.substr(start);
        }
    }
    for (;;) {
        std::string fullLog = platHeader + log;
        std::string url = head + encode(fullLog);
        if (url.size() <= maxLength || log.empty()) return url.size() <= maxLength ? url : head + encode(platHeader);
        size_t nl = log.find('\n', log.compare(0, 4, "...\n") == 0 ? 4 : 0);
        log = nl == std::string::npos ? std::string() : "...\n" + log.substr(nl + 1);
    }
}

std::string shorten(const std::string& text, size_t maxBytes) {
    if (text.size() <= maxBytes) return text;
    size_t n = maxBytes;
    while (n > 0 && (static_cast<unsigned char>(text[n]) & 0xC0) == 0x80) --n;  // a continuation byte
    return text.substr(0, n);
}

}  // namespace xc::app::report

namespace xc::app::report {
namespace {

std::mutex automaticMutex;
std::unordered_map<std::string, uint64_t> lastUiErrorMs;
unsigned sessionUiErrorCount = 0;
constexpr size_t kPendingLimit = 32;
constexpr size_t kLogLimit = 4 * 1024 * 1024;
constexpr size_t kQueueLimit = 24 * 1024 * 1024;

std::string sessionAttachment(const std::string& path, const std::vector<std::string>& privateWords) {
    uint64_t size = 0;
    std::string raw;
    if (!fs::fileSize(path, size) || size == 0 || size > kLogLimit ||
        !platform::readFile(path, raw) || raw.size() > kLogLimit) return {};
    std::string out;
    size_t start = 0;
    while (start < raw.size()) {
        const auto end = raw.find('\n', start);
        const auto line = raw.substr(start, end == std::string::npos ? end : end - start);
        auto lower = line;
        for (char& ch : lower) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
        // Only drop whole lines for raw clipboard/account dumps; everything else is
        // sanitized inline so diagnostic context (URLs, HTTP errors, handles) stays intact.
        constexpr std::string_view dropLine[] = {
            "clipboard", "account record",
        };
        const bool hide = std::any_of(std::begin(dropLine), std::end(dropLine),
                                      [&](auto word) { return lower.find(word) != std::string::npos; });
        if (hide) {
            out += line.substr(0, std::min<size_t>(8, line.size())) + " [redacted: sensitive log entry]";
        } else {
            out += sanitize(line, privateWords);
        }
        if (end == std::string::npos) break;
        out += '\n';
        start = end + 1;
    }
    return out.size() <= kLogLimit ? out : std::string{};
}
std::string automaticPath() { return platform::dataDir() + "/pending-reports.json"; }

json::Value::Array pendingReports() {
    std::string text;
    if (!platform::readFile(automaticPath(), text) || text.size() > kQueueLimit) return {};
    const auto parsed = json::parse(text);
    return parsed && parsed->isArray() ? parsed->items() : json::Value::Array{};
}

void saveReports(const json::Value::Array& pending) {
    if (pending.empty()) std::remove(automaticPath().c_str());
    else if (!platform::writeFileAtomic(automaticPath(), json::Value(pending).dump()))
        XC_LOGW("automatic reports: could not save pending reports");
}

}  // namespace

SessionHeaderInfo parseSessionHeader(std::string_view logText) {
    SessionHeaderInfo info;
    size_t pos = 0;
    size_t lines = 0;
    const size_t limit = std::min<size_t>(logText.size(), 4096);
    while (pos < limit && lines < 12) {
        const size_t nl = logText.find('\n', pos);
        const size_t end = (nl == std::string_view::npos || nl > limit) ? limit : nl;
        const std::string_view line = logText.substr(pos, end - pos);
        if (line.find(kSessionStart) != std::string_view::npos) {
            info.hasOfficialBanner = true;
        }
        if (info.release.empty()) {
            const size_t tag = line.find("PSBox ");
            if (tag != std::string_view::npos) {
                const size_t vStart = tag + 6;
                const size_t bPos = line.find(" (build ", vStart);
                if (bPos != std::string_view::npos && bPos > vStart &&
                    std::isdigit(static_cast<unsigned char>(line[vStart]))) {
                    const std::string_view ver = line.substr(vStart, bPos - vStart);
                    const bool valid = std::all_of(ver.begin(), ver.end(), [](unsigned char c) {
                        return std::isalnum(c) || c == '.' || c == '_' || c == '-';
                    });
                    if (valid) info.release.assign(ver);
                }
            }
        }
        if (nl == std::string_view::npos || nl >= limit) break;
        pos = nl + 1;
        ++lines;
    }
    return info;
}

void queueAutomatic(std::string_view kind, std::string_view stage, std::string_view context,
                    const std::string& logPath, const std::vector<std::string>& privateWords) {
    static const std::string_view knownStages[] = {
        "splash", "sign-in", "home", "game page", "launching", "streaming", "error", "settings", "updating",
        "return to catalog", "catalog render", "catalog present", "loft",
    };
    std::string_view safeStage = "unknown";
    for (auto name : knownStages) {
        if (stage == name || (name == "streaming" && stage.starts_with("streaming ")) ||
            (name == "launching" && stage.starts_with("starting "))) {
            safeStage = name;
            break;
        }
    }
    const char* safeKind = kind == "stalled" ? "stall" : kind.starts_with("signal ") ? "signal" :
                           kind == "uncaught exception" ? "exception" : kind == "ui-error" ? "ui-error" : "crash";
    if (std::string_view(safeKind) == "ui-error") {
        // Expected user, account, region, or network errors are not app bugs;
        // do not flood the anonymous bug-report collector with them.
        static constexpr std::string_view kNoisePatterns[] = {
            "code=NoEntitlement",
            "Auth Status Code: NoEntitlement",
            "ENTITLEMENT_FAILURE_STATUS",
            "8A910006",
            "STREAMING_NOT_ALLOWED_IN_LIMITED_MODE",
            "8A91000D",
            "code=CloudHoursExhausted",
            "code=DuplicateSessionRequest",
            "code=DeviceTypeNotAllowed",
            "code=OfferingDoesNotContainTitle",
            "code=OfferingAccessDenied",
            "code=InvalidCountry",
            "KickForOutOfStreamingTime",
            "KickForStopCommand",
            "KickForAppError",
            "KickForInactivity",
            "KickForNewSession",
            "the game closed on the server",
            "ContentOffline",
            "Server allocation failed",
            "AddAndSignInUserV2Command",
            "WaitingForServerToRegister",
            "HTTP 403 InvalidCountry",
            "HTTP 429",
            "DNS lookup failed",
            "the sign-in code expired",
            "sign-in cancelled",
            "expired_token",
            "device_code' has already been used",
            "invalid_grant",
            "SSL - The operation timed out",
            "connect timed out",
            "certificate refused",
            "connect failed to",
            "TLS handshake with",
            "TLS read:",
            "TLS write:",
            "2148916222",
            "2148916227",
            "2148916233",
            "2148916235",
            "2148916236",
            "2148916237",
            "2148916238",
            "sign-in was declined",
            "authorization_declined",
            "user interaction is required",
        };
        for (auto pattern : kNoisePatterns) {
            if (context.find(pattern) != std::string_view::npos) return;
        }
        // Rate-limit ui-error reports per session so repeated "Retry" clicks do not flood the collector.
        static constexpr uint64_t kUiErrorStageCooldownMs = 10ull * 60ull * 1000ull;
        static constexpr unsigned kUiErrorSessionCap = 3;
        const uint64_t nowMs = platform::nowMs();
        {
            std::lock_guard<std::mutex> lock(automaticMutex);
            if (sessionUiErrorCount >= kUiErrorSessionCap) return;
            auto it = lastUiErrorMs.find(std::string(safeStage));
            if (it != lastUiErrorMs.end() && nowMs >= it->second && nowMs - it->second < kUiErrorStageCooldownMs) {
                return;
            }
            lastUiErrorMs[std::string(safeStage)] = nowMs;
            ++sessionUiErrorCount;
        }
    }
    std::string attachment = sessionAttachment(logPath, privateWords);
    if (std::string_view(safeKind) != "ui-error" && !attachment.empty()) {
        const SessionHeaderInfo hdr = parseSessionHeader(attachment);
        if (!hdr.hasOfficialBanner) {
            XC_LOGI("automatic report skipped: non-official session log");
            return;
        }
        if (!hdr.release.empty() && hdr.release != XC_APP_VERSION) {
            XC_LOGI("automatic report skipped: previous session was %s (current %s)",
                    hdr.release.c_str(), XC_APP_VERSION);
            return;
        }
    }
    uint8_t random[16];
    if (!platform::randomBytes(random, sizeof random)) return;
    char id[33];
    for (size_t i = 0; i < sizeof random; ++i) std::snprintf(id + i * 2, 3, "%02x", unsigned(random[i]));

    auto report = json::Value::object();
    report.set("id", id);
    report.set("kind", safeKind);
    report.set("stage", std::string(safeStage));
    report.set("platform", platform::reportPlatformName());
    report.set("release", XC_APP_VERSION);
    report.set("context", context.find("server ended the session (KickForStopCommand)") != std::string_view::npos
                              ? "server-stop" : "none");
    // Only known events leave the device. Raw lines may include account or network data.
    constexpr std::pair<std::string_view, const char*> checkpoints[] = {
        {"device_code' has already been used", "device-code-used"},
        {"sign-in failed: xCloud login failed: HTTP 403 InvalidCountry", "login-invalid-country"},
        {"sign-in failed: xCloud login failed: HTTP 429", "login-http-429"},
        {"invalid_grant", "invalid-grant"},
        {"device code poll: TLS read:", "device-code-timeout"},
        {"DNS lookup failed", "dns-failed"},
        {"server ended the session (KickForStopCommand)", "server-stop"},
        {"session stopped (ok)", "session-stopped"},
        {"post-stream: main loop returned to catalog", "catalog-entered"},
        {"post-stream: first catalog frame completed", "catalog-presented"},
        {"crash guard: the main loop has not run", "watchdog-stall"},
        {"certificate refused", "tls-clock"},
        {"TLS handshake with", "tls-handshake-failed"},
        {"connect failed to", "connect-failed"},
        {"2148916227", "account-banned"},
        {"2148916233", "account-no-profile"},
        {"2148916235", "account-region"},
        {"2148916236", "account-family"},
        {"2148916237", "account-family"},
        {"2148916238", "account-family"},
        {"sign-in was declined", "auth-declined"},
        {"authorization_declined", "auth-declined"},
    };
    std::vector<std::string> events;
    std::vector<std::string> logLines;
    std::string uiErrorLine;
    std::string lastErrorLine;
    while (!context.empty()) {
        auto end = context.find('\n');
        auto line = context.substr(0, end);
        for (const auto& [pattern, event] : checkpoints) {
            if (line.find(pattern) == std::string_view::npos) continue;
            if (events.empty() || events.back() != event) events.emplace_back(event);
            break;
        }
        constexpr std::string_view used = " [E] sign-in failed: HTTP 400 invalid_grant: AADSTS70000: The provided value for the input parameter 'device_code' has already been used.";
        constexpr std::string_view messages[] = {
            used,
            " [I] post-stream: main loop returned to catalog",
            " [I] post-stream: first catalog frame completed",
            " [I] session stopped (ok)",
            R"( [W] server disconnect: {"reason":"KickForStopCommand"})",
            " [W] device code poll: TLS read: SSL - The operation timed out (-26624)",
        };
        // Keep original xcloud.log lines with an exact, known message. Strip the
        // trailing OAuth trace fields and never upload arbitrary log text.
        const auto clock = line.substr(0, 8);
        bool timePrefix = clock.size() == 8;
        for (size_t digit = 0; digit < clock.size(); ++digit) {
            const bool valid = digit == 2 || digit == 5 ? clock[digit] == ':' :
                               clock[digit] >= '0' && clock[digit] <= '9';
            timePrefix = timePrefix && valid;
        }
        if (line.starts_with("crash: ")) {
            std::string safeCrash = shorten(sanitize(std::string(line), privateWords), 180);
            if (!safeCrash.empty()) logLines.emplace_back(std::move(safeCrash));
        } else if (line.starts_with("ui-error: ")) {
            std::string safeUiErr = shorten(sanitize(std::string(line), privateWords), 200);
            if (!safeUiErr.empty()) uiErrorLine = std::move(safeUiErr);
        } else if (timePrefix) {
            bool matchedExact = false;
            for (auto message : messages) {
                if (line.substr(8) == message || (message == used && line.substr(8).starts_with(message))) {
                    logLines.emplace_back(line.substr(0, 8 + message.size()));
                    matchedExact = true;
                    break;
                }
            }
            if (!matchedExact && line.substr(8).starts_with(" [E] ")) {
                std::string safeErr = shorten(sanitize(std::string("err: ") + std::string(line.substr(13)), privateWords), 160);
                if (!safeErr.empty()) lastErrorLine = std::move(safeErr);
            }
        }
        if (end == std::string_view::npos) break;
        context.remove_prefix(end + 1);
    }
    if (!uiErrorLine.empty()) {
        logLines.emplace_back(std::move(uiErrorLine));
    }
    if (!lastErrorLine.empty() && (std::string_view(safeKind) == "ui-error" || logLines.empty())) {
        logLines.emplace_back(std::move(lastErrorLine));
    }
    auto timeline = json::Value::array();
    const size_t first = events.size() > 12 ? events.size() - 12 : 0;
    for (size_t i = first; i < events.size(); ++i) timeline.push(events[i]);
    if (first < events.size()) report.set("events", timeline);
    std::string excerpt;
    for (size_t i = logLines.size() > 12 ? logLines.size() - 12 : 0; i < logLines.size(); ++i) {
        if (!excerpt.empty()) excerpt += '\n';
        excerpt += logLines[i];
    }
    if (!excerpt.empty()) report.set("log", excerpt);
    if (!attachment.empty())
        report.set("session_log", std::move(attachment));
    if (report.dump().size() > 8 * 1024 * 1024) report.set("session_log", "");
    std::lock_guard<std::mutex> lock(automaticMutex);
    auto pending = pendingReports();
    if (pending.size() >= kPendingLimit) pending.erase(pending.begin(), pending.end() - (kPendingLimit - 1));
    pending.push_back(std::move(report));
    while (pending.size() > 1 && json::Value(pending).dump().size() > kQueueLimit)
        pending.erase(pending.begin());
    saveReports(pending);
}

void sendAutomatic() {
    json::Value entry;
    {
        std::lock_guard<std::mutex> lock(automaticMutex);
        const auto pending = pendingReports();
        if (pending.empty()) return;
        entry = pending.front();
    }
    net::Request req;
    req.method = "POST";
    req.url = "https://psboxcloudgaming.duckdns.org:10443/v1/bug-reports";
    const std::string plat = entry["platform"].str().empty() ? platform::reportPlatformName() : entry["platform"].str();
    req.headers.emplace_back("Content-Type", "application/json");
    req.headers.emplace_back("User-Agent", std::string("PSBox-Cloud-Gaming/") + XC_APP_VERSION + " (" + plat + ")");
    req.headers.emplace_back("X-PSBox-Platform", plat);
    req.body = entry.dump();
    req.timeoutMs = 15000;
    req.trackTlsProblem = false;
    const auto response = net::perform(req);
    if (response.status != 204 && response.status != 400) return;
    std::lock_guard<std::mutex> lock(automaticMutex);
    auto pending = pendingReports();
    if (!pending.empty() && pending.front()["id"].str() == entry["id"].str()) {
        pending.erase(pending.begin());
        saveReports(pending);
    }
}

void clearAutomatic() {
    std::lock_guard<std::mutex> lock(automaticMutex);
    lastUiErrorMs.clear();
    sessionUiErrorCount = 0;
    saveReports({});
}

}  // namespace xc::app::report

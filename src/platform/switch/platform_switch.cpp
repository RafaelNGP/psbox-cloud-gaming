// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP
// Nintendo Switch platform layer (devkitA64 + libnx).
#include "platform/platform.h"
#include "platform/toasts.h"
#include "util/fs.h"
#include "util/log.h"

#include <switch.h>

#include <ifaddrs.h>
#include <arpa/inet.h>
#include <net/if.h>
#include <netdb.h>
#include <netinet/in.h>
#include <poll.h>
#include <pthread.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <random>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

extern "C" int __real_getaddrinfo(const char* node, const char* service, const struct addrinfo* hints,
                                  struct addrinfo** res);
extern "C" void __real_freeaddrinfo(struct addrinfo* res);
extern "C" int __real_poll(struct pollfd* fds, nfds_t nfds, int timeout);
extern "C" ssize_t __real_recvfrom(int sockfd, void* buf, size_t len, int flags,
                                   struct sockaddr* src_addr, socklen_t* addrlen);
extern "C" ssize_t __real_sendto(int sockfd, const void* buf, size_t len, int flags,
                                 const struct sockaddr* dest_addr, socklen_t addrlen);
extern "C" ssize_t __real_read(int fd, void* buf, size_t count);
extern "C" ssize_t __real_write(int fd, const void* buf, size_t count);
extern "C" int __real_close(int fd);

namespace xc::platform {

namespace {

bool g_inited = false;
bool g_romfsOk = false;
bool g_nifmOk = false;
bool g_socketOk = false;
bool g_setsysOk = false;
bool g_csrngOk = false;

std::string g_dataDir = "sdmc:/switch/psbox";
std::string g_dataDirNote;
bool g_dataDirWritable = true;
int g_dataDirErrno = 0;
std::string g_fwVersion;
std::string g_serialNumber;

std::atomic<bool> g_forceHandheldSet{false};
std::atomic<bool> g_forceHandheldVal{true};

// Software keyboard state (libnx swkbdShow is synchronous/modal).
KeyboardStatus g_kbdPendingStatus = KeyboardStatus::Closed;
std::string g_kbdResult;

bool probeDirWritable(const std::string& dir, int& outErrno) {
    outErrno = 0;
    xc::fs::makeDirs(dir);
    const std::string probe = dir + "/.write_probe";
    FILE* f = std::fopen(probe.c_str(), "wb");
    if (!f) {
        outErrno = errno;
        return false;
    }
    std::fclose(f);
    std::remove(probe.c_str());
    return true;
}

}  // namespace

bool init() {
    if (g_inited) return true;
    g_inited = true;

    const Result rcRomfs = romfsInit();
    g_romfsOk = R_SUCCEEDED(rcRomfs);

    const Result rcNifm = nifmInitialize(NifmServiceType_User);
    g_nifmOk = R_SUCCEEDED(rcNifm);

    const Result rcSock = socketInitializeDefault();
    g_socketOk = R_SUCCEEDED(rcSock);

    const Result rcSetsys = setsysInitialize();
    g_setsysOk = R_SUCCEEDED(rcSetsys);
    if (g_setsysOk) {
        SetSysFirmwareVersion fw{};
        if (R_SUCCEEDED(setsysGetFirmwareVersion(&fw))) {
            g_fwVersion = fw.display_version;
        }
        SetSysSerialNumber serial{};
        if (R_SUCCEEDED(setsysGetSerialNumber(&serial))) {
            const size_t n = ::strnlen(serial.number, sizeof(serial.number));
            if (n > 0) g_serialNumber.assign(serial.number, n);
        }
    }

    const Result rcCsrng = csrngInitialize();
    g_csrngOk = R_SUCCEEDED(rcCsrng);

    const AppletType appType = appletGetAppletType();
    const bool titleOverride =
        (appType == AppletType_Application || appType == AppletType_SystemApplication);
    if (!titleOverride) {
        std::fprintf(stderr,
                     "switch init: running in Applet Mode (type=%d) with reduced RAM; "
                     "launch via Title Override (hold R on a game) for full memory\n",
                     static_cast<int>(appType));
        notify("Applet Mode detected (low RAM) — launch via Title Override (hold R on a game)",
               "switch: applet mode detected (type " + std::to_string(static_cast<int>(appType)) + ")");
    }

    int err = 0;
    if (probeDirWritable("sdmc:/switch/psbox", err)) {
        g_dataDir = "sdmc:/switch/psbox";
        g_dataDirWritable = true;
        g_dataDirErrno = 0;
    } else if (probeDirWritable("./psbox-data", err)) {
        g_dataDir = "./psbox-data";
        g_dataDirNote = "fell back to ./psbox-data (sdmc:/switch/psbox not writable)";
        g_dataDirWritable = true;
        g_dataDirErrno = 0;
    } else {
        g_dataDir = "sdmc:/switch/psbox";
        g_dataDirNote = "data directory is not writable";
        g_dataDirWritable = false;
        g_dataDirErrno = err;
    }

    std::fprintf(stderr,
                 "switch init: romfs=%d nifm=%d socket=%d setsys=%d csrng=%d fw=%s data=%s writable=%d\n",
                 g_romfsOk ? 1 : 0, g_nifmOk ? 1 : 0, g_socketOk ? 1 : 0, g_setsysOk ? 1 : 0,
                 g_csrngOk ? 1 : 0, g_fwVersion.c_str(), g_dataDir.c_str(), g_dataDirWritable ? 1 : 0);
    return true;
}

void shutdown() {
    if (!g_inited) return;
    if (g_csrngOk) { csrngExit(); g_csrngOk = false; }
    if (g_setsysOk) { setsysExit(); g_setsysOk = false; }
    if (g_socketOk) { socketExit(); g_socketOk = false; }
    if (g_nifmOk) { nifmExit(); g_nifmOk = false; }
    if (g_romfsOk) { romfsExit(); g_romfsOk = false; }
    g_inited = false;
}

std::string dataDir() { return g_dataDir; }
std::string dataDirNote() { return g_dataDirNote; }
bool dataDirWritable() { return g_dataDirWritable; }
int dataDirErrno() { return g_dataDirErrno; }
std::string appDir() { return g_dataDir; }
std::string assetDir() { return g_romfsOk ? "romfs:/assets" : "sdmc:/switch/psbox/assets"; }
std::string caBundlePath() { return assetDir() + "/cacert.pem"; }

bool randomBytes(void* out, size_t len) {
    if (!out || len == 0) return true;
    if (g_csrngOk && R_SUCCEEDED(csrngGetRandomBytes(out, len))) {
        return true;
    }
    std::random_device rd;
    auto* p = static_cast<uint8_t*>(out);
    for (size_t i = 0; i < len; ++i) {
        p[i] = static_cast<uint8_t>(rd());
    }
    return true;
}

namespace {

struct DnsCacheEntry {
    std::vector<uint32_t> addrs;
    uint64_t expiresMs = 0;
};
std::mutex g_dnsCacheMutex;
std::unordered_map<std::string, DnsCacheEntry> g_dnsCache;

bool skipDnsName(const uint8_t* buf, size_t len, size_t& pos) {
    int jumps = 0;
    while (pos < len) {
        const uint8_t labelLen = buf[pos];
        if (labelLen == 0) {
            ++pos;
            return true;
        }
        if ((labelLen & 0xC0u) == 0xC0u) {
            if (pos + 1 >= len || ++jumps > 16) return false;
            pos += 2;
            return true;
        }
        if ((labelLen & 0xC0u) != 0) return false;
        pos += 1u + labelLen;
        if (pos > len) return false;
    }
    return false;
}

bool resolveViaUdpDns(const std::string& host, std::vector<uint32_t>& addrs) {
    if (host.empty() || host.size() > 253) return false;

    static std::atomic<uint16_t> s_txId{0x1337u};
    const uint16_t txId = s_txId.fetch_add(1u, std::memory_order_relaxed);

    std::vector<uint8_t> query;
    query.reserve(64 + host.size());
    // Header: ID, RD=1 (0x0100), QDCOUNT=1, AN/NS/AR=0
    query.push_back(static_cast<uint8_t>((txId >> 8) & 0xFFu));
    query.push_back(static_cast<uint8_t>(txId & 0xFFu));
    query.push_back(0x01); query.push_back(0x00);
    query.push_back(0x00); query.push_back(0x01);
    query.push_back(0x00); query.push_back(0x00);
    query.push_back(0x00); query.push_back(0x00);
    query.push_back(0x00); query.push_back(0x00);

    size_t start = 0;
    while (start <= host.size()) {
        size_t dot = host.find('.', start);
        if (dot == std::string::npos) dot = host.size();
        const size_t partLen = dot - start;
        if (partLen == 0) {
            if (dot == host.size()) break;
            return false;
        }
        if (partLen > 63) return false;
        query.push_back(static_cast<uint8_t>(partLen));
        query.insert(query.end(), host.begin() + static_cast<std::ptrdiff_t>(start),
                     host.begin() + static_cast<std::ptrdiff_t>(dot));
        if (dot == host.size()) break;
        start = dot + 1;
    }
    query.push_back(0x00);                  // root label
    query.push_back(0x00); query.push_back(0x01);  // QTYPE = A
    query.push_back(0x00); query.push_back(0x01);  // QCLASS = IN

    static const char* const kServers[] = {"1.1.1.1", "8.8.8.8"};
    for (const char* ipStr : kServers) {
        const int fd = ::socket(AF_INET, SOCK_DGRAM, 0);
        if (fd < 0) continue;

        sockaddr_in dst{};
        dst.sin_family = AF_INET;
        dst.sin_port = htons(53);
        if (::inet_pton(AF_INET, ipStr, &dst.sin_addr) != 1) {
            ::close(fd);
            continue;
        }
        if (::sendto(fd, query.data(), query.size(), 0, reinterpret_cast<sockaddr*>(&dst), sizeof(dst)) <= 0) {
            ::close(fd);
            continue;
        }

        pollfd pfd{};
        pfd.fd = fd;
        pfd.events = POLLIN;
        if (::poll(&pfd, 1, 2000) <= 0 || !(pfd.revents & POLLIN)) {
            ::close(fd);
            continue;
        }

        uint8_t resp[512];
        sockaddr_in from{};
        socklen_t fromLen = sizeof(from);
        const ssize_t n = ::recvfrom(fd, resp, sizeof(resp), 0, reinterpret_cast<sockaddr*>(&from), &fromLen);
        ::close(fd);
        if (n < 12) continue;

        const size_t rlen = static_cast<size_t>(n);
        const uint16_t respId = static_cast<uint16_t>((resp[0] << 8) | resp[1]);
        const uint16_t flags = static_cast<uint16_t>((resp[2] << 8) | resp[3]);
        const uint16_t qdCount = static_cast<uint16_t>((resp[4] << 8) | resp[5]);
        const uint16_t anCount = static_cast<uint16_t>((resp[6] << 8) | resp[7]);
        if (respId != txId || (flags & 0x8000u) == 0 || (flags & 0x000Fu) != 0) continue;

        size_t pos = 12;
        bool ok = true;
        for (uint16_t q = 0; q < qdCount; ++q) {
            if (!skipDnsName(resp, rlen, pos) || pos + 4 > rlen) {
                ok = false;
                break;
            }
            pos += 4;
        }
        if (!ok) continue;

        for (uint16_t a = 0; a < anCount; ++a) {
            if (!skipDnsName(resp, rlen, pos) || pos + 10 > rlen) break;
            const uint16_t type = static_cast<uint16_t>((resp[pos] << 8) | resp[pos + 1]);
            const uint16_t klass = static_cast<uint16_t>((resp[pos + 2] << 8) | resp[pos + 3]);
            const uint16_t rdLen = static_cast<uint16_t>((resp[pos + 8] << 8) | resp[pos + 9]);
            pos += 10;
            if (pos + rdLen > rlen) break;
            if (type == 1 && klass == 1 && rdLen == 4) {
                uint32_t addr = 0;
                std::memcpy(&addr, resp + pos, 4);
                if (addr != 0 && std::find(addrs.begin(), addrs.end(), addr) == addrs.end()) {
                    addrs.push_back(addr);
                }
            }
            pos += rdLen;
        }
        if (!addrs.empty()) return true;
    }
    return false;
}

}  // namespace

bool resolveIPv4(const std::string& host, std::vector<uint32_t>& addrs, std::string& err) {
    in_addr literal{};
    if (::inet_pton(AF_INET, host.c_str(), &literal) == 1) {
        addrs.push_back(literal.s_addr);
        return true;
    }
    if (!g_socketOk) {
        err = "Switch sockets not initialized";
        return false;
    }

    const uint64_t now = nowMs();
    {
        std::lock_guard<std::mutex> lock(g_dnsCacheMutex);
        auto it = g_dnsCache.find(host);
        if (it != g_dnsCache.end() && now < it->second.expiresMs && !it->second.addrs.empty()) {
            addrs.insert(addrs.end(), it->second.addrs.begin(), it->second.addrs.end());
            return true;
        }
    }

    std::vector<uint32_t> resolved;
    addrinfo hints{};
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    addrinfo* res = nullptr;
    const int rc = __real_getaddrinfo(host.c_str(), nullptr, &hints, &res);
    if (rc == 0 && res) {
        for (addrinfo* p = res; p != nullptr; p = p->ai_next) {
            if (p->ai_family == AF_INET && p->ai_addr) {
                const uint32_t a = reinterpret_cast<sockaddr_in*>(p->ai_addr)->sin_addr.s_addr;
                if (a != 0 && std::find(resolved.begin(), resolved.end(), a) == resolved.end()) {
                    resolved.push_back(a);
                }
            }
        }
        __real_freeaddrinfo(res);
    }

    if (resolved.empty()) {
        if (hostent* he = ::gethostbyname(host.c_str())) {
            if (he->h_addrtype == AF_INET && he->h_length == 4 && he->h_addr_list) {
                for (int i = 0; he->h_addr_list[i] != nullptr; ++i) {
                    uint32_t a = 0;
                    std::memcpy(&a, he->h_addr_list[i], 4);
                    if (a != 0 && std::find(resolved.begin(), resolved.end(), a) == resolved.end()) {
                        resolved.push_back(a);
                    }
                }
            }
        }
    }

    if (resolved.empty()) {
        if (resolveViaUdpDns(host, resolved)) {
            XC_LOGI("switch dns: resolved %s via UDP fallback (%zu addr)", host.c_str(), resolved.size());
        }
    }

    if (resolved.empty()) {
        err = "DNS lookup failed for " + host + ": " + (rc != 0 ? gai_strerror(rc) : "no IPv4 address found");
        return false;
    }

    {
        std::lock_guard<std::mutex> lock(g_dnsCacheMutex);
        if (g_dnsCache.size() >= 128) g_dnsCache.clear();
        g_dnsCache[host] = DnsCacheEntry{resolved, now + 600000u};
    }
    addrs.insert(addrs.end(), resolved.begin(), resolved.end());
    return true;
}

bool resolveIPv4(const std::string& host, uint32_t& addr, std::string& err) {
    std::vector<uint32_t> addrs;
    if (!resolveIPv4(host, addrs, err)) return false;
    addr = addrs[0];
    return true;
}

void probeNetworking() {
    u32 ip = 0;
    if (g_nifmOk && R_SUCCEEDED(nifmGetCurrentIpAddress(&ip)) && ip != 0) {
        in_addr a{};
        a.s_addr = ip;
        char buf[INET_ADDRSTRLEN] = {};
        if (::inet_ntop(AF_INET, &a, buf, sizeof(buf))) {
            XC_LOGI("switch net: active IPv4 %s", buf);
        }
    } else {
        XC_LOGW("switch net: offline or nifm unavailable (nifm=%d sock=%d)",
                g_nifmOk ? 1 : 0, g_socketOk ? 1 : 0);
    }
}

void setLowLatencyNetwork(bool) {}
bool isAppInForeground() { return true; }
void setAppForeground(bool) {}
bool hasInternetConnection() { return true; }
void setBackgroundSessionActive(bool, const std::string&, const std::string&) {}

void setThreadAffinity(ThreadRole role, const char*) {
    s32 core = 2;
    switch (role) {
        case ThreadRole::Main:
            core = 0;
            break;
        case ThreadRole::Network:
        case ThreadRole::VideoDecode:
            core = 1;
            break;
        case ThreadRole::Worker:
        case ThreadRole::Audio:
        default:
            core = 2;
            break;
    }
    (void)svcSetThreadCoreMask(CUR_THREAD_HANDLE, core, 1ULL << core);
}
void setNoThreadPinning(bool) {}
void setThreadRealtimePriority() {}

bool isHandheld() {
    if (g_forceHandheldSet.load(std::memory_order_acquire)) {
        return g_forceHandheldVal.load(std::memory_order_acquire);
    }
    return appletGetOperationMode() == AppletOperationMode_Handheld;
}

void forceHandheld(bool on) {
    g_forceHandheldVal.store(on, std::memory_order_release);
    g_forceHandheldSet.store(true, std::memory_order_release);
}

void notify(const std::string& text) { notify(text, text); }

void notify(const std::string& text, const std::string& forLog) {
    XC_LOGI("NOTIFY: %s", forLog.c_str());
    if (toastsEnabled()) {
        toasts().push(text, nowMs());
    }
}

bool systemKeyboardAvailable() { return true; }

bool openSystemKeyboard(const std::string& title, const std::string& text, size_t maxLength,
                        KeyboardKind kind) {
    SwkbdConfig kbd{};
    const Result rc = swkbdCreate(&kbd, 0);
    if (R_FAILED(rc)) {
        XC_LOGW("switch swkbdCreate failed: 0x%x", rc);
        g_kbdPendingStatus = KeyboardStatus::Cancelled;
        g_kbdResult.clear();
        return false;
    }

    switch (kind) {
        case KeyboardKind::Password:
            swkbdConfigMakePresetPassword(&kbd);
            break;
        case KeyboardKind::Number:
            swkbdConfigMakePresetDefault(&kbd);
            swkbdConfigSetType(&kbd, SwkbdType_NumPad);
            break;
        case KeyboardKind::Email:
        case KeyboardKind::Url:
        case KeyboardKind::Text:
        default:
            swkbdConfigMakePresetDefault(&kbd);
            break;
    }
    if (!title.empty()) swkbdConfigSetHeaderText(&kbd, title.c_str());
    if (!text.empty()) swkbdConfigSetInitialText(&kbd, text.c_str());
    const u32 cap = static_cast<u32>(std::clamp<size_t>(maxLength > 0 ? maxLength : 128, 1, 500));
    swkbdConfigSetStringLenMax(&kbd, cap);

    char outBuf[512] = {};
    const Result showRc = swkbdShow(&kbd, outBuf, sizeof(outBuf));
    swkbdClose(&kbd);

    if (R_SUCCEEDED(showRc)) {
        g_kbdResult = outBuf;
        g_kbdPendingStatus = KeyboardStatus::Accepted;
    } else {
        g_kbdResult.clear();
        g_kbdPendingStatus = KeyboardStatus::Cancelled;
    }
    return true;
}

KeyboardStatus pollSystemKeyboard(std::string& text) {
    const KeyboardStatus st = g_kbdPendingStatus;
    if (st == KeyboardStatus::Accepted) {
        text = g_kbdResult;
    } else if (st == KeyboardStatus::Cancelled) {
        text.clear();
    }
    g_kbdPendingStatus = KeyboardStatus::Closed;
    return st;
}

bool restartApp() { return false; }

std::string firmwareVersion() { return g_fwVersion; }

std::string diagnostics() {
    const char* mode = appletGetOperationMode() == AppletOperationMode_Console ? "docked" : "handheld";
    return std::string("Switch ") + mode + (g_fwVersion.empty() ? "" : (" fw=" + g_fwVersion));
}

std::string platformName() { return "Nintendo Switch"; }
bool isPS4() { return false; }
bool isPS5() { return false; }
bool hasTouchscreen() { return appletGetOperationMode() == AppletOperationMode_Handheld; }

size_t imageCacheBudget() { return 96u << 20; }

void makePrivate(const std::string&) {}

std::string systemLocale() {
    const bool didInit = R_SUCCEEDED(setInitialize());
    u64 langCode = 0;
    SetLanguage lang = SetLanguage_ENUS;
    std::string out;
    if (didInit && R_SUCCEEDED(setGetSystemLanguage(&langCode)) && R_SUCCEEDED(setMakeLanguage(langCode, &lang))) {
        switch (lang) {
        case SetLanguage_PTBR:
        case SetLanguage_PT: out = "pt-BR"; break;
        case SetLanguage_ES:
        case SetLanguage_ES419: out = "es"; break;
        case SetLanguage_FR:
        case SetLanguage_FRCA: out = "fr"; break;
        case SetLanguage_DE: out = "de"; break;
        case SetLanguage_IT: out = "it"; break;
        case SetLanguage_KO: out = "ko"; break;
        default: out = "en"; break;
        }
    }
    if (didInit) setExit();
    return out;
}

std::string deviceHardwareId() {
    return g_serialNumber.empty() ? std::string("switch") : ("switch:" + g_serialNumber);
}

bool protectSecret(const std::string&, std::string&) { return false; }
bool unprotectSecret(const std::string&, std::string&) { return false; }

void getCodeBounds(uintptr_t& base, uintptr_t& end) {
    base = 0;
    end = 0;
}

bool findModuleByAddr(uintptr_t, char*, size_t, uintptr_t& baseAddr) {
    baseAddr = 0;
    return false;
}

void extractSignalContext(void*, void*, uintptr_t& pc, uintptr_t& rbp, uintptr_t& rsp, uintptr_t& faultAddr) {
    pc = 0;
    rbp = 0;
    rsp = 0;
    faultAddr = 0;
}

}  // namespace xc::platform

extern "C" int getifaddrs(struct ifaddrs** ifap) {
    if (!ifap) return -1;
    *ifap = nullptr;

    u32 ip = 0;
    if (R_FAILED(nifmGetCurrentIpAddress(&ip)) || ip == 0) {
        ip = htonl(INADDR_LOOPBACK);
    }

    struct SwitchIfaBundle {
        struct ifaddrs ifa;
        struct sockaddr_in addr;
        struct sockaddr_in mask;
        char name[8];
    };

    auto* b = static_cast<SwitchIfaBundle*>(std::calloc(1, sizeof(SwitchIfaBundle)));
    if (!b) return -1;

    std::strcpy(b->name, "wlan0");
    b->addr.sin_family = AF_INET;
    b->addr.sin_addr.s_addr = ip;

    b->mask.sin_family = AF_INET;
    b->mask.sin_addr.s_addr = htonl(0xFFFFFF00u);

    b->ifa.ifa_next = nullptr;
    b->ifa.ifa_name = b->name;
    b->ifa.ifa_flags = IFF_UP | IFF_RUNNING;
    if (ip == htonl(INADDR_LOOPBACK)) b->ifa.ifa_flags |= IFF_LOOPBACK;
    b->ifa.ifa_addr = reinterpret_cast<struct sockaddr*>(&b->addr);
    b->ifa.ifa_netmask = reinterpret_cast<struct sockaddr*>(&b->mask);
    b->ifa.ifa_broadaddr = nullptr;
    b->ifa.ifa_data = nullptr;

    *ifap = &b->ifa;
    return 0;
}

extern "C" void freeifaddrs(struct ifaddrs* ifa) {
    std::free(ifa);
}

extern "C" int timingsafe_bcmp(const void* b1, const void* b2, size_t n) {
    const auto* p1 = static_cast<const unsigned char*>(b1);
    const auto* p2 = static_cast<const unsigned char*>(b2);
    unsigned char diff = 0;
    for (size_t i = 0; i < n; ++i) diff |= static_cast<unsigned char>(p1[i] ^ p2[i]);
    return diff != 0;
}

extern "C" int mbedtls_hardware_poll(void*, unsigned char* output, size_t len, size_t* olen) {
    if (olen) *olen = 0;
    if (!output || len == 0) return 0;
    if (!xc::platform::randomBytes(output, len)) return -1;
    if (olen) *olen = len;
    return 0;
}

extern "C" long long mbedtls_ms_time(void) {
    return static_cast<long long>(xc::platform::nowMs());
}

extern "C" int xc_switch_rand_bytes(uint8_t* buf, int num) {
    if (!buf || num <= 0) return 1;
    return xc::platform::randomBytes(buf, static_cast<size_t>(num)) ? 1 : 0;
}

extern "C" int getrusage(int, struct rusage* ru) {
    if (ru) std::memset(ru, 0, sizeof(*ru));
    errno = ENOSYS;
    return -1;
}

// devkitA64/newlib's pthread_detach returns ENOSYS (88), causing std::thread::detach()
// to throw std::system_error and terminate. Intercept via -Wl,--wrap=pthread_detach.
extern "C" int __wrap_pthread_detach(pthread_t) {
    return 0;
}

extern "C" int __wrap_getaddrinfo(const char* node, const char* service, const struct addrinfo* hints,
                                  struct addrinfo** res) {
    if (!res) return EAI_FAIL;
    *res = nullptr;
    if (hints && hints->ai_family == AF_INET6) {
        return EAI_NONAME;
    }

    uint16_t port = 0;
    if (service && service[0] != '\0') {
        char* endp = nullptr;
        long p = std::strtol(service, &endp, 10);
        if (endp && *endp == '\0' && p >= 0 && p <= 65535) {
            port = static_cast<uint16_t>(p);
        } else if (std::strcmp(service, "http") == 0) {
            port = 80;
        } else if (std::strcmp(service, "https") == 0) {
            port = 443;
        } else if (std::strcmp(service, "stun") == 0) {
            port = 3478;
        }
    }

    const int socktype = (hints && hints->ai_socktype) ? hints->ai_socktype : SOCK_STREAM;
    const int protocol = (hints && hints->ai_protocol)
                             ? hints->ai_protocol
                             : (socktype == SOCK_DGRAM ? IPPROTO_UDP : IPPROTO_TCP);

    struct SwitchAddrNode {
        struct addrinfo ai;
        struct sockaddr_in sa;
    };

    auto makeNode = [&](uint32_t ipv4Net) -> SwitchAddrNode* {
        auto* n = static_cast<SwitchAddrNode*>(std::calloc(1, sizeof(SwitchAddrNode)));
        if (!n) return nullptr;
        n->sa.sin_family = AF_INET;
        n->sa.sin_port = htons(port);
        n->sa.sin_addr.s_addr = ipv4Net;
        n->ai.ai_family = AF_INET;
        n->ai.ai_socktype = socktype;
        n->ai.ai_protocol = protocol;
        n->ai.ai_addrlen = sizeof(struct sockaddr_in);
        n->ai.ai_addr = reinterpret_cast<struct sockaddr*>(&n->sa);
        n->ai.ai_next = nullptr;
        return n;
    };

    if (!node || node[0] == '\0') {
        const uint32_t addr = (hints && (hints->ai_flags & AI_PASSIVE)) ? htonl(INADDR_ANY) : htonl(INADDR_LOOPBACK);
        SwitchAddrNode* n = makeNode(addr);
        if (!n) return EAI_MEMORY;
        *res = &n->ai;
        return 0;
    }

    std::vector<uint32_t> addrs;
    std::string err;
    if (!xc::platform::resolveIPv4(node, addrs, err) || addrs.empty()) {
        return EAI_AGAIN;
    }

    SwitchAddrNode* head = nullptr;
    SwitchAddrNode* tail = nullptr;
    for (uint32_t a : addrs) {
        SwitchAddrNode* n = makeNode(a);
        if (!n) {
            struct addrinfo* cur = head ? &head->ai : nullptr;
            while (cur) {
                struct addrinfo* next = cur->ai_next;
                std::free(cur);
                cur = next;
            }
            return EAI_MEMORY;
        }
        if (!head) head = tail = n;
        else {
            tail->ai.ai_next = &n->ai;
            tail = n;
        }
    }
    *res = &head->ai;
    return 0;
}

extern "C" void __wrap_freeaddrinfo(struct addrinfo* res) {
    while (res) {
        struct addrinfo* next = res->ai_next;
        std::free(res);
        res = next;
    }
}

extern "C" int __wrap_getnameinfo(const struct sockaddr* sa, socklen_t salen, char* host, socklen_t hostlen,
                                  char* serv, socklen_t servlen, int) {
    if (!sa) return EAI_FAMILY;
    if (sa->sa_family == AF_INET) {
        if (salen < static_cast<socklen_t>(sizeof(struct sockaddr_in))) return EAI_FAMILY;
        const auto* sin = reinterpret_cast<const struct sockaddr_in*>(sa);
        if (host && hostlen > 0) {
            if (!::inet_ntop(AF_INET, &sin->sin_addr, host, hostlen)) return EAI_OVERFLOW;
        }
        if (serv && servlen > 0) {
            const int n = std::snprintf(serv, servlen, "%u", static_cast<unsigned>(ntohs(sin->sin_port)));
            if (n < 0 || static_cast<socklen_t>(n) >= servlen) return EAI_OVERFLOW;
        }
        return 0;
    }
    if (sa->sa_family == AF_INET6) {
        if (salen < static_cast<socklen_t>(sizeof(struct sockaddr_in6))) return EAI_FAMILY;
        const auto* sin6 = reinterpret_cast<const struct sockaddr_in6*>(sa);
        if (host && hostlen > 0) {
            if (!::inet_ntop(AF_INET6, &sin6->sin6_addr, host, hostlen)) return EAI_OVERFLOW;
        }
        if (serv && servlen > 0) {
            const int n = std::snprintf(serv, servlen, "%u", static_cast<unsigned>(ntohs(sin6->sin6_port)));
            if (n < 0 || static_cast<socklen_t>(n) >= servlen) return EAI_OVERFLOW;
        }
        return 0;
    }
    return EAI_FAMILY;
}

extern "C" int __wrap_poll(struct pollfd* fds, nfds_t nfds, int timeout) {
    if (!fds || nfds == 0) {
        if (timeout > 0) ::usleep(static_cast<useconds_t>(timeout) * 1000u);
        return 0;
    }
    bool hasNeg = false;
    for (nfds_t i = 0; i < nfds; ++i) {
        if (fds[i].fd < 0) {
            hasNeg = true;
            break;
        }
    }
    if (!hasNeg) {
        return __real_poll(fds, nfds, timeout);
    }

    struct pollfd stackFds[64];
    nfds_t stackIdx[64];
    std::vector<struct pollfd> heapFds;
    std::vector<nfds_t> heapIdx;
    struct pollfd* validPtr = stackFds;
    nfds_t* origIdx = stackIdx;
    if (nfds > 64) {
        heapFds.resize(nfds);
        heapIdx.resize(nfds);
        validPtr = heapFds.data();
        origIdx = heapIdx.data();
    }

    nfds_t validCount = 0;
    for (nfds_t i = 0; i < nfds; ++i) {
        fds[i].revents = 0;
        if (fds[i].fd >= 0) {
            validPtr[validCount] = fds[i];
            origIdx[validCount] = i;
            ++validCount;
        }
    }
    if (validCount == 0) {
        if (timeout > 0) ::usleep(static_cast<useconds_t>(timeout) * 1000u);
        return 0;
    }

    const int rc = __real_poll(validPtr, validCount, timeout);
    if (rc > 0) {
        for (nfds_t k = 0; k < validCount; ++k) {
            fds[origIdx[k]].revents = validPtr[k].revents;
        }
    }
    return rc;
}

extern "C" ssize_t __wrap_recvfrom(int sockfd, void* buf, size_t len, int flags,
                                   struct sockaddr* src_addr, socklen_t* addrlen) {
    if (src_addr && addrlen && *addrlen > static_cast<socklen_t>(sizeof(sockaddr_in))) {
        socklen_t ipv4Len = static_cast<socklen_t>(sizeof(sockaddr_in));
        const ssize_t rc = __real_recvfrom(sockfd, buf, len, flags, src_addr, &ipv4Len);
        *addrlen = ipv4Len;
        return rc;
    }
    return __real_recvfrom(sockfd, buf, len, flags, src_addr, addrlen);
}

extern "C" ssize_t __wrap_sendto(int sockfd, const void* buf, size_t len, int flags,
                                 const struct sockaddr* dest_addr, socklen_t addrlen) {
    if (dest_addr && dest_addr->sa_family == AF_INET &&
        addrlen > static_cast<socklen_t>(sizeof(sockaddr_in))) {
        addrlen = static_cast<socklen_t>(sizeof(sockaddr_in));
    }
    return __real_sendto(sockfd, buf, len, flags, dest_addr, addrlen);
}

namespace {

std::atomic<uint64_t> g_pipeFdMask{0};
std::mutex g_pipeFdMutex;
std::unordered_set<int> g_pipeFdOverflow;

void registerPipeFd(int fd) {
    if (fd >= 0 && fd < 64) {
        g_pipeFdMask.fetch_or(uint64_t{1} << fd, std::memory_order_release);
    } else if (fd >= 64) {
        std::lock_guard<std::mutex> lock(g_pipeFdMutex);
        g_pipeFdOverflow.insert(fd);
    }
}

void unregisterPipeFd(int fd) {
    if (fd >= 0 && fd < 64) {
        g_pipeFdMask.fetch_and(~(uint64_t{1} << fd), std::memory_order_release);
    } else if (fd >= 64) {
        std::lock_guard<std::mutex> lock(g_pipeFdMutex);
        g_pipeFdOverflow.erase(fd);
    }
}

bool isPipeFd(int fd) {
    if (fd >= 0 && fd < 64) {
        return (g_pipeFdMask.load(std::memory_order_acquire) & (uint64_t{1} << fd)) != 0;
    }
    if (fd >= 64) {
        std::lock_guard<std::mutex> lock(g_pipeFdMutex);
        return g_pipeFdOverflow.count(fd) != 0;
    }
    return false;
}

}  // namespace

extern "C" ssize_t __wrap_read(int fd, void* buf, size_t count) {
    if (isPipeFd(fd)) {
        return ::recv(fd, buf, count, 0);
    }
    return __real_read(fd, buf, count);
}

extern "C" ssize_t __wrap_write(int fd, const void* buf, size_t count) {
    if (isPipeFd(fd)) {
        return ::send(fd, buf, count, 0);
    }
    return __real_write(fd, buf, count);
}

extern "C" int __wrap_close(int fd) {
    unregisterPipeFd(fd);
    return __real_close(fd);
}

extern "C" int pipe(int fds[2]) {
    if (!fds) {
        errno = EFAULT;
        return -1;
    }
    const int s0 = ::socket(AF_INET, SOCK_DGRAM, 0);
    const int s1 = ::socket(AF_INET, SOCK_DGRAM, 0);
    if (s0 < 0 || s1 < 0) {
        if (s0 >= 0) ::close(s0);
        if (s1 >= 0) ::close(s1);
        return -1;
    }
    sockaddr_in a0{};
    a0.sin_family = AF_INET;
    a0.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    a0.sin_port = 0;
    sockaddr_in a1 = a0;
    socklen_t l0 = sizeof(a0), l1 = sizeof(a1);
    if (::bind(s0, reinterpret_cast<sockaddr*>(&a0), sizeof(a0)) != 0 ||
        ::getsockname(s0, reinterpret_cast<sockaddr*>(&a0), &l0) != 0 ||
        ::bind(s1, reinterpret_cast<sockaddr*>(&a1), sizeof(a1)) != 0 ||
        ::getsockname(s1, reinterpret_cast<sockaddr*>(&a1), &l1) != 0 ||
        ::connect(s0, reinterpret_cast<sockaddr*>(&a1), sizeof(a1)) != 0 ||
        ::connect(s1, reinterpret_cast<sockaddr*>(&a0), sizeof(a0)) != 0) {
        ::close(s0);
        ::close(s1);
        return -1;
    }
    registerPipeFd(s0);
    registerPipeFd(s1);
    fds[0] = s0;
    fds[1] = s1;
    return 0;
}

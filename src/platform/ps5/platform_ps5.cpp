// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP
#include <cstdint>
#include "platform/platform.h"
#include "platform/toasts.h"
#include "util/log.h"

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dlfcn.h>
#include <dirent.h>
#include <sys/stat.h>
#include <sys/sysctl.h>
#include <sys/types.h>
#include <unistd.h>

#include <stdlib.h> // arc4random_buf

#include <arpa/inet.h>
#include <atomic>
#include <netinet/in.h>
#include <pthread.h>
#include <pthread_np.h>
#include <sched.h>
#include <sys/cpuset.h>
#include <string>
#include <sys/socket.h>
#include <csignal>
#include <ucontext.h>

extern "C" {
extern const char __text_start[];
extern const char __text_end[];
struct SceModuleInfoForUnwind {
    size_t st_size;
    char name[256];
    uintptr_t eh_frame_hdr_addr;
    uintptr_t eh_frame_addr;
    size_t eh_frame_size;
    uintptr_t seg0_addr;
    size_t seg0_size;
};
int sceKernelGetModuleInfoForUnwind(uintptr_t addr, int flags, SceModuleInfoForUnwind* info);
struct SceKernelSwVersion {
    uint64_t size;
    char versionString[0x1C];
    uint32_t version;
};
int sceKernelGetSystemSwVersion(SceKernelSwVersion* version);
int sceKernelLoadStartModule(const char* path, size_t argc, const void* argv, uint32_t flags, void* opt, int* res);
int sceSystemServiceLoadExec(const char* path, char* const argv[]);
int sceSysmoduleLoadModule(uint32_t id);
int sceNetInit(void);
int sceNetPoolCreate(const char* name, int size, int flags);
int sceNetResolverCreate(const char* name, int memid, int flags);
int sceNetResolverStartNtoa(int rid, const char* hostname, uint32_t* addr, int timeout, int retry, int flags);

struct SceNetInAddr {
    uint32_t s_addr;
};

union SceNetAddrUnion {
    SceNetInAddr addr;
    uint8_t addr6[16];
};

struct SceNetResolverAddr {
    SceNetAddrUnion u;
    uint32_t af;
    uint32_t reserved[3];
};

struct SceNetResolverInfo {
    SceNetResolverAddr addrs[10];
    uint32_t records;
    uint32_t recordsv4;
    uint32_t reserved[14];
};

int sceNetResolverStartNtoaMultipleRecords(int rid, const char* hostname, SceNetResolverInfo* info, int timeout, int retry, int flags);
int sceNetResolverDestroy(int rid);
}

namespace xc::platform {

namespace {
// User data (sign-in, settings, caches, log): its own folder, apart from the
// app's, which installers replace or delete. Before 0.9.7 it was the app's.
constexpr const char* kDataDir = "/data/psbox";
constexpr const char* kLegacyDir = "/data/homebrew/PPSA99810";
std::string g_dataDir = kDataDir;
std::string g_dataNote;
bool g_dataDirWritable = false;
int g_dataDirErrno = 0;
std::atomic<int> g_netPool{-1};
}

// True when files can be made in `dir` (made first if missing).
bool writable(const std::string& dir, int& errOut) {
    errOut = 0;
    struct stat st{};
    if (::stat(dir.c_str(), &st) != 0) {
        if (::mkdir(dir.c_str(), 0700) != 0) {
            errOut = errno;
            return false;
        }
    } else if (st.st_uid == ::geteuid()) {
        ::chmod(dir.c_str(), 0700);
    }
    std::string probe = dir + "/.write-test";
    if (!writeFileAtomic(probe, "ok")) {
        errOut = errno;
        return false;
    }
    ::unlink(probe.c_str());
    return true;
}

// Once: the user's files of a version before 0.9.7, from the app's folder
// (copied, then its sign-in removed there: one copy of the token). Not
// again after (.migrated): a sign-out later must not bring them back.
void migrateLegacy() {
    const std::string data = kDataDir, legacy = kLegacyDir, done = data + "/.migrated";
    std::string text;
    const bool v1Done = readFile(done, text);
    if (v1Done && text.find('2') != std::string::npos) return;
    int moved = 0;
    static constexpr const char* kV2Secrets[] = {
        ".device_key", "gfn_account.json", "gfn_account.json.device",
        "epic_sync.json", "gog_sync.json"
    };
    if (!v1Done) {
        std::string mine;
        if (readFile(legacy + "/account.json", text) && !readFile(data + "/account.json", mine) &&
            writeFileAtomicPrivate(data + "/account.json", text))
            ++moved;
        if (readFile(data + "/account.json", text)) ::unlink((legacy + "/account.json").c_str());
    }
    for (const char* name : kV2Secrets) {
        std::string mine;
        if (readFile(legacy + "/" + name, text) && !readFile(data + "/" + name, mine) &&
            writeFileAtomicPrivate(data + "/" + name, text))
            ++moved;
        if (readFile(data + "/" + name, text)) ::unlink((legacy + "/" + name).c_str());
    }
    if (!v1Done) {
        for (const char* name : {"settings.json", "library.json", "library_cache.json", "prices.json"}) {
            std::string mine;
            if (readFile(legacy + "/" + name, text) && !readFile(data + "/" + name, mine) &&
                writeFileAtomic(data + "/" + name, text))
                ++moved;
        }
    }
    writeFileAtomic(done, "2\n");
    if (moved) g_dataNote = "moved " + std::to_string(moved) + " file(s) from " + legacy + " to " + data;
}

void triggerPayloadVia8084(const char* payloadPath) {
    int s = ::socket(AF_INET, SOCK_STREAM, 0);
    if (s < 0) return;
    struct sockaddr_in sin{};
    sin.sin_family = AF_INET;
    sin.sin_port = htons(8084);
    sin.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    struct timeval tv{0, 250000}; // 250ms
    ::setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    ::setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
    if (::connect(s, reinterpret_cast<struct sockaddr*>(&sin), sizeof(sin)) == 0) {
        std::string req = std::string("GET /loadpayload:") + payloadPath +
                          " HTTP/1.1\r\nHost: 127.0.0.1:8084\r\nConnection: close\r\n\r\n";
        ::send(s, req.data(), req.size(), 0);
        char buf[128];
        ::recv(s, buf, sizeof(buf), 0);
    }
    ::close(s);
}

bool streamPayloadVia9021(const char* localElfPath) {
    std::string elfBytes;
    if (!readFile(localElfPath, elfBytes) || elfBytes.empty()) return false;
    int s = ::socket(AF_INET, SOCK_STREAM, 0);
    if (s < 0) return false;
    struct sockaddr_in sin{};
    sin.sin_family = AF_INET;
    sin.sin_port = htons(9021);
    sin.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    struct timeval tv{1, 0};
    ::setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    ::setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
    bool sent = false;
    if (::connect(s, reinterpret_cast<struct sockaddr*>(&sin), sizeof(sin)) == 0) {
        size_t off = 0;
        while (off < elfBytes.size()) {
            ssize_t n = ::send(s, elfBytes.data() + off, elfBytes.size() - off, 0);
            if (n <= 0) break;
            off += static_cast<size_t>(n);
        }
        sent = (off == elfBytes.size());
    }
    ::close(s);
    return sent;
}

// The running title's own folder as the system root shows it. Once the process is out of its
// sandbox (the trophy payload, at start), /app0 is no longer at the root: the same folder is
// then under /mnt/sandbox/PPSA99810_<n>/app0, wherever the app was installed (the internal
// /data/homebrew, a USB or an extended drive, a store's own folder). "" when there is none.
std::string sandboxAppDir() {
    std::string found;
    if (DIR* d = ::opendir("/mnt/sandbox")) {
        while (dirent* e = ::readdir(d)) {
            if (std::strncmp(e->d_name, "PPSA99810", 9) != 0) continue;
            std::string p = std::string("/mnt/sandbox/") + e->d_name + "/app0";
            struct stat st{};
            if (::stat((p + "/eboot.bin").c_str(), &st) == 0) {
                found = p;
                break;
            }
        }
        ::closedir(d);
    }
    return found;
}

void stageInternalTrophyPayload() {
    const char* dstPath = "/data/psbox/PSBox_Trophies.elf";
    std::string srcBytes;
    const std::string sandbox = sandboxAppDir();  // where the app's folder is once out of the sandbox
    const std::string candidates[] = {
        "/app0/assets/PSBox_Trophies.elf",
        sandbox.empty() ? std::string() : sandbox + "/assets/PSBox_Trophies.elf",
        "/data/homebrew/PPSA99810/assets/PSBox_Trophies.elf"
    };
    for (const auto& src : candidates) {
        if (!src.empty() && readFile(src, srcBytes) && !srcBytes.empty()) break;
    }
    if (!srcBytes.empty()) {
        std::string existing;
        if (!readFile(dstPath, existing) || existing != srcBytes) {
            writeFileAtomic(dstPath, srcBytes);
            ::chmod(dstPath, 0777);
        }
    }
    // Clean up legacy payload manager path so users never see patch_test in pldmgr
    ::unlink("/data/pldmgr/payloads/patch_test/patch_test.elf");
    ::rmdir("/data/pldmgr/payloads/patch_test");
}

bool init() {
    // 1. Initialize networking early so we can trigger early unjail via localhost
    int rc = sceNetInit();
    if (rc < 0) XC_LOGW("sceNetInit: 0x%08x", static_cast<unsigned>(rc));
    int pool = sceNetPoolCreate("xcloud", 32 * 1024, 0);
    if (pool < 0) XC_LOGE("sceNetPoolCreate: 0x%08x (host names will not resolve)", static_cast<unsigned>(pool));
    g_netPool = pool;

    // Pre-load official Prospero system modules before unjail changes sandbox/credentials
    static const uint32_t kEarlySysmodules[] = {
        0x80000015, // libSceVdecCore.native
        0x80000036, // libSceVdecSavc2.native
        0x8000003c, // libSceVdecShevc.native
        0x800000af, // libSceVdecSvp9.native
        207,        // libSceVideodec2 (Hardware video decoder)
        0x0106,     // libSceKeyboard (USB Keyboard)
    };
    for (uint32_t sm : kEarlySysmodules) {
        int smRc = sceSysmoduleLoadModule(sm);
        XC_LOGI("ps5 early sysmodule 0x%08x -> 0x%08x", sm, static_cast<unsigned>(smRc));
    }

    // 2. Trigger early unjail via internal PSBox_Trophies.elf payload
    triggerPayloadVia8084("/data/psbox/PSBox_Trophies.elf");
    ::usleep(150000); // 150ms for payload to unjail PID

    int errPsbox = 0;
    int errLegacy = 0;
    bool ok = false;
    bool tried9021 = false;
    for (int retry = 0; retry < 30; ++retry) {
        if (writable(kDataDir, errPsbox)) {
            g_dataDir = kDataDir;
            g_dataDirWritable = true;
            migrateLegacy();
            stageInternalTrophyPayload();

            // Load native Prospero video decoder libraries post-unjail
            static const char* const kNativeLibs[] = {
                "/system/common/lib/libSceAgcDriver.sprx",
                "/system/common/lib/libSceAgc.sprx",
                "/system/common/lib/libSceVdecSvp9.native.sprx",
                "/system/common/lib/libSceVdecSavc2.native.sprx",
                "/system/common/lib/libSceVdecShevc.native.sprx",
                "/system/common/lib/libSceVdecCore.native.sprx",
                "/system/common/lib/libSceVideodec2.sprx",
            };
            for (const char* lib : kNativeLibs) {
                int res = 0;
                int mod = sceKernelLoadStartModule(lib, 0, nullptr, 0, nullptr, &res);
                XC_LOGI("ps5 native lib %s -> mod 0x%08x (res 0x%08x)", lib, static_cast<unsigned>(mod), static_cast<unsigned>(res));
            }

            ok = true;
            break;
        }
        if (retry == 1) {
            triggerPayloadVia8084("/data/homebrew/PPSA99810/assets/PSBox_Trophies.elf");
        }
        if (retry == 3 && !tried9021) {
            tried9021 = true;
            if (!streamPayloadVia9021("/app0/assets/PSBox_Trophies.elf")) {
                streamPayloadVia9021("/data/homebrew/PPSA99810/assets/PSBox_Trophies.elf");
            }
        }
        ::usleep(100000); // 100ms * 30 = up to 3s wait for unjail
    }

    if (!ok) {
        if (writable(kLegacyDir, errLegacy)) {  // as before 0.9.7
            g_dataDirWritable = true;
            g_dataDir = kLegacyDir;
            g_dataNote = std::string(kDataDir) + " not writable (errno " + std::to_string(errPsbox) + "); using " + kLegacyDir;
        } else {
            // Try fallback directories on PS5 sandbox
            bool found = false;
            for (const char* fb : {"/download0/psbox", "/user/home/psbox", "/temp0/psbox"}) {
                int errFb = 0;
                if (writable(fb, errFb)) {
                    g_dataDir = fb;
                    g_dataDirWritable = true;
                    g_dataNote = std::string("neither ") + kDataDir + " (errno " + std::to_string(errPsbox) +
                                 ") nor " + kLegacyDir + " (errno " + std::to_string(errLegacy) +
                                 ") writable; fallback to " + fb;
                    found = true;
                    break;
                }
            }
            if (!found) {
                g_dataDirErrno = errPsbox ? errPsbox : errLegacy;
                g_dataDirWritable = false;
                g_dataNote = std::string("neither ") + kDataDir + " (errno " + std::to_string(errPsbox) +
                             ") nor " + kLegacyDir + " (errno " + std::to_string(errLegacy) +
                             ") is writable: nothing will be kept";
            }
        }
    }
    XC_LOGI("platform ps5: storage dir=%s (writable=%d, errno=%d, note=%s)",
            g_dataDir.c_str(), g_dataDirWritable ? 1 : 0, g_dataDirErrno, g_dataNote.c_str());
    return true;
}

void shutdown() {}

std::string dataDir() {
    return g_dataDir;
}

std::string dataDirNote() { return g_dataNote; }
bool dataDirWritable() { return g_dataDirWritable; }
int dataDirErrno() { return g_dataDirErrno; }

std::string appDir() {
    // /app0 is the app's own folder; its real path where it has been
    // tested to take updates (renames over the running eboot.bin).
    struct stat legacy {}, running {};
    if (::stat("/app0/eboot.bin", &running) == 0) {
        if (::stat((std::string(kLegacyDir) + "/eboot.bin").c_str(), &legacy) == 0 &&
            legacy.st_ino == running.st_ino)
            return kLegacyDir;
        return "/app0";
    }
    if (::stat((std::string(kLegacyDir) + "/eboot.bin").c_str(), &legacy) == 0)
        return kLegacyDir;
    return "/app0";
}

std::string assetDir() {
    // Found once: the answer doesn't change while the app runs, and the fonts, the certificates
    // and the payload all ask.
    static std::string resolved;
    if (!resolved.empty()) return resolved;
    // The folder itself, not one of its files: with the fonts gone (they have a copy inside the
    // binary) the rest of it is still there to be used.
    auto has = [](const std::string& dir) {
        struct stat st{};
        return !dir.empty() && ::stat(dir.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
    };
    const std::string sandbox = sandboxAppDir();
    const std::string candidates[] = {"/app0/assets", sandbox.empty() ? std::string() : sandbox + "/assets",
                                      std::string(kLegacyDir) + "/assets"};
    for (const auto& dir : candidates) {
        if (!has(dir)) continue;
        resolved = dir;
        XC_LOGI("assets: %s", resolved.c_str());
        return resolved;
    }
    XC_LOGE("assets: not found in /app0/assets, %s, %s/assets (errno %d)",
            sandbox.empty() ? "no /mnt/sandbox/PPSA99810*/app0" : (sandbox + "/assets").c_str(), kLegacyDir, errno);
    return appDir() + "/assets";
}

std::string caBundlePath() {
    struct stat st{};
    std::string p = assetDir() + "/cacert.pem";
    if (::stat(p.c_str(), &st) == 0) return p;
    return "/app0/assets/cacert.pem";
}

bool randomBytes(void* out, size_t len) {
    arc4random_buf(out, len);
    return true;
}

bool resolveIPv4(const std::string& host, std::vector<uint32_t>& addrs, std::string& err) {
    in_addr literal{};
    if (::inet_pton(AF_INET, host.c_str(), &literal) == 1) {
        addrs.push_back(literal.s_addr);
        return true;
    }
    int pool = g_netPool.load();
    if (pool < 0) {
        err = "DNS lookup failed for " + host + ": networking not initialised";
        return false;
    }
    int rid = sceNetResolverCreate("xcloud", pool, 0);
    if (rid < 0) {
        char buf[64];
        std::snprintf(buf, sizeof buf, "sceNetResolverCreate 0x%08x", static_cast<unsigned>(rid));
        err = "DNS lookup failed for " + host + ": " + buf;
        return false;
    }
    SceNetResolverInfo info{};
    int rc = sceNetResolverStartNtoaMultipleRecords(rid, host.c_str(), &info, 5000000, 2, 0);
    if (rc >= 0) {
        uint32_t count = std::min<uint32_t>(info.records, 10);
        for (uint32_t i = 0; i < count; ++i) {
            if (info.addrs[i].af == AF_INET && info.addrs[i].u.addr.s_addr != 0) {
                uint32_t a = info.addrs[i].u.addr.s_addr;
                if (std::find(addrs.begin(), addrs.end(), a) == addrs.end()) {
                    addrs.push_back(a);
                }
            }
        }
    }
    if (addrs.empty()) {
        uint32_t a = 0;
        rc = sceNetResolverStartNtoa(rid, host.c_str(), &a, 5000000, 2, 0);
        if (rc >= 0 && a != 0) {
            addrs.push_back(a);
        }
    }
    sceNetResolverDestroy(rid);
    if (addrs.empty()) {
        char buf[64];
        std::snprintf(buf, sizeof buf, "0x%08x", static_cast<unsigned>(rc));
        err = "DNS lookup failed for " + host + " (" + buf + ")";
        return false;
    }
    return true;
}

bool resolveIPv4(const std::string& host, uint32_t& addr, std::string& err) {
    std::vector<uint32_t> addrs;
    if (!resolveIPv4(host, addrs, err)) return false;
    addr = addrs[0];
    return true;
}

} // namespace xc::platform

// For the getaddrinfo replacement in libc_compat.c.
extern "C" int xc_resolve_ipv4(const char* host, uint32_t* addr) {
    std::string err;
    if (xc::platform::resolveIPv4(host, *addr, err)) return 0;
    XC_LOGW("%s", err.c_str());
    return -1;
}

namespace xc::platform {

bool restartApp() {
    // Replaces this process with /app0/eboot.bin (the console showed it
    // takes under a second, and the new eboot.bin is the one that starts).
    char* argv[] = {nullptr};
    int rc = sceSystemServiceLoadExec("/app0/eboot.bin", argv);
    if (rc != 0) {
        // The running title's mount: its number isn't always 000 (001, 002... were seen after relaunches).
        std::string sandbox = sandboxAppDir();
        if (sandbox.empty()) sandbox = "/mnt/sandbox/PPSA99810_000/app0";
        rc = sceSystemServiceLoadExec((sandbox + "/eboot.bin").c_str(), argv);
    }
    if (rc != 0) {
        std::string legacyEboot = std::string(kLegacyDir) + "/eboot.bin";
        rc = sceSystemServiceLoadExec(legacyEboot.c_str(), argv);
    }
    XC_LOGE("restart: sceSystemServiceLoadExec returned 0x%08x", static_cast<unsigned>(rc));
    return false;
}

std::string diagnostics() { return {}; }

std::string firmwareVersion() {
    // The kernel's: 0x13600007 is 13.60 (the version the console's settings
    // show). sceKernelGetSystemSwVersion said "13.590.001" on a 13.60 console.
    uint32_t sdk = 0;
    size_t len = sizeof sdk;
    if (sysctlbyname("kern.sdk_version", &sdk, &len, nullptr, 0) == 0 && len == sizeof sdk && sdk) {
        char text[16];
        std::snprintf(text, sizeof text, "%x.%02x", sdk >> 24, (sdk >> 16) & 0xFF);
        return text;
    }
    SceKernelSwVersion v{};
    v.size = sizeof v;
    if (sceKernelGetSystemSwVersion(&v) != 0) return {};
    v.versionString[sizeof v.versionString - 1] = 0;
    std::string s = v.versionString;
    while (!s.empty() && s.front() == ' ') s.erase(0, 1);
    return s;
}

std::string platformName() {
    return "PlayStation 5";
}
bool isPS4() { return false; }
bool hasTouchscreen() { return false; }
bool isPS5() { return true; }

size_t imageCacheBudget() {
    return 160u << 20;
}

void makePrivate(const std::string& path) { ::chmod(path.c_str(), 0600); }

void notify(const std::string& text) { notify(text, text); }

void notify(const std::string& text, const std::string& forLog) {
    XC_LOGI("NOTIFY: %s", forLog.c_str());
    if (toastsEnabled()) toasts().push(text, nowMs());
}

namespace {
// The threads keep the scheduler's choice unless setNoThreadPinning(false):
// measured in Fortnite (2026-11-04), pinning by role did nothing for the
// video and made the sound run dry more often (the four audio threads then
// share one core). It never took before that day either: the cpuset query
// failed with the SDK's mask size.
std::atomic<bool> g_noThreadPinning{true};
}  // namespace

void setNoThreadPinning(bool on) { g_noThreadPinning = on; }
bool isHandheld() { return false; }
void forceHandheld(bool) {}

void setThreadAffinity(ThreadRole role, const char* name) {
    if (name && *name) {
        pthread_set_name_np(pthread_self(), name);
    }
    static cpuset_t s_procMask;
    static bool s_procMaskQueried = false;
    static int s_allowedCpus[32];
    static int s_numAllowedCpus = 0;
    // The kernel's cpuset is smaller than the SDK's (256 CPUs): the full
    // size gets ERANGE, so the sizes it may take are tried down to 64 CPUs.
    static size_t s_maskSize = sizeof(cpuset_t);

    if (!s_procMaskQueried) {
        s_procMaskQueried = true;
        int grc = -1;
        for (size_t size : {sizeof(cpuset_t), size_t{16}, size_t{8}}) {
            if (size > sizeof(cpuset_t)) continue;
            CPU_ZERO(&s_procMask);
            grc = pthread_getaffinity_np(pthread_self(), size, &s_procMask);
            if (grc == 0) {
                s_maskSize = size;
                break;
            }
        }
        if (grc == 0) {
            for (int i = 0; i < 32; ++i) {
                if (CPU_ISSET(i, &s_procMask)) {
                    s_allowedCpus[s_numAllowedCpus++] = i;
                }
            }
        }
        std::string list;
        for (int i = 0; i < s_numAllowedCpus; ++i) list += (i ? "," : "") + std::to_string(s_allowedCpus[i]);
        XC_LOGI("ps5 cpuset: %d allowed cpus (%s), mask of %zu bytes (grc=%d)%s", s_numAllowedCpus, list.c_str(),
                s_maskSize, grc, g_noThreadPinning ? "; threads left unpinned" : "");
    }

    if (s_numAllowedCpus <= 1 || g_noThreadPinning) {
        return;
    }

    cpuset_t mask;
    CPU_ZERO(&mask);
    auto setSlot = [&](int slotIndex) {
        int idx = s_allowedCpus[slotIndex % s_numAllowedCpus];
        CPU_SET(idx, &mask);
    };

    switch (role) {
    case ThreadRole::Main:
        setSlot(0);
        if (s_numAllowedCpus >= 8) setSlot(1);
        break;
    case ThreadRole::Network:
        setSlot(1);
        break;
    case ThreadRole::VideoDecode:
        setSlot(2);
        if (s_numAllowedCpus >= 4) setSlot(3);
        break;
    case ThreadRole::Audio:
        setSlot(s_numAllowedCpus >= 6 ? 4 : 1);
        break;
    case ThreadRole::Worker:
        if (s_numAllowedCpus >= 6) {
            setSlot(5);
            if (s_numAllowedCpus >= 7) setSlot(6);
        } else {
            setSlot(s_numAllowedCpus - 1);
        }
        break;
    }
    int rc = pthread_setaffinity_np(pthread_self(), s_maskSize, &mask);
    if (rc != 0) {
        XC_LOGW("pthread_setaffinity_np(%s): %d", name ? name : "thread", rc);
    } else {
        XC_LOGI("thread %s pinned to role %d", name ? name : "unknown", static_cast<int>(role));
    }
}

void setThreadRealtimePriority() {
    struct sched_param param{};
    param.sched_priority = sched_get_priority_max(SCHED_RR);
    if (param.sched_priority <= 0) param.sched_priority = 50;
    int rc = pthread_setschedparam(pthread_self(), SCHED_RR, &param);
    if (rc != 0) {
        XC_LOGW("pthread_setschedparam(SCHED_RR, prio=%d): %d", param.sched_priority, rc);
    } else {
        XC_LOGI("thread elevated to SCHED_RR (prio=%d)", param.sched_priority);
    }
}

void setLowLatencyNetwork(bool) {}
bool isAppInForeground() { return true; }
void setAppForeground(bool) {}
bool hasInternetConnection() { return true; }
void setBackgroundSessionActive(bool, const std::string&, const std::string&) {}

void getCodeBounds(uintptr_t& base, uintptr_t& end) {
    base = reinterpret_cast<uintptr_t>(__text_start);
    end = reinterpret_cast<uintptr_t>(__text_end);
}

bool findModuleByAddr(uintptr_t addr, char* nameBuf, size_t nameCap, uintptr_t& baseAddr) {
    if (!nameBuf || nameCap == 0) return false;
    SceModuleInfoForUnwind mod{};
    mod.st_size = sizeof(mod);
    if (sceKernelGetModuleInfoForUnwind(addr, 1, &mod) == 0 && mod.name[0] && addr >= mod.seg0_addr) {
        const char* name = mod.name;
        for (const char* p = name; *p; ++p) if (*p == '/') name = p + 1;
        if (std::strcmp(name, "eboot.bin") == 0 || std::strcmp(name, "eboot.elf") == 0) name = "eboot";
        std::strncpy(nameBuf, name, nameCap - 1);
        nameBuf[nameCap - 1] = 0;
        baseAddr = mod.seg0_addr;
        return true;
    }
    return false;
}

void extractSignalContext(void* uctx, void* siginfo, uintptr_t& pc, uintptr_t& rbp, uintptr_t& rsp, uintptr_t& faultAddr) {
    auto* info = static_cast<siginfo_t*>(siginfo);
    faultAddr = info ? reinterpret_cast<uintptr_t>(info->si_addr) : 0;
    if (uctx) {
        const auto* uc = static_cast<const ucontext_t*>(uctx);
        pc = static_cast<uintptr_t>(uc->uc_mcontext.mc_rip);
        rbp = static_cast<uintptr_t>(uc->uc_mcontext.mc_rbp);
        rsp = static_cast<uintptr_t>(uc->uc_mcontext.mc_rsp);
        if (faultAddr == 0) {
            faultAddr = static_cast<uintptr_t>(uc->uc_mcontext.mc_addr);
        }
    }
}

std::string systemLocale() {
    using ParamGetIntFn = int (*)(int, int*);
    if (auto fn = reinterpret_cast<ParamGetIntFn>(dlsym(RTLD_DEFAULT, "sceSystemServiceParamGetInt"))) {
        int lang = -1;
        if (fn(1, &lang) == 0) {
            switch (lang) {
            case 2:
            case 22: return "fr";
            case 3:
            case 20: return "es";
            case 4: return "de";
            case 5: return "it";
            case 7:
            case 17: return "pt-BR";
            case 9: return "ko";
            case 1:
            case 18: return "en";
            default: break;
            }
        }
    }
    for (const char* name : {"LC_ALL", "LC_MESSAGES", "LANG"}) {
        const char* val = std::getenv(name);
        if (val && *val && std::strcmp(val, "C") != 0 && std::strcmp(val, "POSIX") != 0) return val;
    }
    return {};
}

std::string deviceHardwareId() { return "ps5"; }
bool protectSecret(const std::string&, std::string&) { return false; }
bool unprotectSecret(const std::string&, std::string&) { return false; }

} // namespace xc::platform

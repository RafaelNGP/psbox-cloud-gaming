// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP
// The Linux desktop's platform layer (psbox, psbox-headless, xcloud-cli,
// xcloud-tests): the data folder where XDG puts it, the assets beside the
// executable, and notifications as toasts inside the desktop app (or on
// stdout for the tools).
#include <cstdint>
#include "platform/platform.h"
#include "platform/handheld.h"

#include "platform/toasts.h"
#include "util/log.h"

#include <algorithm>
#include <arpa/inet.h>
#include <atomic>
#include <cerrno>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <netdb.h>
#include <netinet/in.h>
#include <pthread.h>
#include <sched.h>
#ifdef __APPLE__
#include <TargetConditionals.h>
#include <mach-o/dyld.h>
#include <mach-o/getsect.h>
#include <dlfcn.h>
#if !TARGET_OS_IPHONE
#include <crt_externs.h>
#endif
#include <sys/ucontext.h>
#endif
#if !defined(__APPLE__) && __has_include(<sys/random.h>)
#include <sys/random.h>
#define XC_HAVE_SYS_RANDOM 1
#endif
#include <sys/socket.h>
#include <sys/stat.h>
#ifndef __APPLE__
#include <link.h>
#include <ucontext.h>
#endif
#include <unistd.h>

namespace xc::platform {

namespace {

std::string g_dataDir, g_dataDirNote;

bool isDir(const std::string& path) {
    struct stat st {};
    return ::stat(path.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
}

// mkdir -p; the folders it makes are the user's alone (the sign-in is kept there).
#ifdef __APPLE__
ssize_t selfExePath(char* buf, size_t cap) {
    uint32_t n = static_cast<uint32_t>(cap);
    if (_NSGetExecutablePath(buf, &n) != 0) return -1;
    char* real = ::realpath(buf, nullptr);
    if (real) { std::strncpy(buf, real, cap - 1); buf[cap - 1] = 0; std::free(real); }
    return static_cast<ssize_t>(std::strlen(buf));
}
#else
ssize_t selfExePath(char* buf, size_t cap) { return ::readlink("/proc/self/exe", buf, cap - 1); }
#endif

void makeDirs(const std::string& path) {
    for (size_t i = 1; i <= path.size(); ++i)
        if (i == path.size() || path[i] == '/') ::mkdir(path.substr(0, i).c_str(), 0700);
}

// The folder of the running executable; empty when /proc doesn't say.
const std::string& exeDir() {
    static const std::string dir = [] {
        char buf[4096];
        ssize_t n = selfExePath(buf, sizeof buf);
        if (n <= 0) return std::string();
        std::string path(buf, static_cast<size_t>(n));
        size_t slash = path.rfind('/');
        if (slash == std::string::npos) return std::string();
        return slash ? path.substr(0, slash) : std::string("/");
    }();
    return dir;
}

}  // namespace

bool init() {
    // A server closing a connection while it is written to: an error to
    // handle, not the end of the app (the default for SIGPIPE).
    std::signal(SIGPIPE, SIG_IGN);
    const char* env = std::getenv("XCLOUD_DATA_DIR");
    if (env && *env) {
        g_dataDir = env;
    } else {
        const char* home = std::getenv("HOME");
        const std::string homeDir = home && *home ? home : ".";
#if defined(__APPLE__) && TARGET_OS_IPHONE
        g_dataDir = homeDir + "/Documents/psbox";
#else
        // XDG: a relative XDG_DATA_HOME is to be ignored.
        const char* xdg = std::getenv("XDG_DATA_HOME");
        const std::string base = xdg && *xdg == '/' ? std::string(xdg) : homeDir + "/.local/share";
        g_dataDir = base + "/psbox";
        // Before the desktop app the folder was ~/.local/share/xcloud-ps5:
        // moved once, the first time the new one is missing.
        const std::string old = homeDir + "/.local/share/xcloud-ps5";
        if (!isDir(g_dataDir) && isDir(old)) {
            makeDirs(base);
            if (std::rename(old.c_str(), g_dataDir.c_str()) == 0) {
                g_dataDirNote = "moved from " + old;
            } else {
                g_dataDirNote = "the old folder kept (" + old + " could not be moved: " + std::strerror(errno) + ")";
                g_dataDir = old;
            }
        }
#endif
    }
    makeDirs(g_dataDir);
    return true;
}

void shutdown() {}

std::string dataDir() { return g_dataDir; }
std::string dataDirNote() { return g_dataDirNote; }
bool dataDirWritable() { return true; }
int dataDirErrno() { return 0; }
// Where the executable is (an update would go there): never the data folder.
std::string appDir() { return exeDir().empty() ? std::string(".") : exeDir(); }

std::string assetDir() {
    if (const char* env = std::getenv("XCLOUD_ASSETS"); env && *env) return env;
    // The desktop app's build copies assets/ next to it; the tools run from
    // the source tree.
    if (!exeDir().empty() && isDir(exeDir() + "/assets")) return exeDir() + "/assets";
    return "assets";
}

std::string caBundlePath() {
    if (const char* env = std::getenv("XCLOUD_CA_BUNDLE"); env && *env) return env;
    static const char* candidates[] = {
        "/etc/pki/tls/certs/ca-bundle.crt",       // Fedora / RHEL
        "/etc/ssl/certs/ca-certificates.crt",     // Debian / Ubuntu / Arch
        "/etc/ssl/cert.pem",                      // Alpine / macOS
    };
    for (const char* c : candidates) {
        struct stat st {};
        if (::stat(c, &st) == 0) return c;
    }
    return assetDir() + "/cacert.pem";
}

bool randomBytes(void* out, size_t len) {
#ifdef __APPLE__
    ::arc4random_buf(out, len);
    return true;
#elif defined(XC_HAVE_SYS_RANDOM)
    auto* p = static_cast<unsigned char*>(out);
    while (len) {
        ssize_t n = ::getrandom(p, len, 0);
        if (n <= 0) return false;
        p += n;
        len -= static_cast<size_t>(n);
    }
    return true;
#else
    FILE* f = std::fopen("/dev/urandom", "rb");
    if (!f) return false;
    const size_t got = std::fread(out, 1, len, f);
    std::fclose(f);
    return got == len;
#endif
}

bool resolveIPv4(const std::string& host, std::vector<uint32_t>& addrs, std::string& err) {
    in_addr literal{};
    if (::inet_pton(AF_INET, host.c_str(), &literal) == 1) {
        addrs.push_back(literal.s_addr);
        return true;
    }
    addrinfo hints{};
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    addrinfo* res = nullptr;
    int rc = ::getaddrinfo(host.c_str(), nullptr, &hints, &res);
    if (rc != 0 || !res) {
        err = "DNS lookup failed for " + host + ": " + gai_strerror(rc);
        return false;
    }
    for (addrinfo* p = res; p != nullptr; p = p->ai_next) {
        if (p->ai_family == AF_INET && p->ai_addr) {
            uint32_t a = reinterpret_cast<sockaddr_in*>(p->ai_addr)->sin_addr.s_addr;
            if (std::find(addrs.begin(), addrs.end(), a) == addrs.end()) {
                addrs.push_back(a);
            }
        }
    }
    ::freeaddrinfo(res);
    if (addrs.empty()) {
        err = "DNS lookup failed for " + host + ": no IPv4 address found";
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

void probeNetworking() {}

void notify(const std::string& text) { notify(text, text); }

void notify(const std::string& text, const std::string& forLog) {
    if (toastsEnabled()) {
        // The desktop app: a toast in the window. The log gets `forLog`, as
        // on the PS5 (`text` may name the user).
        XC_LOGI("NOTIFY: %s", forLog.c_str());
        toasts().push(text, nowMs());
        return;
    }
    std::printf("\n>>> %s\n\n", text.c_str());
}

void makePrivate(const std::string& path) { ::chmod(path.c_str(), 0600); }

bool systemKeyboardAvailable() { return false; }
bool openSystemKeyboard(const std::string&, const std::string&, size_t, KeyboardKind) { return false; }
KeyboardStatus pollSystemKeyboard(std::string&) { return KeyboardStatus::Closed; }

bool restartApp() {
#if (defined(__APPLE__) && TARGET_OS_IPHONE) || defined(__SWITCH__)
    return false;
#else
    std::string target = appImagePath();
    if (target.empty()) {
        char buf[4096];
        ssize_t n = selfExePath(buf, sizeof(buf));
        if (n > 0) target.assign(buf, static_cast<size_t>(n));
    }
    if (target.empty()) {
        XC_LOGE("restart: could not determine executable or AppImage path");
        return false;
    }

    std::vector<std::string> args;
    std::string cmdline;
#ifdef __APPLE__
    {
        char** av = *_NSGetArgv();
        int ac = *_NSGetArgc();
        for (int i = 0; i < ac; ++i) { cmdline.append(av[i]); cmdline.push_back('\0'); }
    }
    if (!cmdline.empty()) {
#else
    if (readFile("/proc/self/cmdline", cmdline) && !cmdline.empty()) {
#endif
        size_t pos = 0;
        while (pos < cmdline.size()) {
            size_t nul = cmdline.find('\0', pos);
            if (nul == std::string::npos) nul = cmdline.size();
            if (nul > pos || args.empty()) {
                args.push_back(cmdline.substr(pos, nul - pos));
            }
            pos = nul + 1;
        }
    }
    if (args.empty()) {
        args.push_back(target);
    } else {
        args[0] = target;
    }

    std::vector<char*> argv;
    argv.reserve(args.size() + 1);
    for (auto& a : args) {
        argv.push_back(a.data());
    }
    argv.push_back(nullptr);

    XC_LOGI("restart: execv(%s)", target.c_str());
    std::fflush(nullptr);
    ::execv(target.c_str(), argv.data());
    XC_LOGE("restart: execv(%s) failed: %s", target.c_str(), std::strerror(errno));
    return false;
#endif
}

std::string firmwareVersion() { return {}; }
std::string diagnostics() { return {}; }
std::string platformName() {
#if defined(XC_TARGET_WEBOS)
    return "webOS";
#elif defined(__APPLE__) && TARGET_OS_IPHONE
    return "iOS";
#elif defined(__APPLE__)
    return "macOS";
#elif defined(__SWITCH__)
    return "Nintendo Switch";
#else
    return "Linux";
#endif
}
bool isPS4() { return false; }
bool hasTouchscreen() {
#if (defined(__APPLE__) && TARGET_OS_IPHONE) || defined(__SWITCH__)
    return true;
#else
    return false;
#endif
}
bool isPS5() { return false; }
size_t imageCacheBudget() {
#if defined(__APPLE__) && TARGET_OS_IPHONE
    return 64u << 20;
#elif defined(XC_TARGET_WEBOS)
    return 64u << 20;
#else
    return 160u << 20;
#endif
}

// Threads keep the scheduler's choice unless setNoThreadPinning(false), as
// on the PS5 (pinning by role made its sound run dry more often): pinned,
// FFmpeg's decode threads all sat on the video thread's one CPU, and on SMT
// machines (the Steam Deck) the workers shared that core's sibling.
namespace {
std::atomic<bool> g_noThreadPinning{true};
}  // namespace

void setNoThreadPinning(bool on) { g_noThreadPinning = on; }

void setThreadAffinity(ThreadRole role, const char* name) {
    if (name && *name) {
#ifdef __APPLE__
        pthread_setname_np(name);
#else
        pthread_setname_np(pthread_self(), name);
#endif
    }
#ifdef __APPLE__
    return;  // no thread affinity on macOS
#else
    if (g_noThreadPinning) return;
    long numCores = sysconf(_SC_NPROCESSORS_ONLN);
    if (numCores < 4) return;  // Do not restrict on systems with few cores

    cpu_set_t mask;
    CPU_ZERO(&mask);
    switch (role) {
    case ThreadRole::Main:
        CPU_SET(0, &mask);
        break;
    case ThreadRole::Network:
        CPU_SET(std::min(1L, numCores - 1), &mask);
        break;
    case ThreadRole::VideoDecode:
        CPU_SET(std::min(2L, numCores - 1), &mask);
        break;
    case ThreadRole::Audio:
        CPU_SET(std::min(3L, numCores - 1), &mask);
        break;
    case ThreadRole::Worker:
        for (long c = 4; c < numCores; ++c) CPU_SET(c, &mask);
        if (numCores <= 4) CPU_SET(numCores - 1, &mask);
        break;
    }
    pthread_setaffinity_np(pthread_self(), sizeof(cpu_set_t), &mask);
#endif
}

namespace {
int g_handheldForced = -1;  // forceHandheld(): -1 not forced
}  // namespace

bool isHandheld() {
    if (g_handheldForced >= 0) return g_handheldForced == 1;
    if (const char* env = std::getenv("PSBOX_HANDHELD"); env && *env) return std::strcmp(env, "0") != 0;
    if (const char* env = std::getenv("SteamDeck"); env && std::strcmp(env, "1") == 0) return true;
    std::string vendor, product;
    readFile("/sys/class/dmi/id/sys_vendor", vendor);
    readFile("/sys/class/dmi/id/product_name", product);
    return handheldDmi(vendor, product);
}

void forceHandheld(bool on) { g_handheldForced = on ? 1 : 0; }

void setThreadRealtimePriority() {
    struct sched_param param{};
    int maxPrio = sched_get_priority_max(SCHED_RR);
    param.sched_priority = maxPrio > 0 ? maxPrio : 1;
    pthread_setschedparam(pthread_self(), SCHED_RR, &param);
}

void setLowLatencyNetwork(bool) {}
bool isAppInForeground() { return true; }
void setAppForeground(bool) {}
bool hasInternetConnection() { return true; }
void setBackgroundSessionActive(bool, const std::string&, const std::string&) {}

std::string systemLocale() {
    for (const char* name : {"LC_ALL", "LC_MESSAGES", "LANG"}) {
        const char* val = std::getenv(name);
        if (!val || !*val) continue;
        std::string s(val);
        if (s == "C" || s == "POSIX" || s.rfind("C.", 0) == 0) continue;
        return s;
    }
    return {};
}

std::string deviceHardwareId() {
#if defined(__APPLE__) && !TARGET_OS_IPHONE
    unsigned char uuid[16]{};
    struct timespec ts{0, 0};
    if (gethostuuid(uuid, &ts) == 0) {
        char hex[33]{};
        for (size_t i = 0; i < 16; ++i) {
            std::snprintf(hex + i * 2, 3, "%02x", uuid[i]);
        }
        return std::string("macos:") + hex + ":" + std::to_string(static_cast<unsigned long>(::getuid()));
    }
    return "macos-uid:" + std::to_string(static_cast<unsigned long>(::getuid()));
#elif defined(__APPLE__)
    return "ios:" + std::to_string(static_cast<unsigned long>(::getuid()));
#else
    for (const char* path : {"/etc/machine-id", "/var/lib/dbus/machine-id"}) {
        std::string id;
        if (readFile(path, id)) {
            while (!id.empty() && (id.back() == '\r' || id.back() == '\n' || id.back() == ' ' || id.back() == '\t')) {
                id.pop_back();
            }
            if (id.size() >= 16) {
                return "linux:" + id + ":" + std::to_string(static_cast<unsigned long>(::getuid()));
            }
        }
    }
    return "linux-uid:" + std::to_string(static_cast<unsigned long>(::getuid()));
#endif
}

bool protectSecret(const std::string&, std::string&) { return false; }
bool unprotectSecret(const std::string&, std::string&) { return false; }

#ifdef __APPLE__
void getCodeBounds(uintptr_t& base, uintptr_t& end) {
    const auto* header = reinterpret_cast<const mach_header_64*>(_dyld_get_image_header(0));
    base = reinterpret_cast<uintptr_t>(header);
    const auto* segment = getsegbyname("__TEXT");
    end = segment ? base + segment->vmsize : base;
}
bool findModuleByAddr(uintptr_t addr, char* name, size_t capacity, uintptr_t& base) {
    Dl_info info{};
    if (!capacity || !name || !dladdr(reinterpret_cast<void*>(addr), &info) || !info.dli_fname) return false;
    base = reinterpret_cast<uintptr_t>(info.dli_fbase);
    const char* slash = std::strrchr(info.dli_fname, '/');
    std::strncpy(name, slash ? slash + 1 : info.dli_fname, capacity - 1);
    name[capacity - 1] = 0;
    return true;
}
void extractSignalContext(void* uctx, void* siginfo, uintptr_t& pc, uintptr_t& rbp, uintptr_t& rsp, uintptr_t& faultAddr) {
    auto* info = static_cast<siginfo_t*>(siginfo);
    faultAddr = info ? reinterpret_cast<uintptr_t>(info->si_addr) : 0;
    if (uctx) {
        const auto* uc = static_cast<const ucontext_t*>(uctx);
#if defined(__aarch64__)
        pc = uc->uc_mcontext->__ss.__pc; rbp = uc->uc_mcontext->__ss.__fp; rsp = uc->uc_mcontext->__ss.__sp;
#else
        pc = uc->uc_mcontext->__ss.__rip; rbp = uc->uc_mcontext->__ss.__rbp; rsp = uc->uc_mcontext->__ss.__rsp;
#endif
    }
}
}  // namespace xc::platform
#else
void getCodeBounds(uintptr_t& base, uintptr_t& end) {
    struct Bounds {
        uintptr_t base = 0;
        uintptr_t end = 0;
    } b;
    dl_iterate_phdr(
        [](struct dl_phdr_info* info, size_t, void* data) -> int {
            auto* bounds = static_cast<Bounds*>(data);
            bounds->base = static_cast<uintptr_t>(info->dlpi_addr);
            uintptr_t e = bounds->base;
            for (int i = 0; i < info->dlpi_phnum; ++i) {
                if (info->dlpi_phdr[i].p_type != PT_LOAD) continue;
                uintptr_t segEnd = bounds->base + info->dlpi_phdr[i].p_vaddr + info->dlpi_phdr[i].p_memsz;
                if (segEnd > e) e = segEnd;
            }
            bounds->end = e;
            return 1;
        },
        &b);
    base = b.base;
    end = b.end;
}

bool findModuleByAddr(uintptr_t addr, char* nameBuf, size_t nameCap, uintptr_t& baseAddr) {
    if (!nameBuf || nameCap == 0) return false;
    struct Lookup {
        uintptr_t addr;
        const char* name;
        uintptr_t base;
        bool found;
    } q{addr, nullptr, 0, false};
    dl_iterate_phdr(
        [](struct dl_phdr_info* info, size_t, void* data) -> int {
            auto* l = static_cast<Lookup*>(data);
            uintptr_t base = static_cast<uintptr_t>(info->dlpi_addr);
            for (int i = 0; i < info->dlpi_phnum; ++i) {
                if (info->dlpi_phdr[i].p_type != PT_LOAD) continue;
                uintptr_t lo = base + info->dlpi_phdr[i].p_vaddr;
                uintptr_t hi = lo + info->dlpi_phdr[i].p_memsz;
                if (l->addr >= lo && l->addr < hi) {
                    l->name = info->dlpi_name;
                    l->base = base;
                    l->found = true;
                    return 1;
                }
            }
            return 0;
        },
        &q);
    if (q.found) {
        const char* name = (q.name && q.name[0]) ? q.name : "eboot";
        for (const char* p = name; *p; ++p) if (*p == '/') name = p + 1;
        std::strncpy(nameBuf, name, nameCap - 1);
        nameBuf[nameCap - 1] = 0;
        baseAddr = q.base;
        return true;
    }
    return false;
}

void extractSignalContext(void* uctx, void* siginfo, uintptr_t& pc, uintptr_t& rbp, uintptr_t& rsp, uintptr_t& faultAddr) {
    auto* info = static_cast<siginfo_t*>(siginfo);
    faultAddr = info ? reinterpret_cast<uintptr_t>(info->si_addr) : 0;
    if (uctx) {
        const auto* uc = static_cast<const ucontext_t*>(uctx);
#if defined(__x86_64__)
        pc = static_cast<uintptr_t>(uc->uc_mcontext.gregs[REG_RIP]);
        rbp = static_cast<uintptr_t>(uc->uc_mcontext.gregs[REG_RBP]);
        rsp = static_cast<uintptr_t>(uc->uc_mcontext.gregs[REG_RSP]);
#elif defined(__aarch64__)
        pc = static_cast<uintptr_t>(uc->uc_mcontext.pc);
        rbp = static_cast<uintptr_t>(uc->uc_mcontext.regs[29]);
        rsp = static_cast<uintptr_t>(uc->uc_mcontext.sp);
#elif defined(__arm__)
        pc = static_cast<uintptr_t>(uc->uc_mcontext.arm_pc);
        rbp = static_cast<uintptr_t>(uc->uc_mcontext.arm_fp);
        rsp = static_cast<uintptr_t>(uc->uc_mcontext.arm_sp);
#endif
    }
}

}  // namespace xc::platform
#endif  // !__APPLE__ (crash helpers)

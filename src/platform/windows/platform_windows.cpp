// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP
// The Windows platform layer (psbox): WinSock2 networking, AppData storage,
// QueryPerformanceCounter timers, and thread pinning via SetThreadAffinityMask.
#include <cstdint>
#include "platform/platform.h"
#include "platform/handheld.h"
#include "platform/toasts.h"
#include "util/log.h"

#if defined(_WIN32) || defined(__CYGWIN__)
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <wincrypt.h>
#include <bcrypt.h>
#include <timeapi.h>
#include <avrt.h>
#include <wlanapi.h>
#include <shlobj.h>
#include <direct.h>
#include <io.h>
#endif

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>

namespace xc::platform {

namespace {

std::string g_dataDir;
std::string g_dataDirNote;

#if defined(_WIN32) || defined(__CYGWIN__)
void makeDirs(const std::string& path) {
    for (size_t i = 1; i <= path.size(); ++i) {
        if (i == path.size() || path[i] == '/' || path[i] == '\\') {
            std::string sub = path.substr(0, i);
            _mkdir(sub.c_str());
        }
    }
}

std::string getExeDir() {
    char buf[MAX_PATH];
    DWORD len = GetModuleFileNameA(nullptr, buf, MAX_PATH);
    if (len == 0 || len >= MAX_PATH) return ".";
    std::string path(buf, len);
    size_t slash = path.find_last_of("/\\");
    if (slash == std::string::npos) return ".";
    return path.substr(0, slash);
}
#endif

}  // namespace

bool init() {
#if defined(_WIN32) || defined(__CYGWIN__)
    timeBeginPeriod(1);
    WSADATA wsaData;
    if (WSAStartup(MAKEWORD(2, 2), &wsaData) != 0) {
        return false;
    }

    const char* env = std::getenv("XCLOUD_DATA_DIR");
    if (env && *env) {
        g_dataDir = env;
    } else {
        char appData[MAX_PATH];
        if (SUCCEEDED(SHGetFolderPathA(nullptr, CSIDL_APPDATA, nullptr, 0, appData))) {
            g_dataDir = std::string(appData) + "\\PSBox";
        } else {
            g_dataDir = ".\\psbox-data";
        }
    }
    makeDirs(g_dataDir);
#else
    const char* env = std::getenv("XCLOUD_DATA_DIR");
    g_dataDir = (env && *env) ? env : "./psbox-data";
#endif
    return true;
}

void shutdown() {
#if defined(_WIN32) || defined(__CYGWIN__)
    setLowLatencyNetwork(false);
    timeEndPeriod(1);
    WSACleanup();
#endif
}

std::string dataDir() {
    if (g_dataDir.empty()) {
        const char* env = std::getenv("XCLOUD_DATA_DIR");
        g_dataDir = (env && *env) ? env : ".\\psbox-data";
#if defined(_WIN32) || defined(__CYGWIN__)
        makeDirs(g_dataDir);
#endif
    }
    return g_dataDir;
}
std::string dataDirNote() { return g_dataDirNote; }
bool dataDirWritable() { return true; }
int dataDirErrno() { return 0; }

std::string appDir() {
#if defined(_WIN32) || defined(__CYGWIN__)
    return getExeDir();
#else
    return ".";
#endif
}

std::string assetDir() {
    if (const char* env = std::getenv("XCLOUD_ASSETS"); env && *env) return env;
    std::string dir = appDir() + "/assets";
#if defined(_WIN32) || defined(__CYGWIN__)
    DWORD attr = GetFileAttributesA(dir.c_str());
    if (attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY)) {
        return dir;
    }
#endif
    return "assets";
}

std::string caBundlePath() {
    if (const char* env = std::getenv("XCLOUD_CA_BUNDLE"); env && *env) return env;
    return assetDir() + "/cacert.pem";
}

bool randomBytes(void* out, size_t len) {
    if (!out || len == 0) return true;
#if defined(_WIN32) || defined(__CYGWIN__)
    NTSTATUS status = BCryptGenRandom(
        nullptr,
        static_cast<PUCHAR>(out),
        static_cast<ULONG>(len),
        BCRYPT_USE_SYSTEM_PREFERRED_RNG
    );
    return status >= 0;
#else
    return false;
#endif
}

bool resolveIPv4(const std::string& host, std::vector<uint32_t>& addrs, std::string& err) {
#if defined(_WIN32) || defined(__CYGWIN__)
    addrinfo hints{};
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    addrinfo* res = nullptr;
    int rc = getaddrinfo(host.c_str(), nullptr, &hints, &res);
    if (rc != 0 || !res) {
        err = "DNS lookup failed for " + host + " (error " + std::to_string(WSAGetLastError()) + ")";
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
    freeaddrinfo(res);
    if (addrs.empty()) {
        err = "DNS lookup failed for " + host + ": no IPv4 address found";
        return false;
    }
    return true;
#else
    (void)host;
    (void)addrs;
    err = "resolveIPv4 not implemented on this host";
    return false;
#endif
}

bool resolveIPv4(const std::string& host, uint32_t& addr, std::string& err) {
    std::vector<uint32_t> addrs;
    if (!resolveIPv4(host, addrs, err)) return false;
    addr = addrs[0];
    return true;
}

std::string localIPv4() {
#if defined(_WIN32) || defined(__CYGWIN__)
    SOCKET s = socket(AF_INET, SOCK_DGRAM, 0);
    if (s != INVALID_SOCKET) {
        sockaddr_in dst{};
        dst.sin_family = AF_INET;
        dst.sin_port = htons(80);
        dst.sin_addr.s_addr = inet_addr("8.8.8.8");
        if (connect(s, reinterpret_cast<sockaddr*>(&dst), sizeof(dst)) == 0) {
            sockaddr_in local{};
            int len = sizeof(local);
            if (getsockname(s, reinterpret_cast<sockaddr*>(&local), &len) == 0) {
                char ip[INET_ADDRSTRLEN];
                if (inet_ntop(AF_INET, &local.sin_addr, ip, sizeof(ip))) {
                    closesocket(s);
                    return ip;
                }
            }
        }
        closesocket(s);
    }
#endif
    return "127.0.0.1";
}

uint64_t nowMs() {
#if defined(_WIN32) || defined(__CYGWIN__)
    static LARGE_INTEGER freq = [] {
        LARGE_INTEGER f;
        QueryPerformanceFrequency(&f);
        return f;
    }();
    LARGE_INTEGER count;
    QueryPerformanceCounter(&count);
    return static_cast<uint64_t>((count.QuadPart * 1000) / freq.QuadPart);
#else
    using namespace std::chrono;
    return static_cast<uint64_t>(duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count());
#endif
}

uint64_t nowUs() {
#if defined(_WIN32) || defined(__CYGWIN__)
    static LARGE_INTEGER freq = [] {
        LARGE_INTEGER f;
        QueryPerformanceFrequency(&f);
        return f;
    }();
    LARGE_INTEGER count;
    QueryPerformanceCounter(&count);
    return static_cast<uint64_t>((count.QuadPart * 1000000) / freq.QuadPart);
#else
    using namespace std::chrono;
    return static_cast<uint64_t>(duration_cast<microseconds>(steady_clock::now().time_since_epoch()).count());
#endif
}

void sleepMs(uint32_t ms) {
#if defined(_WIN32) || defined(__CYGWIN__)
    Sleep(ms);
#else
    std::this_thread::sleep_for(std::chrono::milliseconds(ms));
#endif
}

void probeNetworking() {}

namespace {
struct ThreadArgs {
    std::function<void()> fn;
};

#if defined(_WIN32) || defined(__CYGWIN__)
DWORD WINAPI winThreadEntry(LPVOID param) {
    auto* args = static_cast<ThreadArgs*>(param);
    if (args) {
        if (args->fn) args->fn();
        delete args;
    }
    return 0;
}
#endif
}  // namespace

bool startThread(Thread& t, std::function<void()> fn, size_t stackBytes) {
#if defined(_WIN32) || defined(__CYGWIN__)
    auto* args = new ThreadArgs{std::move(fn)};
    HANDLE h = CreateThread(nullptr, stackBytes, winThreadEntry, args, 0, nullptr);
    if (!h) {
        delete args;
        return false;
    }
    t.handle = h;
    return true;
#else
    (void)stackBytes;
    auto* th = new std::thread(std::move(fn));
    t.handle = th;
    return true;
#endif
}

void Thread::join() {
    if (!handle) return;
#if defined(_WIN32) || defined(__CYGWIN__)
    HANDLE h = static_cast<HANDLE>(handle);
    WaitForSingleObject(h, INFINITE);
    CloseHandle(h);
    handle = nullptr;
#else
    auto* th = static_cast<std::thread*>(handle);
    if (th->joinable()) th->join();
    delete th;
    handle = nullptr;
#endif
}

namespace {
int g_handheldForced = -1;  // forceHandheld(): -1 not forced

#if defined(_WIN32) || defined(__CYGWIN__)
std::string readBiosRegString(const char* valueName) {
    HKEY key = nullptr;
    if (RegOpenKeyExA(HKEY_LOCAL_MACHINE, "HARDWARE\\DESCRIPTION\\System\\BIOS", 0, KEY_READ, &key) != ERROR_SUCCESS) {
        return {};
    }
    char buf[256] = {};
    DWORD type = 0;
    DWORD size = sizeof(buf) - 1;
    std::string out;
    if (RegQueryValueExA(key, valueName, nullptr, &type, reinterpret_cast<LPBYTE>(buf), &size) == ERROR_SUCCESS &&
        (type == REG_SZ || type == REG_EXPAND_SZ)) {
        buf[sizeof(buf) - 1] = '\0';
        out = buf;
    }
    RegCloseKey(key);
    return out;
}
#endif
}  // namespace

void setNoThreadPinning(bool) {}

bool isHandheld() {
    if (g_handheldForced >= 0) return g_handheldForced == 1;
    if (const char* env = std::getenv("PSBOX_HANDHELD"); env && *env) return std::strcmp(env, "0") != 0;
    if (const char* env = std::getenv("SteamDeck"); env && std::strcmp(env, "1") == 0) return true;
#if defined(_WIN32) || defined(__CYGWIN__)
    static const bool detected = [] {
        const std::string vendor = readBiosRegString("SystemManufacturer");
        const std::string product = readBiosRegString("SystemProductName");
        return handheldDmi(vendor, product);
    }();
    return detected;
#else
    return false;
#endif
}

void forceHandheld(bool on) { g_handheldForced = on ? 1 : 0; }

void setThreadAffinity(ThreadRole role, const char* name) {
#if defined(_WIN32) || defined(__CYGWIN__)
    (void)name;
    DWORD taskIndex = 0;
    const wchar_t* taskName = (role == ThreadRole::Audio) ? L"Pro Audio" : L"Games";
    HANDLE hTask = AvSetMmThreadCharacteristicsW(taskName, &taskIndex);
    if (hTask && role == ThreadRole::Audio) {
        AvSetMmThreadPriority(hTask, AVRT_PRIORITY_CRITICAL);
    }

    SYSTEM_INFO sysInfo;
    GetSystemInfo(&sysInfo);
    DWORD numCores = sysInfo.dwNumberOfProcessors;
    if (numCores < 4) return;

    DWORD_PTR mask = 0;
    switch (role) {
    case ThreadRole::Main:
        mask = 1ULL << 0;
        break;
    case ThreadRole::Network:
        mask = 1ULL << (std::min(1UL, numCores - 1));
        break;
    case ThreadRole::VideoDecode:
        mask = 1ULL << (std::min(2UL, numCores - 1));
        break;
    case ThreadRole::Audio:
        mask = 1ULL << (std::min(3UL, numCores - 1));
        break;
    case ThreadRole::Worker:
        for (DWORD c = 4; c < numCores; ++c) mask |= (1ULL << c);
        if (numCores <= 4) mask = 1ULL << (numCores - 1);
        break;
    }
    if (mask) {
        SetThreadAffinityMask(GetCurrentThread(), mask);
    }
#else
    (void)role;
    (void)name;
#endif
}

void setThreadRealtimePriority() {
#if defined(_WIN32) || defined(__CYGWIN__)
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);
#endif
}

void notify(const std::string& text) { notify(text, text); }

void notify(const std::string& text, const std::string& forLog) {
    if (toastsEnabled()) {
        XC_LOGI("NOTIFY: %s", forLog.c_str());
        toasts().push(text, nowMs());
        return;
    }
    std::printf("\n>>> %s\n\n", text.c_str());
}

bool systemKeyboardAvailable() { return false; }
bool openSystemKeyboard(const std::string&, const std::string&, size_t, KeyboardKind) { return false; }
KeyboardStatus pollSystemKeyboard(std::string&) { return KeyboardStatus::Closed; }

std::string appImagePath() { return {}; }
bool makeExecutable(const std::string&) { return true; }

uint32_t currentProcessId() {
#if defined(_WIN32) || defined(__CYGWIN__)
    return static_cast<uint32_t>(GetCurrentProcessId());
#else
    return 0;
#endif
}

bool installAndroidApk(const std::string&, std::string& err, bool* permissionRequested) {
    if (permissionRequested) *permissionRequested = false;
    err = "APK install is only supported on Android";
    return false;
}

bool openExternalUrl(const std::string&) { return false; }

bool restartApp() {
#if defined(_WIN32) || defined(__CYGWIN__)
    std::string dir = appDir();
    std::string batPath = dir + "\\update_apply.bat";
    DWORD batAttr = GetFileAttributesA(batPath.c_str());
    if (batAttr != INVALID_FILE_ATTRIBUTES && !(batAttr & FILE_ATTRIBUTE_DIRECTORY)) {
        std::string cmdLine = "cmd.exe /C \"\"" + batPath + "\"\"";
        int wlen = MultiByteToWideChar(CP_UTF8, 0, cmdLine.c_str(), -1, nullptr, 0);
        if (wlen > 0) {
            std::vector<wchar_t> wcmd(static_cast<size_t>(wlen));
            MultiByteToWideChar(CP_UTF8, 0, cmdLine.c_str(), -1, wcmd.data(), wlen);
            STARTUPINFOW si{};
            si.cb = sizeof(si);
            PROCESS_INFORMATION pi{};
            if (CreateProcessW(nullptr, wcmd.data(), nullptr, nullptr, FALSE,
                               DETACHED_PROCESS | CREATE_NEW_PROCESS_GROUP | CREATE_NO_WINDOW,
                               nullptr, nullptr, &si, &pi)) {
                CloseHandle(pi.hThread);
                CloseHandle(pi.hProcess);
                XC_LOGI("restart: launched detached update script %s", batPath.c_str());
                std::fflush(nullptr);
                std::_Exit(0);
            }
            XC_LOGE("restart: CreateProcessW for %s failed (err=%lu)", batPath.c_str(), GetLastError());
        }
        return false;
    }

    wchar_t exePath[MAX_PATH];
    DWORD len = GetModuleFileNameW(nullptr, exePath, MAX_PATH);
    if (len == 0 || len >= MAX_PATH) return false;
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    if (CreateProcessW(exePath, nullptr, nullptr, nullptr, FALSE,
                       DETACHED_PROCESS | CREATE_NEW_PROCESS_GROUP,
                       nullptr, nullptr, &si, &pi)) {
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
        std::fflush(nullptr);
        std::_Exit(0);
    }
    XC_LOGE("restart: CreateProcessW failed (err=%lu)", GetLastError());
#endif
    return false;
}
std::string firmwareVersion() { return {}; }
std::string diagnostics() { return {}; }
std::string platformName() { return "Windows"; }
bool isPS4() { return false; }
bool hasTouchscreen() { return false; }
bool isPS5() { return false; }
size_t imageCacheBudget() { return 160u << 20; }

bool readFile(const std::string& path, std::string& out) {
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return false;
    out.clear();
    char buf[8192];
    size_t n;
    while ((n = std::fread(buf, 1, sizeof buf, f)) > 0) out.append(buf, n);
    std::fclose(f);
    return true;
}

bool writeFileAtomic(const std::string& path, const std::string& data) {
    std::string tmp = path + ".tmp";
    FILE* f = std::fopen(tmp.c_str(), "wb");
    if (!f) return false;
    bool ok = std::fwrite(data.data(), 1, data.size(), f) == data.size();
    ok = (std::fflush(f) == 0) && ok;
    std::fclose(f);
    if (!ok) {
        std::remove(tmp.c_str());
        return false;
    }
#if defined(_WIN32) || defined(__CYGWIN__)
    if (!MoveFileExA(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING)) {
        std::remove(tmp.c_str());
        return false;
    }
#else
    if (std::rename(tmp.c_str(), path.c_str()) != 0) {
        std::remove(tmp.c_str());
        return false;
    }
#endif
    return true;
}

bool writeFileAtomicPrivate(const std::string& path, const std::string& data) {
    return writeFileAtomic(path, data);
}

void makePrivate(const std::string&) {}

std::string deviceHardwareId() { return {}; }

bool protectSecret(const std::string& plain, std::string& out) {
#if defined(_WIN32) || defined(__CYGWIN__)
    static constexpr char kEntropy[] = "psbox-account-seal-v3";
    DATA_BLOB inBlob{};
    inBlob.cbData = static_cast<DWORD>(plain.size());
    inBlob.pbData = reinterpret_cast<BYTE*>(const_cast<char*>(plain.data()));
    DATA_BLOB entropyBlob{};
    entropyBlob.cbData = static_cast<DWORD>(sizeof(kEntropy) - 1);
    entropyBlob.pbData = reinterpret_cast<BYTE*>(const_cast<char*>(kEntropy));
    DATA_BLOB outBlob{};
    if (!CryptProtectData(&inBlob, L"PSBox Account", &entropyBlob, nullptr, nullptr,
                          CRYPTPROTECT_UI_FORBIDDEN, &outBlob)) {
        return false;
    }
    out.assign(reinterpret_cast<const char*>(outBlob.pbData), outBlob.cbData);
    SecureZeroMemory(outBlob.pbData, outBlob.cbData);
    LocalFree(outBlob.pbData);
    return true;
#else
    (void)plain;
    (void)out;
    return false;
#endif
}

bool unprotectSecret(const std::string& blob, std::string& plain) {
#if defined(_WIN32) || defined(__CYGWIN__)
    static constexpr char kEntropy[] = "psbox-account-seal-v3";
    DATA_BLOB inBlob{};
    inBlob.cbData = static_cast<DWORD>(blob.size());
    inBlob.pbData = reinterpret_cast<BYTE*>(const_cast<char*>(blob.data()));
    DATA_BLOB entropyBlob{};
    entropyBlob.cbData = static_cast<DWORD>(sizeof(kEntropy) - 1);
    entropyBlob.pbData = reinterpret_cast<BYTE*>(const_cast<char*>(kEntropy));
    DATA_BLOB outBlob{};
    if (!CryptUnprotectData(&inBlob, nullptr, &entropyBlob, nullptr, nullptr,
                            CRYPTPROTECT_UI_FORBIDDEN, &outBlob)) {
        return false;
    }
    plain.assign(reinterpret_cast<const char*>(outBlob.pbData), outBlob.cbData);
    SecureZeroMemory(outBlob.pbData, outBlob.cbData);
    LocalFree(outBlob.pbData);
    return true;
#else
    (void)blob;
    (void)plain;
    return false;
#endif
}

void setLowLatencyNetwork(bool on) {
#if defined(_WIN32) || defined(__CYGWIN__)
    static std::atomic<bool> s_current{false};
    if (s_current.exchange(on) == on) return;

    HANDLE hClient = nullptr;
    DWORD negotiatedVer = 0;
    DWORD rc = WlanOpenHandle(2, nullptr, &negotiatedVer, &hClient);
    if (rc != ERROR_SUCCESS) {
        XC_LOGD("wlan: WlanOpenHandle returned %lu (service may be inactive)", rc);
        return;
    }

    PWLAN_INTERFACE_INFO_LIST pIfList = nullptr;
    if (WlanEnumInterfaces(hClient, nullptr, &pIfList) == ERROR_SUCCESS && pIfList) {
        BOOL mediaStreaming = on ? TRUE : FALSE;
        for (DWORD i = 0; i < pIfList->dwNumberOfItems; ++i) {
            PWLAN_INTERFACE_INFO pInfo = &pIfList->InterfaceInfo[i];
            DWORD setRc = WlanSetInterface(
                hClient,
                &pInfo->InterfaceGuid,
                wlan_intf_opcode_media_streaming_mode,
                sizeof(BOOL),
                &mediaStreaming,
                nullptr
            );
            if (setRc == ERROR_SUCCESS) {
                XC_LOGI("wlan: interface %lu low-latency streaming mode %s",
                        i, on ? "enabled" : "disabled");
            }
        }
        WlanFreeMemory(pIfList);
    }
    WlanCloseHandle(hClient, nullptr);
#else
    (void)on;
#endif
}

void setBackgroundSessionActive(bool, const std::string&, const std::string&) {}

void getCodeBounds(uintptr_t& base, uintptr_t& end) {
    base = 0;
    end = 0;
#if defined(_WIN32) || defined(__CYGWIN__)
    HMODULE hExe = GetModuleHandleA(nullptr);
    if (!hExe) return;
    uintptr_t modBase = reinterpret_cast<uintptr_t>(hExe);
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(modBase);
    if (dos->e_magic != IMAGE_DOS_SIGNATURE || dos->e_lfanew <= 0 || dos->e_lfanew >= 0x10000) return;
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(modBase + static_cast<size_t>(dos->e_lfanew));
    if (nt->Signature != IMAGE_NT_SIGNATURE || nt->OptionalHeader.SizeOfImage == 0) return;
    base = modBase;
    end = modBase + static_cast<uintptr_t>(nt->OptionalHeader.SizeOfImage);
#endif
}

bool findModuleByAddr(uintptr_t addr, char* nameBuf, size_t nameCap, uintptr_t& baseAddr) {
    baseAddr = 0;
    if (nameBuf && nameCap > 0) nameBuf[0] = 0;
#if defined(_WIN32) || defined(__CYGWIN__)
    if (addr == 0 || !nameBuf || nameCap == 0) return false;
    HMODULE hMod = nullptr;
    if (!GetModuleHandleExA(
            GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
            reinterpret_cast<LPCSTR>(addr), &hMod) ||
        !hMod) {
        return false;
    }
    uintptr_t base = reinterpret_cast<uintptr_t>(hMod);
    if (addr < base) return false;

    char path[MAX_PATH * 2] = {};
    DWORD n = GetModuleFileNameA(hMod, path, static_cast<DWORD>(sizeof(path)));
    if (n == 0 || n >= sizeof(path)) return false;
    path[n] = 0;

    const char* name = path;
    for (const char* p = path; *p; ++p) {
        if (*p == '\\' || *p == '/') name = p + 1;
    }
    if (!name[0]) return false;

    std::strncpy(nameBuf, name, nameCap - 1);
    nameBuf[nameCap - 1] = 0;
    if (nameBuf[0] == 0) return false;
    baseAddr = base;
    return true;
#else
    (void)addr;
    return false;
#endif
}

void extractSignalContext(void*, void*, uintptr_t& pc, uintptr_t& rbp, uintptr_t& rsp, uintptr_t& faultAddr) {
    pc = 0; rbp = 0; rsp = 0; faultAddr = 0;
}

bool isAppInForeground() { return true; }
void setAppForeground(bool) {}
bool hasInternetConnection() { return true; }

std::string systemLocale() {
#if defined(_WIN32) || defined(__CYGWIN__)
    wchar_t buf[LOCALE_NAME_MAX_LENGTH]{};
    if (GetUserDefaultLocaleName(buf, LOCALE_NAME_MAX_LENGTH) > 0) {
        std::string out;
        for (size_t i = 0; i < LOCALE_NAME_MAX_LENGTH && buf[i] != 0; ++i) {
            if (buf[i] < 128) out.push_back(static_cast<char>(buf[i]));
        }
        return out;
    }
#endif
    return {};
}

}  // namespace xc::platform

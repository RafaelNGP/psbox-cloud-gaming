// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP
// The Android platform layer (psbox): app data directory in internal storage,
// assets from package, POSIX threads and networking.
#include "app/loft_rtc.h"
#include "app/web_server.h"
#include <cstdint>
#include "platform/platform.h"
#include "platform/secondary_display.h"
#include "util/log.h"

#include <algorithm>
#include <arpa/inet.h>
#include <atomic>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <mutex>
#include <netdb.h>
#include <netinet/in.h>
#include <pthread.h>
#include <sys/socket.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#if defined(__ANDROID__)
#include <android/bitmap.h>
#include <android/log.h>
#include <jni.h>
#include <dlfcn.h>
#include <signal.h>
#include <ucontext.h>

// Android Bionic libc introduced iconv in API 28 (Android 9.0).
// When targeting minSdk 26 (Android 8.0), prebuilt FFmpeg's subtitle decoder
// references iconv_open, iconv, and iconv_close. Providing weak fallback
// definitions satisfies the linker for API 26-27 without breaking API 28+.
extern "C" {
__attribute__((weak)) void* iconv_open(const char* tocode, const char* fromcode) {
    (void)tocode; (void)fromcode;
    return reinterpret_cast<void*>(-1);
}

__attribute__((weak)) size_t iconv(void* cd, char** inbuf, size_t* inbytesleft, char** outbuf, size_t* outbytesleft) {
    (void)cd; (void)inbuf; (void)inbytesleft; (void)outbuf; (void)outbytesleft;
    return static_cast<size_t>(-1);
}

__attribute__((weak)) int iconv_close(void* cd) {
    (void)cd;
    return 0;
}
}
#endif

namespace xc::platform {

namespace {
std::string g_dataDir;
std::string g_dataDirNote;

void makeDirs(const std::string& path) {
    for (size_t i = 1; i <= path.size(); ++i) {
        if (i == path.size() || path[i] == '/') {
            ::mkdir(path.substr(0, i).c_str(), 0700);
        }
    }
}
}  // namespace

bool init() {
    const char* env = std::getenv("XCLOUD_DATA_DIR");
    if (env && *env) {
        g_dataDir = env;
    } else {
        g_dataDir = "/data/data/com.rafaelngp.psbox/files";
    }
    makeDirs(g_dataDir);
#if defined(__ANDROID__)
    __android_log_print(ANDROID_LOG_INFO, "PSBox", "platform_android init: dataDir=%s", g_dataDir.c_str());
#endif
    return true;
}

void shutdown() {}

std::string dataDir() { return g_dataDir; }
std::string dataDirNote() { return g_dataDirNote; }
bool dataDirWritable() { return true; }
int dataDirErrno() { return 0; }
std::string appDir() { return g_dataDir; }
std::string assetDir() {
    const char* env = std::getenv("XCLOUD_ASSETS");
    if (env && *env) return env;
    return g_dataDir + "/assets";
}
std::string caBundlePath() {
    const char* env = std::getenv("XCLOUD_CA_BUNDLE");
    if (env && *env) return env;
    return assetDir() + "/cacert.pem";
}

bool randomBytes(void* out, size_t len) {
    int fd = ::open("/dev/urandom", O_RDONLY);
    if (fd < 0) return false;
    auto* p = static_cast<unsigned char*>(out);
    while (len > 0) {
        ssize_t n = ::read(fd, p, len);
        if (n <= 0) {
            ::close(fd);
            return false;
        }
        p += n;
        len -= static_cast<size_t>(n);
    }
    ::close(fd);
    return true;
}

namespace {
std::atomic<bool> g_appInForeground{true};
}  // namespace

bool isAppInForeground() {
    return g_appInForeground.load(std::memory_order_acquire);
}

void setAppForeground(bool fg) {
    const bool prev = g_appInForeground.exchange(fg, std::memory_order_acq_rel);
    if (prev != fg) {
#if defined(__ANDROID__)
        __android_log_print(ANDROID_LOG_INFO, "PSBox", "android lifecycle: foreground=%d", fg ? 1 : 0);
#endif
    }
}

bool hasInternetConnection() {
#if defined(__ANDROID__)
    typedef void* (*PFN_GetJNIEnv)();
    typedef void* (*PFN_GetActivity)();
    static auto pfnGetJNIEnv = reinterpret_cast<PFN_GetJNIEnv>(dlsym(RTLD_DEFAULT, "SDL_GetAndroidJNIEnv"));
    static auto pfnGetActivity = reinterpret_cast<PFN_GetActivity>(dlsym(RTLD_DEFAULT, "SDL_GetAndroidActivity"));
    if (!pfnGetJNIEnv) return true;
    auto* env = static_cast<JNIEnv*>(pfnGetJNIEnv());
    if (!env) return true;
    jclass cls = nullptr;
    jobject activity = pfnGetActivity ? static_cast<jobject>(pfnGetActivity()) : nullptr;
    if (activity) {
        cls = env->GetObjectClass(activity);
        env->DeleteLocalRef(activity);
    }
    if (!cls) {
        cls = env->FindClass("com/rafaelngp/psbox/MainActivity");
    }
    if (!cls) {
        if (env->ExceptionCheck()) env->ExceptionClear();
        return true;
    }
    jboolean ok = JNI_TRUE;
    jmethodID mid = env->GetStaticMethodID(cls, "hasActiveNetwork", "()Z");
    if (mid) {
        ok = env->CallStaticBooleanMethod(cls, mid);
    }
    if (env->ExceptionCheck()) {
        env->ExceptionClear();
        ok = JNI_TRUE;
    }
    env->DeleteLocalRef(cls);
    return ok == JNI_TRUE;
#else
    return true;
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

    // Android 15+ blocks outbound DNS for cached background UIDs (EAI_NODATA /
    // "No address associated with hostname") and can also drop DNS briefly
    // during app-resume or Wi-Fi handover. Retry transient failures and give
    // foreground transitions a moment to unblock netd.
    static constexpr uint32_t kBackoffMs[] = {150, 350, 700, 1200};
    int lastRc = 0;
    bool waitedForForeground = false;
    for (int attempt = 0; attempt <= 4; ++attempt) {
        addrinfo* res = nullptr;
        const int rc = ::getaddrinfo(host.c_str(), nullptr, &hints, &res);
        if (rc == 0 && res) {
            for (addrinfo* p = res; p != nullptr; p = p->ai_next) {
                if (p->ai_family == AF_INET && p->ai_addr) {
                    uint32_t a = reinterpret_cast<sockaddr_in*>(p->ai_addr)->sin_addr.s_addr;
                    if (std::find(addrs.begin(), addrs.end(), a) == addrs.end()) {
                        addrs.push_back(a);
                    }
                }
            }
            ::freeaddrinfo(res);
            if (!addrs.empty()) {
                if (attempt > 0) {
#if defined(__ANDROID__)
                    __android_log_print(ANDROID_LOG_INFO, "PSBox",
                                        "android dns: resolved %s on retry %d (%zu addr, fg=%d)",
                                        host.c_str(), attempt, addrs.size(), isAppInForeground() ? 1 : 0);
#endif
                }
                return true;
            }
            lastRc = EAI_NODATA;
        } else {
            if (res) ::freeaddrinfo(res);
            lastRc = rc;
        }

        const bool retryable = (lastRc == EAI_AGAIN || lastRc == EAI_NODATA || lastRc == EAI_NONAME);
        if (attempt == 0 && !hasInternetConnection()) {
#if defined(__ANDROID__)
            __android_log_print(ANDROID_LOG_WARN, "PSBox",
                                "android net: no active network while resolving %s", host.c_str());
#endif
            err = "No internet connection (Wi-Fi/network disconnected)";
            return false;
        }
        if (!retryable || attempt == 4) break;

        // If backgrounded during transition back from browser, wait briefly for foreground
        // at most once per lookup; if still backgrounded afterward, stop retrying to avoid
        // blocking the caller thread for multiple seconds while Android netd blocks DNS.
        if (!isAppInForeground()) {
            if (waitedForForeground) break;
            waitedForForeground = true;
            const uint64_t waitEnd = nowMs() + 1500;
            while (!isAppInForeground() && nowMs() < waitEnd) {
                sleepMs(50);
            }
            if (isAppInForeground()) {
                sleepMs(150);
                continue;
            }
            break;
        }
        sleepMs(kBackoffMs[attempt]);
    }

#if defined(__ANDROID__)
    __android_log_print(ANDROID_LOG_WARN, "PSBox",
                        "android dns: resolveIPv4(%s) failed after retries: rc=%d (%s) fg=%d",
                        host.c_str(), lastRc, gai_strerror(lastRc), isAppInForeground() ? 1 : 0);
#endif
    err = "DNS lookup failed for " + host + ": " + gai_strerror(lastRc);
    return false;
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
#if defined(__ANDROID__)
    __android_log_print(ANDROID_LOG_INFO, "PSBox", "%s", text.c_str());
#else
    std::printf("[Android Notify] %s (%s)\n", text.c_str(), forLog.c_str());
#endif
}

void makePrivate(const std::string& path) { ::chmod(path.c_str(), 0600); }

#if defined(__ANDROID__)
namespace {
std::mutex g_kbMutex;
KeyboardStatus g_kbStatus = KeyboardStatus::Closed;
std::string g_kbText;
}  // namespace

bool systemKeyboardAvailable() { return true; }

bool openSystemKeyboard(const std::string& title, const std::string& text, size_t maxLength, KeyboardKind kind) {
    {
        std::lock_guard<std::mutex> lock(g_kbMutex);
        if (g_kbStatus == KeyboardStatus::Open) return false;
        g_kbStatus = KeyboardStatus::Open;
        g_kbText.clear();
    }
    typedef void* (*PFN_GetJNIEnv)();
    typedef void* (*PFN_GetActivity)();
    static auto pfnGetJNIEnv = reinterpret_cast<PFN_GetJNIEnv>(dlsym(RTLD_DEFAULT, "SDL_GetAndroidJNIEnv"));
    static auto pfnGetActivity = reinterpret_cast<PFN_GetActivity>(dlsym(RTLD_DEFAULT, "SDL_GetAndroidActivity"));
    auto* env = pfnGetJNIEnv ? static_cast<JNIEnv*>(pfnGetJNIEnv()) : nullptr;
    if (!env) {
        std::lock_guard<std::mutex> lock(g_kbMutex);
        g_kbStatus = KeyboardStatus::Closed;
        return false;
    }
    jclass cls = nullptr;
    jobject activity = pfnGetActivity ? static_cast<jobject>(pfnGetActivity()) : nullptr;
    if (activity) {
        cls = env->GetObjectClass(activity);
        env->DeleteLocalRef(activity);
    }
    if (!cls) cls = env->FindClass("com/rafaelngp/psbox/MainActivity");
    if (!cls) {
        if (env->ExceptionCheck()) env->ExceptionClear();
        std::lock_guard<std::mutex> lock(g_kbMutex);
        g_kbStatus = KeyboardStatus::Closed;
        return false;
    }
    jmethodID mid = env->GetStaticMethodID(cls, "showSystemKeyboard", "(Ljava/lang/String;Ljava/lang/String;II)Z");
    if (!mid) {
        if (env->ExceptionCheck()) env->ExceptionClear();
        env->DeleteLocalRef(cls);
        std::lock_guard<std::mutex> lock(g_kbMutex);
        g_kbStatus = KeyboardStatus::Closed;
        return false;
    }
    jstring jtitle = env->NewStringUTF(title.c_str());
    jstring jtext = env->NewStringUTF(text.c_str());
    jint jmax = maxLength > 2048 ? 2048 : static_cast<jint>(maxLength);
    jint jkind = static_cast<jint>(kind);
    jboolean ok = env->CallStaticBooleanMethod(cls, mid, jtitle, jtext, jmax, jkind);
    if (jtitle) env->DeleteLocalRef(jtitle);
    if (jtext) env->DeleteLocalRef(jtext);
    if (env->ExceptionCheck()) {
        env->ExceptionClear();
        ok = JNI_FALSE;
    }
    env->DeleteLocalRef(cls);
    if (ok != JNI_TRUE) {
        std::lock_guard<std::mutex> lock(g_kbMutex);
        g_kbStatus = KeyboardStatus::Closed;
        return false;
    }
    return true;
}

KeyboardStatus pollSystemKeyboard(std::string& text) {
    std::lock_guard<std::mutex> lock(g_kbMutex);
    if (g_kbStatus == KeyboardStatus::Accepted) {
        text = std::move(g_kbText);
        g_kbText.clear();
        g_kbStatus = KeyboardStatus::Closed;
        return KeyboardStatus::Accepted;
    }
    if (g_kbStatus == KeyboardStatus::Cancelled) {
        g_kbText.clear();
        g_kbStatus = KeyboardStatus::Closed;
        return KeyboardStatus::Cancelled;
    }
    return g_kbStatus;
}

extern "C" JNIEXPORT void JNICALL
Java_com_rafaelngp_psbox_MainActivity_nativeOnSystemKeyboardResult(JNIEnv* env, jclass, jboolean accepted,
                                                                   jstring jtext) {
    std::string result;
    if (accepted == JNI_TRUE && jtext) {
        const char* chars = env->GetStringUTFChars(jtext, nullptr);
        if (chars) {
            result = chars;
            env->ReleaseStringUTFChars(jtext, chars);
        }
    }
    std::lock_guard<std::mutex> lock(g_kbMutex);
    if (accepted == JNI_TRUE) {
        g_kbText = std::move(result);
        g_kbStatus = KeyboardStatus::Accepted;
    } else {
        g_kbText.clear();
        g_kbStatus = KeyboardStatus::Cancelled;
    }
}
bool openExternalUrl(const std::string& url) {
    if (url.empty()) return false;
    typedef void* (*PFN_GetJNIEnv)();
    typedef void* (*PFN_GetActivity)();
    static auto pfnGetJNIEnv = reinterpret_cast<PFN_GetJNIEnv>(dlsym(RTLD_DEFAULT, "SDL_GetAndroidJNIEnv"));
    static auto pfnGetActivity = reinterpret_cast<PFN_GetActivity>(dlsym(RTLD_DEFAULT, "SDL_GetAndroidActivity"));
    if (!pfnGetJNIEnv || !pfnGetActivity) return false;
    JNIEnv* env = reinterpret_cast<JNIEnv*>(pfnGetJNIEnv());
    jobject activity = reinterpret_cast<jobject>(pfnGetActivity());
    if (!env || !activity) return false;
    jclass cls = env->GetObjectClass(activity);
    bool ok = false;
    if (cls) {
        jmethodID mid = env->GetStaticMethodID(cls, "openUrlOnAndroid", "(Ljava/lang/String;)Z");
        if (mid) {
            jstring jurl = env->NewStringUTF(url.c_str());
            ok = (env->CallStaticBooleanMethod(cls, mid, jurl) == JNI_TRUE);
            env->DeleteLocalRef(jurl);
        }
        if (env->ExceptionCheck()) env->ExceptionClear();
        env->DeleteLocalRef(cls);
    }
    env->DeleteLocalRef(activity);
    return ok;
}
#else
bool systemKeyboardAvailable() { return false; }
bool openSystemKeyboard(const std::string&, const std::string&, size_t, KeyboardKind) { return false; }
KeyboardStatus pollSystemKeyboard(std::string&) { return KeyboardStatus::Closed; }
bool openExternalUrl(const std::string&) { return false; }
#endif

#if defined(__ANDROID__)
bool installAndroidApk(const std::string& apkPath, std::string& err, bool* permissionRequested) {
    if (permissionRequested) *permissionRequested = false;
    struct stat st{};
    if (::stat(apkPath.c_str(), &st) != 0 || !S_ISREG(st.st_mode)) {
        err = "APK file not found: " + apkPath;
        return false;
    }
    typedef void* (*PFN_GetJNIEnv)();
    typedef void* (*PFN_GetActivity)();
    static auto pfnGetJNIEnv = reinterpret_cast<PFN_GetJNIEnv>(dlsym(RTLD_DEFAULT, "SDL_GetAndroidJNIEnv"));
    static auto pfnGetActivity = reinterpret_cast<PFN_GetActivity>(dlsym(RTLD_DEFAULT, "SDL_GetAndroidActivity"));
    if (!pfnGetJNIEnv) {
        err = "JNI environment unavailable";
        return false;
    }
    auto* env = static_cast<JNIEnv*>(pfnGetJNIEnv());
    if (!env) {
        err = "JNIEnv is null";
        return false;
    }
    jclass cls = nullptr;
    jobject activity = pfnGetActivity ? static_cast<jobject>(pfnGetActivity()) : nullptr;
    if (activity) {
        cls = env->GetObjectClass(activity);
        env->DeleteLocalRef(activity);
    }
    if (!cls) {
        cls = env->FindClass("com/rafaelngp/psbox/MainActivity");
    }
    if (!cls) {
        if (env->ExceptionCheck()) env->ExceptionClear();
        err = "MainActivity class not found via JNI";
        return false;
    }
    jstring jpath = env->NewStringUTF(apkPath.c_str());
    int status = 0;
    jmethodID statusMid = env->GetStaticMethodID(cls, "installUpdateApkStatus", "(Ljava/lang/String;)I");
    if (statusMid && jpath) {
        status = static_cast<int>(env->CallStaticIntMethod(cls, statusMid, jpath));
    } else {
        if (env->ExceptionCheck()) env->ExceptionClear();
        jmethodID mid = env->GetStaticMethodID(cls, "installUpdateApk", "(Ljava/lang/String;)Z");
        if (!mid) {
            if (env->ExceptionCheck()) env->ExceptionClear();
            if (jpath) env->DeleteLocalRef(jpath);
            env->DeleteLocalRef(cls);
            err = "MainActivity.installUpdateApk method not found";
            return false;
        }
        if (jpath) {
            status = (env->CallStaticBooleanMethod(cls, mid, jpath) == JNI_TRUE) ? 1 : 0;
        }
    }
    if (jpath) env->DeleteLocalRef(jpath);
    if (env->ExceptionCheck()) {
        env->ExceptionClear();
        status = 0;
    }
    env->DeleteLocalRef(cls);
    if (status == 2 && permissionRequested) *permissionRequested = true;
    if (status == 0) {
        err = "MainActivity.installUpdateApk returned failure for " + apkPath;
        return false;
    }
    return true;
}
#endif

bool restartApp() {
    std::string apkPath = dataDir() + "/updates/update.apk";
    struct stat st{};
    if (::stat(apkPath.c_str(), &st) == 0 && S_ISREG(st.st_mode)) {
        std::string err;
        return installAndroidApk(apkPath, err);
    }
    return false;
}

std::string firmwareVersion() { return {}; }
std::string diagnostics() { return {}; }
std::string platformName() { return "Android"; }
bool isPS4() { return false; }

bool hasTouchscreen() {
#if defined(__ANDROID__)
    static int s_cached = -1;
    if (s_cached >= 0) return s_cached != 0;
    typedef void* (*PFN_GetJNIEnv)();
    typedef void* (*PFN_GetActivity)();
    static auto pfnGetJNIEnv = reinterpret_cast<PFN_GetJNIEnv>(dlsym(RTLD_DEFAULT, "SDL_GetAndroidJNIEnv"));
    static auto pfnGetActivity = reinterpret_cast<PFN_GetActivity>(dlsym(RTLD_DEFAULT, "SDL_GetAndroidActivity"));
    if (!pfnGetJNIEnv || !pfnGetActivity) return false;
    auto* env = static_cast<JNIEnv*>(pfnGetJNIEnv());
    auto activity = static_cast<jobject>(pfnGetActivity());
    if (!env || !activity) return false;
    bool result = false;
    jclass cls = env->GetObjectClass(activity);
    if (cls) {
        jmethodID mid = env->GetStaticMethodID(cls, "hasTouchscreen", "()Z");
        if (mid) {
            result = (env->CallStaticBooleanMethod(cls, mid) == JNI_TRUE);
            s_cached = result ? 1 : 0;
        }
        if (env->ExceptionCheck()) env->ExceptionClear();
        env->DeleteLocalRef(cls);
    }
    env->DeleteLocalRef(activity);
    return result;
#else
    return false;
#endif
}
bool isPS5() { return false; }
size_t imageCacheBudget() { return 96u << 20; }

void setNoThreadPinning(bool) {}
bool isHandheld() { return false; }
void forceHandheld(bool) {}

namespace {
void setAndroidThreadPriority(int nicePrio) {
#if defined(__ANDROID__)
    bool appliedViaJni = false;
    typedef void* (*PFN_GetJNIEnv)();
    static auto pfnGetJNIEnv = reinterpret_cast<PFN_GetJNIEnv>(dlsym(RTLD_DEFAULT, "SDL_GetAndroidJNIEnv"));
    if (pfnGetJNIEnv) {
        if (auto* env = static_cast<JNIEnv*>(pfnGetJNIEnv())) {
            jclass procCls = env->FindClass("android/os/Process");
            if (procCls) {
                jmethodID mid = env->GetStaticMethodID(procCls, "setThreadPriority", "(I)V");
                if (mid) {
                    env->CallStaticVoidMethod(procCls, mid, static_cast<jint>(nicePrio));
                    if (!env->ExceptionCheck()) {
                        appliedViaJni = true;
                    } else {
                        env->ExceptionClear();
                    }
                }
                env->DeleteLocalRef(procCls);
            }
        }
    }
    if (!appliedViaJni) {
        // Target ONLY the calling thread (TID) so we never clobber process-wide thread priorities.
        const id_t tid = static_cast<id_t>(::gettid());
        int rc = ::setpriority(PRIO_PROCESS, tid, nicePrio);
        if (rc != 0 && nicePrio < 0) {
            ::setpriority(PRIO_PROCESS, tid, std::max(nicePrio, -8));
        }
    }
#else
    (void)nicePrio;
#endif
}
}  // namespace

void setThreadAffinity(ThreadRole role, const char* name) {
#if defined(__ANDROID__)
    if (name && *name) {
        char threadName[16]{};
        std::strncpy(threadName, name, 15);
        pthread_setname_np(pthread_self(), threadName);
    }
    switch (role) {
    case ThreadRole::Audio:
        setAndroidThreadPriority(-19); // THREAD_PRIORITY_URGENT_AUDIO
        break;
    case ThreadRole::VideoDecode:
        setAndroidThreadPriority(-8);  // THREAD_PRIORITY_URGENT_DISPLAY
        break;
    case ThreadRole::Network:
        setAndroidThreadPriority(-4);  // THREAD_PRIORITY_DISPLAY
        break;
    case ThreadRole::Main:
        setAndroidThreadPriority(-10); // Top-app boost
        break;
    case ThreadRole::Worker:
        setAndroidThreadPriority(0);   // THREAD_PRIORITY_DEFAULT
        break;
    }
#else
    (void)role; (void)name;
#endif
}

void setThreadRealtimePriority() {
#if defined(__ANDROID__)
    setAndroidThreadPriority(-19);
    struct sched_param param{};
    param.sched_priority = 1;
    pthread_setschedparam(pthread_self(), SCHED_RR, &param);
#endif
}

void setLowLatencyNetwork(bool on) {
#if defined(__ANDROID__)
    typedef void* (*PFN_GetJNIEnv)();
    typedef void* (*PFN_GetActivity)();
    static auto pfnGetJNIEnv = reinterpret_cast<PFN_GetJNIEnv>(dlsym(RTLD_DEFAULT, "SDL_GetAndroidJNIEnv"));
    static auto pfnGetActivity = reinterpret_cast<PFN_GetActivity>(dlsym(RTLD_DEFAULT, "SDL_GetAndroidActivity"));
    if (!pfnGetJNIEnv) return;
    auto* env = static_cast<JNIEnv*>(pfnGetJNIEnv());
    if (!env) return;
    jclass cls = nullptr;
    jobject activity = pfnGetActivity ? static_cast<jobject>(pfnGetActivity()) : nullptr;
    if (activity) {
        cls = env->GetObjectClass(activity);
        env->DeleteLocalRef(activity);
    }
    if (!cls) {
        cls = env->FindClass("com/rafaelngp/psbox/MainActivity");
    }
    if (!cls) {
        if (env->ExceptionCheck()) env->ExceptionClear();
        return;
    }
    jmethodID mid = env->GetStaticMethodID(cls, "setLowLatencyWifi", "(Z)V");
    if (mid) {
        env->CallStaticVoidMethod(cls, mid, static_cast<jboolean>(on));
    }
    if (env->ExceptionCheck()) {
        env->ExceptionClear();
    }
    env->DeleteLocalRef(cls);
#else
    (void)on;
#endif
}

void setBackgroundSessionActive(bool active, const std::string& title, const std::string& detail) {
#if defined(__ANDROID__)
    // JNI NewStringUTF expects Modified UTF-8 (BMP only; 4-byte UTF-8 aborts CheckJNI).
    auto sanitizeForMutf8 = [](const std::string& in) {
        std::string out;
        out.reserve(in.size());
        const size_t n = in.size();
        for (size_t i = 0; i < n;) {
            const unsigned char c = static_cast<unsigned char>(in[i]);
            if (c > 0 && c < 0x80) {
                out.push_back(static_cast<char>(c));
                ++i;
            } else if ((c & 0xE0) == 0xC0 && i + 1 < n &&
                       (static_cast<unsigned char>(in[i + 1]) & 0xC0) == 0x80) {
                out.append(in, i, 2);
                i += 2;
            } else if ((c & 0xF0) == 0xE0 && i + 2 < n &&
                       (static_cast<unsigned char>(in[i + 1]) & 0xC0) == 0x80 &&
                       (static_cast<unsigned char>(in[i + 2]) & 0xC0) == 0x80) {
                out.append(in, i, 3);
                i += 3;
            } else if ((c & 0xF8) == 0xF0 && i + 3 < n) {
                // Skip 4-byte supplemental UTF-8 (e.g. emoji) to avoid ART CheckJNI abort.
                i += 4;
            } else {
                ++i;
            }
        }
        return out;
    };
    typedef void* (*PFN_GetJNIEnv)();
    typedef void* (*PFN_GetActivity)();
    static auto pfnGetJNIEnv = reinterpret_cast<PFN_GetJNIEnv>(dlsym(RTLD_DEFAULT, "SDL_GetAndroidJNIEnv"));
    static auto pfnGetActivity = reinterpret_cast<PFN_GetActivity>(dlsym(RTLD_DEFAULT, "SDL_GetAndroidActivity"));
    if (!pfnGetJNIEnv) return;
    auto* env = static_cast<JNIEnv*>(pfnGetJNIEnv());
    if (!env) return;
    jclass cls = nullptr;
    jobject activity = pfnGetActivity ? static_cast<jobject>(pfnGetActivity()) : nullptr;
    if (activity) {
        cls = env->GetObjectClass(activity);
        env->DeleteLocalRef(activity);
    }
    if (!cls) {
        cls = env->FindClass("com/rafaelngp/psbox/MainActivity");
    }
    if (!cls) {
        if (env->ExceptionCheck()) env->ExceptionClear();
        return;
    }
    jmethodID mid = env->GetStaticMethodID(cls, "setStreamForegroundService",
                                           "(ZLjava/lang/String;Ljava/lang/String;)V");
    if (mid) {
        const std::string safeTitle = sanitizeForMutf8(title);
        const std::string safeDetail = sanitizeForMutf8(detail);
        jstring jtitle = env->NewStringUTF(safeTitle.c_str());
        jstring jdetail = env->NewStringUTF(safeDetail.c_str());
        env->CallStaticVoidMethod(cls, mid, static_cast<jboolean>(active), jtitle, jdetail);
        if (jtitle) env->DeleteLocalRef(jtitle);
        if (jdetail) env->DeleteLocalRef(jdetail);
    }
    if (env->ExceptionCheck()) {
        env->ExceptionClear();
    }
    env->DeleteLocalRef(cls);
#else
    (void)active;
    (void)title;
    (void)detail;
#endif
}
void getCodeBounds(uintptr_t& base, uintptr_t& end) { base = 0; end = 0; }
bool findModuleByAddr(uintptr_t addr, char* nameBuf, size_t nameSize, uintptr_t& base) {
#if defined(__ANDROID__)
    Dl_info info{};
    if (addr == 0 || dladdr(reinterpret_cast<const void*>(addr), &info) == 0 || !info.dli_fbase) {
        return false;
    }
    base = reinterpret_cast<uintptr_t>(info.dli_fbase);
    if (nameBuf && nameSize > 0) {
        const char* raw = info.dli_fname ? info.dli_fname : "unknown";
        const char* slash = std::strrchr(raw, '/');
        const char* shortName = slash ? slash + 1 : raw;
        std::snprintf(nameBuf, nameSize, "%s", shortName);
    }
    return true;
#else
    (void)addr; (void)nameBuf; (void)nameSize; (void)base;
    return false;
#endif
}
void extractSignalContext(void* uctxPtr, void* infoPtr, uintptr_t& pc, uintptr_t& rbp, uintptr_t& rsp, uintptr_t& faultAddr) {
    pc = 0; rbp = 0; rsp = 0; faultAddr = 0;
#if defined(__ANDROID__)
    if (infoPtr) {
        const auto* si = static_cast<const siginfo_t*>(infoPtr);
        faultAddr = reinterpret_cast<uintptr_t>(si->si_addr);
    }
    if (uctxPtr) {
        const auto* uc = static_cast<const ucontext_t*>(uctxPtr);
#if defined(__aarch64__)
        pc = static_cast<uintptr_t>(uc->uc_mcontext.pc);
        rbp = static_cast<uintptr_t>(uc->uc_mcontext.regs[29]);
        rsp = static_cast<uintptr_t>(uc->uc_mcontext.sp);
#elif defined(__arm__)
        pc = static_cast<uintptr_t>(uc->uc_mcontext.arm_pc);
        rbp = static_cast<uintptr_t>(uc->uc_mcontext.arm_fp);
        rsp = static_cast<uintptr_t>(uc->uc_mcontext.arm_sp);
#elif defined(__x86_64__)
        pc = static_cast<uintptr_t>(uc->uc_mcontext.gregs[REG_RIP]);
        rbp = static_cast<uintptr_t>(uc->uc_mcontext.gregs[REG_RBP]);
        rsp = static_cast<uintptr_t>(uc->uc_mcontext.gregs[REG_RSP]);
#endif
    }
#else
    (void)infoPtr; (void)uctxPtr;
#endif
}

std::string systemLocale() {
#if defined(__ANDROID__)
    typedef void* (*PFN_GetJNIEnv)();
    static auto pfnGetJNIEnv = reinterpret_cast<PFN_GetJNIEnv>(dlsym(RTLD_DEFAULT, "SDL_GetAndroidJNIEnv"));
    if (auto* env = pfnGetJNIEnv ? static_cast<JNIEnv*>(pfnGetJNIEnv()) : nullptr) {
        jclass locCls = env->FindClass("java/util/Locale");
        if (locCls) {
            jmethodID getDef = env->GetStaticMethodID(locCls, "getDefault", "()Ljava/util/Locale;");
            jmethodID toTag = env->GetMethodID(locCls, "toLanguageTag", "()Ljava/lang/String;");
            if (getDef && toTag) {
                jobject locObj = env->CallStaticObjectMethod(locCls, getDef);
                if (locObj && !env->ExceptionCheck()) {
                    auto jtag = static_cast<jstring>(env->CallObjectMethod(locObj, toTag));
                    if (jtag && !env->ExceptionCheck()) {
                        const char* chars = env->GetStringUTFChars(jtag, nullptr);
                        std::string out = chars ? chars : "";
                        if (chars) env->ReleaseStringUTFChars(jtag, chars);
                        env->DeleteLocalRef(jtag);
                        env->DeleteLocalRef(locObj);
                        env->DeleteLocalRef(locCls);
                        if (!out.empty()) return out;
                    } else {
                        if (env->ExceptionCheck()) env->ExceptionClear();
                        if (jtag) env->DeleteLocalRef(jtag);
                    }
                    env->DeleteLocalRef(locObj);
                } else if (env->ExceptionCheck()) {
                    env->ExceptionClear();
                }
            } else if (env->ExceptionCheck()) {
                env->ExceptionClear();
            }
            env->DeleteLocalRef(locCls);
        } else if (env->ExceptionCheck()) {
            env->ExceptionClear();
        }
    }
#endif
    const char* val = std::getenv("LANG");
    if (val && *val && std::strcmp(val, "C") != 0 && std::strcmp(val, "POSIX") != 0) return val;
    return {};
}

std::string deviceHardwareId() {
    return "android:" + std::to_string(static_cast<unsigned long>(::getuid()));
}

bool protectSecret(const std::string&, std::string&) { return false; }
bool unprotectSecret(const std::string&, std::string&) { return false; }

}  // namespace xc::platform

#if defined(__ANDROID__)
extern "C" JNIEXPORT void JNICALL
Java_com_rafaelngp_psbox_SmartGlassActivity_nativeSetSecondaryAttached(JNIEnv*, jclass, jboolean attached) {
    xc::platform::setSecondaryDisplayAttached(attached != JNI_FALSE);
}

extern "C" JNIEXPORT jlong JNICALL
Java_com_rafaelngp_psbox_SmartGlassActivity_nativeGetSecondaryFrameGen(JNIEnv*, jclass) {
    return static_cast<jlong>(xc::platform::secondaryFrameGeneration());
}

extern "C" JNIEXPORT jboolean JNICALL
Java_com_rafaelngp_psbox_SmartGlassActivity_nativeCopySecondaryBitmap(JNIEnv* env, jclass, jobject bitmap) {
    if (!env || !bitmap) return JNI_FALSE;
    AndroidBitmapInfo info{};
    if (AndroidBitmap_getInfo(env, bitmap, &info) != ANDROID_BITMAP_RESULT_SUCCESS) return JNI_FALSE;
    if (info.format != ANDROID_BITMAP_FORMAT_RGBA_8888) return JNI_FALSE;
    void* pixels = nullptr;
    if (AndroidBitmap_lockPixels(env, bitmap, &pixels) != ANDROID_BITMAP_RESULT_SUCCESS || !pixels) return JNI_FALSE;
    const bool ok = xc::platform::copySecondaryFrame(
        static_cast<uint32_t*>(pixels), static_cast<int>(info.width), static_cast<int>(info.height));
    AndroidBitmap_unlockPixels(env, bitmap);
    return ok ? JNI_TRUE : JNI_FALSE;
}

extern "C" JNIEXPORT void JNICALL
Java_com_rafaelngp_psbox_SmartGlassActivity_nativeSecondaryTouch(JNIEnv*, jclass, jint action, jfloat nx, jfloat ny) {
    xc::platform::SecondaryTouchEvent ev{};
    if (action == 0) ev.kind = xc::platform::SecondaryTouchEvent::Kind::Down;
    else if (action == 1) ev.kind = xc::platform::SecondaryTouchEvent::Kind::Move;
    else ev.kind = xc::platform::SecondaryTouchEvent::Kind::Up;
    ev.nx = std::clamp(static_cast<float>(nx), 0.0f, 1.0f);
    ev.ny = std::clamp(static_cast<float>(ny), 0.0f, 1.0f);
    xc::platform::pushSecondaryTouch(ev);
}

extern "C" JNIEXPORT jboolean JNICALL
Java_com_rafaelngp_psbox_SmartGlassActivity_nativeLoftTvBack(JNIEnv*, jclass) {
    return xc::app::requestLoftRtcGuestBack();
}

extern "C" JNIEXPORT jboolean JNICALL
Java_com_rafaelngp_psbox_SmartGlassActivity_nativeIsSecondaryImeActive(JNIEnv*, jclass) {
    return xc::platform::isSecondaryImeRequested() ? JNI_TRUE : JNI_FALSE;
}

extern "C" JNIEXPORT jstring JNICALL
Java_com_rafaelngp_psbox_SmartGlassActivity_nativeGetSecondaryImeInitialText(JNIEnv* env, jclass) {
    const std::string init = xc::platform::secondaryImeInitialText();
    return env->NewStringUTF(init.c_str());
}

extern "C" JNIEXPORT jint JNICALL
Java_com_rafaelngp_psbox_SmartGlassActivity_nativeGetSecondaryImeMaxLen(JNIEnv*, jclass) {
    return static_cast<jint>(xc::platform::secondaryImeMaxLen());
}

extern "C" JNIEXPORT void JNICALL
Java_com_rafaelngp_psbox_SmartGlassActivity_nativeOnSecondaryImeChanged(JNIEnv* env, jclass, jstring jtext, jboolean submitted) {
    std::string text;
    if (jtext) {
        const char* chars = env->GetStringUTFChars(jtext, nullptr);
        if (chars) {
            text = chars;
            env->ReleaseStringUTFChars(jtext, chars);
        }
    }
    xc::platform::pushSecondaryImeText(text, submitted == JNI_TRUE);
}

extern "C" JNIEXPORT jstring JNICALL
Java_com_rafaelngp_psbox_SmartGlassActivity_nativeGetWebServerToken(JNIEnv* env, jclass) {
    const std::string tok = xc::app::webServerToken();
    return env->NewStringUTF(tok.c_str());
}
#endif

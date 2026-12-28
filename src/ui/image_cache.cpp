// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP
#include <cstdint>
#include "ui/image_cache.h"

#include "net/http.h"
#include "util/log.h"

#define STB_IMAGE_IMPLEMENTATION
#define STB_IMAGE_STATIC
#define STBI_ONLY_JPEG
#define STBI_ONLY_PNG
#define STBI_NO_STDIO
#include "stb_image.h"

#define STB_IMAGE_RESIZE_IMPLEMENTATION
#define STB_IMAGE_RESIZE_STATIC
#include "stb_image_resize2.h"

#include "util/fs.h"
#include <atomic>

#include <algorithm>
#include <climits>
#include <cstring>
#include <new>

namespace xc::ui {

bool decodeImage(const std::string& bytes, Image& out) {
    if (bytes.empty() || bytes.size() > static_cast<size_t>(INT_MAX)) return false;
    int w = 0, h = 0, n = 0;
    if (!stbi_info_from_memory(reinterpret_cast<const stbi_uc*>(bytes.data()),
                               static_cast<int>(bytes.size()), &w, &h, &n)) {
        return false;
    }
    // Reject oversized images before decoding to prevent OOM (16 MB cap on PS4, 64 MB elsewhere).
    const uint64_t kMaxImagePixels = platform::isPS4() ? (2048ull * 2048ull) : (4096ull * 4096ull);
    if (w <= 0 || h <= 0 || static_cast<uint64_t>(w) * static_cast<uint64_t>(h) > kMaxImagePixels) {
        return false;
    }
    unsigned char* data = stbi_load_from_memory(reinterpret_cast<const stbi_uc*>(bytes.data()),
                                                static_cast<int>(bytes.size()), &w, &h, &n, 4);
    if (!data) return false;
    struct StbiFree {
        unsigned char* p;
        ~StbiFree() { if (p) stbi_image_free(p); }
    } guard{data};
    try {
        out.w = w;
        out.h = h;
        out.px.resize(static_cast<size_t>(w) * static_cast<size_t>(h));
    } catch (...) {
        out = {};
        return false;
    }
    std::memcpy(out.px.data(), data, out.px.size() * 4);
    if (n < 4) {
        out.opaque = true;
    } else {
        out.opaque = true;
        for (uint32_t p : out.px) {
            if ((p >> 24) != 255) {
                out.opaque = false;
                break;
            }
        }
    }
    return true;
}

Image coverResize(const Image& src, int w, int h) {
    if (src.w <= 0 || src.h <= 0 || w <= 0 || h <= 0 ||
        src.px.size() < static_cast<size_t>(src.w) * static_cast<size_t>(src.h)) {
        return {};
    }
    Image out;
    out.w = w;
    out.h = h;
    out.px.resize(static_cast<size_t>(w) * h);
    // Crop the source to the target aspect ratio, centred.
    double scale = std::max(static_cast<double>(w) / src.w, static_cast<double>(h) / src.h);
    int cw = std::clamp(static_cast<int>(w / scale + 0.5), 1, src.w);
    int ch = std::clamp(static_cast<int>(h / scale + 0.5), 1, src.h);
    int cx = (src.w - cw) / 2, cy = (src.h - ch) / 2;
    const auto* start = reinterpret_cast<const unsigned char*>(&src.px[static_cast<size_t>(cy) * src.w + cx]);
    stbir_resize_uint8_srgb(start, cw, ch, src.w * 4, reinterpret_cast<unsigned char*>(out.px.data()), w, h, w * 4,
                            STBIR_RGBA);
    out.opaque = true;
    for (uint32_t p : out.px) {
        if ((p >> 24) != 255) {
            out.opaque = false;
            break;
        }
    }
    return out;
}

// store-images.s-microsoft.com and images-eds-ssl.xboxlive.com resize on request:
// fetch close to the size we draw instead of the multi-megapixel original.
std::string sizedUrl(std::string url, int w, int h) {
    if (url.empty() || w <= 0 || h <= 0) return url;
    if (url.rfind("//", 0) == 0) url = "https:" + url;
    if (url.find("store-images.s-microsoft.com") != std::string::npos) {
        url += url.find('?') == std::string::npos ? "?" : "&";
        url += "w=" + std::to_string(w) + "&h=" + std::to_string(h) + "&mode=scale&q=75&format=jpg";
    } else if (url.find("images-eds-ssl.xboxlive.com") != std::string::npos) {
        // Some EDS URLs already carry format=png (gamerpics): a second format= is HTTP 400.
        // EDS returns HTTP 400 for sizes below 64x64; clamp request dimensions to at least 64.
        int edsw = std::max(w, 64);
        int edsh = std::max(h, 64);
        url += url.find('?') == std::string::npos ? "?" : "&";
        url += "w=" + std::to_string(edsw) + "&h=" + std::to_string(edsh);
        if (url.find("format=") == std::string::npos) url += "&format=jpg";
    }
    return url;
}

ImageCache::ImageCache(std::function<void()> onReady, size_t budgetBytes, std::string diskDir,
                       size_t diskBudgetBytes)
    : onReady_(std::move(onReady)), budget_(budgetBytes), diskDir_(std::move(diskDir)), diskBudget_(diskBudgetBytes) {
    if (!diskDir_.empty()) {
        fs::makeDirs(diskDir_);
        fs::makeWorldWritable(diskDir_);
        trimDisk();
    }
    threads_.resize(budget_ <= (64u << 20) ? 1 : 3);
    for (auto& t : threads_) platform::startThread(t, [this] { loop(); }, 2u << 20);
}

ImageCache::~ImageCache() {
    stop();
}

void ImageCache::stop() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        stop_ = true;
        jobs_.clear();
    }
    cv_.notify_all();
    for (auto& t : threads_) {
        if (t.joinable()) t.join();
    }
}

void ImageCache::setHiRes(int mul) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (mul <= hiMul_) return;
    budget_ = budget_ / (hiMul_ * hiMul_) * (mul * mul);
    hiMul_ = mul;
    entries_.clear();  // loaded without the larger copy
    jobs_.clear();
    bytes_ = 0;
}

std::shared_ptr<const Image> ImageCache::get(const std::string& url, int w, int h) {
    if (url.empty() || w <= 0 || h <= 0) return nullptr;
    std::string key = url + "#" + std::to_string(w) + "x" + std::to_string(h);
    std::lock_guard<std::mutex> lock(mutex_);
    Entry& e = entries_[key];
    e.lastUse = ++clock_;
    if (!e.image && !e.loading && (!e.failed || (e.retryAt && platform::nowMs() >= e.retryAt))) {
        constexpr size_t kMaxPendingJobs = 48;
        while (jobs_.size() >= kMaxPendingJobs) {
            Job dropped = std::move(jobs_.back());
            jobs_.pop_back();
            auto dit = entries_.find(dropped.key);
            if (dit != entries_.end()) dit->second.loading = false;
        }
        e.loading = true;
        jobs_.push_front({key, url, w, h});
        cv_.notify_one();
    }
    return e.image;
}

void ImageCache::evict() {
    // Caller holds mutex_.
    while (bytes_ > budget_) {
        auto victim = entries_.end();
        for (auto it = entries_.begin(); it != entries_.end(); ++it)
            if (it->second.image && (victim == entries_.end() || it->second.lastUse < victim->second.lastUse))
                victim = it;
        if (victim == entries_.end()) break;
        bytes_ -= victim->second.image->bytes();
        entries_.erase(victim);
    }
    // Prune stale empty entries (dropped jobs) so the map stays bounded across large catalogs.
    if (entries_.size() > 512) {
        for (auto it = entries_.begin(); it != entries_.end(); ) {
            if (!it->second.image && !it->second.loading && !it->second.failed) {
                it = entries_.erase(it);
            } else {
                ++it;
            }
        }
    }
    // Cap failed entries so 3,300 offline/404 URLs cannot grow entries_ without bound.
    constexpr size_t kMaxFailedEntries = 512;
    size_t failedCount = 0;
    for (const auto& [_, e] : entries_) {
        if (!e.image && !e.loading && e.failed) ++failedCount;
    }
    while (failedCount > kMaxFailedEntries) {
        auto victim = entries_.end();
        for (auto it = entries_.begin(); it != entries_.end(); ++it) {
            if (!it->second.image && !it->second.loading && it->second.failed &&
                (victim == entries_.end() || it->second.lastUse < victim->second.lastUse)) {
                victim = it;
            }
        }
        if (victim == entries_.end()) break;
        entries_.erase(victim);
        --failedCount;
    }
}

void ImageCache::shrink() {
    std::lock_guard<std::mutex> lock(mutex_);
    size_t targetBudget = budget_ / 2;
    while (bytes_ > targetBudget) {
        auto victim = entries_.end();
        for (auto it = entries_.begin(); it != entries_.end(); ++it)
            if (it->second.image && (victim == entries_.end() || it->second.lastUse < victim->second.lastUse))
                victim = it;
        if (victim == entries_.end()) break;
        bytes_ -= victim->second.image->bytes();
        entries_.erase(victim);
    }
    XC_LOGI("image cache: shrunk to %zu MB", bytes_ >> 20);
}

std::string ImageCache::diskPath(const std::string& url) const {
    uint64_t h = 1469598103934665603ull;  // FNV-1a of the sized URL
    for (unsigned char ch : url) h = (h ^ ch) * 1099511628211ull;
    char name[24];
    std::snprintf(name, sizeof name, "%016llx", static_cast<unsigned long long>(h));
    return diskDir_ + "/" + name;
}

void ImageCache::trimDisk() {
    struct File {
        std::string path;
        uint64_t size;
        int64_t mtime;
    };
    std::vector<File> files;
    size_t total = 0;
    for (const auto& name : fs::listDir(diskDir_)) {
        if (name.empty() || name[0] == '.') continue;
        std::string path = diskDir_ + "/" + name;
        uint64_t sz = 0;
        int64_t mt = 0;
        if (fs::isFile(path) && fs::fileSize(path, sz) && fs::modifiedTime(path, mt)) {
            files.push_back({path, sz, mt});
            total += static_cast<size_t>(sz);
        }
    }
    if (total <= diskBudget_) {
        XC_LOGI("image cache: %zu files, %zu MB on disk", files.size(), total >> 20);
        return;
    }
    std::sort(files.begin(), files.end(), [](const File& a, const File& b) { return a.mtime < b.mtime; });
    size_t removed = 0;
    for (const auto& f : files) {
        if (total <= diskBudget_ * 3 / 4) break;  // some headroom
        if (fs::removeFile(f.path)) {
            total -= static_cast<size_t>(f.size);
            ++removed;
        }
    }
    XC_LOGI("image cache: trimmed %zu files, %zu MB left", removed, total >> 20);
}

void ImageCache::loop() {
    platform::setThreadAffinity(platform::ThreadRole::Worker, "xcloud_img");
    for (;;) {
        Job job;
        int mul = 1;
        {
            std::unique_lock<std::mutex> lock(mutex_);
            cv_.wait(lock, [this] { return stop_ || !jobs_.empty(); });
            if (stop_) return;
            job = std::move(jobs_.front());
            jobs_.pop_front();
            mul = hiMul_;
            // Evict old cached images before decoding/resizing a new one so peak live RAM stays within budget_.
            const size_t targetBytes =
                std::min<size_t>(budget_, static_cast<size_t>(job.w) * static_cast<size_t>(job.h) * 4u);
            while (bytes_ > 0 && bytes_ + targetBytes > budget_) {
                auto victim = entries_.end();
                for (auto it = entries_.begin(); it != entries_.end(); ++it)
                    if (it->second.image && (victim == entries_.end() || it->second.lastUse < victim->second.lastUse))
                        victim = it;
                if (victim == entries_.end()) break;
                bytes_ -= victim->second.image->bytes();
                entries_.erase(victim);
            }
        }
        net::Request req;
        req.url = sizedUrl(job.url, job.w * mul, job.h * mul);
        req.headers = {{"Accept", "image/*"}};
        Image decoded;
        std::shared_ptr<Image> result;
        std::string cached;
        std::string path = diskDir_.empty() ? std::string() : diskPath(req.url);
        net::Response r;
        if (!path.empty() && platform::readFile(path, cached) && decodeImage(cached, decoded)) {
            r.status = 200;  // from disk
        } else {
            std::string().swap(cached);
            r = net::perform(req);
            if (r.ok() && !path.empty() && decodeImage(r.body, decoded)) {
                static std::atomic<bool> warned{false};  // once: a full disk would say it for every image
                if (!platform::writeFileAtomic(path, r.body) && !warned.exchange(true))
                    XC_LOGW("image cache: could not save to %s", diskDir_.c_str());
            } else if (r.ok()) {
                decodeImage(r.body, decoded);
            }
        }
        // Release compressed image bytes before coverResize allocates the RGBA target.
        std::string().swap(cached);
        std::string().swap(r.body);
        if (r.ok() && decoded.w > 0) {
            try {
                std::shared_ptr<const Image> hi;
                if (mul > 1) hi = std::make_shared<const Image>(coverResize(decoded, job.w * mul, job.h * mul));
                result = std::make_shared<Image>(decoded.w == job.w && decoded.h == job.h
                                                     ? std::move(decoded)
                                                     : coverResize(decoded, job.w, job.h));
                result->hi = std::move(hi);
            } catch (const std::bad_alloc&) {
                XC_LOGW("image cache: out of memory resizing %s", req.url.c_str());
                result.reset();
            }
        } else {
            XC_LOGW("image %s: %s", req.url.c_str(), r.status ? ("HTTP " + std::to_string(r.status)).c_str()
                                                              : r.error.c_str());
        }
        {
            std::lock_guard<std::mutex> lock(mutex_);
            Entry& e = entries_[job.key];
            e.loading = false;
            if (result) {
                e.image = result;
                bytes_ += result->bytes();
            } else {
                e.failed = true;
                bool passing = r.status == 0 || r.status >= 500;
                e.retryAt = passing && ++e.failures <= 3 ? platform::nowMs() + 30000u * e.failures : 0;
            }
            evict();
        }
        if (result && onReady_) onReady_();
    }
}

}  // namespace xc::ui

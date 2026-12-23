// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP
#include "loft/loft_dynamic_media.h"
#include "loft/loft_map.h"

#include <algorithm>
#include <atomic>
#include <deque>
#include <map>
#include <memory>
#include <system_error>
#include <thread>

#define STB_IMAGE_IMPLEMENTATION
#define STB_IMAGE_STATIC
#define STBI_ONLY_PNG
#define STBI_NO_STDIO
#include "stb_image.h"

namespace xc::loft::dynamic_media {
namespace {

struct Download {
    std::atomic<bool> done{false};
    std::string spriteName;
    std::string hash;
    json::Value response;
};

// Owned strictly by the UI thread.
std::shared_ptr<Download> g_active;
std::deque<std::pair<std::string, std::string>> g_queue; // (spriteName, sha256)
std::map<std::string, ui::Image> g_images;               // sha256 -> decoded RGBA image
std::string g_etag;
bool g_checkCatalog = false;

bool decodePngBytes(const std::string& bytes, ui::Image& out) {
    if (bytes.size() < 24 || bytes.size() > 262144) return false;
    int w = 0, h = 0, comp = 0;
    unsigned char* raw = stbi_load_from_memory(
        reinterpret_cast<const unsigned char*>(bytes.data()),
        static_cast<int>(bytes.size()), &w, &h, &comp, 4);
    if (!raw || w <= 0 || h <= 0 || w > 512 || h > 512) {
        if (raw) stbi_image_free(raw);
        return false;
    }
    out.w = w;
    out.h = h;
    out.px.resize(static_cast<size_t>(w) * static_cast<size_t>(h));
    for (size_t i = 0; i < out.px.size(); ++i) {
        const size_t o = i * 4;
        out.px[i] = ui::rgba(raw[o], raw[o + 1], raw[o + 2], raw[o + 3]);
    }
    stbi_image_free(raw);
    return true;
}

} // namespace

void refresh(const Fetch& fetch) {
    if (!fetch) return;
    g_checkCatalog = true;
    // Allow previously failed hashes to retry on manual refresh.
    std::erase_if(g_images, [](const auto& kv) { return kv.second.px.empty(); });
}

const ui::Image* requestSprite(const std::string& spriteName) {
    const std::string hash = dynamicSpriteHash(spriteName);
    if (hash.size() != 64) return nullptr;
    auto it = g_images.find(hash);
    if (it != g_images.end()) {
        return it->second.px.empty() ? nullptr : &it->second;
    }
    if ((!g_active || g_active->hash != hash) &&
        std::none_of(g_queue.begin(), g_queue.end(), [&](const auto& q) { return q.second == hash; })) {
        g_queue.emplace_back(spriteName, hash);
    }
    return nullptr;
}

bool poll(const Fetch& fetch) {
    bool updated = false;
    if (g_active && g_active->done.load(std::memory_order_acquire)) {
        auto completed = std::move(g_active);
        if (completed->hash.empty()) {
            if (completed->response["items"].isArray()) {
                updateDynamicCatalog(completed->response["items"]);
                g_etag = completed->response["etag"].str();
                updated = true;
            }
        } else {
            if (g_images.size() >= 512) {
                g_images.erase(g_images.begin());
            }
            ui::Image decoded;
            if (completed->response.isString() && decodePngBytes(completed->response.asString(), decoded)) {
                g_images[completed->hash] = std::move(decoded);
                updated = true;
            } else {
                g_images[completed->hash] = ui::Image{};
            }
        }
    }

    if (g_active || !fetch || (!g_checkCatalog && g_queue.empty())) {
        return updated;
    }

    auto req = json::Value::object();
    g_active = std::make_shared<Download>();
    if (g_checkCatalog) {
        g_checkCatalog = false;
        req.set("dynamicCatalog", g_etag);
    } else {
        auto [sname, shash] = std::move(g_queue.front());
        g_queue.pop_front();
        g_active->spriteName = std::move(sname);
        g_active->hash = std::move(shash);
        req.set("dynamicAsset", g_active->hash);
    }

    try {
        std::thread([job = g_active, fetch, req] {
            try {
                job->response = fetch(req);
            } catch (...) {
                // Next refresh retries cleanly.
            }
            job->done.store(true, std::memory_order_release);
        }).detach();
    } catch (const std::system_error&) {
        g_active->done.store(true, std::memory_order_release);
    }
    return updated;
}

void resetForTests() {
    g_active.reset();
    g_queue.clear();
    g_images.clear();
    g_etag.clear();
    g_checkCatalog = false;
}

} // namespace xc::loft::dynamic_media

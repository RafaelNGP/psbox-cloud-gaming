// SPDX-License-Identifier: GPL-3.0-or-later
#include "loft/minigames/arcade/arcade_media.h"
#include "loft/loft_map.h"
#include <algorithm>
#include <atomic>
#include <deque>
#include <memory>
#include <system_error>
#include <thread>

namespace xc::loft::arcade {
namespace {
struct Download {
    std::atomic<bool> done{false};
    std::string key;
    json::Value response;
};

// Only the UI thread owns the catalog, pending queue and decoded images.
std::shared_ptr<Download> active;
std::deque<std::string> queue;
std::map<std::string, ui::Image> images;
std::string etag;
bool checkCatalog = false;
}

void refresh(const Fetch& fetch) {
    if (!fetch) return;
    checkCatalog = true;
    std::erase_if(images, [](const auto& pair) { return pair.second.px.empty(); });
}

bool failed(const std::string& key) {
    const auto it = images.find(key);
    return it != images.end() && it->second.px.empty();
}

const ui::Image* requestImage(const std::string& key, bool retry) {
    if (key.size() != 64) return nullptr;
    if (retry && failed(key)) images.erase(key);
    const auto it = images.find(key);
    if (it != images.end()) return it->second.px.empty() ? nullptr : &it->second;
    if ((!active || active->key != key) && std::find(queue.begin(), queue.end(), key) == queue.end()) {
        if (retry) queue.push_front(key);
        else queue.push_back(key);
    }
    return nullptr;
}

void poll(const Fetch& fetch) {
    if (active && active->done.load(std::memory_order_acquire)) {
        auto completed = std::move(active);
        if (completed->key.empty()) {
            if (completed->response["items"].isObject()) {
                updateArcadeCatalog(completed->response["items"]);
                etag = completed->response["etag"].str();
            }
        } else {
            const auto& bytes = completed->response.asString();
            if (images.size() >= 256) {
                std::erase_if(images, [](const auto& entry) {
                    for (const auto& [id, spec] : arcadeFurniture()) {
                        const auto& game = arcadeRecord(id);
                        if (game["cabinet"].asString() == entry.first || game["sprites"].asString() == entry.first)
                            return false;
                    }
                    return true;
                });
            }
            auto& image = images[completed->key];
            if (bytes.size() == 64 * 96 * 4 || bytes.size() == 64 * 32 * 4) {
                image.w = 64;
                image.h = static_cast<int>(bytes.size() / 256);
                image.px.reserve(bytes.size() / 4);
                for (size_t i = 0; i < bytes.size(); i += 4)
                    image.px.push_back(ui::rgba(bytes[i], bytes[i+1], bytes[i+2], bytes[i+3]));
            }
        }
    }
    if (active || !fetch || (!checkCatalog && queue.empty())) return;
    auto request = json::Value::object();
    active = std::make_shared<Download>();
    if (checkCatalog) {
        checkCatalog = false;
        request.set("arcadeCatalog", etag);
    } else {
        active->key = queue.front();
        queue.pop_front();
        request.set("arcadeAsset", active->key);
    }
    try {
        std::thread([job = active, fetch, request] {
            try {
                job->response = fetch(request);
            } catch (...) {
                // The UI offers a retry for failed downloads.
            }
            job->done.store(true, std::memory_order_release);
        }).detach();
    } catch (const std::system_error&) {
        active->done.store(true, std::memory_order_release);
    }
}
} // namespace xc::loft::arcade

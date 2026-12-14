// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP
#include "media/audio_out_common.h"

#include "util/log.h"

#include <algorithm>
#include <chrono>
#include <thread>
#include <utility>
#include <vector>

namespace xc::media {

namespace {

class ActiveResumeGuard {
public:
    explicit ActiveResumeGuard(std::atomic<int>& counter) : counter_(counter) {
        counter_.fetch_add(1, std::memory_order_acq_rel);
    }
    ~ActiveResumeGuard() {
        counter_.fetch_sub(1, std::memory_order_acq_rel);
    }

private:
    std::atomic<int>& counter_;
};

}  // namespace

AudioOutputPortController::~AudioOutputPortController() {
    stop();
}

bool AudioOutputPortController::start(AudioQueue& queue, AudioPortOps ops, AudioPortRecoveryConfig config,
                                      size_t threadStackBytes) {
    std::lock_guard<std::mutex> lifeLock(lifecycleMutex_);
    if (running_.load()) return true;

    if (!ops.openPort || !ops.writePort || !ops.closePort) {
        XC_LOGE("audio output start failed: incomplete port ops");
        return false;
    }
    if (!ops.nowMs) ops.nowMs = platform::nowMs;
    if (config.grainFrames == 0) config.grainFrames = 256;
    if (config.failureThreshold == 0) config.failureThreshold = 1;
    if (config.maxBackoffMs < config.minBackoffMs) config.maxBackoffMs = config.minBackoffMs;
    if (config.waitSliceMs == 0) config.waitSliceMs = 50;

    int initialHandle = ops.openPort();
    if (initialHandle < 0) {
        XC_LOGE("audio output open failed: 0x%08x", static_cast<unsigned>(initialHandle));
        return false;
    }

    ops_ = std::move(ops);
    config_ = config;
    queue_ = &queue;
    handle_ = initialHandle;

    {
        std::lock_guard<std::mutex> stateLock(stateMutex_);
        paused_.store(false);
        running_.store(true);
    }

    queue_->open();

    const bool threadStarted = ops_.startThread
        ? ops_.startThread(thread_, [this]() { loop(); }, threadStackBytes)
        : platform::startThread(thread_, [this]() { loop(); }, threadStackBytes);

    if (!threadStarted) {
        XC_LOGE("audio output thread spawn failed");
        {
            std::lock_guard<std::mutex> stateLock(stateMutex_);
            running_.store(false);
            paused_.store(false);
        }
        stateCv_.notify_all();
        queue_->close();
        queue_->clear();
        if (handle_ >= 0) {
            ops_.closePort(handle_);
            handle_ = -1;
        }
        queue_ = nullptr;
        ops_ = {};
        return false;
    }

    return true;
}

void AudioOutputPortController::stop() {
    std::lock_guard<std::mutex> lifeLock(lifecycleMutex_);
    {
        std::lock_guard<std::mutex> stateLock(stateMutex_);
        if (!running_.load()) return;
        running_.store(false);
        paused_.store(false);
    }
    stateCv_.notify_all();

    if (queue_) queue_->close();
    if (thread_.joinable()) thread_.join();

    while (activeResumes_.load(std::memory_order_acquire) > 0) {
        std::this_thread::yield();
    }

    if (handle_ >= 0 && ops_.closePort) {
        ops_.closePort(handle_);
        handle_ = -1;
    }
    if (queue_) {
        queue_->clear();
        queue_ = nullptr;
    }
    ops_ = {};
}

bool AudioOutputPortController::pause() {
    {
        std::lock_guard<std::mutex> stateLock(stateMutex_);
        if (!running_.load() || paused_.load()) return false;
        paused_.store(true);
    }
    stateCv_.notify_all();
    return true;
}

bool AudioOutputPortController::resume() {
    ActiveResumeGuard guard(activeResumes_);
    AudioQueue* q = nullptr;
    {
        std::lock_guard<std::mutex> stateLock(stateMutex_);
        if (!running_.load() || !paused_.load()) return false;
        q = queue_;
    }

    if (q) q->clear();

    {
        std::lock_guard<std::mutex> stateLock(stateMutex_);
        if (!running_.load() || !paused_.load()) return false;
        paused_.store(false);
    }
    stateCv_.notify_all();
    return true;
}

bool AudioOutputPortController::isPaused() const {
    std::lock_guard<std::mutex> stateLock(stateMutex_);
    return running_.load() && paused_.load();
}

bool AudioOutputPortController::isRunning() const {
    std::lock_guard<std::mutex> stateLock(stateMutex_);
    return running_.load();
}

void AudioOutputPortController::loop() {
    if (ops_.onThreadStart) ops_.onThreadStart();

    std::vector<float> grain(static_cast<size_t>(config_.grainFrames) * 2);
    uint64_t consecutiveFailures = 0;
    uint64_t totalFailures = 0;
    uint64_t openFailures = 0;
    uint32_t backoffMs = config_.minBackoffMs;
    uint64_t nextReopenAtMs = 0;
    bool inFailureEpisode = false;
    bool reopenedSinceSuccess = false;

    auto resetRecovery = [&]() {
        consecutiveFailures = 0;
        openFailures = 0;
        backoffMs = config_.minBackoffMs;
        nextReopenAtMs = 0;
        inFailureEpisode = false;
        reopenedSinceSuccess = false;
    };

    while (running_.load()) {
        if (paused_.load()) {
            if (handle_ >= 0) {
                ops_.closePort(handle_);
                handle_ = -1;
            }
            resetRecovery();
            std::unique_lock<std::mutex> lock(stateMutex_);
            stateCv_.wait(lock, [this]() { return !running_.load() || !paused_.load(); });
            continue;
        }

        if (handle_ < 0) {
            const uint64_t now = ops_.nowMs();
            if (now < nextReopenAtMs) {
                const uint64_t remaining = nextReopenAtMs - now;
                const uint32_t slice = static_cast<uint32_t>(std::min<uint64_t>(remaining, config_.waitSliceMs));
                std::unique_lock<std::mutex> lock(stateMutex_);
                stateCv_.wait_for(lock, std::chrono::milliseconds(slice),
                                  [this]() { return !running_.load() || paused_.load(); });
                continue;
            }

            const int newHandle = ops_.openPort();
            if (newHandle < 0) {
                reopenedSinceSuccess = true;
                inFailureEpisode = true;
                const uint32_t delay = backoffMs;
                nextReopenAtMs = ops_.nowMs() + delay;
                backoffMs = std::min(backoffMs * 2u, config_.maxBackoffMs);
                if (openFailures++ % 10 == 0) {
                    XC_LOGW("audio port reopen failed: 0x%08x (retry in %u ms)",
                            static_cast<unsigned>(newHandle), delay);
                }
                continue;
            }

            handle_ = newHandle;
            consecutiveFailures = 0;
            openFailures = 0;
            XC_LOGI("audio output port reopened (handle %d)", handle_);
        }

        queue_->pull(grain.data(), config_.grainFrames);
        if (!running_.load() || paused_.load()) continue;

        const int rc = ops_.writePort(handle_, grain.data());
        if (rc < 0) {
            ++consecutiveFailures;
            ++totalFailures;
            inFailureEpisode = true;
            const bool fatal = ops_.isFatalPortError && ops_.isFatalPortError(rc);
            if (fatal || consecutiveFailures >= config_.failureThreshold) {
                XC_LOGW("audio output write failed: 0x%08x (consecutive=%llu, fatal=%d); reopening handle %d",
                        static_cast<unsigned>(rc), static_cast<unsigned long long>(consecutiveFailures),
                        fatal ? 1 : 0, handle_);
                ops_.closePort(handle_);
                handle_ = -1;
                consecutiveFailures = 0;
                if (!reopenedSinceSuccess) {
                    reopenedSinceSuccess = true;
                    nextReopenAtMs = 0;
                } else {
                    const uint32_t delay = backoffMs;
                    nextReopenAtMs = ops_.nowMs() + delay;
                    backoffMs = std::min(backoffMs * 2u, config_.maxBackoffMs);
                }
                continue;
            }

            if ((totalFailures - 1) % 200 == 0) {
                XC_LOGW("audio output write error: 0x%08x (failure %llu)",
                        static_cast<unsigned>(rc), static_cast<unsigned long long>(totalFailures));
            }
            if (config_.failureRetrySleepMs > 0) {
                const uint32_t slice = std::min(config_.failureRetrySleepMs, config_.waitSliceMs);
                std::unique_lock<std::mutex> lock(stateMutex_);
                stateCv_.wait_for(lock, std::chrono::milliseconds(slice),
                                  [this]() { return !running_.load() || paused_.load(); });
            }
            continue;
        }

        if (inFailureEpisode || reopenedSinceSuccess) {
            XC_LOGI("audio output recovered (handle %d)", handle_);
        }
        resetRecovery();
    }

    if (handle_ >= 0 && !inFailureEpisode) {
        ops_.writePort(handle_, nullptr);
    }
}

}  // namespace xc::media

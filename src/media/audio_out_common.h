// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP
// Portable audio output port lifecycle & failure-recovery controller shared
// across console backends without platform SDK headers.
#pragma once

#include "media/audio_queue.h"
#include "platform/platform.h"

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <mutex>

namespace xc::media {

struct AudioPortRecoveryConfig {
    uint32_t grainFrames = 256;
    uint64_t failureThreshold = 10;
    uint32_t minBackoffMs = 250;
    uint32_t maxBackoffMs = 2000;
    uint32_t failureRetrySleepMs = 5;
    uint32_t waitSliceMs = 50;
};

struct AudioPortOps {
    std::function<int()> openPort;
    std::function<int(int handle, const float* interleavedStereo)> writePort;
    std::function<void(int handle)> closePort;
    std::function<bool(int err)> isFatalPortError;
    std::function<uint64_t()> nowMs;
    std::function<void()> onThreadStart;
    std::function<bool(platform::Thread& thread, std::function<void()> fn, size_t stackBytes)> startThread;
};

// Owns the audio output port handle while running and implements pause/resume
// plus bounded exponential-backoff reopening on writePort() errors.
// Invariant: while running (start() -> stop()), only the audio loop thread
// opens, writes, closes, or reopens handle_. start() opens the initial handle
// before spawning the thread; stop() closes any remaining handle after join().
class AudioOutputPortController {
public:
    AudioOutputPortController() = default;
    ~AudioOutputPortController();

    AudioOutputPortController(const AudioOutputPortController&) = delete;
    AudioOutputPortController& operator=(const AudioOutputPortController&) = delete;

    bool start(AudioQueue& queue, AudioPortOps ops, AudioPortRecoveryConfig config = {},
               size_t threadStackBytes = 512u << 10);
    void stop();

    // Returns true if state transitioned (idempotent no-op when stopped or already in target state).
    bool pause();
    bool resume();

    bool isPaused() const;
    bool isRunning() const;

private:
    void loop();

    mutable std::mutex lifecycleMutex_;
    mutable std::mutex stateMutex_;
    std::condition_variable stateCv_;

    std::atomic<bool> running_{false};
    std::atomic<bool> paused_{false};
    std::atomic<int> activeResumes_{0};

    platform::Thread thread_;
    AudioQueue* queue_ = nullptr;
    AudioPortOps ops_;
    AudioPortRecoveryConfig config_;
    int handle_ = -1;
};

}  // namespace xc::media

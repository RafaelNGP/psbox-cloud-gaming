// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#if defined(__linux__) && !defined(__ANDROID__)

#include <algorithm>
#include <array>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <fcntl.h>
#include <functional>
#include <mutex>
#include <poll.h>
#include <signal.h>
#include <spawn.h>
#include <string>
#include <sys/socket.h>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>
#include <utility>
#include <vector>

extern char** environ;

namespace xc::app {

// The cloud callback only enqueues complete Annex B pictures. A single
// worker owns the encoder pipes and delivers complete outgoing access units.
class LoftLinuxTranscoder {
public:
    using Output = std::function<void(const uint8_t*, size_t, uint32_t)>;

    LoftLinuxTranscoder(int width, int height, int fps, int kbps, Output output)
        : output_(std::move(output)) {
        if (!output_ || !spawn(width, height, fps, kbps)) return;
        healthy_.store(true);
        try {
            worker_ = std::thread([this] {
                try { process(); }
                catch (...) {}
                healthy_.store(false);
                stopChild();
            });
        } catch (...) {
            healthy_.store(false);
            stopChild();
        }
    }

    ~LoftLinuxTranscoder() {
        stopping_.store(true);
        if (worker_.joinable()) worker_.join();
        stopChild();
    }

    LoftLinuxTranscoder(const LoftLinuxTranscoder&) = delete;
    LoftLinuxTranscoder& operator=(const LoftLinuxTranscoder&) = delete;

    bool healthy() const { return healthy_.load(); }

    bool push(const uint8_t* data, size_t size, uint32_t sourceTs) {
        if (!healthy()) return false;
        if (!data || !size) return true;
        std::lock_guard lock(mutex_);
        if (!started_) {
            // A stream tap can begin in the middle of a GOP; wait for codec
            // parameters before handing anything to a fresh decoder.
            started_ = hasParameterSet(data, size);
            if (!started_) return true;
        }
        if (size > kMaxInputBytes - queuedBytes_ || queue_.size() >= kMaxQueue) {
            // Dropping an arbitrary encoded reference breaks the decoder.
            // Let the caller stop this adapter and recover at the next keyframe.
            healthy_.store(false);
            return false;
        }
        queue_.push_back({std::vector<uint8_t>(data, data + size), sourceTs});
        queuedBytes_ += size;
        return true;
    }

private:
    struct Picture {
        std::vector<uint8_t> bytes;
        uint32_t timestamp = 0;
    };

    static constexpr size_t kMaxInputBytes = 4 * 1024 * 1024;
    static constexpr size_t kMaxOutputBytes = 4 * 1024 * 1024;
    static constexpr size_t kMaxQueue = 16;
    static constexpr size_t kMaxInFlight = 48;

    static bool hasParameterSet(const uint8_t* data, size_t size) {
        for (size_t i = 2; i + 1 < size; ++i) {
            if (data[i - 2] == 0 && data[i - 1] == 0 && data[i] == 1 &&
                (data[i + 1] & 31) == 7) return true;
        }
        return false;
    }

    static void closeFd(int& fd) {
        if (fd >= 0) close(std::exchange(fd, -1));
    }

    bool spawn(int width, int height, int fps, int kbps) {
        std::array<int, 2> io{-1, -1};
        if (socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, io.data()) != 0) return false;
        // The socket is full duplex. Its peer becomes both stdin and stdout
        // in the child; only our endpoint is nonblocking.
        const int flags = fcntl(io[0], F_GETFL);
        if (io[0] <= STDERR_FILENO || io[1] <= STDERR_FILENO ||
            flags < 0 || fcntl(io[0], F_SETFL, flags | O_NONBLOCK) < 0) {
            closeFd(io[0]);
            closeFd(io[1]);
            return false;
        }
        width = std::clamp(width, 160, 1920);
        height = std::clamp(height, 90, 1080);
        fps = std::clamp(fps, 15, 60);
        kbps = std::clamp(kbps, 250, 12000);
        const std::string filter = "scale=w=min(iw\\," + std::to_string(width) +
            "):h=min(ih\\," + std::to_string(height) +
            "):force_original_aspect_ratio=decrease:force_divisible_by=2:flags=fast_bilinear";
        const auto bitrate = std::to_string(kbps) + "k";
        const auto buffer = std::to_string(kbps / 2) + "k";
        const auto keyInterval = std::to_string(fps);
        const auto sourceRate = std::to_string(fps);

        std::vector<std::string> args{
            "/usr/bin/ffmpeg", "-hide_banner", "-loglevel", "error", "-nostdin",
            "-f", "h264", "-probesize", "32768", "-analyzeduration", "0",
            "-r", sourceRate, "-threads", "2", "-flags", "low_delay", "-i", "pipe:0",
            "-an", "-filter_threads", "1", "-vf", filter, "-pix_fmt", "yuv420p",
            "-fps_mode", "passthrough", "-c:v", "libx264", "-threads", "2",
            "-preset", "ultrafast", "-tune", "zerolatency", "-profile:v", "baseline",
            "-b:v", bitrate, "-maxrate", bitrate, "-bufsize", buffer,
            "-g", keyInterval, "-bf", "0", "-x264-params", "aud=1:repeat-headers=1:scenecut=0",
            "-flush_packets", "1", "-f", "h264", "pipe:1"
        };
        std::vector<char*> argv;
        for (auto& arg : args) argv.push_back(arg.data());
        argv.push_back(nullptr);

        posix_spawn_file_actions_t actions;
        const bool actionsReady = posix_spawn_file_actions_init(&actions) == 0;
        const bool ok = actionsReady &&
            posix_spawn_file_actions_adddup2(&actions, io[1], STDIN_FILENO) == 0 &&
            posix_spawn_file_actions_adddup2(&actions, io[1], STDOUT_FILENO) == 0 &&
            posix_spawn(&child_, argv.front(), &actions, nullptr, argv.data(), environ) == 0;
        if (actionsReady) posix_spawn_file_actions_destroy(&actions);
        closeFd(io[1]);
        if (!ok) {
            closeFd(io[0]);
            return false;
        }
        socket_ = io[0];
        return true;
    }

    void stopChild() {
        const auto child = std::exchange(child_, -1);
        if (child > 0) {
            kill(child, SIGTERM);
            for (int count = 0; count < 10; ++count) {
                const auto done = waitpid(child, nullptr, WNOHANG);
                if (done == child || (done < 0 && errno == ECHILD)) {
                    closeFd(socket_);
                    return;
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
            }
            kill(child, SIGKILL);
            while (waitpid(child, nullptr, 0) < 0 && errno == EINTR) {}
        }
        closeFd(socket_);
    }

    bool receive(std::vector<uint8_t>& bytes, size_t& scan, bool& haveAud, std::deque<uint32_t>& timestamps) {
        std::array<uint8_t, 32768> block;
        const auto size = recv(socket_, block.data(), block.size(), MSG_DONTWAIT);
        if (size < 0) return errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR;
        if (size == 0 || size_t(size) > kMaxOutputBytes - bytes.size()) return false;
        bytes.insert(bytes.end(), block.data(), block.data() + size);
        while (scan + 1 < bytes.size()) {
            const size_t index = scan++;
            if (bytes[index - 2] != 0 || bytes[index - 1] != 0 || bytes[index] != 1 ||
                (bytes[index + 1] & 31) != 9) continue;
            const size_t start = index - (index > 2 && bytes[index - 3] == 0 ? 3 : 2);
            if (haveAud && start) {
                if (timestamps.empty()) return false;
                output_(bytes.data(), start, timestamps.front());
                timestamps.pop_front();
            }
            haveAud = true;
            bytes.erase(bytes.begin(), bytes.begin() + start);
            scan -= start;
        }
        return true;
    }

    void process() {
        Picture pending;
        size_t written = 0;
        std::vector<uint8_t> bytes;
        size_t scan = 2;
        bool haveAud = false;
        std::deque<uint32_t> timestamps;
        while (!stopping_.load() && healthy_.load()) {
            if (pending.bytes.empty()) {
                std::lock_guard lock(mutex_);
                if (!queue_.empty()) {
                    pending = std::move(queue_.front());
                    queue_.pop_front();
                    queuedBytes_ -= pending.bytes.size();
                    written = 0;
                }
            }
            pollfd descriptor{socket_, static_cast<short>(POLLIN | (pending.bytes.empty() ? 0 : POLLOUT)), 0};
            if (poll(&descriptor, 1, 5) < 0) {
                if (errno == EINTR) continue;
                return;
            }
            if (descriptor.revents & (POLLERR | POLLHUP | POLLNVAL)) return;
            if (descriptor.revents & POLLIN) {
                if (!receive(bytes, scan, haveAud, timestamps)) return;
            }
            if (descriptor.revents & POLLOUT) {
                const auto n = send(socket_, pending.bytes.data() + written, pending.bytes.size() - written,
                                    MSG_DONTWAIT | MSG_NOSIGNAL);
                if (n < 0 && errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR) return;
                if (n > 0) written += static_cast<size_t>(n);
                if (written == pending.bytes.size()) {
                    timestamps.push_back(pending.timestamp);
                    if (timestamps.size() > kMaxInFlight) return;
                    pending.bytes.clear();
                }
            }
        }
    }

    const Output output_;
    int socket_ = -1;
    pid_t child_ = -1;
    std::thread worker_;
    std::atomic<bool> healthy_{false};
    std::atomic<bool> stopping_{false};
    std::mutex mutex_;
    std::deque<Picture> queue_;
    size_t queuedBytes_ = 0;
    bool started_ = false;
};

} // namespace xc::app

#endif

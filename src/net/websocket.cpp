// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP
#include "net/websocket.h"

#include "net/http.h"
#include "net/socket.h"
#include "platform/platform.h"
#include "util/log.h"

#include <mbedtls/base64.h>
#include <mbedtls/ctr_drbg.h>
#include <mbedtls/entropy.h>
#include <mbedtls/error.h>
#include <mbedtls/sha1.h>
#include <mbedtls/ssl.h>
#include <mbedtls/x509_crt.h>
#if defined(MBEDTLS_PSA_CRYPTO_C)
#include <psa/crypto.h>
#endif

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <cstring>

#ifndef MBEDTLS_ERR_NET_SEND_FAILED
#define MBEDTLS_ERR_NET_SEND_FAILED -0x004E
#endif
#ifndef MBEDTLS_ERR_NET_RECV_FAILED
#define MBEDTLS_ERR_NET_RECV_FAILED -0x004C
#endif

extern const unsigned char xc_builtin_ca_bundle[];
extern const std::size_t xc_builtin_ca_bundle_size;

namespace xc::net {

namespace {

constexpr size_t kMaxWsFrameBytes = 16u * 1024u * 1024u;
constexpr size_t kMaxWsHandshakeBytes = 65536u;
constexpr const char* kWsGuid = "258EAFA5-E914-47DA-95CA-C5AB0DC85B11";

int wsEntropy(void*, unsigned char* out, size_t len, size_t* olen) {
    if (!platform::randomBytes(out, len)) return MBEDTLS_ERR_ENTROPY_SOURCE_FAILED;
    *olen = len;
    return 0;
}

std::string mbedTlsErr(int rc) {
    char buf[160];
    mbedtls_strerror(rc, buf, sizeof buf);
    return std::string(buf) + " (" + std::to_string(rc) + ")";
}

std::string toLowerAscii(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (char c : s) out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    return out;
}

std::string trimAscii(std::string_view s) {
    size_t a = 0;
    while (a < s.size() && (s[a] == ' ' || s[a] == '\t' || s[a] == '\r' || s[a] == '\n')) ++a;
    size_t b = s.size();
    while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\r' || s[b - 1] == '\n')) --b;
    return std::string(s.substr(a, b - a));
}

bool fillRandom(uint8_t* dst, size_t len) {
    return platform::randomBytes(dst, len);
}

int tlsBioSend(void* ctx, const unsigned char* buf, size_t len) {
    Socket s = *static_cast<Socket*>(ctx);
    ssize_t n = sendNoSignal(s, buf, len);
    if (n < 0) {
        int err = lastSocketError();
        if (wouldBlock(err)) return MBEDTLS_ERR_SSL_WANT_WRITE;
        if (wasInterrupted(err)) return MBEDTLS_ERR_SSL_WANT_WRITE;
        return MBEDTLS_ERR_NET_SEND_FAILED;
    }
    return static_cast<int>(n);
}

int tlsBioRecv(void* ctx, unsigned char* buf, size_t len) {
    Socket s = *static_cast<Socket*>(ctx);
    ssize_t n = recvSocket(s, buf, len, 0);
    if (n < 0) {
        int err = lastSocketError();
        if (wouldBlock(err)) return MBEDTLS_ERR_SSL_WANT_READ;
        if (wasInterrupted(err)) return MBEDTLS_ERR_SSL_WANT_READ;
        return MBEDTLS_ERR_NET_RECV_FAILED;
    }
    return static_cast<int>(n);
}

class SocketTlsTransport final : public IWebSocketTransport {
public:
    SocketTlsTransport() = default;
    ~SocketTlsTransport() override { cleanup(); }

    void configureTls(bool verifyTls, std::string extraCaPath) {
        verifyTls_ = verifyTls;
        extraCaPath_ = std::move(extraCaPath);
    }

    bool connect(const std::string& host, int port, bool useTls, int timeoutMs, std::string& err) override {
        cleanup();
        closed_.store(false, std::memory_order_release);
        useTls_ = useTls;

        fd_ = connectTcpSocket(host, port, timeoutMs, err);
        if (!fd_.valid()) return false;
        setTcpNoDelay(fd_, true);
        setNoSigpipe(fd_);
        setRecvTimeout(fd_, timeoutMs > 0 ? timeoutMs : 10000);
        setSendTimeout(fd_, timeoutMs > 0 ? timeoutMs : 10000);

        if (useTls_) {
            if (!setupTls(host, err)) {
                cleanup();
                return false;
            }
        }

        // Non-blocking mode for precise poll() timeouts and concurrent close() wakeup.
        setNonBlocking(fd_, true);
        connected_.store(true, std::memory_order_release);
        return true;
    }

    int write(const uint8_t* data, size_t len, std::string& err) override {
        if (!connected_.load(std::memory_order_acquire) || closed_.load(std::memory_order_acquire) || !fd_.valid()) {
            err = "WebSocket transport closed";
            return -1;
        }
        if (len == 0) return 0;

        if (!useTls_) {
            ssize_t n = sendNoSignal(fd_, data, len);
            if (n > 0) return static_cast<int>(n);
            if (n < 0) {
                int se = lastSocketError();
                if (wouldBlock(se) || wasInterrupted(se)) {
                    pollSockets(nullptr, 0, &fd_, 1, 250);
                    return 0;
                }
                err = "socket send failed: " + formatSocketError(se);
                return -1;
            }
            err = "socket send returned 0";
            return -1;
        }

        int rc = mbedtls_ssl_write(&ssl_, data, len);
        if (rc > 0) return rc;
        if (rc == MBEDTLS_ERR_SSL_WANT_WRITE) {
            pollSockets(nullptr, 0, &fd_, 1, 250);
            return 0;
        }
        if (rc == MBEDTLS_ERR_SSL_WANT_READ) {
            pollSockets(&fd_, 1, nullptr, 0, 250);
            return 0;
        }
        err = "TLS write failed: " + mbedTlsErr(rc);
        return -1;
    }

    int read(uint8_t* out, size_t cap, int timeoutMs, std::string& err) override {
        if (!connected_.load(std::memory_order_acquire) || closed_.load(std::memory_order_acquire) || !fd_.valid()) {
            err = "WebSocket transport closed";
            return -1;
        }
        if (cap == 0) return 0;

        const uint64_t deadline = timeoutMs > 0 ? platform::nowMs() + static_cast<uint64_t>(timeoutMs) : 0;

        for (;;) {
            if (closed_.load(std::memory_order_acquire)) {
                err = "WebSocket closed";
                return -1;
            }

            if (useTls_) {
                int rc = mbedtls_ssl_read(&ssl_, out, cap);
                if (rc > 0) return rc;
                if (rc == 0 || rc == MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY) {
                    err = "peer closed TLS connection";
                    return -1;
                }
#if defined(MBEDTLS_ERR_SSL_RECEIVED_NEW_SESSION_TICKET)
                if (rc == MBEDTLS_ERR_SSL_RECEIVED_NEW_SESSION_TICKET) continue;
#endif
                if (rc != MBEDTLS_ERR_SSL_WANT_READ && rc != MBEDTLS_ERR_SSL_WANT_WRITE) {
                    err = "TLS read failed: " + mbedTlsErr(rc);
                    return -1;
                }
                const bool wantWrite = (rc == MBEDTLS_ERR_SSL_WANT_WRITE);
                int waitMs = 0;
                if (timeoutMs > 0) {
                    uint64_t now = platform::nowMs();
                    if (now >= deadline) return 0;
                    waitMs = static_cast<int>(deadline - now);
                } else if (timeoutMs < 0) {
                    waitMs = 250;
                }
                int pr = wantWrite ? pollSockets(nullptr, 0, &fd_, 1, waitMs)
                                   : pollSockets(&fd_, 1, nullptr, 0, waitMs);
                if (pr == 0) {
                    if (timeoutMs >= 0) return 0;
                    continue;
                }
                if (pr < 0) {
                    int se = lastSocketError();
                    if (wasInterrupted(se)) continue;
                    err = "socket poll failed: " + formatSocketError(se);
                    return -1;
                }
            } else {
                int waitMs = 0;
                if (timeoutMs > 0) {
                    uint64_t now = platform::nowMs();
                    if (now >= deadline) return 0;
                    waitMs = static_cast<int>(deadline - now);
                } else if (timeoutMs < 0) {
                    waitMs = 250;
                }
                int pr = pollSockets(&fd_, 1, nullptr, 0, waitMs);
                if (pr == 0) {
                    if (timeoutMs >= 0) return 0;
                    continue;
                }
                if (pr < 0) {
                    int se = lastSocketError();
                    if (wasInterrupted(se)) continue;
                    err = "socket poll failed: " + formatSocketError(se);
                    return -1;
                }
                ssize_t n = recvSocket(fd_, out, cap, 0);
                if (n > 0) return static_cast<int>(n);
                if (n == 0) {
                    err = "peer closed connection";
                    return -1;
                }
                int se = lastSocketError();
                if (wouldBlock(se) || wasInterrupted(se)) {
                    if (timeoutMs == 0) return 0;
                    continue;
                }
                err = "socket recv failed: " + formatSocketError(se);
                return -1;
            }
        }
    }

    void close() override {
        closed_.store(true, std::memory_order_release);
        connected_.store(false, std::memory_order_release);
        if (fd_.valid()) {
            shutdownSocket(fd_);
        }
    }

    bool isConnected() const override {
        return connected_.load(std::memory_order_acquire) && !closed_.load(std::memory_order_acquire);
    }

private:
    bool setupTls(const std::string& host, std::string& err) {
#if defined(MBEDTLS_PSA_CRYPTO_C)
        if (psa_status_t st = psa_crypto_init(); st != PSA_SUCCESS) {
            err = "PSA crypto init failed (" + std::to_string(static_cast<int>(st)) + ")";
            return false;
        }
#endif
        mbedtls_entropy_init(&entropy_);
        mbedtls_ctr_drbg_init(&drbg_);
        mbedtls_x509_crt_init(&ca_);
        mbedtls_ssl_init(&ssl_);
        mbedtls_ssl_config_init(&conf_);
        tlsInited_ = true;

        mbedtls_entropy_add_source(&entropy_, wsEntropy, nullptr, 32, MBEDTLS_ENTROPY_SOURCE_STRONG);
        const char* pers = "xcloud-ps5-ws";
        int rc = mbedtls_ctr_drbg_seed(&drbg_, mbedtls_entropy_func, &entropy_,
                                       reinterpret_cast<const unsigned char*>(pers), std::strlen(pers));
        if (rc != 0) {
            err = "TLS RNG seed failed: " + mbedTlsErr(rc);
            return false;
        }

        if (verifyTls_) {
            const std::string caPath = platform::caBundlePath();
            rc = caPath.empty() ? -1 : mbedtls_x509_crt_parse_file(&ca_, caPath.c_str());
            if (rc < 0) {
                mbedtls_x509_crt_free(&ca_);
                mbedtls_x509_crt_init(&ca_);
                rc = mbedtls_x509_crt_parse(&ca_, xc_builtin_ca_bundle, xc_builtin_ca_bundle_size);
                if (rc < 0) {
                    err = "TLS CA load failed: " + mbedTlsErr(rc);
                    return false;
                }
            }
            if (!extraCaPath_.empty()) {
                int extraRc = mbedtls_x509_crt_parse_file(&ca_, extraCaPath_.c_str());
                if (extraRc < 0) {
                    err = "TLS extra CA load failed: " + mbedTlsErr(extraRc);
                    return false;
                }
            }
        }

        rc = mbedtls_ssl_config_defaults(&conf_, MBEDTLS_SSL_IS_CLIENT, MBEDTLS_SSL_TRANSPORT_STREAM,
                                         MBEDTLS_SSL_PRESET_DEFAULT);
        if (rc != 0) {
            err = "ssl_config_defaults: " + mbedTlsErr(rc);
            return false;
        }
#if defined(__SWITCH__)
        mbedtls_ssl_conf_max_tls_version(&conf_, MBEDTLS_SSL_VERSION_TLS1_2);
#endif
        mbedtls_ssl_conf_authmode(&conf_, verifyTls_ ? MBEDTLS_SSL_VERIFY_REQUIRED : MBEDTLS_SSL_VERIFY_NONE);
        if (verifyTls_) {
            mbedtls_ssl_conf_ca_chain(&conf_, &ca_, nullptr);
        }
        mbedtls_ssl_conf_rng(&conf_, mbedtls_ctr_drbg_random, &drbg_);

        rc = mbedtls_ssl_setup(&ssl_, &conf_);
        if (rc != 0) {
            err = "ssl_setup: " + mbedTlsErr(rc);
            return false;
        }
        rc = mbedtls_ssl_set_hostname(&ssl_, host.c_str());
        if (rc != 0) {
            err = "ssl_set_hostname: " + mbedTlsErr(rc);
            return false;
        }
        mbedtls_ssl_set_bio(&ssl_, &fd_, tlsBioSend, tlsBioRecv, nullptr);

        while ((rc = mbedtls_ssl_handshake(&ssl_)) != 0) {
            if (rc == MBEDTLS_ERR_SSL_WANT_READ || rc == MBEDTLS_ERR_SSL_WANT_WRITE) continue;
            err = "TLS handshake with " + host + " failed: " + mbedTlsErr(rc);
            return false;
        }
        return true;
    }

    void cleanup() {
        connected_.store(false, std::memory_order_release);
        closed_.store(true, std::memory_order_release);
        if (tlsInited_) {
            mbedtls_ssl_free(&ssl_);
            mbedtls_ssl_config_free(&conf_);
            mbedtls_x509_crt_free(&ca_);
            mbedtls_ctr_drbg_free(&drbg_);
            mbedtls_entropy_free(&entropy_);
            tlsInited_ = false;
        }
        closeSocket(fd_);
    }

    Socket fd_{};
    bool useTls_ = false;
    bool verifyTls_ = true;
    std::string extraCaPath_;
    bool tlsInited_ = false;
    std::atomic<bool> connected_{false};
    std::atomic<bool> closed_{false};

    mbedtls_entropy_context entropy_{};
    mbedtls_ctr_drbg_context drbg_{};
    mbedtls_x509_crt ca_{};
    mbedtls_ssl_context ssl_{};
    mbedtls_ssl_config conf_{};
};

}  // namespace

WebSocketClient::WebSocketClient() : transport_(std::make_unique<SocketTlsTransport>()) {}

WebSocketClient::WebSocketClient(std::unique_ptr<IWebSocketTransport> transport)
    : transport_(transport ? std::move(transport) : std::make_unique<SocketTlsTransport>()) {}

WebSocketClient::~WebSocketClient() {
    close();
}

bool WebSocketClient::parseWsUrl(const std::string& url, bool& outTls, std::string& outHost, int& outPort,
                                 std::string& outPath) {
    size_t schemeEnd = url.find("://");
    if (schemeEnd == std::string::npos) return false;
    std::string scheme = toLowerAscii(url.substr(0, schemeEnd));
    if (scheme == "wss") outTls = true;
    else if (scheme == "ws") outTls = false;
    else return false;

    size_t hostStart = schemeEnd + 3;
    size_t pathStart = url.find('/', hostStart);
    std::string authority = url.substr(hostStart, pathStart == std::string::npos ? std::string::npos : pathStart - hostStart);
    outPath = (pathStart == std::string::npos) ? "/" : url.substr(pathStart);
    if (authority.empty()) return false;

    if (authority.front() == '[') {
        size_t closeBracket = authority.find(']');
        if (closeBracket == std::string::npos) return false;
        outHost = authority.substr(1, closeBracket - 1);
        if (closeBracket + 1 < authority.size()) {
            if (authority[closeBracket + 1] != ':') return false;
            outPort = std::atoi(authority.c_str() + closeBracket + 2);
            if (outPort <= 0 || outPort > 65535) return false;
        } else {
            outPort = outTls ? 443 : 80;
        }
    } else {
        size_t colon = authority.rfind(':');
        if (colon != std::string::npos) {
            outHost = authority.substr(0, colon);
            outPort = std::atoi(authority.c_str() + colon + 1);
            if (outPort <= 0 || outPort > 65535) return false;
        } else {
            outHost = authority;
            outPort = outTls ? 443 : 80;
        }
    }
    return !outHost.empty();
}

std::string WebSocketClient::computeAcceptKey(const std::string& clientKey) {
    const std::string combined = clientKey + kWsGuid;
    unsigned char hash[20] = {};
    if (mbedtls_sha1(reinterpret_cast<const unsigned char*>(combined.data()), combined.size(), hash) != 0) {
        return {};
    }
    unsigned char b64[64] = {};
    size_t outLen = 0;
    if (mbedtls_base64_encode(b64, sizeof b64, &outLen, hash, sizeof hash) != 0) {
        return {};
    }
    return std::string(reinterpret_cast<const char*>(b64), outLen);
}

std::vector<uint8_t> WebSocketClient::encodeClientFrame(uint8_t opcode, const uint8_t* payload, size_t len,
                                                        const uint8_t maskKey[4], bool fin) {
    std::vector<uint8_t> out;
    out.reserve(14 + len);
    out.push_back(static_cast<uint8_t>((fin ? 0x80u : 0x00u) | (opcode & 0x0Fu)));

    if (len < 126) {
        out.push_back(static_cast<uint8_t>(0x80u | len));
    } else if (len <= 0xFFFFu) {
        out.push_back(static_cast<uint8_t>(0x80u | 126u));
        out.push_back(static_cast<uint8_t>((len >> 8) & 0xFFu));
        out.push_back(static_cast<uint8_t>(len & 0xFFu));
    } else {
        out.push_back(static_cast<uint8_t>(0x80u | 127u));
        uint64_t len64 = static_cast<uint64_t>(len);
        for (int shift = 56; shift >= 0; shift -= 8) {
            out.push_back(static_cast<uint8_t>((len64 >> shift) & 0xFFu));
        }
    }

    out.push_back(maskKey[0]);
    out.push_back(maskKey[1]);
    out.push_back(maskKey[2]);
    out.push_back(maskKey[3]);

    for (size_t i = 0; i < len; ++i) {
        out.push_back(static_cast<uint8_t>(payload[i] ^ maskKey[i & 3u]));
    }
    return out;
}

bool WebSocketClient::connect(const std::string& url, const WebSocketOptions& opts, std::string& err) {
    close();

    bool useTls = false;
    std::string host;
    int port = 0;
    std::string path;
    if (!parseWsUrl(url, useTls, host, port, path)) {
        err = "invalid WebSocket URL: " + url;
        return false;
    }

    if (auto* sockTransport = dynamic_cast<SocketTlsTransport*>(transport_.get())) {
        sockTransport->configureTls(opts.verifyTls, opts.extraCaPath);
    }

    if (!transport_->connect(host, port, useTls, opts.connectTimeoutMs, err)) {
        return false;
    }

    uint8_t rawKey[16] = {};
    if (!fillRandom(rawKey, sizeof rawKey)) {
        err = "CSPRNG unavailable for WebSocket handshake";
        transport_->close();
        return false;
    }
    unsigned char keyB64[64] = {};
    size_t keyLen = 0;
    if (mbedtls_base64_encode(keyB64, sizeof keyB64, &keyLen, rawKey, sizeof rawKey) != 0) {
        err = "failed to encode WebSocket key";
        transport_->close();
        return false;
    }
    const std::string wsKey(reinterpret_cast<const char*>(keyB64), keyLen);
    const std::string expectedAccept = computeAcceptKey(wsKey);

    const bool defaultPort = (useTls && port == 443) || (!useTls && port == 80);
    const std::string hostHeader = defaultPort ? host : (host + ":" + std::to_string(port));

    std::string req = "GET " + path + " HTTP/1.1\r\n";
    req += "Host: " + hostHeader + "\r\n";
    req += "Upgrade: websocket\r\n";
    req += "Connection: Upgrade\r\n";
    req += "Sec-WebSocket-Key: " + wsKey + "\r\n";
    req += "Sec-WebSocket-Version: 13\r\n";
    for (const auto& [k, v] : opts.headers) {
        req += k + ": " + v + "\r\n";
    }
    req += "\r\n";

    {
        std::lock_guard<std::mutex> lock(sendMutex_);
        if (!writeAll(reinterpret_cast<const uint8_t*>(req.data()), req.size(), err)) {
            transport_->close();
            return false;
        }
    }

    std::string rawResp;
    const uint64_t deadline = platform::nowMs() + static_cast<uint64_t>(std::max(1000, opts.connectTimeoutMs));
    size_t hdrEnd = std::string::npos;
    uint8_t tmp[4096];

    {
        std::lock_guard<std::mutex> lock(recvMutex_);
        rxBuf_.clear();
        hasFragment_ = false;
        fragmentOpcode_ = 0;
        fragmentBuf_.clear();

        while (hdrEnd == std::string::npos) {
            uint64_t now = platform::nowMs();
            if (now >= deadline) {
                err = "WebSocket handshake timed out";
                transport_->close();
                return false;
            }
            int waitMs = static_cast<int>(std::min<uint64_t>(deadline - now, 1000));
            std::string rerr;
            int n = transport_->read(tmp, sizeof tmp, waitMs, rerr);
            if (n < 0) {
                err = rerr.empty() ? "WebSocket handshake failed" : rerr;
                transport_->close();
                return false;
            }
            if (n == 0) continue;
            rawResp.append(reinterpret_cast<const char*>(tmp), static_cast<size_t>(n));
            if (rawResp.size() > kMaxWsHandshakeBytes) {
                err = "WebSocket handshake response too large";
                transport_->close();
                return false;
            }
            hdrEnd = rawResp.find("\r\n\r\n");
        }

        const size_t bodyOffset = hdrEnd + 4;
        if (bodyOffset < rawResp.size()) {
            rxBuf_.assign(reinterpret_cast<const uint8_t*>(rawResp.data() + bodyOffset),
                          reinterpret_cast<const uint8_t*>(rawResp.data() + rawResp.size()));
        }
    }

    const std::string headerBlock = rawResp.substr(0, hdrEnd);
    size_t firstLineEnd = headerBlock.find("\r\n");
    std::string statusLine = (firstLineEnd == std::string::npos) ? headerBlock : headerBlock.substr(0, firstLineEnd);
    size_t sp = statusLine.find(' ');
    int statusCode = (sp == std::string::npos) ? 0 : std::atoi(statusLine.c_str() + sp + 1);
    if (statusCode != 101) {
        err = "WebSocket upgrade rejected: HTTP " + std::to_string(statusCode);
        transport_->close();
        return false;
    }

    std::string hdrUpgrade;
    std::string hdrConn;
    std::string hdrAccept;
    size_t pos = (firstLineEnd == std::string::npos) ? headerBlock.size() : firstLineEnd + 2;
    while (pos < headerBlock.size()) {
        size_t next = headerBlock.find("\r\n", pos);
        if (next == std::string::npos) next = headerBlock.size();
        std::string_view line(headerBlock.data() + pos, next - pos);
        size_t colon = line.find(':');
        if (colon != std::string_view::npos) {
            std::string k = toLowerAscii(trimAscii(line.substr(0, colon)));
            std::string v = trimAscii(line.substr(colon + 1));
            if (k == "upgrade") hdrUpgrade = toLowerAscii(v);
            else if (k == "connection") hdrConn = toLowerAscii(v);
            else if (k == "sec-websocket-accept") hdrAccept = v;
        }
        pos = next + 2;
    }

    if (hdrUpgrade != "websocket" || hdrConn.find("upgrade") == std::string::npos) {
        err = "WebSocket upgrade missing required headers";
        transport_->close();
        return false;
    }
    if (hdrAccept != expectedAccept) {
        err = "WebSocket Sec-WebSocket-Accept mismatch";
        transport_->close();
        return false;
    }

    closeSent_.store(false, std::memory_order_release);
    open_.store(true, std::memory_order_release);
    return true;
}

bool WebSocketClient::isOpen() const {
    return open_.load(std::memory_order_acquire) && transport_ && transport_->isConnected();
}

bool WebSocketClient::writeAll(const uint8_t* data, size_t len, std::string& err) {
    size_t sent = 0;
    int zeroTries = 0;
    while (sent < len) {
        int n = transport_->write(data + sent, len - sent, err);
        if (n < 0) return false;
        if (n == 0) {
            if (++zeroTries > 40) {
                err = "WebSocket write timed out";
                return false;
            }
            continue;
        }
        zeroTries = 0;
        sent += static_cast<size_t>(n);
    }
    return true;
}

bool WebSocketClient::sendFrame(uint8_t opcode, const uint8_t* payload, size_t len, std::string& err) {
    if (!isOpen()) {
        err = "WebSocket is not open";
        return false;
    }
    uint8_t maskKey[4] = {};
    if (!fillRandom(maskKey, sizeof maskKey)) {
        err = "CSPRNG unavailable for WebSocket frame mask";
        return false;
    }
    std::vector<uint8_t> frame = encodeClientFrame(opcode, payload, len, maskKey, true);

    std::lock_guard<std::mutex> lock(sendMutex_);
    if (!open_.load(std::memory_order_acquire)) {
        err = "WebSocket closed";
        return false;
    }
    if (!writeAll(frame.data(), frame.size(), err)) {
        open_.store(false, std::memory_order_release);
        return false;
    }
    return true;
}

bool WebSocketClient::sendText(const std::string& text, std::string& err) {
    return sendFrame(0x1u, reinterpret_cast<const uint8_t*>(text.data()), text.size(), err);
}

bool WebSocketClient::sendBinary(const uint8_t* data, size_t len, std::string& err) {
    static constexpr uint8_t kEmpty = 0;
    return sendFrame(0x2u, data ? data : &kEmpty, len, err);
}

bool WebSocketClient::sendPing(const std::vector<uint8_t>& payload, std::string& err) {
    if (payload.size() > 125) {
        err = "WebSocket control frame payload too large";
        return false;
    }
    static constexpr uint8_t kEmpty = 0;
    return sendFrame(0x9u, payload.empty() ? &kEmpty : payload.data(), payload.size(), err);
}

bool WebSocketClient::tryDecodeFrame(std::vector<uint8_t>& buf, uint8_t& outOpcode, bool& outFin,
                                     std::vector<uint8_t>& outPayload, std::string& err) {
    if (buf.size() < 2) return false;

    const uint8_t b0 = buf[0];
    const uint8_t b1 = buf[1];
    outFin = (b0 & 0x80u) != 0;
    outOpcode = static_cast<uint8_t>(b0 & 0x0Fu);
    const bool masked = (b1 & 0x80u) != 0;
    uint64_t payloadLen = static_cast<uint64_t>(b1 & 0x7Fu);
    size_t offset = 2;

    if (payloadLen == 126u) {
        if (buf.size() < offset + 2) return false;
        payloadLen = (static_cast<uint64_t>(buf[offset]) << 8) | static_cast<uint64_t>(buf[offset + 1]);
        offset += 2;
    } else if (payloadLen == 127u) {
        if (buf.size() < offset + 8) return false;
        payloadLen = 0;
        for (int i = 0; i < 8; ++i) {
            payloadLen = (payloadLen << 8) | static_cast<uint64_t>(buf[offset + i]);
        }
        offset += 8;
    }

    if (masked) {
        err = "received masked WebSocket frame from server";
        return false;
    }

    const bool isControl = (outOpcode & 0x08u) != 0;
    if (isControl) {
        if (!outFin) {
            err = "fragmented WebSocket control frame";
            return false;
        }
        if (payloadLen > 125u) {
            err = "oversized WebSocket control frame";
            return false;
        }
    }

    if (payloadLen > kMaxWsFrameBytes) {
        err = "WebSocket frame exceeds maximum size";
        return false;
    }

    const size_t totalLen = offset + static_cast<size_t>(payloadLen);
    if (buf.size() < totalLen) return false;

    outPayload.assign(buf.begin() + static_cast<std::ptrdiff_t>(offset),
                      buf.begin() + static_cast<std::ptrdiff_t>(totalLen));
    buf.erase(buf.begin(), buf.begin() + static_cast<std::ptrdiff_t>(totalLen));
    return true;
}

bool WebSocketClient::poll(WebSocketFrame& out, int timeoutMs, std::string& err) {
    err.clear();
    std::lock_guard<std::mutex> lock(recvMutex_);
    if (!isOpen() && rxBuf_.empty()) {
        err = "WebSocket is not open";
        return false;
    }
    const uint64_t deadline = timeoutMs > 0 ? platform::nowMs() + static_cast<uint64_t>(timeoutMs) : 0;

    for (;;) {
        uint8_t opcode = 0;
        bool fin = false;
        std::vector<uint8_t> payload;
        std::string decodeErr;
        if (tryDecodeFrame(rxBuf_, opcode, fin, payload, decodeErr)) {
            if (opcode == 0x9u) {  // Ping -> auto masked Pong
                std::string pongErr;
                sendFrame(0xAu, payload.data(), std::min<size_t>(payload.size(), 125u), pongErr);
                continue;
            }
            if (opcode == 0xAu) {  // Pong -> consume
                continue;
            }
            if (opcode == 0x8u) {  // Close
                out = WebSocketFrame{};
                out.type = WebSocketFrame::Type::Close;
                if (payload.size() >= 2) {
                    out.closeCode = static_cast<uint16_t>((payload[0] << 8) | payload[1]);
                    if (payload.size() > 2) {
                        out.text.assign(reinterpret_cast<const char*>(payload.data() + 2), payload.size() - 2);
                    }
                }
                out.data = std::move(payload);
                if (!closeSent_.exchange(true, std::memory_order_acq_rel) && isOpen()) {
                    std::string closeErr;
                    uint8_t codeBytes[2] = {
                        static_cast<uint8_t>((out.closeCode ? out.closeCode : 1000) >> 8),
                        static_cast<uint8_t>((out.closeCode ? out.closeCode : 1000) & 0xFFu),
                    };
                    sendFrame(0x8u, codeBytes, 2, closeErr);
                }
                open_.store(false, std::memory_order_release);
                transport_->close();
                return true;
            }

            if (opcode == 0x0u) {  // Continuation
                if (!hasFragment_) {
                    err = "unexpected WebSocket continuation frame";
                    open_.store(false, std::memory_order_release);
                    transport_->close();
                    return false;
                }
                if (payload.size() > kMaxWsFrameBytes - fragmentBuf_.size()) {
                    err = "fragmented WebSocket message exceeds maximum size";
                    fragmentBuf_.clear();
                    hasFragment_ = false;
                    fragmentOpcode_ = 0;
                    open_.store(false, std::memory_order_release);
                    transport_->close();
                    return false;
                }
                fragmentBuf_.insert(fragmentBuf_.end(), payload.begin(), payload.end());
                if (!fin) continue;
                opcode = fragmentOpcode_;
                payload = std::move(fragmentBuf_);
                fragmentBuf_.clear();
                hasFragment_ = false;
                fragmentOpcode_ = 0;
            } else if (opcode == 0x1u || opcode == 0x2u) {
                if (hasFragment_ || fragmentOpcode_ != 0) {
                    err = "interleaved WebSocket data frame while fragmented message in progress";
                    fragmentBuf_.clear();
                    hasFragment_ = false;
                    fragmentOpcode_ = 0;
                    open_.store(false, std::memory_order_release);
                    transport_->close();
                    return false;
                }
                if (!fin) {
                    hasFragment_ = true;
                    fragmentOpcode_ = opcode;
                    fragmentBuf_ = std::move(payload);
                    continue;
                }
            } else {
                err = "unsupported WebSocket opcode";
                open_.store(false, std::memory_order_release);
                transport_->close();
                return false;
            }

            out = WebSocketFrame{};
            if (opcode == 0x1u) {
                out.type = WebSocketFrame::Type::Text;
                out.text.assign(reinterpret_cast<const char*>(payload.data()), payload.size());
                out.data = std::move(payload);
                return true;
            }
            if (opcode == 0x2u) {
                out.type = WebSocketFrame::Type::Binary;
                out.data = std::move(payload);
                return true;
            }
            continue;
        }
        if (!decodeErr.empty()) {
            err = decodeErr;
            open_.store(false, std::memory_order_release);
            transport_->close();
            return false;
        }

        if (!open_.load(std::memory_order_acquire)) {
            err = "WebSocket closed";
            return false;
        }

        int waitMs = 0;
        if (timeoutMs > 0) {
            uint64_t now = platform::nowMs();
            if (now >= deadline) return false;  // timeout (err remains empty)
            waitMs = static_cast<int>(deadline - now);
        } else if (timeoutMs < 0) {
            waitMs = 250;
        }

        uint8_t tmp[65536];
        std::string rerr;
        int n = transport_->read(tmp, sizeof tmp, waitMs, rerr);
        if (n < 0) {
            err = rerr.empty() ? "WebSocket read failed" : rerr;
            open_.store(false, std::memory_order_release);
            return false;
        }
        if (n == 0) {
            if (timeoutMs >= 0) return false;  // timeout
            continue;
        }
        rxBuf_.insert(rxBuf_.end(), tmp, tmp + n);
    }
}

void WebSocketClient::close(uint16_t code, const std::string& reason) {
    const bool wasOpen = open_.exchange(false, std::memory_order_acq_rel);
    if (wasOpen && !closeSent_.exchange(true, std::memory_order_acq_rel) && transport_ && transport_->isConnected()) {
        std::vector<uint8_t> payload;
        payload.push_back(static_cast<uint8_t>(code >> 8));
        payload.push_back(static_cast<uint8_t>(code & 0xFFu));
        const size_t maxReason = std::min<size_t>(reason.size(), 123u);
        payload.insert(payload.end(), reason.begin(), reason.begin() + static_cast<std::ptrdiff_t>(maxReason));
        uint8_t maskKey[4] = {};
        if (fillRandom(maskKey, sizeof maskKey)) {
            auto frame = encodeClientFrame(0x8u, payload.data(), payload.size(), maskKey, true);
            std::lock_guard<std::mutex> lock(sendMutex_);
            std::string ignoreErr;
            writeAll(frame.data(), frame.size(), ignoreErr);
        }
    }
    if (transport_) {
        transport_->close();
    }
}

}  // namespace xc::net

// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP
#include "auth/account_seal.h"

#include "platform/platform.h"
#include "util/json.h"
#include "util/log.h"

#include <mbedtls/base64.h>
#include <mbedtls/gcm.h>
#include <mbedtls/hkdf.h>
#include <mbedtls/md.h>
#include <mbedtls/platform_util.h>
#include <mbedtls/sha256.h>

#include <cstdint>
#include <cstring>
#include <vector>

namespace xc::auth {
namespace {

constexpr size_t kSalt = 16, kNonce = 12, kTag = 16;
constexpr const char* kV3Info = "psbox-account-seal-v3-aes256gcm";
constexpr const char* kV3Aad = "psbox-account-seal-v3:aes-256-gcm";

std::string b64(const uint8_t* data, size_t len) {
    std::vector<unsigned char> out(len * 4 / 3 + 8);
    size_t n = 0;
    if (mbedtls_base64_encode(out.data(), out.size(), &n, data, len) != 0) return {};
    return std::string(reinterpret_cast<const char*>(out.data()), n);
}

bool unb64(const std::string& text, std::vector<uint8_t>& out) {
    out.assign(text.size(), 0);
    size_t n = 0;
    if (mbedtls_base64_decode(out.data(), out.size(), &n, reinterpret_cast<const unsigned char*>(text.data()), text.size()) != 0) {
        mbedtls_platform_zeroize(out.data(), out.size());
        out.clear();
        return false;
    }
    out.resize(n);
    return true;
}

bool loadDeviceKeyFile(std::string& out, bool createIfMissing) {
    const std::string keyPath = platform::dataDir() + "/.device_key";
    if (platform::readFile(keyPath, out) && out.size() == 32) return true;
    secureZero(out);
    if (!createIfMissing) return false;
    uint8_t fresh[32];
    if (!platform::randomBytes(fresh, sizeof fresh)) return false;
    out.assign(reinterpret_cast<const char*>(fresh), sizeof fresh);
    mbedtls_platform_zeroize(fresh, sizeof fresh);
    if (!platform::writeFileAtomicPrivate(keyPath, out)) {
        secureZero(out);
        return false;
    }
    return true;
}

bool deriveKeyV3(const uint8_t salt[kSalt], bool createKeyIfMissing, uint8_t key[32]) {
    std::string fileKey;
    if (!loadDeviceKeyFile(fileKey, createKeyIfMissing)) return false;
    std::string ikm = "psbox-seal-v3\n" + platform::deviceHardwareId() + "\n" + fileKey;
    secureZero(fileKey);
    const mbedtls_md_info_t* md = mbedtls_md_info_from_type(MBEDTLS_MD_SHA256);
    const int rc = (md != nullptr)
                       ? mbedtls_hkdf(md, salt, kSalt,
                                      reinterpret_cast<const unsigned char*>(ikm.data()), ikm.size(),
                                      reinterpret_cast<const unsigned char*>(kV3Info), std::strlen(kV3Info),
                                      key, 32)
                       : -1;
    secureZero(ikm);
    if (rc != 0) mbedtls_platform_zeroize(key, 32);
    return rc == 0;
}

// Legacy v2 key derivation (read-only migration support; never creates .device_key).
bool deviceKeyV2(uint8_t key[32]) {
    std::string secret;
    for (const char* path : {"/etc/machine-id", "/var/lib/dbus/machine-id"}) {
        std::string id;
        if (platform::readFile(path, id) && id.size() >= 16) {
            secret = "machine:" + id;
            break;
        }
    }
    if (secret.empty()) {
        std::string fileKey;
        if (!loadDeviceKeyFile(fileKey, /*createIfMissing=*/false)) return false;
        secret = "file:" + fileKey;
        secureZero(fileKey);
    }
    std::string material = "psbox-account-seal-v2\n" + secret;
    secureZero(secret);
    const int rc = mbedtls_sha256(reinterpret_cast<const unsigned char*>(material.data()), material.size(), key, 0);
    secureZero(material);
    if (rc != 0) mbedtls_platform_zeroize(key, 32);
    return rc == 0;
}

}  // namespace

void secureZero(std::string& s) {
    if (!s.empty()) mbedtls_platform_zeroize(s.data(), s.size());
    s.clear();
    s.shrink_to_fit();
}

bool isSealedAccount(const std::string& text) {
    auto j = json::parse(text);
    if (!j || !j->isObject() || !(*j)["data"].isString()) return false;
    const int64_t ver = (*j)["version"].asInt(0);
    return ver == 2 || ver == 3;
}

bool isLegacySealedAccount(const std::string& text) {
    auto j = json::parse(text);
    return j && j->isObject() && (*j)["version"].asInt(0) == 2 && (*j)["data"].isString();
}

std::string sealAccount(const std::string& plain) {
    // Prefer OS-native secret protection (Windows DPAPI) when available.
    std::string osBlob;
    if (platform::protectSecret(plain, osBlob)) {
        json::Value v = json::Value::object();
        v.set("version", 3);
        v.set("cipher", "dpapi");
        v.set("data", b64(reinterpret_cast<const uint8_t*>(osBlob.data()), osBlob.size()));
        secureZero(osBlob);
        return v.dump();
    }

    uint8_t salt[kSalt], nonce[kNonce], key[32];
    if (!platform::randomBytes(salt, sizeof salt) || !platform::randomBytes(nonce, sizeof nonce)) return {};
    if (!deriveKeyV3(salt, /*createKeyIfMissing=*/true, key)) return {};

    std::vector<uint8_t> out(plain.size() + kTag);
    mbedtls_gcm_context gcm;
    mbedtls_gcm_init(&gcm);
    int rc = mbedtls_gcm_setkey(&gcm, MBEDTLS_CIPHER_ID_AES, key, 256);
    if (rc == 0) {
        rc = mbedtls_gcm_crypt_and_tag(&gcm, MBEDTLS_GCM_ENCRYPT, plain.size(), nonce, sizeof nonce,
                                       reinterpret_cast<const unsigned char*>(kV3Aad), std::strlen(kV3Aad),
                                       reinterpret_cast<const unsigned char*>(plain.data()), out.data(), kTag,
                                       out.data() + plain.size());
    }
    mbedtls_gcm_free(&gcm);
    mbedtls_platform_zeroize(key, sizeof key);
    if (rc != 0) return {};

    json::Value v = json::Value::object();
    v.set("version", 3);
    v.set("cipher", "aes-256-gcm");
    v.set("salt", b64(salt, sizeof salt));
    v.set("nonce", b64(nonce, sizeof nonce));
    v.set("data", b64(out.data(), out.size()));
    return v.dump();
}

bool unsealAccount(const std::string& sealed, std::string& plain) {
    auto j = json::parse(sealed);
    if (!j || !j->isObject()) return false;
    const int64_t ver = (*j)["version"].asInt(0);

    if (ver == 3) {
        const std::string cipher = (*j)["cipher"].str();
        if (cipher == "dpapi") {
            std::vector<uint8_t> raw;
            if (!unb64((*j)["data"].str(), raw) || raw.empty()) return false;
            std::string rawStr(reinterpret_cast<const char*>(raw.data()), raw.size());
            mbedtls_platform_zeroize(raw.data(), raw.size());
            const bool ok = platform::unprotectSecret(rawStr, plain);
            secureZero(rawStr);
            return ok;
        }
        if (cipher != "aes-256-gcm") return false;
        std::vector<uint8_t> salt, nonce, data;
        if (!unb64((*j)["salt"].str(), salt) || !unb64((*j)["nonce"].str(), nonce) ||
            !unb64((*j)["data"].str(), data)) {
            return false;
        }
        if (salt.size() != kSalt || nonce.size() != kNonce || data.size() < kTag) return false;
        uint8_t key[32];
        if (!deriveKeyV3(salt.data(), /*createKeyIfMissing=*/false, key)) return false;
        const size_t len = data.size() - kTag;
        std::vector<uint8_t> out(len + 1);
        mbedtls_gcm_context gcm;
        mbedtls_gcm_init(&gcm);
        int rc = mbedtls_gcm_setkey(&gcm, MBEDTLS_CIPHER_ID_AES, key, 256);
        if (rc == 0) {
            rc = mbedtls_gcm_auth_decrypt(&gcm, len, nonce.data(), nonce.size(),
                                          reinterpret_cast<const unsigned char*>(kV3Aad), std::strlen(kV3Aad),
                                          data.data() + len, kTag, data.data(), out.data());
        }
        mbedtls_gcm_free(&gcm);
        mbedtls_platform_zeroize(key, sizeof key);
        if (rc == 0) plain.assign(reinterpret_cast<const char*>(out.data()), len);
        mbedtls_platform_zeroize(out.data(), out.size());
        return rc == 0;
    }

    if (ver == 2) {
        std::vector<uint8_t> nonce, data;
        if (!unb64((*j)["nonce"].str(), nonce) || !unb64((*j)["data"].str(), data)) return false;
        if (nonce.size() != kNonce || data.size() < kTag) return false;
        uint8_t key[32];
        if (!deviceKeyV2(key)) return false;
        const size_t len = data.size() - kTag;
        std::vector<uint8_t> out(len + 1);
        mbedtls_gcm_context gcm;
        mbedtls_gcm_init(&gcm);
        int rc = mbedtls_gcm_setkey(&gcm, MBEDTLS_CIPHER_ID_AES, key, 256);
        if (rc == 0) {
            rc = mbedtls_gcm_auth_decrypt(&gcm, len, nonce.data(), nonce.size(), nullptr, 0,
                                          data.data() + len, kTag, data.data(), out.data());
        }
        mbedtls_gcm_free(&gcm);
        mbedtls_platform_zeroize(key, sizeof key);
        if (rc == 0) plain.assign(reinterpret_cast<const char*>(out.data()), len);
        mbedtls_platform_zeroize(out.data(), out.size());
        return rc == 0;
    }

    return false;
}

}  // namespace xc::auth

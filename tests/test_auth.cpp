// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP
#include "test_harness.h"

#include "app/app_state.h"
#include "app/auto_deband.h"
#include "app/crash_guard.h"
#include "app/gyro_calibration.h"
#include "app/library.h"
#include "app/report.h"
#include "app/settings.h"
#include "app/settings_manager.h"
#include "app/shell.h"
#include "app/stream_player.h"
#include "app/update_check.h"
#include "app/updater.h"
#include "app/web_server.h"
#include "auth/account_seal.h"
#include "auth/auth_manager.h"
#include "auth/gfn_auth.h"
#include "gfn/gfn_client.h"
#include "auth/msa.h"
#include "auth/xbox_live.h"
#include "display/display.h"
#include "display/gpu.h"
#include "input/controller.h"
#include "input/gyro.h"
#include "input/kbm.h"
#include "input/keyboard_nav.h"
#include "input/pad_map.h"
#include "input/pad_usb.h"
#include "input/pad_usb_hid.h"
#include "input/sdl_mapping.h"
#include "input/tuning.h"
#include "input/usb_xray.h"
#include "media/audio_encoder.h"
#include "media/audio_in.h"
#include "media/audio_in_common.h"
#include "media/audio_out.h"
#include "media/audio_queue.h"
#include "media/decoder.h"
#include "media/hw_decoder.h"
#include "net/http.h"
#include "net/socket.h"
#include "platform/handheld.h"
#include "platform/platform.h"
#include "platform/toasts.h"
#include "stream/h264_receiver.h"
#include "stream/input_packet.h"
#include "stream/stream_session.h"
#include "trophy/trophy_backend.h"
#include "trophy/trophy_registry.h"
#include "trophy/trophy_sync.h"
#include "ui/accent_color.h"
#include "ui/app_ui.h"
#include "ui/app_ui_internal.h"
#include "ui/cloud_time.h"
#include "ui/image_cache.h"
#include "ui/input_mode.h"
#include "ui/pad_glyphs.h"
#include "ui/stream_menu.h"
#include "ui/strings.h"
#include "ui/touch_pad_overlay.h"
#include "util/fs.h"
#include "util/json.h"
#include "util/log.h"
#include "xcloud/achievements.h"
#include "xcloud/catalog.h"
#include "xcloud/gssv.h"
#include "xcloud/prices.h"
#include "xcloud/provider.h"
#include "xcloud/purchase.h"
#include "xcloud/regions.h"
#include "xcloud/titlehub.h"

#include <mbedtls/base64.h>
#include <mbedtls/gcm.h>
#include <mbedtls/sha256.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cmath>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <limits>
#include <map>
#include <set>
#include <string>
#include <thread>
#include <vector>

using namespace xc;

static void testLoginCountry() {
    // Every country the UI offers has an address and a name; off and
    // anything else sends none.
    for (const char* country : ui::kLoginCountries) {
        const char* address = xcloud::loginCountryAddress(country);
        CHECK(address && std::string(address).find('.') != std::string::npos);
        CHECK(!ui::loginCountryName(country).empty());
    }
    CHECK(!xcloud::loginCountryAddress("") && !xcloud::loginCountryAddress("xx") && !xcloud::loginCountryAddress("BR"));
    CHECK(ui::loginCountryName("xx").empty());
    // Saved, and off when the file has none.
    std::string path = "/tmp/xcloud-tests-country.json";
    app::Settings s;
    s.loginCountry = "jp";
    CHECK(s.save(path));
    app::Settings back;
    CHECK(back.load(path) && back.loginCountry == "jp");
    xc::platform::writeFileAtomic(path, "{}");
    app::Settings none;
    CHECK(none.load(path) && none.loginCountry.empty());
    std::remove(path.c_str());
    // No login yet, or a new sign-in: not refused.
    xcloud::GssvClient gssv;
    CHECK(!gssv.invalidCountry() && gssv.loginStatus() == 0);
}

// Protobuf wire format for the Content Access tests.
static std::string pbVarint(uint64_t v) {
    std::string s;
    do {
        uint8_t b = v & 0x7F;
        v >>= 7;
        s += static_cast<char>(b | (v ? 0x80 : 0));
    } while (v);
    return s;
}
static std::string pbInt(int field, uint64_t v) { return pbVarint(static_cast<uint64_t>(field) << 3) + pbVarint(v); }
static std::string pbMsg(int field, const std::string& body) {
    return pbVarint((static_cast<uint64_t>(field) << 3) | 2) + pbVarint(body.size()) + body;
}
// A product as Content Access sends it: its ID, then for each user (PUID)
// the access types and, when timed, the streaming gameplay time.
static std::string pbProduct(const std::string& id, const std::string& puid, int64_t remaining, int64_t max) {
    std::string streaming = pbInt(1, 2);
    if (remaining >= 0) streaming += pbInt(2, static_cast<uint64_t>(remaining));
    if (max >= 0) streaming += pbInt(4, static_cast<uint64_t>(max));
    std::string access = pbInt(1, 1) + pbInt(2, 1788310800u) + pbMsg(11, streaming);  // aggregate types: a big bit mask
    return pbMsg(2, pbMsg(1, id) + pbMsg(2, pbMsg(2, pbMsg(1, puid) + pbMsg(2, access))));
}

static void testPlaytimeLimit() {
    int64_t rem = -1, max = -1;
    const std::string passes = pbMsg(1, pbMsg(1, "puid-1") + pbMsg(2, pbMsg(1, pbMsg(1, "CFQ7TTC0KHS0") + pbMsg(2, pbInt(1, 0)))));

    // 1. The account's allowance: the same remaining / max on its limited
    // products (15 h a month, 9 h 30 left), not the access bit masks.
    std::string body = passes + pbProduct("9NBLGGH4R315", "puid-1", 34200, 54000) +
                       pbProduct("BT5P2X999VH2", "puid-1", 34200, 54000) + pbProduct("9PNCL2R6G8D0", "puid-1", 34200, 54000) +
                       pbProduct("9NZQPT0MWTD0", "puid-1", -1, -1);
    auth::ContentAccessPlaytime t;
    CHECK(auth::parseContentAccessPlaytime(body, t));
    CHECK(t.products == 4 && t.limited == 3 && t.byProduct.size() == 3);
    CHECK(t.accountRemaining == 34200 && t.accountMax == 54000);
    CHECK(t.byProduct["BT5P2X999VH2"].first == 34200 && t.byProduct["BT5P2X999VH2"].second == 54000);
    CHECK(auth::parsePlaytimeLimit(body, rem, max) && rem == 34200 && max == 54000);

    // 2. One timed product (a game's own free time): no account allowance.
    std::string one = passes + pbProduct("BT5P2X999VH2", "puid-1", 0, 3600) + pbProduct("9NZQPT0MWTD0", "puid-1", -1, -1);
    CHECK(auth::parseContentAccessPlaytime(one, t));
    CHECK(t.limited == 1 && t.accountRemaining == -1 && t.byProduct["BT5P2X999VH2"].first == 0);
    CHECK(!auth::parsePlaytimeLimit(one, rem, max) && rem == -1 && max == -1);

    // 3. Another user's access (a family member) is not this account's.
    std::string other = passes + pbProduct("A", "puid-2", 100, 200) + pbProduct("B", "puid-2", 100, 200) +
                        pbProduct("C", "puid-2", 100, 200);
    CHECK(auth::parseContentAccessPlaytime(other, t) && t.byProduct.empty() && t.accountRemaining == -1);

    // 4. JSON: the same rule over its objects.
    std::string json = R"({"products":[{"productId":"A","remainingGameplayTimeInSeconds":7200,"maxGameplayTimeInSeconds":18000},
        {"productId":"B","remainingGameplayTimeInSeconds":"7200","maxGameplayTimeInSeconds":"18000"},
        {"productId":"C","remainingGameplayTimeInSeconds":7200,"maxGameplayTimeInSeconds":18000}]})";
    CHECK(auth::parsePlaytimeLimit(json, rem, max) && rem == 7200 && max == 18000);

    // 5. The account's own record (top-level field 3): its first bucket.
    auto account = [&](uint64_t remaining, uint64_t max) {
        std::string bucket = pbInt(2, remaining) + pbInt(3, 1791335750u) + pbInt(4, max) + pbInt(5, 1);
        std::string other = pbInt(3, 1791335750u) + pbInt(5, 1);
        return pbMsg(3, pbMsg(1, "puid-1") + pbMsg(2, pbMsg(2, bucket) + pbMsg(3, other) + pbMsg(4, other)));
    };
    // As this console's Ultimate account answered on 2026-11-04: no limit
    // (all bits set), and no product with a time of its own.
    std::string unlimited = passes + pbProduct("9NZQPT0MWTD0", "puid-1", -1, -1) + account(~0ull, ~0ull);
    CHECK(auth::parseContentAccessPlaytime(unlimited, t));
    CHECK(t.unlimited && t.accountRemaining == -1 && t.accountBuckets.size() == 3);
    CHECK(t.accountBuckets[2].first == auth::ContentAccessPlaytime::kUnlimited && t.accountBuckets[3].first == -1);
    CHECK(!auth::parsePlaytimeLimit(unlimited, rem, max));
    // A limited account: 15 h a month, 4 h 10 min left; the record wins over
    // the products' own times.
    std::string limited = passes + pbProduct("A", "puid-1", 100, 200) + pbProduct("B", "puid-1", 100, 200) +
                          pbProduct("C", "puid-1", 100, 200) + account(15000, 54000);
    CHECK(auth::parseContentAccessPlaytime(limited, t) && !t.unlimited);
    CHECK(t.accountRemaining == 15000 && t.accountMax == 54000);
    CHECK(auth::parsePlaytimeLimit(limited, rem, max) && rem == 15000 && max == 54000);

    // 5b. Multiple buckets: bucket 2 monthly allowance + bucket 3 purchased pack,
    // while bucket 4 may be unlimited even on a limited account (#865).
    auto accountBuckets3 = [&](uint64_t b2Rem, uint64_t b2Max, uint64_t b3Rem, uint64_t b3Max,
                               uint64_t b4Rem, uint64_t b4Max) {
        auto makeBucket = [&](uint64_t r, uint64_t m) {
            return pbInt(2, r) + pbInt(3, 1791335750u) + pbInt(4, m) + pbInt(5, 1);
        };
        return pbMsg(3, pbMsg(1, "puid-1") + pbMsg(2, pbMsg(2, makeBucket(b2Rem, b2Max)) +
                                                       pbMsg(3, makeBucket(b3Rem, b3Max)) +
                                                       pbMsg(4, makeBucket(b4Rem, b4Max))));
    };
    // Case A (#865 exact log): 0h16/15h00 + 10h00/10h00 + unlimited bucket 4.
    std::string withPack = passes + pbProduct("9NZQPT0MWTD0", "puid-1", -1, -1) +
                           accountBuckets3(960, 54000, 36000, 36000, ~0ull, ~0ull);
    CHECK(auth::parseContentAccessPlaytime(withPack, t) && !t.unlimited);
    CHECK(t.accountRemaining == 36960 && t.accountMax == 90000);
    CHECK(auth::parsePlaytimeLimit(withPack, rem, max) && rem == 36960 && max == 90000);
    // Case B: monthly allowance exhausted, purchased pack intact.
    std::string packOnly = passes + accountBuckets3(0, 54000, 36000, 36000, ~0ull, ~0ull);
    CHECK(auth::parseContentAccessPlaytime(packOnly, t) && !t.unlimited);
    CHECK(t.accountRemaining == 36000 && t.accountMax == 90000);
    CHECK(auth::parsePlaytimeLimit(packOnly, rem, max) && rem == 36000 && max == 90000);
    // Case C: both finite buckets exhausted, bucket 4 still unlimited.
    std::string exhausted = passes + accountBuckets3(0, 54000, 0, 36000, ~0ull, ~0ull);
    CHECK(auth::parseContentAccessPlaytime(exhausted, t) && !t.unlimited);
    CHECK(t.accountRemaining == 0 && t.accountMax == 90000);
    CHECK(auth::parsePlaytimeLimit(exhausted, rem, max) && rem == 0 && max == 90000);

    // 6. Empty and invalid answers.
    CHECK(!auth::parsePlaytimeLimit("", rem, max));
    CHECK(!auth::parsePlaytimeLimit("not a valid payload", rem, max));
    CHECK(!auth::parseContentAccessPlaytime(std::string("\x0a\x05\x01", 3), t));  // length past the end
}

// A title refused for the device kind: recognised, and the Samsung TV identity is a well-formed TV.

static void testTokenRefresh() {
    using namespace xc::auth;
    CHECK(refreshDue(0, 1000));                // never logged in
    CHECK(refreshDue(900, 1000));              // expired
    CHECK(refreshDue(1000 + 600, 1000));       // within the margin
    CHECK(!refreshDue(1000 + 601, 1000));
    CHECK(parseIsoUtc("1970-01-02T00:00:00Z") == 86400);
    CHECK(parseIsoUtc("2026-10-19T09:12:34.1234567Z") == 1792401154);
    CHECK(parseIsoUtc("2024-02-29T23:59:59Z") == 1709251199);
    CHECK(parseIsoUtc("") == 0 && parseIsoUtc("soon") == 0 && parseIsoUtc("2026-13-01T00:00:00Z") == 0);

    std::string dir = "/tmp/xcloud-auth-test";
    xc::fs::removeTree(dir);
    xc::fs::makeDirs(dir);
    std::string store = dir + "/account.json";
    xc::platform::writeFileAtomic(store, R"({"version":1,"clientId":"000000004c20a908","refreshToken":"_rt-0"})");
    int64_t xstsLife = 16 * 3600, loginLife = 300;
    int serial = 0, logins = 0;
    bool refuseRefresh = false;
    std::map<std::string, int> hits;
    auto iso = [](int64_t t) {
        std::time_t tt = static_cast<std::time_t>(t);
        std::tm utc{};
#if defined(_WIN32)
        gmtime_s(&utc, &tt);
#else
        gmtime_r(&tt, &utc);
#endif
        char text[40];
        std::strftime(text, sizeof text, "%Y-%m-%dT%H:%M:%S.0000000Z", &utc);
        return std::string(text);
    };
    net::setTestTransport([&](const net::Request& req) {
        net::Response r;
        r.status = 200;
        const std::string& u = req.url;
        if (u.find("login.live.com/oauth20_token.srf") != std::string::npos) {
            ++hits["msa"];
            if (refuseRefresh) {
                r.status = 400;
                r.body = R"({"error":"invalid_grant"})";
            } else {
                r.body = R"({"access_token":"at","expires_in":3600,"refresh_token":"_rt-)" + std::to_string(++serial) + R"("})";
            }
        } else if (u.find("user.auth.xboxlive.com") != std::string::npos) {
            ++hits["user"];
            r.body = R"({"Token":"ut","NotAfter":")" + iso(unixNow() + 14 * 86400) + R"(","DisplayClaims":{"xui":[{"uhs":"h"}]}})";
        } else if (u.find("xsts.auth.xboxlive.com") != std::string::npos) {
            ++hits["xsts"];
            r.body = R"({"Token":"xt)" + std::to_string(serial) + R"(","NotAfter":")" + iso(unixNow() + xstsLife) +
                     R"(","DisplayClaims":{"xui":[{"uhs":"h","gtg":"Tester","xid":"1"}]}})";
        } else if (u.find("gssv-play-prod.xboxlive.com/v2/login/user") != std::string::npos) {
            ++hits["login"];
            r.body = R"({"gsToken":"gs)" + std::to_string(++logins) + R"(","market":"US","durationInSeconds":)" +
                     std::to_string(loginLife) +
                     R"(,"offeringSettings":{"regions":[{"name":"EastUS","baseUri":"https://eus.example","isDefault":true},)"
                     R"({"name":"BrazilSouth","baseUri":"https://brs.example","isDefault":false}]}})";
        } else {
            ++hits["other"];  // gamerpic, plan, playtime: optional
            r.status = 404;
            r.body = "{}";
        }
        return r;
    });
    auto storedRefresh = [&] {
        std::string text;
        xc::platform::readFile(store, text);
        CHECK(text.find("_rt-") == std::string::npos);  // sealed: no token readable in the file
        if (std::string plain; xc::auth::unsealAccount(text, plain)) text = plain;
        auto j = json::parse(text);
        return j ? (*j)["refreshToken"].str() : std::string();
    };
    std::string err;
    bool renewed = true;
    {
        AuthManager am(store);
        xcloud::GssvClient gssv;
        CHECK(!am.ensureFresh(&gssv, err, false, &renewed) && !renewed && hits.empty());  // not signed in: nothing sent
        CHECK(am.signIn(gssv, {}, err) && am.signedIn());
        CHECK(storedRefresh() == "_rt-1");
        // The xCloud login expires in 5 minutes: only it is renewed, in the region chosen.
        gssv.setRegion(gssv.session().regions[1]);
        std::string token = gssv.session().gsToken;
        loginLife = 14400;
        hits.clear();
        CHECK(am.ensureFresh(&gssv, err, false, &renewed) && renewed);
        CHECK(hits.size() == 1 && hits["login"] == 1);
        CHECK(gssv.session().gsToken != token && gssv.region().name == "BrazilSouth");
        // Nothing due: nothing sent.
        hits.clear();
        CHECK(am.ensureFresh(&gssv, err, false, &renewed) && !renewed && hits.empty());
        CHECK(am.ensureFresh(nullptr, err, false, &renewed) && !renewed && hits.empty());
        // A refused request: the whole chain, without the profile's extras;
        // the rotated refresh token saved at once.
        CHECK(am.ensureFresh(&gssv, err, true, &renewed) && renewed);
        CHECK(hits["msa"] == 1 && hits["user"] == 1 && hits["xsts"] == 2 && hits["login"] == 1 && hits["other"] == 0);
        CHECK(storedRefresh() == "_rt-2" && !am.profile().xblAuthorization.empty());
        CHECK(gssv.region().name == "BrazilSouth");
        // The XSTS about to expire: renewed without being asked.
        xstsLife = 120;
        CHECK(am.ensureFresh(&gssv, err, true, &renewed));  // now holds a 2-minute XSTS
        xstsLife = 16 * 3600;
        hits.clear();
        CHECK(am.ensureFresh(&gssv, err, false, &renewed) && renewed && hits["msa"] == 1 && hits["login"] == 1);
        hits.clear();
        CHECK(am.ensureFresh(&gssv, err, false, &renewed) && !renewed && hits.empty());
        // The refresh refused: false, and the stored account stays.
        refuseRefresh = true;
        std::string before = storedRefresh();
        CHECK(!am.ensureFresh(&gssv, err, true, &renewed) && !renewed);
        CHECK(err.find("token refresh failed") != std::string::npos);
        CHECK(storedRefresh() == before && am.hasStoredAccount());
        CHECK(err.find(before) == std::string::npos);  // no token in the message

        // signIn failure: 500 error preserves account.json; invalid_grant deletes it
        {
            AuthManager amTransient(store);
            net::setTestTransport([&](const net::Request&) {
                net::Response r;
                r.status = 500;
                r.body = "Internal Server Error";
                return r;
            });
            CHECK(!amTransient.signIn(gssv, {}, err));
            CHECK(storedRefresh() == before && amTransient.hasStoredAccount());

            // A page that isn't the sign-in service's (a proxy, a captive portal) on a 4xx: nothing is concluded.
            int codeRequests = 0;
            net::setTestTransport([&](const net::Request& req) {
                net::Response r;
                if (req.url.find("oauth20_connect") != std::string::npos) ++codeRequests;
                r.status = 403;
                r.body = "<html>Blocked</html>";
                return r;
            });
            CHECK(!amTransient.signIn(gssv, {}, err));
            CHECK(codeRequests == 0 && storedRefresh() == before);

            // Refused by the sign-in service for a reason other than invalid_grant: the same answer for
            // ever, so the code is asked for (and the file stays until a new sign-in replaces it).
            {
                AuthManager amRefused(store);
                net::setTestTransport([&](const net::Request& req) {
                    net::Response r;
                    if (req.url.find("oauth20_connect") != std::string::npos ||
                        req.url.find("oauth2/v2.0/devicecode") != std::string::npos) {
                        ++codeRequests;
                        r.status = 500;
                        return r;
                    }
                    r.status = 400;
                    r.body = R"({"error":"invalid_request","error_description":"x"})";
                    return r;
                });
                CHECK(!amRefused.signIn(gssv, {}, err));
                CHECK(codeRequests >= 1);
                CHECK(storedRefresh() == before);
            }

            net::setTestTransport([&](const net::Request&) {
                net::Response r;
                r.status = 400;
                r.body = R"({"error":"invalid_grant"})";
                return r;
            });
            CHECK(!amTransient.signIn(gssv, {}, err));
            CHECK(storedRefresh().empty() && !amTransient.hasStoredAccount());
        }
    }
    // OAuth v2.0 (play.xbox.com client id): device code + d= ticket + Passport transfer token
    // without overwriting the v2 refresh token, plus prefilled ?otc=CODE sign-in URL.
    {
        std::string v2Store = dir + "/account_v2.json";
        std::remove(v2Store.c_str());
        bool sawV2DeviceCode = false, sawV2Token = false, sawDTicket = false, sawPassportTransfer = false;
        net::setTestTransport([&](const net::Request& req) {
            net::Response r;
            r.status = 200;
            const std::string& u = req.url;
            if (u.find("login.microsoftonline.com/consumers/oauth2/v2.0/devicecode") != std::string::npos) {
                sawV2DeviceCode = (req.body.find(kV2ClientId) != std::string::npos);
                r.body = R"({"user_code":"ABCD1234","device_code":"dc1","verification_uri":"https://www.microsoft.com/link","interval":1,"expires_in":900})";
            } else if (u.find("login.microsoftonline.com/consumers/oauth2/v2.0/token") != std::string::npos) {
                sawV2Token = (req.body.find(kV2ClientId) != std::string::npos);
                r.body = std::string(R"({"access_token":"v2_at","expires_in":3600,"refresh_)") + R"(token":"v2_rt_main"})";
            } else if (u.find("login.live.com/oauth20_token.srf") != std::string::npos) {
                sawPassportTransfer = (req.body.find("PURPOSE_XBOX_CLOUD_CONSOLE_TRANSFER_TOKEN") != std::string::npos &&
                                       req.body.find(kV2ClientId) != std::string::npos);
                r.body = std::string(R"({"access_token":"passport_transfer","expires_in":3600,"refresh_)") + R"(token":"passport_rt_ignored"})";
            } else if (u.find("user.auth.xboxlive.com") != std::string::npos) {
                sawDTicket = (req.body.find("\"RpsTicket\":\"d=v2_at\"") != std::string::npos);
                r.body = R"({"Token":"ut","NotAfter":")" + iso(unixNow() + 14 * 86400) + R"(","DisplayClaims":{"xui":[{"uhs":"h"}]}})";
            } else if (u.find("xsts.auth.xboxlive.com") != std::string::npos) {
                r.body = R"({"Token":"xt","NotAfter":")" + iso(unixNow() + 16 * 3600) +
                         R"(","DisplayClaims":{"xui":[{"uhs":"h","gtg":"V2Tester","xid":"2"}]}})";
            } else if (u.find("gssv-play-prod.xboxlive.com/v2/login/user") != std::string::npos) {
                r.body = R"({"gsToken":"gs_v2","market":"US","durationInSeconds":3600,"offeringSettings":{"regions":[{"name":"EastUS","baseUri":"https://eus.example","isDefault":true}]}})";
            } else {
                r.status = 404;
            }
            return r;
        });
        AuthManager amV2(v2Store);
        xcloud::GssvClient gssvV2;
        std::string errV2;
        CHECK(amV2.signIn(gssvV2, {}, errV2));
        CHECK(sawV2DeviceCode && sawV2Token && sawDTicket);
        std::string transfer;
        CHECK(amV2.consoleTransferToken(transfer, errV2) && transfer == "passport_transfer" && sawPassportTransfer);
        // Reload and verify the v2 refresh token was not overwritten by Passport's refresh token.
        std::string raw;
        CHECK(xc::platform::readFile(v2Store, raw));
        std::string plain;
        if (isSealedAccount(raw) && unsealAccount(raw, plain)) raw = plain;
        auto jv2 = json::parse(raw);
        CHECK(jv2 && (*jv2)["clientId"].str() == kV2ClientId && (*jv2)["refreshToken"].str() == "v2_rt_main");

        // Verify SignIn OpenUrl appends ?otc=<CODE>.
        ui::Fonts fonts;
        ui::ImageCache images([] {});
        ui::AppUi appUi(fonts, images);
        ui::UiCaps caps;
        caps.openUrl = true;
        appUi.setCaps(caps);
        appUi.showSignIn("ABCD1234", "https://www.microsoft.com/link");
        ui::NavInput nav;
        nav.accept = true;
        auto ev = appUi.handle(nav);
        CHECK(ev.action == ui::Action::OpenUrl && ev.url == "https://www.microsoft.com/link?otc=ABCD1234");
    }
    net::setTestTransport({});
    xc::fs::removeTree(dir);
}

// Kept-alive connections: the end of a chunked body from its framing, and a
// connection kept only when the server keeps it and the body ended exactly.

static void testMicrosoftHost() {
    // The services whose refusal for the clock says the console's date is wrong.
    for (const char* h : {"login.live.com", "displaycatalog.mp.microsoft.com", "xhome.gssv-play-prod.xboxlive.com",
                          "store-images.s-microsoft.com", "www.xbox.com", "catalog.gamepass.com", "xboxlive.com"})
        CHECK(net::microsoftHost(h));
    for (const char* h : {"expired.badssl.com", "evilxboxlive.com", "microsoft.com.evil.example", "github.com", ""})
        CHECK(!net::microsoftHost(h));
}

static void testSubscriptionPlan() {
    // The store's entitlements: the highest active Game Pass plan.
    auto entry = [](const char* id, const char* status) {
        return std::string("\"") + id + "\":{\"productId\":\"" + id + "\",\"isOwned\":true,\"status\":\"" + status + "\"}";
    };
    std::string all = "{\"entitlements\":{" + entry("CFQ7TTC0K5DJ", "Active") + "," + entry("CFQ7TTC0KHS0", "Active") + "," +
                      entry("CFQ7TTC0P85B", "Active") + "}}";
    CHECK(auth::subscriptionPlan(all) == "Ultimate");
    CHECK(auth::subscriptionPlan("{\"entitlements\":{" + entry("CFQ7TTC0P85B", "Active") + "}}") == "Premium");
    CHECK(auth::subscriptionPlan("{\"entitlements\":{" + entry("CFQ7TTC0KHS0", "Expired") + "," + entry("CFQ7TTC0K5DJ", "Active") + "}}") ==
          "Essential");
    CHECK(auth::subscriptionPlan("{\"entitlements\":{\"cfq7ttc0kgq8\":{\"isSatisfyingEntitlement\":true}}}") == "PC");
    CHECK(auth::subscriptionPlan("{\"entitlements\":{}}").empty() && auth::subscriptionPlan("not json").empty());
    // The log's renewal line: no date, only days left.
    std::string renews = "{\"entitlements\":{\"CFQ7TTC0KHS0\":{\"status\":\"Active\",\"autoRenew\":true,\"endDate\":\"2026-11-14T00:00:00Z\"}}}";
    CHECK(auth::subscriptionRenewal(renews, 1791504000) == "renews automatically");
    std::string ends = "{\"entitlements\":{\"CFQ7TTC0KHS0\":{\"status\":\"Active\",\"autoRenew\":false,\"endDate\":\"2026-10-20T00:00:00.0000000Z\"}}}";
    CHECK(auth::subscriptionRenewal(ends, 1792108800) == "no auto-renew, ends in 4 day(s)");  // from 2026-10-16
    CHECK(auth::subscriptionRenewal("{\"entitlements\":{}}", 0).empty());

    // Catalog plan tiers from PassMetadataByPassProductId, and search Plan filter.
    using namespace xcloud;
    auto pass = [](const char* text) { return productPlanFromJson(text); };
    CHECK(pass(R"({"CFQ7TTC0K5DJ":{},"CFQ7TTC0P85B":{},"CFQ7TTC0KHS0":{}})") == kPlanEssential);
    CHECK(pass(R"({"CFQ7TTC0P85B":{},"CFQ7TTC0KHS0":{}})") == kPlanPremium);
    CHECK(pass(R"({"CFQ7TTC0KHS0":{},"CFQ7TTC0K5DH":{}})") == kPlanUltimate);
    CHECK(pass(R"({})") == kPlanUltimate);
    CHECK(planTier("Essential") == kPlanEssential && planTier("Premium") == kPlanPremium &&
          planTier("Ultimate") == kPlanUltimate && planTier("PC") == kPlanNone && planTier("") == kPlanNone);
    CHECK(planIncludes(kPlanEssential, kPlanEssential, false) && !planIncludes(kPlanEssential, kPlanPremium, false) &&
          !planIncludes(kPlanEssential, kPlanUltimate, false) && planIncludes(kPlanEssential, kPlanUltimate, true));
    CHECK(planIncludes(kPlanPremium, kPlanEssential, false) && planIncludes(kPlanPremium, kPlanPremium, false) &&
          !planIncludes(kPlanPremium, kPlanUltimate, false));
    CHECK(planIncludes(kPlanUltimate, kPlanEssential, false) && planIncludes(kPlanUltimate, kPlanPremium, false) &&
          planIncludes(kPlanUltimate, kPlanUltimate, false));

    ui::Fonts fonts;
    ui::ImageCache images([] {});
    ui::AppUi app(fonts, images);
    ui::GameTile ess, prem, ult, f2p;
    ess.productId = "ESS", ess.name = "Alpha", ess.plan = kPlanEssential, ess.playable = true;
    prem.productId = "PREM", prem.name = "Beta", prem.plan = kPlanPremium, prem.playable = true;
    ult.productId = "ULT", ult.name = "Gamma", ult.plan = kPlanUltimate, ult.playable = false;
    f2p.productId = "F2P", f2p.name = "Delta", f2p.plan = kPlanNone, f2p.freeInStore = true, f2p.playable = false;
    app.setSubscription("Premium");
    app.setSearchPools({ess, prem, ult, f2p}, {});
    app.showFilteredSearch(ui::Tab::GamePass, false, 0, "", 0, -1);
    app.chooseFilter(ui::AppUi::Filter::Plan, 3);  // Essential: Alpha + Delta (free-to-play)
    CHECK(app.searchResults(10).size() == 2);
    app.chooseFilter(ui::AppUi::Filter::Plan, 2);  // Premium: Alpha + Beta + Delta
    CHECK(app.searchResults(10).size() == 3);
    app.chooseFilter(ui::AppUi::Filter::Plan, 1);  // Ultimate: all 4
    CHECK(app.searchResults(10).size() == 4);
    app.chooseFilter(ui::AppUi::Filter::Plan, 4);  // All plans: all 4
    CHECK(app.searchResults(10).size() == 4);
    app.chooseFilter(ui::AppUi::Filter::Plan, 0);  // My plan (Premium), with query "a": Alpha, Beta, Delta (not Gamma)
    app.typeText("a");
    CHECK(app.searchResults(10).size() == 3);
}

static void testAccountLists() {
    using xc::app::Settings;
    Settings s;
    s.hidden = {"A"};
    s.favorites = {"B"};
    s.titlePlaytime["A"] = 120;
    CHECK(s.useListsOf("") == Settings::ListsSwitch::Same);
    CHECK(s.useListsOf("111") == Settings::ListsSwitch::Adopted);
    CHECK(s.hidden.size() == 1 && s.listsAccount == "111");
    CHECK(s.useListsOf("111") == Settings::ListsSwitch::Same);
    s.sessionPrefs.general[xc::app::Reconnect] = 1;
    s.sessionPrefs.games["A"] = xc::app::inheritedSession;
    s.sessionPrefs.games["A"][xc::app::ClockSize] = 2;
    s.sessionClock.key = "session-of-111";
    CHECK(s.useListsOf("222") == Settings::ListsSwitch::Changed);
    CHECK(s.hidden.empty() && s.favorites.empty() && s.titlePlaytime.empty());
    CHECK(s.sessionClock.key.empty());
    CHECK(!s.sessionPrefs.effective("A")[xc::app::Reconnect] && s.sessionPrefs.games.empty());
    s.hidden = {"C", "D"};
    s.titlePlaytime["C"] = 30;
    const std::string path = "/tmp/xc_test_account_lists.json";
    CHECK(s.save(path));
    Settings back;
    CHECK(back.load(path));
    std::remove(path.c_str());
    CHECK(back.listsAccount == "222" && back.hidden.size() == 2 && back.accountLists.count("111") == 1);
    CHECK(back.useListsOf("111") == Settings::ListsSwitch::Changed);
    CHECK(back.hidden == std::vector<std::string>{"A"} && back.favorites == std::vector<std::string>{"B"});
    CHECK(back.sessionPrefs.effective("A")[xc::app::Reconnect] == 1);
    CHECK(back.sessionPrefs.effective("A")[xc::app::ClockSize] == 2);
    CHECK(back.sessionClock.key.empty());
    CHECK(back.titlePlaytime["A"] == 120 && back.accountLists.count("111") == 0);
    CHECK(back.accountLists["222"].hidden.size() == 2 && back.accountLists["222"].titlePlaytime["C"] == 30);
}

static void testLoginRetry() {
    using namespace xc;
    int calls = 0;
    net::setTestTransport([&](const net::Request&) {
        net::Response r;
        if (++calls < 3) {
            r.status = 500;
            return r;
        }
        r.status = 200;
        r.body = R"({"gsToken":"t","market":"BR","durationInSeconds":3600,"offeringSettings":{"regions":[{"name":"WestUS2","baseUri":"https://w","isDefault":true}]}})";
        return r;
    });
    xcloud::GssvClient gssv;
    std::string err;
    CHECK(gssv.login(auth::XblToken{}, err) && calls == 3);  // (3 s of waits)
    calls = 0;
    int status = 403;
    std::string body = R"({"code":"InvalidCountry"})";
    net::setTestTransport([&](const net::Request&) {
        ++calls;
        net::Response r;
        r.status = status;
        r.body = body;
        return r;
    });
    CHECK(!gssv.login(auth::XblToken{}, err) && calls == 1 && gssv.invalidCountry());
    CHECK(err == "xCloud login failed: HTTP 403 InvalidCountry");
    gssv.setLoginCountry("");
    CHECK(!gssv.invalidCountry() && gssv.loginStatus() == 0);
    body = R"({"errorDetails":{"errorCode":"InvalidCountry"}})";
    CHECK(!gssv.login(auth::XblToken{}, err) && gssv.invalidCountry());
    body = R"({"code":"Forbidden","message":"Not InvalidCountry"})";
    CHECK(!gssv.login(auth::XblToken{}, err) && !gssv.invalidCountry());
    status = 429;
    calls = 0;
    CHECK(!gssv.login(auth::XblToken{}, err) && calls == 6 && gssv.loginStatus() == 429);
    CHECK(!gssv.invalidCountry() && err == "xCloud login failed: HTTP 429");
    net::setTestTransport({});
}

// The saved sign-in sealed for this device: opens here, not when altered, and
// a file from before is told apart.

static void testAccountSeal() {
    using namespace xc::auth;
    const std::string plain = R"({"version":1,"clientId":"c","refreshToken":"M.R3_secret","userId":"u","gamertag":"g","xuid":"1"})";
    const std::string sealed = sealAccount(plain);
    CHECK(!sealed.empty() && isSealedAccount(sealed) && !isLegacySealedAccount(sealed) && !isSealedAccount(plain));
    CHECK(sealed.find("M.R3_secret") == std::string::npos && sealed.find("refreshToken") == std::string::npos);

    auto sj = json::parse(sealed);
    CHECK(sj && sj->isObject());
    CHECK((*sj)["version"].asInt(0) == 3);
    CHECK((*sj)["salt"].isString() && !(*sj)["salt"].str().empty());
    CHECK((*sj)["nonce"].isString() && !(*sj)["nonce"].str().empty());

    std::string back;
    CHECK(unsealAccount(sealed, back) && back == plain);
    const std::string sealed2 = sealAccount(plain);
    CHECK(sealed2 != sealed);  // fresh salt and nonce each time
    auto sj2 = json::parse(sealed2);
    CHECK(sj2 && (*sj2)["salt"].str() != (*sj)["salt"].str());
    CHECK(sj2 && (*sj2)["nonce"].str() != (*sj)["nonce"].str());

    // Tamper detection: data, salt, nonce, and version/cipher AAD mismatch.
    auto flipFirst = [](std::string s) {
        s[0] = (s[0] == 'A') ? 'B' : 'A';
        return s;
    };
    {
        auto bad = *sj;
        bad.set("data", flipFirst(bad["data"].str()));
        CHECK(!unsealAccount(bad.dump(), back));
    }
    {
        auto bad = *sj;
        bad.set("salt", flipFirst(bad["salt"].str()));
        CHECK(!unsealAccount(bad.dump(), back));
    }
    {
        auto bad = *sj;
        bad.set("nonce", flipFirst(bad["nonce"].str()));
        CHECK(!unsealAccount(bad.dump(), back));
    }
    {
        auto bad = *sj;
        bad.set("version", 2);
        CHECK(!unsealAccount(bad.dump(), back));
    }
    {
        auto bad = *sj;
        bad.set("cipher", "dpapi");
        CHECK(!unsealAccount(bad.dump(), back));
    }
    CHECK(!unsealAccount(plain, back));

    // Legacy v2 seal helper (mirrors pre-v3 format: SHA-256 + AES-256-GCM, no AAD).
    auto b64Enc = [](const uint8_t* data, size_t len) {
        std::vector<unsigned char> buf(len * 4 / 3 + 8);
        size_t n = 0;
        mbedtls_base64_encode(buf.data(), buf.size(), &n, data, len);
        return std::string(reinterpret_cast<const char*>(buf.data()), n);
    };
    auto sealV2 = [&](const std::string& p) -> std::string {
        std::string secret;
        for (const char* path : {"/etc/machine-id", "/var/lib/dbus/machine-id"}) {
            std::string id;
            if (platform::readFile(path, id) && id.size() >= 16) {
                secret = "machine:" + id;
                break;
            }
        }
        if (secret.empty()) {
            std::string keyFile;
            CHECK(platform::readFile(platform::dataDir() + "/.device_key", keyFile) && keyFile.size() == 32);
            secret = "file:" + keyFile;
        }
        const std::string mat = "psbox-account-seal-v2\n" + secret;
        uint8_t key[32]{};
        CHECK(mbedtls_sha256(reinterpret_cast<const unsigned char*>(mat.data()), mat.size(), key, 0) == 0);
        uint8_t nonce[12]{};
        CHECK(platform::randomBytes(nonce, sizeof nonce));
        std::vector<uint8_t> out(p.size() + 16);
        mbedtls_gcm_context gcm;
        mbedtls_gcm_init(&gcm);
        int rc = mbedtls_gcm_setkey(&gcm, MBEDTLS_CIPHER_ID_AES, key, 256);
        if (rc == 0) {
            rc = mbedtls_gcm_crypt_and_tag(&gcm, MBEDTLS_GCM_ENCRYPT, p.size(), nonce, sizeof nonce, nullptr, 0,
                                           reinterpret_cast<const unsigned char*>(p.data()), out.data(), 16,
                                           out.data() + p.size());
        }
        mbedtls_gcm_free(&gcm);
        CHECK(rc == 0);
        json::Value v = json::Value::object();
        v.set("version", 2);
        v.set("cipher", "aes-256-gcm");
        v.set("nonce", b64Enc(nonce, sizeof nonce));
        v.set("data", b64Enc(out.data(), out.size()));
        return v.dump();
    };

    const std::string legacyV2 = sealV2(plain);
    CHECK(isSealedAccount(legacyV2) && isLegacySealedAccount(legacyV2));
    back.clear();
    CHECK(unsealAccount(legacyV2, back) && back == plain);

    // Automatic transparent v2 -> v3 upgrade on load for AuthManager and GfnAuthManager.
    const std::string dir = "/tmp/xcloud-seal-migrate-test";
    xc::fs::removeTree(dir);
    xc::fs::makeDirs(dir);

    {
        const std::string xStore = dir + "/account.json";
        json::Value xPlain = json::Value::object();
        xPlain.set("version", 1);
        xPlain.set("clientId", kV2ClientId);
        xPlain.set("refreshToken", "M.R3_migrate_rt");
        xPlain.set("userId", "u1");
        xPlain.set("gamertag", "MigratedTag");
        xPlain.set("xuid", "42");
        CHECK(platform::writeFileAtomic(xStore, sealV2(xPlain.dump())));

        AuthManager am(xStore);
        CHECK(am.hasStoredAccount());
        CHECK(am.profile().gamertag == "MigratedTag");

        std::string rewritten;
        CHECK(platform::readFile(xStore, rewritten));
        CHECK(isSealedAccount(rewritten) && !isLegacySealedAccount(rewritten));
        auto rj = json::parse(rewritten);
        CHECK(rj && (*rj)["version"].asInt(0) == 3);
        CHECK(rewritten.find("M.R3_migrate_rt") == std::string::npos);

        AuthManager reloaded(xStore);
        CHECK(reloaded.hasStoredAccount());
        CHECK(reloaded.profile().gamertag == "MigratedTag");
    }
    {
        const std::string gStore = dir + "/gfn_account.json";
        json::Value gPlain = json::Value::object();
        gPlain.set("version", 1);
        gPlain.set("clientId", "test-client");
        gPlain.set("userId", "nv-mig-1");
        gPlain.set("displayName", "GfnMigUser");
        gPlain.set("accessToken", "gfn_mig_at");
        gPlain.set("refreshToken", "gfn_mig_rt");
        CHECK(platform::writeFileAtomic(gStore, sealV2(gPlain.dump())));

        GfnAuthManager gm(gStore);
        CHECK(gm.hasStoredAccount());
        CHECK(gm.profile().displayName == "GfnMigUser");

        std::string rewritten;
        CHECK(platform::readFile(gStore, rewritten));
        CHECK(isSealedAccount(rewritten) && !isLegacySealedAccount(rewritten));
        auto rj = json::parse(rewritten);
        CHECK(rj && (*rj)["version"].asInt(0) == 3);
        CHECK(rewritten.find("gfn_mig_rt") == std::string::npos);

        GfnAuthManager reloaded(gStore);
        CHECK(reloaded.hasStoredAccount());
        CHECK(reloaded.profile().refreshToken == "gfn_mig_rt");
    }
    xc::fs::removeTree(dir);
}

// The game's stick response measured from the picture (app/gyro_calibration.h):
// a scene that turns behind a HUD that stays put, through a known curve.

static void testFreeAccountPlayability() {
    ui::Fonts fonts;
    ui::ImageCache images([] {});
    ui::AppUi app(fonts, images);
    app.setSubscription("");  // Free account (no Game Pass)
    CHECK(app.isFreeAccount());

    ui::GameTile paidTile;
    paidTile.titleId = "PAID_TITLE";
    paidTile.productId = "PAID_PROD";
    paidTile.playable = true;
    paidTile.freeInStore = false;

    ui::GameTile f2pTile;
    f2pTile.titleId = "Fortnite";
    f2pTile.productId = "9NBLGGH52538";
    f2pTile.playable = true;
    f2pTile.freeInStore = true;

    ui::GameRow row;
    row.title = "Games";
    row.tiles = {paidTile, f2pTile};
    app.setRows({row});
    app.showHome();

    // Paid game on free account: cannot launch
    ui::NavInput in;
    in.accept = true;
    app.handle(in);  // Home -> Details
    ui::UiEvent evPaid = app.handle(in);
    CHECK(evPaid.action != ui::Action::Play);

    // Back to home, select F2P game (index 1)
    ui::NavInput back;
    back.back = true;
    app.handle(back);  // Details -> Home
    ui::NavInput right;
    right.right = true;
    app.handle(right);  // Move to F2P game
    app.handle(in);     // Home -> Details
    ui::UiEvent evF2p = app.handle(in);
    CHECK(evF2p.action == ui::Action::Play);
    CHECK(evF2p.game.titleId == "Fortnite");
}

static void testDeviceCodeRenewalOnCodeUsed() {
    using namespace xc::auth;
    struct TestTransportGuard {
        ~TestTransportGuard() { net::setTestTransport(nullptr); }
    } transportGuard;

    std::string dir = "/tmp/xcloud-auth-renewal-test";
    xc::fs::removeTree(dir);
    xc::fs::makeDirs(dir);
    auto iso = [](int64_t t) {
        std::time_t tt = static_cast<std::time_t>(t);
        std::tm utc{};
#if defined(_WIN32)
        gmtime_s(&utc, &tt);
#else
        gmtime_r(&tt, &utc);
#endif
        char text[40];
        std::strftime(text, sizeof text, "%Y-%m-%dT%H:%M:%S.0000000Z", &utc);
        return std::string(text);
    };
    auto extractField = [](const std::string& body, const std::string& key) -> std::string {
        std::string prefix = key + "=";
        size_t pos = body.find(prefix);
        if (pos == std::string::npos) return {};
        pos += prefix.size();
        size_t end = body.find('&', pos);
        return end == std::string::npos ? body.substr(pos) : body.substr(pos, end - pos);
    };

    // 1. TLS timeout on dc1 keeps dc1, then AADSTS70000 renews to dc2 and completes sign-in.
    {
        std::string store = dir + "/account_ok.json";
        int deviceCodeCalls = 0;
        int dc1Polls = 0;
        bool allPollsNonReused = true;
        std::vector<std::string> polledCodes;
        std::vector<std::string> shownUserCodes;

        net::setTestTransport([&](const net::Request& req) {
            net::Response r;
            r.status = 200;
            const std::string& u = req.url;
            if (u.find("login.microsoftonline.com/consumers/oauth2/v2.0/devicecode") != std::string::npos) {
                ++deviceCodeCalls;
                if (deviceCodeCalls == 1) {
                    r.body = R"({"user_code":"USER1","device_code":"dc1","verification_uri":"https://www.microsoft.com/link","interval":1,"expires_in":900})";
                } else {
                    r.body = R"({"user_code":"USER2","device_code":"dc2","verification_uri":"https://www.microsoft.com/link","interval":1,"expires_in":900})";
                }
            } else if (u.find("login.microsoftonline.com/consumers/oauth2/v2.0/token") != std::string::npos) {
                if (req.reuseConnection) allPollsNonReused = false;
                std::string code = extractField(req.body, "device_code");
                polledCodes.push_back(code);
                if (code == "dc1") {
                    if (dc1Polls++ == 0) {
                        r.status = 0;
                        r.error = "TLS read: SSL - The operation timed out (-26624)";
                    } else {
                        r.status = 400;
                        r.body = R"({"error":"invalid_grant","error_description":"AADSTS70000: The provided value for the input parameter 'device_code' has already been used. Trace ID: ed5f","error_codes":[70000]})";
                    }
                } else {
                    r.body = std::string(R"({"access_token":"renewed_at","expires_in":3600,"refresh_)") +
                             R"(token":"renewed_rt"})";
                }
            } else if (u.find("user.auth.xboxlive.com") != std::string::npos) {
                r.body = R"({"Token":"ut","NotAfter":")" + iso(unixNow() + 14 * 86400) + R"(","DisplayClaims":{"xui":[{"uhs":"h"}]}})";
            } else if (u.find("xsts.auth.xboxlive.com") != std::string::npos) {
                r.body = R"({"Token":"xt","NotAfter":")" + iso(unixNow() + 16 * 3600) +
                         R"(","DisplayClaims":{"xui":[{"uhs":"h","gtg":"RenewTester","xid":"3"}]}})";
            } else if (u.find("gssv-play-prod.xboxlive.com/v2/login/user") != std::string::npos) {
                r.body = R"({"gsToken":"gs_renew","market":"US","durationInSeconds":3600,"offeringSettings":{"regions":[{"name":"EastUS","baseUri":"https://eus.example","isDefault":true}]}})";
            } else {
                r.status = 404;
            }
            return r;
        });

        AuthManager am(store);
        xcloud::GssvClient gssv;
        std::string err;
        bool ok = am.signIn(gssv, [&](const DeviceCode& dc) { shownUserCodes.push_back(dc.userCode); }, err);
        CHECK(ok);
        CHECK(am.signedIn());
        CHECK(allPollsNonReused);
        CHECK(deviceCodeCalls == 2);
        CHECK(shownUserCodes.size() == 2 && shownUserCodes[0] == "USER1" && shownUserCodes[1] == "USER2");
        CHECK(polledCodes.size() == 3 && polledCodes[0] == "dc1" && polledCodes[1] == "dc1" && polledCodes[2] == "dc2");
    }

    // 2. Bounded renewal cap: persistent AADSTS70000 stops after kMaxRenewals = 3 (4 devicecode requests total).
    {
        std::string store = dir + "/account_cap.json";
        int deviceCodeCalls = 0;
        int tokenPolls = 0;
        std::vector<std::string> shownUserCodes;

        net::setTestTransport([&](const net::Request& req) {
            net::Response r;
            const std::string& u = req.url;
            if (u.find("login.microsoftonline.com/consumers/oauth2/v2.0/devicecode") != std::string::npos) {
                ++deviceCodeCalls;
                r.status = 200;
                r.body = R"({"user_code":"CAP)" + std::to_string(deviceCodeCalls) +
                         R"(","device_code":"cap_dc)" + std::to_string(deviceCodeCalls) +
                         R"(","verification_uri":"https://www.microsoft.com/link","interval":1,"expires_in":900})";
            } else if (u.find("login.microsoftonline.com/consumers/oauth2/v2.0/token") != std::string::npos) {
                ++tokenPolls;
                r.status = 400;
                r.body = R"({"error":"invalid_grant","error_description":"AADSTS70000: The provided value for the input parameter 'device_code' has already been used."})";
            } else {
                r.status = 404;
            }
            return r;
        });

        AuthManager am(store);
        xcloud::GssvClient gssv;
        std::string err;
        bool ok = am.signIn(gssv, [&](const DeviceCode& dc) { shownUserCodes.push_back(dc.userCode); }, err);
        CHECK(!ok);
        CHECK(deviceCodeCalls == 4);
        CHECK(tokenPolls == 4);
        CHECK(shownUserCodes.size() == 4);
        CHECK(err.find("AADSTS70000") != std::string::npos);
    }

    // 3. Generic invalid_grant (e.g. AADSTS50076) does not trigger device code renewal.
    {
        std::string store = dir + "/account_err.json";
        int deviceCodeCalls = 0;
        net::setTestTransport([&](const net::Request& req) {
            net::Response r;
            const std::string& u = req.url;
            if (u.find("login.microsoftonline.com/consumers/oauth2/v2.0/devicecode") != std::string::npos) {
                ++deviceCodeCalls;
                r.status = 200;
                r.body = R"({"user_code":"ERR1","device_code":"err_dc1","verification_uri":"https://www.microsoft.com/link","interval":1,"expires_in":900})";
            } else if (u.find("login.microsoftonline.com/consumers/oauth2/v2.0/token") != std::string::npos) {
                r.status = 400;
                r.body = R"({"error":"invalid_grant","error_description":"AADSTS50076: Due to a configuration change made by your administrator..."})";
            } else {
                r.status = 404;
            }
            return r;
        });

        AuthManager am(store);
        xcloud::GssvClient gssv;
        std::string err;
        bool ok = am.signIn(gssv, {}, err);
        CHECK(!ok);
        CHECK(deviceCodeCalls == 1);
        CHECK(err.find("AADSTS50076") != std::string::npos);
    }

    xc::fs::removeTree(dir);
}

static void testProviderPolicy() {
    using namespace xc::provider;
    struct TierExpectation {
        GfnTier tier;
        GfnTier expectedTier;
        int maxSec;
        int maxW;
        int maxH;
        int maxFps;
        bool priorityQueue;
        bool paidFeatures;
    };
    const TierExpectation cases[] = {
        {GfnTier::Free,     GfnTier::Free,     3600,  1920, 1080, 60,  false, false},
        {GfnTier::Unknown,  GfnTier::Unknown,  3600,  1920, 1080, 60,  false, false},
        {GfnTier::Priority, GfnTier::Priority, 21600, 2560, 1440, 60,  true,  true},
        {GfnTier::Ultimate, GfnTier::Ultimate, 28800, 3840, 2160, 120, true,  true},
    };
    for (const auto& c : cases) {
        const GfnTierPolicy p = policyForTier(c.tier);
        CHECK(p.tier == c.expectedTier);
        CHECK(p.maxSessionSeconds == c.maxSec);
        CHECK(p.maxWidth == c.maxW);
        CHECK(p.maxHeight == c.maxH);
        CHECK(p.maxFps == c.maxFps);
        CHECK(p.priorityQueue == c.priorityQueue);
        CHECK(p.supportsPaidFeatures == c.paidFeatures);
    }
    CHECK(std::string(providerId(ProviderKind::XboxCloud)) == "xcloud");
    CHECK(std::string(providerId(ProviderKind::XboxHome)) == "xhome");
    CHECK(std::string(providerId(ProviderKind::GeForceNow)) == "gfn");
    CHECK(std::string(providerDisplayName(ProviderKind::XboxCloud)) == "Xbox Cloud");
    CHECK(std::string(providerDisplayName(ProviderKind::XboxHome)) == "Xbox Console");
    CHECK(std::string(providerDisplayName(ProviderKind::GeForceNow)) == "GeForce NOW");
}

static std::string gfnBase64UrlSha256(const std::string& input) {
    uint8_t hash[32]{};
    mbedtls_sha256(reinterpret_cast<const unsigned char*>(input.data()), input.size(), hash, 0);
    unsigned char out[64]{};
    size_t outLen = 0;
    if (mbedtls_base64_encode(out, sizeof(out), &outLen, hash, sizeof(hash)) != 0) return {};
    std::string s(reinterpret_cast<const char*>(out), outLen);
    for (char& c : s) {
        if (c == '+') c = '-';
        else if (c == '/') c = '_';
    }
    while (!s.empty() && s.back() == '=') s.pop_back();
    return s;
}

static std::string gfnQueryParam(const std::string& url, const std::string& key) {
    const size_t q = url.find('?');
    if (q == std::string::npos) return {};
    std::string qs = url.substr(q + 1);
    size_t pos = 0;
    while (pos < qs.size()) {
        const size_t amp = qs.find('&', pos);
        const std::string part = (amp == std::string::npos) ? qs.substr(pos) : qs.substr(pos, amp - pos);
        const size_t eq = part.find('=');
        if (eq != std::string::npos && part.substr(0, eq) == key) {
            // Decode minimal %XX used in net::urlEncode
            std::string raw = part.substr(eq + 1);
            std::string dec;
            for (size_t i = 0; i < raw.size(); ++i) {
                if (raw[i] == '%' && i + 2 < raw.size()) {
                    unsigned int v = 0;
                    if (std::sscanf(raw.c_str() + i + 1, "%2x", &v) == 1) {
                        dec.push_back(static_cast<char>(v));
                        i += 2;
                        continue;
                    }
                } else if (raw[i] == '+') {
                    dec.push_back(' ');
                    continue;
                }
                dec.push_back(raw[i]);
            }
            return dec;
        }
        if (amp == std::string::npos) break;
        pos = amp + 1;
    }
    return {};
}

static void testGfnAuthManager() {
    using namespace xc::auth;
    struct TransportGuard {
        ~TransportGuard() { net::setTestTransport({}); }
    } guard;

    const std::string dir = "/tmp/xcloud-gfn-auth-test-" + std::to_string(platform::currentProcessId());
    struct DirGuard {
        std::string path;
        ~DirGuard() { xc::fs::removeTree(path); }
    } dirGuard{dir};
    xc::fs::removeTree(dir);
    xc::fs::makeDirs(dir);

    GfnEndpoints ep;
    ep.clientId = "test-gfn-client";
    ep.tokenUrl = "https://gfn.test/oauth/token";
    ep.userInfoUrl = "https://gfn.test/user/entitlements";
    ep.authUrl = "https://gfn.test/oauth/authorize";
    ep.cloudMatchBase = "https://cloudmatch.test";

    // Production device flow. Brazil prefers ABYA, otherwise follow the
    // region supplied by NVIDIA. Tokens cannot cross the userinfo/GFN boundary.
    for (bool brazil : {true, false}) {
        GfnEndpoints device;
        const auto file = dir + (brazil ? "/br.json" : "/partner.json");
        int polls = 0;
        bool shown = false;
        net::setTestTransport([&](const net::Request& req) {
            net::Response r;
            r.status = 200;
            if (req.url == device.providersUrl) {
                r.body = std::string(R"({"gfnServiceInfo":{"clientCountryCode":")") +
                    (brazil ? "BR" : "TW") +
                    R"(","defaultProvider":"NVIDIA","loginPreferredProviders":["Twm"],"gfnServiceEndpoints":[
                      {"loginProvider":"ABYA","idpId":"br","streamingServiceUrl":"https://br.test/"},
                      {"loginProviderCode":"TWM","idpId":"tw","streamingServiceUrl":"https://tw.test/"}
                    ]}})";
            } else if (req.url == device.deviceUrl) {
                CHECK(req.body.find(brazil ? "idp_id=br" : "idp_id=tw") != std::string::npos);
                CHECK(req.body.find("device_id=") != std::string::npos);
                r.body = R"({"user_code":"ABCD-1234","device_code":"private","verification_uri_complete":"https://example.test/link?c=1234","interval":1,"expires_in":30})";
            } else if (req.url.find(device.subscriptionUrl + "?") == 0) {
                CHECK(req.url.find("vpcId=regional&userId=player") != std::string::npos);
                r.body = brazil ? R"({"membershipTier":"FREE"})" : R"({"membershipTier":"PERFORMANCE"})";
            } else if (req.url == device.clientTokenUrl) {
                r.body = R"({"client_token":"renewal"})";
            } else if (req.url == device.tokenUrl && req.body.find("client_token=renewal") != std::string::npos) {
                CHECK(req.body.find("sub=player") != std::string::npos);
                r.body = R"({"access_token":"access2","id_token":"gfn2","expires_in":3600})";
            } else if (req.url == device.tokenUrl) {
                CHECK(req.body.find("device_code=private") != std::string::npos);
                if (++polls == 1) {
                    r.status = 400;
                    r.body = R"({"error":"authorization_pending"})";
                } else r.body = R"({"access_token":"access","id_token":"gfn","expires_in":3600})";
            } else if (req.url == device.userInfoUrl) {
                bool authorized = false;
                for (const auto& h : req.headers) if (h.first == "Authorization") authorized = h.second == "Bearer access";
                CHECK(authorized);
                r.body = R"({"sub":"player","preferred_username":"private@example.test"})";
            } else r.status = 404;
            return r;
        });
        std::string error;
        GfnAuthManager am(file, device);
        CHECK(am.signIn([&](const std::string& code, const std::string& url) {
            shown = code == "ABCD-1234" && url == "https://example.test/link?c=1234";
        }, error));
        CHECK(shown && polls == 2 && error.empty() && am.signedIn());
        GfnAuthManager restored(file, device);
        CHECK(restored.profile().userId == "player" && restored.profile().streamingToken() == "gfn");
        CHECK(restored.profile().displayName.empty());
        CHECK(restored.refreshMembership("regional"));
        CHECK(restored.profile().tier == (brazil ? provider::GfnTier::Free : provider::GfnTier::Priority));
        CHECK(restored.ensureFresh(error, true));
        CHECK(restored.profile().streamingToken() == "gfn2");
        CHECK(restored.profile().streamingBaseUrl == (brazil ? "https://br.test" : "https://tw.test"));
        std::atomic<bool> cancel{false};
        CHECK(!restored.signIn([&](const auto&, const auto&) { cancel = true; }, error, &cancel));
        CHECK(restored.profile().userId == "player" && polls == 2);
    }

    // Explicit provider override: even in BR with ABYA preferred, forcing "NVIDIA" uses NVIDIA's idpId & host.
    {
        GfnEndpoints device;
        const auto file = dir + "/br_forced_nvidia.json";
        bool usedNvidiaIdp = false;
        net::setTestTransport([&](const net::Request& req) {
            net::Response r;
            r.status = 200;
            if (req.url == device.providersUrl) {
                r.body = R"({"gfnServiceInfo":{"clientCountryCode":"BR","defaultProvider":"NVIDIA","loginPreferredProviders":["Abya"],"gfnServiceEndpoints":[
                    {"loginProviderCode":"ABY","loginProvider":"ABYA","idpId":"br-abya","streamingServiceUrl":"https://br.test/"},
                    {"loginProviderCode":"NVIDIA","loginProvider":"NVIDIA","loginProviderDisplayName":"NVIDIA","idpId":"nv-direct","streamingServiceUrl":"https://nv.test/"}
                ]}})";
            } else if (req.url == device.deviceUrl) {
                usedNvidiaIdp = req.body.find("idp_id=nv-direct") != std::string::npos;
                r.body = R"({"user_code":"NVDA-9999","device_code":"nv-dev","verification_uri_complete":"https://example.test/nv","interval":1,"expires_in":30})";
            } else if (req.url == device.tokenUrl) {
                r.body = R"({"access_token":"nv-access","id_token":"nv-id","expires_in":3600})";
            } else if (req.url == device.userInfoUrl) {
                r.body = R"({"sub":"nv-player"})";
            } else {
                r.status = 404;
            }
            return r;
        });
        std::string error;
        GfnAuthManager am(file, device);
        CHECK(am.signIn([](const std::string&, const std::string&) {}, error, nullptr, true, "NVIDIA"));
        CHECK(usedNvidiaIdp);
        CHECK(am.profile().streamingBaseUrl == "https://nv.test");
        CHECK(am.profile().providerName == "NVIDIA");
        CHECK(am.profileMatchesProvider(""));
        CHECK(am.profileMatchesProvider("AUTO"));
        CHECK(am.profileMatchesProvider("NVIDIA"));
        CHECK(!am.profileMatchesProvider("ABYA"));
        // Regional NVIDIA alias (e.g. NVIDIA-J reported by Japan accounts in #932/#943).
        const std::string nvjFile = "/tmp/psbox_test_gfn_nvidia_j.json";
        std::remove(nvjFile.c_str());
        GfnAuthManager nvjAm(nvjFile, device);
        auto makeJwt = [](const std::string& payload) {
            auto b64 = [](const std::string& in) {
                static constexpr char kTab[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
                std::string out;
                int val = 0, valb = -6;
                for (unsigned char c : in) {
                    val = (val << 8) + c;
                    valb += 8;
                    while (valb >= 0) {
                        out.push_back(kTab[(val >> valb) & 0x3F]);
                        valb -= 6;
                    }
                }
                if (valb > -6) out.push_back(kTab[((val << 8) >> (valb + 8)) & 0x3F]);
                for (char& ch : out) {
                    if (ch == '+') ch = '-';
                    else if (ch == '/') ch = '_';
                }
                return out;
            };
            return b64(R"({"alg":"none"})") + "." + b64(payload) + ".sig";
        };
        const std::string nvjIdToken = makeJwt(R"({"idp_name":"NVIDIA-J"})");
        net::setTestTransport([&](const net::Request& req) {
            net::Response r;
            r.status = 200;
            if (req.url == device.providersUrl) {
                r.body = R"({"gfnServiceInfo":{"clientCountryCode":"JP","defaultProvider":"NVIDIA","loginPreferredProviders":["NVIDIA"],"gfnServiceEndpoints":[
                    {"loginProviderCode":"NVIDIA","loginProvider":"NVIDIA","loginProviderDisplayName":"NVIDIA","streamingServiceUrl":"https://nv.test","idpId":"nv-direct"}
                ]}})";
            } else if (req.url == device.deviceUrl) {
                r.body = R"({"user_code":"NVJ-1111","device_code":"nvj-dev","verification_uri_complete":"https://example.test/nvj","interval":1,"expires_in":30})";
            } else if (req.url == device.tokenUrl) {
                r.body = std::string(R"({"access_token":"nvj-access","id_token":")") + nvjIdToken + R"(","expires_in":3600})";
            } else if (req.url == device.userInfoUrl) {
                r.body = R"({"sub":"nvj-player"})";
            } else {
                r.status = 404;
            }
            return r;
        });
        CHECK(nvjAm.signIn([](const std::string&, const std::string&) {}, error, nullptr, true, "NVIDIA"));
        CHECK(nvjAm.profile().providerName == "NVIDIA-J");
        CHECK(nvjAm.profileMatchesProvider("NVIDIA"));
        CHECK(nvjAm.profileMatchesProvider("AUTO"));
        CHECK(!nvjAm.profileMatchesProvider("ABYA"));
        CHECK(!nvjAm.profileMatchesProvider("GKR"));
        std::remove(nvjFile.c_str());
    }

    // Discontinued partner DNS helpers (DIG regional fallbacks + ZAI/STR/KDD global fallback + Auto skip)
    {
        CHECK(isDiscontinuedGfnPartnerCode("ZAI"));
        CHECK(isDiscontinuedGfnPartnerCode("Zain"));
        CHECK(isDiscontinuedGfnPartnerCode("STR"));
        CHECK(isDiscontinuedGfnPartnerCode("StarHub"));
        CHECK(isDiscontinuedGfnPartnerCode("KDD"));
        CHECK(isDiscontinuedGfnPartnerCode("KDDI"));
        CHECK(isDiscontinuedGfnPartnerCode("au"));
        CHECK(!isDiscontinuedGfnPartnerCode("DIG"));
        CHECK(!isDiscontinuedGfnPartnerCode("ABYA"));
        CHECK(!isDiscontinuedGfnPartnerCode("NVIDIA"));

        CHECK(isDiscontinuedGfnPartnerHost("https://prod.zai.geforcenow.nvidiagrid.net"));
        CHECK(isDiscontinuedGfnPartnerHost("https://prod.str.geforcenow.nvidiagrid.net/"));
        CHECK(isDiscontinuedGfnPartnerHost("https://prod.kdd.geforcenow.nvidiagrid.net"));
        CHECK(!isDiscontinuedGfnPartnerHost("https://prod.DIG.geforcenow.nvidiagrid.net"));
        CHECK(!isDiscontinuedGfnPartnerHost("https://prod.cloudmatchbeta.nvidiagrid.net"));

        CHECK(isSameGfnPartnerHost("https://prod.DIG.geforcenow.nvidiagrid.net",
                                   "https://latam-west.dig.geforcenow.nvidiagrid.net"));
        CHECK(isSameGfnPartnerHost("https://latam-west.dig.geforcenow.nvidiagrid.net",
                                   "https://latam-north.dig.geforcenow.nvidiagrid.net"));
        CHECK(isSameGfnPartnerHost("https://prod.cloudmatchbeta.nvidiagrid.net",
                                   "https://us-east.cloudmatchbeta.nvidiagrid.net"));
        CHECK(!isSameGfnPartnerHost("https://prod.zai.geforcenow.nvidiagrid.net",
                                    "https://prod.cloudmatchbeta.nvidiagrid.net"));
        CHECK(!isSameGfnPartnerHost("https://prod.DIG.geforcenow.nvidiagrid.net",
                                    "https://prod.cloudmatchbeta.nvidiagrid.net"));

        const auto digCands = gfnCloudMatchCandidates("https://prod.DIG.geforcenow.nvidiagrid.net/");
        CHECK(digCands.size() == 4);
        CHECK(digCands[0] == "https://prod.DIG.geforcenow.nvidiagrid.net");
        CHECK(digCands[1] == "https://latam-west.dig.geforcenow.nvidiagrid.net");
        CHECK(digCands[2] == "https://latam-north.dig.geforcenow.nvidiagrid.net");
        CHECK(digCands[3] == "https://prod.cloudmatchbeta.nvidiagrid.net");

        // Starting from a regional DIG host still includes the sibling DIG host before global fallback
        const auto digWestCands = gfnCloudMatchCandidates("https://latam-west.dig.geforcenow.nvidiagrid.net");
        CHECK(digWestCands.size() == 3);
        CHECK(digWestCands[0] == "https://latam-west.dig.geforcenow.nvidiagrid.net");
        CHECK(digWestCands[1] == "https://latam-north.dig.geforcenow.nvidiagrid.net");
        CHECK(digWestCands[2] == "https://prod.cloudmatchbeta.nvidiagrid.net");

        const auto zaiCands = gfnCloudMatchCandidates("https://prod.zai.geforcenow.nvidiagrid.net");
        CHECK(zaiCands.size() == 2);
        CHECK(zaiCands[0] == "https://prod.zai.geforcenow.nvidiagrid.net");
        CHECK(zaiCands[1] == "https://prod.cloudmatchbeta.nvidiagrid.net");

        const auto mockCands = gfnCloudMatchCandidates("https://gfn.test");
        CHECK(mockCands.size() == 1 && mockCands[0] == "https://gfn.test");

        // Auto sign-in skips discontinued ZAI/STR/KDD partners even when PCS recommends them,
        // falling through to NVIDIA.
        GfnEndpoints device;
        const auto file = dir + "/auto_skip_discontinued.json";
        bool usedNvidiaIdp = false;
        net::setTestTransport([&](const net::Request& req) {
            net::Response r;
            r.status = 200;
            if (req.url == device.providersUrl) {
                r.body = R"({"gfnServiceInfo":{"clientCountryCode":"SA","defaultProvider":"ZAI","loginPreferredProviders":["Zain","StarHub","KDDI"],"gfnServiceEndpoints":[
                    {"loginProviderCode":"ZAI","loginProvider":"Zain","loginProviderDisplayName":"Zain","idpId":"zai-dead","streamingServiceUrl":"https://prod.zai.geforcenow.nvidiagrid.net/"},
                    {"loginProviderCode":"STR","loginProvider":"StarHub","loginProviderDisplayName":"StarHub","idpId":"str-dead","streamingServiceUrl":"https://prod.str.geforcenow.nvidiagrid.net/"},
                    {"loginProviderCode":"KDD","loginProvider":"KDDI","loginProviderDisplayName":"au","idpId":"kdd-dead","streamingServiceUrl":"https://prod.kdd.geforcenow.nvidiagrid.net/"},
                    {"loginProviderCode":"NVIDIA","loginProvider":"NVIDIA","loginProviderDisplayName":"NVIDIA","idpId":"nv-live","streamingServiceUrl":"https://prod.cloudmatchbeta.nvidiagrid.net/"}
                ]}})";
            } else if (req.url == device.deviceUrl) {
                usedNvidiaIdp = req.body.find("idp_id=nv-live") != std::string::npos;
                r.body = R"({"user_code":"AUTO-1111","device_code":"auto-dev","verification_uri_complete":"https://example.test/auto","interval":1,"expires_in":30})";
            } else if (req.url == device.tokenUrl) {
                r.body = R"({"access_token":"auto-at","id_token":"auto-id","expires_in":3600})";
            } else if (req.url == device.userInfoUrl) {
                r.body = R"({"sub":"auto-player"})";
            } else {
                r.status = 404;
            }
            return r;
        });
        std::string error;
        GfnAuthManager am(file, device);
        CHECK(am.signIn([](const std::string&, const std::string&) {}, error, nullptr, true, ""));
        CHECK(usedNvidiaIdp);
        CHECK(am.profile().streamingBaseUrl == "https://prod.cloudmatchbeta.nvidiagrid.net");
        CHECK(am.profile().providerName == "NVIDIA");

        // A saved profile stuck on a discontinued partner host does not match Auto,
        // and setStreamingBaseUrl() persists the recovered host.
        am.setStreamingBaseUrl("https://prod.zai.geforcenow.nvidiagrid.net");
        CHECK(!am.profileMatchesProvider(""));
        CHECK(!am.profileMatchesProvider("AUTO"));
        am.setStreamingBaseUrl("https://latam-west.dig.geforcenow.nvidiagrid.net/");
        GfnAuthManager reloaded(file, device);
        CHECK(reloaded.profile().streamingBaseUrl == "https://latam-west.dig.geforcenow.nvidiagrid.net");

        // Regression: a legacy ZAIN profile whose URL fell back to cloudmatchbeta must NEVER
        // falsely match NVIDIA (otherwise switching provider to NVIDIA skips re-authentication!).
        {
            const auto zaiFile = dir + "/legacy_zai_provider.json";
            net::setTestTransport([&](const net::Request& req) {
                net::Response r;
                r.status = 200;
                if (req.url == device.providersUrl) {
                    r.body = R"({"gfnServiceInfo":{"clientCountryCode":"SA","defaultProvider":"ZAI","loginPreferredProviders":["Zain"],"gfnServiceEndpoints":[
                        {"loginProviderCode":"ZAI","loginProvider":"Zain","loginProviderDisplayName":"Zain","idpId":"zai-dead","streamingServiceUrl":"https://prod.zai.geforcenow.nvidiagrid.net/"}
                    ]}})";
                } else if (req.url == device.deviceUrl) {
                    r.body = R"({"user_code":"ZAI-1","device_code":"zai-dev","verification_uri_complete":"https://example.test/zai","interval":1,"expires_in":30})";
                } else if (req.url == device.tokenUrl) {
                    r.body = R"({"access_token":"zai-at","id_token":"zai-id","expires_in":3600})";
                } else if (req.url == device.userInfoUrl) {
                    r.body = R"({"sub":"zai-player"})";
                } else {
                    r.status = 404;
                }
                return r;
            });
            GfnAuthManager zaiAm(zaiFile, device);
            CHECK(zaiAm.signIn([](const std::string&, const std::string&) {}, error, nullptr, true, "ZAI"));
            CHECK(zaiAm.profile().providerName == "ZAIN");
            CHECK(!zaiAm.profileMatchesProvider(""));
            CHECK(!zaiAm.profileMatchesProvider("AUTO"));
            CHECK(!zaiAm.profileMatchesProvider("NVIDIA"));
            // Even if streamingBaseUrl were manually pointed at cloudmatchbeta, providerName "ZAIN" still rejects NVIDIA
            zaiAm.setStreamingBaseUrl("https://prod.cloudmatchbeta.nvidiagrid.net");
            CHECK(!zaiAm.profileMatchesProvider("NVIDIA"));
            CHECK(!zaiAm.profileMatchesProvider("AUTO"));
        }
    }

    // 1. signInWithCode (PKCE token exchange + entitlements) + sealed storage + load roundtrip
    {
        const std::string store = dir + "/gfn_code.json";
        std::string seenTokenBody;
        std::string seenAuthHeader;
        net::setTestTransport([&](const net::Request& req) {
            net::Response r;
            if (req.url == ep.tokenUrl) {
                seenTokenBody = req.body;
                r.status = 200;
                r.body = R"({"access_token":"gfn_at_1","refresh_token":"gfn_rt_1","id_token":"gfn_id_1","expires_in":3600,"sub":"gfn-sub-1"})";
            } else if (req.url == ep.userInfoUrl) {
                for (const auto& h : req.headers) {
                    if (h.first == "Authorization") seenAuthHeader = h.second;
                }
                r.status = 200;
                r.body = R"({
                    "userId":"nv-user-42",
                    "displayName":"CloudPlayer",
                    "membershipTier":"FREE",
                    "vpcId":"NP-SAO-01",
                    "streamingBaseUrl":"https://sao.cloudmatch.test",
                    "linkedStores":["steam","epic"]
                })";
            } else {
                r.status = 404;
            }
            return r;
        });

        GfnAuthManager am(store, ep);
        std::string err;
        CHECK(!am.hasStoredAccount() && !am.signedIn());
        CHECK(!am.signInWithCode("", "v", "http://localhost/cb", err));
        CHECK(am.signInWithCode("auth-code-xyz", "pkce-verifier-abc", "http://localhost/cb", err));
        CHECK(am.signedIn() && am.hasStoredAccount());
        CHECK(am.hasValidToken(static_cast<int64_t>(std::time(nullptr))));
        CHECK(seenTokenBody.find("grant_type=authorization_code") != std::string::npos);
        CHECK(seenTokenBody.find("code=auth-code-xyz") != std::string::npos);
        CHECK(seenTokenBody.find("code_verifier=pkce-verifier-abc") != std::string::npos);
        CHECK(seenTokenBody.find("client_id=test-gfn-client") != std::string::npos);
        CHECK(seenAuthHeader == "Bearer gfn_at_1");

        const auto& p = am.profile();
        CHECK(p.userId == "nv-user-42");
        CHECK(p.displayName == "CloudPlayer");
        CHECK(p.tier == provider::GfnTier::Free);
        CHECK(p.maxSessionSeconds == 3600);
        CHECK(p.vpcId == "NP-SAO-01");
        CHECK(p.streamingBaseUrl == "https://sao.cloudmatch.test");
        CHECK(p.linkedStores == (std::vector<std::string>{"steam", "epic"}));

        std::string raw;
        CHECK(platform::readFile(store, raw));
        CHECK(isSealedAccount(raw));
        CHECK(raw.find("gfn_at_1") == std::string::npos);
        CHECK(raw.find("gfn_rt_1") == std::string::npos);
        std::string unsealed;
        CHECK(unsealAccount(raw, unsealed));
        CHECK(unsealed.find("gfn_rt_1") != std::string::npos);

        // Reload in a fresh instance
        GfnAuthManager reloaded(store, ep);
        CHECK(reloaded.hasStoredAccount());
        CHECK(reloaded.load());
        CHECK(reloaded.profile().userId == "nv-user-42");
        CHECK(reloaded.profile().displayName == "CloudPlayer");
        CHECK(reloaded.profile().accessToken == "gfn_at_1");
        CHECK(reloaded.profile().refreshToken == "gfn_rt_1");
        CHECK(reloaded.profile().idToken == "gfn_id_1");
        CHECK(reloaded.profile().vpcId == "NP-SAO-01");
        CHECK(reloaded.profile().streamingBaseUrl == "https://sao.cloudmatch.test");
        CHECK(reloaded.profile().maxSessionSeconds == 3600);
        CHECK(reloaded.profile().linkedStores == (std::vector<std::string>{"steam", "epic"}));

        // P1: token refresh omitting id_token must preserve existing profile_.idToken
        net::setTestTransport([&](const net::Request& req) {
            net::Response r;
            r.status = 200;
            if (req.url == ep.tokenUrl) {
                r.body = R"({"access_token":"gfn_at_2","expires_in":3600})";
            } else {
                r.body = R"({})";
            }
            return r;
        });
        CHECK(reloaded.ensureFresh(err, /*force=*/true));
        CHECK(reloaded.profile().accessToken == "gfn_at_2");
        CHECK(reloaded.profile().refreshToken == "gfn_rt_1");
        CHECK(reloaded.profile().idToken == "gfn_id_1");
        CHECK(reloaded.profile().streamingToken() == "gfn_id_1");
    }

    // 2. signInWithTokens + save/load + 401 rejection + transient 5xx fallback
    {
        const std::string store = dir + "/gfn_tokens.json";
        std::string err;
        {
            GfnAuthManager am(store, ep);
            CHECK(!am.signInWithTokens("", "", err));

            net::setTestTransport([&](const net::Request& req) {
                net::Response r;
                if (req.url == ep.userInfoUrl) {
                    r.status = 401;
                    r.body = R"({"error":"invalid_token"})";
                }
                return r;
            });
            CHECK(!am.signInWithTokens("bad_at", "bad_rt", err));
            CHECK(am.lastAuthRejected() && !am.signedIn());
        }
        {
            GfnAuthManager am(store, ep);
            net::setTestTransport([&](const net::Request& req) {
                net::Response r;
                if (req.url == ep.userInfoUrl) {
                    r.status = 503;
                    r.body = "Service Unavailable";
                }
                return r;
            });
            // Transient 5xx during entitlements still imports tokens with Free fallback
            CHECK(am.signInWithTokens("imp_at", "imp_rt", err));
            CHECK(am.signedIn() && !am.lastAuthRejected());
            CHECK(am.profile().tier == provider::GfnTier::Free);
            CHECK(am.profile().maxSessionSeconds == 3600);
            CHECK(am.save());

            GfnAuthManager back(store, ep);
            CHECK(back.hasStoredAccount());
            CHECK(back.profile().accessToken == "imp_at");
            CHECK(back.profile().refreshToken == "imp_rt");
        }
        {
            // Refresh-token-only import exchanges for an access token
            GfnAuthManager am(dir + "/gfn_rt_only.json", ep);
            net::setTestTransport([&](const net::Request& req) {
                net::Response r;
                if (req.url == ep.tokenUrl) {
                    r.status = 200;
                    r.body = R"({"access_token":"exchanged_at","expires_in":1800})";
                }
                return r;
            });
            CHECK(am.signInWithTokens("", "seed_rt", err));
            CHECK(am.signedIn() && am.profile().accessToken == "exchanged_at");
            CHECK(am.profile().refreshToken == "seed_rt");
        }
    }

    // 3. signIn flow: onCode + cancel abort, submitPendingCode (verifying PKCE S256), submitPendingTokens
    {
        const std::string store = dir + "/gfn_signin_flow.json";
        // 3a. Atomic cancel abort
        {
            GfnAuthManager am(store, ep);
            std::atomic<bool> cancel{false};
            std::string capturedCode, capturedUrl, err;
            bool ok = am.signIn(
                [&](const std::string& code, const std::string& url) {
                    capturedCode = code;
                    capturedUrl = url;
                    cancel.store(true);
                },
                err, &cancel, /*allowLoopback=*/false);
            CHECK(!ok);
            CHECK(capturedCode.size() == 8);
            CHECK(capturedUrl.find(ep.authUrl) == 0);
            CHECK(gfnQueryParam(capturedUrl, "response_type") == "code");
            CHECK(gfnQueryParam(capturedUrl, "code_challenge_method") == "S256");
            CHECK(!gfnQueryParam(capturedUrl, "code_challenge").empty());
            CHECK(!gfnQueryParam(capturedUrl, "state").empty());
            CHECK(gfnQueryParam(capturedUrl, "client_id") == ep.clientId);
            CHECK(err == "sign-in cancelled");
            CHECK(!am.signedIn());
        }

        // 3b. submitPendingCode completes signIn and matches S256 PKCE challenge
        {
            GfnAuthManager am(store, ep);
            std::string seenChallenge, seenVerifier, seenCode, err;
            net::setTestTransport([&](const net::Request& req) {
                net::Response r;
                if (req.url == ep.tokenUrl) {
                    seenCode = gfnQueryParam("?" + req.body, "code");
                    seenVerifier = gfnQueryParam("?" + req.body, "code_verifier");
                    r.status = 200;
                    r.body = R"({"access_token":"pkce_at","refresh_token":"pkce_rt","expires_in":3600})";
                } else if (req.url == ep.userInfoUrl) {
                    r.status = 200;
                    r.body = R"({"userId":"pkce-user","displayName":"PkceUser","membershipTier":"FREE"})";
                }
                return r;
            });

            std::thread submitter;
            std::atomic<bool> cancel{false};
            bool ok = am.signIn(
                [&](const std::string&, const std::string& url) {
                    seenChallenge = gfnQueryParam(url, "code_challenge");
                    submitter = std::thread([&] { am.submitPendingCode("manual-code-99"); });
                },
                err, &cancel, /*allowLoopback=*/false);
            if (submitter.joinable()) submitter.join();
            CHECK(ok && am.signedIn());
            CHECK(seenCode == "manual-code-99");
            CHECK(!seenVerifier.empty() && gfnBase64UrlSha256(seenVerifier) == seenChallenge);
            CHECK(am.profile().userId == "pkce-user");
        }

        // 3c. submitPendingTokens completes signIn
        {
            GfnAuthManager am(dir + "/gfn_pending_tokens.json", ep);
            net::setTestTransport([&](const net::Request& req) {
                net::Response r;
                if (req.url == ep.userInfoUrl) {
                    r.status = 200;
                    r.body = R"({"userId":"tok-user","displayName":"TokUser","membershipTier":"PRIORITY"})";
                }
                return r;
            });
            std::thread submitter;
            std::atomic<bool> cancel{false};
            std::string err;
            bool ok = am.signIn(
                [&](const std::string&, const std::string&) {
                    submitter = std::thread([&] { am.submitPendingTokens("sub-at-1", "sub-rt-1"); });
                },
                err, &cancel, /*allowLoopback=*/false);
            if (submitter.joinable()) submitter.join();
            CHECK(ok && am.signedIn());
            CHECK(am.profile().tier == provider::GfnTier::Priority);
            CHECK(am.profile().maxSessionSeconds == 21600);
        }
    }

    // 4. fetchEntitlements: Free, Priority/Performance, Ultimate, linkedStores, vpcId, streamingBaseUrl
    {
        struct EntCase {
            const char* jsonBody;
            provider::GfnTier expectedTier;
            int expectedMaxSec;
            bool expectedPaid;
            const char* expectedVpc;
            const char* expectedBase;
            std::vector<std::string> expectedStores;
        };
        const EntCase cases[] = {
            {
                R"({"sub":"u1","preferred_username":"FreeUser","vpc":{"id":"NP-US-1"},"streaming":{"baseUrl":"https://us.gfn.test"}})",
                provider::GfnTier::Free,
                3600,
                false,
                "NP-US-1",
                "https://us.gfn.test",
                {},
            },
            {
                R"({"userId":"u2","displayName":"PerfUser","subscription":{"tier":"PERFORMANCE"},"vpcId":"NP-EU-2","endpoints":{"cloudMatch":"https://eu.gfn.test"},"stores":[{"name":"steam"},{"platform":"ubisoft"}]})",
                provider::GfnTier::Priority,
                21600,
                true,
                "NP-EU-2",
                "https://eu.gfn.test",
                {"steam", "ubisoft"},
            },
            {
                R"({"userId":"u3","displayName":"UltUser","entitlements":[{"name":"ULTIMATE","status":"EXPIRED"},{"tier":"PRIORITY","status":"ACTIVE"},{"productName":"GFN_RTX4080_ULTIMATE","status":"ENTITLED"}],"vpcId":"NP-TYO-1","streamingBaseUrl":"https://tyo.gfn.test","linkedStores":["steam","xbox","epic"]})",
                provider::GfnTier::Ultimate,
                28800,
                true,
                "NP-TYO-1",
                "https://tyo.gfn.test",
                {"steam", "xbox", "epic"},
            },
        };
        for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
            const auto& c = cases[i];
            GfnAuthManager am(dir + "/gfn_ent_" + std::to_string(i) + ".json", ep);
            std::string err;
            net::setTestTransport([&](const net::Request& req) {
                net::Response r;
                if (req.url == ep.userInfoUrl) {
                    r.status = 200;
                    r.body = c.jsonBody;
                }
                return r;
            });
            CHECK(am.signInWithTokens("ent_at", "ent_rt", err));
            CHECK(am.profile().tier == c.expectedTier);
            CHECK(am.profile().maxSessionSeconds == c.expectedMaxSec);
            CHECK(provider::policyForTier(am.profile().tier).supportsPaidFeatures == c.expectedPaid);
            CHECK(am.profile().vpcId == c.expectedVpc);
            CHECK(am.profile().streamingBaseUrl == c.expectedBase);
            CHECK(am.profile().linkedStores == c.expectedStores);
        }
    }

    // 5. ensureFresh: cached skips refresh, expired refreshes cleanly, invalid_grant/401 sets lastAuthRejected, 5xx/offline preserves tokens
    {
        const std::string store = dir + "/gfn_fresh.json";
        int tokenHits = 0;
        int64_t nextExpiresIn = 3600;
        int tokenStatus = 200;
        std::string tokenBody;

        net::setTestTransport([&](const net::Request& req) {
            net::Response r;
            if (req.url == ep.tokenUrl) {
                ++tokenHits;
                r.status = tokenStatus;
                if (!tokenBody.empty()) {
                    r.body = tokenBody;
                } else {
                    r.body = R"({"access_token":"fresh_at_)" + std::to_string(tokenHits) +
                             R"(","refresh_token":"fresh_rt_)" + std::to_string(tokenHits) +
                             R"(","expires_in":)" + std::to_string(nextExpiresIn) + "}";
                }
            } else if (req.url == ep.userInfoUrl) {
                r.status = 200;
                r.body = R"({"userId":"u-fresh","displayName":"Fresh","membershipTier":"FREE"})";
            }
            return r;
        });

        GfnAuthManager am(store, ep);
        std::string err;
        CHECK(!am.ensureFresh(err) && !am.signedIn());  // not signed in

        CHECK(am.signInWithCode("c1", "v1", "http://localhost/cb", err));
        CHECK(tokenHits == 1);

        // Valid cached token (> 300s remaining) skips network refresh
        tokenHits = 0;
        CHECK(am.ensureFresh(err) && tokenHits == 0 && am.signedIn());

        // Force short-lived token (within 300s margin), then ensureFresh refreshes cleanly
        nextExpiresIn = 120;
        CHECK(am.ensureFresh(err, /*forceRefresh=*/true) && tokenHits == 1);
        nextExpiresIn = 3600;
        tokenHits = 0;
        CHECK(am.ensureFresh(err) && tokenHits == 1);
        CHECK(am.profile().accessToken == "fresh_at_1");
        CHECK(am.profile().refreshToken == "fresh_rt_1");

        // Transient 5xx preserves stored tokens and does not set lastAuthRejected
        tokenStatus = 502;
        tokenBody = "Bad Gateway";
        CHECK(!am.ensureFresh(err, /*forceRefresh=*/true));
        CHECK(!am.lastAuthRejected());
        CHECK(am.hasStoredAccount());
        CHECK(am.profile().accessToken == "fresh_at_1");
        CHECK(am.profile().refreshToken == "fresh_rt_1");

        // Offline network error (status 0) preserves stored tokens and does not set lastAuthRejected
        net::setTestTransport([&](const net::Request&) {
            net::Response r;
            r.status = 0;
            r.error = "network unreachable";
            return r;
        });
        CHECK(!am.ensureFresh(err, /*forceRefresh=*/true));
        CHECK(!am.lastAuthRejected());
        CHECK(am.hasStoredAccount());
        CHECK(am.profile().refreshToken == "fresh_rt_1");

        // invalid_grant (400) sets lastAuthRejected() == true and signedIn() == false
        net::setTestTransport([&](const net::Request&) {
            net::Response r;
            r.status = 400;
            r.body = R"({"error":"invalid_grant"})";
            return r;
        });
        CHECK(!am.ensureFresh(err, /*forceRefresh=*/true));
        CHECK(am.lastAuthRejected() && !am.signedIn());

        // 401 also sets lastAuthRejected() == true
        net::setTestTransport([&](const net::Request&) {
            net::Response r;
            r.status = 401;
            r.body = R"({"error":"unauthorized"})";
            return r;
        });
        CHECK(!am.ensureFresh(err, /*forceRefresh=*/true));
        CHECK(am.lastAuthRejected() && !am.signedIn());

        // 6. signOut clears memory and removes sealed file
        CHECK(platform::readFile(store, tokenBody));
        am.signOut();
        CHECK(!am.signedIn());
        CHECK(!am.hasStoredAccount());
        CHECK(am.profile().accessToken.empty());
        CHECK(am.profile().refreshToken.empty());
        CHECK(!am.lastAuthRejected());
        CHECK(!fs::exists(store));

        // 7. signInWithTokens rejects an already-expired JWT when refreshToken is empty (and does not persist)
        {
            GfnAuthManager expMgr(dir + "/gfn_expired_jwt.json", ep);
            fs::removeFile(dir + "/gfn_expired_jwt.json");
            // {"alg":"none"}.{"exp":1000}.sig
            const std::string expiredJwt = "eyJhbGciOiJub25lIn0.eyJleHAiOjEwMDB9.sig";
            std::string jwtErr;
            CHECK(!expMgr.signInWithTokens(expiredJwt, "", jwtErr));
            CHECK(expMgr.lastAuthRejected());
            CHECK(!expMgr.signedIn());
            CHECK(!expMgr.hasStoredAccount());
            CHECK(!fs::exists(dir + "/gfn_expired_jwt.json"));
        }
    }
}

static void testGfnSettingsAndIdentity() {
    using xc::app::Settings;
    using xc::app::AccountStatusSnapshot;

    const std::string dir = "/tmp/xcloud-gfn-settings-test-" + std::to_string(platform::currentProcessId());
    struct DirGuard {
        std::string path;
        ~DirGuard() { xc::fs::removeTree(path); }
    } dirGuard{dir};
    xc::fs::removeTree(dir);
    xc::fs::makeDirs(dir);

    // 1. psboxUserId auto-generation ("psbox-<12hex>"), idempotence, and GFN settings persistence
    {
        Settings s;
        CHECK(s.psboxUserId.empty());
        CHECK(s.ensurePsboxUserId());
        const std::string generated = s.psboxUserId;
        CHECK(generated.rfind("psbox-", 0) == 0 && generated.size() == 18);
        for (size_t i = 6; i < generated.size(); ++i) {
            CHECK(std::isxdigit(static_cast<unsigned char>(generated[i])));
        }
        CHECK(!s.ensurePsboxUserId());
        CHECK(s.psboxUserId == generated);

        s.psboxDisplayName = "LoftExplorer";
        s.gfnRegion = "NP-SAO-01";
        s.gfnProvider = "NVIDIA";
        s.gfnPreferredStore = "STEAM";
        s.onboardingCompleted = true;

        const std::string path = dir + "/settings.json";
        CHECK(s.save(path));

        Settings back;
        CHECK(back.load(path));
        CHECK(back.psboxUserId == generated);
        CHECK(back.psboxDisplayName == "LoftExplorer");
        CHECK(back.gfnRegion == "NP-SAO-01");
        CHECK(back.gfnProvider == "NVIDIA");
        CHECK(back.gfnPreferredStore == "steam");
        CHECK(back.onboardingCompleted);
        CHECK(app::normalizeGfnStore("ALL").empty());
        CHECK(app::normalizeGfnStore("all").empty());
        CHECK(app::normalizeGfnStore("EPIC") == "epic");
        CHECK(app::normalizeGfnProvider("  nvidia ") == "NVIDIA");
        CHECK(app::normalizeGfnProvider("auto").empty());
        CHECK(app::normalizeGfnProvider("aby") == "ABYA");

        // Missing psboxUserId in JSON auto-generates on load
        platform::writeFileAtomic(path, R"({"language":"en"})");
        Settings migratedId;
        CHECK(migratedId.load(path));
        CHECK(migratedId.psboxUserId.rfind("psbox-", 0) == 0 && migratedId.psboxUserId.size() == 18);
        CHECK(!migratedId.onboardingCompleted);
    }

    // 2. onboardingCompleted auto-migration when account.json or gfn_account.json exists
    {
        Settings direct;
        CHECK(!direct.migrateOnboardingIfAccountExists(false) && !direct.onboardingCompleted);
        CHECK(direct.migrateOnboardingIfAccountExists(true) && direct.onboardingCompleted);
        CHECK(!direct.migrateOnboardingIfAccountExists(true));

        const std::string gfnDir = dir + "/mig_gfn";
        fs::makeDirs(gfnDir);
        const std::string gfnSettings = gfnDir + "/settings.json";
        platform::writeFileAtomic(gfnSettings, R"({"language":"en"})");
        platform::writeFileAtomic(gfnDir + "/gfn_account.json", "{}");
        Settings fromGfn;
        CHECK(fromGfn.load(gfnSettings) && fromGfn.onboardingCompleted);

        // Explicit onboardingCompleted: false is respected even when an account file exists
        platform::writeFileAtomic(gfnSettings, R"({"language":"en","onboardingCompleted":false})");
        Settings explicitFalse;
        CHECK(explicitFalse.load(gfnSettings) && !explicitFalse.onboardingCompleted);

        const std::string xboxDir = dir + "/mig_xbox";
        fs::makeDirs(xboxDir);
        const std::string xboxSettings = xboxDir + "/settings.json";
        platform::writeFileAtomic(xboxSettings, R"({"language":"en"})");
        platform::writeFileAtomic(xboxDir + "/account.json", "{}");
        Settings fromXbox;
        CHECK(fromXbox.load(xboxSettings) && fromXbox.onboardingCompleted);
    }

    // 3. Settings::useListsOf preserves "gfn:..." entries across psboxUserId <-> Xbox xuid transitions
    {
        Settings s;
        s.ensurePsboxUserId();
        const std::string psboxId = s.psboxUserId;
        const std::string xboxXuid = "2535412345678901";

        s.hidden = {"gfn:1001", "xbox-hide-psbox"};
        s.favorites = {"gfn:2002", "xbox-fav-psbox"};
        s.titlePlaytime["gfn:1001"] = 450;
        s.titlePlaytime["xbox-pt-psbox"] = 90;
        s.sessionPrefs.games["gfn:1001"] = app::inheritedSession;
        s.sessionPrefs.games["gfn:1001"][app::ClockSize] = 2;
        s.sessionPrefs.games["xbox-game-psbox"] = app::inheritedSession;
        s.sessionPrefs.games["xbox-game-psbox"][app::Reconnect] = 1;

        CHECK(s.useListsOf(psboxId) == Settings::ListsSwitch::Adopted);
        CHECK(s.listsAccount == psboxId);

        // Switch to Xbox XUID: "gfn:..." entries must remain live; non-gfn entries stay in psboxId bucket
        CHECK(s.useListsOf(xboxXuid) == Settings::ListsSwitch::Changed);
        CHECK(s.listsAccount == xboxXuid);
        CHECK(s.hidden == (std::vector<std::string>{"gfn:1001"}));
        CHECK(s.favorites == (std::vector<std::string>{"gfn:2002"}));
        CHECK(s.titlePlaytime.size() == 1 && s.titlePlaytime["gfn:1001"] == 450);
        CHECK(s.sessionPrefs.games.count("gfn:1001") == 1 && s.sessionPrefs.games["gfn:1001"][app::ClockSize] == 2);
        CHECK(s.sessionPrefs.games.count("xbox-game-psbox") == 0);

        // Add Xbox-specific items and update GFN playtime while Xbox is active
        s.hidden.push_back("xbox-hide-1");
        s.favorites.push_back("xbox-fav-1");
        s.titlePlaytime["xbox-pt-1"] = 300;
        s.titlePlaytime["gfn:1001"] = 600;

        // Save/load roundtrip before disconnecting Xbox
        const std::string path = dir + "/lists_switch.json";
        CHECK(s.save(path));
        Settings back;
        CHECK(back.load(path));

        // Disconnect Xbox -> switch back to psboxUserId
        CHECK(back.useListsOf(psboxId) == Settings::ListsSwitch::Changed);
        CHECK(back.listsAccount == psboxId);
        CHECK(std::find(back.hidden.begin(), back.hidden.end(), "gfn:1001") != back.hidden.end());
        CHECK(std::find(back.hidden.begin(), back.hidden.end(), "xbox-hide-psbox") != back.hidden.end());
        CHECK(std::find(back.hidden.begin(), back.hidden.end(), "xbox-hide-1") == back.hidden.end());
        CHECK(std::find(back.favorites.begin(), back.favorites.end(), "gfn:2002") != back.favorites.end());
        CHECK(std::find(back.favorites.begin(), back.favorites.end(), "xbox-fav-psbox") != back.favorites.end());
        CHECK(std::find(back.favorites.begin(), back.favorites.end(), "xbox-fav-1") == back.favorites.end());
        CHECK(back.titlePlaytime["gfn:1001"] == 600);
        CHECK(back.titlePlaytime["xbox-pt-psbox"] == 90);
        CHECK(back.titlePlaytime.count("xbox-pt-1") == 0);
        CHECK(back.sessionPrefs.games["gfn:1001"][app::ClockSize] == 2);
        CHECK(back.sessionPrefs.games["xbox-game-psbox"][app::Reconnect] == 1);

        // Reconnect Xbox -> Xbox entries restored and GFN entries still present
        CHECK(back.useListsOf(xboxXuid) == Settings::ListsSwitch::Changed);
        CHECK(std::find(back.hidden.begin(), back.hidden.end(), "gfn:1001") != back.hidden.end());
        CHECK(std::find(back.hidden.begin(), back.hidden.end(), "xbox-hide-1") != back.hidden.end());
        CHECK(std::find(back.favorites.begin(), back.favorites.end(), "gfn:2002") != back.favorites.end());
        CHECK(std::find(back.favorites.begin(), back.favorites.end(), "xbox-fav-1") != back.favorites.end());
        CHECK(back.titlePlaytime["gfn:1001"] == 600);
        CHECK(back.titlePlaytime["xbox-pt-1"] == 300);
    }

    // 4. AccountStatusSnapshot defaults and state fields
    {
        AccountStatusSnapshot snap;
        CHECK(!snap.xboxConnected && !snap.xboxNeedsReauth);
        CHECK(!snap.gfnConnected && !snap.gfnNeedsReauth);
        CHECK(snap.gfnMaxSessionSeconds == 3600);
        snap.gfnConnected = true;
        snap.gfnDisplayName = "GfnPlayer";
        snap.gfnTier = "Free";
        snap.psboxDisplayName = "LoftExplorer";
        snap.psboxUserId = "psbox-0123456789ab";
        CHECK(snap.gfnConnected && snap.gfnTier == "Free" && snap.psboxUserId == "psbox-0123456789ab");
    }
}

static std::string makeTestJwt(int64_t exp, const std::string& idpName = "NVIDIA") {
    auto b64u = [](const std::string& raw) {
        std::string out(raw.size() * 4 / 3 + 8, '\0');
        size_t outLen = 0;
        if (mbedtls_base64_encode(reinterpret_cast<unsigned char*>(out.data()), out.size(), &outLen,
                                  reinterpret_cast<const unsigned char*>(raw.data()), raw.size()) != 0) {
            return std::string();
        }
        out.resize(outLen);
        for (char& c : out) {
            if (c == '+') c = '-';
            else if (c == '/') c = '_';
        }
        while (!out.empty() && out.back() == '=') out.pop_back();
        return out;
    };
    const std::string hdr = R"({"alg":"none"})";
    const std::string pay = R"({"exp":)" + std::to_string(exp) + R"(,"idp_name":")" + idpName + R"("})";
    return b64u(hdr) + "." + b64u(pay) + ".sig";
}

static void testGfnM1AuthAndAls() {
    using namespace xc::auth;
    using namespace xc::gfn;
    using namespace xc::provider;

    struct TransportGuard {
        ~TransportGuard() { net::setTestTransport({}); }
    } guard;

    const std::string dir = "/tmp/xcloud-gfn-m1-test-" + std::to_string(platform::currentProcessId());
    struct DirGuard {
        std::string path;
        ~DirGuard() { xc::fs::removeTree(path); }
    } dirGuard{dir};
    xc::fs::removeTree(dir);
    xc::fs::makeDirs(dir);

    // 1. Default GfnEndpoints values per SPEC §3.2
    {
        GfnEndpoints def;
        CHECK(def.catalogGraphql == "https://apps.gxn.nvidia.com/graphql");
        CHECK(def.catalogGraphqlFallback == "https://games.geforce.com/graphql");
        CHECK(def.alsBase == "https://als.geforcenow.com");
        CHECK(def.alsClientId == "gfn-pc");
    }

    // 2. Legacy gfn_account.json clientId persistence & fallback + unexpired idToken preservation
    {
        const int64_t now = static_cast<int64_t>(std::time(nullptr));
        const std::string unexpiredIdJwt = makeTestJwt(now + 14400, "Abya");

        // 2a. Legacy file WITH explicit clientId must send that clientId on refresh/acquireClientToken,
        // even when GfnEndpoints has a different default clientId.
        const std::string legacyWithCid = dir + "/legacy_with_cid.json";
        json::Value doc = json::Value::object();
        doc.set("version", 1);
        doc.set("clientId", "legacy-abya-cid");
        doc.set("userId", "sub-legacy-1");
        doc.set("accessToken", "expired-at");
        doc.set("refreshToken", "");
        doc.set("idToken", unexpiredIdJwt);
        doc.set("clientToken", "ct-legacy");
        doc.set("deviceId", std::string(64, 'a'));
        doc.set("expiresAt", now - 60);  // 1h accessToken expired, 4h idToken still valid
        doc.set("streamingBaseUrl", "https://prod.aby.geforcenow.nvidiagrid.net");
        CHECK(platform::writeFileAtomic(legacyWithCid, doc.dump()));

        GfnEndpoints ep;
        ep.clientId = "new-default-cid";
        ep.tokenUrl = "https://gfn.test/token";
        ep.clientTokenUrl = "https://gfn.test/client_token";

        GfnAuthManager am(legacyWithCid, ep);
        CHECK(am.profile().clientId == "legacy-abya-cid");
        CHECK(am.profile().providerName == "ABYA");
        CHECK(am.profile().alsToken() == unexpiredIdJwt);

        std::string seenTokenClientId;
        std::string seenCtHeaderClientId;
        net::setTestTransport([&](const net::Request& req) {
            net::Response r;
            if (req.url == ep.tokenUrl) {
                seenTokenClientId = gfnQueryParam("?" + req.body, "client_id");
                r.status = 200;
                r.body = R"({"access_token":"renewed-at","expires_in":3600})";
            } else if (req.url == ep.clientTokenUrl) {
                for (const auto& h : req.headers) {
                    if (h.first == "nv-client-id") seenCtHeaderClientId = h.second;
                }
                r.status = 200;
                r.body = R"({"client_token":"ct-legacy-2"})";
            } else {
                r.status = 404;
            }
            return r;
        });

        std::string err;
        CHECK(am.ensureFresh(err));
        CHECK(seenTokenClientId == "legacy-abya-cid");
        CHECK(seenCtHeaderClientId == "legacy-abya-cid");
        CHECK(am.profile().idToken == unexpiredIdJwt);
        CHECK(am.profile().clientToken == "ct-legacy-2");

        // Reload sealed file and verify clientId + linkedStoreDetails persist
        std::vector<GfnLinkedStoreInfo> details(1);
        details[0].store = "steam";
        details[0].alsPlatform = "STEAM";
        details[0].displayName = "Steam";
        details[0].linked = true;
        details[0].syncedGames = 304;
        am.setLinkedStoreDetails(details);

        GfnAuthManager reloaded(legacyWithCid, ep);
        CHECK(reloaded.profile().clientId == "legacy-abya-cid");
        CHECK(reloaded.profile().linkedStores == (std::vector<std::string>{"steam"}));
        CHECK(reloaded.profile().linkedStoreDetails.size() == 1);
        CHECK(reloaded.profile().linkedStoreDetails[0].syncedGames == 304);

        // 2b. Legacy file WITHOUT clientId falls back to endpoints_.clientId,
        // and when refreshToken & clientToken are empty, unexpired idToken is NEVER wiped.
        const std::string legacyNoCid = dir + "/legacy_no_cid.json";
        json::Value doc2 = json::Value::object();
        doc2.set("version", 1);
        doc2.set("userId", "sub-legacy-2");
        doc2.set("accessToken", "expired-at");
        doc2.set("refreshToken", "");
        doc2.set("idToken", unexpiredIdJwt);
        doc2.set("expiresAt", now - 10);
        CHECK(platform::writeFileAtomic(legacyNoCid, doc2.dump()));

        GfnAuthManager noCidMgr(legacyNoCid, ep);
        CHECK(noCidMgr.ensureFresh(err));
        CHECK(noCidMgr.signedIn());
        CHECK(!noCidMgr.lastAuthRejected());
        CHECK(noCidMgr.profile().idToken == unexpiredIdJwt);

        // Even with forceRefresh=true when refreshToken is empty, unexpired idToken is preserved and not rejected.
        CHECK(!noCidMgr.ensureFresh(err, /*forceRefresh=*/true));
        CHECK(!noCidMgr.lastAuthRejected());
        CHECK(noCidMgr.profile().idToken == unexpiredIdJwt);
    }

    // 3. Guarded catalogGraphqlFallback: only fires when catalogGraphql is default or fallback is overridden
    {
        // 3a. Mock only overrides catalogGraphql -> must NOT fall back to live games.geforce.com
        GfnEndpoints onlyPrimary;
        onlyPrimary.catalogGraphql = "https://mock-primary.test/graphql";
        onlyPrimary.cloudMatchBase = "https://mock-cloud.test";
        GfnClient c1(onlyPrimary);

        std::vector<std::string> hitUrls;
        net::setTestTransport([&](const net::Request& req) {
            hitUrls.push_back(req.url);
            net::Response r;
            if (req.url == onlyPrimary.cloudMatchBase + "/v2/serverInfo") {
                r.status = 200;
                r.body = R"({"requestStatus":{"serverId":"NP-TEST","statusCode":1}})";
            } else {
                r.status = 500;
            }
            return r;
        });

        std::vector<GfnGame> games;
        std::string err;
        CHECK(!c1.fetchCatalog("tok", "NP-TEST", "en-US", games, err));
        CHECK(std::find(hitUrls.begin(), hitUrls.end(), onlyPrimary.catalogGraphqlFallback) == hitUrls.end());

        // 3b. Override both -> primary failure falls back to catalogGraphqlFallback
        GfnEndpoints withFallback;
        withFallback.catalogGraphql = "https://mock-primary.test/graphql";
        withFallback.catalogGraphqlFallback = "https://mock-fallback.test/graphql";
        withFallback.cloudMatchBase = "https://mock-cloud.test";
        GfnClient c2(withFallback);

        bool hitFallback = false;
        net::setTestTransport([&](const net::Request& req) {
            net::Response r;
            if (req.url == withFallback.catalogGraphql) {
                r.status = 502;
            } else if (req.url == withFallback.catalogGraphqlFallback) {
                hitFallback = true;
                r.status = 200;
                auto b = json::parse(req.body);
                if (b && (*b)["query"].str().find("panels(") != std::string::npos) {
                    r.body = R"({"data":{"panels":[]}})";
                } else if (b && (*b)["query"].str().find("AppFilterFields!") != std::string::npos) {
                    r.body = R"({"data":{"apps":{"pageInfo":{"hasNextPage":false,"endCursor":""},"items":[]}}})";
                } else {
                    r.body = R"({"data":{"apps":{"pageInfo":{"hasNextPage":false,"endCursor":""},"items":[{"id":"77","title":"Fallback Game","variants":[{"id":"7701","appStore":"STEAM"}]}]}}})";
                }
            } else {
                r.status = 404;
            }
            return r;
        });

        CHECK(c2.fetchCatalog("tok", "NP-TEST", "en-US", games, err));
        CHECK(hitFallback && games.size() == 1 && games[0].cmsId == "77");
    }

    // 4. ALS Bearer enforcement + desktop loopback whitelist + /favicon.ico + ?platform callback + sync/unlink
    {
        GfnEndpoints ep;
        ep.alsBase = "https://als.test";
        ep.alsClientId = "gfn-pc";
        GfnClient client(ep);

        bool sawWhitelistedPort = false;
        bool sawSyncPost = false;
        bool sawDeleteUnlink = false;
        int syncChecks = 0;

        net::setTestTransport([&](const net::Request& req) {
            net::Response r;
            // Enforce Authorization: Bearer <idToken> (reject GFNJWT or wrong token)
            std::string authHdr;
            for (const auto& h : req.headers) {
                if (h.first == "Authorization") authHdr = h.second;
            }
            if (authHdr != "Bearer id-tok-als") {
                r.status = 401;
                r.body = R"({"error":"unauthorized"})";
                return r;
            }

            if (req.method == "GET" && req.url.find(ep.alsBase + "/v1/login_url?") == 0) {
                const std::string redir = gfnQueryParam(req.url, "redirect_uri");
                for (uint16_t p : {2259, 6460, 7119, 8870, 9096}) {
                    if (redir == "http://localhost:" + std::to_string(p) + "/") sawWhitelistedPort = true;
                }
                CHECK(gfnQueryParam(req.url, "platform") == "STEAM");
                CHECK(gfnQueryParam(req.url, "client_id") == "gfn-pc");
                r.status = 200;
                r.body = R"({"login_url":"https://store.auth.test/steam"})";
            } else if (req.method == "GET" && req.url == ep.alsBase + "/v1/linking/STEAM") {
                r.status = 200;
                const char* syncSt = (++syncChecks == 1) ? "SYNC_SUCCESS" : "SYNC_SUCCESS";
                r.body = std::string(R"({"platform":"STEAM","display_name":"SteamPlayer","expires_in":0,"sync_state":")") +
                         syncSt + R"(","synced_games":42})";
            } else if (req.method == "POST" && req.url == ep.alsBase + "/v1/sync/STEAM") {
                sawSyncPost = true;
                r.status = 202;
                r.body = R"({})";
            } else if (req.method == "DELETE" && req.url == ep.alsBase + "/v1/linking/STEAM") {
                sawDeleteUnlink = true;
                r.status = 204;
            } else {
                r.status = 404;
            }
            return r;
        });

        net::socketsInit();
        std::thread browserThread;
        GfnAlsChallenge seenCh;
        std::string err;

        bool ok = client.linkStore(
            "id-tok-als", "steam", /*allowLoopback=*/true,
            [&](const GfnAlsChallenge& ch) { seenCh = ch; },
            [&](const std::string& url) {
                CHECK(url == "https://store.auth.test/steam");
                browserThread = std::thread([port = seenCh.loopbackPort] {
                    std::string cerr;
                    // 1. /favicon.ico must receive 404 while listener continues waiting
                    {
                        net::Socket s = net::connectTcpSocket("127.0.0.1", port, 3000, cerr);
                        if (s.valid()) {
                            const char favReq[] = "GET /favicon.ico HTTP/1.1\r\nHost: localhost\r\nConnection: close\r\n\r\n";
                            net::sendNoSignal(s, favReq, sizeof(favReq) - 1);
                            char buf[512];
                            net::recvSocket(s, buf, sizeof(buf));
                            net::closeSocket(s);
                        }
                    }
                    // 2. ALS callback with ?platform=...&display_name=...&expires_in=... (no code param)
                    {
                        net::Socket s = net::connectTcpSocket("127.0.0.1", port, 3000, cerr);
                        if (s.valid()) {
                            const char cbReq[] =
                                "GET /?platform=STEAM&display_name=SteamPlayer&expires_in=0 HTTP/1.1\r\n"
                                "Host: localhost\r\nConnection: close\r\n\r\n";
                            net::sendNoSignal(s, cbReq, sizeof(cbReq) - 1);
                            char buf[1024];
                            net::recvSocket(s, buf, sizeof(buf));
                            net::closeSocket(s);
                        }
                    }
                });
                return true;
            },
            err, nullptr, 5000);
        if (browserThread.joinable()) browserThread.join();

        CHECK(ok);
        CHECK(seenCh.mode == "loopback");
        CHECK(seenCh.store == "steam" && seenCh.alsPlatform == "STEAM");
        CHECK(sawWhitelistedPort);
        CHECK(sawSyncPost);
        CHECK(client.unlinkStore("id-tok-als", "steam", err));
        CHECK(sawDeleteUnlink);

        // Wrong token / auth scheme rejected cleanly
        std::vector<GfnLinkedStoreInfo> alsOut;
        CHECK(!client.fetchAlsLinkedStores("wrong-tok", alsOut, err));

        // Loopback ?error=... callback fails cleanly
        std::thread errThread;
        uint16_t errPort = 0;
        bool errOk = client.linkStore(
            "id-tok-als", "steam", /*allowLoopback=*/true,
            [&](const GfnAlsChallenge& ch) { errPort = ch.loopbackPort; },
            [&](const std::string&) {
                errThread = std::thread([errPort] {
                    std::string cerr;
                    net::Socket s = net::connectTcpSocket("127.0.0.1", errPort, 3000, cerr);
                    if (s.valid()) {
                        const char cbReq[] =
                            "GET /?error=access_denied&error_description=Cancelled%20by%20user HTTP/1.1\r\n"
                            "Host: localhost\r\nConnection: close\r\n\r\n";
                        net::sendNoSignal(s, cbReq, sizeof(cbReq) - 1);
                        char buf[1024];
                        net::recvSocket(s, buf, sizeof(buf));
                        net::closeSocket(s);
                    }
                });
                return true;
            },
            err, nullptr, 5000);
        if (errThread.joinable()) errThread.join();
        CHECK(!errOk);
        CHECK(err.find("access_denied") != std::string::npos);
    }

    // 5. ALS device-code flow (fallback when openUrl fails + console mode) + slow_down + sync polling
    {
        GfnEndpoints ep;
        ep.alsBase = "https://als.test";
        ep.alsClientId = "gfn-pc";
        GfnClient client(ep);

        int tokenPolls = 0;
        int syncStatusChecks = 0;
        net::setTestTransport([&](const net::Request& req) {
            net::Response r;
            if (req.method == "GET" && req.url.find(ep.alsBase + "/v1/login_url?") == 0) {
                r.status = 200;
                r.body = R"({"login_url":"https://store.auth.test/gaijin"})";
            } else if (req.method == "POST" && req.url == ep.alsBase + "/v1/login_url") {
                auto b = json::parse(req.body);
                CHECK(b && (*b)["platform"].str() == "GAIJIN" && (*b)["client_id"].str() == "gfn-pc");
                r.status = 200;
                r.body = R"({"device_code":"dc-gj-1","user_code":"GJ-4242","verification_uri":"https://geforcenow.com/connect","verification_uri_complete":"https://geforcenow.com/connect?code=GJ-4242","expires_in":30,"interval":1})";
            } else if (req.method == "POST" && req.url == ep.alsBase + "/v1/token") {
                ++tokenPolls;
                if (tokenPolls == 1) {
                    r.status = 400;
                    r.body = R"({"error":"authorization_pending"})";
                } else if (tokenPolls == 2) {
                    r.status = 400;
                    r.body = R"({"error":"slow_down"})";
                } else {
                    r.status = 200;
                    r.body = R"({"status":"linked"})";
                }
            } else if (req.method == "GET" && req.url == ep.alsBase + "/v1/linking/GAIJIN") {
                r.status = 200;
                ++syncStatusChecks;
                const char* st = (syncStatusChecks == 2) ? "SYNC_IN_PROGRESS" : "SYNC_SUCCESS";
                r.body = std::string(R"({"platform":"GAIJIN","display_name":"Pilot","expires_in":-1,"sync_state":")") +
                         st + R"(","synced_games":18})";
            } else if (req.method == "POST" && req.url == ep.alsBase + "/v1/sync/GAIJIN") {
                r.status = 202;
                r.body = R"({})";
            } else {
                r.status = 404;
            }
            return r;
        });

        std::vector<std::string> modes;
        GfnAlsChallenge dcCh;
        std::string err;
        // Loopback enabled but openUrl returns false -> falls back cleanly to device_code
        bool ok = client.linkStore(
            "id-tok-als", "gaijin", /*allowLoopback=*/true,
            [&](const GfnAlsChallenge& ch) {
                modes.push_back(ch.mode);
                if (ch.mode == "device_code") dcCh = ch;
            },
            [](const std::string&) { return false; },
            err, nullptr, 5000);
        CHECK(ok);
        CHECK(modes.size() == 2 && modes[0] == "loopback" && modes[1] == "device_code");
        CHECK(dcCh.userCode == "GJ-4242");
        CHECK(dcCh.verificationUri == "https://geforcenow.com/connect");
        CHECK(tokenPolls == 3);
        CHECK(syncStatusChecks >= 3);
    }
}

void runAuthTests() {
    testLoginCountry();
    testPlaytimeLimit();
    testTokenRefresh();
    testDeviceCodeRenewalOnCodeUsed();
    testMicrosoftHost();
    testSubscriptionPlan();
    testAccountLists();
    testLoginRetry();
    testAccountSeal();
    testFreeAccountPlayability();
    testProviderPolicy();
    testGfnAuthManager();
    testGfnSettingsAndIdentity();
    testGfnM1AuthAndAls();
}

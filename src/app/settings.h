// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP
// User settings, kept in <dataDir>/settings.json.
#pragma once

#include "input/key_map.h"
#include "input/pad_map.h"

#include <cstdint>
#include "app/session_options.h"
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace xc::json {
class Value;
}

namespace xc::app {

// Canonical stream resolution helpers (single source of truth):
// 0 = "1080p", 1 = "720p", 2 = "best" (1440p/4K/Auto), 4 = "1080p-hq" (legacy 3 -> 0).
constexpr int normalizeResolutionInt(int code) {
    return (code == 1 || code == 2 || code == 4) ? code : 0;
}
inline int resolutionStringToInt(std::string_view res) {
    if (res == "720p") return 1;
    if (res == "1440p" || res == "best" || res == "4k" || res == "2160p") return 2;
    if (res == "1080p-hq") return 4;
    return 0;  // includes legacy "1080p-8m" -> "1080p"
}
constexpr const char* resolutionIntToString(int code) {
    return code == 1 ? "720p"
         : code == 4 ? "1080p-hq"
         : code == 2 ? "best"
                     : "1080p";
}
constexpr const char* resolutionIntToGfnLabel(int code) {
    return code == 1 ? "720p"
         : code == 4 ? "1080p HQ"
         : code == 2 ? "Best"
                     : "1080p";
}

json::Value keyMapToJson(const input::KeyMap& m);
input::KeyMap keyMapFromJson(const json::Value& v, const input::KeyMap& fallback);
// Supported optional store-country override; empty means the session market.
std::string normalizeStoreCountry(const std::string& country);
// Resilient UI scale parser: accepts 0..2, float factor (1.0 / 1.15 / 1.30), or string ("normal", "large", "xlarge").
int parseUiScale(const json::Value& v, int fallback = 0);
// Resilient TV safe-area parser: accepts 0..2, float percent (0 / 2.5 / 5), or string ("0%", "2.5%", "5%").
int parseSafeArea(const json::Value& v, int fallback = 0);
constexpr float uiScaleFactor(int scale) {
    return scale == 2 ? 1.30f : (scale == 1 ? 1.15f : 1.0f);
}
constexpr float safeAreaFactor(int level) {
    return level == 2 ? 0.05f : (level == 1 ? 0.025f : 0.0f);
}

struct GameProfile {
    // Picture
    int sharpness = 2;           // 0 off, 1..3 low, medium (FSR RCAS), high
    int deband = 3;              // 0 off, 1 low, 2 high, 3 auto
    int upscaler = 2;            // 0 FSR 1, 1 Anime4K, 2 FSR + clean, 3 Anime4K + clean
    int resolution = 2;          // 0 1080p, 1 720p, 2 1440p/best, 3 1080p-8m, 4 1080p-hq
    int videoDecoder = 0;        // 0 Hardware, 1 Software
    int fpsLimit = 0;            // 0 Unlimited, 30, 60, 120
    // Controller: dead zone (percent), triggers, confirm button
    int deadzoneLeft = 15, deadzoneRight = 15;
    int triggerStrength = 2;     // 0 off .. 4 max
    int triggerHz = 1;           // 0..2
    int triggerResistance = 0;   // 0 off .. 3 strong
    bool triggerPulses = false;
    int triggerProfile = 0;      // 0 Standard, 1 Shooter, 2 Racing
    int audioHaptics = 0;        // 0 Off, 1 Low, 2 Med, 3 High
    bool vibrationEnabled = true; // Controller rumble enabled
    int touchOpacity = 80;       // On-screen touch controls base opacity (20..100%)
    bool circleConfirms = false;
    // Display
    bool highRefresh = false;    // 120 Hz output (VRR) while streaming
    // Keyboard and mouse as a controller: which keys play what
    input::KeyMap keyMap = input::defaultKeyMap();
    // The controller's buttons toward the game (input/pad_map.h)
    input::PadMap padMap = input::defaultPadMap();
    // Gyro: 0 off, 1 always aim, 2 aiming L2, 3 steering wheel, 4 steering R2; intensity 1..10
    int gyroMode = 0;
    int gyroLevel = 5;
    int gyroYawScale = 100;    // horizontal sensitivity percent (20..200%, default 100%)
    int gyroPitchScale = 80;   // vertical sensitivity percent (20..200%, default 80%)
    // The game's stick response gyro aiming works through (input/gyro.h GyroResponse):
    // where the camera starts to answer (percent of the stick) and the curve's exponent (tenths).
    int gyroCurveStart = 12;
    int gyroCurveExp = 10;
    bool gyroInvertX = false, gyroInvertY = false;  // the aim turned the other way on that axis
    float gyroBias[3] = {0.0f, 0.0f, 0.0f}; // static zero-drift bias
    // Touchpad as mouse in games with native MKB support (OFF by default)
    bool touchpadMouse = false;
    // Configurable DualSense touchpad gestures and left/right click actions
    input::TouchpadShortcuts touchpadShortcuts = input::defaultTouchpadShortcuts();
    // Per-game audio/subtitle language: "" = system default, else e.g. "en-US", "pt-BR"
    std::string locale;
    // This game's trophies. They follow the general setting (Settings::syncTrophies)
    // until the player chooses for this game: only then syncTrophiesChosen is set,
    // and only a chosen "off" keeps the game out of the sync.
    bool syncTrophies = false;
    bool syncTrophiesChosen = false;
    // Optional title metadata persisted for background trophy sync filtering
    std::string xboxTitleId;
    std::string gameName;
    bool soloInputRedirect = false;
};

// Key to identify a game profile: productId first, else titleId.
inline std::string gameProfileKey(const std::string& productId, const std::string& titleId) {
    return !productId.empty() ? productId : titleId;
}

// Normalizes a GFN store filter token (lowercase allowlist; "all" -> "").
std::string normalizeGfnStore(const std::string& raw);
// Normalizes a GFN login provider code (uppercase allowlist; empty / "AUTO" -> ""; "ABY" -> "ABYA").
std::string normalizeGfnProvider(const std::string& raw);
// Normalizes a GFN region/zone code (empty / "AUTO" -> ""; rejects invalid characters / overly long strings).
std::string normalizeGfnRegion(const std::string& raw);
// Normalizes a UI language code to canonical ui::languageCode() ("en", "pt-BR", "es", "fr", "de", "it", "ko") or "" if invalid.
std::string normalizeLanguageCode(std::string_view raw);

struct Settings {
    std::string language = "en";     // ui::languageCode()
    int uiScale = 0;                 // 0: Normal (1.0), 1: Large (1.15), 2: Extra Large (1.30)
    int safeArea = 0;                // TV overscan safe area: 0 = 0%, 1 = 2.5%, 2 = 5%
    int streamAspect = 0;            // 0: 16:9, 1: Stretch (fill), 2: Zoom (crop sides)
    std::string resolution = "best";  // "best", "1080p", "1080p-8m", "1080p-hq", "720p" or "1440p"
    std::string region;                // gssv region name; empty = automatic
    // "Sign in as another country" (xcloud::loginCountryAddress): "" off.
    std::string loginCountry;
    std::string storeCountry;  // catalog/store only; never changes the streaming datacenter
    std::string storeMarket(const std::string& sessionMarket) const;
    // Round trip to the stream server measured in past sessions, per region (ms).
    std::map<std::string, int> regionRtt;
    // Games hidden with Square (product ids), and the "Your games" order
    // ("recent", "az", "console").
    std::vector<std::string> hidden;
    std::vector<std::string> favorites;  // Games marked as favourite (product ids)
    std::vector<std::string> wishlist;   // Games marked on the wishlist (product ids)
    std::vector<std::string> gfnOwned;   // GFN games manually marked as owned (product ids)
    std::string librarySort = "recent";
    // The statistics line over the game (in-game menu).
    bool streamStats = false;
    uint32_t statsMask = 0x1F;  // StatsDefaultMask (Fps, Bitrate, Latency, Loss, Graph)
    // Sharpening of the game picture: 0 off, 1..3 low, medium (FSR RCAS), high.
#if defined(__ANDROID__) || defined(XC_LOW_POWER_GPU)
    int sharpness = 0;
    // Smoothing of compression blocks (GPU display): 0 off, 1 low, 2 high,
    // 3 auto (stronger as the bitrate falls).
    int deband = 0;
    // Upscaling to the 4K display (GPU): 0 FSR 1, 1 Anime4K, 2 FSR and 3
    // Anime4K after Anime4K Restore (the clean-up of compression artefacts).
    int upscaler = 0;
#else
    int sharpness = 2;
    // Smoothing of compression blocks (GPU display): 0 off, 1 low, 2 high,
    // 3 auto (stronger as the bitrate falls).
    int deband = 3;
    // Upscaling to the 4K display (GPU): 0 FSR 1, 1 Anime4K, 2 FSR and 3
    // Anime4K after Anime4K Restore (the clean-up of compression artefacts).
    int upscaler = 2;
#endif
    int videoDecoder = 0;  // 0 Hardware, 1 Software
    bool switchDeko3d = false;  // Switch: use deko3d GPU renderer (real Switch / Ryujinx); false = Framebuffer + NEON (Eden-safe)
    // Controller: stick dead zone (percent), vibration in the triggers,
    // Circle as the confirm button (Xbox A).
    int deadzoneLeft = 15, deadzoneRight = 15;  // percent, each stick's own
    // Trigger vibration: strength 0 (off) .. 4 (max), its frequency as an
    // index into input::kTriggerHz (input/tuning.h).
    int triggerStrength = 2;
    int triggerHz = 1;
    int triggerResistance = 0;   // 0 off .. 3 strong (the triggers' weight)
    bool triggerPulses = false;  // pulses of the resistance instead of the motor vibrating
    int triggerProfile = 0;      // 0 Standard, 1 Shooter, 2 Racing
    int audioHaptics = 0;        // 0 Off, 1 Low, 2 Med, 3 High
    bool vibrationEnabled = true; // Controller rumble enabled
    int touchOpacity = 80;       // On-screen touch controls base opacity (20..100%)
    bool circleConfirms = false;
    // The DualSense light bar: 0 the colour of the game in focus, 1
    // lightBarColour, 2 off.
    int lightBarMode = 0;
    uint32_t lightBarColour = 0xFFDC7000;  // as ui::Color: 0xAABBGGRR, opaque (blue)
    int gestureHints = 0;
    // Voice chat & Audio routing
    bool micEnabled = true;
    bool highRefresh = false;  // 119.88 Hz output (VRR where the console turns it on) while streaming
    int fpsLimit = 0;          // presentation pacing FPS limit: 0 unlimited, 30, 60, 120
    int maxBitrateMbps = 0;    // the stream's bitrate cap: 0 automatic (last slider position after 75), else 5..75 Mbps (1 Mbps step)
    int gameVolume = 100;      // percent: 25, 50, 75, 100 or 150
    int loftMusicVolume = 100; // percent: 0..100 (separate from game audio)
    int voiceVolume = 100;     // percent: 0..100 (incoming voice/chat audio)
    bool reduceMotion = false; // Accessibility: disables rapid flashes / high-freq pulses
    input::KeyMap keyMap = input::defaultKeyMap();  // the keys when the keyboard is a player's controller
    // Which pad button plays which Xbox button in a game (input/pad_map.h;
    // the menus always read the buttons as they are). Always complete.
    input::PadMap padMap = input::defaultPadMap();
    int keyboardPlayer = 0;    // the player a USB keyboard and mouse play as (0..3; keys 1-4): 0 native with player 1, else that player's controller
    int gyroMode = 0;          // gyro (input/gyro.h): 0 off, 1 always aim, 2 aiming L2, 3 steering, 4 steering R2
    int gyroLevel = 5;         // its intensity, 1..10
    int gyroYawScale = 100;    // horizontal sensitivity percent (20..200%, default 100%)
    int gyroPitchScale = 80;   // vertical sensitivity percent (20..200%, default 80%)
    // The game's stick response gyro aiming works through (input/gyro.h GyroResponse):
    // where the camera starts to answer (percent of the stick) and the curve's exponent (tenths).
    int gyroCurveStart = 12;
    int gyroCurveExp = 10;
    bool gyroInvertX = false, gyroInvertY = false;  // the aim turned the other way on that axis
    float gyroBias[3] = {0.0f, 0.0f, 0.0f}; // static zero-drift bias
    bool touchpadMouse = false; // touchpad as mouse in games with native MKB support
    input::TouchpadShortcuts touchpadShortcuts = input::defaultTouchpadShortcuts();
    int micGain = 1;        // 0: 50%, 1: 100%, 2: 150%
    int audioRoute = 0;     // 0: TV/HDMI (Main), 1: DualSense Speaker / Headset (Pad)
    int voiceRouting = 0;   // 0: Auto (DualSense Speaker if available), 1: Always TV/Headset
    int padSpeakerVolume = 100; // 0 to 100% (DualSense controller speaker)
    bool loftEnabled = true;
    bool webServerEnabled = true; // SmartGlass local web server (:8080)
    bool queueReadyAlert = true; // Queue-ready chime and rumble alert
    SessionPreferences sessionPrefs;
    SessionClockRecord sessionClock;
    int64_t previewRetryAt = 0; // Unix timestamp for the next Preview verification
    bool automaticReports = true;
    bool previewFeatures = true; // xCloud preview client identification & ad-supported F2P streaming
    bool syncTrophies = false;   // Xbox achievement to PlayStation trophy conversion
    bool frameInterpolation = false;  // macOS 26+ beta: 30 fps streams shown at 60

    // PSBox Loft non-Xbox identity (R4)
    std::string psboxDisplayName;   // User-editable PSBox display name
    std::string psboxUserId;        // Auto-generated once via platform::randomBytes ("psbox-<12hex>") & persisted

    // Provider preferences & GFN settings (R1, R2)
    bool onboardingCompleted = false; // Auto-migrated true if account.json or gfn_account.json exists
    std::string gfnRegion;            // Partner's streaming region ("" = auto)
    std::string gfnProvider;          // "" = auto, "NVIDIA", "ABYA", or Alliance partner code
    std::string gfnPreferredStore;    // "" / "all" / "steam" / "epic" / "ubisoft" / "xbox" / "ea" / "gog" / "battlenet" / "gaijin"

    bool ensurePsboxUserId();
    bool migrateOnboardingIfAccountExists(bool hasExistingAccount);
    // `hidden`, `favorites`, `titlePlaytime` and `sessionPrefs` belong to the Xbox account signed in, not to the
    // console's user: another account signed in on the same user starts with its own (empty)
    // lists and the first one finds its own again. The live ones are `listsAccount`'s (its
    // xuid; empty: nobody signed in since this was added, they go to the first who does); the
    // other accounts' wait in `accountLists`.
    struct AccountLists {
        std::vector<std::string> hidden, favorites;
        std::map<std::string, uint64_t> titlePlaytime;
        SessionPreferences sessionPrefs;
    };
    std::string listsAccount;
    std::map<std::string, AccountLists> accountLists;
    enum class ListsSwitch { Same, Adopted, Changed };
    // Makes the live lists `xuid`'s. Adopted: the lists there were had no owner and are now this
    // account's (to be saved); Changed: other lists are live now (to be saved and shown).
    ListsSwitch useListsOf(const std::string& xuid);
    bool usbControllers = true;  // in-app USB controllers driver (OneFamily)
    bool guitarStrum = false;    // USB guitars: a fret plays only with the strum bar
    bool guitarTilt = true;      // USB guitars: raising one is star power
    // USB guitars: how far above the position it is played in the tilt reading (right stick Y as
    // read) goes for one to count as raised (input/pad_usb.h). Saved as "guitarRaiseBy": the earlier
    // "guitarTiltAt" / "guitarRaisedAt" (fixed readings) are left alone.
    float guitarRaiseBy = 0.32f;
    // USB guitars: the buttons of the lanes and star power ("A,B,Y,X,LB,RT", input/pad_usb.h),
    // without and with strum; empty: the defaults.
    std::string guitarLanes, guitarStrumLanes;
    bool soloInputRedirect = false;
    int touchOverlayMode = 0;  // 0: Auto (Auto-hide on physical controller), 1: Always On, 2: Always Off
    bool touchInvertSticks = false;
    std::map<std::string, uint64_t> titlePlaytime; // accumulated playtime in seconds (productId or titleId -> seconds)

    uint64_t playtimeForGame(const std::string& productId, const std::string& titleId) const {
        if (!productId.empty()) {
            auto it = titlePlaytime.find(productId);
            if (it != titlePlaytime.end()) return it->second;
        }
        if (!titleId.empty()) {
            auto it = titlePlaytime.find(titleId);
            if (it != titlePlaytime.end()) return it->second;
        }
        return 0;
    }

    // The release the user said "Not now" to: not offered again on start.
    std::string skippedUpdate;
    // The tallest picture each kind of stream delivered when asked for its
    // top tier, and when (unix s): 1440p is only offered once one did.
    int maxHeightCloud = 0, maxHeightHome = 0;
    int64_t probedCloud = 0, probedHome = 0;
    // A desktop app: its window fullscreen (the desktop's own mode) or not.
    // Unused on the PS5.
    bool desktopFullscreen = true;  // streams that showed the touchpad gestures' hint (three do)
    // The handheld profile was applied (once, app_core.cpp): not again, so
    // the user's later choices stay.
    bool handheldProfile = false;

    // Per-game profiles overriding the general settings (productId or titleId -> profile).
    std::map<std::string, GameProfile> perGame;

    // micGain as the microphone's gain (StreamPlayer::setMicGain): 0.5, 1 or 1.5.
    float micGainFactor() const;
    float uiScaleFactor() const { return xc::app::uiScaleFactor(uiScale); }

    GameProfile defaultProfile() const;
    GameProfile profileForGame(const std::string& productId, const std::string& titleId, bool* hasCustom = nullptr) const;

    bool applySystemLanguageDefault(std::string_view systemLocale);
    std::string toJsonString() const;
    bool load(const std::string& path);
    bool save(const std::string& path) const;
};

}  // namespace xc::app

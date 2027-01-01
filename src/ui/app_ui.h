// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP
// The menus, styled after xbox.com/play: a hero background of the focused
// game, rows of box art, a details page with Play, plus the sign-in, loading
// and error screens. Pure UI: it renders into a Canvas and turns pad input
// into actions; the app's worker thread feeds it data.
//
// Model setters are thread-safe; handle() and render() run on the UI thread.
#pragma once

#include "media/loft_music.h"

#include <cstddef>
#include "util/json.h"
#include "app/settings.h"
#include "ui/canvas.h"
#include "ui/nav_input.h"
#include "ui/font.h"
#include "ui/image_cache.h"
#include "ui/onboarding_animator.h"
#include "ui/pad_icons.h"
#include "xcloud/achievements.h"
#include "xcloud/provider.h"

#include <atomic>
#include <cstdint>
#include <map>
#include <memory>
#include <set>
#include <unordered_set>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

namespace xc::app::shell {
struct TouchEvent;
}

namespace xc::loft {
class LoftScreen;
struct LoftWallet;
}

namespace xc::ui {

struct FriendPlaying {
    std::string gamertag;
    std::string gamerpicUrl;
};

struct GameTile {
    std::string productId;
    std::string titleId;  // xCloud title id used to start the session
    std::string name;
    std::string publisher;
    std::string description;
    std::string tileUrl;
    std::string heroUrl;
    std::vector<std::string> categories;
    // False once the account's titles are known and this one isn't among
    // them (bought separately, or not in the subscription).
    bool playable = true;
    // Not playable, but streams in the cloud once bought.
    bool purchasable = false;
    // Free in the store (free-to-play): the "Free" search filter.
    bool freeInStore = false;
    // The cloud takes native mouse and keyboard in it (xCloud's "MKB").
    bool mouseKeyboard = false;
    // Device kinds Xbox limits the title to (empty = no limit); shown if a session is refused.
    std::vector<std::string> allowedDeviceTypes;
    // Console it was made for: "360", "ONE", "XS" (xcloud/titlehub.h); empty
    // while unknown.
    std::string platform;
    std::string xboxTitleId;
    // Not a game: the user's own Xbox (Remote Play); titleId is its serverId.
    bool homeConsole = false;
    // Once the store's full details are in (`detailed`): how it can be
    // played (xcloud::kMode* bits) and what is translated into the app's
    // language (xcloud::kLang* bits).
    bool detailed = false;
    uint32_t modes = 0;
    uint8_t languages = 0;
    uint8_t plan = 0;  // xcloud::kPlanEssential..kPlanUltimate (0 for free-to-play or unknown)
    // Age rating & content descriptors (ClassInd, ESRB, PEGI)
    std::string ratingAge;
    std::string ratingSystem;
    std::vector<std::string> ratingDescriptors;
    // Active friends playing this game now
    std::vector<FriendPlaying> friends;
    int sessionLimitSeconds = 0;
    provider::ProviderKind provider = provider::ProviderKind::XboxCloud;
    std::string providerGameId;     // GFN cmsId / appId
    std::string storePlatform;      // "STEAM", "EPIC", "UBISOFT", "XBOX", "EA", "F2P", ...
    bool freeToPlay = false;        // F2P playable on GFN Free tier
    struct StoreVariant {
        std::string appId;
        std::string store;
        bool owned = false;
        bool freeToPlay = false;
        std::string storeUrl;
    };
    std::vector<StoreVariant> storeVariants;
    bool isShowAllTile = false;
    std::string showAllCategoryKey;
    size_t showAllTotalCount = 0;
};

// One of the user's own consoles, as "My consoles" shows it.
struct ConsoleTile {
    std::string serverId, name;
    std::string type;   // "XboxSeriesX", "XboxOne"...
    std::string power;  // "On", "ConnectedStandby", "Off"...
};

struct GameRow {
    std::string title;
    std::vector<GameTile> tiles;
    bool gamePassBadges = true;
    bool isGrid = false;
};

enum class Screen { Splash, SignIn, Home, Details, Launching, Streaming, Error, Settings, Updating, Loft, Onboarding, AccountCenter };

// The home screen's master tabs (L2 / R2) and sub-tabs (L1 / R1). Triangle searches the current one.
enum class MasterTab { Xbox = 0, GeForceNow = 1 };
enum class Tab { GamePass, Library, Consoles };

// What the Settings screen edits.
struct SettingsChoice {
    int language = 0;      // ui::Language
    int uiScale = 0;       // 0 = Normal (100%), 1 = Large (115%), 2 = Extra Large (130%)
    int safeArea = 0;      // TV overscan safe area: 0 = 0%, 1 = 2.5%, 2 = 5%
    int resolution = 2;    // 0 = 1080p, 1 = 720p, 2 = 1440p/best, 3 = 1080p-8m, 4 = 1080p-hq
    std::string region;    // gssv region name; empty = automatic
    std::string storeCountry;  // store offers; empty = the cloud session’s market
    std::string loginCountry;  // "Sign in as another country" (kLoginCountries); empty = off
    int deadzone[2] = {15, 15};  // left, right stick: percent of the travel, 0..kMaxDeadzone
    int triggerStrength = 2;     // 0 off .. 4 max (input/tuning.h)
    int triggerHz = 1;           // index into input::kTriggerHz
    int triggerResistance = 0;   // 0 off .. 3 strong
    bool triggerPulses = false;  // force pulses instead of the motor vibrating
    int triggerProfile = 0;      // 0 Standard, 1 Shooter, 2 Racing
    int audioHaptics = 0;        // 0 Off, 1 Low, 2 Med, 3 High
    bool circleConfirms = false;  // Circle is Xbox A (and Cross is B)
    int lightBarMode = 0;         // 0 the game's colour, 1 lightBarColour, 2 off
    Color lightBarColour = rgba(0, 112, 220);
    int sharpness = 0;
    int deband = 3;
    int upscaler = 2;
    int videoDecoder = 0;      // 0 Hardware, 1 Software
    bool switchDeko3d = false; // Switch: false = Framebuffer + NEON, true = deko3d GPU
    int fpsLimit = 0;          // 0 Unlimited, 30, 60, 120
    bool highRefresh = false;  // 120 Hz output while a game streams
    int maxBitrateMbps = 0;    // 0 automatic (last slider position after 75), else 5..75 Mbps
    int gameVolume = 100;      // percent: 25 / 50 / 75 / 100 / 150
    int loftMusicVolume = 100; // percent: 0 / 25 / 50 / 75 / 100
    int voiceVolume = 100;     // percent: 0 / 25 / 50 / 75 / 100
    bool vibrationEnabled = true;
    bool reduceMotion = false;
    bool loftEnabled = true;
    bool frameInterpolation = false;
    bool queueReadyAlert = true; // Queue-ready chime and rumble alert
    app::SessionPreferences sessionPrefs;
    bool automaticReports = true;
    bool previewFeatures = true; // xCloud preview client identification & ad-supported F2P streaming
    input::KeyMap keyMap = input::defaultKeyMap();  // the keyboard as a player's controller
    input::PadMap padMap = input::defaultPadMap();  // the controller's buttons toward the game (always complete)
    int gyroMode = 0;   // gyro (input/gyro.h): 0 off, 1 always aim, 2 aiming L2, 3 steering, 4 steering R2
    int gyroLevel = 5;  // intensity, 1..10
    int gyroYawScale = 100;
    int gyroPitchScale = 80;
    float gyroBias[3] = {0.0f, 0.0f, 0.0f};
    bool fullscreen = true;    // a desktop's window fullscreen (UiCaps::desktopWindow; F11 switches it too)
    bool touchpadMouse = false;
    input::TouchpadShortcuts touchpadShortcuts = input::defaultTouchpadShortcuts();
    int voiceRouting = 0;      // 0 Auto (DualSense pad speaker if available), 1 Always TV/Headset
    bool syncTrophies = false; // Xbox achievement to PlayStation trophy conversion
    std::map<std::string, uint64_t> titlePlaytime; // accumulated playtime in seconds
};

// Settings' screen and settings.json, one mapping both ways: what the screen
// shows from the saved settings (at start, and after anything outside
// Settings changed them: the game menu, ...), and the saved settings
// updated with what the screen holds (only the fields it carries; the rest
// stay as they are).
SettingsChoice choiceFromSettings(const app::Settings& settings);
void applyChoice(const SettingsChoice& choice, app::Settings& settings);

// What this system and its pads can do, filled in by the app from the pads'
// capabilities (input/input_ext.h), display::caps() and shell::caps(): the
// screens hide the options that can't work here and word the rest for the
// platform. The defaults are the PS5's, where every option shows.
struct UiCaps {
    bool lightBar = true;          // a pad with a light bar
    bool triggerRumble = true;     // vibration in the triggers (DualSense, Xbox impulse triggers)
    bool adaptiveTriggers = true;  // the DualSense's resistance and pulses
    bool gyro = true;              // gyro aiming
    bool touchpad = true;          // the touchpad's gestures (else the buttons and keys that do the same)
    bool upscalers = true;         // FSR / Anime4K
    bool sharpen = true;
    bool deband = true;            // block smoothing
    bool highRefresh = true;       // a 120 Hz output setting
    bool console = true;           // "this console" and the PS5 menus' paths (else "this computer")
    bool openUrl = false;          // a link on screen opens in the browser (Cross / Enter)
    bool selfUpdate = true;        // Updates installs the new version (else Cross opens its page)
    // The app is a window on a desktop: the "Display mode" row (window or
    // fullscreen). The one row only a desktop has, so false by default: the
    // PS5's Settings stay as they are.
    bool desktopWindow = false;
    bool trophies = true;          // PlayStation trophy sync and management (PS5/PS4 consoles only)
    bool frameInterpolation = false;  // macOS 26+ beta: show 30 fps streams at 60
    bool operator==(const UiCaps&) const = default;
};

// A row of Settings (or of a game's settings) as shown: its id, and whether
// a group of alike rows starts there (a gap above it).
struct SettingsRowPos {
    int row = 0;
    bool groupStart = false;
};
// Settings' rows on screen with `caps`, in order: those it rules out are
// hidden (their setting stays as it is in settings.json).
std::vector<SettingsRowPos> visibleSettingsRows(const UiCaps& caps, bool xboxConnected = true);
// Where row `row` (its id) is among them: the presses of down from the top
// that reach it; -1 when it is hidden with `caps`.
int settingsRowPosition(const UiCaps& caps, int row, bool xboxConnected = true);
// The same for a game's settings (row ids as AppUi draws them); "Reset to
// default" only with a profile of its own (`custom`); `mouseSupported` shows
// the touchpad mouse option on pads with a touchpad.
std::vector<SettingsRowPos> visibleGameSettingsRows(const UiCaps& caps, bool custom, bool mouseSupported = false);

// The largest stick dead zone Settings offers, in percent of the travel.
constexpr int kMaxDeadzone = 30;
constexpr int kSettingRows = 31;  // language, resolution, region, dead zone, triggers, confirm, light bar, updates,
                                  // sign-in country, 120 Hz output, bitrate cap, game volume, keyboard keys,
                                  // display mode (a desktop's window), controller buttons, gyro aiming, queue chime,
                                  // check sign-in, network test, support project, video decoder, audio-to-haptics,
                                  // touchpad shortcuts, restore defaults, sync trophies, remove trophies, fps limit,
                                  // store country, interface & text scale, Loft, smooth motion (macOS 26+ beta)

constexpr int kAutoReconnectSetting = kSettingRows;
constexpr int kAccountCenterSetting = kAutoReconnectSetting + 1;
constexpr int kSwitchRendererSetting = kAccountCenterSetting + 1;
constexpr int kVibrationSetting = kSwitchRendererSetting + 1;
constexpr int kReduceMotionSetting = kVibrationSetting + 1;
constexpr int kLoftMusicVolumeSetting = kReduceMotionSetting + 1;
constexpr int kVoiceVolumeSetting = kLoftMusicVolumeSetting + 1;
constexpr int kLastSettingRow = kVoiceVolumeSetting;
struct SignInStage {
    std::string name;
    bool ok = false;
    bool pending = false;
    std::string detail;
};

inline constexpr int kPreviewRetrySeconds = 5 * 60;

struct SignInCheckState {
    bool running = false;
    std::vector<SignInStage> stages;
    bool canEnablePreview = false;
    int64_t previewRetryAt = 0;

    int previewRetrySeconds(int64_t now) const;
};

struct RegionNetStat {
    std::string name;
    int rttMs = -1;
    int jitterMs = -1;
};

struct NetworkTestState {
    bool running = false;
    std::string natStatus;
    std::vector<RegionNetStat> regions;
};

// The countries "Sign in as another country" offers (xcloud::loginCountryAddress).
constexpr const char* kLoginCountries[] = {"br", "jp", "kr", "pl", "us"};
// "br" -> "Brazil", in the UI's language ("" for an unknown code).
std::string loginCountryName(const std::string& country);

// ConsolesShown: "My consoles" opened (its list is refreshed). UpdateNow
// (with the settings, saved first when it came from Settings) / UpdateLater:
// the answer to the update pop-up, or Updates in Settings.
enum class Action {
    None, Play, SignOut, Retry, CancelLaunch, SettingsChanged, PrefsChanged, ConsolesShown, UpdateNow, UpdateLater,
    GameSettingsChanged,
    Report,  // "Report a problem" (Triangle on an error or in Settings): reportWhat is the error shown
    StoreCountry,  // store country changed: save and refresh the catalog
    LoginCountry,  // the sign-in country changed (settings): save them and sign in again
    OpenUrl,  // a link on screen to open in the browser (UiCaps::openUrl): `url`
    Quit,     // desktop: the user closed the app from the home screen
    ClaimFreeGame, // claim a free-to-play game license directly
    RefreshLibrary, // manual library refresh
    CheckSignIn,    // run sign-in diagnostic stages
    EnablePreview,  // save the local option and run the diagnostic again
    RunNetworkTest, // run regional RTT/jitter & NAT probe
    SyncTrophies,   // synchronize Xbox achievements to PlayStation trophies
    RemoveTrophies, // remove local PSBox trophy packages
    TestQueueAlert, // play test chime and vibration for queue-ready alert
    ResetSettings,  // restore settings to default
    CopyClipboard,  // copy pairing code to system clipboard
    SkipOnboarding,
    SignInXbox,
    SignOutXbox,
    SignInGfn,
    SignOutGfn,
    SaveGfnSettings,
    SavePsboxDisplayName,
    RefreshGfnLibrary,
    LinkGfnStore,
    CancelGfnStoreLink,
    SyncGfnStore,
    UnlinkGfnStore,
    OpenAccountCenter,
    CancelSignIn
};

// How "Your games" is sorted (R3).
enum class LibrarySort { Recent, AZ, Console, Count };

// A store price, as shown and as a number (for sorting and the filters).
struct PriceInfo {
    std::string now, was;  // formatted; `was` empty unless on sale
    double list = 0, msrp = 0;
};

struct UiEvent {
    Action action = Action::None;
    GameTile game;
    SettingsChoice settings;  // SettingsChanged
    app::GameProfile gameProfile;  // GameSettingsChanged
    bool hasGameProfile = false;
    // PrefsChanged: hidden games (product ids), favorites, wishlist, manually marked GFN owned games, and the "Your games" order.
    std::vector<std::string> hidden;
    std::vector<std::string> favorites;
    std::vector<std::string> wishlist;
    std::vector<std::string> gfnOwned;
    LibrarySort librarySort = LibrarySort::Recent;
    std::string reportWhat;  // Report: the error on screen (empty from Settings)
    std::string url;         // OpenUrl
    std::string clipboardText; // CopyClipboard
    std::string textInput;          // SavePsboxDisplayName
    std::string gfnRegion;          // SaveGfnSettings
    std::string gfnPreferredStore;  // SaveGfnSettings
    std::string gfnProvider;        // SaveGfnSettings
    std::string gfnPreviousProvider;  // SaveGfnSettings: provider prior to edit (for rollback on cancel)
    bool gfnProviderConfirmed = false;  // SaveGfnSettings: apply provider switch immediately
    std::string gfnStoreTarget;     // LinkGfnStore / SyncGfnStore / UnlinkGfnStore (lowercase slug)
};

struct AccountUiStatus {
    bool xboxConnected = false;
    bool xboxNeedsReauth = false;
    std::string xboxGamertag;
    std::string xboxXuid;
    std::string xboxSubscription;

    bool gfnConnected = false;
    bool gfnConnecting = false;
    bool gfnNeedsReauth = false;
    std::string gfnDisplayName;
    std::string gfnUserId;
    std::string gfnTier;
    int gfnMaxSessionSeconds = 3600;
    std::string gfnProviderName;
    std::vector<std::string> gfnLinkedStores;
    std::vector<provider::GfnLinkedStoreInfo> gfnLinkedStoreDetails;
    int gfnSyncedGamesTotal = 0;
    int gfnLinkableStoreCount = 7;
    provider::GfnStoreLinkStatus gfnStoreLink;

    std::string psboxDisplayName;
    std::string psboxUserId;
};

// "SOUTHCENTRALUS" -> "South Central US".
std::string prettyRegion(const std::string& name);

// Format playtime in seconds into a friendly string (e.g. "14 h 32 min", "45 min", "< 1 min").
std::string formatPlaytime(uint64_t seconds);

class GyroWheelDialog;

// The mouse cursor as straight-alpha RGBA, for a system cursor; the tip is at (hot, hot).
struct CursorImage {
    int w = 0, h = 0, hot = 0;
    std::vector<uint32_t> px;
};

class AppUi {
public:
    AppUi(const Fonts& fonts, ImageCache& images);
    ~AppUi();

    const Fonts& fonts() const { return fonts_; }

    // --- Model -------------------------------------------------------------
    void showSplash(const std::string& status);
    void showSignIn(const std::string& code, const std::string& url);
    void showSignInProvider(provider::ProviderKind provider, const std::string& code, const std::string& url);
    void showOnboarding();
    void showAccountCenter();
    // Diagnostic / test hook: bytes currently held by Onboarding background art/video/masks.
    size_t onboardingMemoryBytes() const;
    void setAccountStatus(const AccountUiStatus& status);
    void setGfnSettings(const std::string& region, const std::string& preferredStore,
                        const std::string& provider = {});
    std::vector<std::string> gfnRegions() const;
    void setGfnRegions(const std::vector<std::string>& regions);
    void setPendingAuthProvider(provider::ProviderKind provider);
    provider::ProviderKind pendingAuthProvider() const;
    bool canCancelSignInSplash() const;
    void setOnlineLoftEnabled(bool enabled);
    std::string effectiveLoftDisplayName() const;
    void setPsboxDisplayName(const std::string& name);
    bool wantsModalTextInput() const;
    UiEvent typeModalText(std::string_view utf8);
    void openOskDisplayName();
    // The signed-in account, top right; `gamerscore` (digits) under the name.
    void setProfile(const std::string& gamertag, const std::string& gamerpicUrl, const std::string& gamerscore = {},
                    const std::string& xuid = {});
    // The account's Game Pass plan under the name ("Ultimate", "Premium",
    // "Essential"...; "GamePass" for a member whose plan isn't known); empty
    // for none (nothing shown).
    void setSubscription(const std::string& plan);
    std::string subscription() const;
    // From the title list: a Game Pass member or not; only when the plan
    // itself isn't known ("GamePass" or nothing).
    void setMembership(bool member);
    // The free tier with ads: one session's length in seconds (0: not this account's way to play).
    void setFreeTierSession(int seconds);
    std::string gamertag() const;  // for keeping it out of reports
    std::vector<std::string> consoleNames() const;  // the same: the user's names for their consoles
    // "Report a problem": a QR code of `url` (the GitHub bug form, filled
    // in) over whatever is on screen, with `heading`; Circle closes it.
    void showReport(const std::string& url, const std::string& heading, const std::string& detail = {});
    bool reportOpen() const;
    // Replaces the rows, keeping the focus on the same game when possible.
    void setRows(std::vector<GameRow> rows);
    // "Your games": the account's games, then those to buy; `known` false
    // while the account's games load.
    void setOwned(std::vector<GameTile> owned, std::vector<GameTile> purchasable, bool known);
    // Coalesced update of rows, owned/purchasable, membership, search pools, and loading bar under a single lock and rebuild.
    std::vector<GameTile> catalogForTrophySync() const;
    void setCatalogState(std::vector<GameRow> rows, std::vector<GameTile> owned, std::vector<GameTile> purchasable,
                         bool ownedKnown, bool member, std::vector<GameTile> gpPool, std::vector<GameTile> libPool,
                         bool loadingActive = false, size_t loadingDone = 0, size_t loadingTotal = 0);
    // "My consoles"; `known` false while they load.
    void setConsoles(std::vector<ConsoleTile> consoles, bool known);
    // The lists' background refresh: shown as a bar in "Your games" and the
    // search; `total` 0 = running, no measure yet.
    void setLoading(bool active, size_t done, size_t total);
    bool loading() const;
    // What each tab's search looks through.
    void setSearchPools(std::vector<GameTile> gamePass, std::vector<GameTile> library);
    // Measured round trip to each region, ms (shown in Settings).
    void setRegionLatency(std::map<std::string, int> ms);
    // The account's cloud time: remaining and max in seconds (-1 unknown), or
    // `unlimited`. Purely informative; never blocks launch or gameplay.
    void setPlaytime(int64_t remainingSeconds, int64_t maxSeconds, bool unlimited = false);
    void setTrophySyncProgress(bool active, size_t done = 0, size_t total = 0,
                               const std::string& label = {});
    bool trophySyncing() const;
    // Store prices, formatted: productId -> {now, regular (empty unless on sale)}.
    void setPrices(const std::map<std::string, PriceInfo>& prices);
    // A new store market must recheck both prices and unavailable products.
    void resetStorePrices();
    // Saved preferences: hidden games, the "Your games" order, favorites, wishlist, and manually marked GFN owned games.
    void setPrefs(const std::vector<std::string>& hidden, LibrarySort sort, const std::vector<std::string>& favorites = {},
                  const std::vector<std::string>& wishlist = {}, const std::vector<std::string>& gfnOwned = {});
    void toggleGfnOwned(const GameTile& tile, UiEvent& ev);
    struct GfnPriceRequest {
        std::string productId;
        std::string name;
        std::string storePlatform;
        std::string storeUrl;
    };
    std::vector<GfnPriceRequest> gfnPricesWanted(size_t max);
    void setGfnStoreUrl(const std::string& productId, const std::string& storePlatform, const std::string& url);
    std::string gfnStoreUrl(const std::string& productId, const std::string& storePlatform = {}) const;
    // Asks for achievements of the open details page or active stream game; empty if not wanted
    std::string achievementsWanted(uint64_t nowMs);
    bool hasTitleAchievements(const std::string& xboxTitleId) const;
    std::string achievementIconRemoteUrl(const std::string& xboxTitleId, const std::string& achId) const;
    void setTitleAchievements(const std::string& xboxTitleId, const xcloud::TitleAchievements& ach);
    void setTitleAchievementsError(const std::string& xboxTitleId, const std::string& err);
    void fillAchievementsJson(json::Value& out, bool forceRefresh = false);
    std::string tileName(const std::string& productId) const;
    void toggleWishlist(const GameTile& tile, UiEvent& ev);
    // Games to buy on screen (or about to be) whose price hasn't been asked
    // for yet; with `background`, any other game to buy once those are done
    // (never while streaming). Marks them asked.
    std::vector<std::string> pricesWanted(size_t max, bool background = false);
    // Their request failed (offline...): asked for again later.
    void pricesFailed(const std::vector<std::string>& productIds);
    // Products the store answered about with no price of their own.
    void pricesNone(const std::vector<std::string>& productIds);
    // The game whose page is open, if its description or hero art hasn't
    // arrived; asked again every 5 s while missing (empty otherwise).
    std::string detailWanted(uint64_t nowMs);
    // Open GFN Details page whose cold description was stripped (at most once per opened title).
    std::string gfnDetailWanted();
    // Focused game on the Home screen whose hero art is missing; asked again
    // every 5 s while missing (empty otherwise).
    std::string heroWanted(uint64_t nowMs);
    // The open page's game (xCloud title id) whose queue estimate is due
    // (one a minute per game); empty when none.
    std::string queueWanted(uint64_t nowMs);
    // Its estimate in seconds (-1: unknown, not shown).
    void setQueueTime(const std::string& titleId, int seconds);
    // Fills in the open page when it shows `productId`, and keeps the details
    // for the next time that game's page opens.
    void setDetailInfo(const std::string& productId, const std::string& description, const std::string& publisher,
                       const std::vector<std::string>& categories, const std::string& heroUrl,
                       const std::string& ratingAge = {}, const std::string& ratingSystem = {},
                       const std::vector<std::string>& ratingDescriptors = {});
    // Opens a game's page (autoplay tests).
    void showDetails(const GameTile& tile);
    // Tests: the game's settings with the row of this id chosen; false when it isn't on screen.
    bool selectGameSettingsRow(int rowId);
    // The `index`-th game to buy, if loaded (autoplay tests).
    bool purchasableAt(size_t index, GameTile& out) const;
    // Any loaded game on the home screen or catalog.
    bool firstTile(GameTile& out) const;
    // The game with this xCloud title id on the home screen or in Your games.
    bool findTile(const std::string& titleId, GameTile& out) const;
    void showHome(const std::string& toast = {});
    void showToast(const std::string& toast);
    void markTileOwned(const std::string& productId, const std::string& titleId = {});
    void markUnclaimable(const std::string& productId);
    void showLaunching(const GameTile& game, const std::string& status);
    void setLaunchStatus(const std::string& status);
    void setLaunchQueueStatus(const std::string& status);
    bool isWaitingInLoft() const;
    bool beginQueuedLoftFade(uint64_t nowMs);
    bool loftEnabled() const;
    static constexpr uint64_t kQueuedLoftFadeMs = 240;
    void showStreaming();
    bool isLoftTvActive() const;
    void showError(const std::string& message, const std::string& url = {});
    std::string errorMessage() const;
    // A game that could not start but may on another try (a free game got
    // on the phone meanwhile): Cross plays it again, Circle opens its page.
    void showPlayError(const std::string& message, const GameTile& game, const std::string& url = {});
    bool isFreeAccount() const;
    bool isFreeAccountLocked() const;
    bool isEffectivePlayable(const GameTile& t) const;
    bool isEffectivePlayableLocked(const GameTile& t) const;
    bool storeUnavailableLocked(const GameTile& t) const;
    // The sign-in refused by xCloud: an error that also offers to sign in as
    // another country (Square), and Settings (Options).
    void showRegionRefused(const std::string& message);
    void setSettings(const SettingsChoice& choice);
    // A desktop's window went fullscreen or back another way (F11 / Alt+Enter):
    // the Display mode row shows it.
    void setFullscreen(bool on);
    SettingsChoice settings() const;  // what Settings holds now (the autoplay tests put it back)
    int settingsFocus() const;        // the Settings row focused (its id), for the autoplay tests' checks
    void setWebUrl(const std::string& url);
    std::string webUrl() const;
    void setSearchQuery(const std::string& query);
    std::string searchQuery() const;
    enum class Filter { Plan, Free, Cheapest, Console, Mode, Genre, Publisher, Language, MouseKeyboard, Wishlist, Provider, GfnStore, GfnOwned };
    void setSearchTab(Tab t);
    Tab searchTab() const;
    void setSearchState(const std::string* query, const Tab* tab,
                        const std::vector<std::pair<Filter, int>>* filters);
    int filterSelectedPublic(Filter f) const;
    bool filterOnPublic(Filter f) const;
    // Per-game settings
    void setPerGameSettings(const std::map<std::string, app::GameProfile>& perGame);
    // The general gyro aiming (set from the in-game menu): what a game
    // without its own profile starts its game settings with.
    void setGyroDefaults(int mode, int level);
    bool gameSettingsOpen() const { return gameSettingsOpen_; }
    void openGameSettings();
    void closeGameSettings();
    // Whether 1440p is offered (a stream delivered it); false hides it.
    void setAllow1440(bool on);
    // The confirm button in force (the hints show it); Settings may be
    // showing another choice not saved yet.
    void setCircleConfirms(bool on);
    // The confirm button in force now: Settings changes it as soon as it is
    // chosen there, before it is saved (the app makes the pad follow).
    bool circleConfirms() const;
    // The controllers in use (bottom left of the home screen).
    void setPads(const PadSlots& pads);
    // The colour of the game in focus (or being played), from its art, for
    // the DualSense light bar; false while there is none to show.
    bool accentColor(Color& out);
    // While Settings is open: the light bar being chosen there (the colour
    // picker's colour as it moves), so the pad shows it at once.
    bool settingsLightBar(int& mode, Color& colour) const;
    // The same for the trigger vibration (strength, frequency index, profile), and,
    // while its tester is open, how far each trigger is pressed: the app
    // makes them vibrate as a game asking that much would.
    bool settingsTriggerFeel(int& strength, int& hzIndex, int& resistance, bool& pulses, int& profile) const;
    bool settingsTriggerFeel(int& strength, int& hzIndex, int& resistance, bool& pulses) const {
        int prof = 0;
        return settingsTriggerFeel(strength, hzIndex, resistance, pulses, prof);
    }
    bool triggerTest(float& l2, float& r2) const;
    // Regions offered by the account's xCloud login; `defaultRegion` is the
    // one "Automatic" picks.
    void setRegions(std::vector<std::string> regions, const std::string& defaultRegion);
    // Updates: this version, and the newer one (empty: up to date);
    // `checking` while it is being asked (Settings shows it).
    void setUpdateState(const std::string& current, const std::string& available, bool checking, const std::string& notes = "");
    void setUpdateNotes(const std::string& notes);
    void setSignInCheckState(const SignInCheckState& state);
    SignInCheckState signInCheckState() const;
    void setNetworkTestState(const NetworkTestState& state);
    NetworkTestState networkTestState() const;
    // The pop-up offering the newer version, over the home screen.
    void offerUpdate(const std::string& notes = "");
    bool updateOffered() const;
    bool showingUpdateNotes() const;
    void showUpdateNotes(bool show);
    // The screen while it updates: `status` and, 0..1, how far (-1: a spinner).
    void showUpdating(const std::string& version);
    void setUpdateStatus(const std::string& status, float fraction);
    Screen screen() const;
    Tab tab() const;
    MasterTab masterTab() const;
    void setMasterTab(MasterTab mt);
    // Switches the home screen's tab (autoplay tests).
    void showTab(Tab t);
    void openLoft(const std::string& profilePath = "");
    void closeLoft();
    void releaseLoftCachesForStreaming();
    const char* loftDebugModeName() const;
    xc::loft::LoftScreen* loftScreen();
    std::string loftObjectActivity() const;
    bool isLoftExploreMode() const;
    bool isLoftInventoryMode() const;
    bool isLoftKartMode(bool drivingOnly = false) const;
    media::LoftAudioScene loftAudioScene();
    bool isLoftTcgMode(bool duelOnly = false) const;

    static bool isActiveUsageScreen(Screen s);
    int stepActiveUsage(uint64_t nowMs, bool hasFocus = true, bool suspended = false, uint64_t restThresholdMs = 5000);
    int recordActiveUsageMs(uint64_t elapsedMs, bool hasFocus = true, bool suspended = false);
    void resetActiveUsageAnchor();
    void flushActiveUsage();

    void setLoftProfilePath(const std::string& profilePath);
    void setPassiveGoldUtcDateForTesting(std::string utcDate);
    std::string loftProfilePath() const;
    int activeUsageTotalSeconds() const;
    using LoftWriter = std::function<json::Value(json::Value)>;
    void setOnlineLoftSnapshot(json::Value snapshot, LoftWriter writer = {});
    void setLoftPresenceNudge(std::function<void()> nudge);
    void notifyLoftSupportBrowserResult(bool opened);
    int activeUsageGold() const;
    // Autoplay tests: a tab's search with these filters (`mode` and
    // `language` as their lists' index, `genre` "" for all), optionally with
    // `openList` (0 mode, 1 genre, 2 language) open; and the first results.
    void showFilteredSearch(Tab tab, bool cheapest, int mode, const std::string& genre, int language, int openList = -1);
    // The search keyboard's focus (row, column), for the tests.
    std::pair<int, int> searchKeyFocus() const;
    int searchResultFocus() const;
    bool isSearchOnKeys() const;
    std::vector<std::pair<std::string, PriceInfo>> searchResults(size_t max) const;
    void chooseFilter(Filter f, int index);
    std::vector<Filter> filterRow(int row) const;
    bool isAcquired(const GameTile& t) const;
    bool isFreeGame(const GameTile& t) const;
    const GameTile& detailTile() const { return detail_; }
    const std::vector<GameTile>& allOwned() const { return allOwned_; }
    // Autoplay tests: where the focus is ("Game Pass row 2 card 6", ...).
    std::string focusDescription() const;
    void invalidate();
    // The capabilities in force (UiCaps); the focus leaves a row that goes
    // away. Any thread.
    void setCaps(const UiCaps& caps);
    void setCompact43(bool on);
    bool isCompact43() const { return compact43_; }
    bool isFullFrameMinigame() const;
    void fillMinigameJson(json::Value& out) const;
    void fillCompanionJson(json::Value& out) const;
    void deduplicatedPlaytimeStats(const std::map<std::string, uint64_t>& titlePlaytime,
                                   uint64_t& outTotalSeconds, size_t& outPlayedGames) const;
    bool handleMinigameAction(const json::Value& body);
    bool renderTcgCardPng(const std::string& cardId, bool foil, bool fullArt,
                          int atk, int hp, int maxHp, std::string& outPng) const;
    void setDualScreen(bool on);
    bool wantsSecondaryScreen() const;
    bool needsSecondaryRedraw(uint64_t nowMs) const;
    void renderSecondary(ui::Canvas& canvas, uint64_t nowMs);
    UiEvent onSecondaryTouch(const app::shell::TouchEvent& ev);
    UiCaps caps() const;

    // --- UI thread -----------------------------------------------------------
    UiEvent handle(const NavInput& in);
    UiEvent onMouseMove(float x, float y);
    UiEvent onMouseDown(float x, float y, int button);
    UiEvent onMouseUp(float x, float y, int button);
    UiEvent onMouseWheel(float dx, float dy);
    UiEvent onTouch(const app::shell::TouchEvent& ev);
    float mouseCursorX() const { return mouseCursorX_; }
    float mouseCursorY() const { return mouseCursorY_; }
    bool mouseCursorVisible() const { return mouseCursorVisible_; }
    void setMouseCursor(float x, float y, bool visible = true);
    // pixelsPerUnit: image pixels for one unit of the 1920x1080 picture.
    CursorImage cursorImage(float pixelsPerUnit);
    int textSizeChoice() { std::lock_guard<std::mutex> lock(mutex_); return settings_.uiScale; }
    void setHardwareCursor(bool on) { std::lock_guard<std::mutex> lock(mutex_); hardwareCursor_ = on; }
    // The keyboard keys' screen waits for a key: the main loop gives it the
    // next key or mouse button pressed (input::kMouseLeft..) instead of
    // moving through the screens with it.
    bool capturingKey() const;
    void captureKey(uint8_t code);
    // The home search's keys have the focus: a physical keyboard types into
    // the query (the desktop), its letters then don't move through the screens.
    bool wantsTextInput() const;
    // Text typed on that keyboard (UTF-8): added to the query; "\b" deletes
    // the last character, "\n" goes to the results (as Right past the keys).
    void typeText(std::string_view utf8);
    bool needsRedraw(uint64_t nowMs) const;
    uint32_t targetFrameIntervalMs() const;
    void render(Canvas& c, uint64_t nowMs);

private:
    UiEvent handlePointerDown(float x, float y, int button, bool showCursor);
    struct Anim {
        float value = 0, target = 0;
        bool step(float dt);  // true while moving
    };

    const GameTile* focusedTile() const;
    void retarget();
    void moveHomeRowLocked(int nextRow);
    void drawBackground(Canvas& c);
    // The game's backdrop; false (and nothing drawn) until its image is
    // there: never another game's art in the meantime.
    bool drawHero(Canvas& c, uint64_t nowMs, const std::string& url, bool details);
    void drawTopBar(Canvas& c);
    void drawLogo(Canvas& c, float cx, float cy, float r);
    void drawPsboxLogo(Canvas& c, float cx, float cy, float r);
    void drawGfnLogo(Canvas& c, float cx, float cy, float r);
    int drawProviderPill(Canvas& c, int x, int y, const GameTile& t, int height = 30, int alpha = 255);
    void drawGamerscoreBadge(Canvas& c, float cx, float cy, float r);
    void drawCloudTime(Canvas& c, int x, int y);
    using Hint = std::pair<int, const char*>;
    void drawHints(Canvas& c, const std::vector<Hint>& hints);
    void drawSpinner(Canvas& c, float cx, float cy, float r, uint64_t nowMs);
    void drawToast(Canvas& c, uint64_t nowMs);
    void showToastLocked(const std::string& toast);
    void drawPads(Canvas& c);
    void drawSplash(Canvas& c, uint64_t nowMs);
    void drawSignIn(Canvas& c, uint64_t nowMs);
    void drawOnboarding(Canvas& c, uint64_t nowMs);
    void drawAccountCenter(Canvas& c, uint64_t nowMs);
    void drawOskModal(Canvas& c, uint64_t nowMs);
    void handleOnboarding(const NavInput& in, UiEvent& ev);
    void handleAccountCenter(const NavInput& in, UiEvent& ev);
    void handleOskModal(const NavInput& in, UiEvent& ev);
    std::vector<int> visibleAccountCenterRowsLocked() const;
    std::vector<int> accountCenterLeftRowsLocked() const;
    std::vector<int> accountCenterRightRowsLocked() const;
    void releaseOnboardingResourcesLocked();
    void ensureKbmIconLoaded() const;
    bool xboxConnectedForUiLocked() const { return !accountStatusInitialized_ || accountStatus_.xboxConnected; }
    bool matchesMasterTabLocked(const GameTile& t) const;
    bool isActiveMasterDisconnectedLocked() const;
    bool isActiveMasterConnectingLocked() const;
    void ensureLaunchingAvatarLoaded() const;
    void cycleDetailStoreVariantLocked(int delta);
    std::string effectiveLoftDisplayNameLocked() const;
    std::string providerStatusPillLocked() const;
    bool wantsOskTextInputLocked() const;
    void typeOskTextLocked(std::string_view utf8, UiEvent* outEv = nullptr);
    void commitOskModalLocked(UiEvent* outEv);
    void drawHome(Canvas& c, uint64_t nowMs);
    void drawTabs(Canvas& c);
    void drawHomeSupportCta(Canvas& c);
    int drawStoreBadge(Canvas& c, int rightOrLeftX, int y, int h, const std::string& storePlatform, bool alignLeft = false, int alpha = 255);
    void drawGfnStoresModal(Canvas& c, uint64_t nowMs);
    void closeGfnStoresModalLocked(UiEvent& ev);
    void drawConsoles(Canvas& c, uint64_t nowMs);
    void drawLibrary(Canvas& c, uint64_t nowMs);
    void drawSearch(Canvas& c, uint64_t nowMs);
    void drawCard(Canvas& c, const GameTile& t, int x, int y, bool focused, bool gamePassBadge);
    // A grid of cards with names below; `focus` < 0: none highlighted.
    void drawGrid(Canvas& c, const std::vector<GameTile>& tiles, int x0, int y0, int cols, float scroll, int focus,
                  int clipTop);
    // "Your games" as one grid of two sections: the tile index of `focus`,
    // its row, and each section's first row and header position.
    struct LibraryLayout {
        int cols = 6;
        std::vector<int> rowOf, colOf;  // per tile index (owned, then purchasable)
        std::vector<int> rowY;          // per row, y relative to the grid top
        std::vector<int> rowFirst;      // first tile index of each row
        int headerY[3] = {0, 0, 0};     // section headers, relative (0: yours, 1: to buy, 2: hidden)
    };
    const LibraryLayout& libraryLayout() const;
    const GameTile* libraryTile(int index) const;
    // Applies hiding and sorting to the received lists (caller holds mutex_).
    // `keepPosition`: the cursor stays where it is on screen (same section
    // and place, same row and column) instead of following its game.
    struct KeptRow {
        std::string productId;
        Anim scroll;
    };
    struct CursorSnapshot {
        std::string focusedLibProductId;
        int oldSection = 0;
        int oldOffset = 0;
        bool hadRows = false;
        std::map<std::string, KeptRow> keptRows;
        std::string oldRowTitle;
        int oldFocusRow = 0;
        int oldCol = 0;
        bool hadFreeThisWeek = false;
        std::string searchProductId;
        std::string searchTitleId;
    };
    CursorSnapshot captureCursorSnapshotLocked() const;
    void rebuild(bool keepPosition = false, bool resetRowFocus = false);
    void rebuildLocked(bool keepPosition, CursorSnapshot snap);
    bool isFreeGameLocked(const GameTile& t) const;
    bool isGfnUnownedLocked(const GameTile& t) const;
    void setRowsLocked(std::vector<GameRow> rows, const CursorSnapshot* snap = nullptr);
    // Hides / shows a game; fills `ev` so the app saves it.
    void toggleHidden(const GameTile& tile, UiEvent& ev);
    // Toggles favourite status of a game; fills `ev` so the app saves it.
    void toggleFavorite(const GameTile& tile, UiEvent& ev);
    void prefsEvent(UiEvent& ev) const;
    // The filter buttons of the current tab's search.
    // The search's filters, in two rows: Free, Lowest price (in "Your games"
    // only) and Console; then Mode, Genre, Publisher and Language. The lists open a
    bool isList(Filter f) const { return f != Filter::Free && f != Filter::Cheapest && f != Filter::MouseKeyboard && f != Filter::Wishlist && f != Filter::GfnOwned; }
    std::string filterText(Filter f) const;  // the chip's label: its choice when one is made
    bool filterOn(Filter f) const;
    std::vector<std::string> filterOptions(Filter f) const;
    int filterSelected(Filter f) const;
    void applyFilterLocked(Filter f, int index);
    void chooseFilterLocked(Filter f, int index);
    void pressFilter(Filter f);
    std::vector<std::string> poolGenres() const;  // the genres of the tab's games, most common first
    bool anyFilter() const;
    void handleHome(const NavInput& in, UiEvent& ev, std::function<void()>& outNudge);
    void handleSearchKeys(const NavInput& in);
    // The x of the middle of each item on a row of the search keyboard
    // (letters, wide keys, the two rows of filters), as drawn: up / down
    // go to the nearest one on screen.
    std::vector<int> keyCenters(int row) const;
    void runSearch(bool keepPosition = false, const std::string* focusedPidOverride = nullptr,
                   const std::string* focusedTidOverride = nullptr);
    void syncHeroToRowsLocked(const std::string& productId, const std::string& titleId, const std::string& heroUrl,
                             const std::string& description = "", const std::string& publisher = "",
                             const std::vector<std::string>& categories = {});
    void openDetails(const GameTile& tile);
    void openShowAllCategoryLocked(const GameTile& tile);
    void rebuildOwnedIndexLocked();
    void refreshDetail();
    void drawDetails(Canvas& c, uint64_t nowMs);
    void drawLaunching(Canvas& c, uint64_t nowMs, bool forTvPreview = false);
    void drawError(Canvas& c);
    void drawSettings(Canvas& c);
    void drawUpdatePrompt(Canvas& c);
    void drawUpdateNotesModal(Canvas& c);
    void formatUpdateNotes();
    void drawQuitPrompt(Canvas& c);
    void drawReport(Canvas& c);
    void drawCountryPicker(Canvas& c);
    // The light bar's colour picker (Settings > Light bar > Custom colour).
    void openColourPicker(int previousMode);
    void handleColourPicker(const NavInput& in);
    Color pickerColour() const;
    void drawColourPicker(Canvas& c);
    // The testers that Dead zone and Trigger vibration open in Settings.
    enum class Tester { None, Sticks, Triggers, Keys, Pad, Touchpad, SignInCheck, NetworkTest, Donation, GyroCal, Gyro };
    void openTester(Tester t);
    void handleTester(const NavInput& in);
    void drawStickTester(Canvas& c);
    void drawTriggerTester(Canvas& c);
    void handleKeysTester(const NavInput& in);
    void drawKeysTester(Canvas& c);
    // The controller buttons' screen (Tester::Pad), on Settings' map or
    // (game settings open) the game's.
    void openPadTester();
    void handlePadTester(const NavInput& in);
    void drawPadTester(Canvas& c);
    void openTouchpadTester();
    void handleTouchpadTester(const NavInput& in);
    void drawTouchpadTester(Canvas& c);
    void drawSignInCheck(Canvas& c, uint64_t nowMs);
    void requestSignInCheck(UiEvent& ev, bool fromDialog);
    void drawNetworkTest(Canvas& c, uint64_t nowMs);
    UiEvent takeLoftSupportEvent(std::unique_lock<std::mutex>& lock);
    void drawDonationModal(Canvas& c);
    void drawTrophyDisclaimerModal(Canvas& c);
    void drawRemoveTrophiesConfirmModal(Canvas& c);
    void drawGfnUnownedConfirmModal(Canvas& c);
    void openAchievements();
    void drawAchievementsModal(Canvas& c, uint64_t nowMs);
    // A modal panel over Settings with its title; returns its rectangle.
    Rect drawModal(Canvas& c, int w, int h, const std::string& title, int yOffset = -30);
    void drawUpdating(Canvas& c, uint64_t nowMs);
    bool changeSetting(int delta);
    // Settings drop-downs: the choices of a row, the chosen one, choosing.
    std::vector<std::string> settingOptions(int row) const;
    int settingSelected(int row) const;
    void clampSettingsDropdown(int optionCount);
    void applySetting(int row, int index);
    void drawCentered(Canvas& c, const Font& f, const std::string& text, int y, int px, Color color);
    // The sign-in country's "off" choice, worded for the platform (caller holds mutex_).
    const char* loginCountryOffText() const;
    // The trigger tester's rows: intensity and frequency, then resistance,
    // style, and feel profile with adaptive triggers.
    int triggerTesterRows() const { return caps_.adaptiveTriggers ? 5 : 2; }

    const Fonts& fonts_;
    ImageCache& images_;

    mutable std::mutex mutex_;
    UiCaps caps_;
    uint64_t toastsDrawn_ = 0;  // platform::toasts()'s version last drawn
    std::atomic<Screen> screen_{Screen::Splash};
    bool dirty_ = true;
    std::string status_;
    std::string code_, codeUrl_;
    provider::ProviderKind signInProvider_ = provider::ProviderKind::XboxCloud;
    bool pendingSignInSplash_ = false;
    AccountUiStatus accountStatus_;
    bool accountStatusInitialized_ = false;
    std::string gfnRegion_, gfnPreferredStore_, gfnProvider_;
    std::vector<std::string> gfnZones_{""}; // Auto, followed by the partner's regions
    int onboardingFocus_ = 0;
    float onboardingAnimT_ = 0.0f;
    uint64_t onboardingAnimLastMs_ = 0;
    mutable float onboardingSplitTopX_ = 1229.0f;
    mutable float onboardingSplitBotX_ = 1075.0f;
    mutable OnboardingAnimator onboardingBg_;
    mutable bool kbmIconLoaded_ = false;
    mutable Image kbmIconBadge_, kbmIconDetail_;
    int accountCenterFocus_ = 0;
    int accountCenterDisconnectConfirmRow_ = 0;
    std::string lastHiddenProductId_;
    uint64_t lastHiddenUntilMs_ = 0;
    bool accountCenterEditing_ = false;
    std::string accountCenterProviderBeforeEdit_;
    std::string accountCenterProviderBaseline_;
    bool accountCenterProviderPendingConfirm_ = false;
    bool gfnSearchSharedInGamePassPool_ = false;
    std::string gfnDetailHydratedId_;
    bool gfnStoresModalOpen_ = false;
    int gfnStoresModalFocus_ = 0;
    int gfnStoresModalCol_ = 0;
    int gfnStoresChallengeFocus_ = 0;
    std::string gfnStoresUnlinkConfirmStore_;
    uint64_t signInBrowserFeedbackUntilMs_ = 0;
    uint64_t gfnLastAutoRefreshMs_ = 0;
    Screen accountCenterReturnScreen_ = Screen::Home;
    bool signInCheckFromAccountCenter_ = false;
    float accountCenterScrollY_ = 0.0f;
    void ensureAccountCenterFocusVisibleLocked();
    float accountCenterMaxScrollLocked() const;
    enum class OskMode { None, DisplayName };
    OskMode oskMode_ = OskMode::None;
    std::string oskBuffer_;
    int oskKeyRow_ = 0, oskKeyCol_ = 0;
    bool oskShift_ = false;
    int emptyHomeFocus_ = 0;
    mutable std::vector<Rect> onboardingRects_;
    mutable std::vector<std::pair<int, Rect>> accountCenterRects_;
    mutable std::vector<std::pair<int, Rect>> gfnStoresModalRects_;
    mutable std::vector<std::pair<int, Rect>> gfnStoresLinkRects_;
    mutable std::vector<std::pair<int, Rect>> gfnStoresToggleRects_;
    mutable std::vector<std::pair<int, Rect>> gfnStoresSyncRects_;
    mutable std::vector<std::pair<int, Rect>> gfnStoresUnlinkRects_;
    mutable Rect gfnStoresModalBoxRect_{};
    mutable Rect gfnStoresRefreshAllRect_{};
    mutable Rect gfnStoresChallengeOpenRect_{};
    mutable Rect gfnStoresChallengeCancelRect_{};
    mutable Rect signInBrowserBtn_{}, signInCodeRect_{}, emptyHomeCenterBtn_{}, emptyHomeLoftBtn_{}, accountCenterBackBtn_{};
    mutable Rect masterTabRects_[3]{}, subTabRects_[3]{}, masterConnectBtn_{};
    mutable Rect detailStoreRect_{}, detailFavRect_{}, detailSettingsRect_{};
    mutable Rect launchingLoftRect_{};
    mutable Image launchingAvatarImg_;
    mutable bool launchingAvatarReady_ = false;
    mutable std::string launchingSofaId_ = "sofa_leather";
    mutable Color launchingSofaPrimary_ = 0;
    mutable Color launchingSofaSecondary_ = 0;
    mutable Rect oskCharRects_[4][10]{};
    mutable Rect oskActionRects_[6]{};
    std::string loftXuid_;
    void resetLoftUsageLocked();
    std::string gamertag_, gamerpicUrl_, gamerscore_, subscription_;
    int64_t playtimeRemaining_ = -1, playtimeMax_ = -1;
    bool playtimeUnlimited_ = false;
    int freeTierSessionSeconds_ = 0;  // setFreeTierSession(): the free tier's session length
    std::vector<GameRow> rows_;
    int focusRow_ = 0;
    std::vector<int> focusCol_;
    std::vector<Anim> rowScroll_;
    Anim rowY_;
    MasterTab masterTab_ = MasterTab::Xbox;
    bool masterTabUserPicked_ = false;
    Tab tab_ = Tab::GamePass;
    std::vector<ConsoleTile> consoles_;
    bool allow1440_ = false;
    bool consolesKnown_ = false;
    int consoleFocus_ = 0;
    mutable std::string heroLookupMissKey_;
    mutable uint64_t heroLookupMissEpoch_ = 0;
    uint64_t heroLookupEpoch_ = 1;
    std::vector<GameTile> owned_, purchasable_, hiddenTiles_;  // as shown
    // As received, before hiding and sorting (rebuild() derives the above).
    std::vector<GameRow> allRows_;
    std::vector<GameTile> allOwned_, allPurchasable_;
    std::set<std::string> hidden_, favorites_;
    std::unordered_set<std::string> ownedProductKeys_, ownedTitleKeys_;
    bool loading_ = false;
    size_t loadingDone_ = 0, loadingTotal_ = 0;
    void drawLoadingBar(Canvas& c, int x, int y, int w, uint64_t nowMs);
    void drawProgressBar(Canvas& c, int x, int y, int w, uint64_t nowMs,
                         const std::string& label, size_t done, size_t total);
    std::string libraryProgressLabel() const;
    void drawLoftBackgroundProgress(Canvas& c, uint64_t nowMs);
    LibrarySort librarySort_ = LibrarySort::Recent;
    // Search filters (the row of buttons under the keys).
    bool filterFree_ = false, filterCheapest_ = false, filterMouseKeyboard_ = false, filterWishlist_ = false, filterGfnOwned_ = false;
    int filterPlan_ = 0;      // 0 My plan, 1 Ultimate, 2 Premium, 3 Essential, 4 All plans
    int filterConsole_ = 0;   // 0 all, 1 Series X|S, 2 Xbox One, 3 Xbox 360
    int filterMode_ = 0;      // 0 all, 1–4 Xbox play modes, 5 confirmed Loft multiplayer
    std::string filterGenre_;  // empty: all
    int filterLanguage_ = 0;  // 0 any, 1 subtitles (or menus) in the app's language, 2 audio
    int filterPublisher_ = 0; // 0 all, 1 Xbox/Bethesda, 2 EA, 3 Ubisoft, etc.
    int filterProvider_ = 0;  // 0 all, 1 Xbox Cloud, 2 GeForce NOW
    int filterGfnStore_ = 0;  // 0 all, 1 Steam, 2 Epic, 3 Ubisoft, 4 Xbox, 5 EA, 6 GOG, 7 Battle.net, 8 Gaijin
    // The filter whose drop-down is open (-1: none), its focus and first row.
    int filterList_ = -1, filterListIndex_ = 0, filterListTop_ = 0;
    bool ownedKnown_ = false;
    int gridFocus_ = 0;
    Anim gridScroll_;
    mutable LibraryLayout cachedLibLayout_;
    mutable bool libLayoutValid_ = false;
    bool searching_ = false;  // the search of `tab_` is open
    std::string browseCategoryKey_;
    std::string browseCategoryTitle_;
    std::vector<GameTile> gamePassPool_, libraryPool_, results_;
    std::string query_;
    bool searchOnKeys_ = true;
    int keyRow_ = 0, keyCol_ = 0;
    int resultFocus_ = 0;
    Anim resultScroll_;
    GameTile detail_;  // the game the details page shows
    GameTile launching_;
    uint64_t launchingStartMs_ = 0;
    size_t launchingSeed_ = 0;
    std::string error_;
    std::string errorUrl_;
    GameTile errorGame_;  // showPlayError()'s game; empty for other errors
    SettingsChoice settings_;
    bool displayModeChanged_ = false;  // the Display mode row changed: handle() sends the settings
    bool circleConfirms_ = false;
    bool activeGameMouseSupported_ = false;
    PadSlots pads_{};
    std::map<std::string, Color> accents_;  // tile art url -> its colour
    std::vector<std::string> regions_;
    std::string defaultRegion_;
    std::map<std::string, int> regionMs_;
    std::map<std::string, PriceInfo> prices_;
    std::set<std::string> pricesAsked_;
    std::set<std::string> pricesNone_;  // confirmed unavailable in the active store market
    std::set<std::string> unclaimable_;
    std::string detailAskedFor_;
    uint64_t detailAskedAt_ = 0;
    std::string heroAskedFor_;
    uint64_t heroAskedAt_ = 0;
    std::string queueAskedFor_, queueTitle_;
    uint64_t queueAskedAt_ = 0;
    int queueSeconds_ = -1;  // for queueTitle_
    struct DetailInfo {
        std::string description, publisher, heroUrl;
        std::vector<std::string> categories;
        std::string ratingAge, ratingSystem;
        std::vector<std::string> ratingDescriptors;
    };
    std::map<std::string, DetailInfo> detailInfo_;  // fetched on demand, by product id
    std::string updateCurrent_, updateAvailable_, updateNotes_;
    bool updateChecking_ = false;
    SignInCheckState signInCheck_;
    NetworkTestState networkTest_;
    bool reportOpen_ = false;  // the report's QR code is up
    bool regionRefused_ = false;  // the error is showRegionRefused()'s
    bool countryPickerOpen_ = false;
    int countryIndex_ = 0;  // 0 off, then kLoginCountries
    bool settingsFromError_ = false;  // Circle goes back to the error
    std::string settingsCountry_;  // the sign-in country when Settings opened
    std::string reportUrl_, reportHeading_, reportDetail_;
    bool updatePrompt_ = false;  // the pop-up is up (on the home screen)
    bool showingUpdateNotes_ = false;
    int updateNotesScroll_ = 0;
    int updateNotesMaxScroll_ = 0;
    std::string updateNotesLang_;
    struct FormattedNoteLine {
        std::string text;
        bool isHeader = false;
        bool isSubHeader = false;
        bool isBullet = false;
        bool isBulletContinuation = false;
    };
    std::vector<FormattedNoteLine> updateNotesLines_;
    bool quitPrompt_ = false;    // desktop: "Close PSBox?" is up (Circle / Esc on the home screen)
    int promptFocus_ = 0;        // 0 Update now, 1 Whats new, 2 Not now
    std::string updatingTo_, updateStatus_;
    float updateFraction_ = -1;
    Tester tester_ = Tester::None;
    std::unique_ptr<GyroWheelDialog> gyroDialog_;
    SettingsChoice testerBackup_;  // what Circle puts back
    int testerRow_ = 0;            // the trigger tester's row: intensity, frequency, resistance, style
    // The keyboard keys' screen: the row (kKeysPerColumn: restore defaults),
    // the key across both columns (0, 1 the left column's two, 2, 3 the
    // right's), waiting for a key since (ms; 0 not), a key refused and until when.
    int keysRow_ = 0, keysCol_ = 0;
    uint64_t captureSince_ = 0;
    uint8_t keyRefused_ = 0;
    uint64_t keyRefusedUntil_ = 0;
    // The controller buttons' screen: the copy being edited (Settings or the
    // game's profile only get it on a valid way out), the row (0..7 each
    // column, 8 the Reset / Discard buttons) and column, and waiting for a
    // press since (ms; 0 not).
    input::PadMap padWork_ = input::defaultPadMap();
    int padRow_ = 0, padCol_ = 0;
    uint64_t padCaptureSince_ = 0;
    input::TouchpadShortcuts touchpadWork_ = input::defaultTouchpadShortcuts();
    int padTesterTab_ = 0; // 0 = Buttons, 1 = Touchpad
    int touchpadRow_ = 0;
    bool touchpadDropdownOpen_ = false;
    int touchpadDropdownIndex_ = 0, touchpadDropdownTop_ = 0;
    int testerStick_ = 0;          // the stick tester: the one being adjusted (L1 / R1)
    float testSticks_[4] = {0, 0, 0, 0}, testL2_ = 0, testR2_ = 0;
    bool pickerOpen_ = false;
    float pickU_ = 0, pickV_ = 0;  // on the wheel: angle = hue, distance = saturation
    float pickValue_ = 1;          // brightness
    int pickerPrevMode_ = 0;       // what Circle goes back to
    uint64_t pickerLastMs_ = 0;
    std::vector<uint32_t> wheel_;  // the wheel's pixels at wheelValue_
    float wheelValue_ = -1;
    int settingsRow_ = 0;
    float settingsScrollY_ = 0.0f;
    bool dropdownOpen_ = false;  // the list of the focused settings row
    int dropdownIndex_ = 0, dropdownTop_ = 0;
    uint64_t signOutHoldStart_ = 0;  // TOUCHPAD hold in progress
    bool signOutLatched_ = false;    // fired; wait for release
    uint64_t resetSettingsHoldStart_ = 0; // Cross hold in progress for ResetSettings
    bool trophyDisclaimerOpen_ = false;
    int trophyDisclaimerFocus_ = 0; // 0 = Estou ciente, 1 = Cancelar
    bool removeTrophiesConfirmOpen_ = false;
    int removeTrophiesFocus_ = 1;   // 0 = Remover, 1 = Cancelar
    bool trophySyncing_ = false;
    size_t trophySyncDone_ = 0, trophySyncTotal_ = 0;
    std::string trophySyncLabel_;
    void drawSignOutHold(Canvas& c, uint64_t nowMs);
    std::string toast_;
    uint64_t toastUntil_ = 0;
    static constexpr uint64_t kSearchCaretBlinkMs = 530;
    bool searchCaretVisible_ = false;
    std::string heroUrl_, prevHeroUrl_;
    uint64_t heroSince_ = 0;    // when heroUrl_ became the wanted one
    uint64_t heroShownAt_ = 0;  // when its image first drew (0: not yet)
    uint64_t lastRender_ = 0;
    uint64_t lastLoftTvFrame_ = 0;
    bool animating_ = false;
    std::map<std::string, app::GameProfile> perGameSettings_;
    bool gameSettingsOpen_ = false;
    int gameSettingsRow_ = 0;
    app::GameProfile activeGameProfile_;
    int gyroMode_ = 0, gyroLevel_ = 5;  // setGyroDefaults
    bool activeGameHasCustom_ = false;
    void handleGameSettings(const NavInput& in, UiEvent& ev);
    void drawGameSettings(Canvas& c);
    std::set<std::string> wishlist_;
    std::set<std::string> gfnOwned_;
    std::map<std::string, std::string> gfnStoreUrls_;
    Rect detailOwnRect_{};
    std::map<std::string, xcloud::TitleAchievements> achievements_;
    std::map<std::string, std::string> achievementErrors_;
    std::string achievementsAskedFor_;
    uint64_t achievementsAskedAt_ = 0;
    bool achRefreshRequested_ = false;
    bool achievementsOpen_ = false;
    int achScroll_ = 0;
    std::string resolveActiveXboxTitleIdLocked();
    int detailButtonFocus_ = 0;  // 0 = Play / Claim, 1 = Achievements
    Rect playRect_{}, achRect_{}, claimRect_{};
    bool gfnUnownedConfirmOpen_ = false;
    int gfnUnownedConfirmFocus_ = 1;  // 0 = Launch anyway, 1 = Cancel (safe default)
    mutable Rect gfnUnownedConfirmPanelRect_{};
    mutable Rect gfnUnownedConfirmBtnRects_[2]{};
    std::string webUrl_;
    float mouseCursorX_ = 960.0f;
    float mouseCursorY_ = 540.0f;
    bool mouseCursorVisible_ = false;
    bool hardwareCursor_ = false;
    uint64_t mouseCursorVisibleUntil_ = 0;
    float loftWheelAccumY_ = 0.0f;
    uint64_t loftLastWheelMs_ = 0;
    uint64_t loftLastWheelStepMs_ = 0;
    void drawMouseCursor(Canvas& c, float cursorX, float cursorY);

    struct TouchTracker {
        bool active = false;
        uint64_t fingerId = 0;
        float startX = 0.0f, startY = 0.0f;
        float lastX = 0.0f, lastY = 0.0f;
        uint64_t startTimeMs = 0;
        uint64_t lastTimeMs = 0;
        bool isDragging = false;
        float velocityY = 0.0f;
        float velocityX = 0.0f;
    };
    TouchTracker touchTracker_;

    bool onlineLoft_ = false;
    json::Value loftSnapshot_;
    LoftWriter loftWriter_;
    std::function<void()> loftPresenceNudge_;
    void bindLoftWriterLocked();
    std::unique_ptr<xc::loft::LoftScreen> loft_;
    std::string loftProfilePathOverride_;
    uint64_t activeLastTickMs_ = 0;
    uint64_t activeAccumMs_ = 0;
    uint64_t goldEligibleAccumMs_ = 0;
    int pendingActiveSeconds_ = 0;
    int pendingGoldEligibleSeconds_ = 0;
    std::string pendingActivityLabel_;
    int activeBasePlaySeconds_ = 0;
    int activeBaseGoldRemainder_ = 0;
    std::string activeBasePassiveDate_;
    int activeBasePassiveToday_ = 0;
    std::string passiveUtcDateOverride_;
    bool activeProfileBaseLoaded_ = false;

    void syncActiveBaseFromWalletLocked(const xc::loft::LoftWallet& wallet);
    std::string resolvedLoftProfilePathLocked() const;
    int activeUsageSecondsCachedLocked() const;
    struct PlaytimeEntry {
        std::string name;
        uint64_t seconds = 0;
    };
    void computePlaytimeSummaryLocked(const std::map<std::string, uint64_t>& titlePlaytime,
                                      uint64_t& outTotalSeconds, size_t& outPlayedGames,
                                      std::vector<PlaytimeEntry>* outTopPlayed) const;
    std::string activeUsageLabelLocked() const;
    int recordActiveUsageMsLocked(uint64_t elapsedMs);
    void flushActiveUsageLocked();
    void openLoftLocked(const std::string& profilePath, std::function<void()>& outNudge);
    void setLoftEnabledLocked(bool enabled);
    bool canEnterQueueLoft() const;
    void enterQueueLoftLocked(std::function<void()>& outNudge);
    bool launchQueued_ = false;
    bool loftDuringLaunch_ = false;
    bool loftTvActive_ = false;
    bool compact43_ = false;
    bool dualScreen_ = false;
    uint64_t queuedLoftFadeStart_ = 0;
    void leaveLoftIfOpenLocked();
    bool returnFromLoftTvLocked();
    void closeLoftLocked();
    void finishLoftInputLocked();
    void openSupportFromHomeLocked(std::function<void()>& outNudge);
    UiEvent handleLocked(const NavInput& in, std::unique_lock<std::mutex>& lock, std::function<void()>& outNudge);
    mutable std::vector<std::pair<int, Rect>> hintRects_;
    mutable Rect homeSupportRect_{};
    mutable Rect settingsGearRect_{};
};
}  // namespace xc::ui

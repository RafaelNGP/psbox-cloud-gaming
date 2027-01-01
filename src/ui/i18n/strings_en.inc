// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP
constexpr Column kEnglish = {
    "PSBox Cloud Gaming",                             // AppName
    "PSBOX CLOUD GAMING",                             // CloudGaming
    "Signing in...",                                  // SigningIn
    "Getting a sign-in code...",                      // RequestingCode
    "Loading your games...",                          // LoadingGames
    "Sign in to play",                                // SignInTitle
    "On your phone or computer, go to",               // SignInStep1
    "and enter this code",                            // SignInStep2
    "Scan to open the page, then enter the code",     // SignInScan
    "Waiting for you to sign in...",                  // SignInWaiting
    "Jump back in",                                   // JumpBackIn
    "Play",                                           // Play
    "Back",                                           // Back
    "Select",                                         // Select
    "Sign out",                                       // SignOut
    "Cancel",                                         // Cancel
    "Try again",                                      // TryAgain
    "Getting your game ready",                        // GettingReady
    "You're in the queue. Estimated wait: %s",        // InQueue
    "Connecting...",                                  // Connecting
    "Starting the stream...",                         // StartingStream
    "Touchpad: ↓ this menu · ↑ Xbox button",            // MenuGestureHint
    "Stream ended",                                   // StreamEnded
    "Something went wrong",                           // ErrorTitle
    "Signed in as %s",                                // SignedInAs
    "No games to show yet",                           // NoGames
    "By %s",                                          // PublisherBy
    "Settings",                                       // Settings
    "Language",                                       // Language
    "Stream resolution",                              // Resolution
    "Server region",                                  // Region
    "Automatic (%s)",                                 // RegionAuto
    "1080p (Full HD)",                                // Res1080
    "720p (uses less data)",                          // Res720
    "Best (Auto)",                                    // ResBest
    "1080p (8 Mbps)",                                 // Res1080_8M
    "1080p Max (HQ)",                                 // Res1080HQ
    "Resolution and region apply to the next game you start.",  // SettingsNote
    "Change",                                         // Change
    "Adjust",                                         // Adjust
    "Hold to sign out",                               // HoldSignOut
    "Keep holding to sign out (%s)",                  // SigningOutIn
    "Sign-in failed: %s",                             // SignInFailed
    "Sign-in not completed in the browser. Use a personal Microsoft account, complete any security prompts/2FA, and grant access to the app.",  // SignInInteractionRequired
    "Could not load the game list: %s",               // LibraryFailed
    "Could not start the stream: %s",                 // StreamFailed
    "No input for a while: you will be disconnected in %s seconds",  // IdleWarning
    "Own Games",                                    // YourGames
    "Not available on your account",                  // NotPlayable
    "Cloud Gaming",                                 // TabGamePass
    "Search",                                       // TabSearch
    "Type the name of a game",                      // SearchHint
    "No games found",                               // NoResults
    "%s results",                                   // ResultsCount
    "Space",                                        // KeySpace
    "Delete",                                       // KeyDelete
    "Clear",                                        // KeyClear
    "%s games",                                     // GamesCount
    "Type",                                         // KeyType
    "Trying another region: %s",                    // TryingRegion
    "Available to buy",                              // AvailableToBuy
    "BUY",                                           // BuyBadge
    "Buy this game to play it in the cloud",         // BuyToPlay
    "Buy it on xbox.com or in the Xbox app; it then shows up in My games.", // BuyHint
    "Scan to open the store page",                   // ScanToBuy
    "Search in %s",                                  // SearchIn
    "FREE",                                          // Free
    "Hide",                                          // Hide
    "Show",                                          // Unhide
    "Hidden",                                        // HiddenSection
    "Square shows a game again",                     // HiddenHint
    "Hidden: find it under Hidden, at the end of this tab", // HiddenToast
    "Shown again",                                   // UnhiddenToast
    "Sort: %s",                                      // SortLabel
    "Recent first",                                  // SortRecent
    "A-Z",                                           // SortAZ
    "By console",                                    // SortConsole
    "Sort",                                          // SortHint
    "Free",                                          // FilterFree
    "Lowest price",                                  // FilterCheapest
    "All consoles",                                  // FilterAllConsoles
    "1 game",                                        // OneGame
    "Sections",                                      // Sections
    "Updating the game list...",                     // UpdatingList
    "Game menu",                                     // MenuTitle
    "Statistics",                                    // MenuStats
    "On",                                            // On
    "Off",                                           // Off
    "Stream resolution",                             // MenuResolution
    "Leave game",                                    // MenuLeave
    "Latency",                                       // StatLatency
    "Bitrate",                                       // StatBitrate
    "Frame rate",                                    // StatFrameRate
    "Packet loss",                                   // StatLoss
    "Region",                                        // StatRegion
    "Decoding",                                      // StatDecode
    "The server may keep the current quality",       // ResolutionNote
    "Sharpness",                                     // MenuSharpness
    "Off",                                           // SharpOff
    "Low",                                           // SharpLow
    "Medium",                                        // SharpMedium
    "High",                                          // SharpHigh
    "Stick dead zone",                               // Deadzone
    "Trigger vibration",                             // TriggerRumble
    "Confirm button",                                // ConfirmButton
    "On",                                            // Activated
    "Off",                                           // Deactivated
    "Version %s available",                          // UpdateAvailable
    "Controllers",                                   // Controllers
    "Controller %s connected",                       // PadConnected
    "Controller %s disconnected",                    // PadDisconnected
    "Block smoothing",                               // MenuDeband
    "On screen after",                               // StatOnScreen
    "Connection lost: reconnecting...",              // Reconnecting
    "Reconnected",                                   // Reconnected
    "Light bar",                                     // LightBar
    "Upscaling",                                     // MenuUpscaler
    "AI (Anime4K)",                                  // UpscalerAi
    "Free to play",                                  // FreeToPlay
    "Get it once, free, on xbox.com or in the Xbox app (scan the code with your phone), then press Play.", // FreeHint
    "Scan to get it free",                          // ScanToGet
    "%s is not on your account yet. It is free: open its page and choose Get, then try again (it can take a minute).", // NoEntitlementFree
    "Your account can't play %s: it is not in your subscription or not bought.", // NoEntitlement
    "Xbox streams %s only on an Xbox console or a Samsung TV.",
    "Xbox streams %s only on: %s.",// DeviceTypeRestricted
    "My consoles",                                   // TabConsoles
    "On",                                            // ConsoleOn
    "Sleeping",                                      // ConsoleSleeping
    "Off",                                           // ConsoleOff
    "Looking for your consoles...",                  // ConsolesLoading
    "No Xbox found yet",                       // NoConsoles
    "Play your own Xbox here: its screen, games and apps.", // ConsolesHint
    "Waking up your Xbox...",                        // WakingConsole
    "%s did not answer the wake signal within 60 s. Make sure Remote features are on and the power mode is Sleep (Sleep mode occasionally needs a second try), or turn on/restart the Xbox and try again.", // WakeFailed
    "On your Xbox, sign in with this same Microsoft account.", // ConsoleStep1
    "Settings > Devices & connections > Remote features: turn on remote features.", // ConsoleStep2
    "Settings > General > Power options: choose Sleep, so it wakes up by itself.", // ConsoleStep3
    "Scan for Microsoft's help",                     // ScanForHelp
    "Search again",                                  // SearchAgain
    "Xbox button",                                   // MenuXboxButton
    "End the stream",                                // MenuEndStream
    "The stream was ended on the Xbox",               // EndedOnXbox
    "Another device took over the stream",            // EndedByOtherDevice
    "The Xbox was turned off",                        // EndedXboxOff
    "%s got the request but its Remote Play didn't start. Restart it: hold the power button on the console for 10 seconds, turn it back on, then try again.", // StreamingStuck
    "Touchpad: swipe ↓ for the menu, ↑ for the Xbox button", // GestureHint
    "FSR + clean-up",                                // UpscalerFsrClean
    "AI + clean-up",                                 // UpscalerAiClean
    "Auto (%s)",                                     // DebandAuto
    "Update now? The app restarts by itself when it's done.", // UpdatePrompt
    "Update now",                                    // UpdateNow
    "Not now",                                       // NotNow
    "Updates",                                       // Updates
    "Up to date (%s)",                               // UpToDate
    "%s available: update",                          // UpdateReady
    "Checking...",                                   // UpdateChecking
    "Updating to %s",                                // UpdatingTo
    "Downloading... %s",                             // UpdateDownloading
    "Checking the signature...",                     // UpdateVerifying
    "Installing...",                                 // UpdateInstalling
    "Updated. Restarting...",                        // UpdateRestarting
    "PSBox updated: open the app again",             // UpdateReopen
    "Update failed: nothing was changed",            // UpdateFailed
    "Game colour",                                   // LightBarGame
    "Custom colour",                                 // LightBarCustom
    "Light bar colour",                              // LightBarColour
    "Left stick or D-pad: colour    L2 / R2: brightness", // ColourPickerHelp
    "Light",                                         // TriggerLight
    "Medium",                                        // TriggerMedium
    "Strong",                                        // TriggerStrong
    "Max",                                           // TriggerMax
    "Intensity",                                     // TriggerIntensity
    "Frequency",                                     // TriggerFrequency
    "Low",                                           // FrequencyLow
    "High",                                          // FrequencyHigh
    "Press L2 / R2 to feel it: the deeper, the stronger the game would ask", // TriggerTestHelp
    "Level %s",                                      // TriggerLevel
    "Left stick",                                    // StickLeft
    "Right stick",                                   // StickRight
    "Stick position",                                // StickPosition
    "What the game gets",                            // StickGameGets
    "L1 / R1: choose the stick    D-pad ← / →: adjust    Move the sticks to see it", // StickTestHelp
    "Resistance",                                    // TriggerResistance
    "Style",                                         // TriggerStyle
    "Vibration",                                     // StyleVibration
    "Force pulses",                                  // StylePulses
    "Mode",                                          // FilterMode
    "Genre",                                         // FilterGenre
    "Language",                                      // FilterLanguage
    "All modes",                                     // ModeAll
    "Single player",                                 // ModeSingle
    "Online multiplayer",                            // ModeOnlineMulti
    "Online co-op",                                  // ModeOnlineCoop
    "Local / split screen",                          // ModeLocal
    "All genres",                                    // GenreAll
    "Any language",                                  // LanguageAll
    "English",                                       // LanguageNoun
    "Subtitles in %s",                               // LangSubtitles
    "Audio in %s",                                   // LangAudio
    "Game settings",                                 // GameSettings
    "Profile",                                       // Profile
    "Default",                                       // ProfileDefault
    "Custom",                                        // ProfileCustom
    "Reset to default",                              // ResetToDefault
    "Publisher",                                     // FilterPublisher
    "All publishers",                                // PublisherAll
    "Indies & Others",                               // PublisherIndies
    "Friends playing now",                           // FriendsPlayingNow
    "Microphone",                                    // MenuMicrophone
    "Muted",                                         // MicMuted
    "Active",                                        // MicActive
    "Audio output",                                  // MenuAudioOutput
    "TV",                                            // AudioRouteTv
    "DualSense Speaker",                             // AudioRoutePad
    "Report a problem",                              // ReportProblem
    "Scan it with your phone: GitHub's bug form opens, filled in. You review it before sending it.", // ReportScan
    "It includes the app's version, the error and lines of its log, without personal data.", // ReportIncludes
    "PSBox closed unexpectedly last time",           // CrashedLastTime
    "Sign-in country",                                // LoginCountry
    "Off (this console's)",                           // LoginCountryOff
    "Sign in as another country",                     // TryOtherCountry
    "xCloud will be told the sign-in comes from the chosen country. Microsoft doesn't allow this: use it at your own risk. Games may then come from servers far away, with more delay. You can change it later in Settings.", // LoginCountryWarning
    "Xbox rejected the detected sign-in country (InvalidCountry). Use “Sign in as another country” and choose a country to try again.",
    "Xbox received too many sign-in requests (HTTP 429). Wait before trying again.",
    "Xbox rejected the selected sign-in country (%s) (InvalidCountry). Turn off country selection to use your connection’s region.",
    "Brazil",                                         // CountryBR
    "Japan",                                          // CountryJP
    "South Korea",                                    // CountryKR
    "Poland",                                         // CountryPL
    "United States",                                  // CountryUS
    "Secure connections were refused because this console's date and time look wrong (it says %s). Correct them in the system settings, then try again.", // ClockWrong
    "A secure connection was refused: something on the network (a DNS server, proxy or filter) is answering for Microsoft's sites. Try without it, then try again.", // ConnectionIntercepted
    "This console's date and time look wrong (%s): some content can't load. Correct them in the system settings.", // ClockWrongNotice
    "Your sign-in couldn't be saved on the console, so it will be asked again next time. Please report it (Settings > △).", // SignInNotSaved
    "Estimated wait: %s s", // QueueSeconds
    "Estimated wait: %s min", // QueueMinutes
    "120 Hz output (VRR)", // HighRefresh
    "On (in games)", // HighRefreshOn
    "Unstable connection", // ConnectionUnstable
    "Session: %s", // SessionSummary
    "Maximum bitrate", // BitrateCap
    "Automatic", // BitrateAuto
    "Game volume", // GameVolume
    "Keyboard: F12 this menu · Home Xbox button", // MenuKeyHint
    "Mouse & keyboard", // FilterMouseKeyboard
    "Mouse and keyboard", // MouseKeyboardSupport
    "Keyboard and mouse: player %s", // KeyboardPlayer
    "You're in the queue.", // InQueueNoEstimate
    "Keyboard keys", // KeyboardKeys
    "D-pad", // DPad
    "Press a key or mouse button", // PressKey
    "%s is kept by the app", // KeyReserved
    "Change", // ChangeKey
    "Clear", // ClearKey
    "The mouse moves the right stick and a wheel notch presses Triangle. F12 (menu), Home (Xbox button) and 1-4 (player) are kept by the app.", // KeysHelp
    "Gyro aiming", // Gyro
    "Always", // GyroAlways
    "While aiming (L2)", // GyroAiming
    "Gyro intensity", // GyroIntensity
    "Secure connections were refused because this computer's date and time look wrong (it says %s). Correct them in the system's settings, then try again.", // ClockWrongPc
    "This computer's date and time look wrong (%s): some content can't load. Correct them in the system's settings.", // ClockWrongNoticePc
    "Off (this computer's)", // LoginCountryOffPc
    "Open in the browser", // OpenInBrowser
    "%s available: download", // UpdateReadyPc
    "Menu: START + BACK or F12 · Xbox button: Guide or Home", // GestureHintButtons
    "START + BACK or F12: this menu · Guide or Home: Xbox button", // MenuButtonHint
    "Display mode", // DisplayMode
    "Window", // DisplayWindow
    "Fullscreen", // DisplayFullscreen
    "Quit PSBox?", // QuitTitle
    "Quit", // QuitConfirm
    "Controller buttons", // ControllerButtons
    "Press the button for %s", // PadPressButton
    "Missing a button: %s. Give each one a button, or reset or discard the changes.", // PadMissing
    "Discard changes", // DiscardChanges
    "Only the game sees this: the app's menus keep the buttons as they are. Picking a button used by another swaps the two.", // PadHelp
    "Plan", // FilterPlan
    "My plan", // PlanMine
    "All plans", // PlanAll
    "Included with Game Pass %s", // IncludedWithPlan
    "Touchpad as mouse", // TouchpadMouse
    "Favourites", // Favorites
    "Add to favourites", // AddFavorite
    "Remove from favourites", // RemoveFavorite
    "Added to favourites", // AddedToFavorites
    "Removed from favourites", // RemovedFromFavorites
    "Game language", // GameLanguage
    "Monthly cloud gaming limit reached", // MonthlyLimitExceeded
    "Playtime remaining", // PlaytimeRemaining
    "%s h remaining", // HoursRemaining
    "Less than 2 h remaining", // PlaytimeWarning
    "Trigger profile", // TriggerProfile
    "Standard", // TriggerProfileStd
    "Shooter (Hair Trigger)", // TriggerProfileShooter
    "Racing (ABS)", // TriggerProfileRacing
    "Storage %s is not writable: sign-in and settings will not be saved", // StorageNotWritable
    "Some of the app's files could not be read (%s). It still works, but install it again to be safe", // InstallIncomplete
    "FTP: run 'chmod 777 %s' or delete the folder and relaunch", // StorageFixHint
    "Customize indicators",                           // StatsCustomize
    "FPS & Resolution",                               // StatsIndicatorFps
    "Bitrate",                                        // StatsIndicatorBitrate
    "Latency (RTT)",                                  // StatsIndicatorLatency
    "Packet loss",                                    // StatsIndicatorLoss
    "Network jitter graph",                           // StatsIndicatorGraph
    "Decode & display latency",                       // StatsIndicatorDelay
    "Video quality (QP)",                             // StatsIndicatorQp
    "Microphone status",                              // StatsIndicatorMic
    "Scan the QR code on your phone to resolve this with Microsoft, then press Cross to try again",  // ScanQrToResolve
    "Get Free",                                       // ClaimFree
    "Claiming free license...",                       // Claiming
    "Game added to your account!",                    // ClaimSuccess
    "Failed to claim free game: %s",                  // ClaimFailed
    "This game is not free in the store",             // ProductNotFree
    "Free game. Press Cross to add to your account and start playing",  // FreeAcquireHint
    "DNS lookup failed for Microsoft servers. If you are blocking Sony updates on PS5, make sure you are running NanoDNS with Primary DNS set to your local IP to keep internet access.", // DnsBlockedNanoDns
    "This Microsoft account has no Xbox profile yet. Sign in to xbox.com on your phone or PC to set up your Gamertag, then try again.", // XboxProfileMissing
    "Queue ready! Starting game...",                  // QueueReadyAlert
    "Queue ready chime",                              // QueueReadyNotification
    "Played: %s",                                     // PlaytimePlayed
    "Refresh",                                        // RefreshLibrary
    "Refreshing library...",                          // RefreshingLibrary
    "This Xbox account is suspended or banned. Visit enforcement.xbox.com for details.", // XboxAccountBanned
    "Xbox Live is not offered in this account's country or region.", // XboxRegionNotSupported
    "Age verification or terms acceptance is required. Sign in to xbox.com in a browser, then try again.", // XboxAdultVerificationRequired
    "Child account: an adult must add this account to a Microsoft family at account.microsoft.com/family.", // XboxChildAccountFamily
    "Check my sign-in",                               // CheckSignIn
    "Run check",                                      // RunCheck
    "Network test",                                   // NetworkTest
    "Run test",                                       // RunTest
    "Achievements",                                   // Achievements
    "No achievements",                                // NoAchievements
    "Locked",                                         // AchievementLocked
    "Secret achievement",                             // SecretAchievement
    "Wishlist",                                       // Wishlist
    "Add to wishlist",                                // AddWishlist
    "Remove from wishlist",                           // RemoveWishlist
    "Added to wishlist",                              // AddedToWishlist
    "Removed from wishlist",                          // RemovedFromWishlist
    "%s is on sale!",                                 // WishlistOnSale
    "%s joined Game Pass!",                           // WishlistInGamePass
    "Support the project",                            // SupportProject
    "Support PSBox Development",                      // SupportTitle
    "PSBox is an open-source project passionately maintained to bring the best Xbox Cloud Gaming experience to PlayStation 5. If you enjoy the app and would like to support ongoing development, frequent updates and new features, consider buying me a coffee on Ko-Fi!", // SupportMessage
    "Ko-fi",                                          // SupportKoFi
    "Scan with your phone to support",                // ScanToDonate
    "Test sound",                                     // TestSound
    "Wishlist is empty",                              // WishlistEmpty
    // Loading tips
    "Touchpad: swipe ↓ (or Touchpad + Options) for the menu, ↑ for the Xbox button", // TipTouchpadMenu
    "USB keyboard and mouse plugged into the console are supported in enabled cloud games", // TipKeyboardMouse
    "Claim free games, trials, and discover store promotions directly from the app library", // TipFreeStore
    "Encountered an issue? Open Bug Report to scan a QR code with auto-attached console logs", // TipBugReportQr
    "Enjoying the project? Support future development via Ko-fi in the Settings tab!", // TipSupportKofi
    "Enable 120 Hz display output in Settings for reduced frame latency and smoother response", // Tip120HzVideo
    "Calibrate DualSense stick dead zones in Settings to eliminate stick drift and improve precision", // TipAnalogDeadzone
    "Use the DualSense built-in microphone for party and multiplayer game voice chat", // TipDualSenseMic
    "In keyboard and mouse supported games, use the DualSense touchpad surface as a mouse pointer", // TipTouchpadMouse
    "Enable gyro aiming in Settings to fine-tune your weapon aim with DualSense motion sensors", // TipGyroAiming
    "AMD FSR upscaling and sharpness filters enhance visual clarity and details during streaming", // TipFSRUpscaling
    "Adjust the streaming bitrate cap in Settings up to 45 Mbps for pristine visual quality", // TipCustomBitrate
    "Xbox achievements unlock automatically as native PlayStation 5 trophies while you play", // TipNativeTrophies
    "Toggle native trophy tracking on or off per game from the game details screen", // TipPerGameTrophies
    "Open your phone or PC browser to http://[console-ip]:8080 to access the SmartGlass WebUI", // TipSmartGlassWebUI
    "Claim free game licenses and demos directly in 1 click without leaving the application", // TipClaimFreeStore
    "Customize and remap controller buttons individually per game in the Settings menu", // TipButtonRemap
    "Your library loads instantly from persistent local cache without boot loading screens", // TipInstantResume
    "Swipe down on the touchpad during gameplay to adjust volume, bitrate, and stream settings", // TipInGameMenu
    "Background delta sync keeps your catalog and shelf lists updated automatically", // TipBackgroundSync
    "Visit the Loft to decorate your room, play minigames and build your deck.", // TipVisitLoft
    "On dual-screen Android devices, touch controls and quick panels live on the lower display.", // TipAndroidDualScreen
    "On LG webOS, use the remote Yellow/Menu/0 button for Settings, Ch+/Ch- for tabs and Rew/FF for sections.", // TipWebOsRemote
    "On desktop, use Q/E for sub-tabs, Z/C for sections, Enter to confirm and Esc to go back.", // TipDesktopShortcuts
    // Settings descriptions
    "Changes the language of the application interface and the preferred audio and subtitles in cloud games", // SettingDescLanguage
    "Sets the maximum streaming video resolution (1080p, 720p, or Best available). Takes effect on the next launch", // SettingDescResolution
    "Selects the Microsoft datacenter region for streaming (Automatic or specific regions). Takes effect on the next launch", // SettingDescRegion
    "Adjusts the inner dead zone of DualSense analog sticks to prevent stick drift and unintended movement", // SettingDescDeadzone
    "Enables or disables impulse trigger vibration emulation on DualSense L2 and R2 adaptive triggers", // SettingDescTriggerRumble
    "Toggles the confirm and back button layout between Cross (Western style) and Circle (Japanese style)", // SettingDescConfirmButton
    "Configures the light bar color and behavior of your DualSense controller during browsing and gameplay", // SettingDescLightBar
    "Checks for and automatically installs official app updates directly on your console without needing a PC", // SettingDescUpdates
    "Allows signing in to your Xbox account via a different geographic region to access alternative catalogs", // SettingDescLoginCountry
    "Enables 120 Hz video output on your console for lower display lag and reduced input latency", // SettingDescHighRefresh
    "Set the maximum bitrate from 5 to 75 Mbps (1 Mbps steps) for your network. The last position (Automatic) uses the service profile cap.", // SettingDescBitrateCap
    "Adjusts the master audio volume level played during game streaming sessions", // SettingDescGameVolume
    "Maps USB or Bluetooth keyboard keys to the corresponding Xbox controller buttons during gameplay", // SettingDescKeyboardKeys
    "Toggles between windowed and fullscreen display mode on supported desktop platforms", // SettingDescDisplayMode
    "Opens the response test and calibration screen for all buttons and axes on your connected controller", // SettingDescControllerButtons
    "Enables DualSense motion sensors to assist with analog aiming in shooter and action games", // SettingDescGyro
    "Plays a distinctive chime when your wait in the xCloud queue finishes and your game is ready", // SettingDescQueueReady
    "Runs a complete diagnostic on your Xbox Live sign-in, validating access tokens, profile, and subscriptions", // SettingDescCheckSignIn
    "Measures ping (RTT) and jitter to cloud gaming datacenters across multiple global regions", // SettingDescNetworkTest
    "Displays a QR Code to support the developer via Ko-fi and help keep the project actively maintained", // SettingDescSupportProject
    "What's New",                                     // WhatsNew
    "What's New",                                     // WhatsNewTitle
    "Controller speaker",                             // PadSpeakerVolume
    "Mute",                                           // Mute
    "Web Control",                                    // WebControlTitle
    "Connect from your phone",                        // WebControlSubtitle
    "Connect to the same Wi-Fi to type search, remap buttons, use your phone as a virtual controller, report issues or view logs.", // WebControlDesc
    "Video Decoder",                                  // VideoDecoder
    "Hardware (Recommended)",                         // VideoDecoderHw
    "Software (CPU)",                                 // VideoDecoderSw
    "Selects hardware decoding (libSceVideodec2 on PS5, HWAccel on Desktop) or CPU software decoding", // SettingDescVideoDecoder
    "Audio-to-Haptics",                               // AudioHaptics
    "Converts low-frequency game audio into DualSense haptic rumble kicks", // SettingDescAudioHaptics
    "Touchpad shortcuts",                             // TouchpadShortcuts
    "Configures swipe gestures and left/right click actions on the DualSense touchpad", // SettingDescTouchpadShortcuts
    "Swipe Up (↑)",                                   // TouchpadSwipeUp
    "Swipe Down (↓)",                                 // TouchpadSwipeDown
    "Swipe Left (←)",                                 // TouchpadSwipeLeft
    "Swipe Right (→)",                                // TouchpadSwipeRight
    "Left Click",                                     // TouchpadClickLeft
    "Right Click",                                    // TouchpadClickRight
    "Disabled",                                       // TouchpadActNone
    "In-game menu",                                   // TouchpadActGameMenu
    "Xbox button",                                    // TouchpadActXboxButton
    "Toggle stats",                                   // TouchpadActToggleStats
    "Mute/unmute mic",                                // TouchpadActToggleMic
    "Cycle gyro mode",                                // TouchpadActCycleGyro
    "Cycle trigger profile",                          // TouchpadActCycleTrigger
    "Touchpad + Options always opens the in-game menu", // TouchpadHelp
    "Restore default settings",                       // ResetSettings
    "Restores all settings to factory defaults. Hold Cross for 5 seconds to confirm.", // SettingDescResetSettings
    "Settings restored to factory defaults.",         // SettingsResetNotice
    "Hold to reset",                                  // HoldToReset
    "Library is already up to date",                  // LibraryUpToDate
    "Library updated (%s new games)",                 // LibraryUpdatedCount
    "Library incomplete, trying again",               // LibraryIncomplete
    "Offline mode",                                   // OfflineMode
    "Preview features (xCloud)",                      // PreviewFeatures
    "Enables preview client features and ad-supported Free-to-Play cloud streaming for accounts without Game Pass.", // SettingDescPreviewFeatures
    "Requires Xbox Game Pass Ultimate for cloud streaming", // GamePassRequired
    "In queue (wait time indeterminate • waiting for %s)", // InQueueIndeterminate
    "In queue (estimated wait: %s • waiting for %s)", // InQueueEstimated
    "Xbox denied access to Fortnite (NoEntitlement). Open the game using the QR code with the same account to check access, then try again in PSBox.", // FortniteAccessDenied
    "Xbox denied access to stream this game. If the game is available in Preview, enable Preview features in PSBox Settings > Check my sign-in or from your profile on xbox.com/play.", // F2pPreviewRequiredDesc
    "Xbox denied access to stream this game. For games available in Preview, check that Preview features are enabled in PSBox Settings > Check my sign-in or in your profile on xbox.com/play.", // F2pPreviewAccountNeededDesc
    "Player",                                    // MenuPlayer
    "Strum", // MenuStrum
    "Star power by raising", // MenuTilt
    "Your Xbox account has reached its cloud gaming time limit. Check your hours at xbox.com. If available, buy more hours, upgrade your subscription, or wait for your allowance to renew.", // CloudTimeUp
    "The stream ended after a while without input", // EndedIdle
    "%s left", // CloudTimeLeft
    "of %s", // CloudTimeOf
    "Unlimited cloud time", // CloudTimeUnlimited
    "Sessions of %s min (free with ads)", // CloudTimeFreeTier
    "%s of your Xbox cloud gaming time left this month", // CloudTimeWarn
    "Sync Trophies",                                  // SyncTrophies
    "Synchronizes all Xbox achievements from your account and awards matching trophies to your PlayStation profile.", // SettingDescSyncTrophies
    "Sync",                                           // RunSyncTrophies
    "Sync complete: %s trophy(ies) across %s title(s) awarded to your profile!", // TrophiesSyncedToast
    "Trophy Sync Warning",                            // TrophiesDisclaimerTitle
    "Enabling trophy conversion adds trophies directly to your PlayStation profile. If you connect this account to PlayStation Network, syncing may risk an account ban. Only enable this on an offline/local profile, or if you do not plan to connect to PSN.", // TrophiesDisclaimerBody
    "I understand",                                   // TrophiesDisclaimerAware
    "Cancel",                                         // TrophiesDisclaimerCancel
    "Remove Synced Trophies",                         // RemoveTrophies
    "Removes all trophies added by PSBox from this local profile, eliminating ban risk. You can re-sync them anytime from your Xbox account.", // SettingDescRemoveTrophies
    "Remove Synced Trophies?",                        // RemoveTrophiesConfirmTitle
    "This will delete local trophy packages added by PSBox for this profile. Your achievements remain safe on your Microsoft/Xbox account.", // RemoveTrophiesConfirmBody
    "Remove",                                         // RemoveTrophiesConfirm
    "Removed %s trophy title(s) from this profile.",  // TrophiesRemovedToast
    "Syncing achievements...",                        // SyncingTrophies
    "Reload Stream",                                  // ReloadStream
    "Unlimited",                                      // BitrateUnlimited
    "FPS Limiter",                                    // FpsLimit
    "Unlimited",                                      // FpsUnlimited
    "Limits the stream presentation framerate to maintain smooth frame pacing", // SettingDescFpsLimit
    "General",                                        // MenuTabGeneral
    "Guitar", // MenuTabGuitar
    "Tab",                                            // MenuTabLabel
    "Tabs",                                           // MenuTabsLabel
    "Settings saved",                                 // SettingsSavedToast
    "Game settings saved",                            // GameSettingsSavedToast
    "PSBox: secure connections unavailable",          // SecureConnUnavailableToast
    "Trophy sync failed: %s",                         // TrophySyncFailedToast
    "Telemetry enabled",                              // TelemetryOnToast
    "Telemetry disabled",                             // TelemetryOffToast
    "Microphone muted",                               // MicMutedToast
    "Microphone unmuted",                             // MicUnmutedToast
    "Gyroscope Calibration",                          // GyroCalibrationTitle
    "Place controller on a flat, stationary surface during calibration.", // GyroCalibratingPrompt
    "Calibrating sensors... (%s)",                    // GyroCalibratingProgress
    "Measuring stability and zeroing sensor bias...", // GyroCalibratingDesc
    "Calibration Completed Successfully",             // GyroCalibratedSuccess
    "Drift calibration applied to gyroscope.",        // GyroCalibratedSuccessDesc
    "Settings saved to profile.",                     // GyroCalibratedSaved
    "Calibration Failed - Movement Detected",         // GyroCalibratedFailed
    "The controller moved while reading sensors.",    // GyroCalibratedFailedDesc
    "Keep controller still on a flat surface and try again.", // GyroCalibratedRetry
    "Calibrate Gyroscope",                            // GyroCalibrateAction
    "Horizontal Sensitivity: %s%",                   // GyroYawSens
    "Vertical Sensitivity: %s%",                     // GyroPitchSens
    "Gyroscope position",                             // GyroSensorPos
    "Game input received",                            // GyroGameOutput
    "Overall sensitivity",                            // GyroSensitivityIntensity
    "Horizontal sensitivity",                         // GyroYawSensitivity
    "Vertical sensitivity",                           // GyroPitchSensitivity
    "Gyroscope calibration",                          // GyroCalibration
    "Calibrating... %s%",                            // GyroCalibratingPct
    "Successfully Calibrated!",                       // GyroCalibratedSuccessShort
    "Failed: Keep still",                             // GyroCalibratedFailedShort
    "Demo Mode (Automatic)",                          // GyroDemoMode
    "Move controller to test; use arrows to adjust horizontal/vertical sensitivity.", // GyroTestHelp
    "Game response",                                // GyroGameResponse
    "Response start",                               // GyroCurveStart
    "Curve",                                        // GyroCurveShape
    "Invert horizontal",                            // GyroInvertX
    "Invert vertical",                              // GyroInvertY
    "Linear",                                       // GyroPresetLinear
    "Smooth",                                       // GyroPresetSmooth
    "Exponential",                                  // GyroPresetExponential
    "Custom",                                       // GyroPresetCustom
    "Your numbers",                                 // GyroYourNumbers
    "Calibrate game response", // GyroAutoCal
    "Start", // GyroAutoCalStart
    "Game response calibration", // GyroAutoCalTitle
    "The app turns the camera by itself for about 40 seconds and reads how this game answers the stick. Gyro aiming then follows your hand at every speed.", // GyroAutoCalIntro
    "1. Be as you are when you use the gyro: weapon in hand, somewhere safe.", // GyroAutoCalStep1
    "2. Face detailed scenery (buildings, trees). Avoid the sky, plain walls and the dark.", // GyroAutoCalStep2
    "3. Close the game's own menus, choose Start and let go of the controller.", // GyroAutoCalStep3
    "4. Any button cancels. Nothing changes until you accept the result.", // GyroAutoCalStep4
    "Open Gyro aiming from the game's menu while playing to calibrate.", // GyroAutoCalOnlyInGame
    "Calibrating the game's response... %s%  -  any button cancels", // GyroAutoCalRunning
    "Result", // GyroAutoCalResult
    "Measured", // GyroAutoCalMeasured
    "Current", // GyroAutoCalCurrent
    "Game's vertical speed, of its horizontal", // GyroAutoCalVertical
    "Apply", // GyroAutoCalApply
    "Try again", // GyroAutoCalRetry
    "The camera did not move. Close the game's menus and try again.", // GyroAutoCalFailNoMotion
    "The picture could not be read. Face detailed, well-lit scenery and try again.", // GyroAutoCalFailUnreadable
    "The readings do not follow one curve. Stand still, away from other players, and try again.", // GyroAutoCalFailNoFit
    "Calibration cancelled.", // GyroAutoCalCancelled
    "How this game turns the stick into camera speed. Pick one, calibrate this game, or set the numbers. \"Custom\" is kept for this game only.", // GyroHelpPreset
    "Reads the sensor's drift with the controller lying still on a table. Use it if the aim moves by itself with the controller at rest.", // GyroHelpCalibrate
    "Measures this game's response by turning the camera by itself for about 40 seconds. The best place to start.", // GyroHelpAutoCal
    "Turns the aim the opposite way to the controller, left and right.", // GyroHelpInvertX
    "Raises the aim when the controller tilts down, and the other way round.", // GyroHelpInvertY
    "How far the aim turns for the same turn of the controller, at every speed. Too fast or too slow overall: change it here.", // GyroHelpIntensity
    "Left and right only, on top of the overall sensitivity.", // GyroHelpYaw
    "Up and down only. Many games turn slower vertically than horizontally.", // GyroHelpPitch
    "How much of the stick the game ignores before the camera moves. Aim trembling or creeping at rest: lower it. Small corrections that do not move the aim: raise it.", // GyroHelpCurveStart
    "How much slow turns are boosted against fast ones. Aim jumpy on fine corrections: lower it. Slow turns heavy and fast ones shooting off: raise it.", // GyroHelpCurveExp
    "Test in game", // GyroLiveTest
    "Full view", // GyroLiveTestOff
    "Hold L2 and aim: the game follows the gyro while you adjust. (experimental)", // GyroLiveHint
    "Video quality",                                  // StatVideoQuality
    "Opens the Xbox Guide menu or sends the Xbox button to the game.", // MenuDescXboxButton
    "Configures and displays performance, network, and latency overlay on screen.", // MenuDescStats
    "Applies image upscaling and reconstruction filters such as AMD FSR and clean edges.", // MenuDescUpscaler
    "Adjusts the intensity of the sharpening filter applied to the video stream.", // MenuDescSharpness
    "Reduces banding artifacts and color gradients in dark game scenes.", // MenuDescDeband
    "Re-establishes the WebRTC stream connection without closing your cloud session.", // MenuDescReloadStream
    "Leaves the current cloud game and returns to the home screen.", // MenuDescLeave
    "Ends remote play from your Xbox console and returns to the home screen.", // MenuDescEndStream
    "Assigns which physical controller input operates this virtual player slot.", // MenuDescPlayer
    "Guitar: a fret reaches the game only when you strum while holding it (as in Guitar Hero). Off: the frets alone play.", // MenuDescStrum
    "Raising the guitar (its neck up) turns on star power (Overdrive), as Back does. If it does not fire mid-song, make it more sensitive.", // MenuDescTilt
    "Bind these in Fortnite: Settings > Controller > Fortnite Festival", // GuitarBindTitle
    "Lane", // GuitarBindLane
    "Overdrive", // GuitarBindOverdrive
    "Strum on: in menus the frets are A B Y X; green (A, Overdrive) only as a quick tap without strumming.", // GuitarBindStrumOn
    "Strum off: a fret plays as it is pressed.", // GuitarBindStrumOff
    "Choose the button this fret sends (A or ◀ ▶ change it). In Fortnite, bind the lane to the same button.", // MenuDescGuitarBind
    "Restore default buttons", // GuitarBindReset
    "Puts the lanes and Overdrive back on the default buttons of this strum mode (on or off).", // MenuDescGuitarReset
    "Wi-Fi holding packets", // WifiHoldPill
    "Wi-Fi held packets %s× in 2 min: change the router's 5 GHz channel or use a cable.", // WifiHoldTip
    "Unrecognised USB controller (%s): press each button once, slowly. It goes to the log so support can be added.", // UsbXrayNotice
    "Less sensitive", // TiltLess
    "Normal", // TiltNormal
    "Very sensitive", // TiltMore
    "Adjusts the volume level for sound played through the controller's speaker.", // MenuDescPadSpeakerVolume
    "Steering wheel (Left Stick)",                     // GyroSteering
    "Steering wheel (R2)",                             // GyroSteeringDrive
    "Store country", // StoreCountry
    "Automatic (sign-in country)", // StoreCountryAuto
    "Chooses the country used for store prices and free offers. The streaming server stays unchanged.", // SettingDescStoreCountry
    "Pairing code copied to clipboard", // SignInCodeCopied
    "Click or tap code to copy", // SignInClickToCopy
    "On-screen controls",                                                             // TouchOverlay
    "Controls opacity",                                                               // TouchOpacity
    "Invert thumbsticks",                                                             // TouchInvertSticks
    "Customize controls",                                                             // TouchLayoutStudio
    "Controller vibration",                                                           // Vibration
    "Shows or hides virtual on-screen touch controls.",                               // SettingDescTouchOverlay
    "Adjusts the transparency of on-screen buttons.",                                 // SettingDescTouchOpacity
    "Inverts the vertical axis of virtual thumbsticks.",                              // SettingDescTouchInvertSticks
    "Opens the editor to rearrange and customize on-screen controls.",                // SettingDescTouchLayoutStudio
    "Enables or disables controller rumble vibration.",                               // SettingDescVibration
    "Mutes or unmutes the microphone during the stream.",                             // MenuDescMicrophone
    "Drag buttons to reposition | Tap center of ABXY to move cluster",                // TouchStudioBanner
    "Save",                                                                           // Save
    "Open browser to sign in",                                                        // SignInOpenBrowser
    "Tap here or press A to open in browser",                                         // SignInOpenBrowserHint
    "Interface & text size",                                                          // UiScale
    "Normal (100%)",                                                                  // UiScaleNormal
    "Large (115%)",                                                                   // UiScaleLarge
    "Extra Large (130%)",                                                             // UiScaleExtraLarge
    "Scales menus, text and list rows for easier reading on TVs, handhelds and phones.", // SettingDescUiScale
    "Show the Loft tab and enable Loft background services.", // LoftSettingDescription
    "Smooth motion 60 FPS (Beta)", // SmoothMotion
    "Shows 30 FPS games at 60 by adding in-between frames. Adds some input lag; fast text may wobble.", // SettingDescSmoothMotion
    "Wait in the Loft", // WaitInLoft
    "SET #01 • LAUNCH", // TcgLaunch
    "Chronicles of the Realm", // TcgChronicles
    "100 collectible cards across Fire, Ice, Nature, Light and Shadow, including 10 exclusive panoramic full-art cards!", // TcgSetDescription
    "Visit Booster Shop", // TcgGoShop
    "Duel against AI", // TcgAI
    "Local Duel", // TcgLocal
    "Online Duel", // TcgOnline
    "Booster Shop", // TcgBoosters
    "Deck Builder", // TcgBuilder
    "Album", // TcgAlbum
    "Apprentice", // TcgApprentice
    "Knight", // TcgKnight
    "Archmage", // TcgArchmage
    "AI difficulty", // TcgDifficulty
    "Unavailable", // TcgUnavailable
    "[Arrows] Navigate   •   [X / Enter] Confirm", // TcgNav
    "[O / Esc] Leave Loft", // TcgExit
    "Your collection", // TcgCollection
    "Rarity odds", // TcgOdds
    "Fire", // TcgFire
    "Ice", // TcgFrost
    "Nature", // TcgNature
    "Light", // TcgLight
    "Shadow", // TcgShadow
    "Common", // TcgCommon
    "Uncommon", // TcgUncommon
    "Rare", // TcgRare
    "Epic", // TcgEpic
    "Legendary", // TcgLegendary
    "Packs opened: %s", // TcgOpened
    "Open 1 booster · %s cards · %s Gold", // TcgBuyPack
    "Support the project securely via Stripe and receive PSBox Gold automatically in your account.", // TcgSupportGold
    "Support Project", // TcgSupportCta
    "OFFICIAL SUPPORT", // TcgSupportBadge
    "Automatic reconnection", // AutoReconnect
    "When a session ends, queue for the same game again.", // SettingDescAutoReconnect
    "Session and timer", // SessionPanel
    "Show timer", // ShowSessionClock
    "Timer size", // ClockTextSize
    "Timer position", // ClockPlacement
    "Timer opacity", // ClockTransparency
    "Use general setting", // InheritSession
    "Disable reconnect this session", // SkipRestart
    "Time played", // SessionPlayed
    "Time remaining", // SessionLeft
    "Unknown", // UnknownTime
    "Small", // ClockSmall
    "Medium", // ClockMedium
    "Large", // ClockLarge
    "Top left", // TopLeft
    "Top center", // TopCenter
    "Top right", // TopRight
    "Bottom left", // BottomLeft
    "Bottom center", // BottomCenter
    "Bottom right", // BottomRight
    "Choose when to show the remaining session time.", // ClockHelp
    "Preview", // SessionPreview
    "Last 5 minutes", // ClockLastFive
    "Whole session", // ClockWholeSession
    "Digit color", // ClockDigitColor
    "White", // ClockWhite
    "Yellow", // ClockYellow
    "Green", // ClockGreen
    "Cyan", // ClockCyan
    "Blue", // ClockBlue
    "Orange", // ClockOrange
    "Pink", // ClockPink
    "Red", // ClockRed
    "Timer style", // ClockStyle
    "Classic background", // BasicFillLabel
    "Classic background opacity", // BasicAlphaLabel
    "Classic", // SkinClassic
    "Crystal", // SkinCrystal
    "Scoreboard", // SkinScore
    "Minimal", // SkinMinimal
    "Charcoal", // FillCarbon
    "Midnight blue", // FillNavy
    "Plum", // FillPlum
    "Forest", // FillForest
    "Burgundy", // FillBurgundy
    "Timer gesture (5 s)", // PeekLabel
    "Swipe right during play to show the session timer for five seconds.", // PeekHelp
    "Aurora", // SkinAurora
    "Radar", // SkinRadar
    "Ember", // SkinEmber
    "Ocean", // SkinOcean
    "Orbit", // SkinOrbit
    "Sakura", // SkinSakura
    "Appearance", // SessionAppearance
    "Secure connections were refused because this device's date and time look wrong (it says %s). Correct them in the system's settings, then try again.", // ClockWrongDevice
    "Check this device’s date and time (%s).", // ClockWrongNoticeDevice
    "DNS lookup failed for Microsoft servers. On a jailbroken PS4, try 45.56.67.85 or 62.210.38.117 as Primary DNS. Check that it resolves login.microsoftonline.com, then retry.", // DnsLookupFailedPs4
    "Enable Preview features", // EnablePreview
    "Preview request accepted", // PreviewVerified
    "Preview could not be confirmed", // PreviewUnconfirmed
    "Could not save Preview settings", // PreviewSaveFailed
    "Try Preview again in %s", // PreviewRetryIn
    "Game Pass Premium or Ultimate. If you buy the game, you can stream it with ads.", // ModernWarfareIIICloudAccess
    "Open launcher", // OpenCallOfDutyLauncher
    "Individual games and modes may require a purchase or subscription.", // CallOfDutyLauncherAccess
    "Automatic problem reports", // AutomaticReports
    "Automatically sends diagnostics and the session log with sensitive entries removed.", // SettingDescAutomaticReports
    "Your free 30-minute session ended. You can queue again.", // FreeSessionEnded
    "Xbox Cloud Gaming currently has no servers available for this game in this region (service-side issue, not PSBox). Try again later or switch regions in Settings.", // XboxContentOffline
    "Xbox Cloud Gaming returned a server-side error while starting the session (not a PSBox bug). Try again shortly or test the game at xbox.com/play.", // XboxServerError
    "The game was closed by the Xbox server (%s), not by PSBox. Try starting it again.", // XboxGameClosedOnServer
    "Loft multiplayer: compatible", // LoftMultiplayerConfirmed
    "Loft multiplayer: pending test", // LoftMultiplayerPending
    "Loft multiplayer: P2 prompted for an Xbox profile", // LoftMultiplayerProfilePrompt
    "Loft compatible", // ModeLoftCompatible
    "Account Center", // AccountCenter
    "Connect Xbox and GeForce NOW, select a GeForce NOW region and store, and set your PSBox display name.", // SettingDescAccountCenter
    "Welcome to PSBox Cloud Gaming", // OnboardingTitle
    "Choose a service to get started", // OnboardingSubtitle
    "Connect Xbox Cloud", // OnboardingConnectXbox
    "Connect GeForce NOW", // OnboardingConnectGfn
    "Continue without account", // OnboardingContinueOffline
    "Xbox Cloud Gaming", // XboxCloudName
    "GeForce NOW", // GeForceNowName
    "Connected", // AccountConnected
    "Not connected", // AccountDisconnected
    "Offline (cached)", // AccountOffline
    "Connect", // ConnectAccount
    "Reconnect", // ReconnectAccount
    "Disconnect", // DisconnectAccount
    "PSBox Display Name", // PsboxDisplayName
    "Used in PSBox Loft and the top bar when Xbox is not signed in.", // PsboxDisplayNameHint
    "Edit name", // EditDisplayName
    "Sign in to GeForce NOW", // GfnSignInTitle
    "Scan the QR code or open the link below. Sign in to NVIDIA and enter the code if prompted.", // GfnSignInHint
    "Open NVIDIA login", // GfnOpenBrowser
    "Waiting for NVIDIA authorization...", // GfnWaitingAuth
    "GeForce NOW queue: position %s (ETA ~%s)", // GfnQueueStatus
    "Waiting for a GeForce NOW rig (position %s)...", // GfnQueueWaiting
    "GeForce NOW %s session ends in %s", // GfnSessionLimitWarning
    "GFN Tier", // GfnTierLabel
    "Server region", // GfnRegionLabel
    "GFN Store", // GfnStoreFilterLabel
    "All stores", // GfnStoreAll
    "Refresh GFN catalog", // GfnRefreshLibrary
    "All", // ProviderFilterAll
    "Your GeForce NOW session expired. Please sign in again in Account Center.", // GfnAuthExpired
    "GeForce NOW is unreachable right now; showing your cached catalog.", // GfnOfflineCached
    "Save", // SaveLabel
    "Cancel", // CancelLabel
    "Enter your PSBox display name:", // OskPromptDisplayName
    "Open Account Center", // OpenAccountCenter
    "GFN: %s", // SignedInGfnAs
    "Recently played", // RecentlyPlayed
    "GeForce NOW • Free to Play", // GfnShelfFreeToPlay
    "GeForce NOW • Popular", // GfnShelfPopular
    "Free this week", // GfnShelfFreeThisWeek
    "Sign in to your Microsoft / Xbox account to access Xbox Cloud Gaming and your library.", // AcctDescConnectXbox
    "Selects the Xbox Cloud Gaming server region (Automatic or a specific datacenter). Takes effect on next launch.", // AcctDescXboxRegion
    "Region used when signing in to Microsoft / Xbox services if your account requires a specific country.", // AcctDescLoginCountry
    "Storefront country used to display game prices, free claims, and Microsoft Store links.", // AcctDescStoreCountry
    "Runs a quick check on your Xbox account session, permissions, and cloud streaming availability.", // AcctDescCheckSignIn
    "Signs out of your Xbox account and clears cached Xbox tokens from this device.", // AcctDescDisconnectXbox
    "Connects or silently refreshes your NVIDIA GeForce NOW session without logging you out first.", // AcctDescConnectGfn
    "Selects the GeForce NOW server region (Automatic or a specific partner zone). Takes effect on next launch.", // AcctDescGfnRegion
    "Choose which PC storefronts appear in your GeForce NOW catalog and link missing store accounts.", // AcctDescGfnStores
    "Signs out of your GeForce NOW account and clears cached NVIDIA tokens from this device.", // AcctDescDisconnectGfn
    "Sets the display name shown in PSBox Loft and the top bar when no Xbox gamertag is signed in.", // AcctDescPsboxName
    "Opening browser...", // OpeningBrowser
    "Could not open the browser automatically. Scan the QR code or copy the code.", // BrowserOpenFailed
    "Browser opened ✓", // BrowserOpenedHint
    "GeForce NOW Stores", // GfnStoresTitle
    "Link account", // GfnStoreLinkAccount
    "Linked", // GfnStoreLinked
    "Not linked", // GfnStoreNotLinked
    "Sync your PC stores in GeForce NOW or mark games you already own.", // GfnOwnedEmptyHint
    "Already own • Launch", // GfnAlreadyOwnLaunch
    "+ My games", // GfnMarkOwned
    "In my games ✓", // GfnUnmarkOwned
    "GFN provider", // GfnProviderLabel
    "Selects the GeForce NOW login provider (Auto, NVIDIA direct, or regional partner such as ABYA). Reconnect to switch.", // AcctDescGfnProvider
    "Resync", // GfnStoreResync
    "Unlink", // GfnStoreUnlink
    "Confirm unlink?", // GfnStoreUnlinkConfirm
    "Syncing...", // GfnStoreSyncing
    "Waiting for store sign-in...", // GfnStoreLinkingWait
    "Catalog only", // GfnStoreCatalogOnly
    "%s synced", // GfnStoreSyncedCount
    "%s / %s linked", // GfnStoresConnectedSummary
    "Resync all & refresh library", // GfnStoreResyncAll
    "Scan QR or open %s and enter code:", // GfnStoreLinkCodeHint
    "Sign in to GeForce NOW first to link stores.", // GfnStoreSignInRequired
    "Cancelling...", // GfnStoreCancelling
    "Catalog", // GfnStoreToggleCatalog
    "Game Pass • Own Games • Remote Play", // OnboardingXboxSubtitle
    "Own games from Steam, Epic Games, Ubisoft, Xbox, EA, GOG, Battle.net & Gaijin", // OnboardingGfnSubtitle
    "Could not connect to the servers. Check your internet connection and try again.", // DnsLookupFailedGeneric
    "Video Renderer", // SwitchRenderer
    "Framebuffer + NEON (Emulator)", // SwitchRendererFramebuffer
    "deko3d (Hardware)", // SwitchRendererDeko3d
    "Selects Switch graphics backend: Framebuffer + NEON (safe for emulators like Eden) or deko3d GPU (zero-copy NVTEGRA & sharpening on Switch hardware). Restart required.", // SettingDescSwitchRenderer
    "Controller mouse", // MenuVirtualMouse
    "Use the controller as a mouse for PC launcher dialogs (Steam, Epic, etc.). Stick: move, A/RT: click, B/LT: right-click, X: Enter, Y: Esc.", // SettingDescVirtualMouse
    "Controller mouse ON — Stick: move · A/RT: click · B/LT: right-click · X: Enter · Y: Esc", // VirtualMouseOnToast
    "Controller mouse OFF", // VirtualMouseOffToast
    "Play minigames or decorate your room while you wait", // WaitInLoftSubtitle
    "Nintendo Switch: USB mouse & keyboard may not work reliably. Use Controller Mouse in the in-game menu (+ and -).", // SwitchGfnKbmDisclaimer
    "GeForce NOW dropped your spot in the queue (server busy or timed out). Please try joining the queue again.", // GfnQueueAbandoned
    "Auto-login only", // GfnStoreLinkOnly
    "GeForce NOW does not auto-sync this store. Mark games you own with '+ My games' on each game's page.", // GfnStoreSyncUnsupported
    "Virtual keyboard", // MenuVirtualKeyboard
    "Open the on-screen keyboard to type email, password, or 2FA codes in external PC launchers (Battle.net, EA, Steam, etc.).", // SettingDescVirtualKeyboard
    "Controller mouse speed: %s", // LauncherMouseSpeedToast
    "Touch pointer ON — Tap: click · Drag: move · Hold: right-click", // TouchPointerToast
    "Switching resolution to %s...", // ResSwitchingTitle
    "Resolution %s applied", // ResSwitchDoneTitle
    "Waiting for server (~15 s)...", // ResSwitchWaitingServer
    "Reconnecting video for high bitrate (~3 s)...", // ResSwitchReconnectingHq
    "Adjusting video stream...", // ResSwitchAdjusting
    "Resolution and bitrate updated", // ResSwitchDoneSub
    "GeForce NOW refused access to this game (8A910006). Make sure your GeForce NOW plan is active on the selected provider (Settings > GeForce NOW), and that your store account (Steam, Epic, Xbox, or Ubisoft) is linked and synced.", // GfnEntitlementDenied
    "GeForce NOW blocked streaming because your account or partner provider is currently in Limited Mode (8A91000D). Check your GeForce NOW membership and account status on nvidia.com.", // GfnLimitedModeDenied
    "Stream disconnected: %s", // StreamDisconnected
    "Show all", // ShowAll
    "Reduce motion", // ReduceMotion
    "Disables rapid flashing warnings and reduces intense animations (such as Kart alerts and cursor blink).", // SettingDescReduceMotion
    "Loft music volume", // LoftMusicVolume
    "Volume of background music in PSBox Loft, separate from game audio.", // SettingDescLoftMusicVolume
    "Voice chat volume", // VoiceVolume
    "Volume of incoming voice chat audio, separate from game audio.", // SettingDescVoiceVolume
    "Press again to disconnect", // ConfirmDisconnect
    "Game hidden — press R3 to undo", // HiddenUndoToast
    "OK", // StreamKbOk
    "Move", // StreamKbMove
    "Close", // StreamKbClose
    "Space", // StreamKbSpace
    "Hide", // StreamKbMask
    "Show", // StreamKbShow
    "Typed preview", // StreamKbTypeHint
    "%s: Mouse  •  %s: Keyboard", // StreamMenuGfnShortcuts
    "No internet connection. Check your Wi-Fi or network connection and try again.", // NoInternetConnection
    "Resuming your GeForce NOW session...", // GfnResumingSession
    "GeForce NOW says a previous session is still active or your session limit was reached (4AF1201A). Wait a few minutes or close any active session on another device, then try again.", // GfnSessionLimitExceeded
    "GeForce NOW: %s (takes effect next session)", // GfnResolutionNextSession
    "GeForce NOW sets stream resolution at launch. Changing it here saves for the next session", // MenuDescGfnResolution
    "Your GeForce NOW session was resumed on another device.", // GfnSessionTakenOver
    "Not detected in your library • Requires owning this game on %s", // GfnNotOwnedNotice
    "Game not detected in your account", // GfnUnownedLaunchTitle
    "%s wasn't found in your synced %s library. GeForce NOW requires owning this game on that store to play. Only continue if you already own it in an unsynced store account.", // GfnUnownedLaunchBody
    "Launch anyway", // GfnUnownedLaunchConfirm
};

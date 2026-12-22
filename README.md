<p align="center">
  <img src="ps5/sce_sys/icon0.png" alt="PSBox Cloud Gaming" width="160">
</p>

<h1 align="center">PSBox Cloud Gaming</h1>
<p align="center"><em>Xbox Cloud Gaming, running natively on PlayStation 5, PlayStation 4, Windows, Linux, Android, macOS, iOS, and LG webOS.</em></p>

<p align="center">
  <a href="https://github.com/RafaelNGP/psbox-cloud-gaming/releases/latest"><img alt="release" src="https://img.shields.io/github/v/release/RafaelNGP/psbox-cloud-gaming?color=brightgreen"></a>
  <a href="#installation"><img alt="platforms: PS5, PS4, Windows, Linux, Android, macOS, iOS, webOS" src="https://img.shields.io/badge/platforms-PS5%20%7C%20PS4%20%7C%20Win%20%7C%20Linux%20%7C%20Android%20%7C%20macOS%20%7C%20iOS%20%7C%20webOS-003791"></a>
  <img alt="stream: 1080p60" src="https://img.shields.io/badge/stream-1080p60%20H.264-5c2d91">
  <a href="LICENSE"><img alt="license: GPL-3.0" src="https://img.shields.io/badge/license-GPL--3.0-blue"></a>
  <a href="https://github.com/RafaelNGP/psbox-cloud-gaming/issues/new?template=bug_report.yml"><img alt="issues: report a problem" src="https://img.shields.io/badge/issues-report%20a%20problem-ff0000"></a>
</p>

A native Xbox Cloud Gaming client running natively across:
**PlayStation 5** *(primary)*,
**PlayStation 4**,
**Windows** (including Windows handheld PCs),
**Linux** (including Steam Deck Desktop & Game Mode),
**Android** (phones, Android handhelds, and dual-screen devices),
**macOS** *(experimental)*,
**iOS** *(experimental)*, and
**LG webOS** *(Phase 2 native ARMv7 SDL2 + `libNDL_directmedia` v2 hardware H.264)*.

Browse the cloud catalog and stream games at 1080p60 (or more), with your DualSense,
DualShock 4, Xbox controller, 8BitDo controller, guitar controller or even use a
smartphone as a controller via SmartGlass (QR-paired per-session). Your device, your rules.

- **Sign in on your phone** with a code shown on the TV; no password on the console.
- **Game Pass and Your games** tabs, search, and free-to-play games.
- **My consoles**: play your own Xbox (Remote Play), its screen, games and apps.
- **Sharp picture**: upscaled to 4K on the GPU (AMD FSR 1 or Anime4K), with
  compression blocks smoothed.
- **DualSense**: rumble, adaptive-trigger vibration, light bar in the game's
  colour, up to four controllers.
- **In-game menu** (OPTIONS + TOUCHPAD): statistics, picture options, stream
  resolution; the PS5 keyboard for games' text fields.
- **Reconnects** by itself after a short network drop.
- Six languages.

**You need** a Microsoft account with a Game Pass plan that includes cloud
gaming (Essential, Premium or Ultimate). Since November 2026, Xbox limits cloud
play each month: 15 h with Ultimate, 10 h with Premium and 5 h with Essential.

## Installation

### PS5

Install it in one of three ways:

- **RecompStore:** <https://recompstore.com/game/PPSA99810>
- **Prospero Store:** <https://prosperostore.net/app/PPSA99810/>
- **By hand:**
  1. Download `PSBoxCloudGaming[PS5]-vx.x.x.zip` or `PPSA99810.zip` from the
     [latest release](https://github.com/RafaelNGP/psbox-cloud-gaming/releases/latest).
  2. Extract it and copy the `PPSA99810` folder, as a whole, to
     `/data/homebrew/` on the PS5 (for example over FTP).
  3. Wait for the loader to add the **PSBox Cloud Gaming** icon to the Home
     screen.

**Updates** install from inside the app (it asks after sign-in; also Settings >
Updates). Or by hand: close the app and copy the new folder over the old one.

**Your data** (sign-in, settings, caches, log) lives in `/data/psbox`, outside
the app's folder, so updating or reinstalling keeps it. The sign-in is
`/data/psbox/account.json`: **never share that file**. To remove everything, delete
`/data/psbox` too.

### PS4

Needs a PS4 with GoldHEN.

1. Download `PSBoxCloudGaming[PS4]-vx.x.x.pkg` from the
   [latest release](https://github.com/RafaelNGP/psbox-cloud-gaming/releases/latest).
2. Copy it to the root of a USB drive formatted as exFAT or FAT32, and plug the
   drive into the PS4.
3. Install it from *Settings > GoldHEN > Package Installer*.

**Updates** can be installed in-app via GoldHEN Remote Package Installer (RPI) when enabled, or manually by downloading the newest `.pkg`.

### Linux and Steam Deck

Download `PSBoxCloudGaming[Linux]-vx.x.x.AppImage` (or `PSBox-vx.x.x-linux-x86_64.AppImage`) from the
[latest release](https://github.com/RafaelNGP/psbox-cloud-gaming/releases/latest),
make it executable (`chmod +x`) and run it. Requires x86-64 Linux with **glibc 2.35 or newer** (Ubuntu 22.04+, SteamOS / Steam Deck, Fedora 36+, Debian 12+). It works in the Steam Deck's Desktop and Game modes. Your data lives in `~/.local/share/psbox` (`$XDG_DATA_HOME/psbox` or `--data-dir`).

**Updates** support atomic in-app AppImage self-update (when run from a writable AppImage path, via Settings > Updates), or you can replace the AppImage manually.

### Windows

Download `PSBoxCloudGaming[Windows]-vx.x.x.zip` from the
[latest release](https://github.com/RafaelNGP/psbox-cloud-gaming/releases/latest),
extract it and run `psbox.exe`. It works on both desktop PCs and Windows handhelds. Your data (sign-in, settings, caches, log) lives in `%APPDATA%\PSBox` (overridable via `--data-dir`), outside the program folder.

**Updates** are installed manually by downloading and extracting the latest release zip (your data in `%APPDATA%\PSBox` is preserved).

### Android

Download the **universal APK** `PSBoxCloudGaming[Android]-vx.x.x.apk` (covers `arm64-v8a`, `armeabi-v7a`, and `x86_64` in one package) from the
[latest release](https://github.com/RafaelNGP/psbox-cloud-gaming/releases/latest)
and install the `.apk` on your Android phone, handheld, or dual-screen device.

**Updates** install from inside the app (Settings > Updates downloads the universal APK, verifies its SHA-256 checksum, and launches the Android package installer).

### macOS *(experimental)*

Download `PSBoxCloudGaming[macOS]-vx.x.x.zip` (Apple Silicon `arm64`, SDL_Renderer/Metal + VideoToolbox hardware H.264) from the
[latest release](https://github.com/RafaelNGP/psbox-cloud-gaming/releases/latest), extract it, and launch the `.app` bundle. Builds are currently ad-hoc signed (not notarized): on first run, right-click > Open (or allow in System Settings > Privacy & Security). Updates are manual.

### iOS *(experimental)*

Download `PSBoxCloudGaming[iOS]-vx.x.x.ipa` (`arm64`, Metal + VideoToolbox) from the
[latest release](https://github.com/RafaelNGP/psbox-cloud-gaming/releases/latest) and sideload it (e.g., via AltStore, SideStore, or Sideloadly). Experimental build; updates are installed manually by sideloading the newest `.ipa`.

### LG webOS *(homebrew — Phase 2)*

Native ARMv7 build using SDL2 and `libNDL_directmedia` v2 hardware H.264 decoding (`org.psbox.cloudgaming_*_arm.ipk`), built with `tools/webos/build-webos.sh` and installed on rooted / Developer Mode LG TVs via webOS Dev Manager or the webOS Homebrew Channel.


## Building (for devs and agents)

Clone with the submodules (Mbed TLS, libdatachannel, FFmpeg):

```bash
git clone --recursive https://github.com/RafaelNGP/psbox-cloud-gaming.git
cd psbox-cloud-gaming
```

You need CMake 3.20+, Ninja, Clang/LLVM, Python 3 and curl. NASM and FFmpeg are
built automatically the first time CMake runs.

**Linux** (the desktop app needs SDL3 3.2+ with its development files:
`SDL3-devel` on Fedora, `libsdl3-dev` on Debian / Ubuntu):

```bash
cmake -S . -B build-host -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo
ninja -C build-host
build-host/xcloud-tests                     # unit tests
build-host/psbox                            # the app (F11: fullscreen)
tools/desktop/package-appimage.sh build-host   # -> the .AppImage
```

**PS5** (uses the [PS5_Vulkan](https://github.com/mihawk-99/PS5_Vulkan)
toolchain, built at `../PS5_Vulkan` or pointed to by `PS5_VULKAN`):

```bash
cmake -S . -B build-ps5 -G Ninja -DCMAKE_TOOLCHAIN_FILE=cmake/ps5.toolchain.cmake -DCMAKE_BUILD_TYPE=Release
ninja -C build-ps5 xcloud_app
tools/ps5/link.sh build-ps5                 # -> build-ps5/eboot.bin
tools/ps5/package.sh build-ps5              # -> build-ps5/pkg/PPSA99810/
```

**PS4** (uses the OpenOrbis toolchain, fetched to `./ps4-toolchain` or pointed
to by `OO_PS4_TOOLCHAIN`):

```bash
tools/ps4/fetch-toolchain.sh
cmake -S . -B build-ps4 -G Ninja -DCMAKE_TOOLCHAIN_FILE=cmake/ps4.toolchain.cmake
ninja -C build-ps4
tools/ps4/package.sh build-ps4              # -> build-ps4/pkg/*.pkg
```

## License

GPL-3.0-or-later; see `LICENSE`. The PS5 binary statically links the PS5 app
runtime and payload SDK platform layer, which are GPL-3.0-or-later, so the
project as distributed must be too. All other components are compatible
(Mbed TLS, libdatachannel, FFmpeg under the LGPL, stb, qrcodegen, the Inter
font, Mozilla's CA bundle); `THIRD_PARTY_NOTICES.md` lists each one with its
version and license.

This is an unofficial project, not affiliated with, endorsed or sponsored by
Microsoft or Sony. Xbox, Xbox Cloud Gaming and Game Pass are trademarks of the
Microsoft group of companies; PlayStation, PS4 and PS5 are trademarks of Sony
Interactive Entertainment. Game names and artwork are loaded from Microsoft's
public catalog at runtime and are not distributed with this project.
Microsoft may change or block the services this client relies on at any time.

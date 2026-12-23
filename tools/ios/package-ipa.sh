#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 RafaelNGP
# Wraps a built iOS arm64 psbox binary into an unsigned experimental .ipa
# for sideloading via AltStore / SideStore / TrollStore / Sideloadly:
#   tools/ios/package-ipa.sh <build-dir> [out-dir]
set -euo pipefail

build=${1:?usage: package-ipa.sh <build-dir> [out-dir]}
out=${2:-$build}
root=$(cd "$(dirname "$0")/../.." && pwd)

version=$(sed -n 's/^CMAKE_PROJECT_VERSION:STATIC=//p' "$build/CMakeCache.txt")
[[ "$version" =~ ^[0-9]+\.[0-9]+\.[0-9]+$ ]] || { echo "Invalid version: $version" >&2; exit 1; }
min_os=${IPHONEOS_DEPLOYMENT_TARGET:-15.0}

bin="$build/psbox"
[[ -f "$bin" ]] || { echo "Missing iOS binary: $bin" >&2; exit 1; }

[[ $(lipo -archs "$bin") == arm64 ]] || { echo "Expected arm64 binary, got: $(lipo -archs "$bin")" >&2; exit 1; }
if command -v vtool >/dev/null 2>&1; then
    vtool -show "$bin" | grep -q "platform IOS" || { echo "Binary is not built for iOS platform" >&2; vtool -show "$bin" >&2; exit 1; }
fi

dependencies=$(otool -L "$bin" | tail -n +2 | awk '{print $1}')
while IFS= read -r lib; do
    [[ -n "$lib" ]] || continue
    case "$lib" in
        /System/Library/*|/usr/lib/*) ;;
        *) echo "Non-system dependency: $lib" >&2; exit 1 ;;
    esac
done <<< "$dependencies"

mkdir -p "$out"
stage=$(mktemp -d "${TMPDIR:-/tmp}/psbox-ipa.XXXXXX")
trap 'rm -rf "$stage"' EXIT

app="$stage/Payload/PSBox Cloud Gaming.app"
mkdir -p "$app/Licenses"

cp "$bin" "$app/psbox"
chmod +x "$app/psbox"
if command -v strip >/dev/null 2>&1; then
    strip -S "$app/psbox" || true
fi

if [[ -d "$build/assets" ]]; then
    cp -R "$build/assets" "$app/assets"
else
    cp -R "$root/assets" "$app/assets"
fi
rm -rf "$app/assets/media_showcase" "$app/assets/loft/sprites"

cp "$root/LICENSE" "$root/THIRD_PARTY_NOTICES.md" "$app/Licenses/"
cp "$root/deps/SDL/LICENSE.txt" "$app/Licenses/SDL3.txt"
cp "$root/deps/ffmpeg/COPYING.LGPLv2.1" "$app/Licenses/FFmpeg.txt"

icon_src="$root/ps5/sce_sys/icon0.png"
if [[ -f "$icon_src" ]] && command -v sips >/dev/null 2>&1; then
    sips -s format png -z 180 180 "$icon_src" --out "$app/AppIcon60x60@3x.png" >/dev/null
    sips -s format png -z 152 152 "$icon_src" --out "$app/AppIcon76x76@2x.png" >/dev/null
fi

cat > "$app/Info.plist" <<PLIST
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<dict>
  <key>CFBundleIdentifier</key><string>io.github.rafaelngp.psbox</string>
  <key>CFBundleName</key><string>PSBox Cloud Gaming</string>
  <key>CFBundleDisplayName</key><string>PSBox</string>
  <key>CFBundleExecutable</key><string>psbox</string>
  <key>CFBundlePackageType</key><string>APPL</string>
  <key>CFBundleShortVersionString</key><string>$version</string>
  <key>CFBundleVersion</key><string>$version</string>
  <key>LSRequiresIPhoneOS</key><true/>
  <key>MinimumOSVersion</key><string>$min_os</string>
  <key>UIDeviceFamily</key>
  <array>
    <integer>1</integer>
    <integer>2</integer>
  </array>
  <key>UIRequiredDeviceCapabilities</key>
  <array>
    <string>arm64</string>
    <string>metal</string>
  </array>
  <key>UILaunchScreen</key>
  <dict/>
  <key>UIRequiresFullScreen</key><true/>
  <key>UIStatusBarHidden</key><true/>
  <key>UIViewControllerBasedStatusBarAppearance</key><false/>
  <key>UISupportedInterfaceOrientations</key>
  <array>
    <string>UIInterfaceOrientationLandscapeLeft</string>
    <string>UIInterfaceOrientationLandscapeRight</string>
  </array>
  <key>UISupportedInterfaceOrientations~ipad</key>
  <array>
    <string>UIInterfaceOrientationLandscapeLeft</string>
    <string>UIInterfaceOrientationLandscapeRight</string>
  </array>
  <key>CFBundleIcons</key>
  <dict>
    <key>CFBundlePrimaryIcon</key>
    <dict>
      <key>CFBundleIconFiles</key>
      <array>
        <string>AppIcon60x60</string>
        <string>AppIcon76x76</string>
      </array>
    </dict>
  </dict>
  <key>NSMicrophoneUsageDescription</key><string>Voice chat in cloud games.</string>
  <key>NSLocalNetworkUsageDescription</key><string>Connect to local consoles and network diagnostics.</string>
  <key>GCSupportsControllerUserInteraction</key><true/>
  <key>GCSupportedGameControllers</key>
  <array>
    <dict><key>ProfileName</key><string>ExtendedGamepad</string></dict>
    <dict><key>ProfileName</key><string>MicroGamepad</string></dict>
  </array>
  <key>UIFileSharingEnabled</key><false/>
  <key>LSSupportsOpeningDocumentsInPlace</key><false/>
</dict>
</plist>
PLIST

ipa_name="PSBoxCloudGaming[iOS]-v${version}.ipa"
ipa_path="$(cd "$out" && pwd)/$ipa_name"
rm -f "$ipa_path" "$ipa_path.sha256"

(cd "$stage" && zip -qry "$ipa_path" Payload)
(cd "$out" && shasum -a 256 "$ipa_name" > "$ipa_name.sha256")

echo "$ipa_path"

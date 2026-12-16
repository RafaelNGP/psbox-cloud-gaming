#!/usr/bin/env bash
# Wraps a built psbox in a macOS .app bundle (tools/macos/package-app.sh build-host [out-dir]).
# A bundle id and a games category, so macOS treats it as a game (and lists it under System
# Settings > Game Controllers). Release builds link the vendored SDL3 statically.
set -euo pipefail
build=${1:?usage: package-app.sh <build-dir> [out-dir]}
out=${2:-$build}
app="$out/PSBox Cloud Gaming.app"
version=$(sed -n 's/^CMAKE_PROJECT_VERSION:STATIC=//p' "$build/CMakeCache.txt")
[[ "$version" =~ ^[0-9]+\.[0-9]+\.[0-9]+$ ]]
[[ $(lipo -archs "$build/psbox") == arm64 ]]
dependencies=$(otool -L "$build/psbox" | tail -n +2 | awk '{print $1}')
while IFS= read -r lib; do
    case "$lib" in
        /System/Library/*|/usr/lib/*) ;;
        *) echo "Non-system dependency: $lib" >&2; exit 1 ;;
    esac
done <<< "$dependencies"
[[ ! -e "$app" ]] || { echo "Output already exists: $app" >&2; exit 1; }
mkdir -p "$app/Contents/MacOS" "$app/Contents/Resources"
cp "$build/psbox" "$app/Contents/MacOS/psbox"
cp -R "$build/assets" "$app/Contents/MacOS/assets"   # platform::assetDir() is beside the executable
root=$(cd "$(dirname "$0")/../.." && pwd)
licenses="$app/Contents/Resources/Licenses"
mkdir -p "$licenses"
cp "$root/LICENSE" "$root/THIRD_PARTY_NOTICES.md" "$licenses/"
cp "$root/deps/SDL/LICENSE.txt" "$licenses/SDL3.txt"
cp "$root/deps/ffmpeg/COPYING.LGPLv2.1" "$licenses/FFmpeg.txt"
# App icon: build an .icns from the PS5 icon (sips and iconutil ship with macOS).
iconset=$(mktemp -d)/AppIcon.iconset
mkdir "$iconset"
for size in 16 32 128 256 512; do
    sips -z "$size" "$size" "$root/ps5/sce_sys/icon0.png" --out "$iconset/icon_${size}x${size}.png" >/dev/null
    sips -z "$((size * 2))" "$((size * 2))" "$root/ps5/sce_sys/icon0.png" --out "$iconset/icon_${size}x${size}@2x.png" >/dev/null
done
iconutil -c icns "$iconset" -o "$app/Contents/Resources/AppIcon.icns"
cat > "$app/Contents/Info.plist" <<PLIST
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0"><dict>
  <key>CFBundleIdentifier</key><string>io.github.rafaelngp.psbox</string>
  <key>CFBundleName</key><string>PSBox Cloud Gaming</string>
  <key>CFBundleDisplayName</key><string>PSBox Cloud Gaming</string>
  <key>CFBundleExecutable</key><string>psbox</string>
  <key>CFBundleIconFile</key><string>AppIcon</string>
  <key>CFBundlePackageType</key><string>APPL</string>
  <key>CFBundleShortVersionString</key><string>$version</string>
  <key>CFBundleVersion</key><string>$version</string>
  <key>LSMinimumSystemVersion</key><string>12.0</string>
  <key>LSApplicationCategoryType</key><string>public.app-category.games</string>
  <key>NSHighResolutionCapable</key><true/>
  <key>NSMicrophoneUsageDescription</key><string>Voice chat in cloud games.</string>
  <key>GCSupportsControllerUserInteraction</key><true/>
  <key>LSSupportsGameMode</key><true/>
</dict></plist>
PLIST
codesign --force --deep -s - "$app" >/dev/null
echo "$app"

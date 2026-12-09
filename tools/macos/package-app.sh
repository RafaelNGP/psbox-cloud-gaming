#!/usr/bin/env bash
# Wraps a built psbox in a macOS .app bundle (tools/macos/package-app.sh build-host [out-dir]).
# A bundle id and a games category, so macOS treats it as a game (and lists it under System
# Settings > Game Controllers). The binary links SDL3 from Homebrew (rpath /opt/homebrew/lib).
set -euo pipefail
build=${1:?usage: package-app.sh <build-dir> [out-dir]}
out=${2:-$build}
app="$out/PSBox Cloud Gaming.app"
rm -rf "$app"
mkdir -p "$app/Contents/MacOS" "$app/Contents/Resources"
cp "$build/psbox" "$app/Contents/MacOS/psbox"
cp -R "$build/assets" "$app/Contents/MacOS/assets"   # platform::assetDir() is beside the executable
cat > "$app/Contents/Info.plist" <<'PLIST'
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0"><dict>
  <key>CFBundleIdentifier</key><string>io.github.rafaelngp.psbox</string>
  <key>CFBundleName</key><string>PSBox Cloud Gaming</string>
  <key>CFBundleDisplayName</key><string>PSBox Cloud Gaming</string>
  <key>CFBundleExecutable</key><string>psbox</string>
  <key>CFBundlePackageType</key><string>APPL</string>
  <key>CFBundleShortVersionString</key><string>1.8.0</string>
  <key>CFBundleVersion</key><string>1.8.0</string>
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

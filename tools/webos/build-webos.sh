#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Build and package PSBox Cloud Gaming & Loft for LG webOS Homebrew (ARMv7).
set -euo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)
cd "$root"

WEBOS_SDK=${WEBOS_SDK:-${XDG_CACHE_HOME:-$HOME/.cache}/xcloud-ps5/webos-sdk}
APP_ID="org.psbox.cloudgaming"
APP_VER="${APP_VER:-$(sed -n 's/^project(xcloud_ps5 VERSION \([0-9.]*\).*/\1/p' "$root/CMakeLists.txt")}"
if [[ -z "$APP_VER" ]]; then
    echo "error: failed to read project VERSION from CMakeLists.txt" >&2
    exit 1
fi
BUILD_DIR="$root/build-webos"
STAGE_DIR="$BUILD_DIR/ipk-stage"
OUT_IPK="$BUILD_DIR/${APP_ID}_${APP_VER}_arm.ipk"

if [[ ! -x "$WEBOS_SDK/bin/arm-webos-linux-gnueabi-g++" ]]; then
    echo "error: webOS SDK not found at $WEBOS_SDK" >&2
    exit 1
fi

if [[ ! -f "$BUILD_DIR/ffmpeg/lib/libavcodec.a" ]]; then
    env -i PATH="$PATH" HOME="$HOME" WEBOS_SDK="$WEBOS_SDK" "$root/tools/build-ffmpeg.sh" webos "$BUILD_DIR"
fi

cmake -B "$BUILD_DIR" -G Ninja \
    -DCMAKE_TOOLCHAIN_FILE="$WEBOS_SDK/share/buildroot/toolchainfile.cmake" \
    -DCMAKE_BUILD_TYPE=Release \
    -DXC_TARGET_WEBOS=ON

cmake --build "$BUILD_DIR" -j"$(nproc)" --target psbox

"$WEBOS_SDK/bin/arm-webos-linux-gnueabi-readelf" -d "$BUILD_DIR/psbox" | grep NEEDED

rm -rf "$STAGE_DIR"
mkdir -p "$STAGE_DIR/bin" "$STAGE_DIR/lib/backports" "$STAGE_DIR/assets" "$STAGE_DIR/data"
chmod 777 "$STAGE_DIR/data"
cp "$BUILD_DIR/psbox" "$STAGE_DIR/bin/psbox"
"$WEBOS_SDK/bin/arm-webos-linux-gnueabi-strip" "$STAGE_DIR/bin/psbox"
chmod 755 "$STAGE_DIR/bin/psbox"

# Bundle webosbrew/SDL-webOS (SDL 2.30.12 ABI-compatible backport) like moonlight-tv
SDL_BACKPORT_DIR="$BUILD_DIR/sdl2-webos-backport"
SDL_BACKPORT_URL="https://github.com/webosbrew/SDL-webOS/releases/download/release-2.30.12-webos.8/SDL2-2.30.12-webos-abi.tar.gz"
if [[ ! -s "$SDL_BACKPORT_DIR/libSDL2-2.0.so.0" ]]; then
    echo "Downloading webosbrew/SDL-webOS 2.30.12 backport..."
    mkdir -p "$SDL_BACKPORT_DIR"
    curl -fsSL "$SDL_BACKPORT_URL" | tar -xzf - -C "$SDL_BACKPORT_DIR" --strip-components=2 ./lib/libSDL2-2.0.so.0.3000.12
    mv "$SDL_BACKPORT_DIR/libSDL2-2.0.so.0.3000.12" "$SDL_BACKPORT_DIR/libSDL2-2.0.so.0"
    chmod 755 "$SDL_BACKPORT_DIR/libSDL2-2.0.so.0"
fi
cp "$SDL_BACKPORT_DIR/libSDL2-2.0.so.0" "$STAGE_DIR/lib/backports/libSDL2-2.0.so.0"
chmod 755 "$STAGE_DIR/lib/backports/libSDL2-2.0.so.0"

# Copy runtime assets (skip store showcase screenshots and baked source sprites to keep IPK slim on TV storage)
rsync -a --exclude='media_showcase' --exclude='loft/sprites' "$root/assets/" "$STAGE_DIR/assets/"

# Bundle moonlight-tv-style SDL gamecontrollerdb.txt rewritten for platform:webOS
GCDB_CACHE="$BUILD_DIR/gamecontrollerdb.txt"
if [[ ! -s "$GCDB_CACHE" ]]; then
    echo "Generating webOS gamecontrollerdb.txt..."
    {
        echo "# Generated from https://github.com/gabomdq/SDL_GameControllerDB for webOS"
        if curl -fsSL --max-time 20 'https://raw.githubusercontent.com/gabomdq/SDL_GameControllerDB/master/gamecontrollerdb.txt' \
            | sed -n 's/^\(.*\),platform:Linux,$/\1,platform:webOS,/p'; then
            :
        else
            echo "# Offline build fallback: using built-in mappings" >&2
        fi
        cat <<'EXTRA'
03000000c82d00000531000011010000,8BitDo Receiver,a:b0,b:b1,back:b10,dpdown:h0.4,dpleft:h0.8,dpright:h0.2,dpup:h0.1,guide:b2,leftshoulder:b6,leftstick:b13,lefttrigger:a5,leftx:a0,lefty:a1,rightshoulder:b7,rightstick:b14,righttrigger:a4,rightx:a2,righty:a3,start:b11,x:b3,y:b4,platform:webOS,
03000000790000000600000000000000,DragonRise Inc. PC TWIN SHOCK Gamepad,a:b2,b:b1,back:b8,dpdown:h0.4,dpleft:h0.8,dpright:h0.2,dpup:h0.1,leftshoulder:b4,leftstick:b10,lefttrigger:b6,leftx:a0,lefty:a1,rightshoulder:b5,rightstick:b11,righttrigger:b7,rightx:a3,righty:a4,start:b9,x:b3,y:b0,platform:webOS,
EXTRA
    } > "$GCDB_CACHE"
fi
cp "$GCDB_CACHE" "$STAGE_DIR/assets/gamecontrollerdb.txt"

cat > "$STAGE_DIR/appinfo.json" <<EOF
{
    "id": "${APP_ID}",
    "version": "${APP_VER}",
    "vendor": "RafaelNGP",
    "type": "native",
    "main": "bin/psbox",
    "title": "PSBox",
    "icon": "icon.png",
    "largeIcon": "icon_large.png",
    "iconColor": "#0b1220",
    "splashBackground": "splash.png",
    "appDescription": "PSBox Cloud Gaming & Loft for LG webOS",
    "transparent": true,
    "nativeLifeCycleInterfaceVersion": 2,
    "requiredMemory": 160,
    "supportTouchMode": "full",
    "useAllMouseButtons": true,
    "resolution": "1920x1080"
}
EOF

python3 - "$root" "$STAGE_DIR" <<'PYIMG'
from pathlib import Path
import sys
from PIL import Image

root, stage = Path(sys.argv[1]), Path(sys.argv[2])
icon_candidates = (
    "assets/media_showcase/icon0.png",
    "ps5/sce_sys/icon0.png",
    "ps4/sce_sys/icon0.png",
    "assets/icons/pad.png",
)
icon_src = next((root / rel for rel in icon_candidates if (root / rel).is_file()), None)
if icon_src is None:
    raise FileNotFoundError(f"No icon asset found in {icon_candidates}")
splash_src = root / "assets/media_showcase/06_splash_screen.png"
with Image.open(icon_src) as im:
    im = im.convert("RGBA")
    im.resize((80, 80), Image.Resampling.LANCZOS).save(stage / "icon.png")
    im.resize((130, 130), Image.Resampling.LANCZOS).save(stage / "icon_large.png")
if splash_src.is_file():
    with Image.open(splash_src) as sp:
        sp.convert("RGB").resize((1920, 1080), Image.Resampling.LANCZOS).save(stage / "splash.png")
else:
    Image.new("RGB", (1920, 1080), (8, 12, 22)).save(stage / "splash.png")
PYIMG

python3 "$root/tools/webos/package-ipk.py" "$STAGE_DIR" "$APP_ID" "$APP_VER" "$OUT_IPK"
ls -lh "$OUT_IPK"

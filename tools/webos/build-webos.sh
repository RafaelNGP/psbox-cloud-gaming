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
mkdir -p "$STAGE_DIR/bin" "$STAGE_DIR/assets" "$STAGE_DIR/data"
chmod 777 "$STAGE_DIR/data"
cp "$BUILD_DIR/psbox" "$STAGE_DIR/bin/psbox"
"$WEBOS_SDK/bin/arm-webos-linux-gnueabi-strip" "$STAGE_DIR/bin/psbox"
chmod 755 "$STAGE_DIR/bin/psbox"

# Copy runtime assets (skip store showcase screenshots and baked source sprites to keep IPK slim on TV storage)
rsync -a --exclude='media_showcase' --exclude='loft/sprites' "$root/assets/" "$STAGE_DIR/assets/"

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
icon_src = root / "assets/media_showcase/icon0.png"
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

#!/usr/bin/env bash
# Build the full PSBox Nintendo Switch homebrew prototype (.nro) using Docker devkitpro/devkita64.
set -euo pipefail

REPO_ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
OUT_DIR="$REPO_ROOT/build-switch"
mkdir -p "$OUT_DIR"

docker run --rm \
    -u "$(id -u):$(id -g)" \
    -v "$REPO_ROOT":/work \
    -w /work \
    devkitpro/devkita64 \
    bash -c '
        set -euo pipefail
        export PATH=/opt/devkitpro/devkitA64/bin:/opt/devkitpro/tools/bin:/opt/devkitpro/portlibs/switch/bin:$PATH
        export DEVKITPRO=/opt/devkitpro
        export DEVKITA64=/opt/devkitpro/devkitA64
        export PKG_CONFIG_PATH=/opt/devkitpro/portlibs/switch/lib/pkgconfig
        cmake -S /work -B /work/build-switch -G Ninja \
            -DCMAKE_TOOLCHAIN_FILE=/opt/devkitpro/cmake/Switch.cmake \
            -DXC_TARGET_SWITCH=ON \
            -DCMAKE_BUILD_TYPE=Release
        cmake --build /work/build-switch --target psbox_switch_nro -j"$(nproc)"
        (cd /work/build-switch && sha256sum psbox_switch.nro > psbox_switch.nro.sha256)
        ls -lh /work/build-switch/psbox_switch.nro /work/build-switch/psbox_switch.nro.sha256
    '

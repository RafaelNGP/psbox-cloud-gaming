#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 RafaelNGP
# Download the OpenOrbis PS4 Toolchain release into $1 (default: ./ps4-toolchain)
set -euo pipefail

DEST="${1:-$(pwd)/ps4-toolchain}"
LLVM_VER="${2:-18}"
VERSION="${OO_PS4_TOOLCHAIN_VERSION:-v0.5.4}"
# Verified SHA-256 of OpenOrbis-PS4-Toolchain v0.5.4 toolchain-llvm-18.tar.gz
PINNED_SHA256_V054_LLVM18="3c7cd5bb593ca74fa1c13fd59f3938dc0fc07985167f7275063019e63abe4526"
EXPECTED_SHA256="${OO_PS4_TOOLCHAIN_SHA256:-}"
if [ -z "$EXPECTED_SHA256" ] && [ "$VERSION" = "v0.5.4" ] && [ "$LLVM_VER" = "18" ]; then
    EXPECTED_SHA256="$PINNED_SHA256_V054_LLVM18"
fi
if [ "$VERSION" = "latest" ]; then
    URL="https://github.com/OpenOrbis/OpenOrbis-PS4-Toolchain/releases/latest/download/toolchain-llvm-${LLVM_VER}.tar.gz"
else
    URL="https://github.com/OpenOrbis/OpenOrbis-PS4-Toolchain/releases/download/${VERSION}/toolchain-llvm-${LLVM_VER}.tar.gz"
fi

if [ -f "$DEST/link.x" ] && [ -f "$DEST/lib/crt1.o" ]; then
    echo "OpenOrbis toolchain already present at $DEST"
    exit 0
fi

mkdir -p "$DEST"
echo "Downloading OpenOrbis $VERSION (LLVM $LLVM_VER) from $URL"
curl -sSL --fail -o "$DEST/toolchain.tar.gz" "$URL"
if [ -n "$EXPECTED_SHA256" ]; then
    echo "Verifying archive SHA-256..."
    if command -v sha256sum >/dev/null 2>&1; then
        echo "$EXPECTED_SHA256  $DEST/toolchain.tar.gz" | sha256sum -c - || { rm -f "$DEST/toolchain.tar.gz"; exit 1; }
    elif command -v shasum >/dev/null 2>&1; then
        echo "$EXPECTED_SHA256  $DEST/toolchain.tar.gz" | shasum -a 256 -c - || { rm -f "$DEST/toolchain.tar.gz"; exit 1; }
    else
        echo "error: neither sha256sum nor shasum found to verify toolchain archive" >&2
        rm -f "$DEST/toolchain.tar.gz"
        exit 1
    fi
fi
echo "Extracting to $DEST"
tar -xzf "$DEST/toolchain.tar.gz" -C "$DEST" --strip-components=2
rm -f "$DEST/toolchain.tar.gz"
printf '%s\n' "$VERSION" > "$DEST/.psbox-toolchain-version"

if [ ! -f "$DEST/link.x" ] || [ ! -f "$DEST/lib/crt1.o" ]; then
    echo "error: $DEST does not contain link.x / lib/crt1.o after extraction" >&2
    exit 1
fi
chmod +x "$DEST"/bin/linux/* 2>/dev/null || true

# Patch upstream OpenOrbis ABI bug: pthread_*attr_t were defined as 32-bit int instead of 64-bit pointer,
# corrupting adjacent memory and causing SIGSEGV in pthread_mutex_init/pthread_rwlock_init.
if [ -f "$DEST/include/bits/alltypes.h" ]; then
    sed -i 's/typedef struct { unsigned __attr; } pthread_mutexattr_t;/typedef struct { void *__attr; } pthread_mutexattr_t;/' "$DEST/include/bits/alltypes.h"
    sed -i 's/typedef struct { unsigned __attr; } pthread_condattr_t;/typedef struct { void *__attr; } pthread_condattr_t;/' "$DEST/include/bits/alltypes.h"
    sed -i 's/typedef struct { unsigned __attr; } pthread_barrierattr_t;/typedef struct { void *__attr; } pthread_barrierattr_t;/' "$DEST/include/bits/alltypes.h"
    sed -i 's/typedef struct { unsigned __attr\[2\]; } pthread_rwlockattr_t;/typedef struct { void *__attr; } pthread_rwlockattr_t;/' "$DEST/include/bits/alltypes.h"
fi

if [ -f "$DEST/include/orbis/VideoOut.h" ]; then
    sed -i 's/void sceVideoOutWaitVblank();/int32_t sceVideoOutWaitVblank(int32_t handle);/' "$DEST/include/orbis/VideoOut.h"
fi

if [ -f "$DEST/include/orbis/libkernel.h" ]; then
    sed -i 's/void scePthreadSetaffinity();/int32_t scePthreadSetaffinity(OrbisPthread, uint64_t);/' "$DEST/include/orbis/libkernel.h"
fi

echo "OpenOrbis toolchain installed at $DEST."

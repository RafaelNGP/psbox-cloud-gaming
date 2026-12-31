#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 RafaelNGP
# Builds the slice of FFmpeg the client needs (H.264 + Opus decoders,
# libavcodec/libavutil only) as static libraries.
#
#   tools/build-ffmpeg.sh host <build-dir>   -> <build-dir>/ffmpeg/{include,lib}
#   tools/build-ffmpeg.sh ps5  <build-dir>
#   tools/build-ffmpeg.sh ps4  <build-dir>
set -euo pipefail

target=${1:?usage: build-ffmpeg.sh host|ps5|ps4|windows|webos|android-*|ios-arm64 <build-dir>}
build=$(mkdir -p "${2:?build dir}" && cd "$2" && pwd)
root=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
prefix=$build/ffmpeg
# FFmpeg's build cannot handle whitespace in paths ("PS5 Ports"): build in a
# cache directory reached through space-free names, then copy the result.
cache=${XDG_CACHE_HOME:-$HOME/.cache}/xcloud-ps5/ffmpeg-$target
mkdir -p "$cache"
ln -sfn "$root/deps/ffmpeg" "$cache/src"
src=$cache/src
work=$cache/build
stage=$cache/install

if [[ $target == host || $target == windows ]]; then
    decoders=h264,hevc,opus
    parsers=h264,hevc,opus
else
    decoders=h264,opus
    parsers=h264,opus
fi

common=(
    --prefix="$stage" --enable-static --disable-shared --enable-pic
    --disable-programs --disable-doc --disable-network --disable-autodetect
    --disable-everything --disable-avdevice --disable-avformat --disable-avfilter
    --disable-swscale --disable-postproc
    --enable-decoder="$decoders" --enable-encoder=opus --enable-parser="$parsers"
    # (the Opus decoder needs libswresample)
    --disable-debug
)

# NASM for the x86 SIMD decoders (2-3x faster H.264); built once if missing.
nasm=$(command -v nasm || true)
if [[ -z $nasm && $(uname -s) != Darwin && $target != webos && $target != android-* && $target != ios-* ]]; then
    nasm=${XDG_CACHE_HOME:-$HOME/.cache}/xcloud-ps5/nasm/bin/nasm
    if [[ ! -x $nasm ]]; then
        tools=$(dirname "$(dirname "$nasm")")/..
        (cd "$tools" && curl -sSLf -o nasm.tar.xz https://www.nasm.us/pub/nasm/releasebuilds/2.16.03/nasm-2.16.03.tar.xz &&
         tar xf nasm.tar.xz && cd nasm-2.16.03 && ./configure --prefix="$(dirname "$(dirname "$nasm")")" >/dev/null &&
         make -j"$(sysctl -n hw.ncpu 2>/dev/null || nproc)" >/dev/null && make install >/dev/null 2>&1 || true)
    fi
fi
if [[ $(uname -s) == Darwin || $target == webos || $target == android-* || $target == ios-* || -z $nasm ]]; then
    common+=(--disable-x86asm)
else
    common+=(--x86asmexe="$nasm")
fi

# Hardware H.264 decoding through Vulkan Video (FFmpeg opens libvulkan at
# run time: no new dependency for the AppImage). Its configure wants
# Vulkan headers 1.3.277 or newer: a pinned copy when the system's are
# older (ubuntu-24.04 has 1.3.275), header files only.
vkcheck='#include <vulkan/vulkan.h>
#if !(defined(VK_VERSION_1_4) || (defined(VK_VERSION_1_3) && VK_HEADER_VERSION >= 277))
#error old
#endif'
vkflags=()
cc_check="clang"
if [[ $target == windows ]]; then
    mingw=${XC_MINGW_ROOT:-${XDG_CACHE_HOME:-$HOME/.cache}/xcloud-ps5/llvm-mingw-20261104}
    if [[ -x "$mingw/bin/x86_64-w64-mingw32-clang" ]]; then
        cc_check="$mingw/bin/x86_64-w64-mingw32-clang"
    fi
fi
if [[ $target != android-* && $target != ios-* && $target != webos ]] && ! "$cc_check" -E -x c - <<<"$vkcheck" >/dev/null 2>&1; then
    vkhdr=${XDG_CACHE_HOME:-$HOME/.cache}/xcloud-ps5/vulkan-headers-1.4.309
    if [[ ! -f $vkhdr/include/vulkan/vulkan.h ]]; then
        mkdir -p "$vkhdr"
        curl -sSLf https://github.com/KhronosGroup/Vulkan-Headers/archive/refs/tags/v1.4.309.tar.gz |
            tar xz -C "$vkhdr" --strip-components=1
    fi
    vkflags=(--extra-cflags="-I$vkhdr/include")
fi

mkdir -p "$work"
cd "$work"
if [[ $target == ps5 ]]; then
    vk=${PS5_VULKAN:-$(cd "$root/../PS5_Vulkan" && pwd)}
    # FFmpeg's configure splits the flags on spaces: the SDK goes through a
    # link in the cache, whose path has none.
    ln -sfn "$vk/.deps/native/ps5-payload-sdk" "$cache/ps5-payload-sdk"
    export PS5_SDK=$cache/ps5-payload-sdk
    cp "$root/ps5/compat/ps5_lfs.h" "$cache/ps5_lfs.h"
    ln -sfn "$root/tools/ps5/configure-ld.sh" "$cache/configure-ld.sh"
    flags="-target x86_64-sie-ps5 -fPIC -march=znver2 -fvisibility-nodllstorageclass=default -fno-stack-protector -fno-plt -femulated-tls -fdenormal-fp-math=ieee -isysroot $PS5_SDK -isystem $PS5_SDK/target/include -D_GNU_SOURCE -include $cache/ps5_lfs.h -ffile-prefix-map=$cache=ffmpeg -ffile-prefix-map=$HOME=~"
    "$src/configure" "${common[@]}" \
        --enable-cross-compile --target-os=freebsd --arch=x86_64 \
        --cc=clang --ar=llvm-ar --ranlib=llvm-ranlib --nm=llvm-nm \
        --ld="$cache/configure-ld.sh" \
        --extra-cflags="$flags" --extra-ldflags="" \
        --disable-pthreads --enable-pthreads
elif [[ $target == ps4 ]]; then
    toolchain=${OO_PS4_TOOLCHAIN:-$(cd "$root/ps4-toolchain" && pwd)}
    export OO_PS4_TOOLCHAIN=$toolchain
    ln -sfn "$toolchain" "$cache/ps4-toolchain"
    ln -sfn "$root/tools/ps4/configure-ld.sh" "$cache/configure-ld.sh"
    mkdir -p "$cache/compat/sys"
    cp "$root/ps4/compat/sys/sysctl.h" "$cache/compat/sys/sysctl.h"
    flags="-target x86_64-pc-freebsd12-elf -fPIC -msse4.2 -mpopcnt -mtune=btver2 -D_GNU_SOURCE -D__ORBIS__ -D__PS4__ -DXC_TARGET_PS4=1 -isystem $cache/compat -isystem $cache/ps4-toolchain/include"
    "$src/configure" "${common[@]}" \
        --enable-cross-compile --target-os=freebsd --arch=x86_64 \
        --cc=clang --ar=llvm-ar --ranlib=llvm-ranlib --nm=llvm-nm \
        --ld="$cache/configure-ld.sh" \
        --extra-cflags="$flags" --extra-ldflags="" \
        --disable-pthreads --enable-pthreads
elif [[ $target == windows ]]; then
    mingw=${XC_MINGW_ROOT:-${XDG_CACHE_HOME:-$HOME/.cache}/xcloud-ps5/llvm-mingw-20261104}
    [[ -d "$mingw" ]] || { echo "error: XC_MINGW_ROOT not found at $mingw" >&2; exit 1; }
    "$src/configure" "${common[@]}" \
        --enable-cross-compile --target-os=mingw32 --arch=x86_64 \
        --cross-prefix="$mingw/bin/x86_64-w64-mingw32-" --cc="$mingw/bin/x86_64-w64-mingw32-clang" \
        --enable-vulkan --enable-hwaccel=h264_vulkan,hevc_vulkan \
        --enable-d3d11va --enable-hwaccel=h264_d3d11va,hevc_d3d11va "${vkflags[@]}"
elif [[ $target == android-* ]]; then
    abi=${target#android-}
    ndk=${ANDROID_NDK_HOME:-${ANDROID_NDK_ROOT:-}}
    if [[ -z "$ndk" && -d "$HOME/Android/Sdk/ndk/27.2.12479018" ]]; then
        ndk="$HOME/Android/Sdk/ndk/27.2.12479018"
    fi
    if [[ -z "$ndk" && -d "/home/notebook-storm/Unity/Hub/Editor/6000.3.9f1/Editor/Data/PlaybackEngines/AndroidPlayer/NDK" ]]; then
        ndk="/home/notebook-storm/Unity/Hub/Editor/6000.3.9f1/Editor/Data/PlaybackEngines/AndroidPlayer/NDK"
    fi
    [[ -n "$ndk" && -d "$ndk" ]] || { echo "error: ANDROID_NDK_HOME not set or not found ($ndk)" >&2; exit 1; }
    tc=$ndk/toolchains/llvm/prebuilt/linux-x86_64/bin
    [[ -d "$tc" ]] || { echo "error: NDK toolchain not found at $tc" >&2; exit 1; }
    api=26
    cflags=("-fPIC" "-D_GNU_SOURCE")
    ldflags=()
    case $abi in
        arm64-v8a)
            arch="aarch64"
            triple="aarch64-linux-android"
            asm=(--enable-neon)
            ldflags=("-Wl,-z,max-page-size=16384")
            ;;
        armeabi-v7a)
            arch="arm"
            triple="armv7a-linux-androideabi"
            asm=(--cpu=armv7-a --enable-neon --enable-thumb)
            ;;
        x86_64)
            arch="x86_64"
            triple="x86_64-linux-android"
            asm=(--disable-x86asm)
            ldflags=("-Wl,-z,max-page-size=16384")
            ;;
        *)
            echo "error: unsupported Android ABI $abi" >&2; exit 1
            ;;
    esac
    cc="$tc/$triple$api-clang"
    cxx="$tc/$triple$api-clang++"
    ar="$tc/llvm-ar"
    nm="$tc/llvm-nm"
    ranlib="$tc/llvm-ranlib"
    strip="$tc/llvm-strip"

    "$src/configure" "${common[@]}" \
        --enable-cross-compile --target-os=android --arch="$arch" \
        --cc="$cc" --cxx="$cxx" --ar="$ar" --nm="$nm" --ranlib="$ranlib" --strip="$strip" \
        --extra-cflags="${cflags[*]}" --extra-ldflags="${ldflags[*]}" \
        "${asm[@]}"
elif [[ $target == webos ]]; then
    webos_sdk=${WEBOS_SDK:-${XDG_CACHE_HOME:-$HOME/.cache}/xcloud-ps5/webos-sdk}
    [[ -x "$webos_sdk/bin/arm-webos-linux-gnueabi-gcc" ]] || {
        echo "error: WEBOS_SDK not found at $webos_sdk" >&2
        exit 1
    }
    sysroot="$webos_sdk/arm-webos-linux-gnueabi/sysroot"
    cross="$webos_sdk/bin/arm-webos-linux-gnueabi-"
    mkdir -p "$work/tmp"
    TMPDIR="$work/tmp" "$src/configure" "${common[@]}" \
        --enable-cross-compile --target-os=linux --arch=arm --cpu=armv7-a \
        --cross-prefix="$cross" --sysroot="$sysroot" \
        --extra-cflags="-mfloat-abi=softfp -mfpu=neon -O2 -fPIC" \
        --extra-ldflags="--sysroot=$sysroot" \
        --enable-neon --disable-x86asm
elif [[ $target == ios-* ]]; then
    abi=${target#ios-}
    [[ "$abi" == arm64 ]] || { echo "error: unsupported iOS ABI $abi" >&2; exit 1; }
    sdk=$(xcrun --sdk iphoneos --show-sdk-path)
    cc=$(xcrun --sdk iphoneos --find clang)
    cxx=$(xcrun --sdk iphoneos --find clang++)
    ar=$(xcrun --sdk iphoneos --find ar)
    nm=$(xcrun --sdk iphoneos --find nm)
    ranlib=$(xcrun --sdk iphoneos --find ranlib)
    strip=$(xcrun --sdk iphoneos --find strip)
    min_ver=${IPHONEOS_DEPLOYMENT_TARGET:-15.0}
    cflags="-arch arm64 -isysroot $sdk -mios-version-min=$min_ver -fPIC"
    ldflags="-arch arm64 -isysroot $sdk -mios-version-min=$min_ver"
    "$src/configure" "${common[@]}" \
        --enable-cross-compile --target-os=darwin --arch=aarch64 \
        --cc="$cc" --cxx="$cxx" --ar="$ar" --nm="$nm" --ranlib="$ranlib" --strip="$strip" \
        --extra-cflags="$cflags" --extra-ldflags="$ldflags" \
        --enable-neon --disable-x86asm --disable-audiotoolbox
else
    vaflags=()
    if [[ $(uname -s) == Linux ]] && command -v pkg-config >/dev/null 2>&1 &&
       pkg-config --exists "libva >= 0.35.0" libva-drm; then
        # VA-API over DRM render nodes (/dev/dri/renderD*): works on Wayland,
        # X11 and Steam Deck Game Mode without pulling X11/libdrm deps.
        # cmake/deps/ffmpeg.cmake links src/media/vaapi_dlopen.c instead of
        # -lva -lva-drm so the Linux AppImage has zero DT_NEEDED on libva*.
        vaflags=(--enable-vaapi --enable-hwaccel=h264_vaapi,hevc_vaapi)
    fi
    if [[ $(uname -s) == Darwin ]]; then
        "$src/configure" "${common[@]}" --cc=clang
    else
        "$src/configure" "${common[@]}" --cc=clang --enable-vulkan --enable-hwaccel=h264_vulkan,hevc_vulkan ${vkflags[@]+"${vkflags[@]}"} ${vaflags[@]+"${vaflags[@]}"}
    fi
fi
make -j"$(sysctl -n hw.ncpu 2>/dev/null || nproc)" >/dev/null
make install >/dev/null
rm -rf "$prefix"
cp -r "$stage" "$prefix"
if [[ ($target == host || $target == windows) && -n ${vkhdr:-} && -d "$vkhdr/include/vulkan" ]]; then
    mkdir -p "$prefix/include"
    cp -r "$vkhdr/include/vulkan" "$prefix/include/"
    [[ -d "$vkhdr/include/vk_video" ]] && cp -r "$vkhdr/include/vk_video" "$prefix/include/"
fi
echo "FFmpeg installed in $prefix"

#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 RafaelNGP
# Builds, signs, verifies and packages the SINGLE UNIVERSAL Android release APK
# (arm64-v8a + armeabi-v7a + x86_64; NEVER split by ABI).
#
#   tools/android/package-apk.sh [out-dir]
#       -> <out-dir>/PSBoxCloudGaming[Android]-vX.Y.Z.apk
#       -> <out-dir>/PSBoxCloudGaming[Android]-vX.Y.Z.apk.sha256
#
# Signing credentials (never printed):
#   Environment: ANDROID_KEYSTORE_PATH, ANDROID_KEYSTORE_PASSWORD,
#                ANDROID_KEY_ALIAS (default: psbox), ANDROID_KEY_PASSWORD
#   Fallback:    android/local.properties (psbox.keystore.path,
#                psbox.keystore.password, psbox.key.alias, psbox.key.password)
set -euo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)
out=${1:-$root/build-android}
mkdir -p "$out"
out=$(cd "$out" && pwd)

fail() { echo "package-apk: $*" >&2; exit 1; }
ok() { echo "  ok  $*"; }

project=$(sed -n 's/^project(xcloud_ps5 VERSION \([0-9.]*\).*/\1/p' "$root/CMakeLists.txt")
[[ -n "$project" ]] || fail "could not read project VERSION from CMakeLists.txt"
raw_version=${XC_VERSION:-v$project}
tag="$raw_version"
[[ "$tag" == v* ]] || tag="v$tag"
version="${tag#v}"
[[ "$version" =~ ^[0-9]+\.[0-9]+\.[0-9]+$ ]] || fail "invalid version '$raw_version' (expected X.Y.Z or vX.Y.Z)"

local_props="$root/android/local.properties"
read_prop() {
    local key="$1"
    [[ -f "$local_props" ]] || return 0
    awk -F= -v k="$key" '$1 == k {sub(/^[^=]*=/, ""); print; exit}' "$local_props" | tr -d '\r'
}

# Resolve Android SDK & NDK
sdk="${ANDROID_SDK_ROOT:-${ANDROID_HOME:-$(read_prop sdk.dir)}}"
ndk="${ANDROID_NDK_HOME:-${ANDROID_NDK_ROOT:-$(read_prop ndk.dir)}}"
[[ -n "$sdk" && -d "$sdk" ]] || fail "ANDROID_SDK_ROOT not found (set env or sdk.dir in android/local.properties)"
[[ -n "$ndk" && -d "$ndk" ]] || fail "ANDROID_NDK_HOME not found (set env or ndk.dir in android/local.properties)"
export ANDROID_SDK_ROOT="$sdk"
export ANDROID_HOME="$sdk"
export ANDROID_NDK_HOME="$ndk"
export ANDROID_NDK_ROOT="$ndk"

# Resolve JDK (Gradle 8.11.1 breaks on OpenJDK 22+; fall back to Unity OpenJDK 17 if present)
java_major() {
    local bin="$1"
    [[ -x "$bin" ]] || { echo 0; return; }
    "$bin" -version 2>&1 | sed -n 's/.*version "\([0-9]*\).*/\1/p' | head -1
}

jver=0
if [[ -n "${JAVA_HOME:-}" && -x "$JAVA_HOME/bin/java" ]]; then
    jver=$(java_major "$JAVA_HOME/bin/java")
elif command -v java >/dev/null 2>&1; then
    jver=$(java_major "$(command -v java)")
fi
if (( jver == 0 || jver > 21 )); then
    unity_jdk="$(dirname "$sdk")/OpenJDK"
    if [[ -x "$unity_jdk/bin/java" ]]; then
        export JAVA_HOME="$unity_jdk"
        export PATH="$JAVA_HOME/bin:$PATH"
        jver=$(java_major "$JAVA_HOME/bin/java")
    fi
fi
(( jver >= 17 && jver <= 21 )) || fail "Java 17-21 required for Gradle 8.11.1 (found major version: ${jver:-none})"
ok "SDK: $sdk | NDK: $ndk | JDK: $jver"

# Require release signing credentials — never silently ship an unsigned release APK
ks_path="${ANDROID_KEYSTORE_PATH:-$(read_prop psbox.keystore.path)}"
[[ -n "$ks_path" ]] || ks_path="$root/android/keystore/psbox-release.jks"
if [[ "$ks_path" != /* ]]; then
    ks_path="$root/android/app/$ks_path"
fi
ks_pass="${ANDROID_KEYSTORE_PASSWORD:-$(read_prop psbox.keystore.password)}"
k_alias="${ANDROID_KEY_ALIAS:-$(read_prop psbox.key.alias)}"
[[ -n "$k_alias" ]] || k_alias="psbox"
k_pass="${ANDROID_KEY_PASSWORD:-$(read_prop psbox.key.password)}"

[[ -f "$ks_path" ]] || fail "release keystore not found at $ks_path"
[[ -n "$ks_pass" && -n "$k_pass" ]] || fail "release signing passwords missing (set ANDROID_KEYSTORE_PASSWORD and ANDROID_KEY_PASSWORD, or psbox.keystore.password/psbox.key.password in android/local.properties)"
export ANDROID_KEYSTORE_PATH="$ks_path"
export ANDROID_KEYSTORE_PASSWORD="$ks_pass"
export ANDROID_KEY_ALIAS="$k_alias"
export ANDROID_KEY_PASSWORD="$k_pass"
ok "release keystore located (alias: $k_alias)"

# Build universal APK (NO -Pandroid.injected.build.abi)
echo "== building universal Android release APK ($tag)"
(cd "$root/android" && ./gradlew :app:assembleRelease --no-daemon)

src_apk="$root/android/app/build/outputs/apk/release/app-release.apk"
[[ -s "$src_apk" ]] || fail "expected signed release APK at $src_apk (check Gradle signing config)"
ok "built $src_apk ($(du -h "$src_apk" | cut -f1))"

# Verify APK invariants
echo "== verifying universal APK invariants"
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT

for abi in arm64-v8a armeabi-v7a x86_64; do
    unzip -Z1 "$src_apk" | grep -qx "lib/$abi/libmain.so" || fail "missing ABI library lib/$abi/libmain.so (must be universal APK)"
done
ok "all 3 ABIs present (arm64-v8a, armeabi-v7a, x86_64)"

zipalign_bin=$(ls -1 "$sdk"/build-tools/*/zipalign 2>/dev/null | sort -V | tail -n1 || true)
if [[ -x "${zipalign_bin:-}" ]]; then
    "$zipalign_bin" -c -P 16 -v 4 "$src_apk" >/dev/null || fail "APK failed 16 KB zipalign check"
    ok "zipalign 16 KB page alignment passed"
fi

unzip -q "$src_apk" "lib/*/*.so" -d "$work/apk-libs"
for so in "$work"/apk-libs/lib/arm64-v8a/*.so "$work"/apk-libs/lib/x86_64/*.so; do
    aligns=$(readelf -l -W "$so" | awk '/^[[:space:]]*LOAD[[:space:]]/ {print $NF}')
    [[ -n "$aligns" ]] || fail "binary $so has no LOAD segments"
    for align in $aligns; do
        if [[ "$align" != "0x4000" && "$align" != "0x10000" ]]; then
            fail "binary $so LOAD segment not 16 KB page-aligned (alignment: $align)"
        fi
    done
done
ok "all 64-bit shared libraries are 16 KB page-aligned"

for sym in SDL_main Java_com_rafaelngp_psbox_MainActivity_setWatchdogSuspended Java_com_rafaelngp_psbox_SmartGlassActivity_nativeSetSecondaryAttached; do
    nm -D --defined-only "$work/apk-libs/lib/arm64-v8a/libmain.so" | grep -q " $sym$" ||
        fail "missing required exported JNI/entry symbol $sym in libmain.so"
done
ok "required JNI/entry symbols exported in libmain.so"

apksigner_bin=$(ls -1 "$sdk"/build-tools/*/apksigner 2>/dev/null | sort -V | tail -n1 || true)
if [[ -x "${apksigner_bin:-}" ]]; then
    "$apksigner_bin" verify --print-certs "$src_apk" >/dev/null || fail "apksigner verification failed"
    ok "APK signature verified via apksigner"
fi

apk_name="PSBoxCloudGaming[Android]-$tag.apk"
cp -f "$src_apk" "$out/$apk_name"
(cd "$out" && sha256sum "$apk_name" > "$apk_name.sha256" && sha256sum -c "$apk_name.sha256")
ok "packaged $out/$apk_name ($(du -h "$out/$apk_name" | cut -f1))"

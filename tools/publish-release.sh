#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 RafaelNGP
#
# Master Release Publisher - 9-Platform Automation (Default) & Tri-Platform Core
#
# Workflow:
#   1. Runs tools/release.sh to build PS5, PS4 (and Android when local signing
#      credentials exist or --local-android is passed), with security/hygiene checks.
#   2. Verifies docs/notes.md (or notes.md) is bilingual and up to date.
#   3. Tags the commit and pushes to origin.
#   4. Creates GitHub release with PS5, PS4 (and local Android if built) using
#      glob-escaped [[]Platform] paths and #PSBoxCloudGaming[Platform] labels.
#   5. Monitors GitHub Actions for Linux AppImage (release-linux.yml) and, in
#      default 9-platform mode, Windows/macOS/iOS/Switch/webOS/Android
#      (release-platforms.yml).
#   6. Signs the Linux AppImage with the local ECDSA key, uploads the named
#      AppImage + .sha256 + .sig, and removes the intermediate CI assets.
#   7. Executes tools/release-verify.sh --verify-sigs [--all-platforms].
#
# Usage:
#   tools/publish-release.sh <X.Y.Z> [--skip-build] [--yes] [--tri-platform] [--local-android] [--timeout <secs>]
#
set -euo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
cd "$root"

raw_version="${1:?usage: tools/publish-release.sh <X.Y.Z> [--skip-build] [--yes] [--tri-platform] [--local-android] [--timeout <secs>]}"
shift || true

skip_build=0
auto_confirm=0
all_platforms=1
local_android=0
timeout_secs=1800

while [[ $# -gt 0 ]]; do
    case "$1" in
        --skip-build) skip_build=1 ;;
        --yes|-y) auto_confirm=1 ;;
        --tri-platform) all_platforms=0 ;;
        --local-android) local_android=1 ;;
        --timeout)
            shift
            timeout_secs="${1:?--timeout requires seconds}"
            ;;
        --timeout=*) timeout_secs="${1#--timeout=}" ;;
        *) echo "warning: unknown argument '$1'" >&2 ;;
    esac
    shift || true
done

version="${raw_version#v}"
tag="v$version"
out="$root/build-ps5/release-$tag"

RED='\033[0;31m'
GREEN='\033[0;32m'
YELLOW='\033[1;33m'
BLUE='\033[0;34m'
BOLD='\033[1m'
NC='\033[0m'

mode_label="9-Platform (PS5, PS4, Linux, Windows, macOS, Android, iOS, Switch, webOS)"
if [[ $all_platforms -eq 0 ]]; then
    mode_label="Tri-Platform Core (PS5, PS4, Linux)"
fi

echo -e "${BOLD}${BLUE}======================================================${NC}"
echo -e "${BOLD}${BLUE}  PSBox Cloud Gaming: Release Publisher               ${NC}"
echo -e "${BOLD}${BLUE}  Target: $tag${NC}"
echo -e "${BOLD}${BLUE}  Mode:   $mode_label${NC}"
echo -e "${BOLD}${BLUE}======================================================${NC}"

# Detect local Android release signing credentials (never printed)
has_local_android_creds() {
    local props="$root/android/local.properties"
    local read_prop
    read_prop() {
        [[ -f "$props" ]] || return 0
        awk -F= -v k="$1" '$1 == k {sub(/^[^=]*=/, ""); print; exit}' "$props" | tr -d '\r'
    }
    local ks="${ANDROID_KEYSTORE_PATH:-$(read_prop psbox.keystore.path)}"
    [[ -n "$ks" ]] || ks="$root/android/keystore/psbox-release.jks"
    [[ "$ks" == /* ]] || ks="$root/android/app/$ks"
    local ksp="${ANDROID_KEYSTORE_PASSWORD:-$(read_prop psbox.keystore.password)}"
    local kp="${ANDROID_KEY_PASSWORD:-$(read_prop psbox.key.password)}"
    [[ -f "$ks" && -n "$ksp" && -n "$kp" ]]
}

# Check release notes (prefer docs/notes.md, fall back to notes.md)
notes_file="$root/docs/notes.md"
[[ -f "$notes_file" ]] || notes_file="$root/notes.md"
[[ -f "$notes_file" ]] || { echo -e "${RED}error: docs/notes.md (or notes.md) not found${NC}" >&2; exit 1; }
grep -q "<!-- LANG:EN -->" "$notes_file" || { echo -e "${RED}error: $notes_file missing <!-- LANG:EN -->${NC}" >&2; exit 1; }
grep -q "<!-- LANG:PT -->" "$notes_file" || { echo -e "${RED}error: $notes_file missing <!-- LANG:PT -->${NC}" >&2; exit 1; }

# Determine whether to build Android locally in Phase 1
build_android_local=0
if [[ $local_android -eq 1 ]]; then
    build_android_local=1
elif [[ $all_platforms -eq 1 ]] && has_local_android_creds; then
    build_android_local=1
fi

# Phase 1: Build & Package local targets (PS5 + PS4 [+ optional Android])
if [[ $skip_build -eq 0 ]]; then
    echo
    release_args=("$version" "$out")
    if [[ $build_android_local -eq 1 ]]; then
        echo -e "${BOLD}Phase 1: Building and packaging PS5, PS4, and universal Android APK...${NC}"
        release_args+=(--android)
    else
        echo -e "${BOLD}Phase 1: Building and packaging PS5 and PS4...${NC}"
    fi
    tools/release.sh "${release_args[@]}"
else
    echo
    echo -e "${YELLOW}Phase 1: Skipping build (reusing $out)...${NC}"
fi

# Verify mandatory local artifacts exist
[[ -s "$out/PPSA99810.zip" ]] || { echo -e "${RED}error: $out/PPSA99810.zip missing${NC}" >&2; exit 1; }
[[ -s "$out/PPSA99810.zip.sha256" ]] || { echo -e "${RED}error: $out/PPSA99810.zip.sha256 missing${NC}" >&2; exit 1; }
[[ -s "$out/PPSA99810.zip.sig" ]] || { echo -e "${RED}error: $out/PPSA99810.zip.sig missing${NC}" >&2; exit 1; }
[[ -s "$out/PSBoxCloudGaming[PS5]-$tag.zip" ]] || { echo -e "${RED}error: $out/PSBoxCloudGaming[PS5]-$tag.zip missing${NC}" >&2; exit 1; }
[[ -s "$out/PSBoxCloudGaming[PS5]-$tag.zip.sha256" ]] || { echo -e "${RED}error: $out/PSBoxCloudGaming[PS5]-$tag.zip.sha256 missing${NC}" >&2; exit 1; }
[[ -s "$out/PSBoxCloudGaming[PS5]-$tag.zip.sig" ]] || { echo -e "${RED}error: $out/PSBoxCloudGaming[PS5]-$tag.zip.sig missing${NC}" >&2; exit 1; }
ps4_pkg="$out/PSBoxCloudGaming[PS4]-$tag.pkg"
[[ -s "$ps4_pkg" ]] || { echo -e "${RED}error: $ps4_pkg missing${NC}" >&2; exit 1; }
[[ -s "$ps4_pkg.sha256" ]] || { echo -e "${RED}error: $ps4_pkg.sha256 missing${NC}" >&2; exit 1; }

android_apk="$out/PSBoxCloudGaming[Android]-$tag.apk"
have_local_android=0
if [[ -s "$android_apk" && -s "$android_apk.sha256" ]]; then
    have_local_android=1
fi

echo
echo -e "${GREEN}Local artifacts for PS5 and PS4$([[ $have_local_android -eq 1 ]] && echo ' and Android') are ready and validated.${NC}"

# Confirmation prompt
if [[ $auto_confirm -eq 0 ]]; then
    echo
    read -rp "Publish release $tag to GitHub now? [y/N] " confirm
    if [[ ! "$confirm" =~ ^[yY]([eE][sS])?$ ]]; then
        echo "Aborted by user."
        exit 0
    fi
fi

# Phase 2: Git Tag
echo
echo -e "${BOLD}Phase 2: Tagging and pushing $tag...${NC}"
if git rev-parse -q --verify "refs/tags/$tag" >/dev/null; then
    echo "Note: tag $tag already exists locally."
else
    git tag -a "$tag" -m "PSBox Cloud Gaming $tag"
fi
git push origin "$tag"

# Phase 3: GitHub Release Creation (escape '[' as '[[]' for gh Go-globbing, keep literal #label)
echo
echo -e "${BOLD}Phase 3: Creating GitHub Release $tag with local assets...${NC}"
initial_assets=(
    "$out/PPSA99810.zip"
    "$out/PPSA99810.zip.sha256"
    "$out/PPSA99810.zip.sig"
    "$out/PSBoxCloudGaming[[]PS5]-$tag.zip#PSBoxCloudGaming[PS5]-$tag.zip"
    "$out/PSBoxCloudGaming[[]PS5]-$tag.zip.sha256#PSBoxCloudGaming[PS5]-$tag.zip.sha256"
    "$out/PSBoxCloudGaming[[]PS5]-$tag.zip.sig#PSBoxCloudGaming[PS5]-$tag.zip.sig"
    "$out/PSBoxCloudGaming[[]PS4]-$tag.pkg#PSBoxCloudGaming[PS4]-$tag.pkg"
    "$out/PSBoxCloudGaming[[]PS4]-$tag.pkg.sha256#PSBoxCloudGaming[PS4]-$tag.pkg.sha256"
)
if [[ $have_local_android -eq 1 ]]; then
    initial_assets+=(
        "$out/PSBoxCloudGaming[[]Android]-$tag.apk#PSBoxCloudGaming[Android]-$tag.apk"
        "$out/PSBoxCloudGaming[[]Android]-$tag.apk.sha256#PSBoxCloudGaming[Android]-$tag.apk.sha256"
    )
fi

gh release create "$tag" \
    "${initial_assets[@]}" \
    --target "$(git rev-parse HEAD)" \
    --title "PSBox Cloud Gaming $tag" \
    --notes-file "$notes_file" 2>/dev/null || {
    echo "Release $tag might already exist; updating assets..."
    gh release upload "$tag" "${initial_assets[@]}" --clobber
    gh release edit "$tag" --notes-file "$notes_file"
}

# Phase 4: Wait for CI builds (Linux + optionally Windows, macOS, iOS, Switch, webOS, Android)
echo
echo -e "${BOLD}Phase 4: Waiting for GitHub Actions release builds...${NC}"
linux_name="PSBox-$tag-linux-x86_64.AppImage"
named_linux="PSBoxCloudGaming[Linux]-$tag.AppImage"
elapsed=0
interval=20

has_asset_pattern() {
    local json="$1"
    local pattern="$2"
    echo "$json" | jq -r '.assets[] | select(.state == "uploaded") | .name' | grep -Eq "$pattern"
}

platforms_run_done() {
    local run_json
    run_json=$(gh run list --workflow release-platforms.yml --limit 10 --json status,conclusion,displayTitle,event,headBranch 2>/dev/null || echo '[]')
    echo "$run_json" | jq -r --arg t "$tag" '
        [.[] | select((.displayTitle // "" | contains($t)) or .headBranch == $t)] |
        if length == 0 then "pending" else (.[0].status + ":" + (.[0].conclusion // "")) end
    '
}

while true; do
    assets_json=$(gh release view "$tag" --json assets 2>/dev/null || echo '{"assets":[]}')
    linux_ready=0
    linux_already_named=0
    if has_asset_pattern "$assets_json" "^PSBox-${tag}-linux-x86_64\.AppImage$"; then
        linux_ready=1
    elif has_asset_pattern "$assets_json" "^PSBoxCloudGaming(\[Linux\]|\.Linux\.)-${tag}\.AppImage$"; then
        linux_ready=1
        linux_already_named=1
    fi

    if [[ $all_platforms -eq 0 ]]; then
        if [[ $linux_ready -eq 1 ]]; then
            echo -e "${GREEN}Linux AppImage is uploaded on GitHub.${NC}"
            break
        fi
        status_line="waiting: Linux"
    else
        missing=()
        [[ $linux_ready -eq 1 ]] || missing+=("Linux")
        has_asset_pattern "$assets_json" "^PSBoxCloudGaming(\[Windows\]|\.Windows\.)-${tag}\.zip$" || missing+=("Windows")
        has_asset_pattern "$assets_json" "^PSBoxCloudGaming(\[macOS\]|\.macOS\.)-${tag}\.zip$" || missing+=("macOS")
        has_asset_pattern "$assets_json" "^PSBoxCloudGaming(\[iOS\]|\.iOS\.)-${tag}\.ipa$" || missing+=("iOS")
        has_asset_pattern "$assets_json" "^PSBoxCloudGaming(\[Switch\]|\.Switch\.)-${tag}\.nro$" || missing+=("Switch")
        has_asset_pattern "$assets_json" "^PSBoxCloudGaming(\[webOS\]|\.webOS\.)-${tag}\.ipk$" || missing+=("webOS")
        has_android=0
        if has_asset_pattern "$assets_json" "^PSBoxCloudGaming(\[Android\]|\.Android\.)-${tag}\.apk$"; then
            has_android=1
        fi

        wf_state=$(platforms_run_done)
        if [[ ${#missing[@]} -eq 0 ]]; then
            if [[ $has_android -eq 1 || "$wf_state" == completed:* ]]; then
                echo -e "${GREEN}All CI platform builds are uploaded on GitHub!${NC}"
                if [[ $has_android -eq 0 ]]; then
                    echo -e "${YELLOW}warning: PSBoxCloudGaming[Android]-$tag.apk was not uploaded (CI signing secrets may not be configured). Build and attach locally with: tools/android/package-apk.sh${NC}"
                fi
                break
            fi
            status_line="waiting: Android / release-platforms.yml ($wf_state)"
        else
            if [[ "$wf_state" == completed:* && $linux_ready -eq 1 ]]; then
                echo -e "${YELLOW}warning: release-platforms.yml completed ($wf_state), but missing: ${missing[*]}${NC}"
                break
            fi
            status_line="waiting: ${missing[*]} (release-platforms.yml: $wf_state)"
        fi
    fi

    if (( elapsed >= timeout_secs )); then
        echo -e "${RED}Timed out waiting for CI release assets after $((timeout_secs / 60)) minutes!${NC}" >&2
        echo "Check workflows and resume:" >&2
        echo "  gh run list --workflow release-linux.yml" >&2
        echo "  gh run list --workflow release-platforms.yml" >&2
        echo "  tools/desktop/sign-linux-release.sh $tag" >&2
        echo "  tools/release-verify.sh $tag --verify-sigs$([[ $all_platforms -eq 1 ]] && echo ' --all-platforms')" >&2
        exit 1
    fi

    echo "  [${elapsed}s] $status_line"
    sleep "$interval"
    elapsed=$((elapsed + interval))
done

# Phase 5: Cryptographic Signature and Named Linux Asset (preserving .sig!)
if [[ ${linux_already_named:-0} -eq 0 ]]; then
    echo
    echo -e "${BOLD}Phase 5: Signing Linux AppImage with local release key and setting labels...${NC}"
    tools/desktop/sign-linux-release.sh "$tag"

    work_linux=$(mktemp -d)
    gh release download "$tag" -p "$linux_name" -p "$linux_name.sig" -D "$work_linux"
    if [[ -s "$work_linux/$linux_name" && -s "$work_linux/$linux_name.sig" ]]; then
        cp -f "$work_linux/$linux_name" "$work_linux/$named_linux"
        cp -f "$work_linux/$linux_name.sig" "$work_linux/$named_linux.sig"
        (cd "$work_linux" && sha256sum "$named_linux" > "$named_linux.sha256")
        gh release upload "$tag" \
            "$work_linux/PSBoxCloudGaming[[]Linux]-$tag.AppImage#PSBoxCloudGaming[Linux]-$tag.AppImage" \
            "$work_linux/PSBoxCloudGaming[[]Linux]-$tag.AppImage.sha256#PSBoxCloudGaming[Linux]-$tag.AppImage.sha256" \
            "$work_linux/PSBoxCloudGaming[[]Linux]-$tag.AppImage.sig#PSBoxCloudGaming[Linux]-$tag.AppImage.sig" \
            --clobber

        # Remove intermediate un-named CI assets so Linux is not duplicated
        gh release delete-asset "$tag" "$linux_name" -y 2>/dev/null || true
        gh release delete-asset "$tag" "$linux_name.sha256" -y 2>/dev/null || true
        gh release delete-asset "$tag" "$linux_name.sig" -y 2>/dev/null || true
    else
        rm -rf "$work_linux"
        echo -e "${RED}error: failed to download signed Linux AppImage + .sig${NC}" >&2
        exit 1
    fi
    rm -rf "$work_linux"
else
    echo
    echo -e "${GREEN}Phase 5: Named Linux AppImage already uploaded on $tag.${NC}"
fi

# Phase 6: Final Audit
echo
echo -e "${BOLD}Phase 6: Executing final release audit...${NC}"
verify_args=("$tag" --verify-sigs)
[[ $all_platforms -eq 1 ]] && verify_args+=(--all-platforms)
tools/release-verify.sh "${verify_args[@]}"

echo
echo -e "${BOLD}${GREEN}======================================================${NC}"
echo -e "${BOLD}${GREEN}  RELEASE $tag PUBLISHED AND VERIFIED SUCCESSFULLY!   ${NC}"
echo -e "${BOLD}${GREEN}  Mode: $mode_label${NC}"
echo -e "${BOLD}${GREEN}======================================================${NC}"

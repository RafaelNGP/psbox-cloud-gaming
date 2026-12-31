#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 RafaelNGP
#
# Release Verifier - Enforces the Tri-Platform Mandatory Core (10 assets:
# PS5, PS4, Linux) and optionally all 9 platforms (23 assets):
#
#   Core mandatory (always enforced):
#     1. PSBoxCloudGaming[PS5]-vX.Y.Z.zip
#     2. PSBoxCloudGaming[PS5]-vX.Y.Z.zip.sig
#     3. PSBoxCloudGaming[PS5]-vX.Y.Z.zip.sha256
#     4. PPSA99810.zip
#     5. PPSA99810.zip.sig
#     6. PPSA99810.zip.sha256
#     7. PSBoxCloudGaming[PS4]-vX.Y.Z.pkg
#     8. PSBoxCloudGaming[PS4]-vX.Y.Z.pkg.sha256
#     9. PSBoxCloudGaming[Linux]-vX.Y.Z.AppImage
#    10. PSBoxCloudGaming[Linux]-vX.Y.Z.AppImage.sha256
#
#   Extended 9-platform assets (verified if present; required with --all-platforms):
#    11. PSBoxCloudGaming[Linux]-vX.Y.Z.AppImage.sig
#    12. PSBoxCloudGaming[Windows]-vX.Y.Z.zip
#    13. PSBoxCloudGaming[Windows]-vX.Y.Z.zip.sha256
#    14. PSBoxCloudGaming[macOS]-vX.Y.Z.zip
#    15. PSBoxCloudGaming[macOS]-vX.Y.Z.zip.sha256
#    16. PSBoxCloudGaming[Android]-vX.Y.Z.apk
#    17. PSBoxCloudGaming[Android]-vX.Y.Z.apk.sha256
#    18. PSBoxCloudGaming[iOS]-vX.Y.Z.ipa
#    19. PSBoxCloudGaming[iOS]-vX.Y.Z.ipa.sha256
#    20. PSBoxCloudGaming[Switch]-vX.Y.Z.nro
#    21. PSBoxCloudGaming[Switch]-vX.Y.Z.nro.sha256
#    22. PSBoxCloudGaming[webOS]-vX.Y.Z.ipk
#    23. PSBoxCloudGaming[webOS]-vX.Y.Z.ipk.sha256
#
# Usage:
#   tools/release-verify.sh <vX.Y.Z|X.Y.Z> [--verify-sigs] [--all-platforms|--9-platforms]
#
set -euo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
raw_tag=""
verify_sigs=0
all_platforms=0

for arg in "$@"; do
    case "$arg" in
        --verify-sigs) verify_sigs=1 ;;
        --all-platforms|--9-platforms) all_platforms=1 ;;
        -h|--help)
            echo "usage: tools/release-verify.sh <vX.Y.Z|X.Y.Z> [--verify-sigs] [--all-platforms|--9-platforms]"
            exit 0
            ;;
        -*)
            echo "error: unknown flag '$arg'" >&2
            exit 1
            ;;
        *)
            [[ -z "$raw_tag" ]] || { echo "error: unexpected argument '$arg'" >&2; exit 1; }
            raw_tag="$arg"
            ;;
    esac
done
[[ -n "$raw_tag" ]] || { echo "usage: tools/release-verify.sh <vX.Y.Z|X.Y.Z> [--verify-sigs] [--all-platforms|--9-platforms]" >&2; exit 1; }

tag="$raw_tag"
[[ "$tag" == v* ]] || tag="v$tag"
version="${tag#v}"

RED='\033[0;31m'
GREEN='\033[0;32m'
YELLOW='\033[1;33m'
BLUE='\033[0;34m'
BOLD='\033[1m'
NC='\033[0m'

pass() { echo -e "  [${GREEN}✓${NC}] $*"; }
warn() { echo -e "  [${YELLOW}!${NC}] $*"; }
fail() { echo -e "  [${RED}✗${NC}] $*"; }

mode_name="Tri-Platform Standard"
[[ $all_platforms -eq 1 ]] && mode_name="9-Platform Standard (23 Assets)"
echo -e "${BOLD}${BLUE}=== Verifying Release $tag ($mode_name) ===${NC}"

# Fetch release metadata from GitHub
json=$(gh release view "$tag" --json tagName,isDraft,isPrerelease,body,assets 2>&1) || {
    echo -e "${RED}Error: Release $tag not found on GitHub or gh CLI failed.${NC}" >&2
    echo "$json" >&2
    exit 1
}

# 1. Draft / Pre-release check
is_draft=$(echo "$json" | jq -r '.isDraft')
if [[ "$is_draft" == "true" ]]; then
    fail "Release $tag is marked as DRAFT"
    exit 1
fi
pass "Release $tag is published (not draft)"

# 2. Bilingual Release Notes Check
body=$(echo "$json" | jq -r '.body // ""')
errors=0
warnings=0

if grep -q "<!-- LANG:EN -->" <<<"$body" && grep -q "<!-- LANG:PT -->" <<<"$body"; then
    pass "Release notes: Bilingual markers (EN/PT) present"
else
    warn "Release notes: Missing <!-- LANG:EN --> or <!-- LANG:PT --> markers"
    warnings=$((warnings + 1))
fi

if grep -q "Attached Files (English)" <<<"$body" && grep -q "Arquivos Anexados (Português)" <<<"$body"; then
    pass "Release notes: Standard Attached Files tables (EN/PT) present"
else
    fail "Release notes: Missing 'Attached Files (English)' or 'Arquivos Anexados (Português)' table"
    errors=$((errors + 1))
fi

if [[ $all_platforms -eq 1 ]]; then
    missing_docs=()
    for plat in "PlayStation 5" "PlayStation 4" "Linux" "Windows" "macOS" "Android" "iOS" "Switch" "webOS"; do
        grep -iq "$plat" <<<"$body" || missing_docs+=("$plat")
    done
    if [[ ${#missing_docs[@]} -eq 0 ]]; then
        pass "Release notes: Installation instructions mention all 9 platforms"
    else
        warn "Release notes: Missing mentions for: ${missing_docs[*]}"
        warnings=$((warnings + 1))
    fi
else
    if grep -iq "PlayStation 5" <<<"$body" && grep -iq "PlayStation 4" <<<"$body" && grep -iq "Linux" <<<"$body"; then
        pass "Release notes: Installation instructions present for PS5, PS4, and Linux"
    else
        warn "Release notes: Missing explicit installation instructions for all 3 core platforms"
        warnings=$((warnings + 1))
    fi
fi

# Parse assets
asset_names=$(echo "$json" | jq -r '.assets[].name')

find_asset() {
    local pattern="$1"
    echo "$asset_names" | grep -E "$pattern" | head -1 || true
}

get_asset_size() {
    local name="$1"
    echo "$json" | jq -r --arg n "$name" '.assets[] | select(.name == $n) | .size // 0'
}

get_asset_state() {
    local name="$1"
    echo "$json" | jq -r --arg n "$name" '.assets[] | select(.name == $n) | .state // ""'
}

check_file() {
    local label="$1"
    local pattern="$2"
    local min_size="$3"
    local required="${4:-1}"
    local asset
    asset=$(find_asset "$pattern")
    if [[ -n "$asset" ]]; then
        local sz st mb
        sz=$(get_asset_size "$asset")
        st=$(get_asset_state "$asset")
        mb=$(awk -v s="$sz" 'BEGIN { printf "%.2f", s / 1048576 }')
        if (( sz >= min_size )) && [[ "$st" == "uploaded" ]]; then
            pass "$asset ($mb MB, state: $st)"
            return 0
        else
            fail "$asset is too small or incomplete ($sz bytes, state: $st)"
            errors=$((errors + 1))
            return 1
        fi
    else
        if [[ "$required" == "1" ]]; then
            fail "$label is MISSING (matching pattern: $pattern)"
            errors=$((errors + 1))
        else
            warn "$label is not attached (optional in tri-platform mode)"
            warnings=$((warnings + 1))
        fi
        return 0
    fi
}

echo
echo -e "${BOLD}Target 1: PlayStation 5 (PS5) - Named Package & In-App Updater Canonical${NC}"
check_file "PSBoxCloudGaming[PS5]-$tag.zip" "^PSBoxCloudGaming(\[PS5\]|\.PS5\.)-v${version}\.zip$" 10000000 1
check_file "PSBoxCloudGaming[PS5]-$tag.zip.sig" "^PSBoxCloudGaming(\[PS5\]|\.PS5\.)-v${version}\.zip\.sig$" 60 1
check_file "PSBoxCloudGaming[PS5]-$tag.zip.sha256" "^PSBoxCloudGaming(\[PS5\]|\.PS5\.)-v${version}\.zip\.sha256$" 60 1
check_file "PPSA99810.zip (canonical)" '^PPSA99810\.zip$' 10000000 1
check_file "PPSA99810.zip.sig (canonical)" '^PPSA99810\.zip\.sig$' 60 1
check_file "PPSA99810.zip.sha256 (canonical)" '^PPSA99810\.zip\.sha256$' 60 1

echo
echo -e "${BOLD}Target 2: PlayStation 4 (PS4) - FPKG & Checksum${NC}"
check_file "PSBoxCloudGaming[PS4]-$tag.pkg" "^(PSBoxCloudGaming(\[PS4\]|\.PS4\.)-v${version}\.pkg|PSBoxCloudGaming-v${version}-ps4\.pkg)$" 5000000 1
check_file "PSBoxCloudGaming[PS4]-$tag.pkg.sha256" "^(PSBoxCloudGaming(\[PS4\]|\.PS4\.)-v${version}\.pkg\.sha256|PSBoxCloudGaming-v${version}-ps4\.pkg\.sha256)$" 60 1

echo
echo -e "${BOLD}Target 3: Linux Desktop & Steam Deck - AppImage, Checksum & Signature${NC}"
check_file "PSBoxCloudGaming[Linux]-$tag.AppImage" "^(PSBoxCloudGaming(\[Linux\]|\.Linux\.)-v${version}\.AppImage|PSBox-v${version}-linux-x86_64\.AppImage)$" 4000000 1
check_file "PSBoxCloudGaming[Linux]-$tag.AppImage.sha256" "^(PSBoxCloudGaming(\[Linux\]|\.Linux\.)-v${version}\.AppImage\.sha256|PSBox-v${version}-linux-x86_64\.AppImage\.sha256)$" 60 1
check_file "PSBoxCloudGaming[Linux]-$tag.AppImage.sig" "^(PSBoxCloudGaming(\[Linux\]|\.Linux\.)-v${version}\.AppImage\.sig|PSBox-v${version}-linux-x86_64\.AppImage\.sig)$" 60 "$all_platforms"

echo
echo -e "${BOLD}Target 4: Windows Portable (x86_64)${NC}"
check_file "PSBoxCloudGaming[Windows]-$tag.zip" "^PSBoxCloudGaming(\[Windows\]|\.Windows\.)-v${version}\.zip$" 4000000 "$all_platforms"
check_file "PSBoxCloudGaming[Windows]-$tag.zip.sha256" "^PSBoxCloudGaming(\[Windows\]|\.Windows\.)-v${version}\.zip\.sha256$" 60 "$all_platforms"

echo
echo -e "${BOLD}Target 5: macOS Apple Silicon (arm64)${NC}"
check_file "PSBoxCloudGaming[macOS]-$tag.zip" "^PSBoxCloudGaming(\[macOS\]|\.macOS\.)-v${version}\.zip$" 4000000 "$all_platforms"
check_file "PSBoxCloudGaming[macOS]-$tag.zip.sha256" "^PSBoxCloudGaming(\[macOS\]|\.macOS\.)-v${version}\.zip\.sha256$" 60 "$all_platforms"

echo
echo -e "${BOLD}Target 6: Android Universal APK (arm64-v8a + armeabi-v7a + x86_64)${NC}"
check_file "PSBoxCloudGaming[Android]-$tag.apk" "^PSBoxCloudGaming(\[Android\]|\.Android\.)-v${version}\.apk$" 10000000 "$all_platforms"
check_file "PSBoxCloudGaming[Android]-$tag.apk.sha256" "^PSBoxCloudGaming(\[Android\]|\.Android\.)-v${version}\.apk\.sha256$" 60 "$all_platforms"

echo
echo -e "${BOLD}Target 7: iOS arm64 (Experimental Sideload IPA)${NC}"
check_file "PSBoxCloudGaming[iOS]-$tag.ipa" "^PSBoxCloudGaming(\[iOS\]|\.iOS\.)-v${version}\.ipa$" 4000000 "$all_platforms"
check_file "PSBoxCloudGaming[iOS]-$tag.ipa.sha256" "^PSBoxCloudGaming(\[iOS\]|\.iOS\.)-v${version}\.ipa\.sha256$" 60 "$all_platforms"

echo
echo -e "${BOLD}Target 8: Nintendo Switch Homebrew (NRO)${NC}"
check_file "PSBoxCloudGaming[Switch]-$tag.nro" "^PSBoxCloudGaming(\[Switch\]|\.Switch\.)-v${version}\.nro$" 4000000 "$all_platforms"
check_file "PSBoxCloudGaming[Switch]-$tag.nro.sha256" "^PSBoxCloudGaming(\[Switch\]|\.Switch\.)-v${version}\.nro\.sha256$" 60 "$all_platforms"

echo
echo -e "${BOLD}Target 9: LG webOS TV Homebrew (IPK)${NC}"
check_file "PSBoxCloudGaming[webOS]-$tag.ipk" "^PSBoxCloudGaming(\[webOS\]|\.webOS\.)-v${version}\.ipk$" 4000000 "$all_platforms"
check_file "PSBoxCloudGaming[webOS]-$tag.ipk.sha256" "^PSBoxCloudGaming(\[webOS\]|\.webOS\.)-v${version}\.ipk\.sha256$" 60 "$all_platforms"

# Hygiene check: ensure no intermediate CI Linux artifacts remain on the release
echo
echo -e "${BOLD}Duplicate / Intermediate CI Asset Hygiene Check${NC}"
ci_dupes=$(echo "$asset_names" | grep -E "^PSBox-v${version}-linux-x86_64\.AppImage(\.sha256|\.sig)?$" || true)
if [[ -n "$ci_dupes" ]]; then
    while IFS= read -r d; do
        fail "Intermediate CI asset should be removed: $d"
        errors=$((errors + 1))
    done <<<"$ci_dupes"
else
    pass "No intermediate PSBox-v$version-linux-x86_64.* CI duplicates attached"
fi

# Audit every attached versioned asset across all platforms so a stale artifact
# (e.g. an older vX.Y.Z-1 APK) can never slip into release $tag.
echo
echo -e "${BOLD}Cross-Platform Version Tag Consistency Audit${NC}"
version_mismatches=0
while IFS= read -r asset_name; do
    [[ -z "$asset_name" ]] && continue
    if [[ "$asset_name" =~ [-_]v?([0-9]+\.[0-9]+\.[0-9]+)([._-]|$) ]]; then
        asset_ver="${BASH_REMATCH[1]}"
        if [[ "$asset_ver" != "$version" ]]; then
            fail "Attached asset '$asset_name' has version v$asset_ver (expected $tag)"
            errors=$((errors + 1))
            version_mismatches=$((version_mismatches + 1))
        fi
    fi
done <<<"$asset_names"
if [[ $version_mismatches -eq 0 ]]; then
    pass "All versioned release assets match $tag"
fi

# Optional cryptographic signature verification (runs whenever --verify-sigs is passed)
if [[ $verify_sigs -eq 1 ]]; then
    echo
    echo -e "${BOLD}Cryptographic Signature Verification${NC}"
    work=$(mktemp -d)
    trap 'rm -rf "$work"' EXIT

    # Extract public key from updater.cpp
    pubkey="$work/pubkey.pem"
    awk '/BEGIN PUBLIC KEY/,/END PUBLIC KEY/' "$root/src/app/updater.cpp" | sed 's/^[[:space:]]*"//; s/\\n".*//' > "$pubkey"

    if [[ -s "$pubkey" ]]; then
        # Verify PS5 signature
        if gh release download "$tag" -p "PPSA99810.zip" -p "PPSA99810.zip.sig" -D "$work" >/dev/null 2>&1; then
            if openssl dgst -sha256 -verify "$pubkey" -signature "$work/PPSA99810.zip.sig" "$work/PPSA99810.zip" >/dev/null 2>&1; then
                pass "PS5 package (PPSA99810.zip) cryptographic signature verified"
            else
                fail "PS5 package signature DOES NOT verify against updater.cpp public key!"
                errors=$((errors + 1))
            fi
        else
            fail "Could not download PPSA99810.zip(.sig) for signature verification"
            errors=$((errors + 1))
        fi

        # Verify Linux signature if present
        linux_app=$(find_asset "^(PSBoxCloudGaming(\[Linux\]|\.Linux\.)-v${version}\.AppImage|PSBox-v${version}-linux-x86_64\.AppImage)$")
        linux_sig=$(find_asset "^(PSBoxCloudGaming(\[Linux\]|\.Linux\.)-v${version}\.AppImage\.sig|PSBox-v${version}-linux-x86_64\.AppImage\.sig)$")
        if [[ -n "$linux_app" && -n "$linux_sig" ]]; then
            if gh release download "$tag" -p "$linux_app" -p "$linux_sig" -D "$work" >/dev/null 2>&1; then
                if openssl dgst -sha256 -verify "$pubkey" -signature "$work/$linux_sig" "$work/$linux_app" >/dev/null 2>&1; then
                    pass "Linux AppImage cryptographic signature verified"
                else
                    fail "Linux AppImage signature DOES NOT verify against updater.cpp public key!"
                    errors=$((errors + 1))
                fi
            else
                fail "Could not download $linux_app / $linux_sig for signature verification"
                errors=$((errors + 1))
            fi
        fi
    else
        warn "Could not extract public key from src/app/updater.cpp"
        warnings=$((warnings + 1))
    fi
fi

echo
if [[ $errors -eq 0 ]]; then
    echo -e "${BOLD}${GREEN}======================================================${NC}"
    echo -e "${BOLD}${GREEN}  RELEASE $tag VERIFICATION PASSED ($mode_name)${NC}"
    echo -e "${BOLD}${GREEN}  Warnings: $warnings${NC}"
    echo -e "${BOLD}${GREEN}======================================================${NC}"
    exit 0
else
    echo -e "${BOLD}${RED}======================================================${NC}"
    echo -e "${BOLD}${RED}  RELEASE $tag VERIFICATION FAILED ($errors ERRORS, $warnings WARNINGS)${NC}"
    echo -e "${BOLD}${RED}======================================================${NC}"
    exit 1
fi

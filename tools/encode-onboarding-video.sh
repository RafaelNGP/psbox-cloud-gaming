#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 RafaelNGP
# Converts any looping video (.mp4 / .mov / .mkv / .webm) into a clean,
# cross-platform Annex-B H.264 elementary stream for the PSBox Onboarding
# background (`assets/ui/onboarding_xbox.h264` or `assets/ui/onboarding_gfn.h264`).
#
# Why Annex-B `.h264` with `-bf 0`?
#   - PSBox links libavcodec (H.264 decoder + parser) on every platform
#     (PS5, PS4, Linux, Windows, macOS, Android, iOS, webOS, Switch) without
#     libavformat, so raw Annex-B elementary streams play natively everywhere.
#   - `-bf 0` disables B-frame reordering for instant frame-0 startup and
#     seamless loop wraparound with minimal decoder memory.
#   - `repeat-headers=1:aud=1` embeds SPS/PPS before every IDR and Access Unit
#     Delimiters so parsing is deterministic across FFmpeg builds.
#
# Usage:
#   tools/encode-onboarding-video.sh <input.mp4> <output.h264> [--fps 24] [--width 960] [--height 540] [--crf 23] [--maxrate 2500k]
#
# Example:
#   tools/encode-onboarding-video.sh xbox_loop.mp4 assets/ui/onboarding_xbox.h264
#   tools/encode-onboarding-video.sh gfn_loop.mp4  assets/ui/onboarding_gfn.h264
set -euo pipefail

usage() {
    sed -n '4,22p' "${BASH_SOURCE[0]}" | sed 's/^# \{0,1\}//'
}

if [[ "${1:-}" == "-h" || "${1:-}" == "--help" ]]; then
    usage
    exit 0
fi
if [[ $# -lt 2 ]]; then
    usage
    exit 1
fi

input=$1
output=$2
shift 2

fps=24
width=960
height=540
crf=23
maxrate=2500k

while [[ $# -gt 0 ]]; do
    case "$1" in
        --fps)     fps=${2:?missing --fps value}; shift 2 ;;
        --width)   width=${2:?missing --width value}; shift 2 ;;
        --height)  height=${2:?missing --height value}; shift 2 ;;
        --crf)     crf=${2:?missing --crf value}; shift 2 ;;
        --maxrate) maxrate=${2:?missing --maxrate value}; shift 2 ;;
        -h|--help) usage; exit 0 ;;
        *)         echo "Unknown option: $1" >&2; usage >&2; exit 2 ;;
    esac
done

command -v ffmpeg >/dev/null 2>&1 || { echo "error: ffmpeg not found in PATH" >&2; exit 1; }
[[ -f "$input" ]] || { echo "error: input file not found: $input" >&2; exit 1; }
[[ "$width" =~ ^[0-9]+$ && "$height" =~ ^[0-9]+$ && $((width % 2)) -eq 0 && $((height % 2)) -eq 0 && "$width" -ge 64 && "$height" -ge 64 && "$width" -le 1920 && "$height" -le 1080 ]] || {
    echo "error: width and height must be even integers in 64..1920 x 64..1080 (got ${width}x${height})" >&2
    exit 2
}
[[ "$fps" =~ ^[0-9]+$ && "$fps" -ge 12 && "$fps" -le 30 ]] || {
    echo "error: --fps must be an integer in 12..30 (got $fps)" >&2
    exit 2
}

mkdir -p "$(dirname "$output")"

# GOP = 2 seconds (clean periodic keyframes while keeping loop size small).
gop=$((fps * 2))
bufsize=$maxrate
if [[ $maxrate =~ ^([0-9]+)([kKmM]?)$ ]]; then
    bufsize="$((BASH_REMATCH[1] * 2))${BASH_REMATCH[2]}"
fi

level=3.1
if (( width * height > 1280 * 720 )); then
    level=4.0
fi

ffmpeg -y -i "$input" \
    -an -sn -dn \
    -vf "scale=${width}:${height}:force_original_aspect_ratio=increase:out_color_matrix=bt709:out_range=tv,crop=${width}:${height},fps=${fps},format=yuv420p" \
    -c:v libx264 -profile:v main -level "$level" \
    -color_range tv -colorspace bt709 -color_primaries bt709 -color_trc bt709 \
    -preset slow -crf "$crf" -maxrate "$maxrate" -bufsize "$bufsize" \
    -bf 0 -g "$gop" -keyint_min "$gop" -sc_threshold 0 \
    -x264-params "repeat-headers=1:aud=1" \
    -f h264 "$output"

size_bytes=$(wc -c < "$output")
printf 'Wrote %s (%d bytes, %dx%d @ %dfps Annex-B H.264)\n' "$output" "$size_bytes" "$width" "$height" "$fps"

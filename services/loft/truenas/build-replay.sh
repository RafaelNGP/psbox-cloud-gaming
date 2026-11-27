#!/usr/bin/env bash
set -euo pipefail

output="$(realpath -m "${1:?Pass the output executable path}")"
cd "$(dirname "$0")/../../.."
asset_include="$(mktemp -d)"
trap 'rm -rf -- "$asset_include"' EXIT
python3 - "$asset_include/replay_tcg_assets.h" <<'PY'
from pathlib import Path
from sys import argv

balance = Path("assets/loft/tcg/tcg_balance.json").read_text()
cards = Path("assets/loft/tcg/set01/cards.json").read_text()
Path(argv[1]).write_text(
    f'constexpr char kReplayBalance[] = R"psbox_replay({balance})psbox_replay";\n'
    f'constexpr char kReplayCards[] = R"psbox_replay({cards})psbox_replay";\n')
PY

"${CXX:-clang++}" -O3 -std=c++20 -ffp-contract=off -ffunction-sections -fdata-sections ${CXXFLAGS:-} \
    -Isrc -I"$asset_include" services/loft/truenas/replay{,_tcg}.cpp \
    src/loft/minigames/cards/poker_engine.cpp src/loft/minigames/kart/kart_{engine,tracks}.cpp \
    src/loft/minigames/tcg/tcg_{catalog,engine}.cpp src/util/json.cpp \
    -Wl,--gc-sections -s ${LDFLAGS:-} -o "$output"

#!/bin/sh
# Build from the project root with Zig 0.14.1. Only needed after C++ changes.
set -eu
cd "$(dirname "$0")/../.."
output=services/loft/loft_studio.wasm
temp=$(mktemp -d)
trap 'rm -rf "$temp"' EXIT
# WASI setjmp is required to recover from malformed or over-budget Lua code.
for src in extern/loft_lua/*.c tools/loft_studio/wasi/rt.c; do
    "${ZIG:-zig}" cc -target wasm32-wasi -O2 -Dl_signalT=int -mcpu=baseline+exception_handling \
    -fwasm-exceptions -mllvm -wasm-enable-sjlj -c "$src" -o "$temp/$(basename "$src" .c).o"
done
"${ZIG:-zig}" c++ -target wasm32-wasi -std=c++20 -fno-exceptions -O2 -s \
    -DXC_LOFT_STUDIO -Iextern/loft_lua -mcpu=baseline+exception_handling -Itools/loft_studio/include -Isrc -Iextern/stb \
    -ffunction-sections -fdata-sections -mexec-model=reactor \
    "$temp"/*.o src/loft/object_behavior.cpp tools/loft_studio/runtime.cpp src/loft/loft_map.cpp src/loft/loft_avatar.cpp \
    src/loft/loft_renderer.cpp src/ui/canvas.cpp src/util/json.cpp \
    src/loft/minigames/arcade/arcade_game.cpp -o "$output"

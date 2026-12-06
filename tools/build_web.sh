#!/bin/sh
# Build the browser version (runs inside the emscripten/emsdk Docker image).
# Usage from the repo root:  docker run --rm -v "$PWD:/src" -w /src emscripten/emsdk sh tools/build_web.sh [debug]
set -e
OUT=build/web
mkdir -p "$OUT"
OPT="-O2"
[ "$1" = "debug" ] && OPT="-O0 -g -sASSERTIONS=1"
em++ -std=c++17 $OPT \
  src/main.cpp src/game.cpp src/gfx.cpp src/ui.cpp src/audio.cpp src/world.cpp src/models.cpp \
  -Isrc \
  -sUSE_SDL=2 -sMIN_WEBGL_VERSION=1 -sMAX_WEBGL_VERSION=1 -sFULL_ES2=0 \
  -sALLOW_MEMORY_GROWTH=1 -sINITIAL_MEMORY=67108864 \
  -sENVIRONMENT=web \
  --shell-file web/shell.html \
  -o "$OUT/index.html"
echo "built $OUT/index.html"

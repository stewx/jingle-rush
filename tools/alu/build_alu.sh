#!/bin/sh
# Cross-compile the cabinet build (runs inside the xmas-taxi-alu Docker image).
# Output: build/alu/xmas_taxi_libretro.so, a libretro core run by the cabinet's
# /emulator/retroplayer, like every working UCE on the Legends Ultimate.
# Usage from the repo root:  npm run alu
set -e
OUT=build/alu
mkdir -p "$OUT"
# Bake the 10 static 16-bit textures at build time if a host g++ is available and they're missing/stale.
if [ ! -f src/gen/baked_textures.cpp ] || [ src/tex_gen.h -nt src/gen/baked_textures.cpp ] || [ tools/bake_textures.cpp -nt src/gen/baked_textures.cpp ]; then
  if command -v g++ >/dev/null 2>&1; then
    g++ -std=c++17 -O2 -Isrc tools/bake_textures.cpp -o "$OUT/bake_textures"
    "$OUT/bake_textures"
  elif [ ! -f src/gen/baked_textures.cpp ]; then
    echo "ERROR: src/gen/baked_textures.cpp missing and host g++ not found" >&2
    exit 1
  fi
fi
CXX=aarch64-linux-gnu-g++
SRC="src/libretro_main.cpp src/game.cpp src/gfx.cpp src/ui.cpp src/audio.cpp src/world.cpp src/models.cpp src/gl_dyn.cpp src/egl_fb.cpp src/gen/baked_textures.cpp"
$CXX -std=c++17 -O2 -g -funwind-tables -include tools/alu/glibc_compat.h -mcpu=cortex-a53 -fPIC -shared -DXT_LIBRETRO -DXT_GL_DYNAMIC -Isrc -I/opt/sdl2/include \
  $SRC -o "$OUT/xmas_taxi_libretro.so" \
  -static-libstdc++ -static-libgcc -ldl -lpthread -Wl,--no-undefined -Wl,--gc-sections \
  -Wl,--version-script=tools/alu/libretro.map
cp "$OUT/xmas_taxi_libretro.so" "$OUT/xmas_taxi_libretro.debug.so"  # unstripped, for reading crash addresses
aarch64-linux-gnu-strip "$OUT/xmas_taxi_libretro.so"
echo "--- core"
file "$OUT/xmas_taxi_libretro.so"
ls -l "$OUT/xmas_taxi_libretro.so"
echo "--- shared libraries it needs"
aarch64-linux-gnu-readelf -d "$OUT/xmas_taxi_libretro.so" | grep NEEDED
echo "--- newest glibc symbol version required"
aarch64-linux-gnu-objdump -T "$OUT/xmas_taxi_libretro.so" | grep -o 'GLIBC_[0-9.]*' | sort -t. -k2,2n -k3,3n -u | tail -1
echo "--- exported retro_* symbols: $(aarch64-linux-gnu-objdump -T "$OUT/xmas_taxi_libretro.so" | grep -c ' retro_')"

# LAN dev loader: becomes emu/xmas_taxi_libretro.so in the UCE (the game moves to
# emu/xmas_taxi_core.so); it fetches the newest game core from the dev PC when one is running.
$CXX -std=c++17 -O2 -include tools/alu/glibc_compat.h -mcpu=cortex-a53 -fPIC -shared tools/alu/loader.cpp \
  -o "$OUT/xmas_taxi_loader.so" -static-libstdc++ -static-libgcc -ldl -lpthread -Wl,--no-undefined \
  -Wl,--version-script=tools/alu/libretro.map
aarch64-linux-gnu-strip "$OUT/xmas_taxi_loader.so"
echo "--- loader: $(aarch64-linux-gnu-objdump -T "$OUT/xmas_taxi_loader.so" | grep -c ' retro_') exports, needs $(aarch64-linux-gnu-readelf -d "$OUT/xmas_taxi_loader.so" | grep NEEDED | grep -o '\[.*\]' | tr '\n' ' '), glibc $(aarch64-linux-gnu-objdump -T "$OUT/xmas_taxi_loader.so" | grep -o 'GLIBC_[0-9.]*' | sort -t. -k2,2n -k3,3n -u | tail -1)"

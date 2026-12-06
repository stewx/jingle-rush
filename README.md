# Jingle Rush

Arcade open-city delivery racer for the AtGames Legends Ultimate (BYOG/UCE),
developed in the browser for fast iteration.

One C++17 codebase on **SDL2 + OpenGL ES 2.0**: it compiles to WebAssembly/WebGL
for the browser and (next milestone) to 32-bit ARM Linux for the cabinet's Mali GPU.
All art and audio are procedural (no asset files) except the HUD font.

## Quick start (browser dev loop)

Requirements: Docker Desktop, Node 18+.

```
npm run dev          # http://localhost:8080
```

The dev server builds inside a warm `emscripten/emsdk` container, watches `src/` and
`web/`, rebuilds on save (~6 s) and live-reloads the open tab. `npm run dev:debug`
builds with `-O0 -g` and assertions.

## Controls

| Action | Keyboard | Gamepad | Arcade stick (raw joystick) |
|---|---|---|---|
| Steer | Left/Right, A/D | Left stick, D-pad | Stick left/right |
| Gas | Up, W | RT, A | Stick up, button 1 |
| Brake / reverse | Down, S | LT, B | Stick down, button 2 |
| Drift | Space | X, RB | Button 3 |
| Reindeer Rush (boost) | Shift | Y, LB | Button 4 |
| Start / pause | Enter, Esc/P | Start, Back | Buttons 8/10, 7/9 |
| Debug overlay (FPS, draws, tris) | F3 | | |
| Dev: warp to the current target | F2 | | |
| Dev: tour the landmarks (river, bridge, pond, market, tree farm) | F4 | | |

## Gameplay

You start with 60 seconds and 5 presents. The GPS minimap (bottom-right, heading-up) shows
the shortest road route to the address, with turn-by-turn hints above it ("RIGHT IN 40M",
"TURN AROUND!"), and the floating arrow
points at the next turn. Stop inside the glowing ring to deliver. Fast deliveries score more points and add more time
(SPEEDY +6 s, DELIVERED +4 s, LATE +2 s). When the sack is empty, head back to Santa's
Workshop (gold arrow) to reload (+5 s). Drifts, jumps off the park ramps and near
misses with traffic pay style tips, and chained tips build a combo multiplier.
Hitting a snowman costs a second. Your best score is saved.

Street lamps, candy-cane poles, picket fences and trees can be smashed. Trees topple over with a
thud and dump their snow (decorated ones pop their lights), and snowmen burst apart: the balls,
hat, carrot and arms fly off in a cloud of powder. Lamps snap off
and cartwheel away in a shower of sparks, and their pool of street light goes dark. Candy canes
shatter into peppermint confetti, and fences splinter into posts and planks. Each smash pays a
small style tip that feeds the combo, and smashed props respawn once they're out of sight.

## The town

The map is hand-designed as ASCII art (`kTownMap` in `src/world.cpp`): edit it to change
the layout. A river runs north-south through town with four hump-back bridges (catch air
at speed), alongside lit riverside walkways. Districts: downtown shops, residential streets, the town
square with the giant tree and clock tower, a Christmas market (drive through it), St
Nicholas church, decorated parks with light tunnels, giant ornaments and jump ramps, a
frozen pond park (slippery! with skating elves and a bandstand), Christmas tree farms
(plough through the rows), and Santa's Workshop.

## Legends Ultimate build (UCE)

```
npm run alu          # = sh tools/alu/build.sh  ->  build/alu/JingleRush.UCE
```

The cabinet (HA8802) runs a 64-bit ARM (aarch64) Linux. Every working UCE is a **libretro core** that `exec.sh` hands to the cabinet's own player: `/emulator/retroplayer ./emu/<core>.so ./roms/<file>`. A native binary run from `exec.sh` only gave a black screen, so the game ships the same way.

- **Core:** `src/libretro_main.cpp`, built as `xmas_taxi_libretro.so` by the `xmas-taxi-alu` Docker image (Debian 10 aarch64 cross-compiler). It needs only libc, libm and libdl, with glibc 2.17 or newer, the same as the working cores.
- **Video:** it asks the player for a GLES2 hardware context. If the player refuses, it renders on its own EGL pbuffer at 640×360 and hands over pixels.
- **Audio:** pulled each frame as 735 stereo samples at 44.1 kHz.
- **Controls:** A or up = gas, B or down = brake, X/R = drift, Y/L = reindeer rush, Start, Select = pause.
- **UCE layout** (`tools/alu/make_uce.py`, the same as the community packers):
  - a squashfs (dirs 0777, files 0755, uid/gid 12), padded to 4 KiB;
  - a 64-byte header holding the squashfs MD5, 32 zero bytes, and the save-image MD5;
  - a 4 MiB ext4 save partition (`upper/` and `work/`).
- **Off-device test:** `tools/alu/test_frontend.cpp` is a tiny libretro frontend. Run it in an arm64 container with Mesa: it plays 400 frames, presses Start and gas, and saves the last frame.
- **Debugging on the cabinet:** the core writes `xmas-taxi-log.txt` and copies it to every writable mount (USB stick, the UCE save area, /tmp) at load, at 1 s and 10 s, and at exit. The log covers:
  - the GPU name and extensions;
  - whether the hardware context was granted;
  - joypad button masks;
  - `[perf]` lines (fps, draw calls, triangles).

The native SDL launcher (`src/main.cpp` with `gl_dyn`, `egl_fb` and `evdev_keys`) is still in the tree for other Linux targets.

Install: copy `JingleRush.UCE` to the top level of the USB stick and launch it from the BYOG menu.

## Layout

```
src/core.h        math, RNG, noise
src/gfx.*         GLES2 renderer: lit world shader + baked lightmap, sky/moon, point-sprite glows, FX quads, mesh builder, procedural textures
src/ui.*          HUD batcher with SDF text (Bangers font, OFL)
src/audio.*       synth: Jingle Bells arrangement (public domain), sleigh bells, wind, SFX
src/world.*       town map + road graph, districts, river/bridges, parks, collision, lightmap
src/models.cpp    sleigh + Santa, cars, elves, snowmen, gifts, arrows
src/game.*        physics, traffic, delivery loop, camera, particles, HUD
src/main.cpp      SDL2 platform layer (browser + native)
src/libretro_main.cpp  cabinet: libretro core front end (run by /emulator/retroplayer)
src/gl_dyn.*      native: GLES2 entry points resolved at runtime
src/egl_fb.*      native: Mali fbdev EGL fallback display
src/evdev_keys.*  native: raw /dev/input keys
tools/            font baker, web build script, dev server
tools/alu/        cabinet toolchain Dockerfile, cross-build, exec.sh, UCE packer, boxart
```

## Next milestones

1. On-device pass on the Legends Ultimate: read the first `xmas-taxi-log.txt`, then fix the display/input path and tune performance using the `[perf]` lines.
2. Attract-mode demo, high-score table with initials, more districts.

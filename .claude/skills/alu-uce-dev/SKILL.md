---
name: alu-uce-dev
description: How to build, package, debug and tune a native game for the AtGames Legends Ultimate arcade cabinet (HA8802 and kin) as a BYOG .UCE file running a libretro core under retroplayer. Use when building, packaging, testing on, or optimising for the cabinet, or reading its logs.
---

# Developing for the AtGames Legends Ultimate (BYOG / UCE)

Everything here was learned on a real **HA8802** with the latest firmware (Dec 2026) while porting
*Jingle Rush* (first called Santa's Sleigh Taxi). Items marked **(verified)** were confirmed on the cabinet; **(unverified)**
means it built and passed emulation but has not run on hardware yet.

## 1. The platform

| Thing | Value |
|---|---|
| SoC / CPU | Rockchip RK3328-class, 4x Cortex-A53, **aarch64 userland** (verified) |
| GPU | **Mali-450 MP**, OpenGL ES **2.0** only, EGL 1.4 "Linux-r7p0-00rel0" (verified) |
| Display | KMS/DRM, 1920x1080@60 (also lists 720p, 1280x1024, 1080p50) |
| libc | glibc; target **GLIBC_2.17** symbol versions or older |
| Launcher | RetroFE front end; BYOG games are run by `/emulator/retroplayer` |
| Run location | the UCE is mounted at `/tmp/retrofe/UCE/BYOG/`, cwd `/tmp/retrofe`, **uid 12** |
| USB stick | mounted at `/media/usb0` (the stick the UCE sits on) |
| Save dir given to cores | `/tmp/` (nothing persisted there across launches) |

Useful EGL extensions present: `EGL_KHR_fence_sync`, `EGL_KHR_lock_surface(2)`,
`EGL_EXT_image_dma_buf_import`, `EGL_KHR_image_*`, `EGL_KHR_create_context`.
GLES: `GL_EXT_discard_framebuffer`, `GL_OES_rgb8_rgba8`, `GL_OES_depth24`.
`IMPLEMENTATION_COLOR_READ_FORMAT/TYPE` = `GL_RGB / GL_UNSIGNED_SHORT_5_6_5` (verified).

## 2. Ship a libretro core, not a native binary

- A 32-bit armhf binary just gives a black screen and returns to the menu. **Build aarch64.**
- A native binary launched straight from `exec.sh` never produced output/logs for us. What works
  (verified) is what the stock BYOG carts do: `exec.sh` runs **retroplayer with your own libretro
  core**:
  ```sh
  #!/bin/sh
  /emulator/retroplayer ./emu/<name>_libretro.so "./roms/<anything>"
  ```
  The "rom" can be a dummy text file; the core ignores it.
- Inspect the stock cores (e.g. Scramble Spirits) to see the target: ELF aarch64 shared objects
  needing only `libc` and `libm`.

### Linking rules for the core
- Cross compile with `aarch64-linux-gnu-g++` (Debian buster `crossbuild-essential-arm64`, whose
  glibc is old enough), `-mcpu=cortex-a53 -fPIC -shared -O2`.
- `-static-libstdc++ -static-libgcc -ldl -Wl,--no-undefined -Wl,--gc-sections`.
- Export only `retro_*` via a version script: `{ global: retro_*; local: *; };`
- Newer glibc pulls `expf/powf/logf/exp2f/log2f@GLIBC_2.27`. Pin them with a force-included header:
  `__asm__(".symver expf,expf@GLIBC_2.17");` (and the others). Check with
  `objdump -T core.so | grep -o 'GLIBC_[0-9.]*' | sort -V | tail -1` → must be `GLIBC_2.17`.
- **Do not link libEGL/libGLESv2.** Load every GL/EGL entry point at runtime (see §4).
- Keep an unstripped copy to symbolise crash addresses; strip the shipped one.

This repo: `npm run alu` → `tools/alu/build.sh` (Docker image `xmas-taxi-alu`, `tools/alu/Dockerfile`),
which runs `tools/alu/build_alu.sh` then `tools/alu/make_uce.py`.

## 3. UCE file format (verified working)

```
[squashfs image]            gzip, -b 262144, -force-uid 12 -force-gid 12, -noappend -nopad
                            zero-padded to a 4096-byte boundary
[16 bytes]  MD5 of the padded squashfs
[32 bytes]  zeros
[16 bytes]  MD5 of the save image
[4 MiB ext4 save image]     contains empty upper/ and work/ dirs, mode 040777, uid/gid 12
                            (mke2fs -t ext4 -d dir, then debugfs `sif <dir> mode|uid|gid`)
```
squashfs contents (dirs 0777, files 0755):
```
exec.sh  cartridge.xml  title.png  boxart/boxart.png  emu/<core>.so  roms/<dummy>  save/
```
- `title.png` must be a real file (a copy of the box art), not a symlink.
- Box art ~480x360 PNG works. The community add-on packs on the stick (CoinOps build, checked
  1942, APB, 720 Degrees, Astron Belt) all use **222x306 portrait RGB** for both
  `boxart/boxart.png` and `title.png`, plus an optional bezel `boxart/addon.z.png`: **1280x720 RGBA**
  with a transparent game window (4:3 window at x 171..1108 in 720 Degrees). cartridge.xml:
  `<boxart file="boxart\boxart.png" ext="png">`, `<desc>Community Add On</desc>`.
- The file goes in the root of the USB stick; it shows up in the BYOG menu.
- The save partition was never written by retroplayer for us; the core's save dir is `/tmp/`.
  To persist anything, write to the USB stick mount yourself (find the mount containing your .UCE).

## 4. Video: retroplayer will not give you a GL context

- `RETRO_ENVIRONMENT_SET_HW_RENDER` (GLES2) **returns true but `context_reset` is never called**
  → only a red/blank screen. Don't rely on it (verified).
- What works (verified): **create your own offscreen EGL context** and hand finished frames to
  retroplayer as **software video** (`video_cb(pixels, w, h, pitch)`).
  - EGL/GLES are already loaded in retroplayer's process (`/usr/lib64/libEGL.so.1`): get symbols
    with `dlsym(RTLD_DEFAULT, "eglGetDisplay")` / `dlopen(nullptr)`.
  - Display: the one that worked is a **GBM device on `/dev/dri/card0`** (`gbm_create_device` is
    resolvable from the already-loaded libMali/libgbm) passed to `eglGetDisplay`. Grabbing the
    frontend's current display or the default display crashed/failed on early attempts.
  - Config: RGB8, depth 24 (fall back 16), `EGL_PBUFFER_BIT`, `EGL_OPENGL_ES2_BIT`; make a small
    pbuffer surface and a GLES2 context.
  - EGL setup can **crash the process with no output**. Write a "method N in progress" file before
    each attempt and skip that method next launch (crash memory). See `src/egl_fb.cpp`.
- Pixel format: both XRGB8888 and **RGB565** are accepted (verified). Use RGB565.
- `RETRO_ENVIRONMENT_SET_GEOMETRY` returns **false**; set geometry once in `retro_get_system_av_info`.
- retroplayer calls `retro_run` at 60 Hz; a frame that takes 17-33 ms shows at a steady 30 fps.
  Drive the game with real elapsed time (clamp dt), and produce audio for real elapsed time.

### Screen width / aspect
retroplayer's default Visual Settings is a 4:3 "CRT style" box (`display radio=(1.5,1.5)` in its
log). 16:9 output looks squeezed/pillarboxed until the player changes **Visual Settings → Display
Ratio** in the retroplayer menu (green swirl button). The core cannot change this. Tell users.

## 5. Performance (Mali-450, measured)

The Mali-450 is slow and **glReadPixels is very slow**. Measured with the un-pipelined renderer:

| Config | CPU | GPU | Readback | Total |
|---|---|---|---|---|
| full shaders 960x540 | 5.7 ms | 93 ms | 36 ms | 135 ms |
| cheap shaders, no glows 400x225 | 3.6 | 18 | 6 | 28 |

What helped, in order of impact:
1. **Cheap shader variants**: per-vertex lighting/fog, few texture fetches per fragment, vertex
   gradient sky, simple water. Fragment cost dominates.
2. **Cap point-sprite size** (glows/particles overdraw) and drop glows at low tiers; fewer particles.
3. **Shorter draw distance** with thicker fog to hide it.
4. **Pipelined double FBO readback** (verified, big win): render frame N into FBO A, bind FBO B
   (this flushes A to the GPU) and `glReadPixels` frame N-1 from B, then swap. CPU, GPU and
   readback overlap; costs one frame of latency. `glDiscardFramebufferEXT(GL_DEPTH_ATTACHMENT)`
   after each frame. Result: **640x360, cheap shaders, small glows, draw distance 200 at a steady
   ~30.5 fps** during play.
5. **(verified)** RGB565 FBO + `glReadPixels(GL_RGB, GL_UNSIGNED_SHORT_5_6_5)` handed straight
   to the frontend (half the bytes, the Mali's native read format, no conversion), and render
   **upside down** (negate projection row 1, `glFrontFace(GL_CW)`, flip 2D UI y) so the bottom-up
   readback is already top-down: no CPU pass at all. Keep `GL_DITHER` on against banding.
5b. **ZERO-COPY via dma-buf (verified, the biggest win of all):** glReadPixels was 14-18 ms per
   frame. Instead allocate two `gbm_bo_create(dev, 960, 540, GBM_FORMAT_RGB565,
   RENDERING|LINEAR)` buffers on the GBM device the pbuffer display was made from (/dev/dri/card0),
   import each with `eglCreateImageKHR(EGL_LINUX_DMA_BUF_EXT, fd, pitch)`, bind to a texture with
   `glEGLImageTargetTexture2DOES`, attach as the FBO colour (also works as the target of
   `glFramebufferTexture2DMultisampleEXT` for 4x AA), and `mmap(fd, PROT_READ, MAP_SHARED)`.
   Each frame: render into buffer c, `eglCreateSyncKHR` fence, bind the other FBO (flush), wait the
   previous frame's fence, `DMA_BUF_IOCTL_SYNC` start, hand the mapped pointer (pitch = bo stride,
   1920 for 960 px RGB565) straight to `video_cb`, sync end after it returns. Measured: reading the
   mapping **0.9 ms vs glReadPixels 19.2 ms** at 960x540; memory rows come out bottom-first like
   glReadPixels (keep the upside-down rendering). Result: **960x540 4xAA at 41-44 fps in play**
   (was 832x468 at ~31). Code: `eglDmaCreate` in egl_fb.cpp, `setupDma()` self-test (scissored
   red/blue pattern checks orientation; crash guard file on the stick) in libretro_main.cpp.
6. Startup **benchmark**: render the real scene through a ladder of settings (sharpest first),
   measure wall ms/frame with the pipeline running, keep the first under ~31 ms. Log a split
   (cpu/gpu/readback with `glFinish`) per step for tuning. Benchmarks on the idle title scene run
   ~2-5 ms faster than real driving, so leave margin.

**Where the time goes (verified split, cheap shaders):** the Mali-450 costs roughly **290 ns per
triangle** (single vertex processor + tiler) but only ~40 ns per pixel. At 640x360 about 24 ms of a
35 ms GPU frame is geometry. So: **cut triangles first** (LOD for trees/props, draw distance),
resolution second. RGB565 readback costs ~8 ms at 640x360, ~18 ms at 960x540 (un-overlapped).
The startup benchmark then picked **832x468 at ~25-30 fps**.

**Hitches:** anything that rebuilds GL buffers or uploads big textures mid-game stalls for a
visible moment (rebuilding a block's prop batch, regenerating glow sprites, a 512x512 lightmap
re-upload). Build everything once at load; to remove an object skip its index range
(`drawMeshRange`), and update textures with a small `glTexSubImage2D` rectangle.

**4x MSAA is nearly free (verified):** `GL_EXT_multisampled_render_to_texture` works
(`glFramebufferTexture2DMultisampleEXT` + `glRenderbufferStorageMultisampleEXT`, 4 samples): ~1 ms
at 832x468. 832x468 4xAA held ~29-30 fps; 960x540 4xAA was 32.7 ms (just over budget).

Cheap-GPU switches in the core (A/B timed by the startup `[prof]` lines): 16-bit textures
(RGB565 / RGBA4444 with ordered dither), nearest-mip filtering instead of trilinear, a lean
static-city shader (no model matrix / rim light, 5 varyings instead of 8). `[prof]` also lists the
GPU cost of each scene pass (static city, props, sky, fx, glows, particles, snow, HUD, vehicles).

Measured on the HA8802 (title screen, 832x468 4xAA, whole frame 38 ms un-overlapped):
static city 10.9, HUD 8.4 (title: big outlined logo text + half-screen gradient), props 3.9,
vehicles/people 3.8, glows 3.0, sky 2.0, fx 0.5, snow 0.4 ms. Savings: lean static shader 0.8,
nearest-mip 0.2 ms (so texture bandwidth is not the bottleneck: ETC1 would gain little); 4xAA
costs 2.8 ms. Fit over the benchmark ladder: GPU time ≈ 13 ms fixed (≈ 230 ns/triangle at ~57k
tris) + ~48 ns per output pixel. Wall frame 832 4xAA 26.6 ms, 960 4xAA 31.8 ms (budget 31).
Blended full-screen-ish UI quads are expensive: every HUD text is shadow + outline + fill layers.
When started by the LAN loader (`XT_LAN_FD` set) the core profiles again 6 s into a run
(`[prof] --- in play ---`), because the startup profile only sees the title screen.

Done since: low-detail props beyond 55 m (helps: cost is per triangle), cached prop glows.
Judged not worth it from the profile: ETC1 / pre-baked textures (texture reads are cheap here).
Ideas not yet tried: LOD for distant static city blocks, merging draw calls, a cheaper HUD
(fewer text layers). The forest ring around the town was 2/3 of static triangles: sectioned +
12-triangle far stand-ins cut in-play tris from 95-187k to 64-70k. The in-play profile is now
opt-in: put `xmas-taxi-profile.txt` on the stick (it stalls the game ~1.5 s).
Anything that subdivides geometry (e.g. bending the town onto hills) costs triangles: keep edges
long (~14 m in town, ~26 m outside) and re-check the `[prof]` lines.

## 5b. Audio (retroplayer quirks, verified)

- retroplayer opens ALSA at 44.1 kHz with a **~43 ms buffer** (1881 frames). Feeding it once per
  video frame at 35-45 fps (24-41 ms frames, stalls to 66 ms) runs it dry: audible crackle.
- Feed it from **your own pthread** (another core) every few ms, paced by the clock with a lead
  (`audioThreadMain` in libretro_main.cpp). Calling `audio_batch_cb` from that thread works.
  Guard the mixer with a mutex (the game thread triggers sounds).
- **`audio_batch_cb` returns 0 but keeps the samples.** Never treat the return value as
  backpressure: re-offering "refused" samples flooded it (~500k frames/s) until the cabinet ran
  out of memory and the game died with no crash log.
- **`RETRO_ENVIRONMENT_SET_AUDIO_CALLBACK` returns true but the callback is never called.** Don't
  register it.
- **The sound card runs through dmix** (verified Dec 2026 via `/proc/asound/card0/pcm0p/sub0/hw_params`
  while retroplayer played: 48 kHz, MMAP_INTERLEAVED, period 1024, buffer 2048, also when the core
  asked for 44.1 kHz). So the hw status file shows dmix's view (appl_ptr never moves, delay
  negative) and can't tell you how full retroplayer's queue is. The core now runs at 48 kHz.
- Feeding retroplayer still stuttered/crackled from both the game thread and our own clock-paced
  thread. Current approach (unverified on hardware yet): open our **own** ALSA stream on `default`
  (dmix allows a second client) through the already-loaded libasound, ~80 ms buffer, blocking
  `snd_pcm_writei` from a thread (the DAC paces it, no drift); retroplayer gets silence.
  `xmas-taxi-audio-retroplayer.txt` on the stick switches back. Log: `[audio] own ALSA ...`.
- retroplayer prints `Out of sync! (2)` in bursts when fps is ~27-35 and not below ~25. Meaning
  unknown (probably its 60 Hz video pacing, not audio).
- Clock pacing can drift against the DAC; some crackle may remain (unresolved). A probe that renders
  the mixer offline to a WAV (`tools/audio_probe.cpp`) proved the mixer itself clean.

## 6. Input (verified on HA8802 via retropad `RETRO_DEVICE_JOYPAD`, port 0)

| Panel | retropad id | mask bit |
|---|---|---|
| Joystick up/down/left/right | UP 4 / DOWN 5 / LEFT 6 / RIGHT 7 | 0x10 / 0x20 / 0x40 / 0x80 |
| Button A | A (8) | 0x100 |
| Button B | B (0) | 0x001 |
| 3rd button | L2 (10) | 0x400 |
| 4th button | R2 (11) | 0x800 |
| Coin | SELECT (2) | 0x004 (retroplayer also logs "Combo insert coin 1P") |
| Green swirl | opens the retroplayer menu (never reaches the core) | |

**X, Y and START never arrived.** Design so the game is fully playable with A/B/L2/R2/stick, and let
A confirm on menus (title / game over). Log the joypad mask whenever it changes; that's how this
table was built.

## 7. Debugging on the cabinet

There is no console. Everything comes from a log file you write yourself:
- At `retro_init`, find the USB mount that contains your `.UCE` (scan `/proc/mounts`), and
  `freopen` stdout to `<stick>/<game>-log.txt`; `dup2` it onto stderr. retroplayer's own stdout
  (useful: display mode, ratio, joystick and pause messages) then lands in the same file.
- Install a crash handler (SIGSEGV/SIGBUS/SIGILL/SIGFPE/SIGABRT) that writes a backtrace with
  `dladdr` offsets (symbolise against the unstripped .so) and fsyncs.
- Write `[stage] ...` markers with `fflush + fsync` before risky steps; the last marker tells you
  where a silent death happened.
- Copy/fsync the log at milestones (init, load, 1 s, 10 s, every minute): the user may pull the
  power or stick at any moment.
- Log `[perf]` every ~120 frames: fps, game ms, wait+readback ms, current settings.
- Workflow: build → copy the .UCE to the stick (verify with `cmp`/hash) → user runs it → user plugs
  the stick back into the PC → read `<stick>/<game>-log.txt` and archive it.

## 8. Testing without the cabinet

- A tiny libretro frontend (`tools/alu/test_frontend.cpp`) loads the core, rejects HW render,
  accepts the pixel format, presses buttons on a script and saves the last frame as PPM.
- Run it in an arm64 container under QEMU with Mesa's surfaceless EGL:
  ```sh
  docker run --rm --platform linux/arm64 -v "$PWD/build/alu:/g" debian:bookworm-slim sh -c \
   'apt-get update -qq && apt-get install -y -qq libegl1 libgles2 libegl-mesa0 libgl1-mesa-dri >/dev/null;
    cd /g && EGL_PLATFORM=surfaceless ./test_frontend ./xmas_taxi_libretro.so 260 /g/out.ppm'
  ```
  This proves loading, EGL/FBO setup, GL errors, image orientation and colours. **Timings under
  emulation are meaningless**; only the cabinet log tells you performance.
- Env overrides useful for testing code paths: `XT_FORCE_BGRA`, `XT_PX32`, `XT_HW`, `XT_NO_MSAA`,
  `XT_TEX32`. Input scripts in the test frontend: default (start, drive, pause), `XT_TEST_BOOST=1`
  (drive + hold R2), `XT_TEST_REVERSE=1` (drive forward, then hold B). Cameras for inspecting
  renders: `XT_DEBUG_CAM=front|side|chase|aerial|road`.
- Under QEMU the startup benchmark always picks the cheapest preset (400x225, **glow sprites off**),
  so effects drawn only as glows are invisible in test renders. Draw must-see effects (e.g. reverse
  lights) through the always-on FX pass, or check them on hardware.
- Rebuild the test frontend after editing it:
  `docker run --rm -v "$PWD:/src" -w /src xmas-taxi-alu aarch64-linux-gnu-g++ -O1 -o build/alu/test_frontend tools/alu/test_frontend.cpp -Isrc -Isrc/libretro -ldl`
  (Git Bash: prefix `MSYS_NO_PATHCONV=1`).
- Gameplay videos: the cabinet cannot record. Record the browser build instead (same code):
  `http://localhost:8080/?autopilot` makes the game drive itself (follows the route, delivers),
  then a DevTools screencast at 1280x720 and trim with ffmpeg.

## 9. Pitfalls we hit

- Wrong arch (armhf) → black screen, back to menu, no log.
- `SET_HW_RENDER` accepted but never initialised → red/blank screen.
- EGL display probing crashed retroplayer with no log → crash memory + stage markers.
- Bash heredocs on Windows (Git Bash) mangle `\n` and backslashes inside C strings, even quoted
  `<<'EOF'` python heredocs; write patch scripts to files (Write tool) and run them instead.
- A function the core calls from `libretro_main.cpp` must not sit inside game.cpp's anonymous
  namespace (link error: undefined reference).
- SDL2 inside retroplayer: SDL's video init picks the offscreen/dummy driver; don't use SDL video
  in the core (we dropped SDL entirely for the libretro build; audio goes through
  `audio_sample_batch`).

## 10. LAN dev loop (no stick swapping) — verified on the HA8802 over Wi-Fi

- The UCE's `emu/xmas_taxi_libretro.so` is a **loader** (`tools/alu/loader.cpp`); the game is
  `game/xmas_taxi_game.bin`. **retroplayer loads the first `.so` it finds in `emu/`, ignoring the
  path in exec.sh** (verified: it ran a second .so there instead of the loader), so keep exactly one. On launch the loader reads the PC address from
  `<stick>/xmas-taxi-lan.txt` (one line, e.g. `192.168.4.31`), else broadcasts `XTAXI?` on UDP 8767.
- If the PC answers it downloads `GET http://pc:8765/core` (= `build/alu/xmas_taxi_libretro.so`),
  dlopens it and forwards every `retro_*` call; otherwise it runs the bundled core.
- After `retro_init` it streams the game's stdout log file to TCP 8766; crash backtraces are also sent
  straight to the socket (`XT_LAN_FD`). Loader status: `<stick>/xmas-taxi-loader.txt`.
- PC side: `npm run alu:lan` (`tools/alu/lan_server.cjs`, package is ESM so `.cjs`). Log lands in
  `build/alu/lan-log.txt` (+ archive in `build/alu/lan-logs/`). node.exe needs an inbound firewall allow.
- Loop: `npm run alu` → user quits and relaunches the game from the BYOG menu → read `lan-log.txt`.
  Only loader changes need a new UCE on the stick.
- Emulation test: `XT_LAN_HOST=<ip>` overrides the address (docker: `host.docker.internal`).
- The whole session log (benchmark, `[prof]`, `[perf]`, retroplayer's menu chatter) streams live.
- Known quirk: when the user exits the game under the loader, a SIGABRT (then SIGSEGV in the
  handler) is logged between `retro_unload_game` and `retro_deinit`, with no glibc message;
  `retro_deinit` never runs. It does not happen with the core loaded directly, and play is
  unaffected. Not yet diagnosed.

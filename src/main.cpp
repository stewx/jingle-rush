// Platform layer: SDL2 window/GL ES 2 context, input, main loop.
// Same code runs in the browser (Emscripten/WebGL) and natively (Legends Ultimate, GLES2).
#include <cstdlib>
#include <SDL2/SDL.h>
#include <cstdio>
#include <cstring>
#include <cmath>
#include "gfx.h"
#include "audio.h"
#include "game.h"
#ifdef XT_GL_DYNAMIC
#include "egl_fb.h"
#include "evdev_keys.h"
#endif
#ifdef __EMSCRIPTEN__
#include <emscripten.h>
#include <emscripten/html5.h>
#endif

static SDL_Window* gWin = nullptr;
static SDL_GameController* gPad = nullptr;
static SDL_Joystick* gJoy = nullptr;
static bool gRunning = true;
static bool gEglFb = false;  // cabinet: rendering through our own framebuffer EGL instead of SDL
static bool gBootDone = false;
static int gBootFrames = 0;
static float gBootProg = 0.05f;
static const char* gBootLabel = "LOADING THE SLEIGH...";
static Uint64 gLast = 0, gBootT0 = 0;
static int gW = 1280, gH = 720;
static bool gPrevStart = false, gPrevPause = false;
static bool gKeyStart = false, gKeyPause = false, gKeyDebug = false, gKeyWarp = false, gKeyTour = false;

int platformLoadBest() {
#ifdef __EMSCRIPTEN__
  return EM_ASM_INT({ var v = localStorage.getItem('sst_best'); return v ? parseInt(v) : 0; });
#else
  FILE* f = fopen("best.txt", "r");
  int v = 0;
  if (f) { if (fscanf(f, "%d", &v) != 1) v = 0; fclose(f); }
  return v;
#endif
}

void platformSaveBest(int v) {
#ifdef __EMSCRIPTEN__
  EM_ASM({ localStorage.setItem('sst_best', $0); }, v);
#else
  FILE* f = fopen("best.txt", "w");
  if (f) { fprintf(f, "%d", v); fclose(f); }
#endif
}

static void openPads() {
  for (int i = 0; i < SDL_NumJoysticks(); i++) {
    printf("[input] joystick %d: '%s' gamecontroller=%d\n", i, SDL_JoystickNameForIndex(i), (int)SDL_IsGameController(i));
    if (SDL_IsGameController(i)) {
      if (!gPad) gPad = SDL_GameControllerOpen(i);
    } else if (!gJoy) {
      gJoy = SDL_JoystickOpen(i);
      if (gJoy) printf("[input]   opened as raw joystick: %d axes, %d buttons, %d hats\n", SDL_JoystickNumAxes(gJoy), SDL_JoystickNumButtons(gJoy), SDL_JoystickNumHats(gJoy));
    }
  }
  fflush(stdout);
}

// Log the first inputs so the cabinet's button numbering can be read from the log.
static int gInputLogs = 0;
static void logInput(const char* what, int a, int b) {
#ifndef __EMSCRIPTEN__
  if (gInputLogs++ < 300) { printf("[input] %s %d %d\n", what, a, b); fflush(stdout); }
#else
  (void)what; (void)a; (void)b;
#endif
}

static void resumeAudio() {
#ifdef __EMSCRIPTEN__
  EM_ASM({
    var ctx = (typeof Module !== 'undefined' && Module.SDL2 && Module.SDL2.audioContext) ? Module.SDL2.audioContext : null;
    if (ctx && ctx.state === 'suspended') ctx.resume();
  });
#endif
}

static Input pollInput() {
  SDL_Event e;
  while (SDL_PollEvent(&e)) {
    switch (e.type) {
      case SDL_QUIT: gRunning = false; break;
      case SDL_KEYDOWN:
        resumeAudio();
        if (e.key.repeat) break;
        logInput("key", (int)e.key.keysym.sym, (int)e.key.keysym.scancode);
        if (e.key.keysym.sym == SDLK_RETURN || e.key.keysym.sym == SDLK_KP_ENTER) gKeyStart = true;
        if (e.key.keysym.sym == SDLK_ESCAPE || e.key.keysym.sym == SDLK_p) gKeyPause = true;
        if (e.key.keysym.sym == SDLK_F3 || e.key.keysym.sym == SDLK_BACKQUOTE) gKeyDebug = true;
        if (e.key.keysym.sym == SDLK_F2) gKeyWarp = true;
        if (e.key.keysym.sym == SDLK_F4) gKeyTour = true;
        break;
      case SDL_MOUSEBUTTONDOWN: resumeAudio(); break;
      case SDL_JOYBUTTONDOWN: logInput("joybutton", e.jbutton.which, e.jbutton.button); break;
      case SDL_JOYHATMOTION: logInput("joyhat", e.jhat.hat, e.jhat.value); break;
      case SDL_JOYAXISMOTION: if (std::abs(e.jaxis.value) > 20000) logInput("joyaxis", e.jaxis.axis, e.jaxis.value); break;
      case SDL_CONTROLLERBUTTONDOWN: logInput("padbutton", e.cbutton.which, e.cbutton.button); break;
      case SDL_CONTROLLERDEVICEADDED:
      case SDL_JOYDEVICEADDED: openPads(); break;
      case SDL_WINDOWEVENT:
        if (e.window.event == SDL_WINDOWEVENT_SIZE_CHANGED) { gW = e.window.data1; gH = e.window.data2; }
        break;
    }
  }
  const Uint8* k = SDL_GetKeyboardState(nullptr);
  Input in;
  float steer = 0;
  if (k[SDL_SCANCODE_LEFT] || k[SDL_SCANCODE_A]) steer -= 1;
  if (k[SDL_SCANCODE_RIGHT] || k[SDL_SCANCODE_D]) steer += 1;
  in.steer = steer;
  in.throttle = (k[SDL_SCANCODE_UP] || k[SDL_SCANCODE_W]) ? 1.f : 0.f;
  in.brake = (k[SDL_SCANCODE_DOWN] || k[SDL_SCANCODE_S]) ? 1.f : 0.f;
  in.drift = k[SDL_SCANCODE_SPACE];
  in.boost = k[SDL_SCANCODE_LSHIFT] || k[SDL_SCANCODE_RSHIFT];
  bool start = false, pause = false;  // held state from pads (keyboard uses one-shot events)

  if (gPad) {
    float lx = SDL_GameControllerGetAxis(gPad, SDL_CONTROLLER_AXIS_LEFTX) / 32767.f;
    if (std::fabs(lx) > 0.15f) in.steer = clampf(lx, -1, 1);
    float rt = SDL_GameControllerGetAxis(gPad, SDL_CONTROLLER_AXIS_TRIGGERRIGHT) / 32767.f;
    float lt = SDL_GameControllerGetAxis(gPad, SDL_CONTROLLER_AXIS_TRIGGERLEFT) / 32767.f;
    if (SDL_GameControllerGetButton(gPad, SDL_CONTROLLER_BUTTON_A)) rt = 1;
    if (SDL_GameControllerGetButton(gPad, SDL_CONTROLLER_BUTTON_B)) lt = 1;
    if (SDL_GameControllerGetButton(gPad, SDL_CONTROLLER_BUTTON_DPAD_LEFT)) in.steer = -1;
    if (SDL_GameControllerGetButton(gPad, SDL_CONTROLLER_BUTTON_DPAD_RIGHT)) in.steer = 1;
    in.throttle = std::max(in.throttle, rt);
    in.brake = std::max(in.brake, lt);
    in.drift = in.drift || SDL_GameControllerGetButton(gPad, SDL_CONTROLLER_BUTTON_X) || SDL_GameControllerGetButton(gPad, SDL_CONTROLLER_BUTTON_RIGHTSHOULDER);
    in.boost = in.boost || SDL_GameControllerGetButton(gPad, SDL_CONTROLLER_BUTTON_Y) || SDL_GameControllerGetButton(gPad, SDL_CONTROLLER_BUTTON_LEFTSHOULDER);
    start = start || SDL_GameControllerGetButton(gPad, SDL_CONTROLLER_BUTTON_START);
    pause = pause || SDL_GameControllerGetButton(gPad, SDL_CONTROLLER_BUTTON_BACK);
  } else if (gJoy) {
    // Arcade sticks show up as plain joysticks: stick X steers, stick up = gas, buttons 0..3 = gas/brake/drift/boost
    float lx = SDL_JoystickGetAxis(gJoy, 0) / 32767.f, ly = SDL_JoystickGetAxis(gJoy, 1) / 32767.f;
    if (std::fabs(lx) > 0.3f) in.steer = signf(lx);
    if (ly < -0.5f) in.throttle = 1;
    if (ly > 0.5f) in.brake = 1;
    if (SDL_JoystickNumHats(gJoy) > 0) {
      Uint8 h = SDL_JoystickGetHat(gJoy, 0);
      if (h & SDL_HAT_LEFT) in.steer = -1;
      if (h & SDL_HAT_RIGHT) in.steer = 1;
      if (h & SDL_HAT_UP) in.throttle = 1;
      if (h & SDL_HAT_DOWN) in.brake = 1;
    }
    int nb = SDL_JoystickNumButtons(gJoy);
    auto B = [&](int i) { return i < nb && SDL_JoystickGetButton(gJoy, i); };
    if (B(0)) in.throttle = 1;
    if (B(1)) in.brake = 1;
    in.drift = in.drift || B(2);
    in.boost = in.boost || B(3);
    start = start || B(7) || B(9);
    pause = pause || B(6) || B(8);
  }
#ifdef XT_GL_DYNAMIC
  if (gEglFb) {  // keyboard-style panels while SDL has no video driver
    evdevPoll();
    EvdevInput ev;
    evdevMap(ev);
    if (ev.left) in.steer = -1;
    if (ev.right) in.steer = 1;
    if (ev.up) in.throttle = 1;
    if (ev.down) in.brake = 1;
    in.drift = in.drift || ev.drift;
    in.boost = in.boost || ev.boost;
    start = start || ev.start;
    pause = pause || ev.pause;
  }
#endif
  // edge-trigger the menu buttons
  in.start = gKeyStart || (start && !gPrevStart);
  in.pause = gKeyPause || (pause && !gPrevPause);
  in.debug = gKeyDebug;
  in.warp = gKeyWarp;
  gKeyWarp = false;
  in.tour = gKeyTour;
  gKeyTour = false;
#ifndef __EMSCRIPTEN__
  {
    static float held = 0;
    static Uint32 lastT = SDL_GetTicks();
    Uint32 t = SDL_GetTicks();
    bool q = pause || k[SDL_SCANCODE_ESCAPE];
    held = q ? held + (t - lastT) / 1000.f : 0;
    lastT = t;
    if (held > 2.0f) { printf("[app] quit requested (pause held)\n"); gRunning = false; }
  }
#endif
  gPrevStart = start;
  gPrevPause = pause;
  gKeyStart = gKeyPause = gKeyDebug = false;
  return in;
}

static void frame() {
#ifdef __EMSCRIPTEN__
  // track the browser window; cap pixel ratio so big/HiDPI screens stay smooth
  double cssW, cssH;
  emscripten_get_element_css_size("#canvas", &cssW, &cssH);
  double dpr = std::min(emscripten_get_device_pixel_ratio(), 1.5);
  int w = (int)(cssW * dpr), h = (int)(cssH * dpr);
  if (w > 0 && h > 0 && (w != gW || h != gH)) {
    gW = w; gH = h;
    emscripten_set_canvas_element_size("#canvas", gW, gH);
  }
#else
  if (!gEglFb) SDL_GL_GetDrawableSize(gWin, &gW, &gH);
#endif
  Uint64 now = SDL_GetPerformanceCounter();
  float dt = (float)((now - gLast) / (double)SDL_GetPerformanceFrequency());
  gLast = now;
  Input in = pollInput();
  if (!gBootDone) {
    float t = (float)((now - gBootT0) / (double)SDL_GetPerformanceFrequency());
    if (gBootFrames > 0 && gameBootStep(&gBootProg, &gBootLabel)) {
      gBootDone = true;
#ifdef __EMSCRIPTEN__
      if (EM_ASM_INT({ return location.search.indexOf('autopilot') >= 0 ? 1 : 0; })) gameSetAutopilot(true);
      if (EM_ASM_INT({ return location.search.indexOf('carcam') >= 0 ? 1 : 0; })) setenv("XT_DEBUG_CAM", "car", 1);
      if (EM_ASM_INT({ return location.search.indexOf('cheap') >= 0 ? 1 : 0; })) { gfx::gQ.cheapShaders = true; gfx::applyQuality(); }
#endif
      gLast = SDL_GetPerformanceCounter();
    }
    gameDrawLoading(gW, gH, gBootProg, gBootLabel, t);
    gBootFrames++;
  } else {
    gameFrame(dt, in, gW, gH);
  }
#ifdef XT_GL_DYNAMIC
  if (gEglFb) { eglFbSwap(); return; }
#endif
  SDL_GL_SwapWindow(gWin);
}

#ifndef __EMSCRIPTEN__
static SDL_GLContext tryVideo(const char* driver, int depth) {
  if (SDL_VideoInit(driver) != 0) {
    printf("[video] %s: init failed: %s\n", driver ? driver : "(default)", SDL_GetError());
    return nullptr;
  }
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_ES);
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 2);
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 0);
  SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, depth);
  SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
  SDL_DisplayMode dm;
  if (SDL_GetCurrentDisplayMode(0, &dm) == 0) { gW = dm.w; gH = dm.h; printf("[video] %s: display %dx%d @%dHz\n", SDL_GetCurrentVideoDriver(), dm.w, dm.h, dm.refresh_rate); }
  gWin = SDL_CreateWindow("Jingle Rush", 0, 0, gW, gH, SDL_WINDOW_OPENGL | SDL_WINDOW_FULLSCREEN_DESKTOP);
  if (!gWin) { printf("[video] %s: window failed: %s\n", SDL_GetCurrentVideoDriver(), SDL_GetError()); SDL_VideoQuit(); return nullptr; }
  SDL_GLContext ctx = SDL_GL_CreateContext(gWin);
  if (!ctx) {
    printf("[video] %s: GLES2 context (depth %d) failed: %s\n", SDL_GetCurrentVideoDriver(), depth, SDL_GetError());
    SDL_DestroyWindow(gWin); gWin = nullptr; SDL_VideoQuit();
    return nullptr;
  }
  return ctx;
}
#endif

int main(int, char**) {
#ifdef __EMSCRIPTEN__
  if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO | SDL_INIT_GAMECONTROLLER | SDL_INIT_JOYSTICK) != 0) {
    fprintf(stderr, "SDL_Init: %s\n", SDL_GetError());
    return 1;
  }
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_ES);
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 2);
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 0);
  SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 24);
  SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
  gWin = SDL_CreateWindow("Jingle Rush", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, gW, gH, SDL_WINDOW_OPENGL | SDL_WINDOW_RESIZABLE);
  if (!gWin) { fprintf(stderr, "window: %s\n", SDL_GetError()); return 1; }
  SDL_GLContext ctx = SDL_GL_CreateContext(gWin);
  if (!ctx) { fprintf(stderr, "GL context: %s\n", SDL_GetError()); return 1; }
#else
  setvbuf(stdout, nullptr, _IOLBF, 0);
  SDL_version v;
  SDL_GetVersion(&v);
  printf("[app] Jingle Rush native build, SDL %d.%d.%d\n", v.major, v.minor, v.patch);
  if (SDL_Init(SDL_INIT_TIMER | SDL_INIT_EVENTS) != 0) { printf("[app] SDL_Init: %s\n", SDL_GetError()); return 1; }
  printf("[video] compiled drivers:");
  for (int i = 0; i < SDL_GetNumVideoDrivers(); i++) printf(" %s", SDL_GetVideoDriver(i));
  printf("\n");
  if (SDL_getenv("XT_PROBE")) {  // launcher sanity check: everything except the display
    printf("[probe] SDL up. audio:");
    for (int i = 0; i < SDL_GetNumAudioDrivers(); i++) printf(" %s", SDL_GetAudioDriver(i));
    printf("\n");
    if (SDL_InitSubSystem(SDL_INIT_AUDIO) == 0) printf("[probe] audio driver '%s' ok\n", SDL_GetCurrentAudioDriver());
    else printf("[probe] audio init failed: %s\n", SDL_GetError());
    if (SDL_InitSubSystem(SDL_INIT_JOYSTICK | SDL_INIT_GAMECONTROLLER) == 0) {
      printf("[probe] %d joystick(s)\n", SDL_NumJoysticks());
      for (int i = 0; i < SDL_NumJoysticks(); i++) printf("[probe]   %d: '%s'\n", i, SDL_JoystickNameForIndex(i));
    }
#ifdef XT_GL_DYNAMIC
    evdevOpen();
#endif
    SDL_Delay(500);
    printf("[probe] done\n");
    SDL_Quit();
    return 0;
  }
  // XT_VIDEO=name forces one driver; otherwise try each real display driver in turn
  SDL_GLContext ctx = nullptr;
  const char* forced = SDL_getenv("XT_VIDEO");
  for (int depth : {24, 16}) {
    if (forced) { ctx = tryVideo(forced, depth); if (ctx) break; continue; }
    // (no SDL "default": it falls back to the offscreen driver, which renders invisibly)
    for (int i = 0; !ctx && i < SDL_GetNumVideoDrivers(); i++) {
      const char* d = SDL_GetVideoDriver(i);
      if (!strcmp(d, "dummy") || !strcmp(d, "offscreen") || !strcmp(d, "evdev")) continue;
      ctx = tryVideo(d, depth);
    }
    if (ctx) break;
  }
#ifdef XT_GL_DYNAMIC
  if (!ctx) {
    printf("[video] no SDL backend worked; trying Mali fbdev EGL on /dev/fb0\n");
    gEglFb = eglFbOpen(&gW, &gH);
  }
  if (!ctx && !gEglFb) { printf("[app] FATAL: no way to create a GLES2 context\n"); return 2; }
  if (gEglFb) { printf("[video] using framebuffer EGL %dx%d\n", gW, gH); evdevOpen(); }
  else printf("[video] using SDL driver '%s'\n", SDL_GetCurrentVideoDriver());
  if (const char* miss = xtLoadGL(gEglFb ? eglFbProc : SDL_GL_GetProcAddress)) { printf("[app] FATAL: GL function %s not found\n", miss); return 3; }
#else
  if (!ctx) { printf("[app] FATAL: no video driver could create a GLES2 context\n"); return 2; }
#endif
  if (SDL_InitSubSystem(SDL_INIT_AUDIO) != 0) printf("[audio] init failed: %s\n", SDL_GetError());
  else printf("[audio] driver '%s'\n", SDL_GetCurrentAudioDriver());
  if (SDL_InitSubSystem(SDL_INIT_JOYSTICK | SDL_INIT_GAMECONTROLLER) != 0) printf("[input] init failed: %s\n", SDL_GetError());
  printf("[input] %d joystick(s)\n", SDL_NumJoysticks());
#endif
  if (!gEglFb) {
    SDL_GL_SetSwapInterval(1);
    SDL_ShowCursor(SDL_DISABLE);
    SDL_GL_GetDrawableSize(gWin, &gW, &gH);
  }
  printf("GL_RENDERER: %s\nGL_VENDOR: %s\nGL_VERSION: %s\ndrawable: %dx%d\n", glGetString(GL_RENDERER), glGetString(GL_VENDOR), glGetString(GL_VERSION), gW, gH);
  fflush(stdout);

  openPads();
  audio::init();
  gameBootStart();
  gBootT0 = gLast = SDL_GetPerformanceCounter();
#ifdef __EMSCRIPTEN__
  EM_ASM({ if (typeof onGameReady === 'function') onGameReady(); });
  emscripten_set_main_loop(frame, 0, 1);
#else
  while (gRunning) frame();
#ifdef XT_GL_DYNAMIC
  if (gEglFb) eglFbClose();
#endif
  if (ctx) SDL_GL_DeleteContext(ctx);
  if (gWin) SDL_DestroyWindow(gWin);
  SDL_Quit();
#endif
  return 0;
}

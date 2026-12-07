// libretro core front end for the AtGames Legends Ultimate. The cabinet's own player
// (/emulator/retroplayer) loads this .so like any emulator core and gives us a GLES2
// context, the controls and audio output. Built only for the cabinet (XT_LIBRETRO).
//
// Bring-up logging: everything is printf'd to xmas-taxi-log.txt, which is copied to
// every writable mount (USB stick, the UCE save area, /tmp) at milestones.
#ifdef XT_LIBRETRO
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>
#include <algorithm>
#include <unistd.h>
#include <time.h>
#include <dlfcn.h>
#include <sys/socket.h>
#include <execinfo.h>
#include <signal.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <pthread.h>
#include <atomic>
#include <mutex>
#include "libretro/libretro.h"
#include "gfx.h"
#include "audio.h"
#include "game.h"
#include "egl_fb.h"

static retro_environment_t envCb;
static retro_video_refresh_t videoCb;
static retro_audio_sample_batch_t audioBatchCb;
static retro_input_poll_t inputPollCb;
static retro_input_state_t inputStateCb;
static retro_hw_render_callback hw;
static bool gHw = false;       // frontend gave us a GLES2 context
static bool gSoft = false;     // our own pbuffer + glReadPixels
static bool gBootStarted = false;  // EGL + GL + shaders + UI ready (can render loading screen)
static bool gReady = false;    // game initialized (world + models + benchmark done)
static int gBootFrames = 0;
static float gBootProg = 0.05f;
static const char* gBootLabel = "LOADING THE SLEIGH...";
static int gW = 960, gH = 540;  // render size (Mali-450: keep the fill rate sane)
static std::vector<uint32_t> gPixels;
static bool g565 = false;  // frames go out as RGB565
static std::string gLogPath, gSaveDir = ".";
static int gFrames = 0;
// start "held": the button that launched the game from the cabinet menu must be released first
static bool gPrevStart = true, gPrevPause = false, gPrevA = true;

// ---------------------------------------------------------------------------- logging
static void publishLog(const char* why) {
  printf("[log] publish (%s)\n", why);
  fflush(stdout);
  FILE* src = fopen(gLogPath.c_str(), "rb");
  if (!src) return;
  std::string data;
  char buf[4096];
  size_t n;
  while ((n = fread(buf, 1, sizeof buf, src)) > 0) data.append(buf, n);
  fclose(src);
  std::vector<std::string> dirs = {".", "./save", gSaveDir};
  if (FILE* m = fopen("/proc/mounts", "r")) {
    char dev[256], mnt[256], type[64];
    while (fscanf(m, "%255s %255s %63s %*[^\n]", dev, mnt, type) == 3) {
      std::string d = mnt;
      if (d == "/" || d.rfind("/proc", 0) == 0 || d.rfind("/sys", 0) == 0 || d.rfind("/dev", 0) == 0 || d.rfind("/run", 0) == 0) continue;
      dirs.push_back(d);
    }
    fclose(m);
  }
  for (auto& d : dirs) {
    std::string p = d + "/xmas-taxi-log.txt";
    if (p == gLogPath) continue;
    if (FILE* f = fopen(p.c_str(), "wb")) { fwrite(data.data(), 1, data.size(), f); fclose(f); }
  }
  if (!strcmp(why, "crash") || !strcmp(why, "deinit") || !strcmp(why, "unload")) sync();
}

static const char* gStage = "start";
static double bootSec() {  // seconds since the core was loaded (for boot timing in the log)
  static timespec t0 = [] { timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t; }();
  timespec t;
  clock_gettime(CLOCK_MONOTONIC, &t);
  return (t.tv_sec - t0.tv_sec) + (t.tv_nsec - t0.tv_nsec) / 1e9;
}
static void stage(const char* s) {
  gStage = s;
  printf("[stage] %s (%.1f s)\n", s, bootSec());
  fflush(stdout);
}

static int gLanFd = -1;  // log socket to the dev PC, when started by the LAN loader
static void crashOut(int fd, const char* buf, int n) {
  if (write(fd, buf, n) < 0) {}
  if (gLanFd >= 0 && send(gLanFd, buf, n, MSG_NOSIGNAL) < 0) {}
}

static void onCrash(int sig) {
  char buf[256];
  int fd = fileno(stdout);
  int n = snprintf(buf, sizeof buf, "\n!!! CRASH: signal %d (%s) during stage '%s'\n", sig, strsignal(sig), gStage);
  crashOut(fd, buf, n);
  Dl_info self;
  if (dladdr((void*)&onCrash, &self)) {
    n = snprintf(buf, sizeof buf, "core base %p (%s)\n", self.dli_fbase, self.dli_fname);
    crashOut(fd, buf, n);
  }
  void* frames[48];
  int k = backtrace(frames, 48);
  for (int i = 0; i < k; i++) {
    Dl_info di;
    if (dladdr(frames[i], &di) && di.dli_fname) {
      n = snprintf(buf, sizeof buf, "  #%d %p %s+0x%lx (%s)\n", i, frames[i], di.dli_fname,
                   (unsigned long)((char*)frames[i] - (char*)di.dli_fbase), di.dli_sname ? di.dli_sname : "?");
    } else {
      n = snprintf(buf, sizeof buf, "  #%d %p\n", i, frames[i]);
    }
    crashOut(fd, buf, n);
  }
  fsync(fd);
  publishLog("crash");
  signal(sig, SIG_DFL);
  raise(sig);
}

// the USB stick = the mount that holds our .UCE file
static std::string findStick();
static bool profileWanted() {  // dev switch: a file xmas-taxi-profile.txt on the stick
  static const bool want = [] {
    std::string st = findStick();
    struct stat sb;
    return !st.empty() && stat((st + "/xmas-taxi-profile.txt").c_str(), &sb) == 0;
  }();
  return want;
}
static std::string findStick() {
  FILE* m = fopen("/proc/mounts", "r");
  if (!m) return "";
  char dev[256], mnt[256], type[64];
  std::string found;
  while (fscanf(m, "%255s %255s %63s %*[^\n]", dev, mnt, type) == 3) {
    std::string d = mnt;
    if (d == "/" || d.rfind("/proc", 0) == 0 || d.rfind("/sys", 0) == 0 || d.rfind("/dev", 0) == 0) continue;
    struct stat st;
    if (stat((d + "/JingleRush.UCE").c_str(), &st) == 0 || stat((d + "/SantasSleighTaxi.UCE").c_str(), &st) == 0) { found = d; break; }
  }
  fclose(m);
  return found;
}

static void openLog() {
  std::string stick = findStick();
  std::vector<std::string> cands;
  if (!stick.empty()) cands.push_back(stick + "/xmas-taxi-log.txt");
  cands.push_back("./xmas-taxi-log.txt");
  cands.push_back("/tmp/xmas-taxi-log.txt");
  for (auto& c : cands) {
    if (freopen(c.c_str(), "w", stdout)) { gLogPath = c; break; }
  }
  setvbuf(stdout, nullptr, _IOLBF, 0);
  if (const char* lan = getenv("XT_LAN_FD")) gLanFd = atoi(lan);
  dup2(fileno(stdout), 2);  // frontend + driver stderr into the same file
  for (int sig : {SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGABRT}) signal(sig, onCrash);
  char cwd[512] = "?";
  if (!getcwd(cwd, sizeof cwd)) strcpy(cwd, "?");
  printf("=== Jingle Rush libretro core: log %s, cwd %s, uid %d ===\n", gLogPath.c_str(), cwd, (int)getuid());
}

// ---------------------------------------------------------------------------- platform hooks
int platformLoadBest() {
  int v = 0;
  std::string p = gSaveDir + "/xmas-taxi-best.txt";
  if (FILE* f = fopen(p.c_str(), "r")) { if (fscanf(f, "%d", &v) != 1) v = 0; fclose(f); }
  return v;
}
void platformSaveBest(int v) {
  std::string p = gSaveDir + "/xmas-taxi-best.txt";
  if (FILE* f = fopen(p.c_str(), "w")) { fprintf(f, "%d", v); fclose(f); sync(); }
}

// ---------------------------------------------------------------------------- GL bring-up
static void* hwProc(const char* name) { return (void*)hw.get_proc_address(name); }

static void initGame(void* (*getProc)(const char*)) {
  stage("load GL functions");
  if (const char* miss = xtLoadGL(getProc)) { printf("[gl] FATAL: missing %s\n", miss); publishLog("gl missing"); return; }
  printf("[gl] GL_RENDERER: %s\n[gl] GL_VENDOR: %s\n[gl] GL_VERSION: %s\n[gl] GLSL: %s\n", glGetString(GL_RENDERER), glGetString(GL_VENDOR),
         glGetString(GL_VERSION), glGetString(0x8B8C /*GL_SHADING_LANGUAGE_VERSION*/));
  const char* ext = (const char*)glGetString(GL_EXTENSIONS);
  printf("[gl] extensions: %s\n", ext ? ext : "?");
  stage("audio init");
  audio::init();
  stage("gameBootStart (shaders, ui)");
  gameBootStart();
  gBootStarted = true;
  gBootFrames = 0;
  gBootProg = 0.05f;
  gBootLabel = "LOADING THE SLEIGH...";
  printf("[app] boot started (%s)\n", gHw ? "hardware context" : "software readback");
}

static void runBenchmark();
static void setupPipeline();
static void contextReset() {
  printf("[hw] context_reset\n");
  gReady = false;
  initGame(hwProc);
}
static void contextDestroy() { printf("[hw] context_destroy\n"); gReady = false; }

// ---------------------------------------------------------------------------- libretro API
RETRO_API unsigned retro_api_version(void) { return RETRO_API_VERSION; }

RETRO_API void retro_set_environment(retro_environment_t cb) {
  envCb = cb;
  bool noGame = true;
  cb(RETRO_ENVIRONMENT_SET_SUPPORT_NO_GAME, &noGame);
}
RETRO_API void retro_set_video_refresh(retro_video_refresh_t cb) { videoCb = cb; }
RETRO_API void retro_set_audio_sample(retro_audio_sample_t) {}
RETRO_API void retro_set_audio_sample_batch(retro_audio_sample_batch_t cb) { audioBatchCb = cb; }
RETRO_API void retro_set_input_poll(retro_input_poll_t cb) { inputPollCb = cb; }
RETRO_API void retro_set_input_state(retro_input_state_t cb) { inputStateCb = cb; }
RETRO_API void retro_set_controller_port_device(unsigned, unsigned) {}

RETRO_API void retro_init(void) {
  openLog();
  const char* dir = nullptr;
  if (envCb && envCb(RETRO_ENVIRONMENT_GET_SAVE_DIRECTORY, &dir) && dir && dir[0]) gSaveDir = dir;
  printf("[app] retro_init, save dir '%s'\n", gSaveDir.c_str());
}

static void stopAudioThread();
RETRO_API void retro_deinit(void) { stopAudioThread(); printf("[app] retro_deinit after %d frames\n", gFrames); publishLog("deinit"); }

RETRO_API void retro_get_system_info(retro_system_info* info) {
  memset(info, 0, sizeof *info);
  info->library_name = "Jingle Rush";
  info->library_version = "1.0";
  info->valid_extensions = "taxi|txt|bin";
  info->need_fullpath = true;
  info->block_extract = true;
}

RETRO_API void retro_get_system_av_info(retro_system_av_info* info) {
  memset(info, 0, sizeof *info);
  info->geometry.base_width = gW;
  info->geometry.base_height = gH;
  info->geometry.max_width = 1920;
  info->geometry.max_height = 1080;
  info->geometry.aspect_ratio = 16.f / 9.f;
  info->timing.fps = 60.0;
  info->timing.sample_rate = audio::kSampleRate;
}

static void registerAudioCallback();
RETRO_API bool retro_load_game(const retro_game_info* game) {
  printf("[app] retro_load_game('%s')\n", game && game->path ? game->path : "(none)");
  // (not registerAudioCallback(): retroplayer accepts SET_AUDIO_CALLBACK but never calls it)
  stage("set pixel format");
  // 16-bit frames halve the readback (the Mali's native read format) and need no conversion
  retro_pixel_format fmt = RETRO_PIXEL_FORMAT_RGB565;
  bool ok565 = !getenv("XT_PX32") && envCb(RETRO_ENVIRONMENT_SET_PIXEL_FORMAT, &fmt);
  if (!ok565) { fmt = RETRO_PIXEL_FORMAT_XRGB8888; envCb(RETRO_ENVIRONMENT_SET_PIXEL_FORMAT, &fmt); }
  g565 = ok565;
  printf("[app] pixel format %s\n", ok565 ? "RGB565" : "XRGB8888");

  if (getenv("XT_HW")) {  // frontend GL context (retroplayer accepts it but never calls context_reset)
    memset(&hw, 0, sizeof hw);
    hw.context_type = RETRO_HW_CONTEXT_OPENGLES2;
    hw.context_reset = contextReset;
    hw.context_destroy = contextDestroy;
    hw.depth = true;
    hw.stencil = false;
    hw.bottom_left_origin = true;
    hw.version_major = 2;
    hw.version_minor = 0;
    hw.cache_context = false;
    gHw = envCb(RETRO_ENVIRONMENT_SET_HW_RENDER, &hw);
    printf("[app] GLES2 hardware context accepted: %d\n", (int)gHw);
  }
  if (!gHw) {
    // software path: our own offscreen context, pixels handed over each frame
    gW = 960; gH = 540;
    stage("egl pbuffer open");
    // crash memory: a method that was in progress when the last launch died is skipped
    std::string stateDir = gLogPath.substr(0, gLogPath.rfind('/'));
    static std::string statePath;
    statePath = stateDir + "/xmas-taxi-state.txt";
    if (FILE* f = fopen(statePath.c_str(), "r")) {
      unsigned skip = 0; int m = 0;
      if (fscanf(f, "skip %u attempt %d", &skip, &m) >= 1) {
        gEglSkip = skip;
        if (m > 0) gEglSkip |= 1u << m;
      }
      fclose(f);
      printf("[app] crash memory: skip mask 0x%x\n", gEglSkip);
    }
    gEglAttempt = [](int m) {
      if (FILE* f = fopen(statePath.c_str(), "w")) { fprintf(f, "skip %u attempt %d\n", gEglSkip, m); fflush(f); fsync(fileno(f)); fclose(f); }
    };
    if (eglPbufferOpen(gW, gH)) {
      gSoft = true;
      gPixels.resize((size_t)gW * gH);
      retro_system_av_info av;
      retro_get_system_av_info(&av);
      envCb(RETRO_ENVIRONMENT_SET_SYSTEM_AV_INFO, &av);
      stage("init game");
      gfx::gQ.tex16 = !getenv("XT_TEX32");  // 16-bit textures: half the texture bandwidth
      gfx::gQ.cheapShaders = true;
      initGame(eglFbProc);
      if (gBootStarted) { stage("framebuffers"); setupPipeline(); stage("loading screen"); }
    } else {
      printf("[app] FATAL: no hardware context and no EGL pbuffer\n");
    }
  }
  return true;  // keep running even if video failed: the log is what matters then
}

RETRO_API bool retro_load_game_special(unsigned, const retro_game_info*, size_t) { return false; }
RETRO_API void retro_unload_game(void) { stopAudioThread(); printf("[app] unload\n"); publishLog("unload"); }
RETRO_API unsigned retro_get_region(void) { return RETRO_REGION_NTSC; }
RETRO_API void retro_reset(void) {}
RETRO_API size_t retro_serialize_size(void) { return 0; }
RETRO_API bool retro_serialize(void*, size_t) { return false; }
RETRO_API bool retro_unserialize(const void*, size_t) { return false; }
RETRO_API void retro_cheat_reset(void) {}
RETRO_API void retro_cheat_set(unsigned, bool, const char*) {}
RETRO_API void* retro_get_memory_data(unsigned) { return nullptr; }
RETRO_API size_t retro_get_memory_size(unsigned) { return 0; }

static Input readInput() {
  inputPollCb();
  auto B = [](unsigned id) { return inputStateCb(0, RETRO_DEVICE_JOYPAD, 0, id) != 0; };
  static uint32_t prevMask = 0;
  uint32_t mask = 0;
  for (unsigned i = 0; i < 16; i++) if (B(i)) mask |= 1u << i;
  if (mask != prevMask && mask) printf("[input] joypad mask 0x%04x\n", mask);
  prevMask = mask;

  Input in;
  if (B(RETRO_DEVICE_ID_JOYPAD_LEFT)) in.steer = -1;
  if (B(RETRO_DEVICE_ID_JOYPAD_RIGHT)) in.steer = 1;
  float ax = inputStateCb(0, RETRO_DEVICE_ANALOG, RETRO_DEVICE_INDEX_ANALOG_LEFT, RETRO_DEVICE_ID_ANALOG_X) / 32767.f;
  if (std::fabs(ax) > 0.2f) in.steer = ax;
  // ALU panel: A = gas, B = brake/reverse, X = drift, Y = reindeer rush; stick up/down also gas/brake
  if (B(RETRO_DEVICE_ID_JOYPAD_A) || B(RETRO_DEVICE_ID_JOYPAD_UP)) in.throttle = 1;
  if (B(RETRO_DEVICE_ID_JOYPAD_B) || B(RETRO_DEVICE_ID_JOYPAD_DOWN)) in.brake = 1;
  in.drift = B(RETRO_DEVICE_ID_JOYPAD_X) || B(RETRO_DEVICE_ID_JOYPAD_R) || B(RETRO_DEVICE_ID_JOYPAD_L2);  // cabinet: L2 = 3rd button
  in.boost = B(RETRO_DEVICE_ID_JOYPAD_Y) || B(RETRO_DEVICE_ID_JOYPAD_L) || B(RETRO_DEVICE_ID_JOYPAD_R2);  // cabinet: R2 = 4th button
  bool start = B(RETRO_DEVICE_ID_JOYPAD_START);
  bool pause = B(RETRO_DEVICE_ID_JOYPAD_SELECT);
  bool a = B(RETRO_DEVICE_ID_JOYPAD_A);
  in.confirm = a && !gPrevA;
  gPrevA = a;
  in.start = start && !gPrevStart;
  in.pause = pause && !gPrevPause;
  gPrevStart = start;
  gPrevPause = pause;
  return in;
}

// ---------------------------------------------------------------------------- frame rendering
// Software-video path (this frontend never gives us its GL context): the game renders into
// one of two offscreen framebuffers while the *previous* frame is read back from the other.
// Switching framebuffers lets the Mali start on the new frame, so CPU work, GPU work and the
// slow readback overlap instead of running one after another. Costs one frame of latency.
// The scene is drawn upside down (gQ.flipY) so the bottom-up readback is already top-down,
// and in RGB565 mode the read pixels go to the frontend untouched.
static int gRW = 640, gRH = 360;  // current render size
static const int kFboW = 960, kFboH = 540;
static GLuint gFbo[2], gColor[2], gDepth[2];
static int gFboW[2], gFboH[2];   // size each buffer was last rendered at
static bool gFboFull[2];          // holds a rendered frame not yet presented
static GLuint gFboUsed[2];        // which framebuffer slot i was rendered into (plain or 4x AA)
// 4x anti-aliased twins (GL_EXT_multisampled_render_to_texture: the Mali resolves the samples
// in tile memory when the tile is written out, so AA costs little bandwidth on this GPU)
static GLuint gMsFbo[2], gMsTex[2], gMsDepth[2];
static bool gMsaaOk = false, gMsaa = false;
// zero-copy path: render into dma-buf memory the frontend reads directly (no glReadPixels)
static DmaTarget gDma[2];
static GLuint gDmaFbo[2], gDmaMsFbo[2], gDmaDepth[2];
static bool gDmaOn = false, gDmaFromBottom = true, gBenchTouch = false;
static void* gFence[2];
static int gSyncPending = -1;
static size_t gOutPitch = 0;  // bytes per row of the frame handed to the frontend
static int gCur = 0;
static bool gUseFbo = false;
static GLenum gReadFmt = GL_RGBA;  // 32-bit mode: GL_BGRA_EXT if the driver reads that natively (no swizzle)
typedef void(GL_APIENTRYP PFN_Discard)(GLenum, GLsizei, const GLenum*);
static PFN_Discard pDiscard = nullptr;

static double nowMs() {
  struct timespec t;
  clock_gettime(CLOCK_MONOTONIC, &t);
  return t.tv_sec * 1e3 + t.tv_nsec / 1e6;
}

static bool createFbos(void* (*getProc)(const char*)) {
  const GLenum colorFmt = g565 ? 0x8D62 /*GL_RGB565*/ : 0x8058 /*GL_RGBA8_OES*/;
  for (int i = 0; i < 2; i++) {
    glGenFramebuffers(1, &gFbo[i]);
    glGenRenderbuffers(1, &gColor[i]);
    glGenRenderbuffers(1, &gDepth[i]);
    glBindRenderbuffer(GL_RENDERBUFFER, gColor[i]);
    glRenderbufferStorage(GL_RENDERBUFFER, colorFmt, kFboW, kFboH);
    glBindRenderbuffer(GL_RENDERBUFFER, gDepth[i]);
    glRenderbufferStorage(GL_RENDERBUFFER, 0x81A6 /*GL_DEPTH_COMPONENT24_OES*/, kFboW, kFboH);
    glBindFramebuffer(GL_FRAMEBUFFER, gFbo[i]);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, gColor[i]);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, gDepth[i]);
    GLenum st = glCheckFramebufferStatus(GL_FRAMEBUFFER);
    if (st != GL_FRAMEBUFFER_COMPLETE) { printf("[fbo] framebuffer %d incomplete 0x%x\n", i, st); return false; }
  }
  pDiscard = (PFN_Discard)getProc("glDiscardFramebufferEXT");
  // 4x AA set, if the driver offers multisampled render-to-texture
  typedef void(GL_APIENTRYP PFN_RbMs)(GLenum, GLsizei, GLenum, GLsizei, GLsizei);
  typedef void(GL_APIENTRYP PFN_TexMs)(GLenum, GLenum, GLenum, GLuint, GLint, GLsizei);
  PFN_RbMs rbMs = (PFN_RbMs)getProc("glRenderbufferStorageMultisampleEXT");
  PFN_TexMs texMs = (PFN_TexMs)getProc("glFramebufferTexture2DMultisampleEXT");
  const char* ext = (const char*)glGetString(GL_EXTENSIONS);
  if (rbMs && texMs && ext && strstr(ext, "GL_EXT_multisampled_render_to_texture") && !getenv("XT_NO_MSAA")) {
    gMsaaOk = true;
    for (int i = 0; i < 2 && gMsaaOk; i++) {
      glGenTextures(1, &gMsTex[i]);
      glBindTexture(GL_TEXTURE_2D, gMsTex[i]);
      if (g565) glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB, kFboW, kFboH, 0, GL_RGB, GL_UNSIGNED_SHORT_5_6_5, nullptr);
      else glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, kFboW, kFboH, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
      glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
      glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
      glGenRenderbuffers(1, &gMsDepth[i]);
      glBindRenderbuffer(GL_RENDERBUFFER, gMsDepth[i]);
      rbMs(GL_RENDERBUFFER, 4, 0x81A6 /*GL_DEPTH_COMPONENT24_OES*/, kFboW, kFboH);
      glGenFramebuffers(1, &gMsFbo[i]);
      glBindFramebuffer(GL_FRAMEBUFFER, gMsFbo[i]);
      texMs(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, gMsTex[i], 0, 4);
      glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, gMsDepth[i]);
      GLenum st = glCheckFramebufferStatus(GL_FRAMEBUFFER);
      if (st != GL_FRAMEBUFFER_COMPLETE) { printf("[fbo] 4x AA framebuffer %d incomplete 0x%x (AA off)\n", i, st); gMsaaOk = false; }
    }
    glBindTexture(GL_TEXTURE_2D, 0);
    printf("[fbo] 4x AA framebuffers: %s (gl error 0x%x)\n", gMsaaOk ? "ready" : "unavailable", glGetError());
  } else {
    printf("[fbo] no multisampled render-to-texture: AA off\n");
  }
  GLint fmt = 0, type = 0;  // queried with one of our buffers bound
  glGetIntegerv(0x8B9B /*IMPLEMENTATION_COLOR_READ_FORMAT*/, &fmt);
  glGetIntegerv(0x8B9A /*IMPLEMENTATION_COLOR_READ_TYPE*/, &type);
  if (fmt == 0x80E1 /*GL_BGRA_EXT*/ && type == GL_UNSIGNED_BYTE) gReadFmt = 0x80E1;
  if (getenv("XT_FORCE_BGRA")) gReadFmt = 0x80E1;  // off-device test of the direct path
  printf("[fbo] 2x %dx%d %s+D24 ready, discard=%d, native read format 0x%x type 0x%x -> reading %s\n", kFboW, kFboH,
         g565 ? "RGB565" : "RGBA8", pDiscard != nullptr, fmt, type,
         g565 ? "RGB565 (direct)" : gReadFmt == GL_RGBA ? "RGBA (swizzle)" : "BGRA (direct)");
  glBindFramebuffer(GL_FRAMEBUFFER, 0);
  return true;
}

static void resetState() {
  // the frontend may leave state behind between frames
  glDisable(GL_SCISSOR_TEST);
  glDisable(GL_STENCIL_TEST);
  glEnable(GL_DITHER);  // hides 16-bit banding in the sky gradient
  glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
  glDepthMask(GL_TRUE);
  glFrontFace(gfx::gQ.flipY ? GL_CW : GL_CCW);  // the flipped projection mirrors triangle winding
}

// Read the bound buffer. The image was drawn upside down, so GL's bottom-up rows are top-down.
static const void* readBuffer(int w, int h) {
  static std::vector<uint32_t> out;
  out.resize((size_t)w * h);
  glPixelStorei(GL_PACK_ALIGNMENT, 4);  // widths are even, so 16-bit rows are 4-byte multiples
  if (g565) {
    glReadPixels(0, 0, w, h, GL_RGB, GL_UNSIGNED_SHORT_5_6_5, out.data());
  } else if (gReadFmt != GL_RGBA) {
    glReadPixels(0, 0, w, h, gReadFmt, GL_UNSIGNED_BYTE, out.data());  // BGRA bytes == XRGB8888
  } else {
    glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, out.data());
    uint32_t* p = out.data();
    for (size_t i = 0, n = (size_t)w * h; i < n; i++) {
      const uint32_t v = p[i];  // bytes R,G,B,A -> 0x00RRGGBB
      p[i] = (v & 0xFF) << 16 | (v & 0xFF00) | (v >> 16 & 0xFF);
    }
  }
  return out.data();
}

// One game frame. Returns the finished frame to show (or nullptr if none yet) and its size.
static const void* renderFrame(float dt, const Input& in, int* outW, int* outH, double* tGame, double* tRead) {
  double t0 = nowMs();
  if (!gUseFbo) {  // fallback: straight into the pbuffer, then read it
    eglMakeCurrentAgain();
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    resetState();
    gameFrame(dt, in, gRW, gRH);
    double t1 = nowMs();
    const void* px = readBuffer(gRW, gRH);
    *outW = gRW; *outH = gRH;
    gOutPitch = (size_t)gRW * (g565 ? 2 : 4);
    *tGame = t1 - t0; *tRead = nowMs() - t1;
    return px;
  }
  eglMakeCurrentAgain();
  int c = gCur, p = 1 - gCur;
  if (gDmaOn) {
    const GLuint fb = gMsaa ? gDmaMsFbo[c] : gDmaFbo[c];
    glBindFramebuffer(GL_FRAMEBUFFER, fb);
    resetState();
    gameFrame(dt, in, gRW, gRH);
    if (pDiscard) { const GLenum att[] = {GL_DEPTH_ATTACHMENT}; pDiscard(GL_FRAMEBUFFER, 1, att); }
    gFence[c] = eglFenceCreate();
    gFboW[c] = gRW; gFboH[c] = gRH; gFboFull[c] = true;
    double t1 = nowMs();
    glBindFramebuffer(GL_FRAMEBUFFER, gMsaa ? gDmaMsFbo[p] : gDmaFbo[p]);  // hands frame c to the GPU
    const void* px = nullptr;
    if (gFboFull[p]) {
      eglFenceWait(gFence[p]);
      gFence[p] = nullptr;
      eglDmaSync(gDma[p], true);
      const int h = gFboH[p];
      px = gDma[p].map + (gDmaFromBottom ? 0 : (size_t)(kFboH - h) * gDma[p].stride);
      gOutPitch = gDma[p].stride;
      *outW = gFboW[p]; *outH = h;
      gFboFull[p] = false;
      gSyncPending = p;
      if (gBenchTouch) {  // the benchmark has no frontend: read the frame like it would
        static std::vector<unsigned char> sink;
        const size_t rowB = (size_t)gFboW[p] * (g565 ? 2 : 4);
        sink.resize(rowB * h);
        for (int y = 0; y < h; y++) memcpy(&sink[y * rowB], (const unsigned char*)px + (size_t)y * gOutPitch, rowB);
        eglDmaSync(gDma[p], false);
        gSyncPending = -1;
      }
    }
    gCur = p;
    *tGame = t1 - t0; *tRead = nowMs() - t1;
    return px;
  }
  const GLuint fb = gMsaa ? gMsFbo[c] : gFbo[c];
  glBindFramebuffer(GL_FRAMEBUFFER, fb);
  resetState();
  gameFrame(dt, in, gRW, gRH);
  if (pDiscard) { const GLenum att[] = {GL_DEPTH_ATTACHMENT}; pDiscard(GL_FRAMEBUFFER, 1, att); }
  gFboW[c] = gRW; gFboH[c] = gRH; gFboFull[c] = true; gFboUsed[c] = fb;
  double t1 = nowMs();
  // switching to the other buffer hands this frame to the GPU; read the previous one meanwhile
  glBindFramebuffer(GL_FRAMEBUFFER, gFboFull[p] ? gFboUsed[p] : (gMsaa ? gMsFbo[p] : gFbo[p]));
  const void* px = nullptr;
  if (gFboFull[p]) {
    px = readBuffer(gFboW[p], gFboH[p]);
    *outW = gFboW[p]; *outH = gFboH[p];
    gOutPitch = (size_t)gFboW[p] * (g565 ? 2 : 4);
    gFboFull[p] = false;
  }
  gCur = p;
  *tGame = t1 - t0; *tRead = nowMs() - t1;
  return px;
}

// ---------------------------------------------------------------------------- startup benchmark
// Measures real throughput (wall time per frame with the pipeline running) for a ladder of
// settings, sharpest first, and keeps the first that holds the frame budget. For tuning it also
// times a few un-overlapped frames to split the cost into CPU, GPU and readback.
struct BenchCfg { const char* name; int w, h; bool cheap, glows; float maxPt, dd; int flakes; bool aa = false; };

static void applyCfg(const BenchCfg& c) {
  gRW = std::min(c.w, gUseFbo ? kFboW : gW);
  gRH = std::min(c.h, gUseFbo ? kFboH : gH);
  gfx::gQ.cheapShaders = c.cheap;
  gfx::gQ.glows = c.glows;
  gfx::gQ.maxPointPx = c.maxPt;
  gfx::gQ.drawDist = c.dd;
  gfx::gQ.flakes = c.flakes;
  gfx::gQ.propLodDist = 55.f;
  gfx::gQ.detailDist = 70.f;
  gfx::gQ.forestNear = 75.f;   // forest ring: real trees only up close   // tiny static-city triangles (trim, ornaments) only up close  // trees/lamps/canes beyond this use low-detail models
  gfx::gQ.fxScale = 0.6f;      // thinner smash/drift bursts: big translucent sprites are costly here
  gfx::gQ.trilinear = false;   // nearest-mip filtering: half the texture cost, barely visible
  gfx::applyQuality();
  gMsaa = c.aa && gMsaaOk;
}

// GPU cost of each part of the scene at the chosen settings: time un-overlapped frames with
// that part switched off. Drives what to optimise next.
static double gpuFrameMs(int frames) {
  Input idle;
  double gpu = 0;
  for (int f = 0; f < frames + 1; f++) {
    eglMakeCurrentAgain();
    if (gUseFbo) glBindFramebuffer(GL_FRAMEBUFFER, gMsaa ? gMsFbo[gCur] : gFbo[gCur]);
    resetState();
    glFinish();
    double a = nowMs();
    gameFrame(1.f / 60.f, idle, gRW, gRH);
    glFinish();
    if (f > 0) gpu += nowMs() - a;  // first frame warms up
  }
  return gpu / frames;
}

static void profilePasses() {
  struct P { const char* name; int skip; };
  static const P ps[] = {{"static city", gfx::SKIP_STATIC}, {"props (trees, lamps...)", gfx::SKIP_PROPS}, {"sky", gfx::SKIP_SKY},
                         {"fx quads", gfx::SKIP_FX}, {"glows", gfx::SKIP_GLOWS}, {"particles", gfx::SKIP_PARTICLES},
                         {"snowfall", gfx::SKIP_SNOW}, {"hud", gfx::SKIP_HUD}, {"vehicles/people", gfx::SKIP_MODELS}};
  const int F = 4;
  double base = gpuFrameMs(F);
  printf("[prof] whole frame %.1f ms (cpu+gpu, no overlap) at %dx%d%s\n", base, gRW, gRH, gMsaa ? " 4xAA" : "");
  for (const P& p : ps) {
    gfx::gQ.skip = p.skip;
    double t = gpuFrameMs(F);
    printf("[prof]   %-24s %5.1f ms\n", p.name, base - t);
  }
  gfx::gQ.skip = 0;
  // A/B of the cheap-GPU switches
  gfx::gQ.hudShadows = !gfx::gQ.hudShadows;
  printf("[prof]   hud text shadows cost %5.1f ms\n", (gfx::gQ.hudShadows ? 1 : -1) * (gpuFrameMs(F) - base));
  gfx::gQ.hudShadows = !gfx::gQ.hudShadows;
  gfx::gQ.leanStatic = false;
  printf("[prof]   lean static shader saves %5.1f ms\n", gpuFrameMs(F) - base);
  gfx::gQ.leanStatic = true;
  gfx::gQ.trilinear = true;
  gfx::applyQuality();
  printf("[prof]   nearest-mip filtering saves %5.1f ms\n", gpuFrameMs(F) - base);
  gfx::gQ.trilinear = false;
  gfx::applyQuality();
  bool aa = gMsaa;
  gMsaa = !aa && gMsaaOk;
  if (gMsaa != aa) printf("[prof]   4x AA costs %5.1f ms\n", aa ? base - gpuFrameMs(F) : gpuFrameMs(F) - base);
  gMsaa = aa;
  fflush(stdout);
}

static bool profileWanted();
static void runBenchmark() {
  // the full sweep (and the pass profile) only with xmas-taxi-profile.txt on the stick:
  // normally stop at the first, sharpest setting that fits the budget
  const bool sweep = profileWanted();
  // sharpest first. 4x AA at a resolution usually looks better than the next size up without it
  static const BenchCfg cfgs[] = {
    {"960x540 4xAA, glows, far",  960, 540, true, true,  36, 200, 700, true},
    {"832x468 4xAA, glows, far",  832, 468, true, true,  31, 200, 700, true},
    {"960x540 glows, far",        960, 540, true, true,  36, 200, 700},
    {"768x432 4xAA, glows, far",  768, 432, true, true,  29, 200, 700, true},
    {"832x468 glows, far",        832, 468, true, true,  31, 200, 700},
    {"704x396 4xAA, glows, far",  704, 396, true, true,  26, 200, 700, true},
    {"768x432 glows, far",        768, 432, true, true,  29, 200, 700},
    {"640x360 4xAA, glows, far",  640, 360, true, true,  24, 200, 700, true},
    {"640x360 glows, far",        640, 360, true, true,  24, 200, 700},
    {"576x324 glows",             576, 324, true, true,  18, 150, 500},
    {"512x288 no glows",          512, 288, true, false, 16, 140, 400},
    {"400x225 no glows, near",    400, 225, true, false, 12, 120, 300},
  };
  int N = sizeof cfgs / sizeof cfgs[0];
  // Cache the chosen preset per GPU + pipeline flags so repeat boots skip the benchmark completely
  const char* glRend = (const char*)glGetString(GL_RENDERER);
  std::string benchKey = std::string(glRend ? glRend : "?") + "|dma=" + (gDmaOn ? "1" : "0") +
                         "|aa=" + (gMsaaOk ? "1" : "0") + "|565=" + (g565 ? "1" : "0");
  std::string benchCache = gLogPath.substr(0, gLogPath.rfind('/')) + "/xmas-taxi-bench.txt";
  if (!sweep && !getenv("XT_BENCH")) {
    if (FILE* f = fopen(benchCache.c_str(), "r")) {
      int cachedPick = -1;
      char keyBuf[256] = {0};
      if (fscanf(f, "%d %255[^\n]", &cachedPick, keyBuf) == 2 && cachedPick >= 0 && cachedPick < N && benchKey == keyBuf) {
        fclose(f);
        applyCfg(cfgs[cachedPick]);
        printf("[bench] cached '%s' at %.1f s (set XT_BENCH=1 to re-run)\n", cfgs[cachedPick].name, bootSec());
        return;
      }
      fclose(f);
    }
  }
  gBenchTouch = true;  // zero-copy path: include the frontend-style read in the timing
  const double budgetMs = 31.0;  // ~30 fps
  Input idle;
  double wall[32];
  printf("[bench] pipelined=%d %s, budget %.0f ms per frame (wall time, pipeline running)\n", (int)gUseFbo, g565 ? "RGB565" : "XRGB8888",
         budgetMs);
  printf("[bench] %-27s %9s %9s | split (no overlap): %5s %5s %5s | draws tris\n", "", "ms/frame", "fps", "cpu", "gpu", "read");
  for (int i = 0; i < N; i++) {
    applyCfg(cfgs[i]);
    int w, h;
    double g, r;
    const int warm = sweep ? 3 : 2;
    const int frames = sweep ? 8 : 4;
    for (int f = 0; f < warm; f++) renderFrame(1.f / 60.f, idle, &w, &h, &g, &r);  // warm-up: first use + fill the pipeline
    double t0 = nowMs();
    for (int f = 0; f < frames; f++) renderFrame(1.f / 60.f, idle, &w, &h, &g, &r);
    wall[i] = (nowMs() - t0) / frames;
    // diagnostic: the same work without overlap (only when profiling; saves ~2 slow frames/preset on cold boot)
    double cpu = 0, gpu = 0, rd = 0;
    if (sweep) {
      const int split = 2;
      for (int f = 0; f < split; f++) {
        eglMakeCurrentAgain();
        if (gUseFbo) glBindFramebuffer(GL_FRAMEBUFFER, gMsaa ? gMsFbo[gCur] : gFbo[gCur]);
        resetState();
        glFinish();
        double a = nowMs();
        gameFrame(1.f / 60.f, idle, gRW, gRH);
        double b = nowMs();
        glFinish();
        double c = nowMs();
        readBuffer(gRW, gRH);
        double d = nowMs();
        cpu += b - a; gpu += c - b; rd += d - c;
      }
      cpu /= split; gpu /= split; rd /= split;
    }
    printf("[bench] %-27s %6.1f ms %6.1f fps | split (no overlap): %5.1f %5.1f %5.1f | %d %dk\n", cfgs[i].name, wall[i], 1000.0 / wall[i],
           cpu, gpu, rd, gStats.draws, gStats.tris / 1000);
    fflush(stdout);
    if (!sweep && wall[i] <= budgetMs) { N = i + 1; break; }
  }
  int pick = -1;
  for (int i = 0; i < N && pick < 0; i++) if (wall[i] <= budgetMs) pick = i;
  if (pick < 0) { pick = 0; for (int i = 1; i < N; i++) if (wall[i] < wall[pick]) pick = i; }
  applyCfg(cfgs[pick]);
  for (int i = 0; i < 2; i++) {  // drop frames rendered during the benchmark
    gFboFull[i] = false;
    if (gFence[i]) { eglFenceWait(gFence[i]); gFence[i] = nullptr; }
  }
  gBenchTouch = false;
  if (FILE* f = fopen(benchCache.c_str(), "w")) { fprintf(f, "%d %s\n", pick, benchKey.c_str()); fclose(f); }
  printf("[bench] chose '%s' (%.1f ms) at %.1f s\n", cfgs[pick].name, wall[pick], bootSec());
  if (sweep) { profilePasses(); publishLog("benchmark"); }
}

// Try the zero-copy path: two dma-buf colour buffers as render targets. Kept only if a test
// pattern reads back right through the CPU mapping and that read beats glReadPixels.
static void setupDma() {
  if (!gUseFbo || !eglDmaAvailable() || getenv("XT_NO_DMA")) { printf("[dma] not available on this display\n"); return; }
  // crash memory: if the test killed the last launch, don't try again
  std::string guard = gLogPath.substr(0, gLogPath.rfind('/')) + "/xmas-taxi-dma-test.txt";
  struct stat sb;
  if (stat(guard.c_str(), &sb) == 0) { printf("[dma] skipped: the test crashed last launch (delete %s to retry)\n", guard.c_str()); return; }
  if (FILE* f = fopen(guard.c_str(), "w")) { fputs("dma test in progress\n", f); fflush(f); fsync(fileno(f)); fclose(f); }
  stage("dma test");
  typedef void(GL_APIENTRYP PFN_TexMs)(GLenum, GLenum, GLenum, GLuint, GLint, GLsizei);
  typedef void(GL_APIENTRYP PFN_Tex2D)(GLenum, GLenum, GLenum, GLuint, GLint);
  PFN_TexMs texMs = (PFN_TexMs)eglFbProc("glFramebufferTexture2DMultisampleEXT");
  PFN_Tex2D tex2D = (PFN_Tex2D)eglFbProc("glFramebufferTexture2D");
  bool ok = tex2D != nullptr;
  for (int i = 0; i < 2 && ok; i++) {
    ok = eglDmaCreate(kFboW, kFboH, g565, &gDma[i]);
    if (!ok) break;
    glGenRenderbuffers(1, &gDmaDepth[i]);
    glBindRenderbuffer(GL_RENDERBUFFER, gDmaDepth[i]);
    glRenderbufferStorage(GL_RENDERBUFFER, 0x81A6 /*DEPTH24*/, kFboW, kFboH);
    glGenFramebuffers(1, &gDmaFbo[i]);
    glBindFramebuffer(GL_FRAMEBUFFER, gDmaFbo[i]);
    tex2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, gDma[i].tex, 0);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, gDmaDepth[i]);
    GLenum st = glCheckFramebufferStatus(GL_FRAMEBUFFER);
    if (st != GL_FRAMEBUFFER_COMPLETE) { printf("[dma] framebuffer %d incomplete 0x%x\n", i, st); ok = false; break; }
    if (gMsaaOk && texMs) {
      glGenFramebuffers(1, &gDmaMsFbo[i]);
      glBindFramebuffer(GL_FRAMEBUFFER, gDmaMsFbo[i]);
      texMs(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, gDma[i].tex, 0, 4);
      glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, gMsDepth[i]);
      st = glCheckFramebufferStatus(GL_FRAMEBUFFER);
      if (st != GL_FRAMEBUFFER_COMPLETE) { printf("[dma] 4x AA framebuffer %d incomplete 0x%x\n", i, st); ok = false; break; }
    }
  }
  if (ok) {
    // test pattern: blue everywhere, red 8x8 at GL's origin (bottom-left)
    for (int pass = 0; pass < 2 && ok; pass++) {
      bool ms = pass == 1;
      if (ms && !gDmaMsFbo[0]) break;
      glBindFramebuffer(GL_FRAMEBUFFER, ms ? gDmaMsFbo[0] : gDmaFbo[0]);
      glViewport(0, 0, kFboW, kFboH);
      glDisable(GL_SCISSOR_TEST);
      glDisable(GL_DITHER);
      glClearColor(0, 0, 1, 1);
      glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
      glEnable(GL_SCISSOR_TEST);
      glScissor(0, 0, 8, 8);
      glClearColor(1, 0, 0, 1);
      glClear(GL_COLOR_BUFFER_BIT);
      glDisable(GL_SCISSOR_TEST);
      glBindFramebuffer(GL_FRAMEBUFFER, gFbo[1]);  // resolve / flush
      glFinish();
      eglDmaSync(gDma[0], true);
      const unsigned char* m = gDma[0].map;
      const unsigned char* last = m + (size_t)gDma[0].stride * (kFboH - 1);
      uint32_t first = g565 ? *(const uint16_t*)m : *(const uint32_t*)m & 0xFFFFFF;
      uint32_t lastPx = g565 ? *(const uint16_t*)last : *(const uint32_t*)last & 0xFFFFFF;
      eglDmaSync(gDma[0], false);
      const uint32_t red = g565 ? 0xF800 : 0xFF0000, blue = g565 ? 0x001F : 0x0000FF;
      printf("[dma] test %s: first pixel 0x%x, last row 0x%x (red 0x%x blue 0x%x)\n", ms ? "4xAA" : "plain", first, lastPx, red, blue);
      if (first == red && lastPx == blue) gDmaFromBottom = true;
      else if (first == blue && lastPx == red) gDmaFromBottom = false;
      else { printf("[dma] test pattern wrong\n"); ok = false; }
    }
    glEnable(GL_DITHER);
  }
  if (ok) {
    // speed: what the frontend's read of the mapping costs vs. glReadPixels
    const int bpp = g565 ? 2 : 4, rowB = kFboW * bpp;
    static std::vector<unsigned char> scratch((size_t)rowB * kFboH);
    double t0 = nowMs();
    for (int k = 0; k < 3; k++) {
      eglDmaSync(gDma[0], true);
      for (int y = 0; y < kFboH; y++) memcpy(&scratch[(size_t)y * rowB], gDma[0].map + (size_t)y * gDma[0].stride, rowB);
      eglDmaSync(gDma[0], false);
    }
    double mapMs = (nowMs() - t0) / 3;
    glBindFramebuffer(GL_FRAMEBUFFER, gFbo[0]);
    glFinish();
    t0 = nowMs();
    for (int k = 0; k < 3; k++) readBuffer(kFboW, kFboH);
    double readMs = (nowMs() - t0) / 3;
    printf("[dma] %dx%d: reading the mapping %.1f ms vs glReadPixels %.1f ms, rows from %s\n", kFboW, kFboH, mapMs, readMs,
           gDmaFromBottom ? "bottom (as glReadPixels)" : "top");
    ok = mapMs < readMs * 0.85;
    if (!ok) printf("[dma] not faster: keeping glReadPixels\n");
  }
  glBindFramebuffer(GL_FRAMEBUFFER, 0);
  remove(guard.c_str());
  gDmaOn = ok;
  printf("[dma] zero-copy path %s (gl error 0x%x)\n", ok ? "ON" : "off", glGetError());
  fflush(stdout);
}

static void setupPipeline() {
  gfx::gQ.flipY = true;  // every software path reads back bottom-up
  gUseFbo = createFbos(eglFbProc);
  if (!gUseFbo) printf("[fbo] falling back to direct pbuffer rendering\n");
  setupDma();
  if (gDmaOn && !gDmaFromBottom) gfx::gQ.flipY = false;  // memory already top-down
}

// ------------------------------------------------------------------ audio thread
// retroplayer's ALSA buffer is only 1881 samples (~43 ms) and it was fed once per video frame
// (24-41 ms, stalls up to 66 ms), so it ran dry and crackled. A thread on another core tops it
// up every few ms instead, independent of rendering. <stick>/xmas-taxi-audio-mainthread.txt
// switches back to feeding from retro_run.
static pthread_t gAudioThread;
static bool gAudioThreadOn = false;
static std::atomic<bool> gAudioQuit{false};
static std::atomic<double> gLastRunMs{0};
static std::atomic<int> gAudioCbMaxUs{0}, gAudioGaps{0};
static std::atomic<long> gAudioOffered{0}, gAudioAccepted{0}, gAudioCbCalls{0};
static std::atomic<bool> gAudioBackpressure{false};  // frontend accepted less than offered at least once
static std::atomic<bool> gAudioCbMode{false};        // frontend pulls via RETRO_ENVIRONMENT_SET_AUDIO_CALLBACK

// Mixed but not yet accepted by the frontend: offered again before mixing more, so a frontend that
// takes only what fits in its buffer paces us at the sound chip's own rate (no clock drift).
static int16_t gPend[1024 * 2];
static int gPendOff = 0, gPendN = 0;

static void mixInto(int n, bool live) {
  static float fbuf[1024 * 2];
  if (live) audio::render(fbuf, n);
  else memset(fbuf, 0, sizeof(float) * 2 * n);
  for (int i = 0; i < n * 2; i++) {
    float v = fbuf[i] * 32767.f;
    gPend[i] = (int16_t)(v > 32767.f ? 32767.f : v < -32768.f ? -32768.f : v);
  }
  gPendOff = 0; gPendN = n;
}

// Offer what is pending; returns frames the frontend took.
static int offerPending() {
  if (!audioBatchCb || gPendN <= 0) return 0;
  // Each sample is offered exactly once. retroplayer returns 0 from the batch callback yet keeps
  // the samples, so its return value can't be used for backpressure (re-offering what it
  // "refused" flooded it with ~500k frames/s until the cabinet ran out of memory).
  size_t took = audioBatchCb(gPend + gPendOff * 2, (size_t)gPendN);
  gAudioOffered += gPendN; gAudioAccepted += (long)std::min(took, (size_t)gPendN);
  int n = gPendN;
  gPendOff += n; gPendN = 0;
  return n;
}

static void audioOut(int n, bool live) {  // game-thread fallback: mix n frames and hand them over
  mixInto(n, live);
  offerPending();
  gPendN = 0;
}

static void RETRO_CALLCONV frontendWantsAudio() {  // SET_AUDIO_CALLBACK mode (frontend's thread)
  gAudioCbCalls++;
  if (gPendN <= 0) mixInto(512, gReady && nowMs() - gLastRunMs.load() < 250);
  offerPending();
}
static void RETRO_CALLCONV frontendAudioState(bool) {}

static void* audioThreadMain(void*) {
  const double rate = audio::kSampleRate;
  double start = -1, produced = 0, lastOut = 0;
  while (!gAudioQuit.load()) {
    double now = nowMs();
    if (now - gLastRunMs.load() > 250) {  // frontend menu / paused: retro_run stopped, so stop too
      start = -1;
      usleep(5000);
      continue;
    }
    if (start < 0) { start = now; produced = 0; lastOut = now; gPendN = 0; }
    // With backpressure the frontend's full buffer limits us, so aim well past it; without, keep
    // ~28 ms queued by the clock.
    const double lead = 0.06 * rate;  // ~60 ms queued ahead (28 ms still crackled now and then)
    if (gPendN > 0) {  // frontend was full: retry shortly
      if (offerPending() == 0) usleep(2000);
      else lastOut = nowMs();
      continue;
    }
    double want = (now - start) / 1000.0 * rate + lead - produced;
    if (want > 0.5 * rate) { start = now; produced = 0; want = lead; }  // far behind (stall): resync
    if (want < 256) { usleep(2000); continue; }
    int n = want > 1024 ? 1024 : (int)want;
    if (now - lastOut > 40) gAudioGaps++;
    mixInto(n, gReady);
    produced += n;
    double t0 = nowMs();
    offerPending();
    lastOut = nowMs();
    int us = (int)((lastOut - t0) * 1000);
    if (us > gAudioCbMaxUs.load()) gAudioCbMaxUs = us;
  }
  return nullptr;
}

// ------------------------------------------------------------------ ALSA monitor (diagnostics)
// Watches retroplayer's playback stream through /proc/asound/cardN/pcmNp/sub0/status every ~1 ms:
// how full the DAC buffer gets, underruns, the real DAC rate, and *when* retroplayer writes to
// ALSA (during our retro_run, between calls, and the longest pause between writes). If writes
// only happen between retro_run calls, a frame longer than the ~43 ms buffer always underruns
// no matter how we feed audio_batch_cb.
static std::atomic<bool> gInRun{false};
static pthread_t gAlsaMonThread;
static bool gAlsaMonOn = false;
static std::string gAlsaStatusPath;
static int gAlsaBufFrames = 0;
struct AlsaWin {
  int polls = 0, xrunPolls = 0, xruns = 0, lowPolls = 0;
  long minDelay = 1 << 30, maxDelay = 0;
  long wroteInRun = 0, wroteOutRun = 0;
  double maxWriteGapMs = 0, hwFrames = 0, hwMs = 0;
};
static std::mutex gAlsaWinLock;
static AlsaWin gAlsaWin;

static bool readAlsaStatus(char* st, size_t stN, long* delay, long* avail, long* hw, long* appl) {
  int fd = open(gAlsaStatusPath.c_str(), O_RDONLY);
  if (fd < 0) return false;
  char buf[1024];
  int n = (int)read(fd, buf, sizeof(buf) - 1);
  close(fd);
  if (n <= 0) return false;
  buf[n] = 0;
  *delay = *avail = *hw = *appl = -1;
  st[0] = 0;
  for (char* l = buf; l && *l; ) {
    char* nl = strchr(l, '\n');
    if (nl) *nl = 0;
    char key[32];
    char val[64];
    if (sscanf(l, " %31[^: ] : %63s", key, val) == 2) {
      if (!strcmp(key, "state")) snprintf(st, stN, "%s", val);
      else if (!strcmp(key, "delay")) *delay = atol(val);
      else if (!strcmp(key, "avail")) *avail = atol(val);
      else if (!strcmp(key, "hw_ptr")) *hw = atol(val);
      else if (!strcmp(key, "appl_ptr")) *appl = atol(val);
    }
    l = nl ? nl + 1 : nullptr;
  }
  return st[0] != 0;
}

static void* alsaMonMain(void*) {
  long lastAppl = -1, lastHw = -1;
  double lastWrite = nowMs(), lastHwT = 0;
  bool wasRunning = false;
  while (!gAudioQuit.load()) {
    char st[32];
    long delay, avail, hw, appl;
    double t = nowMs();
    if (!readAlsaStatus(st, sizeof st, &delay, &avail, &hw, &appl)) { usleep(1000); continue; }
    const bool running = !strcmp(st, "RUNNING"), xrun = !strcmp(st, "XRUN");
    {
      std::lock_guard<std::mutex> lk(gAlsaWinLock);
      AlsaWin& w = gAlsaWin;
      w.polls++;
      if (xrun) w.xrunPolls++;
      if (wasRunning && !running) w.xruns++;  // XRUN, or already re-prepared by retroplayer
      if (running && delay >= 0) {
        w.minDelay = std::min(w.minDelay, delay);
        w.maxDelay = std::max(w.maxDelay, delay);
        if (delay < 441) w.lowPolls++;  // under 10 ms left in the DAC
      }
      if (appl >= 0 && lastAppl >= 0 && appl != lastAppl) {
        long d = appl - lastAppl;
        if (d > 0 && d < 1 << 20) (gInRun.load() ? w.wroteInRun : w.wroteOutRun) += d;
        w.maxWriteGapMs = std::max(w.maxWriteGapMs, t - lastWrite);
        lastWrite = t;
      }
      if (running && hw >= 0 && lastHw >= 0 && hw > lastHw && hw - lastHw < 1 << 20) {
        w.hwFrames += hw - lastHw;
        w.hwMs += t - lastHwT;
      }
    }
    wasRunning = running;
    lastAppl = appl;
    lastHw = running ? hw : -1;
    lastHwT = t;
    usleep(1000);
  }
  return nullptr;
}

static void startAlsaMonitor() {
  // find the playback substream retroplayer has open
  char path[128];
  for (int c = 0; c < 4 && gAlsaStatusPath.empty(); c++)
    for (int d = 0; d < 8 && gAlsaStatusPath.empty(); d++) {
      snprintf(path, sizeof path, "/proc/asound/card%d/pcm%dp/sub0/status", c, d);
      FILE* f = fopen(path, "r");
      if (!f) continue;
      char line[128] = {0};
      if (fgets(line, sizeof line, f) && strstr(line, "state:")) gAlsaStatusPath = path;  // "closed" when not open
      fclose(f);
      if (!gAlsaStatusPath.empty()) {
        snprintf(path, sizeof path, "/proc/asound/card%d/pcm%dp/sub0/hw_params", c, d);
        if (FILE* h = fopen(path, "r")) {
          char l[128];
          printf("[alsa] %s\n", path);
          while (fgets(l, sizeof l, h)) {
            printf("[alsa]   %s", l);
            sscanf(l, "buffer_size: %d", &gAlsaBufFrames);
          }
          fclose(h);
        }
      }
    }
  if (gAlsaStatusPath.empty()) { printf("[alsa] no running playback stream found in /proc/asound\n"); return; }
  gAlsaMonOn = pthread_create(&gAlsaMonThread, nullptr, alsaMonMain, nullptr) == 0;
  printf("[alsa] monitoring %s (buffer %d frames): %s\n", gAlsaStatusPath.c_str(), gAlsaBufFrames, gAlsaMonOn ? "on" : "FAILED");
}

static void logAlsaWindow() {
  if (!gAlsaMonOn) return;
  AlsaWin w;
  { std::lock_guard<std::mutex> lk(gAlsaWinLock); w = gAlsaWin; gAlsaWin = AlsaWin(); }
  long wrote = w.wroteInRun + w.wroteOutRun;
  printf("[alsa] underruns %d (xrun polls %d/%d), DAC fill min %ld max %ld frames, <10ms left %d polls, "
         "written %ld (%.0f%% during retro_run), longest write gap %.1f ms, DAC rate %.1f Hz\n",
         w.xruns, w.xrunPolls, w.polls, w.minDelay == 1 << 30 ? -1 : w.minDelay, w.maxDelay, w.lowPolls, wrote,
         wrote ? 100.0 * w.wroteInRun / wrote : 0.0, w.maxWriteGapMs, w.hwMs > 0 ? w.hwFrames * 1000.0 / w.hwMs : 0.0);
}

static void registerAudioCallback() {
  std::string st = findStick();
  struct stat sb;
  if (!st.empty() && stat((st + "/xmas-taxi-audio-nopull.txt").c_str(), &sb) == 0) return;
  static retro_audio_callback acb = {frontendWantsAudio, frontendAudioState};
  gAudioCbMode = envCb && envCb(RETRO_ENVIRONMENT_SET_AUDIO_CALLBACK, &acb);
  printf("[audio] frontend audio callback: %s\n", gAudioCbMode ? "accepted" : "not supported");
}

static void startAudioThread() {
  if (gAudioCbMode) return;
  std::string st = findStick();
  struct stat sb;
  if (!st.empty() && stat((st + "/xmas-taxi-audio-mainthread.txt").c_str(), &sb) == 0) {
    printf("[audio] feeding from the game thread (xmas-taxi-audio-mainthread.txt)\n");
    return;
  }
  gAudioQuit = false;
  gAudioThreadOn = pthread_create(&gAudioThread, nullptr, audioThreadMain, nullptr) == 0;
  printf("[audio] own thread %s\n", gAudioThreadOn ? "started" : "FAILED, feeding from the game thread");
}

static void stopAudioThread() {
  gAudioQuit = true;
  if (gAlsaMonOn) { pthread_join(gAlsaMonThread, nullptr); gAlsaMonOn = false; }
  if (!gAudioThreadOn) return;
  pthread_join(gAudioThread, nullptr);
  gAudioThreadOn = false;
}

RETRO_API void retro_run(void) {
  gInRun = true;
  struct RunFlag { ~RunFlag() { gInRun = false; } } runFlag;
  gLastRunMs = nowMs();
  static bool audioStarted = false;
  static double firstRun = 0;
  if (!firstRun) firstRun = nowMs();
  if (gAudioCbMode && gAudioCbCalls.load() == 0 && nowMs() - firstRun > 1500) {
    gAudioCbMode = false;  // the frontend said yes to the audio callback but never calls it
    printf("[audio] frontend never pulled audio: using our own thread\n");
  }
  if (!audioStarted && (!gAudioCbMode || gAudioCbCalls.load() > 0 || nowMs() - firstRun > 1500)) {
    audioStarted = true;
    startAudioThread();
    startAlsaMonitor();
  }
  Input in = readInput();
  // real elapsed time drives the game, so it plays at the right speed at any frame rate
  static double last = 0;
  double now = nowMs();
  double elapsed = last > 0 ? (now - last) / 1000.0 : 1.0 / 60.0;
  const double wallMs = elapsed * 1000.0;  // unclamped, for the fps log
  last = now;
  if (elapsed < 1.0 / 120.0) elapsed = 1.0 / 120.0;
  if (elapsed > 1.0 / 15.0) elapsed = 1.0 / 15.0;
  const float dt = (float)elapsed;

  static std::vector<uint32_t> blank(320 * 180, 0x400000);  // dark red in XRGB8888; dark-ish in RGB565 too
  if (gBootStarted && !gReady) {
    // Present the live loading screen immediately on frame 0, then step through world/model
    // creation one chunk per frame so the cabinet never sits on a black screen.
    static bool worldDone = false;
    auto presentLoading = [&](float prog, const char* lbl) {
      const int lw = std::min(640, gUseFbo ? kFboW : gW);
      const int lh = std::min(360, gUseFbo ? kFboH : gH);
      if (gHw) {
        glBindFramebuffer(GL_FRAMEBUFFER, (GLuint)hw.get_current_framebuffer());
        resetState();
        gameDrawLoading(lw, lh, prog, lbl, (float)bootSec());
        videoCb(RETRO_HW_FRAME_BUFFER_VALID, lw, lh, 0);
        return;
      }
      eglMakeCurrentAgain();
      if (gUseFbo && gDmaOn) {
        glBindFramebuffer(GL_FRAMEBUFFER, gDmaFbo[0]);
        resetState();
        gameDrawLoading(lw, lh, prog, lbl, (float)bootSec());
        glFinish();
        eglDmaSync(gDma[0], true);
        const unsigned char* px = gDma[0].map + (gDmaFromBottom ? 0 : (size_t)(kFboH - lh) * gDma[0].stride);
        videoCb(px, lw, lh, gDma[0].stride);
        eglDmaSync(gDma[0], false);
      } else {
        if (gUseFbo) glBindFramebuffer(GL_FRAMEBUFFER, gFbo[0]);
        resetState();
        gameDrawLoading(lw, lh, prog, lbl, (float)bootSec());
        glFinish();
        const void* px = readBuffer(lw, lh);
        videoCb(px, lw, lh, (size_t)lw * (g565 ? 2 : 4));
      }
    };
    if (gBootFrames == 0) {
      presentLoading(gBootProg, gBootLabel);
    } else if (!worldDone) {
      if (gameBootStep(&gBootProg, &gBootLabel)) {
        worldDone = true;
        gBootProg = 0.96f;
        gBootLabel = "TUNING GRAPHICS...";
      }
      presentLoading(gBootProg, gBootLabel);
    } else {
      stage("benchmark");
      if (!gHw) runBenchmark();
      stage("running");
      gReady = true;
      publishLog("load_game");
      presentLoading(1.0f, "READY TO RIDE!");
    }
    gBootFrames++;
    return;
  }
  if (gReady && gHw) {
    glBindFramebuffer(GL_FRAMEBUFFER, (GLuint)hw.get_current_framebuffer());
    resetState();
    gameFrame(dt, in, gRW, gRH);
    videoCb(RETRO_HW_FRAME_BUFFER_VALID, gRW, gRH, 0);
  } else if (gReady) {
    static double tGame = 0, tRead = 0, tWall = 0;
    static int tN = 0;
    if (gFrames < 2) stage(gFrames == 0 ? "first frame" : "second frame");
    int w = 0, h = 0;
    double g = 0, r = 0;
    // dev runs (started by the LAN loader): profile once more while actually driving, since
    // the startup profile only sees the title screen
    static bool profiledPlay = false;
    // (it stalls the game ~1.5 s, so only on request: a file xmas-taxi-profile.txt on the stick)
    static const bool wantPlayProfile = profileWanted();
    if (wantPlayProfile && !profiledPlay && gamePlaySeconds() > 6.f) {
      profiledPlay = true;
      printf("[prof] --- in play ---\n");
      profilePasses();
    }
    const void* px = renderFrame(dt, in, &w, &h, &g, &r);
    if (gFrames < 3) printf("[gl] frame %d glGetError 0x%x\n", gFrames, glGetError());
    if (px) videoCb(px, w, h, gOutPitch);
    if (gSyncPending >= 0) { eglDmaSync(gDma[gSyncPending], false); gSyncPending = -1; }
    else videoCb(blank.data(), 320, 180, 320 * 4);
    tGame += g; tRead += r; tWall += wallMs;
    if (++tN == 120) {
      printf("[perf] %.1f fps | game+submit %.1f ms, gpu wait+readback %.1f ms | %dx%d %s glows=%d dd=%.0f pipelined=%d dma=%d\n", 1000.0 * tN / tWall,
             tGame / tN, tRead / tN, gRW, gRH, gfx::gQ.cheapShaders ? "cheap" : "full", (int)gfx::gQ.glows, gfx::gQ.drawDist, (int)gUseFbo, (int)gDmaOn);
      printf("[audio] %s: offered %ld accepted %ld (%.1f s of sound in %.1f s)%s, longest call %.1f ms, gaps >40 ms %d, pulls %ld\n",
             gAudioCbMode ? "frontend pulls" : gAudioThreadOn ? "thread" : "game thread", gAudioOffered.load(), gAudioAccepted.load(),
             gAudioAccepted.load() / (double)audio::kSampleRate, tWall / 1000.0, gAudioBackpressure ? ", backpressure" : "",
             gAudioCbMaxUs.load() / 1000.0, gAudioGaps.load(), gAudioCbCalls.load());
      logAlsaWindow();
      gAudioCbMaxUs = 0; gAudioGaps = 0; gAudioOffered = 0; gAudioAccepted = 0; gAudioCbCalls = 0;
      tN = 0; tGame = tRead = tWall = 0;
    }
  } else {
    // no video yet: hand over a dark red frame so the screen isn't just black
    videoCb(blank.data(), 320, 180, 320 * 4);
  }

  // audio (fallback when the audio thread is off): as many samples as real time has passed
  if (!gAudioThreadOn && !gAudioCbMode) {
    static double owed = 0;
    owed += elapsed * audio::kSampleRate;
    while (owed >= 1) {
      int n = owed > 1024 ? 1024 : (int)owed;
      audioOut(n, gReady);
      owed -= n;
      if (owed > 4096) owed = 0;
    }
  }

  gFrames++;
  if (gFrames == 60 || gFrames == 600 || gFrames % 3600 == 0) publishLog(gFrames == 60 ? "1s" : gFrames == 600 ? "10s" : "minute");
}
#endif

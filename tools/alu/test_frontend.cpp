// Minimal libretro frontend for smoke-testing the cabinet core off-device:
//   test_frontend <core.so> <frames> <out.ppm>
// Rejects the hardware context (exercising the core's pbuffer fallback), presses Start
// at frame 30 and gas from frame 60, and saves the last video frame as a PPM.
#include <dlfcn.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>
#include "../../src/libretro/libretro.h"

static std::vector<unsigned char> lastFrame;
static unsigned lastW, lastH;
static int frame = 0;
static int gFmt = 0;
static long audioFrames = 0;

static bool env(unsigned cmd, void* data) {
  switch (cmd) {
    case RETRO_ENVIRONMENT_SET_PIXEL_FORMAT: gFmt = *(const int*)data; fprintf(stderr, "[fe] pixel format %d\n", gFmt); return true;
    case RETRO_ENVIRONMENT_SET_HW_RENDER: return false;
    case RETRO_ENVIRONMENT_SET_SUPPORT_NO_GAME: return true;
    case RETRO_ENVIRONMENT_SET_SYSTEM_AV_INFO: return true;
    case RETRO_ENVIRONMENT_GET_SAVE_DIRECTORY: *(const char**)data = "/tmp"; return true;
    default: return false;
  }
}
static void video(const void* data, unsigned w, unsigned h, size_t pitch) {
  if (!data || data == RETRO_HW_FRAME_BUFFER_VALID) return;
  lastW = w; lastH = h;
  lastFrame.resize(w * h * 3);
  for (unsigned y = 0; y < h; y++)
    for (unsigned x = 0; x < w; x++) {
      unsigned px;
      if (gFmt == RETRO_PIXEL_FORMAT_RGB565) {
        unsigned v = ((const unsigned short*)((const char*)data + y * pitch))[x];
        px = ((v >> 11) & 31) * 255 / 31 << 16 | ((v >> 5) & 63) * 255 / 63 << 8 | (v & 31) * 255 / 31;
      } else px = ((const unsigned*)((const char*)data + y * pitch))[x];
      unsigned char* d = &lastFrame[(y * w + x) * 3];
      d[0] = px >> 16; d[1] = px >> 8; d[2] = px;
    }
}
static size_t audioBatch(const int16_t*, size_t n) { audioFrames += n; return n; }
static void poll() {}
static int16_t state(unsigned port, unsigned dev, unsigned, unsigned id) {
  if (port || dev != RETRO_DEVICE_JOYPAD) return 0;
  static const bool boostTest = getenv("XT_TEST_BOOST") != nullptr;  // drive and hold boost instead of pausing
  static const bool revTest = getenv("XT_TEST_REVERSE") != nullptr;  // back up (hold B) instead
  if (id == RETRO_DEVICE_ID_JOYPAD_START) return frame == 30 || frame == 31 || (!boostTest && !revTest && (frame == 150 || frame == 151));
  if (id == RETRO_DEVICE_ID_JOYPAD_R2) return boostTest && frame > 262;
  if (id == RETRO_DEVICE_ID_JOYPAD_B) return revTest && frame > 330;
  if (id == RETRO_DEVICE_ID_JOYPAD_A) return frame > 200 && (!revTest || frame < 300);
  return 0;
}

int main(int argc, char** argv) {
  if (argc < 4) { fprintf(stderr, "usage: %s core.so frames out.ppm\n", argv[0]); return 1; }
  void* h = dlopen(argv[1], RTLD_NOW);
  if (!h) { fprintf(stderr, "dlopen: %s\n", dlerror()); return 1; }
#define SYM(n) auto n = (decltype(&::n))dlsym(h, #n); if (!n) { fprintf(stderr, "missing %s\n", #n); return 1; }
  SYM(retro_set_environment) SYM(retro_set_video_refresh) SYM(retro_set_audio_sample_batch) SYM(retro_set_input_poll)
  SYM(retro_set_input_state) SYM(retro_init) SYM(retro_load_game) SYM(retro_run) SYM(retro_deinit) SYM(retro_get_system_info)
#undef SYM
  retro_system_info si;
  retro_get_system_info(&si);
  fprintf(stderr, "core: %s %s\n", si.library_name, si.library_version);
  retro_set_environment(env);
  retro_set_video_refresh(video);
  retro_set_audio_sample_batch(audioBatch);
  retro_set_input_poll(poll);
  retro_set_input_state(state);
  retro_init();
  retro_game_info gi = {"/tmp/santa.taxi", nullptr, 0, nullptr};
  if (!retro_load_game(&gi)) { fprintf(stderr, "load_game failed\n"); return 1; }
  int n = atoi(argv[2]);
  for (frame = 0; frame < n; frame++) retro_run();
  retro_deinit();
  fprintf(stderr, "ran %d frames, %ld audio frames, last video %ux%u\n", n, audioFrames, lastW, lastH);
  if (FILE* f = fopen(argv[3], "wb")) {
    fprintf(f, "P6\n%u %u\n255\n", lastW, lastH);
    fwrite(lastFrame.data(), 1, lastFrame.size(), f);
    fclose(f);
  }
  return 0;
}

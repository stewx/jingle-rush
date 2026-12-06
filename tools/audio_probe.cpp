// Offline probe for the procedural mixer: renders ~40 s of a typical drive (music, speed loops,
// drifts, boosts, crashes, pickups) in cabinet-sized blocks and reports clipping, voice
// stealing and sample-to-sample jumps; writes the result as a WAV for listening.
// Build: g++ -O2 -std=c++17 -DXT_LIBRETRO -DXT_AUDIO_PROBE -Isrc tools/audio_probe.cpp src/audio.cpp -o build/audio_probe
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <vector>
#include "audio.h"

namespace audio { extern int gProbeSteals, gProbeActiveMax; extern float gProbePreClipMax; extern long gProbeOver1; }

int main(int argc, char** argv) {
  const int rate = audio::kSampleRate, secs = 40;
  audio::init();
  audio::setMusic(0.55f, 1.f);
  std::vector<float> all;
  std::vector<float> buf(1024 * 2);
  srand(7);
  long done = 0;
  int block = argc > 1 ? atoi(argv[1]) : 441;
  while (done < (long)rate * secs) {
    double t = done / (double)rate;
    float speed = std::min(1.0, t / 6.0) * (0.7 + 0.3 * std::sin(t * 0.7));
    float drift = std::fmod(t, 7.0) > 5.0 ? 1.f : 0.f;
    float boost = std::fmod(t, 11.0) > 9.0 ? 1.f : 0.f;
    float thr = std::fmod(t, 9.0) < 7.0 ? 1.f : 0.f;
    audio::setLoops(speed, drift, boost, std::fmod(t, 13.0) > 12.5, thr, true);
    // game events at ~40 fps
    if (rand() % 60 == 0) audio::play(SFX_CRASH, 0.8f);
    if (rand() % 90 == 0) audio::play(SFX_HORN, 0.5f, 1.f);
    if (rand() % 25 == 0) audio::play(SFX_CRUNCH, 0.9f, 1.f);
    if (rand() % 40 == 0) audio::play(SFX_SELECT, 0.5f, 1.4f);
    if (rand() % 200 == 0) audio::play(SFX_BONUS, 0.8f, 1.2f);
    if (rand() % 300 == 0) audio::play(SFX_DELIVER);
    int frame = rate / 40;
    for (int left = frame; left > 0;) {
      int n = std::min(left, block);
      audio::render(buf.data(), n);
      all.insert(all.end(), buf.begin(), buf.begin() + n * 2);
      left -= n;
      done += n;
    }
  }
  float peak = 0, jumpMax = 0;
  long clipped = 0, jumps = 0;
  for (size_t i = 0; i < all.size(); i += 2) {
    float s = all[i];
    peak = std::max(peak, std::fabs(s));
    if (std::fabs(s) > 0.5f) clipped++;  // soft clip input above 1.0
    if (i >= 2) {
      float d = std::fabs(s - all[i - 2]);
      jumpMax = std::max(jumpMax, d);
      if (d > 0.35f) jumps++;
    }
  }
  long n = (long)all.size() / 2;
  printf("block %d: %ld samples, output peak %.3f, soft-clipped hard (>0.5 out) %.2f%%, pre-clip max %.2f, >1.0 pre-clip %.2f%%\n",
         block, n, peak, 100.0 * clipped / n, audio::gProbePreClipMax, 100.0 * audio::gProbeOver1 / n);
  printf("voice steals %d, most voices at once %d, big jumps (>0.35) %ld, largest jump %.3f\n", audio::gProbeSteals,
         audio::gProbeActiveMax, jumps, jumpMax);
  FILE* f = fopen(argc > 2 ? argv[2] : "build/audio_probe.wav", "wb");
  auto w32 = [&](uint32_t v) { fwrite(&v, 4, 1, f); };
  auto w16 = [&](uint16_t v) { fwrite(&v, 2, 1, f); };
  fwrite("RIFF", 1, 4, f); w32(36 + n * 4); fwrite("WAVEfmt ", 1, 8, f); w32(16); w16(1); w16(2); w32(rate); w32(rate * 4); w16(4); w16(16);
  fwrite("data", 1, 4, f); w32(n * 4);
  for (float s : all) { int v = (int)std::lround(s * 32767.f); w16((uint16_t)(int16_t)std::max(-32768, std::min(32767, v))); }
  fclose(f);
}

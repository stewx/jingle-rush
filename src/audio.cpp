#include "audio.h"
#include "core.h"
#ifdef XT_LIBRETRO
#include <cstdint>
#include <cstring>
#include <mutex>
typedef uint8_t Uint8;
typedef uint32_t SDL_AudioDeviceID;
// the cabinet mixes on an audio thread (libretro_main.cpp), the game changes voices on its own
static std::mutex sMixLock;
#define SDL_LockAudioDevice(d) sMixLock.lock()
#define SDL_UnlockAudioDevice(d) sMixLock.unlock()
#else
#include <SDL2/SDL.h>
#endif

namespace audio {

static const int kRate = kSampleRate;
static SDL_AudioDeviceID sDev = 0;

enum Wave { W_SQUARE, W_TRI, W_SINE, W_NOISE, W_SAW };

struct Voice {
  bool on = false;
  Wave wave = W_SQUARE;
  float f0 = 440, f1 = 440;    // freq slide start/end
  float t = 0, dur = 0.2f, delay = 0;
  float vol = 0.3f, atk = 0.005f, rel = 0.1f;
  float duty = 0.5f, phase = 0;
  float lp = 1.f, lpState = 0;  // one-pole lowpass amount (1 = off)
  float vib = 0;
  uint32_t nseed = 1;
};

static const int kMaxVoices = 48;
static Voice sVoices[kMaxVoices];
static float sMaster = 0.8f;

// --- loop state
static float sSpeed = 0, sDrift = 0, sBoost = 0;
static bool sAir = false;
static float sWindLp = 0, sSkidLp = 0, sBoostLp = 0;
static uint32_t sNoise = 22222;
static float sBellTimer = 0;
// engine: 4-cylinder firing pulses through a load-dependent low-pass, rpm from speed through 5 gears
static float sThrottle = 0, sRpm = 900, sEngVol = 0;
static bool sEngineOn = false;
static double sEngPhase = 0, sEngPhase2 = 0;
static float sEngLp = 0, sEngLp2 = 0, sEngHp = 0;

// --- music
static float sMusicVol = 0, sMusicTarget = 0.5f, sTempoMul = 1.f;
static double sBeat = 0;  // position in beats

struct Note { int midi; float beats; };
// Melody: verse + chorus x2 (G major). 0 = rest.
static const Note kMelody[] = {
    // verse 1
    {62, 1}, {71, 1}, {69, 1}, {67, 1}, {62, 3}, {62, .5f}, {62, .5f},
    {62, 1}, {71, 1}, {69, 1}, {67, 1}, {64, 4},
    {64, 1}, {72, 1}, {71, 1}, {69, 1}, {66, 4},
    {74, 1}, {74, 1}, {72, 1}, {69, 1}, {71, 4},
    {62, 1}, {71, 1}, {69, 1}, {67, 1}, {62, 3}, {62, .5f}, {62, .5f},
    {62, 1}, {71, 1}, {69, 1}, {67, 1}, {64, 3}, {64, 1},
    {64, 1}, {72, 1}, {71, 1}, {69, 1}, {74, 1}, {74, 1}, {74, 1}, {74, 1},
    {76, 1}, {74, 1}, {72, 1}, {69, 1}, {67, 2}, {74, 2},
    // chorus
    {71, 1}, {71, 1}, {71, 2}, {71, 1}, {71, 1}, {71, 2},
    {71, 1}, {74, 1}, {67, 1.5f}, {69, .5f}, {71, 4},
    {72, 1}, {72, 1}, {72, 1.5f}, {72, .5f}, {72, 1}, {71, 1}, {71, 1}, {71, .5f}, {71, .5f},
    {71, 1}, {69, 1}, {69, 1}, {71, 1}, {69, 2}, {74, 2},
    {71, 1}, {71, 1}, {71, 2}, {71, 1}, {71, 1}, {71, 2},
    {71, 1}, {74, 1}, {67, 1.5f}, {69, .5f}, {71, 4},
    {72, 1}, {72, 1}, {72, 1.5f}, {72, .5f}, {72, 1}, {71, 1}, {71, 1}, {71, .5f}, {71, .5f},
    {74, 1}, {74, 1}, {72, 1}, {69, 1}, {67, 4},
};
// One chord root per bar (4 beats), 32 bars.
static const int kBass[] = {
    43, 43, 43, 48, 48, 50, 50, 43,  43, 43, 43, 48, 48, 50, 50, 43,
    43, 43, 43, 43, 48, 43, 45, 50,  43, 43, 43, 43, 48, 43, 50, 43,
};
static const int kMelodyN = sizeof(kMelody) / sizeof(kMelody[0]);
static float sMelodyLen = 0;

static float mtof(float m) { return 440.f * std::pow(2.f, (m - 69.f) / 12.f); }

static float noise1(uint32_t& s) { s ^= s << 13; s ^= s >> 17; s ^= s << 5; return (s & 0xffff) / 32768.f - 1.f; }

#ifdef XT_AUDIO_PROBE
int gProbeSteals = 0, gProbeActiveMax = 0;
float gProbePreClipMax = 0;
long gProbeOver1 = 0;
#define PROBE(x) x
#else
#define PROBE(x)
#endif

static Voice* alloc() {
  for (auto& v : sVoices) if (!v.on) return &v;
  PROBE(gProbeSteals++;)
  // steal the oldest
  Voice* best = &sVoices[0];
  for (auto& v : sVoices) if (v.t / v.dur > best->t / best->dur) best = &v;
  return best;
}

static void spawn(Wave w, float f0, float f1, float dur, float vol, float delay = 0, float lp = 1.f, float duty = 0.5f, float rel = 0.08f) {
  Voice* v = alloc();
  *v = Voice();
  v->on = true; v->wave = w; v->f0 = f0; v->f1 = f1; v->dur = dur; v->vol = vol; v->delay = delay; v->lp = lp; v->duty = duty;
  v->rel = std::min(rel, dur * 0.8f);
  v->nseed = 1234567u + (uint32_t)(f0 * 13);
}

static float renderVoice(Voice& v, float dt) {
  if (v.delay > 0) { v.delay -= dt; return 0; }
  float k = v.t / v.dur;
  float f = lerpf(v.f0, v.f1, k);
  if (v.vib > 0) f *= 1.f + v.vib * std::sin(v.t * 36.f);
  v.phase += f * dt;
  v.phase -= std::floor(v.phase);
  float s;
  switch (v.wave) {
    case W_SQUARE: s = v.phase < v.duty ? 1.f : -1.f; break;
    case W_TRI: s = 4.f * std::fabs(v.phase - 0.5f) - 1.f; break;
    case W_SINE: s = std::sin(v.phase * 2 * kPi); break;
    case W_SAW: s = 2.f * v.phase - 1.f; break;
    default: s = noise1(v.nseed); break;
  }
  v.lpState += (s - v.lpState) * v.lp;
  s = v.lpState;
  float env = std::min(1.f, v.t / v.atk);
  float tr = v.dur - v.t;
  if (tr < v.rel) env *= tr / v.rel;
  v.t += dt;
  if (v.t >= v.dur) v.on = false;
  return s * env * v.vol;
}

// --- music sequencer (runs in audio thread)
static int sMelIdx = 0;
static double sMelNext = 0;
static double sNextBassBeat = 0;
static double sNextDrumHalf = 0;

static void musicTick(double prevBeat, double beat) {
  // melody
  if (sMelIdx == 0 && sMelNext == 0) sMelNext = 0;
  while (beat >= sMelNext) {
    const Note& n = kMelody[sMelIdx];
    float spb = 60.f / (172.f * sTempoMul);
    if (n.midi > 0) {
      float d = n.beats * spb * 0.92f;
      Voice* v = alloc();
      *v = Voice();
      v->on = true; v->wave = W_SQUARE; v->duty = 0.25f; v->f0 = v->f1 = mtof((float)n.midi + 12);
      v->dur = d; v->vol = 0.10f * sMusicVol; v->rel = std::min(0.06f, d * 0.5f); v->vib = n.beats >= 2 ? 0.006f : 0;
      v->lp = 0.6f;
      // octave-down sine doubling for warmth
      spawn(W_TRI, mtof((float)n.midi), mtof((float)n.midi), d, 0.07f * sMusicVol);
    }
    sMelNext += n.beats;
    sMelIdx++;
    if (sMelIdx >= kMelodyN) { sMelIdx = 0; }
  }
  float spb = 60.f / (172.f * sTempoMul);
  // bass: root on beats 1,3 / fifth on 2,4 (boom-chick)
  while (beat >= sNextBassBeat) {
    int bi = (int)std::fmod(sNextBassBeat, sMelodyLen);
    int bar = (bi / 4) % 32, inBar = bi % 4;
    int root = kBass[bar];
    int note = (inBar % 2 == 0) ? root : root + 7;
    spawn(W_TRI, mtof((float)note), mtof((float)note), spb * 0.85f, 0.22f * sMusicVol);
    // kick on 1 & 3, snare on 2 & 4
    if (inBar % 2 == 0) spawn(W_SINE, 120, 40, 0.14f, 0.45f * sMusicVol);
    else spawn(W_NOISE, 0, 0, 0.12f, 0.16f * sMusicVol, 0, 0.5f);
    sNextBassBeat += 1;
  }
  // sleigh bells shaker on 8ths
  while (beat >= sNextDrumHalf) {
    bool off = std::fmod(sNextDrumHalf, 1.0) > 0.25;
    spawn(W_NOISE, 0, 0, 0.05f, (off ? 0.05f : 0.035f) * sMusicVol, 0, 0.9f);
    spawn(W_SQUARE, 5200, 5100, 0.04f, 0.012f * sMusicVol, 0, 1.f, 0.5f);
    sNextDrumHalf += 0.5;
  }
  (void)prevBeat;
}

static void callback(void*, Uint8* stream, int len) {
  float* out = (float*)stream;
  int n = len / (int)(sizeof(float) * 2);
  const float dt = 1.f / kRate;
  // block-rate updates
  sMusicVol += (sMusicTarget - sMusicVol) * std::min(1.f, n * dt * 2.f);
  double prev = sBeat;
  sBeat += n * dt * (172.0 * sTempoMul / 60.0);
  if (sMusicVol > 0.01f) musicTick(prev, sBeat);
  else { sBeat = 0; sMelIdx = 0; sMelNext = 0; sNextBassBeat = 0; sNextDrumHalf = 0; }  // restart song in sync

  // engine rpm: climbs through each gear, drops on the shift; free-revs in the air or standing
  {
    static const float tops[5] = {0.16f, 0.32f, 0.5f, 0.72f, 1.0f};
    float s = sSpeed, lo = 0, frac = 0;
    int g = 0;
    while (g < 4 && s > tops[g]) { lo = tops[g]; g++; }
    frac = saturate((s - lo) / (tops[g] - lo));
    float target = (g == 0 ? 950.f : 2300.f) + frac * (g == 0 ? 4300.f : 3600.f);
    if (s < 0.03f) target = 900.f + sThrottle * 2600.f;  // revving on the spot
    target += sThrottle * 350.f + sBoost * 600.f;
    if (sAir) target = std::max(target, 3800.f + sThrottle * 2200.f);
    float k = std::min(1.f, n * dt * (target < sRpm ? 9.f : 6.f));
    sRpm += (target - sRpm) * k;
    float vol = sEngineOn ? 0.045f + 0.07f * sThrottle + 0.035f * s + 0.03f * sBoost : 0.f;
    sEngVol += (vol - sEngVol) * std::min(1.f, n * dt * 6.f);
  }
  const float engF = sRpm / 60.f * 2.f;                                   // firing frequency
  const float engLoad = saturate(sThrottle * 0.7f + sSpeed * 0.3f + sBoost * 0.3f);
  const float engCut = 0.035f + 0.11f * engLoad + sRpm * 0.000006f;       // brighter under load

  float windAmt = 0.015f + sSpeed * 0.09f + (sAir ? 0.05f : 0);
  float windLp = 0.02f + sSpeed * 0.08f;
  for (int i = 0; i < n; i++) {
    float s = 0;
    for (auto& v : sVoices) if (v.on) s += renderVoice(v, dt);
    float nz = noise1(sNoise);
    sWindLp += (nz - sWindLp) * windLp;
    s += sWindLp * windAmt * 2.f;
    sSkidLp += (nz - sSkidLp) * 0.25f;
    s += sSkidLp * sDrift * 0.12f;
    sBoostLp += (nz - sBoostLp) * 0.12f;
    s += sBoostLp * sBoost * 0.2f;
    if (sEngVol > 0.001f) {
      sEngPhase += engF * dt;
      sEngPhase -= std::floor(sEngPhase);
      sEngPhase2 += engF * 0.5f * dt;
      sEngPhase2 -= std::floor(sEngPhase2);
      float fr = (float)sEngPhase;
      float pulse = std::exp(-5.f * fr) - 0.2f;                            // combustion kick
      float lope = 0.3f * std::sin((float)sEngPhase2 * 2.f * kPi);          // uneven firing
      float grit = 0.25f * nz * std::exp(-9.f * fr);                       // exhaust rasp
      float raw = pulse + lope + grit;
      sEngLp += (raw - sEngLp) * engCut;
      sEngLp2 += (sEngLp - sEngLp2) * engCut;
      sEngHp += (sEngLp2 - sEngHp) * 0.002f;                               // remove DC
      s += (sEngLp2 - sEngHp) * sEngVol * 4.f;
    }
    s *= sMaster;
    PROBE({ float a = std::fabs(s); if (a > gProbePreClipMax) gProbePreClipMax = a; if (a > 1.f) gProbeOver1++;
            int act = 0; for (auto& v : sVoices) act += v.on; if (act > gProbeActiveMax) gProbeActiveMax = act; })
    s = s / (1.f + std::fabs(s));  // soft clip
    out[i * 2] = out[i * 2 + 1] = s;
  }
}

void render(float* out, int frames) {  // pull mode (libretro): interleaved stereo
  SDL_LockAudioDevice(sDev);
  callback(nullptr, (Uint8*)out, frames * (int)sizeof(float) * 2);
  SDL_UnlockAudioDevice(sDev);
}

#ifdef XT_LIBRETRO
bool init() {
  for (auto& n : kMelody) sMelodyLen += n.beats;
  sDev = 1;  // "device" open: render() is driven by the frontend
  return true;
}
#else
bool init() {
  for (auto& n : kMelody) sMelodyLen += n.beats;
  SDL_AudioSpec want, have;
  SDL_zero(want);
  want.freq = kRate;
  want.format = AUDIO_F32SYS;
  want.channels = 2;
  want.samples = 1024;
  want.callback = callback;
  sDev = SDL_OpenAudioDevice(nullptr, 0, &want, &have, 0);
  if (!sDev) { SDL_Log("audio open failed: %s", SDL_GetError()); return false; }
  SDL_PauseAudioDevice(sDev, 0);
  return true;
}
#endif

void setMaster(float v) { if (sDev) SDL_LockAudioDevice(sDev); sMaster = v; if (sDev) SDL_UnlockAudioDevice(sDev); }

void setMusic(float volume, float tempoMul) {
  if (!sDev) return;
  SDL_LockAudioDevice(sDev);
  sMusicTarget = volume;
  sTempoMul = tempoMul;
  SDL_UnlockAudioDevice(sDev);
}

void setLoops(float speed01, float drift, float boost, bool air, float throttle, bool engine) {
  if (!sDev) return;
  SDL_LockAudioDevice(sDev);
  sSpeed = saturate(speed01); sDrift = saturate(drift); sBoost = saturate(boost); sAir = air;
  sThrottle = saturate(throttle); sEngineOn = engine;
  SDL_UnlockAudioDevice(sDev);
}

void play(Sfx s, float vol, float p) {
  if (!sDev) return;
  SDL_LockAudioDevice(sDev);
  switch (s) {
    case SFX_DELIVER: {  // bright bell arpeggio + cash ding
      const int notes[] = {84, 88, 91, 96, 100};
      for (int i = 0; i < 5; i++) {
        spawn(W_SQUARE, mtof(notes[i]) * p, mtof(notes[i]) * p, 0.28f, 0.10f * vol, i * 0.06f, 0.7f, 0.25f, 0.2f);
        spawn(W_SINE, mtof(notes[i] + 12) * p, mtof(notes[i] + 12) * p, 0.4f, 0.06f * vol, i * 0.06f);
      }
      spawn(W_SINE, 2093, 2093, 0.6f, 0.08f * vol, 0.32f);
      break;
    }
    case SFX_PICKUP:
      spawn(W_SQUARE, 400 * p, 1600 * p, 0.25f, 0.10f * vol, 0, 0.6f, 0.3f);
      spawn(W_SINE, 800 * p, 2400 * p, 0.3f, 0.08f * vol, 0.05f);
      break;
    case SFX_CRASH:
      spawn(W_NOISE, 0, 0, 0.35f * p, 0.5f * vol, 0, 0.35f, 0.5f, 0.3f);
      spawn(W_SINE, 140, 35, 0.3f, 0.6f * vol);
      spawn(W_SQUARE, 2600, 2300, 0.15f, 0.03f * vol, 0.02f);  // bells rattling
      break;
    case SFX_HORN:
      spawn(W_SQUARE, 392 * p, 392 * p, 0.32f, 0.07f * vol, 0, 0.3f, 0.5f, 0.04f);
      spawn(W_SQUARE, 494 * p, 494 * p, 0.32f, 0.07f * vol, 0, 0.3f, 0.5f, 0.04f);
      break;
    case SFX_BEEP:
      spawn(W_SQUARE, 880 * p, 880 * p, 0.12f, 0.12f * vol, 0, 0.5f, 0.5f, 0.03f);
      break;
    case SFX_TIMEUP:
      for (int i = 0; i < 4; i++) spawn(W_SQUARE, mtof(72 - i * 3), mtof(71 - i * 3), 0.25f, 0.13f * vol, i * 0.22f, 0.5f, 0.5f, 0.1f);
      spawn(W_SAW, 220, 110, 1.0f, 0.1f * vol, 0.9f, 0.3f);
      break;
    case SFX_BONUS:
      spawn(W_SQUARE, mtof(84) * p, mtof(84) * p, 0.08f, 0.08f * vol, 0, 0.6f, 0.25f);
      spawn(W_SQUARE, mtof(91) * p, mtof(91) * p, 0.16f, 0.08f * vol, 0.07f, 0.6f, 0.25f);
      break;
    case SFX_JUMP:
      spawn(W_NOISE, 0, 0, 0.35f, 0.15f * vol, 0, 0.15f);
      spawn(W_SINE, 300, 700, 0.25f, 0.08f * vol);
      break;
    case SFX_LAND:
      spawn(W_SINE, 110, 45, 0.2f, 0.4f * vol * p);
      spawn(W_NOISE, 0, 0, 0.25f, 0.2f * vol * p, 0, 0.2f);
      break;
    case SFX_POOF:
      spawn(W_NOISE, 0, 0, 0.45f, 0.3f * vol, 0, 0.12f, 0.5f, 0.35f);
      spawn(W_SINE, 500, 180, 0.2f, 0.12f * vol);
      break;
    case SFX_START: {
      const int notes[] = {67, 71, 74, 79};
      for (int i = 0; i < 4; i++) spawn(W_SQUARE, mtof(notes[i] + 12), mtof(notes[i] + 12), i == 3 ? 0.5f : 0.12f, 0.1f * vol, i * 0.11f, 0.6f, 0.25f);
      break;
    }
    case SFX_ZAP: {  // lamp: glass pop + electrical crackle + metal clang
      spawn(W_SINE, 1800 * p, 200 * p, 0.18f, 0.18f * vol);
      spawn(W_NOISE, 0, 0, 0.08f, 0.35f * vol, 0, 0.9f);
      for (int i = 0; i < 7; i++) spawn(W_NOISE, 0, 0, 0.025f, 0.22f * vol, 0.05f + i * 0.045f + (i % 3) * 0.013f, 0.95f);
      spawn(W_SQUARE, 60 * p, 58 * p, 0.35f, 0.06f * vol, 0.04f, 0.2f);  // mains hum
      spawn(W_SQUARE, 520 * p, 480 * p, 0.5f, 0.05f * vol, 0.02f, 0.4f, 0.12f, 0.4f);  // clang
      spawn(W_SQUARE, 1390 * p, 1300 * p, 0.4f, 0.03f * vol, 0.02f, 0.5f, 0.12f, 0.35f);
      break;
    }
    case SFX_CRUNCH: {  // candy cane: crunchy snap + sparkly jingle
      spawn(W_NOISE, 0, 0, 0.12f, 0.4f * vol, 0, 0.55f);
      spawn(W_SINE, 900 * p, 300 * p, 0.08f, 0.15f * vol);
      const int notes[] = {88, 91, 95, 100};
      for (int i = 0; i < 4; i++) spawn(W_SQUARE, mtof(notes[i]) * p, mtof(notes[i]) * p, 0.12f, 0.05f * vol, 0.06f + i * 0.05f, 0.8f, 0.25f, 0.1f);
      break;
    }
    case SFX_CRACK: {  // fence: wooden splinter
      spawn(W_NOISE, 0, 0, 0.07f, 0.4f * vol, 0, 0.45f);
      spawn(W_NOISE, 0, 0, 0.09f, 0.3f * vol, 0.06f, 0.35f);
      spawn(W_SINE, 380 * p, 110 * p, 0.12f, 0.25f * vol);
      spawn(W_SINE, 300 * p, 90 * p, 0.1f, 0.18f * vol, 0.07f);
      break;
    }
    case SFX_SELECT:
      spawn(W_SQUARE, 1320, 1320, 0.06f, 0.08f * vol, 0, 0.6f, 0.25f);
      break;
    default: break;
  }
  SDL_UnlockAudioDevice(sDev);
}

}  // namespace audio

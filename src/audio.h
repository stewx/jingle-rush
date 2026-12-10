// Fully procedural audio: chip-rock "Jingle Bells" arrangement (public domain
// melody, 1857), sleigh bells / wind / skid loops and one-shot SFX.
#pragma once

enum Sfx { SFX_DELIVER, SFX_PICKUP, SFX_CRASH, SFX_HORN, SFX_BEEP, SFX_TIMEUP, SFX_BONUS, SFX_JUMP, SFX_LAND, SFX_POOF, SFX_START, SFX_SELECT, SFX_ZAP, SFX_CRUNCH, SFX_CRACK, SFX_COUNT };

namespace audio {
bool init();
void render(float* interleavedStereo, int frames);  // pull mode for the libretro core
const int kSampleRate = 48000;
void play(Sfx s, float vol = 1.f, float pitch = 1.f);
void setMusic(float volume, float tempoMul = 1.f);
// speed01: 0..1 normalized speed; drift/boost/air flags drive loops; engine: the sleigh's motor
// runs (off on the title screen), revving with throttle 0..1
void setLoops(float speed01, float drift, float boost, bool air, float throttle = 0, bool engine = false);
void setMaster(float v);
}  // namespace audio

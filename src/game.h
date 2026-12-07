#pragma once

struct Input {
  float steer = 0;      // -1 left .. +1 right
  float throttle = 0;   // 0..1
  float brake = 0;      // 0..1 (reverse when slow)
  bool drift = false;   // handbrake / powerslide
  bool boost = false;   // reindeer rush
  bool start = false;   // edge-triggered
  bool pause = false;   // edge-triggered
  bool confirm = false; // edge-triggered A button: starts the game on title/game-over screens only
  bool debug = false;   // edge-triggered
  bool warp = false;    // dev cheat: jump next to the current target
  bool tour = false;    // dev: jump between landmarks (bridge, pond, market, tree farm)
};

void gameInit();
void gameBootStart();  // fast init (shaders + HUD font) so the loading screen can render immediately
bool gameBootStep(float* progress, const char** label);  // one incremental boot step; returns true when ready
void gameDrawLoading(int screenW, int screenH, float progress, const char* label, float time);
void gameFrame(float dt, const Input& in, int screenW, int screenH);
float gamePlaySeconds();
void gameSetAutopilot(bool on);  // attract/demo mode: the game drives itself (used for recording)  // seconds into the current run, or -1 when not driving

// platform hooks (implemented in main.cpp)
int platformLoadBest();
void platformSaveBest(int v);

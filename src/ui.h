// 2D HUD batcher: solid shapes + SDF text in one draw call.
// Coordinates are "virtual pixels": height is always 720, width = 720 * aspect.
#pragma once
#include "core.h"

namespace ui {
enum Align { LEFT = 0, CENTER = 1, RIGHT = 2 };

struct TextStyle {
  float size = 40;          // line height in virtual px
  C4 top = C4(255, 255, 255), bottom = C4(255, 255, 255);
  C4 outline = C4(20, 10, 30);
  float outlineW = 3;       // virtual px
  C4 shadow = C4(0, 0, 0, 160);
  float shadowOff = 4;      // 0 = no shadow
  int align = LEFT;
};

bool init();
void begin(int screenW, int screenH);
float width();   // virtual width
float height();  // 720
void rect(float x, float y, float w, float h, C4 c);
void rectGrad(float x, float y, float w, float h, C4 top, C4 bottom);
void quad(V2 a, V2 b, V2 c, V2 d, C4 ca, C4 cb, C4 cc, C4 cd);
// Annular segment from angle a0 to a1 (radians, 0 = right, CCW visually upward)
void arc(float cx, float cy, float r0, float r1, float a0, float a1, C4 c, int seg = 8);
float measure(const char* s, float size);
void text(const char* s, float x, float y, const TextStyle& st);
void end();
}  // namespace ui

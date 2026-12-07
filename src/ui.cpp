#include "ui.h"
#include "gfx.h"
#include "gen/font_atlas.h"

namespace ui {

struct UV {
  float x, y, u, v;
  uint8_t fr, fg, fb, fa;
  uint8_t orr, og, ob, oa;
  float edge, ol, solid;
};

static GLuint sProg, sVbo, sFont;
static GLint sLocScale = -1, sLocFont = -1, sLocFlip = -1;
static std::vector<UV> sVerts;
static float sW = 1280, sH = 720, sPxPerVirt = 1;

static const char* kVS = R"(
attribute vec2 aPos; attribute vec2 aUV; attribute vec4 aFill; attribute vec4 aOut; attribute vec3 aP;
uniform vec2 uScale; uniform float uFlip;
varying vec2 vUV; varying vec4 vFill; varying vec4 vOut; varying vec3 vP;
void main() {
  vUV = aUV; vFill = aFill; vOut = aOut; vP = aP;
  gl_Position = vec4(aPos.x * uScale.x - 1.0, (1.0 - aPos.y * uScale.y) * uFlip, 0.0, 1.0);
})";
static const char* kFS = R"(
precision mediump float;
uniform sampler2D uFont;
varying vec2 vUV; varying vec4 vFill; varying vec4 vOut; varying vec3 vP;
void main() {
  if (vP.z > 0.5) { gl_FragColor = vFill; return; }
  float d = texture2D(uFont, vUV).r;
  float e = vP.x;
  float fillA = smoothstep(0.5 - e, 0.5 + e, d);
  float olA = smoothstep(vP.y - e, vP.y + e, d);
  vec4 c = mix(vOut, vFill, fillA);
  gl_FragColor = vec4(c.rgb, c.a * olA);
})";

bool init() {
  sProg = gfx::makeProgram(kVS, kFS, {"aPos", "aUV", "aFill", "aOut", "aP"});
  sLocScale = glGetUniformLocation(sProg, "uScale");
  sLocFont = glGetUniformLocation(sProg, "uFont");
  sLocFlip = glGetUniformLocation(sProg, "uFlip");
  glGenBuffers(1, &sVbo);
  sVerts.reserve(2048);
  sFont = gfx::makeAlphaTexture(kFontAtlasW, kFontAtlasH, kFontAtlas);
  return true;
}

void begin(int sw, int sh) {
  sH = 720.f;
  sW = 720.f * (float)sw / (float)(sh > 0 ? sh : 1);
  sPxPerVirt = (float)sh / 720.f;
  sVerts.clear();
}
float width() { return sW; }
float height() { return sH; }

static void push(float x, float y, float u, float v, C4 f, C4 o, float edge, float ol, float solid) {
  UV q{x, y, u, v, f.r, f.g, f.b, f.a, o.r, o.g, o.b, o.a, edge, ol, solid};
  sVerts.push_back(q);
}

void quad(V2 a, V2 b, V2 c, V2 d, C4 ca, C4 cb, C4 cc, C4 cd) {
  push(a.x, a.y, 0, 0, ca, ca, 0, 0, 1); push(b.x, b.y, 0, 0, cb, cb, 0, 0, 1); push(c.x, c.y, 0, 0, cc, cc, 0, 0, 1);
  push(a.x, a.y, 0, 0, ca, ca, 0, 0, 1); push(c.x, c.y, 0, 0, cc, cc, 0, 0, 1); push(d.x, d.y, 0, 0, cd, cd, 0, 0, 1);
}
void rect(float x, float y, float w, float h, C4 c) { quad({x, y}, {x + w, y}, {x + w, y + h}, {x, y + h}, c, c, c, c); }
void rectGrad(float x, float y, float w, float h, C4 t, C4 b) { quad({x, y}, {x + w, y}, {x + w, y + h}, {x, y + h}, t, t, b, b); }

void arc(float cx, float cy, float r0, float r1, float a0, float a1, C4 c, int seg) {
  for (int i = 0; i < seg; i++) {
    float t0 = lerpf(a0, a1, (float)i / seg), t1 = lerpf(a0, a1, (float)(i + 1) / seg);
    V2 p0(cx + std::cos(t0) * r0, cy - std::sin(t0) * r0), p1(cx + std::cos(t0) * r1, cy - std::sin(t0) * r1);
    V2 p2(cx + std::cos(t1) * r1, cy - std::sin(t1) * r1), p3(cx + std::cos(t1) * r0, cy - std::sin(t1) * r0);
    quad(p0, p1, p2, p3, c, c, c, c);
  }
}

static const FontGlyph* glyph(char ch) {
  int c = (unsigned char)ch;
  if (c >= 'a' && c <= 'z') c -= 32;  // Bangers is caps-only anyway; keep metrics consistent
  if (c < kFontFirst || c > kFontLast) c = '?';
  return &kFontGlyphs[c - kFontFirst];
}

// letter spacing: Bangers is very condensed, and thick outlines need room between glyphs
static float tracking(float size) { return size * 0.045f; }

float measure(const char* s, float size) {
  float sc = size / kFontLineH, w = 0;
  int n = 0;
  for (; *s; s++, n++) w += glyph(*s)->adv * sc + tracking(size);
  return n ? w - tracking(size) : 0.f;
}

static void textPass(const char* s, float x, float y, float size, C4 top, C4 bot, C4 out, float olw) {
  float sc = size / kFontLineH;
  float screenPerAtlas = sc * sPxPerVirt;
  float edge = clampf(0.5f / kFontSpread / screenPerAtlas * 0.8f, 0.005f, 0.25f);
  float ol = olw > 0 ? clampf(0.5f - (olw / sc) * 0.5f / kFontSpread, 0.02f, 0.5f) : 0.5f;
  float iw = 1.f / kFontAtlasW, ih = 1.f / kFontAtlasH;
  for (; *s; s++) {
    const FontGlyph* g = glyph(*s);
    if (g->w > 0) {
      float x0 = x + g->ox * sc, y0 = y + g->oy * sc, x1 = x0 + g->w * sc, y1 = y0 + g->h * sc;
      float u0 = g->ax * iw, v0 = g->ay * ih, u1 = (g->ax + g->w) * iw, v1 = (g->ay + g->h) * ih;
      // vertical gradient relative to the line box
      float t0 = saturate((y0 - y) / size), t1 = saturate((y1 - y) / size);
      C4 c0 = mixC(top, bot, t0), c1 = mixC(top, bot, t1);
      push(x0, y0, u0, v0, c0, out, edge, ol, 0); push(x1, y0, u1, v0, c0, out, edge, ol, 0); push(x1, y1, u1, v1, c1, out, edge, ol, 0);
      push(x0, y0, u0, v0, c0, out, edge, ol, 0); push(x1, y1, u1, v1, c1, out, edge, ol, 0); push(x0, y1, u0, v1, c1, out, edge, ol, 0);
    }
    x += g->adv * sc + tracking(size);
  }
}

void text(const char* s, float x, float y, const TextStyle& st) {
  float w = measure(s, st.size);
  if (st.align == CENTER) x -= w * 0.5f;
  else if (st.align == RIGHT) x -= w;
  if (st.shadowOff > 0 && gfx::gQ.hudShadows) textPass(s, x + st.shadowOff, y + st.shadowOff, st.size, st.shadow, st.shadow, st.shadow, st.outlineW);
  if (gfx::gQ.cheapShaders) {
    // single pass (outline + fill together) halves HUD fragment overdraw on Mali GPUs
    textPass(s, x, y, st.size, st.top, st.bottom, st.outline, st.outlineW);
  } else {
    // outlines of the whole string first, then all fills on top, so a glyph's outline never
    // paints over its neighbour's face
    if (st.outlineW > 0) textPass(s, x, y, st.size, st.outline, st.outline, st.outline, st.outlineW);
    textPass(s, x, y, st.size, st.top, st.bottom, st.outline, 0.f);
  }
}

void end() {
  if (sVerts.empty()) return;
  glUseProgram(sProg);
  glUniform2f(sLocScale, 2.f / sW, 2.f / sH);
  glUniform1i(sLocFont, 0);
  glUniform1f(sLocFlip, gfx::gQ.flipY ? -1.f : 1.f);
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, sFont);
  glDisable(GL_DEPTH_TEST);
  glDisable(GL_CULL_FACE);
  glEnable(GL_BLEND);
  glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
  glBindBuffer(GL_ARRAY_BUFFER, sVbo);
  glBufferData(GL_ARRAY_BUFFER, sVerts.size() * sizeof(UV), sVerts.data(), GL_STREAM_DRAW);
  for (int i = 0; i < 5; i++) glEnableVertexAttribArray(i);
  glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, sizeof(UV), (void*)0);
  glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, sizeof(UV), (void*)8);
  glVertexAttribPointer(2, 4, GL_UNSIGNED_BYTE, GL_TRUE, sizeof(UV), (void*)16);
  glVertexAttribPointer(3, 4, GL_UNSIGNED_BYTE, GL_TRUE, sizeof(UV), (void*)20);
  glVertexAttribPointer(4, 3, GL_FLOAT, GL_FALSE, sizeof(UV), (void*)24);
  glDrawArrays(GL_TRIANGLES, 0, (GLsizei)sVerts.size());
  gStats.draws++;
  for (int i = 0; i < 5; i++) glDisableVertexAttribArray(i);
  glDisable(GL_BLEND);
  glEnable(GL_DEPTH_TEST);
  glEnable(GL_CULL_FACE);
  sVerts.clear();
}

}  // namespace ui

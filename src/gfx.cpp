#include <atomic>
#include <chrono>
#ifdef XT_LIBRETRO
#include <thread>
#endif
#include "gfx.h"
#include <cstdio>
#include <cmath>
#include <unordered_map>

Stats gStats;

// ---------------------------------------------------------------- MeshBuilder
uint16_t MeshBuilder::vert(V3 p, V3 n, float u, float vv) {
  V3 wp = xf.point(p), wn = norm(xf.dir(n));
  Vtx o;
  o.x = wp.x; o.y = wp.y; o.z = wp.z;
  o.nx = (int8_t)(wn.x * 127); o.ny = (int8_t)(wn.y * 127); o.nz = (int8_t)(wn.z * 127); o.nw = 0;
  o.r = col.r; o.g = col.g; o.b = col.b; o.a = (uint8_t)(saturate(emi) * 255);
  o.u = u; o.v = vv;
  v.push_back(o);
  return (uint16_t)(v.size() - 1);
}

void MeshBuilder::quad(V3 p0, V3 p1, V3 p2, V3 p3, float u0, float v0, float u1, float v1) {
  V3 n = norm(cross(p1 - p0, p3 - p0));
  uint16_t a = vert(p0, n, u0, v0), b = vert(p1, n, u1, v0), c = vert(p2, n, u1, v1), d = vert(p3, n, u0, v1);
  tri(a, b, c); tri(a, c, d);
}

void MeshBuilder::quadAuto(V3 p0, V3 p1, V3 p2, V3 p3) {
  float w = len(p1 - p0) * uvs, h = len(p3 - p0) * uvs;
  quad(p0, p1, p2, p3, 0, h, w, 0);
}

void MeshBuilder::box(V3 mn, V3 mx, int f) {
  if (f & 1) quadAuto({mx.x, mn.y, mx.z}, {mx.x, mn.y, mn.z}, {mx.x, mx.y, mn.z}, {mx.x, mx.y, mx.z});
  if (f & 2) quadAuto({mn.x, mn.y, mn.z}, {mn.x, mn.y, mx.z}, {mn.x, mx.y, mx.z}, {mn.x, mx.y, mn.z});
  if (f & 4) quadAuto({mn.x, mx.y, mx.z}, {mx.x, mx.y, mx.z}, {mx.x, mx.y, mn.z}, {mn.x, mx.y, mn.z});
  if (f & 8) quadAuto({mn.x, mn.y, mn.z}, {mx.x, mn.y, mn.z}, {mx.x, mn.y, mx.z}, {mn.x, mn.y, mx.z});
  if (f & 16) quadAuto({mn.x, mn.y, mx.z}, {mx.x, mn.y, mx.z}, {mx.x, mx.y, mx.z}, {mn.x, mx.y, mx.z});
  if (f & 32) quadAuto({mx.x, mn.y, mn.z}, {mn.x, mn.y, mn.z}, {mn.x, mx.y, mn.z}, {mx.x, mx.y, mn.z});
}

void MeshBuilder::cylinder(V3 b, float r0, float r1, float h, int seg, bool caps) {
  float slope = (r0 - r1) / (h > 0 ? h : 1);
  uint16_t first = 0;
  for (int i = 0; i <= seg; i++) {
    float a = (float)i / seg * 2 * kPi, c = std::cos(a), s = -std::sin(a);
    V3 n = norm(V3(c, slope, s));
    float u = (float)i / seg;
    uint16_t lo = vert(b + V3(c * r0, 0, s * r0), n, u, 1);
    vert(b + V3(c * r1, h, s * r1), n, u, 0);
    if (i == 0) first = lo;
  }
  for (int i = 0; i < seg; i++) {
    uint16_t a = first + i * 2, bb = a + 2, c = a + 3, d = a + 1;
    tri(a, bb, c); tri(a, c, d);
  }
  if (caps) {
    if (r0 > 0) {
      uint16_t cc = vert(b, {0, -1, 0}, 0.5f, 0.5f), s0 = 0;
      for (int i = 0; i <= seg; i++) {
        float a = (float)i / seg * 2 * kPi;
        uint16_t k = vert(b + V3(std::cos(a) * r0, 0, -std::sin(a) * r0), {0, -1, 0}, 0.5f + std::cos(a) * .5f, 0.5f - std::sin(a) * .5f);
        if (i > 0) tri(cc, k, s0);
        s0 = k;
      }
    }
    if (r1 > 0) {
      V3 t = b + V3(0, h, 0);
      uint16_t cc = vert(t, {0, 1, 0}, 0.5f, 0.5f), s0 = 0;
      for (int i = 0; i <= seg; i++) {
        float a = (float)i / seg * 2 * kPi;
        uint16_t k = vert(t + V3(std::cos(a) * r1, 0, -std::sin(a) * r1), {0, 1, 0}, 0.5f + std::cos(a) * .5f, 0.5f - std::sin(a) * .5f);
        if (i > 0) tri(cc, s0, k);
        s0 = k;
      }
    }
  }
}

void MeshBuilder::sphere(V3 c, V3 r, int seg, int rings) {
  uint16_t base = (uint16_t)v.size();
  for (int j = 0; j <= rings; j++) {
    float lat = -kPi / 2 + kPi * j / rings, cl = std::cos(lat), sl = std::sin(lat);
    for (int i = 0; i <= seg; i++) {
      float lon = 2 * kPi * i / seg;
      V3 d(cl * std::cos(lon), sl, -cl * std::sin(lon));
      V3 n = norm(V3(d.x / r.x, d.y / r.y, d.z / r.z));
      vert(c + mul(d, r), n, (float)i / seg, 1 - (float)j / rings);
    }
  }
  for (int j = 0; j < rings; j++)
    for (int i = 0; i < seg; i++) {
      uint16_t a = base + j * (seg + 1) + i, b = a + 1, d = a + (seg + 1), cc = d + 1;
      tri(a, b, cc); tri(a, cc, d);
    }
}

void MeshBuilder::torus(V3 c, float R, float r, int seg, int sides) {
  uint16_t base = (uint16_t)v.size();
  for (int i = 0; i <= seg; i++) {
    float u = 2 * kPi * i / seg;
    V3 rd(std::cos(u), std::sin(u), 0);
    for (int j = 0; j <= sides; j++) {
      float w = 2 * kPi * j / sides;
      V3 n = rd * std::cos(w) + V3(0, 0, 1) * std::sin(w);
      vert(c + rd * R + n * r, n, (float)i / seg, (float)j / sides);
    }
  }
  for (int i = 0; i < seg; i++)
    for (int j = 0; j < sides; j++) {
      uint16_t a = base + i * (sides + 1) + j, b = a + (sides + 1), cc = b + 1, d = a + 1;
      tri(a, b, cc); tri(a, cc, d);
    }
}

static float area2(const std::vector<V2>& p) {
  float a = 0;
  for (size_t i = 0; i < p.size(); i++) { const V2 &u = p[i], &w = p[(i + 1) % p.size()]; a += u.x * w.y - w.x * u.y; }
  return a;
}
static bool inTri(V2 p, V2 a, V2 b, V2 c) {
  float d1 = (p.x - b.x) * (a.y - b.y) - (a.x - b.x) * (p.y - b.y);
  float d2 = (p.x - c.x) * (b.y - c.y) - (b.x - c.x) * (p.y - c.y);
  float d3 = (p.x - a.x) * (c.y - a.y) - (c.x - a.x) * (p.y - a.y);
  bool neg = d1 < 0 || d2 < 0 || d3 < 0, pos = d1 > 0 || d2 > 0 || d3 > 0;
  return !(neg && pos);
}
// Ear clipping; returns triangle index triples (CCW input).
static std::vector<int> triangulate(const std::vector<V2>& p) {
  std::vector<int> out, ids;
  for (size_t i = 0; i < p.size(); i++) ids.push_back((int)i);
  int guard = 0;
  while (ids.size() > 3 && guard++ < 1000) {
    bool clipped = false;
    for (size_t i = 0; i < ids.size(); i++) {
      int ia = ids[(i + ids.size() - 1) % ids.size()], ib = ids[i], ic = ids[(i + 1) % ids.size()];
      V2 a = p[ia], b = p[ib], c = p[ic];
      if ((b.x - a.x) * (c.y - a.y) - (c.x - a.x) * (b.y - a.y) <= 0) continue;  // reflex
      bool ok = true;
      for (int k : ids)
        if (k != ia && k != ib && k != ic && inTri(p[k], a, b, c)) { ok = false; break; }
      if (!ok) continue;
      out.push_back(ia); out.push_back(ib); out.push_back(ic);
      ids.erase(ids.begin() + i);
      clipped = true;
      break;
    }
    if (!clipped) break;
  }
  if (ids.size() == 3) { out.push_back(ids[0]); out.push_back(ids[1]); out.push_back(ids[2]); }
  return out;
}

void MeshBuilder::extrude(const std::vector<V2>& profIn, float x0, float x1) {
  std::vector<V2> prof = profIn;
  if (area2(prof) < 0) std::reverse(prof.begin(), prof.end());
  size_t n = prof.size();
  float L = x1 - x0;
  for (size_t i = 0; i < n; i++) {
    V2 A = prof[i], B = prof[(i + 1) % n];
    float el = len(B - A);
    quad({x1, A.y, A.x}, {x1, B.y, B.x}, {x0, B.y, B.x}, {x0, A.y, A.x}, 0, 0, el * uvs, L * uvs);
  }
  std::vector<int> t = triangulate(prof);
  for (int side = 0; side < 2; side++) {
    float x = side ? x1 : x0;
    V3 nn(side ? 1.f : -1.f, 0, 0);
    uint16_t base = (uint16_t)v.size();
    for (V2 q : prof) vert({x, q.y, q.x}, nn, q.x * uvs, -q.y * uvs);
    for (size_t k = 0; k + 2 < t.size(); k += 3) {
      if (side == 0) tri(base + t[k], base + t[k + 1], base + t[k + 2]);
      else tri(base + t[k], base + t[k + 2], base + t[k + 1]);
    }
  }
}

void MeshBuilder::gableRoof(V3 mn, V3 mx, float h, float o) {
  float x0 = mn.x - o, x1 = mx.x + o, z0 = mn.z - o, z1 = mx.z + o, y = mn.y, zc = (mn.z + mx.z) * 0.5f;
  float yo = y - o * h / ((mx.z - mn.z) * 0.5f);  // continue slope down to the overhang
  float L = (x1 - x0) * uvs, S = std::sqrt(h * h + (zc - z0) * (zc - z0)) * uvs;
  quad({x1, yo, z0}, {x0, yo, z0}, {x0, y + h, zc}, {x1, y + h, zc}, 0, S, L, 0);
  quad({x0, yo, z1}, {x1, yo, z1}, {x1, y + h, zc}, {x0, y + h, zc}, 0, S, L, 0);
  // undersides
  quad({x0, yo - 0.05f, z0}, {x1, yo - 0.05f, z0}, {x1, y + h - 0.2f, zc}, {x0, y + h - 0.2f, zc}, 0, 0, 0, 0);
  quad({x1, yo - 0.05f, z1}, {x0, yo - 0.05f, z1}, {x0, y + h - 0.2f, zc}, {x1, y + h - 0.2f, zc}, 0, 0, 0, 0);
}

// ---------------------------------------------------------------- GL helpers
namespace gfx {

static GLuint sTex[TEX_COUNT];
static GLuint sWorldProg, sPointProg, sSkyProg, sFxProg, sTintProg, sWaterProg;
static GLuint sWorldFull, sSkyFull, sWaterFull, sWorldCheap, sWorldCheapUntex, sSkyCheap, sWaterCheap, sWorldStatic, sWorldStaticUntex;
static GLuint sStreamVbos[12];
static int sStreamIdx = 0;
static GLuint nextStreamVbo() {
  GLuint v = sStreamVbos[sStreamIdx];
  sStreamIdx = (sStreamIdx + 1) % 12;
  return v;
}
static GLuint sSkyVbo, sSkyIbo, sQuadVbo, sWaterVbo;
static float sWaterX0 = 0, sWaterZ0 = 0, sWaterX1 = 0, sWaterZ1 = 0, sWaterY = 0;
static int sWaterSegs = 0;
static int sSkyCount;
static const Camera* sCam;
static const Env* sEnv;

struct WorldLocs {
  GLuint prog = 0;
  GLint vp = -1, model = -1, cam = -1, moonDir = -1, moonCol = -1, skyAmb = -1, gndAmb = -1, fogCol = -1, fogD = -1;
  GLint lmOrigin = -1, lmInv = -1, tex = -1, lm = -1;
  uint32_t stamp = 0;
};
struct PointLocs { GLint vp = -1, cam = -1, proj = -1, time = -1, twinkle = -1, fogD = -1, maxPt = -1; };
struct SkyLocs { GLint vp = -1, cam = -1, moonDir = -1, fogCol = -1; };
struct FxLocs { GLint vp = -1, cam = -1, fogD = -1, time = -1, mode = -1; };
struct WaterLocs { GLint vp = -1, cam = -1, moonDir = -1, fogCol = -1, fogD = -1, time = -1, lmOrigin = -1, lmInv = -1, bank = -1, lm = -1, riv = -1; };
struct TintLocs { GLint col = -1; };

static WorldLocs sWLFull, sWLCheap, sWLCheapUntex, sWLStatic, sWLStaticUntex;
static PointLocs sPL;
static SkyLocs sSLFull, sSLCheap;
static FxLocs sFL;
static WaterLocs sWtLFull, sWtLCheap;
static TintLocs sTL;

static WorldLocs initWorldLocs(GLuint p) {
  WorldLocs l;
  l.prog = p;
  l.vp = glGetUniformLocation(p, "uVP");
  l.model = glGetUniformLocation(p, "uModel");
  l.cam = glGetUniformLocation(p, "uCam");
  l.moonDir = glGetUniformLocation(p, "uMoonDir");
  l.moonCol = glGetUniformLocation(p, "uMoonCol");
  l.skyAmb = glGetUniformLocation(p, "uSkyAmb");
  l.gndAmb = glGetUniformLocation(p, "uGndAmb");
  l.fogCol = glGetUniformLocation(p, "uFogCol");
  l.fogD = glGetUniformLocation(p, "uFogD");
  l.lmOrigin = glGetUniformLocation(p, "uLMOrigin");
  l.lmInv = glGetUniformLocation(p, "uLMInv");
  l.tex = glGetUniformLocation(p, "uTex");
  l.lm = glGetUniformLocation(p, "uLM");
  return l;
}
static SkyLocs initSkyLocs(GLuint p) {
  return {glGetUniformLocation(p, "uVP"), glGetUniformLocation(p, "uCam"), glGetUniformLocation(p, "uMoonDir"), glGetUniformLocation(p, "uFogCol")};
}
static WaterLocs initWaterLocs(GLuint p) {
  return {glGetUniformLocation(p, "uVP"), glGetUniformLocation(p, "uCam"), glGetUniformLocation(p, "uMoonDir"),
          glGetUniformLocation(p, "uFogCol"), glGetUniformLocation(p, "uFogD"), glGetUniformLocation(p, "uTime"),
          glGetUniformLocation(p, "uLMOrigin"), glGetUniformLocation(p, "uLMInv"), glGetUniformLocation(p, "uBank"),
          glGetUniformLocation(p, "uLM"), glGetUniformLocation(p, "uRiv")};
}

static GLuint compile(GLenum type, const char* src) {
  GLuint s = glCreateShader(type);
  glShaderSource(s, 1, &src, nullptr);
  glCompileShader(s);
  GLint ok = 0;
  glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
  if (!ok) {
    char log[2048];
    glGetShaderInfoLog(s, sizeof log, nullptr, log);
    fprintf(stderr, "shader compile error:\n%s\n%s\n", log, src);
  }
  return s;
}

GLuint makeProgram(const char* vs, const char* fs, std::initializer_list<const char*> attribs) {
  GLuint p = glCreateProgram();
  glAttachShader(p, compile(GL_VERTEX_SHADER, vs));
  glAttachShader(p, compile(GL_FRAGMENT_SHADER, fs));
  int i = 0;
  for (const char* a : attribs) glBindAttribLocation(p, i++, a);
  glLinkProgram(p);
  GLint ok = 0;
  glGetProgramiv(p, GL_LINK_STATUS, &ok);
  if (!ok) {
    char log[2048];
    glGetProgramInfoLog(p, sizeof log, nullptr, log);
    fprintf(stderr, "program link error: %s\n", log);
  }
  return p;
}

#define FS_PREC "#ifdef GL_FRAGMENT_PRECISION_HIGH\nprecision highp float;\n#else\nprecision mediump float;\n#endif\n"

static const char* kWorldVS = R"(
attribute vec3 aPos; attribute vec4 aNrm; attribute vec4 aCol; attribute vec2 aUV;
uniform mat4 uVP, uModel; uniform vec3 uCam; uniform vec2 uLMOrigin, uLMInv;
varying vec4 vCol; varying vec2 vUV; varying vec3 vN; varying vec3 vRel; varying vec2 vLM; varying float vY;
void main() {
  vec4 wp = uModel * vec4(aPos, 1.0);
  vN = (uModel * vec4(aNrm.xyz, 0.0)).xyz;
  vCol = aCol; vUV = aUV; vRel = wp.xyz - uCam; vY = wp.y;
  vLM = (wp.xz - uLMOrigin) * uLMInv;
  gl_Position = uVP * wp;
})";

static const char* kWorldFS = FS_PREC R"(
uniform sampler2D uTex, uLM;
uniform vec3 uMoonDir, uMoonCol, uSkyAmb, uGndAmb, uFogCol; uniform float uFogD;
varying vec4 vCol; varying vec2 vUV; varying vec3 vN; varying vec3 vRel; varying vec2 vLM; varying float vY;
void main() {
  vec4 t = texture2D(uTex, vUV);
  float unlit = 1.0 - t.a;
  vec3 alb = mix(vCol.rgb, vec3(1.0), unlit) * t.rgb;
  float em = max(vCol.a, unlit);
  vec3 n = normalize(vN);
  vec4 lm = texture2D(uLM, vLM);
  float hf = clamp(1.0 - vY * 0.16, 0.0, 1.0);
  vec3 amb = mix(uGndAmb, uSkyAmb, n.y * 0.5 + 0.5) * mix(1.0, lm.a, hf);
  float ndl = max(dot(n, uMoonDir), 0.0);
  vec3 light = amb + uMoonCol * ndl + lm.rgb * hf * (0.55 + 0.45 * max(n.y, 0.0)) * 1.6;
  // cool rim from the sky for that crisp night look
  float rim = pow(1.0 - max(dot(n, normalize(-vRel)), 0.0), 3.0);
  light += uSkyAmb * rim * 0.35;
  vec3 c = alb * light * (1.0 - em) + alb * em * 1.7;
  float d = length(vRel) * uFogD;
  float f = 1.0 - exp(-d * d);
  gl_FragColor = vec4(mix(c, uFogCol, f), 1.0);
})";

static const char* kPointVS = R"(
attribute vec4 aPosSize; attribute vec4 aCol; attribute float aSeed;
uniform mat4 uVP; uniform vec3 uCam; uniform float uProj, uTime, uTwinkle, uFogD, uMaxPt;
varying vec4 vCol;
void main() {
  vec4 cp = uVP * vec4(aPosSize.xyz, 1.0);
  gl_Position = cp;
  float px = aPosSize.w * uProj / max(cp.w, 0.2);
  gl_PointSize = clamp(px, 1.0, uMaxPt);
  float tw = uTwinkle > 0.0 ? mix(1.0, 0.35 + 0.65 * (0.5 + 0.5 * sin(uTime * 2.7 + aSeed * 37.0)), uTwinkle) : 1.0;
  vec3 rel = aPosSize.xyz - uCam;
  float fog = exp(-dot(rel, rel) * uFogD * uFogD);
  vCol = aCol * vec4(1.0, 1.0, 1.0, tw * fog * clamp(px, 0.0, 1.0) * smoothstep(0.6, 3.5, cp.w));
})";

static const char* kPointFS = R"(
precision mediump float;
varying vec4 vCol;
void main() {
  vec2 p = gl_PointCoord * 2.0 - 1.0;
  float d = dot(p, p);
  float a = max(1.0 - d, 0.0);
  float core = max(1.0 - d * 4.0, 0.0);
  a = a * a * 0.7 + core * core * 0.6;
  gl_FragColor = vec4(vCol.rgb, vCol.a * a);
})";

static const char* kSkyVS = R"(
attribute vec3 aPos;
uniform mat4 uVP; uniform vec3 uCam;
varying vec3 vDir;
void main() { vDir = aPos; vec4 p = uVP * vec4(aPos + uCam, 1.0); gl_Position = p.xyww; })";

static const char* kSkyFS = FS_PREC R"(
uniform vec3 uMoonDir, uFogCol;
varying vec3 vDir;
float h(vec2 p) { return fract(sin(dot(p, vec2(127.1, 311.7))) * 43758.5453); }
float n2(vec2 p) { vec2 i = floor(p), f = fract(p); f = f*f*(3.0-2.0*f);
  return mix(mix(h(i), h(i+vec2(1,0)), f.x), mix(h(i+vec2(0,1)), h(i+vec2(1,1)), f.x), f.y); }
void main() {
  vec3 d = normalize(vDir);
  float y = d.y;
  vec3 top = vec3(0.02, 0.04, 0.16), mid = vec3(0.08, 0.15, 0.42), hor = vec3(0.22, 0.30, 0.62);
  vec3 c = mix(hor, mid, smoothstep(0.0, 0.25, y));
  c = mix(c, top, smoothstep(0.2, 0.9, y));
  c = mix(c, uFogCol, smoothstep(0.06, -0.04, y));
  // aurora-ish faint band of colour
  float band = n2(d.xz * 3.0 / max(y + 0.3, 0.1) + vec2(0.0, 1.0)) * smoothstep(0.15, 0.45, y) * smoothstep(0.9, 0.5, y);
  c += vec3(0.05, 0.10, 0.12) * band;
  float md = dot(d, uMoonDir);
  float disc = smoothstep(0.9988, 0.9992, md);
  vec2 mp = (d - uMoonDir * md).xy * 40.0;
  float crater = 0.82 + 0.18 * n2(mp * 3.0 + 5.0);
  c = mix(c, vec3(1.0, 0.97, 0.88) * crater, disc);
  c += vec3(0.55, 0.6, 0.8) * pow(max(md, 0.0), 120.0) * 0.6 + vec3(0.2, 0.25, 0.45) * pow(max(md, 0.0), 12.0) * 0.3;
  gl_FragColor = vec4(c, 1.0);
})";

static const char* kFxVS = R"(
attribute vec3 aPos; attribute vec2 aUV; attribute vec4 aCol;
uniform mat4 uVP; uniform vec3 uCam; uniform float uFogD;
varying vec2 vUV; varying vec4 vCol;
void main() {
  vUV = aUV; vCol = aCol;
  vec3 rel = aPos - uCam;
  vCol.a *= exp(-dot(rel, rel) * uFogD * uFogD);
  gl_Position = uVP * vec4(aPos, 1.0);
})";

static const char* kFxFS = R"(
precision mediump float;
uniform int uMode; uniform float uTime;
varying vec2 vUV; varying vec4 vCol;
void main() {
  float a;
  if (uMode == 0) { float d = dot(vUV, vUV); a = max(1.0 - d, 0.0); a *= a; }
  else if (uMode == 1) { float d = length(vUV);
    a = smoothstep(0.72, 0.86, d) * smoothstep(1.0, 0.9, d) + 0.25 * max(1.0 - d, 0.0);
    a *= 0.75 + 0.25 * sin(uTime * 6.0 - d * 8.0); }
  else if (uMode == 2) { a = 1.0; }
  else { float x = 1.0 - abs(vUV.x); a = x * x * (1.0 - vUV.y) * (1.0 - vUV.y); }
  gl_FragColor = vec4(vCol.rgb, vCol.a * a);
})";

// River water: wave normals, fresnel sky reflection, moon glint, rippled reflections of the
// town's light pools (sampled from the lightmap) and foam along the banks.
static const char* kWaterVS = R"(
attribute vec3 aPos;
uniform mat4 uVP;
varying vec3 vWP;
void main() { vWP = aPos; gl_Position = uVP * vec4(aPos, 1.0); })";

static const char* kWaterFS = FS_PREC R"(
uniform vec3 uCam, uMoonDir, uFogCol; uniform float uFogD, uTime;
uniform sampler2D uLM, uRiv; uniform vec2 uLMOrigin, uLMInv, uBank;
varying vec3 vWP;
float h(vec2 p) { return fract(sin(dot(p, vec2(127.1, 311.7))) * 43758.5453); }
float n2(vec2 p) { vec2 i = floor(p), f = fract(p); f = f*f*(3.0-2.0*f);
  return mix(mix(h(i), h(i+vec2(1,0)), f.x), mix(h(i+vec2(0,1)), h(i+vec2(1,1)), f.x), f.y); }
vec2 wave(vec2 p, vec2 d, float w, float sp, float a) { return d * (a * w * cos(dot(d, p) * w + uTime * sp)); }
void main() {
  vec2 p = vWP.xz;
  float dist = length(uCam - vWP);
  // the river flows towards +z: waves drift downstream
  vec2 g = wave(p, vec2(0.12, 0.99), 0.7, 1.8, 0.045) + wave(p, vec2(-0.6, 0.8), 1.3, 2.4, 0.028)
         + wave(p, vec2(0.83, 0.55), 2.1, 3.1, 0.018) + wave(p, vec2(-0.3, -0.95), 3.4, 3.9, 0.011)
         + wave(p, vec2(0.95, -0.3), 5.3, 5.2, 0.007) + wave(p, vec2(-0.7, -0.7), 7.9, 6.3, 0.004);
  g += (vec2(n2(p * 1.1 + vec2(0.0, -uTime * 0.8)), n2(p * 1.1 + vec2(4.0, -uTime * 0.8))) - 0.5) * 0.12;
  g *= mix(1.0, 0.25, clamp(dist / 220.0, 0.0, 1.0));  // calm in the distance (no aliasing)
  vec3 n = normalize(vec3(-g.x, 1.0, -g.y));
  vec3 v = normalize(uCam - vWP);
  vec3 r = reflect(-v, n);
  float y = max(r.y, 0.0);
  vec3 top = vec3(0.02, 0.04, 0.16), mid = vec3(0.08, 0.15, 0.42), hor = vec3(0.22, 0.30, 0.62);
  vec3 sky = mix(mix(hor, mid, smoothstep(0.0, 0.25, y)), top, smoothstep(0.2, 0.9, y));
  float md = max(dot(r, uMoonDir), 0.0);
  vec3 moon = vec3(1.0, 0.95, 0.85) * (pow(md, 1500.0) * 1.6 + pow(md, 120.0) * 0.12);
  // town lights reflected: sample the light pools displaced by the ripples, smeared towards the viewer
  vec2 toCam = normalize(uCam.xz - p);
  vec3 lm = texture2D(uLM, (p + n.xz * 9.0 - uLMOrigin) * uLMInv).rgb;
  vec3 lm2 = texture2D(uLM, (p + toCam * 5.0 + n.xz * 14.0 - uLMOrigin) * uLMInv).rgb;
  float fres = 0.04 + 0.96 * pow(1.0 - max(dot(n, v), 0.0), 5.0);
  vec3 deep = vec3(0.006, 0.02, 0.05);
  vec3 col = deep * (1.0 - fres) + (sky * 0.7 + (lm + lm2) * 0.9) * fres + moon;
  col += lm * 0.12;
  // half-frozen: jagged ice shelves along both banks (see the cheap shader), slush at their edge
  vec4 t1 = texture2D(uRiv, p * 0.03);
  vec4 t2 = texture2D(uRiv, p * 0.006 + vec2(0.37, 0.11));
  float db = min(vWP.x - uBank.x, uBank.y - vWP.x);
  float iceW = 4.0 + t2.r * 9.0 + (t1.r - 0.5) * 4.0;
  float ice = smoothstep(iceW + 0.25, iceW - 0.25, db);
  float rim = smoothstep(1.4, 0.0, abs(db - iceW - 0.2 + (n2(p * 1.3 + vec2(0.0, -uTime)) - 0.5) * 0.8));
  float streak = texture2D(uRiv, vec2(p.x * 0.05, p.y * 0.012 - uTime * 0.03)).b;
  col += vec3(0.08, 0.12, 0.2) * smoothstep(0.55, 0.8, streak) * (1.0 - fres);
  vec3 lmi = texture2D(uLM, (p - uLMOrigin) * uLMInv).rgb;
  vec3 iceCol = mix(vec3(0.30, 0.40, 0.60), vec3(0.62, 0.68, 0.82), smoothstep(0.45, 0.75, t1.a));
  iceCol *= 1.0 - t1.g * 0.55;
  iceCol += lmi * 0.8 + moon * 0.3 * t1.a;
  col = mix(col, iceCol, ice);
  col = mix(col, vec3(0.74, 0.80, 0.93) + lmi * 0.5, rim * (0.45 + 0.4 * t1.r));
  float fd = dist * uFogD;
  gl_FragColor = vec4(mix(col, uFogCol, 1.0 - exp(-fd * fd)), 1.0);
})";

// ---- cheap variants for weak GPUs (Mali-400/450 class): lighting per vertex, no noise
static const char* kWorldCheapVS = R"(
attribute vec3 aPos; attribute vec4 aNrm; attribute vec4 aCol; attribute vec2 aUV;
uniform mat4 uVP, uModel; uniform vec3 uCam, uMoonDir, uMoonCol, uSkyAmb, uGndAmb; uniform vec2 uLMOrigin, uLMInv; uniform float uFogD;
varying vec4 vCol; varying vec2 vUV; varying vec2 vLM; varying vec3 vAmb; varying vec3 vDirect; varying float vHf; varying float vLmK; varying float vFog;
void main() {
  vec4 wp = uModel * vec4(aPos, 1.0);
  vec3 n = normalize((uModel * vec4(aNrm.xyz, 0.0)).xyz);
  vec3 rel = wp.xyz - uCam;
  vCol = aCol; vUV = aUV;
  vLM = (wp.xz - uLMOrigin) * uLMInv;
  vHf = clamp(1.0 - wp.y * 0.16, 0.0, 1.0);
  vAmb = mix(uGndAmb, uSkyAmb, n.y * 0.5 + 0.5);
  float rim = 1.0 - max(dot(n, normalize(-rel)), 0.0);
  vDirect = uMoonCol * max(dot(n, uMoonDir), 0.0) + uSkyAmb * rim * rim * rim * 0.35;
  vLmK = vHf * (0.55 + 0.45 * max(n.y, 0.0)) * 1.6;
  vFog = 1.0 - exp(-dot(rel, rel) * uFogD * uFogD);
  gl_Position = uVP * wp;
})";
static const char* kWorldCheapFS = R"(
precision mediump float;
uniform sampler2D uTex, uLM; uniform vec3 uFogCol;
varying vec4 vCol; varying vec2 vUV; varying vec2 vLM; varying vec3 vAmb; varying vec3 vDirect; varying float vHf; varying float vLmK; varying float vFog;
void main() {
  vec4 t = texture2D(uTex, vUV);
  float unlit = 1.0 - t.a;
  vec3 alb = mix(vCol.rgb, vec3(1.0), unlit) * t.rgb;
  float em = max(vCol.a, unlit);
  vec4 lm = texture2D(uLM, vLM);
  vec3 light = vAmb * mix(1.0, lm.a, vHf) + vDirect + lm.rgb * vLmK;
  vec3 c = alb * light * (1.0 - em) + alb * em * 1.7;
  gl_FragColor = vec4(mix(c, uFogCol, vFog), 1.0);
})";

// Static city geometry (identity transform, unit normals) on cheap GPUs: no model matrix, no
// normalize, no view-dependent rim light, and the varyings packed into 5 slots instead of 8
// (on the Mali-400 every varying is written to memory per vertex and read back per pixel).
static const char* kWorldStaticVS = R"(
attribute vec3 aPos; attribute vec4 aNrm; attribute vec4 aCol; attribute vec2 aUV;
uniform mat4 uVP; uniform vec3 uCam, uMoonDir, uMoonCol, uSkyAmb, uGndAmb; uniform vec2 uLMOrigin, uLMInv; uniform float uFogD;
varying vec4 vCol; varying vec4 vUVLM; varying vec3 vAmb; varying vec3 vDirect; varying vec3 vK;
void main() {
  vec3 n = aNrm.xyz;
  vCol = aCol;
  vUVLM = vec4(aUV, (aPos.xz - uLMOrigin) * uLMInv);
  float hf = clamp(1.0 - aPos.y * 0.16, 0.0, 1.0);
  vAmb = mix(uGndAmb, uSkyAmb, n.y * 0.5 + 0.5);
  vDirect = uMoonCol * max(dot(n, uMoonDir), 0.0);
  vec3 rel = aPos - uCam;
  float d2 = dot(rel, rel) * uFogD * uFogD;
  vK = vec3(hf, hf * (0.55 + 0.45 * max(n.y, 0.0)) * 1.6, 1.0 - exp(-d2));
  gl_Position = uVP * vec4(aPos, 1.0);
})";
static const char* kWorldStaticFS = R"(
precision mediump float;
uniform sampler2D uTex, uLM; uniform vec3 uFogCol;
varying vec4 vCol; varying vec4 vUVLM; varying vec3 vAmb; varying vec3 vDirect; varying vec3 vK;
void main() {
  vec4 t = texture2D(uTex, vUVLM.xy);
  float unlit = 1.0 - t.a;
  vec3 alb = mix(vCol.rgb, vec3(1.0), unlit) * t.rgb;
  float em = max(vCol.a, unlit);
  vec4 lm = texture2D(uLM, vUVLM.zw);
  vec3 light = vAmb * mix(1.0, lm.a, vK.x) + vDirect + lm.rgb * vK.y;
  vec3 c = alb * light * (1.0 - em) + alb * em * 1.7;
  gl_FragColor = vec4(mix(c, uFogCol, vK.z), 1.0);
})";

// Untextured (TEX_WHITE) cheap variants: skip uTex sample and unlit mix (cuts texture fetches in half on Mali).
static const char* kWorldCheapUntexVS = R"(
attribute vec3 aPos; attribute vec4 aNrm; attribute vec4 aCol;
uniform mat4 uVP, uModel; uniform vec3 uCam, uMoonDir, uMoonCol, uSkyAmb, uGndAmb; uniform vec2 uLMOrigin, uLMInv; uniform float uFogD;
varying vec4 vCol; varying vec2 vLM; varying vec3 vAmb; varying vec3 vDirect; varying vec3 vK;
void main() {
  vec4 wp = uModel * vec4(aPos, 1.0);
  vec3 n = normalize((uModel * vec4(aNrm.xyz, 0.0)).xyz);
  vec3 rel = wp.xyz - uCam;
  vCol = aCol;
  vLM = (wp.xz - uLMOrigin) * uLMInv;
  float hf = clamp(1.0 - wp.y * 0.16, 0.0, 1.0);
  vAmb = mix(uGndAmb, uSkyAmb, n.y * 0.5 + 0.5);
  float rim = 1.0 - max(dot(n, normalize(-rel)), 0.0);
  vDirect = uMoonCol * max(dot(n, uMoonDir), 0.0) + uSkyAmb * rim * rim * rim * 0.35;
  float d2 = dot(rel, rel) * uFogD * uFogD;
  vK = vec3(hf, hf * (0.55 + 0.45 * max(n.y, 0.0)) * 1.6, 1.0 - exp(-d2));
  gl_Position = uVP * wp;
})";
static const char* kWorldStaticUntexVS = R"(
attribute vec3 aPos; attribute vec4 aNrm; attribute vec4 aCol;
uniform mat4 uVP; uniform vec3 uCam, uMoonDir, uMoonCol, uSkyAmb, uGndAmb; uniform vec2 uLMOrigin, uLMInv; uniform float uFogD;
varying vec4 vCol; varying vec2 vLM; varying vec3 vAmb; varying vec3 vDirect; varying vec3 vK;
void main() {
  vec3 n = aNrm.xyz;
  vCol = aCol;
  vLM = (aPos.xz - uLMOrigin) * uLMInv;
  float hf = clamp(1.0 - aPos.y * 0.16, 0.0, 1.0);
  vAmb = mix(uGndAmb, uSkyAmb, n.y * 0.5 + 0.5);
  vDirect = uMoonCol * max(dot(n, uMoonDir), 0.0);
  vec3 rel = aPos - uCam;
  float d2 = dot(rel, rel) * uFogD * uFogD;
  vK = vec3(hf, hf * (0.55 + 0.45 * max(n.y, 0.0)) * 1.6, 1.0 - exp(-d2));
  gl_Position = uVP * vec4(aPos, 1.0);
})";
static const char* kWorldUntexFS = R"(
precision mediump float;
uniform sampler2D uLM; uniform vec3 uFogCol;
varying vec4 vCol; varying vec2 vLM; varying vec3 vAmb; varying vec3 vDirect; varying vec3 vK;
void main() {
  vec4 lm = texture2D(uLM, vLM);
  vec3 light = vAmb * mix(1.0, lm.a, vK.x) + vDirect + lm.rgb * vK.y;
  vec3 c = vCol.rgb * (light * (1.0 - vCol.a) + vCol.a * 1.7);
  gl_FragColor = vec4(mix(c, uFogCol, vK.z), 1.0);
})";
static const char* kSkyCheapVS = R"(
attribute vec3 aPos;
uniform mat4 uVP; uniform vec3 uCam, uMoonDir, uFogCol;
varying vec3 vC; varying vec3 vDir;
void main() {
  vec3 d = normalize(aPos);
  vec3 top = vec3(0.02, 0.04, 0.16), mid = vec3(0.08, 0.15, 0.42), hor = vec3(0.22, 0.30, 0.62);
  vec3 c = mix(hor, mid, smoothstep(0.0, 0.25, d.y));
  c = mix(c, top, smoothstep(0.2, 0.9, d.y));
  vC = mix(c, uFogCol, smoothstep(0.06, -0.04, d.y));
  vDir = aPos;
  vec4 p = uVP * vec4(aPos + uCam, 1.0); gl_Position = p.xyww;
})";
static const char* kSkyCheapFS = R"(
precision mediump float;
uniform vec3 uMoonDir;
varying vec3 vC; varying vec3 vDir;
void main() {
  float md = dot(normalize(vDir), uMoonDir);
  float g = max(md, 0.0); g = g * g; g = g * g; g = g * g;  // ~pow(md, 8)
  vec3 c = vC + vec3(0.2, 0.25, 0.45) * g * 0.35 + vec3(1.0, 0.97, 0.88) * smoothstep(0.9986, 0.9992, md);
  gl_FragColor = vec4(c, 1.0);
})";
static const char* kWaterCheapVS = R"(
attribute vec3 aPos;
uniform mat4 uVP; uniform vec3 uCam; uniform float uFogD;
varying vec3 vWP; varying float vFres; varying float vFog;
void main() {
  vWP = aPos;
  vec3 rel = uCam - aPos;
  vec3 v = normalize(rel);
  float f = 1.0 - max(v.y, 0.0);
  vFres = 0.04 + 0.96 * f * f * f * f * f;
  vFog = 1.0 - exp(-dot(rel, rel) * uFogD * uFogD);
  gl_Position = uVP * vec4(aPos, 1.0);
})";
static const char* kWaterCheapFS = R"(
precision mediump float;
uniform vec3 uFogCol; uniform float uTime; uniform sampler2D uLM, uRiv; uniform vec2 uLMOrigin, uLMInv, uBank;
varying vec3 vWP; varying float vFres; varying float vFog;
void main() {
  vec2 p = vWP.xz;
  // half-frozen river: jagged ice shelves along both banks, an open channel down the middle
  vec4 t1 = texture2D(uRiv, p * 0.03);
  vec4 t2 = texture2D(uRiv, p * 0.006 + vec2(0.37, 0.11));
  float db = min(p.x - uBank.x, uBank.y - p.x);
  float iceW = 4.0 + t2.r * 9.0 + (t1.r - 0.5) * 4.0;
  float ice = smoothstep(iceW + 0.3, iceW - 0.3, db);
  float rim = smoothstep(1.4, 0.0, abs(db - iceW - 0.2));
  vec2 g = vec2(0.12, 0.99) * cos(dot(vec2(0.12, 0.99), p) * 0.7 + uTime * 1.8) * 0.05
         + vec2(-0.6, 0.8) * cos(dot(vec2(-0.6, 0.8), p) * 1.9 + uTime * 2.6) * 0.035;
  vec3 lm = texture2D(uLM, (p + g * (90.0 * (1.0 - ice)) - uLMOrigin) * uLMInv).rgb;
  // open water: dark, sky and town lights reflected, pale streaks drifting downstream
  float streak = texture2D(uRiv, vec2(p.x * 0.05, p.y * 0.012 - uTime * 0.03)).b;
  vec3 water = vec3(0.006, 0.02, 0.05) * (1.0 - vFres) + (vec3(0.15, 0.22, 0.5) * 0.7 + lm * 1.6) * vFres + lm * 0.12;
  water += vec3(0.10, 0.15, 0.24) * smoothstep(0.55, 0.8, streak);
  // ice: blue-grey with snow drifts and dark cracks, lit by the street lights
  vec3 iceCol = mix(vec3(0.30, 0.40, 0.60), vec3(0.62, 0.68, 0.82), smoothstep(0.45, 0.75, t1.a));
  iceCol *= 1.0 - t1.g * 0.55;
  iceCol += lm * 0.8;
  vec3 col = mix(water, iceCol, ice);
  col = mix(col, vec3(0.74, 0.80, 0.93) + lm * 0.5, rim * (0.45 + 0.4 * t1.r));
  gl_FragColor = vec4(mix(col, uFogCol, vFog), 1.0);
})";

static const char* kTintVS = R"(attribute vec2 aPos; void main() { gl_Position = vec4(aPos, 0.0, 1.0); })";
static const char* kTintFS = R"(precision mediump float; uniform vec4 uCol; void main() { gl_FragColor = uCol; })";

static void to16(const uint8_t* rgba, int w, int h, bool opaque, std::vector<uint8_t>& out);
GLuint makeTexture(int w, int h, const uint8_t* rgba, bool mips, bool repeat) {
  GLuint t;
  glGenTextures(1, &t);
  glBindTexture(GL_TEXTURE_2D, t);
  if (gQ.tex16 && rgba && w * h > 64) {
    // 16-bit texels halve the memory traffic of every texture fetch. Opaque textures go to
    // RGB565, ones whose alpha matters (alpha = lit/unlit mask) to RGBA4444.
    bool opaque = true;
    for (int i = 0; i < w * h && opaque; i++) opaque = rgba[i * 4 + 3] == 255;
    std::vector<uint8_t> px;
    to16(rgba, w, h, opaque, px);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 2);
    if (opaque) glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB, w, h, 0, GL_RGB, GL_UNSIGNED_SHORT_5_6_5, px.data());
    else glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0, GL_RGBA, GL_UNSIGNED_SHORT_4_4_4_4, px.data());
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
  } else {
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
  }
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, mips ? GL_LINEAR_MIPMAP_LINEAR : GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, repeat ? GL_REPEAT : GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, repeat ? GL_REPEAT : GL_CLAMP_TO_EDGE);
  if (mips) glGenerateMipmap(GL_TEXTURE_2D);
  return t;
}

void updateTextureArea(GLuint tex, int x, int y, int w, int h, const uint8_t* rgba, bool opaque) {
  glBindTexture(GL_TEXTURE_2D, tex);
  if (gQ.tex16) {
    std::vector<uint8_t> px;
    to16(rgba, w, h, opaque, px);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 2);
    if (opaque) glTexSubImage2D(GL_TEXTURE_2D, 0, x, y, w, h, GL_RGB, GL_UNSIGNED_SHORT_5_6_5, px.data());
    else glTexSubImage2D(GL_TEXTURE_2D, 0, x, y, w, h, GL_RGBA, GL_UNSIGNED_SHORT_4_4_4_4, px.data());
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
  } else {
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    glTexSubImage2D(GL_TEXTURE_2D, 0, x, y, w, h, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
  }
}

GLuint makeAlphaTexture(int w, int h, const uint8_t* a) {
  GLuint t;
  glGenTextures(1, &t);
  glBindTexture(GL_TEXTURE_2D, t);
  glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_LUMINANCE, w, h, 0, GL_LUMINANCE, GL_UNSIGNED_BYTE, a);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  return t;
}

GLuint texture(int t) { return sTex[t]; }

Quality gQ;
static void ensureFullShaders() {
  if (sWorldFull) return;
  sWorldFull = makeProgram(kWorldVS, kWorldFS, {"aPos", "aNrm", "aCol", "aUV"});
  sSkyFull = makeProgram(kSkyVS, kSkyFS, {"aPos"});
  sWaterFull = makeProgram(kWaterVS, kWaterFS, {"aPos"});
  sWLFull = initWorldLocs(sWorldFull);
  sSLFull = initSkyLocs(sSkyFull);
  sWtLFull = initWaterLocs(sWaterFull);
}

static void ensureCheapShaders() {
  if (sWorldCheap) return;
  sWorldCheap = makeProgram(kWorldCheapVS, kWorldCheapFS, {"aPos", "aNrm", "aCol", "aUV"});
  sWorldCheapUntex = makeProgram(kWorldCheapUntexVS, kWorldUntexFS, {"aPos", "aNrm", "aCol"});
  sWorldStatic = makeProgram(kWorldStaticVS, kWorldStaticFS, {"aPos", "aNrm", "aCol", "aUV"});
  sWorldStaticUntex = makeProgram(kWorldStaticUntexVS, kWorldUntexFS, {"aPos", "aNrm", "aCol"});
  sSkyCheap = makeProgram(kSkyCheapVS, kSkyCheapFS, {"aPos"});
  sWaterCheap = makeProgram(kWaterCheapVS, kWaterCheapFS, {"aPos"});
  sWLCheap = initWorldLocs(sWorldCheap);
  sWLCheapUntex = initWorldLocs(sWorldCheapUntex);
  sWLStatic = initWorldLocs(sWorldStatic);
  sWLStaticUntex = initWorldLocs(sWorldStaticUntex);
  sSLCheap = initSkyLocs(sSkyCheap);
  sWtLCheap = initWaterLocs(sWaterCheap);
}

void applyQuality() {
  if (gQ.cheapShaders) ensureCheapShaders();
  else ensureFullShaders();
  bool c = gQ.cheapShaders && sWorldCheap && sSkyCheap && sWaterCheap;
  sWorldProg = c ? sWorldCheap : sWorldFull;
  sSkyProg = c ? sSkyCheap : sSkyFull;
  sWaterProg = c ? sWaterCheap : sWaterFull;
  for (int t = 0; t < TEX_COUNT; t++) {
    if (t == TEX_WHITE || !sTex[t]) continue;  // the white texture has no mipmaps
    glBindTexture(GL_TEXTURE_2D, sTex[t]);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, gQ.trilinear ? GL_LINEAR_MIPMAP_LINEAR : GL_LINEAR_MIPMAP_NEAREST);
  }
}

static double clkSec() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

bool init() {
  double t0 = clkSec();
  if (gQ.cheapShaders) {
    ensureCheapShaders();
    sWorldProg = sWorldCheap; sSkyProg = sSkyCheap; sWaterProg = sWaterCheap;
  } else {
    ensureFullShaders();
    sWorldProg = sWorldFull; sSkyProg = sSkyFull; sWaterProg = sWaterFull;
  }
  sPointProg = makeProgram(kPointVS, kPointFS, {"aPosSize", "aCol", "aSeed"});
  sFxProg = makeProgram(kFxVS, kFxFS, {"aPos", "aUV", "aCol"});
  sTintProg = makeProgram(kTintVS, kTintFS, {"aPos"});
  sPL = {glGetUniformLocation(sPointProg, "uVP"), glGetUniformLocation(sPointProg, "uCam"),
         glGetUniformLocation(sPointProg, "uProj"), glGetUniformLocation(sPointProg, "uTime"),
         glGetUniformLocation(sPointProg, "uTwinkle"), glGetUniformLocation(sPointProg, "uFogD"),
         glGetUniformLocation(sPointProg, "uMaxPt")};
  sFL = {glGetUniformLocation(sFxProg, "uVP"), glGetUniformLocation(sFxProg, "uCam"),
         glGetUniformLocation(sFxProg, "uFogD"), glGetUniformLocation(sFxProg, "uTime"),
         glGetUniformLocation(sFxProg, "uMode")};
  sTL = {glGetUniformLocation(sTintProg, "uCol")};
  glGenBuffers(12, sStreamVbos);
  glGenBuffers(1, &sWaterVbo);
  printf("[boot]   shaders               %5.2f s\n", clkSec() - t0);

  // sky sphere
  MeshBuilder sb;
  sb.sphere({0, 0, 0}, {300, 300, 300}, 24, 12);
  std::vector<float> pos;
  for (auto& vv : sb.v) { pos.push_back(vv.x); pos.push_back(vv.y); pos.push_back(vv.z); }
  glGenBuffers(1, &sSkyVbo);
  glBindBuffer(GL_ARRAY_BUFFER, sSkyVbo);
  glBufferData(GL_ARRAY_BUFFER, pos.size() * 4, pos.data(), GL_STATIC_DRAW);
  glGenBuffers(1, &sSkyIbo);
  glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, sSkyIbo);
  glBufferData(GL_ELEMENT_ARRAY_BUFFER, sb.idx.size() * 2, sb.idx.data(), GL_STATIC_DRAW);
  sSkyCount = (int)sb.idx.size();

  float q[] = {-1, -1, 1, -1, 1, 1, -1, -1, 1, 1, -1, 1};
  glGenBuffers(1, &sQuadVbo);
  glBindBuffer(GL_ARRAY_BUFFER, sQuadVbo);
  glBufferData(GL_ARRAY_BUFFER, sizeof q, q, GL_STATIC_DRAW);

  startTextures();  // finished by finishTextures() once the town is built
  return true;
}

void upload(Mesh& m, const MeshBuilder& b) {
  glGenBuffers(1, &m.vbo);
  glBindBuffer(GL_ARRAY_BUFFER, m.vbo);
  glBufferData(GL_ARRAY_BUFFER, b.v.size() * sizeof(Vtx), b.v.data(), GL_STATIC_DRAW);
  glGenBuffers(1, &m.ibo);
  glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, m.ibo);
  glBufferData(GL_ELEMENT_ARRAY_BUFFER, b.idx.size() * 2, b.idx.data(), GL_STATIC_DRAW);
  m.count = (int)b.idx.size();
  m.bmin = V3(1e9f, 1e9f, 1e9f); m.bmax = V3(-1e9f, -1e9f, -1e9f);
  for (auto& vv : b.v) {
    m.bmin = V3(std::min(m.bmin.x, vv.x), std::min(m.bmin.y, vv.y), std::min(m.bmin.z, vv.z));
    m.bmax = V3(std::max(m.bmax.x, vv.x), std::max(m.bmax.y, vv.y), std::max(m.bmax.z, vv.z));
  }
}

const MeshWarp* gWarp = nullptr;
WarpStats gWarpStats;

static Vtx midVtx(const Vtx& a, const Vtx& b) {
  Vtx r = a;
  r.x = (a.x + b.x) * 0.5f; r.y = (a.y + b.y) * 0.5f; r.z = (a.z + b.z) * 0.5f;
  float nx = (float)a.nx + b.nx, ny = (float)a.ny + b.ny, nz = (float)a.nz + b.nz;
  float L = std::sqrt(nx * nx + ny * ny + nz * nz);
  if (L > 1.f) { r.nx = (int8_t)std::lround(nx / L * 127.f); r.ny = (int8_t)std::lround(ny / L * 127.f); r.nz = (int8_t)std::lround(nz / L * 127.f); }
  r.r = (uint8_t)((a.r + b.r) / 2); r.g = (uint8_t)((a.g + b.g) / 2); r.b = (uint8_t)((a.b + b.b) / 2); r.a = (uint8_t)((a.a + b.a) / 2);
  r.u = (a.u + b.u) * 0.5f; r.v = (a.v + b.v) * 0.5f;
  return r;
}

static void addRaw(Model& mdl, MeshBuilder& b, int tex);

static void warpVertexArray(Vtx* data, size_t count) {
  if (gWarp->warpVerts) {
    gWarp->warpVerts(data, count, gWarp->user);
    return;
  }
  const float e = 0.5f;
  for (size_t i = 0; i < count; i++) {
    Vtx& v = data[i];
    float h = gWarp->h(v.x, v.z);
    float nx = v.nx / 127.f, ny = v.ny / 127.f, nz = v.nz / 127.f;
    if (std::fabs(ny) > 0.01f) {
      float hx = (gWarp->h(v.x + e, v.z) - gWarp->h(v.x - e, v.z)) / (2 * e);
      float hz = (gWarp->h(v.x, v.z + e) - gWarp->h(v.x, v.z - e)) / (2 * e);
      nx -= hx * ny; nz -= hz * ny;
      float L = std::sqrt(nx * nx + ny * ny + nz * nz);
      if (L > 1e-4f) { v.nx = (int8_t)std::lround(nx / L * 127.f); v.ny = (int8_t)std::lround(ny / L * 127.f); v.nz = (int8_t)std::lround(nz / L * 127.f); }
    }
    v.y += h;
  }
}

static void addWarped(Model& mdl, MeshBuilder& b, int tex) {
  // Fast path: no subdivision and no detail split (e.g. props) -> warp in-place and upload directly
  if (!gWarp->maxEdge && gWarp->detailEdge <= 0) {
    warpVertexArray(b.v.data(), b.v.size());
    gWarpStats.tris += (long)b.idx.size() / 3;
    addRaw(mdl, b, tex);
    return;
  }
  std::vector<Vtx> V(b.v.begin(), b.v.end());
  std::vector<uint32_t> I;
  I.reserve(b.idx.size());
  if (gWarp->maxEdge) {
    const float minM2 = gWarp->minMaxEdge * gWarp->minMaxEdge;
    bool anySplit = false;
    if (minM2 > 0) {
      for (size_t t = 0; t + 2 < b.idx.size(); t += 3) {
        const Vtx& a = V[b.idx[t]]; const Vtx& c1 = V[b.idx[t + 1]]; const Vtx& c2 = V[b.idx[t + 2]];
        float d0 = (a.x - c1.x) * (a.x - c1.x) + (a.z - c1.z) * (a.z - c1.z);
        float d1 = (c1.x - c2.x) * (c1.x - c2.x) + (c1.z - c2.z) * (c1.z - c2.z);
        float d2 = (c2.x - a.x) * (c2.x - a.x) + (c2.z - a.z) * (c2.z - a.z);
        if (d0 > minM2 || d1 > minM2 || d2 > minM2) { anySplit = true; break; }
      }
    } else {
      anySplit = true;
    }
    if (!anySplit) {
      for (uint16_t i : b.idx) I.push_back(i);
    } else {
      struct Splitter {
        std::vector<Vtx>& V;
        std::vector<uint32_t>& I;
        std::unordered_map<uint64_t, uint32_t> mids;
        float minM2;
        bool needs(uint32_t i, uint32_t j, float& L2) {
          float dx = V[i].x - V[j].x, dz = V[i].z - V[j].z;
          L2 = dx * dx + dz * dz;
          if (minM2 > 0 && L2 <= minM2) return false;
          float m = gWarp->maxEdge((V[i].x + V[j].x) * 0.5f, (V[i].z + V[j].z) * 0.5f);
          return L2 > m * m;
        }
        uint32_t midOf(uint32_t i, uint32_t j) {
          uint64_t k = i < j ? ((uint64_t)i << 32 | j) : ((uint64_t)j << 32 | i);
          auto it = mids.find(k);
          if (it != mids.end()) return it->second;
          V.push_back(midVtx(V[i], V[j]));
          uint32_t n = (uint32_t)V.size() - 1;
          mids[k] = n;
          return n;
        }
        void split(uint32_t a, uint32_t c1, uint32_t c2, int depth) {
          float l0, l1, l2;
          bool n0 = needs(a, c1, l0), n1 = needs(c1, c2, l1), n2 = needs(c2, a, l2);
          if (depth > 14 || !(n0 || n1 || n2)) { I.push_back(a); I.push_back(c1); I.push_back(c2); return; }
          float best = -1;
          int e = 0;
          if (n0 && l0 > best) { best = l0; e = 0; }
          if (n1 && l1 > best) { best = l1; e = 1; }
          if (n2 && l2 > best) { best = l2; e = 2; }
          if (e == 0) { uint32_t m = midOf(a, c1); split(a, m, c2, depth + 1); split(m, c1, c2, depth + 1); }
          else if (e == 1) { uint32_t m = midOf(c1, c2); split(c1, m, a, depth + 1); split(m, c2, a, depth + 1); }
          else { uint32_t m = midOf(c2, a); split(c2, m, c1, depth + 1); split(m, a, c1, depth + 1); }
        }
      };
      Splitter sp{V, I, {}, minM2};
      for (size_t t = 0; t + 2 < b.idx.size(); t += 3) sp.split(b.idx[t], b.idx[t + 1], b.idx[t + 2], 0);
    }
  } else {
    for (uint16_t i : b.idx) I.push_back(i);
  }
  // bend onto the height field; normals by the inverse transpose of the warp's Jacobian
  warpVertexArray(V.data(), V.size());
  // split off tiny triangles (trim, ornaments, window frames...) so they can be skipped far away
  std::vector<uint32_t> D;
  if (gWarp->detailEdge > 0) {
    const float d2 = gWarp->detailEdge * gWarp->detailEdge;
    std::vector<uint32_t> keep;
    keep.reserve(I.size());
    auto e2 = [&](uint32_t a, uint32_t c) { float x = V[a].x - V[c].x, y = V[a].y - V[c].y, z = V[a].z - V[c].z; return x * x + y * y + z * z; };
    for (size_t t = 0; t + 2 < I.size(); t += 3) {
      uint32_t a = I[t], c1 = I[t + 1], c2 = I[t + 2];
      bool small = e2(a, c1) < d2 && e2(c1, c2) < d2 && e2(c2, a) < d2;
      std::vector<uint32_t>& dst = small ? D : keep;
      dst.push_back(a); dst.push_back(c1); dst.push_back(c2);
    }
    I.swap(keep);
  }
  gWarpStats.tris += (long)(I.size() + D.size()) / 3;
  if (gWarp->detailEdge > 0) {
    gWarpStats.inTris += (long)b.idx.size() / 3;
    gWarpStats.byTex[tex & 15] += (long)(I.size() + D.size()) / 3;
  }
  gWarpStats.detailTris += (long)D.size() / 3;
  // back to 16-bit meshes, splitting if the subdivision pushed past 65k vertices
  if (D.empty() && V.size() <= 65000) {
    b.v.swap(V);
    b.idx.resize(I.size());
    for (size_t i = 0; i < I.size(); i++) b.idx[i] = (uint16_t)I[i];
    addRaw(mdl, b, tex);
    return;
  }
  std::vector<int32_t> remap(V.size(), -1);
  auto emit = [&](const std::vector<uint32_t>& ids, bool detail) {
    if (ids.empty()) return;
    MeshBuilder out;
    std::vector<uint32_t> used;
    auto push = [&]() {
      size_t before = mdl.parts.size();
      addRaw(mdl, out, tex);
      if (mdl.parts.size() > before) mdl.parts.back().detail = detail;
      for (uint32_t u : used) remap[u] = -1;
      used.clear();
    };
    for (size_t t = 0; t + 2 < ids.size(); t += 3) {
      if (out.v.size() + 3 > 65000) push();
      for (int k = 0; k < 3; k++) {
        uint32_t s = ids[t + k];
        if (remap[s] < 0) { remap[s] = (int32_t)out.v.size(); out.v.push_back(V[s]); used.push_back(s); }
        out.idx.push_back((uint16_t)remap[s]);
      }
    }
    push();
  };
  emit(I, false);
  emit(D, true);
  b.clear();
}

void addToModel(Model& mdl, MeshBuilder& b, int tex) {
  if (b.idx.empty()) return;
  if (gWarp) { addWarped(mdl, b, tex); return; }
  addRaw(mdl, b, tex);
}

static void addRaw(Model& mdl, MeshBuilder& b, int tex) {
  if (b.idx.empty()) return;
  Mesh m;
  upload(m, b);
  m.tex = tex;
  mdl.parts.push_back(m);
  mdl.bmin = V3(std::min(mdl.bmin.x, m.bmin.x), std::min(mdl.bmin.y, m.bmin.y), std::min(mdl.bmin.z, m.bmin.z));
  mdl.bmax = V3(std::max(mdl.bmax.x, m.bmax.x), std::max(mdl.bmax.y, m.bmax.y), std::max(mdl.bmax.z, m.bmax.z));
  b.clear();
}

void destroy(Model& m) {
  for (auto& p : m.parts) { glDeleteBuffers(1, &p.vbo); glDeleteBuffers(1, &p.ibo); }
  m.parts.clear();
}

// ---------------------------------------------------------------- camera
void Camera::update() {
  view = M4::lookAt(eye, at, {0, 1, 0});
  proj = M4::perspective(fov, aspect, znear, zfar);
  if (gQ.flipY) for (int c = 0; c < 4; c++) proj.m[c * 4 + 1] = -proj.m[c * 4 + 1];  // caller sets glFrontFace(GL_CW)
  vp = proj * view;
  const float* m = vp.m;
  auto row = [&](int r) { return V4(m[r], m[4 + r], m[8 + r], m[12 + r]); };
  V4 r0 = row(0), r1 = row(1), r2 = row(2), r3 = row(3);
  planes[0] = V4(r3.x + r0.x, r3.y + r0.y, r3.z + r0.z, r3.w + r0.w);
  planes[1] = V4(r3.x - r0.x, r3.y - r0.y, r3.z - r0.z, r3.w - r0.w);
  planes[2] = V4(r3.x + r1.x, r3.y + r1.y, r3.z + r1.z, r3.w + r1.w);
  planes[3] = V4(r3.x - r1.x, r3.y - r1.y, r3.z - r1.z, r3.w - r1.w);
  planes[4] = V4(r3.x + r2.x, r3.y + r2.y, r3.z + r2.z, r3.w + r2.w);
  planes[5] = V4(r3.x - r2.x, r3.y - r2.y, r3.z - r2.z, r3.w - r2.w);
}

bool Camera::visible(V3 mn, V3 mx) const {
  for (int i = 0; i < 6; i++) {
    const V4& p = planes[i];
    V3 v(p.x >= 0 ? mx.x : mn.x, p.y >= 0 ? mx.y : mn.y, p.z >= 0 ? mx.z : mn.z);
    if (p.x * v.x + p.y * v.y + p.z * v.z + p.w < 0) return false;
  }
  return true;
}

// ---------------------------------------------------------------- drawing
static void u3(GLint loc, V3 v) { if (loc >= 0) glUniform3f(loc, v.x, v.y, v.z); }
static void u1(GLint loc, float v) { if (loc >= 0) glUniform1f(loc, v); }
static void um(GLint loc, const M4& m) { if (loc >= 0) glUniformMatrix4fv(loc, 1, GL_FALSE, m.m); }

static bool sStaticGeo = false;
static uint32_t sWorldStamp = 0;
static WorldLocs* sCurWL = nullptr;
static int sBoundTex = -1;
static GLuint sBoundVbo = 0, sBoundIbo = 0;

static void useWorldProgram(bool untex) {
  WorldLocs* wl = &sWLFull;
  if (gQ.cheapShaders) {
    if (sStaticGeo && gQ.leanStatic) wl = untex ? &sWLStaticUntex : &sWLStatic;
    else wl = untex ? &sWLCheapUntex : &sWLCheap;
  }
  if (wl == sCurWL) return;
  sCurWL = wl;
  glUseProgram(wl->prog);
  if (wl->stamp != sWorldStamp) {
    wl->stamp = sWorldStamp;
    um(wl->vp, sCam->vp);
    u3(wl->cam, sCam->eye);
    u3(wl->moonDir, sEnv->moonDir);
    u3(wl->moonCol, sEnv->moonCol);
    u3(wl->skyAmb, sEnv->skyAmb);
    u3(wl->gndAmb, sEnv->groundAmb);
    u3(wl->fogCol, sEnv->fogCol);
    u1(wl->fogD, sEnv->fogDensity);
    if (wl->lmOrigin >= 0) glUniform2f(wl->lmOrigin, sEnv->lmOrigin.x, sEnv->lmOrigin.y);
    if (wl->lmInv >= 0) glUniform2f(wl->lmInv, sEnv->lmInvSize.x, sEnv->lmInvSize.y);
    if (wl->tex >= 0) glUniform1i(wl->tex, 0);
    if (wl->lm >= 0) glUniform1i(wl->lm, 1);
  }
}

void beginWorld(const Camera& cam, const Env& env, bool staticGeo) {
  sCam = &cam; sEnv = &env;
  sStaticGeo = staticGeo;
  sWorldStamp++;
  sCurWL = nullptr;
  sBoundTex = -1;
  sBoundVbo = 0;
  sBoundIbo = 0;
  glActiveTexture(GL_TEXTURE1);
  glBindTexture(GL_TEXTURE_2D, env.lightmap);
  glActiveTexture(GL_TEXTURE0);
  glEnable(GL_DEPTH_TEST);
  glDepthMask(GL_TRUE);
  glEnable(GL_CULL_FACE);
  glDisable(GL_BLEND);
  glEnableVertexAttribArray(0); glEnableVertexAttribArray(1); glEnableVertexAttribArray(2); glEnableVertexAttribArray(3);
  useWorldProgram(false);
}

static void bindMesh(const Mesh& m, const M4& model) {
  bool untex = gQ.cheapShaders && m.tex == TEX_WHITE;
  useWorldProgram(untex);
  if (sCurWL->model >= 0) glUniformMatrix4fv(sCurWL->model, 1, GL_FALSE, model.m);
  if (!untex && sBoundTex != m.tex) {
    sBoundTex = m.tex;
    glBindTexture(GL_TEXTURE_2D, sTex[m.tex]);
  }
  if (sBoundVbo != m.vbo) {
    sBoundVbo = m.vbo;
    glBindBuffer(GL_ARRAY_BUFFER, m.vbo);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(Vtx), (void*)0);
    glVertexAttribPointer(1, 4, GL_BYTE, GL_TRUE, sizeof(Vtx), (void*)12);
    glVertexAttribPointer(2, 4, GL_UNSIGNED_BYTE, GL_TRUE, sizeof(Vtx), (void*)16);
    glVertexAttribPointer(3, 2, GL_FLOAT, GL_FALSE, sizeof(Vtx), (void*)20);
  }
  if (sBoundIbo != m.ibo) {
    sBoundIbo = m.ibo;
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, m.ibo);
  }
}

void drawMesh(const Mesh& m, const M4& model) {
  bindMesh(m, model);
  glDrawElements(GL_TRIANGLES, m.count, GL_UNSIGNED_SHORT, 0);
  gStats.draws++;
  gStats.tris += m.count / 3;
}

bool meshVisible(const Mesh& m) {
  if (!sCam->visible(m.bmin, m.bmax)) return false;
  // beyond the fog wall nothing is visible anyway
  V3 e = sCam->eye;
  float dx = std::max(0.f, std::max(m.bmin.x - e.x, e.x - m.bmax.x)), dz = std::max(0.f, std::max(m.bmin.z - e.z, e.z - m.bmax.z));
  return dx * dx + dz * dz <= sCam->drawDist * sCam->drawDist;
}

void drawMeshRange(const Mesh& m, const M4& model, int first, int count) {
  if (count <= 0) return;
  bindMesh(m, model);
  glDrawElements(GL_TRIANGLES, count, GL_UNSIGNED_SHORT, (void*)(size_t)(first * 2));
  gStats.draws++;
  gStats.tris += count / 3;
}

void drawModel(const Model& mdl, const M4& model, bool cull) {
  if (gQ.skip & SKIP_MODELS) return;  // (city geometry doesn't come through here)
  for (const Mesh& m : mdl.parts) {
    if (cull && !meshVisible(m)) continue;
    drawMesh(m, model);
  }
}

static void disableWorldAttribs() {
  for (int i = 0; i < 4; i++) glDisableVertexAttribArray(i);
}

void drawSky(const Camera& cam, const Env& env) {
  if (gQ.skip & SKIP_SKY) return;
  disableWorldAttribs();
  glUseProgram(sSkyProg);
  const SkyLocs& sl = (sSkyProg == sSkyCheap) ? sSLCheap : sSLFull;
  um(sl.vp, cam.vp);
  u3(sl.cam, cam.eye);
  u3(sl.moonDir, env.moonDir);
  u3(sl.fogCol, env.fogCol);
  glDisable(GL_CULL_FACE);
  glDepthMask(GL_FALSE);
  glEnable(GL_DEPTH_TEST);
  glDepthFunc(GL_LEQUAL);
  glBindBuffer(GL_ARRAY_BUFFER, sSkyVbo);
  glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, sSkyIbo);
  glEnableVertexAttribArray(0);
  glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 12, 0);
  glDrawElements(GL_TRIANGLES, sSkyCount, GL_UNSIGNED_SHORT, 0);
  glDisableVertexAttribArray(0);
  glDepthMask(GL_TRUE);
  glDepthFunc(GL_LESS);
  gStats.draws++;
}

static void pointsSetup(const Camera& cam, const Env& env, bool additive, float twinkle) {
  disableWorldAttribs();
  glUseProgram(sPointProg);
  um(sPL.vp, cam.vp);
  u3(sPL.cam, cam.eye);
  u1(sPL.proj, (float)cam.viewH / (2.f * std::tan(cam.fov * 0.5f)));
  u1(sPL.time, env.time);
  u1(sPL.twinkle, twinkle);
  u1(sPL.fogD, env.fogDensity * 0.8f);
  u1(sPL.maxPt, gQ.maxPointPx);
  glEnable(GL_BLEND);
  glBlendFunc(GL_SRC_ALPHA, additive ? GL_ONE : GL_ONE_MINUS_SRC_ALPHA);
  glDepthMask(GL_FALSE);
  glEnableVertexAttribArray(0); glEnableVertexAttribArray(1); glEnableVertexAttribArray(2);
  glVertexAttribPointer(0, 4, GL_FLOAT, GL_FALSE, sizeof(PointVtx), (void*)0);
  glVertexAttribPointer(1, 4, GL_UNSIGNED_BYTE, GL_TRUE, sizeof(PointVtx), (void*)16);
  glVertexAttribPointer(2, 1, GL_FLOAT, GL_FALSE, sizeof(PointVtx), (void*)20);
}
static void pointsEnd() {
  glDisableVertexAttribArray(0); glDisableVertexAttribArray(1); glDisableVertexAttribArray(2);
  glDepthMask(GL_TRUE);
  glDisable(GL_BLEND);
}

void drawPoints(const Camera& cam, const Env& env, const PointVtx* pts, int n, bool additive, float twinkle) {
  if (n <= 0) return;
  glBindBuffer(GL_ARRAY_BUFFER, nextStreamVbo());
  glBufferData(GL_ARRAY_BUFFER, n * sizeof(PointVtx), pts, GL_STREAM_DRAW);
  pointsSetup(cam, env, additive, twinkle);
  glDrawArrays(GL_POINTS, 0, n);
  gStats.draws++;
  pointsEnd();
}

GLuint makePointBuffer(const std::vector<PointVtx>& pts) {
  GLuint b;
  glGenBuffers(1, &b);
  glBindBuffer(GL_ARRAY_BUFFER, b);
  glBufferData(GL_ARRAY_BUFFER, pts.size() * sizeof(PointVtx), pts.data(), GL_STATIC_DRAW);
  return b;
}

void drawPointBuffer(const Camera& cam, const Env& env, GLuint vbo, int n, bool additive, float twinkle) {
  if (n <= 0) return;
  glBindBuffer(GL_ARRAY_BUFFER, vbo);
  pointsSetup(cam, env, additive, twinkle);
  glDrawArrays(GL_POINTS, 0, n);
  gStats.draws++;
  pointsEnd();
}

void drawPointChunks(const Camera& cam, const Env& env, GLuint vbo, const PointChunk* chunks, int nChunks, bool additive, float twinkle) {
  if (!vbo || nChunks <= 0) return;
  bool started = false;
  const float dd2 = cam.drawDist * cam.drawDist;
  for (int i = 0; i < nChunks; i++) {
    const PointChunk& c = chunks[i];
    if (c.count <= 0) continue;
    float dx = std::max(0.f, std::max(c.bmin.x - cam.eye.x, cam.eye.x - c.bmax.x));
    float dz = std::max(0.f, std::max(c.bmin.z - cam.eye.z, cam.eye.z - c.bmax.z));
    if (dx * dx + dz * dz > dd2 || !cam.visible(c.bmin, c.bmax)) continue;
    if (!started) {
      glBindBuffer(GL_ARRAY_BUFFER, vbo);
      pointsSetup(cam, env, additive, twinkle);
      started = true;
    }
    glDrawArrays(GL_POINTS, c.first, c.count);
    gStats.draws++;
  }
  if (started) pointsEnd();
}

void drawFx(const Camera& cam, const Env& env, const std::vector<FxVtx>& tris, bool additive, int mode) {
  if (tris.empty() || (gQ.skip & SKIP_FX)) return;
  disableWorldAttribs();
  glUseProgram(sFxProg);
  um(sFL.vp, cam.vp);
  u3(sFL.cam, cam.eye);
  u1(sFL.fogD, env.fogDensity * 0.8f);
  u1(sFL.time, env.time);
  if (sFL.mode >= 0) glUniform1i(sFL.mode, mode);
  glBindBuffer(GL_ARRAY_BUFFER, nextStreamVbo());
  glBufferData(GL_ARRAY_BUFFER, tris.size() * sizeof(FxVtx), tris.data(), GL_STREAM_DRAW);
  glEnable(GL_BLEND);
  glBlendFunc(GL_SRC_ALPHA, additive ? GL_ONE : GL_ONE_MINUS_SRC_ALPHA);
  glDepthMask(GL_FALSE);
  glDisable(GL_CULL_FACE);
  glEnableVertexAttribArray(0); glEnableVertexAttribArray(1); glEnableVertexAttribArray(2);
  glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(FxVtx), (void*)0);
  glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, sizeof(FxVtx), (void*)12);
  glVertexAttribPointer(2, 4, GL_UNSIGNED_BYTE, GL_TRUE, sizeof(FxVtx), (void*)20);
  glDrawArrays(GL_TRIANGLES, 0, (GLsizei)tris.size());
  gStats.draws++;
  glDisableVertexAttribArray(0); glDisableVertexAttribArray(1); glDisableVertexAttribArray(2);
  glDepthMask(GL_TRUE);
  glDisable(GL_BLEND);
  glEnable(GL_CULL_FACE);
}

void drawWater(const Camera& cam, const Env& env, float x0, float z0, float x1, float z1, float y, float bank0, float bank1) {
  float visZ0 = std::max(z0, cam.eye.z - cam.drawDist);
  float visZ1 = std::min(z1, cam.eye.z + cam.drawDist);
  if (visZ0 >= visZ1) return;
  float dx = std::max(0.f, std::max(x0 - cam.eye.x, cam.eye.x - x1));
  if (dx > cam.drawDist || !cam.visible({x0, y - 0.5f, visZ0}, {x1, y + 0.5f, visZ1})) return;

  // Build static river quad strip once (rebuilt only if river bounds change)
  const float segLen = 40.f;
  if (sWaterSegs == 0 || x0 != sWaterX0 || z0 != sWaterZ0 || x1 != sWaterX1 || z1 != sWaterZ1 || y != sWaterY) {
    sWaterX0 = x0; sWaterZ0 = z0; sWaterX1 = x1; sWaterZ1 = z1; sWaterY = y;
    std::vector<float> v;
    sWaterSegs = 0;
    for (float z = z0; z < z1; z += segLen) {
      float za = z, zb = std::min(z + segLen, z1);
      float q[18] = {x0, y, za, x1, y, za, x1, y, zb, x0, y, za, x1, y, zb, x0, y, zb};
      v.insert(v.end(), q, q + 18);
      sWaterSegs++;
    }
    glBindBuffer(GL_ARRAY_BUFFER, sWaterVbo);
    glBufferData(GL_ARRAY_BUFFER, v.size() * sizeof(float), v.data(), GL_STATIC_DRAW);
  }
  int seg0 = std::max(0, (int)std::floor((visZ0 - z0) / segLen));
  int seg1 = std::min(sWaterSegs, (int)std::ceil((visZ1 - z0) / segLen));
  if (seg0 >= seg1) return;

  disableWorldAttribs();
  glUseProgram(sWaterProg);
  const WaterLocs& wl = (sWaterProg == sWaterCheap) ? sWtLCheap : sWtLFull;
  um(wl.vp, cam.vp);
  u3(wl.cam, cam.eye);
  u3(wl.moonDir, env.moonDir);
  u3(wl.fogCol, env.fogCol);
  u1(wl.fogD, env.fogDensity);
  u1(wl.time, env.time);
  if (wl.lmOrigin >= 0) glUniform2f(wl.lmOrigin, env.lmOrigin.x, env.lmOrigin.y);
  if (wl.lmInv >= 0) glUniform2f(wl.lmInv, env.lmInvSize.x, env.lmInvSize.y);
  if (wl.bank >= 0) glUniform2f(wl.bank, bank0, bank1);
  if (wl.lm >= 0) glUniform1i(wl.lm, 1);
  if (wl.riv >= 0) glUniform1i(wl.riv, 2);
  glActiveTexture(GL_TEXTURE2);
  glBindTexture(GL_TEXTURE_2D, sTex[TEX_RIVER]);
  glActiveTexture(GL_TEXTURE1);
  glBindTexture(GL_TEXTURE_2D, env.lightmap);
  glActiveTexture(GL_TEXTURE0);
  glBindBuffer(GL_ARRAY_BUFFER, sWaterVbo);
  glEnable(GL_DEPTH_TEST);
  glDepthMask(GL_TRUE);
  glDisable(GL_CULL_FACE);
  glDisable(GL_BLEND);
  glEnableVertexAttribArray(0);
  glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 12, (void*)0);
  glDrawArrays(GL_TRIANGLES, seg0 * 6, (seg1 - seg0) * 6);
  gStats.draws++;
  glDisableVertexAttribArray(0);
  glEnable(GL_CULL_FACE);
}

std::function<float(float, float)> gFxGround;

void fxQuadFlat(std::vector<FxVtx>& out, V3 c, float hx, float hz, float yaw, C4 col) {
  float cs = std::cos(yaw), sn = std::sin(yaw);
  float lift = 0;
  int n = 1;
  if (gFxGround) {
    lift = clampf(c.y - gFxGround(c.x, c.z), 0.03f, 0.15f);
    n = std::min(8, std::max(1, (int)std::ceil(std::max(hx, hz) * 2.f / 2.5f)));
  }
  auto P = [&](float u, float v) {  // u, v in -1..1
    float lx = u * hx, lz = v * hz;
    FxVtx f;
    f.x = c.x + lx * cs + lz * sn; f.z = c.z - lx * sn + lz * cs;
    f.y = gFxGround ? gFxGround(f.x, f.z) + lift : c.y;
    f.u = u; f.v = v; f.r = col.r; f.g = col.g; f.b = col.b; f.a = col.a;
    return f;
  };
  FxVtx g[9 * 9];  // (n+1)^2 shared corners, n <= 8
  for (int j = 0; j <= n; j++)
    for (int i = 0; i <= n; i++) g[j * (n + 1) + i] = P(-1.f + 2.f * i / n, -1.f + 2.f * j / n);
  for (int j = 0; j < n; j++)
    for (int i = 0; i < n; i++) {
      const FxVtx &a = g[j * (n + 1) + i], &b = g[j * (n + 1) + i + 1], &cc = g[(j + 1) * (n + 1) + i + 1], &d = g[(j + 1) * (n + 1) + i];
      out.push_back(a); out.push_back(b); out.push_back(cc);
      out.push_back(a); out.push_back(cc); out.push_back(d);
    }
}

void fxQuadVert(std::vector<FxVtx>& out, V3 base, float w, float h, float yaw, C4 col) {
  float cs = std::cos(yaw), sn = std::sin(yaw);
  auto P = [&](float lx, float y, float u, float v) {
    FxVtx f;
    f.x = base.x + lx * cs; f.y = base.y + y; f.z = base.z - lx * sn;
    f.u = u; f.v = v; f.r = col.r; f.g = col.g; f.b = col.b; f.a = col.a;
    return f;
  };
  FxVtx a = P(-w, 0, -1, 0), b = P(w, 0, 1, 0), cc = P(w, h, 1, 1), d = P(-w, h, -1, 1);
  out.push_back(a); out.push_back(b); out.push_back(cc);
  out.push_back(a); out.push_back(cc); out.push_back(d);
}

void drawScreenTint(float r, float g, float b, float a) {
  if (a <= 0.001f) return;
  disableWorldAttribs();
  glUseProgram(sTintProg);
  if (sTL.col >= 0) glUniform4f(sTL.col, r, g, b, a);
  glDisable(GL_DEPTH_TEST);
  glEnable(GL_BLEND);
  glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
  glBindBuffer(GL_ARRAY_BUFFER, sQuadVbo);
  glEnableVertexAttribArray(0);
  glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 8, 0);
  glDrawArrays(GL_TRIANGLES, 0, 6);
  glDisableVertexAttribArray(0);
  glDisable(GL_BLEND);
  glEnable(GL_DEPTH_TEST);
}

// ---------------------------------------------------------------- procedural textures
// The pixels are generated on worker threads (cabinet build) while the town is built, then
// uploaded on the GL thread by finishTextures().
struct TexLevel {
  int w, h;
  std::vector<uint8_t> data;  // RGBA8, or 16-bit texels when gQ.tex16
};
struct TexJob {
  std::vector<TexLevel> levels;  // the whole mip chain, made on the worker
  bool opaque = true, mips = false, repeat = false;
};
static TexJob sJobs[TEX_COUNT];
struct Img;
static void queueTex(int slot, Img& im, bool mips, bool repeat);
struct Img {
  int w, h;
  std::vector<uint8_t> px;
  Img(int w_, int h_) : w(w_), h(h_), px(w_ * h_ * 4, 255) {}
  void set(int x, int y, float r, float g, float b, float a = 1) {
    x = ((x % w) + w) % w; y = ((y % h) + h) % h;
    uint8_t* p = &px[(y * w + x) * 4];
    p[0] = (uint8_t)(saturate(r) * 255); p[1] = (uint8_t)(saturate(g) * 255); p[2] = (uint8_t)(saturate(b) * 255); p[3] = (uint8_t)(saturate(a) * 255);
  }
  void rect(int x0, int y0, int x1, int y1, float r, float g, float b, float a = 1) {
    for (int y = y0; y < y1; y++) for (int x = x0; x < x1; x++) set(x, y, r, g, b, a);
  }
};

// RGBA8 -> RGB565 (opaque) or RGBA4444, with an ordered dither to hide the lost bits
static void to16(const uint8_t* rgba, int w, int h, bool opaque, std::vector<uint8_t>& out) {
  static const int bayer[4][4] = {{0, 8, 2, 10}, {12, 4, 14, 6}, {3, 11, 1, 9}, {15, 7, 13, 5}};
  out.resize((size_t)w * h * 2);
  uint16_t* px = (uint16_t*)out.data();
  for (int y = 0; y < h; y++)
    for (int x = 0; x < w; x++) {
      const uint8_t* s = rgba + ((size_t)y * w + x) * 4;
      float d = (bayer[y & 3][x & 3] + 0.5f) / 16.f - 0.5f;
      auto q = [&](int v, int bits) { int m = (1 << bits) - 1; int r = (int)(v / 255.f * m + d + 0.5f); return r < 0 ? 0 : r > m ? m : r; };
      px[(size_t)y * w + x] = opaque ? (uint16_t)(q(s[0], 5) << 11 | q(s[1], 6) << 5 | q(s[2], 5))
                                     : (uint16_t)(q(s[0], 4) << 12 | q(s[1], 4) << 8 | q(s[2], 4) << 4 | q(s[3], 4));
    }
}

// Worker side: box-filtered mip chain, converted to the upload format.
static void queueTex(int slot, Img& im, bool mips, bool repeat) {
  TexJob& j = sJobs[slot];
  j.mips = mips;
  j.repeat = repeat;
  j.opaque = true;
  for (size_t i = 3; i < im.px.size() && j.opaque; i += 4) j.opaque = im.px[i] == 255;
  const bool to16bit = gQ.tex16 && im.w * im.h > 64;
  int w = im.w, h = im.h;
  std::vector<uint8_t> cur = std::move(im.px);
  for (;;) {
    TexLevel lv{w, h, {}};
    if (to16bit) to16(cur.data(), w, h, j.opaque, lv.data);
    else lv.data = cur;
    j.levels.push_back(std::move(lv));
    if (!mips || (w == 1 && h == 1)) break;
    int nw = std::max(1, w / 2), nh = std::max(1, h / 2);
    std::vector<uint8_t> nx((size_t)nw * nh * 4);
    for (int y = 0; y < nh; y++)
      for (int x = 0; x < nw; x++) {
        int x0 = std::min(2 * x, w - 1), x1 = std::min(2 * x + 1, w - 1), y0 = std::min(2 * y, h - 1), y1 = std::min(2 * y + 1, h - 1);
        for (int c = 0; c < 4; c++)
          nx[((size_t)y * nw + x) * 4 + c] = (uint8_t)((cur[((size_t)y0 * w + x0) * 4 + c] + cur[((size_t)y0 * w + x1) * 4 + c] +
                                                        cur[((size_t)y1 * w + x0) * 4 + c] + cur[((size_t)y1 * w + x1) * 4 + c] + 2) / 4);
      }
    cur.swap(nx);
    w = nw;
    h = nh;
  }
}

// Tileable noise: sample fbm on a torus via periodic wrapping of lattice.
static float tileNoise(float x, float y, float period) {
  // blend 4 offset samples for seamless tiling
  float fx = x / period, fy = y / period;
  float a = fbm(x, y), b = fbm(x - period, y), c = fbm(x, y - period), d = fbm(x - period, y - period);
  return lerpf(lerpf(a, b, fx), lerpf(c, d, fx), fy);
}

static void windowCell(Img& im, int cx, int cy, int cw, int ch, Rng& r, bool shop) {
  // wall already white; draw a window
  int mx = shop ? cw / 10 : cw / 4, top = shop ? ch / 5 : ch / 4, bot = shop ? ch / 12 : ch / 5;
  int x0 = cx + mx, x1 = cx + cw - mx, y0 = cy + top, y1 = cy + ch - bot;
  bool lit = r.chance(shop ? 0.92f : 0.62f);
  float warm = r.range(0.0f, 1.0f);
  // frame
  im.rect(x0 - 3, y0 - 3, x1 + 3, y1 + 3, 0.30f, 0.22f, 0.18f, 1);
  for (int y = y0; y < y1; y++)
    for (int x = x0; x < x1; x++) {
      float fy = (float)(y - y0) / (y1 - y0), fx = (float)(x - x0) / (x1 - x0);
      if (lit) {
        float g = 0.75f + 0.25f * (1 - fy);
        float R = 1.0f, G = lerpf(0.72f, 0.86f, warm) * g, B = lerpf(0.35f, 0.6f, warm) * g;
        // curtains
        if (!shop && (fx < 0.18f || fx > 0.82f)) { R *= 0.75f; G *= 0.45f; B *= 0.35f; }
        // shop goods silhouettes
        if (shop && fy > 0.55f && std::fmod(fx * 7.f, 1.f) < 0.75f) { float k = 0.55f; R *= k; G *= k * 0.8f; B *= k * 0.7f; }
        im.set(x, y, R, G, B, 0.0f);  // alpha 0 => emissive, untinted
      } else {
        float refl = 0.12f + 0.25f * saturate(1.2f - fy - fx * 0.5f);
        im.set(x, y, 0.10f + refl * 0.4f, 0.14f + refl * 0.5f, 0.28f + refl * 0.8f, 0.92f);
      }
    }
  // mullions
  int mxm = (x0 + x1) / 2, mym = (y0 + y1) / 2;
  if (!shop) {
    im.rect(mxm - 2, y0, mxm + 2, y1, 0.3f, 0.22f, 0.18f, 1);
    im.rect(x0, mym - 2, x1, mym + 2, 0.3f, 0.22f, 0.18f, 1);
  } else {
    // door on the right third of some shop bays
    im.rect(x0, y0, x1, y0 + 4, 0.3f, 0.22f, 0.18f, 1);
  }
  // snowy sill
  im.rect(x0 - 6, y1 + 3, x1 + 6, y1 + 9, 0.96f, 0.97f, 1.0f, 1);
}

static void buildTexture(int slot) {
  switch (slot) {
  case TEX_WHITE: {  // white
    Img im(4, 4);
    queueTex(TEX_WHITE, im, false, true);
  } break;
  case TEX_SNOW: {  // snow
    Img im(256, 256);
    Rng r(7);
    for (int y = 0; y < 256; y++)
      for (int x = 0; x < 256; x++) {
        float n = tileNoise(x / 32.f, y / 32.f, 8.f);
        float v = 0.82f + 0.18f * n;
        float sp = r.chance(0.006f) ? 0.25f : 0.f;
        im.set(x, y, v * 0.93f + sp, v * 0.96f + sp, v + sp, 1);
      }
    queueTex(TEX_SNOW, im, true, true);
  } break;
  case TEX_ROAD: {  // road: u across full road width (0..1), v along length
    Img im(512, 512);
    for (int y = 0; y < 512; y++)
      for (int x = 0; x < 512; x++) {
        float u = x / 512.f;
        float n = tileNoise(x / 24.f, y / 64.f, 512 / 24.f);  // horizontally tiling is enough
        float base = 0.20f + 0.08f * n;
        // tire tracks: darker wet lanes, slush between
        float lanePos = std::fmod(u * 4.f, 1.f);
        float track = std::exp(-std::pow((lanePos - 0.3f) * 9.f, 2.f)) + std::exp(-std::pow((lanePos - 0.7f) * 9.f, 2.f));
        float slush = saturate((1 - track) * (n - 0.35f) * 2.2f);
        float edge = saturate((0.06f - std::min(u, 1 - u)) * 20.f) * (0.7f + 0.3f * n);  // snow at curbs
        float r = base * 0.95f, g = base, b = base * 1.25f;
        r = lerpf(r, 0.75f, slush * 0.45f + edge); g = lerpf(g, 0.78f, slush * 0.45f + edge); b = lerpf(b, 0.86f, slush * 0.45f + edge);
        r *= 1 - track * 0.25f; g *= 1 - track * 0.25f; b *= 1 - track * 0.2f;
        // lane markings
        bool dash = (y % 128) < 64;
        float dx25 = std::fabs(u - 0.25f), dx75 = std::fabs(u - 0.75f), dx50 = std::fabs(u - 0.5f);
        float mark = 0;
        if ((dx25 < 0.006f || dx75 < 0.006f) && dash) mark = 1;
        if (std::fabs(dx50 - 0.008f) < 0.004f) mark = 1;
        if (mark > 0) {
          float worn = 0.7f + 0.3f * n;
          if (dx50 < 0.02f) { r = 0.95f * worn; g = 0.82f * worn; b = 0.35f * worn; }
          else { r = g = b = 0.9f * worn; }
        }
        im.set(x, y, r, g, b, 1);
      }
    queueTex(TEX_ROAD, im, true, true);
  } break;
  case TEX_SIDEWALK: {  // sidewalk: 1 tile = 2m paving with snow
    Img im(256, 256);
    for (int y = 0; y < 256; y++)
      for (int x = 0; x < 256; x++) {
        float n = tileNoise(x / 20.f, y / 20.f, 256 / 20.f);
        bool grout = (x % 128) < 3 || (y % 128) < 3;
        float v = grout ? 0.35f : 0.55f + 0.1f * n;
        float snow = saturate((n - 0.45f) * 3.f);
        im.set(x, y, lerpf(v * 0.95f, 0.92f, snow), lerpf(v, 0.94f, snow), lerpf(v * 1.1f, 1.0f, snow), 1);
      }
    queueTex(TEX_SIDEWALK, im, true, true);
  } break;
  case TEX_FACADE: {  // facade: 4x4 bays (u: 1 = bay 3m, v: 1 = floor 3.2m). texture covers 4 bays x 4 floors
    Img im(512, 512);
    Rng r(99);
    for (int y = 0; y < 512; y++)
      for (int x = 0; x < 512; x++) {
        float n = 0.92f + 0.08f * valueNoise(x / 6.f, y / 6.f);
        bool line = (y % 128) > 122;  // floor cornice
        im.set(x, y, line ? 0.78f : n, line ? 0.76f : n, line ? 0.74f : n, 1);
      }
    for (int cy = 0; cy < 4; cy++)
      for (int cx = 0; cx < 4; cx++) windowCell(im, cx * 128, cy * 128, 128, 128, r, false);
    queueTex(TEX_FACADE, im, true, true);
  } break;
  case TEX_SHOP: {  // shop: 4 bays across, 1 floor tall (512x128)
    Img im(512, 128);
    Rng r(5);
    for (int y = 0; y < 128; y++)
      for (int x = 0; x < 512; x++) {
        float n = 0.9f + 0.1f * valueNoise(x / 5.f, y / 5.f);
        im.set(x, y, n, n, n, 1);
      }
    for (int cx = 0; cx < 4; cx++) windowCell(im, cx * 128, 0, 128, 128, r, true);
    // sign band
    for (int x = 0; x < 512; x++)
      for (int y = 0; y < 20; y++) im.set(x, y, 0.25f, 0.12f, 0.10f, 1);
    queueTex(TEX_SHOP, im, true, true);
  } break;
  case TEX_HOUSE: {  // house siding with one window per 3m bay (u: 1 = 3m, v: 1 = 3m floor)
    Img im(256, 256);
    Rng r(3);
    for (int y = 0; y < 256; y++)
      for (int x = 0; x < 256; x++) {
        float plank = (y % 16) < 2 ? 0.75f : 0.95f + 0.05f * valueNoise(x / 30.f, (float)(y / 16));
        im.set(x, y, plank, plank, plank, 1);
      }
    for (int cx = 0; cx < 2; cx++)
      for (int cy = 0; cy < 2; cy++) windowCell(im, cx * 128, cy * 128, 128, 128, r, false);
    queueTex(TEX_HOUSE, im, true, true);
  } break;
  case TEX_BRICK: {  // brick: 1 = 1m
    Img im(128, 128);
    for (int y = 0; y < 128; y++)
      for (int x = 0; x < 128; x++) {
        int row = y / 16;
        int xx = x + (row % 2) * 16;
        bool mortar = (y % 16) < 2 || (xx % 32) < 2;
        float n = 0.85f + 0.15f * valueNoise((float)(xx / 32) * 3.1f, (float)row * 1.7f);
        im.set(x, y, mortar ? 0.8f : n, mortar ? 0.78f : n * 0.95f, mortar ? 0.75f : n * 0.92f, 1);
      }
    queueTex(TEX_BRICK, im, true, true);
  } break;
  case TEX_ROOF: {  // snowy roof (shingle lines faintly visible)
    Img im(256, 256);
    for (int y = 0; y < 256; y++)
      for (int x = 0; x < 256; x++) {
        float n = tileNoise(x / 24.f, y / 24.f, 256 / 24.f);
        float sh = (y % 32) < 3 ? 0.88f : 1.f;
        float v = (0.86f + 0.14f * n) * sh;
        im.set(x, y, v * 0.94f, v * 0.97f, v, 1);
      }
    queueTex(TEX_ROOF, im, true, true);
  } break;
  case TEX_RIVER: {  // river: ice-edge noise, crack network, flow streaks, snow patches (all tiling)
    const int N = 256, C = 8;  // C x C jittered crack cells
    Img im(N, N);
    Rng r(31);
    float cx[C][C], cy[C][C];
    for (int j = 0; j < C; j++)
      for (int i = 0; i < C; i++) { cx[j][i] = (i + r.range(0.15f, 0.85f)) * N / C; cy[j][i] = (j + r.range(0.15f, 0.85f)) * N / C; }
    for (int y = 0; y < N; y++)
      for (int x = 0; x < N; x++) {
        float edge = tileNoise(x / 48.f, y / 48.f, N / 48.f) * 0.65f + tileNoise(x / 12.f, y / 12.f, N / 12.f) * 0.35f;
        // distance to the nearest two cell centres (wrapping): cracks where they are equal
        float d1 = 1e9f, d2 = 1e9f;
        int ci = x * C / N, cj = y * C / N;
        for (int dj = -1; dj <= 1; dj++)
          for (int di = -1; di <= 1; di++) {
            int ii = ((ci + di) % C + C) % C, jj = ((cj + dj) % C + C) % C;
            float px = cx[jj][ii] + (ci + di - ii) * (float)N / C - (ci + di < 0 ? 0 : 0);
            float py = cy[jj][ii] + (cj + dj - jj) * (float)N / C;
            float dx = px - x, dy = py - y, d = std::sqrt(dx * dx + dy * dy);
            if (d < d1) { d2 = d1; d1 = d; } else if (d < d2) d2 = d;
          }
        float wob = tileNoise(x / 6.f, y / 6.f, N / 6.f);
        float crack = saturate(1.f - (d2 - d1 + (wob - 0.5f) * 3.f) / 2.2f);
        float streak = tileNoise(x / 5.f, y / 40.f, N / 5.f);  // stretched along v (= downstream)
        float snow = tileNoise(x / 20.f, y / 20.f, N / 20.f);
        im.set(x, y, edge, crack, streak, snow);
      }
    queueTex(TEX_RIVER, im, true, true);
  } break;
  }
}

#ifdef XT_LIBRETRO
static std::vector<std::thread> sTexThreads;
#endif

void startTextures() {
  // slowest first so the workers finish together
  static const int order[] = {TEX_RIVER, TEX_ROAD, TEX_FACADE, TEX_SNOW, TEX_ROOF, TEX_SIDEWALK, TEX_HOUSE, TEX_SHOP, TEX_BRICK, TEX_WHITE};
  static_assert(sizeof order / sizeof order[0] == TEX_COUNT, "every texture in the build order");
#ifdef XT_LIBRETRO
  static std::atomic<int> next{0};
  next = 0;
  for (int t = 0; t < 3; t++)
    sTexThreads.emplace_back([] {
      for (int i; (i = next++) < TEX_COUNT;) buildTexture(order[i]);
    });
#else
  for (int slot : order) buildTexture(slot);
#endif
}

void finishTextures() {
  double t0 = clkSec();
#ifdef XT_LIBRETRO
  for (auto& th : sTexThreads) th.join();
  sTexThreads.clear();
#endif
  double t1 = clkSec();
  for (int t = 0; t < TEX_COUNT; t++) {
    TexJob& j = sJobs[t];
    GLuint id;
    glGenTextures(1, &id);
    glBindTexture(GL_TEXTURE_2D, id);
    bool is16 = !j.levels.empty() && j.levels[0].data.size() == (size_t)j.levels[0].w * j.levels[0].h * 2;
    glPixelStorei(GL_UNPACK_ALIGNMENT, is16 ? 2 : 4);
    for (size_t l = 0; l < j.levels.size(); l++) {
      const TexLevel& lv = j.levels[l];
      if (!is16) glTexImage2D(GL_TEXTURE_2D, (GLint)l, GL_RGBA, lv.w, lv.h, 0, GL_RGBA, GL_UNSIGNED_BYTE, lv.data.data());
      else if (j.opaque) glTexImage2D(GL_TEXTURE_2D, (GLint)l, GL_RGB, lv.w, lv.h, 0, GL_RGB, GL_UNSIGNED_SHORT_5_6_5, lv.data.data());
      else glTexImage2D(GL_TEXTURE_2D, (GLint)l, GL_RGBA, lv.w, lv.h, 0, GL_RGBA, GL_UNSIGNED_SHORT_4_4_4_4, lv.data.data());
    }
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, j.mips ? GL_LINEAR_MIPMAP_LINEAR : GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, j.repeat ? GL_REPEAT : GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, j.repeat ? GL_REPEAT : GL_CLAMP_TO_EDGE);
    sTex[t] = id;
    j.levels.clear();
    j.levels.shrink_to_fit();
  }
  applyQuality();
  printf("[boot] textures: waited %.2f s, uploaded in %.2f s\n", t1 - t0, clkSec() - t1);
}

}  // namespace gfx

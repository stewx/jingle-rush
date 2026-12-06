// Core math + utilities. Header-only, no dependencies.
#pragma once
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>
#include <algorithm>

static const float kPi = 3.14159265358979f;

inline float clampf(float v, float lo, float hi) { return v < lo ? lo : (v > hi ? hi : v); }
inline float saturate(float v) { return clampf(v, 0.f, 1.f); }
inline float lerpf(float a, float b, float t) { return a + (b - a) * t; }
inline float smooth01(float t) { t = saturate(t); return t * t * (3 - 2 * t); }
inline float signf(float v) { return v < 0 ? -1.f : 1.f; }
// Frame-rate independent exponential approach: rate = 1/seconds-ish.
inline float damp(float cur, float target, float rate, float dt) { return lerpf(cur, target, 1.f - std::exp(-rate * dt)); }
inline float wrapAngle(float a) { while (a > kPi) a -= 2 * kPi; while (a < -kPi) a += 2 * kPi; return a; }
inline float dampAngle(float cur, float target, float rate, float dt) { return cur + wrapAngle(target - cur) * (1.f - std::exp(-rate * dt)); }

struct V2 { float x = 0, y = 0; V2() {} V2(float x_, float y_) : x(x_), y(y_) {} };
inline V2 operator+(V2 a, V2 b) { return {a.x + b.x, a.y + b.y}; }
inline V2 operator-(V2 a, V2 b) { return {a.x - b.x, a.y - b.y}; }
inline V2 operator*(V2 a, float s) { return {a.x * s, a.y * s}; }
inline float dot(V2 a, V2 b) { return a.x * b.x + a.y * b.y; }
inline float len(V2 a) { return std::sqrt(dot(a, a)); }

struct V3 {
  float x = 0, y = 0, z = 0;
  V3() {}
  V3(float x_, float y_, float z_) : x(x_), y(y_), z(z_) {}
  V3& operator+=(V3 o) { x += o.x; y += o.y; z += o.z; return *this; }
  V3& operator-=(V3 o) { x -= o.x; y -= o.y; z -= o.z; return *this; }
  V3& operator*=(float s) { x *= s; y *= s; z *= s; return *this; }
};
inline V3 operator+(V3 a, V3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
inline V3 operator-(V3 a, V3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
inline V3 operator-(V3 a) { return {-a.x, -a.y, -a.z}; }
inline V3 operator*(V3 a, float s) { return {a.x * s, a.y * s, a.z * s}; }
inline V3 operator*(float s, V3 a) { return a * s; }
inline V3 mul(V3 a, V3 b) { return {a.x * b.x, a.y * b.y, a.z * b.z}; }
inline float dot(V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline V3 cross(V3 a, V3 b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
inline float len(V3 a) { return std::sqrt(dot(a, a)); }
inline V3 norm(V3 a) { float l = len(a); return l > 1e-6f ? a * (1.f / l) : V3(0, 1, 0); }
inline V3 lerp(V3 a, V3 b, float t) { return a + (b - a) * t; }
inline float lenXZ(V3 a) { return std::sqrt(a.x * a.x + a.z * a.z); }
inline V3 dampV(V3 c, V3 t, float rate, float dt) { return lerp(c, t, 1.f - std::exp(-rate * dt)); }

struct V4 { float x = 0, y = 0, z = 0, w = 0; V4() {} V4(float x_, float y_, float z_, float w_) : x(x_), y(y_), z(z_), w(w_) {} };

// Column-major 4x4 (OpenGL convention). m[col*4+row].
struct M4 {
  float m[16];
  static M4 identity() { M4 r; memset(r.m, 0, sizeof r.m); r.m[0] = r.m[5] = r.m[10] = r.m[15] = 1; return r; }
  static M4 translate(V3 t) { M4 r = identity(); r.m[12] = t.x; r.m[13] = t.y; r.m[14] = t.z; return r; }
  static M4 scale(V3 s) { M4 r = identity(); r.m[0] = s.x; r.m[5] = s.y; r.m[10] = s.z; return r; }
  static M4 rotY(float a) { M4 r = identity(); float c = std::cos(a), s = std::sin(a); r.m[0] = c; r.m[2] = -s; r.m[8] = s; r.m[10] = c; return r; }
  static M4 rotX(float a) { M4 r = identity(); float c = std::cos(a), s = std::sin(a); r.m[5] = c; r.m[6] = s; r.m[9] = -s; r.m[10] = c; return r; }
  static M4 rotZ(float a) { M4 r = identity(); float c = std::cos(a), s = std::sin(a); r.m[0] = c; r.m[1] = s; r.m[4] = -s; r.m[5] = c; return r; }
  static M4 perspective(float fovy, float aspect, float zn, float zf) {
    M4 r; memset(r.m, 0, sizeof r.m);
    float f = 1.f / std::tan(fovy * 0.5f);
    r.m[0] = f / aspect; r.m[5] = f; r.m[10] = (zf + zn) / (zn - zf); r.m[11] = -1; r.m[14] = 2 * zf * zn / (zn - zf);
    return r;
  }
  static M4 ortho(float l, float r_, float b, float t, float n, float f) {
    M4 r = identity();
    r.m[0] = 2 / (r_ - l); r.m[5] = 2 / (t - b); r.m[10] = -2 / (f - n);
    r.m[12] = -(r_ + l) / (r_ - l); r.m[13] = -(t + b) / (t - b); r.m[14] = -(f + n) / (f - n);
    return r;
  }
  static M4 lookAt(V3 eye, V3 at, V3 up) {
    V3 f = norm(at - eye), s = norm(cross(f, up)), u = cross(s, f);
    M4 r = identity();
    r.m[0] = s.x; r.m[4] = s.y; r.m[8] = s.z;
    r.m[1] = u.x; r.m[5] = u.y; r.m[9] = u.z;
    r.m[2] = -f.x; r.m[6] = -f.y; r.m[10] = -f.z;
    r.m[12] = -dot(s, eye); r.m[13] = -dot(u, eye); r.m[14] = dot(f, eye);
    return r;
  }
  V3 point(V3 p) const { return {m[0] * p.x + m[4] * p.y + m[8] * p.z + m[12], m[1] * p.x + m[5] * p.y + m[9] * p.z + m[13], m[2] * p.x + m[6] * p.y + m[10] * p.z + m[14]}; }
  V3 dir(V3 p) const { return {m[0] * p.x + m[4] * p.y + m[8] * p.z, m[1] * p.x + m[5] * p.y + m[9] * p.z, m[2] * p.x + m[6] * p.y + m[10] * p.z}; }
  V4 xform(V4 p) const {
    return {m[0] * p.x + m[4] * p.y + m[8] * p.z + m[12] * p.w, m[1] * p.x + m[5] * p.y + m[9] * p.z + m[13] * p.w,
            m[2] * p.x + m[6] * p.y + m[10] * p.z + m[14] * p.w, m[3] * p.x + m[7] * p.y + m[11] * p.z + m[15] * p.w};
  }
};
inline M4 operator*(const M4& a, const M4& b) {
  M4 r;
  for (int c = 0; c < 4; c++)
    for (int rr = 0; rr < 4; rr++) {
      float s = 0;
      for (int k = 0; k < 4; k++) s += a.m[k * 4 + rr] * b.m[c * 4 + k];
      r.m[c * 4 + rr] = s;
    }
  return r;
}

// Packed sRGB-ish color.
struct C4 {
  uint8_t r = 255, g = 255, b = 255, a = 255;
  C4() {}
  C4(int r_, int g_, int b_, int a_ = 255) : r((uint8_t)r_), g((uint8_t)g_), b((uint8_t)b_), a((uint8_t)a_) {}
  static C4 hex(uint32_t h, int a = 255) { return C4((h >> 16) & 255, (h >> 8) & 255, h & 255, a); }
  C4 withA(int a_) const { C4 c = *this; c.a = (uint8_t)a_; return c; }
  C4 scaled(float s) const { return C4((int)clampf(r * s, 0, 255), (int)clampf(g * s, 0, 255), (int)clampf(b * s, 0, 255), a); }
};
inline C4 mixC(C4 a, C4 b, float t) {
  return C4((int)lerpf(a.r, b.r, t), (int)lerpf(a.g, b.g, t), (int)lerpf(a.b, b.b, t), (int)lerpf(a.a, b.a, t));
}

// Small fast deterministic RNG (xorshift32).
struct Rng {
  uint32_t s;
  explicit Rng(uint32_t seed = 12345) : s(seed ? seed : 1) {}
  uint32_t next() { s ^= s << 13; s ^= s >> 17; s ^= s << 5; return s; }
  float f01() { return (next() >> 8) * (1.f / 16777216.f); }
  float range(float a, float b) { return a + (b - a) * f01(); }
  int irange(int a, int b) { return a + (int)(next() % (uint32_t)(b - a + 1)); }  // inclusive
  bool chance(float p) { return f01() < p; }
  template <class T> const T& pick(const std::vector<T>& v) { return v[next() % v.size()]; }
};

inline float hash1(float x, float y) {
  float h = std::sin(x * 127.1f + y * 311.7f) * 43758.5453f;
  return h - std::floor(h);
}
inline float valueNoise(float x, float y) {
  float ix = std::floor(x), iy = std::floor(y), fx = x - ix, fy = y - iy;
  fx = fx * fx * (3 - 2 * fx); fy = fy * fy * (3 - 2 * fy);
  float a = hash1(ix, iy), b = hash1(ix + 1, iy), c = hash1(ix, iy + 1), d = hash1(ix + 1, iy + 1);
  return lerpf(lerpf(a, b, fx), lerpf(c, d, fx), fy);
}
inline float fbm(float x, float y, int oct = 4) {
  float s = 0, a = 0.5f;
  for (int i = 0; i < oct; i++) { s += valueNoise(x, y) * a; x *= 2.03f; y *= 2.03f; a *= 0.5f; }
  return s;
}

// Pure-CPU procedural texture generator (shared by runtime fallback and tools/bake_textures.cpp).
#pragma once
#include "core.h"

#ifndef XT_TEX_ENUM
#define XT_TEX_ENUM
enum Tex { TEX_WHITE, TEX_SNOW, TEX_ROAD, TEX_SIDEWALK, TEX_FACADE, TEX_SHOP, TEX_HOUSE, TEX_BRICK, TEX_ROOF, TEX_RIVER, TEX_COUNT };
#endif

namespace texgen {

struct TexLevel {
  int w, h;
  std::vector<uint8_t> data;  // RGBA8, or 16-bit texels when tex16
};

struct TexJob {
  std::vector<TexLevel> levels;  // the whole mip chain
  bool opaque = true, mips = false, repeat = false;
};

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
inline void to16(const uint8_t* rgba, int w, int h, bool opaque, std::vector<uint8_t>& out) {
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

// Box-filtered mip chain, converted to the upload format.
inline void queueTex(TexJob& j, Img& im, bool mips, bool repeat, bool tex16) {
  j.levels.clear();
  j.mips = mips;
  j.repeat = repeat;
  j.opaque = true;
  for (size_t i = 3; i < im.px.size() && j.opaque; i += 4) j.opaque = im.px[i] == 255;
  const bool to16bit = tex16 && im.w * im.h > 64;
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
inline float tileNoise(float x, float y, float period) {
  float fx = x / period, fy = y / period;
  float a = fbm(x, y), b = fbm(x - period, y), c = fbm(x, y - period), d = fbm(x - period, y - period);
  return lerpf(lerpf(a, b, fx), lerpf(c, d, fx), fy);
}

inline void windowCell(Img& im, int cx, int cy, int cw, int ch, Rng& r, bool shop) {
  int mx = shop ? cw / 10 : cw / 4, top = shop ? ch / 5 : ch / 4, bot = shop ? ch / 12 : ch / 5;
  int x0 = cx + mx, x1 = cx + cw - mx, y0 = cy + top, y1 = cy + ch - bot;
  bool lit = r.chance(shop ? 0.92f : 0.62f);
  float warm = r.range(0.0f, 1.0f);
  im.rect(x0 - 3, y0 - 3, x1 + 3, y1 + 3, 0.30f, 0.22f, 0.18f, 1);
  for (int y = y0; y < y1; y++)
    for (int x = x0; x < x1; x++) {
      float fy = (float)(y - y0) / (y1 - y0), fx = (float)(x - x0) / (x1 - x0);
      if (lit) {
        float g = 0.75f + 0.25f * (1 - fy);
        float R = 1.0f, G = lerpf(0.72f, 0.86f, warm) * g, B = lerpf(0.35f, 0.6f, warm) * g;
        if (!shop && (fx < 0.18f || fx > 0.82f)) { R *= 0.75f; G *= 0.45f; B *= 0.35f; }
        if (shop && fy > 0.55f && std::fmod(fx * 7.f, 1.f) < 0.75f) { float k = 0.55f; R *= k; G *= k * 0.8f; B *= k * 0.7f; }
        im.set(x, y, R, G, B, 0.0f);  // alpha 0 => emissive, untinted
      } else {
        float refl = 0.12f + 0.25f * saturate(1.2f - fy - fx * 0.5f);
        im.set(x, y, 0.10f + refl * 0.4f, 0.14f + refl * 0.5f, 0.28f + refl * 0.8f, 0.92f);
      }
    }
  int mxm = (x0 + x1) / 2, mym = (y0 + y1) / 2;
  if (!shop) {
    im.rect(mxm - 2, y0, mxm + 2, y1, 0.3f, 0.22f, 0.18f, 1);
    im.rect(x0, mym - 2, x1, mym + 2, 0.3f, 0.22f, 0.18f, 1);
  } else {
    im.rect(x0, y0, x1, y0 + 4, 0.3f, 0.22f, 0.18f, 1);
  }
  im.rect(x0 - 6, y1 + 3, x1 + 6, y1 + 9, 0.96f, 0.97f, 1.0f, 1);
}

inline void buildTexture(int slot, TexJob& out, bool tex16) {
  switch (slot) {
  case TEX_WHITE: {
    Img im(4, 4);
    queueTex(out, im, false, true, tex16);
  } break;
  case TEX_SNOW: {
    Img im(256, 256);
    Rng r(7);
    for (int y = 0; y < 256; y++)
      for (int x = 0; x < 256; x++) {
        float n = tileNoise(x / 32.f, y / 32.f, 8.f);
        float v = 0.82f + 0.18f * n;
        float sp = r.chance(0.006f) ? 0.25f : 0.f;
        im.set(x, y, v * 0.93f + sp, v * 0.96f + sp, v + sp, 1);
      }
    queueTex(out, im, true, true, tex16);
  } break;
  case TEX_ROAD: {
    Img im(512, 512);
    for (int y = 0; y < 512; y++)
      for (int x = 0; x < 512; x++) {
        float u = x / 512.f;
        float n = tileNoise(x / 24.f, y / 64.f, 512 / 24.f);
        float base = 0.20f + 0.08f * n;
        float lanePos = std::fmod(u * 4.f, 1.f);
        float track = std::exp(-std::pow((lanePos - 0.3f) * 9.f, 2.f)) + std::exp(-std::pow((lanePos - 0.7f) * 9.f, 2.f));
        float slush = saturate((1 - track) * (n - 0.35f) * 2.2f);
        float edge = saturate((0.06f - std::min(u, 1 - u)) * 20.f) * (0.7f + 0.3f * n);
        float r = base * 0.95f, g = base, b = base * 1.25f;
        r = lerpf(r, 0.75f, slush * 0.45f + edge); g = lerpf(g, 0.78f, slush * 0.45f + edge); b = lerpf(b, 0.86f, slush * 0.45f + edge);
        r *= 1 - track * 0.25f; g *= 1 - track * 0.25f; b *= 1 - track * 0.2f;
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
    queueTex(out, im, true, true, tex16);
  } break;
  case TEX_SIDEWALK: {
    Img im(256, 256);
    for (int y = 0; y < 256; y++)
      for (int x = 0; x < 256; x++) {
        float n = tileNoise(x / 20.f, y / 20.f, 256 / 20.f);
        bool grout = (x % 128) < 3 || (y % 128) < 3;
        float v = grout ? 0.35f : 0.55f + 0.1f * n;
        float snow = saturate((n - 0.45f) * 3.f);
        im.set(x, y, lerpf(v * 0.95f, 0.92f, snow), lerpf(v, 0.94f, snow), lerpf(v * 1.1f, 1.0f, snow), 1);
      }
    queueTex(out, im, true, true, tex16);
  } break;
  case TEX_FACADE: {
    Img im(512, 512);
    Rng r(99);
    for (int y = 0; y < 512; y++)
      for (int x = 0; x < 512; x++) {
        float n = 0.92f + 0.08f * valueNoise(x / 6.f, y / 6.f);
        bool line = (y % 128) > 122;
        im.set(x, y, line ? 0.78f : n, line ? 0.76f : n, line ? 0.74f : n, 1);
      }
    for (int cy = 0; cy < 4; cy++)
      for (int cx = 0; cx < 4; cx++) windowCell(im, cx * 128, cy * 128, 128, 128, r, false);
    queueTex(out, im, true, true, tex16);
  } break;
  case TEX_SHOP: {
    Img im(512, 128);
    Rng r(5);
    for (int y = 0; y < 128; y++)
      for (int x = 0; x < 512; x++) {
        float n = 0.9f + 0.1f * valueNoise(x / 5.f, y / 5.f);
        im.set(x, y, n, n, n, 1);
      }
    for (int cx = 0; cx < 4; cx++) windowCell(im, cx * 128, 0, 128, 128, r, true);
    for (int x = 0; x < 512; x++)
      for (int y = 0; y < 20; y++) im.set(x, y, 0.25f, 0.12f, 0.10f, 1);
    queueTex(out, im, true, true, tex16);
  } break;
  case TEX_HOUSE: {
    Img im(256, 256);
    Rng r(3);
    for (int y = 0; y < 256; y++)
      for (int x = 0; x < 256; x++) {
        float plank = (y % 16) < 2 ? 0.75f : 0.95f + 0.05f * valueNoise(x / 30.f, (float)(y / 16));
        im.set(x, y, plank, plank, plank, 1);
      }
    for (int cx = 0; cx < 2; cx++)
      for (int cy = 0; cy < 2; cy++) windowCell(im, cx * 128, cy * 128, 128, 128, r, false);
    queueTex(out, im, true, true, tex16);
  } break;
  case TEX_BRICK: {
    Img im(128, 128);
    for (int y = 0; y < 128; y++)
      for (int x = 0; x < 128; x++) {
        int row = y / 16;
        int xx = x + (row % 2) * 16;
        bool mortar = (y % 16) < 2 || (xx % 32) < 2;
        float n = 0.85f + 0.15f * valueNoise((float)(xx / 32) * 3.1f, (float)row * 1.7f);
        im.set(x, y, mortar ? 0.8f : n, mortar ? 0.78f : n * 0.95f, mortar ? 0.75f : n * 0.92f, 1);
      }
    queueTex(out, im, true, true, tex16);
  } break;
  case TEX_ROOF: {
    Img im(256, 256);
    for (int y = 0; y < 256; y++)
      for (int x = 0; x < 256; x++) {
        float n = tileNoise(x / 24.f, y / 24.f, 256 / 24.f);
        float sh = (y % 32) < 3 ? 0.88f : 1.f;
        float v = (0.86f + 0.14f * n) * sh;
        im.set(x, y, v * 0.94f, v * 0.97f, v, 1);
      }
    queueTex(out, im, true, true, tex16);
  } break;
  case TEX_RIVER: {
    const int N = 256, C = 8;
    Img im(N, N);
    Rng r(31);
    float cx[C][C], cy[C][C];
    for (int j = 0; j < C; j++)
      for (int i = 0; i < C; i++) { cx[j][i] = (i + r.range(0.15f, 0.85f)) * N / C; cy[j][i] = (j + r.range(0.15f, 0.85f)) * N / C; }
    for (int y = 0; y < N; y++)
      for (int x = 0; x < N; x++) {
        float edge = tileNoise(x / 48.f, y / 48.f, N / 48.f) * 0.65f + tileNoise(x / 12.f, y / 12.f, N / 12.f) * 0.35f;
        float d1 = 1e9f, d2 = 1e9f;
        int ci = x * C / N, cj = y * C / N;
        for (int dj = -1; dj <= 1; dj++)
          for (int di = -1; di <= 1; di++) {
            int ii = ((ci + di) % C + C) % C, jj = ((cj + dj) % C + C) % C;
            float px = cx[jj][ii] + (ci + di - ii) * (float)N / C;
            float py = cy[jj][ii] + (cj + dj - jj) * (float)N / C;
            float dx = px - x, dy = py - y, d = std::sqrt(dx * dx + dy * dy);
            if (d < d1) { d2 = d1; d1 = d; } else if (d < d2) d2 = d;
          }
        float wob = tileNoise(x / 6.f, y / 6.f, N / 6.f);
        float crack = saturate(1.f - (d2 - d1 + (wob - 0.5f) * 3.f) / 2.2f);
        float streak = tileNoise(x / 5.f, y / 40.f, N / 5.f);
        float snow = tileNoise(x / 20.f, y / 20.f, N / 20.f);
        im.set(x, y, edge, crack, streak, snow);
      }
    queueTex(out, im, true, true, tex16);
  } break;
  }
}

}  // namespace texgen

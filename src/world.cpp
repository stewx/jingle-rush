#include <chrono>
#include <map>
#include "world.h"
#include <algorithm>

using namespace city;

namespace {

// Street names: roads along X (index = z line) and along Z (index = x line)
const char* kXNames[] = {"HOLLY LN", "TINSEL ST", "COCOA AVE", "SNOWFLAKE RD", "CANDY CANE BLVD", "MISTLETOE WAY", "JINGLE ST", "FROSTY LN", "NORTH STAR RD"};
const char* kZNames[] = {"REINDEER RD", "GINGERBREAD AVE", "SUGARPLUM ST", "EVERGREEN WAY", "NUTCRACKER BLVD", "RIVERSIDE DR", "EAST BANK RD", "PINECONE LN", "SLEIGHBELL RD"};

// ---------------------------------------------------------------------------
// THE TOWN MAP. Row 0 is the north edge (z = 0), x grows to the right (east).
//   '+' intersection      '-' '|' road      '=' hump-back bridge     ' ' no road (blocks merge)
//   H homes  D downtown  P town square  G christmas market  C church  W santa's workshop
//   K decorated park  F frozen-pond park  R river  T christmas tree farm
// ---------------------------------------------------------------------------
const char* kTownMap[17] = {
    "+-+-+-+-+-+=+-+-+",
    "|H|H|H|K|H|R|H|T|",
    "+-+-+-+-+-+ +-+-+",
    "|H|K|D|D|H|R|W|H|",
    "+-+-+-+-+-+=+-+-+",
    "|H|D|D|D|D|R|H|H|",
    "+-+-+-+-+-+ +-+-+",
    "|H|C|D|P|D|R|H|H|",
    "+-+-+-+-+-+ +-+-+",
    "|H|D|D|G|D|R|F F|",
    "+-+-+-+-+-+=+   +",
    "|H|H|D|D|H|R|F F|",
    "+-+-+-+-+-+ +-+-+",
    "|H|H|H|K K|R|H|H|",
    "+-+-+-+   + +-+-+",
    "|T|H|H|K K|R|H|T|",
    "+-+-+-+-+-+=+-+-+",
};
const int kRiverCol = 5;
const float kBridgeH = 2.7f;

float bridgeProfile(float u) {  // u in -1..1 across the span; sharp crest => airtime at speed
  const float e = 0.0025f;
  return std::max(0.f, (1.f - std::sqrt(u * u + e)) / (1.f - std::sqrt(e)));
}

const C4 kLightCols[] = {C4(255, 60, 50), C4(60, 255, 90), C4(70, 120, 255), C4(255, 210, 60), C4(255, 240, 220), C4(255, 90, 200)};

}  // namespace

// ---- lightmap painter: RGB = additive warm light, A = ambient occlusion
struct LightPainter {
  int N = 512;
  float ox, oz, size;
  std::vector<float> r, g, b, ao;
  void init(float ox_, float oz_, float size_) {
    ox = ox_; oz = oz_; size = size_;
    r.assign(N * N, 0); g.assign(N * N, 0); b.assign(N * N, 0); ao.assign(N * N, 1);
  }
  void blob(float x, float z, float radius, C4 c, float k) {
    float px = (x - ox) / size * N, pz = (z - oz) / size * N, pr = radius / size * N;
    int x0 = std::max(0, (int)(px - pr)), x1 = std::min(N - 1, (int)(px + pr));
    int z0 = std::max(0, (int)(pz - pr)), z1 = std::min(N - 1, (int)(pz + pr));
    for (int j = z0; j <= z1; j++)
      for (int i = x0; i <= x1; i++) {
        float dx = (i + 0.5f - px) / pr, dz = (j + 0.5f - pz) / pr, d = dx * dx + dz * dz;
        if (d >= 1) continue;
        float f = (1 - d) * (1 - d) * k;
        r[j * N + i] += c.r / 255.f * f; g[j * N + i] += c.g / 255.f * f; b[j * N + i] += c.b / 255.f * f;
      }
  }
  void occluder(float x0, float z0, float x1, float z1, float reach, float strength) {
    int i0 = std::max(0, (int)((x0 - reach - ox) / size * N)), i1 = std::min(N - 1, (int)((x1 + reach - ox) / size * N));
    int j0 = std::max(0, (int)((z0 - reach - oz) / size * N)), j1 = std::min(N - 1, (int)((z1 + reach - oz) / size * N));
    for (int j = j0; j <= j1; j++)
      for (int i = i0; i <= i1; i++) {
        float wx = ox + (i + 0.5f) / N * size, wz = oz + (j + 0.5f) / N * size;
        float dx = std::max(0.f, std::max(x0 - wx, wx - x1)), dz = std::max(0.f, std::max(z0 - wz, wz - z1));
        float d = std::sqrt(dx * dx + dz * dz);
        float a = lerpf(1 - strength, 1, saturate(d / reach));
        ao[j * N + i] = std::min(ao[j * N + i], a);
      }
  }
  std::vector<uint8_t> pixels() {
    std::vector<uint8_t> px(N * N * 4);
    for (int i = 0; i < N * N; i++) {
      // soft tone-map so overlapping lamps don't clip harshly
      auto tm = [](float v) { return (uint8_t)(255.f * (1.f - std::exp(-std::max(v, 0.f) * 1.3f))); };
      px[i * 4] = tm(r[i]); px[i * 4 + 1] = tm(g[i]); px[i * 4 + 2] = tm(b[i]); px[i * 4 + 3] = (uint8_t)(saturate(ao[i]) * 255);
    }
    return px;
  }
  GLuint upload() { return gfx::makeTexture(N, N, pixels().data(), false, false); }
  void write(GLuint tex) {
    std::vector<uint8_t> px = pixels();
    glBindTexture(GL_TEXTURE_2D, tex);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, N, N, GL_RGBA, GL_UNSIGNED_BYTE, px.data());
  }
  // re-upload only the texels a blob at (x,z, radius) touched: a full 512x512 rebuild +
  // upload was a visible hitch on the cabinet every time a street lamp was smashed
  void writeArea(GLuint tex, float x, float z, float radius) {
    float px = (x - ox) / size * N, pz = (z - oz) / size * N, pr = radius / size * N;
    int x0 = std::max(0, (int)(px - pr) - 1), x1 = std::min(N - 1, (int)(px + pr) + 1);
    int z0 = std::max(0, (int)(pz - pr) - 1), z1 = std::min(N - 1, (int)(pz + pr) + 1);
    if (x1 < x0 || z1 < z0) return;
    int w = x1 - x0 + 1, h = z1 - z0 + 1;
    std::vector<uint8_t> out((size_t)w * h * 4);
    auto tm = [](float v) { return (uint8_t)(255.f * (1.f - std::exp(-std::max(v, 0.f) * 1.3f))); };
    for (int j = 0; j < h; j++)
      for (int i = 0; i < w; i++) {
        int s = (z0 + j) * N + x0 + i;
        uint8_t* d = &out[((size_t)j * w + i) * 4];
        d[0] = tm(r[s]); d[1] = tm(g[s]); d[2] = tm(b[s]); d[3] = (uint8_t)(saturate(ao[s]) * 255);
      }
    gfx::updateTextureArea(tex, x0, z0, w, h, out.data(), false);
  }
};

// Bucket point sprites into a 4x4 spatial grid so World::drawGlows can frustum/distance-cull them.
static void packPointChunks(const std::vector<gfx::PointVtx>& in, std::vector<gfx::PointVtx>& out,
                            std::vector<gfx::PointChunk>& chunks) {
  static const int G = 4;
  std::vector<gfx::PointVtx> buckets[G * G];
  float mn = city::minCoord(), inv = G / (city::maxCoord() - mn);
  for (const gfx::PointVtx& p : in) {
    int gx = std::max(0, std::min(G - 1, (int)std::floor((p.x - mn) * inv)));
    int gz = std::max(0, std::min(G - 1, (int)std::floor((p.z - mn) * inv)));
    buckets[gz * G + gx].push_back(p);
  }
  out.clear();
  out.reserve(in.size());
  chunks.clear();
  for (int b = 0; b < G * G; b++) {
    if (buckets[b].empty()) continue;
    gfx::PointChunk c;
    c.first = (int)out.size();
    c.count = (int)buckets[b].size();
    c.bmin = V3(1e9f, 1e9f, 1e9f);
    c.bmax = V3(-1e9f, -1e9f, -1e9f);
    for (const gfx::PointVtx& p : buckets[b]) {
      float r = p.size * 0.5f;
      c.bmin = V3(std::min(c.bmin.x, p.x - r), std::min(c.bmin.y, p.y - r), std::min(c.bmin.z, p.z - r));
      c.bmax = V3(std::max(c.bmax.x, p.x + r), std::max(c.bmax.y, p.y + r), std::max(c.bmax.z, p.z + r));
      out.push_back(p);
    }
    chunks.push_back(c);
  }
}

namespace {

struct Gen {
  World& w;
  Rng r;
  MeshBuilder bs[TEX_COUNT];
  std::vector<gfx::PointVtx> steady, twinkle;
  LightPainter& lm;

  Gen(World& w_, uint32_t seed) : w(w_), r(seed), lm(*w_.lp) {}

  MeshBuilder& B(int t) {
    if (bs[t].full()) gfx::addToModel(w.model, bs[t], t);
    return bs[t];
  }
  void flush() {
    for (int t = 0; t < TEX_COUNT; t++) gfx::addToModel(w.model, bs[t], t);
  }
  void resetXf() { for (auto& b : bs) { b.xf = M4::identity(); b.emi = 0; b.uvs = 1; } }

  void glow(V3 p, float size, C4 c, bool tw) {
    gfx::PointVtx v{p.x, p.y + w.terrain(p.x, p.z), p.z, size, c.r, c.g, c.b, c.a, r.f01()};
    (tw ? twinkle : steady).push_back(v);
  }

  // Horizontal quad with explicit corner UVs (corners: x0z1, x1z1, x1z0, x0z0).
  void topQuad(MeshBuilder& b, float x0, float z0, float x1, float z1, float y, V2 t00, V2 t10, V2 t11, V2 t01) {
    V3 n(0, 1, 0);
    uint16_t a = b.vert({x0, y, z1}, n, t01.x, t01.y), c1 = b.vert({x1, y, z1}, n, t11.x, t11.y);
    uint16_t c2 = b.vert({x1, y, z0}, n, t10.x, t10.y), d = b.vert({x0, y, z0}, n, t00.x, t00.y);
    b.tri(a, c1, c2); b.tri(a, c2, d);
  }
  // Vertical wall from a to c (left->right seen from outside), y0..y1.
  void wall(MeshBuilder& b, V2 a, V2 c, float y0, float y1, float uScale, float vScale, float u0, float vTop) {
    float L = len(c - a);
    b.quad({a.x, y0, a.y}, {c.x, y0, c.y}, {c.x, y1, c.y}, {a.x, y1, a.y}, u0, vTop + (y1 - y0) * vScale, u0 + L * uScale, vTop);
  }

  // ------------------------------------------------------------ roads
  void roads() {
    float hw = kRoadW * 0.5f, y = 0.02f;
    B(TEX_ROAD).col = C4(255, 255, 255);
    for (int j = 0; j <= kBlocks; j++)
      for (int i = 0; i < kBlocks; i++) {
        float xa = line(i) + hw, xb = line(i + 1) - hw, zc = line(j);
        if (w.hRoad[j][i] == '-') {
          topQuad(B(TEX_ROAD), xa, zc - hw, xb, zc + hw, y, {0, xa / 32}, {0, xb / 32}, {1, xb / 32}, {1, xa / 32});
          crosswalks(xa, xb, zc, true);
        } else if (w.hRoad[j][i] == '=') {
          bridge(xa, xb, zc);
        }
        // road along Z at x = line(j), z segment i
        float za = line(i) + hw, zb = line(i + 1) - hw, xc = line(j);
        if (w.vRoad[i][j] != ' ') {
          topQuad(B(TEX_ROAD), xc - hw, za, xc + hw, zb, y, {0, za / 32}, {1, za / 32}, {1, zb / 32}, {0, zb / 32});
          crosswalks(za, zb, xc, false);
        }
      }
    for (int j = 0; j <= kBlocks; j++)
      for (int i = 0; i <= kBlocks; i++) {
        if (!w.node[i][j]) continue;
        float xc = line(i), zc = line(j);
        topQuad(B(TEX_ROAD), xc - hw, zc - hw, xc + hw, zc + hw, y, {0.12f, 0}, {0.12f, 0.5f}, {0.18f, 0.5f}, {0.18f, 0});
      }
    jumpRamps();
    flush();
  }

  // Jump humps on the centre line of some streets (between the lanes, so traffic passes them)
  // and big kickers wherever a street meets the river without a bridge.
  void hump(V3 c, V3 f) {
    const float L = 6.f, W = 2.5f, H = 1.5f;
    float yaw = std::atan2(f.x, f.z);
    ramp(c - f * (L * 0.5f), yaw, L, W, H, false);
    ramp(c + f * (L * 0.5f), yaw + kPi, L, W, H, false);
    MeshBuilder& wb = B(TEX_WHITE);  // glowing lip so it reads at night
    wb.col = C4(255, 200, 40);
    wb.emi = 0.9f;
    V3 side(f.z, 0, -f.x);
    V3 a = c + side * (W * 0.5f), b = c - side * (W * 0.5f);
    V3 mn(std::min(a.x, b.x) - 0.12f, H - 0.02f, std::min(a.z, b.z) - 0.12f), mx(std::max(a.x, b.x) + 0.12f, H + 0.1f, std::max(a.z, b.z) + 0.12f);
    wb.box(mn + V3(0, c.y, 0), mx + V3(0, c.y, 0));
    wb.emi = 0;
    // chevron posts on the approach
    for (int e = -1; e <= 1; e += 2) {
      V3 p = c + f * (e * (L + 1.2f));
      wb.col = C4(220, 30, 35);
      wb.boxC(p + V3(0, 0.35f, 0), V3(0.18f, 0.35f, 0.18f));
      wb.col = C4(245, 245, 245);
      wb.boxC(p + V3(0, 0.78f, 0), V3(0.18f, 0.08f, 0.18f));
      glow(p + V3(0, 0.95f, 0), 1.0f, C4(255, 200, 60), true);
    }
  }

  void jumpRamps() {
    float hw = kRoadW * 0.5f, y = 0.02f;
    for (int j = 0; j <= kBlocks; j++)
      for (int i = 0; i < kBlocks; i++) {
        float xa = line(i) + hw, xb = line(i + 1) - hw;
        if (w.hRoad[j][i] == '-' && r.chance(0.35f)) hump({(xa + xb) * 0.5f + r.range(-8.f, 8.f), y, line(j)}, {1, 0, 0});
        if (w.vRoad[i][j] != ' ' && r.chance(0.35f)) hump({line(j), y, (xa + xb) * 0.5f + r.range(-8.f, 8.f)}, {0, 0, 1});
      }
    // river jumps: streets that end at the river (no bridge) get a kicker over the water
    const float L = 14.f, W = 7.f, H = 4.f, prom = 3.f;
    float rx0 = blockMin(kRiverCol), rx1 = blockMax(kRiverCol);
    for (int j = 0; j <= kBlocks; j++) {
      if (w.hRoad[j][kRiverCol] == '=') continue;
      if (kRiverCol > 0 && w.hRoad[j][kRiverCol - 1] != ' ') ramp({rx0 + prom - L * 0.5f, 0, line(j)}, kPi / 2, L, W, H);
      if (kRiverCol + 1 < kBlocks && w.hRoad[j][kRiverCol + 1] != ' ') ramp({rx1 - prom + L * 0.5f, 0, line(j)}, -kPi / 2, L, W, H);
    }
  }

  void crosswalks(float a, float b, float c, bool alongX) {
    MeshBuilder& wb = B(TEX_WHITE);
    wb.col = C4(215, 220, 235);
    float hw = kRoadW * 0.5f, y = 0.03f;
    for (int e = 0; e < 2; e++) {
      float s0 = e ? b - 3.2f : a + 0.6f;
      for (float s = -hw + 1; s < hw - 0.5f; s += 1.6f) {
        if (alongX) topQuad(wb, s0, c + s, s0 + 2.6f, c + s + 0.7f, y, {0, 0}, {0, 0}, {0, 0}, {0, 0});
        else topQuad(wb, c + s, s0, c + s + 0.7f, s0 + 2.6f, y, {0, 0}, {0, 0}, {0, 0}, {0, 0});
      }
    }
  }

  // Hump-back stone bridge spanning the river along X.
  void bridge(float xa, float xb, float zc) {
    float hw = kRoadW * 0.5f, rw = 0.7f, L = xb - xa;
    w.bridges.push_back({xa, xb, zc, hw + rw, kBridgeH});
    const int N = 28;
    auto H = [&](float x) { return kBridgeH * bridgeProfile(2.f * (x - xa) / L - 1.f); };
    const float wb0 = kWater - 0.3f;
    auto archY = [&](float x) {  // underside: elliptical arch over the water
      float u = std::fabs(2.f * (x - xa) / L - 1.f) / 0.66f;
      if (u >= 1.f) return wb0;
      return wb0 + (kBridgeH - 1.3f - wb0) * std::sqrt(1.f - u * u);
    };
    for (int k = 0; k < N; k++) {
      float x0 = xa + L * k / N, x1 = xa + L * (k + 1) / N, h0 = H(x0), h1 = H(x1);
      MeshBuilder& d = B(TEX_ROAD);
      d.col = C4(255, 255, 255);
      V3 n = norm(V3(-(h1 - h0), x1 - x0, 0));
      uint16_t a = d.vert({x0, h0 + 0.02f, zc + hw}, n, 1, x0 / 32), b = d.vert({x1, h1 + 0.02f, zc + hw}, n, 1, x1 / 32);
      uint16_t c = d.vert({x1, h1 + 0.02f, zc - hw}, n, 0, x1 / 32), e = d.vert({x0, h0 + 0.02f, zc - hw}, n, 0, x0 / 32);
      d.tri(a, b, c); d.tri(a, c, e);
      MeshBuilder& st = B(TEX_BRICK);
      st.col = C4(200, 192, 182); st.uvs = 0.7f;
      float yb0 = archY(x0), yb1 = archY(x1);
      float zo = zc + hw + rw, zi = zc - hw - rw;
      float t0 = h0 + 1.05f, t1 = h1 + 1.05f;
      st.quad({x0, yb0, zo}, {x1, yb1, zo}, {x1, t1, zo}, {x0, t0, zo}, x0 * 0.35f, 1, x1 * 0.35f, 0);
      st.quad({x1, yb1, zi}, {x0, yb0, zi}, {x0, t0, zi}, {x1, t1, zi}, x1 * 0.35f, 1, x0 * 0.35f, 0);
      st.quad({x1, h1, zc + hw}, {x0, h0, zc + hw}, {x0, t0, zc + hw}, {x1, t1, zc + hw}, x1 * 0.35f, 0.4f, x0 * 0.35f, 0);
      st.quad({x0, h0, zc - hw}, {x1, h1, zc - hw}, {x1, t1, zc - hw}, {x0, t0, zc - hw}, x0 * 0.35f, 0.4f, x1 * 0.35f, 0);
      st.quad({x0, yb0, zi}, {x1, yb1, zi}, {x1, yb1, zo}, {x0, yb0, zo}, 0, 0, 1, 1);  // underside
      MeshBuilder& cap = B(TEX_WHITE);
      cap.col = C4(240, 245, 255);
      cap.quad({x0, t0, zo}, {x1, t1, zo}, {x1, t1, zc + hw}, {x0, t0, zc + hw}, 0, 0, 0, 0);
      cap.quad({x0, t0, zc - hw}, {x1, t1, zc - hw}, {x1, t1, zi}, {x0, t0, zi}, 0, 0, 0, 0);
      for (int q = 0; q < 2; q++) {
        float xm = x0 + (x1 - x0) * q * 0.5f, hm = H(xm) + 1.15f;
        glow({xm, hm, zo - rw * 0.5f}, 0.45f, kLightCols[(k * 2 + q) % 6], true);
        glow({xm, hm, zi + rw * 0.5f}, 0.45f, kLightCols[(k * 2 + q + 3) % 6], true);
      }
    }
    // arch outline lights reflected in the water
    for (int k = 0; k <= 24; k++) {
      float x = xa + L * (0.17f + 0.66f * k / 24.f);
      glow({x, archY(x) - 0.1f, zc + hw + rw + 0.05f}, 0.4f, C4(255, 220, 140), true);
      glow({x, archY(x) - 0.1f, zc - hw - rw - 0.05f}, 0.4f, C4(255, 220, 140), true);
    }
    // lanterns on the railings
    for (float u : {-0.55f, 0.55f}) {
      float x = xa + (u + 1.f) * 0.5f * L;
      lamp({x, H(x) + 1.05f, zc + hw + 0.35f}, {0, 0, -1});
      lamp({x, H(x) + 1.05f, zc - hw - 0.35f}, {0, 0, 1});
    }
    w.boxes.push_back({xa, zc + hw, xb, zc + hw + rw, 9});
    w.boxes.push_back({xa, zc - hw - rw, xb, zc - hw, 9});
  }

  // ------------------------------------------------------------ props
  void lamp(V3 p, V3 outDir) {
    Prop pr;
    pr.type = PROP_LAMP; pr.a = p; pr.dir = norm(outDir); pr.bow = r.chance(0.5f);
    w.addProp(pr);
    V3 head = w.lampHead(pr);
    lm.blob(head.x, head.z, 11.f, C4(255, 175, 95), 0.75f);
  }

  void streetItem(int kind, V3 p, V3 face) {
    Prop pr;
    pr.type = PROP_ITEM; pr.kind = kind; pr.a = p; pr.dir = face;
    w.addProp(pr);
  }

  // a few everyday items along one sidewalk: p0 = point on the curb line at t=0, along = street
  // direction, out = towards the road
  void sidewalkItems(V3 mid, V3 along, V3 out) {
    static const int weights[ITEM_COUNT] = {5, 3, 3, 3, 2, 3, 1};
    for (float t : {-20.f, -11.5f, -5.f, 5.f, 11.5f, 20.f}) {
      if (!r.chance(0.32f)) continue;
      int total = 0, k = 0;
      for (int x : weights) total += x;
      int pick = r.irange(0, total - 1);
      while (pick >= weights[k]) pick -= weights[k++];
      float in = k == ITEM_BENCH ? 2.6f : k == ITEM_NEWSBOX ? 2.9f : 1.0f;  // benches/news boxes sit back
      V3 p = mid + along * (t + r.range(-1.5f, 1.5f)) - out * in;
      V3 face = k == ITEM_NEWSBOX ? -out : out;
      if (k == ITEM_HYDRANT) face = along;
      streetItem(k, p, face);
    }
  }

  void candyPole(V3 p, float h) {
    Prop pr;
    pr.type = PROP_CANE; pr.a = p; pr.h = h;
    w.addProp(pr);
  }

  void snowPile(V3 p, float s) {
    MeshBuilder& b = B(TEX_SNOW);
    b.col = C4(255, 255, 255);
    b.uvs = 0.5f;
    b.sphere(p, V3(1.6f * s, 0.55f * s, 0.9f * s), 7, 4);
  }

  void giftPile(V3 c, int n, float spread) {
    const C4 cols[] = {C4(200, 30, 40), C4(30, 150, 60), C4(40, 90, 200), C4(230, 180, 40), C4(160, 50, 170), C4(240, 240, 240)};
    MeshBuilder& b = B(TEX_WHITE);
    for (int i = 0; i < n; i++) {
      V3 p = c + V3(r.range(-spread, spread), 0, r.range(-spread, spread));
      float s = r.range(0.35f, 0.8f);
      b.col = cols[r.next() % 6];
      b.emi = 0.08f;
      b.box(p + V3(-s * 0.5f, 0, -s * 0.5f), p + V3(s * 0.5f, s, s * 0.5f));
      b.col = (b.col.r > 200 && b.col.g > 200) ? C4(200, 30, 40) : C4(255, 215, 80);
      b.emi = 0.2f;
      b.box(p + V3(-s * 0.52f, 0, -0.06f), p + V3(s * 0.52f, s + 0.02f, 0.06f), 63);
      b.box(p + V3(-0.06f, 0, -s * 0.52f), p + V3(0.06f, s + 0.02f, s * 0.52f), 63);
      b.emi = 0;
    }
  }

  void pineTree(V3 p, float h, bool lights, bool breakable = true, int detail = 1) {
    if (breakable) {
      Prop pr;
      pr.type = PROP_TREE; pr.a = p; pr.h = h; pr.bow = lights; pr.seed = r.next();
      w.addProp(pr);
    } else {
      MeshBuilder& b = B(TEX_WHITE);
      b.xf = M4::identity();
      models::xmasTree(b, lights ? &twinkle : nullptr, p, h, r, lights, detail);
    }
    if (lights) lm.blob(p.x, p.z, h * 0.9f, kLightCols[r.next() % 6], 0.35f);
  }

  // ------------------------------------------------------------ block base
  // does block (bx,bz) face a road on side s: 0 = -z (north), 1 = +z (south), 2 = -x (west), 3 = +x (east)
  bool side(int bx, int bz, int s) const {
    switch (s) {
      case 0: return w.hRoad[bz][bx] != ' ';
      case 1: return w.hRoad[bz + 1][bx] != ' ';
      case 2: return w.vRoad[bz][bx] != ' ';
      default: return w.vRoad[bz][bx + 1] != ' ';
    }
  }
  // block footprint, grown into neighbouring blocks where there is no road between them
  Box2 rect(int bx, int bz) const {
    float hw = kRoadW * 0.5f;
    return {blockMin(bx) - (side(bx, bz, 2) ? 0 : hw), blockMin(bz) - (side(bx, bz, 0) ? 0 : hw),
            blockMax(bx) + (side(bx, bz, 3) ? 0 : hw), blockMax(bz) + (side(bx, bz, 1) ? 0 : hw), kCurb};
  }

  void blockBase(int bx, int bz, bool walkOnly) {
    Box2 R = rect(bx, bz);
    float x0 = R.x0, x1 = R.x1, z0 = R.z0, z1 = R.z1, y = kCurb;
    w.raised.push_back(R);
    MeshBuilder& sw = B(TEX_SIDEWALK);
    sw.col = C4(255, 255, 255);
    auto T = [&](float x, float z) { return V2(x / 2.f, z / 2.f); };
    bool sN = side(bx, bz, 0), sS = side(bx, bz, 1), sW = side(bx, bz, 2), sE = side(bx, bz, 3);
    float ix0 = x0 + (sW ? kWalk : 0), ix1 = x1 - (sE ? kWalk : 0), iz0 = z0 + (sN ? kWalk : 0), iz1 = z1 - (sS ? kWalk : 0);
    if (sN) topQuad(sw, x0, z0, x1, iz0, y, T(x0, z0), T(x1, z0), T(x1, iz0), T(x0, iz0));
    if (sS) topQuad(sw, x0, iz1, x1, z1, y, T(x0, iz1), T(x1, iz1), T(x1, z1), T(x0, z1));
    if (sW) topQuad(sw, x0, iz0, ix0, iz1, y, T(x0, iz0), T(ix0, iz0), T(ix0, iz1), T(x0, iz1));
    if (sE) topQuad(sw, ix1, iz0, x1, iz1, y, T(ix1, iz0), T(x1, iz0), T(x1, iz1), T(ix1, iz1));
    MeshBuilder& cb = B(TEX_WHITE);
    cb.col = C4(150, 155, 170);
    cb.box({x0, 0, z0}, {x1, y, z1}, (sE ? 1 : 0) | (sW ? 2 : 0) | (sS ? 16 : 0) | (sN ? 32 : 0));
    if (!walkOnly) {
      MeshBuilder& sn = B(TEX_SNOW);
      sn.col = C4(255, 255, 255);
      auto S = [&](float x, float z) { return V2(x / 8.f, z / 8.f); };
      topQuad(sn, ix0, iz0, ix1, iz1, y + 0.01f, S(ix0, iz0), S(ix1, iz0), S(ix1, iz1), S(ix0, iz1));
    }
  }

  // Lamps along sidewalks that face a road, candy canes at road corners, snow piles at curbs
  void streetFurniture(int bx, int bz, bool lamps = true) {
    float x0 = blockMin(bx), x1 = blockMax(bx), z0 = blockMin(bz), z1 = blockMax(bz), y = kCurb;
    float cx = (x0 + x1) / 2, cz = (z0 + z1) / 2;
    bool sN = side(bx, bz, 0), sS = side(bx, bz, 1), sW = side(bx, bz, 2), sE = side(bx, bz, 3);
    if (lamps)
      for (float t = -16; t <= 16; t += 16) {
        if (sN) lamp({cx + t, y, z0 + 0.9f}, {0, 0, -1});
        if (sS) lamp({cx + t, y, z1 - 0.9f}, {0, 0, 1});
        if (sW) lamp({x0 + 0.9f, y, cz + t}, {-1, 0, 0});
        if (sE) lamp({x1 - 0.9f, y, cz + t}, {1, 0, 0});
      }
    if (sN) sidewalkItems({cx, y, z0}, {1, 0, 0}, {0, 0, -1});
    if (sS) sidewalkItems({cx, y, z1}, {1, 0, 0}, {0, 0, 1});
    if (sW) sidewalkItems({x0, y, cz}, {0, 0, 1}, {-1, 0, 0});
    if (sE) sidewalkItems({x1, y, cz}, {0, 0, 1}, {1, 0, 0});
    if (sN && sW) candyPole({x0 + 1.2f, y, z0 + 1.2f}, 3.f);
    if (sN && sE) candyPole({x1 - 1.2f, y, z0 + 1.2f}, 3.f);
    if (sS && sW) candyPole({x0 + 1.2f, y, z1 - 1.2f}, 3.f);
    if (sS && sE) candyPole({x1 - 1.2f, y, z1 - 1.2f}, 3.f);
    for (float t = -8; t <= 8; t += 16) {
      if (sN && r.chance(0.6f)) snowPile({cx + t, y, z0 + 0.5f}, r.range(0.7f, 1.1f));
      if (sS && r.chance(0.6f)) snowPile({cx + t, y, z1 - 0.5f}, r.range(0.7f, 1.1f));
    }
  }

  // ------------------------------------------------------------ downtown building
  void building(float x0, float z0, float x1, float z1, int floors, C4 wallc, int street, std::vector<Spot>* spots,
                const char* names[4], int bx, int bz) {
    float H = 4.f + floors * 3.2f + 0.4f;
    float uo = r.irange(0, 3) * 0.25f;
    struct F { V2 a, c; bool st; V2 out; const char* name; };
    F faces[4] = {
        {{x1, z0}, {x0, z0}, (street & 1) != 0, {0, -1}, names[0]},
        {{x0, z1}, {x1, z1}, (street & 2) != 0, {0, 1}, names[1]},
        {{x1, z1}, {x1, z0}, (street & 4) != 0, {1, 0}, names[2]},
        {{x0, z0}, {x0, z1}, (street & 8) != 0, {-1, 0}, names[3]},
    };
    C4 awnings[] = {C4(200, 30, 40), C4(30, 120, 60), C4(40, 70, 160), C4(200, 140, 40)};
    C4 aw = awnings[r.next() % 4];
    bool spotDone = false;
    for (F& f : faces) {
      MeshBuilder& g = B(f.st ? TEX_SHOP : TEX_FACADE);
      g.col = f.st ? wallc.scaled(0.8f) : wallc;
      if (f.st) wall(g, f.a, f.c, kCurb, 4.f, 1.f / 12.f, 1.f / 3.85f, uo, 0);
      else wall(g, f.a, f.c, kCurb, 4.f, 1.f / 12.f, 1.f / 12.8f, uo, 0.75f);
      MeshBuilder& u = B(TEX_FACADE);
      u.col = wallc;
      wall(u, f.a, f.c, 4.f, H, 1.f / 12.f, 1.f / 12.8f, uo, -(H - 4.f) / 12.8f);
      if (f.st) {
        // awning: slanted strip with alternating stripes
        MeshBuilder& a = B(TEX_WHITE);
        V2 d = f.c - f.a;
        float L = len(d);
        V2 dn = d * (1.f / L);
        int nb = std::max(1, (int)(L / 1.5f));
        for (int i = 0; i < nb; i++) {
          a.col = (i % 2) ? C4(235, 235, 235) : aw;
          V2 p0 = f.a + dn * (L * i / nb), p1 = f.a + dn * (L * (i + 1) / nb);
          V2 o = f.out * 1.6f;
          a.quad({p0.x + o.x, 3.3f, p0.y + o.y}, {p1.x + o.x, 3.3f, p1.y + o.y}, {p1.x, 3.9f, p1.y}, {p0.x, 3.9f, p0.y}, 0, 0, 0, 0);
          a.quad({p0.x + o.x, 3.0f, p0.y + o.y}, {p1.x + o.x, 3.0f, p1.y + o.y}, {p1.x + o.x, 3.3f, p1.y + o.y}, {p0.x + o.x, 3.3f, p0.y + o.y}, 0, 0, 0, 0);
          // snow on awning
          a.col = C4(240, 245, 255);
          a.quad({p0.x + o.x * 0.95f, 3.34f, p0.y + o.y * 0.95f}, {p1.x + o.x * 0.95f, 3.34f, p1.y + o.y * 0.95f},
                 {p1.x + o.x * 0.5f, 3.62f, p1.y + o.y * 0.5f}, {p0.x + o.x * 0.5f, 3.62f, p0.y + o.y * 0.5f}, 0, 0, 0, 0);
        }
        // warm spill from the shop windows onto the sidewalk/road
        for (float t = 1.5f; t < L; t += 3.f) {
          V2 q = f.a + dn * t + f.out * 2.5f;
          lm.blob(q.x, q.y, 5.5f, C4(255, 190, 110), 0.28f);
        }
        if (spots && !spotDone && r.chance(0.7f)) {
          spotDone = true;
          V2 mid = f.a + dn * (L * 0.5f);
          Spot s;
          s.door = V3(mid.x + f.out.x * 0.3f, 1.2f, mid.y + f.out.y * 0.3f);
          s.pos = V3(mid.x + f.out.x * (kWalk + 3.5f), 0, mid.y + f.out.y * (kWalk + 3.5f));
          s.top = V3(mid.x - f.out.x * 4.f, H + 5.f, mid.y - f.out.y * 4.f);
          s.yaw = std::atan2(f.out.x, f.out.y);
          int num = 100 + (int)(std::fabs(f.out.x) > 0 ? mid.y : mid.x) / 3 * 2;
          s.addr = std::to_string(num) + " " + f.name;
          s.house = false;
          spots->push_back(s);
        }
      }
    }
    // ledge between shop and upper floors, cornice and roof
    MeshBuilder& t = B(TEX_WHITE);
    t.col = wallc.scaled(0.75f);
    t.box({x0 - 0.15f, 3.95f, z0 - 0.15f}, {x1 + 0.15f, 4.2f, z1 + 0.15f}, 1 | 2 | 8 | 16 | 32);
    t.col = C4(240, 245, 255);
    t.box({x0 - 0.15f, 4.2f, z0 - 0.15f}, {x1 + 0.15f, 4.28f, z1 + 0.15f}, 1 | 2 | 4 | 16 | 32);
    t.col = C4(225, 215, 200);
    t.box({x0 - 0.3f, H - 0.5f, z0 - 0.3f}, {x1 + 0.3f, H, z1 + 0.3f}, 1 | 2 | 8 | 16 | 32);
    MeshBuilder& rf = B(TEX_ROOF);
    rf.col = C4(255, 255, 255);
    rf.uvs = 0.12f;
    rf.box({x0 - 0.3f, H, z0 - 0.3f}, {x1 + 0.3f, H + 0.35f, z1 + 0.3f}, 1 | 2 | 4 | 16 | 32);
    // rooftop clutter
    if (r.chance(0.6f)) {
      float cx = lerpf(x0, x1, r.range(0.3f, 0.7f)), cz = lerpf(z0, z1, r.range(0.3f, 0.7f));
      MeshBuilder& k = B(TEX_BRICK);
      k.col = C4(120, 110, 105);
      k.uvs = 1;
      k.box({cx - 1.5f, H, cz - 1.5f}, {cx + 1.5f, H + 2.2f, cz + 1.5f}, 1 | 2 | 16 | 32);
      B(TEX_ROOF).box({cx - 1.6f, H + 2.2f, cz - 1.6f}, {cx + 1.6f, H + 2.45f, cz + 1.6f});
    }
    // roof edge lights on some buildings (classic city-at-Christmas look)
    if (r.chance(0.45f)) {
      C4 c = kLightCols[r.next() % 6];
      bool multi = r.chance(0.5f);
      for (float x = x0; x <= x1; x += 1.0f) {
        glow({x, H + 0.1f, z0 - 0.35f}, 0.5f, multi ? kLightCols[r.next() % 6] : c, true);
        glow({x, H + 0.1f, z1 + 0.35f}, 0.5f, multi ? kLightCols[r.next() % 6] : c, true);
      }
      for (float z = z0; z <= z1; z += 1.0f) {
        glow({x0 - 0.35f, H + 0.1f, z}, 0.5f, multi ? kLightCols[r.next() % 6] : c, true);
        glow({x1 + 0.35f, H + 0.1f, z}, 0.5f, multi ? kLightCols[r.next() % 6] : c, true);
      }
    }
    w.boxes.push_back({x0, z0, x1, z1, H});
    lm.occluder(x0, z0, x1, z1, 4.f, 0.45f);
    (void)bx; (void)bz;
  }

  void downtown(int bx, int bz, std::vector<Spot>& spots) {
    blockBase(bx, bz, true);
    float x0 = blockMin(bx) + kWalk, x1 = blockMax(bx) - kWalk, z0 = blockMin(bz) + kWalk, z1 = blockMax(bz) - kWalk;
    int dc = std::max(std::abs(bx - 3), std::abs(bz - 3));
    int nx = r.chance(0.5f) ? 2 : 3;
    std::vector<float> xs = {x0}, zs = {z0, (z0 + z1) / 2 + r.irange(-2, 2) * 3.f, z1};
    for (int i = 1; i < nx; i++) xs.push_back(x0 + (x1 - x0) * i / nx + r.irange(-1, 1) * 3.f);
    xs.push_back(x1);
    const C4 pal[] = {C4(235, 220, 190), C4(175, 75, 60), C4(120, 140, 180), C4(90, 150, 150), C4(170, 120, 140), C4(215, 185, 145), C4(200, 205, 215)};
    const char* names[4] = {kXNames[bz], kXNames[bz + 1], kZNames[bx + 1], kZNames[bx]};
    for (int iz = 0; iz < 2; iz++)
      for (int ix = 0; ix < (int)xs.size() - 1; ix++) {
        int street = (iz == 0 ? 1 : 2) | (ix == 0 ? 8 : 0) | (ix == (int)xs.size() - 2 ? 4 : 0);
        int floors = r.irange(2, dc <= 1 ? 8 : 5);
        building(xs[ix], zs[iz], xs[ix + 1], zs[iz + 1], floors, pal[r.next() % 7], street, &spots, names, bx, bz);
      }
    streetFurniture(bx, bz);
    float cx = (blockMin(bx) + blockMax(bx)) / 2, cz = (blockMin(bz) + blockMax(bz)) / 2;
    // decorated trees in planters on some corners
    if (r.chance(0.5f)) pineTree({blockMin(bx) + 2.2f, kCurb, cz + 8}, 4.5f, true);
    if (r.chance(0.5f)) pineTree({blockMax(bx) - 2.2f, kCurb, cz - 8}, 4.5f, true);
    for (int k = 0; k < 2; k++)
      if (r.chance(0.5f)) w.pedSpots.push_back({cx + r.range(-20, 20), kCurb, blockMin(bz) + 2.f});
  }

  // ------------------------------------------------------------ houses
  void house(V3 p, float yaw, float wdt, float dep, int storeys, C4 wallc, const std::string& addr, float setback, std::vector<Spot>& spots) {
    M4 M = M4::translate(p) * M4::rotY(yaw);
    float wallH = storeys * 3.f, roofH = r.range(2.5f, 3.6f);
    float hw = wdt / 2;
    for (auto& b : bs) b.xf = M;
    MeshBuilder& wb = B(TEX_HOUSE);
    wb.xf = M; wb.col = wallc; wb.uvs = 1.f / 6.f;
    wb.box({-hw, 0, 0}, {hw, wallH, dep}, 1 | 2 | 16 | 32);
    // gable triangles
    {
      for (int s = 0; s < 2; s++) {
        float x = s ? hw : -hw;
        V3 n(s ? 1.f : -1.f, 0, 0);
        uint16_t a = wb.vert({x, wallH, 0}, n, 0, 0.5f), b = wb.vert({x, wallH, dep}, n, 1, 0.5f), c = wb.vert({x, wallH + roofH, dep / 2}, n, 0.5f, 0.4f);
        if (s) wb.tri(a, c, b); else wb.tri(a, b, c);
      }
    }
    MeshBuilder& fb = B(TEX_BRICK);
    fb.xf = M; fb.col = C4(110, 105, 115); fb.uvs = 1;
    fb.box({-hw - 0.1f, 0, -0.1f}, {hw + 0.1f, 0.45f, dep + 0.1f}, 1 | 2 | 4 | 16 | 32);
    MeshBuilder& rb = B(TEX_ROOF);
    rb.xf = M; rb.col = C4(255, 255, 255); rb.uvs = 0.25f;
    rb.gableRoof({-hw, wallH, 0}, {hw, wallH, dep}, roofH, 0.6f);
    // chimney
    float chx = hw * 0.5f, chz = dep * 0.7f;
    MeshBuilder& ch = B(TEX_BRICK);
    ch.xf = M; ch.col = C4(170, 80, 65); ch.uvs = 1.5f;
    ch.box({chx - 0.5f, wallH + roofH * 0.2f, chz - 0.5f}, {chx + 0.5f, wallH + roofH + 1.1f, chz + 0.5f}, 1 | 2 | 16 | 32);
    MeshBuilder& d = B(TEX_WHITE);
    d.xf = M;
    d.col = C4(240, 245, 255);
    d.box({chx - 0.6f, wallH + roofH + 1.1f, chz - 0.6f}, {chx + 0.6f, wallH + roofH + 1.3f, chz + 0.6f});
    w.chimneys.push_back(M.point({chx, wallH + roofH + 1.4f, chz}));
    // door, wreath, steps, porch light
    const C4 doors[] = {C4(150, 20, 30), C4(20, 90, 50), C4(30, 50, 110), C4(90, 50, 30)};
    float dx = storeys == 1 ? 0.f : r.range(-hw * 0.4f, hw * 0.4f);
    d.col = doors[r.next() % 4];
    d.box({dx - 0.65f, 0.45f, -0.1f}, {dx + 0.65f, 2.6f, 0.02f});
    d.col = C4(255, 200, 120); d.emi = 1;
    d.box({dx - 0.3f, 2.0f, -0.12f}, {dx + 0.3f, 2.35f, -0.1f});
    d.emi = 0;
    d.col = C4(25, 100, 40);
    d.torus({dx, 1.65f, -0.2f}, 0.36f, 0.11f, 10, 5);
    d.col = C4(210, 20, 30);
    d.box({dx - 0.15f, 1.18f, -0.3f}, {dx + 0.15f, 1.38f, -0.18f});
    d.col = C4(180, 185, 195);
    d.box({dx - 1.0f, 0, -1.0f}, {dx + 1.0f, 0.3f, -0.05f});
    d.col = C4(255, 220, 160); d.emi = 1;
    d.boxC({dx + 1.0f, 2.5f, -0.15f}, {0.12f, 0.16f, 0.1f});
    d.emi = 0;
    glow(M.point({dx + 1.0f, 2.5f, -0.25f}), 1.4f, C4(255, 200, 130, 220), false);
    V3 doorW = M.point({dx, 1.2f, -0.3f});
    lm.blob(doorW.x, doorW.z, 6.f, C4(255, 180, 100), 0.45f);
    // path to the sidewalk
    MeshBuilder& pw = B(TEX_SIDEWALK);
    pw.xf = M; pw.col = C4(220, 225, 235); pw.uvs = 0.5f;
    pw.box({dx - 0.8f, 0, -setback}, {dx + 0.8f, 0.04f, -1.0f}, 4);
    // eave lights along the front
    float slope = roofH / (dep / 2);
    bool multi = r.chance(0.7f);
    C4 one = kLightCols[r.next() % 6];
    for (float x = -hw - 0.5f; x <= hw + 0.5f; x += 0.45f)
      glow(M.point({x, wallH - 0.6f * slope - 0.1f, -0.6f}), 0.42f, multi ? kLightCols[r.next() % 6] : one, true);
    for (float t = 0; t <= 1.0f; t += 0.08f) {  // up the gable edges (front view outline)
      glow(M.point({-hw - 0.55f, wallH + roofH * t, dep * 0.5f * t - 0.6f * (1 - t)}), 0.42f, multi ? kLightCols[r.next() % 6] : one, true);
      glow(M.point({hw + 0.55f, wallH + roofH * t, dep * 0.5f * t - 0.6f * (1 - t)}), 0.42f, multi ? kLightCols[r.next() % 6] : one, true);
    }
    // front fence (two breakable segments leaving a gap for the path)
    {
      float fz = -setback + 0.6f, fx0 = -hw - 1.5f, fx1 = hw + 1.5f;
      Prop f1, f2;
      f1.type = f2.type = PROP_FENCE;
      f1.a = M.point({fx0, 0, fz}); f1.b = M.point({dx - 1.2f, 0, fz});
      f2.a = M.point({dx + 1.2f, 0, fz}); f2.b = M.point({fx1, 0, fz});
      w.addProp(f1);
      w.addProp(f2);
    }
    // yard decoration
    for (auto& b : bs) b.xf = M4::identity();
    if (r.chance(0.45f)) {
      w.snowmanSpots.push_back(M.point({-hw + 1.2f, 0, -setback * 0.5f}));
    } else if (r.chance(0.5f)) {
      pineTree(M.point({hw + 0.5f, 0, -setback * 0.45f}), 3.2f, true);
    }
    resetXf();
    // collision + AO
    V3 c0 = M.point({-hw, 0, 0}), c1 = M.point({hw, 0, dep});
    Box2 bx{std::min(c0.x, c1.x), std::min(c0.z, c1.z), std::max(c0.x, c1.x), std::max(c0.z, c1.z), wallH + roofH};
    w.boxes.push_back(bx);
    lm.occluder(bx.x0, bx.z0, bx.x1, bx.z1, 3.f, 0.4f);
    // delivery spot
    Spot s;
    s.door = doorW;
    s.pos = M.point({dx, 0, -setback - kWalk - 4.f});
    s.pos.y = 0;
    s.top = M.point({0, wallH + roofH + 5.f, dep * 0.5f});
    s.yaw = yaw;
    s.addr = addr;
    s.house = true;
    spots.push_back(s);
  }

  void homes(int bx, int bz, std::vector<Spot>& spots) {
    blockBase(bx, bz, false);
    float x0 = blockMin(bx) + kWalk, x1 = blockMax(bx) - kWalk, z0 = blockMin(bz) + kWalk, z1 = blockMax(bz) - kWalk;
    float cx = (x0 + x1) / 2, cz = (z0 + z1) / 2, y = kCurb;
    const C4 pal[] = {C4(245, 230, 200), C4(190, 210, 235), C4(220, 190, 200), C4(200, 225, 200), C4(240, 210, 170), C4(250, 250, 245), C4(180, 120, 110)};
    float setback = 4.f;
    auto H = [&](V3 p, float yaw, const char* street, float along) {
      int num = 2 + 2 * (int)((along + 400) / 7.f) % 98 * 1 + (r.chance(0.5f) ? 1 : 0);
      std::string addr = std::to_string(num) + " " + street;
      house(p, yaw, r.range(8.f, 10.f), r.range(7.f, 8.5f), r.chance(0.55f) ? 2 : 1, pal[r.next() % 7], addr, setback, spots);
    };
    for (int i = -1; i <= 1; i++) {
      H({cx + i * 13.f, y, z0 + setback}, 0, kXNames[bz], cx + i * 13.f);
      H({cx - i * 13.f, y, z1 - setback}, kPi, kXNames[bz + 1], cx - i * 13.f);
    }
    H({x1 - setback, y, cz}, -kPi / 2, kZNames[bx + 1], cz);
    H({x0 + setback, y, cz}, kPi / 2, kZNames[bx], cz);
    // backyard pines
    for (int k = 0; k < 3; k++) pineTree({cx + r.range(-6, 6), y, cz + r.range(-3, 3)}, r.range(4.f, 7.f), false);
    streetFurniture(bx, bz);
    w.snowmanSpots.push_back({blockMin(bx) + 2.f, kCurb, cz + r.range(-15, 15)});
    w.pedSpots.push_back({cx + r.range(-15, 15), kCurb, blockMax(bz) - 2.f});
  }

  // ------------------------------------------------------------ plaza with the giant tree + clock tower
  void plaza(int bx, int bz) {
    blockBase(bx, bz, false);
    float x0 = blockMin(bx), x1 = blockMax(bx), z0 = blockMin(bz), z1 = blockMax(bz), y = kCurb;
    V3 c((x0 + x1) / 2, y, (z0 + z1) / 2);
    // circular paved path
    MeshBuilder& p = B(TEX_SIDEWALK);
    p.col = C4(230, 230, 240);
    int seg = 24;
    for (int i = 0; i < seg; i++) {
      float a0 = 2 * kPi * i / seg, a1 = 2 * kPi * (i + 1) / seg;
      V3 i0 = c + V3(std::cos(a0) * 8, 0.02f, std::sin(a0) * 8), i1 = c + V3(std::cos(a1) * 8, 0.02f, std::sin(a1) * 8);
      V3 o0 = c + V3(std::cos(a0) * 13, 0.02f, std::sin(a0) * 13), o1 = c + V3(std::cos(a1) * 13, 0.02f, std::sin(a1) * 13);
      p.quad(o1, o0, i0, i1, o1.x / 2, o1.z / 2, i0.x / 2, i0.z / 2);
    }
    // giant tree
    MeshBuilder& tb = B(TEX_WHITE);
    models::xmasTree(tb, &twinkle, c, 22.f, r, true);
    // extra-dense light spiral
    for (float t = 0; t < 1; t += 0.004f) {
      float h = 2.f + t * 18.f, rad = (1 - t) * 6.5f + 0.4f, a = t * 60.f;
      glow(c + V3(std::cos(a) * rad, h, std::sin(a) * rad), 0.55f, kLightCols[(int)(t * 250) % 6], true);
    }
    glow(c + V3(0, 23.2f, 0), 5.f, C4(255, 230, 120, 255), false);
    glow(c + V3(0, 23.2f, 0), 14.f, C4(255, 200, 80, 90), false);
    lm.blob(c.x, c.z, 26.f, C4(255, 200, 120), 0.9f);
    lm.blob(c.x, c.z, 12.f, C4(255, 120, 120), 0.4f);
    w.circles.push_back({c.x, c.z, 4.5f});
    giftPile(c + V3(0, 0, -6.5f), 10, 1.8f);
    giftPile(c + V3(5.5f, 0, 3), 8, 1.5f);
    giftPile(c + V3(-5.5f, 0, 3), 8, 1.5f);
    // ring of lamps + small trees
    for (int i = 0; i < 8; i++) {
      float a = 2 * kPi * i / 8 + 0.2f;
      lamp(c + V3(std::cos(a) * 14.f, 0, std::sin(a) * 14.f), V3(-std::cos(a), 0, -std::sin(a)));
    }
    for (int i = 0; i < 4; i++) {
      float a = kPi / 4 + kPi / 2 * i;
      if (i == 1) continue;  // clock tower corner
      pineTree(c + V3(std::cos(a) * 19.f, 0, std::sin(a) * 19.f), 5.5f, true);
    }
    // clock tower in the NW corner
    V3 t(x0 + 6.f, y, z1 - 6.f);
    MeshBuilder& k = B(TEX_BRICK);
    k.col = C4(220, 200, 170); k.uvs = 0.5f;
    k.box(t + V3(-2.5f, 0, -2.5f), t + V3(2.5f, 22, 2.5f), 1 | 2 | 16 | 32);
    k.box(t + V3(-3.f, 22, -3.f), t + V3(3.f, 27, 3.f), 1 | 2 | 8 | 16 | 32);
    MeshBuilder& kw = B(TEX_WHITE);
    kw.col = C4(240, 245, 255);
    kw.box(t + V3(-3.2f, 27, -3.2f), t + V3(3.2f, 27.4f, 3.2f));
    kw.col = C4(70, 130, 110);
    kw.cylinder(t + V3(0, 27.4f, 0), 4.2f, 0.f, 8.f, 4, false);
    kw.col = C4(255, 220, 120); kw.emi = 1;
    kw.sphere(t + V3(0, 35.6f, 0), V3(0.4f, 0.4f, 0.4f), 6, 4);
    // clock faces
    for (int s = 0; s < 4; s++) {
      float a = s * kPi / 2;
      V3 dir(std::sin(a), 0, std::cos(a));
      kw.xf = M4::translate(t + V3(0, 24.5f, 0) + dir * 3.02f) * M4::rotY(a);
      kw.col = C4(255, 245, 210); kw.emi = 1;
      kw.cylinder({0, 0, 0}, 1.6f, 1.6f, 0.05f, 16, true);
      kw.xf = M4::identity();
      glow(t + V3(0, 24.5f, 0) + dir * 3.4f, 4.f, C4(255, 240, 200, 120), false);
    }
    kw.emi = 0;
    kw.xf = M4::identity();
    w.boxes.push_back({t.x - 2.5f, t.z - 2.5f, t.x + 2.5f, t.z + 2.5f, 30});
    lm.occluder(t.x - 2.5f, t.z - 2.5f, t.x + 2.5f, t.z + 2.5f, 3.f, 0.4f);
    // a few candy poles at corners
    streetFurniture(bx, bz, false);
    for (int i = 0; i < 4; i++) w.pedSpots.push_back(c + V3(r.range(-12, 12), 0, r.range(-12, 12)));
  }

  // ------------------------------------------------------------ Santa's workshop
  void workshop(int bx, int bz) {
    blockBase(bx, bz, false);
    float x0 = blockMin(bx) + kWalk, x1 = blockMax(bx) - kWalk, z0 = blockMin(bz) + kWalk, z1 = blockMax(bz) - kWalk, y = kCurb;
    float cx = (x0 + x1) / 2;
    float bx0 = cx - 15, bx1 = cx + 15, bz0 = z0 + 10, bz1 = z1 - 6, wh = 9;
    M4 I = M4::identity();
    MeshBuilder& wb = B(TEX_HOUSE);
    wb.xf = I; wb.col = C4(190, 40, 45); wb.uvs = 1.f / 6.f;
    wb.box({bx0, y, bz0}, {bx1, y + wh, bz1}, 1 | 2 | 16 | 32);
    MeshBuilder& rb = B(TEX_ROOF);
    rb.col = C4(255, 255, 255); rb.uvs = 0.2f;
    rb.gableRoof({bx0, y + wh, bz0}, {bx1, y + wh, bz1}, 7.f, 1.0f);
    // gable triangles
    for (int s = 0; s < 2; s++) {
      float x = s ? bx1 : bx0;
      V3 n(s ? 1.f : -1.f, 0, 0);
      uint16_t a = wb.vert({x, y + wh, bz0}, n, 0, 0.5f), b = wb.vert({x, y + wh, bz1}, n, 1, 0.5f), c = wb.vert({x, y + wh + 7, (bz0 + bz1) / 2}, n, 0.5f, 0.4f);
      if (s) wb.tri(a, c, b); else wb.tri(a, b, c);
    }
    // gold trim + big glowing door facing -z (towards the road)
    MeshBuilder& d = B(TEX_WHITE);
    d.col = C4(230, 180, 60); d.emi = 0.15f;
    d.box({bx0 - 0.2f, y + wh - 0.4f, bz0 - 0.2f}, {bx1 + 0.2f, y + wh, bz1 + 0.2f}, 1 | 2 | 16 | 32 | 8);
    d.box({cx - 5.4f, y, bz0 - 0.3f}, {cx + 5.4f, y + 7.4f, bz0});
    d.col = C4(255, 205, 120); d.emi = 1;
    d.box({cx - 4.8f, y, bz0 - 0.35f}, {cx + 4.8f, y + 6.8f, bz0 - 0.3f}, 32);
    d.emi = 0;
    glow({cx, y + 3.5f, bz0 - 1}, 12.f, C4(255, 190, 100, 90), false);
    lm.blob(cx, bz0 - 4, 16.f, C4(255, 190, 110), 1.0f);
    // sign board
    d.col = C4(30, 110, 50); d.emi = 0.1f;
    d.box({cx - 7, y + wh + 0.6f, bz0 - 1.0f}, {cx + 7, y + wh + 3.0f, bz0 - 0.6f});
    d.emi = 0;
    for (float x = cx - 6.8f; x <= cx + 6.8f; x += 0.7f) {
      glow({x, y + wh + 3.1f, bz0 - 1.1f}, 0.55f, C4(255, 220, 90), true);
      glow({x, y + wh + 0.5f, bz0 - 1.1f}, 0.55f, C4(255, 220, 90), true);
    }
    // candy cane pillars
    for (float px : {cx - 7.f, cx + 7.f, bx0 + 1.f, bx1 - 1.f}) candyPole({px, y, bz0 - 1.5f}, 6.f);
    // eave lights everywhere
    for (float x = bx0 - 1; x <= bx1 + 1; x += 0.6f) {
      glow({x, y + wh - 0.9f, bz0 - 1.1f}, 0.5f, kLightCols[r.next() % 6], true);
      glow({x, y + wh - 0.9f, bz1 + 1.1f}, 0.5f, kLightCols[r.next() % 6], true);
    }
    // chimney
    MeshBuilder& ch = B(TEX_BRICK);
    ch.col = C4(160, 80, 70); ch.uvs = 1;
    ch.box({bx1 - 6, y + wh + 2, bz1 - 6}, {bx1 - 4, y + wh + 10, bz1 - 4}, 1 | 2 | 16 | 32);
    w.chimneys.push_back({bx1 - 5, y + wh + 10.3f, bz1 - 5});
    giftPile({cx - 9, y, bz0 - 3}, 14, 2.0f);
    giftPile({cx + 9, y, bz0 - 3}, 14, 2.0f);
    w.boxes.push_back({bx0, bz0, bx1, bz1, wh + 7});
    lm.occluder(bx0, bz0, bx1, bz1, 4.f, 0.4f);
    for (float px : {x0 + 3.f, x1 - 3.f}) pineTree({px, y, bz0 - 2}, 6.f, true);
    for (int i = 0; i < 4; i++) w.pedSpots.push_back({cx + r.range(-12, 12), y, bz0 - r.range(2, 5)});
    streetFurniture(bx, bz);
    // the reload spot: on the road in front of the door
    Spot s;
    s.door = V3(cx, y + 1.2f, bz0 - 0.5f);
    s.pos = V3(cx, 0, blockMin(bz) - 4.f);
    s.top = V3(cx, y + wh + 13, (bz0 + bz1) / 2);
    s.yaw = kPi;
    s.addr = "SANTA'S WORKSHOP";
    s.house = false;
    w.workshop = s;
    w.startPos = V3(cx - 30, 0, line(bz) - 4.f);
    w.startYaw = kPi / 2;  // facing +x
  }

  // ------------------------------------------------------------ shared park bits
  void ramp(V3 c, float yaw, float L, float W, float H, bool lights = true) {
    Ramp rp{c, yaw, L, W, H};
    w.ramps.push_back(rp);
    M4 M = M4::translate(c) * M4::rotY(yaw);
    MeshBuilder& sb = B(TEX_SNOW);
    sb.xf = M; sb.col = C4(255, 255, 255); sb.uvs = 0.25f;
    sb.quad({W / 2, 0, -L / 2}, {-W / 2, 0, -L / 2}, {-W / 2, H, L / 2}, {W / 2, H, L / 2}, 0, 0, 2, 3);
    MeshBuilder& wb = B(TEX_WHITE);
    wb.xf = M; wb.col = C4(120, 80, 50);
    {
      V3 nl(-1, 0, 0), nr(1, 0, 0);
      uint16_t a = wb.vert({-W / 2, 0, -L / 2}, nl, 0, 0), b = wb.vert({-W / 2, 0, L / 2}, nl, 0, 0), c2 = wb.vert({-W / 2, H, L / 2}, nl, 0, 0);
      wb.tri(a, b, c2);
      a = wb.vert({W / 2, 0, L / 2}, nr, 0, 0); b = wb.vert({W / 2, 0, -L / 2}, nr, 0, 0); c2 = wb.vert({W / 2, H, L / 2}, nr, 0, 0);
      wb.tri(a, b, c2);
    }
    wb.quad({-W / 2, 0, L / 2}, {W / 2, 0, L / 2}, {W / 2, H, L / 2}, {-W / 2, H, L / 2}, 0, 0, 0, 0);
    wb.col = C4(255, 200, 40); wb.emi = 0.8f;
    for (int i = 0; i < (lights ? 2 : 0); i++) {
      float zz = -L / 2 + 0.6f, xx = (i ? 1 : -1) * (W / 2 - 0.3f);
      wb.boxC({xx, 0.4f, zz}, {0.15f, 0.4f, 0.15f});
      glow(M.point({xx, 0.9f, zz}), 1.2f, C4(255, 200, 60), false);
      glow(M.point({xx, H + 0.4f, L / 2}), 1.2f, C4(255, 80, 60), true);
    }
    wb.emi = 0;
    sb.xf = M4::identity(); wb.xf = M4::identity();
  }

  // Tunnel of light arches along a straight path a -> b
  void lightTunnel(V3 a, V3 b, float radius, int scheme) {
    V3 d = b - a;
    float L = lenXZ(d);
    V3 f = d * (1.f / L), sd(f.z, 0, -f.x);
    int n = 0;
    for (float t = 0; t <= L; t += 3.f, n++) {
      V3 c = a + f * t;
      for (int k = 0; k <= 16; k++) {
        float ang = kPi * k / 16.f;
        V3 p = c + sd * (std::cos(ang) * radius) + V3(0, std::sin(ang) * radius * 1.15f, 0);
        C4 col = scheme == 0 ? ((n % 2) ? C4(255, 230, 140) : C4(140, 200, 255)) : kLightCols[(k + n) % 6];
        glow(p, 0.5f, col, true);
      }
    }
    lm.blob((a.x + b.x) / 2, (a.z + b.z) / 2, L * 0.6f, scheme == 0 ? C4(200, 210, 255) : C4(255, 160, 200), 0.3f);
  }

  void bench(V3 p, float yaw) {
    MeshBuilder& b = B(TEX_WHITE);
    b.xf = M4::translate(p) * M4::rotY(yaw);
    b.col = C4(110, 70, 40);
    b.box({-1.0f, 0.45f, -0.25f}, {1.0f, 0.55f, 0.25f});
    b.box({-1.0f, 0.55f, 0.2f}, {1.0f, 1.0f, 0.28f});
    b.col = C4(30, 30, 35);
    b.box({-0.9f, 0, -0.2f}, {-0.8f, 0.45f, 0.2f});
    b.box({0.8f, 0, -0.2f}, {0.9f, 0.45f, 0.2f});
    b.col = C4(240, 245, 255);
    b.box({-1.0f, 0.55f, -0.25f}, {1.0f, 0.62f, 0.15f}, 4);
    b.xf = M4::identity();
  }

  // Giant glowing ornament ball
  void ornament(V3 p, float rad, C4 c) {
    MeshBuilder& b = B(TEX_WHITE);
    b.col = c; b.emi = 0.45f;
    b.sphere(p + V3(0, rad, 0), {rad, rad, rad}, 12, 8);
    b.col = C4(230, 190, 80); b.emi = 0.3f;
    b.cylinder(p + V3(0, rad * 1.95f, 0), rad * 0.22f, rad * 0.22f, rad * 0.25f, 8, true);
    b.emi = 0;
    glow(p + V3(0, rad, 0), rad * 3.f, c.withA(110), false);
    lm.blob(p.x, p.z, rad * 4.f, c, 0.3f);
  }

  void pathCross(Box2 R, float y) {
    MeshBuilder& p = B(TEX_SIDEWALK);
    p.col = C4(225, 230, 240);
    float cx = (R.x0 + R.x1) / 2, cz = (R.z0 + R.z1) / 2;
    auto T = [&](float x, float z) { return V2(x / 2.f, z / 2.f); };
    topQuad(p, R.x0, cz - 3, R.x1, cz + 3, y + 0.02f, T(R.x0, cz - 3), T(R.x1, cz - 3), T(R.x1, cz + 3), T(R.x0, cz + 3));
    topQuad(p, cx - 3, R.z0, cx + 3, R.z1, y + 0.025f, T(cx - 3, R.z0), T(cx + 3, R.z0), T(cx + 3, R.z1), T(cx - 3, R.z1));
  }

  // ------------------------------------------------------------ decorated public park
  void park(int bx, int bz) {
    blockBase(bx, bz, false);
    Box2 R = rect(bx, bz);
    w.green.push_back(R);
    float y = kCurb, cx = (R.x0 + R.x1) / 2, cz = (R.z0 + R.z1) / 2;
    pathCross(R, y);
    bool alt = (bx + bz) % 2;
    if (alt) {
      lightTunnel({R.x0 + 4, y, cz}, {cx - 6, y, cz}, 3.6f, 0);
      ramp({cx, y, cz + 11}, 0, 12, 6, 2.4f);
    } else {
      lightTunnel({cx, y, R.z0 + 4}, {cx, y, cz - 6}, 3.6f, 1);
      ramp({cx + 11, y, cz}, kPi / 2, 12, 6, 2.4f);
    }
    // centrepiece: a tall tree ringed by giant ornaments
    pineTree({cx, y, cz}, 9.f, true, false);
    w.circles.push_back({cx, cz, 1.2f});
    const C4 orn[] = {C4(230, 30, 50), C4(40, 120, 255), C4(255, 200, 40), C4(150, 60, 220)};
    for (int k = 0; k < 4; k++) {
      float a = kPi / 4 + k * kPi / 2;
      V3 p(cx + std::cos(a) * 6.5f, y, cz + std::sin(a) * 6.5f);
      ornament(p, 1.0f, orn[k]);
      w.circles.push_back({p.x, p.z, 1.0f});
    }
    for (int qx = -1; qx <= 1; qx += 2)
      for (int qz = -1; qz <= 1; qz += 2) {
        for (int k = 0; k < 4; k++) {
          float px = cx + qx * r.range(8, (R.x1 - R.x0) / 2 - 5), pz = cz + qz * r.range(8, (R.z1 - R.z0) / 2 - 5);
          pineTree({px, y, pz}, r.range(3.5f, 7.f), r.chance(0.6f));
        }
        bench({cx + qx * 6.f, y, cz + qz * 4.4f}, qz > 0 ? kPi : 0);
        w.snowmanSpots.push_back({cx + qx * r.range(10, 17), y, cz + qz * r.range(10, 17)});
      }
    for (int k = 0; k < 3; k++) w.pedSpots.push_back({cx + r.range(-15, 15), y, cz + r.range(-2, 2)});
    for (float t : {-15.f, 15.f}) {
      lamp({cx + t, y, cz - 3.8f}, {0, 0, 1});
      lamp({cx + 3.8f, y, cz + t}, {-1, 0, 0});
    }
    streetFurniture(bx, bz, false);
  }

  // ------------------------------------------------------------ frozen pond park (2x2 blocks sharing one pond)
  bool pondBuilt = false;
  void pondPark(int bx, int bz) {
    blockBase(bx, bz, false);
    Box2 R = rect(bx, bz);
    w.green.push_back(R);
    float y = kCurb;
    V3 pc(line(7), y, line(5));
    const float pr = 17.f;
    if (!pondBuilt) {
      pondBuilt = true;
      w.ice.push_back({pc.x, pc.z, pr});
      MeshBuilder& ice = B(TEX_SNOW);
      ice.col = C4(150, 195, 255);
      ice.emi = 0.15f;
      int seg = 40;
      V3 n(0, 1, 0);
      for (int k = 0; k < seg; k++) {
        float a0 = 2 * kPi * k / seg, a1 = 2 * kPi * (k + 1) / seg;
        V3 p0 = pc + V3(std::cos(a0) * pr, 0.03f, std::sin(a0) * pr), p1 = pc + V3(std::cos(a1) * pr, 0.03f, std::sin(a1) * pr);
        uint16_t c = ice.vert(pc + V3(0, 0.03f, 0), n, pc.x * 0.05f, pc.z * 0.05f);
        uint16_t i0 = ice.vert(p1, n, p1.x * 0.05f, p1.z * 0.05f), i1 = ice.vert(p0, n, p0.x * 0.05f, p0.z * 0.05f);
        ice.tri(c, i0, i1);
      }
      ice.emi = 0;
      MeshBuilder& tr = B(TEX_WHITE);  // skate trails
      tr.col = C4(225, 240, 255);
      for (float rr : {6.f, 10.5f, 14.f}) {
        int sg = 48;
        for (int k = 0; k < sg; k++) {
          if (r.chance(0.25f)) continue;
          float a0 = 2 * kPi * k / sg, a1 = 2 * kPi * (k + 1) / sg;
          V3 o0 = pc + V3(std::cos(a0) * rr, 0.045f, std::sin(a0) * rr), o1 = pc + V3(std::cos(a1) * rr, 0.045f, std::sin(a1) * rr);
          V3 i0 = pc + V3(std::cos(a0) * (rr - 0.12f), 0.045f, std::sin(a0) * (rr - 0.12f)), i1 = pc + V3(std::cos(a1) * (rr - 0.12f), 0.045f, std::sin(a1) * (rr - 0.12f));
          tr.quad(o1, o0, i0, i1, 0, 0, 0, 0);
        }
      }
      for (int k = 0; k < 36; k++) {  // snowbank rim, gaps where the paths reach the ice
        float a = 2 * kPi * k / 36;
        if (std::fabs(std::sin(a * 2)) < 0.3f) continue;
        snowPile(pc + V3(std::cos(a) * (pr + 1.2f), 0, std::sin(a) * (pr + 1.2f)), 0.8f);
      }
      for (int k = 0; k < 12; k++) {
        float a = 2 * kPi * k / 12 + 0.26f;
        lamp(pc + V3(std::cos(a) * (pr + 3.f), 0, std::sin(a) * (pr + 3.f)), V3(-std::cos(a), 0, -std::sin(a)));
      }
      for (int k = 0; k < 180; k++) {  // festoon lights around the rink
        float a = 2 * kPi * k / 180;
        float sag = 0.7f * std::fabs(std::sin(a * 6));
        glow(pc + V3(std::cos(a) * (pr + 3.f), 5.2f - sag, std::sin(a) * (pr + 3.f)), 0.45f, kLightCols[k % 6], true);
      }
      lm.blob(pc.x, pc.z, pr * 1.6f, C4(180, 200, 255), 0.45f);
      pineTree(pc + V3(0, 0.03f, 0), 12.f, true, false);  // giant tree on the ice
      w.circles.push_back({pc.x, pc.z, 1.6f});
      for (int k = 0; k < 7; k++) w.skaterSpots.push_back(V3(pc.x, r.range(5.f, 14.5f), pc.z));
    }
    V3 bc((R.x0 + R.x1) / 2, y, (R.z0 + R.z1) / 2);
    V3 away = norm(V3(bc.x - pc.x, 0, bc.z - pc.z));
    V3 gz = bc + away * 6.f;
    if (bx == 6 && bz == 4) {  // bandstand
      MeshBuilder& g = B(TEX_WHITE);
      g.col = C4(240, 240, 245);
      g.cylinder(gz, 4.2f, 4.2f, 0.5f, 8, true);
      for (int k = 0; k < 8; k++) {
        float a = 2 * kPi * k / 8;
        g.cylinder(gz + V3(std::cos(a) * 3.8f, 0.5f, std::sin(a) * 3.8f), 0.15f, 0.15f, 3.2f, 6, false);
      }
      g.col = C4(40, 120, 70);
      g.cylinder(gz + V3(0, 3.7f, 0), 4.8f, 0.3f, 2.6f, 8, true);
      g.col = C4(240, 245, 255);
      g.cylinder(gz + V3(0, 3.7f, 0), 4.9f, 2.f, 0.35f, 8, false);
      for (int k = 0; k < 64; k++) {
        float a = 2 * kPi * k / 64;
        glow(gz + V3(std::cos(a) * 4.8f, 3.65f, std::sin(a) * 4.8f), 0.45f, C4(255, 220, 120), true);
      }
      lm.blob(gz.x, gz.z, 9.f, C4(255, 210, 140), 0.6f);
      w.circles.push_back({gz.x, gz.z, 4.3f});
      for (int k = 0; k < 3; k++) w.pedSpots.push_back(gz + V3(r.range(-2, 2), 0.5f, r.range(-2, 2)));
    } else {
      const C4 orn[] = {C4(230, 30, 50), C4(40, 120, 255), C4(255, 200, 40), C4(150, 60, 220)};
      ornament(gz, 1.3f, orn[(bx + bz) % 4]);
      w.circles.push_back({gz.x, gz.z, 1.3f});
    }
    for (int k = 0; k < 12; k++) {
      V3 p(r.range(R.x0 + 4, R.x1 - 4), y, r.range(R.z0 + 4, R.z1 - 4));
      if (lenXZ(p - pc) < pr + 6 || lenXZ(p - gz) < 7) continue;
      pineTree(p, r.range(3.5f, 7.5f), r.chance(0.6f));
    }
    for (int k = 0; k < 2; k++) {
      float a = std::atan2(bc.z - pc.z, bc.x - pc.x) + (k ? 0.3f : -0.3f);
      V3 p = pc + V3(std::cos(a) * (pr + 5.5f), 0, std::sin(a) * (pr + 5.5f));
      bench(p, std::atan2(p.x - pc.x, p.z - pc.z) + kPi);
    }
    w.snowmanSpots.push_back(bc + away * 15.f);
    streetFurniture(bx, bz, false);
  }

  // ------------------------------------------------------------ christmas market
  void market(int bx, int bz) {
    blockBase(bx, bz, false);
    Box2 R = rect(bx, bz);
    float y = kCurb, cx = (R.x0 + R.x1) / 2, cz = (R.z0 + R.z1) / 2;
    MeshBuilder& p = B(TEX_SIDEWALK);  // cobbled lane through the middle (driveable!)
    p.col = C4(200, 190, 185);
    auto T = [&](float x, float z) { return V2(x / 1.5f, z / 1.5f); };
    topQuad(p, R.x0 + kWalk, cz - 5, R.x1 - kWalk, cz + 5, y + 0.02f, T(R.x0, cz - 5), T(R.x1, cz - 5), T(R.x1, cz + 5), T(R.x0, cz + 5));
    const C4 roofs[] = {C4(200, 30, 40), C4(30, 120, 60), C4(220, 220, 225), C4(40, 70, 160)};
    for (int row = 0; row < 2; row++) {
      float zf = row ? cz + 6.2f : cz - 6.2f;
      float dir = row ? 1.f : -1.f;
      float zz0 = std::min(zf, zf + dir * 3.f), zz1 = std::max(zf, zf + dir * 3.f);
      for (int k = 0; k < 6; k++) {
        float x = R.x0 + kWalk + 3.2f + k * 6.5f;
        MeshBuilder& b = B(TEX_WHITE);
        b.col = C4(125, 80, 50);
        b.box({x - 2.5f, y, zz0}, {x + 2.5f, y + 2.5f, zz1});
        b.col = C4(255, 205, 130); b.emi = 1;  // glowing counter facing the lane
        if (row) b.box({x - 2.2f, y + 1.0f, zz0 - 0.05f}, {x + 2.2f, y + 2.1f, zz0});
        else b.box({x - 2.2f, y + 1.0f, zz1}, {x + 2.2f, y + 2.1f, zz1 + 0.05f});
        b.emi = 0;
        MeshBuilder& rf = B(TEX_ROOF);
        rf.col = roofs[(k + row) % 4];
        rf.uvs = 0.5f;
        rf.xf = M4::translate({x, 0, (zz0 + zz1) / 2}) * M4::rotY(kPi / 2);
        rf.gableRoof({-1.6f, y + 2.5f, -2.6f}, {1.6f, y + 2.5f, 2.6f}, 1.3f, 0.5f);
        rf.xf = M4::identity();
        float zface = row ? zz0 : zz1;
        for (float gx = x - 2.4f; gx <= x + 2.4f; gx += 0.6f) glow({gx, y + 2.45f, zface - dir * 0.6f}, 0.42f, C4(255, 220, 140), true);
        w.boxes.push_back({x - 2.5f, zz0, x + 2.5f, zz1, y + 3.8f});
        lm.blob(x, zface - dir * 3.f, 5.f, C4(255, 200, 120), 0.45f);
        if (r.chance(0.5f)) giftPile({x, y, zface - dir * 1.0f}, 3, 0.8f);
      }
    }
    for (int k = 0; k < 6; k++) {  // zig-zag string lights over the lane
      float x0 = R.x0 + kWalk + 3.2f + k * 6.5f, x1 = x0 + 6.5f;
      for (int q = 0; q <= 12; q++) {
        float t = q / 12.f;
        float x = lerpf(x0, x1, t), z = lerpf(cz - 6.2f, cz + 6.2f, (k % 2) ? t : 1 - t);
        glow({x, y + 4.6f - std::sin(t * kPi) * 0.6f, z}, 0.45f, kLightCols[q % 6], true);
      }
    }
    lm.blob(cx, cz, 22.f, C4(255, 190, 120), 0.35f);
    for (int k = 0; k < 6; k++) w.pedSpots.push_back({cx + r.range(-18, 18), y, cz + r.range(-3, 3)});
    streetFurniture(bx, bz);
  }

  // ------------------------------------------------------------ church with steeple
  void church(int bx, int bz, std::vector<Spot>& spots) {
    blockBase(bx, bz, false);
    float x0 = blockMin(bx) + kWalk, x1 = blockMax(bx) - kWalk, z0 = blockMin(bz) + kWalk, z1 = blockMax(bz) - kWalk, y = kCurb;
    float cx = (x0 + x1) / 2;
    float bx0 = cx - 9, bx1 = cx + 15, bz0 = z0 + 9, bz1 = bz0 + 15, wh = 9.f;
    MeshBuilder& st = B(TEX_BRICK);
    st.col = C4(195, 188, 178); st.uvs = 0.5f;
    st.box({bx0, y, bz0}, {bx1, y + wh, bz1}, 1 | 2 | 16 | 32);
    MeshBuilder& rf = B(TEX_ROOF);
    rf.col = C4(255, 255, 255); rf.uvs = 0.2f;
    rf.gableRoof({bx0, y + wh, bz0}, {bx1, y + wh, bz1}, 6.5f, 0.6f);
    for (int s = 0; s < 2; s++) {
      float x = s ? bx1 : bx0;
      V3 n(s ? 1.f : -1.f, 0, 0);
      uint16_t a = st.vert({x, y + wh, bz0}, n, 0, 0), b = st.vert({x, y + wh, bz1}, n, 7, 0), c = st.vert({x, y + wh + 6.5f, (bz0 + bz1) / 2}, n, 3.5f, -3);
      if (s) st.tri(a, c, b); else st.tri(a, b, c);
    }
    float tx = bx0 - 3.2f, tz = (bz0 + bz1) / 2;  // steeple at the west end
    st.box({tx - 3.2f, y, tz - 3.2f}, {tx + 3.2f, y + 21, tz + 3.2f}, 1 | 2 | 16 | 32);
    MeshBuilder& w2 = B(TEX_WHITE);
    w2.col = C4(240, 245, 255);
    w2.box({tx - 3.5f, y + 21, tz - 3.5f}, {tx + 3.5f, y + 21.4f, tz + 3.5f});
    w2.col = C4(70, 90, 110);
    w2.cylinder({tx, y + 21.4f, tz}, 4.4f, 0.f, 14.f, 4, false);
    w2.col = C4(255, 220, 110); w2.emi = 1;
    w2.sphere({tx, y + 35.8f, tz}, {0.5f, 0.5f, 0.5f}, 6, 4);
    glow({tx, y + 35.8f, tz}, 6.f, C4(255, 220, 120, 200), false);
    w2.col = C4(255, 210, 140); w2.emi = 0.9f;  // glowing belfry openings
    for (int s = 0; s < 4; s++) {
      float a = s * kPi / 2;
      V3 d(std::sin(a), 0, std::cos(a));
      w2.xf = M4::translate(V3(tx, y + 17.f, tz) + d * 3.22f) * M4::rotY(a);
      w2.box({-0.9f, -1.4f, 0}, {0.9f, 1.4f, 0.05f});
      w2.xf = M4::identity();
      glow(V3(tx, y + 17.f, tz) + d * 3.6f, 3.f, C4(255, 200, 120, 120), false);
    }
    const C4 glass[] = {C4(220, 40, 60), C4(50, 110, 255), C4(60, 210, 110), C4(255, 190, 40), C4(170, 70, 230)};
    for (int k = 0; k < 6; k++) {  // stained glass
      float x = bx0 + 2.5f + k * 3.8f;
      for (int s = 0; s < 2; s++) {
        C4 g = glass[(k + s) % 5];
        w2.col = g; w2.emi = 1;
        if (s) w2.box({x - 0.65f, y + 2.6f, bz1}, {x + 0.65f, y + 6.8f, bz1 + 0.08f});
        else w2.box({x - 0.65f, y + 2.6f, bz0 - 0.08f}, {x + 0.65f, y + 6.8f, bz0});
        w2.col = C4(255, 240, 200);
        if (s) w2.box({x - 0.08f, y + 2.6f, bz1 + 0.08f}, {x + 0.08f, y + 6.8f, bz1 + 0.1f});
        else w2.box({x - 0.08f, y + 2.6f, bz0 - 0.1f}, {x + 0.08f, y + 6.8f, bz0 - 0.08f});
        glow({x, y + 4.7f, s ? bz1 + 1.5f : bz0 - 1.5f}, 4.f, g.withA(90), false);
        lm.blob(x, s ? bz1 + 3 : bz0 - 3, 4.5f, g, 0.35f);
      }
    }
    w2.col = C4(255, 200, 120); w2.emi = 1;  // doors facing north
    w2.box({tx - 1.4f, y, tz - 3.3f}, {tx + 1.4f, y + 4.2f, tz - 3.2f});
    w2.emi = 0;
    w2.col = C4(25, 100, 40);
    w2.xf = M4::translate({tx, y + 5.4f, tz - 3.35f}) * M4::rotY(kPi);
    w2.torus({0, 0, 0}, 0.8f, 0.2f, 14, 6);
    w2.xf = M4::identity();
    lm.blob(tx, tz - 6, 7.f, C4(255, 200, 120), 0.6f);
    w.boxes.push_back({bx0, bz0, bx1, bz1, wh + 6.5f});
    w.boxes.push_back({tx - 3.2f, tz - 3.2f, tx + 3.2f, tz + 3.2f, 35});
    lm.occluder(bx0, bz0, bx1, bz1, 3.f, 0.4f);
    for (float px : {x0 + 2.5f, x1 - 3.f}) pineTree({px, y, z1 - 4}, 5.f, true);
    for (int k = 0; k < 4; k++) pineTree({r.range(x0 + 3, x1 - 3), y, r.range(bz1 + 3, z1 - 2)}, r.range(4, 7), false);
    for (int k = 0; k < 3; k++) w.pedSpots.push_back({tx + r.range(-4, 4), y, z0 + 2});
    streetFurniture(bx, bz);
    Spot s;
    s.door = V3(tx, y + 1.2f, tz - 3.6f);
    s.pos = V3(tx, 0, blockMin(bz) - 4.f);
    s.top = V3(tx, y + 40.f, tz);
    s.yaw = kPi;
    s.addr = "ST NICHOLAS CHURCH";
    s.house = false;
    spots.push_back(s);
  }

  // ------------------------------------------------------------ christmas tree farm
  void treeFarm(int bx, int bz) {
    blockBase(bx, bz, false);
    Box2 R = rect(bx, bz);
    w.green.push_back(R);
    float y = kCurb, cx = (R.x0 + R.x1) / 2;
    // rows of young trees with a lane down the middle - plough through them!
    for (float z = R.z0 + kWalk + 9; z < R.z1 - kWalk - 2; z += 4.5f)
      for (float x = R.x0 + kWalk + 3; x < R.x1 - kWalk - 2; x += 4.0f) {
        if (std::fabs(x - cx) < 4.5f) continue;
        pineTree({x + r.range(-0.4f, 0.4f), y, z + r.range(-0.4f, 0.4f)}, r.range(2.2f, 3.8f), r.chance(0.25f));
      }
    // log cabin with eave lights
    V3 c(cx - 8.f, y, R.z0 + kWalk + 1.5f);
    MeshBuilder& b = B(TEX_WHITE);
    b.col = C4(110, 65, 35);
    b.box(c + V3(-3.f, 0, 0), c + V3(3.f, 2.6f, 4.0f));
    b.col = C4(255, 200, 120); b.emi = 1;
    b.box(c + V3(-2.4f, 1.0f, -0.05f), c + V3(-0.6f, 2.0f, 0.0f));
    b.box(c + V3(0.6f, 0.0f, -0.05f), c + V3(1.8f, 2.2f, 0.0f));
    b.emi = 0;
    MeshBuilder& rf = B(TEX_ROOF);
    rf.col = C4(255, 255, 255);
    rf.gableRoof(c + V3(-3.f, 2.6f, 0), c + V3(3.f, 2.6f, 4.0f), 1.6f, 0.4f);
    w.boxes.push_back({c.x - 3.f, c.z, c.x + 3.f, c.z + 4.f, 4.5f});
    int q = 0;
    for (float x = -3.3f; x <= 3.3f; x += 0.4f) glow(c + V3(x, 2.5f, -0.5f), 0.42f, kLightCols[q++ % 6], true);
    lm.blob(c.x, c.z - 2, 6.f, C4(255, 200, 120), 0.5f);
    w.snowmanSpots.push_back(c + V3(6.f, 0, 2.f));
    streetFurniture(bx, bz);
  }

  // ------------------------------------------------------------ the river
  void river() {
    float rx0 = blockMin(kRiverCol), rx1 = blockMax(kRiverCol), prom = 3.f;
    float mn = minCoord(), mx = maxCoord(), e0 = mn - 260, e1 = mx + 260;
    MeshBuilder& wt = B(TEX_WHITE);
    w.river = {rx0, e0, rx1, e1, kWater};  // the surface itself is drawn by the water shader
    (void)wt;
    w.floes.clear();
    for (int k = 0; k < 70; k++) {  // ice floes riding the open channel down the middle
      World::Floe f;
      f.x = r.range(rx0 + prom + 13, rx1 - prom - 13);
      f.z0 = r.range(0, 1);
      f.yaw = r.range(0, 6.28f);
      f.spin = r.range(-0.08f, 0.08f);
      f.scale = r.range(0.7f, 2.2f);
      f.speed = r.range(0.9f, 1.6f);
      f.model = r.irange(0, 2);
      w.floes.push_back(f);
    }
    for (int m = 0; m < 3; m++) {  // irregular slabs: blue-white sides, snowy tops
      MeshBuilder fb;
      std::vector<V2> prof;
      int n = 6 + m;
      for (int i = 0; i < n; i++) {
        float a = i * 6.2832f / n + r.range(-0.25f, 0.25f), rad = r.range(0.7f, 1.2f);
        prof.push_back({std::cos(a) * rad, std::sin(a) * rad * r.range(0.6f, 1.f)});
      }
      // extrude along y: build the slab as a short prism (profile in x/z)
      fb.col = C4(150, 185, 220);
      fb.emi = 0.05f;
      for (int i = 0; i < n; i++) {
        V2 a = prof[i], b = prof[(i + 1) % n];
        fb.quad({b.x, -0.2f, b.y}, {a.x, -0.2f, a.y}, {a.x, 0.16f, a.y}, {b.x, 0.16f, b.y}, 0, 0, 0, 0);
      }
      fb.col = C4(240, 245, 255);
      fb.emi = 0;
      uint16_t c0 = fb.vert({0, 0.2f, 0}, {0, 1, 0}, 0, 0);
      for (int i = 0; i < n; i++) {
        V2 a = prof[i], b = prof[(i + 1) % n];
        uint16_t ia = fb.vert({a.x, 0.16f, a.y}, {0, 1, 0}, 0, 0), ib = fb.vert({b.x, 0.16f, b.y}, {0, 1, 0}, 0, 0);
        fb.tri(c0, ib, ia);
      }
      const gfx::MeshWarp* warp = gfx::gWarp;  // a moving model: not bent onto the hills
      gfx::gWarp = nullptr;
      gfx::addToModel(w.floeModels[m], fb, TEX_WHITE);
      gfx::gWarp = warp;
    }
    w.water.push_back({rx0, mn, rx1, mx, 0});
    std::vector<std::pair<float, float>> spans;
    float z = e0;
    for (int j = 0; j <= kBlocks; j++) {
      if (w.hRoad[j][kRiverCol] != '=') continue;
      float b0 = line(j) - kRoadW * 0.5f - 0.7f;
      if (b0 > z) spans.push_back({z, b0});
      z = line(j) + kRoadW * 0.5f + 0.7f;
    }
    spans.push_back({z, e1});
    for (auto& sp : spans) {
      float za = sp.first, zb = sp.second;
      for (int s = 0; s < 2; s++) {
        float px0 = s ? rx1 - prom : rx0, px1 = s ? rx1 : rx0 + prom;
        MeshBuilder& wb = B(TEX_BRICK);
        wb.col = C4(160, 155, 150); wb.uvs = 0.6f;
        // stone bank down to the water (outside town it is just a snowy bank)
        float cz0 = std::max(za, mn), cz1 = std::min(zb, mx);
        bool town = cz1 > cz0;
        auto bankWall = [&](float a, float b, float top) {
          if (s == 0) wb.quad({px1, kWater - 0.3f, b}, {px1, kWater - 0.3f, a}, {px1, top, a}, {px1, top, b}, b * 0.6f, 1, a * 0.6f, 0);
          else wb.quad({px0, kWater - 0.3f, a}, {px0, kWater - 0.3f, b}, {px0, top, b}, {px0, top, a}, a * 0.6f, 1, b * 0.6f, 0);
        };
        auto T = [&](float x, float zz) { return V2(x / 2.f, zz / 2.f); };
        auto S8 = [&](float x, float zz) { return V2(x / 8.f, zz / 8.f); };
        if (za < mn) {
          float b = std::min(zb, mn);
          topQuad(B(TEX_SNOW), px0, za, px1, b, 0.f, S8(px0, za), S8(px1, za), S8(px1, b), S8(px0, b));
          bankWall(za, b, 0.f);
        }
        if (zb > mx) {
          float a = std::max(za, mx);
          topQuad(B(TEX_SNOW), px0, a, px1, zb, 0.f, S8(px0, a), S8(px1, a), S8(px1, zb), S8(px0, zb));
          bankWall(a, zb, 0.f);
        }
        if (!town) continue;
        MeshBuilder& sw = B(TEX_SIDEWALK);
        sw.col = C4(255, 255, 255);
        topQuad(sw, px0, cz0, px1, cz1, kCurb, T(px0, cz0), T(px1, cz0), T(px1, cz1), T(px0, cz1));
        bankWall(cz0, cz1, kCurb);
        // promenade ends facing a bridge gap
        if (cz0 > mn) wb.quad({px1, kWater - 0.3f, cz0}, {px0, kWater - 0.3f, cz0}, {px0, kCurb, cz0}, {px1, kCurb, cz0}, 0, 1, 1, 0);
        if (cz1 < mx) wb.quad({px0, kWater - 0.3f, cz1}, {px1, kWater - 0.3f, cz1}, {px1, kCurb, cz1}, {px0, kCurb, cz1}, 0, 1, 1, 0);
        MeshBuilder& cb = B(TEX_WHITE);  // curb towards the riverside road
        cb.col = C4(150, 155, 170);
        cb.box({px0, 0, cz0}, {px1, kCurb, cz1}, s ? 1 : 2);
        w.raised.push_back({px0, cz0, px1, cz1, kCurb});
        // balustrade with garland lights on the water side
        float bx0 = s ? px0 : px1 - 0.3f, bx1 = s ? px0 + 0.3f : px1;
        cb.col = C4(200, 195, 190);
        cb.box({bx0, kCurb, cz0}, {bx1, kCurb + 0.9f, cz1}, 1 | 2 | 16 | 32);
        cb.col = C4(240, 245, 255);
        cb.box({bx0 - 0.05f, kCurb + 0.9f, cz0}, {bx1 + 0.05f, kCurb + 1.0f, cz1}, 1 | 2 | 4 | 16 | 32);
        for (float lz = cz0 + 6; lz < cz1 - 4; lz += 20) lamp({s ? px1 - 0.8f : px0 + 0.8f, kCurb, lz}, {s ? 1.f : -1.f, 0, 0});
        int q = 0;
        for (float gz = cz0; gz < cz1; gz += 0.9f) glow({(bx0 + bx1) / 2, kCurb + 1.1f, gz}, 0.4f, kLightCols[q++ % 6], true);
        if (s == 0) w.boxes.push_back({rx0 + prom - 0.3f, cz0, rx1 - prom + 0.3f, cz1, 1.0f});  // keep out of the water
        {  // icicles hanging off the bank wall, a snow lip along its top
          MeshBuilder& ib = B(TEX_WHITE);
          float wx = s ? px0 : px1, out = s ? -1.f : 1.f;
          ib.col = C4(235, 240, 250);
          ib.box({std::min(wx, wx + out * 0.25f), kCurb - 0.12f, cz0}, {std::max(wx, wx + out * 0.25f), kCurb + 0.02f, cz1}, 1 | 2 | 4 | 8);
          ib.col = C4(190, 215, 240);
          ib.emi = 0.12f;
          for (float iz = cz0 + 0.6f; iz < cz1 - 0.4f; iz += r.range(0.9f, 1.8f)) {
            float len = r.range(0.25f, 1.0f);
            ib.cylinder({wx + out * 0.12f, kCurb - 0.12f - len, iz}, 0.f, r.range(0.06f, 0.11f), len, 4, false);
          }
          ib.emi = 0;
        }
        // rowboats frozen into the ice shelf, and a wooden jetty
        for (int k = 0; k < 2; k++) {
          float bz = r.range(cz0 + 10, cz1 - 10);
          if (cz1 - cz0 < 30) break;
          float bxw = (s ? px0 : px1) + (s ? -1.f : 1.f) * r.range(2.5f, 4.5f);
          static const C4 paints[] = {C4(170, 40, 35), C4(40, 110, 80), C4(40, 80, 150), C4(200, 160, 60)};
          MeshBuilder& bb = B(TEX_WHITE);
          M4 sv = bb.xf;
          bb.xf = M4::translate({bxw, kWater - 0.05f, bz}) * M4::rotY(r.range(-0.6f, 0.6f)) * M4::rotZ(r.range(-0.12f, 0.12f));
          bb.col = paints[r.next() % 4];
          bb.extrude({{-0.75f, 0.55f}, {-0.45f, 0.0f}, {0.45f, 0.0f}, {0.75f, 0.55f}}, -1.7f, 1.7f);  // hull (beam across z)
          bb.col = C4(60, 45, 35);
          bb.box({-1.6f, 0.15f, -0.6f}, {1.6f, 0.5f, 0.6f}, 4);
          bb.col = C4(150, 105, 60);
          bb.box({-0.15f, 0.4f, -0.68f}, {0.15f, 0.48f, 0.68f});
          bb.col = C4(240, 245, 255);
          bb.box({-1.3f, 0.48f, -0.5f}, {1.3f, 0.56f, 0.5f}, 4);
          bb.xf = sv;
        }
        if (cz1 - cz0 > 40) {
          MeshBuilder& jb = B(TEX_WHITE);
          float jz = r.range(cz0 + 12, cz1 - 12), wx = s ? px0 : px1, out = s ? -1.f : 1.f;
          float jx0 = std::min(wx, wx + out * 7.f), jx1 = std::max(wx, wx + out * 7.f);
          jb.col = C4(120, 85, 55);
          jb.box({jx0, kCurb - 0.35f, jz - 1.2f}, {jx1, kCurb - 0.2f, jz + 1.2f});
          for (float t = 1.f; t <= 7.f; t += 2.f)
            for (float sz : {-1.1f, 1.1f}) {
              float x = wx + out * t;
              jb.col = C4(90, 65, 45);
              jb.box({x - 0.12f, kWater - 0.4f, jz + sz - 0.12f}, {x + 0.12f, kCurb + 0.3f, jz + sz + 0.12f}, 1 | 2 | 4 | 16 | 32);
            }
          jb.col = C4(240, 245, 255);
          jb.box({jx0 + 0.2f, kCurb - 0.2f, jz - 1.0f}, {jx1 - 0.2f, kCurb - 0.12f, jz + 1.0f}, 4);
          glow({wx + out * 6.8f, kCurb + 0.5f, jz + 1.1f}, 1.4f, C4(255, 200, 120), false);
          glow({wx + out * 6.8f, kCurb + 0.5f, jz - 1.1f}, 1.4f, C4(255, 200, 120), false);
        }
      }
    }
    // stone abutments under the bridge ends
    for (int j = 0; j <= kBlocks; j++) {
      if (w.hRoad[j][kRiverCol] != '=') continue;
      float za = line(j) - kRoadW * 0.5f - 0.7f, zb = line(j) + kRoadW * 0.5f + 0.7f;
      MeshBuilder& wb = B(TEX_BRICK);
      wb.col = C4(160, 155, 150); wb.uvs = 0.6f;
      wb.quad({rx0, kWater - 0.3f, zb}, {rx0, kWater - 0.3f, za}, {rx0, 0, za}, {rx0, 0, zb}, 0, 1, 1, 0);
      wb.quad({rx1, kWater - 0.3f, za}, {rx1, kWater - 0.3f, zb}, {rx1, 0, zb}, {rx1, 0, za}, 0, 1, 1, 0);
    }
    flush();
  }

  // ------------------------------------------------------------ forest ring + ground
  void outskirts() {
    float mn = minCoord(), mx = maxCoord();
    float rx0 = blockMin(kRiverCol), rx1 = blockMax(kRiverCol);
    MeshBuilder& g = B(TEX_SNOW);
    g.col = C4(255, 255, 255);
    float e0 = mn - 260, e1 = mx + 260;
    auto S = [&](float x, float z) { return V2(x / 8.f, z / 8.f); };
    topQuad(g, e0, e0, rx0, mn, -0.01f, S(e0, e0), S(rx0, e0), S(rx0, mn), S(e0, mn));
    topQuad(g, rx1, e0, e1, mn, -0.01f, S(rx1, e0), S(e1, e0), S(e1, mn), S(rx1, mn));
    topQuad(g, e0, mx, rx0, e1, -0.01f, S(e0, mx), S(rx0, mx), S(rx0, e1), S(e0, e1));
    topQuad(g, rx1, mx, e1, e1, -0.01f, S(rx1, mx), S(e1, mx), S(e1, e1), S(rx1, e1));
    topQuad(g, e0, mn, mn, mx, -0.01f, S(e0, mn), S(mn, mn), S(mn, mx), S(e0, mx));
    topQuad(g, mx, mn, e1, mx, -0.01f, S(mx, mn), S(e1, mn), S(e1, mx), S(mx, mx));
    flush();
    // The forest ring was two thirds of all static triangles, drawn in four side-long batches.
    // Now: short sections (so the culling can skip them), each built twice: the real trees for
    // up close and 12-triangle stand-ins for the distance (Mali cost is per triangle).
    auto tag = [&](size_t from, int8_t lod) { for (size_t i = from; i < w.model.parts.size(); i++) w.model.parts[i].lod = lod; };
    struct FT { V3 p; float h; uint32_t seed; };
    for (int side = 0; side < 4; side++) {
      for (float c0 = mn - 30; c0 < mx + 30; c0 += 66.f) {
        std::vector<FT> trees;
        for (float t = c0; t < c0 + 66.f - 0.1f && t < mx + 30; t += 5.5f) {
          for (int row = 0; row < 3; row++) {
            float off = 4.f + row * 7.f + r.range(-1.5f, 1.5f);
            float a = t + r.range(-2, 2);
            V3 p;
            if (side == 0) p = V3(a, 0, mn - off);
            else if (side == 1) p = V3(a, 0, mx + off);
            else if (side == 2) p = V3(mn - off, 0, a);
            else p = V3(mx + off, 0, a);
            if (p.x > rx0 - 3 && p.x < rx1 + 3) continue;  // the river flows out of town
            float h = r.range(6.f, 12.f);
            pineTree(p, h, r.chance(0.08f), false, 0);
            trees.push_back({p, h, r.next()});
          }
          V3 sp = side == 0 ? V3(t, 0, mn - 1.2f) : side == 1 ? V3(t, 0, mx + 1.2f) : side == 2 ? V3(mn - 1.2f, 0, t) : V3(mx + 1.2f, 0, t);
          if (!(sp.x > rx0 - 2 && sp.x < rx1 + 2)) snowPile(sp, 1.3f);
        }
        size_t first = w.model.parts.size();
        flush();
        tag(first, 1);
        MeshBuilder& b = B(TEX_WHITE);
        b.xf = M4::identity();
        b.emi = 0;
        for (const FT& ft : trees) farTree(b, ft.p, ft.h, ft.seed);
        first = w.model.parts.size();
        flush();
        tag(first, 2);
      }
    }
  }

  // two 6-sided cones, no trunk: the forest ring's distant stand-in for models::xmasTree
  void farTree(MeshBuilder& b, V3 p, float h, uint32_t seed) {
    int g = (int)(seed % 19);
    C4 base(22 + g / 2, 64 + g, 46 + g / 2);
    float rot = (seed >> 8) * 0.0001f;
    for (int c = 0; c < 2; c++) {
      float y0 = h * (c ? 0.42f : 0.08f), R = h * (c ? 0.26f : 0.37f), H = h * (c ? 0.56f : 0.52f);
      V3 apex = p + V3(0, y0 + H, 0);
      b.col = base.scaled(c ? 0.95f : 0.8f);
      uint16_t va = b.vert(apex, V3(0, 1, 0), 0, 0);
      uint16_t ring[6];
      b.col = base.scaled(c ? 1.15f : 1.0f);
      for (int k = 0; k < 6; k++) {
        float a = rot + 6.2832f * k / 6;
        V3 d(std::cos(a), 0, std::sin(a));
        ring[k] = b.vert(p + d * R + V3(0, y0, 0), norm(d * 0.8f + V3(0, 0.6f, 0)), 0, 0);
      }
      for (int k = 0; k < 6; k++) b.tri(va, ring[(k + 1) % 6], ring[k]);
    }
  }

  void runInit() {
    float mn = minCoord() - 40, size = (maxCoord() - minCoord()) + 80;
    lm.init(mn, mn, size);
    w.lmOrigin = V2(mn, mn);
    w.lmInvSize = V2(1.f / size, 1.f / size);
  }

  void runRow(int bz, std::map<char, std::pair<long, int>>& perKind) {
    for (int bx = 0; bx < kBlocks; bx++) {
      long tb = gfx::gWarpStats.tris;
      struct Acc { std::map<char, std::pair<long, int>>& m; char k; long t; ~Acc() { auto& e = m[k]; e.first += gfx::gWarpStats.tris - t; e.second++; } };
      Acc acc{perKind, w.block[bx][bz], tb};
      resetXf();
      switch (w.block[bx][bz]) {
        case BK_DOWNTOWN: downtown(bx, bz, w.spots); break;
        case BK_HOMES: homes(bx, bz, w.spots); break;
        case BK_PLAZA: plaza(bx, bz); break;
        case BK_WORKSHOP: workshop(bx, bz); break;
        case BK_PARK: park(bx, bz); break;
        case BK_POND: pondPark(bx, bz); break;
        case BK_MARKET: market(bx, bz); break;
        case BK_CHURCH: church(bx, bz, w.spots); break;
        case BK_TREEFARM: treeFarm(bx, bz); break;
        default: break;  // the river is built above
      }
      flush();  // one set of meshes per block => cheap frustum culling
    }
  }

  void runFinish(long tRoads, long tRiver, const std::map<char, std::pair<long, int>>& perKind) {
    long t0 = gfx::gWarpStats.tris;
    outskirts();
    printf("[world] tris: roads %ld, river %ld, outskirts %ld |", tRoads, tRiver, gfx::gWarpStats.tris - t0);
    for (auto& kv : perKind) printf(" %c x%d: %ld (%ld each)", kv.first, kv.second.second, kv.second.first, kv.second.first / kv.second.second);
    printf("\n");

    for (int j = 0; j <= kBlocks; j++)
      for (int i = 0; i <= kBlocks; i++)
        if (w.node[i][j]) lm.blob(line(i), line(j), 18.f, C4(120, 120, 200), 0.12f);

    w.lightmap = lm.upload();
    std::vector<gfx::PointVtx> packed;
    packPointChunks(steady, packed, w.glowSteadyChunks);
    w.glowSteady = gfx::makePointBuffer(packed);
    w.glowSteadyN = (int)packed.size();
    packPointChunks(twinkle, packed, w.glowTwinkleChunks);
    w.glowTwinkle = gfx::makePointBuffer(packed);
    w.glowTwinkleN = (int)packed.size();
  }
};

struct WorldGenCtx {
  Gen* gen = nullptr;
  gfx::MeshWarp warp, propWarp;
  std::map<char, std::pair<long, int>> perKind;
  long tRoads = 0, tRiver = 0;
  double tg0 = 0, tg = 0;
  int step = 0;
  void clear() { delete gen; gen = nullptr; perKind.clear(); step = 0; }
};
static WorldGenCtx sGenCtx;

}  // namespace

static float townHills(float x, float z);

static double bootClock() {
  using namespace std::chrono;
  return duration<double>(steady_clock::now().time_since_epoch()).count();
}

static void worldWarpBatch(Vtx* verts, size_t count, void* user) {
  const World* w = (const World*)user;
  for (size_t i = 0; i < count; i++) {
    Vtx& v = verts[i];
    if (std::abs((int)v.ny) > 1) {
      float h, hx, hz;
      w->terrainAndSlope(v.x, v.z, h, hx, hz);
      float nx = v.nx * (1.f / 127.f), ny = v.ny * (1.f / 127.f), nz = v.nz * (1.f / 127.f);
      nx -= hx * ny; nz -= hz * ny;
      float L = std::sqrt(nx * nx + ny * ny + nz * nz);
      if (L > 1e-4f) {
        float invL = 127.f / L;
        v.nx = (int8_t)std::lround(nx * invL);
        v.ny = (int8_t)std::lround(ny * invL);
        v.nz = (int8_t)std::lround(nz * invL);
      }
      v.y += h;
    } else {
      v.y += w->terrain(v.x, v.z);
    }
  }
}

void World::generateStart(uint32_t seed) {
  sGenCtx.clear();
  sGenCtx.tg0 = sGenCtx.tg = bootClock();
  // ---- parse the town map
  for (int j = 0; j <= kBlocks; j++) {
    const char* row = kTownMap[2 * j];
    for (int i = 0; i <= kBlocks; i++) {
      node[i][j] = row[2 * i] == '+';
      if (i < kBlocks) {
        char c = row[2 * i + 1];
        hRoad[j][i] = c == '=' ? '=' : c == '-' ? '-' : ' ';
      }
    }
    if (j < kBlocks) {
      const char* br = kTownMap[2 * j + 1];
      for (int i = 0; i <= kBlocks; i++) {
        vRoad[j][i] = br[2 * i] == '|' ? '-' : ' ';
        if (i < kBlocks) block[i][j] = br[2 * i + 1];
      }
    }
  }
  edges.clear();
  for (auto& a : adj) a.clear();
  auto addEdge = [&](int a, int b, bool br) {
    Edge e{a, b, lenXZ(nodePos(a) - nodePos(b)), br};
    adj[a].push_back((int)edges.size());
    adj[b].push_back((int)edges.size());
    edges.push_back(e);
  };
  for (int j = 0; j <= kBlocks; j++)
    for (int i = 0; i <= kBlocks; i++) {
      if (road(i, j, 0)) addEdge(nodeId(i, j), nodeId(i + 1, j), hRoad[j][i] == '=');
      if (road(i, j, 1)) addEdge(nodeId(i, j), nodeId(i, j + 1), false);
    }

  flatZones.clear();
  for (int bz = 0; bz < kBlocks; bz++)
    for (int bx = 0; bx < kBlocks; bx++)
      if (block[bx][bz] == BK_POND || block[bx][bz] == BK_WORKSHOP) {
        float cx = (blockMin(bx) + blockMax(bx)) * 0.5f, cz = (blockMin(bz) + blockMax(bz)) * 0.5f;
        flatZones.push_back({cx, cz, 20.f, 42.f, townHills(cx, cz)});
      }
  buildTerrainLut();

  lp = new LightPainter();
  propModels.resize(kBlocks * kBlocks);
  const float mn = minCoord(), mx = maxCoord();
  sGenCtx.warp.h = [this](float x, float z) { return terrain(x, z); };
  sGenCtx.warp.maxEdge = [mn, mx](float x, float z) { return (x > mn - 30 && x < mx + 30 && z > mn - 30 && z < mx + 30) ? 14.f : 26.f; };
  sGenCtx.warp.minMaxEdge = 14.f;
  sGenCtx.warp.detailEdge = 0.9f;
  sGenCtx.warp.warpVerts = worldWarpBatch;
  sGenCtx.warp.user = this;
  sGenCtx.propWarp.h = sGenCtx.warp.h;
  sGenCtx.propWarp.warpVerts = worldWarpBatch;
  sGenCtx.propWarp.user = this;
  sGenCtx.gen = new Gen(*this, seed);
  sGenCtx.gen->runInit();
  sGenCtx.step = 0;
}

bool World::generateStep(float* progress, const char** label) {
  auto lap = [&](const char* what) {
    double t = bootClock();
    printf("[boot] %-22s %5.2f s\n", what, t - sGenCtx.tg);
    sGenCtx.tg = t;
  };
  auto report = [&](float p, const char* s) {
    if (progress) *progress = p;
    if (label) *label = s;
  };
  int st = sGenCtx.step++;
  if (st == 0) {
    gfx::gWarp = &sGenCtx.warp;
    long t0 = gfx::gWarpStats.tris;
    sGenCtx.gen->roads();
    sGenCtx.tRoads = gfx::gWarpStats.tris - t0;
    t0 = gfx::gWarpStats.tris;
    sGenCtx.gen->river();
    sGenCtx.tRiver = gfx::gWarpStats.tris - t0;
    gfx::gWarp = nullptr;
    report(0.15f, "BUILDING NORTH POLE TOWN...");
    return false;
  }
  if (st >= 1 && st <= kBlocks) {
    gfx::gWarp = &sGenCtx.warp;
    sGenCtx.gen->runRow(st - 1, sGenCtx.perKind);
    gfx::gWarp = nullptr;
    float frac = (float)st / kBlocks;
    report(0.15f + frac * 0.45f, st < kBlocks ? "BUILDING NORTH POLE TOWN..." : "PLANTING THE PINE FOREST...");
    return false;
  }
  if (st == kBlocks + 1) {
    gfx::gWarp = &sGenCtx.warp;
    sGenCtx.gen->runFinish(sGenCtx.tRoads, sGenCtx.tRiver, sGenCtx.perKind);
    gfx::gWarp = nullptr;
    delete sGenCtx.gen;
    sGenCtx.gen = nullptr;
    lap("town geometry");
    buildGrid();
    lap("collision grid");
    report(0.75f, "DECORATING CHRISTMAS TREES...");
    return false;
  }
  if (st == kBlocks + 2) {
    gfx::gWarp = &sGenCtx.propWarp;
    propGlowAll.clear(); propTwAll.clear();
    rebuildProps(-1);
    lap("prop meshes");
    gfx::gWarp = nullptr;
    report(0.92f, "STRINGING HOLIDAY LIGHTS...");
    return false;
  }
  // final step: lift onto hills, upload prop glows, compute road graph edges
  auto lift = [this](V3& p) { p.y += terrain(p.x, p.z); };
  for (auto* g2 : {&propGlowAll, &propTwAll})
    for (auto& v : *g2) v.y += terrain(v.x, v.z);
  for (Prop& p : props) { lift(p.a); lift(p.b); }
  rebuildPropGlows();
  for (Spot& s : spots) { lift(s.pos); lift(s.door); lift(s.top); }
  lift(workshop.pos); lift(workshop.door); lift(workshop.top);
  for (V3& p : chimneys) lift(p);
  for (V3& p : snowmanSpots) lift(p);
  for (V3& p : pedSpots) lift(p);
  lift(startPos);
  {
    long wt = 0, pt = 0;
    for (auto& m : model.parts) wt += m.count / 3;
    for (auto& pm : propModels) for (auto& m : pm.parts) pt += m.count / 3;
    int nt = 0, nl = 0, nc = 0, nf = 0;
    for (auto& p : props) (p.type == PROP_TREE ? nt : p.type == PROP_LAMP ? nl : p.type == PROP_CANE ? nc : nf)++;
    printf("[world] detail split: %ld of %ld static tris are small (<0.9 m edges)\n", gfx::gWarpStats.detailTris, gfx::gWarpStats.tris);
    printf("[world] static %ld tris in %d meshes | props %ld tris (%d trees, %d lamps, %d canes, %d fences)\n",
           wt, (int)model.parts.size(), pt, nt, nl, nc, nf);
  }
  for (Spot& s : spots) {
    const Edge& e = edges[nearestEdge(s.pos)];
    s.na = e.a; s.nb = e.b;
  }
  const Edge& we = edges[nearestEdge(workshop.pos)];
  workshop.na = we.a; workshop.nb = we.b;
  lap("finish");
  printf("[boot] world total          %5.2f s\n", bootClock() - sGenCtx.tg0);
  sGenCtx.clear();
  report(1.0f, "WARMING UP THE SLEIGH...");
  return true;
}

void World::generate(uint32_t seed) {
  generateStart(seed);
  while (!generateStep(nullptr, nullptr)) {}
}

bool World::road(int i, int j, int d) const {
  if (i < 0 || j < 0 || i > kBlocks || j > kBlocks) return false;
  switch (d) {
    case 0: return i < kBlocks && hRoad[j][i] != ' ';
    case 1: return j < kBlocks && vRoad[j][i] != ' ';
    case 2: return i > 0 && hRoad[j][i - 1] != ' ';
    default: return j > 0 && vRoad[j - 1][i] != ' ';
  }
}

int World::nearestEdge(V3 p, float* distOut) const {
  int best = 0;
  float bd = 1e30f;
  for (int k = 0; k < (int)edges.size(); k++) {
    V3 a = nodePos(edges[k].a), b = nodePos(edges[k].b);
    V3 ab = b - a, ap = p - a;
    float t = clampf((ap.x * ab.x + ap.z * ab.z) / (ab.x * ab.x + ab.z * ab.z), 0, 1);
    V3 q = a + ab * t;
    float d = lenXZ(p - q);
    if (d < bd) { bd = d; best = k; }
  }
  if (distOut) *distOut = bd;
  return best;
}

// ---------------------------------------------------------------- breakable props
namespace props {
void lamp(MeshBuilder& b, std::vector<gfx::PointVtx>* glows, V3 base, V3 out, bool bow) {
  M4 saved = b.xf;
  b.xf = saved * M4::translate(base) * M4::rotY(std::atan2(out.x, out.z));
  b.emi = 0;
  b.col = C4(35, 40, 55);
  b.cylinder({0, 0, 0}, 0.22f, 0.16f, 0.6f, 6, false);
  b.cylinder({0, 0, 0}, 0.11f, 0.09f, 5.6f, 6, false);
  b.boxC({0, 5.55f, 0.55f}, {0.05f, 0.05f, 0.6f});
  V3 head(0, 5.3f, 1.1f);
  b.cylinder(head + V3(0, 0.25f, 0), 0.35f, 0.05f, 0.3f, 6, true);
  b.col = C4(255, 215, 150);
  b.emi = 1;
  b.boxC(head, {0.22f, 0.25f, 0.22f});
  b.emi = 0;
  if (bow) { b.col = C4(200, 20, 30); b.boxC({0, 3.2f, 0}, {0.25f, 0.12f, 0.25f}); }
  if (glows) {
    V3 h = b.xf.point(head);
    glows->push_back({h.x, h.y, h.z, 2.6f, 255, 190, 120, 230, 0});
    glows->push_back({h.x, h.y, h.z, 7.f, 255, 160, 80, 70, 0});
  }
  b.xf = saved;
}

void cane(MeshBuilder& b, std::vector<gfx::PointVtx>* glows, V3 p, float h) {
  b.emi = 0;
  int n = (int)(h / 0.3f);
  for (int i = 0; i < n; i++) {
    b.col = (i % 2) ? C4(230, 230, 235) : C4(210, 20, 35);
    b.cylinder(p + V3(0, i * 0.3f, 0), 0.14f, 0.14f, 0.3f, 6, false);
  }
  b.col = C4(255, 200, 60);
  b.emi = 0.6f;
  b.sphere(p + V3(0, h + 0.15f, 0), V3(0.25f, 0.25f, 0.25f), 6, 4);
  b.emi = 0;
  if (glows) {
    V3 t = b.xf.point(p + V3(0, h + 0.15f, 0));
    glows->push_back({t.x, t.y, t.z, 1.2f, 255, 200, 80, 200, 0});
  }
}

void fence(MeshBuilder& b, V3 a, V3 c) {
  M4 saved = b.xf;
  V3 d = c - a;
  float L = lenXZ(d);
  b.xf = saved * M4::translate(a) * M4::rotY(std::atan2(d.x, d.z));
  b.emi = 0;
  b.col = C4(235, 235, 240);
  b.box({-0.04f, 0.5f, 0}, {0.04f, 0.62f, L});
  for (float z = 0; z <= L + 0.01f; z += 1.5f) b.box({-0.06f, 0, z - 0.06f}, {0.06f, 0.95f, z + 0.06f}, 1 | 2 | 4 | 16 | 32);
  b.xf = saved;
}

void tree(MeshBuilder& b, std::vector<gfx::PointVtx>* lights, V3 base, float h, bool decorated, uint32_t seed) {
  Rng r(seed);
  models::xmasTree(b, lights, base, h, r, decorated);
}

void lampLow(MeshBuilder& b, V3 base, V3 out, bool bow) {
  M4 saved = b.xf;
  b.xf = saved * M4::translate(base) * M4::rotY(std::atan2(out.x, out.z));
  b.emi = 0;
  b.col = C4(35, 40, 55);
  b.box({-0.1f, 0, -0.1f}, {0.1f, 5.6f, 0.1f}, 1 | 2 | 16 | 32);
  b.boxC({0, 5.55f, 0.55f}, {0.05f, 0.05f, 0.6f}, 1 | 2 | 4 | 16 | 32);
  b.col = C4(255, 215, 150);
  b.emi = 1;
  b.boxC({0, 5.3f, 1.1f}, {0.22f, 0.25f, 0.22f}, 1 | 2 | 4 | 8 | 16 | 32);
  b.emi = 0;
  if (bow) { b.col = C4(200, 20, 30); b.boxC({0, 3.2f, 0}, {0.25f, 0.12f, 0.25f}, 1 | 2 | 16 | 32); }
  b.xf = saved;
}

void caneLow(MeshBuilder& b, V3 p, float h) {
  b.emi = 0;
  const int n = 3;
  for (int i = 0; i < n; i++) {
    b.col = (i % 2) ? C4(230, 230, 235) : C4(210, 20, 35);
    b.cylinder(p + V3(0, i * h / n, 0), 0.14f, 0.14f, h / n, 5, false);
  }
  b.col = C4(255, 200, 60);
  b.emi = 0.6f;
  b.boxC(p + V3(0, h + 0.15f, 0), V3(0.22f, 0.22f, 0.22f));
  b.emi = 0;
}

void treeLow(MeshBuilder& b, V3 p, float h, bool decorated, uint32_t seed) {
  // three stacked cones with a snowy tip: ~25 triangles instead of ~550
  Rng r(seed);
  int g = r.irange(0, 18);
  C4 base(22 + g / 2, 64 + g, 46 + g / 2);
  b.emi = 0;
  for (int i = 0; i < 3; i++) {
    float t = i / 2.f;
    float y0 = h * (0.12f + t * 0.5f), R = h * 0.36f * (1.f - t * 0.55f), H = h * (0.42f - t * 0.06f);
    b.col = base.scaled(0.85f + t * 0.3f);
    b.cylinder(p + V3(0, y0, 0), R, 0.f, H, 6, false);
  }
  b.col = C4(236, 242, 255);
  b.cylinder(p + V3(0, h * 0.83f, 0), h * 0.08f, 0.f, h * 0.17f, 5, false);
  (void)decorated;  // its lights are sprites, drawn either way
}
// Everyday street items. Local frame: base at the origin, +z faces the road.
void item(MeshBuilder& b, int kind, V3 base, V3 face, bool low) {
  M4 saved = b.xf;
  b.xf = saved * M4::translate(base) * M4::rotY(std::atan2(face.x, face.z));
  b.emi = 0;
  const C4 snow(240, 245, 255), iron(40, 42, 48);
  int seg = low ? 5 : 8;
  switch (kind) {
    case ITEM_TRASH:
      b.col = C4(40, 95, 60);
      b.cylinder({0, 0, 0}, 0.3f, 0.33f, 0.92f, seg, false);
      if (!low) {
        b.col = C4(200, 205, 210);
        b.cylinder({0, 0.55f, 0}, 0.335f, 0.335f, 0.06f, seg, false);
      }
      b.col = C4(30, 70, 45);
      b.cylinder({0, 0.92f, 0}, 0.36f, 0.3f, 0.1f, seg, true);
      b.col = snow;
      b.cylinder({0, 1.02f, 0}, 0.28f, 0.12f, 0.1f, seg, true);
      break;
    case ITEM_MAILBOX:  // red pillar box
      b.col = iron;
      b.cylinder({0, 0, 0}, 0.34f, 0.34f, 0.12f, seg, false);
      b.col = C4(200, 22, 30);
      b.cylinder({0, 0.12f, 0}, 0.3f, 0.3f, 1.05f, seg, false);
      b.cylinder({0, 1.17f, 0}, 0.34f, 0.34f, 0.08f, seg, true);
      b.sphere({0, 1.25f, 0}, V3(0.3f, 0.18f, 0.3f), seg, low ? 2 : 3);
      if (!low) {
        b.col = C4(20, 20, 24);
        b.box({-0.14f, 0.92f, 0.27f}, {0.14f, 0.97f, 0.31f}, 16 | 4);
        b.col = C4(240, 200, 70);
        b.emi = 0.3f;
        b.box({-0.07f, 0.68f, 0.285f}, {0.07f, 0.8f, 0.31f}, 16);
        b.emi = 0;
        b.col = snow;
        b.sphere({0, 1.38f, 0}, V3(0.2f, 0.07f, 0.2f), 6, 2);
      }
      break;
    case ITEM_HYDRANT:
      b.col = C4(215, 35, 30);
      b.cylinder({0, 0, 0}, 0.2f, 0.2f, 0.08f, seg, false);
      b.cylinder({0, 0.08f, 0}, 0.14f, 0.14f, 0.5f, seg, false);
      b.col = C4(240, 210, 60);
      b.sphere({0, 0.6f, 0}, V3(0.16f, 0.14f, 0.16f), seg, 3);
      b.col = C4(215, 35, 30);
      b.box({-0.26f, 0.36f, -0.06f}, {0.26f, 0.46f, 0.06f}, low ? 63 : 1 | 2 | 4 | 16 | 32);
      if (!low) b.box({-0.07f, 0.32f, 0.1f}, {0.07f, 0.46f, 0.22f}, 63);
      break;
    case ITEM_BENCH: {
      b.col = iron;
      for (float x : {-0.75f, 0.75f}) {
        b.box({x - 0.04f, 0, -0.2f}, {x + 0.04f, 0.45f, 0.2f}, 1 | 2 | 16 | 32);
        b.box({x - 0.04f, 0.45f, -0.26f}, {x + 0.04f, 0.95f, -0.18f}, 1 | 2 | 16 | 32);
      }
      b.col = C4(140, 90, 50);
      int slats = low ? 1 : 3;
      for (int i = 0; i < slats; i++) {
        float z0 = -0.24f + i * 0.17f, z1 = low ? 0.24f : z0 + 0.14f;
        b.box({-0.95f, 0.45f, z0}, {0.95f, 0.5f, z1});
      }
      b.box({-0.95f, 0.62f, -0.27f}, {0.95f, 0.9f, -0.21f});
      b.col = snow;
      b.box({-0.85f, 0.5f, -0.18f}, {0.85f, 0.56f, 0.18f}, 1 | 2 | 4 | 16 | 32);
      break;
    }
    case ITEM_NEWSBOX:
      b.col = iron;
      b.box({-0.22f, 0, -0.2f}, {0.22f, 0.35f, 0.2f}, 1 | 2 | 16 | 32);
      b.col = C4(40, 90, 175);
      b.box({-0.27f, 0.35f, -0.24f}, {0.27f, 1.05f, 0.24f});
      if (!low) {
        b.col = C4(210, 225, 240);
        b.emi = 0.25f;
        b.box({-0.2f, 0.62f, 0.24f}, {0.2f, 0.92f, 0.26f}, 16);
        b.emi = 0;
        b.col = C4(240, 240, 240);
        b.box({-0.25f, 0.95f, 0.24f}, {0.25f, 1.02f, 0.255f}, 16);
      }
      b.col = snow;
      b.box({-0.25f, 1.05f, -0.22f}, {0.25f, 1.11f, 0.22f}, 1 | 2 | 4 | 16 | 32);
      break;
    case ITEM_METER:
      b.col = C4(70, 74, 82);
      b.box({-0.04f, 0, -0.04f}, {0.04f, 1.05f, 0.04f}, 1 | 2 | 16 | 32);
      b.col = C4(90, 96, 108);
      b.box({-0.13f, 1.05f, -0.1f}, {0.13f, 1.4f, 0.1f});
      if (!low) {
        b.col = C4(255, 60, 40);
        b.emi = 0.8f;
        b.box({-0.07f, 1.22f, 0.1f}, {0.07f, 1.32f, 0.115f}, 16);
        b.emi = 0;
        b.col = snow;
        b.box({-0.12f, 1.4f, -0.09f}, {0.12f, 1.45f, 0.09f}, 1 | 2 | 4 | 16 | 32);
      }
      break;
    default:  // ITEM_BUSSTOP sign
      b.col = C4(120, 125, 135);
      b.box({-0.04f, 0, -0.04f}, {0.04f, 2.6f, 0.04f}, 1 | 2 | 16 | 32);
      b.col = C4(30, 90, 190);
      b.emi = 0.15f;
      b.box({-0.32f, 2.0f, -0.03f}, {0.32f, 2.6f, 0.03f});
      b.emi = 0;
      if (!low) {
        b.col = C4(245, 245, 245);
        b.emi = 0.3f;
        b.box({-0.26f, 2.38f, 0.03f}, {0.26f, 2.5f, 0.04f}, 16);
        b.box({-0.26f, 2.38f, -0.04f}, {0.26f, 2.5f, -0.03f}, 32);
        b.emi = 0;
        b.col = snow;
        b.box({-0.33f, 2.6f, -0.04f}, {0.33f, 2.66f, 0.04f}, 1 | 2 | 4 | 16 | 32);
      }
      break;
  }
  b.xf = saved;
}
}  // namespace props

void World::addProp(const Prop& p0) {
  Prop p = p0;
  V3 c = p.type == PROP_FENCE ? (p.a + p.b) * 0.5f : p.a;
  int bx = clampf(std::floor((c.x - kRoadW * 0.5f) / kCell), 0, kBlocks - 1);
  int bz = clampf(std::floor((c.z - kRoadW * 0.5f) / kCell), 0, kBlocks - 1);
  p.block = bx + bz * kBlocks;
  props.push_back(p);
}

void World::rebuildProps(int) {
  // Built once. Every prop records the index range it occupies (per level of detail), so
  // smashing one only changes which ranges get drawn: rebuilding a block's batch (all its
  // trees) on every hit was the cabinet's crash stutter.
  const int NB = kBlocks * kBlocks;
  blockProps.assign(NB, {});
  blockDead.assign(NB, 0);
  for (int i = 0; i < (int)props.size(); i++) {
    blockProps[props[i].block].push_back(i);
    if (!props[i].alive) blockDead[props[i].block]++;
  }
  propModels.resize(NB);
  propModelsLow.resize(NB);
  const bool collectGlows = propGlowAll.empty() && propTwAll.empty();
  for (int lod = 0; lod < 2; lod++) {
    std::vector<Model>& models = lod ? propModelsLow : propModels;
    for (int k = 0; k < NB; k++) {
      gfx::destroy(models[k]);
      models[k] = Model();
      MeshBuilder b;
      for (int i : blockProps[k]) {
        Prop& p = props[i];
        p.part[lod] = (int)models[k].parts.size();
        p.first[lod] = (int)b.idx.size();
        if (lod == 0) {
          if (collectGlows) {
            p.glowFirst = (int)propGlowAll.size();
            p.twFirst = (int)propTwAll.size();
          }
          if (p.type == PROP_LAMP) props::lamp(b, collectGlows ? &propGlowAll : nullptr, p.a, p.dir, p.bow);
          else if (p.type == PROP_CANE) props::cane(b, collectGlows ? &propGlowAll : nullptr, p.a, p.h);
          else if (p.type == PROP_TREE) props::tree(b, (collectGlows && p.bow) ? &propTwAll : nullptr, p.a, p.h, p.bow, p.seed);
          else if (p.type == PROP_ITEM) props::item(b, p.kind, p.a, p.dir, false);
          else props::fence(b, p.a, p.b);
          if (collectGlows) {
            p.glowN = (int)propGlowAll.size() - p.glowFirst;
            p.twN = (int)propTwAll.size() - p.twFirst;
          }
        } else {
          if (p.type == PROP_LAMP) props::lampLow(b, p.a, p.dir, p.bow);
          else if (p.type == PROP_CANE) props::caneLow(b, p.a, p.h);
          else if (p.type == PROP_TREE) props::treeLow(b, p.a, p.h, p.bow, p.seed);
          else if (p.type == PROP_ITEM) props::item(b, p.kind, p.a, p.dir, true);
          else props::fence(b, p.a, p.b);
        }
        p.count[lod] = (int)b.idx.size() - p.first[lod];
        if (b.full()) gfx::addToModel(models[k], b, TEX_WHITE);
      }
      gfx::addToModel(models[k], b, TEX_WHITE);
    }
  }
}

static V3 sCamEye;  // set by World::draw

void World::drawProps() const {
  const float lodD2 = gfx::gQ.propLodDist * gfx::gQ.propLodDist;
  const float dd2 = gfx::gQ.drawDist * gfx::gQ.drawDist;
  for (int k = 0; k < (int)blockProps.size(); k++) {
    if (blockProps[k].empty()) continue;
    // level of detail + distance cull per block, from the near batch's bounds
    const Model& nearM = propModels[k];
    float dx = std::max(0.f, std::max(nearM.bmin.x - sCamEye.x, sCamEye.x - nearM.bmax.x));
    float dz = std::max(0.f, std::max(nearM.bmin.z - sCamEye.z, sCamEye.z - nearM.bmax.z));
    float d2 = dx * dx + dz * dz;
    if (d2 > dd2) continue;
    int lod = d2 > lodD2 ? 1 : 0;
    const Model& m = lod ? propModelsLow[k] : nearM;
    const bool allAlive = blockDead[k] == 0;
    for (int part = 0; part < (int)m.parts.size(); part++) {
      const Mesh& mesh = m.parts[part];
      if (!gfx::meshVisible(mesh)) continue;
      if (allAlive) {
        gfx::drawMesh(mesh, M4::identity());
        continue;
      }
      // draw runs of consecutive living props in one call each
      int runFirst = -1, runEnd = -1;
      for (int i : blockProps[k]) {
        const Prop& p = props[i];
        if (p.part[lod] != part) continue;
        if (!p.alive || p.count[lod] == 0) {
          if (runFirst >= 0) gfx::drawMeshRange(mesh, M4::identity(), runFirst, runEnd - runFirst);
          runFirst = -1;
          continue;
        }
        if (runFirst >= 0 && p.first[lod] == runEnd) runEnd += p.count[lod];
        else {
          if (runFirst >= 0) gfx::drawMeshRange(mesh, M4::identity(), runFirst, runEnd - runFirst);
          runFirst = p.first[lod];
          runEnd = runFirst + p.count[lod];
        }
      }
      if (runFirst >= 0) gfx::drawMeshRange(mesh, M4::identity(), runFirst, runEnd - runFirst);
    }
  }
}

void World::rebuildPropGlows() {
  // generate every prop's glow sprites once (this used to rebuild every decorated tree's
  // geometry on each smash), then upload just the living ones
  if (propGlowAll.empty() && propTwAll.empty()) {
    MeshBuilder scratch;
    for (Prop& p : props) {
      p.glowFirst = (int)propGlowAll.size();
      p.twFirst = (int)propTwAll.size();
      if (p.type == PROP_LAMP) props::lamp(scratch, &propGlowAll, p.a, p.dir, p.bow);
      else if (p.type == PROP_CANE) props::cane(scratch, &propGlowAll, p.a, p.h);
      else if (p.type == PROP_TREE && p.bow) props::tree(scratch, &propTwAll, p.a, p.h, true, p.seed);
      p.glowN = (int)propGlowAll.size() - p.glowFirst;
      p.twN = (int)propTwAll.size() - p.twFirst;
      scratch.clear();
    }
  }
  std::vector<gfx::PointVtx> g, tw;
  g.reserve(propGlowAll.size());
  tw.reserve(propTwAll.size());
  for (const Prop& p : props) {
    if (!p.alive) continue;
    g.insert(g.end(), propGlowAll.begin() + p.glowFirst, propGlowAll.begin() + p.glowFirst + p.glowN);
    tw.insert(tw.end(), propTwAll.begin() + p.twFirst, propTwAll.begin() + p.twFirst + p.twN);
  }
  std::vector<gfx::PointVtx> gPacked, twPacked;
  packPointChunks(g, gPacked, propGlowChunks);
  packPointChunks(tw, twPacked, propTwinkleChunks);
  if (!propGlow) glGenBuffers(1, &propGlow);
  glBindBuffer(GL_ARRAY_BUFFER, propGlow);
  glBufferData(GL_ARRAY_BUFFER, gPacked.size() * sizeof(gfx::PointVtx), gPacked.data(), GL_DYNAMIC_DRAW);
  propGlowN = (int)gPacked.size();
  if (!propTwinkle) glGenBuffers(1, &propTwinkle);
  glBindBuffer(GL_ARRAY_BUFFER, propTwinkle);
  glBufferData(GL_ARRAY_BUFFER, twPacked.size() * sizeof(gfx::PointVtx), twPacked.data(), GL_DYNAMIC_DRAW);
  propTwinkleN = (int)twPacked.size();
}

void World::setPropAlive(int i, bool alive) {
  Prop& p = props[i];
  if (p.alive == alive) return;
  p.alive = alive;
  if (p.block >= 0 && p.block < (int)blockDead.size()) blockDead[p.block] += alive ? -1 : 1;
  if (p.glowN || p.twN) rebuildPropGlows();
  if (p.type == PROP_LAMP) {  // the street light pool goes dark (or comes back)
    V3 h = lampHead(p);
    lp->blob(h.x, h.z, 11.f, C4(255, 175, 95), alive ? 0.75f : -0.75f);
    lp->writeArea(lightmap, h.x, h.z, 11.f);
  }
}

void World::buildTerrainLut() {
  // Pre-bake smooth terrain heightfield for fast bilinear lookups (used during generation and runtime)
  terrainLut.resize(kTerrainN * kTerrainN);
  const float span = kGrid * gridCell;
  const float step = span / (kTerrainN - 1);
  for (int j = 0; j < kTerrainN; j++) {
    float z = gridOrigin + j * step;
    for (int i = 0; i < kTerrainN; i++)
      terrainLut[j * kTerrainN + i] = terrainExact(gridOrigin + i * step, z);
  }
  terrainLutReady = true;
}

void World::buildGrid() {
  for (auto& row : gridBoxes) for (auto& c : row) c.clear();
  for (auto& row : gridCircles) for (auto& c : row) c.clear();
  for (auto& row : gridRaised) for (auto& c : row) c.clear();
  for (auto& row : gridRamps) for (auto& c : row) c.clear();
  auto cellRange = [&](float a, float b, int& i0, int& i1) {
    i0 = std::max(0, (int)std::floor((a - gridOrigin) / gridCell));
    i1 = std::min(kGrid - 1, (int)std::floor((b - gridOrigin) / gridCell));
  };
  for (int k = 0; k < (int)boxes.size(); k++) {
    int i0, i1, j0, j1;
    cellRange(boxes[k].x0, boxes[k].x1, i0, i1);
    cellRange(boxes[k].z0, boxes[k].z1, j0, j1);
    for (int j = j0; j <= j1; j++) for (int i = i0; i <= i1; i++) gridBoxes[i][j].push_back(k);
  }
  for (int k = 0; k < (int)circles.size(); k++) {
    int i0, i1, j0, j1;
    cellRange(circles[k].x - circles[k].r, circles[k].x + circles[k].r, i0, i1);
    cellRange(circles[k].z - circles[k].r, circles[k].z + circles[k].r, j0, j1);
    for (int j = j0; j <= j1; j++) for (int i = i0; i <= i1; i++) gridCircles[i][j].push_back(k);
  }
  for (int k = 0; k < (int)raised.size(); k++) {  // in index order: the first match wins
    int i0, i1, j0, j1;
    cellRange(raised[k].x0, raised[k].x1, i0, i1);
    cellRange(raised[k].z0, raised[k].z1, j0, j1);
    for (int j = j0; j <= j1; j++) for (int i = i0; i <= i1; i++) gridRaised[i][j].push_back(k);
  }
  for (int k = 0; k < (int)ramps.size(); k++) {
    Ramp& rp = ramps[k];
    rp.cs = std::cos(rp.yaw);
    rp.sn = std::sin(rp.yaw);
    float rad = 0.5f * std::sqrt(rp.w * rp.w + rp.len * rp.len) + 0.1f;
    int i0, i1, j0, j1;
    cellRange(rp.c.x - rad, rp.c.x + rad, i0, i1);
    cellRange(rp.c.z - rad, rp.c.z + rad, j0, j1);
    for (int j = j0; j <= j1; j++) for (int i = i0; i <= i1; i++) gridRamps[i][j].push_back(k);
  }
  if (!terrainLutReady) buildTerrainLut();
  groundGridReady = true;
}

static float smooth01(float e0, float e1, float x) {
  float t = saturate((x - e0) / (e1 - e0));
  return t * t * (3.f - 2.f * t);
}

static float townHills(float x, float z) {
  float s = 0.55f * std::sin(x * 0.021f + 0.7f) * std::cos(z * 0.017f - 0.4f) + 0.3f * std::sin((x + z) * 0.013f + 1.9f) +
            0.15f * std::cos((x - z) * 0.029f);
  return 5.f * (1.f + s);  // 0..~10 m, slopes up to ~11%
}

float World::terrainExact(float x, float z) const {
  float h = townHills(x, z);
  for (const FlatZone& f : flatZones) {
    float d = std::max(std::fabs(x - f.x), std::fabs(z - f.z));
    if (d < f.r1) h = f.h + (h - f.h) * smooth01(f.r0, f.r1, d);
  }
  // mountains around the town
  float mn = minCoord(), mx = maxCoord();
  float ox = std::max(std::max(mn - x, x - mx), 0.f), oz = std::max(std::max(mn - z, z - mx), 0.f);
  float dOut = std::sqrt(ox * ox + oz * oz);
  if (dOut > 30.f) {
    float n = 0.5f + 0.3f * std::sin(x * 0.023f + 1.1f) * std::cos(z * 0.019f + 0.3f) + 0.2f * std::sin((x - z) * 0.041f);
    h += smooth01(30.f, 240.f, dOut) * (14.f + 34.f * n);
  }
  // the river runs through a flat valley (its banks, riverside roads and bridges stay level)
  float rc = (blockMin(kRiverCol) + blockMax(kRiverCol)) * 0.5f;
  float hw = (blockMax(kRiverCol) - blockMin(kRiverCol)) * 0.5f + kRoadW + 1.f;
  h *= smooth01(0.f, 55.f, std::fabs(x - rc) - hw);
  return h;
}

float World::terrain(float x, float z) const {
  if (terrainLutReady) {
    const float invStep = (kTerrainN - 1) / (kGrid * gridCell);
    float fx = (x - gridOrigin) * invStep, fz = (z - gridOrigin) * invStep;
    int ix = (int)std::floor(fx), iz = (int)std::floor(fz);
    if (ix >= 0 && iz >= 0 && ix < kTerrainN - 1 && iz < kTerrainN - 1) {
      float tx = fx - ix, tz = fz - iz;
      const float* row0 = &terrainLut[iz * kTerrainN + ix];
      const float* row1 = row0 + kTerrainN;
      float h0 = row0[0] + (row0[1] - row0[0]) * tx;
      float h1 = row1[0] + (row1[1] - row1[0]) * tx;
      return h0 + (h1 - h0) * tz;
    }
  }
  return terrainExact(x, z);
}

void World::terrainAndSlope(float x, float z, float& h, float& hx, float& hz) const {
  if (terrainLutReady) {
    const float invStep = (kTerrainN - 1) / (kGrid * gridCell);
    float fx = (x - gridOrigin) * invStep, fz = (z - gridOrigin) * invStep;
    int ix = (int)std::floor(fx), iz = (int)std::floor(fz);
    if (ix >= 0 && iz >= 0 && ix < kTerrainN - 1 && iz < kTerrainN - 1) {
      float tx = fx - ix, tz = fz - iz;
      const float* row0 = &terrainLut[iz * kTerrainN + ix];
      const float* row1 = row0 + kTerrainN;
      float h00 = row0[0], h10 = row0[1], h01 = row1[0], h11 = row1[1];
      float h0 = h00 + (h10 - h00) * tx;
      float h1 = h01 + (h11 - h01) * tx;
      h = h0 + (h1 - h0) * tz;
      hx = ((h10 - h00) * (1.f - tz) + (h11 - h01) * tz) * invStep;
      hz = ((h01 - h00) * (1.f - tx) + (h11 - h10) * tx) * invStep;
      return;
    }
  }
  const float e = 0.5f;
  h = terrainExact(x, z);
  hx = (terrainExact(x + e, z) - terrainExact(x - e, z)) / (2 * e);
  hz = (terrainExact(x, z + e) - terrainExact(x, z - e)) / (2 * e);
}

float World::groundHeight(float x, float z) const {
  return terrain(x, z) + flatGround(x, z);
}

float World::flatGround(float x, float z) const {
  float h = 0;
  auto rampAt = [&](const Ramp& rp) {
    float dx = x - rp.c.x, dz = z - rp.c.z;
    float c = groundGridReady ? rp.cs : std::cos(rp.yaw), s = groundGridReady ? rp.sn : std::sin(rp.yaw);
    float lx = dx * c - dz * s, lz = dx * s + dz * c;  // world -> local (inverse of rotY)
    if (std::fabs(lx) <= rp.w / 2 && std::fabs(lz) <= rp.len / 2) {
      float t = (lz + rp.len / 2) / rp.len;
      h = std::max(h, rp.c.y + rp.h * t);
    }
  };
  int gi = (int)std::floor((x - gridOrigin) / gridCell), gj = (int)std::floor((z - gridOrigin) / gridCell);
  const bool useGrid = groundGridReady && gi >= 0 && gj >= 0 && gi < kGrid && gj < kGrid;
  if (useGrid) {
    for (int k : gridRaised[gi][gj]) {
      const Box2& r = raised[k];
      if (x >= r.x0 && x <= r.x1 && z >= r.z0 && z <= r.z1) { h = r.h; break; }
    }
  } else {
    for (const Box2& r : raised)
      if (x >= r.x0 && x <= r.x1 && z >= r.z0 && z <= r.z1) { h = r.h; break; }
  }
  for (const Bridge& b : bridges)
    if (x > b.x0 && x < b.x1 && std::fabs(z - b.z) <= b.halfW) h = std::max(h, b.h * bridgeProfile(2.f * (x - b.x0) / (b.x1 - b.x0) - 1.f));
  if (useGrid) for (int k : gridRamps[gi][gj]) rampAt(ramps[k]);
  else for (const Ramp& rp : ramps) rampAt(rp);
  return h;
}

bool World::isIce(float x, float z) const {
  for (const Circle& c : ice) {
    float dx = x - c.x, dz = z - c.z;
    if (dx * dx + dz * dz < c.r * c.r) return true;
  }
  return false;
}

bool World::collide(V3& p, float rad, V3& nrm) const {
  bool hit = false;
  V3 acc(0, 0, 0);
  const float py = p.y - terrain(p.x, p.z);
  int i0 = std::max(0, (int)std::floor((p.x - rad - gridOrigin) / gridCell)), i1 = std::min(kGrid - 1, (int)std::floor((p.x + rad - gridOrigin) / gridCell));
  int j0 = std::max(0, (int)std::floor((p.z - rad - gridOrigin) / gridCell)), j1 = std::min(kGrid - 1, (int)std::floor((p.z + rad - gridOrigin) / gridCell));
  static std::vector<int> seenB, seenC;
  seenB.clear(); seenC.clear();
  for (int j = j0; j <= j1; j++)
    for (int i = i0; i <= i1; i++) {
      for (int k : gridBoxes[i][j]) {
        if (std::find(seenB.begin(), seenB.end(), k) != seenB.end()) continue;
        seenB.push_back(k);
        const Box2& b = boxes[k];
        if (py > b.h) continue;
        float cx = clampf(p.x, b.x0, b.x1), cz = clampf(p.z, b.z0, b.z1);
        float dx = p.x - cx, dz = p.z - cz, d2 = dx * dx + dz * dz;
        if (d2 >= rad * rad) continue;
        V3 n;
        float pen;
        if (d2 > 1e-6f) {
          float d = std::sqrt(d2);
          n = V3(dx / d, 0, dz / d);
          pen = rad - d;
        } else {  // center inside the box: push out the shortest way
          float l = p.x - b.x0, r_ = b.x1 - p.x, f = p.z - b.z0, bk = b.z1 - p.z;
          float m = std::min(std::min(l, r_), std::min(f, bk));
          n = m == l ? V3(-1, 0, 0) : m == r_ ? V3(1, 0, 0) : m == f ? V3(0, 0, -1) : V3(0, 0, 1);
          pen = m + rad;
        }
        p += n * pen;
        acc += n;
        hit = true;
      }
      for (int k : gridCircles[i][j]) {
        if (std::find(seenC.begin(), seenC.end(), k) != seenC.end()) continue;
        seenC.push_back(k);
        const Circle& c = circles[k];
        if (py > 4.f) continue;
        float dx = p.x - c.x, dz = p.z - c.z, d2 = dx * dx + dz * dz, rr = rad + c.r;
        if (d2 >= rr * rr || d2 < 1e-8f) continue;
        float d = std::sqrt(d2);
        V3 n(dx / d, 0, dz / d);
        p += n * (rr - d);
        acc += n;
        hit = true;
      }
    }
  // city bounds
  float mn = minCoord() + rad, mx = maxCoord() - rad;
  if (p.x < mn) { p.x = mn; acc += V3(1, 0, 0); hit = true; }
  if (p.x > mx) { p.x = mx; acc += V3(-1, 0, 0); hit = true; }
  if (p.z < mn) { p.z = mn; acc += V3(0, 0, 1); hit = true; }
  if (p.z > mx) { p.z = mx; acc += V3(0, 0, -1); hit = true; }
  if (hit) nrm = norm(acc);
  return hit;
}

void World::draw(const gfx::Camera& cam, const gfx::Env& env) const {
  // front to back, so the Mali's early depth test rejects hidden pixels before shading them
  sCamEye = cam.eye;
  gfx::beginWorld(cam, env, true);  // lean shader for the static city on cheap GPUs
  static std::vector<std::pair<float, int>> order;
  order.clear();
  for (int i = 0; i < (int)model.parts.size(); i++) {
    const Mesh& m = model.parts[i];
    if (!gfx::meshVisible(m)) continue;
    float dx = std::max(0.f, std::max(m.bmin.x - cam.eye.x, cam.eye.x - m.bmax.x));
    float dz = std::max(0.f, std::max(m.bmin.z - cam.eye.z, cam.eye.z - m.bmax.z));
    float d2 = dx * dx + dz * dz;
    if (m.detail && d2 > gfx::gQ.detailDist * gfx::gQ.detailDist) continue;
    if (m.lod) {
      bool nearM = d2 < gfx::gQ.forestNear * gfx::gQ.forestNear;
      if (nearM != (m.lod == 1)) continue;
    }
    order.push_back({d2, i});
  }
  std::sort(order.begin(), order.end());
  if (!(gfx::gQ.skip & gfx::SKIP_STATIC))
    for (auto& o : order) gfx::drawMesh(model.parts[o.second], M4::identity());
  if (!(gfx::gQ.skip & gfx::SKIP_PROPS)) drawProps();
  if (river.x1 > river.x0) {
    float prom = 3.f;
    gfx::drawWater(cam, env, river.x0 + prom - 0.2f, river.z0, river.x1 - prom + 0.2f, river.z1, river.h, river.x0 + prom, river.x1 - prom);
  }
  gfx::beginWorld(cam, env);  // back to the general world program for vehicles, people, ...
  if (!floes.empty() && !(gfx::gQ.skip & gfx::SKIP_PROPS)) {
    // floes drift downstream (+z) and wrap around a stretch of river centred on the camera
    const float span = 360.f;
    for (const Floe& f : floes) {
      float z = cam.eye.z - span * 0.5f + std::fmod(f.z0 * span + env.time * f.speed - (cam.eye.z - span * 0.5f) + span * 64.f, span);
      if (z < river.z0 || z > river.z1) continue;
      V3 p(f.x, river.h + 0.02f + 0.04f * std::sin(env.time * 1.3f + f.z0 * 20.f), z);
      if (lenXZ(p - cam.eye) > 170.f || !cam.visible(p - V3(3, 1, 3), p + V3(3, 1, 3))) continue;
      gfx::drawModel(floeModels[f.model], M4::translate(p) * M4::rotY(f.yaw + env.time * f.spin) * M4::scale({f.scale, f.scale, f.scale}), false);
    }
  }
}

void World::drawGlows(const gfx::Camera& cam, const gfx::Env& env) const {
  gfx::drawPointChunks(cam, env, glowSteady, glowSteadyChunks.data(), (int)glowSteadyChunks.size(), true, 0.f);
  gfx::drawPointChunks(cam, env, propGlow, propGlowChunks.data(), (int)propGlowChunks.size(), true, 0.f);
  gfx::drawPointChunks(cam, env, glowTwinkle, glowTwinkleChunks.data(), (int)glowTwinkleChunks.size(), true, 1.f);
  gfx::drawPointChunks(cam, env, propTwinkle, propTwinkleChunks.data(), (int)propTwinkleChunks.size(), true, 1.f);
}

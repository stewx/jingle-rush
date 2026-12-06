// Hand-modelled (in code) hero assets: Santa's sleigh, traffic, props.
#include "world.h"

namespace models {

static const C4 kLights[] = {C4(255, 60, 50), C4(60, 255, 90), C4(70, 120, 255), C4(255, 210, 60), C4(255, 240, 220), C4(255, 90, 200)};

// Spruce built from stacked, jagged branch "skirts": each tier is a fan of drooping spikes
// (lighter at the tips, dark towards the trunk) with an irregular snow layer resting on top.
// detail 1 = hero/city trees, 0 = cheap forest backdrop.
void xmasTree(MeshBuilder& b, std::vector<gfx::PointVtx>* lights, V3 p, float h, Rng& r, bool decorated, int detail) {
  M4 saved = b.xf;
  b.emi = 0;
  // trunk
  b.col = C4(70, 45, 32);
  b.cylinder(p, h * 0.045f, h * 0.03f, h * 0.3f, 6, false);
  const int tiers = detail ? 7 : 5, spikes = detail ? 9 : 7;
  int g = r.irange(0, 18);
  C4 base(22 + g / 2, 64 + g, 46 + g / 2);  // cool, slightly blue spruce green
  V3 up(0, 1, 0);
  for (int i = 0; i < tiers; i++) {
    float t = (float)i / (tiers - 1);
    float y0 = h * (0.1f + t * 0.68f), R = h * 0.36f * (1.f - t * 0.8f) * r.range(0.92f, 1.06f), H = h * (0.3f - t * 0.08f);
    float apexY = y0 + H, rot = r.range(0, 6.283f);
    V3 apex = p + V3(r.range(-0.01f, 0.01f) * h, apexY, r.range(-0.01f, 0.01f) * h);
    C4 tierC = base.scaled(0.9f + t * 0.25f);
    // ring: tip, notch, tip, notch...
    const int M = spikes * 2;
    V3 ring[24];
    float ringR[24];
    for (int k = 0; k < M; k++) {
      float a = rot + 6.2832f * k / M;
      bool tip = (k % 2) == 0;
      float rr = tip ? R * r.range(0.9f, 1.1f) : R * r.range(0.55f, 0.68f);
      float yy = tip ? y0 - H * r.range(0.06f, 0.16f) : y0 + H * 0.16f;  // drooping tips
      ring[k] = p + V3(std::cos(a) * rr, yy, std::sin(a) * rr);
      ringR[k] = rr;
    }
    for (int k = 0; k < M; k++) {
      int k2 = (k + 1) % M;
      V3 n0 = norm(V3(ring[k].x - p.x, 0, ring[k].z - p.z) * 0.8f + up * 0.6f);
      V3 n1 = norm(V3(ring[k2].x - p.x, 0, ring[k2].z - p.z) * 0.8f + up * 0.6f);
      C4 c0 = (k % 2 == 0) ? tierC.scaled(1.25f) : tierC.scaled(0.62f);
      C4 c1 = (k2 % 2 == 0) ? tierC.scaled(1.25f) : tierC.scaled(0.62f);
      b.col = tierC.scaled(0.7f);
      uint16_t va = b.vert(apex, up, 0, 0);
      b.col = c0;
      uint16_t v0 = b.vert(ring[k], n0, 0, 0);
      b.col = c1;
      uint16_t v1 = b.vert(ring[k2], n1, 0, 0);
      b.tri(va, v1, v0);
      if (detail) {  // dark underside so the skirt reads as a solid layer from low angles
        b.col = tierC.scaled(0.35f);
        uint16_t u = b.vert(p + V3(0, y0 - H * 0.05f, 0), -up, 0, 0);
        uint16_t w0 = b.vert(ring[k], -up, 0, 0), w1 = b.vert(ring[k2], -up, 0, 0);
        b.tri(u, w0, w1);
      }
    }
    // patchy snow resting on the upper part of each spike
    b.col = C4(236, 242, 255);
    uint16_t sa = b.vert(apex + V3(0, H * 0.04f, 0), up, 0, 0);
    uint16_t first = 0, prev = 0;
    for (int k = 0; k <= M; k++) {
      int kk = k % M;
      float f = (kk % 2 == 0) ? r.range(0.5f, 0.8f) : r.range(0.35f, 0.5f);
      if (k == M) { b.tri(sa, first, prev); break; }
      V3 q = apex + (ring[kk] - apex) * f + V3(0, H * 0.035f, 0);
      b.col = (kk % 2 == 0) ? C4(240, 245, 255) : C4(205, 215, 235);
      uint16_t v = b.vert(q, norm(up * 0.9f + norm(V3(q.x - p.x, 0, q.z - p.z)) * 0.3f), 0, 0);
      if (k == 0) first = v; else b.tri(sa, v, prev);
      prev = v;
    }
    (void)ringR;
    if (decorated && lights) {
      int n = (int)(R * 6.f);
      for (int k = 0; k < n; k++) {
        float a = r.range(0, 6.283f), f = r.range(0.35f, 0.95f);
        V3 q = p + V3(std::cos(a) * R * f * 1.02f, apexY - (apexY - y0) * f, std::sin(a) * R * f * 1.02f);
        C4 c = kLights[r.next() % 6];
        lights->push_back({q.x, q.y, q.z, 0.28f + h * 0.012f, c.r, c.g, c.b, 255, r.f01()});
      }
    }
    if (decorated && detail && i < tiers - 1) {  // a couple of glossy baubles per tier
      for (int k = 0; k < 2; k++) {
        float a = r.range(0, 6.283f), f = r.range(0.75f, 0.9f);
        V3 q = p + V3(std::cos(a) * R * f, y0 + H * 0.12f, std::sin(a) * R * f);
        b.col = kLights[r.next() % 6];
        b.emi = 0.35f;
        b.boxC(q, V3(0.06f, 0.06f, 0.06f) * (0.5f + h * 0.05f));
        b.emi = 0;
      }
    }
  }
  if (decorated) {
    V3 top = p + V3(0, h * 1.0f, 0);
    b.col = C4(255, 220, 90);
    b.emi = 1;
    b.cone(top - V3(0, h * 0.03f, 0), h * 0.05f, h * 0.08f, 5);
    b.emi = 0;
    if (lights) {
      lights->push_back({top.x, top.y, top.z, h * 0.12f, 255, 230, 120, 255, 0.f});
      lights->push_back({top.x, top.y, top.z, h * 0.35f, 255, 200, 90, 60, 0.5f});
    }
  }
  b.xf = saved;
}

void snowman(MeshBuilder& b, V3 p, float s, float yaw) {
  M4 saved = b.xf;
  b.xf = saved * M4::translate(p) * M4::rotY(yaw) * M4::scale({s, s, s});
  b.emi = 0;
  b.col = C4(245, 248, 255);
  b.sphere({0, 0.55f, 0}, {0.62f, 0.58f, 0.62f}, 9, 6);
  b.sphere({0, 1.3f, 0}, {0.46f, 0.44f, 0.46f}, 9, 6);
  b.sphere({0, 1.92f, 0}, {0.33f, 0.33f, 0.33f}, 8, 6);
  b.col = C4(20, 20, 25);
  b.boxC({-0.11f, 2.0f, 0.29f}, {0.04f, 0.04f, 0.03f});
  b.boxC({0.11f, 2.0f, 0.29f}, {0.04f, 0.04f, 0.03f});
  for (int i = 0; i < 3; i++) b.boxC({0, 1.15f + i * 0.17f, 0.44f - std::fabs((float)(i - 1)) * 0.02f}, {0.04f, 0.04f, 0.03f});
  // top hat
  b.cylinder({0, 2.18f, 0}, 0.36f, 0.36f, 0.05f, 10, true);
  b.cylinder({0, 2.22f, 0}, 0.22f, 0.22f, 0.4f, 10, true);
  b.col = C4(200, 20, 30);
  b.cylinder({0, 2.24f, 0}, 0.225f, 0.225f, 0.08f, 10, false);
  // scarf
  b.cylinder({0, 1.6f, 0}, 0.34f, 0.34f, 0.14f, 10, false);
  b.boxC({0.18f, 1.45f, 0.3f}, {0.08f, 0.2f, 0.04f});
  // carrot nose
  M4 base = b.xf;
  b.xf = base * M4::translate({0, 1.92f, 0.3f}) * M4::rotX(kPi / 2);
  b.col = C4(255, 120, 20);
  b.cone({0, 0, 0}, 0.06f, 0.28f, 6);
  b.xf = base;
  // stick arms
  b.col = C4(90, 60, 40);
  b.xf = base * M4::translate({0.4f, 1.35f, 0}) * M4::rotZ(-1.0f);
  b.cylinder({0, 0, 0}, 0.03f, 0.02f, 0.65f, 4, false);
  b.xf = base * M4::translate({-0.4f, 1.35f, 0}) * M4::rotZ(1.0f);
  b.cylinder({0, 0, 0}, 0.03f, 0.02f, 0.65f, 4, false);
  b.xf = saved;
}

static std::vector<V2> scaleProfile(const std::vector<V2>& p, float s) {
  V2 c(0, 0);
  for (auto& q : p) c = c + q;
  c = c * (1.f / p.size());
  std::vector<V2> o;
  for (auto& q : p) o.push_back(c + (q - c) * s);
  return o;
}

void sleigh(Model& out) {
  MeshBuilder b;
  b.uvs = 1;
  // ---- body: classic curled sleigh silhouette extruded across X
  std::vector<V2> prof = {
      {-1.95f, 0.45f}, {1.25f, 0.45f}, {1.75f, 0.62f}, {2.05f, 0.95f}, {2.15f, 1.3f}, {2.02f, 1.58f},
      {1.78f, 1.62f}, {1.62f, 1.42f}, {1.38f, 1.08f}, {0.6f, 0.98f}, {-0.7f, 1.0f}, {-1.25f, 1.12f},
      {-1.7f, 1.52f}, {-1.98f, 1.6f}, {-2.12f, 1.3f}, {-2.08f, 0.85f}};
  b.col = C4(175, 18, 24);
  b.extrude(prof, -0.86f, 0.86f);
  // gold side plates with a red inset (reads as ornate trim from the chase cam)
  for (int s = 0; s < 2; s++) {
    float x0 = s ? 0.86f : -0.9f, x1 = s ? 0.9f : -0.86f;
    b.col = C4(235, 175, 55);
    b.emi = 0.12f;
    b.extrude(scaleProfile(prof, 1.0f), x0, x1);
    b.emi = 0;
    b.col = C4(150, 12, 18);
    float y0 = s ? 0.9f : -0.92f, y1 = s ? 0.92f : -0.9f;
    b.extrude(scaleProfile(prof, 0.82f), y0, y1);
    // scroll ornaments
    b.col = C4(240, 185, 60);
    b.emi = 0.2f;
    M4 sv = b.xf;
    b.xf = M4::translate({s ? 0.93f : -0.93f, 1.15f, 1.55f}) * M4::rotY(kPi / 2);
    b.torus({0, 0, 0}, 0.22f, 0.05f, 10, 4);
    b.xf = M4::translate({s ? 0.93f : -0.93f, 1.25f, -1.75f}) * M4::rotY(kPi / 2);
    b.torus({0, 0, 0}, 0.18f, 0.05f, 10, 4);
    b.xf = sv;
    b.emi = 0;
  }
  // gold rim along the top of the back rest
  b.col = C4(240, 185, 60);
  b.emi = 0.15f;
  b.box({-0.92f, 1.55f, -2.05f}, {0.92f, 1.66f, -1.85f});
  b.box({-0.92f, 0.98f, -0.75f}, {0.92f, 1.05f, 1.4f}, 4 | 1 | 2);
  b.emi = 0;
  // ---- runners (gold), with curled fronts
  for (int s = 0; s < 2; s++) {
    float x = s ? 0.72f : -0.72f;
    b.col = C4(230, 170, 50);
    b.emi = 0.1f;
    b.box({x - 0.07f, 0.02f, -2.2f}, {x + 0.07f, 0.12f, 1.55f});
    // curl
    V2 prev(1.55f, 0.07f);
    for (int i = 1; i <= 8; i++) {
      float a = -kPi / 2 + i * (kPi * 1.15f / 8);
      V2 c(1.55f, 0.55f);
      V2 q(c.x + std::cos(a) * 0.5f, c.y + std::sin(a) * 0.48f);
      V2 mid = (prev + q) * 0.5f;
      float L = len(q - prev), ang = std::atan2(q.y - prev.y, q.x - prev.x);
      M4 sv = b.xf;
      b.xf = M4::translate({x, mid.y, mid.x}) * M4::rotX(-ang);
      b.boxC({0, 0, 0}, {0.07f, 0.05f, L * 0.5f + 0.02f});
      b.xf = sv;
      prev = q;
    }
    for (float z : {-1.6f, -0.3f, 1.0f}) b.box({x - 0.05f, 0.1f, z - 0.06f}, {x + 0.05f, 0.5f, z + 0.06f}, 1 | 2 | 16 | 32);
    b.emi = 0;
  }
  // ---- tail lights + wreath on the back
  b.col = C4(255, 40, 30);
  b.emi = 1;
  b.sphere({-0.62f, 0.78f, -2.08f}, {0.14f, 0.14f, 0.06f}, 8, 4);
  b.sphere({0.62f, 0.78f, -2.08f}, {0.14f, 0.14f, 0.06f}, 8, 4);
  // reverse-light lenses (the white glow is added while backing up)
  b.col = C4(235, 235, 225);
  b.emi = 0.35f;
  b.sphere({-0.4f, 0.55f, -2.08f}, {0.09f, 0.09f, 0.05f}, 6, 3);
  b.sphere({0.4f, 0.55f, -2.08f}, {0.09f, 0.09f, 0.05f}, 6, 3);
  b.emi = 0;
  {
    M4 sv = b.xf;
    b.xf = M4::translate({0, 1.1f, -2.12f}) * M4::rotY(kPi);
    b.col = C4(25, 110, 45);
    b.torus({0, 0, 0}, 0.34f, 0.12f, 12, 6);
    b.col = C4(220, 20, 30);
    b.emi = 0.15f;
    b.boxC({0, -0.3f, 0.12f}, {0.16f, 0.09f, 0.05f});
    b.boxC({-0.13f, -0.42f, 0.12f}, {0.05f, 0.12f, 0.04f});
    b.boxC({0.13f, -0.42f, 0.12f}, {0.05f, 0.12f, 0.04f});
    // berries
    b.emi = 0.4f;
    for (int i = 0; i < 6; i++) {
      float a = i * 1.05f + 0.3f;
      b.sphere({std::cos(a) * 0.34f, std::sin(a) * 0.34f, 0.12f}, {0.05f, 0.05f, 0.05f}, 5, 3);
    }
    b.emi = 0;
    b.xf = sv;
  }
  // ---- Santa
  V3 S(0, 0, -0.15f);
  b.col = C4(200, 20, 30);
  b.sphere(S + V3(0, 1.55f, 0), {0.52f, 0.58f, 0.46f}, 10, 7);  // body
  b.col = C4(25, 20, 20);
  b.cylinder(S + V3(0, 1.3f, 0), 0.5f, 0.5f, 0.14f, 10, false);  // belt
  b.col = C4(240, 190, 60);
  b.emi = 0.3f;
  b.boxC(S + V3(0, 1.37f, 0.48f), {0.1f, 0.08f, 0.03f});
  b.emi = 0;
  b.col = C4(245, 245, 245);
  b.cylinder(S + V3(0, 1.98f, 0), 0.3f, 0.3f, 0.1f, 10, false);  // fur collar
  b.col = C4(240, 190, 160);
  b.sphere(S + V3(0, 2.22f, 0.02f), {0.23f, 0.25f, 0.23f}, 9, 6);  // head
  b.col = C4(250, 250, 250);
  b.sphere(S + V3(0, 2.08f, 0.1f), {0.26f, 0.24f, 0.2f}, 8, 5);  // beard
  // hat (slumped backward)
  {
    M4 sv = b.xf;
    b.xf = M4::translate(S + V3(0, 2.34f, -0.02f)) * M4::rotX(-0.55f);
    b.col = C4(200, 20, 30);
    b.cone({0, 0, 0}, 0.24f, 0.52f, 10);
    b.col = C4(250, 250, 250);
    b.cylinder({0, -0.04f, 0}, 0.27f, 0.27f, 0.12f, 10, true);
    b.sphere({0, 0.55f, 0}, {0.1f, 0.1f, 0.1f}, 6, 4);
    b.xf = sv;
  }
  // arms: shoulder -> elbow hanging at his side -> forearm forward, mittens on the wheel rim
  // at ten and two. (Was one straight tube per arm that ended in mid-air above the wheel.)
  {
    const V3 wheelC(0, 1.55f, 0.55f);
    const float wheelTilt = -0.6f;
    auto limb = [&](V3 a, V3 c, float r0, float r1) {  // tapered tube from a to c
      V3 d = c - a;
      float L = len(d);
      V3 y = d * (1.f / L);
      V3 x = norm(cross(y, std::fabs(y.y) < 0.9f ? V3(0, 1, 0) : V3(1, 0, 0)));
      V3 z = cross(x, y);
      M4 m = M4::identity();
      m.m[0] = x.x; m.m[1] = x.y; m.m[2] = x.z;
      m.m[4] = y.x; m.m[5] = y.y; m.m[6] = y.z;
      m.m[8] = z.x; m.m[9] = z.y; m.m[10] = z.z;
      m.m[12] = a.x; m.m[13] = a.y; m.m[14] = a.z;
      M4 sv = b.xf;
      b.xf = sv * m;
      b.cylinder({0, 0, 0}, r0, r1, L, 7, false);
      b.xf = sv;
    };
    for (int s = 0; s < 2; s++) {
      float sx = s ? 1.f : -1.f;
      V3 shoulder = S + V3(0.4f * sx, 1.86f, 0.02f);
      V3 elbow = S + V3(0.56f * sx, 1.48f, 0.27f);
      // grip point on the rim (wheel local (+-0.19, 0.15) rotated by the wheel's tilt)
      V3 gl(0.19f * sx, 0.15f, 0);
      V3 grip = wheelC + V3(gl.x, gl.y * std::cos(wheelTilt), gl.y * std::sin(wheelTilt)) + V3(0, 0, -0.02f);
      V3 wrist = grip + norm(elbow - grip) * 0.13f;
      b.col = C4(200, 20, 30);
      b.sphere(shoulder, {0.15f, 0.15f, 0.15f}, 7, 5);  // round shoulder
      limb(shoulder, elbow, 0.14f, 0.12f);                // upper arm
      b.sphere(elbow, {0.12f, 0.12f, 0.12f}, 6, 4);       // elbow
      limb(elbow, wrist, 0.12f, 0.1f);                    // forearm
      b.col = C4(245, 245, 245);
      limb(wrist + norm(elbow - grip) * 0.05f, wrist - norm(elbow - grip) * 0.02f, 0.125f, 0.125f);  // fur cuff
      b.col = C4(25, 22, 22);
      b.sphere(grip, {0.095f, 0.085f, 0.1f}, 6, 4);       // mitten wrapped on the rim
      b.sphere(grip + V3(-0.05f * sx, 0.05f, 0.02f), {0.045f, 0.04f, 0.05f}, 5, 3);  // thumb
    }
  }
  {
    M4 sv = b.xf;
    b.xf = M4::translate({0, 1.55f, 0.55f}) * M4::rotX(-0.6f);
    b.col = C4(240, 185, 60);
    b.emi = 0.2f;
    b.torus({0, 0, 0}, 0.24f, 0.035f, 12, 4);
    b.emi = 0;
    b.xf = sv;
  }
  // big toy sack behind santa (presents themselves are separate so the load can shrink)
  b.col = C4(120, 70, 40);
  b.sphere({0, 1.4f, -1.45f}, {0.62f, 0.45f, 0.42f}, 9, 6);
  gfx::addToModel(out, b, TEX_WHITE);
}

void car(Model& out, int variant) {
  MeshBuilder b;
  const C4 cols[] = {C4(245, 190, 20), C4(40, 80, 180), C4(60, 140, 70), C4(190, 30, 35), C4(225, 228, 235), C4(110, 60, 140)};
  C4 c = cols[variant % 6];
  bool van = variant == 2;
  float L = van ? 2.4f : 2.2f, W = 0.92f;
  b.col = c;
  b.box({-W, 0.32f, -L}, {W, 0.95f, L});
  // hood slope (front) and trunk
  float cab0 = van ? -L + 0.2f : -1.25f, cab1 = van ? L - 0.9f : 0.85f, roofY = van ? 2.05f : 1.6f;
  b.col = C4(45, 60, 90);
  b.emi = 0.06f;
  b.box({-W + 0.08f, 0.95f, cab0}, {W - 0.08f, roofY - 0.08f, cab1}, 1 | 2 | 16 | 32);
  b.emi = 0;
  b.col = c;
  b.box({-W + 0.05f, roofY - 0.1f, cab0 - 0.05f}, {W - 0.05f, roofY, cab1 + 0.05f}, 63);
  // pillars
  for (float z : {cab0, cab1})
    for (float x : {-W + 0.06f, W - 0.14f}) b.box({x, 0.95f, z - 0.06f}, {x + 0.08f, roofY - 0.1f, z + 0.06f}, 1 | 2 | 16 | 32);
  // snow on the roof
  b.col = C4(240, 245, 255);
  b.box({-W + 0.15f, roofY, cab0 + 0.1f}, {W - 0.15f, roofY + 0.12f, cab1 - 0.1f}, 1 | 2 | 4 | 16 | 32);
  // bumpers
  b.col = C4(60, 60, 70);
  b.box({-W - 0.02f, 0.28f, L - 0.05f}, {W + 0.02f, 0.5f, L + 0.12f});
  b.box({-W - 0.02f, 0.28f, -L - 0.12f}, {W + 0.02f, 0.5f, -L + 0.05f});
  // lights
  b.col = C4(255, 250, 220);
  b.emi = 1;
  b.box({-W + 0.1f, 0.62f, L}, {-W + 0.45f, 0.82f, L + 0.04f});
  b.box({W - 0.45f, 0.62f, L}, {W - 0.1f, 0.82f, L + 0.04f});
  b.col = C4(255, 30, 25);
  b.box({-W + 0.1f, 0.62f, -L - 0.04f}, {-W + 0.4f, 0.82f, -L});
  b.box({W - 0.4f, 0.62f, -L - 0.04f}, {W - 0.1f, 0.82f, -L});
  b.emi = 0;
  if (variant == 0) {  // taxi roof sign + checker stripe
    b.col = C4(255, 240, 150);
    b.emi = 0.9f;
    b.box({-0.35f, roofY + 0.12f, -0.2f}, {0.35f, roofY + 0.38f, 0.2f});
    b.emi = 0;
    for (int i = 0; i < 12; i++) {
      b.col = (i % 2) ? C4(20, 20, 20) : C4(240, 240, 240);
      float z = -1.8f + i * 0.3f;
      b.box({W, 0.7f, z}, {W + 0.01f, 0.8f, z + 0.3f}, 1);
      b.box({-W - 0.01f, 0.7f, z}, {-W, 0.8f, z + 0.3f}, 2);
    }
  }
  // wheels
  b.col = C4(25, 25, 30);
  for (float z : {-L + 0.65f, L - 0.65f})
    for (int s = 0; s < 2; s++) {
      M4 sv = b.xf;
      b.xf = M4::translate({s ? W - 0.1f : -W + 0.1f, 0.34f, z}) * M4::rotZ(kPi / 2);
      b.cylinder({0, -0.14f, 0}, 0.34f, 0.34f, 0.28f, 10, true);
      b.xf = sv;
    }
  gfx::addToModel(out, b, TEX_WHITE);
}

void arrow(Model& out, C4 col) {
  MeshBuilder b;
  std::vector<V2> prof = {{-1.1f, -0.32f}, {0.15f, -0.32f}, {0.15f, -0.8f}, {1.3f, 0}, {0.15f, 0.8f}, {0.15f, 0.32f}, {-1.1f, 0.32f}};
  b.xf = M4::rotZ(-kPi / 2);
  b.col = col;
  b.emi = 0.75f;
  b.extrude(prof, -0.18f, 0.18f);
  // darker outline layer underneath for readability
  b.col = col.scaled(0.35f);
  b.emi = 0.2f;
  b.xf = M4::translate({0, -0.05f, 0}) * M4::rotZ(-kPi / 2);
  b.extrude(scaleProfile(prof, 1.12f), -0.12f, 0.12f);
  gfx::addToModel(out, b, TEX_WHITE);
}

void gift(Model& out, int v) {
  MeshBuilder b;
  const C4 box[] = {C4(200, 25, 35), C4(30, 140, 60), C4(40, 90, 200), C4(240, 240, 240), C4(150, 60, 170)};
  const C4 rib[] = {C4(255, 210, 70), C4(220, 30, 40), C4(255, 210, 70), C4(220, 30, 40), C4(255, 210, 70)};
  float s = 0.5f;
  b.col = box[v % 5];
  b.emi = 0.06f;
  b.box({-s, 0, -s}, {s, 2 * s, s});
  b.col = rib[v % 5];
  b.emi = 0.25f;
  b.box({-s - 0.02f, -0.01f, -0.09f}, {s + 0.02f, 2 * s + 0.02f, 0.09f});
  b.box({-0.09f, -0.01f, -s - 0.02f}, {0.09f, 2 * s + 0.02f, s + 0.02f});
  M4 sv = b.xf;
  b.xf = M4::translate({0, 2 * s + 0.12f, 0}) * M4::rotY(0.6f);
  b.torus({-0.14f, 0, 0}, 0.13f, 0.045f, 8, 4);
  b.torus({0.14f, 0, 0}, 0.13f, 0.045f, 8, 4);
  b.xf = sv;
  gfx::addToModel(out, b, TEX_WHITE);
}

void elf(Model& out, C4 coat) {
  MeshBuilder b;
  b.col = C4(40, 30, 25);
  b.box({-0.16f, 0, -0.08f}, {-0.04f, 0.38f, 0.08f});
  b.box({0.04f, 0, -0.08f}, {0.16f, 0.38f, 0.08f});
  b.col = coat;
  b.cylinder({0, 0.35f, 0}, 0.27f, 0.18f, 0.5f, 8, true);
  b.col = C4(240, 200, 60);
  b.cylinder({0, 0.5f, 0}, 0.25f, 0.25f, 0.06f, 8, false);
  b.col = C4(240, 195, 165);
  b.sphere({0, 1.02f, 0}, {0.17f, 0.18f, 0.17f}, 8, 5);
  b.cone({0.17f, 1.06f, 0}, 0.04f, 0.12f, 4);
  b.cone({-0.17f, 1.06f, 0}, 0.04f, 0.12f, 4);
  b.col = coat.r > coat.g ? C4(30, 130, 60) : C4(200, 25, 35);
  M4 sv = b.xf;
  b.xf = M4::translate({0, 1.12f, 0}) * M4::rotX(-0.35f);
  b.cone({0, 0, 0}, 0.18f, 0.45f, 8);
  b.col = C4(250, 250, 250);
  b.sphere({0, 0.47f, 0}, {0.06f, 0.06f, 0.06f}, 5, 3);
  b.xf = sv;
  gfx::addToModel(out, b, TEX_WHITE);
}

// Townsfolk in winter clothes. Variants differ in coat, skin, headwear, scarf, bags; odd
// variants >= 6 are children (scaled down).
void person(Model& out, int v) {
  Rng r(9001 + v * 7919);
  MeshBuilder b;
  const C4 coats[] = {C4(150, 30, 35), C4(30, 60, 110), C4(60, 90, 50), C4(110, 80, 50), C4(70, 70, 80), C4(200, 170, 120), C4(140, 60, 120), C4(35, 120, 140)};
  const C4 skins[] = {C4(245, 205, 175), C4(220, 170, 130), C4(175, 120, 85), C4(120, 80, 55), C4(235, 190, 160)};
  const C4 knit[] = {C4(220, 30, 40), C4(240, 240, 240), C4(40, 140, 70), C4(250, 200, 50), C4(60, 110, 220), C4(230, 120, 170)};
  const C4 hairs[] = {C4(40, 30, 25), C4(110, 70, 35), C4(200, 160, 90), C4(170, 170, 175), C4(90, 40, 25)};
  C4 coat = coats[v % 8], skin = skins[r.next() % 5], k1 = knit[r.next() % 6], k2 = knit[r.next() % 6], hair = hairs[r.next() % 5];
  bool child = v >= 6;
  float s = child ? 0.62f : 1.f;
  b.xf = M4::scale({s, s, s});
  // boots + trousers
  b.col = C4(35, 30, 30);
  b.box({-0.19f, 0, -0.1f}, {-0.03f, 0.14f, 0.16f});
  b.box({0.03f, 0, -0.1f}, {0.19f, 0.14f, 0.16f});
  b.col = r.chance(0.5f) ? C4(40, 45, 70) : C4(55, 50, 50);
  b.box({-0.17f, 0.14f, -0.08f}, {-0.04f, 0.8f, 0.08f});
  b.box({0.04f, 0.14f, -0.08f}, {0.17f, 0.8f, 0.08f});
  // long winter coat with buttons
  b.col = coat;
  b.cylinder({0, 0.62f, 0}, 0.28f, 0.22f, 0.85f, 10, true);
  b.col = coat.scaled(0.6f);
  for (int i = 0; i < 3; i++) b.boxC({0, 0.85f + i * 0.17f, 0.25f - i * 0.01f}, {0.025f, 0.025f, 0.02f});
  // arms (one maybe carrying a shopping bag or a gift)
  b.col = coat;
  b.xf = M4::scale({s, s, s}) * M4::translate({0.3f, 1.43f, 0}) * M4::rotZ(0.12f);
  b.cylinder({0, -0.62f, 0}, 0.065f, 0.08f, 0.62f, 6, false);
  b.xf = M4::scale({s, s, s}) * M4::translate({-0.3f, 1.43f, 0}) * M4::rotZ(-0.12f);
  b.cylinder({0, -0.62f, 0}, 0.065f, 0.08f, 0.62f, 6, false);
  b.xf = M4::scale({s, s, s});
  b.col = C4(30, 30, 35);  // mittens
  b.sphere({0.38f, 0.8f, 0}, {0.07f, 0.08f, 0.07f}, 5, 3);
  b.sphere({-0.38f, 0.8f, 0}, {0.07f, 0.08f, 0.07f}, 5, 3);
  int carry = r.irange(0, 2);
  if (carry == 1 && !child) {  // shopping bag
    b.col = knit[r.next() % 6];
    b.box({0.33f, 0.4f, -0.14f}, {0.45f, 0.75f, 0.14f});
    b.col = C4(230, 230, 230);
    b.box({0.37f, 0.75f, -0.06f}, {0.41f, 0.82f, 0.06f});
  } else if (carry == 2) {  // wrapped present held in front
    b.col = knit[r.next() % 6];
    b.box({-0.18f, 0.85f, 0.22f}, {0.18f, 1.15f, 0.5f});
    b.col = C4(255, 215, 80);
    b.box({-0.19f, 0.84f, 0.34f}, {0.19f, 1.16f, 0.38f});
  }
  // scarf with a hanging tail
  b.col = k1;
  b.cylinder({0, 1.44f, 0}, 0.17f, 0.17f, 0.12f, 10, true);
  b.box({0.06f, 1.12f, 0.17f}, {0.15f, 1.44f, 0.21f});
  // head
  b.col = skin;
  b.cylinder({0, 1.5f, 0}, 0.07f, 0.07f, 0.06f, 6, false);
  b.sphere({0, 1.68f, 0}, {0.15f, 0.17f, 0.15f}, 9, 6);
  b.col = C4(255, 140, 120);  // rosy nose
  b.sphere({0, 1.67f, 0.15f}, {0.03f, 0.03f, 0.03f}, 4, 3);
  b.col = hair;
  b.sphere({0, 1.72f, -0.03f}, {0.155f, 0.15f, 0.15f}, 8, 5);
  int hat = r.irange(0, 3);
  if (hat == 0 || child) {  // knitted bobble hat
    b.col = k2;
    b.cylinder({0, 1.74f, 0}, 0.16f, 0.12f, 0.14f, 10, true);
    b.col = k1;
    b.cylinder({0, 1.72f, 0}, 0.165f, 0.165f, 0.05f, 10, false);
    b.col = C4(250, 250, 250);
    b.sphere({0, 1.92f, 0}, {0.06f, 0.06f, 0.06f}, 5, 4);
  } else if (hat == 1) {  // earmuffs
    b.col = k2;
    b.sphere({0.15f, 1.68f, 0}, {0.05f, 0.07f, 0.07f}, 6, 4);
    b.sphere({-0.15f, 1.68f, 0}, {0.05f, 0.07f, 0.07f}, 6, 4);
    b.col = C4(40, 40, 45);
    b.box({-0.15f, 1.83f, -0.02f}, {0.15f, 1.86f, 0.02f});
  } else if (hat == 2) {  // santa hat
    b.col = C4(210, 25, 35);
    M4 sv = b.xf;
    b.xf = sv * M4::translate({0, 1.76f, 0}) * M4::rotX(-0.4f);
    b.cone({0, 0, 0}, 0.15f, 0.32f, 8);
    b.col = C4(250, 250, 250);
    b.sphere({0, 0.33f, 0}, {0.05f, 0.05f, 0.05f}, 5, 3);
    b.xf = sv;
    b.cylinder({0, 1.74f, 0}, 0.165f, 0.165f, 0.06f, 10, false);
  } else {  // flat cap
    b.col = C4(90, 80, 70);
    b.cylinder({0, 1.78f, 0}, 0.16f, 0.15f, 0.07f, 10, true);
    b.box({-0.11f, 1.78f, 0.1f}, {0.11f, 1.8f, 0.24f});
  }
  gfx::addToModel(out, b, TEX_WHITE);
}

}  // namespace models

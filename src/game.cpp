// Jingle Rush - gameplay, camera, effects and HUD.
#include "game.h"
#include "world.h"
#include "ui.h"
#include "audio.h"
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

using namespace city;

namespace {

// ------------------------------------------------------------------ tuning
const float kStartTime = 120.f;
const float kSleighR = 1.4f;
const float kMaxSpeed = 34.f;      // m/s (~122 km/h)
const float kBoostSpeed = 46.f;    // m/s (~165 km/h)
const float kGravity = 30.f;
const int kLoad = 5;               // presents per trip
// Traffic: a pool kept within ~200 m of the sleigh (far cars are recycled to roads near you,
// out of sight), so the streets around you stay busy without simulating the whole town.
const int kNumCars = 28;
const float kCarNearLod = 50.f;  // full detail closer than this
using namespace models;  // car types and extras
struct CarVariant { int type; C4 paint; int extras; int weight; };
const CarVariant kCarVariants[] = {
    {CAR_TAXI, C4(245, 190, 20), 0, 3},
    {CAR_SEDAN, C4(185, 28, 35), CARX_WREATH, 3},
    {CAR_SEDAN, C4(40, 80, 180), 0, 3},
    {CAR_SEDAN, C4(225, 228, 235), CARX_TREE, 2},
    {CAR_SEDAN, C4(155, 160, 170), 0, 3},
    {CAR_HATCH, C4(50, 135, 75), 0, 3},
    {CAR_HATCH, C4(225, 110, 30), CARX_WREATH, 2},
    {CAR_HATCH, C4(30, 140, 150), 0, 2},
    {CAR_SUV, C4(40, 42, 50), CARX_TREE, 2},
    {CAR_SUV, C4(110, 60, 140), 0, 2},
    {CAR_SUV, C4(230, 215, 170), CARX_WREATH, 2},
    {CAR_VAN, C4(235, 235, 240), 0, 2},
    {CAR_VAN, C4(180, 30, 35), 0, 2},
    {CAR_PICKUP, C4(170, 30, 35), 0, 2},
    {CAR_PICKUP, C4(45, 85, 140), CARX_TREE, 2},
};
const int kCarVariantN = sizeof(kCarVariants) / sizeof(kCarVariants[0]);
const float kDeliverRadius = 11.f;
const float kDeliverSpeed = 16.f;  // must slow below this to drop off

// ------------------------------------------------------------------ state
World world;
Model mSleigh, mCarNear[kCarVariantN][3], mCarFar[kCarVariantN], mArrow, mArrowGold, mGift[5], mElf[3], mSnowman;
Model mPerson[8];
// pedestrian model index: 0..2 elves, 3..10 townsfolk
const Model& pedModel(int m) { return m < 3 ? mElf[m] : mPerson[m - 3]; }
Model mLampPole, mCaneChunk, mPlank, mPost, mItem[ITEM_COUNT];  // debris pieces
gfx::Camera cam;
gfx::Env env;
Rng rng(20261224);

struct Particle { V3 p, v; float life, maxLife, size, grav, drag; C4 c; bool add; };
std::vector<Particle> parts;
std::vector<gfx::PointVtx> ptsAdd, ptsAlpha, dynGlow;
struct Flake { V3 p; float s, ph, sn, cs; };
std::vector<Flake> flakes;
std::vector<gfx::FxVtx> fxShadow, fxGlow, fxRing, fxBeam;
float boostFlare = 0;  // 1 right when a boost starts, fades out (bigger flames)

struct Sleigh {
  V3 pos, vel;
  float yaw = 0, yawRate = 0;
  bool grounded = true;
  float airTime = 0, groundVy = 0;
  float boost = 1;  // meter 0..1
  bool boosting = false;
  float lean = 0, pitch = 0, bob = 0;
  float drift = 0;  // 0..1 visual/audio drift amount
  float hitCool = 0;
} sl;

struct Car {
  V3 pos;
  float yaw = 0, speed = 0, cruise = 12;
  int ni = 0, nj = 0, dir = 0;  // heading towards node (ni,nj) in direction dir
  V3 target;
  bool toEntry = false;
  int model = 0;      // index into kCarVariants
  float lane = 4.f;   // offset right of the road centre (two lanes each way)
  int damage = 0;     // 0 clean, 1 dented, 2 wrecked (smokes)
  float smokeT = 0;
  float honkCool = 0, bump = 0, nearCool = 0;
  V3 knock;
};
std::vector<Car> cars;

struct Elf { V3 home, pos, vel; float yaw = 0, cool = 0, wander = 0; int model = 0; bool air = false; };
std::vector<Elf> elves;

struct Snowman { V3 pos; float yaw = 0; bool alive = true; float respawn = 0; };
std::vector<Snowman> snowmen;

struct Popup { std::string text; float t = 0, life = 1.5f; C4 top, bottom; float size = 80; };
std::vector<Popup> bigPops;
std::vector<Popup> tipPops;

struct Toss { V3 a, b; float t = 0; int model = 0; bool active = false; };

// Flying wreckage from smashed props. ext = local half-extent used for ground contact.
struct Debris {
  const Model* m = nullptr;
  V3 p, v, ang, angVel, ext;
  float life = 6, sparks = 0, scale = 1;
  V3 sparkLocal;
  bool rest = false;
  bool topple = false;  // trees: pivot at the base and fall over
};
std::vector<Debris> debris;
struct Flash { V3 p; float t, life, size; C4 c; };
std::vector<Flash> flashes;
std::vector<Toss> tosses;

Model mTree[2], mSnowPart[6];
struct Skater { V3 c; float r, a, w, spin = 0; int model; };
std::vector<Skater> skaters;

// ---- GPS: shortest path over the road graph towards the current target
float navDist[kNodes * kNodes];
int navNext[kNodes * kNodes];  // next node towards the target, -1 = target is on an edge of this node
std::vector<V3> route;          // sleigh -> intersections -> target
float routeLen = 0;
enum { NAV_STRAIGHT, NAV_LEFT, NAV_RIGHT, NAV_UTURN, NAV_ARRIVE };
struct NavHint { int kind = NAV_STRAIGHT; float dist = 0; } navHint;

enum Phase { PH_TITLE, PH_COUNTDOWN, PH_PLAY, PH_OVER };
struct GameState {
  Phase phase = PH_TITLE;
  float phaseT = 0;
  float timeLeft = kStartTime;
  long score = 0;
  int batch = 0, total = 0;
  int target = -1;
  bool toWorkshop = false;
  float tgtTime = 0, tgtMax = 1;
  float comboT = 0;
  int combo = 0;
  float driftTime = 0, driftTip = 0;
  float shake = 0, flash = 0, flashR = 1, flashG = 1, flashB = 1;
  int best = 0;
  bool paused = false, debug = false, newBest = false;
  int lastBeep = -1;
  float arrowYaw = 0;
  float fps = 60;
  float time = 0;
  float camYaw = 0;
  float speedKmh = 0;
  float boostLines = 0;
  float titleT = 0;
} G;

// ------------------------------------------------------------------ helpers
V3 fwdOf(float yaw) { return V3(std::sin(yaw), 0, std::cos(yaw)); }
V3 rightOf(float yaw) { return V3(-std::cos(yaw), 0, std::sin(yaw)); }  // = cross(forward, up): screen-right in the chase cam
float yawOf(V3 d) { return std::atan2(d.x, d.z); }
V3 nodePos(int i, int j) { return V3(line(i), 0, line(j)); }
int clampi(int v, int a, int b) { return v < a ? a : (v > b ? b : v); }

const Spot& targetSpot() { return G.toWorkshop ? world.workshop : world.spots[G.target]; }

void spawn(V3 p, V3 v, float life, float size, C4 c, bool add, float grav = 0, float drag = 0) {
  if (parts.size() > 2200) return;
  if (gfx::gQ.fxScale < 1.f && rng.f01() > gfx::gQ.fxScale) return;  // cheap GPUs: thinner bursts
  Particle q;
  q.p = p; q.v = v; q.life = q.maxLife = life; q.size = size; q.c = c; q.add = add; q.grav = grav; q.drag = drag;
  parts.push_back(q);
}

void burst(V3 p, int n, float speed, float size, bool add, bool confetti) {
  static const C4 conf[] = {C4(255, 60, 60), C4(60, 255, 100), C4(80, 140, 255), C4(255, 220, 60), C4(255, 255, 255), C4(255, 90, 220)};
  for (int i = 0; i < n; i++) {
    V3 d = norm(V3(rng.range(-1, 1), rng.range(0.2f, 1.2f), rng.range(-1, 1)));
    C4 c = confetti ? conf[rng.next() % 6] : C4(240, 245, 255, 220);
    spawn(p, d * (speed * rng.range(0.4f, 1.f)), rng.range(0.6f, 1.3f), size * rng.range(0.6f, 1.2f), c, add, confetti ? 9.f : 6.f, 1.2f);
  }
}

void popBig(const std::string& s, C4 top, C4 bottom, float size = 92, float life = 1.6f) {
  Popup p; p.text = s; p.top = top; p.bottom = bottom; p.size = size; p.life = life;
  bigPops.push_back(p);
}
void popTip(const std::string& s, C4 col) {
  Popup p; p.text = s; p.top = col; p.bottom = col.scaled(0.8f); p.size = 40; p.life = 1.4f;
  tipPops.push_back(p);
  if (tipPops.size() > 4) tipPops.erase(tipPops.begin());
}
void addPoints(int pts, const char* label) {
  // style combo: tips chained within 3 seconds stack a multiplier
  if (G.comboT > 0) G.combo = std::min(G.combo + 1, 9); else G.combo = 1;
  G.comboT = 3.f;
  int v = pts * G.combo;
  G.score += v;
  char buf[64];
  if (G.combo > 1) snprintf(buf, sizeof buf, "%s +%d  x%d", label, v, G.combo);
  else snprintf(buf, sizeof buf, "%s +%d", label, v);
  popTip(buf, C4(255, 230, 90));
  audio::play(SFX_BONUS, 0.8f, 1.f + G.combo * 0.06f);
}

std::string pointsText(long v) {
  char d[32];
  snprintf(d, sizeof d, "%ld", v < 0 ? 0 : v);
  std::string s = d, out;
  int n = (int)s.size();
  for (int i = 0; i < n; i++) {
    out += s[i];
    if ((n - i - 1) % 3 == 0 && i != n - 1) out += ',';
  }
  return out;
}

// segment-vs-buildings line of sight (2D)
bool los(V3 a, V3 b) {
  for (const Box2& bx : world.boxes) {
    if (bx.h < 3) continue;
    float tmin = 0, tmax = 1;
    float d[2] = {b.x - a.x, b.z - a.z}, o[2] = {a.x, a.z}, mn[2] = {bx.x0 - 1, bx.z0 - 1}, mx[2] = {bx.x1 + 1, bx.z1 + 1};
    bool miss = false;
    for (int k = 0; k < 2 && !miss; k++) {
      if (std::fabs(d[k]) < 1e-5f) { if (o[k] < mn[k] || o[k] > mx[k]) miss = true; continue; }
      float t1 = (mn[k] - o[k]) / d[k], t2 = (mx[k] - o[k]) / d[k];
      if (t1 > t2) std::swap(t1, t2);
      tmin = std::max(tmin, t1); tmax = std::min(tmax, t2);
      if (tmin > tmax) miss = true;
    }
    if (!miss) return false;
  }
  return true;
}

// Dijkstra from the target outwards (81 nodes: brute force is plenty fast).
void navField() {
  const int N = kNodes * kNodes;
  bool done[N];
  for (int i = 0; i < N; i++) { navDist[i] = 1e9f; navNext[i] = -2; done[i] = false; }
  const Spot& s = targetSpot();
  if (s.na < 0) return;
  navDist[s.na] = lenXZ(s.pos - world.nodePos(s.na));
  navNext[s.na] = -1;
  float db = lenXZ(s.pos - world.nodePos(s.nb));
  if (db < navDist[s.nb]) { navDist[s.nb] = db; navNext[s.nb] = -1; }
  for (;;) {
    int u = -1;
    float bd = 1e9f;
    for (int i = 0; i < N; i++) if (!done[i] && navDist[i] < bd) { bd = navDist[i]; u = i; }
    if (u < 0) break;
    done[u] = true;
    for (int ei : world.adj[u]) {
      const Edge& e = world.edges[ei];
      int o = e.a == u ? e.b : e.a;
      float nd = navDist[u] + e.len;
      if (nd < navDist[o]) { navDist[o] = nd; navNext[o] = u; }
    }
  }
}

// Route polyline from the sleigh to the target along the roads.
void navRoute() {
  route.clear();
  routeLen = 0;
  const Spot& s = targetSpot();
  route.push_back(sl.pos);
  auto finish = [&]() {
    route.push_back(s.pos);
    for (size_t i = 1; i < route.size(); i++) routeLen += lenXZ(route[i] - route[i - 1]);
  };
  if (s.na < 0) { finish(); return; }
  int ei = world.nearestEdge(sl.pos);
  const Edge& e = world.edges[ei];
  bool sameEdge = (e.a == s.na && e.b == s.nb) || (e.a == s.nb && e.b == s.na);
  int n0 = -1;
  for (int k : {e.a, e.b})
    if (lenXZ(world.nodePos(k) - sl.pos) < kRoadW * 0.6f) n0 = k;  // inside an intersection
  if (sameEdge && n0 < 0) { finish(); return; }
  if (n0 < 0) {
    float ca = lenXZ(world.nodePos(e.a) - sl.pos) + navDist[e.a], cb = lenXZ(world.nodePos(e.b) - sl.pos) + navDist[e.b];
    n0 = ca <= cb ? e.a : e.b;
  }
  for (int n = n0, guard = 0; n >= 0 && guard < 100; guard++) {
    route.push_back(world.nodePos(n));
    n = navNext[n];
  }
  finish();
}

void navHintUpdate() {
  navHint = NavHint();
  if (route.size() < 2) return;
  V3 head = lenXZ(sl.vel) > 3 ? norm(V3(sl.vel.x, 0, sl.vel.z)) : fwdOf(sl.yaw);
  if (routeLen < 28.f) { navHint.kind = NAV_ARRIVE; navHint.dist = routeLen; return; }
  V3 first = route[1] - route[0];
  if (lenXZ(first) > 8.f && dot(norm(first), head) < -0.5f) { navHint.kind = NAV_UTURN; return; }
  float acc = 0;
  V3 din = head;
  for (size_t i = 1; i + 1 < route.size(); i++) {
    acc += lenXZ(route[i] - route[i - 1]);
    V3 dout = route[i + 1] - route[i];
    if (lenXZ(dout) < 1.f) continue;
    dout = norm(dout);
    if (i > 1) din = norm(route[i] - route[i - 1]);
    float side = dot(dout, rightOf(yawOf(din)));
    if (std::fabs(side) > 0.55f) { navHint.kind = side > 0 ? NAV_RIGHT : NAV_LEFT; navHint.dist = acc; return; }
  }
  navHint.kind = NAV_STRAIGHT;
  navHint.dist = routeLen;
}

// Where the floating guide arrow points: the next waypoint on the route.
V3 guidePoint() {
  const Spot& s = targetSpot();
  if (lenXZ(s.pos - sl.pos) < 30.f && los(sl.pos, s.pos)) return s.pos;
  for (size_t i = 1; i < route.size(); i++)
    if (lenXZ(route[i] - sl.pos) > 9.f) return route[i];
  return s.pos;
}

// ------------------------------------------------------------------ setup
// Put a car on a random road. With a centre: 70-190 m from it, not in front of the camera, and
// clear of other cars.
bool placeCar(Car& c, const V3* centre = nullptr) {
  for (int tries = 0; tries < 60; tries++) {
    int i = rng.irange(0, kBlocks), j = rng.irange(0, kBlocks), d = rng.irange(0, 3);
    static const int di[4] = {1, 0, -1, 0}, dj[4] = {0, 1, 0, -1};
    int ni = i + di[d], nj = j + dj[d];
    if (ni < 0 || nj < 0 || ni > kBlocks || nj > kBlocks || !world.road(i, j, d)) continue;
    V3 a = nodePos(i, j), b = nodePos(ni, nj);
    V3 f = norm(b - a);
    float yaw = yawOf(f);
    float lane = rng.chance(0.5f) ? 2.2f : 5.6f;
    V3 p = lerp(a, b, rng.range(0.3f, 0.7f)) + rightOf(yaw) * lane;
    if (lenXZ(p - world.startPos) < 30) continue;
    if (centre) {
      V3 to = p - *centre;
      float dist = lenXZ(to);
      if (dist < 70 || dist > 190) continue;
      if (dist < 150 && dot(to * (1.f / dist), fwdOf(G.camYaw)) > 0.35f) continue;  // would pop in view
    }
    bool clear = true;
    for (const Car& o : cars) if (&o != &c && lenXZ(o.pos - p) < 9.f) { clear = false; break; }
    if (!clear) continue;
    c.pos = p; c.yaw = yaw; c.ni = ni; c.nj = nj; c.dir = d; c.lane = lane;
    c.pos.y = world.groundHeight(p.x, p.z);
    c.target = b + rightOf(yaw) * lane - f * (kRoadW * 0.5f + 1.f);
    c.toEntry = false;
    c.cruise = rng.range(10.f, 15.f) * (lane < 4.f ? 1.1f : 0.92f);  // inner lane a bit quicker
    c.speed = c.cruise;
    c.bump = 0;
    c.damage = 0;
    return true;
  }
  return false;
}

int pickCarVariant() {
  int total = 0;
  for (const CarVariant& v : kCarVariants) total += v.weight;
  int r = rng.irange(0, total - 1);
  for (int i = 0; i < kCarVariantN; i++) { if (r < kCarVariants[i].weight) return i; r -= kCarVariants[i].weight; }
  return 0;
}

void resetEntities() {
  cars.clear();
  cars.reserve(kNumCars);
  for (int i = 0; i < kNumCars; i++) {
    cars.push_back(Car());
    Car& c = cars.back();
    c.model = pickCarVariant();
    // most start around the start square, the rest anywhere
    V3 home = world.startPos;
    if (!(i < kNumCars * 3 / 4 && placeCar(c, &home))) placeCar(c);
  }
  elves.clear();
  for (V3 p : world.pedSpots) {
    Elf e;
    e.home = e.pos = p;
    e.model = rng.chance(0.3f) ? rng.irange(0, 2) : 3 + rng.irange(0, 7);  // mostly townsfolk, some elves
    e.yaw = rng.range(0, 6.28f);
    elves.push_back(e);
  }
  skaters.clear();
  for (V3 p : world.skaterSpots) {
    Skater k;
    k.c = V3(p.x, kCurb + 0.03f + world.terrain(p.x, p.z), p.z);
    k.r = p.y;
    k.a = rng.range(0, 6.28f);
    k.w = rng.range(2.5f, 4.5f) * (rng.chance(0.7f) ? 1.f : -1.f);
    k.model = rng.chance(0.35f) ? rng.irange(0, 2) : 3 + rng.irange(0, 7);
    skaters.push_back(k);
  }
  snowmen.clear();
  Rng snowRng(4242);  // fixed: the same third of the spots every game
  for (V3 p : world.snowmanSpots) {
    if (!snowRng.chance(0.35f)) continue;
    Snowman s;
    s.pos = p;
    {  // face the nearest street
      const Edge& e = world.edges[world.nearestEdge(p)];
      V3 a = world.nodePos(e.a), ab = world.nodePos(e.b) - a, ap = p - a;
      float t = clampf((ap.x * ab.x + ap.z * ab.z) / std::max(1e-4f, ab.x * ab.x + ab.z * ab.z), 0, 1);
      V3 d = a + ab * t - p;
      s.yaw = std::atan2(d.x, d.z) + rng.range(-0.25f, 0.25f);
    }
    snowmen.push_back(s);
  }
}

void pickTarget() {
  G.toWorkshop = false;
  int best = -1;
  for (int tries = 0; tries < 80; tries++) {
    int k = rng.irange(0, (int)world.spots.size() - 1);
    float d = lenXZ(world.spots[k].pos - sl.pos);
    if (k == G.target) continue;
    if (d > 90 && d < 330) { best = k; break; }
    if (best < 0) best = k;
  }
  G.target = best;
  navField();
  navRoute();
  G.tgtMax = G.tgtTime = 12.f + routeLen / 10.f;
}

void startGame() {
  G.phase = PH_COUNTDOWN;
  G.phaseT = 0;
  G.timeLeft = kStartTime;
  G.score = 0;
  G.batch = 0;
  G.total = 0;
  G.combo = 0;
  G.comboT = 0;
  G.lastBeep = -1;
  G.newBest = false;
  G.paused = false;
  sl = Sleigh();
  sl.pos = world.startPos;
  sl.yaw = world.startYaw;
  G.camYaw = sl.yaw;
  bigPops.clear();
  tipPops.clear();
  tosses.clear();
  debris.clear();
  for (int i = 0; i < (int)world.props.size(); i++) if (!world.props[i].alive) world.setPropAlive(i, true);
  resetEntities();
  G.target = -1;
  pickTarget();
  audio::setMusic(0.55f, 1.f);
}

// ------------------------------------------------------------------ sleigh physics
float gSlopeF = 0;  // ground slope along the sleigh's heading (rise per metre)

void updateSleigh(float dt, const Input& in, bool controls) {
  float steer = controls ? in.steer : 0, thr = controls ? in.throttle : 0, brk = controls ? in.brake : 0;
  bool driftBtn = controls && in.drift;
  bool wasBoosting = sl.boosting;
  sl.boosting = controls && in.boost && sl.boost > 0.02f && thr > 0.1f;
  if (sl.boosting && !wasBoosting) boostFlare = 1.f;  // ignition burst
  boostFlare = std::max(0.f, boostFlare - dt * 3.f);
  if (sl.boosting) sl.boost = std::max(0.f, sl.boost - dt * 0.33f);
  else sl.boost = std::min(1.f, sl.boost + dt * 0.22f);

  V3 f = fwdOf(sl.yaw);
  float vF = dot(sl.vel, f);
  float spd = std::fabs(vF);

  // steering: yaw rate scales up with speed then eases off at the top end
  float speedK = std::min(1.f, spd / 7.f);
  float maxRate = 2.4f * (1.f - 0.38f * std::min(1.f, spd / 42.f));
  if (driftBtn) maxRate *= 1.45f;
  float airK = sl.grounded ? 1.f : 0.35f;
  // turning right = yaw decreasing (yaw is measured from +z toward +x, which is screen-left)
  float target = -steer * maxRate * speedK * (vF < -0.5f ? -1.f : 1.f) * airK;
  sl.yawRate = damp(sl.yawRate, target, sl.grounded ? 9.f : 3.f, dt);
  sl.yaw = wrapAngle(sl.yaw + sl.yawRate * dt);

  f = fwdOf(sl.yaw);
  V3 r = rightOf(sl.yaw);
  vF = dot(sl.vel, f);
  float vR = dot(sl.vel, r);

  if (sl.grounded) {
    float top = sl.boosting ? kBoostSpeed : kMaxSpeed;
    if (thr > 0) {
      if (vF < 0) {
        // rolling backwards: gas brakes hard, and carries straight on into driving forward
        // (clamping at 0 here trapped the sleigh on hills: the slope pulled it back every frame)
        vF += 34.f * thr * dt;
      } else {
        float a = (sl.boosting ? 34.f : 22.f) * thr * saturate(1.f - vF / top);
        if (vF > top) a = -6.f;
        vF += a * dt;
      }
    }
    if (brk > 0) {
      if (vF > 0.5f) vF -= 34.f * brk * dt;  // same for reversing down a slope
      else vF = std::max(-12.f, vF - 14.f * brk * dt);
    }
    if (thr <= 0 && brk <= 0) vF -= signf(vF) * std::min(std::fabs(vF), 4.f * dt);
    vF -= vF * 0.08f * dt;
    // lateral grip: lower when hard-steering at speed, very low while drifting
    float grip = lerpf(11.f, 6.2f, std::fabs(steer) * saturate(spd / 30.f));
    if (driftBtn) { grip = 1.4f; vF -= signf(vF) * 2.5f * dt; }
    if (world.isIce(sl.pos.x, sl.pos.z)) grip *= 0.12f;  // frozen pond: wheeee
    vR *= std::exp(-grip * dt);
    // hills: rolling down speeds you up, climbing slows you a little
    {
      V3 a = sl.pos + f * 1.5f, b = sl.pos - f * 1.5f;
      gSlopeF = (world.terrain(a.x, a.z) - world.terrain(b.x, b.z)) / 3.f;
      vF -= kGravity * 0.55f * gSlopeF * dt;
    }
    sl.vel = f * vF + r * vR + V3(0, sl.vel.y, 0);
  } else {
    sl.vel.y -= kGravity * dt;
    sl.vel.x *= 1.f - 0.05f * dt; sl.vel.z *= 1.f - 0.05f * dt;
  }

  // drift amount (visual/audio + style points)
  float slip = std::fabs(vR);
  sl.drift = damp(sl.drift, (sl.grounded && slip > 4.f && spd > 10.f) ? saturate((slip - 4.f) / 8.f) : 0.f, 8.f, dt);

  // integrate + ground
  V3 prev = sl.pos;
  sl.pos.x += sl.vel.x * dt;
  sl.pos.z += sl.vel.z * dt;
  float gh = world.groundHeight(sl.pos.x, sl.pos.z);
  if (sl.grounded) {
    if (gh < sl.pos.y - 0.35f) {
      sl.grounded = false;
      sl.vel.y = std::max(0.f, sl.groundVy);
      sl.airTime = 0;
      if (sl.vel.y > 2.f) audio::play(SFX_JUMP, 0.7f);
    } else {
      float vy = (gh - sl.pos.y) / dt;
      sl.groundVy = damp(sl.groundVy, std::min(vy, 15.f), 30.f, dt);
      if (gh - sl.pos.y < 0.2f) sl.groundVy = std::min(sl.groundVy, std::max(vy, 0.f) + 0.f);  // curbs don't launch
      sl.pos.y = gh;
      sl.vel.y = 0;
    }
  } else {
    sl.pos.y += sl.vel.y * dt;
    sl.airTime += dt;
    if (sl.pos.y <= gh) {
      sl.pos.y = gh;
      sl.grounded = true;
      float impact = -sl.vel.y;
      sl.vel.y = 0;
      sl.groundVy = 0;
      audio::play(SFX_LAND, saturate(impact / 12.f), 1.f);
      G.shake = std::max(G.shake, saturate(impact / 20.f) * 0.6f);
      burst(sl.pos + V3(0, 0.2f, 0), 18, 6.f, 0.8f, false, false);
      if (G.phase == PH_PLAY && sl.airTime > 0.55f) addPoints((int)(sl.airTime * 40) / 5 * 5 + 10, "AIR!");
    }
  }

  // world collision
  V3 n;
  V3 p = sl.pos;
  if (world.collide(p, kSleighR, n)) {
    sl.pos.x = p.x; sl.pos.z = p.z;
    float vn = dot(sl.vel, n);
    if (vn < 0) {
      V3 vt = sl.vel - n * vn;
      sl.vel = vt * 0.88f - n * vn * 0.25f + V3(0, sl.vel.y, 0) * 0.f;
      sl.vel.y = 0;
      float impact = -vn;
      if (impact > 7.f && sl.hitCool <= 0) {
        audio::play(SFX_CRASH, saturate(impact / 25.f) + 0.2f);
        G.shake = std::max(G.shake, saturate(impact / 30.f));
        burst(sl.pos + V3(0, 1, 0) - n * 1.2f, 20, 7.f, 0.7f, false, false);
        sl.hitCool = 0.4f;
        G.combo = 0; G.comboT = 0;
      }
    }
  }
  sl.hitCool -= dt;
  (void)prev;

  // presentation: lean into turns, pitch with accel / airborne
  float latAcc = sl.yawRate * vF;
  sl.lean = damp(sl.lean, clampf(latAcc * 0.012f, -0.22f, 0.22f), 6.f, dt);
  float targetPitch = sl.grounded ? clampf(-(thr - brk) * 0.04f, -0.06f, 0.06f) - std::atan(gSlopeF) : clampf(-sl.vel.y * 0.03f, -0.3f, 0.3f);
  sl.pitch = damp(sl.pitch, targetPitch, 5.f, dt);
  sl.bob += dt * (4.f + spd * 0.4f);
}

// ------------------------------------------------------------------ traffic
void updateCars(float dt) {
  static const int di[4] = {1, 0, -1, 0}, dj[4] = {0, 1, 0, -1};
  for (Car& c : cars) {
    c.honkCool -= dt; c.nearCool -= dt;
    if (c.damage == 2 && (c.smokeT -= dt) <= 0 && lenXZ(c.pos - sl.pos) < 90) {  // wrecks smoke from the bonnet
      float L, ly;
      models::carDims(kCarVariants[c.model].type, L, ly);
      c.smokeT = 0.09f;
      spawn(c.pos + fwdOf(c.yaw) * (L - 0.7f) + V3(rng.range(-0.3f, 0.3f), 1.2f, rng.range(-0.3f, 0.3f)), V3(rng.range(-0.4f, 0.4f), rng.range(1.2f, 2.2f), rng.range(-0.4f, 0.4f)),
            rng.range(1.2f, 2.0f), rng.range(0.5f, 0.9f), C4(70, 70, 76, 150), false, -0.6f, 0.6f);
    }
    if (lenXZ(c.pos - sl.pos) > 215.f) {  // left the neighbourhood: bring it back somewhere near, unseen
      V3 home = sl.pos;
      if (placeCar(c, &home)) c.model = pickCarVariant();
      continue;
    }
    if (c.bump > 0) {
      c.bump -= dt;
      c.pos += c.knock * dt;
      c.knock = c.knock * std::exp(-3.f * dt);
      c.speed = 0;
      continue;
    }
    V3 f = fwdOf(c.yaw), r = rightOf(c.yaw);
    // look ahead for the sleigh / other cars
    float want = c.cruise * (c.damage == 2 ? 0.6f : c.damage == 1 ? 0.85f : 1.f);  // wrecks limp along
    auto blockCheck = [&](V3 o, float rad) {
      float dx = o.x - c.pos.x, dz = o.z - c.pos.z;
      if (std::fabs(dx) > 15.f || std::fabs(dz) > 15.f) return;
      float ahead = dx * f.x + dz * f.z;
      if (ahead <= 0 || ahead >= 14.f) return;
      float side = std::fabs(dx * r.x + dz * r.z);
      if (side < rad) want = std::min(want, std::max(0.f, (ahead - 5.f) * 1.4f));
    };
    blockCheck(sl.pos, 2.6f);
    for (const Car& o : cars) if (&o != &c) blockCheck(o.pos, 1.7f);
    if (want < 1.f && lenXZ(sl.pos - c.pos) < 12 && c.honkCool <= 0 && G.phase == PH_PLAY) {
      audio::play(SFX_HORN, 0.5f, rng.range(0.9f, 1.1f));
      c.honkCool = rng.range(2.f, 4.f);
    }
    c.speed = damp(c.speed, want, want < c.speed ? 6.f : 1.5f, dt);
    // steer toward the target lane point
    V3 to = c.target - c.pos;
    float dist = lenXZ(to);
    if (dist < 2.5f) {
      if (c.toEntry) {
        c.toEntry = false;
        V3 a = nodePos(c.ni - di[c.dir], c.nj - dj[c.dir]), b = nodePos(c.ni, c.nj);
        (void)a;
        V3 fd = V3((float)di[c.dir], 0, (float)dj[c.dir]);
        c.target = b + rightOf(yawOf(fd)) * c.lane - fd * (kRoadW * 0.5f + 1.f);
      } else {
        // at an intersection: choose a new direction (no U-turns unless forced)
        int opts[3], n = 0;
        for (int d = 0; d < 4; d++) {
          if (d == (c.dir + 2) % 4) continue;
          int ni = c.ni + di[d], nj = c.nj + dj[d];
          if (ni < 0 || nj < 0 || ni > kBlocks || nj > kBlocks || !world.road(c.ni, c.nj, d)) continue;
          opts[n++] = d;
        }
        int nd = n ? opts[rng.next() % n] : (c.dir + 2) % 4;
        if (n > 1 && rng.chance(0.4f)) for (int k = 0; k < n; k++) if (opts[k] == c.dir) nd = c.dir;  // bias straight
        V3 node = nodePos(c.ni, c.nj);
        V3 fd = V3((float)di[nd], 0, (float)dj[nd]);
        c.dir = nd;
        c.ni += di[nd]; c.nj += dj[nd];
        c.target = node + rightOf(yawOf(fd)) * c.lane + fd * (kRoadW * 0.5f + 1.f);
        c.toEntry = true;
      }
      to = c.target - c.pos;
    }
    float ty = yawOf(to);
    c.yaw = dampAngle(c.yaw, ty, 3.5f + c.speed * 0.15f, dt);
    c.pos += fwdOf(c.yaw) * (c.speed * dt);
    c.pos.y = world.groundHeight(c.pos.x, c.pos.z);

    // sleigh collision
    V3 d = sl.pos - c.pos;
    d.y = 0;
    float dl = len(d);
    if (dl < kSleighR + 2.0f && dl > 0.01f && sl.pos.y < c.pos.y + 2.2f) {
      V3 nn = d * (1.f / dl);
      sl.pos += nn * (kSleighR + 2.0f - dl);
      V3 rel = sl.vel - fwdOf(c.yaw) * c.speed;
      float vn = dot(rel, nn);
      if (vn < 0) {
        sl.vel -= nn * (vn * 0.9f);
        float impact = -vn;
        c.knock = -nn * (impact * 0.5f);
        c.bump = 0.8f;
        if (impact > 5.f && sl.hitCool <= 0) {
          int was = c.damage;
          c.damage = std::min(2, c.damage + (impact > 20.f ? 2 : 1));
          if (c.damage > was) {  // bits fly off
            for (int k = 0; k < 14 * (c.damage - was); k++)
              spawn(c.pos + V3(0, 0.9f, 0) + nn * 1.2f, V3(rng.range(-3.f, 3.f), rng.range(2.f, 6.f), rng.range(-3.f, 3.f)) - nn * rng.range(1.f, 4.f), rng.range(0.6f, 1.2f), rng.range(0.1f, 0.22f),
                    rng.chance(0.4f) ? kCarVariants[c.model].paint : (rng.chance(0.5f) ? C4(200, 220, 240) : C4(60, 60, 66)), false, 16.f, 0.5f);
            if (c.damage == 2 && G.phase == PH_PLAY) addPoints(15, "WRECKED!");
          }
          audio::play(SFX_CRASH, saturate(impact / 25.f) + 0.2f);
          audio::play(SFX_HORN, 0.6f, 1.15f);
          G.shake = std::max(G.shake, saturate(impact / 25.f));
          burst(c.pos + V3(0, 1, 0) + nn * 1.5f, 16, 6.f, 0.5f, true, false);
          sl.hitCool = 0.4f;
          G.combo = 0; G.comboT = 0;
        }
      }
    } else if (G.phase == PH_PLAY && dl < 5.0f && c.nearCool <= 0 && lenXZ(sl.vel) > 20.f && sl.hitCool <= 0) {
      c.nearCool = 3.f;
      addPoints(10, "NEAR MISS!");
    }
  }
}

void updateElves(float dt) {
  float spd = lenXZ(sl.vel);
  for (Elf& e : elves) {
    V3 d = e.pos - sl.pos;
    d.y = 0;
    float d2 = d.x * d.x + d.z * d.z;
    if (!e.air && d2 > 130.f * 130.f) continue;  // off-screen far pedestrians don't need collision/ground queries
    float dist = std::sqrt(d2);
    if (!e.air && dist < 9.f && spd > 6.f && e.cool <= 0) {
      // dive out of the way, perpendicular to the sleigh's path
      // pick a dive direction whose path and landing spot are clear of buildings/walls
      V3 side = rightOf(sl.yaw);
      if (dot(d, side) < 0) side = -side;
      V3 away = norm(V3(d.x, 0, d.z) + fwdOf(sl.yaw) * 0.5f);
      const V3 cands[5] = {side, norm(side + away), away, norm(-side + away), -side};
      auto clear = [&](V3 p) { V3 q = p + V3(0, 0.5f, 0), n; return !world.collide(q, 0.5f, n); };
      V3 dir = V3();
      for (const V3& c : cands)
        if (clear(e.pos + c * 2.f) && clear(e.pos + c * 4.2f)) { dir = c; break; }
      e.vel = dir * 7.f + V3(0, dir.x == 0 && dir.z == 0 ? 8.5f : 6.5f, 0);  // boxed in: straight up
      e.air = true;
      e.cool = 1.5f;
      audio::play(SFX_SELECT, 0.5f, e.model < 3 ? 1.6f : (e.model >= 9 ? 1.4f : 1.05f));
    }
    e.cool -= dt;
    if (e.air) {
      e.vel.y -= 22.f * dt;
      e.pos += e.vel * dt;
      e.yaw += dt * 9.f;
      {  // bump off walls mid-air instead of passing through them
        V3 q = e.pos, n;
        if (world.collide(q, 0.4f, n)) {
          e.pos.x = q.x; e.pos.z = q.z;
          float vn = dot(e.vel, n);
          if (vn < 0) { e.vel -= n * (vn * 1.4f); e.vel.x *= 0.5f; e.vel.z *= 0.5f; }
        }
      }
      float gh = world.groundHeight(e.pos.x, e.pos.z);
      if (e.pos.y <= gh) { e.pos.y = gh; e.air = false; e.vel = V3(); burst(e.pos, 6, 3.f, 0.4f, false, false); }
    } else {
      e.wander -= dt;
      if (e.wander <= 0) { e.wander = rng.range(1.5f, 4.f); e.yaw = rng.range(0, 6.28f); }
      V3 home = e.home - e.pos;
      if (lenXZ(home) > 4) e.yaw = yawOf(home);
      e.pos += fwdOf(e.yaw) * (1.2f * dt);
      {
        V3 q = e.pos + V3(0, 0.5f, 0), n;
        if (world.collide(q, 0.4f, n)) { e.pos.x = q.x; e.pos.z = q.z; e.yaw = yawOf(n); }
      }
      e.pos.y = world.groundHeight(e.pos.x, e.pos.z);
    }
  }
}

void smashSnowman(const Snowman& s);

void updateSnowmen(float dt) {
  for (Snowman& s : snowmen) {
    if (!s.alive) {
      s.respawn -= dt;
      if (s.respawn <= 0 && lenXZ(s.pos - sl.pos) > 40) s.alive = true;
      continue;
    }
    if (lenXZ(s.pos - sl.pos) < kSleighR + 0.7f && sl.pos.y < s.pos.y + 2.f) {
      s.alive = false;
      s.respawn = 25.f;
      smashSnowman(s);
      sl.vel = sl.vel * 0.85f;
      G.shake = std::max(G.shake, 0.3f);
      if (G.phase == PH_PLAY) {
        addPoints(10, "SNOWMAN SPLAT!");
      }
    }
  }
}

void updateSkaters(float dt) {
  for (Skater& k : skaters) {
    k.a += k.w / k.r * dt;
    V3 p = k.c + V3(std::cos(k.a) * k.r, 0, std::sin(k.a) * k.r);
    if (k.spin <= 0 && lenXZ(p - sl.pos) < kSleighR + 1.2f && lenXZ(sl.vel) > 3.f) {
      k.spin = 1.6f;  // sent spinning like a top
      audio::play(SFX_SELECT, 0.6f, 1.8f);
      burst(p + V3(0, 0.3f, 0), 14, 4.f, 0.5f, false, false);
      if (G.phase == PH_PLAY) addPoints(5, "WHEEE!");
    }
    k.spin = std::max(0.f, k.spin - dt);
  }
}
// ------------------------------------------------------------------ destructible props
M4 rotOf(V3 a) { return M4::rotY(a.y) * M4::rotX(a.x) * M4::rotZ(a.z); }

void addDebris(const Model* m, V3 p, V3 v, V3 angVel, V3 ext, float life) {
  if (debris.size() > 140) debris.erase(debris.begin());
  Debris d;
  d.m = m; d.p = p; d.v = v; d.angVel = angVel; d.ext = ext; d.life = life;
  d.ang = V3(0, 0, 0);
  debris.push_back(d);
}

V3 kick(float up0, float up1, float side) {
  V3 hv = V3(sl.vel.x, 0, sl.vel.z);
  return hv * rng.range(0.55f, 0.95f) + V3(rng.range(-side, side), rng.range(up0, up1), rng.range(-side, side));
}

void smash(int i) {
  Prop& pr = world.props[i];
  pr.respawn = 35.f;
  world.setPropAlive(i, false);
  float spd = lenXZ(sl.vel);
  if (pr.type == PROP_LAMP) {
    V3 head = world.lampHead(pr);
    // the whole pole snaps off and cartwheels away, still glowing, spitting sparks
    Debris d;
    float yaw = std::atan2(pr.dir.x, pr.dir.z);
    addDebris(&mLampPole, pr.a + V3(0, 2.8f, 0), kick(5, 9, 2), V3(rng.range(-9, 9), rng.range(-3, 3), rng.range(-9, 9)), V3(0, 2.8f, 0), 7.f);
    debris.back().ang = V3(0, yaw, 0);
    debris.back().sparks = 1.4f;
    debris.back().sparkLocal = V3(0, 2.5f, 1.1f);
    for (int k = 0; k < 70; k++) {
      V3 dv = norm(V3(rng.range(-1, 1), rng.range(-0.2f, 1), rng.range(-1, 1))) * rng.range(3, 11);
      C4 c = rng.chance(0.4f) ? C4(255, 255, 255) : (rng.chance(0.5f) ? C4(255, 220, 120) : C4(255, 150, 40));
      spawn(head, dv + V3(sl.vel.x, 0, sl.vel.z) * 0.3f, rng.range(0.4f, 1.3f), rng.range(0.12f, 0.3f), c, true, 18.f, 0.4f);
    }
    for (int k = 0; k < 18; k++)  // glass shards
      spawn(head, norm(V3(rng.range(-1, 1), rng.range(0, 1), rng.range(-1, 1))) * rng.range(2, 6), rng.range(0.5f, 1.0f), 0.12f, C4(220, 240, 255, 230), false, 14.f, 0.5f);
    burst(pr.a + V3(0, 0.3f, 0), 14, 5.f, 0.7f, false, false);
    flashes.push_back({head, 0, 0.35f, 16.f, C4(255, 230, 170, 255)});
    audio::play(SFX_ZAP, 0.9f, rng.range(0.9f, 1.1f));
    G.shake = std::max(G.shake, 0.22f);
    sl.vel = sl.vel * 0.93f;
    if (G.phase == PH_PLAY) addPoints(15, "LIGHTS OUT!");
  } else if (pr.type == PROP_CANE) {
    int n = std::max(3, (int)(pr.h / 0.6f));
    for (int k = 0; k < n; k++)
      addDebris(&mCaneChunk, pr.a + V3(0, k * 0.6f + 0.3f, 0), kick(3, 10, 5), V3(rng.range(-14, 14), rng.range(-8, 8), rng.range(-14, 14)), V3(0, 0.3f, 0), rng.range(4.f, 6.f));
    static const C4 pep[] = {C4(255, 40, 60), C4(255, 255, 255), C4(255, 120, 140), C4(255, 220, 90)};
    V3 c = pr.a + V3(0, pr.h * 0.5f, 0);
    for (int k = 0; k < 60; k++)
      spawn(c + V3(0, rng.range(-pr.h * 0.4f, pr.h * 0.4f), 0), norm(V3(rng.range(-1, 1), rng.range(0, 1.2f), rng.range(-1, 1))) * rng.range(3, 9) + V3(sl.vel.x, 0, sl.vel.z) * 0.3f,
            rng.range(0.6f, 1.4f), rng.range(0.12f, 0.28f), pep[rng.next() % 4], true, 9.f, 1.0f);
    flashes.push_back({pr.a + V3(0, pr.h + 0.15f, 0), 0, 0.25f, 6.f, C4(255, 210, 90, 255)});
    audio::play(SFX_CRUNCH, 0.9f, rng.range(0.9f, 1.15f));
    sl.vel = sl.vel * 0.97f;
    if (G.phase == PH_PLAY) addPoints(10, "SWEET!");
  } else if (pr.type == PROP_TREE) {
    // TIMBER! the tree tips over in the direction you hit it, dumping its snow
    V3 hv(sl.vel.x, 0, sl.vel.z);
    float spd = lenXZ(hv);
    V3 dir = spd > 0.5f ? hv * (1.f / spd) : fwdOf(sl.yaw);
    bool small = pr.h < 3.2f;
    addDebris(&mTree[pr.bow ? 1 : 0], pr.a, hv * (small ? 0.55f : 0.25f) + V3(0, small ? rng.range(3.f, 6.f) : 0.f, 0), V3(), V3(), 9.f);
    Debris& d = debris.back();
    d.topple = true;
    d.scale = pr.h;
    d.ang = V3(0.1f, yawOf(dir) + rng.range(-0.3f, 0.3f), 0);
    d.angVel = V3(0.8f + spd * (small ? 0.18f : 0.07f), 0, 0);
    for (int k = 0; k < 70; k++) {  // snow shaken off the branches
      float t = rng.range(0.25f, 0.95f);
      V3 q = pr.a + V3(rng.range(-0.3f, 0.3f) * pr.h * (1 - t), t * pr.h, rng.range(-0.3f, 0.3f) * pr.h * (1 - t));
      spawn(q, dir * rng.range(1.f, 4.f) + V3(rng.range(-1.5f, 1.5f), rng.range(0.f, 2.5f), rng.range(-1.5f, 1.5f)), rng.range(0.8f, 1.6f), rng.range(0.3f, 0.9f), C4(240, 245, 255, 210), false, 6.f, 1.8f);
    }
    for (int k = 0; k < 30; k++)  // pine needles
      spawn(pr.a + V3(0, rng.range(0.3f, 0.8f) * pr.h, 0), norm(V3(rng.range(-1, 1), rng.range(0, 1), rng.range(-1, 1))) * rng.range(2, 6) + hv * 0.3f, rng.range(0.6f, 1.2f), rng.range(0.1f, 0.2f), C4(40, 120, 60, 230), false, 8.f, 1.f);
    if (pr.bow) {  // the fairy lights pop
      static const C4 lc[] = {C4(255, 60, 50), C4(60, 255, 90), C4(70, 120, 255), C4(255, 210, 60)};
      for (int k = 0; k < 40; k++)
        spawn(pr.a + V3(0, rng.range(0.2f, 0.9f) * pr.h, 0), norm(V3(rng.range(-1, 1), rng.range(0, 1.2f), rng.range(-1, 1))) * rng.range(3, 8), rng.range(0.4f, 1.0f), rng.range(0.15f, 0.3f), lc[rng.next() % 4], true, 12.f, 0.5f);
      flashes.push_back({pr.a + V3(0, pr.h * 0.6f, 0), 0, 0.3f, pr.h * 1.5f, C4(255, 230, 160, 255)});
    }
    audio::play(SFX_CRACK, 1.f, small ? 1.2f : 0.75f);
    G.shake = std::max(G.shake, small ? 0.1f : 0.2f);
    sl.vel = sl.vel * (small ? 0.97f : 0.92f);
    if (G.phase == PH_PLAY) addPoints(small ? 5 : 10, "TIMBER!");
  } else if (pr.type == PROP_ITEM) {
    float hh = pr.kind == ITEM_BUSSTOP ? 1.3f : 0.5f;
    addDebris(&mItem[pr.kind], pr.a + V3(0, hh, 0), kick(4, 8, 3), V3(rng.range(-10, 10), rng.range(-6, 6), rng.range(-10, 10)), V3(0, hh, 0), rng.range(5.f, 7.f));
    debris.back().ang = V3(0, std::atan2(pr.dir.x, pr.dir.z), 0);
    V3 c = pr.a + V3(0, 0.6f, 0);
    V3 hv(sl.vel.x, 0, sl.vel.z);
    const char* label = "SMASH!";
    int pts = 5;
    switch (pr.kind) {
      case ITEM_TRASH:  // rubbish everywhere
        for (int k = 0; k < 40; k++) {
          static const C4 junk[] = {C4(235, 235, 225), C4(150, 110, 70), C4(90, 150, 90), C4(200, 60, 50)};
          spawn(c, norm(V3(rng.range(-1, 1), rng.range(0.2f, 1.3f), rng.range(-1, 1))) * rng.range(3, 8) + hv * 0.3f, rng.range(0.8f, 1.6f), rng.range(0.12f, 0.25f), junk[rng.next() % 4], false, 10.f, 0.8f);
        }
        label = "TRASHED!"; pts = 5;
        break;
      case ITEM_MAILBOX:  // a blizzard of letters
        for (int k = 0; k < 60; k++)
          spawn(c + V3(0, 0.5f, 0), norm(V3(rng.range(-1, 1), rng.range(0.4f, 1.5f), rng.range(-1, 1))) * rng.range(2, 7) + hv * 0.25f, rng.range(1.2f, 2.2f), rng.range(0.15f, 0.22f), C4(250, 250, 240), false, 3.f, 1.5f);
        label = "SPECIAL DELIVERY!"; pts = 15;
        break;
      case ITEM_HYDRANT:  // geyser
        for (int k = 0; k < 90; k++)
          spawn(pr.a + V3(0, 0.4f, 0), V3(rng.range(-1.2f, 1.2f), rng.range(8, 15), rng.range(-1.2f, 1.2f)), rng.range(0.8f, 1.6f), rng.range(0.15f, 0.35f), rng.chance(0.5f) ? C4(200, 230, 255, 220) : C4(255, 255, 255, 200), false, 14.f, 0.4f);
        label = "MAKING A SPLASH!"; pts = 15;
        break;
      case ITEM_BENCH:
        for (int k = 0; k < 24; k++)
          spawn(c, kick(2, 6, 3) * 0.6f, rng.range(0.5f, 1.1f), rng.range(0.1f, 0.2f), rng.chance(0.5f) ? C4(150, 100, 60) : C4(240, 245, 255), false, 12.f, 0.6f);
        label = "BENCHED!"; pts = 10;
        break;
      case ITEM_NEWSBOX:
        for (int k = 0; k < 40; k++)
          spawn(c, norm(V3(rng.range(-1, 1), rng.range(0.3f, 1.3f), rng.range(-1, 1))) * rng.range(2, 6) + hv * 0.3f, rng.range(1.f, 2.f), rng.range(0.18f, 0.28f), rng.chance(0.7f) ? C4(235, 235, 230) : C4(60, 60, 60), false, 4.f, 1.4f);
        label = "EXTRA! EXTRA!"; pts = 10;
        break;
      case ITEM_METER:  // coins!
        for (int k = 0; k < 30; k++)
          spawn(pr.a + V3(0, 1.2f, 0), norm(V3(rng.range(-1, 1), rng.range(0.5f, 1.5f), rng.range(-1, 1))) * rng.range(3, 7), rng.range(0.6f, 1.2f), rng.range(0.1f, 0.16f), C4(255, 215, 90), true, 16.f, 0.4f);
        label = "JACKPOT!"; pts = 10;
        break;
      default:
        label = "MISSED THE BUS!"; pts = 10;
        break;
    }
    burst(pr.a + V3(0, 0.3f, 0), 10, 4.f, 0.6f, false, false);
    audio::play(pr.kind == ITEM_TRASH || pr.kind == ITEM_METER || pr.kind == ITEM_HYDRANT ? SFX_CRASH : SFX_CRACK, 0.7f, rng.range(0.9f, 1.2f));
    sl.vel = sl.vel * 0.98f;
    G.shake = std::max(G.shake, 0.08f);
    if (G.phase == PH_PLAY) addPoints(pts, label);
  } else {

    V3 d = pr.b - pr.a;
    float L = lenXZ(d);
    float yaw = std::atan2(d.x, d.z);
    for (float t = 0; t <= L + 0.01f; t += 1.5f) {
      V3 q = pr.a + d * (L > 0 ? t / L : 0);
      addDebris(&mPost, q + V3(0, 0.5f, 0), kick(3, 7, 3), V3(rng.range(-12, 12), rng.range(-6, 6), rng.range(-12, 12)), V3(0, 0.48f, 0), rng.range(4.f, 6.f));
      if (t + 1.5f <= L + 0.01f) {
        addDebris(&mPlank, q + d * (0.75f / L) + V3(0, 0.56f, 0), kick(2, 6, 3), V3(rng.range(-8, 8), rng.range(-6, 6), rng.range(-8, 8)), V3(0, 0, 0.75f), rng.range(4.f, 6.f));
        debris.back().ang = V3(0, yaw, 0);
      }
    }
    for (int k = 0; k < 30; k++) {
      V3 q = pr.a + d * rng.f01() + V3(0, 0.5f, 0);
      C4 c = rng.chance(0.5f) ? C4(240, 240, 245, 230) : C4(150, 100, 60, 230);
      spawn(q, kick(2, 6, 3) * 0.6f, rng.range(0.5f, 1.1f), rng.range(0.08f, 0.2f), c, false, 12.f, 0.6f);
    }
    burst(pr.a + d * 0.5f, 10, 4.f, 0.6f, false, false);
    audio::play(SFX_CRACK, 0.9f, rng.range(0.85f, 1.15f));
    sl.vel = sl.vel * 0.985f;
    if (G.phase == PH_PLAY) addPoints(5, "SPLINTERS!");
  }
  (void)spd;
}

void smashSnowman(const Snowman& s) {
  // the three balls split apart, the hat and carrot go flying, then a big powdery cloud
  M4 R = M4::rotY(s.yaw);
  struct P { int m; V3 off, ext; float up0, up1, side; };
  const P ps[6] = {{0, {0, 0.55f, 0}, {0, 0.56f, 0}, 1.5f, 3.f, 2.f},  {1, {0, 1.3f, 0}, {0, 0.44f, 0}, 4.f, 8.f, 3.f},
                   {2, {0, 1.92f, 0}, {0, 0.33f, 0}, 7.f, 12.f, 4.f}, {3, {0, 2.4f, 0}, {0, 0.25f, 0}, 10.f, 15.f, 4.f},
                   {4, {0.55f, 1.5f, 0}, {0, 0.32f, 0}, 5.f, 9.f, 5.f}, {5, {-0.55f, 1.5f, 0}, {0, 0.32f, 0}, 5.f, 9.f, 5.f}};
  for (const P& q : ps) {
    addDebris(&mSnowPart[q.m], s.pos + R.dir(q.off), kick(q.up0, q.up1, q.side), V3(rng.range(-10, 10), rng.range(-6, 6), rng.range(-10, 10)), q.ext, rng.range(5.f, 7.f));
    debris.back().ang = V3(0, s.yaw, 0);
  }
  V3 hv(sl.vel.x, 0, sl.vel.z);
  for (int k = 0; k < 130; k++) {  // powder blast
    V3 o(rng.range(-0.6f, 0.6f), rng.range(0.2f, 2.2f), rng.range(-0.6f, 0.6f));
    V3 v = norm(V3(rng.range(-1, 1), rng.range(-0.1f, 1.2f), rng.range(-1, 1))) * rng.range(2.f, 10.f) + hv * 0.35f;
    spawn(s.pos + o, v, rng.range(0.8f, 2.0f), rng.range(0.5f, 1.6f), C4(245, 248, 255, 210), false, 3.f, 2.4f);
  }
  for (int k = 0; k < 14; k++)  // lingering cloud
    spawn(s.pos + V3(rng.range(-1, 1), rng.range(0.5f, 2.f), rng.range(-1, 1)), hv * 0.15f + V3(rng.range(-0.5f, 0.5f), 0.4f, rng.range(-0.5f, 0.5f)), rng.range(2.f, 3.f), rng.range(2.5f, 4.f), C4(235, 240, 255, 110), false, -0.2f, 1.2f);
  for (int k = 0; k < 40; k++)  // ice glitter
    spawn(s.pos + V3(0, 1.2f, 0), norm(V3(rng.range(-1, 1), rng.range(0, 1.3f), rng.range(-1, 1))) * rng.range(3.f, 8.f), rng.range(0.5f, 1.2f), rng.range(0.08f, 0.18f), C4(200, 230, 255), true, 7.f, 1.2f);
  audio::play(SFX_POOF, 1.f, rng.range(0.9f, 1.1f));
  audio::play(SFX_CRUNCH, 0.6f, 0.7f);
}

float distToSegXZ(V3 p, V3 a, V3 b) {
  V3 ab(b.x - a.x, 0, b.z - a.z), ap(p.x - a.x, 0, p.z - a.z);
  float t = saturate(dot(ap, ab) / std::max(dot(ab, ab), 1e-4f));
  return lenXZ(ap - ab * t);
}

void updateProps(float dt) {
  bool canSmash = G.phase != PH_TITLE && sl.pos.y < world.groundHeight(sl.pos.x, sl.pos.z) + 2.5f && lenXZ(sl.vel) > 2.f;
  for (int i = 0; i < (int)world.props.size(); i++) {
    Prop& pr = world.props[i];
    if (!pr.alive) {
      pr.respawn -= dt;
      V3 c = pr.type == PROP_FENCE ? (pr.a + pr.b) * 0.5f : pr.a;
      if (pr.respawn <= 0 && lenXZ(c - cam.eye) > 90.f) world.setPropAlive(i, true);
      continue;
    }
    if (!canSmash || std::fabs(pr.a.x - sl.pos.x) > 12.f || std::fabs(pr.a.z - sl.pos.z) > 12.f) continue;
    float d = pr.type == PROP_FENCE ? distToSegXZ(sl.pos, pr.a, pr.b) : lenXZ(pr.a - sl.pos);
    float r = pr.type == PROP_FENCE ? kSleighR : pr.type == PROP_TREE ? kSleighR + 0.2f + pr.h * 0.05f
            : pr.type == PROP_ITEM ? kSleighR + (pr.kind == ITEM_BENCH ? 0.7f : 0.3f) : kSleighR + 0.35f;
    if (d < r) smash(i);
  }
}

void updateDebris(float dt) {
  for (Debris& d : debris) {
    d.life -= dt;
    if (d.sparks > 0) {
      d.sparks -= dt;
      V3 sp = d.p + rotOf(d.ang).dir(d.sparkLocal);
      if (rng.chance(0.8f))
        spawn(sp, V3(rng.range(-3, 3), rng.range(0, 4), rng.range(-3, 3)), rng.range(0.3f, 0.7f), rng.range(0.1f, 0.22f), rng.chance(0.5f) ? C4(255, 230, 140) : C4(255, 160, 50), true, 15.f, 0.3f);
    }
    if (d.topple) {
      // base: gravity + slide to a stop; trunk: falls faster the further it leans
      d.v.y -= 24.f * dt;
      d.p += d.v * dt;
      float gh = world.groundHeight(d.p.x, d.p.z);
      if (d.p.y <= gh) { d.p.y = gh; d.v.y = 0; d.v.x *= std::exp(-3.f * dt); d.v.z *= std::exp(-3.f * dt); }
      if (!d.rest) {
        d.angVel.x += (2.0f + 10.f * std::sin(d.ang.x)) * dt;
        d.ang.x += d.angVel.x * dt;
        if (d.ang.x >= 1.47f) {
          d.ang.x = 1.47f;
          if (d.angVel.x > 1.2f) {  // THUD: snow explodes all along the trunk, small bounce
            V3 f = fwdOf(d.ang.y);
            for (int k = 0; k < 36; k++) {
              float t = rng.range(0.2f, 1.f);
              spawn(d.p + f * (t * d.scale) + V3(0, 0.3f, 0), V3(rng.range(-2.5f, 2.5f), rng.range(1.f, 4.5f), rng.range(-2.5f, 2.5f)), rng.range(0.6f, 1.4f), rng.range(0.5f, 1.2f) * std::min(1.5f, d.scale * 0.25f + 0.5f), C4(240, 245, 255, 200), false, 5.f, 2.f);
            }
            if (lenXZ(d.p - sl.pos) < 40) {
              audio::play(SFX_LAND, saturate(d.scale / 8.f) + 0.2f, 0.7f);
              G.shake = std::max(G.shake, saturate(d.scale / 12.f) * 0.4f);
            }
            d.angVel.x = -d.angVel.x * 0.22f;
          } else {
            d.angVel.x = 0;
            d.rest = true;
          }
        }
      }
      if (d.rest && d.life < 1.5f) d.p.y -= dt * 0.9f;
      continue;
    }
    if (d.rest) {
      if (d.life < 1.2f) d.p.y -= dt * 0.6f;  // sink into the snow before vanishing
      continue;
    }
    d.v.y -= 24.f * dt;
    d.p += d.v * dt;
    d.ang += d.angVel * dt;
    // ground contact using the piece's rotated half-extent
    V3 e = rotOf(d.ang).dir(d.ext);
    float low = d.p.y - std::fabs(e.y) - 0.08f;
    float gh = world.groundHeight(d.p.x, d.p.z);
    if (low < gh) {
      d.p.y += gh - low;
      if (d.v.y < 0) {
        if (d.v.y < -3.f) burst(V3(d.p.x, gh, d.p.z), 3, 2.f, 0.4f, false, false);
        d.v.y = -d.v.y * 0.32f;
        d.v.x *= 0.62f; d.v.z *= 0.62f;
        d.angVel = d.angVel * 0.55f;
      }
      if (lenXZ(d.v) < 0.6f && std::fabs(d.v.y) < 1.2f) {
        d.rest = true;
        // settle flat: snap pitch/roll so long pieces lie on the ground
        d.ang.x = std::fabs(std::sin(d.ang.x)) > 0.7f ? kPi / 2 * signf(std::sin(d.ang.x)) : 0.f;
        d.ang.z = std::fabs(std::sin(d.ang.z)) > 0.7f ? kPi / 2 * signf(std::sin(d.ang.z)) : 0.f;
        V3 e2 = rotOf(d.ang).dir(d.ext);
        d.p.y = gh + std::fabs(e2.y) + 0.08f;
      }
    }
    // debris doesn't fly through buildings
    V3 n, q = d.p;
    if (world.collide(q, 0.3f, n)) { d.p.x = q.x; d.p.z = q.z; float vn = dot(d.v, n); if (vn < 0) d.v -= n * (vn * 1.5f); }
  }
  debris.erase(std::remove_if(debris.begin(), debris.end(), [](const Debris& d) { return d.life <= 0; }), debris.end());
  for (Flash& f : flashes) f.t += dt;
  flashes.erase(std::remove_if(flashes.begin(), flashes.end(), [](const Flash& f) { return f.t > f.life; }), flashes.end());
}

// ------------------------------------------------------------------ deliveries
void deliver() {
  const Spot& s = targetSpot();
  Toss t;
  t.a = sl.pos + V3(0, 1.8f, 0) - fwdOf(sl.yaw) * 1.2f;
  t.b = s.door;
  t.model = rng.irange(0, 4);
  t.active = true;
  tosses.push_back(t);

  if (G.toWorkshop) {
    G.batch = 0;
    G.timeLeft += 15.f;
    popBig("RELOADED!", C4(255, 240, 120), C4(255, 150, 40));
    popTip("WORKSHOP BONUS +15 SEC", C4(120, 255, 140));
    audio::play(SFX_PICKUP);
    burst(s.door + V3(0, 1, 0), 60, 9.f, 0.6f, true, true);
    pickTarget();
    return;
  }
  float frac = G.tgtTime / G.tgtMax;
  int bonusT;
  const char* rating;
  if (frac > 0.45f) { bonusT = 15; rating = "SPEEDY!"; }
  else if (frac > 0.f) { bonusT = 10; rating = "DELIVERED!"; }
  else { bonusT = 7; rating = "LATE..."; }
  int pts = (100 + (int)(saturate(frac) * 400.f)) / 10 * 10;
  G.score += pts;
  G.timeLeft += (float)bonusT;
  G.batch++;
  G.total++;
  popBig(rating, frac > 0 ? C4(140, 255, 120) : C4(255, 160, 120), frac > 0 ? C4(30, 190, 70) : C4(220, 80, 50));
  char buf[64];
  snprintf(buf, sizeof buf, "+%d PTS   +%d SEC", pts, bonusT);
  popTip(buf, C4(255, 255, 255));
  audio::play(SFX_DELIVER);
  if (G.batch >= kLoad) {
    G.toWorkshop = true;
    navField();
    navRoute();
    G.tgtMax = G.tgtTime = 14.f + routeLen / 10.f;
    popTip("SACK EMPTY! BACK TO THE WORKSHOP", C4(255, 210, 90));
  } else {
    pickTarget();
  }
}

void updateTosses(float dt) {
  for (Toss& t : tosses) {
    if (!t.active) continue;
    t.t += dt / 0.7f;
    if (t.t >= 1) {
      t.active = false;
      burst(t.b, 40, 7.f, 0.5f, true, true);
    }
  }
  tosses.erase(std::remove_if(tosses.begin(), tosses.end(), [](const Toss& t) { return !t.active; }), tosses.end());
}

// ------------------------------------------------------------------ particles & snow
void updateParticles(float dt) {
  for (Particle& p : parts) {
    p.life -= dt;
    p.v.y -= p.grav * dt;
    p.v = p.v * std::exp(-p.drag * dt);
    p.p += p.v * dt;
  }
  parts.erase(std::remove_if(parts.begin(), parts.end(), [](const Particle& p) { return p.life <= 0; }), parts.end());

  // runner snow spray
  float spd = lenXZ(sl.vel);
  if (sl.grounded && spd > 5.f && G.phase != PH_TITLE) {
    float rate = spd * 1.2f + sl.drift * 60.f;
    int n = (int)(rate * dt + rng.f01());
    V3 f = fwdOf(sl.yaw), r = rightOf(sl.yaw);
    for (int i = 0; i < n; i++) {
      float side = rng.chance(0.5f) ? 0.72f : -0.72f;
      V3 p = sl.pos + r * side - f * 1.8f + V3(0, 0.15f, 0);
      V3 v = -f * (spd * 0.08f) + r * (side * rng.range(1.f, 3.f) + sl.drift * signf(-dot(sl.vel, r)) * 4.f) + V3(0, rng.range(1.f, 3.f), 0);
      spawn(p, v, rng.range(0.35f, 0.8f), rng.range(0.35f, 0.8f) * (1 + sl.drift), C4(235, 240, 255, 170), false, 4.f, 2.f);
    }
  }
  // boost sparkle trail (gold, additive)
  if (sl.boosting) {
    V3 f = fwdOf(sl.yaw), r = rightOf(sl.yaw);
    for (int i = 0; i < 3; i++) {
      V3 p = sl.pos - f * 2.1f + r * rng.range(-0.7f, 0.7f) + V3(0, rng.range(0.4f, 1.2f), 0);
      C4 c = rng.chance(0.5f) ? C4(255, 210, 80) : C4(255, 120, 40);
      spawn(p, -f * rng.range(2.f, 8.f) + V3(rng.range(-1, 1), rng.range(-0.5f, 1.5f), rng.range(-1, 1)), rng.range(0.25f, 0.6f), rng.range(0.15f, 0.4f), c, true, 2.f, 1.f);
    }
  }
  // chimney smoke near the camera
  for (V3 c : world.chimneys) {
    if (lenXZ(c - cam.eye) > 110) continue;
    if (rng.f01() < dt * 2.5f)
      spawn(c, V3(rng.range(-0.3f, 0.3f) + 0.6f, rng.range(1.2f, 2.0f), rng.range(-0.3f, 0.3f)), rng.range(2.5f, 4.f), rng.range(1.2f, 2.0f), C4(190, 195, 215, 70), false, -0.2f, 0.3f);
  }
}

void initSnow() {
  flakes.resize(1400);
  for (auto& f : flakes) {
    f.p = V3(rng.range(-50, 50), rng.range(0, 40), rng.range(-50, 50));
    f.s = rng.range(0.05f, 0.14f);
    f.ph = rng.range(0, 6.28f);
    f.sn = std::sin(f.ph);
    f.cs = std::cos(f.ph);
  }
}

void updateSnow(float dt) {
  V3 c = cam.eye;
  int n = std::min((int)flakes.size(), gfx::gQ.flakes);
  float sx = std::sin(G.time * 0.7f) * 0.6f * dt, cx = std::cos(G.time * 0.7f) * 0.6f * dt;
  float cz = std::cos(G.time * 0.5f) * 0.4f * dt, sz = std::sin(G.time * 0.5f) * 0.4f * dt;
  float windX = 0.5f * dt;
  auto wrap = [](float& v, float center, float half) {
    if (v < center - half) v += half * 2;
    else if (v > center + half) v -= half * 2;
    if (v < center - half || v > center + half) v = center + std::fmod(v - center, half);
  };
  for (int i = 0; i < n; i++) {
    Flake& f = flakes[i];
    f.p.y -= (1.4f + f.s * 6.f) * dt;
    // sin(a + ph) = sin(a)*cos(ph) + cos(a)*sin(ph); cos(b + ph) = cos(b)*cos(ph) - sin(b)*sin(ph)
    f.p.x += sx * f.cs + cx * f.sn + windX;
    f.p.z += cz * f.cs - sz * f.sn;
    wrap(f.p.x, c.x, 50.f); wrap(f.p.z, c.z, 50.f);
    if (f.p.y < c.y - 15.f) f.p.y += 40.f;
    else if (f.p.y > c.y + 25.f) f.p.y -= 40.f;
  }
}

// ------------------------------------------------------------------ camera
void updateCamera(float dt) {
  if (G.phase == PH_TITLE) {
    float t = G.titleT * 0.12f;
    V3 c = nodePos(3, 3) + V3(kCell * 0.5f, 0, kCell * 0.5f);
    c.y = world.terrain(c.x, c.z);
    cam.eye = c + V3(std::cos(t) * 42.f, 14.f + std::sin(t * 0.7f) * 4.f, std::sin(t) * 42.f);
    cam.at = c + V3(0, 11.f, 0);
    cam.fov = 1.05f;
    return;
  }
  float spd = lenXZ(sl.vel);
  // follow the velocity direction when moving fast so drifts look dramatic
  float velYaw = spd > 4 ? yawOf(sl.vel) : sl.yaw;
  float blend = saturate((spd - 4.f) / 20.f) * 0.55f;
  float vf = dot(sl.vel, fwdOf(sl.yaw));
  if (vf < -1.f) blend = 0;  // reversing: stay behind the sleigh
  float desired = sl.yaw + wrapAngle(velYaw - sl.yaw) * blend;
  G.camYaw = dampAngle(G.camYaw, desired, 5.f, dt);
  V3 back = fwdOf(G.camYaw);
  float dist = 8.6f + spd * 0.04f, height = 3.4f + spd * 0.012f;
  V3 wantEye = sl.pos - back * dist + V3(0, height, 0);
  V3 wantAt = sl.pos + back * 3.5f + V3(0, 1.6f, 0);
  cam.eye = dampV(cam.eye, wantEye, 10.f, dt);
  cam.eye.y = std::max(cam.eye.y, sl.pos.y + 1.5f);
  cam.eye.y = std::max(cam.eye.y, world.groundHeight(cam.eye.x, cam.eye.z) + 1.2f);  // don't dip into a hill behind
  cam.at = dampV(cam.at, wantAt, 16.f, dt);
  // keep the camera out of buildings: march from the sleigh toward the eye and stop before a wall
  {
    V3 from = sl.pos + V3(0, 1.8f, 0), to = cam.eye;
    float L = len(to - from);
    V3 dir = (to - from) * (1.f / std::max(L, 0.01f));
    for (float t = 0.5f; t < L; t += 0.35f) {
      V3 q = from + dir * t;
      bool inside = false;
      for (const Box2& bx : world.boxes)
        if (q.y < bx.h + 0.4f && q.x > bx.x0 - 0.4f && q.x < bx.x1 + 0.4f && q.z > bx.z0 - 0.4f && q.z < bx.z1 + 0.4f) { inside = true; break; }
      if (inside) { cam.eye = from + dir * std::max(0.5f, t - 0.4f); break; }
    }
  }
  float fovT = 1.08f + saturate(spd / 45.f) * 0.22f + (sl.boosting ? 0.12f : 0.f);
  cam.fov = damp(cam.fov, fovT, 4.f, dt);
  if (G.shake > 0) {
    float s = G.shake * G.shake * 0.6f;
    cam.eye += V3(rng.range(-s, s), rng.range(-s, s), rng.range(-s, s));
    G.shake = std::max(0.f, G.shake - dt * 2.2f);
  }
  // model-inspection views for test renders: XT_DEBUG_CAM=front|side|chase|aerial|road|car
  // (web: ?carcam orbits the nearest traffic car)
  static const char* dbg = getenv("XT_DEBUG_CAM");
  if (dbg && G.phase != PH_TITLE) {
    V3 f = fwdOf(sl.yaw), r = rightOf(sl.yaw);
    V3 off = !strcmp(dbg, "front") ? f * 3.6f + r * 1.4f + V3(0, 2.3f, 0)
           : !strcmp(dbg, "side")  ? r * 3.8f + f * 0.4f + V3(0, 2.0f, 0)
                                   : -f * 3.2f + r * 1.2f + V3(0, 3.0f, 0);
    cam.eye = sl.pos + off;
    cam.at = sl.pos + V3(0, 1.7f, 0) + f * 0.2f;
    cam.fov = 0.9f;
    if (!strcmp(dbg, "aerial")) { cam.eye = sl.pos - f * 70.f + V3(0, 32.f, 0); cam.at = sl.pos + f * 60.f; cam.fov = 1.1f; }
    if (!strcmp(dbg, "road")) { cam.eye = sl.pos - f * 6.f + V3(0, 2.2f, 0); cam.at = sl.pos + f * 80.f + V3(0, 2.f, 0); cam.fov = 1.0f; }
    if (!strcmp(dbg, "car") && !cars.empty()) {
      static int pick = -1;
      static float pickT = 0;
      pickT -= dt;
      if (pick < 0 || pickT <= 0) {  // a new car every few seconds: the nearest one
        float bd = 1e9f;
        for (int i = 0; i < (int)cars.size(); i++) { float d = lenXZ(cars[i].pos - sl.pos); if (d < bd && i != pick) { bd = d; pick = i; } }
        pickT = 4.f;
      }
      const Car& c = cars[pick];
      float a = G.time * 0.6f;
      cam.eye = c.pos + V3(std::cos(a) * 6.5f, 2.4f, std::sin(a) * 6.5f);
      cam.at = c.pos + V3(0, 0.8f, 0);
      cam.fov = 0.8f;
    }
  }
}

// ------------------------------------------------------------------ rendering
// ---- boost flames: two kart-style exhaust jets out of the sleigh's tail, each a stack of
// additive tongues (red-orange outside, yellow, white-hot core) plus a blue-white nozzle flare.
// Seen from the chase camera the tongues foreshorten, so a few camera-facing puffs along the
// jet keep it reading as a cone of fire.
std::vector<gfx::FxVtx> fxFlameBeam, fxFlameDisc;

void flameTongue(std::vector<gfx::FxVtx>& out, V3 base, V3 axis, float len, float w, C4 col) {
  V3 toCam = norm(cam.eye - base);
  V3 side = cross(axis, toCam);
  float sl2 = dot(side, side);
  if (sl2 < 1e-4f) return;  // looking straight down the jet: the puffs cover it
  side = side * (1.f / std::sqrt(sl2));
  V3 tip = base + axis * len;
  auto P = [&](V3 p, float u, float v) {
    gfx::FxVtx f;
    f.x = p.x; f.y = p.y; f.z = p.z; f.u = u; f.v = v;
    f.r = col.r; f.g = col.g; f.b = col.b; f.a = col.a;
    return f;
  };
  // FX_BEAM: alpha = (1-|u|)^2 (1-v)^2, so v=0 at the nozzle (bright) and 1 at the tip
  gfx::FxVtx a = P(base - side * w, -1, 0), b = P(base + side * w, 1, 0);
  gfx::FxVtx c = P(tip + side * (w * 0.35f), 1, 1), d = P(tip - side * (w * 0.35f), -1, 1);
  out.push_back(a); out.push_back(b); out.push_back(c);
  out.push_back(a); out.push_back(c); out.push_back(d);
}

void flamePuff(std::vector<gfx::FxVtx>& out, V3 c, float s, C4 col) {
  V3 fwd = norm(cam.at - cam.eye);
  V3 right = norm(cross(fwd, V3(0, 1, 0)));
  V3 up = cross(right, fwd);
  auto P = [&](float x, float y) {
    V3 p = c + right * (x * s) + up * (y * s);
    gfx::FxVtx f;
    f.x = p.x; f.y = p.y; f.z = p.z; f.u = x; f.v = y;
    f.r = col.r; f.g = col.g; f.b = col.b; f.a = col.a;
    return f;
  };
  gfx::FxVtx a = P(-1, -1), b = P(1, -1), cc = P(1, 1), d = P(-1, 1);
  out.push_back(a); out.push_back(b); out.push_back(cc);
  out.push_back(a); out.push_back(cc); out.push_back(d);
}

void drawBoostFlames(const M4& sm) {
  static float on = 0, lastT = 0;
  float fdt = clampf(G.time - lastT, 0.f, 0.1f);
  lastT = G.time;
  on = sl.boosting ? 1.f : std::max(0.f, on - fdt * 6.f);  // short tail-off when the boost ends
  if (on <= 0.01f) return;
  fxFlameBeam.clear(); fxFlameDisc.clear();
  const float t = G.time;
  const float flare = 1.f + boostFlare * 0.8f;
  for (int j = 0; j < 2; j++) {
    float sx = j ? 0.42f : -0.42f;
    V3 nozzle = sm.point(V3(sx, 0.72f, -2.2f));
    V3 axis = norm(sm.dir(V3(sx * 0.25f, 0.22f, -1.f)));
    // fast irregular flicker, different per jet
    float fl = 0.82f + 0.12f * std::sin(t * 41.f + j * 2.1f) + 0.08f * std::sin(t * 67.f + j * 5.3f) + rng.range(-0.06f, 0.06f);
    float L = 2.6f * fl * flare * on, W = 0.62f * flare * on;
    flameTongue(fxFlameBeam, nozzle, axis, L * 1.25f, W * 1.35f, C4(255, 70, 20, 170));   // red-orange outer
    flameTongue(fxFlameBeam, nozzle, axis, L, W, C4(255, 150, 30, 220));                  // orange
    flameTongue(fxFlameBeam, nozzle, axis, L * 0.6f, W * 0.6f, C4(255, 230, 110, 255));  // yellow
    flameTongue(fxFlameBeam, nozzle, axis, L * 0.3f, W * 0.55f, C4(255, 250, 220, 200));  // white-hot core
    // puffs along the jet so it reads as a cone from behind
    for (int k = 0; k < 4; k++) {
      float u = (k + 0.5f) / 4.f;
      float s = (0.8f - u * 0.35f) * W * 1.7f;
      C4 c = k == 0 ? C4(255, 220, 120, 200) : k == 1 ? C4(255, 150, 40, 170) : k == 2 ? C4(255, 90, 20, 140) : C4(220, 50, 15, 100);
      flamePuff(fxFlameDisc, nozzle + axis * (L * u * 0.9f), s, c);
    }
    flamePuff(fxFlameDisc, nozzle, 0.5f * flare * on, C4(130, 190, 255, 230));  // blue-white nozzle flare
    flamePuff(fxFlameDisc, nozzle - axis * 0.05f, 1.4f * flare * on, C4(255, 140, 50, 90));  // heat glow
  }
  gfx::drawFx(cam, env, fxFlameDisc, true, gfx::FX_DISC);
  gfx::drawFx(cam, env, fxFlameBeam, true, gfx::FX_BEAM);
}

void drawWorld3D(int sw, int sh) {
  glViewport(0, 0, sw, sh);
  glClearColor(env.fogCol.x, env.fogCol.y, env.fogCol.z, 1);
  glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
  cam.aspect = (float)sw / (float)std::max(1, sh);
  cam.viewH = std::max(1, sh);
  cam.drawDist = gfx::gQ.drawDist;
  env.fogDensity = 0.0062f * std::max(1.f, 250.f / gfx::gQ.drawDist);  // thicker fog hides the shorter draw distance
  cam.update();

  // opaque scene first (nearest first), sky last: it only fills pixels nothing else covered,
  // instead of shading the whole screen and then being painted over
  gfx::beginWorld(cam, env);
  world.draw(cam, env);

  // sleigh
  M4 sm = M4::translate(sl.pos + V3(0, 0.08f + std::sin(sl.bob) * 0.03f, 0)) * M4::rotY(sl.yaw) * M4::rotZ(sl.lean) * M4::rotX(sl.pitch);
  gfx::drawModel(mSleigh, sm, false);
  int load = G.toWorkshop ? 0 : kLoad - G.batch;
  if (G.phase == PH_TITLE) load = kLoad;
  static const V3 slots[kLoad] = {{-0.42f, 1.0f, -0.75f}, {0.42f, 1.0f, -0.8f}, {0.f, 1.0f, -1.1f}, {-0.3f, 1.55f, -1.0f}, {0.32f, 1.5f, -1.15f}};
  for (int i = 0; i < load; i++)
    gfx::drawModel(mGift[i % 5], sm * M4::translate(slots[i]) * M4::rotY(i * 0.7f) * M4::scale({0.62f, 0.62f, 0.62f}), false);
  // flying gifts
  for (const Toss& t : tosses) {
    V3 p = lerp(t.a, t.b, t.t) + V3(0, std::sin(t.t * kPi) * 4.f, 0);
    gfx::drawModel(mGift[t.model], M4::translate(p) * M4::rotY(t.t * 9.f) * M4::rotX(t.t * 5.f) * M4::scale({0.6f, 0.6f, 0.6f}), false);
  }
  // traffic
  for (const Car& c : cars) {
    // cars are visible far down long streets, so cut them off at the fog wall rather than a short fixed range
    float carD = lenXZ(c.pos - cam.eye);
    if (carD > cam.drawDist || !cam.visible(c.pos - V3(3, 0, 3), c.pos + V3(3, 3, 3))) continue;
    bool nearCar = carD < kCarNearLod;
    gfx::drawModel(nearCar ? mCarNear[c.model][c.damage] : mCarFar[c.model], M4::translate(c.pos) * M4::rotY(c.yaw), false);
  }
  for (const Debris& d : debris) gfx::drawModel(*d.m, M4::translate(d.p) * rotOf(d.ang) * M4::scale({d.scale, d.scale, d.scale}), false);
  for (const Skater& k : skaters) {
    V3 p = k.c + V3(std::cos(k.a) * k.r, 0, std::sin(k.a) * k.r);
    if (lenXZ(p - cam.eye) > 120 || !cam.visible(p - V3(1.5f, 0, 1.5f), p + V3(1.5f, 2.5f, 1.5f))) continue;
    V3 tang(-std::sin(k.a) * signf(k.w), 0, std::cos(k.a) * signf(k.w));
    float yaw = yawOf(tang) + k.spin * k.spin * 9.f;
    gfx::drawModel(pedModel(k.model), M4::translate(p) * M4::rotY(yaw) * M4::rotZ(0.25f * signf(k.w)), false);
  }
  for (const Elf& e : elves) {
    if (lenXZ(e.pos - cam.eye) > 120 || !cam.visible(e.pos - V3(1.2f, 0, 1.2f), e.pos + V3(1.2f, 2.5f, 1.2f))) continue;
    gfx::drawModel(pedModel(e.model), M4::translate(e.pos) * M4::rotY(e.yaw), false);
  }
  for (const Snowman& s : snowmen) {
    if (!s.alive || lenXZ(s.pos - cam.eye) > 150 || !cam.visible(s.pos - V3(1.5f, 0, 1.5f), s.pos + V3(1.5f, 3.0f, 1.5f))) continue;
    gfx::drawModel(mSnowman, M4::translate(s.pos) * M4::rotY(s.yaw), false);
  }
  // target marker arrow (bobbing, spinning, pointing down at the roof)
  bool playing = G.phase == PH_PLAY || G.phase == PH_COUNTDOWN;
  if (playing && (G.target >= 0 || G.toWorkshop)) {
    const Spot& s = targetSpot();
    V3 p = s.top + V3(0, std::sin(G.time * 3.f) * 0.8f, 0);
    gfx::drawModel(G.toWorkshop ? mArrowGold : mArrow, M4::translate(p) * M4::rotY(G.time * 1.5f) * M4::rotX(kPi / 2) * M4::scale({2.2f, 2.2f, 2.2f}), false);
  }

  gfx::drawSky(cam, env);

  // ---- FX quads
  fxShadow.clear(); fxGlow.clear(); fxRing.clear(); fxBeam.clear();
  if (!gfx::gFxGround) gfx::gFxGround = [](float x, float z) { return world.groundHeight(x, z); };
  gfx::fxQuadFlat(fxShadow, V3(sl.pos.x, world.groundHeight(sl.pos.x, sl.pos.z) + 0.04f, sl.pos.z), 1.3f, 2.6f, sl.yaw, C4(0, 0, 15, (int)(150 * saturate(1.f - (sl.pos.y - world.groundHeight(sl.pos.x, sl.pos.z)) * 0.2f))));
  for (const Car& c : cars) {
    if (lenXZ(c.pos - cam.eye) > 110 || !cam.visible(c.pos - V3(8, 0, 8), c.pos + V3(8, 3, 8))) continue;
    gfx::fxQuadFlat(fxShadow, c.pos + V3(0, 0.05f, 0), 1.3f, 2.8f, c.yaw, C4(0, 0, 15, 140));
    if (lenXZ(c.pos - cam.eye) > 75) continue;  // headlight pools: big blended quads, only up close
    V3 f = fwdOf(c.yaw);
    gfx::fxQuadFlat(fxGlow, c.pos + f * 7.5f + V3(0, 0.06f, 0), 2.6f, 5.5f, c.yaw, C4(255, 230, 170, 90));
    gfx::fxQuadFlat(fxGlow, c.pos - f * 2.8f + V3(0, 0.06f, 0), 1.4f, 1.0f, c.yaw, C4(255, 30, 20, 90));
  }
  for (const Elf& e : elves) {
    if (lenXZ(e.pos - cam.eye) > 80 || !cam.visible(e.pos - V3(1.f, 0.5f, 1.f), e.pos + V3(1.f, 1.f, 1.f))) continue;
    float gh = world.groundHeight(e.pos.x, e.pos.z);
    gfx::fxQuadFlat(fxShadow, V3(e.pos.x, gh + 0.05f, e.pos.z), 0.4f, 0.4f, 0, C4(0, 0, 15, 120));
  }
  // sleigh tail-light glow on the snow + boost glow
  {
    V3 f = fwdOf(sl.yaw);
    float gh = world.groundHeight(sl.pos.x, sl.pos.z);
    gfx::fxQuadFlat(fxGlow, V3(sl.pos.x, gh + 0.06f, sl.pos.z) - f * 2.6f, 1.8f, 1.4f, sl.yaw, C4(255, 40, 30, 110));
    if (sl.boosting) gfx::fxQuadFlat(fxGlow, V3(sl.pos.x, gh + 0.07f, sl.pos.z) - f * 3.f, 2.2f, 3.5f, sl.yaw, C4(255, 170, 60, 140));
    if (dot(sl.vel, f) < -0.4f) {  // reversing: white reverse lights, and their pool on the snow
      V3 r = rightOf(sl.yaw);
      gfx::fxQuadFlat(fxGlow, V3(sl.pos.x, gh + 0.08f, sl.pos.z) - f * 3.4f, 1.7f, 2.4f, sl.yaw, C4(255, 255, 235, 120));
      for (float sx : {-1.f, 1.f}) {
        V3 lens = sl.pos - f * 2.16f + r * (0.4f * sx) + V3(0, 0.63f, 0);
        flamePuff(fxGlow, lens, 0.34f, C4(255, 255, 240, 255));
        flamePuff(fxGlow, lens, 0.75f, C4(255, 250, 220, 90));
      }
    }
  }
  if (playing && (G.target >= 0 || G.toWorkshop)) {
    const Spot& s = targetSpot();
    C4 c = G.toWorkshop ? C4(255, 200, 60, 230) : C4(60, 255, 100, 230);
    gfx::fxQuadFlat(fxRing, s.pos + V3(0, 0.08f, 0), kDeliverRadius, kDeliverRadius, 0, c);
    for (int k = 0; k < 3; k++) gfx::fxQuadVert(fxBeam, s.pos, 2.2f, 28.f, k * kPi / 3 + G.time * 0.3f, c.withA(110));
  }
  gfx::drawFx(cam, env, fxShadow, false, gfx::FX_DISC);
  gfx::drawFx(cam, env, fxGlow, true, gfx::FX_DISC);
  gfx::drawFx(cam, env, fxRing, true, gfx::FX_RING);
  gfx::drawFx(cam, env, fxBeam, true, gfx::FX_BEAM);
  drawBoostFlames(sm);

  // ---- glows (static city lights + dynamic vehicle lights)
  if (gfx::gQ.glows && !(gfx::gQ.skip & gfx::SKIP_GLOWS)) world.drawGlows(cam, env);
  dynGlow.clear();
  auto G2 = [&](V3 p, float s, C4 c) { dynGlow.push_back({p.x, p.y, p.z, s, c.r, c.g, c.b, c.a, 0}); };
  for (const Car& c : cars) {
    if (lenXZ(c.pos - cam.eye) > 160 || !cam.visible(c.pos - V3(4, 0, 4), c.pos + V3(4, 2, 4))) continue;
    V3 f = fwdOf(c.yaw), r = rightOf(c.yaw);
    float L, ly;
    models::carDims(kCarVariants[c.model].type, L, ly);
    G2(c.pos + f * (L + 0.1f) + r * 0.62f + V3(0, ly, 0), 1.3f, C4(255, 245, 210, 220));
    G2(c.pos + f * (L + 0.1f) - r * 0.62f + V3(0, ly, 0), 1.3f, C4(255, 245, 210, 220));
    G2(c.pos - f * (L + 0.1f) + r * 0.65f + V3(0, ly, 0), 0.9f, C4(255, 40, 30, 200));
    G2(c.pos - f * (L + 0.1f) - r * 0.65f + V3(0, ly, 0), 0.9f, C4(255, 40, 30, 200));
  }
  {
    V3 r = rightOf(sl.yaw), f = fwdOf(sl.yaw);
    float brake = 1.f;
    G2(sl.pos - f * 2.15f + r * 0.62f + V3(0, 0.8f, 0), 1.0f * brake, C4(255, 50, 30, 230));
    G2(sl.pos - f * 2.15f - r * 0.62f + V3(0, 0.8f, 0), 1.0f * brake, C4(255, 50, 30, 230));
  }
  if (playing && (G.target >= 0 || G.toWorkshop)) {
    const Spot& s = targetSpot();
    G2(s.top, 7.f, G.toWorkshop ? C4(255, 200, 60, 120) : C4(80, 255, 120, 120));
  }
  for (const Flash& f : flashes) {
    float k = 1.f - f.t / f.life;
    G2(f.p, f.size * (0.6f + 0.6f * k), f.c.withA((int)(255 * k)));
  }
  for (const Debris& d : debris)  // smashed lamp heads keep glowing as they tumble
    if (d.m == &mLampPole && d.life > 3.f) G2(d.p + rotOf(d.ang).dir(V3(0, 2.5f, 1.1f)), 2.2f, C4(255, 190, 120, 200));
  if (gfx::gQ.glows && !(gfx::gQ.skip & gfx::SKIP_GLOWS)) gfx::drawPoints(cam, env, dynGlow.data(), (int)dynGlow.size(), true, 0);

  // ---- particles
  ptsAdd.clear(); ptsAlpha.clear();
  for (const Particle& p : parts) {
    float k = p.life / p.maxLife;
    C4 c = p.c;
    c.a = (uint8_t)(c.a * std::min(1.f, k * 2.f));
    gfx::PointVtx v{p.p.x, p.p.y, p.p.z, p.size * (p.add ? 1.f : (1.5f - k * 0.5f)), c.r, c.g, c.b, c.a, 0};
    (p.add ? ptsAdd : ptsAlpha).push_back(v);
  }
  if (!(gfx::gQ.skip & gfx::SKIP_PARTICLES)) {
    gfx::drawPoints(cam, env, ptsAlpha.data(), (int)ptsAlpha.size(), false, 0);
    gfx::drawPoints(cam, env, ptsAdd.data(), (int)ptsAdd.size(), true, 0);
  }
  // ---- falling snow (cull flakes behind the camera before uploading)
  if (!(gfx::gQ.skip & gfx::SKIP_SNOW)) {
    ptsAlpha.clear();
    V3 camFwd = norm(cam.at - cam.eye);
    int nf = std::min((int)flakes.size(), gfx::gQ.flakes);
    for (int i = 0; i < nf; i++) {
      const Flake& f = flakes[i];
      if (dot(f.p - cam.eye, camFwd) < 0.5f) continue;
      ptsAlpha.push_back({f.p.x, f.p.y, f.p.z, f.s, 240, 245, 255, 200, f.ph});
    }
    gfx::drawPoints(cam, env, ptsAlpha.data(), (int)ptsAlpha.size(), false, 0);
  }

  // guide arrow floating ahead of the sleigh: drawn last in the front 0.5% of the depth range
  // (avoids a mid-frame depth clear on tile-based GPUs while still self-occluding cleanly)
  if (playing && (G.target >= 0 || G.toWorkshop)) {
    V3 g = guidePoint();
    float gy = yawOf(g - sl.pos);
    G.arrowYaw = dampAngle(G.arrowYaw, gy, 8.f, 1.f / 60.f);
    V3 ap = sl.pos + fwdOf(G.camYaw) * 2.0f + V3(0, 4.0f + std::sin(G.time * 4.f) * 0.12f, 0);
    // tilt the arrow's plane toward the camera so it always reads clearly, then spin within that plane
    M4 am = M4::translate(ap) * M4::rotY(G.camYaw) * M4::rotX(-0.75f) * M4::rotY(G.arrowYaw - G.camYaw) * M4::scale({1.1f, 1.1f, 1.1f});
    gfx::beginWorld(cam, env);
    glDisable(GL_BLEND);
    glEnable(GL_DEPTH_TEST);
    glDepthMask(GL_TRUE);
    glDepthRangef(0.0f, 0.005f);
    gfx::drawModel(G.toWorkshop ? mArrowGold : mArrow, am, false);
    glDepthRangef(0.0f, 1.0f);
  }
}

// ------------------------------------------------------------------ HUD
ui::TextStyle style(float size, C4 top, C4 bottom, C4 outline, float ow, int align = ui::LEFT) {
  ui::TextStyle s;
  s.size = size; s.top = top; s.bottom = bottom; s.outline = outline; s.outlineW = ow; s.align = align;
  s.shadowOff = size * 0.06f;
  s.shadow = C4(0, 0, 20, 150);
  return s;
}

const C4 kYellowT(255, 245, 90), kYellowB(255, 160, 20), kOutline(70, 10, 10), kWhite(255, 255, 255), kNavy(10, 15, 50);

void checker(float x, float y, float w, float h, float sq) {
  for (float yy = 0; yy < h - 0.1f; yy += sq)
    for (float xx = 0; xx < w - 0.1f; xx += sq) {
      bool dark = ((int)(xx / sq) + (int)(yy / sq)) % 2;
      ui::rect(x + xx, y + yy, sq, sq, dark ? C4(15, 15, 20) : C4(245, 245, 245));
    }
}

void drawLogo(float cx, float y, float scale) {
  // "JINGLE" in yellow->orange with a dark outline, "RUSH" in red with a white outline (as on the poster)
  ui::TextStyle a = style(130 * scale, C4(255, 250, 120), C4(255, 150, 10), C4(60, 20, 10), 7 * scale, ui::CENTER);
  a.shadowOff = 8 * scale;
  ui::text("JINGLE", cx - 40 * scale, y, a);
  ui::TextStyle b = style(150 * scale, C4(255, 70, 60), C4(190, 10, 20), C4(255, 255, 255), 7 * scale, ui::CENTER);
  b.shadowOff = 9 * scale;
  ui::text("RUSH", cx + 40 * scale, y + 105 * scale, b);
  // checkered taxi strips either side, placed from the measured text and drawn at a fixed
  // size on whole pixels (scaling them with the pulse made the squares shimmer)
  float wTop = ui::measure("JINGLE", 130), wBot = ui::measure("RUSH", 150);
  float lx = std::floor(cx + 20 - wBot * 0.5f - 24 - 130), rx = std::floor(cx - 40 + wTop * 0.5f + 24);
  checker(lx, std::floor(y + 160), 130, 26, 13);
  checker(rx, std::floor(y + 50), 130, 26, 13);
  // swoosh underline
  ui::quad({cx - 240 * scale, y + 262 * scale}, {cx + 300 * scale, y + 248 * scale}, {cx + 290 * scale, y + 262 * scale}, {cx - 250 * scale, y + 272 * scale},
           C4(220, 20, 30), C4(255, 60, 40), C4(255, 60, 40), C4(220, 20, 30));
}

void drawSpeedo(float cx, float cy, float kmh) {
  const int segs = 15;
  float a0 = 3.55f, a1 = 0.95f;  // radians, sweep clockwise from lower-left to upper-right
  float frac = saturate(kmh / 170.f);
  for (int i = 0; i < segs; i++) {
    float t0 = lerpf(a0, a1, (float)i / segs), t1 = lerpf(a0, a1, (float)(i + 1) / segs - 0.012f);
    float k = (float)i / (segs - 1);
    C4 c = k < 0.5f ? mixC(C4(40, 220, 60), C4(250, 225, 40), k * 2) : mixC(C4(250, 225, 40), C4(240, 50, 40), (k - 0.5f) * 2);
    bool lit = (float)i / segs < frac;
    ui::arc(cx, cy, 78, 112, t0, t1, C4(0, 0, 20, 170), 3);
    ui::arc(cx, cy, 82, 108, t0, t1, lit ? c : c.scaled(0.3f).withA(170), 3);
  }
  char buf[16];
  snprintf(buf, sizeof buf, "%d", (int)kmh);
  ui::text(buf, cx + 30, cy - 42, style(76, kWhite, C4(210, 220, 255), kNavy, 5, ui::CENTER));
  ui::text("KM/H", cx + 30, cy + 26, style(28, kWhite, kWhite, kNavy, 3, ui::CENTER));
  // boost meter under the dial
  float bw = 170, bx = cx - 60, by = cy + 64;
  ui::rect(bx - 3, by - 3, bw + 6, 20, C4(0, 0, 20, 180));
  ui::rectGrad(bx, by, bw * sl.boost, 14, C4(255, 230, 120), C4(255, 120, 20));
  ui::text("REINDEER RUSH", bx, by + 17, style(22, kYellowT, kYellowB, kNavy, 2));
}

// ---- GPS minimap: heading-up, centred on the sleigh, route highlighted
void mmLine(V2 a, V2 b, float w, C4 c) {
  V2 d = b - a;
  float L = len(d);
  if (L < 0.01f) return;
  V2 n(-d.y / L * w * 0.5f, d.x / L * w * 0.5f);
  ui::quad(a + n, b + n, b - n, a - n, c, c, c, c);
}
bool clipCircle(V2& a, V2& b, V2 c, float R) {
  V2 d = b - a, f = a - c;
  float A = dot(d, d), Bq = 2 * dot(f, d), C = dot(f, f) - R * R;
  float disc = Bq * Bq - 4 * A * C;
  if (disc <= 0 || A < 1e-6f) return false;
  float sq = std::sqrt(disc), t0 = std::max(0.f, (-Bq - sq) / (2 * A)), t1 = std::min(1.f, (-Bq + sq) / (2 * A));
  if (t0 >= t1) return false;
  V2 a2 = a + d * t0, b2 = a + d * t1;
  a = a2; b = b2;
  return true;
}

void drawMinimap(float cx, float cy, float R) {
  const float range = 165.f, s = R / range;
  V3 f = fwdOf(G.camYaw), r = rightOf(G.camYaw);
  V2 c(cx, cy);
  auto M = [&](V3 p) { V3 d = p - sl.pos; return V2(cx + (d.x * r.x + d.z * r.z) * s, cy - (d.x * f.x + d.z * f.z) * s); };
  // frame + background
  ui::arc(cx, cy, R + 4, R + 9, 0, 2 * kPi, C4(10, 10, 30, 200), 32);
  ui::arc(cx, cy, R, R + 4, 0, 2 * kPi, C4(255, 215, 90), 32);
  ui::arc(cx, cy, 0, R, 0, 2 * kPi, C4(12, 22, 52, 215), 32);
  auto cells = [&](float x0, float z0, float x1, float z1, C4 col) {
    if (x1 < sl.pos.x - range || x0 > sl.pos.x + range || z1 < sl.pos.z - range || z0 > sl.pos.z + range) return;
    const float cs = 16.f;
    float sx0 = std::max(x0, sl.pos.x - range), sx1 = std::min(x1, sl.pos.x + range);
    float sz0 = std::max(z0, sl.pos.z - range), sz1 = std::min(z1, sl.pos.z + range);
    for (float z = sz0; z < sz1; z += cs)
      for (float x = sx0; x < sx1; x += cs) {
        float xe = std::min(x + cs, sx1), ze = std::min(z + cs, sz1);
        V3 mid((x + xe) * 0.5f, 0, (z + ze) * 0.5f);
        if (lenXZ(mid - sl.pos) > range) continue;
        if (len(M(mid) - c) > R - 4) continue;
        ui::quad(M(V3(x, 0, z)), M(V3(xe + 0.5f, 0, z)), M(V3(xe + 0.5f, 0, ze + 0.5f)), M(V3(x, 0, ze + 0.5f)), col, col, col, col);
      }
  };
  for (const Box2& b : world.green) cells(b.x0, b.z0, b.x1, b.z1, C4(30, 80, 50, 230));
  for (const Box2& b : world.water) cells(b.x0, b.z0, b.x1, b.z1, C4(30, 70, 150, 240));
  for (const Circle& ic : world.ice) {
    V2 p = M(V3(ic.x, 0, ic.z));
    if (len(p - c) + ic.r * s < R) ui::arc(p.x, p.y, 0, ic.r * s, 0, 2 * kPi, C4(170, 210, 255, 230), 20);
  }
  // roads
  for (const Edge& e : world.edges) {
    V3 a = world.nodePos(e.a), b = world.nodePos(e.b), d = norm(b - a);
    a = a - d * (kRoadW * 0.5f); b = b + d * (kRoadW * 0.5f);
    V2 ma = M(a), mb = M(b);
    if (!clipCircle(ma, mb, c, R - 3)) continue;
    mmLine(ma, mb, kRoadW * s, e.bridge ? C4(200, 160, 120) : C4(140, 150, 185));
  }
  // route
  for (int pass = 0; pass < 2; pass++)
    for (size_t i = 1; i < route.size(); i++) {
      V2 a = M(route[i - 1]), b = M(route[i]);
      if (!clipCircle(a, b, c, R - 3)) continue;
      C4 col = pass ? (G.toWorkshop ? C4(255, 210, 60) : C4(90, 255, 130)) : C4(0, 40, 10, 220);
      mmLine(a, b, pass ? 5.f : 9.f, col);
      if (pass) ui::arc(b.x, b.y, 0, 2.5f, 0, 2 * kPi, col, 8);
    }
  // workshop icon when it isn't the target
  if (!G.toWorkshop) {
    V2 p = M(world.workshop.pos);
    if (len(p - c) < R - 8) { ui::rect(p.x - 5, p.y - 5, 10, 10, C4(255, 200, 40)); ui::rect(p.x - 2, p.y - 5, 4, 10, C4(200, 30, 40)); }
  }
  // target (clamped to the rim when off-map)
  {
    V2 p = M(targetSpot().pos);
    V2 d = p - c;
    float L = len(d);
    bool off = L > R - 10;
    if (off) p = c + d * ((R - 10) / L);
    float pulse = 1.f + 0.25f * std::sin(G.time * 8.f);
    C4 col = G.toWorkshop ? C4(255, 200, 40) : C4(80, 255, 120);
    ui::arc(p.x, p.y, 0, 9.f * pulse, 0, 2 * kPi, C4(10, 20, 10, 220), 16);
    ui::arc(p.x, p.y, 0, 6.5f * pulse, 0, 2 * kPi, col, 16);
    if (!off) ui::arc(p.x, p.y, 11.f * pulse, 13.f * pulse, 0, 2 * kPi, col, 20);
  }
  // north marker
  {
    V2 n = M(sl.pos + V3(0, 0, -1)) - c;
    n = n * (1.f / std::max(len(n), 1e-4f));
    V2 p = c + n * (R - 13);
    ui::text("N", p.x, p.y - 11, style(22, kWhite, kWhite, kNavy, 2, ui::CENTER));
  }
  // the sleigh
  ui::quad({cx, cy - 13}, {cx + 10, cy + 10}, {cx, cy + 5}, {cx - 10, cy + 10}, kWhite, kWhite, kWhite, kWhite);
  C4 red(230, 30, 40);
  ui::quad({cx, cy - 9}, {cx + 7, cy + 7}, {cx, cy + 3}, {cx - 7, cy + 7}, red, red, red, red);
  // turn-by-turn hint above the map
  char buf[48];
  int dist = (int)(navHint.dist / 10.f + 0.5f) * 10;
  switch (navHint.kind) {
    case NAV_LEFT: if (navHint.dist < 15) snprintf(buf, sizeof buf, "< TURN LEFT NOW!"); else snprintf(buf, sizeof buf, "< LEFT IN %dM", dist); break;
    case NAV_RIGHT: if (navHint.dist < 15) snprintf(buf, sizeof buf, "TURN RIGHT NOW! >"); else snprintf(buf, sizeof buf, "RIGHT IN %dM >", dist); break;
    case NAV_UTURN: snprintf(buf, sizeof buf, "TURN AROUND!"); break;
    case NAV_ARRIVE: snprintf(buf, sizeof buf, "ARRIVING!"); break;
    default: snprintf(buf, sizeof buf, "STRAIGHT %dM", dist); break;
  }
  bool urgent = navHint.kind == NAV_UTURN || ((navHint.kind == NAV_LEFT || navHint.kind == NAV_RIGHT) && navHint.dist < 40);
  C4 t = urgent ? C4(255, 240, 120) : C4(150, 255, 170), b = urgent ? C4(255, 150, 30) : C4(40, 200, 90);
  ui::text(buf, cx, cy - R - 46, style(32, t, b, kNavy, 3, ui::CENTER));
}

void drawHud(int sw, int sh) {
  ui::begin(sw, sh);
  float W = ui::width(), H = ui::height();

  // speed lines while boosting (screen-space streaks)
  if (G.boostLines > 0.01f) {
    Rng lr((uint32_t)(G.time * 30) + 1);
    for (int i = 0; i < 26; i++) {
      float a = lr.range(0, 6.28f), r0 = lr.range(260, 420), r1 = r0 + lr.range(120, 260);
      V2 c(W / 2, H * 0.55f), d(std::cos(a), std::sin(a));
      V2 p0 = c + d * r0, p1 = c + d * r1, n(-d.y * 1.5f, d.x * 1.5f);
      C4 col(255, 255, 255, (int)(90 * G.boostLines));
      ui::quad(p0 - n, p0 + n, p1 + n, p1 - n, col.withA(0), col.withA(0), col, col);
    }
  }

  if (G.phase == PH_TITLE) {
    float t = G.titleT;
    ui::rectGrad(0, 0, W, H * 0.5f, C4(0, 0, 30, 120), C4(0, 0, 30, 0));
    drawLogo(W * 0.5f, 60, 1.0f + 0.006f * std::sin(t * 3));
    ui::text("DELIVER PRESENTS... BEFORE CHRISTMAS!", W * 0.5f, 360, style(44, kYellowT, kYellowB, kOutline, 4, ui::CENTER));
    if (std::fmod(t, 1.0f) < 0.65f) ui::text("PRESS ENTER / START", W * 0.5f, 470, style(58, kWhite, C4(200, 220, 255), kNavy, 5, ui::CENTER));
    char buf[64];
    if (G.best > 0) {  // nothing to brag about before the first run
      snprintf(buf, sizeof buf, "BEST SCORE %s", pointsText(G.best).c_str());
      ui::text(buf, W * 0.5f, 545, style(36, kYellowT, kYellowB, kNavy, 3, ui::CENTER));
    }
    // bottom banner
    ui::quad({0, H - 70}, {W, H - 90}, {W, H}, {0, H}, C4(200, 20, 30), C4(200, 20, 30), C4(120, 5, 15), C4(120, 5, 15));
    checker(0, H - 60, 120, 40, 20);
    ui::text("A HOLIDAY ARCADE CLASSIC!", 140, H - 70, style(48, kWhite, C4(220, 220, 230), C4(40, 0, 0), 4));
    ui::text("ARROWS/WASD DRIVE   SPACE DRIFT   SHIFT REINDEER RUSH", W * 0.5f, H - 140, style(26, kWhite, kWhite, C4(40, 0, 0), 2, ui::CENTER));
    ui::end();
    return;
  }

  // ---- TIME (top-left)
  float timeRight = 260;
  {
    bool low = G.timeLeft < 10.f && G.phase == PH_PLAY;
    bool blink = low && std::fmod(G.time, 0.5f) < 0.25f;
    C4 t = low ? C4(255, 120, 100) : kYellowT, b = low ? C4(220, 20, 20) : kYellowB;
    ui::text("TIME", 40, 18, style(44, kYellowT, kYellowB, kOutline, 4));
    int secs = (int)G.timeLeft, hund = (int)((G.timeLeft - secs) * 100);
    char bs[16], hs[16];
    snprintf(bs, sizeof bs, "%d", secs);
    snprintf(hs, sizeof hs, ".%02d", hund);
    float big = blink ? 132.f : 124.f;
    ui::text(bs, 40, 58, style(big, t, b, kOutline, 7));
    float wbig = ui::measure(bs, big);
    ui::text(hs, 46 + wbig, 92, style(56, t, b, kOutline, 5));
    timeRight = std::max(40 + ui::measure("TIME", 44), 46 + wbig + ui::measure(hs, 56));
  }
  // ---- SCORE (top-right)
  ui::text("SCORE", W - 36, 22, style(40, kYellowT, kYellowB, kOutline, 4, ui::RIGHT));
  ui::text(pointsText(G.score).c_str(), W - 36, 62, style(64, kWhite, C4(215, 225, 255), kNavy, 5, ui::RIGHT));
  float scoreLeft = W - 36 - std::max(ui::measure("SCORE", 40), ui::measure(pointsText(G.score).c_str(), 64));
  {
    char dbuf[32];
    snprintf(dbuf, sizeof dbuf, "DELIVERED %d/%d", G.toWorkshop ? kLoad : G.batch, kLoad);
    ui::text(dbuf, W - 36, 130, style(32, kWhite, C4(215, 225, 255), kNavy, 3, ui::RIGHT));
  }
  if (G.combo > 1 && G.comboT > 0) {
    char buf[32];
    snprintf(buf, sizeof buf, "COMBO x%d", G.combo);
    ui::text(buf, W - 36, 166, style(36, C4(255, 140, 220), C4(220, 60, 160), kNavy, 3, ui::RIGHT));
  }

  // ---- DESTINATION banner (top-center)
  if (G.phase == PH_PLAY || G.phase == PH_COUNTDOWN) {
    const Spot& s = targetSpot();
    float cx = W * 0.5f, y = 24;
    float bw0 = std::max(360.f, ui::measure(s.addr.c_str(), 42) + 80);
    float half = std::min(cx - timeRight, scoreLeft - cx) - 24;
    float k = clampf(half * 2 / bw0, 0.62f, 1.f);
    if (bw0 * k * 0.5f > half) y = 196;  // still too wide: drop below the corner blocks
    float bw = bw0 * k, bh = 92 * k;
    ui::quad({cx - bw / 2 + 14 * k, y}, {cx + bw / 2 + 14 * k, y}, {cx + bw / 2 - 14 * k, y + bh}, {cx - bw / 2 - 14 * k, y + bh},
             C4(20, 30, 90, 220), C4(20, 30, 90, 220), C4(10, 15, 50, 220), C4(10, 15, 50, 220));
    ui::rect(cx - bw / 2 - 14 * k, y + bh, bw, 5, G.toWorkshop ? C4(255, 200, 40) : C4(220, 20, 30));
    ui::text(G.toWorkshop ? "RETURN TO" : "DELIVER TO", cx, y + 2 * k, style(28 * k, kYellowT, kYellowB, kNavy, 2, ui::CENTER));
    ui::text(s.addr.c_str(), cx, y + 30 * k, style(42 * k, kWhite, C4(210, 225, 255), kNavy, 3, ui::CENTER));
    char buf[32];
    snprintf(buf, sizeof buf, "%dM", (int)routeLen);
    ui::text(buf, cx, y + bh + 10, style(34 * k, C4(120, 255, 140), C4(40, 200, 80), kNavy, 3, ui::CENTER));
    // per-delivery timer bar
    float tk = saturate(G.tgtTime / G.tgtMax);
    C4 bc = tk > 0.5f ? C4(60, 230, 90) : (tk > 0.2f ? C4(250, 210, 40) : C4(240, 60, 40));
    float by = y + bh + 10 + 38 * k;
    ui::rect(cx - 120, by, 240, 10, C4(0, 0, 20, 160));
    ui::rect(cx - 118, by + 2, 236 * tk, 6, bc);
    drawMinimap(W - 145, H - 140, 110);
  }

  // ---- speedo (bottom-left) & deliveries (bottom-right)
  drawSpeedo(150, H - 140, G.speedKmh);

  // ---- popups
  if (!bigPops.empty()) {
    Popup& p = bigPops.front();
    float t = p.t, k = 1.f + 0.6f * std::exp(-t * 9.f);
    float a = saturate((p.life - t) * 3.f);
    ui::TextStyle s = style(p.size * k, p.top.withA((int)(255 * a)), p.bottom.withA((int)(255 * a)), C4(10, 30, 10, (int)(255 * a)), 6);
    s.align = ui::CENTER;
    s.shadow = C4(0, 0, 20, (int)(150 * a));
    ui::text(p.text.c_str(), W * 0.5f, H * 0.30f - p.size * k * 0.5f, s);
  }
  for (size_t i = 0; i < tipPops.size(); i++) {
    Popup& p = tipPops[i];
    float a = saturate((p.life - p.t) * 3.f);
    float y = H * 0.44f + i * 42.f - p.t * 12.f;
    ui::TextStyle s = style(p.size, p.top.withA((int)(255 * a)), p.bottom.withA((int)(255 * a)), C4(10, 10, 40, (int)(255 * a)), 3, ui::CENTER);
    s.shadow = C4(0, 0, 20, (int)(140 * a));
    ui::text(p.text.c_str(), W * 0.5f, y, s);
  }

  // ---- countdown
  if (G.phase == PH_COUNTDOWN) {
    int n = 3 - (int)G.phaseT;
    float f = G.phaseT - (int)G.phaseT;
    const char* txt = n > 0 ? (n == 3 ? "3" : n == 2 ? "2" : "1") : "GO!";
    float s = 200.f * (1.f + 0.5f * std::exp(-f * 8.f));
    ui::text(txt, W * 0.5f, H * 0.5f - s * 0.55f, style(s, kYellowT, kYellowB, kOutline, 10, ui::CENTER));
  }
  if (G.phase == PH_PLAY && G.phaseT < 0.8f) {
    float s = 200.f * (1.f + 0.4f * G.phaseT);
    int a = (int)(255 * saturate(1.f - G.phaseT / 0.8f));
    ui::text("GO!", W * 0.5f, H * 0.5f - s * 0.55f, style(s, kYellowT.withA(a), kYellowB.withA(a), kOutline.withA(a), 10, ui::CENTER));
  }

  // ---- game over
  if (G.phase == PH_OVER) {
    ui::rect(0, 0, W, H, C4(0, 0, 25, (int)(160 * saturate(G.phaseT * 2))));
    float s = 170.f * (1.f + 0.3f * std::exp(-G.phaseT * 6.f));
    ui::text("TIME'S UP!", W * 0.5f, 70, style(s, C4(255, 90, 80), C4(190, 10, 20), C4(255, 255, 255), 7, ui::CENTER));
    if (G.phaseT > 1.0f) {
      const char* rank = G.score < 1500 ? "NAUGHTY LIST" : G.score < 3500 ? "NICE LIST" : G.score < 6000 ? "JOLLY GOOD SANTA" : "LEGENDARY SANTA!";
      ui::text("YOUR RANK", W * 0.5f, 280, style(40, kYellowT, kYellowB, kOutline, 3, ui::CENTER));
      ui::text(rank, W * 0.5f, 320, style(84, C4(140, 255, 150), C4(30, 190, 70), kNavy, 6, ui::CENTER));
      char buf[64];
      snprintf(buf, sizeof buf, "SCORE %s", pointsText(G.score).c_str());
      ui::text(buf, W * 0.5f, 430, style(52, kWhite, C4(210, 220, 255), kNavy, 4, ui::CENTER));
      snprintf(buf, sizeof buf, "PRESENTS DELIVERED %d", G.total);
      ui::text(buf, W * 0.5f, 490, style(44, kWhite, C4(210, 220, 255), kNavy, 3, ui::CENTER));
      if (G.newBest && std::fmod(G.time, 0.6f) < 0.4f) ui::text("NEW BEST!", W * 0.5f, 550, style(50, kYellowT, kYellowB, kOutline, 4, ui::CENTER));
      if (G.phaseT > 2.5f && std::fmod(G.time, 1.f) < 0.65f) ui::text("PRESS START", W * 0.5f, 625, style(48, kWhite, kWhite, kNavy, 4, ui::CENTER));
    }
  }
  if (G.paused) {
    ui::rect(0, 0, W, H, C4(0, 0, 25, 140));
    ui::text("PAUSED", W * 0.5f, H * 0.4f, style(120, kYellowT, kYellowB, kOutline, 7, ui::CENTER));
  }
  ui::end();
}


void drawDebug(int sw, int sh) {
  ui::begin(sw, sh);
  char buf[128];
  snprintf(buf, sizeof buf, "FPS %d  DRAWS %d  TRIS %dK  PARTS %d  %dX%d", (int)G.fps, gStats.draws, gStats.tris / 1000, (int)parts.size(), sw, sh);
  ui::TextStyle s = style(26, C4(160, 255, 160), C4(160, 255, 160), C4(0, 0, 0), 2, ui::CENTER);
  s.shadowOff = 0;
  ui::text(buf, ui::width() * 0.5f, ui::height() - 34, s);
  ui::end();
}

}  // namespace

// ================================================================== public
static int sBootPhase = 0;  // 0 = world gen, 1 = textures, 2 = models & finish, 3 = done

void gameBootStart() {
  auto clk = [] { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); };
  double t0 = clk();
  gfx::init();
  ui::init();
  printf("[boot] gfx+ui init            %5.2f s\n", clk() - t0);
  world.generateStart(1225);
  sBootPhase = 0;
}

bool gameBootStep(float* progress, const char** label) {
  auto clk = [] { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); };
  auto report = [&](float p, const char* s) {
    if (progress) *progress = p;
    if (label) *label = s;
  };
  if (sBootPhase == 0) {
    float wp = 0.f;
    const char* wl = "BUILDING NORTH POLE TOWN...";
    if (world.generateStep(&wp, &wl)) {
      sBootPhase = 1;
      report(0.84f, "PAINTING SNOW & LIGHTS...");
    } else {
      report(0.08f + wp * 0.76f, wl);
    }
    return false;
  }
  if (sBootPhase == 1) {
    gfx::finishTextures();
    sBootPhase = 2;
    report(0.92f, "WARMING UP THE SLEIGH...");
    return false;
  }
  if (sBootPhase == 2) {
    double t1 = clk();
    models::sleigh(mSleigh);
    for (int i = 0; i < kCarVariantN; i++) {
      const CarVariant& v = kCarVariants[i];
      for (int d = 0; d < 3; d++) models::car(mCarNear[i][d], v.type, v.paint, v.extras, false, d);
      models::car(mCarFar[i], v.type, v.paint, v.extras, true);
    }
    {
      auto tris = [](const Model& m) { long t = 0; for (auto& p : m.parts) t += p.count / 3; return t; };
      printf("[boot] car tris near/far:");
      for (int i = 0; i < kCarVariantN; i++) printf(" %ld/%ld", tris(mCarNear[i][0]), tris(mCarFar[i]));
      printf("\n");
    }
    models::arrow(mArrow, C4(60, 255, 90));
    models::arrow(mArrowGold, C4(255, 200, 40));
    for (int i = 0; i < 5; i++) models::gift(mGift[i], i);
    models::elf(mElf[0], C4(30, 140, 60));
    models::elf(mElf[1], C4(200, 25, 35));
    models::elf(mElf[2], C4(40, 80, 180));
    for (int i = 0; i < 8; i++) models::person(mPerson[i], i);
    {
      MeshBuilder b;
      models::snowman(b, V3(0, 0, 0), 1.0f, 0);
      gfx::addToModel(mSnowman, b, TEX_WHITE);
    }
    {
      MeshBuilder b;
      props::lamp(b, nullptr, V3(0, -2.8f, 0), V3(0, 0, 1), true);
      gfx::addToModel(mLampPole, b, TEX_WHITE);
      for (int i = 0; i < 2; i++) {
        b.col = i ? C4(230, 230, 235) : C4(210, 20, 35);
        b.cylinder(V3(0, -0.3f + i * 0.3f, 0), 0.14f, 0.14f, 0.3f, 6, true);
      }
      gfx::addToModel(mCaneChunk, b, TEX_WHITE);
      b.col = C4(235, 235, 240);
      b.box({-0.04f, -0.06f, -0.75f}, {0.04f, 0.06f, 0.75f});
      gfx::addToModel(mPlank, b, TEX_WHITE);
      b.col = C4(235, 235, 240);
      b.box({-0.06f, -0.48f, -0.06f}, {0.06f, 0.48f, 0.06f});
      gfx::addToModel(mPost, b, TEX_WHITE);
      for (int k = 0; k < ITEM_COUNT; k++) {  // whole items, centred, for tumbling away when hit
        props::item(b, k, V3(0, k == ITEM_BUSSTOP ? -1.3f : -0.5f, 0), V3(0, 0, 1), false);
        gfx::addToModel(mItem[k], b, TEX_WHITE);
      }
    }
    for (int k = 0; k < 2; k++) {  // unit-height trees (scaled per prop) for the toppling debris
      MeshBuilder b;
      props::tree(b, nullptr, V3(0, 0, 0), 1.f, k == 1, 77 + k);
      gfx::addToModel(mTree[k], b, TEX_WHITE);
    }
    {  // snowman pieces, each centred on its own pivot
      MeshBuilder b;
      const C4 snow(245, 248, 255), coal(20, 20, 25), red(200, 20, 30), wood(90, 60, 40);
      b.col = snow; b.sphere({0, 0, 0}, {0.62f, 0.58f, 0.62f}, 9, 6);
      gfx::addToModel(mSnowPart[0], b, TEX_WHITE);
      b.col = snow; b.sphere({0, 0, 0}, {0.46f, 0.44f, 0.46f}, 9, 6);
      b.col = coal;
      for (int i = 0; i < 3; i++) b.boxC({0, -0.15f + i * 0.17f, 0.44f - std::fabs((float)(i - 1)) * 0.02f}, {0.04f, 0.04f, 0.03f});
      b.col = red;
      b.cylinder({0, 0.3f, 0}, 0.34f, 0.34f, 0.14f, 10, false);
      b.boxC({0.18f, 0.15f, 0.3f}, {0.08f, 0.2f, 0.04f});
      gfx::addToModel(mSnowPart[1], b, TEX_WHITE);
      b.col = snow; b.sphere({0, 0, 0}, {0.33f, 0.33f, 0.33f}, 8, 6);
      b.col = coal;
      b.boxC({-0.11f, 0.08f, 0.29f}, {0.04f, 0.04f, 0.03f});
      b.boxC({0.11f, 0.08f, 0.29f}, {0.04f, 0.04f, 0.03f});
      b.xf = M4::translate({0, 0, 0.3f}) * M4::rotX(kPi / 2);
      b.col = C4(255, 120, 20);
      b.cone({0, 0, 0}, 0.06f, 0.28f, 6);
      b.xf = M4::identity();
      gfx::addToModel(mSnowPart[2], b, TEX_WHITE);
      b.col = coal;
      b.cylinder({0, -0.22f, 0}, 0.36f, 0.36f, 0.05f, 10, true);
      b.cylinder({0, -0.18f, 0}, 0.22f, 0.22f, 0.4f, 10, true);
      b.col = red;
      b.cylinder({0, -0.16f, 0}, 0.225f, 0.225f, 0.08f, 10, false);
      gfx::addToModel(mSnowPart[3], b, TEX_WHITE);
      for (int i = 4; i < 6; i++) {
        b.col = wood;
        b.cylinder({0, -0.32f, 0}, 0.03f, 0.02f, 0.65f, 4, false);
        b.cylinder({0, 0.1f, 0}, 0.015f, 0.01f, 0.2f, 3, false);
        gfx::addToModel(mSnowPart[i], b, TEX_WHITE);
      }
    }
    env.lightmap = world.lightmap;
    env.lmOrigin = world.lmOrigin;
    env.lmInvSize = world.lmInvSize;
    // moon high in the sky in front of the default chase direction
    env.moonDir = norm(V3(0.45f, 0.42f, 0.78f));
    initSnow();
    resetEntities();
    sl.pos = world.startPos;
    sl.yaw = world.startYaw;
    G.best = platformLoadBest();
    audio::setMusic(0.45f, 0.92f);
    printf("[boot] models, lightmap, rest  %5.2f s\n", clk() - t1);
    sBootPhase = 3;
    report(1.0f, "READY TO RIDE!");
    return true;
  }
  report(1.0f, "READY TO RIDE!");
  return true;
}

void gameInit() {
  gameBootStart();
  while (!gameBootStep(nullptr, nullptr)) {}
}

void gameDrawLoading(int sw, int sh, float progress, const char* label, float time) {
  glViewport(0, 0, sw, sh);
  glDisable(GL_SCISSOR_TEST);
  glDisable(GL_DEPTH_TEST);
  glClearColor(0.03f, 0.05f, 0.14f, 1.f);
  glClear(GL_COLOR_BUFFER_BIT);
  ui::begin(sw, sh);
  const float W = ui::width(), H = ui::height(), cx = W * 0.5f;

  // Midnight winter sky gradient
  ui::rectGrad(0, 0, W, H * 0.68f, C4(6, 10, 32), C4(18, 34, 78));
  ui::rectGrad(0, H * 0.68f, W, H * 0.32f, C4(18, 34, 78), C4(34, 56, 108));

  // Soft glowing winter moon (top-right)
  const float mx = W * 0.82f, my = H * 0.20f;
  ui::arc(mx, my, 0, 115, 0, 2 * kPi, C4(180, 210, 255, 18), 24);
  ui::arc(mx, my, 0, 74, 0, 2 * kPi, C4(220, 235, 255, 36), 24);
  ui::arc(mx, my, 0, 44, 0, 2 * kPi, C4(255, 248, 224, 235), 24);

  // Twinkling stars
  for (int i = 0; i < 42; i++) {
    uint32_t h1 = (uint32_t)(i * 2654435761u);
    uint32_t h2 = (uint32_t)((i + 17) * 2246822519u);
    float sx = (h1 % 1000) * 0.001f * W;
    float sy = (h2 % 1000) * 0.001f * (H * 0.58f);
    float tw = 0.45f + 0.55f * std::sin(time * (1.8f + (i % 5) * 0.4f) + i * 1.7f);
    float sz = (i % 4 == 0) ? 4.f : 2.5f;
    ui::rect(sx, sy, sz, sz, C4(235, 242, 255, (uint8_t)(210 * tw)));
  }

  // Rolling snowy hills silhouette at the bottom
  const int segs = 24;
  for (int i = 0; i < segs; i++) {
    float x0 = W * (float)i / segs, x1 = W * (float)(i + 1) / segs;
    auto hillBack = [&](float x) { return H - 120.f - 34.f * std::sin(x * 0.0045f + 0.8f) - 18.f * std::cos(x * 0.009f); };
    auto hillFront = [&](float x) { return H - 72.f - 26.f * std::sin(x * 0.0055f + 2.4f); };
    ui::quad({x0, hillBack(x0)}, {x1, hillBack(x1)}, {x1, H}, {x0, H},
             C4(34, 58, 108), C4(34, 58, 108), C4(20, 34, 68), C4(20, 34, 68));
    ui::quad({x0, hillFront(x0)}, {x1, hillFront(x1)}, {x1, H}, {x0, H},
             C4(210, 228, 250), C4(210, 228, 250), C4(150, 178, 218), C4(150, 178, 218));
  }

  // Stylized pine tree silhouettes along the front ridge
  const float treeXs[] = {0.06f, 0.11f, 0.17f, 0.23f, 0.77f, 0.84f, 0.90f, 0.95f};
  for (int i = 0; i < 8; i++) {
    float tx = W * treeXs[i];
    float ty = H - 70.f - 26.f * std::sin(tx * 0.0055f + 2.4f);
    float th = 46.f + (i % 3) * 14.f;
    C4 tc = (i % 2 == 0) ? C4(16, 46, 48) : C4(22, 60, 56);
    for (int t = 0; t < 3; t++) {
      float yBot = ty - t * th * 0.25f, yTop = yBot - th * 0.45f;
      float hw = (1.f - t * 0.22f) * th * 0.32f;
      ui::quad({tx, yTop}, {tx, yTop}, {tx + hw, yBot}, {tx - hw, yBot}, tc, tc, tc, tc);
    }
  }

  // Animated falling snow
  for (int i = 0; i < 56; i++) {
    uint32_t h1 = (uint32_t)((i + 3) * 1597334677u);
    uint32_t h2 = (uint32_t)((i + 29) * 3812015801u);
    float speed = 42.f + (h1 % 60);
    float fx = std::fmod((h1 % 1000) * 0.001f * W + std::sin(time * 1.1f + i) * 24.f + W, W);
    float fy = std::fmod((h2 % 1000) * 0.001f * H + time * speed, H);
    float sz = (i % 3 == 0) ? 5.f : 3.f;
    ui::rect(fx, fy, sz, sz, C4(245, 250, 255, (i % 3 == 0) ? 200 : 130));
  }

  // Hero logo
  ui::TextStyle title = style(128, C4(255, 244, 150), C4(255, 170, 30), C4(125, 16, 26), 8, ui::CENTER);
  title.shadow = C4(0, 0, 0, 190);
  title.shadowOff = 8;
  ui::text("JINGLE RUSH", cx, 168, title);

  ui::TextStyle sub = style(30, C4(215, 238, 255), C4(150, 195, 245), C4(10, 18, 45), 3, ui::CENTER);
  sub.shadowOff = 3;
  ui::text("NORTH POLE EXPRESS DELIVERY", cx, 308, sub);

  // Festive progress bar
  const float p = saturate(progress);
  const float bw = std::min(680.f, W - 160.f), bh = 34.f;
  const float bx = cx - bw * 0.5f, by = 438.f;
  // Outer golden border + dark trough
  ui::rect(bx - 5, by - 5, bw + 10, bh + 10, C4(255, 206, 72));
  ui::rect(bx - 2, by - 2, bw + 4, bh + 4, C4(10, 16, 40));
  ui::rectGrad(bx, by, bw, bh, C4(14, 24, 58), C4(22, 36, 78));
  // Fill bar (festive red -> gold with subtle candy-cane shimmer)
  const float fw = bw * p;
  if (fw > 2.f) {
    ui::rectGrad(bx, by, fw, bh, C4(255, 86, 76), C4(195, 24, 34));
    ui::rectGrad(bx, by, fw, bh * 0.42f, C4(255, 220, 140, 120), C4(255, 180, 90, 0));
    // Animated diagonal candy stripes clipped to [bx, bx + fw]
    const float stripeW = 18.f, period = 44.f;
    float shift = std::fmod(time * 55.f, period);
    for (float sx = bx - period + shift; sx < bx + fw; sx += period) {
      float x0 = std::max(bx, sx), x1 = std::min(bx + fw, sx + stripeW);
      if (x1 > x0) ui::rect(x0, by, x1 - x0, bh, C4(255, 245, 220, 48));
    }
    // Bright leading glow cap
    ui::rect(bx + fw - std::min(6.f, fw), by, std::min(6.f, fw), bh, C4(255, 245, 190, 210));
  }

  // Animated spinner next to status label
  const float spX = bx + 16.f, spY = by + bh + 31.f;
  const float spinA = -time * 5.2f;
  ui::arc(spX, spY, 10.f, 15.f, 0.f, 2.f * kPi, C4(255, 225, 140, 50), 18);
  ui::arc(spX, spY, 10.f, 15.f, spinA + 1.1f, spinA + 2.8f, C4(220, 48, 52, 200), 10);
  ui::arc(spX, spY, 10.f, 15.f, spinA, spinA + 1.3f, C4(255, 226, 105, 255), 10);
  ui::arc(spX + std::cos(spinA) * 12.5f, spY - std::sin(spinA) * 12.5f, 0.f, 3.6f, 0.f, 2.f * kPi, C4(255, 252, 230, 255), 8);

  // Status label + percentage
  ui::TextStyle stLbl = style(26, C4(255, 245, 220), C4(230, 220, 200), C4(10, 16, 40), 3, ui::LEFT);
  stLbl.shadowOff = 2;
  ui::text(label && label[0] ? label : "LOADING THE SLEIGH...", bx + 42.f, by + bh + 18.f, stLbl);

  char pct[16];
  snprintf(pct, sizeof pct, "%d%%", (int)(p * 100.f + 0.5f));
  ui::TextStyle stPct = style(26, C4(255, 225, 110), C4(255, 175, 40), C4(10, 16, 40), 3, ui::RIGHT);
  stPct.shadowOff = 2;
  ui::text(pct, bx + bw, by + bh + 18.f, stPct);

  ui::end();
}

float gamePlaySeconds() { return G.phase == PH_PLAY ? G.phaseT : -1.f; }

static bool gAutopilot = false;
void gameSetAutopilot(bool on) { gAutopilot = on; }

// Follows the guide route like a reasonable player: aims a little way down the route, drifts
// through sharp turns, boosts on straights, stops on the delivery spot, backs out when stuck.
static void autopilot(Input& in, float dt) {
  static float titleWait = 0, stuckT = 0, reverseT = 0, revSteer = 0;
  in = Input();
  if (G.phase == PH_TITLE) {
    titleWait += dt;
    if (titleWait > 2.5f) { in.start = true; titleWait = 0; }
    return;
  }
  if (G.phase != PH_PLAY || route.size() < 2) return;
  float spd = lenXZ(sl.vel);
  if (reverseT > 0) {
    reverseT -= dt;
    in.brake = 1;
    in.steer = revSteer;
    return;
  }
  // a point ~ (10 + speed*0.45) m along the route
  float look = 10.f + spd * 0.45f, acc = 0;
  V3 tgt = route.back();
  for (size_t i = 1; i < route.size(); i++) {
    float L = lenXZ(route[i] - route[i - 1]);
    if (acc + L >= look) { tgt = route[i - 1] + (route[i] - route[i - 1]) * ((look - acc) / std::max(L, 1e-3f)); break; }
    acc += L;
  }
  float err = wrapAngle(yawOf(tgt - sl.pos) - sl.yaw);
  in.steer = clampf(-err * 2.2f, -1.f, 1.f);
  float ae = std::fabs(err);
  bool arriving = routeLen < 26.f;
  float want = arriving ? std::max(4.f, routeLen * 0.9f) : (ae > 0.9f ? 13.f : ae > 0.45f ? 20.f : 99.f);
  if (spd < want) in.throttle = 1;
  else if (spd > want + 4.f) in.brake = 1;
  in.drift = !arriving && ae > 0.5f && spd > 16.f;
  in.boost = !arriving && ae < 0.12f && routeLen > 80.f && sl.boost > 0.35f;
  // stuck against something: back up, turned the other way
  if (!arriving && spd < 2.f && in.throttle > 0) stuckT += dt; else stuckT = 0;
  if (stuckT > 1.2f) { stuckT = 0; reverseT = 1.1f; revSteer = in.steer > 0 ? -1.f : 1.f; }
}

void gameFrame(float frameDt, const Input& in0, int sw, int sh) {
  Input in = in0;
  if (gAutopilot) autopilot(in, std::min(frameDt, 0.1f));
  float dt = std::min(frameDt, 0.1f);
  G.fps = lerpf(G.fps, 1.f / std::max(frameDt, 1e-4f), 0.05f);
  if (in.debug) G.debug = !G.debug;

  // ---- phase logic
  if (G.phase == PH_TITLE) {
    G.titleT += dt;
    if ((in.start || in.confirm) && G.titleT > 1.0f) { audio::play(SFX_START); startGame(); }  // ignore presses carried over from launching
  } else if (G.phase == PH_OVER) {
    G.phaseT += dt;
    if ((in.start || in.confirm) && G.phaseT > 2.5f) { audio::play(SFX_SELECT); G.phase = PH_TITLE; G.titleT = 0; audio::setMusic(0.45f, 0.92f); }
  } else if (in.pause || (in.start && G.phase == PH_PLAY)) {
    G.paused = !G.paused;
    audio::setMusic(G.paused ? 0.15f : 0.55f, 1.f);
  }
  if (G.paused) {
    audio::setLoops(0, 0, 0, false);
    gStats = Stats();
    drawWorld3D(sw, sh);
    if (!(gfx::gQ.skip & gfx::SKIP_HUD)) drawHud(sw, sh);
    return;
  }

  G.time += dt;
  env.time = G.time;

  if (G.phase == PH_COUNTDOWN) {
    int before = (int)G.phaseT;
    G.phaseT += dt;
    if ((int)G.phaseT != before || G.phaseT == dt) audio::play((int)G.phaseT >= 3 ? SFX_START : SFX_BEEP);
    if (G.phaseT >= 3.f) { G.phase = PH_PLAY; G.phaseT = 0; }
  } else if (G.phase == PH_PLAY) {
    G.phaseT += dt;
    G.timeLeft -= dt;
    G.tgtTime -= dt;
    G.comboT -= dt;
    if (G.comboT <= 0) G.combo = 0;
    int sec = (int)std::ceil(G.timeLeft);
    if (G.timeLeft < 10.f && sec != G.lastBeep && sec > 0) { G.lastBeep = sec; audio::play(SFX_BEEP, 0.7f, sec <= 3 ? 1.3f : 1.f); }
    if (G.timeLeft <= 0) {
      G.timeLeft = 0;
      G.phase = PH_OVER;
      G.phaseT = 0;
      audio::play(SFX_TIMEUP);
      audio::setMusic(0.2f, 0.8f);
      if (G.score > G.best) { G.best = (int)G.score; G.newBest = true; platformSaveBest(G.best); }
    }
    // delivery check
    const Spot& s = targetSpot();
    // stuck: pushing (gas or reverse) for 4 s without getting anywhere -> back onto the road,
    // in the right-hand lane of the nearest street, facing the way to the target
    {
      static float stuckT = 0;
      bool pushing = in.throttle > 0 || in.brake > 0;
      stuckT = (pushing && lenXZ(sl.vel) < 2.5f) ? stuckT + dt : 0.f;
      if (stuckT > 4.f) {
        stuckT = 0;
        const Edge& e = world.edges[world.nearestEdge(sl.pos)];
        V3 a = world.nodePos(e.a), b = world.nodePos(e.b), ab = b - a;
        float L = lenXZ(ab);
        V3 d = ab * (1.f / std::max(L, 1e-3f));
        float t = clampf(dot(sl.pos - a, d), kRoadW, std::max(kRoadW, L - kRoadW));  // off the junctions
        V3 q = a + d * t;
        if (dot(s.pos - q, d) < 0) d = d * -1.f;
        q += rightOf(yawOf(d)) * (kRoadW * 0.25f);  // right-hand lane
        burst(sl.pos + V3(0, 1, 0), 30, 6.f, 0.6f, true, true);
        sl.pos = V3(q.x, world.groundHeight(q.x, q.z), q.z);
        sl.vel = V3();
        sl.yaw = G.camYaw = yawOf(d);
        sl.yawRate = 0;
        sl.grounded = true;
        cam.eye = sl.pos - fwdOf(sl.yaw) * 8.f + V3(0, 3.4f, 0);
        cam.at = sl.pos + fwdOf(sl.yaw) * 3.f;
        burst(sl.pos + V3(0, 1, 0), 40, 6.f, 0.6f, true, true);
        audio::play(SFX_SELECT);
        popTip("BACK ON THE ROAD!", C4(160, 220, 255));
      }
    }
    if (in.warp) {  // dev cheat (F2)
      V3 d = norm(V3(s.pos.x - sl.pos.x, 0, s.pos.z - sl.pos.z));
      sl.pos = s.pos - d * 3.f;
      sl.vel = V3();
      sl.yaw = yawOf(d);
      cam.eye = sl.pos - fwdOf(sl.yaw) * 8.f + V3(0, 3.4f, 0);
    }
    if (in.tour) {  // dev: landmark tour (F4)
      static int stop = 0;
      // pos, yaw: riverside walk, approach to a bridge, the frozen pond, the market lane, a tree farm
      const V3 pos[5] = {V3(blockMin(5) + 1.5f, 0, line(1)), nodePos(5, 2) + V3(-30, 0, 4), nodePos(7, 4) + V3(-4, 0, 12),
                         nodePos(3, 5) + V3(4, 0, -kCell * 0.5f), nodePos(7, 0) + V3(kCell * 0.5f, 0, 1)};
      const float yaw[5] = {0, kPi / 2, 0, kPi / 2, 0};
      stop %= 5;
      sl.pos = pos[stop];
      sl.pos.y = world.groundHeight(sl.pos.x, sl.pos.z);
      sl.yaw = G.camYaw = yaw[stop];
      sl.vel = V3();
      cam.eye = sl.pos - fwdOf(sl.yaw) * 8.f + V3(0, 3.4f, 0);
      cam.at = sl.pos + fwdOf(sl.yaw) * 3.f;
      stop++;
    }
    if (lenXZ(s.pos - sl.pos) < kDeliverRadius && lenXZ(sl.vel) < kDeliverSpeed && sl.grounded) deliver();
    // drift style points
    if (sl.drift > 0.5f) G.driftTime += dt;
    else {
      if (G.driftTime > 0.9f) addPoints((int)(G.driftTime * 15) / 5 * 5 + 5, "DRIFT!");
      G.driftTime = 0;
    }
  }

  // ---- simulation (fixed substeps for stable physics)
  bool controls = G.phase == PH_PLAY;
  const float step = 1.f / 120.f;
  static float acc = 0;
  acc += dt;
  int n = 0;
  while (acc >= step && n < 12) {
    if (G.phase != PH_TITLE) updateSleigh(step, in, controls);
    acc -= step;
    n++;
  }
  updateCars(dt);
  updateElves(dt);
  updateSnowmen(dt);
  updateSkaters(dt);
  if ((G.phase == PH_PLAY || G.phase == PH_COUNTDOWN) && (G.target >= 0 || G.toWorkshop)) {
    navRoute();
    navHintUpdate();
  }
  updateProps(dt);
  updateDebris(dt);
  updateTosses(dt);
  updateParticles(dt);
  updateCamera(dt);
  updateSnow(dt);
  for (auto& p : bigPops) p.t += dt;
  while (!bigPops.empty() && bigPops.front().t > bigPops.front().life) bigPops.erase(bigPops.begin());
  for (auto& p : tipPops) p.t += dt;
  tipPops.erase(std::remove_if(tipPops.begin(), tipPops.end(), [](const Popup& p) { return p.t > p.life; }), tipPops.end());

  float spd = lenXZ(sl.vel);
  G.speedKmh = damp(G.speedKmh, spd * 3.6f, 10.f, dt);
  G.boostLines = damp(G.boostLines, sl.boosting ? 1.f : 0.f, 6.f, dt);
  if (G.phase == PH_TITLE) audio::setLoops(0, 0, 0, false);
  else audio::setLoops(spd / kBoostSpeed, sl.drift, sl.boosting ? 1.f : 0.f, !sl.grounded, std::max(in.throttle, in.brake * 0.6f), G.phase == PH_PLAY || G.phase == PH_COUNTDOWN);

  // ---- render
  gStats = Stats();
  drawWorld3D(sw, sh);
  if (!(gfx::gQ.skip & gfx::SKIP_HUD)) drawHud(sw, sh);
  if (G.debug) drawDebug(sw, sh);
#ifndef __EMSCRIPTEN__
  {  // cabinet performance log (one line every 5 s)
    static float acc5 = 0, worst = 0;
    static int frames = 0;
    acc5 += frameDt; frames++; worst = std::max(worst, frameDt);
    if (acc5 >= 5.f) {
      printf("[perf] fps %.1f  worst %.1fms  draws %d  tris %dk  parts %d  phase %d\n", frames / acc5, worst * 1000.f, gStats.draws, gStats.tris / 1000, (int)parts.size(), (int)G.phase);
      fflush(stdout);
      acc5 = 0; frames = 0; worst = 0;
    }
  }
#endif
}

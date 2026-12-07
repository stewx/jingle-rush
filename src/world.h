// The town: hand-designed map (see kTownMap in world.cpp), geometry, collision,
// lightmap, road graph for traffic + GPS, delivery addresses, breakable props.
#pragma once
#include "gfx.h"
#include <string>

namespace city {
static const int kBlocks = 8;           // blocks per side
static const int kNodes = kBlocks + 1;  // road lines per side
static const float kRoadW = 16.f;       // road width (2 lanes each way)
static const float kBlock = 50.f;       // block size incl. sidewalks
static const float kCell = kBlock + kRoadW;
static const float kWalk = 4.f;         // sidewalk width
static const float kCurb = 0.15f;       // sidewalk height
static const float kWater = -1.1f;      // river surface height
inline float line(int i) { return i * kCell; }               // road centerline coordinate
inline float blockMin(int i) { return i * kCell + kRoadW * 0.5f; }
inline float blockMax(int i) { return (i + 1) * kCell - kRoadW * 0.5f; }
inline float minCoord() { return -kRoadW * 0.5f; }
inline float maxCoord() { return kBlocks * kCell + kRoadW * 0.5f; }
}  // namespace city

// Block types (characters in the town map)
enum : char {
  BK_HOMES = 'H', BK_DOWNTOWN = 'D', BK_PLAZA = 'P', BK_WORKSHOP = 'W', BK_PARK = 'K', BK_POND = 'F',
  BK_RIVER = 'R', BK_MARKET = 'G', BK_CHURCH = 'C', BK_TREEFARM = 'T'
};

struct Box2 { float x0, z0, x1, z1, h; };
// Breakable street furniture
enum PropType { PROP_LAMP, PROP_CANE, PROP_FENCE, PROP_TREE, PROP_ITEM };
// everyday street items (PROP_ITEM kinds)
enum ItemKind { ITEM_TRASH, ITEM_MAILBOX, ITEM_HYDRANT, ITEM_BENCH, ITEM_NEWSBOX, ITEM_METER, ITEM_BUSSTOP, ITEM_COUNT };
struct Prop {
  int type = PROP_LAMP;
  V3 a, b;          // base (lamp/cane/tree) or fence endpoints a..b
  V3 dir;           // lamp arm direction
  float h = 3;      // cane/tree height
  bool bow = false; // lamp bow / tree decorated
  int kind = 0;     // PROP_ITEM: ItemKind (dir = side facing the road)
  uint32_t seed = 1;
  bool alive = true;
  float respawn = 0;
  int block = 0;
  // where this prop's triangles sit in its block batch, per level of detail (0 near, 1 far):
  // breaking a prop just skips its index range instead of rebuilding the batch
  int part[2] = {-1, -1}, first[2] = {0, 0}, count[2] = {0, 0};
  int glowFirst = 0, glowN = 0, twFirst = 0, twN = 0;  // cached glow sprites
};
struct LightPainter;
struct Circle { float x, z, r; };
struct Ramp { V3 c; float yaw, len, w, h; float cs = 1, sn = 0; };  // rises along local +z (cs/sn of yaw, set by buildGrid)
struct Bridge { float x0, x1, z, halfW, h; };  // hump-back bridge along X
struct Spot {
  V3 pos;        // where the sleigh must stop (on the road)
  V3 door;       // door position (for gift toss)
  V3 top;        // above the roof (for the big arrow)
  float yaw;     // facing the street
  std::string addr;
  bool house;
  int na = -1, nb = -1;  // road-graph edge the spot is on
};
struct Edge { int a, b; float len; bool bridge; };

struct World {
  Model model;
  GLuint glowSteady = 0, glowTwinkle = 0;
  int glowSteadyN = 0, glowTwinkleN = 0;
  std::vector<gfx::PointChunk> glowSteadyChunks, glowTwinkleChunks;
  GLuint lightmap = 0;
  V2 lmOrigin, lmInvSize;
  std::vector<Box2> boxes;
  std::vector<Circle> circles;
  std::vector<Ramp> ramps;
  std::vector<Bridge> bridges;
  std::vector<Box2> raised;   // ground at curb height (blocks + merged fills)
  std::vector<Box2> water;    // for the minimap
  Box2 river{0, 0, 0, 0, 0};  // drawn surface (x0..x1 = banks), h = water height
  // ice floes drifting down the open channel (positions advance with time when drawn)
  struct Floe { float x, z0, yaw, spin, scale, speed; int model; };
  std::vector<Floe> floes;
  Model floeModels[3];
  std::vector<Box2> green;    // parks, for the minimap
  std::vector<Circle> ice;    // frozen ponds (slippery)
  std::vector<Spot> spots;
  Spot workshop;
  std::vector<V3> chimneys;
  std::vector<V3> snowmanSpots;
  std::vector<V3> pedSpots;
  std::vector<V3> skaterSpots;  // x,z = pond centre, y = orbit radius
  std::vector<Prop> props;
  std::vector<Model> propModels, propModelsLow;  // one batch per block (near / far detail)
  std::vector<std::vector<int>> blockProps;        // prop indices per block, in batch order
  std::vector<int> blockDead;                      // count of broken props per block (0 => draw whole mesh)
  std::vector<gfx::PointVtx> propGlowAll, propTwAll;  // glow sprites of every prop (dead ones filtered on upload)
  GLuint propGlow = 0, propTwinkle = 0;
  int propGlowN = 0, propTwinkleN = 0;
  std::vector<gfx::PointChunk> propGlowChunks, propTwinkleChunks;
  LightPainter* lp = nullptr;
  V3 startPos;
  float startYaw = 0;

  // ---- town map
  char block[city::kBlocks][city::kBlocks];       // [bx][bz]
  char hRoad[city::kNodes][city::kBlocks];        // [j][i] road along X at z=line(j), from node i to i+1 ('-', '=', ' ')
  char vRoad[city::kBlocks][city::kNodes];        // [j][i] road along Z at x=line(i), from node j to j+1
  bool node[city::kNodes][city::kNodes];          // [i][j]
  std::vector<Edge> edges;
  std::vector<int> adj[city::kNodes * city::kNodes];  // edge indices per node
  static int nodeId(int i, int j) { return i + j * city::kNodes; }
  V3 nodePos(int n) const { return V3(city::line(n % city::kNodes), 0, city::line(n / city::kNodes)); }
  // does a road leave node (i,j) in direction d (0:+x 1:+z 2:-x 3:-z)?
  bool road(int i, int j, int d) const;
  int nearestEdge(V3 p, float* distOut = nullptr) const;

  void generate(uint32_t seed);
  void generateStart(uint32_t seed);
  bool generateStep(float* progress, const char** label);  // incremental generation for loading screen
  float groundHeight(float x, float z) const;  // terrain + curbs, ramps, bridges
  // Rolling hills the whole (flat-built) town is bent onto: flat along the river valley and
  // around ponds and the workshop, mountains rising beyond the forest ring.
  float terrain(float x, float z) const;
  float flatGround(float x, float z) const;  // the town's own relief, before bending
  struct FlatZone { float x, z, r0, r1, h; };
  std::vector<FlatZone> flatZones;
  bool isIce(float x, float z) const;
  bool collide(V3& p, float r, V3& nrm) const;
  void draw(const gfx::Camera& cam, const gfx::Env& env) const;
  void drawGlows(const gfx::Camera& cam, const gfx::Env& env) const;

  void addProp(const Prop& p);
  void rebuildProps(int block);  // builds the prop batches (call once; breaking props doesn't rebuild)
  void drawProps() const;
  void rebuildPropGlows();
  void setPropAlive(int i, bool alive);
  V3 lampHead(const Prop& p) const { return p.a + p.dir * 1.1f + V3(0, 5.3f, 0); }

  // spatial hash for collision lookups
  static const int kGrid = 40;
  float gridCell = 16.f, gridOrigin = -40.f;
  std::vector<int> gridBoxes[kGrid][kGrid];
  std::vector<int> gridCircles[kGrid][kGrid];
  // ground lookups (called thousands of times a frame for draped shadows and glows)
  std::vector<int> gridRaised[kGrid][kGrid];
  std::vector<int> gridRamps[kGrid][kGrid];
  static const int kTerrainN = 256;
  std::vector<float> terrainLut;  // bilinear-interpolated heightfield over [gridOrigin, gridOrigin + kGrid*gridCell]
  float terrainExact(float x, float z) const;
  void terrainAndSlope(float x, float z, float& h, float& hx, float& hz) const;
  bool terrainLutReady = false;
  bool groundGridReady = false;
  void buildTerrainLut();
  void buildGrid();
};

// Prop geometry (shared by the city batches and the flying debris)
namespace props {
void lamp(MeshBuilder& b, std::vector<gfx::PointVtx>* glows, V3 base, V3 out, bool bow);
void cane(MeshBuilder& b, std::vector<gfx::PointVtx>* glows, V3 base, float h);
void fence(MeshBuilder& b, V3 a, V3 c);
void tree(MeshBuilder& b, std::vector<gfx::PointVtx>* lights, V3 base, float h, bool decorated, uint32_t seed);
// low-detail stand-ins drawn beyond ~55 m (the Mali's cost is mostly per triangle)
void lampLow(MeshBuilder& b, V3 base, V3 out, bool bow);
void caneLow(MeshBuilder& b, V3 base, float h);
void treeLow(MeshBuilder& b, V3 base, float h, bool decorated, uint32_t seed);
void item(MeshBuilder& b, int kind, V3 base, V3 face, bool low);
}  // namespace props

// Shared model builders used by world + entities
namespace models {
void xmasTree(MeshBuilder& b, std::vector<gfx::PointVtx>* lights, V3 p, float h, Rng& r, bool decorated, int detail = 1);
void snowman(MeshBuilder& b, V3 p, float s, float yaw);
void sleigh(Model& out);
enum CarType { CAR_SEDAN, CAR_HATCH, CAR_SUV, CAR_VAN, CAR_PICKUP, CAR_TAXI };
enum CarExtras { CARX_TREE = 1, CARX_WREATH = 2 };
// far = cheap stand-in (~100 tris) for cars beyond a few dozen metres
// damage 0..2: crumpled front (1), then rear, sagging roof, cracked glass and a dead headlight (2)
void car(Model& out, int type, C4 paint, int extras, bool far, int damage = 0);
void carDims(int type, float& front, float& lightY);
void arrow(Model& out, C4 col);
void gift(Model& out, int variant);
void elf(Model& out, C4 coat);
void person(Model& out, int variant);  // townsfolk; variants 6,7 are children
}  // namespace models

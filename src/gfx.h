// Thin OpenGL ES 2.0 layer (WebGL1 compatible) + procedural mesh builder.
// GLES2 is the lowest common denominator of the browser and the
// Legends Ultimate's Mali GPU, so everything here sticks to it.
#pragma once
#include "core.h"
#ifdef XT_GL_DYNAMIC
#include "gl_dyn.h"  // native cabinet build: GLES2 entry points resolved at runtime
#else
#include <GLES2/gl2.h>
#endif
#include <string>
#include <initializer_list>
#include <functional>

struct Vtx {
  float x, y, z;
  int8_t nx, ny, nz, nw;
  uint8_t r, g, b, a;  // a = emissive amount (0..255)
  float u, v;
};

struct Stats { int draws = 0, tris = 0; };
extern Stats gStats;

// TEX_RIVER: r = ice-edge noise, g = ice cracks, b = flow streaks, a = snow patches (water shader)
#ifndef XT_TEX_ENUM
#define XT_TEX_ENUM
enum Tex { TEX_WHITE, TEX_SNOW, TEX_ROAD, TEX_SIDEWALK, TEX_FACADE, TEX_SHOP, TEX_HOUSE, TEX_BRICK, TEX_ROOF, TEX_RIVER, TEX_COUNT };
#endif

struct Mesh {
  GLuint vbo = 0, ibo = 0;
  int count = 0;
  int tex = TEX_WHITE;
  bool detail = false;  // small-triangle detail, dropped beyond gQ.detailDist
  int8_t lod = 0;       // 0 always drawn, 1 only nearer than gQ.forestNear, 2 only beyond it
  V3 bmin, bmax;  // bounds for culling
};

// Groups of meshes keyed by texture, auto-split at 65535 verts (GLES2 has no 32-bit indices guaranteed).
struct Model {
  std::vector<Mesh> parts;
  V3 bmin{1e9f, 1e9f, 1e9f}, bmax{-1e9f, -1e9f, -1e9f};
};

struct MeshBuilder {
  std::vector<Vtx> v;
  std::vector<uint16_t> idx;
  M4 xf = M4::identity();
  C4 col;
  float emi = 0;  // 0..1
  float uvs = 1;  // uv scale (meters per texture repeat = 1/uvs)

  uint16_t vert(V3 p, V3 n, float u, float vv);
  void tri(uint16_t a, uint16_t b, uint16_t c) { idx.push_back(a); idx.push_back(b); idx.push_back(c); }
  // Quad p0..p3 counter-clockwise seen from the front; uv in "texture units".
  void quad(V3 p0, V3 p1, V3 p2, V3 p3, float u0, float v0, float u1, float v1);
  void quadAuto(V3 p0, V3 p1, V3 p2, V3 p3);  // uv from world-ish size * uvs
  // Axis-aligned box in local space. faces bitmask: 1=+x 2=-x 4=+y 8=-y 16=+z 32=-z
  void box(V3 mn, V3 mx, int faces = 63);
  void boxC(V3 c, V3 half, int faces = 63) { box(c - half, c + half, faces); }
  void cylinder(V3 base, float r0, float r1, float h, int seg, bool caps = true);
  void sphere(V3 c, V3 r, int seg = 8, int rings = 6);
  void cone(V3 base, float r, float h, int seg) { cylinder(base, r, 0.0f, h, seg, true); }
  void torus(V3 c, float R, float r, int seg = 12, int sides = 6);  // in XY plane (facing +z)
  // Extrude a 2D profile (in local Z/Y plane) across X from x0 to x1. Profile CCW.
  void extrude(const std::vector<V2>& prof, float x0, float x1);
  // Pitched roof prism: base rectangle mn..mx (y=mn.y), ridge along X at height h.
  void gableRoof(V3 mn, V3 mx, float h, float overhang);
  bool full() const { return v.size() > 60000; }
  void clear() { v.clear(); idx.clear(); }
};

namespace gfx {
bool init();
GLuint makeProgram(const char* vs, const char* fs, std::initializer_list<const char*> attribs);
GLuint texture(int t);
void upload(Mesh& m, const MeshBuilder& b);
void addToModel(Model& mdl, MeshBuilder& b, int tex);  // uploads and clears b
// While set, addToModel bends every vertex onto a height field (y += h(x, z), normals follow
// the slope). With maxEdge, triangles are first split until no edge is longer (in x/z) than
// maxEdge(at the edge's middle), so big flat quads can follow the hills.
struct MeshWarp {
  std::function<float(float, float)> h;
  std::function<float(float, float)> maxEdge;
  float minMaxEdge = 0;  // lower bound on maxEdge (lets small triangles skip subdivision completely)
  float detailEdge = 0;  // >0: triangles whose longest edge is shorter go to separate "detail" meshes
  // Optional fast batch warp (bends all vertices in place, avoiding per-vertex std::function + 5x lookups)
  void (*warpVerts)(Vtx* v, size_t n, void* user) = nullptr;
  void* user = nullptr;
};
struct WarpStats { long tris = 0, detailTris = 0, inTris = 0, byTex[16] = {}, bySize[6] = {}; };
extern WarpStats gWarpStats;
extern const MeshWarp* gWarp;
void destroy(Model& m);
GLuint makeTexture(int w, int h, const uint8_t* rgba, bool mips, bool repeat);
void updateTextureArea(GLuint tex, int x, int y, int w, int h, const uint8_t* rgba, bool opaque);
// init() starts generating the textures (on worker threads in the cabinet build);
// finishTextures() waits for them and uploads them. Call it before drawing anything.
void startTextures();
void finishTextures();
GLuint makeAlphaTexture(int w, int h, const uint8_t* a);

// --- frame / camera state ---
struct Camera {
  V3 eye, at;
  float fov = 1.1f, aspect = 16.f / 9.f, znear = 0.3f, zfar = 420.f, drawDist = 250.f;
  int viewH = 720;
  M4 view, proj, vp;
  V4 planes[6];
  void update();
  bool visible(V3 mn, V3 mx) const;
};

struct Env {
  V3 moonDir = norm(V3(-0.4f, 0.75f, 0.5f));
  V3 moonCol = V3(0.32f, 0.38f, 0.6f);
  V3 skyAmb = V3(0.30f, 0.36f, 0.62f), groundAmb = V3(0.20f, 0.18f, 0.28f);
  V3 fogCol = V3(0.12f, 0.16f, 0.36f);
  float fogDensity = 0.0062f;
  float time = 0;
  GLuint lightmap = 0;
  V2 lmOrigin, lmInvSize;
};

// staticGeo: identity-transform city geometry (world + props) may use a leaner shader
void beginWorld(const Camera& cam, const Env& env, bool staticGeo = false);
enum { SKIP_STATIC = 1, SKIP_PROPS = 2, SKIP_SKY = 4, SKIP_FX = 8, SKIP_GLOWS = 16, SKIP_PARTICLES = 32, SKIP_HUD = 64,
       SKIP_MODELS = 128, SKIP_SNOW = 256 };
void drawModel(const Model& m, const M4& model, bool cull);
void drawMesh(const Mesh& m, const M4& model);
void drawMeshRange(const Mesh& m, const M4& model, int first, int count);  // index range
bool meshVisible(const Mesh& m);  // frustum + draw distance (inside beginWorld)

// Sky dome + moon
void drawSky(const Camera& cam, const Env& env);

// Point sprites: glows, snow, particles. size in world meters.
struct PointVtx { float x, y, z, size; uint8_t r, g, b, a; float seed; };
struct PointChunk { int first = 0, count = 0; V3 bmin, bmax; };
void drawPoints(const Camera& cam, const Env& env, const PointVtx* pts, int n, bool additive, float twinkle);
GLuint makePointBuffer(const std::vector<PointVtx>& pts);
void drawPointBuffer(const Camera& cam, const Env& env, GLuint vbo, int n, bool additive, float twinkle);
void drawPointChunks(const Camera& cam, const Env& env, GLuint vbo, const PointChunk* chunks, int nChunks, bool additive, float twinkle);

// Flat FX quads (shadows, glowing rings, light pools).
enum FxMode { FX_DISC = 0, FX_RING = 1, FX_SOLID = 2, FX_BEAM = 3 };
struct FxVtx { float x, y, z, u, v; uint8_t r, g, b, a; };
void drawFx(const Camera& cam, const Env& env, const std::vector<FxVtx>& tris, bool additive, int mode);
void fxQuadFlat(std::vector<FxVtx>& out, V3 c, float hx, float hz, float yaw, C4 col);
// When set, fxQuadFlat drapes its quad over this ground (tiles ~2.5 m, kept a few cm above it),
// so rings, shadows and light pools don't sink into slopes.
extern std::function<float(float, float)> gFxGround;
// animated river surface over [x0,x1]x[z0,z1] at height y; bank0/bank1 = x of the stone banks (foam)
void drawWater(const Camera& cam, const Env& env, float x0, float z0, float x1, float z1, float y, float bank0, float bank1);
void fxQuadVert(std::vector<FxVtx>& out, V3 base, float w, float h, float yaw, C4 col);  // vertical beam

// Fullscreen tint (flash / fade).
void drawScreenTint(float r, float g, float b, float a);

// Render quality knobs. Defaults = full quality (browser / strong GPUs). The cabinet core
// benchmarks the GPU at startup and lowers these (Mali-450 class hardware).
struct Quality {
  bool cheapShaders = false;  // per-vertex lighting, plain sky, simple water
  bool glows = true;          // point-sprite city lights / headlights
  float maxPointPx = 256.f;   // cap on point-sprite size in pixels (overdraw control)
  float drawDist = 250.f;     // culling distance (fog is thickened to match)
  int flakes = 1400;          // falling snow particles
  float fxScale = 1.f;        // share of particles actually spawned (cheap GPUs: fewer, same look)
  float propLodDist = 1e9f;
  float detailDist = 1e9f;
  float forestNear = 90.f;    // forest-ring trees switch to 12-triangle stand-ins beyond this    // static-city detail meshes (tiny triangles) beyond this aren't drawn   // props beyond this many metres use low-detail models
  bool flipY = false;
  bool trilinear = true;      // false: nearest-mip filtering (half the texture cost on Mali-400)
  bool tex16 = false;         // upload textures as RGB565 / RGBA4444 (set before textures are built)
  bool leanStatic = true;
  bool hudShadows = true;     // drop-shadow pass under HUD text (a third layer of blended glyphs)     // cheap mode: lean shader for static city geometry
  int skip = 0;               // profiling: SKIP_* passes not drawn         // render upside down (offscreen readback then comes out top-down)
};
extern Quality gQ;
void applyQuality();  // switch shader programs to match gQ
}  // namespace gfx

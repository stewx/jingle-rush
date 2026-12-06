// Fallback display path for the cabinet: GLES2 straight onto the Linux framebuffer
// through the vendor Mali EGL ("fbdev" flavour of libMali, used by older Rockchip
// firmware). SDL2 has no backend for this, so we talk to EGL ourselves. Everything is
// dlopen()ed so the binary still loads when these libraries don't exist.
#if !defined(__EMSCRIPTEN__) && defined(XT_GL_DYNAMIC)
#include <EGL/egl.h>
#include <dlfcn.h>
#include <fcntl.h>
#include <linux/fb.h>
#include <sys/ioctl.h>
#include <unistd.h>
#include <cstdio>
#include <cstdlib>
#include <initializer_list>
#include <cerrno>
#include <cstring>
#include <cstdint>
#include <sys/mman.h>
#include "gl_dyn.h"
#include "egl_fb.h"

namespace {
struct FbdevWindow { unsigned short width, height; };  // Mali's fbdev_window
FbdevWindow gNative;
void* gLibEGL = nullptr;
void* gLibGLES = nullptr;
EGLDisplay gDpy = EGL_NO_DISPLAY;
EGLSurface gSurf = EGL_NO_SURFACE;
EGLContext gCtx = EGL_NO_CONTEXT;
void* gGbmDev = nullptr;
void* gGbmLib = nullptr;  // where the gbm_* symbols live (nullptr = RTLD_DEFAULT)

#define EGLF(ret, name, args) typedef ret(EGLAPIENTRY* T_##name) args; T_##name p_##name = nullptr;
EGLF(EGLDisplay, eglGetDisplay, (EGLNativeDisplayType))
EGLF(EGLBoolean, eglInitialize, (EGLDisplay, EGLint*, EGLint*))
EGLF(EGLBoolean, eglChooseConfig, (EGLDisplay, const EGLint*, EGLConfig*, EGLint, EGLint*))
EGLF(EGLSurface, eglCreateWindowSurface, (EGLDisplay, EGLConfig, EGLNativeWindowType, const EGLint*))
EGLF(EGLContext, eglCreateContext, (EGLDisplay, EGLConfig, EGLContext, const EGLint*))
EGLF(EGLBoolean, eglMakeCurrent, (EGLDisplay, EGLSurface, EGLSurface, EGLContext))
EGLF(EGLBoolean, eglSwapBuffers, (EGLDisplay, EGLSurface))
EGLF(EGLBoolean, eglSwapInterval, (EGLDisplay, EGLint))
EGLF(EGLBoolean, eglBindAPI, (EGLenum))
EGLF(EGLint, eglGetError, (void))
EGLF(const char*, eglQueryString, (EGLDisplay, EGLint))
EGLF(EGLBoolean, eglQuerySurface, (EGLDisplay, EGLSurface, EGLint, EGLint*))
EGLF(EGLBoolean, eglDestroySurface, (EGLDisplay, EGLSurface))
EGLF(EGLBoolean, eglDestroyContext, (EGLDisplay, EGLContext))
EGLF(EGLBoolean, eglTerminate, (EGLDisplay))
EGLF(EGLSurface, eglCreatePbufferSurface, (EGLDisplay, EGLConfig, const EGLint*))
typedef void* (EGLAPIENTRY* T_gpa)(const char*);
T_gpa p_eglGetProcAddress = nullptr;
#undef EGLF

void* openFirst(const char* const* names, const char* what) {
  for (int i = 0; names[i]; i++) {
    if (!names[i][0]) continue;
    if (void* h = dlopen(names[i], RTLD_NOW | RTLD_GLOBAL)) { printf("[egl-fb] %s: %s\n", what, names[i]); return h; }
  }
  printf("[egl-fb] %s: none found (%s)\n", what, dlerror());
  return nullptr;
}
}  // namespace

static bool loadLibs() {
  if (gLibEGL) return true;
  // Inside a frontend (libretro) the vendor EGL/GLES is usually loaded already: use
  // exactly that copy rather than dlopen()ing a possibly different library.
  if (dlsym(RTLD_DEFAULT, "eglGetDisplay") && dlsym(RTLD_DEFAULT, "glDrawElements")) {
    gLibEGL = gLibGLES = dlopen(nullptr, RTLD_NOW);
    Dl_info di;
    if (dladdr(dlsym(RTLD_DEFAULT, "eglGetDisplay"), &di)) printf("[egl-fb] using EGL/GLES already loaded in process: %s\n", di.dli_fname);
  }
  if (gLibEGL) goto haveLibs;
  {
  const char* envLib = getenv("SDL_VIDEO_EGL_DRIVER");
  const char* eglNames[] = {envLib ? envLib : "", "libEGL.so.1", "libEGL.so", "libMali.so", "libmali.so", "/usr/lib/libMali.so",
                            "/usr/lib/libEGL.so", "/usr/lib/arm-linux-gnueabihf/libmali.so", nullptr};
  gLibEGL = openFirst(eglNames, "EGL library");
  if (!gLibEGL) return false;
  const char* glesNames[] = {"libGLESv2.so.2", "libGLESv2.so", "libMali.so", "libmali.so", "/usr/lib/libGLESv2.so", nullptr};
  gLibGLES = openFirst(glesNames, "GLES2 library");
  if (!gLibGLES) gLibGLES = gLibEGL;
  }
haveLibs:
#define LOAD(name) p_##name = (T_##name)dlsym(gLibEGL, #name); if (!p_##name) { printf("[egl-fb] missing %s\n", #name); return false; }
  LOAD(eglGetDisplay) LOAD(eglInitialize) LOAD(eglChooseConfig) LOAD(eglCreateWindowSurface) LOAD(eglCreateContext)
  LOAD(eglMakeCurrent) LOAD(eglSwapBuffers) LOAD(eglSwapInterval) LOAD(eglBindAPI) LOAD(eglGetError) LOAD(eglQueryString)
  LOAD(eglQuerySurface) LOAD(eglDestroySurface) LOAD(eglDestroyContext) LOAD(eglTerminate)
#undef LOAD
  p_eglGetProcAddress = (T_gpa)dlsym(gLibEGL, "eglGetProcAddress");
  p_eglCreatePbufferSurface = (T_eglCreatePbufferSurface)dlsym(gLibEGL, "eglCreatePbufferSurface");
  return true;
}

bool eglFbOpen(int* outW, int* outH) {
  if (!loadLibs()) return false;

  // framebuffer size
  int w = 1280, h = 720;
  int fd = open("/dev/fb0", O_RDWR);
  if (fd >= 0) {
    fb_var_screeninfo vi;
    if (ioctl(fd, FBIOGET_VSCREENINFO, &vi) == 0) {
      w = (int)vi.xres; h = (int)vi.yres;
      printf("[egl-fb] /dev/fb0 %ux%u virtual %ux%u %ubpp\n", vi.xres, vi.yres, vi.xres_virtual, vi.yres_virtual, vi.bits_per_pixel);
    }
    close(fd);
  } else {
    printf("[egl-fb] cannot open /dev/fb0, assuming %dx%d\n", w, h);
  }

  gDpy = p_eglGetDisplay(EGL_DEFAULT_DISPLAY);
  EGLint maj = 0, min = 0;
  if (gDpy == EGL_NO_DISPLAY || !p_eglInitialize(gDpy, &maj, &min)) { printf("[egl-fb] eglInitialize failed 0x%x\n", p_eglGetError()); return false; }
  printf("[egl-fb] EGL %d.%d vendor '%s'\n", maj, min, p_eglQueryString(gDpy, EGL_VENDOR));
  p_eglBindAPI(EGL_OPENGL_ES_API);

  EGLConfig cfg = nullptr;
  EGLint n = 0;
  for (int depth : {24, 16}) {
    for (int rgb : {8, 5}) {
      const EGLint attr[] = {EGL_RED_SIZE, rgb, EGL_GREEN_SIZE, rgb == 5 ? 6 : 8, EGL_BLUE_SIZE, rgb, EGL_DEPTH_SIZE, depth,
                             EGL_SURFACE_TYPE, EGL_WINDOW_BIT, EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT, EGL_NONE};
      if (p_eglChooseConfig(gDpy, attr, &cfg, 1, &n) && n > 0) { printf("[egl-fb] config rgb%d depth%d\n", rgb, depth); goto found; }
    }
  }
  printf("[egl-fb] no matching EGL config\n");
  return false;
found:
  gNative.width = (unsigned short)w;
  gNative.height = (unsigned short)h;
  gSurf = p_eglCreateWindowSurface(gDpy, cfg, (EGLNativeWindowType)&gNative, nullptr);
  if (gSurf == EGL_NO_SURFACE) {
    printf("[egl-fb] window surface (fbdev_window) failed 0x%x, trying native window 0\n", p_eglGetError());
    gSurf = p_eglCreateWindowSurface(gDpy, cfg, (EGLNativeWindowType)0, nullptr);
  }
  if (gSurf == EGL_NO_SURFACE) { printf("[egl-fb] eglCreateWindowSurface failed 0x%x\n", p_eglGetError()); return false; }
  const EGLint ctxAttr[] = {EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE};
  gCtx = p_eglCreateContext(gDpy, cfg, EGL_NO_CONTEXT, ctxAttr);
  if (gCtx == EGL_NO_CONTEXT || !p_eglMakeCurrent(gDpy, gSurf, gSurf, gCtx)) { printf("[egl-fb] context failed 0x%x\n", p_eglGetError()); return false; }
  p_eglSwapInterval(gDpy, 1);
  EGLint sw = w, sh = h;
  p_eglQuerySurface(gDpy, gSurf, EGL_WIDTH, &sw);
  p_eglQuerySurface(gDpy, gSurf, EGL_HEIGHT, &sh);
  *outW = sw; *outH = sh;
  return true;
}

void* eglFbProc(const char* name) {
  void* p = gLibGLES ? dlsym(gLibGLES, name) : nullptr;
  if (!p && p_eglGetProcAddress) p = p_eglGetProcAddress(name);
  return p;
}

void eglFbSwap() { p_eglSwapBuffers(gDpy, gSurf); }

void eglFbClose() {
  if (gDpy == EGL_NO_DISPLAY) return;
  p_eglMakeCurrent(gDpy, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
  if (gCtx != EGL_NO_CONTEXT) p_eglDestroyContext(gDpy, gCtx);
  if (gSurf != EGL_NO_SURFACE) p_eglDestroySurface(gDpy, gSurf);
  p_eglTerminate(gDpy);
  gDpy = EGL_NO_DISPLAY;
}

void (*gEglAttempt)(int) = nullptr;
unsigned gEglSkip = 0;

bool eglPbufferOpen(int w, int h) {
  if (!loadLibs() || !p_eglCreatePbufferSurface) return false;
  EGLint maj = 0, min = 0;
  // Display connection methods, safest first for a Mali KMS/DRM build. Each attempt is
  // announced through gEglAttempt (the core records it on the USB stick); methods whose
  // attempt crashed on a previous launch arrive in gEglSkip and are not tried again.
  typedef EGLDisplay(EGLAPIENTRY * T_cur)(void);
  typedef void* (*T_gbmdev)(int);
  for (int method = 1; method <= 4 && gDpy == EGL_NO_DISPLAY; method++) {
    static const char* names[] = {"", "frontend's current display", "GBM on /dev/dri/renderD128", "GBM on /dev/dri/card0", "EGL default display"};
    if (gEglSkip & (1u << method)) { printf("[egl-pb] method %d (%s): skipped, it crashed last launch\n", method, names[method]); continue; }
    printf("[egl-pb] method %d: %s\n", method, names[method]);
    fflush(stdout);
    if (gEglAttempt) gEglAttempt(method);
    EGLDisplay d = EGL_NO_DISPLAY;
    if (method == 1) {
      T_cur curDpy = (T_cur)dlsym(gLibEGL, "eglGetCurrentDisplay");
      d = curDpy ? curDpy() : EGL_NO_DISPLAY;
    } else if (method == 2 || method == 3) {
      void* gbm = dlsym(RTLD_DEFAULT, "gbm_create_device") ? nullptr : dlopen("libgbm.so.1", RTLD_NOW | RTLD_GLOBAL);
      if (!gbm && !dlsym(RTLD_DEFAULT, "gbm_create_device")) gbm = dlopen("libgbm.so", RTLD_NOW | RTLD_GLOBAL);
      T_gbmdev mk = gbm ? (T_gbmdev)dlsym(gbm, "gbm_create_device") : (T_gbmdev)dlsym(RTLD_DEFAULT, "gbm_create_device");
      if (!mk) mk = (T_gbmdev)dlsym(gLibEGL, "gbm_create_device");  // libMali often contains GBM itself
      const char* node = method == 2 ? "/dev/dri/renderD128" : "/dev/dri/card0";
      int fd = open(node, O_RDWR | O_CLOEXEC);
      void* dev = (fd >= 0 && mk) ? mk(fd) : nullptr;
      printf("[egl-pb]   gbm_create_device %s, fd %d -> %p\n", mk ? "found" : "MISSING", fd, dev);
      fflush(stdout);
      if (dev) {
        d = p_eglGetDisplay((EGLNativeDisplayType)dev);
        gGbmDev = dev;
        gGbmLib = gbm ? gbm : (dlsym(RTLD_DEFAULT, "gbm_create_device") ? nullptr : gLibEGL);
      } else if (fd >= 0) close(fd);
    } else {
      d = p_eglGetDisplay(EGL_DEFAULT_DISPLAY);
    }
    printf("[egl-pb]   display %p, initializing\n", (void*)d);
    fflush(stdout);
    if (d != EGL_NO_DISPLAY && p_eglInitialize(d, &maj, &min)) gDpy = d;
    else { printf("[egl-pb]   failed (EGL error 0x%x)\n", p_eglGetError()); gGbmDev = nullptr; }
  }
  if (gEglAttempt) gEglAttempt(0);
  if (gDpy == EGL_NO_DISPLAY) { printf("[egl-pb] no usable EGL display\n"); return false; }
  printf("[egl-pb] EGL %d.%d vendor '%s' version '%s'\n[egl-pb] extensions: %s\n", maj, min, p_eglQueryString(gDpy, EGL_VENDOR),
         p_eglQueryString(gDpy, EGL_VERSION), p_eglQueryString(gDpy, EGL_EXTENSIONS));
  p_eglBindAPI(EGL_OPENGL_ES_API);
  EGLConfig cfg = nullptr;
  EGLint n = 0;
  for (int depth : {24, 16}) {
    const EGLint attr[] = {EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_DEPTH_SIZE, depth,
                           EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT, EGL_NONE};
    if (p_eglChooseConfig(gDpy, attr, &cfg, 1, &n) && n > 0) break;
  }
  if (n <= 0) { printf("[egl-pb] no pbuffer config\n"); return false; }
  printf("[egl-pb] creating pbuffer + context\n"); fflush(stdout);
  const EGLint pb[] = {EGL_WIDTH, w, EGL_HEIGHT, h, EGL_NONE};
  gSurf = p_eglCreatePbufferSurface(gDpy, cfg, pb);
  const EGLint ctxAttr[] = {EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE};
  gCtx = p_eglCreateContext(gDpy, cfg, EGL_NO_CONTEXT, ctxAttr);
  if (gSurf == EGL_NO_SURFACE || gCtx == EGL_NO_CONTEXT || !p_eglMakeCurrent(gDpy, gSurf, gSurf, gCtx)) {
    printf("[egl-pb] pbuffer context failed 0x%x\n", p_eglGetError());
    return false;
  }
  printf("[egl-pb] pbuffer %dx%d ready\n", w, h);
  return true;
}

void eglMakeCurrentAgain() { if (gDpy != EGL_NO_DISPLAY) p_eglMakeCurrent(gDpy, gSurf, gSurf, gCtx); }

// ---------------------------------------------------------------- zero-copy (dma-buf) targets
bool eglDmaAvailable() { return gGbmDev != nullptr && gDpy != EGL_NO_DISPLAY; }

static void* gbmSym(const char* n) {
  void* p = gGbmLib ? dlsym(gGbmLib, n) : dlsym(RTLD_DEFAULT, n);
  if (!p) p = dlsym(gLibEGL, n);
  return p;
}

bool eglDmaCreate(int w, int h, bool rgb565, DmaTarget* t) {
  typedef void* (*T_create)(void*, uint32_t, uint32_t, uint32_t, uint32_t);
  typedef int (*T_fd)(void*);
  typedef uint32_t (*T_stride)(void*);
  typedef void* (EGLAPIENTRY * T_mkimg)(EGLDisplay, EGLContext, EGLenum, EGLClientBuffer, const EGLint*);
  typedef void(GL_APIENTRYP T_target)(GLenum, void*);
  T_create create = (T_create)gbmSym("gbm_bo_create");
  T_fd getFd = (T_fd)gbmSym("gbm_bo_get_fd");
  T_stride getStride = (T_stride)gbmSym("gbm_bo_get_stride");
  T_mkimg mkImg = p_eglGetProcAddress ? (T_mkimg)p_eglGetProcAddress("eglCreateImageKHR") : nullptr;
  T_target target = (T_target)eglFbProc("glEGLImageTargetTexture2DOES");
  printf("[dma] gbm_bo_create %p get_fd %p get_stride %p eglCreateImageKHR %p glEGLImageTargetTexture2DOES %p\n", (void*)create,
         (void*)getFd, (void*)getStride, (void*)mkImg, (void*)target);
  if (!create || !getFd || !getStride || !mkImg || !target) return false;
  const uint32_t fmt = rgb565 ? 0x36314752u /*RG16*/ : 0x34325258u /*XR24*/;
  const uint32_t RENDERING = 1u << 2, LINEAR = 1u << 4;
  void* bo = create(gGbmDev, w, h, fmt, RENDERING | LINEAR);
  if (!bo) bo = create(gGbmDev, w, h, fmt, RENDERING);
  if (!bo) { printf("[dma] gbm_bo_create failed\n"); return false; }
  t->bo = bo; t->w = w; t->h = h;
  t->fd = getFd(bo);
  t->stride = (int)getStride(bo);
  printf("[dma] bo %dx%d fourcc 0x%x fd %d stride %d\n", w, h, fmt, t->fd, t->stride);
  if (t->fd < 0 || t->stride <= 0) return false;
  const EGLint attr[] = {0x3057 /*EGL_WIDTH*/, w, 0x3056 /*EGL_HEIGHT*/, h, 0x3271 /*LINUX_DRM_FOURCC*/, (EGLint)fmt,
                         0x3272 /*PLANE0_FD*/, t->fd, 0x3273 /*PLANE0_OFFSET*/, 0, 0x3274 /*PLANE0_PITCH*/, t->stride, EGL_NONE};
  t->img = mkImg(gDpy, EGL_NO_CONTEXT, 0x3270 /*EGL_LINUX_DMA_BUF_EXT*/, nullptr, attr);
  if (!t->img) { printf("[dma] eglCreateImageKHR failed 0x%x\n", p_eglGetError()); return false; }
  glGenTextures(1, &t->tex);
  glBindTexture(GL_TEXTURE_2D, t->tex);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
  target(GL_TEXTURE_2D, t->img);
  GLenum e = glGetError();
  glBindTexture(GL_TEXTURE_2D, 0);
  if (e != GL_NO_ERROR) { printf("[dma] glEGLImageTargetTexture2DOES error 0x%x\n", e); return false; }
  t->size = (size_t)t->stride * h;
  void* m = mmap(nullptr, t->size, PROT_READ, MAP_SHARED, t->fd, 0);
  if (m == MAP_FAILED) { printf("[dma] mmap failed: %s\n", strerror(errno)); return false; }
  t->map = (unsigned char*)m;
  return true;
}

void eglDmaSync(const DmaTarget& t, bool begin) {
  struct { unsigned long long flags; } s;
  s.flags = (begin ? 0 : 4) | 1;  // START/END | READ
  ioctl(t.fd, _IOW('b', 0, unsigned long long), &s);
}

void* eglFenceCreate() {
  typedef void* (EGLAPIENTRY * T_mk)(EGLDisplay, EGLenum, const EGLint*);
  static T_mk mk = p_eglGetProcAddress ? (T_mk)p_eglGetProcAddress("eglCreateSyncKHR") : nullptr;
  return mk ? mk(gDpy, 0x30F9 /*EGL_SYNC_FENCE_KHR*/, nullptr) : nullptr;
}

bool eglFenceWait(void* f) {
  typedef EGLint(EGLAPIENTRY * T_wait)(EGLDisplay, void*, EGLint, unsigned long long);
  typedef EGLBoolean(EGLAPIENTRY * T_del)(EGLDisplay, void*);
  static T_wait wait = p_eglGetProcAddress ? (T_wait)p_eglGetProcAddress("eglClientWaitSyncKHR") : nullptr;
  static T_del del = p_eglGetProcAddress ? (T_del)p_eglGetProcAddress("eglDestroySyncKHR") : nullptr;
  if (!f || !wait) { glFinish(); return true; }
  EGLint r = wait(gDpy, f, 0x0001 /*FLUSH_COMMANDS*/, 0xFFFFFFFFFFFFFFFFull);
  if (del) del(gDpy, f);
  return r == 0x30F6 /*EGL_CONDITION_SATISFIED_KHR*/;
}
#endif

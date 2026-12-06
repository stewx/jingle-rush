// Cabinet fallback display path: GLES2 on /dev/fb0 via the Mali fbdev EGL (see egl_fb.cpp).
#pragma once
bool eglFbOpen(int* w, int* h);  // creates the context and makes it current
void* eglFbProc(const char* name);
void eglFbSwap();
void eglFbClose();
bool eglPbufferOpen(int w, int h);  // offscreen context (libretro software-video fallback)
void eglMakeCurrentAgain();

// Zero-copy experiment: a GBM buffer the GPU renders into (through an EGLImage-backed texture)
// and the CPU reads directly (mmap of its dma-buf), instead of glReadPixels.
struct DmaTarget {
  void* bo = nullptr;
  int fd = -1, stride = 0, w = 0, h = 0;
  unsigned tex = 0;  // GL texture bound to the buffer
  void* img = nullptr;
  unsigned char* map = nullptr;
  size_t size = 0;
};
bool eglDmaAvailable();  // the pbuffer display came from a GBM device we can allocate on
bool eglDmaCreate(int w, int h, bool rgb565, DmaTarget* t);
void eglDmaSync(const DmaTarget& t, bool begin);  // CPU-access bracket (DMA_BUF_IOCTL_SYNC)
void* eglFenceCreate();                           // EGL fence after the current GL commands
bool eglFenceWait(void* fence);                   // waits, then deletes the fence
extern void (*gEglAttempt)(int method);  // called before each display method (0 = done)
extern unsigned gEglSkip;                 // bit n set: skip method n

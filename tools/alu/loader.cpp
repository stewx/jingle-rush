// LAN dev loader: a tiny libretro core that retroplayer loads in place of the game.
//
// On launch it looks for the dev PC (address in <stick>/xmas-taxi-lan.txt, else a UDP
// broadcast on the LAN), downloads the newest game core from it over HTTP, loads it and
// forwards every retro_* call. While the game runs, its log (stdout, which the game points at
// a file) is streamed to the PC over TCP. If the PC can't be reached it falls back to the core
// bundled next to this file (emu/xmas_taxi_core.so), so the cartridge always works.
//
// PC side: tools/alu/lan_server.cjs (npm run alu:lan).
#include <arpa/inet.h>
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include <string>

#include "../../src/libretro/libretro.h"

static const int kHttpPort = 8765, kLogPort = 8766, kDiscoverPort = 8767;

// ------------------------------------------------------------------ loader's own log
static std::string gStick;
static FILE* gLog = nullptr;
static void say(const char* fmt, ...) {
  char buf[512];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(buf, sizeof buf, fmt, ap);
  va_end(ap);
  if (gLog) { fprintf(gLog, "%s\n", buf); fflush(gLog); fsync(fileno(gLog)); }
  fprintf(stderr, "[loader] %s\n", buf);
}

static std::string findStick() {
  FILE* m = fopen("/proc/mounts", "r");
  if (!m) return "";
  char dev[256], mnt[256], type[64];
  std::string found;
  while (fscanf(m, "%255s %255s %63s %*[^\n]", dev, mnt, type) == 3) {
    std::string d = mnt;
    if (d == "/" || d.rfind("/proc", 0) == 0 || d.rfind("/sys", 0) == 0 || d.rfind("/dev", 0) == 0) continue;
    struct stat st;
    if (stat((d + "/JingleRush.UCE").c_str(), &st) == 0 || stat((d + "/SantasSleighTaxi.UCE").c_str(), &st) == 0) { found = d; break; }
  }
  fclose(m);
  return found;
}

static double nowS() {
  struct timespec t;
  clock_gettime(CLOCK_MONOTONIC, &t);
  return t.tv_sec + t.tv_nsec / 1e9;
}

// ------------------------------------------------------------------ networking
static int connectTo(const char* ip, int port, int timeoutMs) {
  int s = socket(AF_INET, SOCK_STREAM, 0);
  if (s < 0) return -1;
  sockaddr_in a;
  memset(&a, 0, sizeof a);
  a.sin_family = AF_INET;
  a.sin_port = htons(port);
  if (inet_pton(AF_INET, ip, &a.sin_addr) != 1) { close(s); return -1; }
  int fl = fcntl(s, F_GETFL, 0);
  fcntl(s, F_SETFL, fl | O_NONBLOCK);
  int r = connect(s, (sockaddr*)&a, sizeof a);
  if (r < 0) {
    pollfd p = {s, POLLOUT, 0};
    if (poll(&p, 1, timeoutMs) <= 0) { close(s); return -1; }
    int err = 0;
    socklen_t len = sizeof err;
    getsockopt(s, SOL_SOCKET, SO_ERROR, &err, &len);
    if (err) { close(s); return -1; }
  }
  fcntl(s, F_SETFL, fl);
  timeval tv = {5, 0};
  setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
  setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
  return s;
}

// broadcast "XTAXI?" and take the first "XTAXI" reply's sender as the PC
static bool discover(char* ipOut) {
  int s = socket(AF_INET, SOCK_DGRAM, 0);
  if (s < 0) return false;
  int yes = 1;
  setsockopt(s, SOL_SOCKET, SO_BROADCAST, &yes, sizeof yes);
  sockaddr_in a;
  memset(&a, 0, sizeof a);
  a.sin_family = AF_INET;
  a.sin_port = htons(kDiscoverPort);
  a.sin_addr.s_addr = htonl(INADDR_BROADCAST);
  bool ok = false;
  for (int tries = 0; tries < 3 && !ok; tries++) {
    if (sendto(s, "XTAXI?", 6, 0, (sockaddr*)&a, sizeof a) < 0) { say("broadcast send failed: %s", strerror(errno)); break; }
    pollfd p = {s, POLLIN, 0};
    if (poll(&p, 1, 400) > 0) {
      char buf[64];
      sockaddr_in from;
      socklen_t fl = sizeof from;
      int n = recvfrom(s, buf, sizeof buf - 1, 0, (sockaddr*)&from, &fl);
      if (n >= 5 && memcmp(buf, "XTAXI", 5) == 0) {
        inet_ntop(AF_INET, &from.sin_addr, ipOut, 64);
        ok = true;
      }
    }
  }
  close(s);
  return ok;
}

// GET /core -> file. Returns bytes written or -1.
static long download(const char* ip, const char* path) {
  int s = connectTo(ip, kHttpPort, 1500);
  if (s < 0) return -1;
  char req[256];
  int n = snprintf(req, sizeof req, "GET /core HTTP/1.0\r\nHost: %s\r\n\r\n", ip);
  if (write(s, req, n) != n) { close(s); return -1; }
  std::string head;
  char buf[65536];
  long total = 0, expect = -1;
  FILE* f = nullptr;
  for (;;) {
    ssize_t r = read(s, buf, sizeof buf);
    if (r <= 0) break;
    if (!f) {
      head.append(buf, r);
      size_t e = head.find("\r\n\r\n");
      if (e == std::string::npos) continue;
      if (head.compare(0, 12, "HTTP/1.1 200") != 0 && head.compare(0, 12, "HTTP/1.0 200") != 0) { close(s); return -1; }
      size_t cl = head.find("Content-Length:");
      if (cl == std::string::npos) cl = head.find("content-length:");
      if (cl != std::string::npos) expect = atol(head.c_str() + cl + 15);
      f = fopen(path, "wb");
      if (!f) { close(s); return -1; }
      size_t body = e + 4;
      fwrite(head.data() + body, 1, head.size() - body, f);
      total += (long)(head.size() - body);
    } else {
      fwrite(buf, 1, r, f);
      total += r;
    }
  }
  close(s);
  if (f) fclose(f);
  if (!f || (expect >= 0 && total != expect)) return -1;
  chmod(path, 0755);
  return total;
}

// ------------------------------------------------------------------ log streaming
static int gLogSock = -1;
static void* tailThread(void*) {
  // the game redirects stdout to its log file; follow that file and ship new bytes
  int fd = open("/proc/self/fd/1", O_RDONLY);
  if (fd < 0) { say("log stream: can't open stdout: %s", strerror(errno)); return nullptr; }
  char buf[8192];
  for (;;) {
    ssize_t n = read(fd, buf, sizeof buf);
    if (n > 0) {
      if (send(gLogSock, buf, n, MSG_NOSIGNAL) < 0) { say("log stream closed"); break; }
    } else {
      usleep(100 * 1000);
    }
  }
  close(fd);
  return nullptr;
}

// ------------------------------------------------------------------ the real core
#define CORE_FUNCS(X)                                                                                     \
  X(void, retro_set_environment, (retro_environment_t a), (a))                                           \
  X(void, retro_set_video_refresh, (retro_video_refresh_t a), (a))                                       \
  X(void, retro_set_audio_sample, (retro_audio_sample_t a), (a))                                         \
  X(void, retro_set_audio_sample_batch, (retro_audio_sample_batch_t a), (a))                             \
  X(void, retro_set_input_poll, (retro_input_poll_t a), (a))                                             \
  X(void, retro_set_input_state, (retro_input_state_t a), (a))                                           \
  X(void, retro_deinit, (void), ())                                                                      \
  X(unsigned, retro_api_version, (void), ())                                                             \
  X(void, retro_get_system_info, (retro_system_info * a), (a))                                           \
  X(void, retro_get_system_av_info, (retro_system_av_info * a), (a))                                     \
  X(void, retro_set_controller_port_device, (unsigned a, unsigned b), (a, b))                            \
  X(void, retro_reset, (void), ())                                                                       \
  X(void, retro_run, (void), ())                                                                         \
  X(size_t, retro_serialize_size, (void), ())                                                            \
  X(bool, retro_serialize, (void* a, size_t b), (a, b))                                                  \
  X(bool, retro_unserialize, (const void* a, size_t b), (a, b))                                          \
  X(void, retro_cheat_reset, (void), ())                                                                 \
  X(void, retro_cheat_set, (unsigned a, bool b, const char* c), (a, b, c))                               \
  X(bool, retro_load_game, (const retro_game_info* a), (a))                                              \
  X(bool, retro_load_game_special, (unsigned a, const retro_game_info* b, size_t c), (a, b, c))          \
  X(void, retro_unload_game, (void), ())                                                                 \
  X(unsigned, retro_get_region, (void), ())                                                              \
  X(void*, retro_get_memory_data, (unsigned a), (a))                                                     \
  X(size_t, retro_get_memory_size, (unsigned a), (a))

#define X(ret, name, params, args) static ret(*p_##name) params;
CORE_FUNCS(X)
#undef X
static void (*p_retro_init)(void);

static bool gLoaded = false;

static std::string selfDir() {
  Dl_info di;
  if (dladdr((void*)&selfDir, &di) && di.dli_fname) {
    std::string p = di.dli_fname;
    size_t s = p.rfind('/');
    if (s != std::string::npos) return p.substr(0, s);
  }
  return "./emu";
}

static bool bindCore(void* h) {
  bool ok = true;
#define X(ret, name, params, args) \
  p_##name = (ret(*) params)dlsym(h, #name); \
  if (!p_##name) ok = false;
  CORE_FUNCS(X)
#undef X
  p_retro_init = (void (*)(void))dlsym(h, "retro_init");
  return ok && p_retro_init;
}

static void ensureLoaded() {
  if (gLoaded) return;
  gLoaded = true;
  double t0 = nowS();
  gStick = findStick();
  if (!gStick.empty()) gLog = fopen((gStick + "/xmas-taxi-loader.txt").c_str(), "w");
  say("loader start, stick '%s', dir '%s'", gStick.c_str(), selfDir().c_str());

  // 1. find the PC
  char ip[64] = "";
  if (!gStick.empty()) {
    if (FILE* f = fopen((gStick + "/xmas-taxi-lan.txt").c_str(), "r")) {
      if (fscanf(f, "%63s", ip) != 1) ip[0] = 0;
      fclose(f);
    }
  }
  if (const char* e = getenv("XT_LAN_HOST")) snprintf(ip, sizeof ip, "%s", e);  // testing override
  bool haveServer = false;
  if (ip[0]) {
    int s = connectTo(ip, kHttpPort, 1200);
    if (s >= 0) { close(s); haveServer = true; say("PC at %s (from xmas-taxi-lan.txt)", ip); }
    else say("PC %s from xmas-taxi-lan.txt not answering", ip);
  }
  if (!haveServer) {
    char found[64] = "";
    if (discover(found)) { strcpy(ip, found); haveServer = true; say("PC found by broadcast at %s", ip); }
    else say("no PC found by broadcast");
  }

  // 2. newest core from the PC, else the bundled one
  void* h = nullptr;
  if (haveServer) {
    char path[128];
    snprintf(path, sizeof path, "/tmp/xmas_taxi_lan_%d.so", (int)getpid());
    long n = download(ip, path);
    if (n > 0) {
      h = dlopen(path, RTLD_NOW | RTLD_LOCAL);
      if (h) say("loaded LAN core (%ld bytes) in %.2f s", n, nowS() - t0);
      else say("LAN core dlopen failed: %s", dlerror());
      unlink(path);  // the mapping stays valid
    } else {
      say("download failed");
    }
  }
  if (!h) {
    std::string bundled = selfDir() + "/../game/xmas_taxi_game.bin";  // outside emu/: retroplayer loads any .so there
    h = dlopen(bundled.c_str(), RTLD_NOW | RTLD_LOCAL);
    say(h ? "using bundled core %s" : "bundled core %s failed to load", bundled.c_str());
    if (!h) say("dlerror: %s", dlerror());
  }
  if (!h || !bindCore(h)) { say("FATAL: no usable core"); return; }

  // 3. log channel to the PC
  if (haveServer) {
    gLogSock = connectTo(ip, kLogPort, 1200);
    if (gLogSock >= 0) {
      int one = 1;
      setsockopt(gLogSock, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one);
      char hello[128];
      int n = snprintf(hello, sizeof hello, "=== cabinet connected, pid %d ===\n", (int)getpid());
      send(gLogSock, hello, n, MSG_NOSIGNAL);
      char fdText[16];
      snprintf(fdText, sizeof fdText, "%d", gLogSock);
      setenv("XT_LAN_FD", fdText, 1);  // the game also writes crash reports straight here
      say("log stream connected");
    } else {
      say("log stream: can't connect to %s:%d", ip, kLogPort);
    }
  }
}

template <class T> static T defv() { return T(); }  // when no core could be loaded

// ------------------------------------------------------------------ exports
#define X(ret, name, params, args) \
  RETRO_API ret name params {      \
    ensureLoaded();                \
    if (!p_##name) return defv<ret>(); \
    return p_##name args;          \
  }
CORE_FUNCS(X)
#undef X

RETRO_API void retro_init(void) {
  ensureLoaded();
  if (!p_retro_init) return;
  p_retro_init();
  // the game has now pointed stdout at its log file: start shipping it
  if (gLogSock >= 0) {
    pthread_t t;
    pthread_create(&t, nullptr, tailThread, nullptr);
    pthread_detach(t);
  }
}

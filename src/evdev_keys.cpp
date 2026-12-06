// Cabinet fallback input: when we render through egl_fb (no SDL video driver), SDL can't
// deliver keyboard events, so keyboard-style control panels are read straight from
// /dev/input/event*. Joystick-style panels still go through SDL's joystick subsystem.
#if !defined(__EMSCRIPTEN__) && defined(XT_GL_DYNAMIC)
#include "evdev_keys.h"
#include <dirent.h>
#include <fcntl.h>
#include <linux/input.h>
#include <unistd.h>
#include <cstdio>
#include <cstring>
#include <vector>

namespace {
std::vector<int> gFds;
bool gDown[KEY_MAX + 1];
int gLogged = 0;
}

void evdevOpen() {
  DIR* d = opendir("/dev/input");
  if (!d) { printf("[evdev] /dev/input not readable\n"); return; }
  while (dirent* e = readdir(d)) {
    if (strncmp(e->d_name, "event", 5) != 0) continue;
    char path[64];
    snprintf(path, sizeof path, "/dev/input/%s", e->d_name);
    int fd = open(path, O_RDONLY | O_NONBLOCK);
    if (fd < 0) { printf("[evdev] %s: cannot open\n", path); continue; }
    char name[128] = "?";
    ioctl(fd, EVIOCGNAME(sizeof name), name);
    printf("[evdev] %s: '%s'\n", path, name);
    gFds.push_back(fd);
  }
  closedir(d);
}

void evdevPoll() {
  input_event ev;
  for (int fd : gFds) {
    while (read(fd, &ev, sizeof ev) == (ssize_t)sizeof ev) {
      if (ev.type != EV_KEY || ev.code > KEY_MAX) continue;
      if (ev.value != 2) gDown[ev.code] = ev.value != 0;  // 2 = autorepeat
      if (ev.value == 1 && gLogged++ < 300) { printf("[evdev] key %d down\n", ev.code); fflush(stdout); }
    }
  }
}

bool evdevKey(int code) { return code >= 0 && code <= KEY_MAX && gDown[code]; }

void evdevMap(EvdevInput& o) {
  auto k = [](int c) { return evdevKey(c); };
  o.left = k(KEY_LEFT) || k(KEY_A);
  o.right = k(KEY_RIGHT) || k(KEY_D);
  o.up = k(KEY_UP) || k(KEY_W);
  o.down = k(KEY_DOWN) || k(KEY_S);
  o.drift = k(KEY_SPACE) || k(KEY_LEFTALT) || k(KEY_X);
  o.boost = k(KEY_LEFTSHIFT) || k(KEY_RIGHTSHIFT) || k(KEY_LEFTCTRL) || k(KEY_Z);
  o.start = k(KEY_ENTER) || k(KEY_KPENTER) || k(KEY_1) || k(KEY_5);
  o.pause = k(KEY_ESC) || k(KEY_P) || k(KEY_BACKSPACE);
}
#endif

// Raw /dev/input keyboard reader for the cabinet's framebuffer display path (see evdev_keys.cpp).
#pragma once
struct EvdevInput { bool left, right, up, down, drift, boost, start, pause; };
void evdevOpen();
void evdevPoll();
bool evdevKey(int linuxKeyCode);
void evdevMap(EvdevInput& out);

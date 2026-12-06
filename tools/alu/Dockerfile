# Cross-compiler for the AtGames Legends Ultimate: 64-bit ARM Linux (aarch64, RK3328).
# Debian 10 => glibc 2.28, old enough for the cabinet's system libraries.
# Also has the UCE packing tools (squashfs-tools, e2fsprogs).
FROM debian:buster-slim

RUN printf 'deb http://archive.debian.org/debian buster main\ndeb http://archive.debian.org/debian-security buster/updates main\n' > /etc/apt/sources.list \
 && dpkg --add-architecture arm64 \
 && apt-get -o Acquire::Check-Valid-Until=false update \
 && apt-get install -y --no-install-recommends \
      crossbuild-essential-arm64 pkg-config make wget ca-certificates file xz-utils python3 \
      squashfs-tools e2fsprogs \
      libasound2-dev:arm64 libdrm-dev:arm64 libgbm-dev:arm64 libegl1-mesa-dev:arm64 libgles2-mesa-dev:arm64 \
 && rm -rf /var/lib/apt/lists/*

# SDL2 (static, PIC) for the optional native build. The libretro core doesn't use it.
ARG SDL_VER=2.30.10
RUN wget -q https://github.com/libsdl-org/SDL/releases/download/release-${SDL_VER}/SDL2-${SDL_VER}.tar.gz \
 && tar xzf SDL2-${SDL_VER}.tar.gz && cd SDL2-${SDL_VER} \
 && CFLAGS="-O2 -fPIC" PKG_CONFIG_PATH=/usr/lib/aarch64-linux-gnu/pkgconfig ./configure --host=aarch64-linux-gnu --prefix=/opt/sdl2 \
      --enable-static --disable-shared --with-pic \
      --disable-video-x11 --disable-video-wayland --disable-video-vulkan --disable-video-opengl \
      --enable-video-opengles --enable-video-opengles2 \
      --enable-video-kmsdrm --enable-kmsdrm-shared \
      --enable-alsa --enable-alsa-shared --disable-pulseaudio --disable-pipewire --disable-jack --disable-sndio --disable-esd --disable-arts --disable-nas \
      --disable-libudev --disable-dbus --disable-ime --disable-ibus --disable-fcitx \
 && make -j"$(nproc)" && make install \
 && cd .. && rm -rf SDL2-${SDL_VER}*

ENV PATH=/opt/sdl2/bin:$PATH
WORKDIR /src

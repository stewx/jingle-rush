#!/bin/sh

echo "exec.sh started $(date) uid=$(id -u) cwd=$(pwd)" > ./xmas-taxi-exec.txt 2>/dev/null || echo "exec.sh started" > /tmp/xmas-taxi-exec.txt

set -x
/emulator/retroplayer ./emu/xmas_taxi_libretro.so "./roms/santa.taxi"

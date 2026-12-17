#!/bin/sh
# Build the cabinet binary and pack it into build/alu/JingleRush.UCE.
# Run from the repo root (Git Bash / Linux / macOS):  sh tools/alu/build.sh
# Pass --release for the loader-free UCE (no network) in build/alu/release/.
set -e
docker image inspect xmas-taxi-alu >/dev/null 2>&1 || docker build -t xmas-taxi-alu tools/alu
MSYS_NO_PATHCONV=1 docker run --rm -v "$(pwd):/src" -w /src xmas-taxi-alu \
  sh -c "sh tools/alu/build_alu.sh && python3 tools/alu/make_uce.py $*"

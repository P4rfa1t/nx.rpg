#!/usr/bin/env bash
set -euo pipefail

# Cross-compile cores/jsc-mvz Stage 1 Switch NRO (GLES3 + libnx nwindow/hid/swkbd +
# rpmalloc + TLSF + Wuffs v0.4 PNG/JPEG/GIF + libwebp + miniaudio/audout + FFmpeg).
# Never deploys to a Switch automatically.

REPO_ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BUILD_DIR="${NXRPG_JSC_MVZ_BUILD_DIR:-${REPO_ROOT}/build/switch-jsc-mvz}"
OUT_NRO="${REPO_ROOT}/sdcard/switch/nx.rpg/cores/jsc-mvz.nro"
DEVKITPRO="${DEVKITPRO:-/opt/devkitpro}"

export DEVKITPRO
export PATH="${DEVKITPRO}/devkitA64/bin:${DEVKITPRO}/tools/bin:${DEVKITPRO}/portlibs/switch/bin:${PATH}"

cmake -G Ninja \
  -S "${REPO_ROOT}/cores/jsc-mvz" \
  -B "${BUILD_DIR}" \
  -DCMAKE_TOOLCHAIN_FILE="${DEVKITPRO}/cmake/Switch.cmake" \
  -DCMAKE_BUILD_TYPE=Release \
  -DNINTENDO_SWITCH=ON \
  -DNXRPG_BUILD_JSC_MVZ_EXECUTABLE=ON

cmake --build "${BUILD_DIR}" --parallel

mkdir -p "$(dirname "${OUT_NRO}")"
cp "${BUILD_DIR}/jsc-mvz.nro" "${OUT_NRO}"
ls -lh "${BUILD_DIR}/jsc-mvz.elf" "${OUT_NRO}"
echo "[OK] Built Switch jsc-mvz core -> ${OUT_NRO}"

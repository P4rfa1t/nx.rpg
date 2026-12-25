#!/usr/bin/env bash
set -euo pipefail

# Cross-compile cores/jsc-mvz Switch NRO (GLES3 + CPU Skia + FreeType/HarfBuzz +
# libnx nwindow/hid/swkbd + rpmalloc + TLSF + Wuffs v0.4 + libwebp + miniaudio/audout +
# FFmpeg + switch-v8 15.0 + bundled cores/nxjs-mvz/shim RomFS main.js).
# Never deploys to a Switch automatically.

REPO_ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BUILD_DIR="${NXRPG_JSC_MVZ_BUILD_DIR:-${REPO_ROOT}/build/switch-jsc-mvz}"
ROMFS_DIR="${BUILD_DIR}/romfs"
OUT_NRO="${REPO_ROOT}/sdcard/switch/nx.rpg/cores/jsc-mvz.nro"
DEVKITPRO="${DEVKITPRO:-/opt/devkitpro}"

export DEVKITPRO
export PATH="${DEVKITPRO}/devkitA64/bin:${DEVKITPRO}/tools/bin:${DEVKITPRO}/portlibs/switch/bin:${PATH}"

mkdir -p "${ROMFS_DIR}"

# Bundle shared L1 MV/MZ shim into romfs:/main.js
ESBUILD_BIN=""
for candidate in \
  "${REPO_ROOT}/cores/nxjs-mvz/node_modules/.bin/esbuild" \
  "$(command -v esbuild 2>/dev/null || true)"; do
  if [[ -n "${candidate}" && -x "${candidate}" ]]; then
    ESBUILD_BIN="${candidate}"
    break
  fi
done

if [[ -n "${ESBUILD_BIN}" ]]; then
  echo "[INFO] Bundling cores/nxjs-mvz/shim/src/index.ts -> ${ROMFS_DIR}/main.js"
  "${ESBUILD_BIN}" "${REPO_ROOT}/cores/nxjs-mvz/shim/src/index.ts" \
    --bundle \
    --format=iife \
    --platform=neutral \
    --target=es2022 \
    --main-fields=module,main \
    --outfile="${ROMFS_DIR}/main.js"
else
  echo "[WARN] esbuild not found; building jsc-mvz.nro without RomFS main.js"
  rm -f "${ROMFS_DIR}/main.js"
fi

CMAKE_EXTRA_ARGS=()
if [[ -f "${ROMFS_DIR}/main.js" ]]; then
  CMAKE_EXTRA_ARGS+=("-DNXRPG_JSC_MVZ_ROMFS_DIR=${ROMFS_DIR}")
fi

cmake -G Ninja \
  -S "${REPO_ROOT}/cores/jsc-mvz" \
  -B "${BUILD_DIR}" \
  -DCMAKE_TOOLCHAIN_FILE="${DEVKITPRO}/cmake/Switch.cmake" \
  -DCMAKE_BUILD_TYPE=Release \
  -DNINTENDO_SWITCH=ON \
  -DNXRPG_BUILD_JSC_MVZ_EXECUTABLE=ON \
  "${CMAKE_EXTRA_ARGS[@]}"

cmake --build "${BUILD_DIR}" --parallel

mkdir -p "$(dirname "${OUT_NRO}")"
cp "${BUILD_DIR}/jsc-mvz.nro" "${OUT_NRO}"
ls -lh "${BUILD_DIR}/jsc-mvz.elf" "${OUT_NRO}"
echo "[OK] Built Switch jsc-mvz core -> ${OUT_NRO}"

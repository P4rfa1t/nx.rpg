#!/usr/bin/env bash
set -euo pipefail

# Cross-compile cores/jsc-mvz Switch NRO (GLES3 + CPU Skia + FreeType/HarfBuzz +
# libnx nwindow/hid/swkbd + rpmalloc + TLSF + Wuffs v0.4 + libwebp + miniaudio/audout +
# FFmpeg + JavaScriptCore LLInt + wasm3 + bundled cores/nxjs-mvz/shim RomFS main.js).
# Never deploys to a Switch automatically.

REPO_ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BUILD_DIR="${NXRPG_JSC_MVZ_BUILD_DIR:-${REPO_ROOT}/build/switch-jsc-mvz}"
case ${NXRPG_JSC_LAUNCH:-ON} in
  ON|OFF) ;;
  *) echo "NXRPG_JSC_LAUNCH must be ON or OFF" >&2; exit 1 ;;
esac
if [[ ${NXRPG_JSC_LAUNCH:-ON} == ON ]]; then
  BUILD_DIR="${NXRPG_JSC_MVZ_BUILD_DIR:-${REPO_ROOT}/build/switch-jsc-launch}"
  : "${NXRPG_JSC_BUILD_DIR:?Set the WebKit object tree}" "${NXRPG_ICU_ROOT:?Set the full ICU prefix}"
fi
ROMFS_DIR="${BUILD_DIR}/romfs"
DEVKITPRO="${DEVKITPRO:-/opt/devkitpro}"

export DEVKITPRO
export PATH="${DEVKITPRO}/devkitA64/bin:${DEVKITPRO}/tools/bin:${DEVKITPRO}/portlibs/switch/bin:${PATH}"

mkdir -p "${ROMFS_DIR}"
ROMFS_DIR="$(cd "$ROMFS_DIR" && pwd)"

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
  (cd "${REPO_ROOT}/cores/nxjs-mvz" && "${ESBUILD_BIN}" shim/src/index.ts \
    --bundle \
    --format=iife \
    --platform=neutral \
    --target=es2022 \
    --main-fields=module,main \
    --outfile="${ROMFS_DIR}/main.js")
else
  echo "Install the shim dependencies before building (esbuild is required)" >&2
  exit 1
fi

CMAKE_EXTRA_ARGS=(-DNXRPG_JSC_LAUNCH=OFF -DNXRPG_ENABLE_SWITCH_V8=ON -DNXRPG_JSC_WEBGL=OFF -DNXRPG_JSC_CANVAS=OFF)
if [[ ${NXRPG_JSC_LAUNCH:-ON} == ON ]]; then
  [[ -f "${ROMFS_DIR}/main.js" ]] || { echo "JSC launch needs esbuild" >&2; exit 1; }
  CMAKE_EXTRA_ARGS=(-DNXRPG_JSC_LAUNCH=ON -DNXRPG_ENABLE_SWITCH_V8=OFF -DNXRPG_JSC_WEBGL=ON -DNXRPG_JSC_CANVAS=ON)
  [[ -f "$DEVKITPRO/portlibs/switch/lib/libm3.a" ]] || { echo "Switch wasm3 is required for the default core" >&2; exit 1; }
  CMAKE_EXTRA_ARGS+=(-DNXRPG_JSC_WASM3=ON)
fi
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

cmake --build "${BUILD_DIR}" --target jsc-mvz-nro --parallel "${CMAKE_BUILD_PARALLEL_LEVEL:-3}"

ls -lh "${BUILD_DIR}/jsc-mvz.elf" "${BUILD_DIR}/jsc-mvz.nro"

#!/usr/bin/env bash
set -euo pipefail

# Side-track Stage 1 cross-compilation harness for JavaScriptCore (WebKit JSCOnly) on Nintendo Switch.
# Usage:
#   WEBKIT_SRC=/path/to/WebKit bash cores/jsc-mvz/toolchain/build-jsc-switch.sh
#
# Key finalized flags from docs/cores/jsc-mvz-plan.md:
#   -DUSE_SYSTEM_MALLOC=ON      (disable bmalloc / libpas; route through rpmalloc/system heap)
#   -DENABLE_FTL_JIT=OFF        (disable FTL/B3 to save code memory)
#   -DENABLE_DFG_JIT=OFF        (Stage 1 starts with LLInt + Baseline; DFG evaluated in Stage 2)
#   -DENABLE_JIT=OFF|ON         (set NXRPG_JSC_ENABLE_JIT=ON once dual-mapped jitCreate bridge is wired)
#   -DENABLE_WEBASSEMBLY=ON|OFF (enabled alongside JIT dual-mapping)
#   -DENABLE_STATIC_JSC=ON      (static libJavaScriptCore.a + libWTF.a for Switch NRO)
#   Full Switch ICU from $DEVKITPRO/portlibs/switch

DEVKITPRO="${DEVKITPRO:-/opt/devkitpro}"
export PATH="${DEVKITPRO}/devkitA64/bin:${DEVKITPRO}/tools/bin:${PATH}"

REPO_ROOT="$(cd "$(dirname "$0")/../../.." && pwd)"
TOOLCHAIN_FILE="${REPO_ROOT}/cores/jsc-mvz/toolchain/switch-jsc-toolchain.cmake"
WEBKIT_SRC="${WEBKIT_SRC:-${REPO_ROOT}/third_party/webkit}"
BUILD_DIR="${NXRPG_JSC_BUILD_DIR:-/tmp/switch-webkit-jsc}"
ENABLE_JIT="${NXRPG_JSC_ENABLE_JIT:-OFF}"
ENABLE_WASM="${NXRPG_JSC_ENABLE_WASM:-OFF}"

for tool in cmake ninja python3 ruby perl bison gperf flex; do
  if ! command -v "$tool" >/dev/null 2>&1; then
    echo "[ERR] Missing host build tool: $tool (install via: apt-get install -y gperf flex)" >&2
    exit 1
  fi
done

if [ ! -f "${WEBKIT_SRC}/Source/JavaScriptCore/CMakeLists.txt" ]; then
  echo "[ERR] WebKit source tree not found at ${WEBKIT_SRC}" >&2
  echo "      Clone a pinned WebKit release tag (e.g. webkitgtk-2.46.x or wpewebkit-2.46.x) into third_party/webkit" >&2
  echo "      or pass WEBKIT_SRC=/path/to/WebKit." >&2
  exit 1
fi

cmake -G Ninja \
  -S "${WEBKIT_SRC}" \
  -B "${BUILD_DIR}" \
  -DCMAKE_TOOLCHAIN_FILE="${TOOLCHAIN_FILE}" \
  -DCMAKE_BUILD_TYPE=Release \
  -DPORT=JSCOnly \
  -DENABLE_STATIC_JSC=ON \
  -DUSE_SYSTEM_MALLOC=ON \
  -DENABLE_JIT="${ENABLE_JIT}" \
  -DENABLE_C_LOOP="$( [ "${ENABLE_JIT}" = "ON" ] && echo OFF || echo ON )" \
  -DENABLE_DFG_JIT=OFF \
  -DENABLE_FTL_JIT=OFF \
  -DENABLE_WEBASSEMBLY="${ENABLE_WASM}" \
  -DENABLE_SAMPLING_PROFILER=OFF \
  -DENABLE_REMOTE_INSPECTOR=OFF \
  -DUSE_CAPSTONE=OFF \
  -DBUILD_TESTING=OFF

cmake --build "${BUILD_DIR}" --target JavaScriptCore --parallel
ls -lh "${BUILD_DIR}/lib/libJavaScriptCore.a" "${BUILD_DIR}/lib/libWTF.a"
echo "[OK] Built Switch static JavaScriptCore + WTF in ${BUILD_DIR}"

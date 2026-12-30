#!/usr/bin/env bash
set -euo pipefail

# WebKitGTK 2.52.6 JSCOnly for Horizon. Use full ICU and the LLInt C loop.
# wasm3 handles supported WebAssembly modules separately.
DEVKITPRO="${DEVKITPRO:-/opt/devkitpro}"
export DEVKITPRO
export PATH="${DEVKITPRO}/devkitA64/bin:${DEVKITPRO}/tools/bin:${PATH}"

REPO_ROOT="$(cd "$(dirname "$0")/../../.." && pwd)"
TOOLCHAIN_FILE="${REPO_ROOT}/cores/jsc-mvz/toolchain/switch-jsc-toolchain.cmake"
WEBKIT_SRC="${WEBKIT_SRC:-${REPO_ROOT}/third_party/webkit}"
BUILD_DIR="${NXRPG_JSC_BUILD_DIR:-/tmp/switch-webkit-jsc}"


for tool in cmake ninja python3 ruby perl bison gperf flex patch; do
  if ! command -v "$tool" >/dev/null 2>&1; then
    echo "[ERR] Missing host build tool: $tool (install via: apt-get install -y gperf flex)" >&2
    exit 1
  fi
done

if [ ! -f "${WEBKIT_SRC}/Source/JavaScriptCore/CMakeLists.txt" ]; then
  echo "[ERR] WebKit source tree not found at ${WEBKIT_SRC}" >&2
  echo "      Clone a pinned WebKit release tag (e.g. webkitgtk-2.52.6) into third_party/webkit" >&2
  echo "      or pass WEBKIT_SRC=/path/to/WebKit." >&2
  exit 1
fi

# Keep target libraries out of the host search path and leave portlibs intact.
mkdir -p "${BUILD_DIR}/switch-runtime"
BUILD_DIR="$(cd "$BUILD_DIR" && pwd)"
aarch64-none-elf-gcc -O2 -fPIE -mno-outline-atomics -Werror \
  -c "${REPO_ROOT}/cores/jsc-mvz/toolchain/switch_atomic16.c" -o "$BUILD_DIR/switch-runtime/atomic16.o"
aarch64-none-elf-ar rcs "$BUILD_DIR/switch-runtime/libatomic.a" "$BUILD_DIR/switch-runtime/atomic16.o"
export NXRPG_JSC_RUNTIME_DIR="$BUILD_DIR/switch-runtime"

# Use a disposable source copy. Do not edit a shared WebKit checkout.
HORIZON_DIR="$REPO_ROOT/cores/jsc-mvz/toolchain/horizon"
grep -q '^SET_PROJECT_VERSION(2 52 6)' "$WEBKIT_SRC/Source/cmake/OptionsGTK.cmake" || {
  echo '[ERR] Horizon patches require WebKitGTK 2.52.6' >&2
  exit 1
}
WEBKIT_SRC="$(cd "$WEBKIT_SRC" && pwd)"
if [[ "$BUILD_DIR/" == "$WEBKIT_SRC/"* ]]; then
  echo '[ERR] Use a build directory outside WEBKIT_SRC' >&2
  exit 1
fi
staged="$BUILD_DIR/webkit-src"
if [[ ! -d "$staged" ]]; then
  scratch="$(mktemp -d "$BUILD_DIR/webkit.XXXXXXXX")"
  trap 'rm -rf "$scratch"' EXIT
  cp -a "$WEBKIT_SRC/." "$scratch/"
  for overlay in "$HORIZON_DIR"/*.patch; do
    patch --batch --fuzz=0 -d "$scratch" -p1 < "$overlay"
  done
  sha256sum "$HORIZON_DIR"/*.patch > "$scratch/.nxrpg-patches"
  mv "$scratch" "$staged"
  trap - EXIT
elif ! sha256sum "$HORIZON_DIR"/*.patch | cmp -s - "$staged/.nxrpg-patches"; then
  echo '[ERR] WebKit overlay changed. Select a fresh NXRPG_JSC_BUILD_DIR.' >&2
  exit 1
fi

cmake -G Ninja \
  -S "$staged" \
  -DNXRPG_HORIZON_DIR="$HORIZON_DIR" \
  -B "${BUILD_DIR}" \
  -DCMAKE_TOOLCHAIN_FILE="${TOOLCHAIN_FILE}" \
  -DCMAKE_BUILD_TYPE=Release \
  -DUNIX=ON \
  -DPORT=JSCOnly \
  -DENABLE_STATIC_JSC=ON \
  -DUSE_SYSTEM_MALLOC=ON \
  -DENABLE_JIT=OFF \
  -DENABLE_C_LOOP=ON \
  -DENABLE_DFG_JIT=OFF \
  -DENABLE_FTL_JIT=OFF \
  -DENABLE_WEBASSEMBLY=OFF \
  -DENABLE_SAMPLING_PROFILER=OFF \
  -DENABLE_REMOTE_INSPECTOR=OFF \
  -DUSE_CAPSTONE=OFF \
  -DBUILD_TESTING=OFF

cmake --build "${BUILD_DIR}" --target JavaScriptCore --parallel "${CMAKE_BUILD_PARALLEL_LEVEL:-3}"
ls -lh "${BUILD_DIR}/lib/libJavaScriptCore.a" "${BUILD_DIR}/lib/libWTF.a"
# Keep the probe and symbols outside the launcher and core deployment paths.
mkdir -p "$BUILD_DIR/api"
ln -sfn "$staged/Source/JavaScriptCore/API" "$BUILD_DIR/api/JavaScriptCore"
core="$REPO_ROOT/cores/jsc-mvz"
aarch64-none-elf-g++ -std=gnu++20 -O2 -march=armv8-a+crc+crypto -mtune=cortex-a57 -mtp=soft -fPIE \
  -D__SWITCH__ -DNINTENDO_SWITCH -DNXRPG_HAS_JAVASCRIPTCORE=1 \
  -I"$core/include" -I"$BUILD_DIR/api" -I"$DEVKITPRO/libnx/include" \
  "$core/src/js_jsc_engine.cpp" "$core/tests/horizon_jsc_probe.cpp" \
  -specs="$DEVKITPRO/libnx/switch.specs" -L"$BUILD_DIR/lib" -L"$DEVKITPRO/libnx/lib" \
  -L"$NXRPG_JSC_RUNTIME_DIR" -L"${NXRPG_ICU_ROOT:-$DEVKITPRO/portlibs/switch}/lib" \
  -Wl,--start-group -lJavaScriptCore -lWTF -licui18n -licuuc -licudata -latomic -lnx -lm -Wl,--end-group \
  -o "$BUILD_DIR/horizon-jsc.elf"
elf2nro "$BUILD_DIR/horizon-jsc.elf" "$BUILD_DIR/horizon-jsc.nro"
echo "[OK] Built standalone JSC probe in $BUILD_DIR"

#!/usr/bin/env bash
set -euo pipefail

# Cross-compiles the LVGL `nx.rpg.nro` launcher for Nintendo Switch
# and installs it into `sdcard/switch/nx.rpg/nx.rpg.nro`.

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
BUILD_DIR="$ROOT_DIR/build/switch-launcher-lvgl"
OUT_NRO="$ROOT_DIR/sdcard/switch/nx.rpg/nx.rpg.nro"

if [[ -z "${DEVKITPRO:-}" ]]; then
  echo "Error: DEVKITPRO is not set. Run inside nxrpg-devkita64 / devkitpro/devkita64." >&2
  exit 1
fi

cmake -S "$ROOT_DIR/launcher" -B "$BUILD_DIR" -G Ninja \
  -DCMAKE_BUILD_TYPE=Release \
  -DPLATFORM_SWITCH=ON \
  -DCMAKE_TOOLCHAIN_FILE="$DEVKITPRO/cmake/Switch.cmake" \
  "$@"

cmake --build "$BUILD_DIR" --target nx.rpg.nro --parallel

if [[ ! -f "$BUILD_DIR/nx.rpg.nro" ]]; then
  echo "Error: nx.rpg.nro not found in $BUILD_DIR" >&2
  exit 1
fi

mkdir -p "$(dirname "$OUT_NRO")"
cp -f "$BUILD_DIR/nx.rpg.nro" "$OUT_NRO"
echo "Installed: $OUT_NRO ($(stat -c%s "$OUT_NRO" 2>/dev/null || wc -c < "$OUT_NRO") bytes)"

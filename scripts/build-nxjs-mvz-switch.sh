#!/usr/bin/env bash
set -euo pipefail

# Builds the patched TooTallNate/nx.js fat base NRO (with Switch.setNextLoad)
# when run inside `ghcr.io/tootallnate/pacman-packages` (or any env with switch-v8/skia),
# bundles `cores/nxjs-mvz/shim/src/index.ts` -> `romfs/main.js`, and packages
# `sdcard/switch/nx.rpg/cores/nxjs-mvz.nro` using `--fat` and `userAccountSaveDataSize=0`.

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
MVZ_SOURCE="$ROOT_DIR/cores/nxjs-mvz"
UPSTREAM_DIR="$ROOT_DIR/third_party/nx.js"
OUT_NRO="$ROOT_DIR/sdcard/switch/nx.rpg/cores/nxjs-mvz.nro"

stage="$(mktemp -d)"
trap 'rm -rf -- "$stage"' EXIT
NXJS_DIR="$stage/nxjs"
MVZ_DIR="$stage/mvz"
mkdir -p "$NXJS_DIR" "$MVZ_DIR"

python_bin=python3
if ! command -v "$python_bin" >/dev/null; then
  python_bin=python
fi
lock_entry="$("$python_bin" -I - "$ROOT_DIR/third_party/upstreams.lock.json" <<'PY'
import json
import sys

with open(sys.argv[1], encoding="utf-8") as file:
    nxjs = json.load(file)["cores"]["nxjs-mvz"]
print(nxjs["commit"], nxjs["repoUrl"])
PY
)"
read -r nxjs_commit nxjs_repo <<< "${lock_entry%$'\r'}"
git -C "$NXJS_DIR" init --quiet
cached_git=(git -c "safe.directory=$UPSTREAM_DIR" -c core.autocrlf=false -C "$UPSTREAM_DIR")
if "${cached_git[@]}" cat-file -e "$nxjs_commit^{commit}" 2>/dev/null; then
  "${cached_git[@]}" archive "$nxjs_commit" | tar -xf - -C "$NXJS_DIR"
else
  git -C "$NXJS_DIR" fetch --depth=1 "$nxjs_repo" "$nxjs_commit"
  git -c core.autocrlf=false -C "$NXJS_DIR" archive "$nxjs_commit" | tar -xf - -C "$NXJS_DIR"
fi

patch_dir="$MVZ_SOURCE/patches"
while IFS= read -r patch; do
  patch="${patch%$'\r'}"
  [[ -z "$patch" || "$patch" == \#* ]] && continue
  echo ">>> Applying $patch"
  git -C "$NXJS_DIR" apply "$patch_dir/$patch"
done < "$patch_dir/SERIES"

# Build the offline runtime with the pinned PNG decoder and CPU-only Skia.
SWITCH_LIBS="${DEVKITPRO:?Set DEVKITPRO to the Switch toolchain}/portlibs/switch/lib"
for archive in libv8_monolith.a libskia.a libskcms.a; do
  if [[ ! -f "$SWITCH_LIBS/$archive" ]]; then
    echo "Missing required Switch library: $archive" >&2
    exit 1
  fi
done

WUFFS_SHA256=a3db4bd979663423de00309d1ba07d7fa8576845223d3e02764181bd6da23f90
wuffs_download="$stage/wuffs-v0.3.c"
if [[ -n "${NXRPG_WUFFS_SOURCE:-}" ]]; then
  cp "$NXRPG_WUFFS_SOURCE" "$wuffs_download"
else
  curl --fail --silent --show-error --location --retry 2 \
    https://raw.githubusercontent.com/google/wuffs/v0.3.4/release/c/wuffs-v0.3.c \
    --output "$wuffs_download"
fi
printf '%s  %s\n' "$WUFFS_SHA256" "$wuffs_download" | sha256sum --check --status
cp "$wuffs_download" "$NXJS_DIR/source/vendor/wuffs-v0.3.c"
cp "$ROOT_DIR/common/include/nxrpg/fps_overlay.hpp" "$NXJS_DIR/source/nxrpg_fps_overlay.hpp"
cp "$ROOT_DIR/common/include/nxrpg/glyph_"*.hpp "$NXJS_DIR/source/"
(
  cd "$NXJS_DIR"
  pnpm --filter @nx.js/runtime... install --frozen-lockfile
  pnpm --filter @nx.js/inspect run build
  pnpm --filter @nx.js/runtime run bundle
  make -j"$(nproc)"
)

cp -R "$MVZ_SOURCE/shim" "$MVZ_DIR/"
cp "$MVZ_SOURCE/"{package.json,pnpm-lock.yaml,tsconfig.json} "$MVZ_DIR/"
cp "$ROOT_DIR/assets/icon.jpg" "$MVZ_DIR/"
(
  cd "$MVZ_DIR"
  pnpm install --frozen-lockfile
  pnpm typecheck
  pnpm test
  pnpm build:romfs
  cp "$MVZ_SOURCE/LICENSE.wuffs" romfs/

  # Copy the packager out of node_modules before swapping the bundled base.
  tool_dir="$(cd node_modules/@nx.js/nro && pwd -P)"
  packager="$stage/packager"
  mkdir -p "$packager/dist"
  ln -s "$(dirname "$(dirname "$tool_dir")")" "$packager/node_modules"
  cp "$tool_dir/package.json" "$packager/"
  cp "$tool_dir/dist/main.js" "$packager/dist/"
  cp "$NXJS_DIR/nxjs.nro" "$packager/dist/"
  NXJS_FAT=1 node "$packager/dist/main.js" --fat
)

mkdir -p "$(dirname "$OUT_NRO")"
mv -f "$MVZ_DIR/nxjs-mvz.nro" "$OUT_NRO"
echo "Built: $OUT_NRO ($(stat -c%s "$OUT_NRO" 2>/dev/null || wc -c < "$OUT_NRO") bytes)"

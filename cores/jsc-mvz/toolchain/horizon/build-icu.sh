#!/usr/bin/env bash
set -euo pipefail
# Full ICU for JSCOnly, independent of the collation-only EasyRPG prefix.
: "${DEVKITPRO:?Set DEVKITPRO}"
: "${NXRPG_ICU_ROOT:?Choose a separate installation prefix}"
archive="$(realpath "${1:?Pass icu4c-78.3-sources.tgz}")"
[[ "$NXRPG_ICU_ROOT" = /* && ! -e "$NXRPG_ICU_ROOT" ]] || { echo 'Use an unused absolute ICU prefix.' >&2; exit 1; }
echo "3a2e7a47604ba702f345878308e6fefeca612ee895cf4a5f222e7955fabfe0c0  $archive" | sha256sum -c -
work="$(mktemp -d)"
trap 'rm -rf "$work"' EXIT
export PATH="$DEVKITPRO/devkitA64/bin:$DEVKITPRO/tools/bin:$PATH"
mkdir -p "$work/src" "$work/host" "$work/target"
cd "$work/src"
tar xf "$archive"
src="$work/src"/icu/source
cp "$src/config/mh-linux" "$src/config/mh-unknown"
args=(--enable-static --disable-shared --disable-tests --disable-samples --disable-dyload --disable-extras --disable-icuio --with-data-packaging=static --disable-layout --disable-layoutex --enable-strict=no)
cd "$work/host"
CFLAGS=-O0 CXXFLAGS=-O0 bash "$src/configure" "${args[@]}"
make -j"${CMAKE_BUILD_PARALLEL_LEVEL:-4}"
cd "$work/target"
arch='-march=armv8-a+crc+crypto -mtune=cortex-a57 -mtp=soft -fPIE'
flags="-O2 -g0 $arch -ffunction-sections -fdata-sections -D__SWITCH__ -isystem $DEVKITPRO/libnx/include"
CC=aarch64-none-elf-gcc CXX=aarch64-none-elf-g++ CFLAGS="$flags" CXXFLAGS="$flags" LDFLAGS="$arch -L$DEVKITPRO/libnx/lib" LIBS=-lnx bash "$src/configure" "${args[@]}" --prefix="$NXRPG_ICU_ROOT" --host=aarch64-none-elf --with-cross-build="$work/host" --disable-tools
make -j"${CMAKE_BUILD_PARALLEL_LEVEL:-4}"
make install
ls -lh "$NXRPG_ICU_ROOT"/lib/libicu*.a

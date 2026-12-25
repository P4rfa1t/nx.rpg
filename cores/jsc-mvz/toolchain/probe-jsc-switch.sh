#!/usr/bin/env bash
set -euo pipefail

# Stage 1 devkitA64 cross-compile probe for JavaScriptCore (JSC) on Nintendo Switch.
# Verifies:
#   1) devkitA64 compiler + libnx switch.specs + jit.h dual-mapping APIs
#   2) Full Switch ICU static libraries (libicui18n.a / libicuuc.a / libicudata.a)
#   3) Host code-generator tools required by WebKit/JSC (ruby, perl, python3, cmake, ninja, bison, gperf, flex)
#   4) Compiling & linking a real Switch ELF/NRO probe exercising libnx jitCreate + ICU + C++20 newlib threads

DEVKITPRO="${DEVKITPRO:-/opt/devkitpro}"
export PATH="${DEVKITPRO}/devkitA64/bin:${DEVKITPRO}/tools/bin:${PATH}"

echo "=== [1/4] Compiler & libnx ==="
aarch64-none-elf-g++ --version | head -n 1
test -f "${DEVKITPRO}/libnx/switch.specs"
test -f "${DEVKITPRO}/libnx/include/switch/kernel/jit.h"
echo "  [OK] switch.specs and libnx jit.h present"

echo "=== [2/4] Switch Portlibs (ICU, Mesa, deko3d, uam, FFmpeg, libwebp) ==="
for f in \
  "${DEVKITPRO}/portlibs/switch/include/unicode/uversion.h" \
  "${DEVKITPRO}/portlibs/switch/lib/libicuuc.a" \
  "${DEVKITPRO}/portlibs/switch/lib/libicui18n.a" \
  "${DEVKITPRO}/portlibs/switch/lib/libicudata.a" \
  "${DEVKITPRO}/portlibs/switch/lib/libwebp.a" \
  "${DEVKITPRO}/portlibs/switch/lib/libavcodec.a" \
  "${DEVKITPRO}/libnx/lib/libdeko3d.a"; do
  if [ -f "$f" ]; then
    echo "  [OK] $f"
  else
    echo "  [WARN] missing: $f"
  fi
done

echo "=== [3/4] Host Build Tools for WebKit/JSC ==="
missing_tools=()
for tool in cmake ninja python3 ruby perl bison gperf flex pkg-config; do
  if command -v "$tool" >/dev/null 2>&1; then
    printf "  [OK]   %-10s -> %s\n" "$tool" "$(command -v "$tool")"
  else
    printf "  [MISS] %-10s (install via apt-get before running JSC CMake)\n" "$tool"
    missing_tools+=("$tool")
  fi
done

echo "=== [4/4] Cross-Compile & Link Switch Probe (C++20 + libnx jitCreate + full ICU + jsc-mvz core) ==="
workdir="$(mktemp -d)"
trap 'rm -rf "$workdir"' EXIT

cat > "${workdir}/jsc_probe.cpp" <<'EOF'
#include <switch.h>
#include <unicode/uchar.h>
#include <unicode/ucol.h>
#include <unicode/uversion.h>

#include <cstdint>
#include <cstdio>

#include "jsc_mvz/gfx_backend.hpp"
#include "jsc_mvz/memory_pool.hpp"
#include "jsc_mvz/recoverable_save.hpp"

int main(int /*argc*/, char** /*argv*/) {
  // Verify libnx dual-mapped JIT code page API links cleanly for JSC Baseline/WASM.
  Jit jit{};
  Result rc = jitCreate(&jit, 0x10000);
  if (R_SUCCEEDED(rc)) {
    jitTransitionToWritable(&jit);
    auto* rw = static_cast<std::uint32_t*>(jitGetRwAddr(&jit));
    if (rw) rw[0] = 0xD65F03C0u;  // AArch64 RET
    jitTransitionToExecutable(&jit);
    jitClose(&jit);
  }

  // Verify full Switch ICU links cleanly (uc + i18n + data).
  UVersionInfo ver{};
  u_getVersion(ver);
  UErrorCode err = U_ZERO_ERROR;
  UCollator* coll = ucol_open("ja_JP", &err);
  if (coll) ucol_close(coll);

  // Verify Stage 1 jsc-mvz core pool & null gfx backend compile/link for aarch64-none-elf.
  nxrpg::jsc_mvz::IsolatedPixelPool pool(1024 * 1024);
  void* p = pool.allocate(4096, 64);
  pool.deallocate(p);

  std::printf("probe ok icu=%u.%u jit_rc=0x%x\n", ver[0], ver[1], rc);
  return 0;
}
EOF

REPO_ROOT="$(cd "$(dirname "$0")/../../.." && pwd)"
ARCH_FLAGS="-march=armv8-a+crc+crypto -mtune=cortex-a57 -mtp=soft -fPIE"
INC_FLAGS="-I${DEVKITPRO}/libnx/include -I${DEVKITPRO}/portlibs/switch/include -I${REPO_ROOT}/cores/jsc-mvz/include"

aarch64-none-elf-g++ -std=gnu++20 -O2 ${ARCH_FLAGS} -D__SWITCH__ -DNINTENDO_SWITCH ${INC_FLAGS} \
  "${workdir}/jsc_probe.cpp" \
  "${REPO_ROOT}/cores/jsc-mvz/src/memory_pool.cpp" \
  "${REPO_ROOT}/cores/jsc-mvz/src/gfx_null_backend.cpp" \
  "${REPO_ROOT}/cores/jsc-mvz/src/recoverable_save.cpp" \
  -specs="${DEVKITPRO}/libnx/switch.specs" \
  -L"${DEVKITPRO}/libnx/lib" -L"${DEVKITPRO}/portlibs/switch/lib" \
  -licui18n -licuuc -licudata -lnx -lm \
  -o "${workdir}/jsc_probe.elf"

elf2nro "${workdir}/jsc_probe.elf" "${workdir}/jsc_probe.nro"
ls -lh "${workdir}/jsc_probe.elf" "${workdir}/jsc_probe.nro"
echo "  [OK] Switch AArch64 probe ELF + NRO linked successfully (libnx jitCreate + full ICU + jsc-mvz core)"

if [ "${#missing_tools[@]}" -gt 0 ]; then
  echo "  [NOTE] Missing host tools for full WebKit/JSC source build: ${missing_tools[*]}"
fi

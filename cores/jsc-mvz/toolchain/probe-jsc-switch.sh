#!/usr/bin/env bash
set -euo pipefail

# Stage 1 devkitA64 cross-compile probe for JavaScriptCore (JSC) on Nintendo Switch.
# Verifies:
#   1) devkitA64 compiler + libnx switch.specs + jit.h dual-mapping APIs
#   2) Full Switch ICU static libraries (libicui18n.a / libicuuc.a / libicudata.a)
#   3) Host code-generator tools required by WebKit/JSC (ruby, perl, python3, cmake, ninja, bison, gperf, flex)
#   4) Compiling & linking a real Switch ELF/NRO probe exercising libnx jitCreate + ICU and verifying the JSC adapter separately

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

echo "=== [4/4] Cross-Compile & Link Switch Probe (C++20 + libnx jitCreate + ICU) ==="
workdir="$(mktemp -d)"
trap 'rm -rf "$workdir"' EXIT

cat > "${workdir}/jsc_probe.cpp" <<'EOF'
#include <switch.h>
#include <unicode/uchar.h>
#include <unicode/ucol.h>
#include <unicode/uversion.h>

#include <atomic>
#include <cstdint>
#include <cstdio>

int main(int /*argc*/, char** /*argv*/) {
  // Exercise all four 16-byte atomic entry points on the actual target.
  using Word = unsigned __int128;
  const Word value = (Word{1} << 100) | 17;
  std::atomic<Word> word{0};
  word.store(value);
  Word expected = 42;
  if (word.load() != value || word.compare_exchange_strong(expected, 7) || expected != value ||
      !word.compare_exchange_strong(expected, 7) || word.exchange(value) != 7 || word.load() != value) {
    std::puts("atomic16 failed");
    return 1;
  }

  // Verify libnx dual-mapped JIT code page API links cleanly for JSC Baseline/WASM.
  Jit jit{};
  Result rc = jitCreate(&jit, 0x10000);
  bool transitioned = false;
  if (R_SUCCEEDED(rc)) {
    rc = jitTransitionToWritable(&jit);
    auto* rw = static_cast<std::uint32_t*>(jitGetRwAddr(&jit));
    if (R_SUCCEEDED(rc) && rw) {
      rw[0] = 0xD65F03C0u;  // AArch64 RET
      rc = jitTransitionToExecutable(&jit);
      transitioned = R_SUCCEEDED(rc);
    }
    jitClose(&jit);
  }

  // Verify full Switch ICU links cleanly (uc + i18n + data).
  UVersionInfo ver{};
  u_getVersion(ver);
  UErrorCode err = U_ZERO_ERROR;
  UCollator* coll = ucol_open("ja_JP", &err);
  const bool collator_ok = coll && U_SUCCESS(err);
  if (coll) ucol_close(coll);

  std::printf("icu=%u.%u collator=%s jit_rc=0x%x\n", ver[0], ver[1], u_errorName(err), rc);
  return !transitioned || !collator_ok;
}
EOF

REPO_ROOT="$(cd "$(dirname "$0")/../../.." && pwd)"
ARCH_FLAGS="-march=armv8-a+crc+crypto -mtune=cortex-a57 -mtp=soft -fPIE"
INC_FLAGS="-I${DEVKITPRO}/libnx/include -I${DEVKITPRO}/portlibs/switch/include -I${REPO_ROOT}/cores/jsc-mvz/include"

aarch64-none-elf-gcc -O2 -fPIE -mno-outline-atomics -Werror \
  -c "$REPO_ROOT/cores/jsc-mvz/toolchain/switch_atomic16.c" -o "$workdir/atomic16.o"
aarch64-none-elf-g++ -std=gnu++20 -O2 ${ARCH_FLAGS} -D__SWITCH__ -DNINTENDO_SWITCH ${INC_FLAGS} \
  "${workdir}/jsc_probe.cpp" "$workdir/atomic16.o" \
  -specs="${DEVKITPRO}/libnx/switch.specs" \
  -L"${DEVKITPRO}/libnx/lib" -L"${DEVKITPRO}/portlibs/switch/lib" \
  -licui18n -licuuc -licudata -lnx -lm \
  -o "${workdir}/jsc_probe.elf"

elf2nro "${workdir}/jsc_probe.elf" "${workdir}/jsc_probe.nro"
ls -lh "${workdir}/jsc_probe.elf" "${workdir}/jsc_probe.nro"
echo "  [OK] Switch AArch64 probe ELF + NRO linked successfully (libnx jitCreate + ICU)"

# Compile only the adapter against upstream public C headers. Linking it requires
# the target JavaScriptCore library, which this platform probe does not build.
if [[ -n "${WEBKIT_SRC:-}" ]]; then
  mkdir -p "$workdir/include"
  ln -s "$(cd "$WEBKIT_SRC/Source/JavaScriptCore/API" && pwd)" "$workdir/include/JavaScriptCore"
  aarch64-none-elf-g++ -std=gnu++20 -O2 ${ARCH_FLAGS} -D__SWITCH__ -DNINTENDO_SWITCH ${INC_FLAGS} \
    -DNXRPG_HAS_JAVASCRIPTCORE=1 -I"$workdir/include" \
    -c "$REPO_ROOT/cores/jsc-mvz/src/js_jsc_engine.cpp" -o "$workdir/jsc_adapter.o"
  echo "  [OK] Switch JavaScriptCore adapter object compiled (no JSC link or execution)"
fi

aarch64-none-elf-g++ -std=gnu++20 -O2 ${ARCH_FLAGS} -D__SWITCH__ -DNINTENDO_SWITCH ${INC_FLAGS} \
  "$REPO_ROOT/cores/jsc-mvz/tests/horizon_thread_probe.cpp" \
  "$REPO_ROOT/cores/jsc-mvz/toolchain/horizon/HorizonThread.cpp" \
  -specs="$DEVKITPRO/libnx/switch.specs" -L"$DEVKITPRO/libnx/lib" -lnx -o "$workdir/horizon-thread.elf"
elf2nro "$workdir/horizon-thread.elf" "$workdir/horizon-thread.nro"
echo "  [OK] Horizon thread probe linked (hardware execution pending)"

if [[ -n "${NXRPG_PROBE_OUT:-}" ]]; then
  mkdir -p "$NXRPG_PROBE_OUT"
  cp "$workdir/"{jsc_probe,horizon-thread}.{elf,nro} "$NXRPG_PROBE_OUT/"
fi

if [ "${#missing_tools[@]}" -gt 0 ]; then
  echo "  [NOTE] Missing host tools for full WebKit/JSC source build: ${missing_tools[*]}"
fi

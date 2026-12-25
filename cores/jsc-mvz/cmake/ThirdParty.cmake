include(FetchContent)
if(POLICY CMP0135)
  cmake_policy(SET CMP0135 NEW)
endif()

# -----------------------------------------------------------------------------
# 1. TLSF (mattconte/tlsf @ 046e3031054492dde4d9ff4b2e2e4a2bc61afdc4, BSD-3-Clause)
# -----------------------------------------------------------------------------
FetchContent_Declare(nxrpg_tlsf
  URL https://github.com/mattconte/tlsf/archive/046e3031054492dde4d9ff4b2e2e4a2bc61afdc4.tar.gz
  URL_HASH SHA256=ea7938ce6c613ac5b45989a5070b81c7e33ab3e9a4eb9f3d13349ed503002d51
  SOURCE_SUBDIR nxrpg-unused
)
FetchContent_MakeAvailable(nxrpg_tlsf)

add_library(nxrpg_tlsf STATIC "${nxrpg_tlsf_SOURCE_DIR}/tlsf.c")
target_include_directories(nxrpg_tlsf SYSTEM PUBLIC "${nxrpg_tlsf_SOURCE_DIR}")
if(NOT MSVC)
  target_compile_options(nxrpg_tlsf PRIVATE -Wno-unused-parameter -ffunction-sections -fdata-sections)
endif()

# -----------------------------------------------------------------------------
# 2. rpmalloc (mjansson/rpmalloc @ 1.4.5, Public Domain / MIT)
# -----------------------------------------------------------------------------
FetchContent_Declare(nxrpg_rpmalloc
  URL https://github.com/mjansson/rpmalloc/archive/refs/tags/1.4.5.tar.gz
  URL_HASH SHA256=2513626697ef72a60957acc8caed17c39931a55c1a49202707de195742683d69
  SOURCE_SUBDIR nxrpg-unused
)
FetchContent_MakeAvailable(nxrpg_rpmalloc)

add_library(nxrpg_rpmalloc STATIC "${nxrpg_rpmalloc_SOURCE_DIR}/rpmalloc/rpmalloc.c")
target_include_directories(nxrpg_rpmalloc SYSTEM PUBLIC "${nxrpg_rpmalloc_SOURCE_DIR}/rpmalloc")
target_compile_definitions(nxrpg_rpmalloc PUBLIC
  ENABLE_STATISTICS=1
  ENABLE_OVERRIDE=0
  ENABLE_PRELOAD=0
)
if(NINTENDO_SWITCH)
  # Horizon newlib lacks <sys/mman.h>; GeneralHeap supplies custom memory_map/unmap callbacks.
  target_include_directories(nxrpg_rpmalloc PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src/switch_compat")
endif()
if(NOT MSVC)
  target_compile_options(nxrpg_rpmalloc PRIVATE -Wno-unused-function -Wno-unused-parameter -ffunction-sections -fdata-sections)
endif()

# -----------------------------------------------------------------------------
# 3. miniaudio (mackron/miniaudio @ 0.11.26, MIT-0 / Public Domain)
# -----------------------------------------------------------------------------
FetchContent_Declare(nxrpg_miniaudio
  URL https://github.com/mackron/miniaudio/archive/refs/tags/0.11.26.tar.gz
  URL_HASH SHA256=838ba55a21c9142adf7b76bdc4351e5cd8b7ae128f46b25ec25f94ae9969c600
  SOURCE_SUBDIR nxrpg-unused
)
FetchContent_MakeAvailable(nxrpg_miniaudio)

add_library(nxrpg_miniaudio_headers INTERFACE)
target_include_directories(nxrpg_miniaudio_headers SYSTEM INTERFACE "${nxrpg_miniaudio_SOURCE_DIR}")

# -----------------------------------------------------------------------------
# 4. Wuffs v0.4.0-alpha.13 (google/wuffs, Apache-2.0 / MIT) - PNG + JPEG + GIF
# -----------------------------------------------------------------------------
set(NXRPG_WUFFS_V04_URL "https://raw.githubusercontent.com/google/wuffs/v0.4.0-alpha.13/release/c/wuffs-v0.4.c")
set(NXRPG_WUFFS_V04_SHA256 "5b2475dcc2488cace29dc9e62d94b509c2176b8a5e0529387c8c4d369784ad6b")
set(NXRPG_WUFFS_V04_DIR "${CMAKE_CURRENT_BINARY_DIR}/_deps/nxrpg_wuffs_v04")
set(NXRPG_WUFFS_V04_FILE "${NXRPG_WUFFS_V04_DIR}/wuffs-v0.4.c")

if(DEFINED ENV{NXRPG_WUFFS_V04_SOURCE} AND EXISTS "$ENV{NXRPG_WUFFS_V04_SOURCE}")
  file(MAKE_DIRECTORY "${NXRPG_WUFFS_V04_DIR}")
  file(COPY_FILE "$ENV{NXRPG_WUFFS_V04_SOURCE}" "${NXRPG_WUFFS_V04_FILE}")
  file(SHA256 "${NXRPG_WUFFS_V04_FILE}" _wuffs_actual_sha)
  if(NOT _wuffs_actual_sha STREQUAL "${NXRPG_WUFFS_V04_SHA256}")
    message(FATAL_ERROR "NXRPG_WUFFS_V04_SOURCE SHA-256 mismatch: got ${_wuffs_actual_sha}")
  endif()
elseif(NOT EXISTS "${NXRPG_WUFFS_V04_FILE}")
  file(MAKE_DIRECTORY "${NXRPG_WUFFS_V04_DIR}")
  file(DOWNLOAD "${NXRPG_WUFFS_V04_URL}" "${NXRPG_WUFFS_V04_FILE}"
    EXPECTED_HASH "SHA256=${NXRPG_WUFFS_V04_SHA256}"
    TLS_VERIFY ON
    SHOW_PROGRESS
  )
endif()

add_library(nxrpg_wuffs STATIC "${CMAKE_CURRENT_SOURCE_DIR}/src/wuffs_impl.c")
target_include_directories(nxrpg_wuffs SYSTEM PUBLIC "${NXRPG_WUFFS_V04_DIR}")
if(NOT MSVC)
  target_compile_options(nxrpg_wuffs PRIVATE -O2 -Wno-unused-function -Wno-unused-parameter -ffunction-sections -fdata-sections)
endif()

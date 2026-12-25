cmake_minimum_required(VERSION 3.22)
project(nxrpg_jsc_mvz VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

find_package(Threads REQUIRED)

if(NOT TARGET nxrpg_common)
  add_subdirectory("${CMAKE_CURRENT_SOURCE_DIR}/../../common" "${CMAKE_CURRENT_BINARY_DIR}/common")
endif()

include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/ThirdParty.cmake")

add_library(nxrpg_jsc_mvz_core STATIC
  src/audio_engine.cpp
  src/canvas2d.cpp
  src/gfx_gles3_backend.cpp
  src/gfx_null_backend.cpp
  src/host_bridge.cpp
  src/js_stub_engine.cpp
  src/js_v8_engine.cpp
  src/memory_pool.cpp
  src/miniaudio_impl.c
  src/recoverable_save.cpp
  src/ring_queue.cpp
  src/v8_canvas_image.cpp
  src/v8_runtime_core.cpp
  src/v8_webgl2.cpp
  src/window_input_switch.cpp
  src/wuffs_image_decoder.cpp
)

target_include_directories(nxrpg_jsc_mvz_core PUBLIC
  "${CMAKE_CURRENT_SOURCE_DIR}/include"
)

target_link_libraries(nxrpg_jsc_mvz_core PUBLIC
  nxrpg_common
  Threads::Threads
  PRIVATE
  nxrpg_tlsf
  nxrpg_rpmalloc
  nxrpg_wuffs
  nxrpg_miniaudio_headers
)

target_compile_features(nxrpg_jsc_mvz_core PUBLIC cxx_std_20)
if(MSVC)
  target_compile_options(nxrpg_jsc_mvz_core PRIVATE /W4 /utf-8)
else()
  target_compile_options(nxrpg_jsc_mvz_core PRIVATE -Wall -Wextra -Wpedantic)
endif()

if(NINTENDO_SWITCH)
  add_library(nxrpg_switch_posix_compat STATIC src/switch_posix_compat.c)
  set(NXRPG_PORTLIBS "$ENV{DEVKITPRO}/portlibs/switch")
  target_compile_definitions(nxrpg_jsc_mvz_core PUBLIC
    NINTENDO_SWITCH
    EGL_NO_X11=1
    NXRPG_HAS_LIBWEBP=1
    NXRPG_HAS_FFMPEG=1
    NXRPG_HAS_FREETYPE_HARFBUZZ=1
  )
  target_include_directories(nxrpg_jsc_mvz_core SYSTEM PRIVATE
    "${NXRPG_PORTLIBS}/include"
    "${NXRPG_PORTLIBS}/include/freetype2"
    "${NXRPG_PORTLIBS}/include/harfbuzz"
  )
  target_link_directories(nxrpg_jsc_mvz_core PUBLIC
    "${NXRPG_PORTLIBS}/lib"
  )

  # Pure CPU Skia (no Ganesh/GL) when switch-skia is installed (e.g. nxrpg-nxjs-build image)
  if(EXISTS "${NXRPG_PORTLIBS}/lib/libskia.a" AND EXISTS "${NXRPG_PORTLIBS}/include/skia/include/core/SkSurface.h")
    message(STATUS "Enabling pure CPU Skia Canvas2D (${NXRPG_PORTLIBS}/lib/libskia.a)")
    target_compile_definitions(nxrpg_jsc_mvz_core PUBLIC NXRPG_HAS_SKIA=1)
    target_include_directories(nxrpg_jsc_mvz_core SYSTEM PRIVATE "${NXRPG_PORTLIBS}/include/skia")
    target_link_libraries(nxrpg_jsc_mvz_core PUBLIC skia)
  endif()

  # Optional Stage 1 transition switch-v8 (shares the same IJsEngine / ShimHostBridge contract)
  option(NXRPG_ENABLE_SWITCH_V8 "Enable Stage 1 transition switch-v8 JS engine when installed" ON)
  if(NXRPG_ENABLE_SWITCH_V8 AND EXISTS "${NXRPG_PORTLIBS}/lib/libv8_monolith.a" AND EXISTS "${NXRPG_PORTLIBS}/include/v8-isolate.h")
    message(STATUS "Enabling Stage 1 transition switch-v8 (${NXRPG_PORTLIBS}/lib/libv8_monolith.a)")
    target_compile_definitions(nxrpg_jsc_mvz_core PUBLIC NXRPG_HAS_SWITCH_V8=1 _DEFAULT_SOURCE)
    # Match switch-v8 ABI (-fno-rtti -fno-exceptions) without defining V8_COMPRESS_POINTERS.
    target_compile_options(nxrpg_jsc_mvz_core PRIVATE $<$<COMPILE_LANGUAGE:CXX>:-fno-rtti>)
    set_source_files_properties(
      src/js_v8_engine.cpp
      src/v8_runtime_core.cpp
      src/v8_canvas_image.cpp
      src/v8_webgl2.cpp
      PROPERTIES COMPILE_OPTIONS "-fno-exceptions"
    )
    target_link_libraries(nxrpg_jsc_mvz_core PUBLIC
      "-Wl,--start-group"
      v8_monolith
      absl
      chrome_zlib
      compression_utils_portable
      "-Wl,--end-group"
    )
  endif()

  target_link_libraries(nxrpg_jsc_mvz_core PUBLIC
    harfbuzz
    freetype
    png16
    EGL
    GLESv2
    glapi
    drm_nouveau
    webp
    avformat
    avcodec
    swresample
    avutil
    dav1d
    bz2
    z
    nx
    nxrpg_switch_posix_compat
    m
  )
else()
  find_package(PkgConfig QUIET)
  if(PkgConfig_FOUND)
    pkg_check_modules(HOST_WEBP QUIET libwebp)
    if(HOST_WEBP_FOUND)
      target_compile_definitions(nxrpg_jsc_mvz_core PRIVATE NXRPG_HAS_LIBWEBP=1)
      target_include_directories(nxrpg_jsc_mvz_core SYSTEM PRIVATE ${HOST_WEBP_INCLUDE_DIRS})
      target_link_libraries(nxrpg_jsc_mvz_core PRIVATE ${HOST_WEBP_LIBRARIES})
    endif()
    pkg_check_modules(HOST_FFMPEG QUIET libavformat libavcodec libswresample libavutil)
    if(HOST_FFMPEG_FOUND)
      target_compile_definitions(nxrpg_jsc_mvz_core PRIVATE NXRPG_HAS_FFMPEG=1)
      target_include_directories(nxrpg_jsc_mvz_core SYSTEM PRIVATE ${HOST_FFMPEG_INCLUDE_DIRS})
      target_link_libraries(nxrpg_jsc_mvz_core PRIVATE ${HOST_FFMPEG_LIBRARIES})
    endif()
    pkg_check_modules(HOST_FTHB QUIET freetype2 harfbuzz)
    if(HOST_FTHB_FOUND)
      target_compile_definitions(nxrpg_jsc_mvz_core PRIVATE NXRPG_HAS_FREETYPE_HARFBUZZ=1)
      target_include_directories(nxrpg_jsc_mvz_core SYSTEM PRIVATE ${HOST_FTHB_INCLUDE_DIRS})
      target_link_libraries(nxrpg_jsc_mvz_core PRIVATE ${HOST_FTHB_LIBRARIES})
    endif()
  endif()
endif()

option(NXRPG_BUILD_JSC_MVZ_EXECUTABLE "Build jsc-mvz entrypoint executable" OFF)
if(NXRPG_BUILD_JSC_MVZ_EXECUTABLE OR NINTENDO_SWITCH)
  add_executable(jsc-mvz src/main.cpp)
  target_link_libraries(jsc-mvz PRIVATE nxrpg_jsc_mvz_core nxrpg_common)
  target_compile_features(jsc-mvz PRIVATE cxx_std_20)

  if(NINTENDO_SWITCH)
    set_target_properties(jsc-mvz PROPERTIES OUTPUT_NAME "jsc-mvz" SUFFIX ".elf")
    find_program(NX_NACPTOOL_EXE nacptool HINTS "$ENV{DEVKITPRO}/tools/bin" REQUIRED)
    find_program(NX_ELF2NRO_EXE elf2nro HINTS "$ENV{DEVKITPRO}/tools/bin" REQUIRED)
    set(JSC_MVZ_ICON "${CMAKE_CURRENT_SOURCE_DIR}/../../assets/icon.jpg")
    set(JSC_MVZ_NACP "${CMAKE_CURRENT_BINARY_DIR}/jsc-mvz.nacp")
    set(JSC_MVZ_NRO "${CMAKE_CURRENT_BINARY_DIR}/jsc-mvz.nro")

    # Never set userAccountSaveDataSize: isolated saves live under sdmc:/switch/nx.rpg/saves/<id>/
    add_custom_command(
      OUTPUT "${JSC_MVZ_NACP}"
      COMMAND "${NX_NACPTOOL_EXE}" --create "nx.rpg jsc-mvz" "nx.rpg contributors" "${PROJECT_VERSION}" "${JSC_MVZ_NACP}"
      COMMENT "Generating jsc-mvz NACP"
      VERBATIM
    )
    set(NXRPG_JSC_MVZ_ROMFS_DIR "" CACHE PATH "Optional RomFS directory containing bundled shim main.js")
    set(JSC_MVZ_ELF2NRO_ARGS "--icon=${JSC_MVZ_ICON}" "--nacp=${JSC_MVZ_NACP}")
    set(JSC_MVZ_NRO_DEPENDS jsc-mvz "${JSC_MVZ_NACP}" "${JSC_MVZ_ICON}")
    if(NXRPG_JSC_MVZ_ROMFS_DIR AND EXISTS "${NXRPG_JSC_MVZ_ROMFS_DIR}")
      message(STATUS "Packaging jsc-mvz.nro with RomFS: ${NXRPG_JSC_MVZ_ROMFS_DIR}")
      list(APPEND JSC_MVZ_ELF2NRO_ARGS "--romfsdir=${NXRPG_JSC_MVZ_ROMFS_DIR}")
      if(EXISTS "${NXRPG_JSC_MVZ_ROMFS_DIR}/main.js")
        list(APPEND JSC_MVZ_NRO_DEPENDS "${NXRPG_JSC_MVZ_ROMFS_DIR}/main.js")
      endif()
    endif()
    add_custom_command(
      OUTPUT "${JSC_MVZ_NRO}"
      COMMAND "${NX_ELF2NRO_EXE}" "$<TARGET_FILE:jsc-mvz>" "${JSC_MVZ_NRO}"
              ${JSC_MVZ_ELF2NRO_ARGS}
      DEPENDS ${JSC_MVZ_NRO_DEPENDS}
      COMMENT "Packaging Switch NRO: jsc-mvz.nro"
      VERBATIM
    )
    add_custom_target(jsc-mvz-nro ALL DEPENDS "${JSC_MVZ_NRO}")
  endif()
endif()

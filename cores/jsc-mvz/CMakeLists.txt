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
  src/audio_stream.cpp
  src/canvas2d.cpp
  src/gfx_gles3_backend.cpp
  src/gfx_null_backend.cpp
  src/host_bridge.cpp
  src/js_jsc_engine.cpp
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

# Opt-in real-engine tests. The Switch game loop still uses its V8 WebGL bindings.
option(NXRPG_TEST_HOST_JSC "Exercise the host bridge with JavaScriptCoreGTK" OFF)
if(NXRPG_TEST_HOST_JSC)
  if(CMAKE_CROSSCOMPILING)
    message(FATAL_ERROR "NXRPG_TEST_HOST_JSC requires native host libraries")
  endif()
  find_package(PkgConfig REQUIRED)
  pkg_search_module(HOST_JSC REQUIRED IMPORTED_TARGET javascriptcoregtk-4.1 javascriptcoregtk-4.0)
  target_link_libraries(nxrpg_jsc_mvz_core PRIVATE PkgConfig::HOST_JSC)
  target_compile_definitions(nxrpg_jsc_mvz_core PUBLIC NXRPG_HAS_JAVASCRIPTCORE=1)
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

# Independent Canvas bring-up. Do not replace the Stage 1 game entry point.
option(NXRPG_JSC_CANVAS "Build the JSC Canvas2D bindings with CPU Skia" OFF)
if(NXRPG_JSC_CANVAS)
  target_sources(nxrpg_jsc_mvz_core PRIVATE src/jsc_canvas.cpp)
  target_compile_definitions(nxrpg_jsc_mvz_core PUBLIC NXRPG_JSC_CANVAS=1)
  if(NINTENDO_SWITCH)
    set(JSC_BUILD "$ENV{NXRPG_JSC_BUILD_DIR}")
    set(JSC_ICU "$ENV{NXRPG_ICU_ROOT}/lib")
    if(NOT EXISTS "${JSC_BUILD}/lib/libJavaScriptCore.a" OR NOT EXISTS "${JSC_ICU}/libicudata.a" OR NOT EXISTS "${NXRPG_PORTLIBS}/lib/libskia.a")
      message(FATAL_ERROR "Build the independent JSC probe and full ICU first, and install switch-skia")
    endif()
    target_include_directories(nxrpg_jsc_mvz_core PRIVATE "${JSC_BUILD}/api")
    target_compile_definitions(nxrpg_jsc_mvz_core PUBLIC NXRPG_HAS_JAVASCRIPTCORE=1)
    target_link_libraries(nxrpg_jsc_mvz_core PUBLIC "-Wl,--start-group"
      "${JSC_BUILD}/lib/libJavaScriptCore.a" "${JSC_BUILD}/lib/libWTF.a"
      "${JSC_ICU}/libicui18n.a" "${JSC_ICU}/libicuuc.a" "${JSC_ICU}/libicudata.a"
      "${JSC_BUILD}/switch-runtime/libatomic.a" nx m "-Wl,--end-group")
    add_executable(horizon-canvas tests/horizon_canvas_probe.cpp)
    target_link_libraries(horizon-canvas PRIVATE nxrpg_jsc_mvz_core)
    set_target_properties(horizon-canvas PROPERTIES SUFFIX ".elf")
    find_program(CANVAS_ELF2NRO elf2nro HINTS "$ENV{DEVKITPRO}/tools/bin" REQUIRED)
    add_custom_command(TARGET horizon-canvas POST_BUILD COMMAND "${CANVAS_ELF2NRO}"
      "$<TARGET_FILE:horizon-canvas>" "${CMAKE_CURRENT_BINARY_DIR}/horizon-canvas.nro" VERBATIM)
    add_executable(jsc-bench EXCLUDE_FROM_ALL tests/horizon_jsc_bench.cpp)
    target_link_libraries(jsc-bench PRIVATE nxrpg_jsc_mvz_core)
    set_target_properties(jsc-bench PROPERTIES SUFFIX ".elf")
    # Keep the same benchmark image, with a standard asset section for loaders
    # that read beyond the last mapped segment. Preserve the original probe.
    find_program(BENCH_NACPTOOL nacptool HINTS "$ENV{DEVKITPRO}/tools/bin" REQUIRED)
    set(BENCH_ICON "${CMAKE_CURRENT_SOURCE_DIR}/../../assets/icon.jpg")
    option(NXRPG_DEKO3D_BUILD_PROBE "Build standalone deko3d texture probe" OFF)
    if(NXRPG_DEKO3D_BUILD_PROBE)
      include(cmake/deko3d_backend.cmake)
      set_target_properties(nxrpg_deko3d_probe PROPERTIES OUTPUT_NAME jsc-deko SUFFIX ".elf")
      set(DEKO_FS "${CMAKE_CURRENT_BINARY_DIR}/deko-romfs")
      add_custom_command(OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/jsc-deko.nro"
        COMMAND "${CMAKE_COMMAND}" -E make_directory "${DEKO_FS}/shaders"
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different ${_nxrpg_deko_outputs} "${DEKO_FS}/shaders/"
        COMMAND "${BENCH_NACPTOOL}" --create "deko3d texture test" "nx.rpg contributors" "0.1.0" jsc-deko.nacp
        COMMAND "${CANVAS_ELF2NRO}" "$<TARGET_FILE:nxrpg_deko3d_probe>" jsc-deko.nro
          "--icon=${BENCH_ICON}" --nacp=jsc-deko.nacp "--romfsdir=${DEKO_FS}"
        DEPENDS nxrpg_deko3d_probe ${_nxrpg_deko_outputs} "${BENCH_ICON}" VERBATIM)
      add_custom_target(jsc-deko DEPENDS "${CMAKE_CURRENT_BINARY_DIR}/jsc-deko.nro")
    endif()
    set(BENCH_NACP "${CMAKE_CURRENT_BINARY_DIR}/jsc-bench-r2.nacp")
    set(BENCH_NRO "${CMAKE_CURRENT_BINARY_DIR}/jsc-bench-r2.nro")
    add_custom_command(OUTPUT "${BENCH_NRO}" BYPRODUCTS "${BENCH_NACP}"
      COMMAND "${BENCH_NACPTOOL}" --create "JSC Bench R2" "nx.rpg contributors" "0.1.1" "${BENCH_NACP}"
      COMMAND "${CANVAS_ELF2NRO}" "$<TARGET_FILE:jsc-bench>" "${BENCH_NRO}"
        "--icon=${BENCH_ICON}" "--nacp=${BENCH_NACP}"
      DEPENDS jsc-bench "${BENCH_ICON}" VERBATIM)
    add_custom_target(jsc-bench-r2 DEPENDS "${BENCH_NRO}")
    if(EXISTS "${NXRPG_PORTLIBS}/lib/libm3.a" AND EXISTS "${NXRPG_PORTLIBS}/include/wasm3.h")
      option(NXRPG_JSC_WASM3 "Enable interpreter-only WASM in JSC sessions" ON)
      if(NXRPG_JSC_WASM3)
        target_sources(nxrpg_jsc_mvz_core PRIVATE src/jsc_wasm3.cpp)
        target_compile_definitions(nxrpg_jsc_mvz_core PUBLIC NXRPG_JSC_WASM3=1)
        target_link_libraries(nxrpg_jsc_mvz_core PRIVATE "${NXRPG_PORTLIBS}/lib/libm3.a")
      endif()
      add_executable(jsc-wasm EXCLUDE_FROM_ALL tests/horizon_wasm_probe.cpp)
      target_include_directories(jsc-wasm PRIVATE "${NXRPG_PORTLIBS}/include")
      target_link_libraries(jsc-wasm PRIVATE nxrpg_jsc_mvz_core "${NXRPG_PORTLIBS}/lib/libm3.a")
      set_target_properties(jsc-wasm PROPERTIES SUFFIX ".elf")
      add_custom_command(TARGET jsc-wasm POST_BUILD
        COMMAND "${BENCH_NACPTOOL}" --create "JSC wasm3 probe" "nx.rpg contributors" "0.1.0" jsc-wasm.nacp
        COMMAND "${CANVAS_ELF2NRO}" "$<TARGET_FILE:jsc-wasm>" jsc-wasm.nro
          "--icon=${BENCH_ICON}" --nacp=jsc-wasm.nacp VERBATIM)
    endif()
    add_executable(jsc-gc EXCLUDE_FROM_ALL tests/horizon_jsc_gc.cpp)
    target_link_libraries(jsc-gc PRIVATE nxrpg_jsc_mvz_core)
    set_target_properties(jsc-gc PROPERTIES SUFFIX ".elf")
    add_custom_command(TARGET jsc-gc POST_BUILD
      COMMAND "${BENCH_NACPTOOL}" --create "JSC GC 30min" "nx.rpg contributors" "0.1.0" jsc-gc.nacp
      COMMAND "${CANVAS_ELF2NRO}" "$<TARGET_FILE:jsc-gc>" jsc-gc.nro
        "--icon=${BENCH_ICON}" --nacp=jsc-gc.nacp VERBATIM)
  else()
    if(NOT NXRPG_TEST_HOST_JSC OR NOT HOST_FTHB_FOUND)
      message(FATAL_ERROR "Host Canvas tests require NXRPG_TEST_HOST_JSC, FreeType and HarfBuzz")
    endif()
    target_compile_definitions(nxrpg_jsc_mvz_core PUBLIC NXRPG_JSC_TEST_GC=1)
    set(NXRPG_HOST_SKIA_ROOT "" CACHE PATH "CPU Skia prefix containing include/core and lib/libskia.a")
    find_package(PNG REQUIRED)
    find_package(JPEG REQUIRED)
    target_include_directories(nxrpg_jsc_mvz_core SYSTEM PRIVATE "${NXRPG_HOST_SKIA_ROOT}")
    target_compile_definitions(nxrpg_jsc_mvz_core PRIVATE NXRPG_HAS_SKIA=1)
    target_link_libraries(nxrpg_jsc_mvz_core PRIVATE "${NXRPG_HOST_SKIA_ROOT}/lib/libskia.a"
      "${NXRPG_HOST_SKIA_ROOT}/lib/libskcms.a" PNG::PNG JPEG::JPEG ${HOST_FTHB_LIBRARIES})
  endif()
endif()

option(NXRPG_JSC_WEBGL "Enable the JSC GLES3 bindings" OFF)
if(NXRPG_JSC_WEBGL)
  if(NOT NXRPG_JSC_CANVAS)
    message(FATAL_ERROR "NXRPG_JSC_WEBGL requires NXRPG_JSC_CANVAS")
  endif()
  target_sources(nxrpg_jsc_mvz_core PRIVATE src/jsc_webgl.cpp src/jsc_game_runtime.cpp)
  target_compile_definitions(nxrpg_jsc_mvz_core PRIVATE NXRPG_JSC_WEBGL=1)
  if(NINTENDO_SWITCH)
    set(NXRPG_JSC_GAME_ROMFS "" CACHE PATH "Private probe directory with main.js and content-root.txt only")
    if(NXRPG_JSC_GAME_ROMFS)
      set(GAME_PROBE_FS "${CMAKE_CURRENT_BINARY_DIR}/game-probe-romfs")
      file(MAKE_DIRECTORY "${GAME_PROBE_FS}")
      foreach(asset main.js content-root.txt)
        configure_file("${NXRPG_JSC_GAME_ROMFS}/${asset}" "${GAME_PROBE_FS}/${asset}" COPYONLY)
      endforeach()
      add_executable(jsc-game EXCLUDE_FROM_ALL tests/jsc_game_probe.cpp)
      target_include_directories(jsc-game PRIVATE "${NXRPG_PORTLIBS}/include" "${JSC_BUILD}/api" "${NXRPG_PORTLIBS}/include/skia")
      target_link_libraries(jsc-game PRIVATE nxrpg_jsc_mvz_core)
      set_target_properties(jsc-game PROPERTIES SUFFIX ".elf" LINK_DEPENDS "${GAME_PROBE_FS}/main.js;${GAME_PROBE_FS}/content-root.txt")
      add_custom_command(TARGET jsc-game POST_BUILD
        COMMAND "${BENCH_NACPTOOL}" --create "JSC Save Test - Temporary Saves" "nx.rpg contributors" "0.1.3" jsc-game.nacp
        COMMAND "${CANVAS_ELF2NRO}" "$<TARGET_FILE:jsc-game>" jsc-game.nro
          "--icon=${BENCH_ICON}" --nacp=jsc-game.nacp "--romfsdir=${GAME_PROBE_FS}" VERBATIM)
    endif()
    add_executable(jsc-gl EXCLUDE_FROM_ALL tests/test_jsc_webgl.cpp)
    target_link_libraries(jsc-gl PRIVATE nxrpg_jsc_mvz_core)
    set_target_properties(jsc-gl PROPERTIES SUFFIX ".elf")
    add_custom_command(TARGET jsc-gl POST_BUILD
      COMMAND "${BENCH_NACPTOOL}" --create "JSC WebGL2" "nx.rpg contributors" "0.1.0" jsc-gl.nacp
      COMMAND "${CANVAS_ELF2NRO}" "$<TARGET_FILE:jsc-gl>" jsc-gl.nro
        "--icon=${BENCH_ICON}" --nacp=jsc-gl.nacp VERBATIM)
  else()
    pkg_check_modules(HOST_GLES REQUIRED IMPORTED_TARGET egl glesv2)
    target_link_libraries(nxrpg_jsc_mvz_core PUBLIC PkgConfig::HOST_GLES)
  endif()
endif()

option(NXRPG_JSC_LAUNCH "Use JSC in the launcher-facing jsc-mvz executable" OFF)
if(NXRPG_JSC_LAUNCH AND (NOT NXRPG_JSC_WEBGL OR NXRPG_ENABLE_SWITCH_V8))
  message(FATAL_ERROR "JSC launch requires JSC WebGL and a separate build with Switch V8 disabled")
endif()
option(NXRPG_BUILD_JSC_MVZ_EXECUTABLE "Build jsc-mvz entrypoint executable" OFF)
if(NXRPG_BUILD_JSC_MVZ_EXECUTABLE OR NINTENDO_SWITCH)
  add_executable(jsc-mvz src/main.cpp)
  if(NXRPG_JSC_LAUNCH)
    target_compile_definitions(jsc-mvz PRIVATE NXRPG_JSC_LAUNCH=1)
  endif()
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
    if(NXRPG_JSC_LAUNCH)
      if(NOT EXISTS "${NXRPG_JSC_MVZ_ROMFS_DIR}/main.js")
        message(FATAL_ERROR "JSC launch requires bundled main.js")
      endif()
      # Whitelist the shim; never package a private probe's content-root.txt.
      configure_file("${NXRPG_JSC_MVZ_ROMFS_DIR}/main.js" "${CMAKE_CURRENT_BINARY_DIR}/launch-romfs/main.js" COPYONLY)
      set(NXRPG_JSC_MVZ_ROMFS_DIR "${CMAKE_CURRENT_BINARY_DIR}/launch-romfs")
    endif()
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

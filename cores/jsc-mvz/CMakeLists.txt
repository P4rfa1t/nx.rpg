cmake_minimum_required(VERSION 3.22)
project(nxrpg_jsc_mvz VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

find_package(Threads REQUIRED)

if(NOT TARGET nxrpg_common)
  add_subdirectory("${CMAKE_CURRENT_SOURCE_DIR}/../../common" "${CMAKE_CURRENT_BINARY_DIR}/common")
endif()

add_library(nxrpg_jsc_mvz_core STATIC
  src/gfx_null_backend.cpp
  src/js_stub_engine.cpp
  src/memory_pool.cpp
  src/recoverable_save.cpp
  src/ring_queue.cpp
)

target_include_directories(nxrpg_jsc_mvz_core PUBLIC
  "${CMAKE_CURRENT_SOURCE_DIR}/include"
)

target_link_libraries(nxrpg_jsc_mvz_core PUBLIC
  nxrpg_common
  Threads::Threads
)

target_compile_features(nxrpg_jsc_mvz_core PUBLIC cxx_std_20)
if(MSVC)
  target_compile_options(nxrpg_jsc_mvz_core PRIVATE /W4 /utf-8)
else()
  target_compile_options(nxrpg_jsc_mvz_core PRIVATE -Wall -Wextra -Wpedantic)
endif()

option(NXRPG_BUILD_JSC_MVZ_EXECUTABLE "Build jsc-mvz entrypoint executable" OFF)
if(NXRPG_BUILD_JSC_MVZ_EXECUTABLE)
  add_executable(jsc-mvz src/main.cpp)
  target_link_libraries(jsc-mvz PRIVATE nxrpg_jsc_mvz_core nxrpg_common)
  target_compile_features(jsc-mvz PRIVATE cxx_std_20)
endif()

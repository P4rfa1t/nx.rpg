cmake_minimum_required(VERSION 3.22)

option(PLATFORM_SWITCH "Build the Nintendo Switch launcher" OFF)
option(NXRPG_DESKTOP_PREVIEW "Build the legacy Borealis desktop preview" OFF)
set(NXRPG_BOREALIS_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../third_party/borealis" CACHE PATH "Path to desktop Borealis checkout")

if(PLATFORM_SWITCH AND NOT CMAKE_TOOLCHAIN_FILE)
  set(CMAKE_TOOLCHAIN_FILE "$ENV{DEVKITPRO}/cmake/Switch.cmake" CACHE FILEPATH "Switch toolchain")
elseif(NOT PLATFORM_SWITCH AND (NXRPG_DESKTOP_PREVIEW OR PLATFORM_DESKTOP))
  if(NOT EXISTS "${NXRPG_BOREALIS_DIR}/library/CMakeLists.txt")
    message(FATAL_ERROR "The desktop preview needs Borealis at NXRPG_BOREALIS_DIR")
  endif()
  set(BOREALIS_LIBRARY "${NXRPG_BOREALIS_DIR}/library")
  include("${BOREALIS_LIBRARY}/cmake/commonOption.cmake")
  option(USE_SHARED_LIB "Whether to use shared libs provided by system" OFF)
  cmake_dependent_option(USE_SYSTEM_FMT "" OFF "NOT USE_SHARED_LIB" ON)
  cmake_dependent_option(USE_SYSTEM_TINYXML2 "" OFF "NOT USE_SHARED_LIB" ON)
  cmake_dependent_option(USE_SYSTEM_TWEENY "" OFF "NOT USE_SHARED_LIB" ON)
  set(PLATFORM_DESKTOP ON CACHE BOOL "" FORCE)
  include("${BOREALIS_LIBRARY}/cmake/toolchain.cmake")
endif()

project(nxrpg_launcher VERSION 0.2.2 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

if(NOT TARGET nxrpg_common)
  add_subdirectory("${CMAKE_CURRENT_SOURCE_DIR}/../common" "${CMAKE_CURRENT_BINARY_DIR}/common")
endif()

find_package(Threads REQUIRED)
if(NINTENDO_SWITCH)
  set(NXRPG_ZIP_PREFIX "$ENV{DEVKITPRO}/portlibs/switch")
  find_path(NXRPG_MINIZIP_INCLUDE minizip/unzip.h PATHS "${NXRPG_ZIP_PREFIX}/include" NO_DEFAULT_PATH NO_CMAKE_FIND_ROOT_PATH REQUIRED)
  find_library(NXRPG_MINIZIP_LIBRARY minizip PATHS "${NXRPG_ZIP_PREFIX}/lib" NO_DEFAULT_PATH NO_CMAKE_FIND_ROOT_PATH REQUIRED)
  find_library(NXRPG_ZLIB_LIBRARY z PATHS "${NXRPG_ZIP_PREFIX}/lib" NO_DEFAULT_PATH NO_CMAKE_FIND_ROOT_PATH REQUIRED)
else()
  find_path(NXRPG_MINIZIP_INCLUDE minizip/unzip.h REQUIRED)
  find_library(NXRPG_MINIZIP_LIBRARY minizip REQUIRED)
  find_package(ZLIB REQUIRED)
  set(NXRPG_ZLIB_LIBRARY ZLIB::ZLIB)
endif()

add_subdirectory(archive)

add_library(nxrpg_launcher_core STATIC
  $<$<NOT:$<PLATFORM_ID:Windows>>:src/sd_io.c>
  src/boot_context.cpp
  src/services/config_service.cpp
  src/services/i18n_service.cpp
  src/services/library_service.cpp
  src/services/zip_install_service.cpp
  src/services/storage_probe.cpp
  src/services/rgss_dependencies.cpp
  src/services/compatibility.cpp
  src/services/compatibility_cache.cpp
  src/services/core_dispatcher.cpp
  src/services/environment_doctor.cpp
  src/services/transfer_service.cpp
)
target_include_directories(nxrpg_launcher_core PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_include_directories(nxrpg_launcher_core PRIVATE "${NXRPG_MINIZIP_INCLUDE}")
target_link_libraries(nxrpg_launcher_core PUBLIC nxrpg_common
  PRIVATE "${NXRPG_MINIZIP_LIBRARY}" archive_static "${NXRPG_ZLIB_LIBRARY}" Threads::Threads)
target_compile_features(nxrpg_launcher_core PUBLIC cxx_std_20)
if(MSVC)
  target_compile_options(nxrpg_launcher_core PRIVATE /W4 /utf-8)
else()
  target_compile_options(nxrpg_launcher_core PRIVATE -Wall -Wextra -Wpedantic)
endif()

if(NINTENDO_SWITCH OR NXRPG_TEST_LVGL_HOME)
  add_subdirectory(lvgl)
  add_library(nxrpg_launcher_ui STATIC
    src/views/full_memory_guide.cpp
    src/views/lvgl_home.cpp
    src/views/lvgl_import.cpp
    src/views/lvgl_settings.cpp
  )
  target_link_libraries(nxrpg_launcher_ui PUBLIC nxrpg_launcher_core nxrpg_lvgl)
  if(MSVC)
    target_compile_options(nxrpg_launcher_ui PRIVATE /W4 /utf-8)
  else()
    target_compile_options(nxrpg_launcher_ui PRIVATE -Wall -Wextra -Wpedantic)
  endif()
endif()

if(NINTENDO_SWITCH)
  target_compile_definitions(nxrpg_launcher_core PUBLIC NINTENDO_SWITCH)
  add_executable(nxrpg_launcher
    src/main.cpp
    src/app.cpp
    src/views/switch_frontend.cpp
    src/transfer/ftpd.c
    src/transfer/mtp_core.c
    src/transfer/mtp_usb.c
  )
  target_compile_definitions(nxrpg_launcher PRIVATE NXRPG_HAS_LVGL_HOME=1)
  target_link_libraries(nxrpg_launcher PRIVATE nxrpg_launcher_ui)
  set_target_properties(nxrpg_launcher PROPERTIES OUTPUT_NAME "nx.rpg" SUFFIX ".elf")

  if(NOT NX_NACPTOOL_EXE OR NOT NX_ELF2NRO_EXE OR NOT NX_ELF2NSO_EXE OR NOT NX_NPDMTOOL_EXE)
    message(FATAL_ERROR "Switch packaging requires nacptool, elf2nro, elf2nso and npdmtool from devkitPro")
  endif()
  enable_language(ASM)
  find_package(Python3 3.10 REQUIRED COMPONENTS Interpreter)
  set(SHORTCUT_SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/src/forwarder")
  set(SHORTCUT_BUILD "${CMAKE_CURRENT_BINARY_DIR}/home_shortcut")
  set(SHORTCUT_NPDM "${SHORTCUT_SOURCE}/loader/npdm.json")
  set(LAUNCHER_ICON "${CMAKE_CURRENT_SOURCE_DIR}/../assets/icon.jpg")
  set(SHORTCUT_LICENSES "${SHORTCUT_SOURCE}/LICENSE.rpynx" "${SHORTCUT_SOURCE}/LICENSE.nx-hbloader")
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${SHORTCUT_NPDM}")
  file(READ "${SHORTCUT_NPDM}" SHORTCUT_CONFIG)
  string(JSON SHORTCUT_TITLE_ID GET "${SHORTCUT_CONFIG}" title_id)
  add_executable(nxrpg_shortcut_loader
    "${SHORTCUT_SOURCE}/loader/main.c" "${SHORTCUT_SOURCE}/loader/trampoline.S")
  set_target_properties(nxrpg_shortcut_loader PROPERTIES SUFFIX ".elf")
  target_include_directories(nxrpg_shortcut_loader PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/include")
  target_compile_definitions(nxrpg_shortcut_loader PRIVATE VERSION="${PROJECT_VERSION}")
  target_link_options(nxrpg_shortcut_loader PRIVATE "LINKER:--wrap=exit")
  add_custom_command(OUTPUT "${SHORTCUT_BUILD}/shortcut_assets.h"
    BYPRODUCTS "${SHORTCUT_BUILD}/main" "${SHORTCUT_BUILD}/main.npdm"
    COMMAND "${CMAKE_COMMAND}" -E make_directory "${SHORTCUT_BUILD}"
    COMMAND "${NX_ELF2NSO_EXE}" "$<TARGET_FILE:nxrpg_shortcut_loader>" "${SHORTCUT_BUILD}/main"
    COMMAND "${NX_NPDMTOOL_EXE}" "${SHORTCUT_NPDM}" "${SHORTCUT_BUILD}/main.npdm"
    COMMAND "${Python3_EXECUTABLE}" -I "${SHORTCUT_SOURCE}/embed.py" "${SHORTCUT_BUILD}/shortcut_assets.h"
            "${SHORTCUT_BUILD}/main" "${SHORTCUT_BUILD}/main.npdm" "${LAUNCHER_ICON}" ${SHORTCUT_LICENSES}
    DEPENDS nxrpg_shortcut_loader "${SHORTCUT_NPDM}" "${SHORTCUT_SOURCE}/embed.py" "${LAUNCHER_ICON}" ${SHORTCUT_LICENSES}
    VERBATIM)
  target_sources(nxrpg_launcher PRIVATE
    "${SHORTCUT_SOURCE}/install.c" "${SHORTCUT_SOURCE}/package.c" "${SHORTCUT_BUILD}/shortcut_assets.h")
  target_include_directories(nxrpg_launcher PRIVATE "${SHORTCUT_BUILD}")
  target_compile_definitions(nxrpg_launcher PRIVATE
    NXRPG_SHORTCUT_TITLE_ID=${SHORTCUT_TITLE_ID}ULL NXRPG_BUILD_VERSION="${PROJECT_VERSION}")

  set(ROMFS_STAGE "${CMAKE_CURRENT_BINARY_DIR}/launcher_romfs")
  add_custom_target(nx.rpg.nro ALL DEPENDS nxrpg_launcher
    BYPRODUCTS "${CMAKE_CURRENT_BINARY_DIR}/nx.rpg.nacp"
    COMMAND "${NX_NACPTOOL_EXE}" --create "nx.rpg" "nx.rpg contributors" "${PROJECT_VERSION}"
            "${CMAKE_CURRENT_BINARY_DIR}/nx.rpg.nacp" --titleid=016e787270670000
    COMMAND "${CMAKE_COMMAND}" -E copy_directory "${CMAKE_CURRENT_SOURCE_DIR}/resources/i18n" "${ROMFS_STAGE}/nxrpg_i18n"
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${CMAKE_CURRENT_SOURCE_DIR}/src/transfer/LICENSE.rpynx" "${ROMFS_STAGE}/LICENSE.rpynx"
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${SHORTCUT_SOURCE}/LICENSE.rpynx" "${ROMFS_STAGE}/LICENSE.forwarder-rpynx"
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${SHORTCUT_SOURCE}/LICENSE.nx-hbloader" "${ROMFS_STAGE}/LICENSE.nx-hbloader"
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${NXRPG_LVGL_LICENSE}" "${ROMFS_STAGE}/LICENSE.lvgl"
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${NXRPG_ARCHIVE_LICENSE}" "${ROMFS_STAGE}/LICENSE.libarchive"
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${NXRPG_ZIP_PREFIX}/licenses/switch-bzip2/LICENSE" "${ROMFS_STAGE}/LICENSE.bzip2"
    COMMAND "${NX_ELF2NRO_EXE}" "$<TARGET_FILE:nxrpg_launcher>" "${CMAKE_CURRENT_BINARY_DIR}/nx.rpg.nro"
            "--icon=${CMAKE_CURRENT_SOURCE_DIR}/../assets/icon.jpg"
            "--nacp=${CMAKE_CURRENT_BINARY_DIR}/nx.rpg.nacp"
            "--romfsdir=${ROMFS_STAGE}"
    VERBATIM
  )
elseif(PLATFORM_DESKTOP)
  set(BRLS_RESOURCES_DIR "${NXRPG_BOREALIS_DIR}")
  add_subdirectory("${NXRPG_BOREALIS_DIR}/library" "${CMAKE_CURRENT_BINARY_DIR}/borealis")
  add_executable(nxrpg_launcher src/main.cpp src/app.cpp
    src/views/root_frame.cpp src/views/game_grid_tab.cpp src/views/game_detail_activity.cpp
    src/views/diagnostics_tab.cpp src/views/transfer_tab.cpp)
  target_compile_definitions(nxrpg_launcher PRIVATE
    NXRPG_HAS_BOREALIS=1
    NXRPG_RESOURCES_DIR="${CMAKE_CURRENT_SOURCE_DIR}/resources"
  )
  target_compile_options(nxrpg_launcher PRIVATE ${APP_PLATFORM_OPTION})
  target_link_options(nxrpg_launcher PRIVATE ${APP_PLATFORM_LINK_OPTION})
  target_link_libraries(nxrpg_launcher PRIVATE nxrpg_launcher_core borealis ${APP_PLATFORM_LIB} Threads::Threads)
endif()

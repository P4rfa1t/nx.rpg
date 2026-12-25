cmake_minimum_required(VERSION 3.22)
project(nxrpg_host_tests LANGUAGES CXX)

enable_testing()
option(NXRPG_TEST_LVGL_HOME "Render and drive the Switch UI in a host framebuffer" OFF)

if(NOT TARGET nxrpg_common)
  add_subdirectory("${CMAKE_CURRENT_SOURCE_DIR}/../common" "${CMAKE_CURRENT_BINARY_DIR}/common")
endif()

if(NOT TARGET nxrpg_launcher_core)
  add_subdirectory("${CMAKE_CURRENT_SOURCE_DIR}/../launcher" "${CMAKE_CURRENT_BINARY_DIR}/launcher")
endif()

if(NOT TARGET nxrpg_jsc_mvz_core)
  add_subdirectory("${CMAKE_CURRENT_SOURCE_DIR}/../cores/jsc-mvz" "${CMAKE_CURRENT_BINARY_DIR}/jsc-mvz")
endif()

foreach(test_name IN ITEMS
  test_engine_detector
  test_cover_extractor
  test_config_merger
  test_case_path
  test_chainload_argv
  test_logger
  test_fps_overlay
  test_glyphs
)
  add_executable(${test_name} "${test_name}.cpp")
  target_link_libraries(${test_name} PRIVATE nxrpg_common)
  target_compile_features(${test_name} PRIVATE cxx_std_20)
  if(MSVC)
    target_compile_options(${test_name} PRIVATE /W4 /utf-8)
  else()
    target_compile_options(${test_name} PRIVATE -Wall -Wextra -Wpedantic)
  endif()
  add_test(NAME ${test_name} COMMAND ${test_name})
endforeach()

add_executable(test_jsc_mvz_core ../cores/jsc-mvz/tests/test_jsc_mvz_core.cpp)
target_link_libraries(test_jsc_mvz_core PRIVATE nxrpg_jsc_mvz_core nxrpg_common)
target_include_directories(test_jsc_mvz_core PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
target_compile_features(test_jsc_mvz_core PRIVATE cxx_std_20)
if(MSVC)
  target_compile_options(test_jsc_mvz_core PRIVATE /W4 /utf-8)
else()
  target_compile_options(test_jsc_mvz_core PRIVATE -Wall -Wextra -Wpedantic)
endif()
add_test(NAME test_jsc_mvz_core COMMAND test_jsc_mvz_core)

add_executable(test_launcher_services test_launcher_services.cpp)
target_link_libraries(test_launcher_services PRIVATE nxrpg_launcher_core nxrpg_common)
target_compile_features(test_launcher_services PRIVATE cxx_std_20)
target_compile_definitions(test_launcher_services PRIVATE
  NXRPG_I18N_DIR="${CMAKE_CURRENT_SOURCE_DIR}/../launcher/resources/i18n"
)
if(MSVC)
  target_compile_options(test_launcher_services PRIVATE /W4 /utf-8)
else()
  target_compile_options(test_launcher_services PRIVATE -Wall -Wextra -Wpedantic)
endif()
add_test(NAME test_launcher_services COMMAND test_launcher_services)

add_executable(test_compatibility test_compatibility.cpp)
target_link_libraries(test_compatibility PRIVATE nxrpg_launcher_core)
target_include_directories(test_compatibility PRIVATE "${NXRPG_MINIZIP_INCLUDE}")
add_test(NAME test_compatibility COMMAND test_compatibility)

add_executable(test_rgss_dependencies test_rgss_dependencies.cpp)
target_link_libraries(test_rgss_dependencies PRIVATE nxrpg_launcher_core)
target_include_directories(test_rgss_dependencies PRIVATE "${NXRPG_MINIZIP_INCLUDE}")
add_test(NAME test_rgss_dependencies COMMAND test_rgss_dependencies)

add_executable(test_zip_install test_zip_install.cpp)
target_link_libraries(test_zip_install PRIVATE nxrpg_launcher_core archive_static)
target_include_directories(test_zip_install PRIVATE "${NXRPG_MINIZIP_INCLUDE}")
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
  target_compile_definitions(test_zip_install PRIVATE NXRPG_TEST_FILE_FAILURES)
  target_link_options(test_zip_install PRIVATE "LINKER:--wrap=unlink" "LINKER:--wrap=fsync" "LINKER:--wrap=fopen" "LINKER:--wrap=readdir")
endif()
add_test(NAME test_zip_install COMMAND test_zip_install)

if(NXRPG_TEST_LVGL_HOME)
  add_executable(test_lvgl_home test_lvgl_home.cpp)
  target_link_libraries(test_lvgl_home PRIVATE nxrpg_launcher_ui)
  target_compile_definitions(test_lvgl_home PRIVATE NXRPG_I18N_DIR="${CMAKE_CURRENT_SOURCE_DIR}/../launcher/resources/i18n")
  if(MSVC)
    target_compile_options(test_lvgl_home PRIVATE /utf-8)
  endif()
  target_include_directories(test_lvgl_home PRIVATE "${NXRPG_MINIZIP_INCLUDE}")
  add_test(NAME test_lvgl_home COMMAND test_lvgl_home)
endif()

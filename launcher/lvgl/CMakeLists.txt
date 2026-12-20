include(FetchContent)
if(POLICY CMP0135)
  cmake_policy(SET CMP0135 NEW)
endif()
FetchContent_Declare(nxrpg_lvgl
  URL https://github.com/lvgl/lvgl/archive/refs/tags/v9.6.0.tar.gz
  URL_HASH SHA256=b20ee3acc1bba13c62d854f9ebd62e4c51e0b443b1e0225892e86442defa84df
  SOURCE_SUBDIR nxrpg-unused
)
FetchContent_MakeAvailable(nxrpg_lvgl)
file(GLOB_RECURSE NXRPG_LVGL_SOURCES CONFIGURE_DEPENDS "${nxrpg_lvgl_SOURCE_DIR}/src/*.c")
add_library(nxrpg_lvgl STATIC ${NXRPG_LVGL_SOURCES})
target_include_directories(nxrpg_lvgl SYSTEM PUBLIC "${nxrpg_lvgl_SOURCE_DIR}" "${CMAKE_CURRENT_SOURCE_DIR}")
target_compile_definitions(nxrpg_lvgl PUBLIC LV_CONF_INCLUDE_SIMPLE)
if(NOT MSVC)
  target_compile_options(nxrpg_lvgl PRIVATE -ffunction-sections -fdata-sections)
endif()
set(NXRPG_LVGL_LICENSE "${nxrpg_lvgl_SOURCE_DIR}/LICENCE.txt" PARENT_SCOPE)

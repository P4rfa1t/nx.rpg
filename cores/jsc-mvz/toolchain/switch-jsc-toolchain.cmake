# CMake toolchain template for cross-compiling JavaScriptCore (JSC) for Nintendo Switch (devkitA64).
# The Horizon build uses the LLInt C loop and a separate full ICU prefix.

if(NOT DEFINED ENV{DEVKITPRO})
  message(FATAL_ERROR "DEVKITPRO environment variable must be set (e.g. /opt/devkitpro)")
endif()

set(DEVKITPRO "$ENV{DEVKITPRO}")
set(DEVKITA64 "${DEVKITPRO}/devkitA64")
set(LIBNX "${DEVKITPRO}/libnx")
set(PORTLIBS "${DEVKITPRO}/portlibs/switch")

set(CMAKE_SYSTEM_NAME Generic)
set(CMAKE_SYSTEM_PROCESSOR aarch64)

set(CMAKE_C_COMPILER "${DEVKITA64}/bin/aarch64-none-elf-gcc")
set(CMAKE_CXX_COMPILER "${DEVKITA64}/bin/aarch64-none-elf-g++")
set(CMAKE_ASM_COMPILER "${DEVKITA64}/bin/aarch64-none-elf-gcc")
set(CMAKE_AR "${DEVKITA64}/bin/aarch64-none-elf-gcc-ar" CACHE FILEPATH "")
set(CMAKE_RANLIB "${DEVKITA64}/bin/aarch64-none-elf-gcc-ranlib" CACHE FILEPATH "")
set(CMAKE_STRIP "${DEVKITA64}/bin/aarch64-none-elf-strip" CACHE FILEPATH "")

set(NXRPG_SWITCH_ARCH_FLAGS "-march=armv8-a+crc+crypto -mtune=cortex-a57 -mtp=soft -fPIE")
set(NXRPG_SWITCH_DEFINES "-D__SWITCH__ -DNINTENDO_SWITCH -D_DEFAULT_SOURCE")
set(NXRPG_SWITCH_INCLUDES "-I${LIBNX}/include -I${PORTLIBS}/include")
set(NXRPG_SWITCH_LIBDIRS "-L${LIBNX}/lib -L${PORTLIBS}/lib")
if(DEFINED ENV{NXRPG_JSC_RUNTIME_DIR})
  string(APPEND NXRPG_SWITCH_LIBDIRS " -L\"$ENV{NXRPG_JSC_RUNTIME_DIR}\"")
endif()

if(NXRPG_HORIZON_DIR)
  string(APPEND NXRPG_SWITCH_INCLUDES " -I\"${NXRPG_HORIZON_DIR}\"")
endif()

set(CMAKE_C_FLAGS_INIT "${NXRPG_SWITCH_ARCH_FLAGS} ${NXRPG_SWITCH_DEFINES} ${NXRPG_SWITCH_INCLUDES}")
set(CMAKE_CXX_FLAGS_INIT "${NXRPG_SWITCH_ARCH_FLAGS} ${NXRPG_SWITCH_DEFINES} ${NXRPG_SWITCH_INCLUDES} -fno-rtti")
set(CMAKE_EXE_LINKER_FLAGS_INIT "-specs=${LIBNX}/switch.specs ${NXRPG_SWITCH_ARCH_FLAGS} ${NXRPG_SWITCH_LIBDIRS}")

set(CMAKE_FIND_ROOT_PATH "${PORTLIBS}" "${LIBNX}" "${DEVKITA64}/aarch64-none-elf")
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)

set(NXRPG_ICU_PREFIX "${PORTLIBS}")
if(DEFINED ENV{NXRPG_ICU_ROOT})
  set(NXRPG_ICU_PREFIX "$ENV{NXRPG_ICU_ROOT}")
  list(PREPEND CMAKE_FIND_ROOT_PATH "${NXRPG_ICU_PREFIX}")
endif()
set(ICU_ROOT "${NXRPG_ICU_PREFIX}" CACHE PATH "Switch portlibs ICU prefix")
set(ICU_INCLUDE_DIR "${NXRPG_ICU_PREFIX}/include" CACHE PATH "Switch ICU headers")
set(ICU_UC_LIBRARY "${NXRPG_ICU_PREFIX}/lib/libicuuc.a" CACHE FILEPATH "Switch ICU UC library")
set(ICU_I18N_LIBRARY "${NXRPG_ICU_PREFIX}/lib/libicui18n.a" CACHE FILEPATH "Switch ICU i18n library")
set(ICU_DATA_LIBRARY "${NXRPG_ICU_PREFIX}/lib/libicudata.a" CACHE FILEPATH "Switch ICU data library")

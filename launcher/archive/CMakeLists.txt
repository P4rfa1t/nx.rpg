# Older libarchive builds reject some valid RAR5 data blocks. Use the same
# decoder in the Switch launcher and the host installer tests.
include(FetchContent)
if(POLICY CMP0135)
  cmake_policy(SET CMP0135 NEW)
endif()
FetchContent_Declare(nxrpg_archive
  URL https://www.libarchive.org/downloads/libarchive-3.8.9.tar.xz
  URL_HASH SHA256=888c934f9d95648ecb9163dc8e23ab80a476ecb81a8f1154704a227b5b676dde
  SOURCE_SUBDIR nxrpg-unused
)
FetchContent_MakeAvailable(nxrpg_archive)
set(CMAKE_POLICY_DEFAULT_CMP0077 NEW)
set(BUILD_SHARED_LIBS OFF)
foreach(feature IN ITEMS TAR CPIO CAT UNZIP TEST INSTALL WERROR OPENSSL MBEDTLS NETTLE
                         LIBB2 LIBXML2 EXPAT WIN32_XMLLITE PCREPOSIX PCRE2POSIX XATTR
                         ACL CNG LZO LZ4 ZSTD)
  set(ENABLE_${feature} OFF)
endforeach()
if(NINTENDO_SWITCH)
  set(ENABLE_ICONV OFF)
endif()
# Require LZMA/LZMA2 instead of silently compiling a limited 7z reader.
find_package(ZLIB REQUIRED)
find_package(BZip2 REQUIRED)
find_package(LibLZMA REQUIRED)
add_subdirectory("${nxrpg_archive_SOURCE_DIR}" "${nxrpg_archive_BINARY_DIR}" EXCLUDE_FROM_ALL)
get_target_property(archive_sources archive_static SOURCES)
if(NINTENDO_SWITCH)
  # Horizon lacks fchdir and fork. We only read archive streams and write
  # validated entries ourselves, without disk traversal or external filters.
  list(FILTER archive_sources EXCLUDE REGEX "(^|/)(archive_read_disk|archive_read_extract|archive_write|filter_fork|archive_read_support_filter_program).*[.]c$")
endif()

# RAR4 STORE advances offset_seek along with every sequential read. The early
# EOF bypasses read_data_stored's CRC check, including on exact chunk sizes.
# Our reader never seeks inside an entry. Let STORE finish through its decoder.
set(rar4_file archive_read_support_format_rar.c)
file(READ "${nxrpg_archive_SOURCE_DIR}/libarchive/${rar4_file}" rar4_source)
string(REPLACE "if (rar->entry_eof || rar->offset_seek >= rar->unp_size) {"
  "if (rar->entry_eof || (rar->compression_method != COMPRESS_METHOD_STORE && rar->offset_seek >= rar->unp_size)) {"
  rar4_checked "${rar4_source}")
if(rar4_checked STREQUAL rar4_source)
  message(FATAL_ERROR "Recheck the RAR4 STORE checksum fix for this libarchive version")
endif()
file(CONFIGURE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/${rar4_file}" CONTENT "@rar4_checked@" @ONLY)
list(REMOVE_ITEM archive_sources "${rar4_file}")
list(APPEND archive_sources "${CMAKE_CURRENT_BINARY_DIR}/${rar4_file}")

# 3.8.9 increments last_unstore_ptr for RAR5 STORE, but checks last_write_ptr
# before verifying the file CRC. Patch only the build copy (see Broken.rar).
set(rar5_file archive_read_support_format_rar5.c)
file(READ "${nxrpg_archive_SOURCE_DIR}/libarchive/${rar5_file}" rar5_source)
string(REPLACE "rar5->cstate.last_write_ptr == rar5->file.unpacked_size)"
  "(rar5->cstate.method == 0 ? rar5->cstate.last_unstore_ptr : rar5->cstate.last_write_ptr) == rar5->file.unpacked_size)"
  rar5_checked "${rar5_source}")
if(rar5_checked STREQUAL rar5_source)
  message(FATAL_ERROR "Recheck the RAR5 STORE checksum fix for this libarchive version")
endif()
file(CONFIGURE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/${rar5_file}" CONTENT "@rar5_checked@" @ONLY)
list(REMOVE_ITEM archive_sources "${rar5_file}")
list(APPEND archive_sources "${CMAKE_CURRENT_BINARY_DIR}/${rar5_file}")
set_property(TARGET archive_static PROPERTY SOURCES "${archive_sources}")
set(NXRPG_ARCHIVE_LICENSE "${nxrpg_archive_SOURCE_DIR}/COPYING" PARENT_SCOPE)

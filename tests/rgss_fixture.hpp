#pragma once
#include "test_common.hpp"
#include <zlib.h>
inline std::string pack(const std::string& script) {
  uLongf size = compressBound(script.size());
  std::string blob(size, '\0');
  NXRPG_CHECK(compress(reinterpret_cast<Bytef*>(blob.data()), &size,
                       reinterpret_cast<const Bytef*>(script.data()), script.size()) == Z_OK);
  blob.resize(size);
  // Marshal.dump([[1, "script", deflated_bytes]])
  std::string header = "\004\010[\006[\010i\006I\"\013script\006:\006ET\"";
  if (size < 123) header += static_cast<char>(size + 5);
  else {
    header += '\002';
    header += static_cast<char>(size);
    header += static_cast<char>(size >> 8);
  }
  return header + blob;
}

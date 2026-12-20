#pragma once

#include "nxrpg/paths.hpp"
#include <filesystem>
#include <string>
#include <cctype>

namespace nxrpg::launcher::assets {
namespace fs = std::filesystem;

inline std::string lower(std::string value) {
  for (auto& c : value) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return value;
}

inline bool populated(const fs::path& dir) {
  std::error_code ec;
  for (fs::directory_iterator it(dir, ec); !ec && it != fs::directory_iterator(); it.increment(ec)) {
    if (nxrpg::paths::utf8(it->path().filename()).starts_with('.')) continue;
    if (it->is_regular_file(ec) && it->file_size(ec) > 0 && !ec) return true;
  }
  return false;
}

inline bool is_rtp(const fs::path& dir) {
  std::error_code ec;
  for (fs::directory_iterator it(dir, ec); !ec && it != fs::directory_iterator(); it.increment(ec)) {
    if (!it->is_directory(ec) || it->is_symlink(ec)) continue;
    const auto name = lower(nxrpg::paths::utf8(it->path().filename()));
    if (name == "audio" || name == "graphics") {
      std::error_code nested;
      for (fs::directory_iterator sub(it->path(), nested); !nested && sub != fs::directory_iterator(); sub.increment(nested)) {
        if (sub->is_directory(nested) && populated(sub->path())) return true;
      }
    } else if (name == "charset" || name == "chipset" || name == "music" || name == "sound" ||
               name == "faceset" || name == "system" || name == "battle" || name == "picture" || name == "backdrop") {
      if (populated(it->path())) return true;
    }
  }
  return false;
}

// Accept a single extra packaging directory, never choose between ambiguous packs.
inline fs::path find_rtp(const fs::path& dir) {
  if (dir.empty() || is_rtp(dir)) return dir;
  std::error_code ec;
  fs::path match;
  for (fs::directory_iterator it(dir, ec); !ec && it != fs::directory_iterator(); it.increment(ec)) {
    if (!it->is_directory(ec) || it->is_symlink(ec) || nxrpg::paths::utf8(it->path().filename()).starts_with('.')) continue;
    if (!is_rtp(it->path())) continue;
    if (!match.empty()) return {};
    match = it->path();
  }
  return match;
}

inline fs::path find_font(const fs::path& dir) {
  std::error_code ec;
  fs::path match;
  for (fs::directory_iterator it(dir, ec); !ec && it != fs::directory_iterator(); it.increment(ec)) {
    const auto ext = lower(nxrpg::paths::utf8(it->path().extension()));
    if (ext != ".ttf" && ext != ".otf" && ext != ".ttc") continue;
    if (!it->is_regular_file(ec) || !it->file_size(ec) || ec) continue;
    if (lower(nxrpg::paths::utf8(it->path().filename())) == "notosanscjk-regular.ttc") return it->path();
    if (match.empty() || it->path() < match) match = it->path();
  }
  return match;
}
}  // namespace nxrpg::launcher::assets

#pragma once
#include "nxrpg/encoding.hpp"
#include "nxrpg/json.hpp"
#include "nxrpg/paths.hpp"
#include <algorithm>
#include <filesystem>
#include <map>
#include <set>

namespace nxrpg::launcher {
// Physical names never come from user input except for a short, safe suffix.
// A flat store also bounds paths when a game has many levels of directories.
class MvzPaths {
  using Path = std::filesystem::path;
  Path root_;
  std::set<std::string> names_;
  std::map<Path, Path> output_;
  JsonValue::Array entries_;

 public:
  static constexpr auto metadata = ".nxrpg-paths.json";
  static constexpr auto store = ".nxrpg-data";
  static constexpr size_t limit = 8 * 1024 * 1024;
  std::set<Path> directories;
  explicit MvzPaths(Path root) : root_(std::move(root)) {}

  bool add(const Path& source, bool dir, const Path& destination) {
    auto rel = root_.empty() ? source : source.lexically_relative(root_);
    if (rel.empty()) return false;
    if (rel == "." || *rel.begin() == "..") {
      const auto back = root_.lexically_relative(source);
      if (dir && (rel == "." || (!back.empty() && *back.begin() != ".."))) return true;
      rel = Path(".nxrpg-extras") / source;
    }
    auto name = paths::utf8(rel);
    std::replace(name.begin(), name.end(), '\\', '/');
    auto key = name;
    for (auto& ch : key) if ('A' <= ch && ch <= 'Z') ch += 'a' - 'A';
    if (!names_.insert(key).second) return false;
    Path out = rel;
    if (!encoding::is_pure_ascii(name) || paths::utf8(destination / rel).size() > 240) {
      auto alias = std::string(dir ? "d" : "f") + std::to_string(entries_.size());
      const auto ext = paths::utf8(rel.extension());
      if (!dir && ext.size() > 1 && ext.size() <= 17 &&
          ext.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_", 1) == std::string::npos)
        alias += ext;
      entries_.emplace_back(JsonValue::Array{name, alias});
      out = Path(store) / alias;
    }
    if (!output_.emplace(source, out).second) return false;
    for (auto p = dir ? out : out.parent_path(); !p.empty() && directories.insert(p).second; p = p.parent_path()) {}
    return true;
  }
  Path output(const Path& source) const {
    const auto it = output_.find(source);
    return it == output_.end() ? Path{} : it->second;
  }
  std::string serialize(const std::string& title) {
    auto data = JsonValue::make_object();
    data.set("schemaVersion", 1);
    data.set("title", title);
    data.set("entries", std::move(entries_));
    return data.dump(false);
  }
};
} // namespace nxrpg::launcher

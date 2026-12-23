#pragma once
#include <algorithm>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace nxrpg {
// Relative, read-only names. The physical path is never supplied by the game.
struct InstalledPaths {
  using Names = std::vector<std::string>;
  std::map<std::string, std::string> targets;
  std::map<std::string, Names> children;
  std::set<std::string> aliases;
  Names originals;
  static std::string fold(std::string s) {
    for (auto& c : s) if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
    return s;
  }
  static bool hidden(const std::string& n) {
    return n == ".nxrpg-data" || n == ".nxrpg-paths.json";
  }
  bool add(const std::string& name, const std::string& alias) {
    if (name.empty() || alias.size() < 2 || (alias[0] != 'f' && alias[0] != 'd')) return false;
    for (size_t start = 0;;) {
      auto end = name.find('/', start);
      auto part = name.substr(start, end - start);
      if (part.empty() || part == "." || part == ".." || hidden(fold(part)) ||
          part.find_first_of(":\\") != std::string::npos ||
          std::any_of(part.begin(), part.end(), [](unsigned char c) { return c < 32; })) return false;
      if (end == std::string::npos) break;
      start = end + 1;
    }
    auto dot = alias.find_first_not_of("0123456789", 1);
    if (dot == 1 || (dot != std::string::npos && (alias[0] != 'f' || alias[dot] != '.' ||
        dot + 1 == alias.size() || alias.size() - dot > 17 ||
        alias.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_", dot+1) != std::string::npos))) return false;
    if (!aliases.insert(fold(alias)).second || !targets.emplace(fold(name), ".nxrpg-data/" + alias).second) return false;
    originals.push_back(name);
    auto slash = name.rfind('/');
    children[slash == std::string::npos ? "" : fold(name.substr(0,slash))].push_back(name.substr(slash+1));
    return true;
  }
  std::string resolve(const std::string& name) const {
    if (targets.empty()) return name;
    auto it = targets.find(fold(name));
    return it == targets.end() ? name : it->second;
  }
};
} // namespace nxrpg

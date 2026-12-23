#pragma once

#include <filesystem>
#include <fstream>
#include "nxrpg/engine_detector.hpp"
#include "nxrpg/paths.hpp"
#include <string>
#include <string_view>

#include "nxrpg/encoding.hpp"
#include "nxrpg/json.hpp"

namespace nxrpg::launcher::game_title {

inline std::string lower(std::string text) {
  for (char& ch : text) if (ch >= 'A' && ch <= 'Z') ch += 'a' - 'A';
  return text;
}

inline std::string trim(std::string_view s) {
  const auto first = s.find_first_not_of(" \t\r\n");
  if (first == s.npos) return {};
  return std::string(s.substr(first, s.find_last_not_of(" \t\r\n") - first + 1));
}

inline std::string title_text(std::string value) {
  if (!encoding::is_valid_utf8(value) || value.find("\xef\xbf\xbd") != value.npos ||
      value.find('\0') != value.npos) return {};
  std::string result;
  for (std::size_t i = 0; i < value.size(); ++i) {
    if (value[i] == '\\' && i + 1 < value.size()) {
      const auto code = value[i + 1];
      if (std::string_view(".|^><!").find(code) != value.npos) { ++i; continue; }
      if (std::string_view("CcNnVvPpIi").find(code) != value.npos && value[i + 2] == '[') {
        const auto end = value.find(']', i + 3);
        if (end != value.npos) { i = end; continue; }
      }
    }
    result += value[i];
  }
  return trim(result);
}

// Read the same fields as EngineDetector without extracting game assets. The
// detector still validates the actual game and engine before publication.
inline std::string standard(std::string_view file, const std::string& bytes) {
  const auto decoded = encoding::decode_bom_text(bytes);
  if (file == "system.json") {
    const auto json = JsonValue::parse(decoded);
    const auto* field = json ? json->find("gameTitle") : nullptr;
    return field && field->as_string() ? title_text(*field->as_string()) : std::string{};
  }
  std::string fallback;
  std::string_view remaining(decoded);
  while (!remaining.empty()) {
    const auto end = remaining.find_first_of("\r\n");
    const auto line = remaining.substr(0, end);
    remaining.remove_prefix(end == remaining.npos ? remaining.size() : end + 1);
    const auto eq = line.find('=');
    if (eq == line.npos) continue;
    const auto key = lower(trim(line.substr(0, eq)));
    if (key != "title" && !(file == "rpg_rt.ini" && key == "gametitle")) continue;
    auto value = trim(line.substr(eq + 1));
    if (value.size() >= 2 && value.front() == '"' && value.back() == '"') value = value.substr(1, value.size() - 2);
    auto title = title_text(encoding::decode_to_utf8(value, TextEncoding::Auto));
    if (title.empty()) continue;
    if (key == "gametitle") return title;
    if (fallback.empty()) fallback = std::move(title);
  }
  return fallback;
}

// Only use human-facing package fields. NW.js "name" is often an internal ID.
inline std::string alternate(std::string_view file, const std::string& bytes) {
  auto data = encoding::decode_bom_text(bytes);
  if (file == "package.json") {
    const auto json = JsonValue::parse(data);
    if (!json) return {};
    const auto* window = json->find("window");
    for (auto* field : {window ? window->find("title") : nullptr, json->find("title"), json->find("productName")}) {
      if (!field || !field->as_string()) continue;
      auto title = title_text(*field->as_string());
      if (!title.empty()) return title;
    }
    return {};
  }
  if (file != "index.html") return {};
  auto html = lower(data);
  const auto begin = html.find("<title>");
  if (begin == html.npos || begin > html.find("<body")) return {};
  const auto end = html.find("</title>", begin + 7);
  if (end == html.npos || end - begin > 2048) return {};
  auto value = data.substr(begin + 7, end - begin - 7);
  if (value.find('<') != value.npos) return {};
  for (auto [entity, ch] : {std::pair{"&lt;", '<'}, {"&gt;", '>'}, {"&quot;", '"'}, {"&#39;", '\''}, {"&amp;", '&'}}) {
    for (std::size_t i = 0; (i = value.find(entity, i)) != value.npos; ++i)
      value.replace(i, std::string_view(entity).size(), 1, ch);
  }
  return title_text(encoding::decode_to_utf8(value, TextEncoding::Auto));
}

// Do not cache this over the engine title. Removing a user override or an
// invalid sidecar must immediately reveal the next available title.
inline std::string confirmed(const std::filesystem::path& root) {
  namespace fs = std::filesystem;
  for (const auto* leaf : {".nxrpg-title", ".nxrpg-paths.json"}) {
    const auto path = root / leaf;
    std::error_code ec;
    if (!fs::is_regular_file(fs::symlink_status(path, ec))) continue;
    const auto size = fs::file_size(path, ec);
    const bool plain = std::string_view(leaf) == ".nxrpg-title";
    if (ec || !size || size > (plain ? 240u : 8u * 1024 * 1024)) continue;
    std::string value(size, '\0');
    if (!std::ifstream(path, std::ios::binary).read(value.data(), size)) continue;
    if (!plain) {
      const auto doc = JsonValue::parse(value);
      if (!doc || !doc->find("schemaVersion") || doc->find("schemaVersion")->as_int64() != 1 ||
          !doc->find("entries") || !doc->find("entries")->is_array()) continue;
      const auto* title = doc->find("title");
      if (!title || !title->as_string()) continue;
      value = *title->as_string();
    }
    if (value.size() <= 240 && value.find_first_of("\r\n") == value.npos && !title_text(value).empty()) return title_text(value);
  }
  return {};
}

inline void supplement(DetectedGame& game) {
  namespace fs = std::filesystem;
  if (game.engine != EngineKind::Rmmv && game.engine != EngineKind::Rmmz) {
    if (title_text(game.title).empty()) game.title = paths::utf8(paths::from_utf8(game.game_path).filename());
    return;
  }
  const auto root = paths::from_utf8(game.game_path);
  const auto content = paths::from_utf8(game.content_root);
  if (!game.title.empty() && game.title != paths::utf8(root.filename()) && !title_text(game.title).empty()) return;
  game.title = paths::utf8(root.filename());
  // Recheck System.json when an explicit title happens to equal the folder.
  for (const auto& file : {content / "data/System.json", root / "package.json", content / "package.json",
                           content / "index.html", root / "index.html"}) {
    std::error_code ec;
    auto path = paths::resolve_case_insensitive(root, paths::utf8(file.lexically_relative(root)));
    if (!path || !fs::is_regular_file(fs::symlink_status(*path, ec))) continue;
    const auto size = fs::file_size(*path, ec);
    if (ec || size > 2 * 1024 * 1024) continue;
    std::string data(size, '\0');
    if (!std::ifstream(*path, std::ios::binary).read(data.data(), size)) continue;
    const auto key = lower(paths::utf8(file.filename()));
    auto title = key == "system.json" ? standard(key, data) : alternate(key, data);
    if (!title.empty()) { game.title = std::move(title); return; }
  }

}

}  // namespace nxrpg::launcher::game_title

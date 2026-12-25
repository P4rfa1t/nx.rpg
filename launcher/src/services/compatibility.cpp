#include "launcher/services/compatibility.hpp"
#include "launcher/services/game_assets.hpp"
#include "launcher/services/rgss_dependencies.hpp"
#include "nxrpg/encoding.hpp"
#include "nxrpg/installed_paths.hpp"
#include "nxrpg/json.hpp"
#include <algorithm>
#include <ctime>
#include <cctype>
#include <fstream>
#include <set>

namespace nxrpg::launcher {
namespace fs = std::filesystem;
using C = Compatibility;
using namespace std::string_view_literals;

void CompatibilityReport::add(C level, std::string reason, std::string evidence) {
  if (!encoding::is_valid_utf8(evidence)) { level = C::Unknown; evidence = "?"; }
  for (char& c : evidence) if (static_cast<unsigned char>(c) < 32) c = ' ';
  if (evidence.size() > 150) {
    evidence.resize(147);
    while (!encoding::is_valid_utf8(evidence)) evidence.pop_back();
    evidence += "...";
  }
  status = std::max(status, level);
  if (std::any_of(findings.begin(), findings.end(), [&](const Finding& f) {
        return f.reason == reason && f.level == level && f.evidence == evidence;
      })) return;
  if (findings.size() >= 256) {
    auto low = std::min_element(findings.begin(), findings.end(), [](auto& a, auto& b){ return a.level < b.level; });
    if (level > low->level) *low = {level, std::move(reason), std::move(evidence)};
    return;
  }
  findings.push_back({level, std::move(reason), std::move(evidence)});
}
void CompatibilityReport::finish() {
  std::stable_sort(findings.begin(), findings.end(), [](const Finding& a, const Finding& b) {
    auto rank = [](const Finding& f) {
      if (f.level == C::Blocked) return 5;
      if (f.reason == "reached") return 4;
      if (f.level == C::Limited) return 3;
      if (f.level == C::Unknown) return 2;
      return f.reason == "plugin" ? 0 : 1;
    };
    return rank(a) > rank(b);
  });
  std::sort(inputs.begin(), inputs.end());
  inputs.erase(std::unique(inputs.begin(), inputs.end()), inputs.end());
}

namespace {
constexpr size_t MiB = 1024 * 1024;
std::string read(const fs::path& file, size_t limit) {
  std::error_code ec;
  auto size = fs::file_size(file, ec);
  if (ec || size > limit) return {};
  std::string data(size, '\0');
  if (!std::ifstream(file, std::ios::binary).read(data.data(), size)) return {};
  return data;
}

struct Scan {
  const LaunchManifest& m;
  const fs::path root;
  CompatibilityReport result;
  InstalledPaths map;
  std::set<std::string> formats;
  unsigned entries = 0;
  bool truncated = false;

  // Never follow a path supplied by a plugin outside its project.
  fs::path lookup(std::string name) {
    if (name.empty() || name.size() > 512 || name.find_first_of(":\\") != name.npos || name.front() == '/' ||
        name.find('\0') != name.npos || name.find("..") != name.npos || !encoding::is_valid_utf8(name)) { truncated = true; return {}; }
    auto dir = root;
    auto rel = map.resolve(name);
    std::error_code ec;
    for (auto& part : paths::from_utf8(rel)) {
      auto candidate = dir / part;
      auto type = fs::symlink_status(candidate, ec);
      if (type.type() == fs::file_type::not_found) {
        auto match = paths::resolve_case_insensitive(dir, paths::utf8(part));
        if (!match) { result.inputs.push_back(rel); return {}; }
        candidate = *match;
        type = fs::symlink_status(candidate, ec);
      }
      if (ec || fs::is_symlink(type)) { truncated = true; return {}; }
      dir = candidate;
    }
    result.inputs.push_back(paths::utf8(dir.lexically_relative(root)));
    return dir;
  }
  void load_map() {
    auto file = lookup(".nxrpg-paths.json");
    if (file.empty()) return;
    auto data = JsonValue::parse(read(file, 8 * MiB));
    auto list = data ? data->find("entries") : nullptr;
    if (!list || !list->as_array() || !data->find("schemaVersion") || data->find("schemaVersion")->as_int64() != 1) {
      truncated = true; return;
    }
    for (const auto& pair : *list->as_array()) {
      auto p = pair.as_array();
      if (!p || p->size() != 2 || !(*p)[0].as_string() || !(*p)[1].as_string()) { truncated = true; break; }
      auto name = *(*p)[0].as_string();
      auto lower = assets::lower(name);
      if (lower.starts_with("audio/") || lower.starts_with("movies/")) media(lower);
      if ((lower.ends_with(".js") || lower.ends_with(".node")) && !map.add(name, *(*p)[1].as_string())) truncated = true;
    }
  }
  void media(const std::string& name) {
    auto dot = name.rfind('.');
    if (dot != name.npos && name.size() - dot <= 12 && formats.size() < 48) formats.insert(name.substr(dot));
  }
  void inventory(const fs::path& dir, unsigned depth, bool av = false) {
    if (dir.empty()) return;
    std::error_code ec;
    result.inputs.push_back(paths::utf8(dir.lexically_relative(root)));
    for (fs::directory_iterator it(dir,ec), end; !ec && it != end; it.increment(ec)) {
      if (++entries > 12000) { truncated = true; break; }
      auto path = it->path();
      auto name = assets::lower(paths::utf8(path.filename()));
      auto type = it->symlink_status(ec);
      if (ec || fs::is_symlink(type)) { truncated = true; continue; }
      if (fs::is_directory(type)) {
        if (av && depth) inventory(path, depth-1, true);
        else if (av) truncated = true;
        else if (name == "dynplugins" || name == "dynpatches" || name == "dynrpg") {
          result.add(C::Limited, "dyn", name);
          if (depth) inventory(path, depth-1);
        }
        continue;
      }
      if (av) { media(name); continue; }
      if (name == "dynrpg.ini" || name == "dynrpg.dll") result.add(C::Limited, "dyn", name);
      else if (depth && (name == "ultimate_rt_eb.dll" || name == "harmony.dll"))
        result.add(C::Clear, "legacy_runtime", name);
      else if (name.ends_with(".dll") || name.ends_with(".asi")) result.add(C::Limited, "runtime", name);
      else if (depth && (name == "fontfix.exe" || name == "anotherfullscreenmode.exe"))
        result.add(C::Limited, "helper", name);
      else if (name.ends_with(".exe") && name != "rpg_rt.exe") result.add(C::Unknown, "custom", name);
      else if (name.ends_with(".ips") || name.ends_with(".patch") || name.ends_with(".hpa") || name == "dynrpg_patches.ini")
        result.add(C::Limited, "patch", name);
    }
    if (ec) truncated = true;
  }
  void legacy() {
    for (auto file : {"RPG_RT.ldb", "RPG_RT.lmt"}) {
      bool missing = lookup(file).empty();
      result.add(missing ? C::Blocked : C::Clear, missing ? "entry" : "found", file);
    }
    inventory(root, 1);
  }
  void rgss() {
    auto r = inspect_rgss(root, m.game.exec_name, m.runtime.rgss_version, m.core_options.mkxp.enable_win32_api_stubs);
    result.inputs.insert(result.inputs.end(), r.inputs.begin(), r.inputs.end());
    result.inputs.push_back(".nxrpg-paths.json");
    result.add(r.complete ? C::Clear : C::Unknown, r.complete ? "scripts" : r.scripts ? "incomplete" : "opaque",
               "RGSS " + std::to_string(r.scripts));
    for (const auto& call : r.calls) {
      auto why = call.status == DllStatus::Wrapped ? "wrapped" : call.status == DllStatus::Disabled ? "disabled" :
          call.status == DllStatus::Missing ? "missing" : call.status == DllStatus::Unsupported ? "windows" : "partial";
      if (call.status == DllStatus::Partial) {
        if (call.library == "kernel32" && (call.function == "RtlZeroMemory" || call.function == "RtlMoveMemory")) why = "buffer";
        if (call.library == "user32" && (call.function == "SystemParametersInfo" || call.function == "SystemParametersInfoA" ||
            call.function == "SystemParametersInfoW")) why = "workarea";
      }
      result.add(call.status == DllStatus::Wrapped ? C::Clear : C::Limited, why,
                 call.library + ".dll:" + call.function + "  #" + std::to_string(call.script));
    }
    for (auto& ext : r.extensions) {
      if (ext == "zlib" || ext == "stringio") result.add(C::Clear, "wrapped", ext);
      else if (ext.ends_with(".so") || ext.ends_with(".dll")) result.add(C::Limited, "native", ext);
      else result.add(C::Unknown, "ruby", ext);
    }
    for (auto& font : r.fonts) result.add(C::Unknown, "font", font);
    if (auto fonts = lookup("Fonts"); !fonts.empty()) {
      auto font = assets::find_font(fonts);
      if (!font.empty()) result.add(C::Clear, "found", paths::utf8(font.filename()));
    }
  }
  // Editor headings are sometimes exported as enabled entries without a script.
  // Only downgrade missing entries with symmetric decoration and no metadata.
  static bool heading(const JsonValue& plugin, std::string_view key) {
    auto params = plugin.find("parameters"), description = plugin.find("description");
    if (!params || !params->as_object() || !params->as_object()->empty() || !description ||
        !description->as_string() || !description->as_string()->empty()) return false;
    key = key.substr(0, key.find_last_not_of(" \t") + 1);
    for (auto marker : {"■■■"sv, "＝＝＝"sv, "---"sv, "==="sv, "━━━"sv})
      if (key.size() >= marker.size()*2 && key.starts_with(marker) && key.ends_with(marker)) return true;
    return false;
  }
  void javascript(std::string text, const std::string& name) {
    // Mask comments and unrelated literals before checking direct API references.
    for (size_t i = 0; i < text.size();) {
      auto start = i;
      char c = text[i++];
      if (c == '/' && i < text.size() && text[i] == '/') {
        i = std::min(text.size(), text.find('\n', i));
      } else if (c == '/' && i < text.size() && text[i] == '*') {
        auto end = text.find("*/", i+1);
        if (end == text.npos) { truncated = true; i = text.size(); }
        else i = end+2;
      } else if (c == '\'' || c == '"' || c == '`') {
        while (i < text.size() && text[i] != c) {
          if (text[i] == '\\' && i+1 < text.size()) ++i;
          ++i;
        }
        if (i < text.size()) ++i;
        auto prev = start ? text.find_last_not_of(" \t\r\n", start-1) : text.npos;
        if (prev != text.npos && text[prev] == '(') {
          auto end = prev ? text.find_last_not_of(" \t\r\n",prev-1) : text.npos;
          if (end != text.npos && end >= 6 && text.compare(end-6,7,"require") == 0) continue;
        }
        if (prev != text.npos && text[prev] == '(' && prev >= 10 && text.compare(prev-10,10,"getContext") == 0) {
          auto type = std::string_view(text).substr(start+1,i-start-2);
          if (type == "webgl" || type == "webgl2" || type == "experimental-webgl") {
            bool canvas = m.core_options.mvz.renderer == "canvas2d";
            result.add(canvas ? C::Limited : C::Clear, canvas ? "api" : "wrapped", "getContext / " + std::string(type));
          }
        }
        if (c == '`' && std::string_view(text).substr(start,i-start).find("${") != text.npos)
          result.add(C::Unknown,"dynamic",name);
      } else continue;
      std::fill(text.begin()+start, text.begin()+i, ' ');
    }
    for (auto key : {"document."sv, "navigator."sv, "nw."sv}) {
      for (size_t pos = 0; (pos = text.find(key, pos)) != text.npos;) {
        pos += key.size();
        if (pos > key.size() && std::isalnum(static_cast<unsigned char>(text[pos-key.size()-1]))) continue;
        auto end = text.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_$",pos);
        auto api = text.substr(pos, std::min<size_t>(64,end-pos));
        bool known = key == "document." ? (api == "createElement" || api == "createTextNode" || api == "getElementById" ||
              api == "querySelector" || api == "querySelectorAll" || api == "addEventListener" || api == "removeEventListener" ||
              api == "body" || api == "head" || api == "documentElement") : key == "navigator." ?
              (api == "userAgent" || api == "platform" || api == "language") :
              (m.core_options.mvz.pretend_nwjs && (api == "App" || api == "Clipboard" || api == "Window"));
        result.add(known ? C::Clear : C::Unknown, known ? "wrapped" : "api", std::string(key)+api);
      }
    }
    using namespace std::string_view_literals;
    for (auto key : {"process.versions.nw"sv, "WebGL"sv, "webgl"sv,
                     "MediaRecorder"sv, "RTCPeerConnection"sv, "indexedDB"sv, "WebAssembly"sv, "WebGPU"sv, "OffscreenCanvas"sv}) {
      if (text.find(key) == text.npos) continue;
      if (key == "MediaRecorder") { result.add(C::Limited, "recording", name); continue; }
      if (key == "process.versions.nw" && m.core_options.mvz.pretend_nwjs) {
        result.add(C::Clear, "wrapped", std::string(key));
        continue;
      }
      bool limited = key == "RTCPeerConnection" || key == "WebGPU" || key == "indexedDB" ||
                     (key == "process.versions.nw" && !m.core_options.mvz.pretend_nwjs);
      result.add(limited ? C::Limited : C::Unknown, "api", limited ? name + " : " + std::string(key) : key == "webgl" ? "WebGL" : std::string(key));
    }
    std::string_view s(text);
    unsigned count = 0;
    while (true) {
      auto pos = s.find("require");
      if (pos == s.npos) break;
      s.remove_prefix(pos + 7);
      auto next = s.find_first_not_of(" \t\r\n");
      if (next == s.npos || s[next] != '(') continue;
      if (++count > 64) { truncated = true; break; }
      s.remove_prefix(next + 1);
      next = s.find_first_not_of(" \t\r\n");
      if (next == s.npos || (s[next] != '\'' && s[next] != '"')) { result.add(C::Unknown, "dynamic", name); continue; }
      auto end = s.find(s[next], next+1);
      auto close = end == s.npos ? s.npos : s.find_first_not_of(" \t\r\n", end+1);
      if (close == s.npos || s[close] != ')' || end-next > 128) {
        result.add(C::Unknown, "dynamic", name); continue;
      }
      auto id = s.substr(next+1, end-next-1);
      if (id.starts_with("node:")) id.remove_prefix(5);
      if (id == "child_process") {
        result.add(C::Limited, "external_process", name);
        continue;
      }
      if (id == "pixi.js" && m.core_options.mvz.pretend_nwjs) {
        result.add(C::Unknown, "pixi", name);
        continue;
      }
      bool supported = m.core_options.mvz.pretend_nwjs && (id == "fs" || id == "fs/promises" || id == "path" || id == "process" || id == "nw.gui");
      result.add(supported ? C::Clear : C::Limited, supported ? "wrapped" : id.ends_with(".node") ? "native" : "node",
                 supported ? std::string(id) : name + " : " + std::string(id));
    }
  }
  void mvz() {
    load_map();
    if (lookup("index.html").empty()) result.add(C::Blocked, "entry", "index.html");
    auto source = read(lookup("js/plugins.js"), 2*MiB);
    // Accept generated lists only. Executable wrappers can filter or replace entries.
    std::string_view data(source);
    if (data.starts_with("\xef\xbb\xbf")) data.remove_prefix(3);
    auto trim = [&] {
      data.remove_prefix(std::min(data.size(), data.find_first_not_of(" \t\r\n")));
      data = data.substr(0, data.find_last_not_of(" \t\r\n") + 1);
    };
    trim();
    while (data.starts_with("//")) {
      data.remove_prefix(std::min(data.size(), data.find('\n')));
      trim();
    }
    if (data.starts_with("var ") || data.starts_with("let ") || data.starts_with("const ")) {
      data.remove_prefix(data.find(' '));
      trim();
      if (!data.starts_with("$plugins")) data = {};
    }
    if (data.starts_with("$plugins")) {
      data.remove_prefix(8);
      trim();
      if (data.starts_with('=')) data.remove_prefix(1);
      else data = {};
    }
    if (data.ends_with(';')) data.remove_suffix(1);
    auto list = JsonValue::parse(data);
    if (!list || !list->as_array()) result.add(C::Unknown, "opaque", "js/plugins.js");
    else {
      size_t remaining = 16*MiB;
      size_t enabled = 0;
      for (auto& plugin : *list->as_array()) {
        auto status = plugin.find("status"), key = plugin.find("name");
        if (!status || !status->is_bool() || !key || !key->as_string()) { truncated = true; continue; }
        if (!*status->as_bool()) continue;
        if (++enabled > 256) { truncated = true; break; }
        auto name = *key->as_string();
        if (name.empty() || name.size() > 180 || name.find("..") != name.npos || name.find_first_of(":\\") != name.npos) {
          result.add(C::Unknown, "dynamic", "js/plugins.js"); continue;
        }
        auto path = lookup("js/plugins/" + name + ".js");
        if (path.empty() && heading(plugin, name)) {
          result.add(C::Unknown, "heading", name);
          continue;
        }
        if (path.empty()) { result.add(truncated ? C::Unknown : C::Blocked, "plugin_missing", name); continue; }
        auto text = read(path, std::min(remaining, 4*MiB));
        if (text.empty()) { result.add(C::Unknown, "opaque", name); continue; }
        remaining -= text.size();
        result.add(C::Clear, "plugin", name);
        javascript(std::move(text), name);
      }
      result.add(C::Clear, "scripts", "js/plugins.js : " + std::to_string(enabled));
    }
    for (auto dir : {"audio", "movies"}) inventory(lookup(dir), 2, true);
    for (auto& ext : formats) {
      bool standard = ext == ".ogg" || ext == ".m4a" || ext == ".webm" || ext == ".mp4" || ext == ".rpgmvo" ||
                      ext == ".rpgmvm" || ext == ".ogg_" || ext == ".m4a_";
      result.add(standard ? C::Clear : C::Unknown, "media", ext);
    }
  }
};
}  // namespace

CompatibilityReport inspect_game(const LaunchManifest& m, bool needs_rtp) {
  Scan s{m, paths::from_utf8(m.game.content_root), {}, {}, {}};
  s.result.checked = std::time(nullptr);
  if (needs_rtp && !is_mvz_core(m.game.core)) {
    bool found = !m.assets.rtp_path.empty() && assets::is_rtp(paths::from_utf8(m.assets.rtp_path));
    s.result.add(found ? C::Clear : C::Limited, found ? "found" : "rtp", "RTP / " + std::string(to_string(m.game.engine)));
  }
  switch (m.game.core) {
    case CoreKind::EasyRpg: s.legacy(); break;
    case CoreKind::MkxpZ: s.rgss(); break;
    case CoreKind::NxjsMvz:
    case CoreKind::JscMvz: s.mvz(); break;
    default: s.truncated = true; break;
  }
  if (s.truncated) s.result.add(C::Unknown, "incomplete", "");
  s.result.finish();
  return std::move(s.result);
}
}  // namespace nxrpg::launcher

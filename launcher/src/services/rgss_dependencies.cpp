#include "launcher/services/rgss_dependencies.hpp"

#include <algorithm>
#include <cstdint>
#include <fstream>
#include <map>
#include <optional>
#include <sstream>
#include <string_view>
#include <zlib.h>

#include "nxrpg/encoding.hpp"
#include "nxrpg/installed_paths.hpp"
#include "nxrpg/json.hpp"
#include "nxrpg/paths.hpp"

namespace nxrpg::launcher {
namespace {
namespace fs = std::filesystem;
using View = std::string_view;
constexpr size_t MiB = 1024 * 1024;

// Only resolve relative components in the game. In particular do not follow
// a Scripts= path or DLL literal through a symlink, drive or parent segment.
fs::path local(fs::path dir, std::string name) {
  std::replace(name.begin(), name.end(), '\\', '/');
  if (name.empty() || name.size() > 512 || name.front() == '/' || name.find(':') != name.npos ||
      name.find('\0') != name.npos || std::count(name.begin(), name.end(), '/') > 12) return {};
  std::istringstream parts(name);
  std::error_code ec;
  for (std::string part; std::getline(parts, part, '/');) {
    if (part == "..") return {};
    if (part.empty() || part == ".") continue;
    auto next = dir / paths::from_utf8(part);
    auto type = fs::symlink_status(next, ec);
    if (type.type() == fs::file_type::not_found) {
      auto match = paths::resolve_case_insensitive(dir, part);
      if (!match) return {};
      next = *match;
      type = fs::symlink_status(next, ec);
    }
    if (ec || (!fs::is_regular_file(type) && !fs::is_directory(type))) return {};
    dir = next;
  }
  return fs::is_regular_file(dir, ec) ? dir : fs::path{};
}

std::string read_small(const fs::path& file, size_t limit) {
  std::error_code ec;
  auto size = fs::file_size(file, ec);
  if (ec || !size || size > limit) return {};
  std::string data(size, '\0');
  if (!std::ifstream(file, std::ios::binary).read(data.data(), size)) return {};
  return data;
}

std::string trim(std::string s) {
  s.erase(0, s.find_first_not_of(" \t\r\""));
  s.erase(s.find_last_not_of(" \t\r\"") + 1);
  return s;
}

// Restricted Ruby Marshal 4.8 reader: arrays, integer ids, strings and their
// encoding metadata. No class loading, object construction or Ruby evaluation.
struct Marshal {
  View bytes;
  bool ok = true;
  unsigned byte() {
    if (bytes.empty()) { ok = false; return 0; }
    unsigned c = static_cast<unsigned char>(bytes.front());
    bytes.remove_prefix(1);
    return c;
  }
  bool take(char c) {
    if (!bytes.starts_with(c)) return false;
    bytes.remove_prefix(1);
    return true;
  }
  std::int64_t number() {
    int n = static_cast<std::int8_t>(byte());
    if (!n) return 0;
    if (n > 4) return n - 5;
    if (n < -4) return n + 5;
    int count = n < 0 ? -n : n;
    std::int64_t value = n < 0 ? -(std::int64_t{1} << (count * 8)) : 0;
    for (int i = 0; i < count; ++i) value += std::int64_t{byte()} << (i * 8);
    return value;
  }
  View blob() {
    auto n = number();
    if (n < 0 || static_cast<size_t>(n) > bytes.size()) { ok = false; return {}; }
    auto result = bytes.substr(0, n);
    bytes.remove_prefix(n);
    return result;
  }
  View string() {
    bool annotated = take('I');
    if (!take('"')) { ok = false; return {}; }
    auto data = blob();
    if (annotated) {
      auto fields = number();
      if (fields < 0 || fields > 4) { ok = false; return {}; }
      while (ok && fields-- > 0) {
        if (take(':')) blob();
        else if (take(';')) number();
        else ok = false;
        if (take('"')) blob();
        else if (!take('T') && !take('F')) ok = false;
      }
    }
    return data;
  }
};

// Keep aligned with win32_wrap.rb and 01_nxrpg_win32_ext.rb. A wrapper
// means the call is recognized, not that the entire Windows library works.
std::optional<bool> system_call(View lib, View function) {
  static const std::map<View, View> supported = {
    {"user32", " FindWindow FindWindowA FindWindowW GetClientRect GetCursorPos GetKeyState GetAsyncKeyState GetKeyboardState ScreenToClient ShowCursor keybd_event GetSystemMetrics IsWindow GetActiveWindow GetForegroundWindow MessageBox MessageBoxA MessageBoxW "},
    {"kernel32", " GetPrivateProfileString GetPrivateProfileStringA GetPrivateProfileStringW GetPrivateProfileInt GetPrivateProfileIntA GetPrivateProfileIntW WritePrivateProfileString WritePrivateProfileStringA WritePrivateProfileStringW GetFileAttributes GetFileAttributesA GetFileAttributesW GetLocalTime GetSystemTime GetTickCount GetLastError SetLastError MultiByteToWideChar WideCharToMultiByte "},
    {"winmm", " timeGetTime "}, {"gdi32", ""}, {"shell32", ""}, {"ole32", ""}, {"advapi32", ""},
    {"rpcrt4", " UuidFromString UuidFromStringA UuidFromStringW "}, {"shlwapi", ""}, {"dinput8", ""}, {"d3d9", ""}, {"dsound", ""},
    {"wininet", ""}, {"urlmon", ""}, {"comctl32", ""}, {"imm32", ""}, {"version", ""},
    {"gdiplus", ""}, {"ws2_32", ""}, {"msvcrt", ""}, {"ntdll", ""}, {"comdlg32", ""}
  };
  auto it = supported.find(lib);
  if (it == supported.end()) return std::nullopt;
  std::string key(1, ' ');
  key.append(function).push_back(' ');
  return it->second.find(key) != View::npos;
}

void skip_space(View& s) { s.remove_prefix(std::min(s.size(), s.find_first_not_of(" \t\r\n"))); }
bool token(View& s, View word) {
  skip_space(s);
  if (!s.starts_with(word)) return false;
  s.remove_prefix(word.size());
  return true;
}
View quoted(View& s) {
  skip_space(s);
  if (s.empty() || (s.front() != '\'' && s.front() != '"')) return {};
  char quote = s.front();
  s.remove_prefix(1);
  auto length = s.find(quote);
  auto value = s.substr(0, length);
  s.remove_prefix(length == s.npos ? s.size() : length + 1);
  return length == s.npos ? View{} : value;
}

struct Scanner {
  fs::path root;
  bool enabled;
  InstalledPaths mapped;
  RgssDependencies report;
  std::map<std::string, DllStatus> files;
  bool partial = false;

  fs::path resolve(std::string name) {
    std::replace(name.begin(), name.end(), '\\', '/');
    const auto relative = mapped.resolve(name);
    const auto result = local(root, relative);
    if (!result.empty()) report.inputs.push_back(paths::utf8(result.lexically_relative(root)));
    else if (!relative.empty() && relative.front() != '/' && relative.find(":") == name.npos &&
             relative.find("..") == name.npos && relative.size() <= 512) report.inputs.push_back(relative);
    return result;
  }
  void read_map() {
    const auto path = local(root, ".nxrpg-paths.json");
    if (path.empty()) return;
    auto doc = JsonValue::parse(read_small(path, 8 * MiB));
    const auto* entries = doc ? doc->find("entries") : nullptr;
    if (!entries || !entries->as_array() || !doc->find("schemaVersion") || doc->find("schemaVersion")->as_int64() != 1) {
      partial = true;
      return;
    }
    for (auto& row : *entries->as_array()) {
      auto pair = row.as_array();
      if (!pair || pair->size() != 2 || !(*pair)[0].as_string() || !(*pair)[1].as_string()) { partial = true; break; }
      const auto& name = *(*pair)[0].as_string();
      auto dot = name.find_last_of('.');
      if (dot == name.npos) continue;
      auto ext = InstalledPaths::fold(name.substr(dot));
      if (ext != ".ini" && ext != ".dll" && ext != ".rxdata" && ext != ".rvdata" && ext != ".rvdata2") continue;
      if (!mapped.add(name, *(*pair)[1].as_string())) { partial = true; break; }
    }
  }
  void record(std::string lib, std::string function) {
    lib = InstalledPaths::fold(lib);
    if (lib.ends_with(".dll")) lib.resize(lib.size() - 4);
    if (lib.empty() || function.empty() || lib.size() > 96 || function.size() > 96 ||
        lib.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789_-. /\\") != lib.npos ||
        function.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_@?$") != function.npos) {
      partial = true;
      return;
    }
    std::replace(lib.begin(), lib.end(), '\\', '/');
    while (lib.starts_with("./")) lib.erase(0, 2);
    if (lib.empty() || lib.starts_with('/') || lib.find("..") != lib.npos) { partial = true; return; }
    auto& calls = report.calls;
    if (std::any_of(calls.begin(), calls.end(), [&](auto& c) { return c.library == lib && c.function == function; })) return;
    auto known = system_call(lib, function);
    auto status = DllStatus::Disabled;
    if (enabled && known) status = *known ? DllStatus::Wrapped : DllStatus::Partial;
    if (enabled && !known) {
      auto [it, fresh] = files.try_emplace(lib);
      if (fresh) it->second = resolve(lib + ".dll").empty() ? DllStatus::Missing : DllStatus::Unsupported;
      status = it->second;
    }
    calls.push_back({std::move(lib), std::move(function), status, report.scripts});
  }
  void scan(View s) {
    while (!s.empty() && report.calls.size() < 128) {
      if (s.front() == '#') { s.remove_prefix(std::min(s.size(), s.find('\n'))); continue; }
      if (s.front() == '\'' || s.front() == '"') {
        char quote = s.front();
        s.remove_prefix(1);
        while (!s.empty()) {
          char c = s.front(); s.remove_prefix(1);
          if (c == quote || c == '\n') break;
          if (c == '\\' && !s.empty()) s.remove_prefix(1);
        }
        continue;
      }
      // Record literal imports only. Never execute require or evaluate Ruby expressions.
      const bool font = s.starts_with("Font.default_name");
      if (font || (s.starts_with("require") && s.size() > 7 && View(" (\t").find(s[7]) != View::npos)) {
        s.remove_prefix(font ? 17 : 7);
        if (font && !token(s, "=")) continue;
        token(s, font ? "[" : "(");
        auto literal = quoted(s);
        auto& values = font ? report.fonts : report.extensions;
        if (literal.empty() || literal.size() > 128 || literal.find("#{") != View::npos || values.size() >= 32) partial = true;
        else values.emplace_back(literal);
        continue;
      }
      if (!s.starts_with("Win32API")) { s.remove_prefix(1); continue; }
      s.remove_prefix(8);
      if (!token(s, ".") || !token(s, "new")) continue;
      token(s, "(");
      auto lib = quoted(s);
      if (!token(s, ",")) { partial = true; continue; }
      auto name = quoted(s);
      skip_space(s);
      if (!s.empty() && s.front() != ',' && s.front() != ')') { partial = true; continue; }
      record(std::string(lib), std::string(name));
    }
    if (report.calls.size() == 128) partial = true;
  }
  void inspect(const std::string& stem, unsigned version) {
    read_map();
    std::string script = version == 3 ? "Data/Scripts.rvdata2" : version == 2 ? "Data/Scripts.rvdata" : "Data/Scripts.rxdata";
    auto ini = read_small(resolve(stem + ".ini"), 65536);
    std::istringstream lines(encoding::decode_bom_text(ini));
    for (std::string line; std::getline(lines, line);) {
      auto eq = line.find('=');
      if (eq != line.npos && InstalledPaths::fold(trim(line.substr(0, eq))) == "scripts") {
        script = trim(line.substr(eq + 1));
        break;
      }
    }
    auto data = read_small(resolve(script), 12 * MiB);
    if (data.empty()) resolve(stem + (version == 3 ? ".rgss3a" : version == 2 ? ".rgss2a" : ".rgssad"));
    Marshal input{data};
    if (!input.take(4) || !input.take(8) || !input.take('[')) return;
    auto count = input.number();
    if (!input.ok || count <= 0 || count > 8192) return;
    std::string plain(2 * MiB, '\0');
    size_t remaining = 24 * MiB;
    for (int i = 0; i < count; ++i) {
      if (!input.take('[') || input.number() != 3 || !input.take('i')) return;
      input.number();
      input.string();
      auto packed = input.string();
      if (!input.ok || packed.empty()) return;
      uLongf length = std::min(plain.size(), remaining);
      if (uncompress(reinterpret_cast<Bytef*>(plain.data()), &length,
                     reinterpret_cast<const Bytef*>(packed.data()), packed.size()) != Z_OK) return;
      remaining -= length;
      scan(View(plain.data(), length));
      ++report.scripts;
      if (report.calls.size() >= 128) return;
    }
    report.complete = !partial && input.bytes.empty();
  }
};
}  // namespace

bool wrapped_rgss_call(std::string_view library, std::string_view function) {
  return system_call(library, function).value_or(false);
}

RgssDependencies inspect_rgss(const fs::path& root, const std::string& stem, unsigned version, bool enabled) {
  Scanner scanner{root, enabled, {}, {}, {}, false};
  scanner.inspect(stem, version);
  std::stable_sort(scanner.report.calls.begin(), scanner.report.calls.end(),
                   [](const auto& a, const auto& b) { return a.status < b.status; });
  return std::move(scanner.report);
}
}  // namespace nxrpg::launcher

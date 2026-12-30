#include "launcher/services/compatibility.hpp"
#include "launcher/services/game_assets.hpp"
#include "nxrpg/compatibility_cache.hpp"
#include "nxrpg/encoding.hpp"
#include "nxrpg/json.hpp"
#include "nxrpg/logger.hpp"
#include <algorithm>
#include <array>
#include <fstream>
#include <chrono>
#include <set>
#include "launcher/services/rgss_dependencies.hpp"
#include <zlib.h>

namespace nxrpg::launcher {
namespace fs = std::filesystem;
namespace {
using C = Compatibility;
constexpr int rules = 3;
constexpr size_t max_bytes = 1024 * 1024;

// Never use a cache-provided path as an absolute path or follow symlinks.
bool safe_input(const fs::path& root, const std::string& name, std::set<fs::path>* parents = nullptr) {
  if (name.empty() || name.size() > 512 || name.front() == '/' || name.find_first_of(":\\") != name.npos ||
      name.find('\0') != name.npos || !encoding::is_valid_utf8(name)) return false;
  std::error_code ec;
  auto path = root;
  auto relative = paths::from_utf8(name);
  for (auto it = relative.begin(); it != relative.end(); ++it) {
    const auto& part = *it;
    if (part == "..") return false;
    path /= part;
    // stamp() checks the final component. Reuse only verified parents within this pass.
    if (parents && std::next(it) == relative.end()) break;
    if (parents && parents->contains(path)) continue;
    if (fs::is_symlink(fs::symlink_status(path, ec))) return false;
    if (ec && ec != std::errc::no_such_file_or_directory) return false;
    if (parents && !ec) parents->insert(path);
  }
  return true;
}

// Metadata plus a bounded content sample catches rapid same-size edits on FAT.
// For NROs the first sample includes the build ID. Do not read game assets.
std::string stamp(const fs::path& p, bool core = false, fs::file_time_type* newest = nullptr) {
  std::error_code ec;
  auto type = fs::symlink_status(p, ec);
  if (type.type() == fs::file_type::not_found) return "missing";
  if (ec || fs::is_symlink(type)) return {};
  auto modified = fs::last_write_time(p, ec);
  if (ec) return {};
  if (newest && fs::is_regular_file(type)) *newest = std::max(*newest, modified);
  auto value = std::to_string(modified.time_since_epoch().count());
  if (fs::is_directory(type)) return "dir:" + value;
  if (!fs::is_regular_file(type)) return {};
  auto size = fs::file_size(p, ec);
  if (ec) return {};
  value.push_back(':');
  value += std::to_string(size);
  auto ext = assets::lower(paths::utf8(p.extension()));
  if (!core && ext != ".ini" && ext != ".json" && ext != ".js" && ext != ".rxdata" &&
      ext != ".rvdata" && ext != ".rvdata2") return value;
  std::ifstream f(p, std::ios::binary);
  if (!f) return {};
  std::array<unsigned char, 1024> buf{};
  uLong sum = 0;
  auto chunk = [&](size_t n) {
    if (!f.read(reinterpret_cast<char*>(buf.data()), n)) return false;
    sum = crc32(sum, buf.data(), n);
    return true;
  };
  if (!chunk(std::min<std::uintmax_t>(size, buf.size()))) return {};
  // The display version lives in the NACP, between the executable and RomFS.
  if (core && size >= 0x80 && std::string_view(reinterpret_cast<char*>(buf.data()+16), 4) == "NRO0") {
    auto le = [&](unsigned offset, unsigned bytes) {
      std::uint64_t n = 0;
      while (bytes) n = (n << 8) | buf[offset + --bytes];
      return n;
    };
    const auto asset = le(24, 4);
    if (asset + 56 > size || !f.seekg(asset) || !chunk(56)) return {};
    const auto nacp = le(24, 8);
    if (le(32, 8) >= 0x3070) {
      if (nacp > size - asset || size - asset - nacp < 0x3070 ||
          !f.seekg(asset + nacp + 0x3060) || !chunk(16)) return {};
    }
  }
  if (size > buf.size()) {
    auto tail = std::min<std::uintmax_t>(size - buf.size(), buf.size());
    f.seekg(-static_cast<std::streamoff>(tail), std::ios::end);
    if (!chunk(tail)) return {};
  }
  return value + ":" + std::to_string(sum);
}

const std::string* str(const JsonValue& doc, const char* key) {
  auto value = doc.find(key);
  return value ? value->as_string() : nullptr;
}
std::int64_t integer(const JsonValue& doc, const char* key) {
  auto value = doc.find(key);
  return value ? value->as_int64().value_or(-1) : -1;
}

std::optional<CompatibilityReport> load(const fs::path& file, const fs::path& root,
                                        const std::string& id, const std::string& context, fs::file_time_type& newest) {
  std::error_code ec;
  auto size = fs::file_size(file, ec);
  if (ec || !size || size > max_bytes) return {};
  std::string bytes(size, '\0');
  if (!std::ifstream(file, std::ios::binary).read(bytes.data(), size)) return {};
  auto doc = JsonValue::parse(bytes);
  if (!doc || integer(*doc, "schemaVersion") != compatibility_cache_version || integer(*doc, "rules") != rules ||
      !str(*doc,"id") || *str(*doc,"id") != id || !str(*doc,"context") || *str(*doc,"context") != context) return {};
  auto inputs = doc->find("inputs"), findings = doc->find("findings");
  if (!inputs || !inputs->as_array() || inputs->as_array()->size() > 1024 || !findings || !findings->as_array() ||
      findings->as_array()->empty() || findings->as_array()->size() > 256) return {};
  CompatibilityReport result;
  result.checked = integer(*doc,"checked");
  if (result.checked <= 0) return {};
  std::set<fs::path> parents;
  for (auto& item : *inputs->as_array()) {
    auto name = str(item,"path"), saved = str(item,"stamp");
    if (!name || !saved || saved->empty() || !safe_input(root,*name,&parents) || stamp(root / paths::from_utf8(*name), false, &newest) != *saved) return {};
    result.inputs.push_back(*name);
  }
  for (auto& item : *findings->as_array()) {
    auto level = integer(item,"level");
    auto reason = str(item,"reason"), evidence = str(item,"evidence");
    if (level < 0 || level > 3 || !reason || !evidence || reason->empty() || reason->size() > 32 ||
        reason->find_first_not_of("abcdefghijklmnopqrstuvwxyz_") != reason->npos || evidence->size() > 150) return {};
    result.add(static_cast<C>(level), *reason, *evidence);
  }
  result.cached = true;
  return result;
}

void save(const fs::path& file, const fs::path& root, const std::string& id,
          const std::string& context, const CompatibilityReport& report) {
  if (report.inputs.size() > 1024 || report.checked <= 0 || report.findings.empty()) return;
  JsonValue doc = JsonValue::Object{{"schemaVersion", compatibility_cache_version}, {"rules", rules},
      {"id", id}, {"checked", report.checked}, {"context", context}};
  auto inputs = JsonValue::make_array(), findings = JsonValue::make_array();
  std::set<fs::path> parents;
  for (const auto& name : report.inputs) {
    if (!safe_input(root, name, &parents)) return;
    auto value = stamp(root / paths::from_utf8(name));
    if (value.empty()) return;
    inputs.push_back(JsonValue::Object{{"path", name}, {"stamp", value}});
  }
  for (auto& f : report.findings) findings.push_back(JsonValue::Object{
      {"level", static_cast<int>(f.level)}, {"reason", f.reason}, {"evidence", f.evidence}});
  doc.set("inputs", std::move(inputs));
  doc.set("findings", std::move(findings));
  auto bytes = doc.dump(false);
  if (bytes.size() <= max_bytes && !paths::write_file_atomic(file, bytes)) NXLOG_WARN("compat", "Cache write failed");
}

// Do not promote an optional DLL declaration to a blocker. Require an actual
// LoadError from the latest run of this game, during initialization, for an
// interface still present in the current pack. Never persist log text.
void recent_run(CompatibilityReport& report, const fs::path& log, const fs::path& root, CoreKind core, fs::file_time_type newest) {
  std::error_code ec;
  if (!fs::is_regular_file(fs::symlink_status(log, ec))) return;
  auto time = fs::last_write_time(log, ec);
  if (ec) return;
  if (report.cached && newest > time) return;
  if (!report.cached) for (const auto& name : report.inputs) {
    auto input = root / paths::from_utf8(name);
    if (!fs::is_regular_file(fs::symlink_status(input, ec))) continue;
    auto modified = fs::last_write_time(input, ec);
    if (!ec && modified > time) return;
  }
  std::ifstream in(log, std::ios::binary | std::ios::ate);
  if (!in || in.tellg() <= 0) return;
  auto n = std::min<std::streamoff>(in.tellg(), 65536);
  std::string tail(n, '\0');
  in.seekg(-n, std::ios::end);
  if (!in.read(tail.data(), n)) return;
  if (is_mvz_core(core)) {
    // Both runtimes append to the same log. A later failed launch supersedes
    // any earlier Scene_Map / Scene_Title, including one from the other core.
    auto session = tail.rfind("[INFO] jsc-mvz session start game=");
    const auto v8 = tail.rfind("[INFO] nxjs-mvz session start game=");
    if (session == tail.npos || (v8 != tail.npos && v8 > session)) session = v8;
    if (session == tail.npos) return;
    tail.erase(0, session);
    const std::string prefix_jsc = "[INFO] jsc-mvz session start game=" + paths::utf8(log.stem()) + " engine=";
    const std::string prefix_nxjs = "[INFO] nxjs-mvz session start game=" + paths::utf8(log.stem()) + " engine=";
    std::size_t banner_len = 0;
    if (tail.starts_with(prefix_jsc)) {
      banner_len = prefix_jsc.size();
    } else if (tail.starts_with(prefix_nxjs)) {
      banner_len = prefix_nxjs.size();
    } else {
      return;
    }
    const auto engine = tail.substr(banner_len, 4);
    if (engine != "rmmv" && engine != "rmmz") return;
    for (auto scene : {"Scene_Map", "Scene_Title"}) {
      if (tail.find(std::string(engine == "rmmz" ? "[INFO] MZ started " : "[INFO] MV started ") + scene) == tail.npos) continue;
      report.add(C::Clear, "reached", scene);
      break;
    }
    return;
  }
  auto pos = tail.rfind("---- mkxp-z session start (game=");
  if (pos == tail.npos) return;
  tail.erase(0, pos);
  if (!tail.starts_with("---- mkxp-z session start (game=" + paths::utf8(log.stem()) + ")")) return;
  // Archived or dynamically constructed calls can be absent from the static scan.
  for (bool failed : {true, false}) {
    const std::string_view prefix = failed ? "[Win32API] unsupported " : "[Win32API] declared ";
    for (size_t at = 0; (at = tail.find(prefix, at)) != tail.npos;) {
      at += prefix.size();
      auto end = tail.find_first_of(" \r\n", at);
      if (end == tail.npos || end - at > 129 || tail.compare(end, 11, " at script=") != 0) continue;
      auto label = tail.substr(at, end-at);
      auto sep = label.find(':');
      if (!sep || sep == label.npos || sep+1 == label.size() || label.find(':',sep+1) != label.npos ||
          label.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_.@-:?") != label.npos) continue;
      const bool wrapped = !failed && wrapped_rgss_call(label.substr(0,sep), label.substr(sep+1));
      label.insert(sep, ".dll");
      auto match = std::find_if(report.findings.begin(), report.findings.end(), [&](const Finding& f) {
        return f.evidence == label || f.evidence.starts_with(label + "  #");
      });
      if (match == report.findings.end()) {
        report.add(failed ? C::Limited : wrapped ? C::Clear : C::Unknown,
                   failed ? "observed" : wrapped ? "wrapped" : "declared", label);
      } else if (failed && match->level == C::Clear) {
        report.add(C::Limited, "observed", label);
      }
    }
  }
  if (tail.find("[RGSS] exception LoadError") == tail.npos || tail.find(":in `init'") == tail.npos ||
      tail.find("Shutting down.") == tail.npos) return;
  for (const auto& f : report.findings) {
    auto split = f.evidence.find(".dll:");
    if (split == f.evidence.npos || (f.reason != "windows" && f.reason != "missing" && f.reason != "observed")) continue;
    auto label = f.evidence.substr(0, f.evidence.find("  #"));
    label.erase(split, 4);
    if (tail.find("[RGSS] message " + label + " needs a Switch-compatible library") == tail.npos) continue;
    report.add(C::Blocked, "previous_failure", f.evidence);
    break;
  }
}
}  // namespace

CompatibilityReport check_compatibility(const LaunchManifest& m, bool rtp, const fs::path& sd, bool force) {
  const auto start = std::chrono::steady_clock::now();
  auto newest = fs::file_time_type::min();
  const auto& id = m.game.id;
  auto root = paths::from_utf8(m.game.content_root);
  auto core = sd / "cores" / paths::from_utf8(paths::core_nro_path(m.game.core)).filename();
  auto core_stamp = stamp(core, true);
  auto context = JsonValue(JsonValue::Array{m.game.content_root, m.game.exec_name, to_string(m.game.engine),
      to_string(m.game.core), core_stamp, m.core_options.mkxp.enable_win32_api_stubs, m.core_options.mvz.pretend_nwjs,
      m.core_options.mvz.renderer, rtp, m.assets.rtp_path, rtp && !m.assets.rtp_path.empty() && assets::is_rtp(paths::from_utf8(m.assets.rtp_path))}).dump(false);
  bool valid = !id.empty() && id.size() <= 128 && id.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_.-") == id.npos;
  auto file = sd / "cache/compatibility" / (valid ? id + ".json" : "invalid");
  bool cacheable = valid && !core_stamp.empty() && context.size() <= 4096 && safe_input(sd, "cache/compatibility/" + id + ".json") &&
                   safe_input(sd, "cache/compatibility/" + id + ".json.tmp");
  auto cached = cacheable && !force ? load(file, root, id, context, newest) : std::nullopt;
  auto report = cached ? std::move(*cached) : inspect_game(m, rtp);
  if (!cached && cacheable) save(file, root, id, context, report);
  if (valid && m.game.core != CoreKind::EasyRpg) recent_run(report, sd / "logs/games" / (id + ".log"), root, m.game.core, newest);
  report.finish();
  auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count();
  NXLOG_INFO("compat", "engine=%s cache=%s state=%d findings=%u inputs=%u elapsed_ms=%lld", std::string(to_string(m.game.engine)).c_str(),
             report.cached ? "hit" : "scan", int(report.status), unsigned(report.findings.size()), unsigned(report.inputs.size()), static_cast<long long>(ms));
  return report;
}
}  // namespace nxrpg::launcher

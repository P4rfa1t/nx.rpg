#include "storage_probe.hpp"

#include <array>
#include <fstream>
#include "nxrpg/engine_detector.hpp"
#include "nxrpg/json.hpp"
#include "nxrpg/installed_paths.hpp"
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <memory>
#include "nxrpg/encoding.hpp"
#include <string_view>
#include <utility>
#ifndef _WIN32
#include <dirent.h>
#include <unistd.h>
#include "../sd_io.h"
#else
#include <io.h>
#endif
#include "nxrpg/logger.hpp"
#include "nxrpg/paths.hpp"

namespace nxrpg::launcher {
namespace fs = std::filesystem;
namespace {
using namespace std::string_view_literals;
constexpr auto payload = "nx.rpg\0UTF-8: 中文 / 日本語"sv;
std::string hex_bytes(std::string_view bytes) {
  constexpr char digits[] = "0123456789abcdef";
  std::string out;
  out.reserve(bytes.size() * 2);
  for (unsigned char ch : bytes) {
    out += digits[ch >> 4];
    out += digits[ch & 15];
  }
  return out;
}

std::string path_info(std::string key, const fs::path& path) {
  const auto s = paths::utf8(path);
  return " " + key + "=\"" + s + "\" " + key + "_bytes=" + std::to_string(s.size()) +
         " " + key + "_hex=" + hex_bytes(s);
}

const char* category(int code) {
  switch (code) {
    case ENOENT: case ENOTDIR: return "not-found";
    case EEXIST: return "exists";
    case ENAMETOOLONG: case EILSEQ: case EINVAL: return "invalid-path";
    case EPERM: case EACCES: return "permission";
    case EROFS: return "read-only";
    case EBUSY: return "busy";
    case ENOSPC: return "no-space";
    default: return "other";
  }
}

struct Case {
  std::string key, directory, source, target;
};

// Each backend gets an independent, initially empty ASCII sandbox. In
// particular the file-only tests do not depend on Unicode mkdir succeeding.
struct Probe {
  const Case& test;
  bool native;
  std::string error;
  std::string log;

  bool record(const char* op, const fs::path& path, bool ok, int code = 0,
              const fs::path& to = {}, std::optional<unsigned> rc = {}) {
    log += "op=" + std::string(op) + (ok ? " status=OK" : " status=FAIL");
    if (rc.has_value()) {
      char fields[96];
      std::snprintf(fields, sizeof fields, " result=0x%x module=%u desc=%u mapped_errno=%d",
                    *rc, storage_diagnostics::module(*rc), storage_diagnostics::description(*rc), ok ? 0 : code);
      log += fields;
    } else {
      log += " result=NA module=NA desc=NA";
      if (!ok) log += " errno=" + std::to_string(code);
    }
    if (!ok) {
      log += " class=" + std::string(category(code));
      if (error.empty()) {
        char reason[80];
        if (rc) std::snprintf(reason, sizeof reason, "%s 0x%x", op, *rc);
        else std::snprintf(reason, sizeof reason, "%s (%d)", op, code);
        error = reason;
      }
    }
    log += path_info("src", path);
    if (!to.empty()) log += path_info("dst", to);
    log += '\n';
    return ok;
  }
#ifdef __SWITCH__
  bool result(const char* op, const fs::path& path, ::Result rc, const fs::path& to = {}) {
    const bool ok = sd_check(rc) == 0;
    return record(op, path, ok, ok ? 0 : errno, to, rc);
  }
  bool translate(const fs::path& path, FsFileSystem*& fs, char* buf) {
    if (!sd_translate(path.c_str(), &fs, buf)) {
      log += "op=translate result=NA" + path_info("src", path) + path_info("raw", buf) + "\n";
      return true;
    }
    return record("translate", path, false, errno);
  }
#endif
  bool change(const char* op, const fs::path& path, const fs::path& to = {}) {
    const std::string_view action(op);
#ifdef __SWITCH__
    if (native) {
      FsFileSystem* fs = nullptr;
      char src[FS_MAX_PATH]{}, dst[FS_MAX_PATH]{};
      if (!translate(path, fs, src)) return false;
      if (!to.empty()) {
        if (!translate(to, fs, dst)) return false;
        return result(op, path, fsFsRenameFile(fs, src, dst), to);
      }
      if (action == "mkdir") return result(op, path, fsFsCreateDirectory(fs, src));
      if (action == "rmdir") return result(op, path, fsFsDeleteDirectory(fs, src));
      return result(op, path, fsFsDeleteFile(fs, src));
    }
#endif
#ifdef _WIN32
    std::error_code ec;
    bool ok = true;
    if (!to.empty()) fs::rename(path, to, ec);
    else if (action == "mkdir") ok = fs::create_directory(path, ec);
    else ok = fs::remove(path, ec);
    return record(op, path, ok && !ec, ec.value(), to);
#else
    const int ret = !to.empty() ? ::rename(path.c_str(), to.c_str()) :
        action == "mkdir" ? ::mkdir(path.c_str(), 0777) :
        action == "rmdir" ? ::rmdir(path.c_str()) : ::unlink(path.c_str());
    return record(op, path, ret == 0, ret ? errno : 0, to);
#endif
  }

  bool list(const fs::path& path, bool directory, bool expected) {
    const auto parent = path.parent_path();
    const auto leaf = paths::utf8(path.filename());
    bool found = false;
    auto observe = [&](const std::string& actual) {
      log += "op=entry result=NA exact=" + std::to_string(actual == leaf) + " bytes=" +
             std::to_string(actual.size()) + " hex=" + hex_bytes(actual) + "\n";
      if (actual == leaf) found = true;
    };
#ifdef __SWITCH__
    if (native) {
      FsFileSystem* fs = nullptr;
      char raw[FS_MAX_PATH]{};
      FsDir dir{};
      if (!translate(parent, fs, raw) || !result("opendir", parent, fsFsOpenDirectory(fs, raw,
          directory ? FsDirOpenMode_ReadDirs : FsDirOpenMode_ReadFiles, &dir))) return false;
      bool ok = true;
      for (;;) {
        FsDirectoryEntry entry{};
        s64 n = 0;
        ok = result("readdir", parent, fsDirRead(&dir, &n, 1, &entry));
        if (!ok || !n) break;
        const auto len = strnlen(entry.name, sizeof entry.name);
        if (n != 1 || !len || len == sizeof entry.name) { ok = record("entry", parent, false, EILSEQ); break; }
        observe(std::string(entry.name, len));
      }
      fsDirClose(&dir);
      log += "op=closedir status=void result=NA" + path_info("src", parent) + "\n";
      if (!ok) return false;
    } else
#endif
    {
      (void)directory;
#ifdef _WIN32
      std::error_code ec;
      for (fs::directory_iterator it(parent, ec), end; !ec && it != end; it.increment(ec))
        observe(paths::utf8(it->path().filename()));
      if (ec) return record("readdir", parent, false, ec.value());
#else
      DIR* dir = ::opendir(parent.c_str());
      if (!record("opendir", parent, dir != nullptr, dir ? 0 : errno)) return false;
      int read_error = 0;
      for (;;) {
        errno = 0;
        const auto* entry = ::readdir(dir);
        if (!entry) { read_error = errno; break; }
        const std::string_view name(entry->d_name);
        if (name != "." && name != "..") observe(std::string(name));
      }
      const int close_error = ::closedir(dir) ? errno : 0;
      const bool read_ok = record("readdir", parent, !read_error, read_error);
      if (!record("closedir", parent, !close_error, close_error) || !read_ok) return false;
#endif
    }
    return record(expected ? "list" : "absent", path, found == expected, expected ? ENOENT : EEXIST);
  }

  bool file(const fs::path& path, bool write) {
    std::array<char, payload.size() + 1> data{};
    std::size_t count = 0;
    bool ok = true;
#ifdef __SWITCH__
    if (native) {
      FsFileSystem* fs = nullptr;
      char raw[FS_MAX_PATH]{};
      FsFile handle{};
      if (!translate(path, fs, raw)) return false;
      if (write && !result("create", path, fsFsCreateFile(fs, raw, payload.size(), 0))) return false;
      if (!result(write ? "open-write" : "open-read", path,
          fsFsOpenFile(fs, raw, write ? FsOpenMode_Write : FsOpenMode_Read, &handle))) return false;
      if (write) {
        ok = result("write", path, fsFileWrite(&handle, 0, payload.data(), payload.size(), FsWriteOption_None)) &&
             result("flush", path, fsFileFlush(&handle));
      } else {
        u64 got = 0;
        ok = result("read", path, fsFileRead(&handle, 0, data.data(), data.size(), FsReadOption_None, &got));
        count = got;
      }
      fsFileClose(&handle);
      log += "op=close status=void result=NA" + path_info("src", path) + "\n";
    } else
#endif
    {
#ifdef _WIN32
      auto* fp = _wfopen(path.c_str(), write ? L"wbx" : L"rb");
#else
      auto* fp = std::fopen(path.c_str(), write ? "wbx" : "rb");
#endif
      if (!record(write ? "open-write" : "open-read", path, fp != nullptr, fp ? 0 : errno)) return false;
      if (write) {
        errno = 0;
        const auto n = std::fwrite(payload.data(), 1, payload.size(), fp);
        ok = record("write", path, n == payload.size(), errno);
        if (ok) ok = flush(fp, path);
      } else {
        errno = 0;
        count = std::fread(data.data(), 1, data.size(), fp);
        ok = record("read", path, !std::ferror(fp), errno);
      }
      const int closed = std::fclose(fp);
      ok = record("close", path, !closed, closed ? errno : 0) && ok;
    }
    return ok && (write || record("compare", path, std::string_view(data.data(), count) == payload, EIO));
  }
  bool flush(std::FILE* fp, const fs::path& path) {
    const int flushed = std::fflush(fp);
    if (!record("flush", path, !flushed, flushed ? errno : 0)) return false;
#ifdef _WIN32
    int ret = _commit(_fileno(fp));
#else
    int ret = ::fsync(fileno(fp));
#endif
    return record("sync", path, !ret, ret ? errno : 0);
  }
  void compare_translation(const fs::path& path) {
#ifdef __SWITCH__
    char native_path[FS_MAX_PATH]{}, dev_path[FS_MAX_PATH]{};
    FsFileSystem *device = nullptr, *devoptab = nullptr;
    const int packed = sd_translate(path.c_str(), &device, native_path);
    const int packed_errno = packed ? errno : 0;
    const int translated = fsdevTranslatePath(path.c_str(), &devoptab, dev_path);
    const int translated_errno = translated ? errno : 0;
    const bool exact = !packed && !translated && device == devoptab &&
                       std::memcmp(native_path, dev_path, FS_MAX_PATH) == 0;
    log += "op=path-check result=NA exact=" + std::to_string(exact) +
           " native_errno=" + std::to_string(packed_errno) + " dev_errno=" + std::to_string(translated_errno) +
           path_info("src", path) + path_info("native", native_path) + path_info("dev", dev_path) + "\n";
#else
    (void)path;
#endif
  }
  void run(const fs::path& sandbox) {
    if (!change("mkdir", sandbox)) return;
    const auto dir = test.directory.empty() ? sandbox : sandbox / paths::from_utf8(test.directory);
    const auto source = dir / paths::from_utf8(test.source);
    const auto target = dir / paths::from_utf8(test.target);
    compare_translation(dir);
    compare_translation(source);
    compare_translation(target);
    if (dir != sandbox) {
      const bool created = change("mkdir", dir);
      const bool visible = list(dir, true, created);
      if (!created || !visible) return;
    }
    if (!file(source, true)) {
      // Only clean a known, exclusively created file after a failed flush.
      // An unexpected or invisible entry is evidence to preserve.
      if ((error.starts_with("sync") || error.starts_with("flush")) && list(source, false, true)) {
        if (change("delete", source) && (dir == sandbox || change("rmdir", dir))) change("rmdir", sandbox);
      } else if (!error.starts_with("sync") && !error.starts_with("flush")) {
        list(source, false, false);
      }
      return;
    }
    const bool visible = list(source, false, true);
    if (!file(source, false) || !visible) return;
    if (!change("rename", source, target)) {
      list(source, false, true);
      list(target, false, false);
      return;
    }
    if (!list(source, false, false) || !list(target, false, true) || !file(target, false) ||
        !change("delete", target) || !list(target, false, false)) return;
    if (dir != sandbox && (!change("rmdir", dir) || !list(dir, true, false))) return;
    change("rmdir", sandbox);
  }
};
}  // namespace

// Independent, exclusively created boxes. Never recursively remove a box
// after a failed lookup, enumeration or readback.
std::string probe_install_names(const fs::path& sandbox, const std::string& sample) {
  const Case cases[] = {{"zh", "中文目录", "中文文件", "改名文件"},
                        {"ja", "かなフォルダ", "テスト", "リネーム"},
                        {"leaf", "", sample, "renamed.bin"}};
  std::string failure;
  for (const auto& test : cases) {
    if (test.source.empty() || (test.key == "leaf" && !failure.empty())) continue;
#ifdef __SWITCH__
    constexpr bool native = true;
#else
    constexpr bool native = false;
#endif
    const auto box = sandbox.parent_path() / (sandbox.filename().string() + "-" + test.key);
    Probe probe{test, native, {}, {}};
    probe.run(box);
    if (!probe.error.empty()) {
      NXLOG_WARN("zip", "Unicode preflight %s failed: %s box=%s\n%s", test.key.c_str(),
                 probe.error.c_str(), paths::utf8(box).c_str(), probe.log.c_str());
      failure = test.key + ":" + probe.error;
      break;
    }
  }
  return failure;
}

bool prior_name_failure(const fs::path& root) {
  std::error_code ec;
  if (fs::is_regular_file(fs::symlink_status(root / "cache/unicode-probe.failed", ec))) return true;
  ec.clear();
  for (fs::directory_iterator it(root, ec), end; !ec && it != end; it.increment(ec)) {
    const auto name = paths::utf8(it->path().filename());
    constexpr std::string_view prefix = ".nxrpg-check-";
    if (name.starts_with(prefix) && name.size() > prefix.size() &&
        name.find_first_not_of("0123456789", prefix.size()) == name.npos &&
        fs::is_directory(it->symlink_status(ec))) {
      // Probe only the ASCII sandbox names. Never enumerate or remove their contents.
      for (const auto* api : {"std-", "fs-"}) {
        for (const auto* key : {"to_zh", "to_ja", "zh_file", "ja_file", "zh_dir", "ja_dir", "mixed"}) {
          std::error_code status_error;
          if (fs::is_directory(fs::symlink_status(it->path() / (std::string(api) + key), status_error))) return true;
        }
      }
    }
    if (!name.starts_with(".nxp-")) continue;
    auto dash = name.find('-', 5);
    if (dash == name.npos || dash == 5 || name.find_first_not_of("0123456789", 5) != dash) continue;
    const auto suffix = name.substr(dash);
    if ((suffix == "-zh" || suffix == "-ja" || suffix == "-leaf") && fs::is_directory(it->symlink_status(ec))) return true;
  }
  return false;
}

// Read only the private aliases in published MV/MZ layouts. This confirms
// storage access, never gameplay or the ability to decode a specific asset.
static bool verify_aliases(const fs::path& folder, const fs::path& file) {
  std::error_code ec;
  const auto size = fs::file_size(file, ec);
  if (ec || !size || size > 8*1024*1024) return false;
  std::string text(size, '\0');
  if (!std::ifstream(file, std::ios::binary).read(text.data(), size)) return false;
  const auto doc = JsonValue::parse(text);
  if (!doc || !doc->as_object() || doc->as_object()->size() != 3 ||
      !doc->find("title") || !doc->find("title")->as_string() ||
      !doc->find("schemaVersion") || doc->find("schemaVersion")->as_int64() != 1 ||
      !doc->find("entries") || !doc->find("entries")->as_array()) return false;
  InstalledPaths paths_map;
  const auto store = folder / ".nxrpg-data";
  const auto& entries = *doc->find("entries")->as_array();
  if (!entries.empty() && !fs::is_directory(fs::symlink_status(store, ec))) return false;
  for (const auto& row : entries) {
    const auto* pair = row.as_array();
    if (!pair || pair->size() != 2 || !(*pair)[0].as_string() || !(*pair)[1].as_string()) return false;
    const auto& alias = *(*pair)[1].as_string();
    if (!paths_map.add(*(*pair)[0].as_string(), alias)) return false;
    const auto target = store / alias;
    const auto type = fs::symlink_status(target, ec);
    if (ec) return false;
    if (alias.front() == 'd') {
      if (!fs::is_directory(type)) return false;
    } else {
      if (!fs::is_regular_file(type)) return false;
      std::ifstream input(target, std::ios::binary);
      if (!input || (fs::file_size(target, ec) && input.get() == EOF) || ec) return false;
    }
  }
  return true;
}

static void inspect_maps(const fs::path& games, ZipInstallService::StorageReport& report) {
  std::error_code ec;
  if (!fs::is_directory(games, ec)) return;
  for (fs::directory_iterator it(games, ec), end; !ec && it != end; it.increment(ec)) {
    const auto& folder = it->path();
    std::error_code err;
    if (!fs::is_directory(it->symlink_status(err)) || EngineDetector::install_in_progress(folder)) continue;
    const auto meta = folder / ".nxrpg-paths.json";
    const bool present = fs::is_regular_file(fs::symlink_status(meta, err));
    if (!present && !fs::is_directory(fs::symlink_status(folder / ".nxrpg-data", err))) continue;
    const auto game = EngineDetector::inspect_directory(folder, {});
    if (!game || (game->engine != EngineKind::Rmmv && game->engine != EngineKind::Rmmz)) continue;
    if (present && verify_aliases(folder, meta)) ++report.mapped_games;
    else ++report.invalid_maps;
  }
  if (ec) ++report.invalid_maps;
}

ZipInstallService::StorageReport probe_storage(const fs::path& root, bool skip_unicode) {
  ZipInstallService::StorageReport report;
#ifdef __SWITCH__
  report.has_native = true;
#endif
  report.skipped_unicode = skip_unicode;
  inspect_maps(root.parent_path() / "games", report);
  const std::string long_name(200, 'a');
  const Case cases[] = {
      {"ascii", "English", "sample.txt", "renamed.txt"},
      {"to_zh", "", "sample.txt", "中文.txt"},
      {"to_ja", "", "sample.txt", "かな.txt"},
      {"zh_file", "", "中文文件", "改名文件"},
      {"ja_file", "", "かなかな", "カタカナ"},
      {"zh_dir", "中文目录", "中文文件", "新文件"},
      {"ja_dir", "かなフォルダ", "テスト", "リネーム"},
      {"short", "", "a", "b"},
      {"long", "", long_name + ".txt", long_name + "-2.txt"},
      {"symbols", "A & B (2)", "a ~ b + #1.txt", "c - d [2].txt"},
      {"mixed", "音乐 ~测试~", "画像 - コピー.png", "校验 - リネーム.bin"},
  };
  bool stop_unicode = skip_unicode;
  for (const auto& test : cases) {
    const bool unicode = test.key != "ascii" && test.key != "short" && test.key != "symbols" && test.key != "long";
    if (stop_unicode && unicode) continue;
    ZipInstallService::StorageRow row{test.key, {}, {}};
    for (int i = 0; i <= int(report.has_native); ++i) {
      Probe probe{test, i != 0, {}, {}};
      const auto box = root / ((i ? "fs-" : "std-") + test.key);
      try { probe.run(box); } catch (const std::exception& e) { probe.error = "exception"; probe.log += e.what(); }
      (i ? row.native : row.standard) = probe.error;
      NXLOG_INFO("sd-check", "case=%s api=%s status=%s\n%s", test.key.c_str(), i ? "native" : "standard",
                 probe.error.empty() ? "PASS" : probe.error.c_str(), probe.log.c_str());
      if (unicode && !probe.error.empty()) {
        stop_unicode = true;
        if (!i && report.has_native) row.native = "skipped";
        NXLOG_WARN("sd-check", "Unicode probe stopped at %s", paths::utf8(box).c_str());
        break;
      }
    }
    report.rows.push_back(std::move(row));
  }
  return report;
}
}  // namespace nxrpg::launcher

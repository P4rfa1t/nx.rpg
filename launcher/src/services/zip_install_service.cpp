#include "launcher/services/zip_install_service.hpp"
#include "nxrpg/encoding.hpp"
#include "game_title.hpp"
#include "mvz_paths.hpp"
#include "storage_probe.hpp"
#ifndef _WIN32
#include "../sd_io.h"
#endif

#include <algorithm>
#include <array>
#include <condition_variable>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <limits>
#include <memory>
#include <map>
#include <set>
#include <string_view>
#include <unordered_set>
#include <utility>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <io.h>
#include <windows.h>
#else
#include <fcntl.h>
#include <unistd.h>
#endif

#ifdef __SWITCH__
#include <switch.h>
#endif

#include <archive.h>
#include <archive_entry.h>
#include <locale.h>
#include <minizip/unzip.h>

#include "launcher/services/config_service.hpp"
#include "nxrpg/engine_detector.hpp"
#include "nxrpg/json.hpp"
#include "nxrpg/logger.hpp"
#include "nxrpg/paths.hpp"

namespace nxrpg::launcher {
namespace fs = std::filesystem;
namespace {

using Result = ZipInstallService::Result;
using Clock = std::chrono::steady_clock;

std::string ascii_lower(std::string text) {
  for (char& ch : text) {
    if (ch >= 'A' && ch <= 'Z') ch += 'a' - 'A';
  }
  return text;
}

bool reserved_device(std::string_view name) {
  // A DOS device name is not a regular file even when it has an extension.
  auto base = name.substr(0, name.find('.'));
  while (!base.empty() && base.back() == ' ') base.remove_suffix(1);
  const auto lower = ascii_lower(std::string(base));
  if (lower == "con" || lower == "prn" || lower == "aux" || lower == "nul" ||
      (lower.size() == 4 && (lower.starts_with("com") || lower.starts_with("lpt")) &&
       lower[3] >= '1' && lower[3] <= '9')) {
    return true;
  }
  return false;
}

bool valid_component(std::string_view name) {
  if (name.empty() || name.back() == '.' || name.back() == ' ') return false;
#ifdef _WIN32
  if (reserved_device(name)) return false;
#endif
  return std::none_of(name.begin(), name.end(), [](unsigned char ch) {
    return ch < 32 || std::string_view("<>:\"/\\|?*").find(ch) != std::string_view::npos;
  });
}

bool valid_archive_name(const fs::path& name) {
  const auto ext = ascii_lower(nxrpg::paths::utf8(name.extension()));
  return (ext == ".zip" || ext == ".rar" || ext == ".7z") && name == name.filename() &&
         nxrpg::paths::utf8(name).front() != '.' && valid_component(nxrpg::paths::utf8(name)) && valid_component(nxrpg::paths::utf8(name.stem()));
}

struct FileStamp {
  std::int64_t size;
  std::string mtime;
  bool operator==(const FileStamp&) const = default;
};

std::optional<FileStamp> archive_stamp(const fs::path& path) {
  std::error_code ec;
  if (!fs::is_regular_file(fs::symlink_status(path, ec))) return std::nullopt;
  const auto size = fs::file_size(path, ec);
  if (ec || size > std::numeric_limits<std::int64_t>::max()) return std::nullopt;
  const auto time = fs::last_write_time(path, ec);
  if (ec) return std::nullopt;
#ifdef _WIN32
  const auto ticks = time.time_since_epoch().count();
  if (ticks < std::numeric_limits<std::int64_t>::min() || ticks > std::numeric_limits<std::int64_t>::max())
    return std::nullopt;
  return FileStamp{static_cast<std::int64_t>(size), std::to_string(static_cast<std::int64_t>(ticks))};
#else
  return FileStamp{static_cast<std::int64_t>(size), std::to_string(time.time_since_epoch().count())};
#endif
}

bool unlink_file(const fs::path& path) {
#ifdef _WIN32
  return _wunlink(path.c_str()) == 0;
#else
  return sd_remove(path.c_str(), false, false) == 0;
#endif
}

bool flush_file(std::FILE* file) {
  if (std::fflush(file) != 0) return false;
#ifdef _WIN32
  return _commit(_fileno(file)) == 0;
#else
  return fsync(fileno(file)) == 0;
#endif
}

#if !defined(_WIN32) && !defined(__SWITCH__)
bool sync_directory(const fs::path& path) {
  const int fd = open(path.c_str(), O_RDONLY | O_DIRECTORY);
  if (fd < 0) return false;
  const bool synced = fsync(fd) == 0;
  close(fd);
  return synced;
}
#endif

bool commit_installed_game(const fs::path& directory) {
#ifdef __SWITCH__
  FsFileSystem* device = nullptr;
  char path[FS_MAX_PATH];
  if (sd_translate(directory.c_str(), &device, path) != 0 || !device) return false;
  const auto result = fsFsCommit(device);
  if (R_FAILED(result)) {
    NXLOG_WARN("zip", "SD commit before archive cleanup failed: 0x%x", static_cast<unsigned>(result));
    return false;
  }
  return true;
#elif defined(_WIN32)
  // Each output file was committed before publication.
  (void)directory;
  return true;
#else
  std::error_code ec;
  for (fs::recursive_directory_iterator it(directory, ec), end; !ec && it != end; it.increment(ec)) {
    if (fs::is_directory(it->symlink_status(ec)) && !sync_directory(it->path())) return false;
    if (ec) return false;
  }
  return !ec && sync_directory(directory) && sync_directory(directory.parent_path());
#endif
}

fs::path receipt_path(const fs::path& root, const std::string& game_id) {
  return root / "cache" / "zip-installs" / (game_id + ".json");
}

std::optional<ZipInstallService::InstalledGame> installed_game(
    const fs::path& root, const fs::path& name, const fs::path& installed_folder) {
  const fs::path games = root / "games";
  const auto folder = nxrpg::paths::utf8(installed_folder);
  const auto id = EngineDetector::compute_game_id(folder);
  std::error_code ec;
  if (!fs::is_directory(fs::symlink_status(games / installed_folder, ec)) ||
      EngineDetector::install_in_progress(games / installed_folder)) return std::nullopt;
  const auto record = receipt_path(root, id);
  if (!fs::is_regular_file(fs::symlink_status(record, ec)) ||
      fs::file_size(record, ec) > 16 * 1024 || ec) return std::nullopt;
  std::ifstream in(record, std::ios::binary);
  if (!in) return std::nullopt;
  const auto receipt = JsonValue::parse(std::string(std::istreambuf_iterator<char>(in), {}));
  if (!receipt || !receipt->is_object()) return std::nullopt;
  const auto prop_string = [&](std::string_view key) -> const std::string* {
    const auto* field = receipt->find(key);
    return field ? field->as_string() : nullptr;
  };
  const auto* version = receipt->find("schemaVersion");
  const auto* archive = prop_string("archive");
  const auto* mtime = prop_string("archiveMtime");
  const auto* size = receipt->find("archiveSize");
  const auto* title = prop_string("title");
  const auto* engine_name = prop_string("engine");
  if (!version || version->as_int64() != 1 || !archive || *archive != nxrpg::paths::utf8(name) ||
      !mtime || !size || !title || !engine_name) return std::nullopt;
  const auto engine = parse_engine_kind(*engine_name);
  if (!engine || *engine == EngineKind::Unknown) return std::nullopt;
  const auto stamp = archive_stamp(games / name);
  if (!stamp || size->as_int64() != stamp->size || *mtime != stamp->mtime) return std::nullopt;
  return ZipInstallService::InstalledGame{id, folder, *title, *engine};
}

std::optional<fs::path> relative_entry_path(std::string name, bool directory) {
  std::replace(name.begin(), name.end(), '\\', '/');
  if (directory && !name.empty() && name.back() == '/') name.pop_back();
  fs::path path;
  std::string_view remaining = name;
  while (true) {
    const auto slash = remaining.find('/');
    const auto component = remaining.substr(0, slash);
    const auto key = ascii_lower(std::string(component));
    if (!valid_component(component) || key == EngineDetector::install_marker || key == ".nxrpg-write" ||
        key == ".nxrpg-title" || key == ".nxrpg-title.tmp" || key == MvzPaths::metadata || key == MvzPaths::store || key == ".nxrpg-paths.json.tmp" || key == ".nxrpg-extras")
      return std::nullopt;
    path /= nxrpg::paths::from_utf8(component);
    if (slash == std::string_view::npos) return path;
    remaining.remove_prefix(slash + 1);
  }
}

std::optional<std::uint64_t> free_space_at(const fs::path& path) {
  std::error_code ec;
  const auto space = fs::space(path, ec);
  if (ec || space.available == static_cast<std::uintmax_t>(-1)) return std::nullopt;
  return space.available;
}

bool make_dir(const fs::path& path, std::error_code& ec) {
#ifdef _WIN32
  return fs::create_directory(path, ec);
#else
  ec.clear();
  if (sd_mkdir(path.c_str())) {
    ec = {errno, std::generic_category()};
    return false;
  }
  return true;
#endif
}

bool remove_dir(const fs::path& path, std::error_code& ec) {
#ifdef _WIN32
  return fs::remove(path, ec);
#else
  ec.clear();
  if (sd_remove(path.c_str(), true, false)) {
    ec = {errno, std::generic_category()};
    return false;
  }
  return true;
#endif
}

void move_entry(const fs::path& from, const fs::path& to, std::error_code& ec) {
#ifdef _WIN32
  fs::rename(from, to, ec);
#else
  ec.clear();
  if (sd_rename(from.c_str(), to.c_str())) ec = {errno, std::generic_category()};
#endif
}

Result path_occupancy(const fs::path& path) {
#ifdef __SWITCH__
  if (sd_kind(path.c_str()) >= 0) return Result::DestinationExists;
  return errno == ENOENT ? Result::Idle : Result::IoError;
#else
  std::error_code ec;
  const auto state = fs::symlink_status(path, ec);
  if (fs::exists(state)) return Result::DestinationExists;
  if (ec && ec != std::errc::no_such_file_or_directory) return Result::IoError;
  return Result::Idle;
#endif
}

// Check both the filesystem's comparison and ASCII case on case-sensitive hosts.
Result destination_status(const fs::path& destination) {
  if (const auto status = path_occupancy(destination); status != Result::Idle) return status;
  const auto name = ascii_lower(nxrpg::paths::utf8(destination.filename()));
  std::error_code ec;
  for (fs::directory_iterator it(destination.parent_path(), ec), end; !ec && it != end; it.increment(ec)) {
    if (ascii_lower(nxrpg::paths::utf8(it->path().filename())) == name) return Result::DestinationExists;
  }
  return ec ? Result::IoError : Result::Idle;
}

// Legacy failures may have lost their marker. Never adopt such a tree.
// A separate install gets a new path-derived ID and cannot inherit old saves.
bool safe_folder(std::string_view value) {
  return !value.empty() && value != "__MACOSX" && value.size() <= 240 && value.front() != '.' && value.front() != ' ' &&
         encoding::is_valid_utf8(value) && !reserved_device(value) && valid_component(value);
}

// swkbd limits text in UTF-16 units, the filesystem limits UTF-8 bytes.
std::string limit_folder(std::string_view value, std::size_t units) {
  std::size_t n = 0;
  while (n < value.size()) {
    const auto lead = static_cast<unsigned char>(value[n]);
    const std::size_t width = lead < 128 ? 1 : lead < 224 ? 2 : lead < 240 ? 3 : 4;
    const unsigned cost = width == 4 ? 2 : 1;
    if (units < cost || n + width > 240) break;
    units -= cost;
    n += width;
  }
  return std::string(value.substr(0, n));
}

std::string clean_title(std::string title) {
  if (!encoding::is_valid_utf8(title)) return {};
  for (char& c : title) {
    if (static_cast<unsigned char>(c) < 32 || std::string_view("<>:\"/\\|?*").find(c) != title.npos) c = ' ';
  }
  title.erase(0, title.find_first_not_of(" ."));
  title = limit_folder(title, 63);
  title.erase(title.find_last_not_of(" .") + 1);
  if (title.empty()) return {};
  if (reserved_device(title) || title == "__MACOSX") title = "_" + limit_folder(title, 62);
  return title;
}

fs::path separate_folder(const fs::path& name, unsigned number = 2) {
  auto stem = paths::utf8(name.stem());
  // Keep the suggestion within the keyboard's 63 UTF-16 unit limit.
  while (stem.size() > 56 || !encoding::is_valid_utf8(stem)) {
    if (stem.empty()) break;
    stem.pop_back();
  }
  return paths::from_utf8(stem + " (" + std::to_string(number) + ")");
}

// Only issue a retry token for the original archive and its exact destination.
// Old empty markers and directories without a token never authorize removal.
std::string install_token(const fs::path& name, const fs::path& folder, const FileStamp& stamp) {
  return "nx.rpg-install-v1\n" + paths::utf8(name) + "\n" + paths::utf8(folder) + "\n" +
         std::to_string(stamp.size) + "\n" + stamp.mtime + "\n";
}

std::string verified_token(const fs::path& source, const fs::path& destination) {
  const auto stamp = archive_stamp(source);
  std::error_code ec;
  const auto marker = destination / EngineDetector::install_marker;
  if (!stamp || !fs::is_directory(fs::symlink_status(destination, ec)) ||
      !fs::is_regular_file(fs::symlink_status(marker, ec))) return {};
  auto expected = install_token(source.filename(), destination.filename(), *stamp);
  const auto length = fs::file_size(marker, ec);
  if (ec) return {};
  if (length != expected.size()) expected += "mapped-v1\n";
  if (length != expected.size()) return {};
  std::ifstream in(marker, std::ios::binary);
  std::string actual(expected.size(), '\0');
  if (!in.read(actual.data(), actual.size()) || actual != expected) return {};
  const auto id = EngineDetector::compute_game_id(paths::utf8(destination.filename()));
  const auto root = source.parent_path().parent_path();
  if (path_occupancy(root / "saves" / id) != Result::Idle ||
      path_occupancy(receipt_path(root, id)) != Result::Idle) return {};
  return expected;
}

using ExpectedTree = std::map<fs::path, std::optional<std::uint64_t>>;

// Enumerate before removing anything. Never follow links, including the root.
// Keep the marker until all children are gone, even on a partial cleanup.
bool clean_install(const fs::path& root, const std::string& token, std::string& error,
                   const ExpectedTree* expected = nullptr) {
  std::error_code ec;
  const auto marker = root / EngineDetector::install_marker;
  const auto fail = [&](const fs::path& path, int code) {
    error = "errno=" + std::to_string(code);
#ifdef __SWITCH__
    const auto rc = code == EINVAL ? 0u : sd_result();
    if (rc) {
      char native[24];
      std::snprintf(native, sizeof native, " rc=0x%x", rc);
      error += native;
    }
    sd_report("zip", "cleanup", path.c_str(), code, rc);
    sd_compare(path.c_str(), true);
#endif
    error += "  " + paths::utf8(path.lexically_relative(root.parent_path()));
    return false;
  };
#ifdef __SWITCH__
  const int root_kind = sd_kind(root.c_str());
  if (root_kind != 1) return fail(root, root_kind < 0 ? errno : ENOTDIR);
#else
  if (!fs::is_directory(fs::symlink_status(root, ec))) return fail(root, ec ? ec.value() : ENOTDIR);
#endif
  std::vector<fs::path> dirs{root}, files;
  bool marked = false;
  auto accept = [&](const fs::path& path, bool directory, std::uint64_t size) {
    if (path == marker) {
      if (directory) return fail(path, EINVAL);
      marked = true;
      return true;
    }
    if (expected) {
      const auto found = expected->find(path.lexically_relative(root));
      if (found == expected->end() || directory == found->second.has_value() ||
          (!directory && size > *found->second)) return fail(path, EINVAL);
    }
    (directory ? dirs : files).push_back(path);
    return true;
  };
  for (std::size_t i = 0; i < dirs.size(); ++i) {
    const auto parent = dirs[i]; // adding children may reallocate dirs
#ifdef __SWITCH__
    std::unique_ptr<SdDir, decltype(&sd_dir_close)> dir(sd_dir_open(parent.c_str()), sd_dir_close);
    if (!dir) return fail(parent, errno);
    SdEntry entry{};
    int next;
    while ((next = sd_dir_next(dir.get(), &entry)) > 0) {
      if (!encoding::is_valid_utf8(entry.name)) return fail(parent, EILSEQ);
      const auto path = parent / entry.name;
      // Do not act on a name that the filesystem cannot resolve back to the same type.
      if (!encoding::is_pure_ascii(entry.name)) {
        const int type = sd_kind(path.c_str());
        if (type != int(entry.directory)) return fail(path, type < 0 ? errno : EIO);
      }
      if (!accept(path, entry.directory, entry.size)) return false;
    }
    if (next < 0) return fail(parent, errno);
#else
    for (fs::directory_iterator it(parent, ec), end; !ec && it != end; it.increment(ec)) {
      const auto type = it->symlink_status(ec);
      if (ec) return fail(it->path(), ec.value());
      if (!fs::is_directory(type) && !fs::is_regular_file(type)) return fail(it->path(), EINVAL);
      const auto size = expected && fs::is_regular_file(type) ? it->file_size(ec) : 0;
      if (ec) return fail(it->path(), ec.value());
      if (!accept(it->path(), fs::is_directory(type), size)) return false;
    }
    if (ec) return fail(parent, ec.value());
#endif
  }
  if (expected && !marked) return fail(marker, ENOENT);
  for (const auto& path : files) if (!unlink_file(path)) return fail(path, errno);
  for (auto it = dirs.rbegin(); it != dirs.rend() - 1; ++it)
    if (!remove_dir(*it, ec)) return fail(*it, ec ? ec.value() : ENOENT);
  if (marked && !unlink_file(marker)) return fail(marker, errno);
  if (remove_dir(root, ec)) return true;
  const int code = ec.value();
  // An empty directory cannot be removed with the marker inside it.
  // Restore the marker exclusively if the final rmdir failed.
  if (marked && fs::is_directory(fs::symlink_status(root, ec))) {
#ifdef _WIN32
    auto* flag = _wfopen(marker.c_str(), L"wbx");
#else
    auto* flag = std::fopen(marker.c_str(), "wbx");
#endif
    if (flag) {
      const bool wrote = std::fwrite(token.data(), 1, token.size(), flag) == token.size();
      const bool synced = wrote && flush_file(flag);
      if (std::fclose(flag) || !synced) return fail(marker, EIO);
    } else return fail(marker, errno);
  }
  return fail(root, code);
}

struct InstallDirectory {
  const fs::path& path;
  const std::string& token;
  std::string& error;
  bool published = false;
  ~InstallDirectory() {
    if (published) return;
    try {
      if (clean_install(path, token, error)) return;
      NXLOG_ERROR("zip", "Incomplete cleanup: %s", error.c_str());
    } catch (...) {
      NXLOG_ERROR("zip", "Cleanup interrupted");
      error = "cleanup";
    }
  }
};

#ifdef _WIN32
voidpf ZCALLBACK open_zip_wide(voidpf, const void* filename, int mode) {
  if ((mode & ZLIB_FILEFUNC_MODE_READWRITEFILTER) != ZLIB_FILEFUNC_MODE_READ) return nullptr;
  return _wfopen(static_cast<const wchar_t*>(filename), L"rb");
}
#endif

unzFile open_zip(const fs::path& source) {
#ifdef _WIN32
  zlib_filefunc64_def callbacks{};
  fill_fopen64_filefunc(&callbacks);
  callbacks.zopen64_file = open_zip_wide;
  return unzOpen2_64(source.c_str(), &callbacks);
#else
  return unzOpen64(source.c_str());
#endif
}

struct ZipArchive {
  unzFile handle;
  ~ZipArchive() { if (handle) close(); }
  int close() { return unzClose(std::exchange(handle, nullptr)); }
};

struct ArchiveEntry {
  fs::path path;
  std::uint64_t size;
  bool directory;
};

Result read_entry(unzFile archive, ArchiveEntry& entry) {
  unz_file_info64 info{};
  // Most names fit in one metadata read. Retry only for long paths.
  std::array<char, 512> short_name;
  if (unzGetCurrentFileInfo64(archive, &info, short_name.data(), short_name.size(), nullptr, 0, nullptr, 0) != UNZ_OK) {
    return Result::InvalidZip;
  }
  std::string name;
  if (info.size_filename < short_name.size()) {
    name.assign(short_name.data(), info.size_filename);
  } else {
    name.resize(info.size_filename + 1);
    if (unzGetCurrentFileInfo64(archive, &info, name.data(), name.size(), nullptr, 0, nullptr, 0) != UNZ_OK ||
        info.size_filename >= name.size()) return Result::InvalidZip;
    name.resize(info.size_filename);
  }
  // Info-ZIP Unicode Path (0x7075). Even a legacy name that parses as
  // UTF-8 may decode to the wrong characters. Check the original bytes first.
  bool unicode_field = false;
  if (!(info.flag & 0x800U) && info.size_file_extra) {
    std::vector<unsigned char> extra(info.size_file_extra);
    if (unzGetCurrentFileInfo64(archive, &info, nullptr, 0, extra.data(), extra.size(), nullptr, 0) != UNZ_OK)
      return Result::InvalidZip;
    const auto word = [](const unsigned char* p) -> std::uint32_t { return p[0] | (p[1] << 8); };
    for (std::size_t pos = 0; pos + 4 <= extra.size();) {
      const auto tag = word(extra.data() + pos);
      const auto length = word(extra.data() + pos + 2);
      pos += 4;
      if (length > extra.size() - pos) return Result::InvalidZip;
      const auto* field = extra.data() + pos;
      pos += length;
      if (tag != 0x7075 || length <= 5 || field[0] != 1) continue;
      unicode_field = true;
      const auto expected = word(field + 1) | (word(field + 3) << 16);
      if (crc32(0, reinterpret_cast<const Bytef*>(name.data()), static_cast<uInt>(name.size())) != expected) continue;
      name.assign(reinterpret_cast<const char*>(field + 5), length - 5);
      break;
    }
  }
  if (!encoding::is_valid_utf8(name)) {
    // Never reinterpret a declared UTF-8 name or a corrupt Unicode override.
    if ((info.flag & 0x800U) || unicode_field) return Result::InvalidZip;
    name = encoding::decode_to_utf8(name, TextEncoding::Gbk);
    if (name.find("\xef\xbf\xbd") != std::string::npos || !encoding::is_valid_utf8(name))
      return Result::InvalidZip;
  }
  const auto unix_type = (info.external_fa >> 16) & 0170000;
  if (unix_type && unix_type != 0100000 && unix_type != 0040000) return Result::UnsafeEntry;
  const bool directory = unix_type == 0040000 || (info.external_fa & 0x10) ||
                         (!name.empty() && (name.back() == '/' || name.back() == '\\'));
  auto path = relative_entry_path(std::move(name), directory);
  if (!path) return Result::UnsafeEntry;
  if ((info.flag & 1U) || info.disk_num_start ||
      (info.compression_method != 0 && info.compression_method != Z_DEFLATED) ||
      (directory && (info.uncompressed_size != 0 || info.crc != 0))) return Result::InvalidZip;
  entry = {std::move(*path), info.uncompressed_size, directory};
  return Result::Idle;
}

// A transfer may leave only punctuation in the filename. Show the first
// directory as a hint only. Never use it as the archive path or save ID.
std::string folder_hint(const fs::path& source) {
  if (ascii_lower(nxrpg::paths::utf8(source.extension())) != ".zip" ||
      nxrpg::paths::utf8(source.stem()).find_first_not_of(" ()[]_-.") != std::string::npos) return {};
  ZipArchive zip{open_zip(source)};
  ArchiveEntry first{};
  if (!zip.handle || unzGoToFirstFile(zip.handle) != UNZ_OK ||
      read_entry(zip.handle, first) != Result::Idle || !first.directory || first.path.has_parent_path()) return {};
  auto hint = nxrpg::paths::utf8(first.path);
  if (hint.size() > 255 || !encoding::is_valid_utf8(hint)) return {};
  return hint;
}

// libarchive can reach a normal end-of-archive at the end of one RAR volume.
// Refuse volume sets up front so an incomplete game cannot be published.
bool single_rar(const fs::path& source) {
  std::ifstream input(source, std::ios::binary);
  char signature[8]{};
  if (!input.read(signature, sizeof signature) || std::string_view(signature, 6) != "Rar!\x1a\x07") return false;
  if (signature[6] == 0) {
    input.seekg(9);  // RAR 4 main header type, followed by little-endian flags.
    return input.get() == 0x73 && (input.get() & 1) == 0;
  }
  if (signature[6] != 1 || signature[7] != 0) return false;
  input.seekg(12);  // RAR 5 main header after signature and CRC32.
  auto read_flags = [&]() {
    const int first = input.get();
    int byte = first;
    for (int i = 1; i < 10 && (byte & 0x80); ++i) byte = input.get();
    return byte & 0x80 ? -1 : first & 0x7f;
  };
  if (read_flags() < 0 || read_flags() != 1) return false;  // Header size and MAIN type.
  const int flags = read_flags();
  if (flags < 0 || ((flags & 1) && read_flags() < 0) || ((flags & 2) && read_flags() < 0)) return false;
  return (read_flags() & 1) == 0;
}

#ifndef _WIN32
// 7z stores names in UTF-16. Only change the installer worker's character set.
struct ArchiveLocale {
  locale_t utf8 = newlocale(LC_CTYPE_MASK, "C.UTF-8", nullptr);
  locale_t previous = utf8 ? uselocale(utf8) : nullptr;
  ~ArchiveLocale() {
    if (previous) uselocale(previous);
    if (utf8) freelocale(utf8);
  }
};
#endif

// Both passes use the same path checks. No archive backend extracts to disk.
// The visitor either counts the bytes or streams one file into the new game directory.
template <class Visitor>
Result visit_entries(const fs::path& source, bool extracting, const std::atomic<bool>& cancelled, Visitor visit) {
  const auto ext = ascii_lower(nxrpg::paths::utf8(source.extension()));
  if (ext == ".zip") {
    ZipArchive zip{open_zip(source)};
    unz_global_info64 summary{};
    if (!zip.handle || unzGetGlobalInfo64(zip.handle, &summary) != UNZ_OK || !summary.number_entry ||
        unzGoToFirstFile(zip.handle) != UNZ_OK) return Result::InvalidZip;
    for (ZPOS64_T i = 0; i < summary.number_entry; ++i) {
      if (cancelled.load()) return Result::Cancelled;
      ArchiveEntry entry;
      if (auto rc = read_entry(zip.handle, entry); rc != Result::Idle) return rc;
      bool opened = false;
      const auto rc = visit(entry, [&](void* data, unsigned size) {
        if (!opened && unzOpenCurrentFile(zip.handle) != UNZ_OK) return -1;
        opened = true;
        return unzReadCurrentFile(zip.handle, data, size);
      });
      const int crc = opened ? unzCloseCurrentFile(zip.handle) : UNZ_OK;
      if (rc != Result::Idle) return rc;
      if (crc != UNZ_OK || (i + 1 < summary.number_entry && unzGoToNextFile(zip.handle) != UNZ_OK)) {
        return Result::InvalidZip;
      }
    }
    return zip.close() == UNZ_OK ? Result::Idle : Result::InvalidZip;
  }

#ifndef _WIN32
  ArchiveLocale locale;
#endif
  std::unique_ptr<struct archive, decltype(&archive_read_free)> reader(archive_read_new(), archive_read_free);
  auto* input = reader.get();
  if (!input) return Result::IoError;
  if (ext == ".rar") {
    if (!single_rar(source) || archive_read_support_format_rar(input) != ARCHIVE_OK ||
        archive_read_support_format_rar5(input) != ARCHIVE_OK) return Result::InvalidZip;
  } else if (ext != ".7z" || archive_read_support_format_7zip(input) != ARCHIVE_OK) {
    return Result::InvalidZip;
  }
  // RAR metadata is interleaved with payloads. Keep speculative reads small
  // during the metadata pass, then use large sequential reads for payloads.
  const std::size_t block_size = !extracting && ext == ".rar" ? 64 * 1024 : 256 * 1024;
#ifdef _WIN32
  const int opened = archive_read_open_filename_w(input, source.c_str(), block_size);
#else
  const int opened = archive_read_open_filename(input, source.c_str(), block_size);
#endif
  if (opened != ARCHIVE_OK) return Result::InvalidZip;
  bool any = false;
  while (!cancelled.load()) {
    archive_entry* item = nullptr;
    const int header = archive_read_next_header(input, &item);
    if (header == ARCHIVE_EOF) {
      return any && archive_read_has_encrypted_entries(input) <= 0 && archive_read_close(input) == ARCHIVE_OK
          ? Result::Idle : Result::InvalidZip;
    }
    if (header != ARCHIVE_OK || !item || archive_entry_is_encrypted(item)) return Result::InvalidZip;
    any = true;
    const auto type = archive_entry_filetype(item);
    const bool directory = type == AE_IFDIR;
    if ((!directory && type != AE_IFREG) || archive_entry_hardlink(item) || archive_entry_symlink(item) ||
        archive_entry_sparse_count(item) != 0) return Result::UnsafeEntry;
    const auto size = archive_entry_size(item);
    if ((!directory && !archive_entry_size_is_set(item)) || size < 0 || (directory && size)) return Result::InvalidZip;
    const char* name = archive_entry_pathname_utf8(item);
    if (!name || !encoding::is_valid_utf8(name)) return Result::InvalidZip;
    auto path = relative_entry_path(name, directory);
    if (!path) return Result::UnsafeEntry;
    ArchiveEntry entry{std::move(*path), static_cast<std::uint64_t>(size), directory};
    // archive_read_data can ask the RAR5 decoder for another block after
    // it has returned EOF on a short read. Consume each block exactly once,
    // including the final checksum result, and reject gaps or overlaps.
    const unsigned char* block = nullptr;
    std::size_t left = 0;
    std::uint64_t position = 0;
    const auto rc = visit(entry, [&](unsigned char* data, unsigned capacity) -> int {
      while (left == 0) {
        if (cancelled.load()) return 0;
        const void* bytes = nullptr;
        la_int64_t offset = 0;
        const int status = archive_read_data_block(input, &bytes, &left, &offset);
        if (status == ARCHIVE_EOF) return 0;
        if (status != ARCHIVE_OK) return -1;
        if (left == 0) continue;
        if (!bytes || offset < 0 || static_cast<std::uint64_t>(offset) != position ||
            left > entry.size - position) return -1;
        block = static_cast<const unsigned char*>(bytes);
      }
      const auto count = std::min<std::size_t>(left, capacity);
      std::copy_n(block, count, data);
      block += count;
      left -= count;
      position += count;
      return static_cast<int>(count);
    });
    if (rc != Result::Idle) return rc;
  }
  return Result::Cancelled;
}

// Look for the same engine entry points that EngineDetector validates on disk.
fs::path web_root(fs::path root) {
  if (ascii_lower(paths::utf8(root.filename())) == "www") return root.parent_path();
  return root;
}

std::optional<fs::path> engine_root(const fs::path& path) {
  const auto file = ascii_lower(paths::utf8(path.filename()));
  const auto parent = path.parent_path();
  const auto dir = ascii_lower(paths::utf8(parent.filename()));
  if (dir == "js" && (file == "rpg_core.js" || file == "rmmz_core.js"))
    return web_root(parent.parent_path());
  if (file == "rpg_rt.ldb" || file.ends_with(".rgssad") || file.ends_with(".rgss2a") || file.ends_with(".rgss3a"))
    return parent;
  if (dir == "data" && (file.starts_with("scripts.") || file.starts_with("system.")) &&
      (file.ends_with(".rxdata") || file.ends_with(".rvdata") || file.ends_with(".rvdata2")))
    return parent.parent_path();
  return std::nullopt;
}

struct TitleProbe {
  std::string title;
  unsigned priority = 0;
};

enum class TitleFamily { Web, Rgss, Lcf };

std::string probe_title(const fs::path& source, const std::atomic<bool>& cancel) {
  // Match by both game root and engine family. An unrelated Game.ini beside
  // an MV export must not outrank its System.json, regardless of entry order.
  std::map<std::pair<fs::path, TitleFamily>, TitleProbe> candidates;
  std::map<fs::path, TitleFamily> roots;
  std::size_t budget = 4 * 1024 * 1024;
  visit_entries(source, false, cancel, [&](const ArchiveEntry& entry, auto read) {
    if (entry.directory) return Result::Idle;
    if (auto path = engine_root(entry.path)) {
      const auto ext = ascii_lower(paths::utf8(entry.path.extension()));
      const auto family = ext == ".js" ? TitleFamily::Web : ext == ".ldb" ? TitleFamily::Lcf : TitleFamily::Rgss;
      const auto [it, inserted] = roots.emplace(*path, family);
      if (!inserted) it->second = std::min(it->second, family);
    }
    if (!entry.size || entry.size > budget || entry.size > 2 * 1024 * 1024 || !budget) return Result::Idle;
    const auto file = ascii_lower(paths::utf8(entry.path.filename()));
    auto root = entry.path.parent_path();
    unsigned rank = 0;
    TitleFamily family = TitleFamily::Web;
    if (file == "system.json" && ascii_lower(paths::utf8(root.filename())) == "data") {
      root = web_root(root.parent_path());
      rank = 6;
    } else if (file == "package.json" || file == "index.html") {
      const auto base = web_root(root);
      rank = file == "package.json" ? (root == base ? 4 : 3) : (root == base ? 1 : 2);
      root = base;
    } else if (file.ends_with(".ini") && entry.size <= 65536) {
      family = file == "rpg_rt.ini" ? TitleFamily::Lcf : TitleFamily::Rgss;
      rank = file == "game.ini" || file == "rpg_rt.ini" ? 6 : 5;
    } else return Result::Idle;
    auto& best = candidates[{root, family}];
    if (best.priority >= rank) return Result::Idle;
    budget -= entry.size;
    std::string data(entry.size, '\0');
    for (std::size_t pos = 0; pos < data.size();) {
      if (cancel.load()) return Result::Cancelled;
      const int n = read(reinterpret_cast<unsigned char*>(data.data() + pos),
                         static_cast<unsigned>(data.size() - pos));
      if (n <= 0) return Result::InvalidZip;
      pos += n;
    }
    if (rank == 5 && ascii_lower(data).find("[game]") == std::string::npos) return Result::Idle;
    auto title = rank < 5 ? game_title::alternate(file, data) : game_title::standard(file, data);
    if (!title.empty()) best = {std::move(title), rank};
    return Result::Idle;
  });
  if (roots.empty() || (roots.size() > 1 && !roots.contains(fs::path{}))) return {};
  const auto& [root, family] = *roots.begin();
  return std::move(candidates[{root, family}].title);
}

Result io_error(const std::error_code& ec) {
  return ec == std::errc::no_space_on_device ? Result::NoSpace : Result::IoError;
}

Result preserve_wrapper_files(const fs::path& destination, const fs::path& game_root) {
  std::vector<fs::path> siblings;
  std::error_code ec;
  for (fs::directory_iterator it(destination, ec), end; !ec && it != end; it.increment(ec)) {
    if (it->path() != game_root && it->path().filename() != EngineDetector::install_marker) siblings.push_back(it->path());
  }
  if (ec) return io_error(ec);
  if (siblings.empty()) return Result::Idle;

  // Keep the game at the installation root and preserve adjacent extras under
  // a fresh subdirectory, even if a sibling shares a name with a game file.
  auto extras = game_root / ".nxrpg-archive";
  unsigned suffix = 2;
  while (!make_dir(extras, ec)) {
    if (ec && ec != std::errc::file_exists) return io_error(ec);
    extras = game_root / (".nxrpg-archive-" + std::to_string(suffix++));
  }
  for (const auto& sibling : siblings) {
    move_entry(sibling, extras / sibling.filename(), ec);
    if (ec) return io_error(ec);
  }
  return Result::Idle;
}

// A single wrapper is promoted by moving directory entries, never by copying
// the payload. Close directory handles before renaming on Horizon.
Result flatten_wrapper(const fs::path& destination, const fs::path& wrapper) {
  if (wrapper.parent_path() != destination) return Result::UnsafeEntry;
  if (const auto rc = preserve_wrapper_files(destination, wrapper); rc != Result::Idle) return rc;
  std::error_code ec;
  std::vector<fs::path> children;
  for (fs::directory_iterator it(wrapper, ec), end; !ec && it != end; it.increment(ec)) {
    children.push_back(it->path().filename());
  }
  if (ec) return io_error(ec);
  auto from = wrapper;
  for (const auto& name : children) {
    if (ascii_lower(nxrpg::paths::utf8(name)) != ascii_lower(nxrpg::paths::utf8(wrapper.filename()))) continue;
    // Wrapper/Wrapper is legal. Give the parent a free name before lifting it.
    from = destination / ".nxrpg-wrapper";
    while (std::ranges::any_of(children, [&](const auto& child) {
      return ascii_lower(nxrpg::paths::utf8(child)) == ascii_lower(nxrpg::paths::utf8(from.filename()));
    })) from += "_";
    move_entry(wrapper, from, ec);
    if (ec) return io_error(ec);
    break;
  }
  for (const auto& name : children) {
    move_entry(from / name, destination / name, ec);
    if (ec) {
      NXLOG_ERROR("zip", "rename error=%d path=%s", ec.value(), nxrpg::paths::utf8(name).c_str());
      return io_error(ec);
    }
  }
  if (!remove_dir(from, ec)) return Result::IoError;
  return Result::Idle;
}

// One exclusive create per file. On SD, reserve its known size and fold the
// durable flush into the final write rather than issuing a separate IPC.
class InstallFile {
 public:
  Result open(const fs::path& target, std::uint64_t size) {
    // Layout has already been selected. The marker hides incomplete files.
    destination_ = target;
    detail.clear();
    verify_ = !encoding::is_pure_ascii(paths::utf8(target.filename()));
    expected_ = size;
    if (verify_) {
      const auto state = path_occupancy(target);
      if (state != Result::Idle) return state == Result::DestinationExists ? Result::UnsafeEntry : state;
    }
    const auto& path = target;
#ifdef __SWITCH__
    FsFileSystem* device = nullptr;
    char translated[FS_MAX_PATH]{};
    // FS_MAX_PATH excludes the device name but includes the trailing NUL.
    if (sd_translate(path.c_str(), &device, translated) != 0 || !device) {
      return failed("translate", path, 0);
    }
    if (size > static_cast<std::uint64_t>(INT64_MAX)) return Result::NoSpace;
    const auto create = fsFsCreateFile(device, translated, static_cast<s64>(size), 0);
    if (R_FAILED(create)) {
      failed("create", path, create);
      if (path_occupancy(path) == Result::DestinationExists) return Result::UnsafeEntry;
      auto free = free_space_at(path.parent_path());
      return free && *free < size ? Result::NoSpace : Result::IoError;
    }
    auto opened = fsFsOpenFile(device, translated, FsOpenMode_Write, &file_);
    if (opened == 0x202) {
      FsDirEntryType type{};
      const auto probe = fsFsGetEntryType(device, translated, &type);
      const auto commit = fsFsCommit(device);
      NXLOG_WARN("zip", "open rc=0x202 probe=0x%x commit=0x%x retry path=%s",
                 unsigned(probe), unsigned(commit), translated);
      if (R_SUCCEEDED(commit)) opened = fsFsOpenFile(device, translated, FsOpenMode_Write, &file_);
    }
    opened_ = R_SUCCEEDED(opened);
    if (!opened_) return failed("open", path, opened);
    return opened_ ? Result::Idle : Result::IoError;
#else
    (void)size;
#ifdef _WIN32
    file_ = _wfopen(path.c_str(), L"wbx");
#else
    file_ = std::fopen(path.c_str(), "wbx");
#endif
    if (!file_) {
      const int saved = errno;
      return saved == EEXIST ? Result::UnsafeEntry : io_error({saved, std::generic_category()});
    }
    return Result::Idle;
#endif
  }
  Result write(const void* bytes, std::size_t count, std::uint64_t offset, bool final) {
#ifdef __SWITCH__
    const auto rc = fsFileWrite(&file_, static_cast<s64>(offset), bytes, count,
                                final ? FsWriteOption_Flush : FsWriteOption_None);
    if (R_FAILED(rc)) {
      NXLOG_ERROR("zip", "write rc=0x%x offset=%llu flush=%d", (unsigned)rc, (unsigned long long)offset, final);
      return failed("write", destination_, rc);
    }
#else
    (void)offset;
    (void)final;
    if (std::fwrite(bytes, 1, count, file_) != count) return io_error({errno, std::generic_category()});
#endif
    return Result::Idle;
  }
  Result finish(bool empty) {
#ifdef __SWITCH__
    if (empty) {
      const auto rc = fsFileFlush(&file_);
      if (R_FAILED(rc)) {
        return failed("flush", destination_, rc);
      }
    }
    fsFileClose(&file_);
    opened_ = false;
#else
    (void)empty;
    if (!flush_file(file_) || std::fclose(std::exchange(file_, nullptr)) != 0) {
      return io_error({errno, std::generic_category()});
    }
#endif
    if (!verify_) return Result::Idle;
#ifdef __SWITCH__
    FsFileSystem* fs = nullptr;
    char to[FS_MAX_PATH]{};
    if (sd_translate(destination_.c_str(), &fs, to)) return failed("translate", destination_, 0);
    FsFile check{};
    auto rc = fsFsOpenFile(fs, to, FsOpenMode_Read, &check);
    if (rc == 0x202 && R_SUCCEEDED(fsFsCommit(fs))) rc = fsFsOpenFile(fs, to, FsOpenMode_Read, &check);
    if (R_FAILED(rc)) {
      FsDirEntryType kind{};
      const auto probe = fsFsGetEntryType(fs, to, &kind);
      NXLOG_ERROR("zip", "reopen rc=0x%x probe=0x%x path=%s", unsigned(rc), unsigned(probe), to);
      return failed("reopen", destination_, rc);
    }
    s64 length = -1;
    rc = fsFileGetSize(&check, &length);
    fsFileClose(&check);
    if (R_FAILED(rc) || length < 0 || std::uint64_t(length) != expected_) {
      errno = EIO;
      return failed("size", destination_, rc);
    }
#else
    std::ifstream check(destination_, std::ios::binary | std::ios::ate);
    if (!check || check.tellg() != std::streamoff(expected_)) return Result::IoError;
#endif
    return Result::Idle;
  }
  std::string detail;
#ifdef __SWITCH__
  Result failed(const char* op, const fs::path& path, unsigned rc) {
    if (rc) sd_check(rc);
    const int error = errno;
    char code[64];
    std::snprintf(code, sizeof code, "%s errno=%d rc=0x%x", op, error, rc);
    detail = code;
    sd_report("zip", op, path.c_str(), error, rc);
    sd_compare(path.c_str(), true);
    if (error == ENOENT) sd_compare(path.parent_path().c_str(), true);
    return Result::IoError;
  }
#endif
  ~InstallFile() {
#ifdef __SWITCH__
    if (opened_) fsFileClose(&file_);
#else
    if (file_) std::fclose(file_);
#endif
  }
 private:
  bool verify_ = false;
  std::uint64_t expected_ = 0;
  fs::path destination_;
#ifdef __SWITCH__
  FsFile file_{};
  bool opened_ = false;
#else
  std::FILE* file_ = nullptr;
#endif
};

// One decoder and one ordered writer. A slot remains owned by the writer
// through the last flush, so the decoder never reuses a buffer still in I/O.
class InstallWriter {
 public:
  static constexpr unsigned chunk = 512 * 1024;
  struct Block {
    std::unique_ptr<unsigned char[]> data = std::make_unique_for_overwrite<unsigned char[]>(chunk);
    fs::path path;
    std::uint64_t size, offset;
    unsigned count;
  };

  InstallWriter() : thread_([this] { run(); }) {}
  ~InstallWriter() { if (thread_.joinable()) finish(false); }

  Block* acquire() {
    std::unique_lock lock(mutex_);
    changed_.wait(lock, [&] { return used_ < slots_.size() || error_ != Result::Idle; });
    if (error_ != Result::Idle) return nullptr;
    return &slots_[(head_ + used_) % slots_.size()];
  }
  void submit() {
    std::lock_guard lock(mutex_);
    ++used_;
    changed_.notify_one();
  }
  fs::path failed_path;
  std::string detail;
  Result finish(bool drain) {
    {
      std::lock_guard lock(mutex_);
      closing_ = true;
      discard_ = !drain;
      changed_.notify_one();
    }
    thread_.join();
    return error_;
  }

 private:
  void run() {
    InstallFile file;
    fs::path current;
    std::unique_lock lock(mutex_);
    for (;;) {
      changed_.wait(lock, [&] { return used_ || closing_; });
      if (discard_ || !used_) return;
      const auto& block = slots_[head_];
      lock.unlock();
      auto rc = Result::Idle;
      try {
        if (!block.offset) {
          current = block.path;
          rc = file.open(current, block.size);
        }
        const bool final = block.offset + block.count == block.size;
        if (rc == Result::Idle && block.count) rc = file.write(block.data.get(), block.count, block.offset, final);
        if (rc == Result::Idle && final) rc = file.finish(!block.size);
      } catch (const std::exception&) {
        rc = Result::IoError;
      }
      if (rc != Result::Idle) {
        const int saved = errno;
        failed_path = current;
        detail = file.detail.empty() ? "writer errno=" + std::to_string(saved) : file.detail;
        NXLOG_ERROR("zip", "%s path=%s", detail.c_str(), paths::utf8(current).c_str());
      }
      lock.lock();
      error_ = rc;
      head_ = (head_ + 1) % slots_.size();
      --used_;
      changed_.notify_one();
      if (rc != Result::Idle) return;
    }
  }
  std::array<Block, 4> slots_;
  std::size_t head_ = 0, used_ = 0;
  bool closing_ = false, discard_ = false;
  Result error_ = Result::Idle;
  std::mutex mutex_;
  std::condition_variable changed_;
  std::thread thread_;
};

}  // namespace

ZipInstallService::StorageReport ZipInstallService::check_storage() const {
  StorageReport report;
  if (status().result == Result::Installing) { report.setup = "busy"; return report; }
  const bool skip_unicode = prior_name_failure(sd_root_);
  const auto root = sd_root_ / (".nxrpg-check-" + std::to_string(Clock::now().time_since_epoch().count()));
  std::error_code ec;
  if (!make_dir(root, ec)) {
    report.setup = "mkdir errno=" + std::to_string(ec.value());
#ifdef __SWITCH__
    sd_report("sd-check", "setup", root.c_str(), ec.value(), sd_result());
#endif
    NXLOG_ERROR("sd-check", "setup %s", report.setup.c_str());
    return report;
  }
  {
    report = probe_storage(root, skip_unicode);
    // Successful cases clean their own files. Never walk a failed sandbox.
    if (!remove_dir(root, ec)) {
      report.cleanup = "rmdir errno=" + std::to_string(ec.value());
      NXLOG_WARN("sd-check", "Preserved probe directory %s", paths::utf8(root).c_str());
    }
    if (!skip_unicode && !report.unicode_ok()) {
      if (!paths::write_file_atomic(sd_root_ / "cache/unicode-probe.failed", "v1\n"))
        NXLOG_WARN("sd-check", "Could not remember Unicode failure");
    }
  }
  NXLOG_INFO("sd-check", "basic=%d unicode=%s mappedMV=%u invalidMaps=%u", report.basic_ok(),
             skip_unicode ? "skipped-prior-failure" : report.unicode_ok() ? "ok" : "failed", report.mapped_games, report.invalid_maps);
  NXLOG_INFO("sd-check", "summary cases=%zu passed=%d cleanup=%s", report.rows.size(), report.passed(),
             report.cleanup.empty() ? "OK" : report.cleanup.c_str());
  return report;
}

ZipInstallService::ZipInstallService(fs::path sd_root) : sd_root_(std::move(sd_root)) {}

ZipInstallService::~ZipInstallService() {
  cancel();
  if (worker_.joinable()) worker_.join();
}

std::vector<ZipInstallService::Archive> ZipInstallService::archives() const {
  const auto games = sd_root_ / "games";
  std::vector<Archive> found;
  std::vector<fs::path> folders;
  std::unordered_set<std::string> names;
  std::error_code ec;
  for (fs::directory_iterator it(games, ec), end; !ec && it != end; it.increment(ec)) {
    std::error_code entry_ec;
    const auto name = it->path().filename();
    names.insert(ascii_lower(nxrpg::paths::utf8(name)));
    if (fs::is_directory(it->symlink_status(entry_ec))) folders.push_back(name);
    if (valid_archive_name(name) && fs::is_regular_file(it->symlink_status(entry_ec))) {
      found.push_back({nxrpg::paths::utf8(name), std::nullopt});
    }
  }
  // A title-derived or edited directory need not share the archive stem.
  // Only inspect directories with a receipt or an incomplete marker.
  std::vector<fs::path> receipts, interrupted;
  if (!found.empty()) {
    for (const auto& folder : folders) {
      if (EngineDetector::install_in_progress(games / folder)) interrupted.push_back(folder);
      else if (path_occupancy(receipt_path(sd_root_, EngineDetector::compute_game_id(paths::utf8(folder)))) ==
               Result::DestinationExists) receipts.push_back(folder);
    }
  }
  for (auto& archive : found) {
    const fs::path name = nxrpg::paths::from_utf8(archive.name);
    const auto folder = name.stem();
    archive.folder_hint = folder_hint(games / name);
    for (const auto& candidate : receipts) {
      archive.installed = installed_game(sd_root_, name, candidate);
      if (archive.installed) break;
    }
    if (archive.installed) continue;
    for (const auto& candidate : interrupted) {
      archive.retry_token = verified_token(games / name, games / candidate);
      if (archive.retry_token.empty()) continue;
      archive.incomplete = archive.name_conflict = true;
      if (candidate != folder) archive.separate_folder = paths::utf8(candidate);
      break;
    }
    if (!archive.retry_token.empty()) continue;
    if (path_occupancy(games / folder) == Result::DestinationExists) {
      std::error_code marker_ec;
      archive.incomplete = fs::is_directory(fs::symlink_status(games / folder, marker_ec)) &&
                           fs::is_regular_file(fs::symlink_status(games / folder / EngineDetector::install_marker, marker_ec));
      archive.name_conflict = true;
      if (archive.name_conflict && !archive.incomplete &&
          fs::is_directory(fs::symlink_status(games / folder, marker_ec))) {
        archive.existing_game = EngineDetector::inspect_directory(games / folder, {}).has_value();
        const auto alternative = separate_folder(name);
        const auto id = EngineDetector::compute_game_id(paths::utf8(alternative));
        if (!archive.existing_game && path_occupancy(sd_root_ / "saves" / id) == Result::Idle) {
          if (destination_status(games / alternative) == Result::Idle)
            archive.separate_folder = paths::utf8(alternative);
        }
      }
      continue;
    }
    // Match the install checks without rescanning games/ for every archive.
    const auto id = EngineDetector::compute_game_id(nxrpg::paths::utf8(folder));
    archive.name_conflict = names.contains(ascii_lower(nxrpg::paths::utf8(folder))) ||
                            path_occupancy(sd_root_ / "saves" / id) == Result::DestinationExists;
  }
  std::ranges::sort(found, {}, &Archive::name);
  return found;
}

std::vector<std::string> ZipInstallService::pending() const {
  std::vector<std::string> names;
  for (const auto& archive : archives()) {
    if (archive.pending()) names.push_back(archive.name);
  }
  return names;
}

bool ZipInstallService::remove_installed_archive(const std::string& archive) {
  std::scoped_lock lock(mutex_);
  if (status_.result == Result::Installing) return false;
  const fs::path name = nxrpg::paths::from_utf8(archive);
  if (!valid_archive_name(name)) return false;
  // Recheck the receipt after confirmation: a replaced archive or missing game
  // directory is not eligible. Never remove the installed game or its saves.
  const auto games = sd_root_ / "games";
  const auto listed = archives();
  const auto it = std::ranges::find(listed, archive, &Archive::name);
  if (it == listed.end() || !it->installed) return false;
  const auto& installed = it->installed;
  const auto folder = paths::from_utf8(installed->folder);
  if (!commit_installed_game(games / folder) || installed_game(sd_root_, name, folder) != installed) return false;
  if (!unlink_file(games / name)) return false;
  unlink_file(receipt_path(sd_root_, installed->id));
  if (status_.result == Result::Installed && status_.archive == archive) status_.source_removed = true;
  return true;
}

void ZipInstallService::forget_removed_game(const std::string& id) {
  std::scoped_lock lock(mutex_);
  if (status_.result != Result::Installed || !status_.installed || status_.installed->id != id) return;
  const auto revision = status_.library_revision;
  status_ = {};
  status_.library_revision = revision;
}

ZipInstallService::Status ZipInstallService::status() const {
  std::scoped_lock lock(mutex_);
  return status_;
}

bool ZipInstallService::available_folder(const std::string& folder) const {
  if (!safe_folder(folder)) return false;
  const auto id = EngineDetector::compute_game_id(folder);
  return destination_status(sd_root_ / "games" / paths::from_utf8(folder)) == Result::Idle &&
         path_occupancy(sd_root_ / "saves" / id) == Result::Idle &&
         path_occupancy(sd_root_ / "config" / "games" / (id + ".json")) == Result::Idle &&
         path_occupancy(sd_root_ / "config" / "games" / (id + ".keys.json")) == Result::Idle;
}

std::string ZipInstallService::unique_folder(const std::string& folder) const {
  if (!safe_folder(folder) || limit_folder(folder, 63) != folder) return {};
  if (available_folder(folder)) return folder;
  // Enumerate once even for a long sequence of copies on a slow SD card.
  std::unordered_set<std::string> names;
  std::error_code ec;
  for (fs::directory_iterator it(sd_root_ / "games", ec), end; !ec && it != end; it.increment(ec))
    names.insert(ascii_lower(paths::utf8(it->path().filename())));
  if (ec) return {};
  for (unsigned i = 2; i < 100000; ++i) {
    const auto suffix = " (" + std::to_string(i) + ")";
    const auto candidate = limit_folder(folder, 63 - suffix.size()) + suffix;
    if (!names.contains(ascii_lower(candidate)) && available_folder(candidate)) return candidate;
  }
  return {};
}

bool ZipInstallService::unchanged(const std::string& archive, const std::string& stamp) const {
  const auto name = paths::from_utf8(archive);
  if (!valid_archive_name(name)) return false;
  const auto current = archive_stamp(sd_root_ / "games" / name);
  return current && stamp == std::to_string(current->size) + ":" + current->mtime;
}

ZipInstallService::Proposal ZipInstallService::propose(const std::string& archive, const std::atomic<bool>& cancel) const {
  const auto name = paths::from_utf8(archive);
  if (!valid_archive_name(name)) return {};
  const auto source = sd_root_ / "games" / name;
  const auto stamp = archive_stamp(source);
  if (!stamp) return {};
  auto title = clean_title(probe_title(source, cancel));
  if (cancel.load() || stamp != archive_stamp(source)) return {};
  if (title.empty()) title = clean_title(paths::utf8(name.stem()));
  if (title.empty()) title = "Game";
  const auto folder = unique_folder(title);
  return {folder, folder != title, std::to_string(stamp->size) + ":" + stamp->mtime};
}

bool ZipInstallService::start(const std::string& archive, Mode mode, std::string confirmation, std::string folder) {
  {
    std::scoped_lock lock(mutex_);
    if (status_.result == Result::Installing) return false;
    const auto revision = status_.library_revision;
    status_ = {};
    status_.result = Result::Installing;
    status_.archive = archive;
    status_.library_revision = revision;
    cancelled_.store(false);
  }
  if (worker_.joinable()) worker_.join();
  try {
    worker_ = std::thread([this, archive, mode, confirmation = std::move(confirmation), folder = std::move(folder)] {
      Result result = Result::IoError;
      std::string cleanup_error;
      try {
        result = install(archive, mode, confirmation, folder, cleanup_error);
      } catch (const std::exception& error) {
        NXLOG_ERROR("zip", "Install failed: %s", error.what());
      }
      std::scoped_lock lock(mutex_);
      if (result != Result::Installed && result != Result::Cancelled) {
        NXLOG_ERROR("zip", "result=%d stage=%s archive=%s file=%s", (int)result,
                    status_.stage.c_str(), archive.c_str(), status_.file.c_str());
      }
      if (!cleanup_error.empty()) {
        if (status_.primary_error.empty()) status_.primary_error = "result=" + std::to_string(int(result));
        NXLOG_ERROR("zip", "archive=%s primary=%s cleanup=%s", archive.c_str(),
                    status_.primary_error.c_str(), cleanup_error.c_str());
        status_.cleanup_error = std::move(cleanup_error);
        result = Result::IoError;
      }
      status_.result = result;
      if (result == Result::Installed) ++status_.library_revision;
    });
  } catch (const std::system_error& error) {
    NXLOG_ERROR("zip", "Cannot start worker: %s", error.what());
    std::scoped_lock lock(mutex_);
    status_.result = Result::IoError;
    return false;
  }
  return true;
}

void ZipInstallService::cancel() { cancelled_.store(true); }

ZipInstallService::Result ZipInstallService::install(const std::string& archive, Mode mode, const std::string& confirmation,
                                                      const std::string& folder, std::string& cleanup_error) {
  const fs::path name = nxrpg::paths::from_utf8(archive);
  if (!valid_archive_name(name)) return Result::UnsafeEntry;
  const auto games = sd_root_ / "games";
  const auto source = games / name;
  const bool separate = mode == Mode::Separate || mode == Mode::RetrySeparate;
  const bool retry = mode == Mode::Retry || mode == Mode::RetrySeparate;
  if (!folder.empty() && !safe_folder(folder)) return Result::UnsafeEntry;
  std::string chosen = folder;
  if (mode == Mode::Automatic) {
    if (folder.empty()) {
      chosen = propose(archive, cancelled_).folder;
    } else {
      chosen = unique_folder(folder);
    }
    if (cancelled_.load()) return Result::Cancelled;
    if (chosen.empty()) return Result::DestinationExists;
  }
  const auto target = !chosen.empty() ? paths::from_utf8(chosen) : separate ? separate_folder(name) : name.stem();
  auto destination = games / target;
  auto stage = [this](const char* value) {
    std::scoped_lock lock(mutex_);
    status_.stage = value;
  };
  stage("source");
  std::error_code ec;
  if (!fs::is_regular_file(fs::symlink_status(source, ec))) return Result::IoError;
  const auto stamp = archive_stamp(source);
  stage("destination");
  if (!retry && !available_folder(paths::utf8(target))) return Result::DestinationExists;
  const auto destination_check = destination_status(destination);
  if (retry) {
    if (confirmation.empty() || verified_token(source, destination) != confirmation) return Result::DestinationExists;
  } else if (destination_check != Result::Idle) return destination_check;
  // Do not attach a different game to an earlier installation's isolated saves.
  auto game_id = EngineDetector::compute_game_id(nxrpg::paths::utf8(destination.filename()));
  if (fs::exists(fs::symlink_status(sd_root_ / "saves" / game_id, ec))) return Result::DestinationExists;
  if (ec && ec != std::errc::no_such_file_or_directory) return io_error(ec);

  const auto started = Clock::now();
  auto available = free_space_at(games);
  std::uint64_t total = 0;
  std::size_t files = 0;
  std::set<fs::path> directories;
  ExpectedTree expected;
  std::set<fs::path> game_roots;
  std::vector<fs::path> file_paths;
  bool lcf = false, rgss = false;
  std::set<fs::path> web_content;
  // Only unwrap a single, unambiguous RGSS game. Archives with siblings
  // must retain the normal detection and extras-preservation path.
  fs::path wrapper, unicode_sample;
  bool single_root = true, has_ini = false, has_scripts = false;
  stage("scan");
  const auto scan = visit_entries(source, false, cancelled_, [&](const ArchiveEntry& entry, auto) {
    if (entry.size > std::numeric_limits<std::uint64_t>::max() - total) return Result::NoSpace;
    total += entry.size;
    if (!entry.directory) {
      ++files;
      if (unicode_sample.empty() && !encoding::is_pure_ascii(paths::utf8(entry.path.filename())))
        unicode_sample = entry.path;
      file_paths.push_back(entry.path);
      if (auto root = engine_root(entry.path)) {
        game_roots.insert(*root);
        const auto leaf = ascii_lower(paths::utf8(entry.path.filename()));
        if (leaf == "rpg_core.js" || leaf == "rmmz_core.js") web_content.insert(entry.path.parent_path().parent_path());
        else if (leaf == "rpg_rt.ldb") lcf = true;
        else rgss = true;
      }
    }
    const auto parent = entry.directory ? entry.path : entry.path.parent_path();
    if (single_root) {
      const auto first = *entry.path.begin();
      if (wrapper.empty()) wrapper = first;
      if (first != wrapper || parent.empty()) single_root = false;
      else if (!entry.directory && entry.path.filename() == "Game.ini" && parent == wrapper) has_ini = true;
      else if (!entry.directory && parent.filename() == "Data" && parent.parent_path() == wrapper) {
        const auto file = entry.path.filename();
        if (file == "Scripts.rvdata2" || file == "Scripts.rvdata" || file == "Scripts.rxdata") has_scripts = true;
      }
    }
    // Include implicit parents, even when the ZIP contains no directory entries.
    for (auto dir = parent; !dir.empty() && directories.insert(dir).second; dir = dir.parent_path()) {}
    return Result::Idle;
  });
  if (scan != Result::Idle) return scan;
  if (!single_root || !has_ini || !has_scripts) wrapper.clear();
  const bool supports_mapping = game_roots.size() == 1 && web_content.size() <= 1 &&
      int(lcf) + int(rgss) + int(!web_content.empty()) == 1;
  // Use full device paths, including the install marker and implicit parents.
  // 263 ASCII bytes failed on the test device. Keep this a conservative
  // installation budget, independent of libnx's IPC buffer capacity.
  stage("path-check");
  std::string reason;
  bool unicode = !encoding::is_pure_ascii(paths::utf8(target));
  auto budget = [&](const fs::path& rel) {
    const auto path = paths::utf8(destination / rel);
    unicode |= !encoding::is_pure_ascii(path);
    if (path.size() > 262 && reason.empty()) reason = "TooLongPath bytes=" + std::to_string(path.size());
  };
  budget(EngineDetector::install_marker);
  for (const auto& dir : directories) budget(dir);
  for (const auto& file : file_paths) budget(file);
  if (mode != Mode::Compatible && !confirmation.ends_with("mapped-v1\n") && reason.empty() && unicode) {
    if (unicode_failure_.empty() && prior_name_failure(sd_root_)) unicode_failure_ = "previous Unicode probe failed";
    if (unicode_failure_.empty()) {
      const auto probe = sd_root_ / (".nxp-" + std::to_string(Clock::now().time_since_epoch().count()));
      const auto sample = paths::utf8(unicode_sample.filename());
      if (!sample.empty() && paths::utf8(probe).size() + 6 + sample.size() > 262) reason = "TooLongPath probe";
      else {
        unicode_failure_ = probe_install_names(probe, sample);
        if (!unicode_failure_.empty() && !paths::write_file_atomic(sd_root_ / "cache/unicode-probe.failed", "v1\n"))
          NXLOG_WARN("zip", "Could not remember Unicode failure");
      }
    }
    if (reason.empty()) reason = unicode_failure_;
    if (reason.empty()) NXLOG_INFO("zip", "path-check unicode=direct verified");
  }
  if (cancelled_.load()) return Result::Cancelled;
  const bool mapped_retry = retry && confirmation.ends_with("mapped-v1\n");
  const bool compatible = mapped_retry || mode == Mode::Compatible || !reason.empty();
  if (compatible && !supports_mapping) {
    if (mode == Mode::Compatible) return Result::UnsupportedGame;
    std::scoped_lock lock(mutex_);
    status_.primary_error = reason;
    return Result::IncompatiblePath;
  }
  if (!reason.empty()) NXLOG_WARN("zip", "path-check %s, selecting mapped storage", reason.c_str());
  std::optional<MvzPaths> mapped;
  std::string map_json;
  if (compatible) {
    const auto short_name = mapped_retry ? paths::utf8(target) : unique_folder("g_" + game_id.substr(game_id.size() - 6));
    if (short_name.empty()) return Result::DestinationExists;
    destination = games / paths::from_utf8(short_name);
    game_id = EngineDetector::compute_game_id(short_name);
    mapped.emplace(*game_roots.begin());
    for (const auto& dir : directories) if (!mapped->add(dir, true, destination)) return Result::UnsafeEntry;
    for (const auto& file : file_paths) if (!mapped->add(file, false, destination)) return Result::UnsafeEntry;
    auto label = retry ? clean_title(probe_title(source, cancelled_)) : paths::utf8(target);
    if (mapped_retry) {
      auto prior = game_title::confirmed(destination);
      if (!prior.empty()) label = prior;
    }
    map_json = mapped->serialize(label);
    if (map_json.size() > MvzPaths::limit || paths::utf8(destination).size() + 40 > 262) {
      std::scoped_lock lock(mutex_);
      status_.primary_error = "mapped layout exceeds path or index budget";
      return Result::IncompatiblePath;
    }
    wrapper.clear();
    unicode_sample.clear();
  }
  const auto scanned = Clock::now();
  {
    std::scoped_lock lock(mutex_);
    status_.total = total;
    status_.free_space = available;
  }
  if (available && (total > *available || map_json.size() > *available - total)) return Result::NoSpace;
  if (cancelled_.load()) return Result::Cancelled;
  if (!stamp || stamp != archive_stamp(source)) return Result::IoError;
  // A previously interrupted, unmapped install may contain invisible entries.
  // Leave that tree alone when the new install uses a different short folder.
  if (retry && (!mapped || mapped_retry)) {
    stage("verify");
    // Only allow names from this exact archive layout. A later manual copy,
    // symlink, save or foreign directory must never be removed by retry.
    for (const auto& dir : (mapped_retry ? mapped->directories : directories)) {
      if (dir == wrapper) continue;
      expected.emplace(wrapper.empty() ? dir : dir.lexically_relative(wrapper), std::nullopt);
    }
    if (!mapped_retry) {
      expected.emplace(".nxrpg-title", 240);
      expected.emplace(".nxrpg-title.tmp", 240);
    }
    if (mapped_retry) {
      expected.emplace(MvzPaths::metadata, MvzPaths::limit);
      expected.emplace(".nxrpg-paths.json.tmp", MvzPaths::limit);
    }
    const auto verified = visit_entries(source, false, cancelled_, [&](const ArchiveEntry& entry, auto) {
      if (entry.directory) return Result::Idle;
      const auto path = mapped_retry ? mapped->output(entry.path) : wrapper.empty() ? entry.path : entry.path.lexically_relative(wrapper);
      if (!expected.emplace(path, entry.size).second) return Result::UnsafeEntry;
      if (!encoding::is_pure_ascii(paths::utf8(path.filename()))) {
        auto& limit = expected[path.parent_path() / ".nxrpg-write"];
        limit = std::max(limit.value_or(0), entry.size);
      }
      return Result::Idle;
    });
    if (verified != Result::Idle) return verified;
    if (cancelled_.load()) return Result::Cancelled;
    if (verified_token(source, games / target) != confirmation) return Result::DestinationExists;
    stage("cleanup");
    if (!clean_install(games / target, confirmation, cleanup_error, &expected)) return Result::IoError;
    if (cancelled_.load()) return Result::Cancelled;
  }
  if (!stamp || stamp != archive_stamp(source)) return Result::IoError;
  auto token = install_token(name, destination.filename(), *stamp);
  if (mapped) token += "mapped-v1\n";
  auto remember_failure = [&](const fs::path& path, const std::string& detail) {
    std::scoped_lock lock(mutex_);
    status_.file = paths::utf8(path.lexically_relative(games));
    status_.primary_error = detail;
  };
  auto directory_error = [&](const fs::path& path, int code) {
    std::string detail = "mkdir errno=" + std::to_string(code);
#ifdef __SWITCH__
    const unsigned rc = sd_result();
    char native[24];
    std::snprintf(native, sizeof native, " rc=0x%x", rc);
    detail += native;
    sd_report("zip", "mkdir", path.c_str(), code, rc);
    sd_compare(path.c_str(), true);
#endif
    remember_failure(path, detail);
  };
  stage("mkdir");
  if (!make_dir(destination, ec)) {
    directory_error(destination, ec.value());
    if (!ec || ec == std::errc::file_exists) return Result::DestinationExists;
    return io_error(ec);
  }
  stage("marker");
  InstallDirectory owned{destination, token, cleanup_error};
  const auto marker = destination / EngineDetector::install_marker;
  {
    InstallFile flag;
    if (flag.open(marker, token.size()) != Result::Idle ||
        (!token.empty() && flag.write(token.data(), token.size(), 0, true) != Result::Idle) ||
        flag.finish(token.empty()) != Result::Idle) {
      remember_failure(marker, flag.detail.empty() ? "marker errno=" + std::to_string(errno) : flag.detail);
      return Result::IoError;
    }
  }
  // Only distinct parent paths go to the filesystem. Validate paths again
  // during extraction and never overwrite an existing or duplicate file.
  stage("directories");
  for (const auto& dir : (mapped ? mapped->directories : directories)) {
    if (cancelled_.load()) return Result::Cancelled;
    if (dir == wrapper) continue;
    // Parents sort before children. Avoid recursive status probes on sdmc:.
    const auto target = destination / (wrapper.empty() ? dir : dir.lexically_relative(wrapper));
    if (!make_dir(target, ec)) {
      std::error_code probe;
      if (ec == std::errc::file_exists && fs::is_directory(fs::symlink_status(target, probe))) continue;
      directory_error(target, ec.value());
      NXLOG_ERROR("zip", "mkdir error=%d path=%s", ec.value(), paths::utf8(target).c_str());
      return io_error(ec);
    }
  }
  stage("extract");
  InstallWriter writer;
  constexpr auto kChunk = InstallWriter::chunk;
  std::uint64_t extracted = 0, writes = 0;
  std::size_t completed = 0;
  auto next_space_check = Clock::now();
  const auto unpack = visit_entries(source, true, cancelled_, [&](const ArchiveEntry& entry, auto read) {
    if (entry.size > total - extracted) return Result::InvalidZip;
    if (entry.directory) return directories.contains(entry.path) ? Result::Idle : Result::InvalidZip;
    if (completed >= files || (entry.path.has_parent_path() && !directories.contains(entry.path.parent_path()))) {
      return Result::InvalidZip;
    }
    if (!wrapper.empty() && (!entry.path.has_parent_path() || *entry.path.begin() != wrapper)) {
      return Result::UnsafeEntry;
    }
    const auto rel = mapped ? mapped->output(entry.path) : wrapper.empty() ? entry.path : entry.path.lexically_relative(wrapper);
    if (rel.empty()) return Result::InvalidZip;
    const auto output = destination / rel;
    {
      std::scoped_lock lock(mutex_);
      status_.file = nxrpg::paths::utf8(entry.path);
    }

    std::uint64_t file_bytes = 0;
    for (;;) {
      // Combine small RAR filter blocks. Always read through EOF so the
      // decoder can report late CRC failures, even at exact chunk boundaries.
      auto* block = writer.acquire();
      if (!block) return Result::IoError;
      unsigned filled = 0;
      bool eof = false;
      while (filled < kChunk) {
        if (cancelled_.load()) return Result::Cancelled;
        const auto count = read(block->data.get() + filled, kChunk - filled);
        if (cancelled_.load()) return Result::Cancelled;
        if (count < 0 || static_cast<unsigned>(count) > entry.size - file_bytes - filled) return Result::InvalidZip;
        if (!count) { eof = true; break; }
        filled += static_cast<unsigned>(count);
      }
      if (filled || !entry.size) {
        if (!file_bytes) block->path = output;
        block->offset = file_bytes;
        block->size = entry.size;
        block->count = filled;
        writer.submit();
        if (filled) ++writes;
        file_bytes += filled;
        extracted += filled;
        const auto now = Clock::now();
        if (now >= next_space_check) {
          available = free_space_at(games);
          next_space_check = now + std::chrono::seconds(1);
        }
        std::scoped_lock lock(mutex_);
        status_.extracted = extracted;
        status_.free_space = available;
      }
      if (eof) break;
    }
    if (file_bytes != entry.size) return Result::InvalidZip;
    ++completed;
    return Result::Idle;
  });
  const auto written = writer.finish(unpack == Result::Idle);
  if (written != Result::Idle) {
    std::scoped_lock lock(mutex_);
    status_.file = paths::utf8(writer.failed_path.lexically_relative(destination));
    status_.primary_error = writer.detail;
    return written;
  }
  if (unpack != Result::Idle) return unpack;
  if (extracted != total || completed != files) return Result::InvalidZip;
  if (mapped) {
    stage("path-map");
    const auto index = destination / MvzPaths::metadata;
    if (!paths::write_file_atomic(index, map_json)) return Result::IoError;
    std::ifstream readback(index, std::ios::binary);
    if (!readback || std::string(std::istreambuf_iterator<char>(readback), {}) != map_json) return Result::IoError;
  }
  stage("detect");
  const auto unpacked = Clock::now();
  const auto config = ConfigService::load_global(sd_root_);
  const ScanOptions options{.fallback_encoding = config.default_encoding};
  auto game = EngineDetector::inspect_directory(destination, options);
  if (!mapped && !game && game_roots.size() == 1 && wrapper.empty()) {
    game = EngineDetector::inspect_directory(destination / *game_roots.begin(), options);
  }
  if (cancelled_.load()) return Result::Cancelled;
  if (!game) return Result::UnsupportedGame;
  fs::path game_root = nxrpg::paths::from_utf8(game->game_path);
  if (game_root != destination) {
    stage("flatten");
    const auto rel = game_root.lexically_relative(destination);
    if (rel.empty() || *rel.begin() == "..") return Result::UnsafeEntry;
    while (game_root != destination) {
      if (auto rc = flatten_wrapper(game_root.parent_path(), game_root); rc != Result::Idle) return rc;
      game_root = game_root.parent_path();
    }
    game = EngineDetector::inspect_directory(destination, options);
    if (!game) return Result::UnsupportedGame;
  }
  if (cancelled_.load()) return Result::Cancelled;
  if (mapped) {
    if (lcf ? (game->engine != EngineKind::Rm2k && game->engine != EngineKind::Rm2k3)
        : rgss ? (game->engine != EngineKind::Rmxp && game->engine != EngineKind::Rmvx && game->engine != EngineKind::Rmvxa)
             : (game->engine != EngineKind::Rmmv && game->engine != EngineKind::Rmmz)) return Result::UnsupportedGame;
  }
  game_title::supplement(*game);
  if (!mapped && !retry && !chosen.empty()) {
    stage("install-title");
    if (!paths::write_file_atomic(destination / ".nxrpg-title", chosen)) return Result::IoError;
  }
  auto label = game_title::confirmed(destination);
  if (label.empty()) label = game->title;
  InstalledGame installed{game_id, nxrpg::paths::utf8(destination.filename()), label, game->engine};
  stage("publish");
  if (!unlink_file(marker)) return Result::IoError;
  owned.published = true;

  // Cleanup follows publication with every archive and output handle closed. The
  // UI keeps transfer workers stopped for the entire install, including cleanup.
  bool source_removed = false;
  try {
    const auto record = receipt_path(sd_root_, game_id);
    if (mapped || (mode != Mode::Normal && mode != Mode::Automatic)) {
      if (!commit_installed_game(destination)) NXLOG_WARN("zip", "Recovery install flush failed");
    } else if (stamp && commit_installed_game(destination) && !cancelled_.load() && stamp == archive_stamp(source)) {
      source_removed = unlink_file(source);
    }
    if (source_removed) {
      unlink_file(record);
    } else if ((!separate || mapped) && stamp && stamp == archive_stamp(source)) {
      // Let the user safely retry cleanup if the unchanged source is still present.
      JsonValue receipt = JsonValue::make_object();
      receipt.set("schemaVersion", static_cast<std::int64_t>(1));
      receipt.set("archive", archive);
      receipt.set("archiveSize", stamp->size);
      receipt.set("archiveMtime", stamp->mtime);
      receipt.set("title", installed.title);
      receipt.set("engine", std::string(to_string(installed.engine)));
      if (!paths::write_file_atomic(record, receipt.dump(false))) {
        NXLOG_WARN("zip", "Cannot save archive install receipt for %s", game_id.c_str());
      }
    }
  } catch (const std::exception& error) {
    NXLOG_WARN("zip", "Archive cleanup failed: %s", error.what());
  }
  const auto ms = [](auto span) { return static_cast<long long>(std::chrono::duration_cast<std::chrono::milliseconds>(span).count()); };
  NXLOG_INFO("zip", "installed game=%s format=%s bytes=%llu files=%zu dirs=%zu writes=%llu scanMs=%lld unpackMs=%lld totalMs=%lld",
             game_id.c_str(), nxrpg::paths::utf8(name.extension()).c_str(), static_cast<unsigned long long>(total),
             files, directories.size(), static_cast<unsigned long long>(writes), ms(scanned - started),
             ms(unpacked - scanned), ms(Clock::now() - started));
  if (!source_removed) NXLOG_WARN("zip", "Source archive not removed after installing %s", game_id.c_str());
  {
    std::scoped_lock lock(mutex_);
    status_.installed = std::move(installed);
    status_.source_removed = source_removed;
  }
  return Result::Installed;
}

}  // namespace nxrpg::launcher

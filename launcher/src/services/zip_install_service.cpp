#include "launcher/services/zip_install_service.hpp"
#include "nxrpg/encoding.hpp"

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

bool valid_component(std::string_view name) {
  if (name.empty() || name.back() == '.' || name.back() == ' ') return false;
#ifdef _WIN32
  // A DOS device name is not a regular file even when it has an extension.
  auto base = name.substr(0, name.find('.'));
  while (!base.empty() && base.back() == ' ') base.remove_suffix(1);
  const auto lower = ascii_lower(std::string(base));
  if (lower == "con" || lower == "prn" || lower == "aux" || lower == "nul" ||
      (lower.size() == 4 && (lower.starts_with("com") || lower.starts_with("lpt")) &&
       lower[3] >= '1' && lower[3] <= '9')) {
    return false;
  }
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
  return unlink(path.c_str()) == 0;
#endif
}

#ifndef __SWITCH__
bool flush_file(std::FILE* file) {
  if (std::fflush(file) != 0) return false;
#ifdef _WIN32
  return _commit(_fileno(file)) == 0;
#else
  return fsync(fileno(file)) == 0;
#endif
}

#endif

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
  if (fsdevTranslatePath(directory.c_str(), &device, path) != 0 || !device) return false;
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
    const fs::path& root, const fs::path& name) {
  const fs::path games = root / "games";
  const auto folder = nxrpg::paths::utf8(name.stem());
  const auto id = EngineDetector::compute_game_id(folder);
  std::error_code ec;
  if (!fs::is_directory(fs::symlink_status(games / name.stem(), ec)) ||
      EngineDetector::install_in_progress(games / name.stem())) return std::nullopt;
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
    if (!valid_component(component) || ascii_lower(std::string(component)) == EngineDetector::install_marker) return std::nullopt;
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

Result path_occupancy(const fs::path& path) {
  std::error_code ec;
  const auto state = fs::symlink_status(path, ec);
  if (fs::exists(state)) return Result::DestinationExists;
  if (ec && ec != std::errc::no_such_file_or_directory) return Result::IoError;
  return Result::Idle;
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

// Own only a directory that this install just created. Never remove an
// existing game or follow a marker from a previous run as a deletion request.
struct InstallDirectory {
  const fs::path& path;
  bool published = false;
  ~InstallDirectory() {
    if (published) return;
#ifdef __SWITCH__
    FsFileSystem* fs = nullptr;
    char translated[FS_MAX_PATH];
    if (fsdevTranslatePath(path.c_str(), &fs, translated) == 0 && fs &&
        R_SUCCEEDED(fsFsDeleteDirectoryRecursively(fs, translated))) return;
    NXLOG_ERROR("zip", "Cannot remove incomplete install %s", path.c_str());
#else
    std::error_code ec;
    fs::remove_all(path, ec);
    if (ec) NXLOG_ERROR("zip", "Cannot remove incomplete install: %s", ec.message().c_str());
#endif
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
      const auto expected = word(field + 1) | (word(field + 3) << 16);
      if (crc32(0, reinterpret_cast<const Bytef*>(name.data()), static_cast<uInt>(name.size())) != expected) continue;
      name.assign(reinterpret_cast<const char*>(field + 5), length - 5);
      break;
    }
  }
  if (!encoding::is_valid_utf8(name)) return Result::InvalidZip;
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
      const bool opened = extracting && !entry.directory;
      if (opened && unzOpenCurrentFile(zip.handle) != UNZ_OK) return Result::InvalidZip;
      const auto rc = visit(entry, [&](void* data, unsigned size) { return unzReadCurrentFile(zip.handle, data, size); });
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
  while (!fs::create_directory(extras, ec)) {
    if (ec && ec != std::errc::file_exists) return io_error(ec);
    extras = game_root / (".nxrpg-archive-" + std::to_string(suffix++));
  }
  for (const auto& sibling : siblings) {
    fs::rename(sibling, extras / sibling.filename(), ec);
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
    fs::rename(wrapper, from, ec);
    if (ec) return io_error(ec);
    break;
  }
  for (const auto& name : children) {
    fs::rename(from / name, destination / name, ec);
    if (ec) {
      NXLOG_ERROR("zip", "rename error=%d path=%s", ec.value(), nxrpg::paths::utf8(name).c_str());
      return io_error(ec);
    }
  }
  if (!fs::remove(from, ec)) return Result::IoError;
  return Result::Idle;
}

// One exclusive create per file. On SD, reserve its known size and fold the
// durable flush into the final write rather than issuing a separate IPC.
class InstallFile {
 public:
  Result open(const fs::path& path, std::uint64_t size) {
#ifdef __SWITCH__
    FsFileSystem* device = nullptr;
    char translated[FS_MAX_PATH];
    if (fsdevTranslatePath(path.c_str(), &device, translated) != 0 || !device) {
      NXLOG_ERROR("zip", "translate errno=%d path=%s", errno, path.c_str());
      return Result::IoError;
    }
    if (size > static_cast<std::uint64_t>(INT64_MAX)) return Result::NoSpace;
    const auto create = fsFsCreateFile(device, translated, static_cast<s64>(size), 0);
    if (R_FAILED(create)) {
      NXLOG_ERROR("zip", "create rc=0x%x path=%s", (unsigned)create, translated);
      if (path_occupancy(path) == Result::DestinationExists) return Result::UnsafeEntry;
      auto free = free_space_at(path.parent_path());
      return free && *free < size ? Result::NoSpace : Result::IoError;
    }
    const auto opened = fsFsOpenFile(device, translated, FsOpenMode_Write, &file_);
    opened_ = R_SUCCEEDED(opened);
    if (!opened_) NXLOG_ERROR("zip", "open rc=0x%x path=%s", (unsigned)opened, translated);
    return opened_ ? Result::Idle : Result::IoError;
#else
    (void)size;
#ifdef _WIN32
    file_ = _wfopen(path.c_str(), L"wbx");
#else
    file_ = std::fopen(path.c_str(), "wbx");
#endif
    if (!file_) return errno == EEXIST ? Result::UnsafeEntry : io_error({errno, std::generic_category()});
    return Result::Idle;
#endif
  }
  Result write(const void* bytes, std::size_t count, std::uint64_t offset, bool final) {
#ifdef __SWITCH__
    const auto rc = fsFileWrite(&file_, static_cast<s64>(offset), bytes, count,
                                final ? FsWriteOption_Flush : FsWriteOption_None);
    if (R_FAILED(rc)) {
      NXLOG_ERROR("zip", "write rc=0x%x offset=%llu flush=%d", (unsigned)rc, (unsigned long long)offset, final);
      return Result::IoError;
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
        NXLOG_ERROR("zip", "flush rc=0x%x", (unsigned)rc);
        return Result::IoError;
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
    return Result::Idle;
  }
  ~InstallFile() {
#ifdef __SWITCH__
    if (opened_) fsFileClose(&file_);
#else
    if (file_) std::fclose(file_);
#endif
  }
 private:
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
      if (rc != Result::Idle) NXLOG_ERROR("zip", "writer path=%s", nxrpg::paths::utf8(current).c_str());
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

ZipInstallService::ZipInstallService(fs::path sd_root) : sd_root_(std::move(sd_root)) {}

ZipInstallService::~ZipInstallService() {
  cancel();
  if (worker_.joinable()) worker_.join();
}

std::vector<ZipInstallService::Archive> ZipInstallService::archives() const {
  const auto games = sd_root_ / "games";
  std::vector<Archive> found;
  std::unordered_set<std::string> names;
  std::error_code ec;
  for (fs::directory_iterator it(games, ec), end; !ec && it != end; it.increment(ec)) {
    std::error_code entry_ec;
    const auto name = it->path().filename();
    names.insert(ascii_lower(nxrpg::paths::utf8(name)));
    if (valid_archive_name(name) && fs::is_regular_file(it->symlink_status(entry_ec))) {
      found.push_back({nxrpg::paths::utf8(name), std::nullopt});
    }
  }
  for (auto& archive : found) {
    const fs::path name = nxrpg::paths::from_utf8(archive.name);
    const auto folder = name.stem();
    archive.folder_hint = folder_hint(games / name);
    if (path_occupancy(games / folder) == Result::DestinationExists) {
      std::error_code marker_ec;
      archive.incomplete = fs::is_directory(fs::symlink_status(games / folder, marker_ec)) &&
                           fs::is_regular_file(fs::symlink_status(games / folder / EngineDetector::install_marker, marker_ec));
      if (!archive.incomplete) archive.installed = installed_game(sd_root_, name);
      archive.name_conflict = !archive.installed;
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
  const auto installed = installed_game(sd_root_, name);
  if (!installed || !commit_installed_game(games / name.stem()) || !installed_game(sd_root_, name)) return false;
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

bool ZipInstallService::start(const std::string& archive) {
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
    worker_ = std::thread([this, archive] {
      Result result = Result::IoError;
      try {
        result = install(archive);
      } catch (const std::exception& error) {
        NXLOG_ERROR("zip", "Install failed: %s", error.what());
      }
      std::scoped_lock lock(mutex_);
      if (result != Result::Installed && result != Result::Cancelled) {
        NXLOG_ERROR("zip", "result=%d stage=%s archive=%s file=%s", (int)result,
                    status_.stage.c_str(), archive.c_str(), status_.file.c_str());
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

ZipInstallService::Result ZipInstallService::install(const std::string& archive) {
  const fs::path name = nxrpg::paths::from_utf8(archive);
  if (!valid_archive_name(name)) return Result::UnsafeEntry;
  const auto games = sd_root_ / "games";
  const auto source = games / name;
  const auto destination = games / name.stem();
  auto stage = [this](const char* value) {
    std::scoped_lock lock(mutex_);
    status_.stage = value;
  };
  stage("source");
  std::error_code ec;
  if (!fs::is_regular_file(fs::symlink_status(source, ec))) return Result::IoError;
  const auto stamp = archive_stamp(source);
  stage("destination");
  const auto destination_check = destination_status(destination);
  if (destination_check != Result::Idle) return destination_check;
  // Do not attach a different game to an earlier installation's isolated saves.
  const auto game_id = EngineDetector::compute_game_id(nxrpg::paths::utf8(destination.filename()));
  if (fs::exists(fs::symlink_status(sd_root_ / "saves" / game_id, ec))) return Result::DestinationExists;
  if (ec && ec != std::errc::no_such_file_or_directory) return io_error(ec);

  const auto started = Clock::now();
  auto available = free_space_at(games);
  std::uint64_t total = 0;
  std::size_t files = 0;
  std::set<fs::path> directories;
  // Only unwrap a single, unambiguous RGSS game. Archives with siblings
  // must retain the normal detection and extras-preservation path.
  fs::path wrapper;
  bool single_root = true, has_ini = false, has_scripts = false;
  stage("scan");
  const auto scan = visit_entries(source, false, cancelled_, [&](const ArchiveEntry& entry, auto) {
    if (entry.size > std::numeric_limits<std::uint64_t>::max() - total) return Result::NoSpace;
    total += entry.size;
    if (!entry.directory) ++files;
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
  const auto scanned = Clock::now();
  {
    std::scoped_lock lock(mutex_);
    status_.total = total;
    status_.free_space = available;
  }
  if (available && total > *available) return Result::NoSpace;
  if (cancelled_.load()) return Result::Cancelled;
  stage("mkdir");
  if (!fs::create_directory(destination, ec)) {
    if (!ec || ec == std::errc::file_exists) return Result::DestinationExists;
    return io_error(ec);
  }
  stage("marker");
  InstallDirectory owned{destination};
  const auto marker = destination / EngineDetector::install_marker;
  {
    InstallFile flag;
    if (flag.open(marker, 0) != Result::Idle || flag.finish(true) != Result::Idle) return Result::IoError;
  }
  // Only distinct parent paths go to the filesystem. Validate paths again
  // during extraction and never overwrite an existing or duplicate file.
  stage("directories");
  for (const auto& dir : directories) {
    if (cancelled_.load()) return Result::Cancelled;
    if (dir == wrapper) continue;
    // Parents sort before children. Avoid recursive status probes on sdmc:.
    const auto target = destination / (wrapper.empty() ? dir : dir.lexically_relative(wrapper));
#ifdef __SWITCH__
    FsFileSystem* device = nullptr;
    char translated[FS_MAX_PATH];
    if (target.native().size() >= FS_MAX_PATH || fsdevTranslatePath(target.c_str(), &device, translated) != 0 || !device) {
      NXLOG_ERROR("zip", "mkdir translate errno=%d path=%s", errno, target.c_str());
      return Result::IoError;
    }
    const auto rc = fsFsCreateDirectory(device, translated);
    if (R_FAILED(rc)) {
      FsDirEntryType type{};
      if (R_SUCCEEDED(fsFsGetEntryType(device, translated, &type)) && type == FsDirEntryType_Dir) continue;
      NXLOG_ERROR("zip", "mkdir rc=0x%x path=%s", (unsigned)rc, translated);
      return Result::IoError;
    }
#else
    fs::create_directory(target, ec);
    if (ec) {
      NXLOG_ERROR("zip", "mkdir error=%d path=%s", ec.value(), nxrpg::paths::utf8(dir).c_str());
      return io_error(ec);
    }
#endif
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
    const auto output = destination / (wrapper.empty() ? entry.path : entry.path.lexically_relative(wrapper));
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
  if (written != Result::Idle) return written;
  if (unpack != Result::Idle) return unpack;
  if (extracted != total || completed != files) return Result::InvalidZip;
  stage("detect");
  const auto unpacked = Clock::now();
  const auto config = ConfigService::load_global(sd_root_);
  const auto game = EngineDetector::inspect_directory(destination, {.fallback_encoding = config.default_encoding});
  if (cancelled_.load()) return Result::Cancelled;
  if (!game) return Result::UnsupportedGame;
  const fs::path game_root = nxrpg::paths::from_utf8(game->game_path);
  if (game_root != destination) {
    stage("flatten");
    if (auto rc = flatten_wrapper(destination, game_root); rc != Result::Idle) return rc;
  }
  if (cancelled_.load()) return Result::Cancelled;
  InstalledGame installed{game_id, nxrpg::paths::utf8(destination.filename()), game->title, game->engine};
  stage("publish");
  if (!unlink_file(marker)) return Result::IoError;
  owned.published = true;

  // Cleanup follows publication with every archive and output handle closed. The
  // UI keeps transfer workers stopped for the entire install, including cleanup.
  bool source_removed = false;
  try {
    const auto record = receipt_path(sd_root_, game_id);
    if (stamp && commit_installed_game(destination) && !cancelled_.load() && stamp == archive_stamp(source)) {
      source_removed = unlink_file(source);
    }
    if (source_removed) {
      unlink_file(record);
    } else if (stamp && stamp == archive_stamp(source)) {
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

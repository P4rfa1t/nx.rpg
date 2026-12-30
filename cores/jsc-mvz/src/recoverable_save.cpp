#include "jsc_mvz/recoverable_save.hpp"

#include <cstdio>
#include "nxrpg/paths.hpp"
#include <fstream>
#include <iterator>
#include <system_error>
#include <vector>

#ifdef _WIN32
#include <io.h>
#else
#include <unistd.h>
#endif

namespace nxrpg::jsc_mvz {

namespace {

namespace fs = std::filesystem;

constexpr std::string_view kTxnDirName = ".nxrpg-save-txn";
constexpr std::string_view kTmpSuffix = ".tmp";
constexpr std::string_view kBakSuffix = ".bak";
constexpr std::string_view kReadySuffix = ".ready";

bool write_and_sync_file(const fs::path& path, std::string_view data) {
#ifdef _WIN32
  std::FILE* fp = _wfopen(path.c_str(), L"wb");
#else
  std::FILE* fp = std::fopen(path.c_str(), "wb");
#endif
  if (!fp) return false;
  bool ok = true;
  if (!data.empty()) {
    ok = (std::fwrite(data.data(), 1, data.size(), fp) == data.size());
  }
  if (ok) {
    ok = (std::fflush(fp) == 0);
  }
  if (ok) {
#ifdef _WIN32
    int fd = _fileno(fp);
    if (fd < 0 || _commit(fd) != 0) ok = false;
#else
    int fd = fileno(fp);
    if (fd < 0 || ::fsync(fd) != 0) ok = false;
#endif
  }
  if (std::fclose(fp) != 0) ok = false;
  return ok;
}

// A journal path must never redirect outside its save tree. Horizon SD
// does not support symlinks, and its fsdev has no lstat.
bool unsafe_link(const fs::path& path) {
#ifdef __SWITCH__
  (void)path;
  return false;
#else
  std::error_code ec;
  const bool link = fs::is_symlink(path, ec);
  return link || (ec && ec != std::errc::no_such_file_or_directory);
#endif
}

bool move_to_empty(const fs::path& from, const fs::path& to) {
  std::error_code ec;
  if (fs::exists(to, ec) || ec) return false;
  fs::rename(from, to, ec);
  return !ec;
}

std::string encode_rel_name(std::string_view rel) {
  std::string out;
  out.reserve(rel.size() * 2);
  constexpr char kHex[] = "0123456789abcdef";
  for (unsigned char c : rel) {
    out.push_back(kHex[(c >> 4) & 0x0F]);
    out.push_back(kHex[c & 0x0F]);
  }
  return out;
}

std::optional<std::string> decode_rel_name(std::string_view hex) {
  if (hex.empty() || (hex.size() % 2) != 0) return std::nullopt;
  auto from_hex = [](char ch) -> int {
    if (ch >= '0' && ch <= '9') return ch - '0';
    if (ch >= 'a' && ch <= 'f') return ch - 'a' + 10;
    if (ch >= 'A' && ch <= 'F') return ch - 'A' + 10;
    return -1;
  };
  std::string out;
  out.reserve(hex.size() / 2);
  for (std::size_t i = 0; i < hex.size(); i += 2) {
    int hi = from_hex(hex[i]);
    int lo = from_hex(hex[i + 1]);
    if (hi < 0 || lo < 0) return std::nullopt;
    out.push_back(static_cast<char>((hi << 4) | lo));
  }
  return out;
}

}  // namespace

RecoverableSaveStore::RecoverableSaveStore(fs::path save_root)
    : save_root_(std::move(save_root)) {}

fs::path RecoverableSaveStore::txn_dir() const {
  return save_root_ / std::string(kTxnDirName);
}

std::string RecoverableSaveStore::txn_stem_for(std::string_view relative_name) const {
  return encode_rel_name(relative_name);
}

std::optional<fs::path> RecoverableSaveStore::resolve_safe_target(std::string_view relative_name) const {
  if (relative_name.empty()) return std::nullopt;
  if (relative_name.front() == '/' || relative_name.front() == '\\') return std::nullopt;
  if (relative_name.find_first_of(":\\") != relative_name.npos ||
      relative_name.find('\0') != relative_name.npos || unsafe_link(save_root_) ||
      unsafe_link(txn_dir())) return std::nullopt;
  auto rel = paths::from_utf8(std::string(relative_name));
  if (rel.is_absolute()) return std::nullopt;

  fs::path clean;
  for (const auto& part : rel) {
    const auto bytes = part.u8string();
    std::string s(bytes.begin(), bytes.end());
    for (char& ch : s) if (ch >= 'A' && ch <= 'Z') ch += 'a' - 'A';
    if (s.empty() || s == ".") continue;
    if (s == ".." || s == kTxnDirName) return std::nullopt;
    clean /= part;
    if (unsafe_link(save_root_ / clean)) return std::nullopt;
  }
  if (clean.empty()) return std::nullopt;
  return save_root_ / clean;
}

SaveRecoveryReport RecoverableSaveStore::recover_all() {
  SaveRecoveryReport report{};
  std::error_code ec;
  const fs::path dir = txn_dir();
  if (unsafe_link(save_root_) || unsafe_link(dir) || !fs::is_directory(dir, ec)) return report;

  // Collect unique stems present in the txn directory.
  std::vector<std::string> stems;
  for (const auto& entry : fs::directory_iterator(dir, ec)) {
    if (!entry.is_regular_file(ec)) continue;
    const std::string name = entry.path().filename().string();
    auto strip_suffix = [&](std::string_view suffix) -> std::optional<std::string> {
      if (name.size() > suffix.size() &&
          name.compare(name.size() - suffix.size(), suffix.size(), suffix) == 0) {
        return name.substr(0, name.size() - suffix.size());
      }
      return std::nullopt;
    };
    std::optional<std::string> stem = strip_suffix(kReadySuffix);
    if (!stem) stem = strip_suffix(kBakSuffix);
    if (!stem) stem = strip_suffix(kTmpSuffix);
    if (!stem) continue;
    bool seen = false;
    for (const auto& existing : stems) {
      if (existing == *stem) {
        seen = true;
        break;
      }
    }
    if (!seen) stems.push_back(std::move(*stem));
  }

  for (const auto& stem : stems) {
    const auto rel_opt = decode_rel_name(stem);
    const fs::path tmp_path = dir / (stem + std::string(kTmpSuffix));
    const fs::path ready_path = dir / (stem + std::string(kReadySuffix));
    const fs::path bak_path = dir / (stem + std::string(kBakSuffix));
    if (!rel_opt || unsafe_link(tmp_path) || unsafe_link(bak_path) || unsafe_link(ready_path)) continue;
    const auto target_opt = resolve_safe_target(*rel_opt);
    if (!target_opt) continue;
    const fs::path& target = *target_opt;

    const bool has_ready = fs::is_regular_file(ready_path, ec);
    const bool has_tmp = fs::is_regular_file(tmp_path, ec);
    const bool has_bak = fs::is_regular_file(bak_path, ec);
    const bool has_target = fs::is_regular_file(target, ec);

    std::ifstream marker;
    if (has_ready) marker.open(ready_path, std::ios::binary);
    const bool synced = marker.is_open() && marker.get() == '1' && marker.peek() == EOF && !marker.bad();
    if (marker.is_open()) marker.close();
    if (synced && has_tmp) {
      // New payload was completely synced before interruption: finish promoting tmp -> target.
      fs::create_directories(target.parent_path(), ec);
      if (ec || (has_target && !move_to_empty(target, bak_path))) continue;
      if (move_to_empty(tmp_path, target)) {
        fs::remove(ready_path, ec);
        fs::remove(bak_path, ec);
        ++report.recovered_from_tmp;
      } else if (has_target || has_bak) {
        (void)move_to_empty(bak_path, target);
      }
    } else if (!has_target && has_bak) {
      // Interrupted after moving target -> bak, before tmp was committed: restore bak -> target.
      fs::create_directories(target.parent_path(), ec);
      if (move_to_empty(bak_path, target)) {
        fs::remove(tmp_path, ec);
        fs::remove(ready_path, ec);
        ++report.restored_from_backup;
      }
    } else {
      // Target is intact and no committed replacement exists: discard incomplete txn files.
      if (has_tmp) {
        fs::remove(tmp_path, ec);
        ++report.cleaned_stale_files;
      }
      if (has_ready) {
        fs::remove(ready_path, ec);
        ++report.cleaned_stale_files;
      }
      if (has_bak) {
        fs::remove(bak_path, ec);
        ++report.cleaned_stale_files;
      }
    }
  }

  return report;
}

bool RecoverableSaveStore::write_save(std::string_view relative_name, std::string_view data) {
  const auto target_opt = resolve_safe_target(relative_name);
  if (!target_opt) return false;
  const fs::path& target = *target_opt;

  std::error_code ec;
  fs::create_directories(target.parent_path(), ec);
  if (ec) return false;
  const fs::path dir = txn_dir();
  fs::create_directories(dir, ec);
  if (ec) return false;

  const std::string stem = txn_stem_for(relative_name);
  const fs::path tmp_path = dir / (stem + std::string(kTmpSuffix));
  const fs::path ready_path = dir / (stem + std::string(kReadySuffix));
  const fs::path bak_path = dir / (stem + std::string(kBakSuffix));

  // Never truncate a previous transaction under a stale ready marker.
  for (const auto& entry : {tmp_path, ready_path, bak_path}) {
    if (unsafe_link(entry)) return false;
    if (fs::exists(entry, ec)) {
      (void)recover_all();
      for (const auto& path : {tmp_path, ready_path, bak_path})
        if (unsafe_link(path) || fs::exists(path, ec) || ec) return false;
      break;
    }
    if (ec) return false;
  }
  if (fs::exists(target, ec) && !fs::is_regular_file(target, ec)) return false;
  if (ec) return false;
  // Step 1: Write & fsync new payload to .tmp, then write .ready commit marker.
  if (!write_and_sync_file(tmp_path, data)) {
    fs::remove(tmp_path, ec);
    return false;
  }
  if (!write_and_sync_file(ready_path, "1")) {
    fs::remove(tmp_path, ec);
    fs::remove(ready_path, ec);
    return false;
  }

  // Step 2: Preserve prior target as .bak (Horizon fsdev does not atomically overwrite on rename).
  bool had_existing = fs::is_regular_file(target, ec);
  if (had_existing) {
    if (!move_to_empty(target, bak_path)) {
      fs::remove(ready_path, ec);
      fs::remove(tmp_path, ec);
      return false;
    }
  }

  // Step 3: Promote synced .tmp -> target, then retire .ready and .bak.
  if (!move_to_empty(tmp_path, target)) {
    if (had_existing && fs::is_regular_file(bak_path, ec)) {
      (void)move_to_empty(bak_path, target);
    }
    fs::remove(ready_path, ec);
    return false;
  }

  fs::remove(ready_path, ec);
  fs::remove(bak_path, ec);
  return true;
}

std::optional<std::string> RecoverableSaveStore::read_save(std::string_view relative_name) {
  (void)recover_all();
  const auto target_opt = resolve_safe_target(relative_name);
  if (!target_opt) return std::nullopt;
  std::ifstream ifs(*target_opt, std::ios::binary);
  if (!ifs) return std::nullopt;
  return std::string((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
}

bool RecoverableSaveStore::remove_save(std::string_view relative_name) {
  const auto target_opt = resolve_safe_target(relative_name);
  if (!target_opt) return false;
  std::error_code ec;
  const std::string stem = txn_stem_for(relative_name);
  const fs::path dir = txn_dir();
  fs::remove(dir / (stem + std::string(kTmpSuffix)), ec);
  fs::remove(dir / (stem + std::string(kReadySuffix)), ec);
  fs::remove(dir / (stem + std::string(kBakSuffix)), ec);
  ec.clear();
  bool existed = fs::exists(*target_opt, ec);
  if (ec || (existed && !fs::is_regular_file(*target_opt, ec))) return false;
  if (!existed) return true;
  return fs::remove(*target_opt, ec) && !ec;
}

}  // namespace nxrpg::jsc_mvz

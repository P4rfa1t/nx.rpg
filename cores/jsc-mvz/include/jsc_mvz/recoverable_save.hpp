#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

namespace nxrpg::jsc_mvz {

struct SaveRecoveryReport {
  std::uint32_t recovered_from_tmp = 0;
  std::uint32_t restored_from_backup = 0;
  std::uint32_t cleaned_stale_files = 0;
};

/// Native 3-step recoverable save store (.tmp -> fsync -> .bak -> target).
/// Preserves the prior save until the new payload is synced and recovers interrupted
/// replacements under `<save_dir>/.nxrpg-save-txn/` on startup or file access.
class RecoverableSaveStore {
 public:
  explicit RecoverableSaveStore(std::filesystem::path save_root);

  /// Scans `<save_root>/.nxrpg-save-txn/` and resolves any interrupted transactions.
  SaveRecoveryReport recover_all();

  /// Atomically writes `data` to `<save_root>/<relative_name>` using the 3-step txn flow.
  /// Rejects path traversal (`..`, absolute paths, or `.nxrpg-save-txn` targets).
  bool write_save(std::string_view relative_name, std::string_view data);

  /// Recovers any pending txn for `relative_name` before reading its bytes.
  std::optional<std::string> read_save(std::string_view relative_name);

  /// Safely removes `<save_root>/<relative_name>` and any leftover txn artifacts for it.
  bool remove_save(std::string_view relative_name);

  [[nodiscard]] const std::filesystem::path& save_root() const noexcept { return save_root_; }

 private:
  [[nodiscard]] std::optional<std::filesystem::path> resolve_safe_target(
      std::string_view relative_name) const;
  [[nodiscard]] std::filesystem::path txn_dir() const;
  [[nodiscard]] std::string txn_stem_for(std::string_view relative_name) const;

  std::filesystem::path save_root_;
};

}  // namespace nxrpg::jsc_mvz

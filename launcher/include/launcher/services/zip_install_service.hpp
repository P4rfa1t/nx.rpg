#pragma once

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include "nxrpg/types.hpp"

namespace nxrpg::launcher {

class ZipInstallService {
 public:
  enum class Result { Idle, Installing, Installed, Cancelled, InvalidZip,
                      UnsafeEntry, UnsupportedGame, NoSpace, DestinationExists, IoError, IncompatiblePath };

  struct InstalledGame {
    std::string id;
    std::string folder;
    std::string title;
    EngineKind engine = EngineKind::Unknown;
    bool operator==(const InstalledGame&) const = default;
  };

  enum class Mode { Automatic, Normal, Separate, Retry, RetrySeparate, Compatible };

  struct Archive {
    std::string name;
    std::optional<InstalledGame> installed;
    bool name_conflict = false;
    bool incomplete = false;
    std::string folder_hint{};
    std::string retry_token{};
    bool existing_game = false;
    std::string separate_folder{};

    [[nodiscard]] bool pending() const { return !installed && !name_conflict; }
    bool operator==(const Archive&) const = default;
  };

  struct Status {
    Result result = Result::Idle;
    std::string archive;
    std::string file;
    std::uint64_t extracted = 0;
    std::uint64_t total = 0;
    std::optional<std::uint64_t> free_space;
    unsigned library_revision = 0;
    std::optional<InstalledGame> installed;
    bool source_removed = false;
    std::string stage{};
    std::string primary_error{};
    std::string cleanup_error{};
  };

  explicit ZipInstallService(std::filesystem::path sd_root);
  ~ZipInstallService();

  [[nodiscard]] std::vector<std::string> pending() const;
  [[nodiscard]] std::vector<Archive> archives() const;
  [[nodiscard]] Status status() const;
  struct Proposal {
    std::string folder;
    bool copy = false;
    std::string source_stamp;
  };
  [[nodiscard]] Proposal propose(const std::string& archive, const std::atomic<bool>& cancel) const;
  [[nodiscard]] std::string unique_folder(const std::string& folder) const;
  [[nodiscard]] bool unchanged(const std::string& archive, const std::string& stamp) const;
  [[nodiscard]] bool available_folder(const std::string& folder) const;
  // Called on the UI thread, with both transfer services stopped.
  bool start(const std::string& archive, Mode mode = Mode::Automatic, std::string confirmation = {},
             std::string folder = {});
  [[nodiscard]] bool remove_installed_archive(const std::string& archive);
  void forget_removed_game(const std::string& id);
  void cancel();
  struct StorageRow {
    std::string key, standard, native; // empty = passed for a backend that ran
  };
  struct StorageReport {
    std::vector<StorageRow> rows;
    bool has_native = false;
    std::string setup, cleanup;
    bool skipped_unicode = false;
    unsigned mapped_games = 0, invalid_maps = 0;
    bool basic_ok() const {
      if (!setup.empty() || rows.empty()) return false;
      for (const auto& row : rows) if (row.key == "ascii" || row.key == "short" || row.key == "symbols") {
        if (!row.standard.empty() || !row.native.empty()) return false;
      }
      return true;
    }
    bool unicode_ok() const {
      if (skipped_unicode || !setup.empty() || rows.empty()) return false;
      for (const auto& row : rows) if (row.key != "ascii" && row.key != "short" && row.key != "symbols" && row.key != "long") {
        if (!row.standard.empty() || !row.native.empty()) return false;
      }
      return true;
    }
    [[nodiscard]] bool passed() const { return !skipped_unicode && executed_ok(); }
    [[nodiscard]] bool executed_ok() const {
      if (rows.empty() || invalid_maps || !setup.empty() || !cleanup.empty()) return false;
      for (const auto& row : rows) if (!row.standard.empty() || !row.native.empty()) return false;
      return true;
    }
  };
  [[nodiscard]] StorageReport check_storage() const;

 private:
  Result install(const std::string& archive, Mode mode, const std::string& confirmation,
                 const std::string& folder, std::string& cleanup_error);

  std::filesystem::path sd_root_;
  mutable std::mutex mutex_;
  Status status_;
  std::atomic<bool> cancelled_{false};
  std::thread worker_;
  std::string unicode_failure_;  // worker only, avoid repeating failed probes on the same card
};

}  // namespace nxrpg::launcher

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
                      UnsafeEntry, UnsupportedGame, NoSpace, DestinationExists, IoError };

  struct InstalledGame {
    std::string id;
    std::string folder;
    std::string title;
    EngineKind engine = EngineKind::Unknown;
    bool operator==(const InstalledGame&) const = default;
  };

  struct Archive {
    std::string name;
    std::optional<InstalledGame> installed;
    bool name_conflict = false;
    bool incomplete = false;
    std::string folder_hint{};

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
  };

  explicit ZipInstallService(std::filesystem::path sd_root);
  ~ZipInstallService();

  [[nodiscard]] std::vector<std::string> pending() const;
  [[nodiscard]] std::vector<Archive> archives() const;
  [[nodiscard]] Status status() const;
  // Called on the UI thread, with both transfer services stopped.
  bool start(const std::string& archive);
  [[nodiscard]] bool remove_installed_archive(const std::string& archive);
  void forget_removed_game(const std::string& id);
  void cancel();

 private:
  Result install(const std::string& archive);

  std::filesystem::path sd_root_;
  mutable std::mutex mutex_;
  Status status_;
  std::atomic<bool> cancelled_{false};
  std::thread worker_;
};

}  // namespace nxrpg::launcher

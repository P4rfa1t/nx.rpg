#pragma once

#include <cstdint>
#include <filesystem>
#include <string>

#include "nxrpg/types.hpp"
#include "nxrpg/paths.hpp"

namespace nxrpg::launcher {

struct BootContext {
  bool returned_from_core = false;  // True when launched with `--from-core`
  bool failed_core_load = false;    // The HOME loader could not read a core NRO.
  MemoryExecutionMode memory_mode = MemoryExecutionMode::ApplicationFullRam;
  std::string sd_root = "sdmc:/switch/nx.rpg";

  [[nodiscard]] std::filesystem::path sd_path() const { return paths::from_utf8(sd_root); }

  [[nodiscard]] bool needs_full_memory_guide() const {
    return memory_mode == MemoryExecutionMode::AppletRestrictedRam;
  }
};

/// Top-level application controller for `nx.rpg.nro`.
class LauncherApp {
 public:
  static BootContext parse_boot_context(int argc, const char* const* argv);

  /// Records elapsed play time from `runtime/active_session.json` when returning from a core.
  static bool finalize_active_session(
      const std::filesystem::path& sd_root,
      std::uint64_t now_epoch = 0,
      std::string* returned_game_id = nullptr);

  /// Logs a launch marker when startup was not a return from the core.
  static bool report_unreturned_session(const std::filesystem::path& sd_root);

  /// Loads config and translations, checks the last session on core return,
  /// and runs the frontend for the selected platform.
  int run(const BootContext& ctx);
};

}  // namespace nxrpg::launcher

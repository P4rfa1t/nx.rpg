#pragma once

#include <algorithm>
#include <memory>
#include <string>
#include <vector>

#include "launcher/app.hpp"
#include "launcher/services/i18n_service.hpp"
#include "launcher/services/library_service.hpp"
#include "launcher/services/transfer_service.hpp"
#include "launcher/services/zip_install_service.hpp"
#include "nxrpg/types.hpp"

#ifdef NXRPG_HAS_BOREALIS
#include <borealis.hpp>
#endif

namespace nxrpg::launcher::views {

/// In-memory filter state for one library tab. TabFrame recreates its content on tab changes.
struct GameGridFilterState {
  std::string title_query;
  bool favorites_only = false;
  EngineKind engine = EngineKind::Unknown;
  std::string reveal_game_id;  // One-shot request from the ZIP install shortcut.

  [[nodiscard]] bool is_filtered() const {
    return !title_query.empty() || favorites_only || engine != EngineKind::Unknown;
  }

  void clear() {
    title_query.clear();
    favorites_only = false;
    engine = EngineKind::Unknown;
  }

  [[nodiscard]] bool matches(const LibraryEntry& entry, bool recent_only) const {
    if (recent_only && entry.last_played_at == 0 && !entry.favorite) return false;
    if (favorites_only && !entry.favorite) return false;
    if (engine != EngineKind::Unknown && entry.game.engine != engine) return false;
    if (title_query.empty()) return true;

    // Fold ASCII only; UTF-8 bytes are unchanged so CJK substrings still match.
    const auto lower = [](char c) { return c >= 'A' && c <= 'Z' ? c + ('a' - 'A') : c; };
    const auto contains = [&](const std::string& title) {
      return std::search(title.begin(), title.end(), title_query.begin(), title_query.end(),
                         [&](char a, char b) { return lower(a) == lower(b); }) != title.end();
    };
    return contains(entry.game.title) || contains(entry.installed_title) || contains(entry.display_title);
  }
};

/// Controller- and touch-friendly Borealis game list with engine, title and favorite filters.
#ifdef NXRPG_HAS_BOREALIS
class GameGridTab : public brls::Box {
 public:
  enum class Mode { Library, Search, Recent };

  GameGridTab(BootContext ctx, std::shared_ptr<I18nService> i18n,
              std::shared_ptr<TransferService> transfer,
              std::shared_ptr<ZipInstallService> zip_install, Mode mode,
              std::shared_ptr<GameGridFilterState> filters);
  ~GameGridTab() override;

  void set_engine_filter(EngineKind filter_or_unknown_for_all);
  void reload(bool force_rescan);

 private:
  class RefreshTask;
  void refresh_if_active();
  void rebuild_rows();
  void launch_game_with_precheck(const DetectedGame& game);

  BootContext ctx_;
  std::shared_ptr<I18nService> i18n_;
  std::shared_ptr<TransferService> transfer_;
  std::shared_ptr<ZipInstallService> zip_install_;
  std::unique_ptr<RefreshTask> refresh_task_;
  unsigned library_revision_ = 0;
  bool reload_pending_ = false;
  Mode mode_;
  std::shared_ptr<GameGridFilterState> filters_;
  std::string preferred_game_id_;
  brls::View* initial_focus_origin_ = nullptr;
  std::vector<LibraryEntry> entries_;
  brls::Header* header_ = nullptr;
  brls::DetailCell* clear_cell_ = nullptr;
  brls::ScrollingFrame* scroll_ = nullptr;
  brls::Box* list_box_ = nullptr;
};
#else
class GameGridTab {
 public:
  void set_engine_filter(EngineKind filter_or_unknown_for_all);
};
#endif

}  // namespace nxrpg::launcher::views

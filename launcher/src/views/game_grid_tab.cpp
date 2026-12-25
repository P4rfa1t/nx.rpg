#include "nxrpg/paths.hpp"
#include "launcher/views/game_grid_tab.hpp"

#include <algorithm>
#include <array>
#include <utility>

#include "launcher/services/config_service.hpp"
#include "launcher/services/core_dispatcher.hpp"
#include "launcher/views/game_detail_activity.hpp"
#include "nxrpg/logger.hpp"

namespace nxrpg::launcher::views {

#ifdef NXRPG_HAS_BOREALIS

namespace {

constexpr std::array<EngineKind, 8> kFilterOrder = {
    EngineKind::Unknown,  // All engines
    EngineKind::Rm2k,
    EngineKind::Rm2k3,
    EngineKind::Rmxp,
    EngineKind::Rmvx,
    EngineKind::Rmvxa,
    EngineKind::Rmmv,
    EngineKind::Rmmz,
};

std::string format_duration_short(std::uint64_t secs) {
  if (secs == 0) return "";
  std::uint64_t mins = secs / 60;
  std::uint64_t hrs = mins / 60;
  if (hrs > 0) return std::to_string(hrs) + "h " + std::to_string(mins % 60) + "m";
  if (mins > 0) return std::to_string(mins) + "m";
  return std::to_string(secs) + "s";
}

}  // namespace

class GameGridTab::RefreshTask : public brls::RepeatingTask {
 public:
  explicit RefreshTask(GameGridTab* tab) : brls::RepeatingTask(500), tab_(tab) {}
  void run() override { tab_->refresh_if_active(); }

 private:
  GameGridTab* tab_;
};

GameGridTab::GameGridTab(BootContext ctx, std::shared_ptr<I18nService> i18n,
                         std::shared_ptr<TransferService> transfer,
                         std::shared_ptr<ZipInstallService> zip_install, Mode mode,
                         std::shared_ptr<GameGridFilterState> filters)
    : brls::Box(brls::Axis::COLUMN),
      ctx_(std::move(ctx)),
      i18n_(std::move(i18n)),
      transfer_(std::move(transfer)),
      zip_install_(std::move(zip_install)),
      mode_(mode),
      filters_(std::move(filters)) {
  const bool searching = mode_ == Mode::Search;
  if (mode_ == Mode::Library) preferred_game_id_ = std::exchange(filters_->reveal_game_id, {});
  const bool revealing = !preferred_game_id_.empty();
  if (revealing) {
    filters_->clear();
  } else {
    preferred_game_id_ = ConfigService::load_global(ctx_.sd_path()).library.last_selected_game_id;
  }
  if (!preferred_game_id_.empty() && (revealing || brls::Application::getActivitiesStack().empty())) {
    initial_focus_origin_ = brls::Application::getCurrentFocus();
  }

  setGrow(1.0f);
  setPadding(16);

  header_ = new brls::Header();
  addView(header_);

  auto* filter_row = new brls::Box(brls::Axis::ROW);
  brls::InputCell* search_cell = nullptr;
  if (searching) {
    search_cell = new brls::InputCell();
    search_cell->setWidth(0);
    search_cell->setGrow(2.0f);
    search_cell->init(i18n_->translate("library.search_keyword", "Title keyword"), filters_->title_query,
                      [this](std::string query) {
                        if (query == filters_->title_query) return;
                        filters_->title_query = std::move(query);
                        rebuild_rows();
                      }, "", "", 63);
    search_cell->addGestureRecognizer(new brls::TapGestureRecognizer(search_cell));
    filter_row->addView(search_cell);
  }

  brls::BooleanCell* favorites_cell = nullptr;
  if (mode_ == Mode::Library) {
    favorites_cell = new brls::BooleanCell();
    favorites_cell->setWidth(0);
    favorites_cell->setGrow(1.0f);
    favorites_cell->init(i18n_->translate("library.favorites_only", "Favorites Only"),
                         filters_->favorites_only, [this](bool value) {
                           filters_->favorites_only = value;
                           rebuild_rows();
                         });
    filter_row->addView(favorites_cell);
  }

  clear_cell_ = new brls::DetailCell();
  clear_cell_->setWidth(0);
  clear_cell_->setGrow(1.0f);
  clear_cell_->setText(i18n_->translate("library.clear_filters", "Clear Filters"));
  clear_cell_->registerClickAction([this, favorites_cell, search_cell](brls::View*) {
    if (filters_->is_filtered()) {
      filters_->clear();
      if (favorites_cell) favorites_cell->setOn(false, false);
      if (search_cell) search_cell->setValue({});
      rebuild_rows();
    }
    return true;
  });
  clear_cell_->addGestureRecognizer(new brls::TapGestureRecognizer(clear_cell_));
  filter_row->addView(clear_cell_);
  addView(filter_row);

  scroll_ = new brls::ScrollingFrame();
  scroll_->setScrollingBehavior(brls::ScrollingBehavior::CENTERED);
  scroll_->setGrow(1.0f);
  list_box_ = new brls::Box(brls::Axis::COLUMN);
  scroll_->setContentView(list_box_);
  addView(scroll_);

  registerAction(
      i18n_->translate("actions.rescan", "Rescan"),
      brls::BUTTON_X,
      [this](brls::View*) {
        reload(true);
        return true;
      });

  auto cycle_filter = [this](int delta) {
    const auto it = std::find(kFilterOrder.begin(), kFilterOrder.end(), filters_->engine);
    const int idx = it == kFilterOrder.end() ? 0 : static_cast<int>(it - kFilterOrder.begin());
    const int count = static_cast<int>(kFilterOrder.size());
    set_engine_filter(kFilterOrder[(idx + count + delta) % count]);
  };

  registerAction(
      i18n_->translate("actions.filter_engine", "Filter -"),
      brls::BUTTON_LT,
      [cycle_filter](brls::View*) {
        cycle_filter(-1);
        return true;
      });

  registerAction(
      i18n_->translate("actions.filter_engine", "Filter +"),
      brls::BUTTON_RT,
      [cycle_filter](brls::View*) {
        cycle_filter(1);
        return true;
      });

  reload(false);
  refresh_task_ = std::make_unique<RefreshTask>(this);
  refresh_task_->start();
}

GameGridTab::~GameGridTab() {
  refresh_task_->stop();
}

void GameGridTab::set_engine_filter(EngineKind filter_or_unknown_for_all) {
  if (filters_->engine == filter_or_unknown_for_all) return;
  filters_->engine = filter_or_unknown_for_all;
  rebuild_rows();
}

void GameGridTab::refresh_if_active() {
  const auto activities = brls::Application::getActivitiesStack();
  if (activities.empty() || activities.back() != getParentActivity()) return;

  // Borealis keeps the old focus pointer on its activity stack. Keep the game
  // rows alive until the settings activity or a dialog has finished closing.
  if (reload_pending_ || library_revision_ != zip_install_->status().library_revision) reload(false);

  if (auto* origin = std::exchange(initial_focus_origin_, nullptr);
      origin && origin == brls::Application::getCurrentFocus() &&
      list_box_->getDefaultFocusedIndex() < list_box_->getChildren().size()) {
    brls::Application::giveFocus(scroll_);
  }
}

void GameGridTab::reload(bool force_rescan) {
  reload_pending_ = false;
  library_revision_ = zip_install_->status().library_revision;
  LibraryService svc(ctx_.sd_path());
  entries_ = svc.load_or_refresh_entries(force_rescan);
  bool updated_covers = false;
  for (auto& entry : entries_) {
    if (entry.cover_cache_path.empty()) {
      auto cover = svc.ensure_cover_thumbnail(entry.game);
      if (!cover.empty()) {
        entry.cover_cache_path = nxrpg::paths::utf8(cover);
        updated_covers = true;
      }
    }
  }
  if (updated_covers) {
    (void)svc.save_entries(entries_);
  }
  rebuild_rows();
}

void GameGridTab::rebuild_rows() {
  auto* current_focus = brls::Application::getCurrentFocus();
  const bool replace_result_focus = current_focus &&
      (current_focus == scroll_ || current_focus->getParent() == list_box_);
  list_box_->clearViews();
  scroll_->setContentOffsetY(0, false);

  brls::View* focus_target = nullptr;
  int preferred_index = 0;
  int visible_count = 0;
  const bool search_empty = mode_ == Mode::Search && filters_->title_query.empty();
  for (const auto& entry : entries_) {
    if (search_empty || !filters_->matches(entry, mode_ == Mode::Recent)) continue;
    auto* cell = new brls::DetailCell();
    std::string engine_badge = "[" + std::string(to_string(entry.game.engine)) + "]";
    std::string subtitle = engine_badge + " -> " + std::string(to_string(entry.game.core));
    if (entry.game.needs_rtp) subtitle += " | RTP";
    if (entry.favorite) subtitle += " | ★";
    std::string pt = format_duration_short(entry.play_time_seconds);
    if (!pt.empty()) subtitle += " | " + pt;

    cell->setText(entry.title());
    cell->setDetailText(subtitle);

    DetectedGame game_copy = entry.game;
    LibraryEntry entry_copy = entry;
    cell->registerClickAction([this, game_copy](brls::View*) {
      launch_game_with_precheck(game_copy);
      return true;
    });
    cell->registerAction(
        i18n_->translate("actions.per_game_settings", "Game Settings"),
        brls::BUTTON_Y,
        [this, entry_copy](brls::View*) {
          auto* act = new GameDetailActivity(
              entry_copy,
              ctx_,
              i18n_,
              [this](const DetectedGame& g) { launch_game_with_precheck(g); },
              [this]() { reload_pending_ = true; });
          brls::Application::pushActivity(act);
          return true;
        });

    cell->getFocusEvent()->subscribe([this, id = entry.game.id](brls::View*) { preferred_game_id_ = id; });
    list_box_->addView(cell);
    if (entry.game.id == preferred_game_id_) {
      focus_target = cell;
      preferred_index = visible_count;
    }
    ++visible_count;
  }

  const std::string filter_label = filters_->engine == EngineKind::Unknown
      ? "ALL" : std::string(to_string(filters_->engine));
  std::string title;
  switch (mode_) {
    case Mode::Search: title = i18n_->translate("library.search_title", "Search by Title"); break;
    case Mode::Recent: title = i18n_->translate("tabs.recent", "Recent"); break;
    case Mode::Library: title = i18n_->translate("tabs.library", "All Games"); break;
  }
  if (!search_empty) title += " (" + std::to_string(visible_count) + ")";
  header_->setTitle(title);
  header_->setSubtitle(i18n_->translate("actions.filter_engine", "Filter") + ": " + filter_label + "  [ZL/ZR]");

  if (visible_count == 0) {
    auto* empty = new brls::Label();
    empty->setSingleLine(false);
    if (search_empty) {
      empty->setText(i18n_->translate("library.search_prompt", "Enter part of a game title to search."));
    } else if (filters_->is_filtered() || (!entries_.empty() && mode_ == Mode::Recent)) {
      empty->setText(i18n_->translate("library.no_matches", "No games match the current filters."));
    } else {
      empty->setText(i18n_->translate("library.no_games", "No RPG Maker games found."));
    }
    list_box_->addView(empty);
  }

  // An out-of-range index lets the list fall back to the first focusable row.
  list_box_->setDefaultFocusedIndex(focus_target ? preferred_index : static_cast<int>(list_box_->getChildren().size()));
  setDefaultFocusedIndex(mode_ == Mode::Search || visible_count == 0 ? 1 : 2);
  if (replace_result_focus) {
    brls::Application::giveFocus(visible_count ? static_cast<brls::View*>(scroll_) : clear_cell_);
  }
}

void GameGridTab::launch_game_with_precheck(const DetectedGame& game) {
  if (zip_install_->status().result == ZipInstallService::Result::Installing) {
    brls::Application::notify(i18n_->translate("zip.busy", "Archive installation is in progress."));
    return;
  }
  const auto check = CoreDispatcher::precheck(game, ctx_.memory_mode, ctx_.sd_path());
  if (check.status == LaunchPrecheckStatus::ErrorFullMemoryRequired) {
    auto* dialog = new brls::Dialog(i18n_->translate("precheck.full_memory_required",
        "This game needs full memory. Return to HOME, hold R while starting an installed game, "
        "and keep holding R until Homebrew Menu appears. Open nx.rpg there and try again."));
    dialog->addButton(i18n_->translate("actions.back", "Back"), [] {});
    dialog->open();
    return;
  }

  // Don't ask to interrupt a transfer for a game that cannot launch.
  const bool launchable = check.status == LaunchPrecheckStatus::Ready ||
                          check.status == LaunchPrecheckStatus::WarnMissingSharedRtp;
  if (launchable && transfer_ && transfer_->any_active()) {
    auto* dialog = new brls::Dialog(i18n_->translate("transfer.stop_before_launch",
        "File Transfer is running. Stop USB MTP / LAN FTP before launching a game."));
    dialog->addButton(i18n_->translate("transfer.stop_and_launch", "Stop Transfer & Launch"),
                      [this, game]() {
                        if (transfer_) transfer_->stop_all();
                        launch_game_with_precheck(game);
                      });
    dialog->addButton(i18n_->translate("actions.cancel", "Cancel"), [] {});
    dialog->open();
    return;
  }

  auto execute_launch = [this, game]() {
    if (CoreDispatcher::dispatch(game, ctx_.sd_path(), true)) {
      brls::Application::quit();
    } else {
      // Dispatch failed (launch manifest write or envSetNextLoad) — surface the
      // error instead of the misleading "dispatched" toast; user can retry.
      NXLOG_ERROR("grid", "dispatch failed for game=%s", game.id.c_str());
      brls::Application::notify(
          i18n_->translate("precheck.dispatch_failed", "Launch failed. Check switch/nx.rpg/logs/launcher.log on the SD card."));
    }
  };

  if (launchable && check.report.status == Compatibility::Blocked && !check.report.findings.empty()) {
    auto* dialog = new brls::Dialog(i18n_->translate("report.blocked", "Startup blocker") +
                                    "\n" + check.report.findings.front().evidence);
    dialog->addButton(i18n_->translate("actions.continue_anyway", "Launch Anyway"), execute_launch);
    dialog->addButton(i18n_->translate("actions.cancel", "Cancel"), [] {});
    dialog->open();
    return;
  }
  switch (check.status) {
    case LaunchPrecheckStatus::Ready:
    case LaunchPrecheckStatus::WarnMissingSharedRtp:
      execute_launch();
      break;
    case LaunchPrecheckStatus::ErrorCoreNroMissing:
    case LaunchPrecheckStatus::ErrorGamePathMissing:
    case LaunchPrecheckStatus::ErrorManifestWriteFailed:
    default:
      brls::Application::notify(check.detail_message);
      break;
  }
}

#else

void GameGridTab::set_engine_filter(EngineKind) {}

#endif  // NXRPG_HAS_BOREALIS

}  // namespace nxrpg::launcher::views

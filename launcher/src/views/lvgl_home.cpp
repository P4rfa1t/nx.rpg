#include "lvgl_home_screen.hpp"

#include <algorithm>
#include <cstdlib>
#include <limits>

#include "launcher/services/core_dispatcher.hpp"
#include "launcher/views/game_grid_tab.hpp"

namespace nxrpg::launcher::views {
namespace {

constexpr auto kFocused = static_cast<lv_style_selector_t>(LV_STATE_USER_1);
constexpr auto kSelected = static_cast<lv_style_selector_t>(LV_STATE_USER_2);
constexpr std::array kTabs = {HomePage::Library, HomePage::Search, HomePage::Import, HomePage::Settings};
constexpr std::array kEngines = {
    EngineKind::Unknown, EngineKind::Rm2k, EngineKind::Rm2k3, EngineKind::Rmxp,
    EngineKind::Rmvx, EngineKind::Rmvxa, EngineKind::Rmmv, EngineKind::Rmmz,
};
constexpr std::array kEngineLabels = {"", "2000", "2003", "XP", "VX", "VX Ace", "MV", "MZ"};

std::size_t engine_index(EngineKind engine) {
  const auto it = std::ranges::find(kEngines, engine);
  return it == kEngines.end() ? 0 : static_cast<std::size_t>(it - kEngines.begin());
}

}  // namespace

LvglHome::Screen::Screen(lv_obj_t* screen, Fonts fonts, const BootContext& ctx, I18nService& i18n,
                         const std::filesystem::path& locale_dir, TransferService& transfer,
                         ZipInstallService& installer, HomeState& state)
    : fonts_(fonts), ctx_(ctx), i18n_(i18n), locale_dir_(locale_dir), transfer_(transfer),
      installer_(installer), state_(state), library_(ctx.sd_path()),
      root_(block(screen, {0, 0, kHomeWidth, kHomeHeight}, kPaper)),
      install_status_(installer_.status()), transfer_status_(transfer_.status()),
      global_(ConfigService::load_global(ctx.sd_path())) {
  scan_archives();
  refresh_library();
  if (!state_.message.empty()) notice(std::exchange(state_.message, {}));
}

LvglHome::Screen::~Screen() { cancel_probe_.store(true); lv_obj_delete(root_); }

std::optional<HomeRequest> LvglHome::Screen::update() {
  if (storage_check_.valid()) {
    tapped_.reset();
    if (storage_check_.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return std::nullopt;
    dismiss_overlay();
    try { storage_report_ = storage_check_.get(); } catch (...) { notice(tr("zip.io_error")); return std::nullopt; }
    show_dialog({tr("diagnostics.sd_check"), tr(storage_report_->passed() ? "diagnostics.sd_ok" : "diagnostics.sd_failed"), {}, {}});
    return std::nullopt;
  }
  if (deletion_.valid()) {
    if (deletion_.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return std::nullopt;
    const bool removed = deletion_.get();
    if (removed) {
      installer_.forget_removed_game(detail_id_);
      install_status_ = installer_.status();
      if (state_.selected_id == detail_id_) state_.selected_id.clear();
      if (state_.search_selected_id == detail_id_) state_.search_selected_id.clear();
    }
    refresh_library(true);
    notice(tr(removed ? "home.deleted" : "home.delete_failed"));
    return std::nullopt;
  }
  if (auto tap = std::exchange(tapped_, std::nullopt); tap && !request_) {
    focus(*tap);
    // Touch selects the game. Launch and details are explicit touch targets.
    if (tap->kind != Kind::Game) activate(*tap);
  }
  if (probe_.valid() && probe_.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
    try { proposal_ = probe_.get(); } catch (...) { proposal_ = {}; }
    if (!cancel_probe_.load() && naming_archive_) {
      dismiss_overlay();
      if (proposal_.folder.empty()) notice(tr("zip.io_error"));
      else confirm_install(*naming_archive_);
    }
  }
  if (!request_ && !dialog_ && !choices_) poll_services();
  return std::exchange(request_, std::nullopt);
}

void LvglHome::Screen::set_query(std::string query) {
  state_.search_query = std::move(query);
  rebuild_matches();
  render();
}

const char* LvglHome::Screen::engine_label(EngineKind engine) {
  return kEngineLabels[engine_index(engine)];
}

lv_obj_t* LvglHome::Screen::block(lv_obj_t* parent, Rect bounds, lv_color_t color, lv_opa_t opacity) {
  auto* obj = lv_obj_create(parent);
  lv_obj_remove_style_all(obj);
  lv_obj_set_pos(obj, bounds.x, bounds.y);
  lv_obj_set_size(obj, bounds.w, bounds.h);
  lv_obj_set_style_bg_opa(obj, opacity, LV_PART_MAIN);
  lv_obj_set_style_bg_color(obj, color, LV_PART_MAIN);
  lv_obj_set_scrollable(obj, false);
  lv_obj_set_clickable(obj, false);
  return obj;
}

lv_obj_t* LvglHome::Screen::label(lv_obj_t* parent, std::string_view value, const lv_font_t* font, lv_color_t color) {
  auto* obj = lv_label_create(parent);
  lv_label_set_text(obj, std::string(value).c_str());
  lv_obj_set_style_text_font(obj, font, LV_PART_MAIN);
  lv_obj_set_style_text_color(obj, color, LV_PART_MAIN);
  return obj;
}

void LvglHome::Screen::ellipsize(lv_obj_t* label, int height) {
  lv_obj_set_height(label, height);
  lv_label_set_long_mode(label, LV_LABEL_LONG_MODE_DOTS);
}

lv_obj_t* LvglHome::Screen::text(std::string_view value, int x, int y, int width,
                                const lv_font_t* font, lv_color_t color) {
  auto* obj = label(root_, value, font, color);
  lv_obj_set_pos(obj, x, y);
  lv_obj_set_width(obj, width);
  return obj;
}

lv_obj_t* LvglHome::Screen::button(Rect bounds, std::string_view value, Target target,
                                   bool selected, bool primary, bool left, int reserve_right) {
  auto* obj = block(root_, bounds, primary ? kAccent : kPanel);
  lv_obj_set_clickable(obj, true);
  lv_obj_set_style_radius(obj, 6, LV_PART_MAIN);
  lv_obj_set_style_outline_width(obj, 3, kFocused);
  lv_obj_set_style_outline_color(obj, kAccent, kFocused);
  lv_obj_set_style_outline_pad(obj, 1, kFocused);
  lv_obj_set_style_bg_color(obj, primary ? kAccent : lv_color_hex(0xe5f2ef), kFocused);
  if (!primary) lv_obj_set_style_bg_color(obj, kSelectedFill, kSelected);
  if (target.kind == Kind::Game || target.kind == Kind::Collection || target.kind == Kind::Section ||
      target.kind == Kind::Refresh || target.kind == Kind::Back || target.kind == Kind::Details ||
      (target.kind == Kind::Favorite && state_.page != HomePage::GameDetails)) {
    lv_obj_set_style_bg_opa(obj, LV_OPA_TRANSP, 0);
    lv_obj_set_style_bg_opa(obj, LV_OPA_COVER, kFocused);
    lv_obj_set_style_bg_opa(obj, LV_OPA_COVER, kSelected);
  }
  if (target.kind == Kind::Archive) {
    lv_obj_set_style_bg_color(obj, kPaper, 0);
    lv_obj_set_style_radius(obj, 3, 0);
    block(obj, {0, bounds.h - 1, bounds.w, 1}, kLine);
  }
  if (target.kind == Kind::Game) {
    lv_obj_set_style_border_side(obj, LV_BORDER_SIDE_LEFT, kSelected);
    lv_obj_set_style_border_width(obj, 4, kSelected);
    lv_obj_set_style_border_color(obj, kAccent, kSelected);
    lv_obj_set_style_border_post(obj, true, kSelected);
  }
  if (selected) lv_obj_add_state(obj, LV_STATE_USER_2);
  auto* title = label(obj, value, fonts_.body, primary ? kPaper : (selected && target.kind != Kind::Game ? kAccent : kText));
  lv_obj_set_width(title, bounds.w - 36 - reserve_right);
  ellipsize(title, fonts_.body->line_height);
  lv_obj_set_style_text_align(title, left ? LV_TEXT_ALIGN_LEFT : LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
  lv_obj_align(title, left ? LV_ALIGN_LEFT_MID : LV_ALIGN_CENTER, left ? 18 : 0, 0);
  lv_obj_add_event_cb(obj, on_click, LV_EVENT_CLICKED, this);
  buttons_.push_back({obj, bounds, target});
  return obj;
}

void LvglHome::Screen::on_click(lv_event_t* event) {
  auto* self = static_cast<Screen*>(lv_event_get_user_data(event));
  auto* obj = static_cast<lv_obj_t*>(lv_event_get_current_target(event));
  const auto it = std::ranges::find(self->buttons_, obj, &Button::obj);
  if (it != self->buttons_.end()) self->tapped_ = it->target;
}

std::optional<LvglHome::Screen::Target> LvglHome::Screen::current_focus() const {
  return focused_ ? std::optional{buttons_[*focused_].target} : std::nullopt;
}

void LvglHome::Screen::focus(Target target) {
  const auto it = std::ranges::find(buttons_, target, &Button::target);
  if (it == buttons_.end() || (focused_ && buttons_[*focused_].obj == it->obj)) return;
  if (focused_) lv_obj_remove_state(buttons_[*focused_].obj, LV_STATE_USER_1);
  focused_ = static_cast<std::size_t>(it - buttons_.begin());
  lv_obj_add_state(it->obj, LV_STATE_USER_1);
  if (target.kind == Kind::Game) {
    const auto last = std::ranges::find(buttons_, Target{Kind::Game, selection_}, &Button::target);
    if (last != buttons_.end() && last != it) lv_obj_remove_state(last->obj, LV_STATE_USER_2);
    selection_ = target.index;
    selected_id() = entry(selection_).game.id;
    lv_obj_add_state(it->obj, LV_STATE_USER_2);
    if (favorite_label_) lv_label_set_text(favorite_label_, quick_favorite_text().c_str());
  } else if (target.kind == Kind::Archive) {
    archive_selection_ = target.index;
  }
}

void LvglHome::Screen::move(int dx, int dy) {
  if (!focused_) return;
  const auto& from = buttons_[*focused_];
  if (dy > 0 && !settings_page() && !dialog_ && !choices_ && !matches_.empty() &&
      (from.target.kind == Kind::Collection || from.target.kind == Kind::Query ||
       (from.target.kind != Kind::Game && from.bounds.y >= 88 && from.bounds.y < kRowTop))) {
    focus({Kind::Game, selection_});
    return;
  }
  if (dy != 0 && (from.target.kind == Kind::Game || from.target.kind == Kind::Archive)) {
    const bool game = from.target.kind == Kind::Game;
    const auto next = static_cast<std::ptrdiff_t>(from.target.index) + dy;
    if (next >= 0 && static_cast<std::size_t>(next) < (game ? matches_.size() : archives_.size())) {
      activate({game ? Kind::Page : Kind::ArchivePage, static_cast<std::size_t>(next)});
      return;
    }
  }
  const auto& origin = from.bounds;
  const Button* best = nullptr;
  int best_score = std::numeric_limits<int>::max();
  for (const auto& candidate : buttons_) {
    const auto& rect = candidate.bounds;
    const int x = rect.x + rect.w / 2 - origin.x - origin.w / 2;
    const int y = rect.y + rect.h / 2 - origin.y - origin.h / 2;
    const int along = x * dx + y * dy;
    if (along <= 0) continue;
    const bool aligned = dx == 0
        ? rect.x < origin.x + origin.w && origin.x < rect.x + rect.w
        : rect.y < origin.y + origin.h && origin.y < rect.y + rect.h;
    const int across = std::abs(dx == 0 ? x : y);
    const int score = along + 3 * across + (aligned ? 0 : kHomeWidth);
    if (score < best_score) {
      best_score = score;
      best = &candidate;
    }
  }
  if (best) focus(best->target);
}

void LvglHome::Screen::press(HomeKey key) {
  if (request_ || deletion_.valid() || storage_check_.valid()) return;
  switch (key) {
    case HomeKey::Up: move(0, -1); return;
    case HomeKey::Down: move(0, 1); return;
    case HomeKey::Left: move(-1, 0); return;
    case HomeKey::Right: move(1, 0); return;
    case HomeKey::Confirm:
      if (auto target = current_focus()) activate(*target);
      return;
    case HomeKey::Back: go_back(); return;
    default: break;
  }
  if (dialog_ || choices_) return;
  switch (key) {
    case HomeKey::Refresh:
      if (state_.page == HomePage::GameDetails && section_ == Section::Report) activate({Kind::Recheck});
      else if (chord_) save_chord(false);
      else if (state_.page == HomePage::Search) activate({Kind::Query});
      else if (!settings_page()) activate({Kind::Refresh});
      break;
    case HomeKey::GameSettings:
      if (chord_ && state_.page == HomePage::GameDetails) save_chord(true);
      else open_details();
      break;
    case HomeKey::Settings: open_page(HomePage::Settings); break;
    case HomeKey::Favorite:
      if (!matches_.empty()) toggle_favorite();
      break;
    case HomeKey::PreviousTab: change_tab(-1); break;
    case HomeKey::NextTab: change_tab(1); break;
    case HomeKey::PreviousEngine: cycle_engine(-1); break;
    case HomeKey::NextEngine: cycle_engine(1); break;
    default: break;
  }
}

void LvglHome::Screen::activate(Target target) {
  switch (target.kind) {
    case Kind::Library: open_page(HomePage::Library); break;
    case Kind::Search: open_page(HomePage::Search); break;
    case Kind::Import: open_page(HomePage::Import); break;
    case Kind::Settings: open_page(HomePage::Settings); break;
    case Kind::Back: go_back(); break;
    case Kind::Transfer: toggle_transfer(static_cast<TransferService::Mode>(target.index)); break;
    case Kind::TransferHelp: show_dialog({tr("tabs.transfer"), tr("transfer.intro"), {}, {}}); break;
    case Kind::Archives: open_page(HomePage::Archives); break;
    case Kind::Archive: select_archive(archives_[target.index]); break;
    case Kind::CancelInstall: installer_.cancel(); break;
    case Kind::OpenInstalled:
      if (install_status_.installed) show_installed(install_status_.installed->id);
      break;
    case Kind::Collection:
      state_.collection = static_cast<HomeCollection>(target.index);
      rebuild_matches();
      render(target);
      break;
    case Kind::Engine: choose_engine(); break;
    case Kind::ClearFilters: clear_filters(); break;
    case Kind::Refresh: {
      const bool empty_archive_page = state_.page == HomePage::Archives && archives_.empty();
      scan_archives();
      refresh_library(true, empty_archive_page ? std::nullopt : current_focus());
      break;
    }
    case Kind::DeleteGame: confirm_delete_game(); break;
    case Kind::Rename:
      if (const auto* entry = detail_entry()) request_ = {HomeAction::Rename, std::nullopt, entry->title()};
      break;
    case Kind::StorageCheck:
      if (installer_.status().result == ZipResult::Installing || transfer_.any_active() || probe_.valid()) {
        notice(tr("diagnostics.sd_busy"));
        break;
      }
      try {
        storage_check_ = std::async(std::launch::async, [service = &installer_] { return service->check_storage(); });
        notice(tr("diagnostics.sd_running"));
      } catch (const std::system_error&) { notice(tr("zip.io_error")); }
      break;
    case Kind::InstallName:
      request_ = {HomeAction::InstallFolder, std::nullopt, proposal_.folder};
      break;
    case Kind::RestoreTitle: set_display_title({}); break;
    case Kind::Query: request_ = {HomeAction::Keyboard}; break;
    case Kind::Game: launch(entry(target.index).game); break;
    case Kind::Play:
      if (const auto* detail = detail_entry()) launch(detail->game);
      else if (!matches_.empty()) launch(entry(selection_).game);
      break;
    case Kind::Details: open_details(); break;
    case Kind::Favorite: toggle_favorite(); break;
    case Kind::Page:
    case Kind::ArchivePage: {
      const bool game = target.kind == Kind::Page;
      auto& selected = game ? selection_ : archive_selection_;
      const auto row = game ? Kind::Game : Kind::Archive;
      if (selected / kRowsPerPage == target.index / kRowsPerPage) focus({row, target.index});
      else {
        selected = target.index;
        render(Target{row, selected});
      }
      break;
    }
    case Kind::Recheck:
      if (transfer_.any_active() || installer_.status().result == ZipResult::Installing) return notice(tr("report.busy"));
      load_report(true);
      render(target);
      break;
    case Kind::ReportFilter:
      report_all_ = !report_all_;
      report_page_ = 0;
      render(target);
      break;
    case Kind::ReportPage:
      report_page_ = target.index;
      render(Target{Kind::Section, static_cast<std::size_t>(Section::Report)});
      break;
    case Kind::Section:
      if (target.index == static_cast<std::size_t>(Section::Report)) {
        if (transfer_.any_active() || installer_.status().result == ZipResult::Installing) return notice(tr("report.busy"));
        report_all_ = false;
        load_report();
      }
      section_ = static_cast<Section>(target.index);
      render(section_ == Section::Diagnostics || section_ == Section::Report ? std::optional{target} : std::nullopt);
      break;
    case Kind::Setting: {
      auto action = setting_actions_[target.index];
      action();
      break;
    }
    case Kind::ChordButton: toggle_chord_button(target.index); break;
    case Kind::SaveChord: save_chord(false); break;
    case Kind::InheritChord: save_chord(true); break;
    case Kind::Cancel: dismiss_overlay(); break;
    case Kind::Accept: {
      auto accept = std::move(dialog_->accept);
      dismiss_overlay();
      accept();
      break;
    }
    case Kind::Choice: {
      auto choose = std::move(choices_->choose);
      dismiss_overlay();
      choose(target.index);
      break;
    }
  }
}

void LvglHome::Screen::go_back() {
  if (dialog_ || choices_) dismiss_overlay();
  else if (chord_) {
    chord_.reset();
    render(std::exchange(chord_return_, std::nullopt));
  } else if (state_.page == HomePage::GameDetails && section_ == Section::Report) {
    section_ = Section::Overview;
    render(Target{Kind::Section, static_cast<std::size_t>(Section::Report)});
  } else if (state_.page == HomePage::GameDetails) open_page(detail_return_);
  else if (state_.page == HomePage::Archives) open_page(archive_return_);
  else if (state_.page == HomePage::Settings) open_page(settings_return_);
  else if (state_.page != HomePage::Library) open_page(HomePage::Library);
  else show_dialog({tr("home.quit_prompt"), {}, tr("home.quit"), [this] { request_ = {HomeAction::Quit}; }});
}

HomePage LvglHome::Screen::current_tab() const {
  if (state_.page == HomePage::GameDetails) return detail_return_;
  if (state_.page == HomePage::Archives) return HomePage::Import;
  return state_.page;
}

void LvglHome::Screen::change_tab(int delta) {
  const int count = static_cast<int>(kTabs.size());
  const auto current = static_cast<int>(std::ranges::find(kTabs, current_tab()) - kTabs.begin());
  open_page(kTabs[(current + delta + count) % count]);
}

void LvglHome::Screen::open_page(HomePage page) {
  if (page == HomePage::Settings && state_.page != page) {
    settings_return_ = current_tab();
    section_ = Section::Display;
    global_ = ConfigService::load_global(ctx_.sd_path());
  } else if (page == HomePage::Archives && state_.page != page) {
    archive_return_ = state_.page;
  }
  chord_.reset();
  chord_return_.reset();
  state_.page = page;
  if (page == HomePage::Library || page == HomePage::Import || page == HomePage::Archives) scan_archives();
  rebuild_matches();
  render();
}

void LvglHome::Screen::refresh_library(bool force, std::optional<Target> preferred) {
  entries_ = library_.load_or_refresh_entries(force);
  upload_pending_ = false;
  if (state_.page == HomePage::GameDetails && !detail_entry()) {
    open_page(detail_return_);
    return;
  }
  rebuild_matches();
  if (preferred && preferred->kind == Kind::Game) preferred->index = selection_;
  if (preferred && preferred->kind == Kind::Archive) preferred->index = archive_selection_;
  render(preferred);
}

std::string& LvglHome::Screen::selected_id() {
  return state_.page == HomePage::Search ? state_.search_selected_id : state_.selected_id;
}

EngineKind& LvglHome::Screen::engine_filter() {
  return state_.page == HomePage::Search ? state_.search_engine : state_.engine;
}

void LvglHome::Screen::rebuild_matches() {
  matches_.clear();
  selection_ = 0;
  const bool searching = state_.page == HomePage::Search;
  if (state_.page != HomePage::Library && (!searching || state_.search_query.empty())) return;
  GameGridFilterState filter;
  filter.engine = engine_filter();
  if (searching) filter.title_query = state_.search_query;
  else filter.favorites_only = state_.collection == HomeCollection::Favorites;
  const bool recent = !searching && state_.collection == HomeCollection::Recent;
  const auto& id = selected_id();
  for (std::size_t i = 0; i < entries_.size(); ++i) {
    if (!filter.matches(entries_[i], recent) || (recent && !entries_[i].last_played_at)) continue;
    if (entries_[i].game.id == id) selection_ = matches_.size();
    matches_.push_back(i);
  }
}

void LvglHome::Screen::cycle_engine(int delta) {
  if ((state_.page != HomePage::Library && state_.page != HomePage::Search) || entries_.empty()) return;
  const auto count = static_cast<int>(kEngines.size());
  const auto position = static_cast<int>(engine_index(engine_filter()));
  engine_filter() = kEngines[(position + delta + count) % count];
  auto preferred = current_focus();
  rebuild_matches();
  if (preferred && preferred->kind == Kind::Game) {
    preferred = matches_.empty() ? Target{Kind::Engine} : Target{Kind::Game, selection_};
  }
  render(preferred);
}

void LvglHome::Screen::choose_engine() {
  std::vector<std::string> labels(kEngineLabels.begin(), kEngineLabels.end());
  labels[0] = tr("home.all_engines");
  show_choices({tr("actions.filter_engine"), std::move(labels), engine_index(engine_filter()),
                [this](std::size_t index) {
                  engine_filter() = kEngines[index];
                  rebuild_matches();
                  render(Target{Kind::Engine});
                }});
}

void LvglHome::Screen::clear_filters() {
  state_.search_engine = EngineKind::Unknown;
  state_.search_query.clear();
  rebuild_matches();
  render();
}

void LvglHome::Screen::render(std::optional<Target> preferred) {
  tapped_.reset();
  focused_.reset();
  buttons_.clear();
  setting_actions_.clear();
  progress_ = progress_text_ = progress_file_ = favorite_label_ = nullptr;
  mtp_labels_ = ftp_labels_ = {};
  lv_obj_clean(root_);
  draw_header();
  switch (state_.page) {
    case HomePage::Library:
    case HomePage::Search: draw_library(); break;
    case HomePage::Import: draw_import(); break;
    case HomePage::Archives: draw_archives(); break;
    case HomePage::Settings:
    case HomePage::GameDetails: draw_settings(); break;
  }
  draw_footer();

  if (dialog_) {
    draw_dialog();
    focus({Kind::Cancel});
    return;
  }
  if (choices_) {
    draw_choices();
    focus({Kind::Choice, choices_->selected});
    return;
  }
  if (preferred) focus(*preferred);
  if (focused_) return;
  switch (state_.page) {
    case HomePage::Library:
      if (!matches_.empty()) focus({Kind::Game, selection_});
      else if (pending_count() && entries_.empty()) focus({Kind::Archives});
      else if (entries_.empty()) focus({Kind::Import, 1});
      else if (state_.engine != EngineKind::Unknown) focus({Kind::Engine});
      else focus({Kind::Collection, static_cast<std::size_t>(state_.collection)});
      break;
    case HomePage::Search:
      if (matches_.empty()) focus({Kind::Query});
      else focus({Kind::Game, selection_});
      break;
    case HomePage::Import:
      if (!archives_.empty() || install_status_.result != ZipResult::Idle) focus({Kind::Archives});
      else focus({Kind::Transfer, static_cast<std::size_t>(TransferService::Mode::Mtp)});
      break;
    case HomePage::Archives:
      if (install_status_.result == ZipResult::Installing) focus({Kind::CancelInstall});
      else if (install_status_.installed) focus({Kind::OpenInstalled});
      else if (!archives_.empty()) focus({Kind::Archive, archive_selection_});
      else if (install_status_.result == ZipResult::Idle) focus({Kind::Refresh});
      else focus({Kind::Back});
      break;
    case HomePage::GameDetails:
      if (section_ == Section::Overview) focus({Kind::Play});
      if (section_ == Section::Report) {
        focus({Kind::ReportPage, report_page_ + 1});
        if (!focused_ && report_page_) focus({Kind::ReportPage, report_page_ - 1});
        if (!focused_) focus({Kind::Section, static_cast<std::size_t>(Section::Overview)});
      }
      [[fallthrough]];
    case HomePage::Settings:
      if (chord_) focus({Kind::SaveChord});
      else if (!focused_) focus({Kind::Setting});
      break;
  }
  // Informational sections may contain no setting rows.
  if (!focused_) focus({Kind::Back});
}

void LvglHome::Screen::draw_header() {
  // Keep shoulder hints outside the tab targets.
  for (int i = -3; i <= 3; ++i) {
    const int r = 3 - std::abs(i);
    block(root_, {kMargin + 15 - r * 5, 39 + i * 5, 5 + r * 10, 5}, i < 0 ? kAccent : kText);
  }
  text(tr("app.title"), kMargin + 51, 17, 168, fonts_.heading);
  if (state_.page == HomePage::Library && !entries_.empty()) {
    constexpr std::array names = {"tabs.library", "tabs.recent", "home.favorites"};
    for (std::size_t i = 0; i < names.size(); ++i) {
      const int x = 208 + static_cast<int>(i) * 158;
      const bool active = i == static_cast<std::size_t>(state_.collection);
      button({x, 15, 150, 52}, tr(names[i]), {Kind::Collection, i}, active);
      if (active) block(root_, {x + 48, 81, 54, 4}, kAccent);
    }
    block(root_, {711, 24, 1, 34}, kLine);
    button({744, 15, 140, 52}, tr("home.search"), {Kind::Search});
    button({896, 15, 186, 52}, tr("home.import"), {Kind::Import});
    button({1094, 15, 142, 52}, tr("home.settings"), {Kind::Settings});
    block(root_, {kMargin, 85, kContentWidth, 1}, kLine);
    return;
  }
  constexpr std::array targets = {Kind::Library, Kind::Search, Kind::Import, Kind::Settings};
  constexpr std::array names = {"home.library", "home.search", "home.import", "home.settings"};
  for (int x : {455, 1194}) {
    auto* key = block(root_, {x, 25, 42, 30}, kLine);
    lv_obj_set_style_radius(key, 7, 0);
    lv_obj_center(label(key, x == 455 ? "L" : "R", fonts_.small, kText));
  }
  for (std::size_t i = 0; i < targets.size(); ++i) {
    const int x = 501 + static_cast<int>(i) * 172;
    const bool active = current_tab() == kTabs[i];
    auto* tab = button({x, 15, 172, 52}, tr(names[i]), {targets[i]}, active);
    lv_obj_set_style_bg_opa(tab, LV_OPA_TRANSP, 0);
    lv_obj_set_style_bg_opa(tab, LV_OPA_COVER, kFocused);
    if (active) block(root_, {x + 62, 81, 48, 4}, kAccent);
  }
  block(root_, {kMargin, 85, kContentWidth, 1}, kLine);
}

void LvglHome::Screen::draw_footer() {
  if (state_.page == HomePage::GameDetails) {
    if (section_ == Section::Report) return;
    button({211, 655, 330, 52}, tr("report.title"), {Kind::Section, static_cast<std::size_t>(Section::Report)});
  }
  const bool in_library = state_.page == HomePage::Library;
  if (state_.page != HomePage::Archives) block(root_, {kMargin, 646, kContentWidth, 1}, kLine);
  button({kMargin, state_.page == HomePage::Archives ? 663 : 655, in_library ? 115 : 152, 52},
         "B  " + tr(in_library ? "home.quit" : "actions.back"), {Kind::Back});
  if (in_library) button({166, 655, 146, 52}, "X  " + tr("home.rescan_short"), {Kind::Refresh});
  if (!matches_.empty()) {
    auto* favorite = button({563, 655, 196, 52}, quick_favorite_text(), {Kind::Favorite});
    favorite_label_ = lv_obj_get_child(favorite, 0);
    button({770, 655, 211, 52}, "Y  " + tr("home.details"), {Kind::Details});
    button({992, 655, 244, 52}, "A  " + tr("actions.launch"), {Kind::Play}, false, true);
  }
}

std::string LvglHome::Screen::quick_favorite_text() const {
  return "-  " + tr(entry(selection_).favorite ? "home.quick_unfavorite" : "home.quick_favorite");
}

void LvglHome::Screen::draw_library() {
  constexpr int toolbar_y = 111;
  constexpr int toolbar_height = 49;
  const bool searching = state_.page == HomePage::Search;
  const bool has_zip = !searching && pending_count() != 0;
  if (has_zip) {
    const Rect bounds = entries_.empty() ? Rect{450, 395, 380, 56} : Rect{918, toolbar_y, 318, toolbar_height};
    button(bounds, archive_count(), {Kind::Archives}, false, entries_.empty());
  }
  if (!searching && entries_.empty()) {
    auto* title = text(tr("home.empty"), kMargin, 240, kContentWidth, fonts_.heading);
    auto* hint = text(tr("home.empty_hint"), kMargin, 305, kContentWidth, fonts_.body, kMuted);
    lv_obj_set_style_text_align(title, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_align(hint, LV_TEXT_ALIGN_CENTER, 0);
    if (!has_zip) button({495, 395, 290, 56}, tr("home.import"), {Kind::Import, 1}, false, true);
    return;
  }

  if (searching && state_.search_query.empty() && engine_filter() == EngineKind::Unknown) {
    auto* prompt = text(tr("library.search_prompt"), kMargin, 223, kContentWidth, fonts_.heading);
    lv_obj_set_style_text_align(prompt, LV_TEXT_ALIGN_CENTER, 0);
    button({222, 317, 578, 71}, tr("home.enter_query"), {Kind::Query}, false, false, true);
    if (!entries_.empty()) button({820, 317, 238, 71}, tr("home.all_engines"), {Kind::Engine});
    text("X", 743, 337, 42, fonts_.body, kAccent);
    return;
  }
  if (searching) {
    const auto& query = state_.search_query;
    auto* field = button({kMargin, toolbar_y, 616, toolbar_height}, query.empty() ? tr("home.enter_query") : query,
                         {Kind::Query}, false, query.empty(), true, 36);
    lv_obj_align(label(field, "X", fonts_.small, query.empty() ? kPaper : kMuted), LV_ALIGN_RIGHT_MID, -16, 0);
    if (engine_filter() != EngineKind::Unknown || !query.empty()) {
      button({930, toolbar_y, 306, toolbar_height}, tr("library.clear_filters"), {Kind::ClearFilters});
    }
  }
  if (!entries_.empty()) {
    const auto engine = engine_filter();
    const auto name = engine == EngineKind::Unknown ? tr("home.all_engines") : engine_label(engine);
    const Rect bounds = searching ? Rect{674, toolbar_y, 228, toolbar_height} : Rect{320, 655, 228, 52};
    auto* filter = button(bounds, name,
                          {Kind::Engine}, engine != EngineKind::Unknown, false, true, 57);
    lv_obj_align(label(filter, "ZL/ZR", fonts_.small, kMuted), LV_ALIGN_RIGHT_MID, -12, 0);
  }
  if (matches_.empty()) {
    const char* message = "library.no_matches";
    if (searching && state_.search_query.empty()) message = "library.search_prompt";
    else if (!searching && state_.engine == EngineKind::Unknown) {
      if (state_.collection == HomeCollection::Recent) message = "home.no_recent";
      else if (state_.collection == HomeCollection::Favorites) message = "home.no_favorites";
    }
    auto* hint = text(tr(message), kMargin, 343, kContentWidth, fonts_.body, kMuted);
    lv_obj_set_style_text_align(hint, LV_TEXT_ALIGN_CENTER, 0);
    return;
  }
  draw_rows();
}

void LvglHome::Screen::draw_rows() {
  const bool compact = state_.page == HomePage::Search || pending_count() != 0;
  const int top = compact ? 185 : 146;
  if (!compact) {
    text(tr("home.game_name"), 64, 104, 750, fonts_.small, kMuted);
    text(tr("home.engine"), 914, 104, 130, fonts_.small, kMuted);
    auto* time = text(tr("stats.play_time"), 1050, 104, 166, fonts_.small, kMuted);
    lv_obj_set_style_text_align(time, LV_TEXT_ALIGN_RIGHT, 0);
  }
  const auto first = selection_ / kRowsPerPage * kRowsPerPage;
  const auto end = std::min(first + kRowsPerPage, matches_.size());
  for (std::size_t i = first; i < end; ++i) {
    const auto& item = entry(i);
    const int y = top + static_cast<int>(i - first) * (compact ? 56 : 62);
    auto* row = button({kMargin, y, kContentWidth, compact ? 50 : 54}, item.title(), {Kind::Game, i},
                       i == selection_, false, true, 380);
    const auto minutes = item.play_time_seconds / 60;
    const auto duration = !item.play_time_seconds ? "—" : minutes == 0 ? "< 1 min" :
        std::to_string(minutes / 60) + " h  " + std::to_string(minutes % 60) + " min";
    lv_obj_align(label(row, engine_label(item.game.engine), fonts_.small, kMuted), LV_ALIGN_LEFT_MID, 870, 0);
    lv_obj_align(label(row, duration, fonts_.small, kMuted), LV_ALIGN_RIGHT_MID, -20, 0);
    if (item.favorite) {
      auto* mark = block(row, {801, 17, 12, 18}, kPaper, LV_OPA_TRANSP);
      block(mark, {0, 0, 12, 14}, kAccent);
      for (int n = 0; n < 4; ++n) {
        block(mark, {0, 14 + n, 4 - n, 1}, kAccent);
        block(mark, {8 + n, 14 + n, 4 - n, 1}, kAccent);
      }
    }
  }
  if (matches_.size() <= kRowsPerPage) return;
  const auto pages = (matches_.size() + kRowsPerPage - 1) / kRowsPerPage;
  auto* count = text(std::to_string(first / kRowsPerPage + 1) + " / " + std::to_string(pages),
                     532, 596, 216, fonts_.small, kMuted);
  lv_obj_set_style_text_align(count, LV_TEXT_ALIGN_CENTER, 0);
  if (first) button({kMargin, 585, 150, 44}, tr("home.previous"), {Kind::Page, first - kRowsPerPage});
  if (end < matches_.size()) button({1086, 585, 150, 44}, tr("home.next"), {Kind::Page, end});
}

void LvglHome::Screen::draw_pages(std::size_t size, std::size_t first, Kind nav) {
  if (size <= kRowsPerPage) return;
  const auto end = first + kRowsPerPage;
  if (first > 0) button({kMargin, 614, 152, 41}, tr("home.previous"), {nav, first - kRowsPerPage});
  const auto pages = (size + kRowsPerPage - 1) / kRowsPerPage;
  auto* count = text(std::to_string(first / kRowsPerPage + 1) + " / " + std::to_string(pages),
                     kHomeWidth / 2 - 80, 625, 160, fonts_.small, kMuted);
  lv_obj_set_style_text_align(count, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
  if (end < size) button({kMargin + kContentWidth - 152, 614, 152, 41}, tr("home.next"), {nav, end});
}

void LvglHome::Screen::draw_dialog() {
  const auto& spec = *dialog_;
  buttons_.clear();
  lv_obj_set_clickable(block(root_, {0, 0, kHomeWidth, kHomeHeight}, kText, LV_OPA_60), true);
  const bool show_game_details = spec.destructive && state_.page != HomePage::Archives && detail_entry();
  const int top = storage_report_ ? 28 : show_game_details ? 98 : spec.text.empty() ? 492 : spec.title.empty() ? 302 : 226;
  block(root_, {0, top, kHomeWidth, kHomeHeight - top}, kPanel);
  block(root_, {kMargin, top + 32, 6, 42}, spec.destructive ? lv_color_hex(0xa22b24) : kAccent);
  if (!spec.title.empty()) ellipsize(text(spec.title, 78, top + 28, 1158, fonts_.heading), fonts_.heading->line_height);
  if (storage_report_) {
    const auto& report = *storage_report_;
    const auto red = lv_color_hex(0xa22b24);
    const auto status = [&](int x, const char* label, const char* key, lv_color_t color) {
      text(tr(label), x, 105, 365, fonts_.small, kMuted);
      ellipsize(text(tr(key), x, 133, 365, fonts_.body, color), fonts_.body->line_height);
    };
    status(78, "diagnostics.sd_basic", report.basic_ok() ? "diagnostics.sd_pass" : "diagnostics.sd_bad",
           report.basic_ok() ? kAccent : red);
    status(466, "diagnostics.sd_unicode", report.skipped_unicode ? "diagnostics.sd_skipped" :
           report.rows.empty() ? "diagnostics.sd_na" : report.unicode_ok() ? "diagnostics.sd_pass" : "diagnostics.sd_bad",
           report.skipped_unicode || report.rows.empty() ? kMuted : report.unicode_ok() ? kAccent : red);
    status(856, "diagnostics.sd_mapping", report.invalid_maps ? "diagnostics.sd_map_bad" :
           report.mapped_games ? "diagnostics.sd_map_ok" : report.rows.empty() ? "diagnostics.sd_na" : "diagnostics.sd_no_map",
           report.invalid_maps ? red : report.mapped_games ? kAccent : kMuted);
    text(tr("diagnostics.sd_case"), 78, 190, 410, fonts_.small, kMuted);
    text(tr("diagnostics.sd_std"), 540, 190, 300, fonts_.small, kMuted);
    text(tr("diagnostics.sd_native"), 880, 190, 335, fonts_.small, kMuted);
    int y = 220;
    const auto cell = [&](const std::string& error, int x, bool ran) {
      const auto value = !ran ? tr("diagnostics.sd_na") : error.empty() ? tr("diagnostics.sd_pass") : error;
      ellipsize(text(value, x, y, 325, fonts_.small, !ran ? kMuted : error.empty() ? kAccent : red), 26);
    };
    for (const auto& row : report.rows) {
      text(tr("diagnostics.sd_" + row.key), 78, y, 450, fonts_.small);
      cell(row.standard, 540, true);
      cell(row.native, 880, report.has_native);
      y += 27;
    }
    text(tr("diagnostics.sd_scope"), 78, 521, 1124, fonts_.small, kMuted);
    const auto summary = tr(report.executed_ok() ? "diagnostics.sd_ok" : "diagnostics.sd_failed") +
        (report.setup.empty() ? "" : "  " + report.setup) +
        (report.cleanup.empty() ? "" : " cleanup: " + report.cleanup);
    ellipsize(text(summary, 78, 550, 1124, fonts_.small, kMuted), 28);
  } else if (show_game_details) {
    const auto& entry = *detail_entry();
    ellipsize(text(spec.text, 78, top + 101, 1120, fonts_.body), 146);
    ellipsize(text(entry.title(), 78, top + 264, 1120, fonts_.body), fonts_.body->line_height);
    auto* folder = text(entry.game.game_path, 78, top + 319, 1120, fonts_.body, kMuted);
    lv_obj_set_height(folder, fonts_.body->line_height);
    lv_label_set_long_mode(folder, LV_LABEL_LONG_MODE_SCROLL);
  } else if (spec.editable && naming_archive_) {
    ellipsize(text(naming_archive_->name, 78, top + 93, 1120, fonts_.body, kMuted), fonts_.body->line_height);
    auto* field = button({78, top + 145, 1124, 68}, proposal_.folder, {Kind::InstallName}, false, false, true, 300);
    lv_obj_set_style_border_width(field, 1, 0);
    lv_obj_set_style_border_color(field, kLine, 0);
    auto* edit = label(field, tr("zip.rename"), fonts_.body, kAccent);
    lv_obj_align(edit, LV_ALIGN_RIGHT_MID, -18, 0);
    ellipsize(text(spec.text, 78, top + 235, 1124, fonts_.body), 122);
  } else if (!spec.text.empty()) {
    const int body_top = top + (spec.title.empty() ? 34 : 99);
    ellipsize(text(spec.text, 78, body_top, 1120, fonts_.body), 578 - body_top);
  }
  block(root_, {kMargin, 589, kContentWidth, 1}, kLine);
  if (spec.accept) {
    button({178, 612, 450, 70}, tr("actions.cancel"), {Kind::Cancel});
    auto* accept = button({652, 612, 450, 70}, spec.accept_label, {Kind::Accept}, false, true);
    if (spec.destructive) {
      lv_obj_set_style_bg_color(accept, lv_color_hex(0xa22b24), 0);
      lv_obj_set_style_bg_color(accept, lv_color_hex(0x87231e), kFocused);
    }
  } else {
    button({415, 612, 450, 70}, tr("actions.back"), {Kind::Cancel});
  }
}

void LvglHome::Screen::draw_choices() {
  const auto& spec = *choices_;
  buttons_.clear();
  lv_obj_set_clickable(block(root_, {0, 0, kHomeWidth, kHomeHeight}, kText, LV_OPA_60), true);
  const bool split = spec.values.size() > 8;
  const int left = split ? 352 : 640;
  const int width = kHomeWidth - left - 80;
  block(root_, {left, 0, kHomeWidth - left, kHomeHeight}, kPanel);
  ellipsize(text(spec.title, left + 40, 41, width, fonts_.heading), fonts_.heading->line_height);
  block(root_, {left + 40, 110, width, 1}, kLine);
  const std::size_t rows = split ? (spec.values.size() + 1) / 2 : spec.values.size();
  const int pitch = split ? (width + 16) / 2 : width + 16;
  for (std::size_t i = 0; i < spec.values.size(); ++i) {
    const int x = left + 40 + static_cast<int>(i / rows) * pitch;
    const int y = 132 + static_cast<int>(i % rows) * 60;
    button({x, y, pitch - 16, 50}, spec.values[i], {Kind::Choice, i}, i == spec.selected, false, true);
  }
  block(root_, {left + 40, 622, width, 1}, kLine);
  button({left + 40, 638, width, 56}, tr("actions.cancel"), {Kind::Cancel});
}

void LvglHome::Screen::show_dialog(Dialog spec) {
  overlay_return_ = current_focus();
  dialog_ = std::move(spec);
  render();
}

void LvglHome::Screen::show_choices(Choices spec) {
  overlay_return_ = current_focus();
  choices_ = std::move(spec);
  render();
}

void LvglHome::Screen::dismiss_overlay() {
  storage_report_.reset();
  if (probe_.valid()) cancel_probe_.store(true);
  dialog_.reset();
  choices_.reset();
  render(std::exchange(overlay_return_, std::nullopt));
  next_poll_ = {};
}

void LvglHome::Screen::notice(std::string text) {
  show_dialog({{}, std::move(text), {}, {}});
}

void LvglHome::Screen::launch(DetectedGame game) {
  if (installer_.status().result == ZipResult::Installing) {
    notice(tr("zip.busy"));
    return;
  }
  if (transfer_.any_active()) {
    show_dialog({{}, tr("transfer.stop_before_launch"), tr("transfer.stop_and_launch"), [this, game] {
      transfer_.stop_all();
      launch(game);
    }});
    return;
  }
  const auto check = CoreDispatcher::precheck(game, ctx_.memory_mode, ctx_.sd_path());
  switch (check.status) {
    case LaunchPrecheckStatus::Ready:
    case LaunchPrecheckStatus::WarnMissingSharedRtp: break;
    case LaunchPrecheckStatus::ErrorFullMemoryRequired: notice(tr("precheck.full_memory_required")); return;
    case LaunchPrecheckStatus::ErrorMissingEntry: notice(tr("precheck.missing_entry") + " " + check.detail_message); return;
    case LaunchPrecheckStatus::ErrorGamePathMissing: notice(tr("precheck.missing_game")); return;
    case LaunchPrecheckStatus::ErrorManifestWriteFailed: notice(tr("precheck.dispatch_failed")); return;
    case LaunchPrecheckStatus::ErrorCoreNroMissing:
      notice(tr("precheck.missing_core") + "\n\n" + check.detail_message);
      return;
  }
  if (check.report.status == Compatibility::Blocked && !check.report.findings.empty()) {
    const auto& issue = check.report.findings.front();
    const auto body = tr("report." + issue.reason) + "\n" + issue.evidence + "\n\n" + tr("report.block_hint");
    show_dialog({tr("report.blocked"), body, tr("actions.continue_anyway"),
                 [this, game] { request_ = {HomeAction::Launch, game}; }});
    return;
  }
  request_ = {HomeAction::Launch, std::move(game)};
}

LvglHome::LvglHome(lv_obj_t* screen, Fonts fonts, const BootContext& ctx, I18nService& i18n,
                   const std::filesystem::path& locale_dir, TransferService& transfer,
                   ZipInstallService& installer, HomeState& state)
    : screen_(std::make_unique<Screen>(screen, fonts, ctx, i18n, locale_dir, transfer, installer, state)) {}

LvglHome::~LvglHome() = default;
void LvglHome::press(HomeKey key) { screen_->press(key); }
std::optional<HomeRequest> LvglHome::update() { return screen_->update(); }
void LvglHome::set_query(std::string query) { screen_->set_query(std::move(query)); }
void LvglHome::set_install_folder(std::string name) { screen_->set_install_folder(std::move(name)); }
void LvglHome::set_display_title(std::string name) { screen_->set_display_title(std::move(name)); }
void LvglHome::show_notice(std::string message) { screen_->notice(std::move(message)); }

}  // namespace nxrpg::launcher::views

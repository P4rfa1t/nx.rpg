#pragma once

#include <array>
#include <chrono>
#include <functional>
#include <future>
#include <string_view>
#include <utility>
#include <vector>

#include "launcher/services/config_service.hpp"
#include "launcher/services/compatibility.hpp"
#include "launcher/services/library_service.hpp"
#include "launcher/views/lvgl_home.hpp"
#include "lvgl.h"

namespace nxrpg::launcher::views {

class LvglHome::Screen {
 public:
  Screen(lv_obj_t* screen, Fonts fonts, const BootContext& ctx, I18nService& i18n,
         const std::filesystem::path& locale_dir, TransferService& transfer,
         ZipInstallService& installer, HomeState& state);
  ~Screen();

  void press(HomeKey key);
  std::optional<HomeRequest> update();
  void set_query(std::string query);
  void set_display_title(std::string name);
  void set_install_folder(std::string name);
  void notice(std::string text);

 private:
  enum class Kind {
    Library, Search, Import, Settings, Back, Collection, Engine, ClearFilters, Refresh, Query,
    Game, Play, Details, Rename, RestoreTitle, DeleteGame, Favorite, Page, Transfer, TransferHelp, Archives, Archive, ArchivePage,
    CancelInstall, OpenInstalled, Section, ReportPage, ReportFilter, Recheck, Setting, ChordButton, SaveChord, InheritChord,
    Cancel, Accept, Choice, InstallName, StorageCheck,
  };
  enum class Section { Overview, Display, Controls, Compatibility, Report, Diagnostics };

  struct Rect { int x, y, w, h; };
  struct Target {
    Kind kind;
    std::size_t index = 0;
    bool operator==(const Target&) const = default;
  };
  struct Button {
    lv_obj_t* obj;
    Rect bounds;
    Target target;
  };
  struct Dialog {
    std::string title;
    std::string text;
    std::string accept_label;
    std::function<void()> accept;
    bool destructive = false;
    bool editable = false;
  };
  struct Choices {
    std::string title;
    std::vector<std::string> values;
    std::size_t selected;
    std::function<void(std::size_t)> choose;
  };
  struct TransferLabels {
    lv_obj_t* state = nullptr;
    lv_obj_t* instruction = nullptr;
    lv_obj_t* file = nullptr;
    lv_obj_t* metrics = nullptr;
    lv_obj_t* action = nullptr;
  };
  using Clock = std::chrono::steady_clock;
  using ZipResult = ZipInstallService::Result;

  static constexpr lv_color_t kPaper = LV_COLOR_MAKE(244, 246, 245);
  static constexpr lv_color_t kPanel = LV_COLOR_MAKE(255, 255, 255);
  static constexpr lv_color_t kLine = LV_COLOR_MAKE(209, 218, 215);
  static constexpr lv_color_t kText = LV_COLOR_MAKE(24, 40, 39);
  static constexpr lv_color_t kMuted = LV_COLOR_MAKE(77, 96, 94);
  static constexpr lv_color_t kAccent = LV_COLOR_MAKE(0, 103, 91);
  static constexpr lv_color_t kSelectedFill = LV_COLOR_MAKE(214, 236, 230);
  static constexpr std::size_t kRowsPerPage = 7;
  static constexpr int kMargin = 44;
  static constexpr int kContentWidth = kHomeWidth - 2 * kMargin;
  static constexpr int kRowTop = 185;
  static constexpr int kRowPitch = 60;

  std::string tr(std::string_view key) const { return i18n_.translate(key); }
  static const char* engine_label(EngineKind engine);
  static lv_obj_t* block(lv_obj_t* parent, Rect bounds, lv_color_t color, lv_opa_t opacity = LV_OPA_COVER);
  static lv_obj_t* label(lv_obj_t* parent, std::string_view value, const lv_font_t* font, lv_color_t color);
  static void ellipsize(lv_obj_t* label, int height);
  lv_obj_t* text(std::string_view value, int x, int y, int width, const lv_font_t* font,
                 lv_color_t color = kText);
  lv_obj_t* button(Rect bounds, std::string_view value, Target target, bool selected = false,
                   bool primary = false, bool left = false, int reserve_right = 0);
  static void on_click(lv_event_t* event);
  std::optional<Target> current_focus() const;
  void focus(Target target);
  void move(int dx, int dy);
  void activate(Target target);
  void go_back();
  void change_tab(int delta);
  HomePage current_tab() const;
  void open_page(HomePage page);
  void refresh_library(bool force = false, std::optional<Target> preferred = std::nullopt);
  void rebuild_matches();
  void cycle_engine(int delta);
  void choose_engine();
  void clear_filters();
  std::string& selected_id();
  EngineKind& engine_filter();
  void render(std::optional<Target> preferred = std::nullopt);
  void draw_header();
  void draw_footer();
  std::string quick_favorite_text() const;
  void draw_library();
  void draw_rows();
  void draw_pages(std::size_t size, std::size_t first, Kind nav);
  void draw_import();
  void draw_transfer(Rect bounds, TransferService::Mode mode, TransferLabels& labels);
  void update_transfer_labels();
  void toggle_transfer(TransferService::Mode mode);
  void draw_archives();
  void draw_zip_status();
  void update_progress();
  bool scan_archives();
  void poll_services();
  std::size_t pending_count() const;
  std::string archive_count() const;
  void select_archive(const ZipInstallService::Archive& archive);
  void confirm_install(ZipInstallService::Archive archive);
  void start_install(const ZipInstallService::Archive& selected, ZipInstallService::Proposal proposal);
  void confirm_remove_archive(std::string archive);
  void show_installed(std::string id);
  void draw_dialog();
  void draw_choices();
  void show_dialog(Dialog spec);
  void show_choices(Choices spec);
  void dismiss_overlay();
  void launch(DetectedGame game);

  void open_details();
  const LibraryEntry* detail_entry() const;
  void draw_settings();
  void draw_diagnostics();
  void draw_report();
  void load_report(bool force = false);
  void confirm_delete_game();
  void draw_overview(const LibraryEntry& entry);
  void draw_global_display();
  void confirm_home_shortcut();
  void draw_game_display();
  void draw_controls(bool per_game);
  void draw_compatibility(const DetectedGame& game);
  void setting_row(std::string_view label, std::string_view value, std::function<void()> action);
  void setting_choice(std::string_view key, std::vector<std::string> values, std::size_t selected,
                      std::function<void(std::size_t)> choose);
  void game_toggle(std::string_view key, bool PerGameConfig::*member);
  void game_override(std::string_view key, std::optional<bool> PerGameConfig::*member, bool global);
  void change_language(std::string_view language);
  bool save_global(const std::function<void(GlobalConfig&)>& change);
  bool save_game(const std::function<void(PerGameConfig&)>& change);
  void toggle_favorite();
  std::string switch_label(bool value) const;
  std::string inherited(std::string value) const;
  std::string controller_button_name(std::string_view button) const;
  std::string describe_chord(const std::vector<std::string>& chord) const;
  void draw_chord();
  void edit_chord();
  void toggle_chord_button(std::size_t index);
  void save_chord(bool inherit);

  const LibraryEntry& entry(std::size_t row) const { return entries_[matches_[row]]; }
  bool settings_page() const { return state_.page == HomePage::Settings || state_.page == HomePage::GameDetails; }

  Fonts fonts_;
  const BootContext& ctx_;
  I18nService& i18n_;
  std::filesystem::path locale_dir_;
  TransferService& transfer_;
  ZipInstallService& installer_;
  HomeState& state_;
  LibraryService library_;
  lv_obj_t* root_;
  std::vector<LibraryEntry> entries_;
  std::vector<std::size_t> matches_;
  ZipInstallService::Status install_status_;
  std::vector<ZipInstallService::Archive> archives_;
  std::optional<ZipInstallService::Archive> naming_archive_;
  ZipInstallService::Proposal proposal_;
  std::atomic<bool> cancel_probe_{false};
  std::future<ZipInstallService::Proposal> probe_;
  TransferService::Status transfer_status_;
  TransferLabels mtp_labels_, ftp_labels_;
  Clock::time_point next_poll_{};
  Clock::time_point next_transfer_scan_{};
  bool upload_pending_ = false;
  lv_obj_t* progress_ = nullptr;
  lv_obj_t* progress_text_ = nullptr;
  lv_obj_t* progress_file_ = nullptr;
  lv_obj_t* favorite_label_ = nullptr;
  std::size_t archive_selection_ = 0;
  std::vector<Button> buttons_;
  std::optional<std::size_t> focused_;
  std::optional<Target> tapped_;
  std::optional<Target> overlay_return_;
  std::optional<Dialog> dialog_;
  std::optional<Choices> choices_;
  std::optional<HomeRequest> request_;
  std::size_t selection_ = 0;
  HomePage archive_return_ = HomePage::Import;
  HomePage settings_return_ = HomePage::Library;
  HomePage detail_return_ = HomePage::Library;
  Section section_ = Section::Display;
  std::string detail_id_;
  CompatibilityReport report_;
  std::size_t report_page_ = 0;
  bool report_all_ = false;
  static constexpr std::size_t kReportRows = 5;
  std::future<bool> deletion_;
  std::future<ZipInstallService::StorageReport> storage_check_;
  std::optional<ZipInstallService::StorageReport> storage_report_;
  std::size_t save_file_count_ = 0;
  GlobalConfig global_;
  PerGameConfig game_config_;
  std::vector<std::function<void()>> setting_actions_;
  std::optional<std::vector<std::string>> chord_;
  std::optional<Target> chord_return_;
};

}  // namespace nxrpg::launcher::views

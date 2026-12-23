#pragma once

#include <memory>
#include <optional>
#include <string>

#include "launcher/app.hpp"
#include "launcher/services/i18n_service.hpp"
#include "launcher/services/transfer_service.hpp"
#include "launcher/services/zip_install_service.hpp"
#include "nxrpg/engine_detector.hpp"

struct _lv_obj_t;
struct _lv_font_t;

namespace nxrpg::launcher::views {

inline constexpr int kHomeWidth = 1280;
inline constexpr int kHomeHeight = 720;

enum class HomePage { Library, Search, Import, Archives, Settings, GameDetails };
enum class HomeCollection { All, Recent, Favorites };
enum class HomeKey {
  Up, Down, Left, Right, Confirm, Back, Refresh, GameSettings, Settings, Favorite,
  PreviousTab, NextTab, PreviousEngine, NextEngine,
};
enum class HomeAction { Quit, Launch, Keyboard, Rename, InstallFolder, CreateHomeShortcut };

struct HomeState {
  HomePage page = HomePage::Library;
  HomeCollection collection = HomeCollection::All;
  EngineKind engine = EngineKind::Unknown;
  EngineKind search_engine = EngineKind::Unknown;
  std::string selected_id;
  std::string search_selected_id;
  std::string search_query;
  std::string message;
};

struct HomeRequest {
  HomeAction action;
  std::optional<DetectedGame> game = std::nullopt;
  std::string initial_text{};
};

// The platform owns the LVGL display and input. Widget events are processed
// after lv_timer_handler() so a click can safely replace the screen.
class LvglHome {
 public:
  struct Fonts {
    const _lv_font_t* small;
    const _lv_font_t* body;
    const _lv_font_t* heading;
  };

  LvglHome(_lv_obj_t* screen, Fonts fonts, const BootContext& ctx, I18nService& i18n,
           const std::filesystem::path& locale_dir, TransferService& transfer,
           ZipInstallService& installer, HomeState& state);
  ~LvglHome();

  void press(HomeKey key);
  [[nodiscard]] std::optional<HomeRequest> update();
  void set_query(std::string query);
  void set_display_title(std::string name);
  void set_install_folder(std::string name);
  void show_notice(std::string message);

 private:
  class Screen;
  std::unique_ptr<Screen> screen_;
};

int run_switch_frontend(const BootContext& ctx, I18nService& i18n, const std::filesystem::path& locale_dir,
                        HomeState state);

}  // namespace nxrpg::launcher::views

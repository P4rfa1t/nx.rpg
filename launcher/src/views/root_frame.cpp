#include "launcher/views/root_frame.hpp"

#include <array>
#include <filesystem>

#include "launcher/services/config_service.hpp"
#include "launcher/views/controller_settings.hpp"
#include "launcher/views/game_grid_tab.hpp"
#include "launcher/views/transfer_tab.hpp"

namespace nxrpg::launcher::views {

#ifdef NXRPG_HAS_BOREALIS

RootFrame::RootFrame(BootContext ctx, std::shared_ptr<I18nService> i18n,
                     std::shared_ptr<TransferService> transfer)
    : brls::AppletFrame(new brls::TabFrame()),
      ctx_(std::move(ctx)),
      i18n_(std::move(i18n)),
      transfer_(std::move(transfer)),
      zip_install_(std::make_shared<ZipInstallService>(ctx_.sd_path())),
      library_filters_(std::make_shared<GameGridFilterState>()),
      recent_filters_(std::make_shared<GameGridFilterState>()) {
  tab_frame_ = dynamic_cast<brls::TabFrame*>(getContentView());

  setTitle(i18n_->translate("app.title", "nx.rpg"));

  tab_frame_->addTab(i18n_->translate("tabs.library", "All Games"), [this]() {
    return new GameGridTab(ctx_, i18n_, transfer_, zip_install_, GameGridTab::Mode::Library, library_filters_);
  });

  tab_frame_->addTab(i18n_->translate("library.search_title", "Search by Title"),
                     [this, filters = std::make_shared<GameGridFilterState>()]() {
    return new GameGridTab(ctx_, i18n_, transfer_, zip_install_, GameGridTab::Mode::Search, filters);
  });

  tab_frame_->addTab(i18n_->translate("tabs.recent", "Recent"), [this]() {
    return new GameGridTab(ctx_, i18n_, transfer_, zip_install_, GameGridTab::Mode::Recent, recent_filters_);
  });

#if defined(__SWITCH__) || defined(NINTENDO_SWITCH)
  tab_frame_->addTab(i18n_->translate("tabs.transfer", "File Transfer"), [this]() {
    return new TransferTab(i18n_, transfer_, zip_install_, ctx_.sd_path(), [this](std::string game_id) {
      library_filters_->reveal_game_id = std::move(game_id);
      tab_frame_->focusTab(0);
    });
  });
#endif

  tab_frame_->addTab(i18n_->translate("tabs.settings", "Global Settings"), [this]() {
    return create_global_settings(ctx_.sd_path(), i18n_);
  });
}

brls::View* create_global_settings(std::filesystem::path sd_root, std::shared_ptr<I18nService> i18n) {
  auto* scroll = new brls::ScrollingFrame();
  auto* box = new brls::Box(brls::Axis::COLUMN);
  box->setPadding(24);
  GlobalConfig cfg = ConfigService::load_global(sd_root);

  auto* header = new brls::Header();
  header->setTitle(i18n->translate("tabs.settings", "Global Settings"));
  box->addView(header);

  // Language selector
  static const std::array<std::string, 5> kLangs = {"zh-CN", "zh-TW", "en-US", "ja-JP", "ko-KR"};
  auto* lang_cell = new brls::SelectorCell();
  lang_cell->init(
      i18n->translate("settings.language", "UI Language"),
      {"zh-CN", "zh-TW", "en-US", "ja-JP", "ko-KR"},
      0,
      [sd_root](int selected) {
        GlobalConfig updated = ConfigService::load_global(sd_root);
        updated.ui_language = kLangs[static_cast<std::size_t>(selected)];
        (void)ConfigService::save_global(sd_root, updated);
      });
  for (std::size_t i = 0; i < kLangs.size(); ++i) {
    if (kLangs[i] == cfg.ui_language) {
      lang_cell->setSelection(static_cast<int>(i), true);
      break;
    }
  }
  box->addView(lang_cell);

  // CPU profile selector ("Follow System" never touches clkrst, so a user
  // overclock sysmodule / KIP patch keeps control of CPU clocks)
  static const std::array<CpuProfile, 4> kCpus = {
      CpuProfile::SystemDefault, CpuProfile::Stock1020, CpuProfile::Boost1581, CpuProfile::Boost1785};
  auto* cpu_cell = new brls::SelectorCell();
  int cpu_idx = 0;
  for (std::size_t i = 0; i < kCpus.size(); ++i) {
    if (kCpus[i] == cfg.performance.default_cpu_profile) cpu_idx = static_cast<int>(i);
  }
  cpu_cell->init(
      i18n->translate("settings.cpu_profile", "CPU Clock Profile"),
      {i18n->translate("settings.cpu_follow_system", "跟随系统"),
       "1020 MHz (Stock)", "1581 MHz (Boost)", "1785 MHz (Max Boost)"},
      cpu_idx,
      [sd_root](int selected) {
        GlobalConfig updated = ConfigService::load_global(sd_root);
        updated.performance.default_cpu_profile = kCpus[static_cast<std::size_t>(selected)];
        (void)ConfigService::save_global(sd_root, updated);
      });
  box->addView(cpu_cell);

  // Scaling mode selector
  static const std::array<ScalingMode, 3> kScales = {
      ScalingMode::Fit, ScalingMode::Stretch, ScalingMode::Native};
  auto* scale_cell = new brls::SelectorCell();
  int scale_idx = 0;
  for (std::size_t i = 0; i < kScales.size(); ++i) {
    if (kScales[i] == cfg.video.scaling_mode) scale_idx = static_cast<int>(i);
  }
  scale_cell->init(
      i18n->translate("settings.scaling_mode", "Scaling Mode"),
      {"fit", "stretch", "native"},
      scale_idx,
      [sd_root](int selected) {
        GlobalConfig updated = ConfigService::load_global(sd_root);
        updated.video.scaling_mode = kScales[static_cast<std::size_t>(selected)];
        (void)ConfigService::save_global(sd_root, updated);
      });
  box->addView(scale_cell);

  // Boolean toggles
  auto add_bool = [&](const std::string& label, bool initial, std::function<void(GlobalConfig&, bool)> setter) {
    auto* cell = new brls::BooleanCell();
    cell->init(label, initial, [sd_root, setter](bool val) {
      GlobalConfig updated = ConfigService::load_global(sd_root);
      setter(updated, val);
      (void)ConfigService::save_global(sd_root, updated);
    });
    box->addView(cell);
  };

  add_bool(i18n->translate("settings.integer_scale"), cfg.video.integer_scale,
           [](GlobalConfig& c, bool v) { c.video.integer_scale = v; });
  add_bool(i18n->translate("settings.vsync"), cfg.video.vsync,
           [](GlobalConfig& c, bool v) { c.video.vsync = v; });
  add_bool(i18n->translate("settings.show_fps"), cfg.video.show_fps,
           [](GlobalConfig& c, bool v) { c.video.show_fps = v; });
  add_bool(i18n->translate("settings.swap_confirm_cancel"), cfg.input.swap_confirm_cancel,
           [](GlobalConfig& c, bool v) { c.input.swap_confirm_cancel = v; });
  add_bool(i18n->translate("settings.enable_touch"), cfg.input.enable_touch,
           [](GlobalConfig& c, bool v) { c.input.enable_touch = v; });
  add_controller_settings(box, i18n, sd_root, cfg.input);

  scroll->setContentView(box);
  return scroll;
}

#endif  // NXRPG_HAS_BOREALIS

}  // namespace nxrpg::launcher::views

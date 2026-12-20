#include "nxrpg/paths.hpp"
#include "launcher/views/game_detail_activity.hpp"

#include <array>
#include <filesystem>
#include <system_error>

#include "launcher/services/config_service.hpp"
#include "launcher/views/controller_settings.hpp"

namespace nxrpg::launcher::views {

#ifdef NXRPG_HAS_BOREALIS

namespace {

std::string format_play_time(std::uint64_t seconds) {
  std::uint64_t h = seconds / 3600;
  std::uint64_t m = (seconds % 3600) / 60;
  std::uint64_t s = seconds % 60;
  return std::to_string(h) + "h " + std::to_string(m) + "m " + std::to_string(s) + "s";
}

std::size_t count_save_files(const std::filesystem::path& save_dir) {
  std::error_code ec;
  if (!std::filesystem::is_directory(save_dir, ec)) return 0;
  std::size_t count = 0;
  for (std::filesystem::recursive_directory_iterator it(save_dir, ec);
       !ec && it != std::filesystem::recursive_directory_iterator();
       it.increment(ec)) {
    if (it->is_regular_file(ec)) ++count;
  }
  return count;
}

}  // namespace

GameDetailActivity::GameDetailActivity(
    LibraryEntry entry,
    BootContext ctx,
    std::shared_ptr<I18nService> i18n,
    std::function<void(const DetectedGame&)> on_launch,
    std::function<void()> on_changed)
    : entry_(std::move(entry)),
      ctx_(std::move(ctx)),
      i18n_(std::move(i18n)),
      on_launch_(std::move(on_launch)),
      on_changed_(std::move(on_changed)) {}

brls::View* GameDetailActivity::createContentView() {
  const DetectedGame& game = entry_.game;
  auto* scroll = new brls::ScrollingFrame();
  auto* box = new brls::Box(brls::Axis::COLUMN);
  box->setPadding(24);

  PerGameConfig cfg = ConfigService::load_per_game(ctx_.sd_path(), game.id);
  GlobalConfig gcfg = ConfigService::load_global(ctx_.sd_path());

  // Launch action button
  auto* launch_btn = new brls::DetailCell();
  launch_btn->setText(i18n_->translate("actions.launch", "Launch Game"));
  launch_btn->setDetailText("Core: " + std::string(to_string(game.core)) + " | execName: " + game.exec_name);
  launch_btn->registerClickAction([this](brls::View*) {
    if (on_launch_) on_launch_(entry_.game);
    return true;
  });
  box->addView(launch_btn);

  // Save folder & Play time summary
  std::filesystem::path save_dir = ctx_.sd_path() / "saves" / game.id;
  auto* stats_cell = new brls::DetailCell();
  stats_cell->setText(i18n_->translate("stats.play_time", "Play Time") + ": " +
                      format_play_time(entry_.play_time_seconds));
  stats_cell->setDetailText(i18n_->translate("stats.save_dir", "Save Path") + ": " +
                            nxrpg::paths::utf8(save_dir) + " (" +
                            std::to_string(count_save_files(save_dir)) + " files)");
  box->addView(stats_cell);

  // Favorite toggle
  auto* fav_cell = new brls::BooleanCell();
  fav_cell->init(
      i18n_->translate("stats.favorite", "Favorite"),
      entry_.favorite,
      [this](bool val) {
        LibraryService svc(ctx_.sd_path());
        auto all = svc.load_cached_entries();
        for (auto& e : all) {
          if (e.game.id == entry_.game.id) {
            e.favorite = val;
            entry_.favorite = val;
            break;
          }
        }
        (void)svc.save_entries(all);
        if (on_changed_) on_changed_();
      });
  box->addView(fav_cell);

  // Text encoding override
  static const std::array<TextEncoding, 7> kEncodings = {
      TextEncoding::Auto, TextEncoding::Utf8, TextEncoding::ShiftJis,
      TextEncoding::Gbk, TextEncoding::Big5, TextEncoding::Cp949, TextEncoding::Cp1252};
  int enc_idx = 0;
  for (std::size_t i = 0; i < kEncodings.size(); ++i) {
    if (kEncodings[i] == cfg.encoding) enc_idx = static_cast<int>(i);
  }
  auto* enc_cell = new brls::SelectorCell();
  enc_cell->init(
      i18n_->translate("settings.default_encoding", "Text Encoding"),
      {"auto", "utf-8", "shift_jis", "gbk", "big5", "cp949", "cp1252"},
      enc_idx,
      [this](int selected) {
        PerGameConfig updated = ConfigService::load_per_game(ctx_.sd_path(), entry_.game.id);
        updated.encoding = kEncodings[static_cast<std::size_t>(selected)];
        (void)ConfigService::save_per_game(ctx_.sd_path(), entry_.game.id, updated);
      });
  box->addView(enc_cell);

  // CPU profile override ("inherit" defers to global.json; "system_default"
  // never touches clkrst so a user OC sysmodule stays in control)
  static const std::array<const char*, 5> kCpus = {
      "inherit", "system_default", "stock_1020", "boost_1581", "boost_1785"};
  int cpu_idx = 0;
  for (std::size_t i = 0; i < kCpus.size(); ++i) {
    if (cfg.cpu_profile == kCpus[i]) cpu_idx = static_cast<int>(i);
  }
  auto* cpu_cell = new brls::SelectorCell();
  cpu_cell->init(
      i18n_->translate("settings.cpu_profile", "CPU Profile"),
      {i18n_->translate("settings.cpu_inherit", "继承全局"),
       i18n_->translate("settings.cpu_follow_system", "跟随系统"),
       "1020 MHz", "1581 MHz", "1785 MHz"},
      cpu_idx,
      [this](int selected) {
        PerGameConfig updated = ConfigService::load_per_game(ctx_.sd_path(), entry_.game.id);
        updated.cpu_profile = kCpus[static_cast<std::size_t>(selected)];
        (void)ConfigService::save_per_game(ctx_.sd_path(), entry_.game.id, updated);
      });
  box->addView(cpu_cell);

  // Scaling override
  static const std::array<ScalingMode, 3> kScales = {
      ScalingMode::Fit, ScalingMode::Stretch, ScalingMode::Native};
  int scale_idx = 0;
  ScalingMode eff_scale = cfg.scaling_mode.value_or(gcfg.video.scaling_mode);
  for (std::size_t i = 0; i < kScales.size(); ++i) {
    if (eff_scale == kScales[i]) scale_idx = static_cast<int>(i);
  }
  auto* scale_cell = new brls::SelectorCell();
  scale_cell->init(
      i18n_->translate("settings.scaling_mode", "Scaling Mode"),
      {"fit", "stretch", "native"},
      scale_idx,
      [this](int selected) {
        PerGameConfig updated = ConfigService::load_per_game(ctx_.sd_path(), entry_.game.id);
        updated.scaling_mode = kScales[static_cast<std::size_t>(selected)];
        (void)ConfigService::save_per_game(ctx_.sd_path(), entry_.game.id, updated);
      });
  box->addView(scale_cell);

  auto save_options = [this](const PerGameConfig& updated) {
    if (ConfigService::save_per_game(ctx_.sd_path(), entry_.game.id, updated)) return true;
    brls::Application::notify(i18n_->translate("settings.save_failed", "Could not save game settings."));
    return false;
  };
  auto add_bool = [&](const std::string& label, bool initial, std::function<void(PerGameConfig&, bool)> setter) {
    auto* cell = new brls::BooleanCell();
    cell->init(label, initial, [this, cell, setter, save_options](bool val) {
      PerGameConfig updated = ConfigService::load_per_game(ctx_.sd_path(), entry_.game.id);
      setter(updated, val);
      if (!save_options(updated)) cell->setOn(!val, false);
    });
    box->addView(cell);
  };

  add_bool(i18n_->translate("settings.integer_scale"),
           cfg.integer_scale.value_or(gcfg.video.integer_scale),
           [](PerGameConfig& c, bool v) { c.integer_scale = v; });
  add_bool(i18n_->translate("settings.vsync"),
           cfg.vsync.value_or(gcfg.video.vsync),
           [](PerGameConfig& c, bool v) { c.vsync = v; });
  add_bool(i18n_->translate("settings.show_fps"),
           cfg.show_fps.value_or(gcfg.video.show_fps),
           [](PerGameConfig& c, bool v) { c.show_fps = v; });
  add_bool(i18n_->translate("settings.swap_confirm_cancel"),
           cfg.swap_confirm_cancel.value_or(gcfg.input.swap_confirm_cancel),
           [](PerGameConfig& c, bool v) { c.swap_confirm_cancel = v; });
  add_bool(i18n_->translate("settings.enable_touch"),
           cfg.enable_touch.value_or(gcfg.input.enable_touch),
           [](PerGameConfig& c, bool v) { c.enable_touch = v; });

  add_controller_settings(box, i18n_, ctx_.sd_path(), gcfg.input, &cfg.controller, game.id);

  auto* compat = new brls::Header();
  compat->setTitle(i18n_->translate("settings.compatibility", "Compatibility"));
  box->addView(compat);

  if (game.core == CoreKind::EasyRpg) {
    add_bool(i18n_->translate("settings.disable_rtp", "Disable Shared RTP"),
             cfg.easyrpg_disable_rtp,
             [](PerGameConfig& c, bool v) { c.easyrpg_disable_rtp = v; });
  } else if (game.core == CoreKind::NxjsMvz) {
    add_bool(i18n_->translate("settings.pretend_nwjs", "Emulate NW.js"),
             cfg.mvz_pretend_nwjs,
             [](PerGameConfig& c, bool v) { c.mvz_pretend_nwjs = v; });
    auto* hint = new brls::Label();
    hint->setSingleLine(false);
    hint->setFontSize(16);
    hint->setMarginBottom(12);
    if (game.engine == EngineKind::Rmmv) {
      static constexpr std::array<const char*, 3> kRenderers = {"auto", "canvas2d", "webgl2"};
      auto* renderer = new brls::SelectorCell();
      const int selected = cfg.mvz_renderer == "canvas2d" ? 1 : cfg.mvz_renderer == "webgl2" ? 2 : 0;
      renderer->init(i18n_->translate("settings.mv_renderer", "MV Renderer"),
                     {i18n_->translate("settings.renderer_auto", "Automatic"), "Canvas2D", "WebGL2"}, selected,
                     [this, renderer, current = selected, save_options](int next) mutable {
                       PerGameConfig updated = ConfigService::load_per_game(ctx_.sd_path(), entry_.game.id);
                       updated.mvz_renderer = kRenderers[static_cast<std::size_t>(next)];
                       if (save_options(updated)) current = next;
                       else renderer->setSelection(current, true);
                     });
      box->addView(renderer);
      hint->setText(i18n_->translate("settings.mv_renderer_hint",
          "Automatic is recommended. Try Canvas2D to diagnose a black screen; some plugins need WebGL2. "
          "Explicit WebGL2 requires full memory. Changes apply on the next launch."));
    } else {
      hint->setText(i18n_->translate("settings.mz_renderer_hint",
          "MZ uses WebGL and Effekseer and requires full memory. The renderer is not selectable here."));
    }
    box->addView(hint);
  } else if (game.core == CoreKind::MkxpZ) {
    add_bool(i18n_->translate("settings.win32_stubs", "Enable Win32API Stubs"),
             cfg.mkxp_enable_win32_api_stubs,
             [](PerGameConfig& c, bool v) { c.mkxp_enable_win32_api_stubs = v; });
    add_bool(i18n_->translate("settings.solid_fonts", "Solid Text Rendering"), cfg.mkxp_solid_fonts,
             [](PerGameConfig& c, bool v) { c.mkxp_solid_fonts = v; });
    add_bool(i18n_->translate("settings.sub_image_fix", "Bitmap Drawing Workaround"), cfg.mkxp_sub_image_fix,
             [](PerGameConfig& c, bool v) { c.mkxp_sub_image_fix = v; });
    add_bool(i18n_->translate("settings.frame_skip", "Allow Frame Skipping"), cfg.mkxp_frame_skip,
             [](PerGameConfig& c, bool v) { c.mkxp_frame_skip = v; });
  }

  scroll->setContentView(box);
  auto* frame = new brls::AppletFrame(scroll);
  frame->setTitle(game.title + " [" + std::string(to_string(game.engine)) + "]");
  return frame;
}

#else

GameDetailActivity::GameDetailActivity(DetectedGame game) : game_(std::move(game)) {}

#endif  // NXRPG_HAS_BOREALIS

}  // namespace nxrpg::launcher::views

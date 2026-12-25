#include "launcher/app.hpp"

#include <filesystem>
#include <memory>
#include <utility>

#include "launcher/services/config_service.hpp"
#include "launcher/services/environment_doctor.hpp"
#include "launcher/services/i18n_service.hpp"
#include "nxrpg/logger.hpp"

#ifdef NXRPG_HAS_LVGL_HOME
#include "launcher/views/lvgl_home.hpp"
#elif defined(NXRPG_HAS_BOREALIS)
#include <borealis.hpp>
#include "launcher/views/root_frame.hpp"
#endif

namespace nxrpg::launcher {

int LauncherApp::run(const BootContext& ctx) {
  NXLOG_INFO("app", "run() memory_mode=%d returned_from_core=%d sd_root=%s",
             static_cast<int>(ctx.memory_mode), ctx.returned_from_core ? 1 : 0,
             ctx.sd_root.c_str());
#if defined(NXRPG_HAS_LVGL_HOME) || defined(NXRPG_HAS_BOREALIS)
  GlobalConfig global_cfg = ConfigService::load_global(ctx.sd_path());
  NXLOG_INFO("app", "global config loaded: ui_language=%s last_game=%s",
             global_cfg.ui_language.c_str(),
             global_cfg.library.last_selected_game_id.c_str());
  auto i18n = std::make_shared<I18nService>();
#if defined(__SWITCH__) || defined(NINTENDO_SWITCH)
  std::filesystem::path i18n_dir = "romfs:/nxrpg_i18n";
#else
  std::filesystem::path i18n_dir = std::filesystem::path(NXRPG_RESOURCES_DIR) / "i18n";
#endif
  (void)i18n->load_from_directory(i18n_dir, global_cfg.ui_language);

  // Clean up any orphaned `.tmp` files from an earlier crash before rendering UI
  (void)EnvironmentDoctor::cleanup_orphaned_tmp_files(ctx.sd_path());

  std::string returned_game_id;
  if (ctx.returned_from_core && !ctx.failed_core_load) {
    if (finalize_active_session(ctx.sd_path(), 0, &returned_game_id)) {
      NXLOG_INFO("app", "finalized play session from runtime/active_session.json");
    } else {
      NXLOG_DEBUG("app", "no active session to finalize");
    }
  } else if (!ctx.failed_core_load) {
    report_unreturned_session(ctx.sd_path());
  }

  std::string startup_notice;
  if (ctx.failed_core_load) {
    NXLOG_WARN("app", "HOME shortcut could not open or validate a game core NRO");
    startup_notice = i18n->translate("app.core_load_failed");
  } else if (ctx.returned_from_core) {
    // FAT timestamps can tie across games. Prefer the session we actually launched.
    const auto root = ctx.sd_path();
    auto game_log = returned_game_id.empty()
        ? EnvironmentDoctor::most_recent_game_log(root / "logs/games").value_or(root / "runtime/last_run.log")
        : root / "logs/games" / (returned_game_id + ".log");
    auto log_sum = EnvironmentDoctor::inspect_last_run_log(game_log);
    if (log_sum.has_fatal) {
      NXLOG_ERROR("app", "last core run reported FATAL [%s/%s]: %s",
                  log_sum.fatal_core.c_str(), log_sum.fatal_code.c_str(),
                  log_sum.fatal_message.c_str());
      startup_notice = i18n->translate("app.last_run_fatal");
      auto reason = log_sum.fatal_message;
      for (char& c : reason) if (static_cast<unsigned char>(c) < 32) c = ' ';
      if (reason.size() > 180) {
        std::size_t end = 180;
        while (end && (static_cast<unsigned char>(reason[end]) & 0xc0) == 0x80) --end;
        reason.resize(end);
        reason += "...";
      }
      if (!reason.empty()) startup_notice += "\n" + reason;
    } else {
      NXLOG_INFO("app", "no fatal marker for the returned session");
    }
  }

#ifdef NXRPG_HAS_LVGL_HOME
  views::HomeState state;
  state.selected_id = global_cfg.library.last_selected_game_id;
  state.message = std::move(startup_notice);
  return views::run_switch_frontend(ctx, *i18n, i18n_dir, std::move(state));
#else
  if (!brls::Application::init()) {
    NXLOG_ERROR("app", "brls::Application::init failed");
    return 1;
  }
  brls::Application::createWindow(i18n->translate("app.title", "nx.rpg"));
  brls::Application::setGlobalQuit(false);
  auto transfer = std::make_shared<TransferService>();
  auto* root = new views::RootFrame(ctx, i18n, transfer);
  brls::Application::pushActivity(new brls::Activity(root));
  if (!startup_notice.empty()) brls::Application::notify(startup_notice);

  while (brls::Application::mainLoop()) {
    // Borealis event loop
  }
  transfer->stop_all();
  NXLOG_INFO("app", "main loop exited");
  return 0;
#endif
#else
  (void)ctx;
  return 0;
#endif
}
}  // namespace nxrpg::launcher

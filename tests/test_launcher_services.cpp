#include "launcher/app.hpp"
#include "launcher/services/config_service.hpp"
#include "launcher/services/core_dispatcher.hpp"
#include "launcher/services/environment_doctor.hpp"
#include "launcher/services/i18n_service.hpp"
#include "launcher/services/library_service.hpp"
#include "launcher/views/game_grid_tab.hpp"
#include "nxrpg/config_merger.hpp"
#include "nxrpg/launch_manifest.hpp"
#include "nxrpg/paths.hpp"
#include "test_common.hpp"

#include <filesystem>

using namespace nxrpg;
using namespace nxrpg::launcher;

int main() {
  nxrpg::test::TempDir root("launcher_services");
  const auto sd = root.path();

  // Prepare SD skeleton
  std::filesystem::create_directories(sd / "games");
  std::filesystem::create_directories(sd / "cores");
  std::filesystem::create_directories(sd / "rtp/rm2000");
  std::filesystem::create_directories(sd / "rtp/rm2003");
  std::filesystem::create_directories(sd / "rtp/rmxp");
  std::filesystem::create_directories(sd / "rtp/rmvx");
  std::filesystem::create_directories(sd / "rtp/rmvxa");
  std::filesystem::create_directories(sd / "fonts");

  // 1. ConfigService global & per-game persistence
  {
    GlobalConfig g;
    g.ui_language = "en-US";
    g.default_encoding = TextEncoding::ShiftJis;
    g.performance.default_cpu_profile = CpuProfile::Boost1581;
    g.video.integer_scale = true;
    g.library.max_scan_depth = 3;
    g.library.sort_order = "title";
    NXRPG_CHECK(ConfigService::save_global(sd, g));

    GlobalConfig loaded = ConfigService::load_global(sd);
    NXRPG_CHECK(loaded.ui_language == "en-US");
    NXRPG_CHECK(loaded.default_encoding == TextEncoding::ShiftJis);
    NXRPG_CHECK(loaded.performance.default_cpu_profile == CpuProfile::Boost1581);
    NXRPG_CHECK(loaded.video.integer_scale == true);
    NXRPG_CHECK(loaded.library.max_scan_depth == 3);
    NXRPG_CHECK(loaded.library.sort_order == "title");
    NXRPG_CHECK(!loaded.legacy_warn_on_applet_mode.has_value());

    const auto legacy_sd = sd / "legacy-album-config";
    test::write_bytes(legacy_sd / "config/global.json", R"({"warnOnAppletMode":false})");
    auto legacy = ConfigService::load_global(legacy_sd);
    NXRPG_CHECK(legacy.legacy_warn_on_applet_mode == false);
    legacy.video.show_fps = true;
    NXRPG_CHECK(ConfigService::save_global(legacy_sd, legacy));
    legacy = ConfigService::load_global(legacy_sd);
    NXRPG_CHECK(legacy.video.show_fps && legacy.legacy_warn_on_applet_mode == false);

    PerGameConfig pg;
    pg.display_title = "Custom Title";
    pg.encoding = TextEncoding::Gbk;
    pg.cpu_profile = "boost_1785";
    pg.easyrpg_disable_rtp = true;
    NXRPG_CHECK(ConfigService::save_per_game(sd, "sample-rm2k-112233", pg));

    PerGameConfig loaded_pg = ConfigService::load_per_game(sd, "sample-rm2k-112233");
    NXRPG_CHECK(loaded_pg.display_title == "Custom Title");
    NXRPG_CHECK(loaded_pg.encoding == TextEncoding::Gbk);
    NXRPG_CHECK(loaded_pg.cpu_profile == "boost_1785");
    NXRPG_CHECK(loaded_pg.easyrpg_disable_rtp == true);
  }

  // Controller changes are retained across reloads; reset removes only the override.
  {
    const auto controller_sd = sd / "controller-test";
    constexpr std::string_view id = "controller-mv";
    const auto global_path = controller_sd / "config/global.json";
    const auto game_path = controller_sd / "config/games/controller-mv.json";
    nxrpg::test::write_bytes(global_path, R"({"input":{"exitCombo":["L","R","MINUS"]}})");
    auto global = ConfigService::load_global(controller_sd);
    NXRPG_CHECK(global.input.menu == "X" && !global.input.swap_confirm_cancel);
    NXRPG_CHECK(global.input.exit_combo == (std::vector<std::string>{"L", "R", "MINUS"}));
    global.input.menu = "ZR";
    global.input.page_up = "ZL";
    global.input.page_down = "RSTICK";
    global.input.auxiliary = "LSTICK";
    NXRPG_CHECK(ConfigService::save_global(controller_sd, global));

    PerGameConfig config;
    config.controller.menu = "Y";
    config.controller.auxiliary = "X";
    config.controller.exit_combo = std::vector<std::string>{"ZL", "ZR"};
    NXRPG_CHECK(ConfigService::save_per_game(controller_sd, id, config));
    DetectedGame game;
    game.id = id;
    game.engine = EngineKind::Rmmv;
    auto build = [&] { return ConfigMerger::build_launch_manifest(game, global_path, game_path, "controller"); };
    auto manifest = build();
    NXRPG_CHECK(manifest.input.menu == "Y" && manifest.input.auxiliary == "X");
    NXRPG_CHECK(manifest.input.page_up == "ZL" && manifest.input.page_down == "RSTICK");
    NXRPG_CHECK(manifest.input.exit_combo == (std::vector<std::string>{"ZL", "ZR"}));

    auto reloaded = ConfigService::load_per_game(controller_sd, id);
    NXRPG_CHECK(reloaded.controller.menu == "Y" && reloaded.controller.auxiliary == "X" &&
                reloaded.controller.exit_combo == config.controller.exit_combo);
    reloaded.controller.menu.reset();
    reloaded.controller.exit_combo.reset();
    NXRPG_CHECK(ConfigService::save_per_game(controller_sd, id, reloaded));
    reloaded = ConfigService::load_per_game(controller_sd, id);
    NXRPG_CHECK(!reloaded.controller.menu && !reloaded.controller.exit_combo && reloaded.controller.auxiliary == "X");

    global = ConfigService::load_global(controller_sd);
    NXRPG_CHECK(global.input.menu == "ZR" && global.input.auxiliary == "LSTICK");
    global.input.menu = "MINUS";
    global.input.exit_combo = {"LSTICK", "RSTICK"};
    NXRPG_CHECK(ConfigService::save_global(controller_sd, global));
    manifest = build();
    NXRPG_CHECK(manifest.input.menu == "MINUS" && manifest.input.auxiliary == "X");
    NXRPG_CHECK(manifest.input.exit_combo == (std::vector<std::string>{"LSTICK", "RSTICK"}));
  }

  // 2. LibraryService full scan + cache persistence + incremental refresh
  {
    const auto g1 = sd / "games/SampleMV";
    nxrpg::test::write_bytes(g1 / "www/index.html", "<script src=main.js></script>");
    nxrpg::test::write_bytes(g1 / "www/js/rpg_core.js", "// mv");
    nxrpg::test::write_bytes(g1 / "www/data/System.json", R"({"gameTitle":"Alpha MV"})");
    nxrpg::test::write_bytes(g1 / "www/img/titles1/Title.png", "PNG");

    const auto g2 = sd / "games/Sample2K";
    nxrpg::test::write_bytes(g2 / "RPG_RT.ldb", "\x0B" "LcfDataBase\x00");
    nxrpg::test::write_bytes(g2 / "RPG_RT.lmt", "\x0A" "LcfMapTree");
    nxrpg::test::write_bytes(g2 / "RPG_RT.ini", "[RPG_RT]\r\nGameTitle=Beta 2K\r\n");

    LibraryService svc(sd);
    auto first = svc.load_or_refresh_entries(false);
    NXRPG_CHECK(first.size() == 2);
    NXRPG_CHECK(std::filesystem::is_regular_file(sd / "cache/library.json"));

    std::string mv_id;
    std::string k2_id;
    for (const auto& e : first) {
      if (e.game.engine == EngineKind::Rmmv) mv_id = e.game.id;
      if (e.game.engine == EngineKind::Rm2k) k2_id = e.game.id;
    }
    NXRPG_CHECK(!mv_id.empty() && !k2_id.empty());

    NXRPG_CHECK(svc.toggle_favorite(mv_id));
    NXRPG_CHECK(svc.record_play_session(mv_id, 1732440000ULL, 120));

    // Incremental refresh should preserve favorite & play stats and keep both games
    auto second = svc.load_or_refresh_entries(false);
    NXRPG_CHECK(second.size() == 2);
    for (const auto& e : second) {
      if (e.game.id == mv_id) {
        NXRPG_CHECK(e.favorite == true);
        NXRPG_CHECK(e.last_played_at == 1732440000ULL);
        NXRPG_CHECK(e.play_time_seconds == 120);
        auto thumb = svc.ensure_cover_thumbnail(e.game);
        NXRPG_CHECK(!thumb.empty());
      }
    }
  }

  // Library filters combine title, favorite, engine and the recent tab's eligibility.
  {
    views::GameGridFilterState filters;
    LibraryEntry entry;
    entry.game.id = "folder-name";
    entry.game.title = "RPG 废都物语 Chronicle";
    entry.game.engine = EngineKind::Rmmv;
    NXRPG_CHECK(filters.matches(entry, false));
    NXRPG_CHECK(!filters.matches(entry, true));

    filters.title_query = "rpg 废都";
    NXRPG_CHECK(filters.matches(entry, false));
    filters.title_query = "物语 cHRON";
    NXRPG_CHECK(filters.matches(entry, false));
    filters.title_query = "folder-name";
    NXRPG_CHECK(!filters.matches(entry, false));  // Search visible titles, not folder IDs.
    filters.title_query = "物語";
    NXRPG_CHECK(!filters.matches(entry, false));  // No implicit simplified/traditional conversion.

    filters.title_query = "都物语";
    filters.engine = EngineKind::Rmmv;
    filters.favorites_only = true;
    entry.last_played_at = 1;
    NXRPG_CHECK(!filters.matches(entry, true));  // Played, but not a favorite.
    entry.favorite = true;
    entry.last_played_at = 0;
    NXRPG_CHECK(filters.matches(entry, true));  // Favorites are eligible even if never played.
    filters.engine = EngineKind::Rm2k;
    NXRPG_CHECK(!filters.matches(entry, false));

    NXRPG_CHECK(filters.is_filtered());
    filters.clear();
    NXRPG_CHECK(!filters.is_filtered());
    NXRPG_CHECK(filters.matches(entry, true));
    entry.favorite = false;
    NXRPG_CHECK(!filters.matches(entry, true));  // Clearing doesn't change recent-tab semantics.
  }

  // 3. CoreDispatcher precheck & dispatch
  {
    LibraryService svc(sd);
    auto games = svc.load_or_refresh(false);
    DetectedGame mv_game;
    DetectedGame k2_game;
    for (const auto& g : games) {
      if (g.engine == EngineKind::Rmmv) mv_game = g;
      if (g.engine == EngineKind::Rm2k) k2_game = g;
    }

    // Missing core NRO
    auto r1 = CoreDispatcher::precheck(mv_game, MemoryExecutionMode::ApplicationFullRam, sd);
    NXRPG_CHECK(r1.status == LaunchPrecheckStatus::ErrorCoreNroMissing);

    // Create dummy core NROs
    nxrpg::test::write_bytes(sd / "cores/nxjs-mvz.nro", "NRO0");
    NXRPG_CHECK(CoreDispatcher::precheck(mv_game, MemoryExecutionMode::ApplicationFullRam, sd).status == LaunchPrecheckStatus::ErrorCoreNroMissing);
    nxrpg::test::write_bytes(sd / "cores/jsc-mvz.nro", "NRO0");
    nxrpg::test::write_bytes(sd / "cores/easyrpg.nro", "NRO0");

    const auto applet = MemoryExecutionMode::AppletRestrictedRam;
    const auto full = MemoryExecutionMode::ApplicationFullRam;
    const auto ready = LaunchPrecheckStatus::Ready;
    const auto requires_full = LaunchPrecheckStatus::ErrorFullMemoryRequired;

    // JSC requires full memory even with Canvas2D.
    NXRPG_CHECK(CoreDispatcher::precheck(mv_game, applet, sd).status == requires_full);
    auto mv_cfg = ConfigService::load_per_game(sd, mv_game.id);
    mv_cfg.mvz_renderer = "canvas2d";
    NXRPG_CHECK(ConfigService::save_per_game(sd, mv_game.id, mv_cfg));
    NXRPG_CHECK(CoreDispatcher::precheck(mv_game, applet, sd).status == requires_full);
    mv_cfg.mvz_renderer = "webgl2";
    NXRPG_CHECK(ConfigService::save_per_game(sd, mv_game.id, mv_cfg));
    NXRPG_CHECK(CoreDispatcher::precheck(mv_game, applet, sd).status == requires_full);
    NXRPG_CHECK(CoreDispatcher::precheck(mv_game, full, sd).status == ready);

    const auto mz_path = sd / "games/SampleMZ";
    nxrpg::test::write_bytes(mz_path / "js/rmmz_core.js", "// mz");
    nxrpg::test::write_bytes(mz_path / "data/System.json", R"({"gameTitle":"Sample MZ"})");
    const auto mz_game = EngineDetector::inspect_directory(mz_path);
    NXRPG_CHECK(mz_game && mz_game->engine == EngineKind::Rmmz);
    if (mz_game) {
      NXRPG_CHECK(CoreDispatcher::precheck(*mz_game, applet, sd).status == requires_full);
      NXRPG_CHECK(CoreDispatcher::precheck(*mz_game, full, sd).status == LaunchPrecheckStatus::ErrorMissingEntry);
      nxrpg::test::write_bytes(mz_path / "INDEX.HTML", "<script src=main.js></script>");
      NXRPG_CHECK(CoreDispatcher::precheck(*mz_game, full, sd).status == ready);
      NXRPG_CHECK(CoreDispatcher::dispatch(*mz_game, sd, false));
      auto mz_manifest = LaunchManifest::load_from_file(sd / "runtime/launch.json");
      NXRPG_CHECK(mz_manifest && mz_manifest->game.engine == EngineKind::Rmmz && mz_manifest->game.core == CoreKind::JscMvz);
    }

    nxrpg::test::write_bytes(sd / "cores/mkxp-z.nro", "NRO0");
    const auto vx_path = sd / "games/SampleVX";
    nxrpg::test::write_bytes(vx_path / "Game.ini", "[Game]\nLibrary=RGSS202E.dll\nTitle=Test VX\n");
    nxrpg::test::write_bytes(vx_path / "Data/Scripts.rvdata", "scripts");
    const auto vx_game = EngineDetector::inspect_directory(vx_path);
    NXRPG_CHECK(vx_game && vx_game->engine == EngineKind::Rmvx);
    if (vx_game) NXRPG_CHECK(CoreDispatcher::precheck(*vx_game, applet, sd).status == ready);

    // RM2k missing shared RTP warning when needs_rtp == true and rtp/rm2000 only has .gitkeep
    nxrpg::test::write_bytes(sd / "rtp/rm2000/.gitkeep", "");
    auto r4 = CoreDispatcher::precheck(k2_game, MemoryExecutionMode::AppletRestrictedRam, sd);
    NXRPG_CHECK(r4.status == LaunchPrecheckStatus::WarnMissingSharedRtp);

    // A launcher executable alone contains no RTP resources.
    nxrpg::test::write_bytes(sd / "rtp/rm2000/RPG_RT.exe", "dummy");
    NXRPG_CHECK(CoreDispatcher::precheck(k2_game, full, sd).status == LaunchPrecheckStatus::WarnMissingSharedRtp);
    nxrpg::test::write_bytes(sd / "rtp/rm2000/Standard/CharSet/Hero.png", "sprite");
    nxrpg::test::write_bytes(sd / "fonts/Shared.TTF", "font");
    NXRPG_CHECK(CoreDispatcher::dispatch(k2_game, sd, false));
    const auto shared = LaunchManifest::load_from_file(sd / "runtime/launch.json");
    NXRPG_CHECK(shared && shared->assets.rtp_path == (sd / "rtp/rm2000/Standard").generic_string());
    NXRPG_CHECK(shared && shared->assets.fallback_font_path == (sd / "fonts/Shared.TTF").generic_string());
    auto legacy = k2_game;
    legacy.engine = EngineKind::Rm2k3;
    legacy.needs_rtp = false;
    NXRPG_CHECK(CoreDispatcher::precheck(legacy, full, sd).status == ready);
    auto custom = mv_game;
    custom.id = "override-test";
    const auto cfg = sd / "config/games/override-test.json";
    nxrpg::test::write_bytes(cfg, R"({"engineOverride":"rmvxa","execNameOverride":"Story"})");
    NXRPG_CHECK(CoreDispatcher::precheck(custom, full, sd).status == LaunchPrecheckStatus::ErrorMissingEntry);
    nxrpg::test::write_bytes(std::filesystem::path(custom.game_path) / "Story.rgss3a", "archive");
    NXRPG_CHECK(CoreDispatcher::precheck(custom, full, sd).status == ready);
    NXRPG_CHECK(CoreDispatcher::dispatch(custom, sd, false));
    const auto ace = LaunchManifest::load_from_file(sd / "runtime/launch.json");
    NXRPG_CHECK(ace && ace->game.core == CoreKind::MkxpZ && ace->game.content_root == custom.game_path);
    nxrpg::test::write_bytes(cfg, R"({"engineOverride":"rmxp"})");
    nxrpg::test::write_bytes(std::filesystem::path(custom.game_path) / "data/SCRIPTS.rxdata", "scripts");
    NXRPG_CHECK(CoreDispatcher::precheck(custom, full, sd).status == ready);
    std::filesystem::create_directory(sd / "runtime/active_session.json.tmp");
    NXRPG_CHECK(!CoreDispatcher::dispatch(custom, sd, false));
    std::filesystem::remove(sd / "runtime/active_session.json.tmp");
    auto r5 = CoreDispatcher::precheck(k2_game, MemoryExecutionMode::AppletRestrictedRam, sd);
    NXRPG_CHECK(r5.status == LaunchPrecheckStatus::Ready);

    // Dispatch writes runtime/launch.json, runtime/active_session.json, and updates lastSelectedGameId
    NXRPG_CHECK(CoreDispatcher::dispatch(mv_game, sd, false));
    auto manifest = LaunchManifest::load_from_file(sd / "runtime/launch.json");
    NXRPG_CHECK(manifest.has_value());
    if (manifest) {
      NXRPG_CHECK(manifest->game.id == mv_game.id);
      NXRPG_CHECK(manifest->game.core == CoreKind::JscMvz);
      NXRPG_CHECK(manifest->runtime.cpu_profile == CpuProfile::Boost1581);
      // Per-game run log contract: logPath points into logs/games/<id>.log
      NXRPG_CHECK(manifest->log_path == (sd / "logs/games" / (mv_game.id + ".log")).generic_string() ||
                  manifest->log_path ==
                      paths::game_log_path(mv_game.id));
    }
    NXRPG_CHECK(std::filesystem::is_regular_file(sd / "runtime/active_session.json"));
    NXRPG_CHECK(LauncherApp::report_unreturned_session(sd));
    NXRPG_CHECK(std::filesystem::is_regular_file(sd / "runtime/active_session.json"));

    // Simulate returning via `--from-core`.
    std::string returned_game_id;
    NXRPG_CHECK(LauncherApp::finalize_active_session(sd, 9999999999ULL, &returned_game_id));
    NXRPG_CHECK(returned_game_id == mv_game.id);
    NXRPG_CHECK(!std::filesystem::exists(sd / "runtime/active_session.json"));
    NXRPG_CHECK(!LauncherApp::report_unreturned_session(sd));

    GlobalConfig updated = ConfigService::load_global(sd);
    NXRPG_CHECK(updated.library.last_selected_game_id == mv_game.id);

    // Regression: dispatch must succeed on a REWRITE of launch.json too
    // (Horizon fsdev rename() does not clobber; write_file_atomic removes first).
    NXRPG_CHECK(CoreDispatcher::dispatch(mv_game, sd, false));
    NXRPG_CHECK(CoreDispatcher::dispatch(mv_game, sd, false));
    auto manifest2 = LaunchManifest::load_from_file(sd / "runtime/launch.json");
    NXRPG_CHECK(manifest2.has_value());
  }

  // 4b. Default cpu_profile is system_default (never touches clkrst)
  {
    GlobalConfig def;
    NXRPG_CHECK(def.performance.default_cpu_profile == CpuProfile::SystemDefault);
    NXRPG_CHECK(to_string(CpuProfile::SystemDefault) == "system_default");
    auto parsed = parse_cpu_profile("system_default");
    NXRPG_CHECK(parsed.has_value() && *parsed == CpuProfile::SystemDefault);
    LaunchManifest m;
    NXRPG_CHECK(m.runtime.cpu_profile == CpuProfile::SystemDefault);
  }

  // 4. EnvironmentDoctor checks, .tmp cleanup & [nx.rpg][FATAL] parser
  {
    nxrpg::test::write_bytes(sd / "saves/demo/slot.json.tmp", "recovery");
    nxrpg::test::write_bytes(sd / "runtime/stale.json.tmp", "partial");
    // Per-game run log: logs/games/<id>.log (manifest logPath target)
    nxrpg::test::write_bytes(
        sd / "logs/games/touhou-xp-91b2.log",
        "info line 1\n[nx.rpg][FATAL][core=mkxp-z][game=touhou-xp-91b2][code=SCRIPT_ERR] NoMethodError: foo\n");

    auto items = EnvironmentDoctor::run_all_checks(MemoryExecutionMode::AppletRestrictedRam, sd);
    NXRPG_CHECK(!items.empty());
    NXRPG_CHECK(!std::filesystem::exists(sd / "runtime/stale.json.tmp"));
    NXRPG_CHECK(std::filesystem::exists(sd / "saves/demo/slot.json.tmp"));

    bool saw_applet_warn = false;
    bool saw_fatal_err = false;
    for (const auto& it : items) {
      if (it.component == "Memory Mode" && it.severity == DiagnosticItem::Severity::Warning) {
        saw_applet_warn = true;
      }
      if (it.component == "Game Log: touhou-xp-91b2" && it.severity == DiagnosticItem::Severity::Error) {
        saw_fatal_err = true;
      }
    }
    NXRPG_CHECK(saw_applet_warn);
    NXRPG_CHECK(saw_fatal_err);

    auto log_sum = EnvironmentDoctor::inspect_last_run_log(sd / "logs/games/touhou-xp-91b2.log");
    NXRPG_CHECK(log_sum.exists && log_sum.has_fatal);
    NXRPG_CHECK(log_sum.fatal_core == "mkxp-z");
    NXRPG_CHECK(log_sum.fatal_game == "touhou-xp-91b2");
    NXRPG_CHECK(log_sum.fatal_code == "SCRIPT_ERR");
    NXRPG_CHECK(log_sum.fatal_message == "NoMethodError: foo");

    // A later session supersedes errors from the same game's previous run.
    const auto history = sd / "runtime/history.log";
    const std::string old_error = "[nx.rpg][FATAL][core=mkxp-z][game=old][code=SCRIPT_ERR] old\n";
    for (const char* banner : {"---- mkxp-z session start (game=new) ----",
                               "[nx.rpg] easyrpg session start game=new",
                               "[INFO] jsc-mvz session start game=new engine=rmmz",
                               "[2026-12-11T21:18:05.526Z] [INFO] nxjs-mvz session start game=new engine=rmmv"}) {
      nxrpg::test::write_bytes(history, old_error + banner + "\nRTP missing" + std::string(455, '\0') + "\r\nOK\n");
      const auto current = EnvironmentDoctor::inspect_last_run_log(history, 2);
      NXRPG_CHECK(current.exists && !current.has_fatal && current.fatal_message.empty());
      NXRPG_CHECK(current.tail_lines.size() == 2 && current.tail_lines.front() == "RTP missing");
    }
    nxrpg::test::write_bytes(history, "[2026-12-11T21:18:48.934Z] [FATAL][core=nxjs-mvz][game=new][code=JS_ERR] error [map]\n");
    const auto legacy = EnvironmentDoctor::inspect_last_run_log(history, 0);
    NXRPG_CHECK(legacy.has_fatal && legacy.fatal_game == "new" && legacy.fatal_code == "JS_ERR");
    NXRPG_CHECK(legacy.fatal_message == "error [map]" && legacy.tail_lines.empty());

    nxrpg::test::write_bytes(history, "[FATAL][core=jsc-mvz][game=new][code=JS_ERR] fixture error\n");
    const auto jsc_log = EnvironmentDoctor::inspect_last_run_log(history, 0);
    NXRPG_CHECK(jsc_log.has_fatal && jsc_log.fatal_core == "jsc-mvz" && jsc_log.fatal_message == "fixture error");

    // list_game_logs / most_recent_game_log on the per-game logs dir
    auto logs = EnvironmentDoctor::list_game_logs(sd / "logs/games");
    NXRPG_CHECK(logs.size() == 1);
    NXRPG_CHECK(!logs.empty() && logs[0].first == "touhou-xp-91b2");
    auto recent = EnvironmentDoctor::most_recent_game_log(sd / "logs/games");
    NXRPG_CHECK(recent.has_value());
    NXRPG_CHECK(!recent || recent->filename() == "touhou-xp-91b2.log");
  }

  // 5. I18nService & BootContext
  {
    I18nService i18n;
    NXRPG_CHECK(i18n.load_from_directory(NXRPG_I18N_DIR, "zh-CN"));
    NXRPG_CHECK(!i18n.translate("tabs.library").empty());
    NXRPG_CHECK(i18n.translate("settings.cpu_inherit") == "继承全局");
    NXRPG_CHECK(i18n.translate("settings.cpu_follow_system") == "跟随系统");
    NXRPG_CHECK(i18n.translate("missing.key", "fallback") == "fallback");
    NXRPG_CHECK(i18n.load_from_directory(NXRPG_I18N_DIR, "en-US"));
    NXRPG_CHECK(i18n.translate("settings.cpu_inherit") == "Inherit Global");
    NXRPG_CHECK(i18n.translate("settings.cpu_follow_system") == "Follow System");

    const char* argv[] = {"nx.rpg.nro", "--from-core", "--simulate-applet", "--sd-root", "/tmp/nx"};
    BootContext ctx = LauncherApp::parse_boot_context(5, argv);
    NXRPG_CHECK(ctx.returned_from_core);
    NXRPG_CHECK(ctx.memory_mode == MemoryExecutionMode::AppletRestrictedRam);
    NXRPG_CHECK(ctx.needs_full_memory_guide());
    NXRPG_CHECK(ctx.sd_root == "/tmp/nx");
    NXRPG_CHECK(!LauncherApp::parse_boot_context(1, argv).needs_full_memory_guide());
    ctx.memory_mode = MemoryExecutionMode::ApplicationFullRam;
    NXRPG_CHECK(!ctx.needs_full_memory_guide());
    NXRPG_CHECK(LauncherApp::parse_boot_context(2, argv).returned_from_core);
    NXRPG_CHECK(!LauncherApp::parse_boot_context(2, argv).needs_full_memory_guide());
    const char* failed[] = {"nx.rpg.nro", "--core-load-failed", "--simulate-applet"};
    ctx = LauncherApp::parse_boot_context(3, failed);
    NXRPG_CHECK(ctx.failed_core_load && !ctx.returned_from_core && ctx.needs_full_memory_guide());
  }

  return nxrpg::test::finish();
}

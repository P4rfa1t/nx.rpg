#include "nxrpg/config_merger.hpp"
#include "nxrpg/json.hpp"
#include "nxrpg/launch_manifest.hpp"
#include "nxrpg/paths.hpp"
#include "test_common.hpp"

using namespace nxrpg;

int main() {
  nxrpg::test::TempDir root("config_merger");

  const auto global_cfg = root.path() / "global.json";
  const auto game_cfg = root.path() / "games/touhou-xp.json";

  nxrpg::test::write_bytes(global_cfg, R"({
    "schemaVersion": 1,
    "uiLanguage": "zh-CN",
    "defaultEncoding": "shift_jis",
    "fallbackFontPath": "sdmc:/switch/nx.rpg/fonts/CustomCJK.ttc",
    "warnOnAppletMode": true,
    "performance": { "defaultCpuProfile": "boost_1581" },
    "video": { "scalingMode": "stretch", "integerScale": false, "vsync": true, "showFps": false },
    "input": { "profile": "default", "swapConfirmCancel": true, "enableTouch": true, "exitCombo": ["L", "R", "MINUS"] },
    "library": { "maxScanDepth": 2, "sortOrder": "recent", "lastSelectedGameId": "" }
  })");

  nxrpg::test::write_bytes(game_cfg, R"({
    "schemaVersion": 1,
    "displayTitle": "Override Title",
    "execNameOverride": "CustomExec",
    "encoding": "gbk",
    "rtpOverridePath": "sdmc:/switch/nx.rpg/rtp/custom",
    "performance": { "cpuProfile": "boost_1785" },
    "video": { "scalingMode": "fit", "integerScale": true, "showFps": true },
    "input": { "swapConfirmCancel": false, "analogDash": true, "keyboard": {"ZR":"K", "MINUS":"4", "LSTICK":"M", "RSTICK":"Tab"} },
    "mkxpOptions": {
      "enableWin32ApiStubs": true,
      "solidFonts": true,
      "smoothScaling": 2,
      "frameSkip": true,
      "subImageFix": true
    }
  })");

  DetectedGame game;
  game.id = "touhou-xp-123456";
  game.title = "Raw Title";
  game.engine = EngineKind::Rmxp;
  game.core = CoreKind::MkxpZ;
  game.game_path = "sdmc:/switch/nx.rpg/games/TouhouXP";
  game.content_root = "sdmc:/switch/nx.rpg/games/TouhouXP";
  game.exec_name = "Game";
  game.detected_encoding = TextEncoding::ShiftJis;

  LaunchManifest m = ConfigMerger::build_launch_manifest(game, global_cfg, game_cfg, "sess-42");

  // Verify 3-layer merge priority
  NXRPG_CHECK(m.schema_version == 1);
  NXRPG_CHECK(m.session_id == "sess-42");
  NXRPG_CHECK(m.game.id == "touhou-xp-123456");
  NXRPG_CHECK(m.game.title == "Override Title");
  NXRPG_CHECK(m.game.exec_name == "CustomExec");
  NXRPG_CHECK(m.game.save_path == "sdmc:/switch/nx.rpg/saves/touhou-xp-123456");
  NXRPG_CHECK(m.assets.rtp_path == "sdmc:/switch/nx.rpg/rtp/custom");
  NXRPG_CHECK(m.assets.fallback_font_path == "sdmc:/switch/nx.rpg/fonts/CustomCJK.ttc");
  NXRPG_CHECK(m.runtime.encoding == TextEncoding::Gbk);
  NXRPG_CHECK(m.runtime.rgss_version == 1);
  NXRPG_CHECK(m.runtime.cpu_profile == CpuProfile::Boost1785);
  NXRPG_CHECK(m.video.scaling_mode == ScalingMode::Fit);
  NXRPG_CHECK(m.video.integer_scale == true);
  NXRPG_CHECK(m.video.vsync == true);       // inherited from global
  NXRPG_CHECK(m.video.show_fps == true);    // overridden by per-game
  NXRPG_CHECK(m.input.swap_confirm_cancel == false);  // per-game overrides global's true
  NXRPG_CHECK(m.input.menu == "X" && m.input.page_up == "L" && m.input.page_down == "R");
  NXRPG_CHECK(m.input.auxiliary == "Y");
  NXRPG_CHECK(m.input.analog_dash);
  NXRPG_CHECK(m.input.keyboard.size() == 4 && m.input.keyboard.at("RSTICK") == "Tab");
  NXRPG_CHECK(m.input.exit_combo == (std::vector<std::string>{"L", "R", "MINUS"}));
  NXRPG_CHECK(m.core_options.mkxp.solid_fonts == true);
  NXRPG_CHECK(m.core_options.mkxp.smooth_scaling == 2);
  NXRPG_CHECK(m.core_options.mkxp.frame_skip == true);
  NXRPG_CHECK(m.core_options.mkxp.sub_image_fix == true);

  // Round-trip atomic save & load
  const auto manifest_path = root.path() / "runtime/launch.json";
  NXRPG_CHECK(m.save_to_file_atomic(manifest_path));
  auto loaded = LaunchManifest::load_from_file(manifest_path);
  NXRPG_CHECK(loaded.has_value());
  if (loaded) {
    NXRPG_CHECK(loaded->game.title == m.game.title);
    NXRPG_CHECK(loaded->runtime.encoding == TextEncoding::Gbk);
    NXRPG_CHECK(loaded->runtime.cpu_profile == CpuProfile::Boost1785);
    NXRPG_CHECK(loaded->core_options.mkxp.smooth_scaling == 2);
    NXRPG_CHECK(loaded->input.analog_dash);
    NXRPG_CHECK(loaded->input.keyboard == m.input.keyboard);
    NXRPG_CHECK(loaded->input.exit_combo == m.input.exit_combo);
  }

  // Verify cpuProfile="inherit" keeps global.json's boost_1581, and engineOverride updates core + rgssVersion
  const auto mv_cfg = root.path() / "games/inherit.json";
  nxrpg::test::write_bytes(mv_cfg, R"({
    "schemaVersion": 1,
    "engineOverride": "rmmz",
    "performance": { "cpuProfile": "inherit" }
  })");
  LaunchManifest m2 = ConfigMerger::build_launch_manifest(game, global_cfg, mv_cfg, "sess-43");
  NXRPG_CHECK(m2.game.engine == EngineKind::Rmmz);
  NXRPG_CHECK(m2.game.core == CoreKind::JscMvz);
  NXRPG_CHECK(m2.core_options.mvz.runtime == "jsc-mvz");
  NXRPG_CHECK(m2.core_options.mvz.gfx_backend == "auto");
  NXRPG_CHECK(m2.runtime.rgss_version == 0);
  NXRPG_CHECK(m2.runtime.cpu_profile == CpuProfile::Boost1581);

  auto stale = game;
  stale.engine = EngineKind::Rmmv;
  stale.core = CoreKind::NxjsMvz;
  nxrpg::test::write_bytes(mv_cfg, R"({"mvzOptions":{"runtime":"inherit"}})");
  auto current = ConfigMerger::build_launch_manifest(stale, global_cfg, mv_cfg, "default");
  NXRPG_CHECK(current.game.core == CoreKind::JscMvz);
  nxrpg::test::write_bytes(mv_cfg, R"({"mvzOptions":{"runtime":"nxjs-mvz"}})");
  auto v8Override = ConfigMerger::build_launch_manifest(stale, global_cfg, mv_cfg, "v8Override");
  NXRPG_CHECK(v8Override.game.core == CoreKind::NxjsMvz && v8Override.core_options.mvz.runtime == "nxjs-mvz");
  NXRPG_CHECK(v8Override.game.save_path == current.game.save_path && v8Override.game.id == current.game.id);
  // Explicit JSC and gfxBackend must survive serialization.
  const auto jsc_cfg = root.path() / "games/jsc-mvz.json";
  nxrpg::test::write_bytes(jsc_cfg, R"({
    "schemaVersion": 1,
    "engineOverride": "rmmv",
    "mvzOptions": {
      "runtime": "jsc-mvz",
      "gfxBackend": "gles3",
      "renderer": "webgl2",
      "pretendNwjs": true,
      "maxTextureSize": 4096
    }
  })");
  LaunchManifest m3 = ConfigMerger::build_launch_manifest(game, global_cfg, jsc_cfg, "sess-43b");
  NXRPG_CHECK(m3.game.engine == EngineKind::Rmmv);
  NXRPG_CHECK(m3.game.core == CoreKind::JscMvz);
  NXRPG_CHECK(m3.core_options.mvz.runtime == "jsc-mvz");
  NXRPG_CHECK(m3.core_options.mvz.gfx_backend == "gles3");
  auto m3_rt = LaunchManifest::from_json_string(m3.to_json_string());
  NXRPG_CHECK(m3_rt.has_value());
  if (m3_rt) {
    NXRPG_CHECK(m3_rt->game.core == CoreKind::JscMvz);
    NXRPG_CHECK(m3_rt->core_options.mvz.runtime == "jsc-mvz");
    NXRPG_CHECK(m3_rt->core_options.mvz.gfx_backend == "gles3");
  }

  // Keep valid bindings even if another binding in the same layer is malformed.
  nxrpg::test::write_bytes(global_cfg, R"({"input": {
    "menu": "ZR", "pageUp": "ZL", "pageDown": "PLUS", "auxiliary": "Y",
    "exitCombo": ["ZL", "ZL", "MINUS"]
  }})");
  nxrpg::test::write_bytes(game_cfg, R"({"input": {
    "menu": "Y", "pageDown": "HOME", "auxiliary": "X", "exitCombo": ["PLUS", "PLUS"]
  }})");
  auto updated = ConfigMerger::build_launch_manifest(game, global_cfg, game_cfg, "sess-44");
  NXRPG_CHECK(updated.input.menu == "Y" && updated.input.auxiliary == "X");
  NXRPG_CHECK(updated.input.page_up == "ZL" && updated.input.page_down == "PLUS");
  NXRPG_CHECK(updated.input.exit_combo == (std::vector<std::string>{"ZL", "MINUS"}));
  const auto updated_round_trip = LaunchManifest::from_json_string(updated.to_json_string());
  NXRPG_CHECK(updated_round_trip && updated_round_trip->input.menu == "Y" &&
              updated_round_trip->input.page_up == "ZL" && updated_round_trip->input.page_down == "PLUS" &&
              updated_round_trip->input.auxiliary == "X" &&
              updated_round_trip->input.exit_combo == updated.input.exit_combo);

  // Old version-1 manifests did not specify the four action bindings.
  auto legacy = JsonValue::parse(m.to_json_string());
  legacy->set("input", *JsonValue::parse(R"({
    "profile": "default", "swapConfirmCancel": true, "exitCombo": ["L", "MINUS"]
  })"));
  const auto old = LaunchManifest::from_json_string(legacy->dump());
  NXRPG_CHECK(old && old->input.menu == "X" && old->input.page_up == "L" &&
              old->input.page_down == "R" && old->input.auxiliary == "Y" && old->input.swap_confirm_cancel &&
              old->input.exit_combo == (std::vector<std::string>{"L", "MINUS"}));
  legacy->find_mut("input")->set("exitCombo", *JsonValue::parse(R"(["PLUS", "PLUS"])"));
  NXRPG_CHECK(!LaunchManifest::from_json_string(legacy->dump()));

  return nxrpg::test::finish();
}

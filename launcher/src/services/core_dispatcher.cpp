#include "nxrpg/encoding.hpp"
#include "launcher/services/game_assets.hpp"
#include <fstream>
#include <algorithm>
#include "launcher/services/core_dispatcher.hpp"

#include <chrono>
#include <cstdio>
#include <filesystem>
#include <system_error>

#include "launcher/services/config_service.hpp"
#include "nxrpg/chainload.hpp"
#include "nxrpg/config_merger.hpp"
#include "nxrpg/json.hpp"
#include "nxrpg/logger.hpp"
#include "nxrpg/paths.hpp"

namespace nxrpg::launcher {

namespace {

namespace fs = std::filesystem;

std::string core_filename_for(CoreKind core) {
  switch (core) {
    case CoreKind::EasyRpg:
      return "easyrpg.nro";
    case CoreKind::NxjsMvz:
      return "nxjs-mvz.nro";
    case CoreKind::JscMvz:
      return "jsc-mvz.nro";
    case CoreKind::MkxpZ:
      return "mkxp-z.nro";
    case CoreKind::Unknown:
    default:
      return "";
  }
}

std::string rtp_subdir_for(EngineKind engine) {
  switch (engine) {
    case EngineKind::Rm2k:
      return "rm2000";
    case EngineKind::Rm2k3:
      return "rm2003";
    case EngineKind::Rmxp:
      return "rmxp";
    case EngineKind::Rmvx:
      return "rmvx";
    case EngineKind::Rmvxa:
      return "rmvxa";
    default:
      return "";
  }
}

std::string generate_session_id() {
  auto secs = std::chrono::duration_cast<std::chrono::seconds>(
                  std::chrono::system_clock::now().time_since_epoch())
                  .count();
  char buf[48];
  std::snprintf(buf, sizeof(buf), "nxrpg-%lld", static_cast<long long>(secs));
  return std::string(buf);
}

LaunchManifest effective_manifest(const DetectedGame& game, const fs::path& sd_root) {
  const fs::path global_cfg = sd_root / "config/global.json";
  const fs::path per_game_cfg = sd_root / "config/games" / (game.id + ".json");
  LaunchManifest manifest = ConfigMerger::build_launch_manifest(
      game, global_cfg, per_game_cfg, generate_session_id());

  // Keep relative sd_root paths coherent when running under a custom host/preview root
  if (nxrpg::paths::utf8(sd_root) != paths::kSdRoot) {
    manifest.return_to = nxrpg::paths::utf8((sd_root / "nx.rpg.nro"));
    manifest.log_path = nxrpg::paths::utf8((sd_root / "logs/games" / (manifest.game.id + ".log")));
    manifest.game.save_path = nxrpg::paths::utf8((sd_root / "saves" / manifest.game.id));
    if (!manifest.assets.rtp_path.empty()) {
      std::string rtp_sub = rtp_subdir_for(manifest.game.engine);
      if (!rtp_sub.empty() && manifest.assets.rtp_path == paths::default_rtp_path(manifest.game.engine)) {
        manifest.assets.rtp_path = nxrpg::paths::utf8((sd_root / "rtp" / rtp_sub));
      }
    }
  }

  if (manifest.game.engine != game.engine && !is_mvz_core(manifest.game.core))
    manifest.game.content_root = game.game_path;
  auto& rtp = manifest.assets.rtp_path;
  const auto sub = rtp_subdir_for(manifest.game.engine);
  if (sub.empty() || (manifest.game.core == CoreKind::EasyRpg && manifest.core_options.easyrpg.disable_rtp)) {
    rtp.clear();
  } else {
    const auto standard = sd_root / "rtp" / sub;
    if (rtp.empty()) rtp = nxrpg::paths::utf8(standard);
    auto found = assets::find_rtp(nxrpg::paths::from_utf8(rtp));
    if (found.empty() && nxrpg::paths::from_utf8(rtp) == standard)
      found = assets::find_rtp(nxrpg::paths::from_utf8(manifest.game.content_root) / "RTP");
    if (!found.empty()) rtp = nxrpg::paths::utf8(found);
  }
  auto& font = manifest.assets.fallback_font_path;
  std::error_code ec;
  if (!fs::is_regular_file(nxrpg::paths::from_utf8(font), ec) || !fs::file_size(nxrpg::paths::from_utf8(font), ec) || ec) {
    font = nxrpg::paths::utf8(assets::find_font(sd_root / "fonts"));
  }
  return manifest;
}

std::string missing_entry(const LaunchManifest& m) {
  const fs::path root = nxrpg::paths::from_utf8(m.game.content_root);
  const auto exists = [&](const std::string& rel) {
    std::error_code ec;
    const auto path = paths::resolve_case_insensitive(root, rel);
    return path && fs::is_regular_file(*path, ec);
  };
  if (is_mvz_core(m.game.core)) return exists("index.html") ? "" : "index.html";
  if (m.game.core == CoreKind::EasyRpg) {
    for (const auto* file : {"RPG_RT.ldb", "RPG_RT.lmt"}) if (!exists(file)) return file;
    return {};
  }
  const auto version = m.runtime.rgss_version;
  const auto archive = m.game.exec_name + (version == 3 ? ".rgss3a" : version == 2 ? ".rgss2a" : ".rgssad");
  const std::string standard = version == 3 ? "Data/Scripts.rvdata2" : version == 2 ? "Data/Scripts.rvdata" : "Data/Scripts.rxdata";
  if (exists(archive) || exists(standard)) return {};
  // Let mkxp-z parse custom INI values and legacy encodings itself.
  if (auto ini = paths::resolve_case_insensitive(root, m.game.exec_name + ".ini")) {
    std::ifstream file(*ini, std::ios::binary);
    std::string text(65536, '\0');
    file.read(text.data(), text.size());
    text.resize(file.gcount());
    if (assets::lower(encoding::decode_bom_text(text)).find("scripts") != std::string::npos || !file.eof()) return {};
  }
  return standard + " / " + archive;
}

}  // namespace

LaunchPrecheckResult CoreDispatcher::precheck(
    const DetectedGame& game,
    MemoryExecutionMode memory_mode) {
  return precheck(game, memory_mode, fs::path(paths::kSdRoot));
}

LaunchPrecheckResult CoreDispatcher::precheck(
    const DetectedGame& game,
    MemoryExecutionMode memory_mode,
    const fs::path& sd_root) {
  std::error_code ec;
  if (game.game_path.empty() || !fs::is_directory(nxrpg::paths::from_utf8(game.game_path), ec)) {
    return {LaunchPrecheckStatus::ErrorGamePathMissing,
            "Game directory does not exist: " + game.game_path};
  }

  const auto manifest = effective_manifest(game, sd_root);
  const auto target_core = manifest.game.core;
  std::string core_file = core_filename_for(target_core);
  if (core_file.empty() || !fs::is_regular_file(sd_root / "cores" / core_file, ec)) {
    return {LaunchPrecheckStatus::ErrorCoreNroMissing,
            "Missing core NRO: " + nxrpg::paths::utf8((sd_root / "cores" / core_file))};
  }

  if (memory_mode == MemoryExecutionMode::AppletRestrictedRam && is_mvz_core(target_core)) {
    // The pinned nx.js normally disables WebGL in applet mode. Standard MZ
    // also needs the Effekseer WASM renderer, unlike MV with a 2D fallback.
    if (target_core == CoreKind::JscMvz || manifest.game.engine == EngineKind::Rmmz || manifest.core_options.mvz.renderer == "webgl2") {
      return {LaunchPrecheckStatus::ErrorFullMemoryRequired,
              "The selected game needs full memory for WebGL2 or Effekseer WebAssembly."};
    }
  }

  if (const auto missing = missing_entry(manifest); !missing.empty())
    return {LaunchPrecheckStatus::ErrorMissingEntry, missing};
  LaunchPrecheckResult result;
  if (game.needs_rtp && !manifest.assets.rtp_path.empty() && !assets::is_rtp(manifest.assets.rtp_path))
    result = {LaunchPrecheckStatus::WarnMissingSharedRtp, manifest.assets.rtp_path};
  result.report = check_compatibility(manifest, game.needs_rtp, sd_root);
  return result;
}

CompatibilityReport CoreDispatcher::compatibility(const DetectedGame& game, const fs::path& sd_root, bool force) {
  auto m = effective_manifest(game, sd_root);
  auto report = check_compatibility(m, game.needs_rtp, sd_root, force);
  std::error_code ec;
  auto core = core_filename_for(m.game.core);
  if (!fs::is_regular_file(sd_root / "cores" / core, ec)) report.add(Compatibility::Blocked, "entry", core);
  if (auto missing = missing_entry(m); !missing.empty() && report.status != Compatibility::Blocked)
    report.add(Compatibility::Blocked, "entry", missing);
  report.finish();
  return report;
}

bool CoreDispatcher::dispatch(const DetectedGame& game) {
  return dispatch(game, fs::path(paths::kSdRoot), true);
}

bool CoreDispatcher::dispatch(
    const DetectedGame& game,
    const fs::path& sd_root,
    bool arm_chainload) {
  auto manifest = effective_manifest(game, sd_root);
  const fs::path manifest_path = sd_root / "runtime/launch.json";
  // Cores append to logs/games/<id>.log (manifest logPath); make sure the
  // directory exists before the core's fopen(..., "a") runs.
  std::error_code mk_ec;
  for (const auto& dir : {sd_root / "logs/games", sd_root / "runtime", sd_root / "saves" / manifest.game.id}) {
    fs::create_directories(dir, mk_ec);
    if (mk_ec) {
      NXLOG_ERROR("dispatch", "Cannot prepare %s: %s", nxrpg::paths::utf8(dir).c_str(), mk_ec.message().c_str());
      return false;
    }
  }
  if (!manifest.save_to_file_atomic(manifest_path)) {
    NXLOG_ERROR("dispatch", "failed to write launch manifest: %s",
                nxrpg::paths::utf8(manifest_path).c_str());
    return false;
  }
  NXLOG_INFO("dispatch",
             "game=%s engine=%s core=%s session=%s manifest=%s",
             manifest.game.id.c_str(),
             std::string(to_string(manifest.game.engine)).c_str(),
             std::string(to_string(manifest.game.core)).c_str(),
             manifest.session_id.c_str(),
             nxrpg::paths::utf8(manifest_path).c_str());

  (void)ConfigService::update_last_selected_game(sd_root, game.id);

  // Record launch start timestamp so `--from-core` updates playTimeSeconds accurately
  {
    auto now_secs = std::chrono::duration_cast<std::chrono::seconds>(
                        std::chrono::system_clock::now().time_since_epoch())
                        .count();
    JsonValue sess = JsonValue::make_object();
    sess.set("gameId", manifest.game.id);
    sess.set("startedAt", static_cast<std::int64_t>(now_secs > 0 ? now_secs : 0));
    if (!paths::write_file_atomic(sd_root / "runtime/active_session.json", sess.dump(false))) {
      NXLOG_ERROR("dispatch", "Cannot write runtime/active_session.json");
      return false;
    }
  }

  if (!arm_chainload) {
    NXLOG_DEBUG("dispatch", "dry-run dispatch complete (chainload not armed)");
    return true;
  }
  if (Chainloader::schedule_core_launch(manifest)) {
    NXLOG_INFO("dispatch", "chainload armed: %s",
               paths::core_nro_path(manifest.game.core).c_str());
    return true;
  }
  NXLOG_ERROR("dispatch", "chainload scheduling failed for game=%s",
              manifest.game.id.c_str());
  return false;
}

}  // namespace nxrpg::launcher

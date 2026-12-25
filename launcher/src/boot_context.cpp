#include "launcher/app.hpp"

#include <chrono>
#include <fstream>
#include <iterator>
#include <optional>
#include <string_view>
#include <system_error>

#include "launcher/services/library_service.hpp"
#include "nxrpg/json.hpp"
#include "nxrpg/logger.hpp"

#if defined(__SWITCH__) || defined(NINTENDO_SWITCH)
#include <switch.h>
#endif

namespace nxrpg::launcher {

BootContext LauncherApp::parse_boot_context(int argc, const char* const* argv) {
  BootContext ctx;

#if defined(__SWITCH__) || defined(NINTENDO_SWITCH)
  AppletType at = appletGetAppletType();
  if (at == AppletType_Application || at == AppletType_SystemApplication) {
    ctx.memory_mode = MemoryExecutionMode::ApplicationFullRam;
  } else {
    ctx.memory_mode = MemoryExecutionMode::AppletRestrictedRam;
  }
#else
  ctx.memory_mode = MemoryExecutionMode::HostDesktop;
#endif

  if (!argv || argc <= 1) {
    return ctx;
  }

  for (int i = 1; i < argc; ++i) {
    if (!argv[i]) continue;
    std::string_view arg(argv[i]);
    if (arg == "--from-core") {
      ctx.returned_from_core = true;
    } else if (arg == "--core-load-failed") {
      ctx.failed_core_load = true;
#if !defined(__SWITCH__) && !defined(NINTENDO_SWITCH)
    } else if (arg == "--simulate-applet") {
      ctx.memory_mode = MemoryExecutionMode::AppletRestrictedRam;
#endif
    } else if (arg == "--sd-root" && i + 1 < argc && argv[i + 1]) {
      ctx.sd_root = argv[++i];
    } else if (arg.rfind("--sd-root=", 0) == 0 && arg.size() > 10) {
      ctx.sd_root = std::string(arg.substr(10));
    }
  }

  return ctx;
}

namespace {
struct ActiveSession {
  std::string game_id;
  std::int64_t started_at;
};

std::optional<ActiveSession> read_active_session(const std::filesystem::path& sd_root,
                                                 bool consume) {
  namespace fs = std::filesystem;
  std::error_code ec;
  const auto session_file = sd_root / "runtime/active_session.json";
  if (!fs::is_regular_file(session_file, ec)) return std::nullopt;

  std::ifstream ifs(session_file, std::ios::binary);
  if (!ifs) return std::nullopt;
  std::string content((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
  ifs.close();
  if (consume) fs::remove(session_file, ec);

  const auto parsed = JsonValue::parse(content);
  if (!parsed || !parsed->is_object()) return std::nullopt;
  const auto* game = parsed->find("gameId");
  const auto* started = parsed->find("startedAt");
  const auto* id = game ? game->as_string() : nullptr;
  if (!id || id->empty() || id->find_first_of("/\\:\r\n") != std::string::npos ||
      id->find('\0') != std::string::npos || *id == "." || *id == "..") return std::nullopt;
  return ActiveSession{*id, started ? started->as_int64().value_or(0) : 0};
}
}  // namespace

bool LauncherApp::report_unreturned_session(const std::filesystem::path& sd_root) {
  const auto session = read_active_session(sd_root, false);
  if (!session || session->started_at <= 0) return false;
  NXLOG_INFO("session", "core return not observed: game=%s startedAt=%lld",
             session->game_id.c_str(), static_cast<long long>(session->started_at));
  return true;
}

bool LauncherApp::finalize_active_session(
    const std::filesystem::path& sd_root,
    std::uint64_t now_epoch,
    std::string* returned_game_id) {
  if (returned_game_id) returned_game_id->clear();
  const auto session = read_active_session(sd_root, true);
  if (!session) return false;
  if (returned_game_id) *returned_game_id = session->game_id;
  if (session->started_at <= 0) return false;

  if (now_epoch == 0) {
    auto secs = std::chrono::duration_cast<std::chrono::seconds>(
                    std::chrono::system_clock::now().time_since_epoch())
                    .count();
    now_epoch = secs > 0 ? static_cast<std::uint64_t>(secs) : 0;
  }

  std::uint64_t start_u = static_cast<std::uint64_t>(session->started_at);
  std::uint64_t elapsed = (now_epoch > start_u) ? (now_epoch - start_u) : 0;
  if (elapsed > 24ULL * 3600ULL) {
    NXLOG_WARN("session", "elapsed %llu s exceeds 24h cap (RTC jump?), recording 0",
               static_cast<unsigned long long>(elapsed));
    elapsed = 0;
  }

  LibraryService lib(sd_root);
  const bool ok = lib.record_play_session(session->game_id, now_epoch, elapsed);
  NXLOG_INFO("session", "game=%s played %llu s -> %s",
             session->game_id.c_str(), static_cast<unsigned long long>(elapsed),
             ok ? "recorded" : "NOT recorded");
  return ok;
}

}  // namespace nxrpg::launcher

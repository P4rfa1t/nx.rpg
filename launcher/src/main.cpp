#include "launcher/app.hpp"

#include <string>

#include "nxrpg/logger.hpp"

#if defined(__SWITCH__) || defined(NINTENDO_SWITCH)
#include <switch.h>
#include <unistd.h>

#include "launcher/views/full_memory_guide.hpp"

namespace {

// Keep these sessions alive until the frontend has joined its transfer workers.
class SwitchServices {
 public:
  explicit SwitchServices(bool full_memory) {
    locked_exit_ = R_SUCCEEDED(appletLockExit());
    romfs_ = R_SUCCEEDED(romfsInit());
    fonts_ = R_SUCCEEDED(plInitialize(PlServiceType_User));
    if (!full_memory) return;
    network_ = R_SUCCEEDED(nifmInitialize(NifmServiceType_User));
    auto config = *socketGetDefaultInitConfig();
    config.num_bsd_sessions = 12;
    config.sb_efficiency = 8;
    sockets_ = R_SUCCEEDED(socketInitialize(&config));
    if (sockets_) nxlink_ = nxlinkStdio();
    nxrpg::Logger::instance().set_stderr_mirror(nxlink_ >= 0);
  }

  ~SwitchServices() {
    if (nxlink_ >= 0) close(nxlink_);
    if (sockets_) socketExit();
    if (network_) nifmExit();
    if (fonts_) plExit();
    if (romfs_) romfsExit();
    if (locked_exit_) appletUnlockExit();
  }

 private:
  int nxlink_ = -1;
  bool locked_exit_ = false;
  bool romfs_ = false;
  bool fonts_ = false;
  bool network_ = false;
  bool sockets_ = false;
};

}  // namespace
#endif

int main(int argc, char* argv[]) {
  const auto ctx = nxrpg::launcher::LauncherApp::parse_boot_context(argc, argv);
#if defined(__SWITCH__) || defined(NINTENDO_SWITCH)
  const bool blocked = ctx.needs_full_memory_guide();
  SwitchServices services(!blocked);
  // Album stays isolated; only explicit shortcut confirmation may register SD content.
  if (blocked) return nxrpg::launcher::views::run_switch_full_memory_guide();
#endif

  nxrpg::Logger& logger = nxrpg::Logger::instance();
  if (!logger.open_file(ctx.sd_path() / "logs/launcher.log")) {
    // No writable SD root (e.g. host smoke run) — stderr-only logging.
    logger.set_stderr_mirror(true);
  }
  NXLOG_INFO("boot", "nx.rpg launcher starting");

  nxrpg::launcher::LauncherApp app;
  int rc = app.run(ctx);

  NXLOG_INFO("boot", std::string("nx.rpg launcher exiting with code ").append(std::to_string(rc)).c_str());
  return rc;
}

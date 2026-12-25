#include <cstdio>
#include <filesystem>
#include <string>

#include "jsc_mvz/gfx_backend.hpp"
#include "jsc_mvz/js_engine.hpp"
#include "jsc_mvz/memory_pool.hpp"
#include "jsc_mvz/recoverable_save.hpp"
#include "jsc_mvz/ring_queue.hpp"
#include "nxrpg/chainload.hpp"
#include "nxrpg/launch_manifest.hpp"
#include "nxrpg/paths.hpp"

int main(int argc, char** argv) {
  using namespace nxrpg;
  using namespace nxrpg::jsc_mvz;

  const auto manifest_arg = parse_manifest_arg(argc, argv);
  const std::filesystem::path manifest_path =
      manifest_arg ? paths::from_utf8(*manifest_arg) : paths::from_utf8(paths::kLaunchManifest);

  const auto manifest = LaunchManifest::load_from_file(manifest_path);
  if (!manifest) {
    std::fprintf(stderr, "[jsc-mvz] Failed to load launch manifest: %s\n",
                 paths::utf8(manifest_path).c_str());
    return 1;
  }

  RecoverableSaveStore saves(paths::from_utf8(manifest->game.save_path));
  const auto recovery = saves.recover_all();

  WorkerPool workers({.worker_count = 2, .job_queue_capacity = 256, .completion_queue_capacity = 256});
  workers.start();

  auto gfx = create_null_gfx_backend();
  gfx->initialize(1280, 720, manifest->video.vsync);

  auto js = create_stub_js_engine();
  JsEngineConfig js_cfg;
  js_cfg.kind = JsEngineKind::StubHost;
  js->initialize(js_cfg);

  std::fprintf(stdout,
               "[INFO] jsc-mvz session start game=%s engine=%s gfx=%s recovered_tmp=%u restored_bak=%u\n",
               manifest->game.id.c_str(),
               std::string(to_string(manifest->game.engine)).c_str(),
               manifest->core_options.mvz.gfx_backend.c_str(),
               recovery.recovered_from_tmp,
               recovery.restored_from_backup);

  // Ordered shutdown: stop accepting background work, drain workers, release JS & GFX, then return.
  workers.stop_and_drain();
  js->shutdown();
  gfx->shutdown();

  if (!manifest->return_to.empty()) {
    (void)Chainloader::schedule_return_to_launcher(manifest->return_to);
  }
  return 0;
}

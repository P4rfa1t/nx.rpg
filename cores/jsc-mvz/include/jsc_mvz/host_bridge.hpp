#pragma once

#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>

#include "jsc_mvz/audio_engine.hpp"
#include "jsc_mvz/canvas2d.hpp"
#include "jsc_mvz/gfx_backend.hpp"
#include "jsc_mvz/image_decoder.hpp"
#include "jsc_mvz/js_engine.hpp"
#include "jsc_mvz/memory_pool.hpp"
#include "jsc_mvz/recoverable_save.hpp"
#include "jsc_mvz/ring_queue.hpp"
#include "jsc_mvz/window_input.hpp"

namespace nxrpg::jsc_mvz {

struct HostBridgeConfig {
  std::filesystem::path content_root;
  std::filesystem::path save_root;
  std::filesystem::path log_path;
  std::string return_to_nro;
};

struct HostBridgeSubsystems {
  IsolatedPixelPool* pixel_pool = nullptr;
  WorkerPool* workers = nullptr;
  IGfxBackend* gfx = nullptr;
  IImageDecoder* image_decoder = nullptr;
  FontRegistry* fonts = nullptr;
  IAudioEngine* audio = nullptr;
  IWindowInput* window = nullptr;
  RecoverableSaveStore* saves = nullptr;
};

/// Decoupled host binding bridge between `cores/nxjs-mvz/shim/` (via `IJsEngine`)
/// and the Horizon C++20 subsystems. Enforces read-only game directory access, routes
/// all saves through `RecoverableSaveStore`, and exposes Canvas2D/Wuffs/Audio/Input/Metrics.
class ShimHostBridge {
 public:
  ShimHostBridge(HostBridgeConfig config, HostBridgeSubsystems subsystems);
  ~ShimHostBridge();

  ShimHostBridge(const ShimHostBridge&) = delete;
  ShimHostBridge& operator=(const ShimHostBridge&) = delete;

  /// Registers all host bindings (`fs.*`, `canvas.*`, `image.*`, `audio.*`, `input.*`, `runtime.*`) on `engine`.
  bool attach(IJsEngine& engine);

  /// Formats a single-line `[PERF]` JSON metrics snapshot for A/B comparison with `nxjs-mvz`.
  [[nodiscard]] std::string metrics_json() const;

  [[nodiscard]] bool exit_requested() const noexcept { return exit_requested_; }
  [[nodiscard]] int exit_code() const noexcept { return exit_code_; }
  [[nodiscard]] const std::string& next_load_nro() const noexcept { return next_load_nro_; }
  [[nodiscard]] std::size_t live_canvas_count() const noexcept { return canvases_.size(); }

 private:
  [[nodiscard]] bool is_under_root(const std::filesystem::path& path, const std::filesystem::path& root) const;
  [[nodiscard]] bool is_readable_path(const std::filesystem::path& path) const;

  HostBridgeConfig config_;
  HostBridgeSubsystems sys_;
  std::uint64_t next_canvas_id_ = 1;
  std::unordered_map<std::uint64_t, std::unique_ptr<ICanvas2D>> canvases_;
  bool exit_requested_ = false;
  int exit_code_ = 0;
  std::string next_load_nro_;
};

}  // namespace nxrpg::jsc_mvz

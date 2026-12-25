#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>

#include "jsc_mvz/audio_engine.hpp"
#include "jsc_mvz/canvas2d.hpp"
#include "jsc_mvz/gfx_backend.hpp"
#include "jsc_mvz/image_decoder.hpp"
#include "jsc_mvz/memory_pool.hpp"
#include "jsc_mvz/recoverable_save.hpp"
#include "jsc_mvz/ring_queue.hpp"
#include "jsc_mvz/window_input.hpp"

namespace nxrpg::jsc_mvz {

struct WebRuntimeSubsystems {
  IsolatedPixelPool* pixel_pool = nullptr;
  WorkerPool* workers = nullptr;
  IGfxBackend* gfx = nullptr;
  IImageDecoder* image_decoder = nullptr;
  FontRegistry* fonts = nullptr;
  IAudioEngine* audio = nullptr;
  IWindowInput* window = nullptr;
  RecoverableSaveStore* saves = nullptr;
  std::filesystem::path save_root;
  std::filesystem::path log_path;
};

struct WebRuntimeFrameResult {
  bool exit_requested = false;
  bool drew_frame = false;
  std::string next_load_path;
  std::string next_load_argv;
};

/// Full offline WebGame runtime binding (L2) that hosts `cores/nxjs-mvz/shim/` (`romfs:/main.js`)
/// on top of `switch-v8 15.0` (Stage 1 transition) and our L3 C++20 subsystems:
/// - Binary FS (`Switch.readFileSync`/`readFile`/`nxrpgWriteSaveSync`/`readDirEntriesSync`/...)
/// - Timers (`setTimeout`/`setInterval`/`requestAnimationFrame`/`performance.now`)
/// - Pure CPU Skia + multi-font FreeType/HarfBuzz `OffscreenCanvas` / `CanvasRenderingContext2D`
/// - Wuffs v0.4 + libwebp `Image` decoded on `WorkerPool` into `TLSF`
/// - Mesa GLES3 `WebGL2RenderingContext` (PixiJS v4/v5 + Effekseer + zero-copy `nxrpgUploadImage`)
/// - `AudioContext` over `FFmpeg` + `miniaudio` (`libnx audout`)
/// - `navigator.getGamepads()` + `screen` touch + `swkbd` (`Switch.nxrpgForm`)
class WebGameRuntime {
 public:
  explicit WebGameRuntime(WebRuntimeSubsystems sys);
  ~WebGameRuntime();

  WebGameRuntime(const WebGameRuntime&) = delete;
  WebGameRuntime& operator=(const WebGameRuntime&) = delete;

  bool initialize(bool enable_wasm = true);
  void shutdown();

  /// Evaluates a JS script (e.g. `romfs:/main.js` bundle) inside the initialized runtime.
  bool run_script(std::string_view source_utf8, std::string_view source_url, std::string* out_error = nullptr);

  /// Pumps one frame on Core 0: updates input, pumps worker completions, runs due timers + rAF,
  /// drains microtasks, and reports whether WebGL2/2D drew to the screen.
  WebRuntimeFrameResult tick_frame(const InputFrameState& input, double now_ms);

  /// Cooperative idle GC slice on light frames.
  void run_idle_slice(std::uint32_t budget_us);

  [[nodiscard]] bool available() const noexcept;
  [[nodiscard]] bool exit_requested() const noexcept;
  [[nodiscard]] const std::string& next_load_path() const noexcept;
  [[nodiscard]] const std::string& next_load_argv() const noexcept;

  struct Impl;

 private:
  std::unique_ptr<Impl> impl_;
};

}  // namespace nxrpg::jsc_mvz

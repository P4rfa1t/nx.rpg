#pragma once
#include "jsc_mvz/canvas2d.hpp"
#include "jsc_mvz/image_decoder.hpp"
#include "jsc_mvz/js_engine.hpp"

namespace nxrpg::jsc_mvz {
// Services must outlive the engine. Initialize, evaluate, pump and shut down on
// the render thread. The caller presents only when flush_screen() returns true.
struct JscCanvasServices {
  IsolatedPixelPool& pool;
  FontRegistry& fonts;
  IImageDecoder& decoder;
  IGfxBackend& gfx;
  size_t canvas_reserve_bytes = 0;
};
class IJscCanvasEngine : public IJsEngine {
 public:
#if defined(NXRPG_JSC_TEST_GC)
  virtual void collect_for_test() = 0;
#endif
  virtual bool flush_screen() = 0;
};
[[nodiscard]] std::unique_ptr<IJscCanvasEngine> create_jsc_canvas_engine(JscCanvasServices);
}  // namespace nxrpg::jsc_mvz

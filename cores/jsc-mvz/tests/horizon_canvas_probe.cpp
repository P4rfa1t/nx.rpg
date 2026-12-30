// Independent screen check. No launcher, game files or save data.
#include <switch.h>
#include <cstdio>
#include "jsc_mvz/jsc_canvas.hpp"
using namespace nxrpg::jsc_mvz;

static bool draw() {
  IsolatedPixelPool pool(32 * 1024 * 1024);
  FontRegistry fonts;
  auto decoder = create_wuffs_image_decoder();
  auto gfx = create_gles3_gfx_backend(nwindowGetDefault());
  if (!decoder || !fonts.load_system_fonts() || !gfx || !gfx->initialize(1280, 720, true)) return false;
  auto js = create_jsc_canvas_engine({pool, fonts, *decoder, *gfx});
  bool ok = js && js->initialize({.kind = JsEngineKind::Jsc, .enable_baseline_jit = false, .enable_wasm = false});
  if (ok) {
    auto result = js->eval_script(R"JS(
      const c = screen.getContext('2d');
      c.fillStyle = '#19334b'; c.fillRect(0,0,1280,720);
      c.fillStyle = '#58dcad'; c.fillRect(80,160,1120,12);
      c.font = '48px sans-serif'; c.fillStyle = '#ffffff';
      c.fillText('JavaScriptCore Canvas2D',80,280);
      c.fillText('中文测试   日本語テスト',80,370);
      c.fillText('Press + to exit',80,540);
      c.getImageData(82,164,1,1).data[1] === 220;
    )JS", "canvas-probe.js");
    ok = result.ok && result.value_utf8 == "true" && js->flush_screen() && gfx->present();
    if (!result.ok) std::fprintf(stderr, "%s\n", result.exception_utf8.c_str());
  }
  padConfigureInput(1, HidNpadStyleSet_NpadStandard);
  PadState pad;
  padInitializeDefault(&pad);
  while (ok && appletMainLoop()) {
    padUpdate(&pad);
    if (padGetButtonsDown(&pad) & HidNpadButton_Plus) break;
    svcSleepThread(16000000);
  }
  js.reset();
  gfx->shutdown();
  return ok && !pool.stats().live_allocations;
}
int main() {
  if (!GeneralHeap::initialize()) return 1;
  const bool ok = draw();
  GeneralHeap::finalize();
  return !ok;
}

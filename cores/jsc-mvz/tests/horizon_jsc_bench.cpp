// Independent synthetic LLInt + Canvas benchmark. No launch manifest or game
// access.
#include <fcntl.h>
#include <switch.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <ctime>
#include <string>

#include "jsc_mvz/jsc_canvas.hpp"
#include "horizon_bench_common.hpp"
using namespace nxrpg::jsc_mvz;
namespace {
using namespace nxrpg::jsc_mvz::bench;
constexpr int warm = 30, samples = 300;
struct Result {
  double fps, p95, update, draw, upload, swap;
};
void mark(Report& report, const std::string& stage) {
  report.line(stage + " epoch=" + std::to_string(std::time(nullptr)) +
              " tick=" + std::to_string(armGetSystemTick()));
}
int run(Report& report) {
  IsolatedPixelPool pool(32 * 1024 * 1024);
  FontRegistry fonts;
  auto decoder = create_wuffs_image_decoder();
  auto gfx = create_gles3_gfx_backend(nwindowGetDefault());
  if (!decoder || !fonts.load_system_fonts() || !gfx ||
      !gfx->initialize(1280, 720, true))
    return 2;
  struct Cleanup {
    IGfxBackend& gfx;
    ~Cleanup() { gfx.shutdown(); }
  } cleanup{*gfx};
  report.line("gfx ready, initializing JSC");
  auto js = create_jsc_canvas_engine({pool, fonts, *decoder, *gfx});
  if (!js || !js->initialize({.kind = JsEngineKind::Jsc,
                              .enable_baseline_jit = false,
                              .enable_wasm = false}))
    return 3;
  auto eval = [&](std::string_view src, bool verify = false) {
    auto result = js->eval_script(src, "bench.js");
    if (!result.ok || (verify && result.value_utf8 != "true")) {
      report.line("JS check failed: " + result.exception_utf8);
      return false;
    }
    return true;
  };
  if (!eval(script, true)) return 4;
  padConfigureInput(1, HidNpadStyleSet_NpadStandard);
  PadState pad;
  padInitializeDefault(&pad);
  auto running = [&] {
    if (!appletMainLoop()) {
      mark(report, "applet loop stopped");
      return false;
    }
    padUpdate(&pad);
    if (!(padGetButtonsDown(&pad) & HidNpadButton_Plus)) return true;
    mark(report, "plus down");
    return false;
  };
  auto present = [&] { return js->flush_screen() && gfx->present(); };
  std::string summary =
      "bg();c.fillText('JavaScriptCore  /  1280 x 720  /  vsync',48,72);";
  char line[512];
  for (int mode = 0; mode < 2; mode++) {
    const char* name =
        mode ? "256 sprites + text" : "Dialogue + partial upload";
    report.line(name);
    if (!eval(std::string("start('") + name + "')") || !present()) return 5;
    std::array<double, samples> times{};
    double update = 0, draw = 0, upload = 0, swap = 0;
    Clock::time_point start;
    GfxFrameStats baseline{};
    int slow = 0;
    for (int i = -warm; i < samples; ++i) {
      if (i == 0) {
        baseline = gfx->stats();
        start = Clock::now();
      }
      auto t = Clock::now();
      if (!running()) return 6;
      js->drain_microtasks();
      auto a = Clock::now();
      if (!eval("step()", true)) return 7;
      auto b = Clock::now();
      if (!eval(mode ? "scene()" : "dialog()")) return 8;
      auto d = Clock::now();
      if (!js->flush_screen()) return 9;
      auto e = Clock::now();
      if (!gfx->present()) return 10;
      auto f = Clock::now();
      if (i < 0) continue;
      times[i] = ms(t, f);
      slow += times[i] > 25;
      update += ms(a, b);
      draw += ms(b, d);
      upload += ms(d, e);
      swap += ms(e, f);
    }
    const double wall = ms(start, Clock::now());
    auto stats = gfx->stats();
    if (stats.presents - baseline.presents != samples || wall <= 0) return 11;
    std::sort(times.begin(), times.end());
    Result r{samples * 1000. / wall, times[(95 * samples + 99) / 100 - 1],
             update / samples,       draw / samples,
             upload / samples,       swap / samples};
    snprintf(
        line, sizeof(line),
        "mode=%d frames=%d fps=%.2f p95Ms=%.2f worstMs=%.2f over25=%d "
        "jsMs=%.3f canvasMs=%.3f uploadBlitMs=%.3f swapMs=%.3f bytes=%llu "
        "poolFails=%llu",
        mode, samples, r.fps, r.p95, times.back(), slow, r.update, r.draw,
        r.upload, r.swap,
        (unsigned long long)(stats.uploaded_bytes - baseline.uploaded_bytes),
        (unsigned long long)pool.stats().failed_allocations);
    report.line(line);
    snprintf(line, sizeof(line),
             "c.fillText('%s',48,%d);c.fillText('%.1f FPS    p95 %.2f ms    "
             ">25 ms: %d / 300',48,%d);c.fillText('JS %.2f    draw %.2f    "
             "upload+blit %.2f    swap %.2f ms',48,%d);",
             name, 150 + mode * 220, r.fps, r.p95, slow, 206 + mode * 220,
             r.update, r.draw, r.upload, r.swap, 262 + mode * 220);
    summary += line;
  }
  summary +=
      report.fd >= 0
          ? "c.fillText('Log saved in /switch   |   +  exit',48,636)"
          : "c.fillText('Log unavailable. Take a photo.   +  exit',48,636)";
  if (!eval(summary) || !present()) return 12;
  report.line("measurements complete");
  while (running()) svcSleepThread(16000000);
  mark(report, "shutdown begin");
  js->shutdown();
  mark(report, "shutdown end");
  return pool.stats().live_allocations ? 13 : 0;
}
}  // namespace
int main() {
  auto type = appletGetAppletType();
  if (type != AppletType_Application && type != AppletType_SystemApplication) {
    consoleInit(nullptr);
    puts("Full memory required. Hold R while launching a game.");
    consoleUpdate(nullptr);
    svcSleepThread(3000000000LL);
    consoleExit(nullptr);
    return 1;
  }
  Report report;
  mark(report, "bench start");
  report.line(
      "JSC LLInt synthetic benchmark v1, 30 warmup + 300 measured per scene");
  if (!GeneralHeap::initialize()) return 1;
  int rc = run(report);
  mark(report, "exit=" + std::to_string(rc));
  GeneralHeap::finalize();
  return rc;
}

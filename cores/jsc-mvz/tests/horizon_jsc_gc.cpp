// Long-running natural GC test. Only the independent log is written to SD.
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <vector>

#include "horizon_bench_common.hpp"
#include "jsc_mvz/jsc_canvas.hpp"
using namespace nxrpg::jsc_mvz;
using namespace nxrpg::jsc_mvz::bench;
namespace {
#ifdef __SWITCH__
constexpr double duration = 1800, interval = 30;
#else
// Short real-engine host smoke run. No GPU, no console performance claims.
constexpr double duration = 6, interval = 2;
struct Report {
  int fd = 1;
  explicit Report(const char*) {}
  void line(const std::string& s) { puts(s.c_str()); }
};
#endif
constexpr auto stress = R"JS(
const keep=new Array(64), held=new Uint8Array(16384);
held[123]=193;
function stress(seconds){
 if(!step() || held[123]!==193) return false;
 const i=frame%keep.length;
 if(frame>64 && (keep[i].n!==frame-64 || keep[i].v[5]!==((frame-64)&255)))return false;
 const temp=[];
 for(let j=0;j<512;++j)temp.push({n:frame,x:j,label:'GC-'+j+'-'+frame});
 const v=new Uint8Array(32768);v[5]=frame&255;
 keep[i]={n:temp[frame%512].n,v};
 if(frame%30===0){
   const scratch=new OffscreenCanvas(64,64),ctx=scratch.getContext('2d');
   ctx.fillStyle='#47dfa1';ctx.fillRect(0,0,64,64);
   if(ctx.getImageData(0,0,1,1).data[1]!==223||!scratch.syncTexture())return false;
   if(frame%60===0)scratch.close();
 }
 if(frame%60===1)start('GC   '+seconds+' s   /   + to stop');
 scene();return true;
}
)JS";
int run(Report& log) {
  IsolatedPixelPool pool(96 * 1024 * 1024);
  FontRegistry fonts;
  auto decoder = create_wuffs_image_decoder();
#ifdef __SWITCH__
  auto gfx = create_gles3_gfx_backend(nwindowGetDefault());
  if (!fonts.load_system_fonts()) return 2;
  PadState pad;
  padConfigureInput(1, HidNpadStyleSet_NpadStandard);
  padInitializeDefault(&pad);
#else
  auto gfx = create_null_gfx_backend();
  auto font = std::getenv("NXRPG_TEST_CJK_FONT");
  if (!font || !fonts.load_font_file(font)) return 2;
#endif
  if (!gfx || !decoder || !gfx->initialize(1280, 720, true)) return 3;
  struct Cleanup {
    IGfxBackend& g;
    ~Cleanup() { g.shutdown(); }
  } cleanup{*gfx};
  log.line("gfx ready, starting JSC");
  auto js = create_jsc_canvas_engine({pool, fonts, *decoder, *gfx});
  if (!js || !js->initialize({.kind = JsEngineKind::Jsc,
                              .enable_baseline_jit = false,
                              .enable_wasm = false}))
    return 4;
  auto eval = [&](std::string_view code, bool check = true) {
    auto res = js->eval_script(code, "gc-stress.js");
    if (!res.ok || (check && res.value_utf8 != "true")) {
      log.line("JS failed: " + res.exception_utf8 + res.value_utf8);
      return false;
    }
    return true;
  };
  if (!eval(script) || !eval(stress, false)) return 5;
  auto begin = Clock::now(), window = begin;
  std::vector<double> frames;
  frames.reserve(2048);
  char buf[768];
  unsigned total = 0;
  bool stopped = false;
  auto sample = [&](Clock::time_point now) {
    auto h = js->heap_metrics();
    auto p = pool.stats();
    auto g = gfx->stats();
    long long used = -1;
#ifdef __SWITCH__
    u64 memory = 0;
    if (R_SUCCEEDED(svcGetInfo(&memory, InfoType_UsedMemorySize,
                               CUR_PROCESS_HANDLE, 0)))
      used = memory;
#endif
    std::sort(frames.begin(), frames.end());
    auto n = frames.size();
    auto slow =
        frames.end() - std::upper_bound(frames.begin(), frames.end(), 25.0);
    snprintf(buf, sizeof(buf),
             "t=%.3f epoch=%lld frames=%u presents=%llu windowFrames=%zu "
             "fps=%.2f p95Ms=%.2f worstMs=%.2f over25=%zu gc=%llu "
             "heapBytes=%zu extraBytes=%zu processBytes=%lld poolBytes=%zu "
             "poolPeak=%zu poolFails=%llu textures=%llu",
             ms(begin, now) / 1000, (long long)time(nullptr), total,
             (unsigned long long)g.presents, n,
             n ? n * 1000. / ms(window, now) : 0.,
             n ? frames[(n * 95 + 99) / 100 - 1] : 0., n ? frames.back() : 0.,
             size_t(slow), (unsigned long long)h.gc_runs, h.heap_bytes,
             h.external_bytes, used, p.used_bytes, p.peak_used_bytes,
             (unsigned long long)p.failed_allocations,
             (unsigned long long)g.active_textures);
    log.line(buf);
    frames.clear();
    window = Clock::now();
    return h.gc_runs;
  };
  auto first = sample(begin);
  auto last = first;
  double elapsed = 0;
  while (elapsed < duration) {
    auto t = Clock::now();
#ifdef __SWITCH__
    if (!appletMainLoop()) {
      stopped = true;
      break;
    }
    padUpdate(&pad);
    if (padGetButtonsDown(&pad) & HidNpadButton_Plus) {
      stopped = true;
      break;
    }
#endif
    js->drain_microtasks();
    if (!eval("stress(" + std::to_string(int(elapsed)) + ")")) return 6;
    if (!js->flush_screen() || !gfx->present()) return 7;
    ++total;
    auto now = Clock::now();
    frames.push_back(ms(t, now));
    elapsed = ms(begin, now) / 1000;
    if (ms(window, now) >= interval * 1000 || elapsed >= duration) {
      last = sample(now);
      if (log.fd < 0) return 8;
    }
  }
  if (!frames.empty()) last = sample(Clock::now());
  bool pass = !stopped && last > first && gfx->stats().presents == total &&
              !pool.stats().failed_allocations;
  snprintf(buf, sizeof(buf),
           "%s seconds=%.3f frames=%u avgFps=%.2f collections=%llu",
           stopped ? "cancelled"
           : pass  ? "complete"
                   : "inconclusive",
           elapsed, total, elapsed > 0 ? total / elapsed : 0.,
           (unsigned long long)(last - first));
  log.line(buf);
#ifdef __SWITCH__
  if (!stopped) {
    if (!eval(std::string("bg();c.fillText('") + buf +
                  "',30,260);c.fillText('Press + to exit',30,350)",
              false) ||
        !js->flush_screen() || !gfx->present())
      return 9;
    while (appletMainLoop()) {
      padUpdate(&pad);
      if (padGetButtonsDown(&pad) & HidNpadButton_Plus) break;
      svcSleepThread(16000000);
    }
  }
#endif
  log.line("shutdown begin");
  js->shutdown();
  snprintf(buf, sizeof(buf), "shutdown end allocations=%zu textures=%llu",
           pool.stats().live_allocations,
           (unsigned long long)gfx->stats().active_textures);
  log.line(buf);
  if (pool.stats().live_allocations || gfx->stats().active_textures) return 10;
  return pass ? 0 : stopped ? 11 : 12;
}
}  // namespace
int main() {
#ifdef __SWITCH__
  auto type = appletGetAppletType();
  if (type != AppletType_Application && type != AppletType_SystemApplication) {
    consoleInit(nullptr);
    puts("Full memory mode required. Hold R during game launch.");
    consoleUpdate(nullptr);
    svcSleepThread(3000000000LL);
    consoleExit(nullptr);
    return 1;
  }
#endif
  Report log("jsc-gc");
  if (log.fd < 0) return 1;
  log.line("JSC GC v1 start epoch=" + std::to_string(time(nullptr)) +
           " seconds=" + std::to_string(int(duration)));
  if (!GeneralHeap::initialize()) return 1;
  int rc = run(log);
  GeneralHeap::finalize();
  log.line("exit=" + std::to_string(rc) +
           " epoch=" + std::to_string(time(nullptr)));
  return rc;
}

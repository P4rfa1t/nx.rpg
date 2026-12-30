#ifdef NXRPG_JSC_WASM3
#include "../src/jsc_wasm3.hpp"
#endif
#include <GLES3/gl3.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <thread>
#include <vector>

#include "../src/jsc_canvas_internal.hpp"
#include "../src/jsc_values.hpp"
#include "horizon_bench_common.hpp"
#include "jsc_game_bridge.hpp"
#include "../src/jsc_game_session.hpp"
#include "jsc_mvz/audio_engine.hpp"
#include "jsc_mvz/window_input.hpp"
#ifndef __SWITCH__
#include <EGL/egl.h>
#endif
using namespace nxrpg::jsc_mvz;
using namespace nxrpg::jsc_mvz::jsc;
namespace fs = std::filesystem;
namespace {
using namespace nxrpg::jsc_mvz::game;
int run() {
  auto input = create_window_input();
  if (!input->initialize(1280, 720)) return 8;
  auto audio = create_miniaudio_engine();
  bool audioOk = audio->initialize(48000, 2);
  FontRegistry fonts;
#ifdef __SWITCH__
  if (R_FAILED(romfsInit())) return 9;
  auto root = readFile("romfs:/content-root.txt");
  if (!root.starts_with("sdmc:/switch/nx.rpg/games/") ||
      root.find("..") != root.npos || root.find('\\') != root.npos ||
      root.find(':', 5) != root.npos)
    return 10;
  auto shim = readFile("romfs:/main.js");
  auto gfx = create_gles3_gfx_backend(input->native_window_handle());
  fonts.load_system_fonts();
#else
  auto root = std::getenv("NXRPG_CONTENT_ROOT");
  if (!root) return 10;
  auto shim = readFile("/tmp/mvz.js");
  auto gfx = create_null_gfx_backend();
  if (auto f = std::getenv("NXRPG_TEST_CJK_FONT")) fonts.load_font_file(f);
#endif
  if (!gfx || !gfx->initialize(1280, 720, true) || shim.empty()) return 11;
  // The private probe must accommodate both maps during a transfer.
  IsolatedPixelPool pool(384 << 20);
  auto decoder = create_wuffs_image_decoder(4 << 20);
#ifdef __SWITCH__
  bench::Report report{"jsc-game"};
#endif
  WorkerPool workers;
  if (!workers.start()) return 12;
  Session session{
      root, fs::exists(fs::path(root) / "js/rmmz_core.js") ? "rmmz" : "rmmv",
      fonts, *audio, *input};
  session.workers = &workers;
#ifdef __SWITCH__
  session.logger = [&](const std::string& line) { report.line(line); };
#endif
  session.log("test boot engine=" + session.engine +
              " poolMiB=384 audio=" + std::to_string(audioOk));
  auto c = JSGlobalContextCreate(nullptr);
  auto bindings = install_canvas(c, {pool, fonts, *decoder, *gfx, 96u << 20});
  if (!bindings) return 12;
  auto global = JSContextGetGlobalObject(c);
  JSClassDefinition d = kJSClassDefinitionEmpty;
  d.callAsFunction = Session::dispatch;
  auto cls = JSClassCreate(&d);
  set(c, global, "__game_io", JSObjectMake(c, cls, &session));
  JSClassRelease(cls);
  auto eval = [&](const char* script, const char* name) {
    Value error = nullptr;
    auto v =
        JSEvaluateScript(c, Key(script).s, nullptr, Key(name).s, 1, &error);
    if (error) {
      auto msg = JSValueToStringCopy(c, error, nullptr);
      if (msg) {
        session.log("exception " + text(c, JSValueMakeString(c, msg)));
        JSStringRelease(msg);
      }
      session.failed = session.done = true;
    }
    return v;
  };
#ifdef NXRPG_JSC_WASM3
  Value wasmError = nullptr;
  if (!nxrpg_install_wasm3(c, &wasmError)) {
    session.log("WASM adapter initialization failed");
    return 13;
  }
#endif
  if (!eval(gameBridge, "bridge.js") || !eval(shim.c_str(), "main.js"))
    return 13;
  auto tick = object(c, get(c, global, "__nx_tick"));
  JSValueProtect(c, tick);
  unsigned frame = 0, presents = 0;
  std::string previous;
  bool map = false;
  unsigned since = 0, lastPresents = 0;
  double pumpMs = 0, tickMs = 0, presentMs = 0, sleepMs = 0;
  auto sampleTime = bench::Clock::now();
  while (!session.done && input->applet_main_loop()) {
    auto start = bench::Clock::now();
    auto pad = input->poll_input();
    const auto pumpStart = bench::Clock::now();
    workers.pump_completions();
    bindings->pump();
    pumpMs += bench::ms(pumpStart, bench::Clock::now());
#ifdef __SWITCH__
    constexpr uint64_t quit =
        HidNpadButton_L | HidNpadButton_R | HidNpadButton_Plus;
    if ((pad.buttons_held & quit) == quit) {
      session.log("exit chord");
      break;
    }
#else
    if (frame >= 1800) break;
    if (!map && since % 120 >= 90 && since % 120 < 95) pad.buttons_held = 1;
    if (map && since > 30 && since < 66) pad.buttons_held = 1u << 14;
    if (map && since == 120) break;
#endif
    double now =
        std::chrono::duration<double, std::milli>(start.time_since_epoch())
            .count();
    auto num = [&](double x) { return JSValueMakeNumber(c, x); };
    Value values[] = {num(now),
                      num(pad.buttons_held),
                      num(pad.left_stick_x),
                      num(pad.left_stick_y),
                      num(pad.touch_count),
                      num(pad.touch_x[0]),
                      num(pad.touch_y[0]),
                      num(pad.touch_x[1]),
                      num(pad.touch_y[1])};
    Value ex = nullptr;
    const auto tickStart = bench::Clock::now();
    JSObjectCallAsFunction(c, tick, global, 9, values, &ex);
    tickMs += bench::ms(tickStart, bench::Clock::now());
    if (ex) {
      session.failed = true;
      session.log("tick exception");
      break;
    }
    if (bindings->flush()) {
      const auto swapStart = bench::Clock::now();
      if (!gfx->present()) {
        session.failed = true;
        session.log("present failed");
        break;
      }
      presentMs += bench::ms(swapStart, bench::Clock::now());
      ++presents;
    }
    if (!(frame % 10)) {
      auto state = eval(
          "String(globalThis.SceneManager?._scene?.constructor?.name||'loading'"
          ")+' "
          "'+String(globalThis.SceneManager?._sceneStarted||globalThis."
          "SceneManager?._scene?._started||false)",
          "inspect.js");
      if (!state) break;
      auto scene = text(c, state);
      if (previous != scene || frame % 120 == 0 || since == 40 || since == 70 || since == 90 || since == 100) {
#ifndef __SWITCH__
        GLint fb = 0, pack = 0, rows = 0, skip = 0, offset = 0;
        glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &fb);
        glGetIntegerv(GL_PIXEL_PACK_BUFFER_BINDING, &pack);
        glGetIntegerv(GL_PACK_ROW_LENGTH, &rows);
        glGetIntegerv(GL_PACK_SKIP_ROWS, &skip);
        glGetIntegerv(GL_PACK_SKIP_PIXELS, &offset);
        glBindFramebuffer(GL_READ_FRAMEBUFFER, 0);
        glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
        glPixelStorei(GL_PACK_ROW_LENGTH, 0);
        glPixelStorei(GL_PACK_SKIP_ROWS, 0);
        glPixelStorei(GL_PACK_SKIP_PIXELS, 0);
        std::vector<unsigned char> pixels(1280 * 720 * 4);
        glReadPixels(0, 0, 1280, 720, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
        glPixelStorei(GL_PACK_ROW_LENGTH, rows);
        glPixelStorei(GL_PACK_SKIP_ROWS, skip);
        glPixelStorei(GL_PACK_SKIP_PIXELS, offset);
        glBindBuffer(GL_PIXEL_PACK_BUFFER, pack);
        glBindFramebuffer(GL_READ_FRAMEBUFFER, fb);
        unsigned changes = 0;
        for (size_t i = 4; i < pixels.size(); i += 4)
          changes += std::memcmp(pixels.data()+i, pixels.data()+i-4, 3) != 0;
        session.log("host rgbChanges=" + std::to_string(changes) +
                    " simulatedMask=" + std::to_string(pad.buttons_held));
#endif
        if (scene == "Scene_Map false") {
          // Observe only: readiness methods can themselves start loads.
          auto waiting = eval(R"JS((()=>{
            try {
              const scene=globalThis.SceneManager?._scene;
              const items=globalThis.ImageManager?._imageCache?._items||{};
              const states=Object.values(items).map(i=>i.bitmap).filter(b=>b &&
                b._loadingState && !['none','loaded'].includes(b._loadingState));
              return JSON.stringify({loaded:scene?._mapLoaded,transfer:scene?._transfer,
                brightness:globalThis.$gameScreen?._brightness,
                tiles:scene?._spriteset?._tilemap?.bitmaps?.map(b=>b?._loadingState),
                pending:states.length,images:states.slice(0,10).map(b=>[
                  b._loadingState,!!b._decodeAfterRequest,String(b._url||'').slice(0,120)])});
            } catch(e) {return 'inspection unavailable'}
          })())JS", "map-inspect.js");
          if (waiting) session.log("map wait " + text(c, waiting));
        }
        auto details = eval(
            "JSON.stringify({plugins:globalThis.PluginManager?._scripts?."
            "length,gl:!!globalThis.screen._gl,map:globalThis.$gameMap?._mapId,"
            "x:globalThis.$gamePlayer?._x,y:globalThis.$gamePlayer?._y,key:"
            "globalThis.Input?._currentState?.right,ok:globalThis.Input?._currentState?.ok})",
            "inspect.js");
        if (!details) break;
        auto profile = eval("globalThis.__nxMapSample?.() ?? '{}'", "profile.js");
        if (!profile) break;
        const auto profileText = text(c, profile);
        const auto nowSample = bench::Clock::now();
        const double interval = bench::ms(sampleTime, nowSample);
        const auto stats = pool.stats();
        const auto fps = interval > 0 ? 1000.0 * (presents - lastPresents) / interval : 0;
        lastPresents = presents;
        sampleTime = nowSample;
        session.log("frame=" + std::to_string(frame) +
                    " presents=" + std::to_string(presents) +
                    " scene=" + scene + " " + text(c, details) +
                    " sampleMs=" + std::to_string(interval) +
                    " presentFps=" + std::to_string(fps) +
                    " poolBytes=" + std::to_string(stats.used_bytes) +
                    " reserveBytes=" + std::to_string(bindings->reserve_used()) +
                    " peakBytes=" + std::to_string(stats.peak_used_bytes) +
                    " poolFails=" + std::to_string(stats.failed_allocations) +
                    " " + bindings->diagnostics() +
                    " decodedAudio=" + std::to_string(session.decoded) +
                    " pumpMs=" + std::to_string(pumpMs) +
                    " tickMs=" + std::to_string(tickMs) +
                    " swapMs=" + std::to_string(presentMs) +
                    " sleepMs=" + std::to_string(sleepMs) + " profile=" + profileText);
        pumpMs = tickMs = presentMs = sleepMs = 0;
      }
      if (previous != scene) {
        previous = scene;
        since = 0;
      }
      if (scene == "Scene_Map true") map = true;
    }
    ++frame;
    ++since;
    const auto sleepStart = bench::Clock::now();
    std::this_thread::sleep_until(start + std::chrono::milliseconds(16));
    sleepMs += bench::ms(sleepStart, bench::Clock::now());
  }
  session.log("end presents=" + std::to_string(presents) +
              " decoded=" + std::to_string(session.decoded) + " poolFails=" + std::to_string(pool.stats().failed_allocations));
  session.closing = true;
  workers.stop_and_drain();
  session.log("shutdown workers drained");
  JSValueUnprotect(c, tick);
  bindings.reset();
  session.log("shutdown canvas released");
  JSGlobalContextRelease(c);
  session.log("shutdown context released");
  audio->shutdown();
  session.log("shutdown audio released");
  gfx->shutdown();
  session.log("shutdown graphics released");
  input->shutdown();
#ifdef __SWITCH__
  romfsExit();
#endif
  session.log("shutdown complete");
  return !session.failed && map && presents ? 0 : 14;
}
}  // namespace
int main() {
#ifndef __SWITCH__
  auto d = eglGetDisplay(EGL_DEFAULT_DISPLAY);
  if (!eglInitialize(d, nullptr, nullptr)) return 5;
  EGLint attrs[] = {EGL_SURFACE_TYPE,
                    EGL_PBUFFER_BIT,
                    EGL_RENDERABLE_TYPE,
                    EGL_OPENGL_ES3_BIT,
                    EGL_RED_SIZE,
                    8,
                    EGL_GREEN_SIZE,
                    8,
                    EGL_BLUE_SIZE,
                    8,
                    EGL_ALPHA_SIZE,
                    8,
                    EGL_NONE};
  EGLConfig cfg;
  EGLint count = 0;
  if (!eglChooseConfig(d, attrs, &cfg, 1, &count) || count != 1) return 6;
  EGLint size[] = {EGL_WIDTH, 1280, EGL_HEIGHT, 720, EGL_NONE},
         version[] = {EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE};
  auto surface = eglCreatePbufferSurface(d, cfg, size);
  auto ctx = eglCreateContext(d, cfg, EGL_NO_CONTEXT, version);
  if (!surface || !ctx || !eglMakeCurrent(d, surface, surface, ctx)) return 7;
#endif
  if (!GeneralHeap::initialize()) return 1;
  int rc = run();
  GeneralHeap::finalize();
#ifndef __SWITCH__
  eglMakeCurrent(d, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
  eglDestroyContext(d, ctx);
  eglDestroySurface(d, surface);
  eglTerminate(d);
#endif
  return rc;
}

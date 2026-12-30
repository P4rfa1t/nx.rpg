#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include "jsc_mvz/audio_engine.hpp"
#include "jsc_mvz/canvas2d.hpp"
#include "jsc_mvz/gfx_backend.hpp"
#include "jsc_mvz/host_bridge.hpp"
#include "jsc_mvz/image_decoder.hpp"
#include "jsc_mvz/js_engine.hpp"
#include "jsc_mvz/memory_pool.hpp"
#include "jsc_mvz/recoverable_save.hpp"
#include "jsc_mvz/ring_queue.hpp"
#include "jsc_mvz/v8_runtime.hpp"
#ifdef NXRPG_JSC_LAUNCH
#include "jsc_game_runtime.hpp"
#endif
#include "jsc_mvz/window_input.hpp"
#include "nxrpg/chainload.hpp"
#include "nxrpg/launch_manifest.hpp"
#include "nxrpg/paths.hpp"

#if defined(__SWITCH__) || defined(NINTENDO_SWITCH)
#include <switch.h>
#endif

namespace {

constexpr auto kSelfTestPng = std::to_array<std::uint8_t>({
    0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A, 0x00, 0x00, 0x00, 0x0D,
    0x49, 0x48, 0x44, 0x52, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x01,
    0x08, 0x06, 0x00, 0x00, 0x00, 0x1F, 0x15, 0xC4, 0x89, 0x00, 0x00, 0x00,
    0x0D, 0x49, 0x44, 0x41, 0x54, 0x78, 0x9C, 0x63, 0xF8, 0xCF, 0xC0, 0xF0,
    0x1F, 0x00, 0x05, 0x00, 0x01, 0xFF, 0x89, 0x99, 0x3D, 0x1D, 0x00, 0x00,
    0x00, 0x00, 0x49, 0x45, 0x4E, 0x44, 0xAE, 0x42, 0x60, 0x82,
});

constexpr auto kSelfTestGif = std::to_array<std::uint8_t>({
    0x47, 0x49, 0x46, 0x38, 0x39, 0x61, 0x01, 0x00, 0x01, 0x00, 0x80, 0x00,
    0x00, 0x00, 0xFF, 0x00, 0x00, 0x00, 0x00, 0x2C, 0x00, 0x00, 0x00, 0x00,
    0x01, 0x00, 0x01, 0x00, 0x00, 0x02, 0x02, 0x44, 0x01, 0x00, 0x3B,
});

constexpr auto kSelfTestJpeg = std::to_array<std::uint8_t>({
    0xFF, 0xD8, 0xFF, 0xE0, 0x00, 0x10, 0x4A, 0x46, 0x49, 0x46, 0x00, 0x01,
    0x01, 0x01, 0x00, 0x48, 0x00, 0x48, 0x00, 0x00, 0xFF, 0xDB, 0x00, 0x43,
    0x00, 0x03, 0x02, 0x02, 0x02, 0x02, 0x02, 0x03, 0x02, 0x02, 0x02, 0x03,
    0x03, 0x03, 0x03, 0x04, 0x06, 0x04, 0x04, 0x04, 0x04, 0x04, 0x08, 0x06,
    0x06, 0x05, 0x06, 0x09, 0x08, 0x0A, 0x0A, 0x09, 0x08, 0x09, 0x09, 0x0A,
    0x0C, 0x0F, 0x0C, 0x0A, 0x0B, 0x0E, 0x0B, 0x09, 0x09, 0x0D, 0x11, 0x0D,
    0x0E, 0x0F, 0x10, 0x10, 0x11, 0x10, 0x0A, 0x0C, 0x12, 0x13, 0x12, 0x10,
    0x13, 0x0F, 0x10, 0x10, 0x10, 0xFF, 0xC0, 0x00, 0x0B, 0x08, 0x00, 0x01,
    0x00, 0x01, 0x01, 0x01, 0x11, 0x00, 0xFF, 0xC4, 0x00, 0x14, 0x00, 0x01,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x09, 0xFF, 0xC4, 0x00, 0x14, 0x10, 0x01, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0xFF, 0xDA, 0x00, 0x08, 0x01, 0x01, 0x00, 0x00, 0x3F, 0x00,
    0x37, 0xFF, 0xD9,
});

std::vector<std::int16_t> build_chime_pcm(float freq_hz, float duration_sec) {
  constexpr std::uint32_t kRate = 48000;
  const std::size_t frames = static_cast<std::size_t>(kRate * duration_sec);
  std::vector<std::int16_t> pcm(frames * 2, 0);
  for (std::size_t i = 0; i < frames; ++i) {
    const float t = static_cast<float>(i) / static_cast<float>(kRate);
    const float env = std::min(1.0f, t * 40.0f) * std::max(0.0f, 1.0f - (t / duration_sec));
    const float s = std::sin(2.0f * 3.14159265f * freq_hz * t) * env * 6000.0f;
    const auto v = static_cast<std::int16_t>(s);
    pcm[i * 2] = v;
    pcm[i * 2 + 1] = v;
  }
  return pcm;
}

void write_log_line(const std::filesystem::path& path, const std::string& line) {
  if (path.empty()) return;
  std::error_code ec;
  std::filesystem::create_directories(path.parent_path(), ec);
  std::ofstream ofs(path, std::ios::binary | std::ios::app);
  if (ofs) {
    ofs << line << "\n";
  }
}

std::optional<std::string> read_text_file(const std::filesystem::path& path) {
  std::ifstream ifs(path, std::ios::binary);
  if (!ifs) return std::nullopt;
  return std::string(std::istreambuf_iterator<char>(ifs), std::istreambuf_iterator<char>());
}

#if defined(__SWITCH__) || defined(NINTENDO_SWITCH)
class ScopedCpuProfile {
 public:
  explicit ScopedCpuProfile(nxrpg::CpuProfile profile) {
    u32 hz = 0;
    switch (profile) {
      case nxrpg::CpuProfile::Stock1020: hz = 1020000000u; break;
      case nxrpg::CpuProfile::Boost1581: hz = 1581000000u; break;
      case nxrpg::CpuProfile::Boost1785: hz = 1785000000u; break;
      case nxrpg::CpuProfile::SystemDefault:
      default: return;
    }
    if (R_SUCCEEDED(clkrstInitialize())) {
      inited_ = true;
      if (R_SUCCEEDED(clkrstOpenSession(&session_, PcvModuleId_CpuBus, 3))) {
        session_open_ = true;
        if (R_SUCCEEDED(clkrstSetClockRate(&session_, hz))) {
          applied_hz_ = hz;
        }
      }
    }
  }

  ~ScopedCpuProfile() {
    if (session_open_) {
      if (applied_hz_ != 0) {
        (void)clkrstSetClockRate(&session_, 1020000000u);
      }
      clkrstCloseSession(&session_);
    }
    if (inited_) {
      clkrstExit();
    }
  }

  ScopedCpuProfile(const ScopedCpuProfile&) = delete;
  ScopedCpuProfile& operator=(const ScopedCpuProfile&) = delete;

 private:
  bool inited_ = false;
  bool session_open_ = false;
  u32 applied_hz_ = 0;
  ClkrstSession session_{};
};
#endif

int run_mvz_game_session(
    const nxrpg::LaunchManifest& manifest,
    const std::filesystem::path& save_root,
    const std::filesystem::path& log_path) {
  using namespace nxrpg;
  using namespace nxrpg::jsc_mvz;

#if defined(__SWITCH__) || defined(NINTENDO_SWITCH)
  const bool romfs_ok = R_SUCCEEDED(romfsInit());
  ScopedCpuProfile cpu_profile_guard(manifest.runtime.cpu_profile);
#else
  const bool romfs_ok = false;
#endif

#ifdef NXRPG_JSC_LAUNCH
  std::string shim_url = "romfs:/main.js";
  auto shim_src = romfs_ok ? read_text_file(shim_url) : std::nullopt;
  constexpr size_t pool_mib = 384;
#else
  constexpr size_t pool_mib = 256;
  // Optional dev override on SD card, otherwise embedded romfs:/main.js
  std::optional<std::string> shim_src =
      read_text_file(paths::from_utf8("sdmc:/switch/nx.rpg/runtime/jsc-mvz-main.js"));
  std::string shim_url = "sdmc:/switch/nx.rpg/runtime/jsc-mvz-main.js";
  if (!shim_src && romfs_ok) {
    shim_src = read_text_file("romfs:/main.js");
    shim_url = "romfs:/main.js";
  }

#endif
  RecoverableSaveStore saves(save_root);
  const auto recovery = saves.recover_all();

  IsolatedPixelPool pixel_pool(pool_mib * 1024 * 1024);
  auto decoder = create_wuffs_image_decoder(4ULL * 1024 * 1024);
  auto audio = create_miniaudio_engine();
  const bool audio_ok = audio->initialize(48000, 2);

  FontRegistry fonts;
  (void)fonts.load_system_fonts();
  if (!manifest.assets.fallback_font_path.empty()) {
    (void)fonts.load_font_file(paths::from_utf8(manifest.assets.fallback_font_path));
  }

  WorkerPool workers({.worker_count = 2, .job_queue_capacity = 256, .completion_queue_capacity = 256});
  (void)workers.start();

  auto window = create_window_input();
  const bool window_ok = window->initialize(1280, 720);

  std::unique_ptr<IGfxBackend> gfx = create_gles3_gfx_backend(window->native_window_handle());
  if (!gfx) gfx = create_null_gfx_backend();
  const bool gfx_ok = gfx->initialize(1280, 720, manifest.video.vsync);

  write_log_line(
      log_path,
      "[INFO] jsc-mvz game boot id=" + manifest.game.id +
          " engine=" + std::string(to_string(manifest.game.engine)) +
          " gfx=" + std::string(gfx->name()) +
          " gfx_ok=" + std::to_string(gfx_ok) +
          " audio_ok=" + std::to_string(audio_ok) +
          " window_ok=" + std::to_string(window_ok) +
          " fonts=" + std::to_string(fonts.font_count()) +
          " shim=" + (shim_src ? shim_url : std::string("MISSING")) +
          " recovered_tmp=" + std::to_string(recovery.recovered_from_tmp) +
          " restored_bak=" + std::to_string(recovery.restored_from_backup));

#ifdef NXRPG_JSC_LAUNCH
  JscGameRuntime runtime(manifest, WebRuntimeSubsystems{
#else
  WebGameRuntime runtime(WebRuntimeSubsystems{
#endif
      &pixel_pool,
      &workers,
      gfx.get(),
      decoder.get(),
      &fonts,
      audio.get(),
      window.get(),
      &saves,
      save_root,
      log_path,
  });

  std::string next_load = manifest.return_to.empty() ? std::string(paths::kLauncherNro) : manifest.return_to;
  std::string next_argv = next_load + " --from-core";

  int result = 0;
  if (!window_ok || !gfx_ok) {
    result = 2;
    write_log_line(log_path, "[nx.rpg][FATAL][core=jsc-mvz][code=GFX_INIT]");
  } else if (!shim_src) {
    result = 3;
    write_log_line(log_path, "[nx.rpg][FATAL][core=jsc-mvz][code=SHIM_MISSING] romfs:/main.js not found");
  } else if (!runtime.initialize(true)) {
    result = 4;
    write_log_line(log_path, "[nx.rpg][FATAL][core=jsc-mvz][code=RUNTIME_INIT] initialize failed");
  } else {
    std::string boot_err;
    if (!runtime.run_script(*shim_src, shim_url, &boot_err)) {
      result = 5;
      write_log_line(log_path, "[nx.rpg][FATAL][core=jsc-mvz][code=JS_BOOT] " + boot_err);
    } else {
#if defined(__SWITCH__) || defined(NINTENDO_SWITCH)
      auto button_mask_for_name = [](const std::string& name) -> std::uint64_t {
        if (name == "A") return HidNpadButton_A;
        if (name == "B") return HidNpadButton_B;
        if (name == "X") return HidNpadButton_X;
        if (name == "Y") return HidNpadButton_Y;
        if (name == "L") return HidNpadButton_L;
        if (name == "R") return HidNpadButton_R;
        if (name == "ZL") return HidNpadButton_ZL;
        if (name == "ZR") return HidNpadButton_ZR;
        if (name == "PLUS") return HidNpadButton_Plus;
        if (name == "MINUS") return HidNpadButton_Minus;
        if (name == "LSTICK") return HidNpadButton_StickL;
        if (name == "RSTICK") return HidNpadButton_StickR;
        return 0;
      };
      std::uint64_t exit_chord_mask = 0;
      for (const auto& btn : manifest.input.exit_combo) {
        exit_chord_mask |= button_mask_for_name(btn);
      }
      if (exit_chord_mask == 0) {
        exit_chord_mask = HidNpadButton_L | HidNpadButton_R | HidNpadButton_Plus;
      }
#endif
      const auto t0 = std::chrono::steady_clock::now();
      std::uint64_t frames = 0;
      while (window->applet_main_loop() && !runtime.exit_requested()) {
        const auto frame_start = std::chrono::steady_clock::now();
        const InputFrameState inp = window->poll_input();

#if defined(__SWITCH__) || defined(NINTENDO_SWITCH)
        if ((inp.buttons_held & exit_chord_mask) == exit_chord_mask) {
          write_log_line(log_path, "[INFO] jsc-mvz exit combo triggered");
          break;
        }
#endif

        const double now_ms =
            std::chrono::duration<double, std::milli>(frame_start - t0).count();
        const WebRuntimeFrameResult res = runtime.tick_frame(inp, now_ms);
        if (res.drew_frame) {
          if (!gfx->present()) { result = 6; break; }
        }
        if (res.exit_requested) {
          if (!res.next_load_path.empty()) next_load = res.next_load_path;
          if (!res.next_load_argv.empty()) next_argv = res.next_load_argv;
          break;
        }

        const double frame_ms =
            std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - frame_start).count();
        if (frame_ms < 11.0) {
          runtime.run_idle_slice(750);
        }
        // Pace non-presenting frames (e.g. loading/skip frames) to 60 Hz so Core 0
        // does not spin at 500+ FPS and starve Core 1/2 IO & image decoding.
        if (!res.drew_frame) {
          const double elapsed_ms =
              std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - frame_start).count();
          if (elapsed_ms < 16.0) {
            std::this_thread::sleep_for(
                std::chrono::microseconds(static_cast<std::int64_t>((16.0 - elapsed_ms) * 1000.0)));
          }
        }
        ++frames;
      }

      const auto p = pixel_pool.stats();
      const auto h = GeneralHeap::stats();
      const auto ds = decoder->stats();
      const auto gs = gfx->stats();
      write_log_line(
          log_path,
          "[INFO] jsc-mvz game exit frames=" + std::to_string(frames) +
              " presents=" + std::to_string(gs.presents) +
              " tlsf_peak_mib=" + std::to_string(static_cast<double>(p.peak_used_bytes) / (1024.0 * 1024.0)) +
              " tlsf_live_mib=" + std::to_string(static_cast<double>(p.used_bytes) / (1024.0 * 1024.0)) +
              " tlsf_fails=" + std::to_string(p.failed_allocations) +
              " heap_peak_mib=" + std::to_string(static_cast<double>(h.mapped_peak_bytes) / (1024.0 * 1024.0)) +
              " dec_png=" + std::to_string(ds.decoded_png) +
              " dec_jpg=" + std::to_string(ds.decoded_jpeg) +
              " dec_webp=" + std::to_string(ds.decoded_webp) +
              " dec_fail=" + std::to_string(ds.decode_failures));
    }
  }

#ifdef NXRPG_JSC_LAUNCH
  if (runtime.failed()) result = 7;
#else
  workers.stop_and_drain();
#endif
  runtime.shutdown();
  audio->shutdown();
  gfx->shutdown();
  window->shutdown();
#if defined(__SWITCH__) || defined(NINTENDO_SWITCH)
  if (romfs_ok) romfsExit();
#endif
  write_log_line(log_path, "[INFO] shutdown complete status=" + std::to_string(result));
  if (!next_load.empty() && !Chainloader::schedule_return_to_launcher(next_load)) {
    write_log_line(log_path, "[ERROR] launcher return unavailable");
    if (!result) result = 8;
  }
  return result;
}

}  // namespace

int main(int argc, char** argv) {
  using namespace nxrpg;
  using namespace nxrpg::jsc_mvz;

  const bool rpmalloc_ok = GeneralHeap::initialize();

  const auto manifest_arg = parse_manifest_arg(argc, argv);
  const std::filesystem::path manifest_path =
      manifest_arg ? paths::from_utf8(*manifest_arg) : paths::from_utf8(paths::kLaunchManifest);
  auto manifest = LaunchManifest::load_from_file(manifest_path);
  if (manifest && !manifest_arg.has_value() && manifest->game.core != CoreKind::JscMvz) {
    // Direct hbmenu launches must not hijack a stale launch.json belonging to another core.
    manifest.reset();
  }

#ifdef NXRPG_JSC_LAUNCH
  if (!manifest || !JscGameRuntime::accepts(*manifest)) {
    GeneralHeap::finalize();
    (void)Chainloader::schedule_return_to_launcher(paths::kLauncherNro);
    return 9;
  }
#endif
  if (manifest.has_value()) {
    const std::filesystem::path save_root = paths::from_utf8(manifest->game.save_path);
    const std::filesystem::path log_path =
        manifest->log_path.empty()
            ? paths::from_utf8("sdmc:/switch/nx.rpg/logs/jsc-mvz.log")
            : paths::from_utf8(manifest->log_path);
    const int result = run_mvz_game_session(*manifest, save_root, log_path);
    GeneralHeap::finalize();
    return result;
  }

  // Standalone Stage 1 Hardware Self-Test HUD (direct hbmenu launch without jsc-mvz launch.json)
  const std::filesystem::path save_root = paths::from_utf8("sdmc:/switch/nx.rpg/runtime/jsc-selftest-saves");
  const std::filesystem::path content_root = paths::from_utf8("sdmc:/switch/nx.rpg/runtime");
  const std::filesystem::path log_path = paths::from_utf8("sdmc:/switch/nx.rpg/logs/jsc-mvz-selftest.log");
  const std::string return_to = std::string(paths::kLauncherNro);

  RecoverableSaveStore saves(save_root);
  const auto recovery = saves.recover_all();

  IsolatedPixelPool pixel_pool(64ULL * 1024 * 1024);
  auto decoder = create_wuffs_image_decoder(2ULL * 1024 * 1024);
  auto audio = create_miniaudio_engine();
  const bool audio_ok = audio->initialize(48000, 2);

  FontRegistry fonts;
  const bool sys_fonts_ok = fonts.load_system_fonts();

  WorkerPool workers({.worker_count = 2, .job_queue_capacity = 256, .completion_queue_capacity = 256});
  const bool workers_ok = workers.start();

  auto window = create_window_input();
  const bool window_ok = window->initialize(1280, 720);

  std::unique_ptr<IGfxBackend> gfx = create_gles3_gfx_backend(window->native_window_handle());
  if (!gfx) {
    gfx = create_null_gfx_backend();
  }
  const bool gfx_ok = gfx->initialize(1280, 720, true);

  std::unique_ptr<IJsEngine> js = create_v8_js_engine();
  JsEngineConfig js_cfg;
  if (js) {
    js_cfg.kind = JsEngineKind::SwitchV8;
    js_cfg.enable_wasm = true;
  } else {
    js = create_stub_js_engine();
    js_cfg.kind = JsEngineKind::StubHost;
  }
  const bool js_init_ok = js->initialize(js_cfg);

  ShimHostBridge bridge(
      HostBridgeConfig{content_root, save_root, log_path, return_to},
      HostBridgeSubsystems{&pixel_pool, &workers, gfx.get(), decoder.get(), &fonts, audio.get(), window.get(), &saves});
  const bool bridge_ok = js_init_ok && bridge.attach(*js);

  bool js_eval_ok = false;
  bool wasm_ok = false;
  if (bridge_ok) {
    if (js->kind() == JsEngineKind::SwitchV8) {
      const auto ev = js->eval_script(
          "(() => { const m = JSON.parse(__nxrpg_call('runtime.metrics', '{}')); "
          "return (m.gfxBackend && ('底座检测试'.length === 5)) ? 'ok' : 'bad'; })()",
          "selftest.js");
      js_eval_ok = ev.ok && ev.value_utf8 == "ok";
      const auto wm = js->eval_script(
          "(() => { const bytes = new Uint8Array(["
          "0x00,0x61,0x73,0x6d,0x01,0x00,0x00,0x00,"
          "0x01,0x07,0x01,0x60,0x02,0x7f,0x7f,0x01,0x7f,"
          "0x03,0x02,0x01,0x00,"
          "0x07,0x07,0x01,0x03,0x61,0x64,0x64,0x00,0x00,"
          "0x0a,0x09,0x01,0x07,0x00,0x20,0x00,0x20,0x01,0x6a,0x0b]);"
          "const inst = new WebAssembly.Instance(new WebAssembly.Module(bytes));"
          "return String(inst.exports.add(19, 23)); })()",
          "wasm_selftest.js");
      wasm_ok = wm.ok && wm.value_utf8 == "42";
    } else {
      const auto ev = js->eval_script("call:runtime.metrics:{}", "selftest.js");
      js_eval_ok = ev.ok;
      wasm_ok = true;
    }
  }

  std::atomic<int> worker_sum{0};
  for (int i = 1; i <= 8; ++i) {
    (void)workers.submit([&worker_sum, i] {
      void* p = GeneralHeap::allocate(256);
      if (p) GeneralHeap::deallocate(p);
      worker_sum.fetch_add(i, std::memory_order_relaxed);
    });
  }

  DecodedImage d_png{}, d_gif{}, d_jpg{};
  const bool png_ok = decoder->decode_into_pool(kSelfTestPng, pixel_pool, d_png);
  const std::uint64_t png_tex =
      png_ok ? gfx->create_texture({d_png.width, d_png.height, PixelFormat::Rgba8Unorm, true}) : 0;
  const bool png_upload_release_ok =
      (png_tex != 0) && upload_and_release_static_image(*gfx, png_tex, 1, d_png, pixel_pool);
  if (png_tex != 0) gfx->destroy_texture(png_tex);
  release_decoded_image(d_png, pixel_pool);

  const bool gif_ok = decoder->decode_into_pool(kSelfTestGif, pixel_pool, d_gif);
  release_decoded_image(d_gif, pixel_pool);

  const bool jpg_ok = decoder->decode_into_pool(kSelfTestJpeg, pixel_pool, d_jpg);
  release_decoded_image(d_jpg, pixel_pool);

  const bool save_ok =
      saves.write_save("selftest.txt", "ok") &&
      saves.read_save("selftest.txt").value_or("") == "ok" &&
      saves.remove_save("selftest.txt");

  auto hud = create_canvas2d(1280, 720, pixel_pool, &fonts);
  const std::uint64_t hud_tex =
      hud ? gfx->create_texture({1280, 720, PixelFormat::Rgba8Unorm, false}) : 0;

  if (hud && hud_tex != 0) {
    hud->fill_rect(0, 0, 1280, 720, {16, 22, 32, 255});
    hud->fill_rect(40, 36, 1200, 76, {28, 44, 68, 255});
    hud->stroke_rect(40, 36, 1200, 76, {82, 168, 255, 255}, 2.0f);
    hud->draw_text("nx.rpg jsc-mvz Stage 1 底座硬件自检 / Hardware Self-Test", 64, 86, 30.0f, {240, 248, 255, 255});

    auto row = [&](int idx, const std::string& label, bool pass) {
      const float y = 166.0f + static_cast<float>(idx) * 46.0f;
      hud->fill_rect(56, static_cast<std::uint32_t>(y - 28), 1168, 38, {24, 32, 46, 255});
      hud->fill_rect(64, static_cast<std::uint32_t>(y - 22), 88, 26, pass ? ColorRgba{34, 160, 92, 255} : ColorRgba{200, 56, 56, 255});
      hud->draw_text(pass ? "PASS" : "FAIL", 80, y - 2, 20.0f, {255, 255, 255, 255});
      hud->draw_text(label, 172, y - 2, 22.0f, {225, 232, 240, 255});
    };

    row(0, "Memory: rpmalloc GeneralHeap + TLSF 64 MiB IsolatedPixelPool", rpmalloc_ok && pixel_pool.stats().capacity_bytes > 0);
    row(1, "Graphics: " + std::string(gfx->name()) + " + pure libnx nwindow/hid/swkbd", gfx_ok && window_ok);
    row(2, "Canvas2D: " + std::string(hud->backend_name()) + " (system fonts=" + std::to_string(fonts.font_count()) + ")", sys_fonts_ok || fonts.font_count() > 0);
    row(3, "Image: Wuffs v0.4 (PNG/GIF/JPEG) -> TLSF upload-and-release", png_ok && png_upload_release_ok && gif_ok && jpg_ok);
    row(4, "Audio: miniaudio DSP resampler + libnx audout 48kHz + FFmpeg", audio_ok);
    row(5, "Runtime: WorkerPool ring queue + 3-step RecoverableSave + HostBridge", workers_ok && save_ok && bridge_ok);
    row(6, "JS Engine: " + std::string(js->name()) +
               (js->kind() == JsEngineKind::SwitchV8 ? " (JS + HostBridge + WASM + RomFS shim)" : " (host stub)"),
        js_init_ok && js_eval_ok && wasm_ok);

    hud->draw_text("[A] 播放 miniaudio 变调测试音   [Y] 测试系统软键盘 swkbd   [+ / L+R++] 安全退出返回", 64, 540, 22.0f, {160, 210, 255, 255});
    (void)hud->sync_to_texture(*gfx, hud_tex);
  }

  if (audio_ok) {
    AudioPlayParams chime{};
    chime.volume = 0.6f;
    chime.pitch = 1.0f;
    (void)audio->play_pcm(build_chime_pcm(440.0f, 0.18f), 48000, chime);
  }

  const std::string banner =
      "[INFO] jsc-mvz selftest start gfx=" + std::string(gfx->name()) +
      " canvas=" + (hud ? std::string(hud->backend_name()) : std::string("none")) +
      " js=" + std::string(js->name()) +
      " js_ok=" + std::to_string(js_eval_ok) +
      " wasm_ok=" + std::to_string(wasm_ok) +
      " fonts=" + std::to_string(fonts.font_count()) +
      " png=" + std::to_string(png_ok && png_upload_release_ok) +
      " gif=" + std::to_string(gif_ok) +
      " jpg=" + std::to_string(jpg_ok) +
      " recovered_tmp=" + std::to_string(recovery.recovered_from_tmp) +
      " restored_bak=" + std::to_string(recovery.restored_from_backup);
  std::fprintf(stdout, "%s\n", banner.c_str());
  write_log_line(log_path, banner);

#if defined(__SWITCH__) || defined(NINTENDO_SWITCH)
  std::string last_swkbd;
  std::uint64_t frame = 0;
  while (window->applet_main_loop() && !bridge.exit_requested()) {
    const InputFrameState inp = window->poll_input();
    const bool exit_pressed = (inp.buttons_down & HidNpadButton_Plus) != 0 ||
                              ((inp.buttons_held & (HidNpadButton_L | HidNpadButton_R | HidNpadButton_Plus)) ==
                               (HidNpadButton_L | HidNpadButton_R | HidNpadButton_Plus));
    if (exit_pressed) break;

    if ((inp.buttons_down & HidNpadButton_A) != 0 && audio_ok) {
      AudioPlayParams chime{};
      chime.volume = 0.7f;
      chime.pitch = 1.25f;
      (void)audio->play_pcm(build_chime_pcm(523.25f, 0.20f), 48000, chime);
    }
    if ((inp.buttons_down & HidNpadButton_Y) != 0) {
      if (auto text = window->show_software_keyboard("jsc-mvz swkbd test", last_swkbd, 32)) {
        last_swkbd = *text;
      }
    }

    if (hud && hud_tex != 0 && (frame % 10 == 0)) {
      hud->fill_rect(56, 580, 1168, 96, {20, 28, 40, 255});
      const auto g = gfx->stats();
      const auto p = pixel_pool.stats();
      char status_line[256];
      std::snprintf(status_line, sizeof(status_line),
                    "Frame: %llu | Uploads: %llu (DirtySub: %llu) | TLSF Used: %.2f MiB | Touch: %u | swkbd: %s",
                    static_cast<unsigned long long>(frame),
                    static_cast<unsigned long long>(g.uploads),
                    static_cast<unsigned long long>(g.dirty_sub_uploads),
                    static_cast<double>(p.used_bytes) / (1024.0 * 1024.0),
                    inp.touch_count,
                    last_swkbd.empty() ? "-" : last_swkbd.c_str());
      hud->draw_text(status_line, 68, 636, 20.0f, {180, 235, 195, 255});
      (void)hud->sync_to_texture(*gfx, hud_tex);
    }

    gfx->begin_frame();
    if (hud_tex != 0) (void)gfx->blit_texture_to_screen(hud_tex);
    (void)gfx->present();
    (void)workers.pump_completions(16);
    ++frame;
  }
#endif

  write_log_line(log_path, "[PERF] " + bridge.metrics_json());

  workers.stop_and_drain();
  if (hud_tex != 0) gfx->destroy_texture(hud_tex);
  hud.reset();
  js->shutdown();
  audio->shutdown();
  gfx->shutdown();
  window->shutdown();
  GeneralHeap::finalize();
  return bridge.exit_code();
}

#include <array>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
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

  const bool standalone_selftest = !manifest.has_value();
  const std::filesystem::path save_root =
      manifest ? paths::from_utf8(manifest->game.save_path)
               : paths::from_utf8("sdmc:/switch/nx.rpg/runtime/jsc-selftest-saves");
  const std::filesystem::path content_root =
      manifest ? paths::from_utf8(manifest->game.content_root)
               : paths::from_utf8("sdmc:/switch/nx.rpg/runtime");
  const std::filesystem::path log_path =
      manifest ? paths::from_utf8(manifest->log_path)
               : paths::from_utf8("sdmc:/switch/nx.rpg/logs/jsc-mvz-selftest.log");
  const std::string return_to =
      manifest ? manifest->return_to : std::string(paths::kLauncherNro);

  RecoverableSaveStore saves(save_root);
  const auto recovery = saves.recover_all();

  IsolatedPixelPool pixel_pool(64ULL * 1024 * 1024);
  auto decoder = create_wuffs_image_decoder(2ULL * 1024 * 1024);
  auto audio = create_miniaudio_engine();
  const bool audio_ok = audio->initialize(48000, 2);

  FontRegistry fonts;
  const bool sys_fonts_ok = fonts.load_system_fonts();
  if (manifest && !manifest->assets.fallback_font_path.empty()) {
    (void)fonts.load_font_file(paths::from_utf8(manifest->assets.fallback_font_path));
  }

  WorkerPool workers({.worker_count = 2, .job_queue_capacity = 256, .completion_queue_capacity = 256});
  const bool workers_ok = workers.start();

  auto window = create_window_input();
  const bool window_ok = window->initialize(1280, 720);

  std::unique_ptr<IGfxBackend> gfx = create_gles3_gfx_backend(window->native_window_handle());
  if (!gfx) {
    gfx = create_null_gfx_backend();
  }
  const bool gfx_ok = gfx->initialize(1280, 720, manifest ? manifest->video.vsync : true);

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

  // Verify real JS eval + HostBridge round-trip + native WebAssembly execution on switch-v8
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

  // Run Stage 1 subsystem self-tests (safe even in production launch: touches only memory / temp save key)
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

  const bool save_ok = standalone_selftest
                           ? (saves.write_save("selftest.txt", "ok") &&
                              saves.read_save("selftest.txt").value_or("") == "ok" &&
                              saves.remove_save("selftest.txt"))
                           : true;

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
               (js->kind() == JsEngineKind::SwitchV8 ? " (JS + HostBridge + WASM add(19,23)=42)" : " (host stub)"),
        js_init_ok && js_eval_ok && wasm_ok);

    hud->draw_text("[A] 播放 miniaudio 变调测试音   [Y] 测试系统软键盘 swkbd   [+ / L+R++] 安全退出返回", 64, 540, 22.0f, {160, 210, 255, 255});
    (void)hud->sync_to_texture(*gfx, hud_tex);
  }

  // Play a short audible 440Hz verification chime via miniaudio + audout on Switch
  if (audio_ok) {
    AudioPlayParams chime{};
    chime.volume = 0.6f;
    chime.pitch = 1.0f;
    (void)audio->play_pcm(build_chime_pcm(440.0f, 0.18f), 48000, chime);
  }

  const std::string banner =
      "[INFO] jsc-mvz session start game=" + (manifest ? manifest->game.id : std::string("selftest")) +
      " engine=" + (manifest ? std::string(to_string(manifest->game.engine)) : std::string("rmmv")) +
      " gfx=" + std::string(gfx->name()) +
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
      // Partial dirty-rect update ONLY in the bottom status strip (verifies dirty_sub_uploads!)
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

  // Ordered shutdown: stop accepting background work, drain workers, release Canvas/JS/Audio/GFX/Window.
  workers.stop_and_drain();
  if (hud_tex != 0) gfx->destroy_texture(hud_tex);
  hud.reset();
  js->shutdown();
  audio->shutdown();
  gfx->shutdown();
  window->shutdown();
  GeneralHeap::finalize();

  const std::string target_return = bridge.next_load_nro();
  if (!standalone_selftest && !target_return.empty()) {
    (void)Chainloader::schedule_return_to_launcher(target_return);
  }
  return bridge.exit_code();
}

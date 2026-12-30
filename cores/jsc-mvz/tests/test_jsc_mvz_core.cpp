#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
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
#include "nxrpg/json.hpp"
#include "nxrpg/paths.hpp"
#include "test_common.hpp"

using namespace nxrpg::jsc_mvz;

namespace {

// Valid 1x1 solid red RGBA PNG (255, 0, 0, 255)
constexpr auto kRed1x1Png = std::to_array<std::uint8_t>({
    0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A, 0x00, 0x00, 0x00, 0x0D,
    0x49, 0x48, 0x44, 0x52, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x01,
    0x08, 0x06, 0x00, 0x00, 0x00, 0x1F, 0x15, 0xC4, 0x89, 0x00, 0x00, 0x00,
    0x0D, 0x49, 0x44, 0x41, 0x54, 0x78, 0x9C, 0x63, 0xF8, 0xCF, 0xC0, 0xF0,
    0x1F, 0x00, 0x05, 0x00, 0x01, 0xFF, 0x89, 0x99, 0x3D, 0x1D, 0x00, 0x00,
    0x00, 0x00, 0x49, 0x45, 0x4E, 0x44, 0xAE, 0x42, 0x60, 0x82,
});

// Valid 1x1 solid green GIF89a (0, 255, 0, 255)
constexpr auto kGreen1x1Gif = std::to_array<std::uint8_t>({
    0x47, 0x49, 0x46, 0x38, 0x39, 0x61, 0x01, 0x00, 0x01, 0x00, 0x80, 0x00,
    0x00, 0x00, 0xFF, 0x00, 0x00, 0x00, 0x00, 0x2C, 0x00, 0x00, 0x00, 0x00,
    0x01, 0x00, 0x01, 0x00, 0x00, 0x02, 0x02, 0x44, 0x01, 0x00, 0x3B,
});

// Valid 1x1 Baseline DCT JPEG (grayscale 128 -> RGBA ~128,128,128,255)
constexpr auto kGray1x1Jpeg = std::to_array<std::uint8_t>({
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

void test_rpmalloc_and_tlsf_pools() {
  NXRPG_CHECK(GeneralHeap::initialize());
  NXRPG_CHECK(GeneralHeap::initialized());

  void* g1 = GeneralHeap::allocate(256);
  NXRPG_CHECK(g1 != nullptr);
  std::memset(g1, 0x5A, 256);
  void* g1_grown = GeneralHeap::reallocate(g1, 2048);
  NXRPG_CHECK(g1_grown != nullptr);
  NXRPG_CHECK(static_cast<const std::uint8_t*>(g1_grown)[0] == 0x5A);
  GeneralHeap::deallocate(g1_grown);

  void* g_aligned = GeneralHeap::aligned_allocate(64, 512);
  NXRPG_CHECK(g_aligned != nullptr);
  NXRPG_CHECK((reinterpret_cast<std::uintptr_t>(g_aligned) % 64) == 0);
  GeneralHeap::deallocate(g_aligned);
  NXRPG_CHECK(GeneralHeap::stats().mapped_peak_bytes > 0);

  // TLSF O(1) isolated pixel pool
  IsolatedPixelPool pool(16 * 1024);
  void* a = pool.allocate(4096, 64);
  void* b = pool.allocate(4096, 64);
  NXRPG_CHECK(a != nullptr && b != nullptr);
  NXRPG_CHECK((reinterpret_cast<std::uintptr_t>(a) % 64) == 0);
  NXRPG_CHECK((reinterpret_cast<std::uintptr_t>(b) % 64) == 0);
  NXRPG_CHECK(pool.owns(a) && pool.owns(b));
  NXRPG_CHECK(pool.stats().used_bytes >= 8192);
  NXRPG_CHECK(pool.stats().live_allocations == 2);

  // Exceeding pool capacity fails cleanly without touching general heap
  NXRPG_CHECK(pool.allocate(32 * 1024, 64) == nullptr);
  NXRPG_CHECK(pool.stats().failed_allocations == 1);

  // Free both and verify TLSF coalesces back into a contiguous 12 KiB block
  pool.deallocate(a);
  auto fragmented = pool.free_blocks();
  NXRPG_CHECK(fragmented.blocks >= 2 && fragmented.free_bytes > fragmented.largest_bytes);
  pool.deallocate(b);
  auto merged = pool.free_blocks();
  NXRPG_CHECK(merged.blocks == 1 && merged.largest_bytes == merged.free_bytes &&
              merged.largest_bytes > fragmented.largest_bytes);
  NXRPG_CHECK(pool.stats().used_bytes == 0);
  NXRPG_CHECK(pool.stats().live_allocations == 0);

  void* big = pool.allocate(12 * 1024, 64);
  NXRPG_CHECK(big != nullptr);
  NXRPG_CHECK(pool.stats().peak_used_bytes >= 12 * 1024);
  pool.deallocate(big);
  NXRPG_CHECK(pool.stats().used_bytes == 0);
}

void test_ring_queue_and_worker_pool() {
  BoundedRingQueue<int> q(3);
  NXRPG_CHECK(q.try_push(10));
  NXRPG_CHECK(q.try_push(20));
  NXRPG_CHECK(q.try_push(30));
  NXRPG_CHECK(!q.try_push(40));
  NXRPG_CHECK(q.size() == 3);
  NXRPG_CHECK(q.try_pop().value_or(-1) == 10);
  NXRPG_CHECK(q.try_pop().value_or(-1) == 20);
  NXRPG_CHECK(q.try_push(40));
  NXRPG_CHECK(q.try_pop().value_or(-1) == 30);
  NXRPG_CHECK(q.try_pop().value_or(-1) == 40);
  NXRPG_CHECK(!q.try_pop().has_value());

  WorkerPool pool({.worker_count = 2, .job_queue_capacity = 32, .completion_queue_capacity = 32});
  NXRPG_CHECK(pool.start());
  NXRPG_CHECK(pool.accepting());

  std::atomic<int> work_sum{0};
  std::atomic<int> complete_count{0};
  for (int i = 1; i <= 16; ++i) {
    bool queued = pool.submit(
        [&work_sum, i] {
          // Exercise rpmalloc inside worker threads
          void* tmp = GeneralHeap::allocate(128);
          if (tmp) GeneralHeap::deallocate(tmp);
          work_sum.fetch_add(i, std::memory_order_relaxed);
        },
        [&complete_count] { complete_count.fetch_add(1, std::memory_order_relaxed); });
    NXRPG_CHECK(queued);
  }

  pool.stop_and_drain();
  NXRPG_CHECK(!pool.accepting());
  NXRPG_CHECK(!pool.submit([] {}));
  NXRPG_CHECK(pool.completed_jobs() == 16);
  NXRPG_CHECK(work_sum.load() == 136);
  NXRPG_CHECK(complete_count.load() == 16);
}

void test_wuffs_image_decoder_and_upload_release() {
  IsolatedPixelPool pixel_pool(256 * 1024);
  auto decoder = create_wuffs_image_decoder(256 * 1024);
  auto gfx = create_null_gfx_backend();
  NXRPG_CHECK(gfx->initialize(1280, 720, true));

  // 1. Decode 1x1 red PNG directly into TLSF pixel pool
  NXRPG_CHECK(decoder->sniff(kRed1x1Png) == ImageFormat::Png);
  DecodedImage png_img{};
  NXRPG_CHECK(decoder->decode_into_pool(kRed1x1Png, pixel_pool, png_img));
  NXRPG_CHECK(png_img.width == 1 && png_img.height == 1 && png_img.byte_size == 4);
  NXRPG_CHECK(pixel_pool.owns(png_img.pool_pixels));
  const auto* rgba = static_cast<const std::uint8_t*>(png_img.pool_pixels);
  NXRPG_CHECK(rgba[0] == 255 && rgba[1] == 0 && rgba[2] == 0 && rgba[3] == 255);

  // Upload static texture and immediately release CPU pixels back to TLSF
  const auto tex = gfx->create_texture({.width = 1, .height = 1, .format = PixelFormat::Rgba8Unorm, .static_immutable = true});
  NXRPG_CHECK(upload_and_release_static_image(*gfx, tex, 100, png_img, pixel_pool));
  NXRPG_CHECK(png_img.pool_pixels == nullptr);
  NXRPG_CHECK(pixel_pool.stats().used_bytes == 0);
  gfx->destroy_texture(tex);

  // 2. Decode 1x1 green GIF89a directly into TLSF pixel pool
  NXRPG_CHECK(decoder->sniff(kGreen1x1Gif) == ImageFormat::Gif);
  DecodedImage gif_img{};
  NXRPG_CHECK(decoder->decode_into_pool(kGreen1x1Gif, pixel_pool, gif_img));
  NXRPG_CHECK(gif_img.width == 1 && gif_img.height == 1);
  const auto* gif_rgba = static_cast<const std::uint8_t*>(gif_img.pool_pixels);
  NXRPG_CHECK(gif_rgba[0] == 0 && gif_rgba[1] == 255 && gif_rgba[2] == 0 && gif_rgba[3] == 255);
  release_decoded_image(gif_img, pixel_pool);
  NXRPG_CHECK(pixel_pool.stats().used_bytes == 0);

  // 3. Decode 1x1 Baseline JPEG via Wuffs v0.4 directly into TLSF pixel pool
  NXRPG_CHECK(decoder->sniff(kGray1x1Jpeg) == ImageFormat::Jpeg);
  DecodedImage jpg_img{};
  NXRPG_CHECK(decoder->decode_into_pool(kGray1x1Jpeg, pixel_pool, jpg_img));
  NXRPG_CHECK(jpg_img.width == 1 && jpg_img.height == 1 && jpg_img.byte_size == 4);
  const auto* jpg_rgba = static_cast<const std::uint8_t*>(jpg_img.pool_pixels);
  NXRPG_CHECK(jpg_rgba[3] == 255);
  release_decoded_image(jpg_img, pixel_pool);
  NXRPG_CHECK(pixel_pool.stats().used_bytes == 0);

  const auto st = decoder->stats();
  NXRPG_CHECK(st.decoded_png == 1 && st.decoded_gif == 1 && st.decoded_jpeg == 1);
  NXRPG_CHECK(st.decode_failures == 0);
  gfx->shutdown();
}

void test_miniaudio_mixer_pitch_pan_and_loop() {
  auto audio = create_miniaudio_engine();
  NXRPG_CHECK(audio->initialize(48000, 2));

  // Generate 256 stereo frames of a constant non-zero tone (10000 on both L and R)
  std::vector<std::int16_t> pcm(256 * 2, 10000);
  AudioPlayParams params{};
  params.volume = 0.5f;
  params.pitch = 1.5f;
  params.pan = -1.0f;  // Hard left: right channel must be 0
  params.loop = true;
  params.loop_start_frames = 32;
  params.loop_length_frames = 128;

  const auto voice_id = audio->play_pcm(pcm, 48000, params);
  NXRPG_CHECK(voice_id != 0);
  NXRPG_CHECK(audio->active_voice_count() == 1);

  // Render 1024 output frames (spans multiple loop iterations at 1.5x pitch)
  std::vector<std::int16_t> out(1024 * 2, 0);
  audio->render_frames(out.data(), 1024);

  int non_zero_left = 0;
  int non_zero_right = 0;
  for (std::size_t i = 0; i < 1024; ++i) {
    if (std::abs(out[i * 2]) > 1000) ++non_zero_left;
    if (out[i * 2 + 1] != 0) ++non_zero_right;
  }
  NXRPG_CHECK(non_zero_left > 900);
  NXRPG_CHECK(non_zero_right == 0);
  NXRPG_CHECK(audio->active_voice_count() == 1);  // Still seamlessly looping

  // Stop voice and verify silence
  audio->stop_voice(voice_id);
  NXRPG_CHECK(audio->active_voice_count() == 0);
  audio->render_frames(out.data(), 64);
  NXRPG_CHECK(out[0] == 0 && out[1] == 0);

  // One-shot non-looping voice finishes automatically
  AudioPlayParams oneshot{};
  oneshot.loop = false;
  oneshot.pitch = 1.0f;
  const auto v2 = audio->play_pcm(std::vector<std::int16_t>(64 * 2, 8000), 48000, oneshot);
  NXRPG_CHECK(v2 != 0);
  audio->render_frames(out.data(), 256);
  NXRPG_CHECK(audio->active_voice_count() == 0);

  audio->shutdown();
}

void test_recoverable_save_store() {
  nxrpg::test::TempDir temp("jsc_mvz_saves");
  RecoverableSaveStore store(temp.path());

  NXRPG_CHECK(!store.write_save("../escape.rmmzsave", "bad"));
  NXRPG_CHECK(!store.write_save(".nxrpg-save-txn/hack", "bad"));
  NXRPG_CHECK(!store.write_save("/abs.rmmzsave", "bad"));

  NXRPG_CHECK(store.write_save("file1.rpgsave", "save-v1"));
  NXRPG_CHECK(store.read_save("file1.rpgsave").value_or("") == "save-v1");
  NXRPG_CHECK(store.write_save("file1.rpgsave", "save-v2"));
  NXRPG_CHECK(store.read_save("file1.rpgsave").value_or("") == "save-v2");

  const auto txn_dir = temp.path() / ".nxrpg-save-txn";
  std::filesystem::create_directories(txn_dir);
  std::string hex;
  constexpr char kHex[] = "0123456789abcdef";
  for (unsigned char c : std::string("file1.rpgsave")) {
    hex.push_back(kHex[(c >> 4) & 0x0F]);
    hex.push_back(kHex[c & 0x0F]);
  }
  std::filesystem::remove(temp.path() / "file1.rpgsave");
  nxrpg::test::write_bytes(txn_dir / (hex + ".bak"), "save-v2-backup");
  auto rep1 = store.recover_all();
  NXRPG_CHECK(rep1.restored_from_backup == 1);
  NXRPG_CHECK(store.read_save("file1.rpgsave").value_or("") == "save-v2-backup");

  nxrpg::test::write_bytes(txn_dir / (hex + ".tmp"), "save-v3-committed");
  nxrpg::test::write_bytes(txn_dir / (hex + ".ready"), "1");
  auto rep2 = store.recover_all();
  NXRPG_CHECK(rep2.recovered_from_tmp == 1);
  NXRPG_CHECK(store.read_save("file1.rpgsave").value_or("") == "save-v3-committed");

  for (const auto* marker : {"", "0", "1partial"}) {
    nxrpg::test::write_bytes(txn_dir / (hex + ".tmp"), "partial");
    nxrpg::test::write_bytes(txn_dir / (hex + ".ready"), marker);
    NXRPG_CHECK(store.read_save("file1.rpgsave") == "save-v3-committed");
  }
  NXRPG_CHECK(!store.write_save(".NXRPG-SAVE-TXN/file", "bad"));
  NXRPG_CHECK(!store.write_save("D:escape", "bad"));
  NXRPG_CHECK(store.write_save("保存/日本語.rpgsave", "ok"));
  NXRPG_CHECK(store.read_save("保存/日本語.rpgsave") == "ok");
  nxrpg::test::write_bytes(txn_dir / (hex + ".tmp"), "stale");
  nxrpg::test::write_bytes(txn_dir / (hex + ".ready"), "1");
  NXRPG_CHECK(store.write_save("file1.rpgsave", "fresh"));
  NXRPG_CHECK(store.read_save("file1.rpgsave") == "fresh");
#ifndef _WIN32
  std::filesystem::create_symlink(temp.path() / "file1.rpgsave", txn_dir / (hex + ".tmp"));
  NXRPG_CHECK(!store.write_save("file1.rpgsave", "rejected"));
  NXRPG_CHECK(store.read_save("file1.rpgsave") == "fresh");
  std::filesystem::remove(txn_dir / (hex + ".tmp"));
#endif
  NXRPG_CHECK(store.remove_save("file1.rpgsave"));
  NXRPG_CHECK(!store.read_save("file1.rpgsave").has_value());
}

void test_gfx_window_and_js_engine() {
  auto win = create_window_input();
  NXRPG_CHECK(win->initialize(1280, 720));
  NXRPG_CHECK(win->applet_main_loop());
  NXRPG_CHECK(win->show_software_keyboard("Name", "Hero", 16).value_or("") == "Hero");
  win->shutdown();

  NXRPG_CHECK(parse_gfx_backend("gles3") == GfxBackendKind::Gles3);
  NXRPG_CHECK(parse_gfx_backend("deko3d") == GfxBackendKind::Deko3d);
  NXRPG_CHECK(to_string(GfxBackendKind::Deko3d) == "deko3d");

  auto gfx = create_null_gfx_backend();
  NXRPG_CHECK(gfx->initialize(1280, 720, true));

  const auto tex = gfx->create_texture({.width = 256, .height = 256, .format = PixelFormat::Rgba8Unorm, .static_immutable = true});
  NXRPG_CHECK(tex != 0);

  std::vector<std::uint8_t> pixels(256 * 256 * 4, 0xFF);
  TextureUploadRequest full{
      .texture_id = tex,
      .source_serial = 42,
      .pixels = pixels.data(),
      .byte_size = pixels.size(),
      .stride_bytes = 256 * 4,
      .dirty = {},
      .release_source_after_upload = true,
  };
  NXRPG_CHECK(gfx->upload_texture(full));
  NXRPG_CHECK(gfx->upload_texture(full));  // static serial skip

  TextureUploadRequest partial = full;
  partial.source_serial = 43;
  partial.dirty = {.x = 16, .y = 16, .width = 32, .height = 16};
  NXRPG_CHECK(gfx->upload_texture(partial));

  gfx->begin_frame();
  NXRPG_CHECK(gfx->present());

  const auto st = gfx->stats();
  NXRPG_CHECK(st.uploads == 2);
  NXRPG_CHECK(st.dirty_sub_uploads == 1);
  NXRPG_CHECK(st.skipped_static_uploads == 1);
  NXRPG_CHECK(st.uploaded_bytes == (256ULL * 256 * 4) + (32ULL * 16 * 4));
  NXRPG_CHECK(st.presents == 1);

  gfx->destroy_texture(tex);
  NXRPG_CHECK(gfx->stats().active_textures == 0);
  gfx->shutdown();

  auto js = create_stub_js_engine();
  JsEngineConfig cfg{};
  cfg.kind = JsEngineKind::StubHost;
  NXRPG_CHECK(js->initialize(cfg));
  NXRPG_CHECK(js->register_host_function("ping", [](std::string_view args) -> JsEvalResult {
    return {true, "pong:" + std::string(args), ""};
  }));
  const auto res = js->eval_script("call:ping:mvz", "test.js");
  NXRPG_CHECK(res.ok && res.value_utf8 == "pong:mvz");
  js->notify_idle_slice(1500);
  NXRPG_CHECK(js->heap_metrics().gc_runs == 1);
  js->shutdown();
}

void test_canvas2d_dirty_upload_and_host_bridge() {
  IsolatedPixelPool pixel_pool(512 * 1024);
  FontRegistry fonts;
  auto gfx = create_null_gfx_backend();
  NXRPG_CHECK(gfx->initialize(1280, 720, true));

  {
    auto canvas = create_canvas2d(128, 64, pixel_pool, &fonts);
    NXRPG_CHECK(canvas != nullptr);
    NXRPG_CHECK(pixel_pool.owns(canvas->pixels()));
    const auto tex = gfx->create_texture({128, 64, PixelFormat::Rgba8Unorm, false});
    NXRPG_CHECK(tex != 0);

    // Initial dirty sync uploads full 128x64
    NXRPG_CHECK(canvas->sync_to_texture(*gfx, tex));
    const auto st1 = gfx->stats();
    NXRPG_CHECK(st1.uploads == 1 && st1.dirty_sub_uploads == 0);
    NXRPG_CHECK(st1.uploaded_bytes == 128ULL * 64 * 4);

    // Clean canvas sync must submit 0 bytes
    NXRPG_CHECK(canvas->sync_to_texture(*gfx, tex));
    NXRPG_CHECK(gfx->stats().uploads == 1);

    // Partial rect fill -> exact dirty sub-rect upload (32x16x4 = 2048 bytes)
    canvas->fill_rect(16, 20, 32, 16, {10, 200, 30, 255});
    const DirtyRect d = canvas->peek_dirty_rect();
    NXRPG_CHECK(d.x == 16 && d.y == 20 && d.width == 32 && d.height == 16);
    NXRPG_CHECK(canvas->sync_to_texture(*gfx, tex));
    const auto st2 = gfx->stats();
    NXRPG_CHECK(st2.uploads == 2 && st2.dirty_sub_uploads == 1);
    NXRPG_CHECK(st2.uploaded_bytes == (128ULL * 64 * 4) + (32ULL * 16 * 4));
    NXRPG_CHECK(gfx->blit_texture_to_screen(tex));

    // Verify rendered RGBA pixel at (20, 24)
    const std::uint8_t* px = canvas->pixels() + (24 * 128 + 20) * 4;
    NXRPG_CHECK(px[0] == 10 && px[1] == 200 && px[2] == 30 && px[3] == 255);

    // Text metrics + draw_text marks dirty region
    const auto tm = canvas->measure_text("Hello", 20.0f);
    NXRPG_CHECK(tm.width > 0.0f && tm.shaped_glyphs == 5);
    canvas->draw_text("Hi", 4.0f, 30.0f, 16.0f, {255, 255, 255, 255});
    NXRPG_CHECK(!canvas->peek_dirty_rect().empty());

    gfx->destroy_texture(tex);
  }
  // Canvas destructor must return backing buffer to TLSF pool
  NXRPG_CHECK(pixel_pool.stats().used_bytes == 0);

  // Exercise ShimHostBridge end-to-end over IJsEngine
  nxrpg::test::TempDir temp("jsc_host_bridge");
  const auto content_dir = temp.path() / "game";
  const auto save_dir = temp.path() / "saves";
  const auto outside_file = temp.path() / "secret.txt";
  const auto log_file = temp.path() / "logs/game.log";
  nxrpg::test::write_bytes(content_dir / "data/test.json", "{\"ok\":true}");
  nxrpg::test::write_bytes(content_dir / "img/red.png",
                           std::string_view(reinterpret_cast<const char*>(kRed1x1Png.data()), kRed1x1Png.size()));
  nxrpg::test::write_bytes(outside_file, "forbidden");

  RecoverableSaveStore saves(save_dir);
  auto decoder = create_wuffs_image_decoder(256 * 1024);
  auto audio = create_miniaudio_engine();
  NXRPG_CHECK(audio->initialize(48000, 2));
  auto win = create_window_input();
  NXRPG_CHECK(win->initialize(1280, 720));
  WorkerPool workers({.worker_count = 1, .job_queue_capacity = 16, .completion_queue_capacity = 16});
  NXRPG_CHECK(workers.start());

  auto js = create_stub_js_engine();
  NXRPG_CHECK(js->initialize({.kind = JsEngineKind::StubHost}));

  ShimHostBridge bridge(
      HostBridgeConfig{content_dir, save_dir, log_file, "sdmc:/switch/nx.rpg/nx.rpg.nro"},
      HostBridgeSubsystems{&pixel_pool, &workers, gfx.get(), decoder.get(), &fonts, audio.get(), win.get(), &saves});
  NXRPG_CHECK(bridge.attach(*js));

#if defined(NXRPG_HAS_JAVASCRIPTCORE)
  auto real = create_jsc_js_engine();
  NXRPG_CHECK(real && real->initialize({.kind = JsEngineKind::Jsc}));
  NXRPG_CHECK(real && bridge.attach(*real));
  if (real) {
    const auto metrics = real->eval_script(
        "JSON.parse(__nxrpg_call('runtime.metrics')).gfxBackend", "bridge.js");
    NXRPG_CHECK(metrics.ok && metrics.value_utf8 == gfx->name());
    const auto denied = real->eval_script(
        "__nxrpg_call('fs.readTextSync', JSON.stringify({path:'../outside.txt'}))", "sandbox.js");
    NXRPG_CHECK(!denied.ok && denied.exception_utf8.find("outside sandbox") != std::string::npos);
    const auto save = real->eval_script(R"js(
      __nxrpg_call('fs.writeSaveSync', JSON.stringify({name:'probe.rmmzsave', data:'勇者🌙'}));
      __nxrpg_call('fs.readSaveSync', JSON.stringify({name:'probe.rmmzsave'}));
    )js", "save.js");
    NXRPG_CHECK(save.ok && save.value_utf8.find("勇者🌙") != std::string::npos);
    real->shutdown();
  }
#endif

  // Sandbox rejects reads outside content_root/save_root
  const auto bad_read = js->eval_script("call:fs.readTextSync:{\"path\":\"" + nxrpg::paths::utf8(outside_file) + "\"}", "t.js");
  NXRPG_CHECK(!bad_read.ok);

  // Sandbox allows reads inside content_root
  const auto ok_read = js->eval_script("call:fs.readTextSync:{\"path\":\"" + nxrpg::paths::utf8(content_dir / "data/test.json") + "\"}", "t.js");
  NXRPG_CHECK(ok_read.ok && ok_read.value_utf8.find("ok") != std::string::npos);

  // Isolated 3-step save write + read via HostBridge
  NXRPG_CHECK(js->eval_script("call:fs.writeSaveSync:{\"name\":\"slot1.rmmzsave\",\"data\":\"hero\"}", "t.js").ok);
  const auto save_read = js->eval_script("call:fs.readSaveSync:{\"name\":\"slot1.rmmzsave\"}", "t.js");
  NXRPG_CHECK(save_read.ok && save_read.value_utf8.find("hero") != std::string::npos);

  // Static image decode -> GPU upload -> immediate TLSF pixel release
  const auto img_res = js->eval_script("call:image.decodeToTexture:{\"path\":\"" + nxrpg::paths::utf8(content_dir / "img/red.png") + "\"}", "t.js");
  NXRPG_CHECK(img_res.ok && img_res.value_utf8.find("textureId") != std::string::npos);
  NXRPG_CHECK(pixel_pool.stats().used_bytes == 0);

  // Runtime metrics JSON parses cleanly
  const auto metrics_res = js->eval_script("call:runtime.metrics:{}", "t.js");
  NXRPG_CHECK(metrics_res.ok);
  auto metrics_json = nxrpg::JsonValue::parse(metrics_res.value_utf8);
  NXRPG_CHECK(metrics_json && metrics_json->is_object());

  // Clean exit request
  NXRPG_CHECK(js->eval_script("call:runtime.requestExit:{\"code\":0}", "t.js").ok);
  NXRPG_CHECK(bridge.exit_requested() && bridge.exit_code() == 0);

  workers.stop_and_drain();
  js->shutdown();
  audio->shutdown();
  win->shutdown();
  gfx->shutdown();
}

}  // namespace

int main() {
  test_rpmalloc_and_tlsf_pools();
  test_ring_queue_and_worker_pool();
  test_wuffs_image_decoder_and_upload_release();
  test_miniaudio_mixer_pitch_pan_and_loop();
  test_recoverable_save_store();
  test_gfx_window_and_js_engine();
  test_canvas2d_dirty_upload_and_host_bridge();
  GeneralHeap::finalize();
  return nxrpg::test::finish();
}

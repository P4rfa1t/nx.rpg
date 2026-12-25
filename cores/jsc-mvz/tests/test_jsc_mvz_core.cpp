#include <atomic>
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

#include "jsc_mvz/gfx_backend.hpp"
#include "jsc_mvz/js_engine.hpp"
#include "jsc_mvz/memory_pool.hpp"
#include "jsc_mvz/recoverable_save.hpp"
#include "jsc_mvz/ring_queue.hpp"
#include "test_common.hpp"

using namespace nxrpg::jsc_mvz;

namespace {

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
        [&work_sum, i] { work_sum.fetch_add(i, std::memory_order_relaxed); },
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

void test_isolated_pixel_pool() {
  IsolatedPixelPool pool(4096);
  void* a = pool.allocate(1024, 64);
  void* b = pool.allocate(1024, 64);
  NXRPG_CHECK(a != nullptr && b != nullptr);
  NXRPG_CHECK((reinterpret_cast<std::uintptr_t>(a) % 64) == 0);
  NXRPG_CHECK((reinterpret_cast<std::uintptr_t>(b) % 64) == 0);
  NXRPG_CHECK(pool.owns(a) && pool.owns(b));
  NXRPG_CHECK(pool.stats().used_bytes == 2048);
  NXRPG_CHECK(pool.stats().live_allocations == 2);

  // Oversized allocation fails cleanly without touching general heap
  NXRPG_CHECK(pool.allocate(8192, 64) == nullptr);
  NXRPG_CHECK(pool.stats().failed_allocations == 1);

  // Free both and verify coalescing allows a contiguous 3072-byte allocation
  pool.deallocate(a);
  pool.deallocate(b);
  NXRPG_CHECK(pool.stats().used_bytes == 0);
  NXRPG_CHECK(pool.stats().live_allocations == 0);

  void* big = pool.allocate(3072, 64);
  NXRPG_CHECK(big != nullptr);
  NXRPG_CHECK(pool.stats().peak_used_bytes >= 3072);
  pool.deallocate(big);
  NXRPG_CHECK(pool.stats().used_bytes == 0);
}

void test_recoverable_save_store() {
  nxrpg::test::TempDir temp("jsc_mvz_saves");
  RecoverableSaveStore store(temp.path());

  // Path traversal & txn dir targets must be rejected
  NXRPG_CHECK(!store.write_save("../escape.rmmzsave", "bad"));
  NXRPG_CHECK(!store.write_save(".nxrpg-save-txn/hack", "bad"));
  NXRPG_CHECK(!store.write_save("/abs.rmmzsave", "bad"));

  // Normal write + overwrite
  NXRPG_CHECK(store.write_save("file1.rpgsave", "save-v1"));
  NXRPG_CHECK(store.read_save("file1.rpgsave").value_or("") == "save-v1");
  NXRPG_CHECK(store.write_save("file1.rpgsave", "save-v2"));
  NXRPG_CHECK(store.read_save("file1.rpgsave").value_or("") == "save-v2");

  // Simulate interruption after target -> .bak move (before .tmp promotion, no .ready)
  const auto txn_dir = temp.path() / ".nxrpg-save-txn";
  std::filesystem::create_directories(txn_dir);
  // Hex encoding of "file1.rpgsave"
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

  // Simulate interruption after .tmp + .ready were synced
  nxrpg::test::write_bytes(txn_dir / (hex + ".tmp"), "save-v3-committed");
  nxrpg::test::write_bytes(txn_dir / (hex + ".ready"), "1");
  auto rep2 = store.recover_all();
  NXRPG_CHECK(rep2.recovered_from_tmp == 1);
  NXRPG_CHECK(store.read_save("file1.rpgsave").value_or("") == "save-v3-committed");

  NXRPG_CHECK(store.remove_save("file1.rpgsave"));
  NXRPG_CHECK(!store.read_save("file1.rpgsave").has_value());
}

void test_gfx_backend_and_js_engine_binding() {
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
  // Identical static serial must be skipped
  NXRPG_CHECK(gfx->upload_texture(full));

  // Dirty sub-rect upload with bumped serial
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

}  // namespace

int main() {
  test_ring_queue_and_worker_pool();
  test_isolated_pixel_pool();
  test_recoverable_save_store();
  test_gfx_backend_and_js_engine_binding();
  return nxrpg::test::finish();
}

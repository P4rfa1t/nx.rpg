#include "jsc_mvz/host_bridge.hpp"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <system_error>
#include <vector>

#include "nxrpg/json.hpp"
#include "nxrpg/paths.hpp"

namespace nxrpg::jsc_mvz {

namespace {

namespace fs = std::filesystem;

JsEvalResult make_ok(const JsonValue& v) {
  return {true, v.dump(false), ""};
}

JsEvalResult make_err(std::string msg) {
  return {false, "", std::move(msg)};
}

std::optional<JsonValue> parse_args(std::string_view args_json) {
  if (args_json.empty()) return JsonValue::make_object();
  auto parsed = JsonValue::parse(args_json);
  if (!parsed || !parsed->is_object()) return std::nullopt;
  return parsed;
}

ColorRgba parse_color(const JsonValue* obj, ColorRgba fallback) {
  if (!obj || !obj->is_object()) return fallback;
  auto ch = [&](std::string_view key, std::uint8_t def) -> std::uint8_t {
    if (const auto* v = obj->find(key); v && v->as_int64()) {
      auto n = *v->as_int64();
      if (n < 0) n = 0;
      if (n > 255) n = 255;
      return static_cast<std::uint8_t>(n);
    }
    return def;
  };
  return {ch("r", fallback.r), ch("g", fallback.g), ch("b", fallback.b), ch("a", fallback.a)};
}

}  // namespace

ShimHostBridge::ShimHostBridge(HostBridgeConfig config, HostBridgeSubsystems subsystems)
    : config_(std::move(config)),
      sys_(subsystems),
      next_load_nro_(config_.return_to_nro) {}

ShimHostBridge::~ShimHostBridge() {
  canvases_.clear();
}

bool ShimHostBridge::is_under_root(const fs::path& path, const fs::path& root) const {
  if (root.empty() || path.empty()) return false;
  std::error_code ec1, ec2;
  const fs::path norm_root = fs::weakly_canonical(root, ec1);
  const fs::path norm_path = fs::weakly_canonical(path, ec2);
  if (ec1 || ec2) return false;
  auto r_it = norm_root.begin();
  auto p_it = norm_path.begin();
  for (; r_it != norm_root.end(); ++r_it, ++p_it) {
    if (p_it == norm_path.end() || *r_it != *p_it) return false;
  }
  return true;
}

bool ShimHostBridge::is_readable_path(const fs::path& path) const {
  return is_under_root(path, config_.content_root) || is_under_root(path, config_.save_root);
}

bool ShimHostBridge::attach(IJsEngine& engine) {
  bool ok = true;

  // 1. Read-only directory enumeration with entry types (matches nxjs patch 0005)
  ok &= engine.register_host_function("fs.readDirEntriesSync", [this](std::string_view args_json) -> JsEvalResult {
    auto args = parse_args(args_json);
    if (!args) return make_err("invalid args");
    const auto* path_v = args->find("path");
    if (!path_v || !path_v->as_string()) return make_err("missing path");
    const fs::path target = paths::from_utf8(*path_v->as_string());
    if (!is_readable_path(target)) return make_err("path outside sandbox");

    std::error_code ec;
    if (!fs::is_directory(target, ec)) return make_err("not a directory");
    JsonValue entries = JsonValue::make_array();
    for (fs::directory_iterator it(target, ec); !ec && it != fs::directory_iterator(); it.increment(ec)) {
      JsonValue item = JsonValue::make_object();
      item.set("name", paths::utf8(it->path().filename()));
      item.set("isFile", it->is_regular_file(ec));
      item.set("isDirectory", it->is_directory(ec));
      entries.push_back(std::move(item));
    }
    return make_ok(entries);
  });

  // 2. Stat (read-only)
  ok &= engine.register_host_function("fs.statSync", [this](std::string_view args_json) -> JsEvalResult {
    auto args = parse_args(args_json);
    if (!args) return make_err("invalid args");
    const auto* path_v = args->find("path");
    if (!path_v || !path_v->as_string()) return make_err("missing path");
    const fs::path target = paths::from_utf8(*path_v->as_string());
    if (!is_readable_path(target)) return make_err("path outside sandbox");

    std::error_code ec;
    if (!fs::exists(target, ec)) return make_ok(JsonValue{});
    const bool is_dir = fs::is_directory(target, ec);
    const std::uint64_t size = is_dir ? 0ULL : static_cast<std::uint64_t>(fs::file_size(target, ec));
    JsonValue st = JsonValue::make_object();
    st.set("size", static_cast<std::int64_t>(size));
    st.set("mode", static_cast<std::int64_t>(is_dir ? 0040755 : 0100644));
    st.set("mtime", static_cast<std::int64_t>(0));
    return make_ok(st);
  });

  // 3. Read UTF-8 text file (game content or isolated save; read-only)
  ok &= engine.register_host_function("fs.readTextSync", [this](std::string_view args_json) -> JsEvalResult {
    auto args = parse_args(args_json);
    if (!args) return make_err("invalid args");
    const auto* path_v = args->find("path");
    if (!path_v || !path_v->as_string()) return make_err("missing path");
    const fs::path target = paths::from_utf8(*path_v->as_string());
    if (!is_readable_path(target)) return make_err("path outside sandbox");

    std::ifstream ifs(target, std::ios::binary);
    if (!ifs) return make_err("file not found");
    std::string content((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
    JsonValue out = JsonValue::make_object();
    out.set("text", std::move(content));
    return make_ok(out);
  });

  // 4. Isolated 3-step recoverable save operations (never touches games/)
  ok &= engine.register_host_function("fs.writeSaveSync", [this](std::string_view args_json) -> JsEvalResult {
    if (!sys_.saves) return make_err("save store unavailable");
    auto args = parse_args(args_json);
    if (!args) return make_err("invalid args");
    const auto* name = args->find("name");
    const auto* data = args->find("data");
    if (!name || !name->as_string() || !data || !data->as_string()) return make_err("missing name/data");
    if (!sys_.saves->write_save(*name->as_string(), *data->as_string())) {
      return make_err("save write failed or path rejected");
    }
    JsonValue out = JsonValue::make_object();
    out.set("ok", true);
    return make_ok(out);
  });

  ok &= engine.register_host_function("fs.readSaveSync", [this](std::string_view args_json) -> JsEvalResult {
    if (!sys_.saves) return make_err("save store unavailable");
    auto args = parse_args(args_json);
    if (!args) return make_err("invalid args");
    const auto* name = args->find("name");
    if (!name || !name->as_string()) return make_err("missing name");
    auto bytes = sys_.saves->read_save(*name->as_string());
    if (!bytes) return make_ok(JsonValue{});
    JsonValue out = JsonValue::make_object();
    out.set("data", std::move(*bytes));
    return make_ok(out);
  });

  ok &= engine.register_host_function("fs.recoverSaveSync", [this](std::string_view /*args_json*/) -> JsEvalResult {
    if (!sys_.saves) return make_err("save store unavailable");
    const auto rep = sys_.saves->recover_all();
    JsonValue out = JsonValue::make_object();
    out.set("recoveredFromTmp", static_cast<std::int64_t>(rep.recovered_from_tmp));
    out.set("restoredFromBackup", static_cast<std::int64_t>(rep.restored_from_backup));
    out.set("cleanedStaleFiles", static_cast<std::int64_t>(rep.cleaned_stale_files));
    return make_ok(out);
  });

  // 5. Append log line to per-game run log
  ok &= engine.register_host_function("fs.appendLog", [this](std::string_view args_json) -> JsEvalResult {
    auto args = parse_args(args_json);
    if (!args) return make_err("invalid args");
    const auto* line = args->find("line");
    if (!line || !line->as_string()) return make_err("missing line");
    if (!config_.log_path.empty()) {
      std::error_code ec;
      fs::create_directories(config_.log_path.parent_path(), ec);
      std::ofstream ofs(config_.log_path, std::ios::binary | std::ios::app);
      if (ofs) {
        ofs << *line->as_string() << "\n";
      }
    }
    JsonValue out = JsonValue::make_object();
    out.set("ok", true);
    return make_ok(out);
  });

  // 6. Canvas2D lifecycle & dirty-rect GPU sync
  ok &= engine.register_host_function("canvas.create", [this](std::string_view args_json) -> JsEvalResult {
    if (!sys_.pixel_pool) return make_err("pixel pool unavailable");
    auto args = parse_args(args_json);
    if (!args) return make_err("invalid args");
    const auto* wv = args->find("width");
    const auto* hv = args->find("height");
    if (!wv || !hv || !wv->as_int64() || !hv->as_int64()) return make_err("missing width/height");
    const auto w = static_cast<std::uint32_t>(*wv->as_int64());
    const auto h = static_cast<std::uint32_t>(*hv->as_int64());
    auto canvas = create_canvas2d(w, h, *sys_.pixel_pool, sys_.fonts);
    if (!canvas) return make_err("canvas allocation failed");
    const std::uint64_t id = next_canvas_id_++;
    const std::string backend(canvas->backend_name());
    canvases_.emplace(id, std::move(canvas));
    JsonValue out = JsonValue::make_object();
    out.set("id", static_cast<std::int64_t>(id));
    out.set("backend", backend);
    return make_ok(out);
  });

  ok &= engine.register_host_function("canvas.fillRect", [this](std::string_view args_json) -> JsEvalResult {
    auto args = parse_args(args_json);
    if (!args) return make_err("invalid args");
    const auto* idv = args->find("id");
    if (!idv || !idv->as_int64()) return make_err("missing id");
    auto it = canvases_.find(static_cast<std::uint64_t>(*idv->as_int64()));
    if (it == canvases_.end()) return make_err("unknown canvas id");
    auto get_u32 = [&](std::string_view k) -> std::uint32_t {
      if (const auto* v = args->find(k); v && v->as_int64() && *v->as_int64() > 0) {
        return static_cast<std::uint32_t>(*v->as_int64());
      }
      return 0;
    };
    it->second->fill_rect(get_u32("x"), get_u32("y"), get_u32("w"), get_u32("h"),
                          parse_color(args->find("color"), {255, 255, 255, 255}));
    const DirtyRect d = it->second->peek_dirty_rect();
    JsonValue out = JsonValue::make_object();
    out.set("dirtyW", static_cast<std::int64_t>(d.width));
    out.set("dirtyH", static_cast<std::int64_t>(d.height));
    return make_ok(out);
  });

  ok &= engine.register_host_function("canvas.syncTexture", [this](std::string_view args_json) -> JsEvalResult {
    if (!sys_.gfx) return make_err("gfx unavailable");
    auto args = parse_args(args_json);
    if (!args) return make_err("invalid args");
    const auto* idv = args->find("id");
    const auto* texv = args->find("textureId");
    if (!idv || !idv->as_int64() || !texv || !texv->as_int64()) return make_err("missing id/textureId");
    auto it = canvases_.find(static_cast<std::uint64_t>(*idv->as_int64()));
    if (it == canvases_.end()) return make_err("unknown canvas id");
    const bool synced = it->second->sync_to_texture(*sys_.gfx, static_cast<std::uint64_t>(*texv->as_int64()));
    JsonValue out = JsonValue::make_object();
    out.set("synced", synced);
    return make_ok(out);
  });

  ok &= engine.register_host_function("canvas.destroy", [this](std::string_view args_json) -> JsEvalResult {
    auto args = parse_args(args_json);
    if (!args) return make_err("invalid args");
    const auto* idv = args->find("id");
    if (!idv || !idv->as_int64()) return make_err("missing id");
    canvases_.erase(static_cast<std::uint64_t>(*idv->as_int64()));
    JsonValue out = JsonValue::make_object();
    out.set("ok", true);
    return make_ok(out);
  });

  // 7. Static image decode -> TLSF -> GPU texture -> immediate CPU pixel release
  ok &= engine.register_host_function("image.decodeToTexture", [this](std::string_view args_json) -> JsEvalResult {
    if (!sys_.image_decoder || !sys_.pixel_pool || !sys_.gfx) return make_err("image pipeline unavailable");
    auto args = parse_args(args_json);
    if (!args) return make_err("invalid args");
    const auto* path_v = args->find("path");
    if (!path_v || !path_v->as_string()) return make_err("missing path");
    const fs::path target = paths::from_utf8(*path_v->as_string());
    if (!is_readable_path(target)) return make_err("path outside sandbox");

    std::ifstream ifs(target, std::ios::binary);
    if (!ifs) return make_err("image file not found");
    std::vector<std::uint8_t> encoded(
        (std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
    DecodedImage decoded{};
    if (!sys_.image_decoder->decode_into_pool(encoded, *sys_.pixel_pool, decoded)) {
      return make_err("image decode failed");
    }
    const std::uint64_t tex_id = sys_.gfx->create_texture(
        {.width = decoded.width, .height = decoded.height,
         .format = PixelFormat::Rgba8Unorm, .static_immutable = true});
    if (tex_id == 0 || !upload_and_release_static_image(*sys_.gfx, tex_id, tex_id, decoded, *sys_.pixel_pool)) {
      release_decoded_image(decoded, *sys_.pixel_pool);
      if (tex_id != 0) sys_.gfx->destroy_texture(tex_id);
      return make_err("texture upload failed");
    }
    JsonValue out = JsonValue::make_object();
    out.set("textureId", static_cast<std::int64_t>(tex_id));
    out.set("width", static_cast<std::int64_t>(decoded.width));
    out.set("height", static_cast<std::int64_t>(decoded.height));
    return make_ok(out);
  });

  // 8. Audio control (miniaudio + FFmpeg)
  ok &= engine.register_host_function("audio.playFile", [this](std::string_view args_json) -> JsEvalResult {
    if (!sys_.audio) return make_err("audio unavailable");
    auto args = parse_args(args_json);
    if (!args) return make_err("invalid args");
    const auto* path_v = args->find("path");
    if (!path_v || !path_v->as_string()) return make_err("missing path");
    const fs::path target = paths::from_utf8(*path_v->as_string());
    if (!is_readable_path(target)) return make_err("path outside sandbox");
    AudioPlayParams params{};
    if (const auto* b = args->find("loop"); b && b->as_bool()) params.loop = *b->as_bool();
    const std::uint64_t id = sys_.audio->play_file(paths::utf8(target), params);
    JsonValue out = JsonValue::make_object();
    out.set("voiceId", static_cast<std::int64_t>(id));
    return make_ok(out);
  });

  ok &= engine.register_host_function("audio.stopAll", [this](std::string_view /*args_json*/) -> JsEvalResult {
    if (sys_.audio) sys_.audio->stop_all();
    JsonValue out = JsonValue::make_object();
    out.set("ok", true);
    return make_ok(out);
  });

  // 9. Input, swkbd, metrics, and clean exit / chainload return
  ok &= engine.register_host_function("input.poll", [this](std::string_view /*args_json*/) -> JsEvalResult {
    InputFrameState st = sys_.window ? sys_.window->poll_input() : InputFrameState{};
    JsonValue out = JsonValue::make_object();
    out.set("buttonsHeld", static_cast<std::int64_t>(st.buttons_held));
    out.set("buttonsDown", static_cast<std::int64_t>(st.buttons_down));
    out.set("touchCount", static_cast<std::int64_t>(st.touch_count));
    return make_ok(out);
  });

  ok &= engine.register_host_function("runtime.metrics", [this](std::string_view /*args_json*/) -> JsEvalResult {
    return {true, metrics_json(), ""};
  });

  ok &= engine.register_host_function("runtime.setNextLoad", [this](std::string_view args_json) -> JsEvalResult {
    auto args = parse_args(args_json);
    if (!args) return make_err("invalid args");
    if (const auto* p = args->find("path"); p && p->as_string()) {
      next_load_nro_ = *p->as_string();
    }
    JsonValue out = JsonValue::make_object();
    out.set("ok", true);
    return make_ok(out);
  });

  ok &= engine.register_host_function("runtime.requestExit", [this](std::string_view args_json) -> JsEvalResult {
    auto args = parse_args(args_json);
    exit_requested_ = true;
    if (args) {
      if (const auto* c = args->find("code"); c && c->as_int64()) {
        exit_code_ = static_cast<int>(*c->as_int64());
      }
    }
    JsonValue out = JsonValue::make_object();
    out.set("ok", true);
    return make_ok(out);
  });

  return ok;
}

std::string ShimHostBridge::metrics_json() const {
  JsonValue root = JsonValue::make_object();
  const auto heap = GeneralHeap::stats();
  root.set("generalHeapMappedBytes", static_cast<std::int64_t>(heap.mapped_bytes));
  root.set("generalHeapPeakBytes", static_cast<std::int64_t>(heap.mapped_peak_bytes));
  if (sys_.pixel_pool) {
    const auto p = sys_.pixel_pool->stats();
    root.set("pixelPoolUsedBytes", static_cast<std::int64_t>(p.used_bytes));
    root.set("pixelPoolPeakBytes", static_cast<std::int64_t>(p.peak_used_bytes));
    root.set("pixelPoolLiveAllocs", static_cast<std::int64_t>(p.live_allocations));
  }
  if (sys_.gfx) {
    const auto g = sys_.gfx->stats();
    root.set("gfxBackend", std::string(sys_.gfx->name()));
    root.set("gfxPresents", static_cast<std::int64_t>(g.presents));
    root.set("gfxUploads", static_cast<std::int64_t>(g.uploads));
    root.set("gfxDirtySubUploads", static_cast<std::int64_t>(g.dirty_sub_uploads));
    root.set("gfxSkippedUploads", static_cast<std::int64_t>(g.skipped_static_uploads));
  }
  if (sys_.image_decoder) {
    const auto d = sys_.image_decoder->stats();
    root.set("decodedPng", static_cast<std::int64_t>(d.decoded_png));
    root.set("decodedJpeg", static_cast<std::int64_t>(d.decoded_jpeg));
    root.set("decodedGif", static_cast<std::int64_t>(d.decoded_gif));
    root.set("decodedWebp", static_cast<std::int64_t>(d.decoded_webp));
  }
  if (sys_.audio) {
    root.set("activeVoices", static_cast<std::int64_t>(sys_.audio->active_voice_count()));
  }
  if (sys_.workers) {
    root.set("completedWorkerJobs", static_cast<std::int64_t>(sys_.workers->completed_jobs()));
  }
  root.set("liveCanvases", static_cast<std::int64_t>(canvases_.size()));
  return root.dump(false);
}

}  // namespace nxrpg::jsc_mvz

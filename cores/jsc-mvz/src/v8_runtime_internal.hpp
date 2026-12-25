#pragma once

#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "jsc_mvz/v8_runtime.hpp"

#if defined(NXRPG_HAS_SWITCH_V8)
#include <libplatform/libplatform.h>
#include <v8-array-buffer.h>
#include <v8-container.h>
#include <v8-context.h>
#include <v8-exception.h>
#include <v8-external-memory-accounter.h>
#include <v8-function.h>
#include <v8-initialization.h>
#include <v8-isolate.h>
#include <v8-json.h>
#include <v8-local-handle.h>
#include <v8-object.h>
#include <v8-persistent-handle.h>
#include <v8-platform.h>
#include <v8-primitive.h>
#include <v8-promise.h>
#include <v8-script.h>
#include <v8-statistics.h>
#include <v8-template.h>
#include <v8-typed-array.h>

#if defined(NXRPG_HAS_SKIA)
#include "include/core/SkCanvas.h"
#include "include/core/SkPath.h"
#include "include/core/SkPathBuilder.h"
#include "include/core/SkSurface.h"
#endif

namespace nxrpg::jsc_mvz {

struct NativeCanvasRecord;

struct NativePixelView {
  const std::uint8_t* pixels = nullptr;
  std::uint32_t width = 0;
  std::uint32_t height = 0;
  std::uint32_t stride_bytes = 0;
  std::uint64_t serial = 0;
  bool is_static_image = false;
  bool is_premultiplied = false;
  std::uint64_t handle_id = 0;
  NativeCanvasRecord* canvas_rec = nullptr;
};

struct NativeImageRecord {
  std::uint64_t id = 0;
  DecodedImage image{};
  std::uint64_t serial = 0;
  WebGameRuntime::Impl* owner = nullptr;
  v8::Global<v8::Object> weak_ref;
};

struct NativeCanvasRecord {
  std::uint64_t id = 0;
  std::uint32_t width = 0;
  std::uint32_t height = 0;
  std::uint32_t stride_bytes = 0;
  std::size_t byte_size = 0;
  std::uint8_t* pixels = nullptr;  // Allocated from IsolatedPixelPool (TLSF)
  std::uint64_t serial = 1;
  bool dirty_valid = false;
  std::uint32_t dirty_x0 = 0;
  std::uint32_t dirty_y0 = 0;
  std::uint32_t dirty_x1 = 0;
  std::uint32_t dirty_y1 = 0;
  WebGameRuntime::Impl* owner = nullptr;
  v8::Global<v8::Object> weak_ref;
#if defined(NXRPG_HAS_SKIA)
  sk_sp<SkSurface> surface;
  SkPathBuilder current_path;
#endif

  void mark_dirty_all() noexcept {
    dirty_valid = true;
    dirty_x0 = 0;
    dirty_y0 = 0;
    dirty_x1 = width;
    dirty_y1 = height;
    ++serial;
  }

  void mark_dirty_rect(int x0, int y0, int x1, int y1) noexcept {
    const int cx0 = std::clamp(x0, 0, static_cast<int>(width));
    const int cy0 = std::clamp(y0, 0, static_cast<int>(height));
    const int cx1 = std::clamp(x1, 0, static_cast<int>(width));
    const int cy1 = std::clamp(y1, 0, static_cast<int>(height));
    if (cx1 <= cx0 || cy1 <= cy0) return;
    if (!dirty_valid) {
      dirty_valid = true;
      dirty_x0 = static_cast<std::uint32_t>(cx0);
      dirty_y0 = static_cast<std::uint32_t>(cy0);
      dirty_x1 = static_cast<std::uint32_t>(cx1);
      dirty_y1 = static_cast<std::uint32_t>(cy1);
    } else {
      dirty_x0 = std::min(dirty_x0, static_cast<std::uint32_t>(cx0));
      dirty_y0 = std::min(dirty_y0, static_cast<std::uint32_t>(cy0));
      dirty_x1 = std::max(dirty_x1, static_cast<std::uint32_t>(cx1));
      dirty_y1 = std::max(dirty_y1, static_cast<std::uint32_t>(cy1));
    }
    ++serial;
  }

  void clear_dirty() noexcept {
    dirty_valid = false;
    dirty_x0 = dirty_y0 = dirty_x1 = dirty_y1 = 0;
  }
};

struct NativeAudioBufferRecord {
  std::uint64_t id = 0;
  std::vector<std::int16_t> pcm;
  std::uint32_t sample_rate = 48000;
};

struct WebGameRuntime::Impl {
  WebRuntimeSubsystems sys;
  bool initialized = false;
  bool exit_requested = false;
  bool drew_this_frame = false;
  bool webgl_active = false;
  bool show_fps = false;
  std::string next_load_path;
  std::string next_load_argv;

  std::unique_ptr<v8::Platform> inner_platform;
  std::unique_ptr<v8::Platform> platform;
  std::unique_ptr<v8::ArrayBuffer::Allocator> ab_allocator;
  v8::Isolate* isolate = nullptr;
  v8::Global<v8::Context> context;
  v8::Global<v8::Function> tick_fn;
  v8::Global<v8::Object> webgl_obj;

  // Interned hot-path property keys (eliminates ~100k/sec temporary JS string allocations)
  v8::Global<v8::String> k_gl_id;
  v8::Global<v8::String> k_gl_loc;
  v8::Global<v8::String> k_img_id;
  v8::Global<v8::String> k_canvas_id;

  InputFrameState latest_input{};
  std::uint64_t next_handle_id = 1;
  std::unordered_map<std::uint64_t, std::unique_ptr<NativeImageRecord>> images;
  std::unordered_map<std::uint64_t, std::unique_ptr<NativeCanvasRecord>> canvases;
  std::unordered_map<std::uint64_t, NativeAudioBufferRecord> audio_buffers;

  // V8 external memory accounting for TLSF pixel allocations
  v8::ExternalMemoryAccounter ext_mem;
  std::size_t reported_ext_bytes = 0;
  bool ext_mem_dirty = false;
  std::uint64_t image_closes = 0;
  std::uint64_t retired_image_bytes = 0;

  // Optional 2D screen canvas blit path (when game uses screen.getContext('2d'))
  std::uint64_t screen_canvas_id = 0;
  std::uint64_t screen_blit_tex = 0;
  std::uint64_t screen_blit_serial = 0;
  std::uint32_t screen_blit_w = 0;
  std::uint32_t screen_blit_h = 0;

  // WebGL texture serial & dimension cache for zero-copy skip & dirty-rect sub-upload
  struct GlTexDims {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
  };
  std::unordered_map<std::uint32_t, std::uint64_t> gl_tex_last_serial;
  std::unordered_map<std::uint32_t, GlTexDims> gl_tex_dims;
  std::uint32_t gl_active_tex_unit = 0;
  std::uint32_t gl_bound_tex2d_units[32] = {};
  std::uint32_t gl_bound_fbo = 0;
  std::uint64_t gl_partial_uploads = 0;
  std::uint64_t gl_saved_row_bytes = 0;
  bool gl_unpack_flip_y = false;
  bool gl_unpack_premultiply = false;
  std::vector<std::uint8_t> gl_unpack_scratch;

  // Async Promise resolvers completed on Core 0 inside WorkerPool::pump_completions
  std::uint64_t next_promise_id = 1;
  std::unordered_map<std::uint64_t, v8::Global<v8::Promise::Resolver>> pending_promises;

  std::uint64_t idle_slices = 0;
  std::uint64_t start_time_ns = 0;

  explicit Impl(WebRuntimeSubsystems s) : sys(std::move(s)) {}
};

inline WebGameRuntime::Impl* runtime_from_isolate(v8::Isolate* isolate) {
  return static_cast<WebGameRuntime::Impl*>(isolate->GetData(0));
}

inline std::string v8_str(v8::Isolate* iso, v8::Local<v8::Value> v) {
  if (v.IsEmpty() || v->IsUndefined() || v->IsNull()) return {};
  v8::String::Utf8Value utf8(iso, v);
  return *utf8 ? std::string(*utf8, static_cast<std::size_t>(utf8.length())) : std::string{};
}

inline v8::Local<v8::String> to_v8_str(v8::Isolate* iso, std::string_view s) {
  return v8::String::NewFromUtf8(iso, s.data(), v8::NewStringType::kNormal, static_cast<int>(s.size()))
      .FromMaybe(v8::String::Empty(iso));
}

inline void set_fn(
    v8::Isolate* iso,
    v8::Local<v8::Context> ctx,
    v8::Local<v8::Object> target,
    std::string_view name,
    v8::FunctionCallback cb) {
  v8::Local<v8::Function> fn;
  if (v8::Function::New(ctx, cb).ToLocal(&fn)) {
    (void)target->Set(ctx, to_v8_str(iso, name), fn);
  }
}

inline bool extract_v8_bytes(v8::Local<v8::Value> val, const std::uint8_t*& out_ptr, std::size_t& out_len) {
  out_ptr = nullptr;
  out_len = 0;
  if (val.IsEmpty()) return false;
  if (val->IsArrayBufferView()) {
    auto view = val.As<v8::ArrayBufferView>();
    auto backing = view->Buffer()->GetBackingStore();
    if (!backing) return false;
    out_ptr = static_cast<const std::uint8_t*>(backing->Data()) + view->ByteOffset();
    out_len = view->ByteLength();
    return true;
  }
  if (val->IsArrayBuffer()) {
    auto ab = val.As<v8::ArrayBuffer>();
    auto backing = ab->GetBackingStore();
    if (!backing) return false;
    out_ptr = static_cast<const std::uint8_t*>(backing->Data());
    out_len = ab->ByteLength();
    return true;
  }
  return false;
}

void sync_external_memory(WebGameRuntime::Impl* rt, bool force_zero = false);

/// Resolves a JS native Image or OffscreenCanvas object to its underlying TLSF pixel view.
bool extract_native_pixel_view(
    WebGameRuntime::Impl* rt,
    v8::Isolate* iso,
    v8::Local<v8::Context> ctx,
    v8::Local<v8::Value> val,
    NativePixelView& out);

void install_canvas_image_audio_bindings(
    WebGameRuntime::Impl* rt,
    v8::Isolate* iso,
    v8::Local<v8::Context> ctx,
    v8::Local<v8::Object> global);

void install_webgl2_globals(
    WebGameRuntime::Impl* rt,
    v8::Isolate* iso,
    v8::Local<v8::Context> ctx,
    v8::Local<v8::Object> global);

v8::Local<v8::Object> create_webgl2_context_object(
    WebGameRuntime::Impl* rt,
    v8::Isolate* iso,
    v8::Local<v8::Context> ctx);

}  // namespace nxrpg::jsc_mvz
#endif

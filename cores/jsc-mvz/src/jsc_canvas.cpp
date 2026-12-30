#include <png.h>

#include <chrono>
#include <array>
#include <algorithm>
#include <utility>
#include <stdexcept>
#include <unordered_map>
#include <vector>

#include "canvas_style.hpp"
#include "include/core/SkCanvas.h"
#include "include/core/SkImage.h"
#include "include/core/SkPathBuilder.h"
#include "include/core/SkShader.h"
#include "include/core/SkSurface.h"
#include "include/effects/SkGradient.h"
#include "jsc_canvas_internal.hpp"
#include "jsc_values.hpp"
#if defined(NXRPG_JSC_WEBGL)
#include "jsc_webgl.hpp"
#include "jsc_webgl_prelude.hpp"
#endif
#include "jsc_mvz/ring_queue.hpp"
#include "v8_runtime_prelude.hpp"

// JSBasePrivate.h in the pinned WebKit port. GTK exports the symbol but
// does not install this header. Account for external pixels on the VM thread.
extern "C" void JSReportExtraMemoryCost(JSContextRef, size_t);
// Pinned JSBase.cpp exports this full collection on GTK and Horizon. Only
// use it when both pools failed, immediately before an otherwise fatal error.
extern "C" void JSSynchronousGarbageCollectForDebugging(JSContextRef);

namespace nxrpg::jsc_mvz {
namespace {
using namespace canvas_style;
using namespace jsc;
size_t byte_count(int w, int h) {
  if (w <= 0 || h <= 0 || w > 16384 || h > 16384 ||
      int64_t(w) * h > 64 * 1024 * 1024)
    throw Error("Invalid canvas dimensions");
  return size_t(w) * h * 4;
}
SkImageInfo info(int w, int h, SkAlphaType alpha = kUnpremul_SkAlphaType) {
  return SkImageInfo::Make(w, h, kRGBA_8888_SkColorType, alpha);
}
// Finalizers may run on a collector thread. They drop only a lifetime marker.
// The render thread owns all Skia, pool and GL resources, including on
// shutdown.
using Marker = std::shared_ptr<int>;
struct Raster {
  JscCanvasServices sys;
  std::weak_ptr<int> life;
  std::shared_ptr<IsolatedPixelPool> reserve;
  DecodedImage data{};
  std::string source = "Image";
  sk_sp<SkSurface> surface;
  SkPathBuilder path;
  uint64_t texture = 0, serial = 0;
  uint64_t uploadedRevision = 0;
  SkIRect dirty = SkIRect::MakeEmpty();
  explicit Raster(JscCanvasServices services) : sys(services) {}
  ~Raster() { reset(); }
  void reset() {
    if (texture) sys.gfx.destroy_texture(texture);
    texture = 0;
    surface.reset();
    release_decoded_image(data, reserve ? *reserve : sys.pool);
    reserve.reset();
  }
  bool resize(int w, int h, std::shared_ptr<IsolatedPixelPool> spare = {}) {
    auto size = byte_count(w, h);
    // A same-size width/height assignment still resets clip, path and pixels.
    // Rewrap the existing storage without briefly needing two pixel buffers.
    if (surface && data.width == unsigned(w) && data.height == unsigned(h)) {
      auto fresh = SkSurfaces::WrapPixels(info(w,h,kPremul_SkAlphaType), data.pool_pixels, w * 4);
      if (!fresh) throw Error("Skia surface failed");
      surface = std::move(fresh);
      path.reset();
      surface->getCanvas()->clear(SK_ColorTRANSPARENT);
      dirty = SkIRect::MakeWH(w,h);
      ++serial;
      return true;
    }
    auto& arena = spare ? *spare : sys.pool;
    auto* p = arena.allocate(size);
    if (!p) return false;
    auto surf =
        SkSurfaces::WrapPixels(info(w, h, kPremul_SkAlphaType), p, w * 4);
    if (!surf) {
      arena.deallocate(p);
      throw Error("Skia surface failed");
    }
    reset();
    reserve = std::move(spare);
    path.reset();
    surface = std::move(surf);
    data = {unsigned(w),          unsigned(h), unsigned(w * 4),
            ImageFormat::Unknown, p,           size};
    surface->getCanvas()->clear(SK_ColorTRANSPARENT);
    dirty = SkIRect::MakeWH(w, h);
    ++serial;
    return true;
  }
  void mark(SkRect rect, float pad = 1, bool device = false) {
    if (!device) rect = surface->getCanvas()->getTotalMatrix().mapRect(rect);
    rect.outset(pad, pad);
    if (!rect.isFinite() ||
        !rect.intersect(SkRect::MakeWH(data.width, data.height)))
      return;
    dirty.join(rect.roundOut());
    ++serial;
  }
  bool sync() {
    if (!texture)
      texture = sys.gfx.create_texture(
          {data.width, data.height, PixelFormat::Rgba8Unorm, false});
    if (!texture) return false;
    if (dirty.isEmpty()) return true;
    TextureUploadRequest req{
        texture,
        serial,
        static_cast<uint8_t*>(data.pool_pixels),
        data.byte_size,
        data.stride_bytes,
        {unsigned(dirty.x()), unsigned(dirty.y()), unsigned(dirty.width()),
         unsigned(dirty.height())},
        false};
    if (!sys.gfx.upload_texture(req)) return false;
    dirty.setEmpty();
    return true;
  }
};
void path_op(SkPathBuilder& path, const Args& args) {
  int op = args.n(1);
  float a = args.n(2), b = args.n(3), c = args.n(4), d = args.n(5),
        e = args.n(6), f = args.n(7);
  switch (op) {
    case 0:
      path.reset();
      break;
    case 1:
      path.close();
      break;
    case 2:
      path.moveTo(a, b);
      break;
    case 3:
      path.lineTo(a, b);
      break;
    case 4:
      path.addRect(SkRect::MakeXYWH(a, b, c, d));
      break;
    case 5: {
      // arc(x, y, r, startAngleRad, endAngleRad, ccw)
      constexpr double kTwoPi = 6.28318530717958647692;
      constexpr double kRadToDeg = 180.0 / 3.14159265358979323846;
      const bool ccw = f != 0.0f;
      double sweep = static_cast<double>(e) - static_cast<double>(d);
      if (std::abs(sweep) >= kTwoPi) {
        path.addCircle(a, b, std::max(0.0f, c));
      } else {
        if (!ccw && sweep < 0) sweep += kTwoPi;
        if (ccw && sweep > 0) sweep -= kTwoPi;
        const SkRect oval = SkRect::MakeLTRB(a - c, b - c, a + c, b + c);
        path.arcTo(oval, static_cast<SkScalar>(d * kRadToDeg),
                   static_cast<SkScalar>(sweep * kRadToDeg), false);
      }
      break;
    }
    case 6:
      path.quadTo(a, b, c, d);
      break;
    case 7:
      path.cubicTo(a, b, c, d, e, f);
      break;
    default:
      break;
  }
}
void style(SkPaint& p, const Args& a, size_t i, bool stroke) {
  auto c = a.c;
  size_t j = i + 1;
  if (stroke) {
    p.setStyle(SkPaint::kStroke_Style);
    p.setStrokeWidth(a.n(j++));
  }
  float alpha = std::clamp(a.n(j), 0., 1.);
  p.setBlendMode(parse_blend_mode(a.s(j + 1)));
  p.setAntiAlias(true);
  if (JSValueIsString(c, a[i])) {
    auto color = parse_css_color(a.s(i), alpha);
    p.setColor(SkColorSetARGB(color.a, color.r, color.g, color.b));
    return;
  }
  auto kind = number(c, get(c, a[i], "__kind"));
  auto params = get(c, a[i], "__params");
  auto stops = get(c, a[i], "__stops");
  auto at = [&](Value v, unsigned idx) {
    Value e = nullptr;
    auto r = JSObjectGetPropertyAtIndex(c, object(c, v), idx, &e);
    if (e) throw ScriptError{e};
    return r;
  };
  auto param = [&](int index) { return float(number(c, at(params, index))); };
  auto n = number(c, get(c, stops, "length"));
  if (n < 0 || n > 65536 || n != std::floor(n)) throw Error("Invalid gradient");
  if (!n) {
    p.setColor(SK_ColorTRANSPARENT);
    return;
  }
  // Lighting uses two or three ordered stops. Avoid temporary vectors and
  // stable_sort's scratch allocation there. Preserve insertion order on ties.
  std::array<float, 4> localOffsets;
  std::array<SkColor4f, 4> localColors;
  std::vector<float> offsets;
  std::vector<SkColor4f> colors;
  std::vector<std::pair<float, SkColor4f>> list;
  const auto count = static_cast<size_t>(n);
  const bool small = count <= localOffsets.size();
  if (!small) list.reserve(count);
  for (size_t k = 0; k < count; ++k) {
    auto pair = at(stops, k);
    auto col = parse_css_color(text(c, at(pair, 1)));
    float pos = std::clamp(number(c, at(pair, 0)), 0., 1.);
    SkColor4f color{col.r / 255.f, col.g / 255.f, col.b / 255.f, col.a / 255.f};
    if (!small) {
      list.emplace_back(pos, color);
      continue;
    }
    size_t j = k;
    while (j && localOffsets[j-1] > pos) {
      localOffsets[j] = localOffsets[j-1];
      localColors[j] = localColors[j-1];
      --j;
    }
    localOffsets[j] = pos;
    localColors[j] = color;
  }
  if (!small) {
    std::stable_sort(list.begin(), list.end(),
                     [](auto& x, auto& y) { return x.first < y.first; });
    offsets.reserve(count);
    colors.reserve(count);
    for (auto& [pos, col] : list) {
      offsets.push_back(pos);
      colors.push_back(col);
    }
  }
  SkGradient grad(SkGradient::Colors(
      {small ? localColors.data() : colors.data(), count},
      {small ? localOffsets.data() : offsets.data(), count}, SkTileMode::kClamp),
      SkGradient::Interpolation{});
  if (kind == 1) {
    SkPoint points[] = {{param(0), param(1)}, {param(2), param(3)}};
    p.setShader(SkShaders::LinearGradient(points, grad));
  } else
    p.setShader(SkShaders::TwoPointConicalGradient(
        {param(0), param(1)}, param(2), {param(3), param(4)}, param(5), grad));
  p.setAlphaf(alpha);
}
Value read_pixels(Raster& r, const Args& a) {
  int64_t x = a.n(1), y = a.n(2);
  int w = a.n(3), h = a.n(4);
  if (w < 0) {
    x += w;
    w = -w;
  }
  if (h < 0) {
    y += h;
    h = -h;
  }
  auto len = byte_count(w, h);
  auto c = a.c;
  Value e = nullptr;
  auto out =
      JSObjectMakeTypedArray(c, kJSTypedArrayTypeUint8ClampedArray, len, &e);
  if (e || !out) throw Error("ImageData allocation failed");
  auto* ptr = static_cast<uint8_t*>(JSObjectGetTypedArrayBytesPtr(c, out, &e));
  if (e || !ptr) throw Error("ImageData buffer unavailable");
  memset(ptr, 0, len);
  const int64_t left = std::max<int64_t>(0, x), top = std::max<int64_t>(0, y);
  const int64_t right = std::min<int64_t>(r.data.width, x + w),
                bottom = std::min<int64_t>(r.data.height, y + h);
  if (left < right && top < bottom &&
      !r.surface->readPixels(info(right - left, bottom - top),
                             ptr + ((top - y) * w + left - x) * 4, w * 4, left,
                             top))
    throw Error("Pixel read failed");
  auto obj = JSObjectMake(c, nullptr, nullptr);
  set(c, obj, "data", out);
  set(c, obj, "width", JSValueMakeNumber(c, w));
  set(c, obj, "height", JSValueMakeNumber(c, h));
  return obj;
}
void write_pixels(Raster& r, const Args& a) {
  int w = a.n(2), h = a.n(3);
  int64_t x = a.n(4), y = a.n(5);
  auto len = byte_count(w, h);
  auto src = bytes(a.c, a[1], true);
  if (src.size() < len) throw Error("Short ImageData");
  if (x + w <= 0 || y + h <= 0 || x >= r.data.width || y >= r.data.height)
    return;
  r.surface->writePixels(SkPixmap(info(w, h), src.data(), w * 4), x, y);
  r.mark(SkRect::MakeXYWH(x, y, w, h), 0, true);
}
Value png_url(Context c, Raster& r) {
  png_image img{};
  img.version = PNG_IMAGE_VERSION;
  img.width = r.data.width;
  img.height = r.data.height;
  img.format = PNG_FORMAT_RGBA;
  std::vector<uint8_t> pixels(r.data.byte_size);
  png_alloc_size_t len = 0;
  if (!r.surface->readPixels(info(img.width, img.height), pixels.data(),
                             img.width * 4, 0, 0) ||
      !png_image_write_to_memory(&img, nullptr, &len, 0, pixels.data(), 0,
                                 nullptr))
    throw Error("PNG sizing failed");
  std::vector<uint8_t> png(len);
  if (!png_image_write_to_memory(&img, png.data(), &len, 0, pixels.data(), 0,
                                 nullptr))
    throw Error("PNG encoding failed");
  return str(c,
             ("data:image/png;base64," + base64_encode_bytes(png.data(), len))
                 .c_str());
}
void draw_text(Raster& r, const Args& a) {
  auto t = a.s(1);
  float x = a.n(2), y = a.n(3), max = a.n(4),
        size = parse_css_font_size_px(a.s(5));
  auto align = a.s(6), base = a.s(7), fill = a.s(8), stroke = a.s(9);
  float line = a.n(10), alpha = a.n(11);
  auto m = r.sys.fonts.measure_utf8(t, size);
  float scale = max > 0 && max < m.width ? max / m.width : 1;
  float w = m.width * scale;
  if (align == "center")
    x -= w / 2;
  else if (align == "right" || align == "end")
    x -= w;
  if (base == "top" || base == "hanging")
    y += m.ascent;
  else if (base == "middle")
    y += (m.ascent - m.descent) / 2;
  else if (base == "bottom" || base == "ideographic")
    y -= m.descent;
  auto color = [&](const std::string& s) {
    return s.empty() ? ColorRgba{0, 0, 0, 0} : parse_css_color(s, alpha);
  };
  auto canvas = r.surface->getCanvas();
  SkAutoCanvasRestore guard(canvas, true);
  canvas->translate(x, y);
  canvas->scale(scale, 1);
  r.sys.fonts.draw_text_on_skia(canvas, t, 0, 0, size, color(fill),
                                color(stroke), line);
  float pad = line + size * .4f + 4;
  r.mark(
      SkRect::MakeLTRB(-pad, -m.ascent - pad, m.width + pad, m.descent + pad));
}
class Bindings final : public CanvasBindings {
  JSGlobalContextRef ctx;
  JscCanvasServices sys;
  JSClassRef token = nullptr;
  WorkerPool workers{{1, 64, 64}};
  size_t pending = 0;
  bool closing = false;
  bool in_call = false;
  uint64_t presented = 0;
  // The native callback must not survive its owner during context teardown.
  Object callback = nullptr;
  std::unordered_map<int*, std::shared_ptr<Raster>> records;
  std::weak_ptr<Raster> screen;
  std::weak_ptr<IsolatedPixelPool> reserve;
#if defined(NXRPG_JSC_WEBGL)
  WebGL gl;
#endif
  Object wrap(std::shared_ptr<Raster> r) {
    auto m = std::make_shared<int>(0);
    r->life = m;
    records.emplace(m.get(), r);
    auto handle = JSObjectMake(ctx, token, new Marker(m));
    JSReportExtraMemoryCost(ctx, r->data.byte_size);
    return handle;
  }
  std::shared_ptr<Raster> lookup(Value v) {
    if (!JSValueIsObjectOfClass(ctx, v, token))
      throw Error("Invalid canvas/image handle");
    auto m = static_cast<Marker*>(JSObjectGetPrivate(object(ctx, v)));
    if (!m) throw Error("Invalid handle prototype");
    auto it = records.find(m->get());
    if (it == records.end()) throw Error("Released canvas/image");
    return it->second;
  }
  // Retain only pixels of finalized menu handles for a short burst. Destroy
  // the old GL texture and Skia state on this thread before recycling bytes.
  std::array<DecodedImage, 4> idle{};
  size_t churn = 0;
  unsigned idleAge = 0;
  uint64_t reused = 0, swept = 0, gcRequests = 0, resets = 0;
  uint64_t emergencyGC = 0;
  unsigned emergencyCooldown = 0;
  struct Batch { std::string source; int w, h; size_t count; };
  std::vector<Batch> batches;
  void request(const std::string& source, int w, int h) {
    for (auto& b : batches) {
      if (b.w == w && b.h == h && b.source == source) { ++b.count; return; }
    }
    if (batches.size() < 128) batches.push_back({source,w,h,1});
  }
  std::string describe(const IsolatedPixelPool* extra) const {
    auto blocks = [](const IsolatedPixelPool& pool) {
      const auto b = pool.free_blocks();
      return std::to_string(b.free_bytes) + "/" + std::to_string(b.largest_bytes) +
             "/" + std::to_string(b.blocks);
    };
    size_t live = 0, bytes = 0, cached = 0, expired = 0;
    for (const auto& [_, r] : records) {
      if (!r->surface) continue;
      if (r->life.expired()) ++expired;
      else { ++live; bytes += r->data.byte_size; }
    }
    for (const auto& slot : idle) cached += slot.byte_size;
    std::string out = "canvasLive=" + std::to_string(live) + " canvasBytes=" + std::to_string(bytes) +
      " canvasExpired=" + std::to_string(expired) + " cachedBytes=" + std::to_string(cached) +
      " reused=" + std::to_string(reused) + " resets=" + std::to_string(resets) +
      " swept=" + std::to_string(swept) + " gcRequests=" + std::to_string(gcRequests) +
      " emergencyGC=" + std::to_string(emergencyGC) + " mainFree=" + blocks(sys.pool) + " reserveFree=" + (extra ? blocks(*extra) : "off");
    auto top = batches;
    std::sort(top.begin(), top.end(), [](const Batch& a, const Batch& b) {
      return a.count * a.w * a.h > b.count * b.w * b.h;
    });
    out += " canvasTop=";
    for (size_t i=0; i<top.size() && i<5; ++i) {
      const auto& b = top[i];
      out += (i ? "," : "") + b.source + ":" + std::to_string(b.w) + "x" +
             std::to_string(b.h) + "*" + std::to_string(b.count);
    }
    return out;
  }
  void trim() {
    for (auto& slot : idle)
      if (slot.pool_pixels) release_decoded_image(slot, sys.pool);
  }
  void sweep(bool recycle = true) {
    std::erase_if(records, [&](auto& pair) {
      auto& r = *pair.second;
      if (!r.life.expired()) return false;
      ++swept;
      if (recycle && r.source == "MenuCommand" && !r.reserve && r.surface &&
          r.data.byte_size <= (1u << 20) && pair.second.use_count() == 1) {
        for (auto& slot : idle) if (!slot.pool_pixels) {
          r.surface.reset();
          slot = std::exchange(r.data, DecodedImage{});
          idleAge = 0;
          break;
        }
      }
      return true;
    });
  }
  bool recycleMenu(Raster& r, int w, int h) {
    if (r.source != "MenuCommand") return false;
    for (auto& slot : idle) {
      if (!slot.pool_pixels || slot.width != unsigned(w) || slot.height != unsigned(h)) continue;
      auto fresh = SkSurfaces::WrapPixels(info(w,h,kPremul_SkAlphaType), slot.pool_pixels, w * 4);
      if (!fresh) throw Error("Skia surface failed");
      r.data = std::exchange(slot, DecodedImage{});
      r.surface = std::move(fresh);
      r.surface->getCanvas()->clear(SK_ColorTRANSPARENT);
      r.dirty = SkIRect::MakeWH(w,h);
      ++r.serial;
      ++reused;
      return true;
    }
    return false;
  }
  void reclaim() {
    // JSC may defer collection. Only the VM owner can sweep released rasters.
    trim();
    ++gcRequests;
    JSGarbageCollect(ctx);
    sweep(false);
  }
  void resize(Raster& raster, int w, int h) {
    if (raster.resize(w, h)) return;
    reclaim();
    if (raster.resize(w, h)) return;
    // On scene overlap a large surface may not fit in any contiguous TLSF
    // block. Allocate one bounded second arena, released with its last raster.
    if (sys.canvas_reserve_bytes && byte_count(w,h) <= sys.canvas_reserve_bytes) {
      auto spare = reserve.lock();
      if (!spare) {
        spare = std::make_shared<IsolatedPixelPool>(sys.canvas_reserve_bytes);
        reserve = spare;
      }
      if (raster.resize(w, h, spare)) return;
      if (!emergencyCooldown && byte_count(w,h) <= sys.pool.stats().capacity_bytes) {
        emergencyCooldown = 60;
        ++emergencyGC;
        JSSynchronousGarbageCollectForDebugging(ctx);
        sweep(false);
        if (raster.resize(w,h) || raster.resize(w,h,spare)) return;
      }
      throw Error("Canvas pool exhausted after retry: " + std::to_string(w) + "x" +
                  std::to_string(h) + " source=" + raster.source + " " + describe(spare.get()));
    }
    throw Error("Canvas pool exhausted after retry: " + std::to_string(w) + "x" +
                std::to_string(h) + " source=" + raster.source + " " + describe(reserve.lock().get()));
  }
  bool submitDecode(std::shared_ptr<Raster> r,
                    std::shared_ptr<std::vector<uint8_t>> input,
                    Object resolve, Object reject, bool retry) {
    try {
      auto pressure = std::make_shared<bool>(false);
      return workers.submit(
          [r, input, pressure] {
            const auto failures = r->sys.pool.stats().failed_allocations;
            try {
              if (!r->sys.decoder.decode_into_pool(*input, r->sys.pool, r->data))
                r->reset();
            } catch (...) {
              r->reset();
            }
            *pressure = r->sys.pool.stats().failed_allocations > failures;
          },
          [this, r, input, resolve, reject, pressure, retry] {
            // Keep the same protected promise and pending slot across one retry.
            if (!closing && !retry && !r->data.pool_pixels && *pressure) {
              reclaim();
              if (submitDecode(r, input, resolve, reject, true)) return;
            }
            --pending;
            if (!closing) {
              Value result = nullptr;
              bool ok = false;
              try {
                if (!r->data.pool_pixels) throw Error("Image decode failed");
                auto obj = JSObjectMake(ctx, nullptr, nullptr);
                set(ctx, obj, "width", JSValueMakeNumber(ctx, r->data.width));
                set(ctx, obj, "height", JSValueMakeNumber(ctx, r->data.height));
                set(ctx, obj, "id", wrap(r));
                result = obj;
                ok = true;
              } catch (...) {
                auto msg = str(ctx, "Image decode failed");
                result = JSObjectMakeError(ctx, 1, &msg, nullptr);
              }
              JSObjectCallAsFunction(ctx, ok ? resolve : reject, nullptr, 1,
                                     &result, nullptr);
            }
            JSValueUnprotect(ctx, resolve);
            JSValueUnprotect(ctx, reject);
          });
    } catch (...) {
      return false;
    }
  }
  Value decode(Value v) {
    if (pending >= 64 || closing) throw Error("Image queue full");
    auto data = bytes(ctx, v);
    auto input = std::make_shared<std::vector<uint8_t>>(data.begin(), data.end());
    auto r = std::make_shared<Raster>(sys);
    Object resolve = nullptr, reject = nullptr;
    Value e = nullptr;
    auto promise = JSObjectMakeDeferredPromise(ctx, &resolve, &reject, &e);
    if (e || !promise) throw Error("Cannot create decode promise");
    JSValueProtect(ctx, resolve);
    JSValueProtect(ctx, reject);
    const bool submitted = submitDecode(r, input, resolve, reject, false);
    if (!submitted) {
      JSValueUnprotect(ctx, resolve);
      JSValueUnprotect(ctx, reject);
      throw Error("Image queue unavailable");
    }
    ++pending;
    return promise;
  }
  Value run(const Args& a, std::string_view op) {
    auto none = JSValueMakeUndefined(ctx);
#if defined(NXRPG_JSC_WEBGL)
    if (op.starts_with("gl.")) {
      if(op=="gl.nativeImage" || op=="gl.imageSource") {
        auto r=lookup(a[op=="gl.nativeImage"?0:1]);
        const bool fast = op == "gl.nativeImage";
        const auto result = gl.image(a, fast, r->data, r->life, r->serial,
                                     !!r->surface, r->dirty, r->uploadedRevision);
        if (fast && JSValueToNumber(ctx, result, nullptr) == 1) {
          r->uploadedRevision = r->serial;
          r->dirty.setEmpty();
        }
        return result;
      }
      return gl.call(a,op.substr(3));
    }
#endif
    if (op == "now")
      return JSValueMakeNumber(
          ctx, std::chrono::duration<double, std::milli>(
                   std::chrono::steady_clock::now().time_since_epoch())
                   .count());
    if (op == "decode") return decode(a[0]);
    if (op == "create") {
      sweep();
      auto r = std::make_shared<Raster>(sys);
      const int w = a.n(1), h = a.n(2);
      const auto size = byte_count(w,h);
      const auto source = a.count > 3 ? a.s(3) : "Canvas";
      r->source = source == "MenuCommand" || source == "Menu" || source == "Save" ? source : "Canvas";
      request(r->source,w,h);
      if (r->source == "MenuCommand" || r->source == "Menu" || r->source == "Save") churn += size;
      if (!recycleMenu(*r,w,h)) resize(*r,w,h);
      return wrap(r);
    }
    if (op == "measure_text") {
      auto m = sys.fonts.measure_utf8(a.s(0), parse_css_font_size_px(a.s(1)));
      auto o = JSObjectMake(ctx, nullptr, nullptr);
      set(ctx, o, "width", JSValueMakeNumber(ctx, m.width));
      set(ctx, o, "actualBoundingBoxAscent", JSValueMakeNumber(ctx, m.ascent));
      set(ctx, o, "actualBoundingBoxDescent",
          JSValueMakeNumber(ctx, m.descent));
      return o;
    }
    auto r = lookup(a[0]);
    if (op == "release") {
      records.erase(r->life.lock().get());
      return none;
    }
    if (!r->surface) throw Error("Expected canvas");
    if (op == "resize") {
      const auto oldBytes = r->data.byte_size;
      const int w = a.n(1), h = a.n(2);
      byte_count(w,h);
      request("Resize", w, h);
      if (r->data.width == unsigned(w) && r->data.height == unsigned(h)) ++resets;
      resize(*r, w, h);
      if (r->data.byte_size > oldBytes) JSReportExtraMemoryCost(ctx, r->data.byte_size - oldBytes);
      return none;
    }
    if (op == "screen") {
      screen = r;
      presented = 0;
      return none;
    }
    if (op == "sync") {
#if defined(NXRPG_JSC_WEBGL)
      if (gl.active) throw Error("Use the WebGL texture binding for uploads");
#endif
      return JSValueMakeBoolean(ctx, r->sync());
    }
    if (op == "get_image_data") return read_pixels(*r, a);
    if (op == "to_data_url") return png_url(ctx, *r);
    auto surface = r->surface;
    auto canvas = surface->getCanvas();
    SkPaint paint;
    if (op == "save")
      canvas->save();
    else if (op == "restore") {
      if (canvas->getSaveCount() > 1) canvas->restore();
    } else if (op == "translate")
      canvas->translate(a.n(1), a.n(2));
    else if (op == "scale")
      canvas->scale(a.n(1), a.n(2));
    else if (op == "rotate")
      canvas->rotate(a.n(1) * 57.29577951308232);
    else if (op == "transform") {
      auto m = SkMatrix::MakeAll(a.n(1), a.n(3), a.n(5), a.n(2), a.n(4), a.n(6),
                                 0, 0, 1);
      if (JSValueToBoolean(ctx, a[7]))
        canvas->setMatrix(m);
      else
        canvas->concat(m);
    } else if (op == "put_image_data")
      write_pixels(*r, a);
    else if (op == "draw_text")
      draw_text(*r, a);
    else if (op == "path_op")
      path_op(r->path, a);
    else if (op == "clip")
      canvas->clipPath(r->path.snapshot(), true);
    else if (op == "draw_image") {
      auto id = get(ctx, a[1], "__imgId");
      if (!JSValueIsObject(ctx, id)) id = get(ctx, a[1], "__canvasId");
      auto src = lookup(id);
      auto& d = src->data;
      sk_sp<SkImage> image = src->surface
                                 ? src->surface->makeImageSnapshot()
                                 : SkImages::RasterFromPixmap(
                                       SkPixmap(info(d.width, d.height),
                                                d.pool_pixels, d.stride_bytes),
                                       nullptr, nullptr);
      if (!image) throw Error("Image unavailable");
      paint.setAlphaf(std::clamp(a.n(10), 0., 1.));
      paint.setBlendMode(parse_blend_mode(a.s(11)));
      auto dst = a.rect(6);
      canvas->drawImageRect(
          image, a.rect(2), dst,
          SkSamplingOptions(a.count > 12 && !JSValueToBoolean(ctx, a[12])
                                ? SkFilterMode::kNearest
                                : SkFilterMode::kLinear),
          &paint, SkCanvas::kStrict_SrcRectConstraint);
      r->mark(dst);
    } else if (op == "fill_path" || op == "stroke_path") {
      style(paint, a, 1, op == "stroke_path");
      auto path = r->path.snapshot();
      canvas->drawPath(path, paint);
      r->mark(paint.computeFastBounds(path.getBounds(), &bounds));
    } else if (op == "fill_rect" || op == "stroke_rect" || op == "clear_rect") {
      auto rect = a.rect(1);
      if (op == "clear_rect")
        paint.setBlendMode(SkBlendMode::kClear);
      else
        style(paint, a, 5, op == "stroke_rect");
      canvas->drawRect(rect, paint);
      r->mark(paint.computeFastBounds(rect, &bounds));
    } else
      throw Error("Unknown canvas operation");
    return none;
  }
  SkRect bounds;
  static Value call(Context c, Object fn, Object, size_t n, const Value args[],
                    Value* ex) {
    auto self = static_cast<Bindings*>(JSObjectGetPrivate(fn));
    try {
      if (!n || !self || self->closing) throw Error("Closed canvas runtime");
      // A property getter must not resize or close a surface mid-draw.
      if (self->in_call) throw Error("Reentrant canvas operation");
      self->in_call = true;
      struct Guard {
        bool& busy;
        ~Guard() { busy = false; }
      } guard{self->in_call};
      return self->run({c, n - 1, args + 1}, text(c, args[0]));
    } catch (ScriptError e) {
      *ex = e.value;
    } catch (const std::exception& e) {
      auto msg = str(c, e.what());
      *ex = JSObjectMakeError(c, 1, &msg, nullptr);
    } catch (...) {
      *ex = str(c, "Canvas failure");
    }
    return JSValueMakeUndefined(c);
  }

 public:
  Bindings(JSGlobalContextRef c, JscCanvasServices s) : ctx(c), sys(s) {}
  bool init() {
    JSClassDefinition d = kJSClassDefinitionEmpty;
    d.finalize = [](Object o) {
      delete static_cast<Marker*>(JSObjectGetPrivate(o));
    };
    token = JSClassCreate(&d);
    d = kJSClassDefinitionEmpty;
    d.callAsFunction = call;
    auto cls = JSClassCreate(&d);
    callback = JSObjectMake(ctx, cls, this);
    JSValueProtect(ctx, callback);
    JSClassRelease(cls);
    set(ctx, JSContextGetGlobalObject(ctx), "__nx_canvas", callback);
    if (!workers.start()) return false;
    const char* glue = R"JS((g=>{
 const native=g.__nx_canvas;
 for(const op of 'create resize save restore translate scale rotate transform clear_rect fill_rect stroke_rect path_op fill_path stroke_path clip draw_image measure_text draw_text get_image_data put_image_data to_data_url sync release'.split(' '))
   g['__nx_c2d_'+op]=(...args)=>native(op,...args);
 g.__nx_c2d_create=(canvas,w,h)=>native('create',canvas,w,h,
   g.__nxCanvasSource==='MenuCommand'?'MenuCommand':
   typeof g.Scene_Menu==='function' && g.SceneManager?._scene instanceof g.Scene_Menu?'Menu':
   typeof g.Scene_Save==='function' && g.SceneManager?._scene instanceof g.Scene_Save?'Save':'Canvas');
 g.__nx_now_ms=()=>native('now');
 g.__nx_set_screen_canvas=id=>native('screen',id);
 g.__nx_img_decode_async=async bytes=>native('decode',bytes);
 // The object-valued handle itself owns the GC marker.
 g.__nx_img_bind_gc=(image,id)=>{image.__imgId=id};
 g.__nx_img_release=id=>native('release',id);
 g.__nx_create_webgl2=()=>null;
})(globalThis);)JS";
    const char* extras = R"JS((()=>{
 const proto=OffscreenCanvas.prototype;
 proto.close=function(){if(this.__canvasId){__nx_c2d_release(this.__canvasId);this.__canvasId=null;}};
 proto.syncTexture=function(){return __nx_c2d_sync(this.__canvasId)};
 for(const [key,field] of [['width','_w'],['height','_h']]) Object.defineProperty(proto,key,{get(){return this[field]},set(v){
   const n=Math.max(1,Math.floor(+v||1));
   __nx_c2d_resize(this.__canvasId,key==='width'?n:this.width,key==='height'?n:this.height);
   this[field]=n;
   if(this._ctx2d)Object.assign(this._ctx2d,new CanvasRenderingContext2D(this));
 }});
 const p=CanvasRenderingContext2D.prototype, save=p.save;
 p.save=function(){save.call(this);const s=this._stateStack[this._stateStack.length-1];
 for(const key of ['lineJoin','lineCap','miterLimit','shadowOffsetX','shadowOffsetY','imageSmoothingEnabled'])s[key]=this[key]};
 p.createImageData=function(w,h){if(typeof w==='object'){h=w.height;w=w.width;}
 w=Math.abs(Math.trunc(w));h=Math.abs(Math.trunc(h));if(!w||!h||w>16384||h>16384||w*h>67108864)throw new RangeError('Invalid ImageData');
 return {width:w,height:h,data:new Uint8ClampedArray(w*h*4)};};
})();)JS";
    const char* scripts[]={glue,kWebGameRuntimePrelude,extras,
#if defined(NXRPG_JSC_WEBGL)
      webglPrelude,
#endif
    };
    for (auto script : scripts) {
      Value e = nullptr;
      JSEvaluateScript(ctx, Key(script).s, nullptr, nullptr, 1, &e);
      if (e) return false;
    }
    return true;
  }
  ~Bindings() override {
    closing = true;
    if (callback) {
      JSObjectSetPrivate(callback, nullptr);
      JSValueUnprotect(ctx, callback);
    }
    workers.stop_and_drain();
    trim();
    records.clear();
    if (token) JSClassRelease(token);
  }
  void pump() override {
    if (emergencyCooldown) --emergencyCooldown;
    workers.pump_completions();
    // Ask JSC between frames after a burst, not after every menu refresh.
    if (churn >= (8u << 20)) {
      churn = 0;
      ++gcRequests;
      JSGarbageCollect(ctx);
    }
    sweep();
    if (idleAge < 3 && ++idleAge == 3) trim();
  }
  std::string diagnostics() override {
    auto out = describe(reserve.lock().get());
    batches.clear();
    return out;
  }
  size_t reserve_used() const override {
    auto arena = reserve.lock();
    return arena ? arena->stats().used_bytes : 0;
  }
  bool flush() override {
#if defined(NXRPG_JSC_WEBGL)
    if(gl.active) return std::exchange(gl.drew,false);
#endif
    auto r = screen.lock();
    if (!r || r->serial == presented || !r->sync()) return false;
    sys.gfx.begin_frame();
    if (!sys.gfx.blit_texture_to_screen(r->texture)) return false;
    presented = r->serial;
    return true;
  }
};
}  // namespace
std::unique_ptr<CanvasBindings> install_canvas(JSGlobalContextRef ctx,
                                               JscCanvasServices services) {
  auto b = std::make_unique<Bindings>(ctx, services);
  if (!b->init()) return {};
  return b;
}
}  // namespace nxrpg::jsc_mvz

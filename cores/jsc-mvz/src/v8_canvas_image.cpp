#include "v8_runtime_internal.hpp"

#if defined(NXRPG_HAS_SWITCH_V8)
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <png.h>
#include <string>
#include <vector>

#if defined(NXRPG_HAS_SKIA)
#include "include/core/SkBlendMode.h"
#include "include/core/SkCanvas.h"
#include "include/core/SkColor.h"
#include "include/core/SkImage.h"
#include "include/core/SkImageInfo.h"
#include "include/core/SkMatrix.h"
#include "include/core/SkPaint.h"
#include "include/core/SkPathBuilder.h"
#include "include/core/SkPixmap.h"
#include "include/core/SkRect.h"
#include "include/core/SkSamplingOptions.h"
#include "include/core/SkSurface.h"
#include "include/effects/SkGradient.h"
#endif

namespace nxrpg::jsc_mvz {

namespace {

inline double arg_num(v8::Local<v8::Context> ctx, const v8::FunctionCallbackInfo<v8::Value>& info, int idx, double def = 0.0) {
  if (idx >= info.Length() || info[idx]->IsUndefined() || info[idx]->IsNull()) return def;
  return info[idx]->NumberValue(ctx).FromMaybe(def);
}

inline std::uint64_t arg_u64(v8::Local<v8::Context> ctx, const v8::FunctionCallbackInfo<v8::Value>& info, int idx) {
  const double d = arg_num(ctx, info, idx, 0.0);
  return d > 0.0 ? static_cast<std::uint64_t>(d) : 0ULL;
}

inline std::uint8_t clamp_u8(double v) {
  if (v <= 0.0) return 0;
  if (v >= 255.0) return 255;
  return static_cast<std::uint8_t>(std::lround(v));
}

int hex_nibble(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
  if (c >= 'A' && c <= 'F') return 10 + (c - 'A');
  return -1;
}

std::string trim_ascii(std::string_view sv) {
  std::size_t a = 0;
  while (a < sv.size() && std::isspace(static_cast<unsigned char>(sv[a]))) ++a;
  std::size_t b = sv.size();
  while (b > a && std::isspace(static_cast<unsigned char>(sv[b - 1]))) --b;
  std::string out;
  out.reserve(b - a);
  for (std::size_t i = a; i < b; ++i) {
    out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(sv[i]))));
  }
  return out;
}

ColorRgba parse_css_color(std::string_view raw, float global_alpha = 1.0f) {
  const std::string s = trim_ascii(raw);
  ColorRgba c{0, 0, 0, 255};
  bool parsed = false;

  if (!s.empty() && s[0] == '#') {
    const std::size_t len = s.size() - 1;
    if (len == 3 || len == 4) {
      const int r = hex_nibble(s[1]);
      const int g = hex_nibble(s[2]);
      const int b = hex_nibble(s[3]);
      const int a = len == 4 ? hex_nibble(s[4]) : 15;
      if (r >= 0 && g >= 0 && b >= 0 && a >= 0) {
        c = {static_cast<std::uint8_t>(r * 17), static_cast<std::uint8_t>(g * 17),
             static_cast<std::uint8_t>(b * 17), static_cast<std::uint8_t>(a * 17)};
        parsed = true;
      }
    } else if (len == 6 || len == 8) {
      auto byte2 = [&](std::size_t off) -> int {
        const int hi = hex_nibble(s[off]);
        const int lo = hex_nibble(s[off + 1]);
        return (hi >= 0 && lo >= 0) ? (hi * 16 + lo) : -1;
      };
      const int r = byte2(1), g = byte2(3), b = byte2(5);
      const int a = len == 8 ? byte2(7) : 255;
      if (r >= 0 && g >= 0 && b >= 0 && a >= 0) {
        c = {static_cast<std::uint8_t>(r), static_cast<std::uint8_t>(g),
             static_cast<std::uint8_t>(b), static_cast<std::uint8_t>(a)};
        parsed = true;
      }
    }
  } else if (s.rfind("rgba(", 0) == 0 || s.rfind("rgb(", 0) == 0) {
    const std::size_t lp = s.find('(');
    const std::size_t rp = s.rfind(')');
    if (lp != std::string::npos && rp != std::string::npos && rp > lp) {
      const std::string body = s.substr(lp + 1, rp - lp - 1);
      double vals[4] = {0.0, 0.0, 0.0, 1.0};
      int idx = 0;
      const char* p = body.c_str();
      while (*p && idx < 4) {
        while (*p && (std::isspace(static_cast<unsigned char>(*p)) || *p == ',' || *p == '/')) ++p;
        if (!*p) break;
        char* end = nullptr;
        double v = std::strtod(p, &end);
        if (end == p) break;
        if (*end == '%') {
          ++end;
          v = (idx < 3) ? (v * 2.55) : (v * 0.01);
        }
        vals[idx++] = v;
        p = end;
      }
      if (idx >= 3) {
        c = {clamp_u8(vals[0]), clamp_u8(vals[1]), clamp_u8(vals[2]),
             clamp_u8((idx >= 4 ? vals[3] : 1.0) * 255.0)};
        parsed = true;
      }
    }
  } else {
    struct Named {
      const char* name;
      ColorRgba color;
    };
    static constexpr Named kNamed[] = {
        {"transparent", {0, 0, 0, 0}},
        {"black", {0, 0, 0, 255}},
        {"white", {255, 255, 255, 255}},
        {"red", {255, 0, 0, 255}},
        {"green", {0, 128, 0, 255}},
        {"lime", {0, 255, 0, 255}},
        {"blue", {0, 0, 255, 255}},
        {"yellow", {255, 255, 0, 255}},
        {"cyan", {0, 255, 255, 255}},
        {"aqua", {0, 255, 255, 255}},
        {"magenta", {255, 0, 255, 255}},
        {"fuchsia", {255, 0, 255, 255}},
        {"gray", {128, 128, 128, 255}},
        {"grey", {128, 128, 128, 255}},
        {"silver", {192, 192, 192, 255}},
        {"orange", {255, 165, 0, 255}},
        {"gold", {255, 215, 0, 255}},
        {"purple", {128, 0, 128, 255}},
        {"pink", {255, 192, 203, 255}},
        {"navy", {0, 0, 128, 255}},
        {"maroon", {128, 0, 0, 255}},
        {"teal", {0, 128, 128, 255}},
        {"olive", {128, 128, 0, 255}},
    };
    for (const auto& n : kNamed) {
      if (s == n.name) {
        c = n.color;
        parsed = true;
        break;
      }
    }
  }
  if (!parsed) c = {0, 0, 0, 255};

  const float a = std::clamp(global_alpha, 0.0f, 1.0f);
  c.a = static_cast<std::uint8_t>(std::lround(static_cast<double>(c.a) * a));
  return c;
}

float parse_css_font_size_px(std::string_view font_str) {
  const std::string s = trim_ascii(font_str);
  const char* p = s.c_str();
  while (*p) {
    if (std::isdigit(static_cast<unsigned char>(*p)) || (*p == '.' && std::isdigit(static_cast<unsigned char>(p[1])))) {
      char* end = nullptr;
      const double v = std::strtod(p, &end);
      if (end > p) {
        if (std::strncmp(end, "px", 2) == 0) return static_cast<float>(std::clamp(v, 1.0, 512.0));
        if (std::strncmp(end, "pt", 2) == 0) return static_cast<float>(std::clamp(v * 1.333333, 1.0, 512.0));
        if (std::strncmp(end, "em", 2) == 0 || std::strncmp(end, "rem", 3) == 0) {
          return static_cast<float>(std::clamp(v * 16.0, 1.0, 512.0));
        }
      }
      p = end > p ? end : (p + 1);
    } else {
      ++p;
    }
  }
  return 16.0f;
}

#if defined(NXRPG_HAS_SKIA)
SkBlendMode parse_blend_mode(std::string_view op) {
  if (op == "source-over") return SkBlendMode::kSrcOver;
  if (op == "copy") return SkBlendMode::kSrc;
  if (op == "source-in") return SkBlendMode::kSrcIn;
  if (op == "source-out") return SkBlendMode::kSrcOut;
  if (op == "source-atop") return SkBlendMode::kSrcATop;
  if (op == "destination-over") return SkBlendMode::kDstOver;
  if (op == "destination-in") return SkBlendMode::kDstIn;
  if (op == "destination-out") return SkBlendMode::kDstOut;
  if (op == "destination-atop") return SkBlendMode::kDstATop;
  if (op == "lighter") return SkBlendMode::kPlus;
  if (op == "xor") return SkBlendMode::kXor;
  if (op == "multiply") return SkBlendMode::kMultiply;
  if (op == "screen") return SkBlendMode::kScreen;
  if (op == "overlay") return SkBlendMode::kOverlay;
  if (op == "darken") return SkBlendMode::kDarken;
  if (op == "lighten") return SkBlendMode::kLighten;
  return SkBlendMode::kSrcOver;
}

void apply_style_to_paint(
    v8::Isolate* iso,
    v8::Local<v8::Context> ctx,
    v8::Local<v8::Value> style_val,
    float global_alpha,
    std::string_view composite_op,
    SkPaint& paint) {
  paint.setAntiAlias(true);
  paint.setBlendMode(parse_blend_mode(composite_op));
  const float alpha = std::clamp(global_alpha, 0.0f, 1.0f);

  if (style_val->IsObject() && !style_val->IsString()) {
    auto obj = style_val.As<v8::Object>();
    v8::Local<v8::Value> kind_val;
    if (obj->Get(ctx, to_v8_str(iso, "__kind")).ToLocal(&kind_val) && kind_val->IsNumber()) {
      const int kind = kind_val->Int32Value(ctx).FromMaybe(0);
      v8::Local<v8::Value> params_val, stops_val;
      if (obj->Get(ctx, to_v8_str(iso, "__params")).ToLocal(&params_val) && params_val->IsArray() &&
          obj->Get(ctx, to_v8_str(iso, "__stops")).ToLocal(&stops_val) && stops_val->IsArray()) {
        auto params = params_val.As<v8::Array>();
        auto stops = stops_val.As<v8::Array>();
        struct Stop {
          float pos;
          SkColor4f col;
        };
        std::vector<Stop> parsed_stops;
        const std::uint32_t sc = stops->Length();
        parsed_stops.reserve(sc);
        for (std::uint32_t i = 0; i < sc; ++i) {
          v8::Local<v8::Value> item;
          if (!stops->Get(ctx, i).ToLocal(&item) || !item->IsArray()) continue;
          auto pair = item.As<v8::Array>();
          v8::Local<v8::Value> pv, cv;
          if (!pair->Get(ctx, 0).ToLocal(&pv) || !pair->Get(ctx, 1).ToLocal(&cv)) continue;
          const float pos = std::clamp(static_cast<float>(pv->NumberValue(ctx).FromMaybe(0.0)), 0.0f, 1.0f);
          const ColorRgba rgba = parse_css_color(v8_str(iso, cv), 1.0f);
          parsed_stops.push_back({pos, SkColor4f{rgba.r / 255.0f, rgba.g / 255.0f, rgba.b / 255.0f, rgba.a / 255.0f}});
        }
        std::stable_sort(parsed_stops.begin(), parsed_stops.end(),
                         [](const Stop& a, const Stop& b) { return a.pos < b.pos; });
        if (!parsed_stops.empty()) {
          std::vector<SkColor4f> colors;
          std::vector<float> positions;
          colors.reserve(parsed_stops.size());
          positions.reserve(parsed_stops.size());
          for (const auto& st : parsed_stops) {
            colors.push_back(st.col);
            positions.push_back(st.pos);
          }
          SkGradient::Colors gc(colors, positions, SkTileMode::kClamp);
          SkGradient grad(gc, SkGradient::Interpolation{});
          auto pget = [&](std::uint32_t idx) -> float {
            v8::Local<v8::Value> v;
            return params->Get(ctx, idx).ToLocal(&v) ? static_cast<float>(v->NumberValue(ctx).FromMaybe(0.0)) : 0.0f;
          };
          sk_sp<SkShader> shader;
          if (kind == 1) {
            const SkPoint pts[2] = {{pget(0), pget(1)}, {pget(2), pget(3)}};
            shader = SkShaders::LinearGradient(pts, grad);
          } else if (kind == 2) {
            shader = SkShaders::TwoPointConicalGradient(
                {pget(0), pget(1)}, std::max(0.0f, pget(2)),
                {pget(3), pget(4)}, std::max(0.0f, pget(5)), grad);
          }
          if (shader) {
            paint.setShader(std::move(shader));
            paint.setAlphaf(alpha);
            return;
          }
        }
      }
    }
  }

  const ColorRgba c = parse_css_color(v8_str(iso, style_val), alpha);
  paint.setColor(SkColorSetARGB(c.a, c.r, c.g, c.b));
}

bool allocate_canvas_backing(WebGameRuntime::Impl* rt, NativeCanvasRecord& rec, std::uint32_t w, std::uint32_t h) {
  rec.surface.reset();
  if (rec.pixels && rt->sys.pixel_pool) {
    rt->sys.pixel_pool->deallocate(rec.pixels);
    rec.pixels = nullptr;
    rec.byte_size = 0;
  }
  rec.width = std::max(1u, w);
  rec.height = std::max(1u, h);
  rec.stride_bytes = rec.width * 4u;
  rec.byte_size = static_cast<std::size_t>(rec.width) * rec.height * 4u;
  if (!rt->sys.pixel_pool) return false;
  rec.pixels = static_cast<std::uint8_t*>(rt->sys.pixel_pool->allocate(rec.byte_size, 64));
  if (!rec.pixels && rt->isolate) {
    // Reclaim dead OffscreenCanvas / NativeImage objects via V8 GC and retry once.
    rt->isolate->LowMemoryNotification();
    rec.pixels = static_cast<std::uint8_t*>(rt->sys.pixel_pool->allocate(rec.byte_size, 64));
  }
  if (!rec.pixels) {
    rec.byte_size = 0;
    sync_external_memory(rt);
    return false;
  }
  std::memset(rec.pixels, 0, rec.byte_size);
  const SkImageInfo info = SkImageInfo::Make(
      static_cast<int>(rec.width), static_cast<int>(rec.height),
      kRGBA_8888_SkColorType, kPremul_SkAlphaType);
  rec.surface = SkSurfaces::WrapPixels(info, rec.pixels, rec.stride_bytes, nullptr);
  rec.mark_dirty_all();
  sync_external_memory(rt);
  return rec.surface != nullptr;
}

void mark_transformed_dirty(NativeCanvasRecord& rec, const SkRect& local_rect, float pad = 1.0f) {
  if (!rec.surface) {
    rec.mark_dirty_all();
    return;
  }
  SkRect mapped = rec.surface->getCanvas()->getTotalMatrix().mapRect(local_rect);
  mapped.outset(pad, pad);
  rec.mark_dirty_rect(
      static_cast<int>(std::floor(mapped.fLeft)),
      static_cast<int>(std::floor(mapped.fTop)),
      static_cast<int>(std::ceil(mapped.fRight)),
      static_cast<int>(std::ceil(mapped.fBottom)));
}
#endif

void on_image_gc_weak(const v8::WeakCallbackInfo<NativeImageRecord>& data) {
  auto* rec = data.GetParameter();
  if (!rec || !rec->owner) return;
  auto* rt = rec->owner;
  const std::uint64_t id = rec->id;
  rec->weak_ref.Reset();
  auto it = rt->images.find(id);
  if (it != rt->images.end()) {
    if (rt->sys.pixel_pool && it->second->image.pool_pixels) {
      rt->retired_image_bytes += it->second->image.byte_size;
      ++rt->image_closes;
      release_decoded_image(it->second->image, *rt->sys.pixel_pool);
    }
    rt->images.erase(it);
    // Never call V8 APIs (including ExternalMemoryAccounter) inside a first-pass weak callback!
    rt->ext_mem_dirty = true;
  }
}

void on_canvas_gc_weak(const v8::WeakCallbackInfo<NativeCanvasRecord>& data) {
  auto* rec = data.GetParameter();
  if (!rec || !rec->owner) return;
  auto* rt = rec->owner;
  const std::uint64_t id = rec->id;
  rec->weak_ref.Reset();
  auto it = rt->canvases.find(id);
  if (it != rt->canvases.end()) {
#if defined(NXRPG_HAS_SKIA)
    it->second->surface.reset();
#endif
    if (rt->sys.pixel_pool && it->second->pixels) {
      rt->sys.pixel_pool->deallocate(it->second->pixels);
      it->second->pixels = nullptr;
      it->second->byte_size = 0;
    }
    if (rt->screen_canvas_id == id) rt->screen_canvas_id = 0;
    rt->canvases.erase(it);
    rt->ext_mem_dirty = true;
  }
}

NativeCanvasRecord* find_canvas(WebGameRuntime::Impl* rt, std::uint64_t id) {
  if (!rt || id == 0) return nullptr;
  auto it = rt->canvases.find(id);
  return it != rt->canvases.end() ? it->second.get() : nullptr;
}

// --- Image decoding (Wuffs v0.4 + libwebp -> TLSF) ---

void cb_img_decode_async(const v8::FunctionCallbackInfo<v8::Value>& info) {
  v8::Isolate* iso = info.GetIsolate();
  auto ctx = iso->GetCurrentContext();
  auto* rt = runtime_from_isolate(iso);

  v8::Local<v8::Promise::Resolver> resolver;
  if (!v8::Promise::Resolver::New(ctx).ToLocal(&resolver)) return;
  info.GetReturnValue().Set(resolver->GetPromise());

  if (!rt || !rt->sys.image_decoder || !rt->sys.pixel_pool || info.Length() < 1) {
    (void)resolver->Reject(ctx, to_v8_str(iso, "Image decoder unavailable"));
    return;
  }
  const std::uint8_t* ptr = nullptr;
  std::size_t len = 0;
  if (!extract_v8_bytes(info[0], ptr, len) || !ptr || len == 0) {
    (void)resolver->Reject(ctx, to_v8_str(iso, "Invalid image buffer"));
    return;
  }

  auto encoded = std::make_shared<std::vector<std::uint8_t>>(ptr, ptr + len);
  auto decoded = std::make_shared<DecodedImage>();
  auto ok_flag = std::make_shared<bool>(false);
  const std::uint64_t fails_before = rt->sys.pixel_pool->stats().failed_allocations;

  auto finish_on_main = [rt, encoded, decoded, ok_flag, fails_before](v8::Isolate* i, v8::Local<v8::Context> c, v8::Local<v8::Promise::Resolver> res) {
    if (!*ok_flag || !decoded->pool_pixels) {
      if (rt->sys.pixel_pool) release_decoded_image(*decoded, *rt->sys.pixel_pool);
      // If TLSF failed due to pressure or large-block fragmentation, reclaim dead JS surfaces and retry once.
      if (rt->sys.pixel_pool && rt->sys.image_decoder) {
        const auto ps = rt->sys.pixel_pool->stats();
        if (ps.failed_allocations > fails_before || ps.used_bytes * 2 >= ps.capacity_bytes) {
          i->LowMemoryNotification();
          *ok_flag = rt->sys.image_decoder->decode_into_pool(*encoded, *rt->sys.pixel_pool, *decoded);
        }
      }
    }
    if (!*ok_flag || !decoded->pool_pixels) {
      if (rt->sys.pixel_pool) release_decoded_image(*decoded, *rt->sys.pixel_pool);
      (void)res->Reject(c, to_v8_str(i, "Image decode failed"));
      return;
    }
    const std::uint64_t id = rt->next_handle_id++;
    auto rec = std::make_unique<NativeImageRecord>();
    rec->id = id;
    rec->image = *decoded;
    rec->serial = id;
    rec->owner = rt;
    rt->images.emplace(id, std::move(rec));
    sync_external_memory(rt);

    auto obj = v8::Object::New(i);
    (void)obj->Set(c, to_v8_str(i, "id"), v8::Number::New(i, static_cast<double>(id)));
    (void)obj->Set(c, to_v8_str(i, "width"), v8::Integer::NewFromUnsigned(i, decoded->width));
    (void)obj->Set(c, to_v8_str(i, "height"), v8::Integer::NewFromUnsigned(i, decoded->height));
    (void)res->Resolve(c, obj);
  };

  if (!rt->sys.workers) {
    *ok_flag = rt->sys.image_decoder->decode_into_pool(*encoded, *rt->sys.pixel_pool, *decoded);
    finish_on_main(iso, ctx, resolver);
    return;
  }

  const std::uint64_t pid = rt->next_promise_id++;
  rt->pending_promises.emplace(pid, v8::Global<v8::Promise::Resolver>(iso, resolver));
  const bool submitted = rt->sys.workers->submit(
      [rt, encoded, decoded, ok_flag]() {
        *ok_flag = rt->sys.image_decoder->decode_into_pool(*encoded, *rt->sys.pixel_pool, *decoded);
      },
      [rt, pid, finish_on_main]() {
        auto it = rt->pending_promises.find(pid);
        if (it == rt->pending_promises.end()) return;
        v8::Isolate* i = rt->isolate;
        if (!i) {
          rt->pending_promises.erase(it);
          return;
        }
        v8::HandleScope hs(i);
        v8::Local<v8::Context> c = rt->context.Get(i);
        v8::Context::Scope cs(c);
        v8::Local<v8::Promise::Resolver> res = it->second.Get(i);
        rt->pending_promises.erase(it);
        finish_on_main(i, c, res);
      });
  if (!submitted) {
    rt->pending_promises.erase(pid);
    *ok_flag = rt->sys.image_decoder->decode_into_pool(*encoded, *rt->sys.pixel_pool, *decoded);
    finish_on_main(iso, ctx, resolver);
  }
}

void cb_img_bind_gc(const v8::FunctionCallbackInfo<v8::Value>& info) {
  v8::Isolate* iso = info.GetIsolate();
  auto ctx = iso->GetCurrentContext();
  auto* rt = runtime_from_isolate(iso);
  if (!rt || info.Length() < 2 || !info[0]->IsObject()) return;
  const std::uint64_t id = arg_u64(ctx, info, 1);
  auto it = rt->images.find(id);
  if (it == rt->images.end()) return;
  NativeImageRecord* rec = it->second.get();
  rec->weak_ref.Reset(iso, info[0].As<v8::Object>());
  rec->weak_ref.SetWeak(rec, on_image_gc_weak, v8::WeakCallbackType::kParameter);
}

void cb_img_release(const v8::FunctionCallbackInfo<v8::Value>& info) {
  v8::Isolate* iso = info.GetIsolate();
  auto* rt = runtime_from_isolate(iso);
  if (!rt || !rt->sys.pixel_pool) return;
  const std::uint64_t id = arg_u64(iso->GetCurrentContext(), info, 0);
  auto it = rt->images.find(id);
  if (it != rt->images.end()) {
    it->second->weak_ref.Reset();
    if (it->second->image.pool_pixels) {
      rt->retired_image_bytes += it->second->image.byte_size;
      ++rt->image_closes;
      release_decoded_image(it->second->image, *rt->sys.pixel_pool);
    }
    rt->images.erase(it);
    sync_external_memory(rt);
  }
}

void cb_set_screen_canvas(const v8::FunctionCallbackInfo<v8::Value>& info) {
  v8::Isolate* iso = info.GetIsolate();
  auto* rt = runtime_from_isolate(iso);
  if (!rt || info.Length() < 1) return;
  rt->screen_canvas_id = arg_u64(iso->GetCurrentContext(), info, 0);
}

// --- Canvas2D (Pure CPU Skia + FreeType/HarfBuzz multi-font CJK) ---

void cb_c2d_create(const v8::FunctionCallbackInfo<v8::Value>& info) {
  v8::Isolate* iso = info.GetIsolate();
  auto ctx = iso->GetCurrentContext();
  auto* rt = runtime_from_isolate(iso);
  if (!rt) return;
  const bool has_owner = info.Length() >= 3 && info[0]->IsObject();
  const int w_idx = has_owner ? 1 : 0;
  const int h_idx = has_owner ? 2 : 1;
  const auto w = static_cast<std::uint32_t>(std::max(1.0, arg_num(ctx, info, w_idx, 1.0)));
  const auto h = static_cast<std::uint32_t>(std::max(1.0, arg_num(ctx, info, h_idx, 1.0)));
  auto rec = std::make_unique<NativeCanvasRecord>();
  rec->id = rt->next_handle_id++;
  rec->owner = rt;
#if defined(NXRPG_HAS_SKIA)
  (void)allocate_canvas_backing(rt, *rec, w, h);
#endif
  NativeCanvasRecord* raw = rec.get();
  if (has_owner) {
    raw->weak_ref.Reset(iso, info[0].As<v8::Object>());
    raw->weak_ref.SetWeak(raw, on_canvas_gc_weak, v8::WeakCallbackType::kParameter);
  }
  const std::uint64_t id = rec->id;
  rt->canvases.emplace(id, std::move(rec));
  info.GetReturnValue().Set(v8::Number::New(iso, static_cast<double>(id)));
}

void cb_c2d_resize(const v8::FunctionCallbackInfo<v8::Value>& info) {
  v8::Isolate* iso = info.GetIsolate();
  auto ctx = iso->GetCurrentContext();
  auto* rt = runtime_from_isolate(iso);
  auto* rec = find_canvas(rt, arg_u64(ctx, info, 0));
  if (!rec) return;
#if defined(NXRPG_HAS_SKIA)
  const auto w = static_cast<std::uint32_t>(std::max(1.0, arg_num(ctx, info, 1, 1.0)));
  const auto h = static_cast<std::uint32_t>(std::max(1.0, arg_num(ctx, info, 2, 1.0)));
  (void)allocate_canvas_backing(rt, *rec, w, h);
#endif
}

void cb_c2d_save(const v8::FunctionCallbackInfo<v8::Value>& info) {
  v8::Isolate* iso = info.GetIsolate();
  auto* rec = find_canvas(runtime_from_isolate(iso), arg_u64(iso->GetCurrentContext(), info, 0));
#if defined(NXRPG_HAS_SKIA)
  if (rec && rec->surface) rec->surface->getCanvas()->save();
#else
  (void)rec;
#endif
}

void cb_c2d_restore(const v8::FunctionCallbackInfo<v8::Value>& info) {
  v8::Isolate* iso = info.GetIsolate();
  auto* rec = find_canvas(runtime_from_isolate(iso), arg_u64(iso->GetCurrentContext(), info, 0));
#if defined(NXRPG_HAS_SKIA)
  if (rec && rec->surface) rec->surface->getCanvas()->restore();
#else
  (void)rec;
#endif
}

void cb_c2d_translate(const v8::FunctionCallbackInfo<v8::Value>& info) {
  v8::Isolate* iso = info.GetIsolate();
  auto ctx = iso->GetCurrentContext();
  auto* rec = find_canvas(runtime_from_isolate(iso), arg_u64(ctx, info, 0));
#if defined(NXRPG_HAS_SKIA)
  if (rec && rec->surface) {
    rec->surface->getCanvas()->translate(static_cast<SkScalar>(arg_num(ctx, info, 1)), static_cast<SkScalar>(arg_num(ctx, info, 2)));
  }
#else
  (void)rec;
#endif
}

void cb_c2d_scale(const v8::FunctionCallbackInfo<v8::Value>& info) {
  v8::Isolate* iso = info.GetIsolate();
  auto ctx = iso->GetCurrentContext();
  auto* rec = find_canvas(runtime_from_isolate(iso), arg_u64(ctx, info, 0));
#if defined(NXRPG_HAS_SKIA)
  if (rec && rec->surface) {
    rec->surface->getCanvas()->scale(static_cast<SkScalar>(arg_num(ctx, info, 1, 1.0)), static_cast<SkScalar>(arg_num(ctx, info, 2, 1.0)));
  }
#else
  (void)rec;
#endif
}

void cb_c2d_rotate(const v8::FunctionCallbackInfo<v8::Value>& info) {
  v8::Isolate* iso = info.GetIsolate();
  auto ctx = iso->GetCurrentContext();
  auto* rec = find_canvas(runtime_from_isolate(iso), arg_u64(ctx, info, 0));
#if defined(NXRPG_HAS_SKIA)
  if (rec && rec->surface) {
    constexpr double kRadToDeg = 180.0 / 3.14159265358979323846;
    rec->surface->getCanvas()->rotate(static_cast<SkScalar>(arg_num(ctx, info, 1) * kRadToDeg));
  }
#else
  (void)rec;
#endif
}

void cb_c2d_transform(const v8::FunctionCallbackInfo<v8::Value>& info) {
  v8::Isolate* iso = info.GetIsolate();
  auto ctx = iso->GetCurrentContext();
  auto* rec = find_canvas(runtime_from_isolate(iso), arg_u64(ctx, info, 0));
#if defined(NXRPG_HAS_SKIA)
  if (!rec || !rec->surface) return;
  const SkScalar a = static_cast<SkScalar>(arg_num(ctx, info, 1, 1.0));
  const SkScalar b = static_cast<SkScalar>(arg_num(ctx, info, 2, 0.0));
  const SkScalar c = static_cast<SkScalar>(arg_num(ctx, info, 3, 0.0));
  const SkScalar d = static_cast<SkScalar>(arg_num(ctx, info, 4, 1.0));
  const SkScalar e = static_cast<SkScalar>(arg_num(ctx, info, 5, 0.0));
  const SkScalar f = static_cast<SkScalar>(arg_num(ctx, info, 6, 0.0));
  const bool reset = info.Length() >= 8 && info[7]->BooleanValue(iso);
  SkMatrix m = SkMatrix::MakeAll(a, c, e, b, d, f, 0, 0, 1);
  if (reset) rec->surface->getCanvas()->setMatrix(m);
  else rec->surface->getCanvas()->concat(m);
#else
  (void)rec;
#endif
}

void cb_c2d_clear_rect(const v8::FunctionCallbackInfo<v8::Value>& info) {
  v8::Isolate* iso = info.GetIsolate();
  auto ctx = iso->GetCurrentContext();
  auto* rec = find_canvas(runtime_from_isolate(iso), arg_u64(ctx, info, 0));
#if defined(NXRPG_HAS_SKIA)
  if (!rec || !rec->surface) return;
  SkPaint p;
  p.setBlendMode(SkBlendMode::kClear);
  const SkRect r = SkRect::MakeXYWH(
      static_cast<SkScalar>(arg_num(ctx, info, 1)), static_cast<SkScalar>(arg_num(ctx, info, 2)),
      static_cast<SkScalar>(arg_num(ctx, info, 3)), static_cast<SkScalar>(arg_num(ctx, info, 4)));
  rec->surface->getCanvas()->drawRect(r, p);
  mark_transformed_dirty(*rec, r);
#else
  (void)rec;
#endif
}

void cb_c2d_fill_rect(const v8::FunctionCallbackInfo<v8::Value>& info) {
  v8::Isolate* iso = info.GetIsolate();
  auto ctx = iso->GetCurrentContext();
  auto* rec = find_canvas(runtime_from_isolate(iso), arg_u64(ctx, info, 0));
#if defined(NXRPG_HAS_SKIA)
  if (!rec || !rec->surface || info.Length() < 8) return;
  SkPaint p;
  p.setStyle(SkPaint::kFill_Style);
  apply_style_to_paint(iso, ctx, info[5], static_cast<float>(arg_num(ctx, info, 6, 1.0)), v8_str(iso, info[7]), p);
  const SkRect r = SkRect::MakeXYWH(
      static_cast<SkScalar>(arg_num(ctx, info, 1)), static_cast<SkScalar>(arg_num(ctx, info, 2)),
      static_cast<SkScalar>(arg_num(ctx, info, 3)), static_cast<SkScalar>(arg_num(ctx, info, 4)));
  rec->surface->getCanvas()->drawRect(r, p);
  mark_transformed_dirty(*rec, r);
#else
  (void)rec;
#endif
}

void cb_c2d_stroke_rect(const v8::FunctionCallbackInfo<v8::Value>& info) {
  v8::Isolate* iso = info.GetIsolate();
  auto ctx = iso->GetCurrentContext();
  auto* rec = find_canvas(runtime_from_isolate(iso), arg_u64(ctx, info, 0));
#if defined(NXRPG_HAS_SKIA)
  if (!rec || !rec->surface || info.Length() < 9) return;
  SkPaint p;
  p.setStyle(SkPaint::kStroke_Style);
  const float sw = static_cast<float>(std::max(0.0, arg_num(ctx, info, 6, 1.0)));
  p.setStrokeWidth(sw);
  apply_style_to_paint(iso, ctx, info[5], static_cast<float>(arg_num(ctx, info, 7, 1.0)), v8_str(iso, info[8]), p);
  const SkRect r = SkRect::MakeXYWH(
      static_cast<SkScalar>(arg_num(ctx, info, 1)), static_cast<SkScalar>(arg_num(ctx, info, 2)),
      static_cast<SkScalar>(arg_num(ctx, info, 3)), static_cast<SkScalar>(arg_num(ctx, info, 4)));
  rec->surface->getCanvas()->drawRect(r, p);
  mark_transformed_dirty(*rec, r, sw * 0.5f + 2.0f);
#else
  (void)rec;
#endif
}

void cb_c2d_path_op(const v8::FunctionCallbackInfo<v8::Value>& info) {
  v8::Isolate* iso = info.GetIsolate();
  auto ctx = iso->GetCurrentContext();
  auto* rec = find_canvas(runtime_from_isolate(iso), arg_u64(ctx, info, 0));
#if defined(NXRPG_HAS_SKIA)
  if (!rec) return;
  const int op = static_cast<int>(arg_num(ctx, info, 1));
  const SkScalar a = static_cast<SkScalar>(arg_num(ctx, info, 2));
  const SkScalar b = static_cast<SkScalar>(arg_num(ctx, info, 3));
  const SkScalar c = static_cast<SkScalar>(arg_num(ctx, info, 4));
  const SkScalar d = static_cast<SkScalar>(arg_num(ctx, info, 5));
  const SkScalar e = static_cast<SkScalar>(arg_num(ctx, info, 6));
  const SkScalar f = static_cast<SkScalar>(arg_num(ctx, info, 7));
  switch (op) {
    case 0: rec->current_path.reset(); break;
    case 1: rec->current_path.close(); break;
    case 2: rec->current_path.moveTo(a, b); break;
    case 3: rec->current_path.lineTo(a, b); break;
    case 4: rec->current_path.addRect(SkRect::MakeXYWH(a, b, c, d)); break;
    case 5: {
      // arc(x, y, r, startAngleRad, endAngleRad, ccw)
      constexpr double kTwoPi = 6.28318530717958647692;
      constexpr double kRadToDeg = 180.0 / 3.14159265358979323846;
      const bool ccw = f != 0.0f;
      double sweep = static_cast<double>(e) - static_cast<double>(d);
      if (std::abs(sweep) >= kTwoPi) {
        rec->current_path.addCircle(a, b, std::max(0.0f, c));
      } else {
        if (!ccw && sweep < 0) sweep += kTwoPi;
        if (ccw && sweep > 0) sweep -= kTwoPi;
        const SkRect oval = SkRect::MakeLTRB(a - c, b - c, a + c, b + c);
        rec->current_path.arcTo(oval, static_cast<SkScalar>(d * kRadToDeg), static_cast<SkScalar>(sweep * kRadToDeg), false);
      }
      break;
    }
    case 6: rec->current_path.quadTo(a, b, c, d); break;
    case 7: rec->current_path.cubicTo(a, b, c, d, e, f); break;
    default: break;
  }
#else
  (void)rec;
#endif
}

void cb_c2d_fill_path(const v8::FunctionCallbackInfo<v8::Value>& info) {
  v8::Isolate* iso = info.GetIsolate();
  auto ctx = iso->GetCurrentContext();
  auto* rec = find_canvas(runtime_from_isolate(iso), arg_u64(ctx, info, 0));
#if defined(NXRPG_HAS_SKIA)
  if (!rec || !rec->surface || info.Length() < 4) return;
  SkPaint p;
  p.setStyle(SkPaint::kFill_Style);
  apply_style_to_paint(iso, ctx, info[1], static_cast<float>(arg_num(ctx, info, 2, 1.0)), v8_str(iso, info[3]), p);
  const SkPath path = rec->current_path.snapshot();
  rec->surface->getCanvas()->drawPath(path, p);
  mark_transformed_dirty(*rec, path.getBounds(), 2.0f);
#else
  (void)rec;
#endif
}

void cb_c2d_stroke_path(const v8::FunctionCallbackInfo<v8::Value>& info) {
  v8::Isolate* iso = info.GetIsolate();
  auto ctx = iso->GetCurrentContext();
  auto* rec = find_canvas(runtime_from_isolate(iso), arg_u64(ctx, info, 0));
#if defined(NXRPG_HAS_SKIA)
  if (!rec || !rec->surface || info.Length() < 5) return;
  SkPaint p;
  p.setStyle(SkPaint::kStroke_Style);
  p.setStrokeWidth(static_cast<SkScalar>(std::max(0.0, arg_num(ctx, info, 2, 1.0))));
  apply_style_to_paint(iso, ctx, info[1], static_cast<float>(arg_num(ctx, info, 3, 1.0)), v8_str(iso, info[4]), p);
  const SkPath path = rec->current_path.snapshot();
  rec->surface->getCanvas()->drawPath(path, p);
  mark_transformed_dirty(*rec, path.getBounds(), p.getStrokeWidth() * 0.5f + 2.0f);
#else
  (void)rec;
#endif
}

void cb_c2d_clip(const v8::FunctionCallbackInfo<v8::Value>& info) {
  v8::Isolate* iso = info.GetIsolate();
  auto* rec = find_canvas(runtime_from_isolate(iso), arg_u64(iso->GetCurrentContext(), info, 0));
#if defined(NXRPG_HAS_SKIA)
  if (rec && rec->surface) rec->surface->getCanvas()->clipPath(rec->current_path.snapshot(), true);
#else
  (void)rec;
#endif
}

void cb_c2d_draw_image(const v8::FunctionCallbackInfo<v8::Value>& info) {
  v8::Isolate* iso = info.GetIsolate();
  auto ctx = iso->GetCurrentContext();
  auto* rt = runtime_from_isolate(iso);
  auto* dst = find_canvas(rt, arg_u64(ctx, info, 0));
#if defined(NXRPG_HAS_SKIA)
  if (!dst || !dst->surface || info.Length() < 12) return;
  NativePixelView view{};
  if (!extract_native_pixel_view(rt, iso, ctx, info[1], view) || !view.pixels || view.width == 0 || view.height == 0) {
    return;
  }
  const SkRect src_rect = SkRect::MakeXYWH(
      static_cast<SkScalar>(arg_num(ctx, info, 2)), static_cast<SkScalar>(arg_num(ctx, info, 3)),
      static_cast<SkScalar>(arg_num(ctx, info, 4)), static_cast<SkScalar>(arg_num(ctx, info, 5)));
  const SkRect dst_rect = SkRect::MakeXYWH(
      static_cast<SkScalar>(arg_num(ctx, info, 6)), static_cast<SkScalar>(arg_num(ctx, info, 7)),
      static_cast<SkScalar>(arg_num(ctx, info, 8)), static_cast<SkScalar>(arg_num(ctx, info, 9)));
  const float alpha = std::clamp(static_cast<float>(arg_num(ctx, info, 10, 1.0)), 0.0f, 1.0f);
  const std::string comp = v8_str(iso, info[11]);

  const SkImageInfo src_info = SkImageInfo::Make(
      static_cast<int>(view.width), static_cast<int>(view.height),
      kRGBA_8888_SkColorType,
      view.is_premultiplied ? kPremul_SkAlphaType : kUnpremul_SkAlphaType);
  SkPixmap pm(src_info, view.pixels, view.stride_bytes);
  // Copy if drawing a canvas onto itself so src/dst pixels never alias during Skia rasterization.
  const bool self_draw = !view.is_static_image && view.handle_id == dst->id;
  sk_sp<SkImage> img = self_draw
                           ? SkImages::RasterFromPixmapCopy(pm)
                           : SkImages::RasterFromPixmap(pm, nullptr, nullptr);
  if (!img) return;

  SkPaint paint;
  paint.setBlendMode(parse_blend_mode(comp));
  paint.setAlphaf(alpha);
  dst->surface->getCanvas()->drawImageRect(
      img, src_rect, dst_rect,
      SkSamplingOptions(SkFilterMode::kLinear), &paint,
      SkCanvas::kFast_SrcRectConstraint);
  mark_transformed_dirty(*dst, dst_rect, 2.0f);
#else
  (void)dst;
#endif
}

void cb_c2d_measure_text(const v8::FunctionCallbackInfo<v8::Value>& info) {
  v8::Isolate* iso = info.GetIsolate();
  auto ctx = iso->GetCurrentContext();
  auto* rt = runtime_from_isolate(iso);
  const std::string text = info.Length() >= 1 ? v8_str(iso, info[0]) : std::string{};
  const float size_px = info.Length() >= 2 ? parse_css_font_size_px(v8_str(iso, info[1])) : 16.0f;
  const TextMetrics m = (rt && rt->sys.fonts) ? rt->sys.fonts->measure_utf8(text, size_px) : TextMetrics{};
  auto obj = v8::Object::New(iso);
  (void)obj->Set(ctx, to_v8_str(iso, "width"), v8::Number::New(iso, static_cast<double>(m.width)));
  (void)obj->Set(ctx, to_v8_str(iso, "actualBoundingBoxAscent"), v8::Number::New(iso, static_cast<double>(m.ascent)));
  (void)obj->Set(ctx, to_v8_str(iso, "actualBoundingBoxDescent"), v8::Number::New(iso, static_cast<double>(m.descent)));
  info.GetReturnValue().Set(obj);
}

void cb_c2d_draw_text(const v8::FunctionCallbackInfo<v8::Value>& info) {
  v8::Isolate* iso = info.GetIsolate();
  auto ctx = iso->GetCurrentContext();
  auto* rt = runtime_from_isolate(iso);
  auto* rec = find_canvas(rt, arg_u64(ctx, info, 0));
#if defined(NXRPG_HAS_SKIA)
  if (!rec || !rec->surface || !rt || !rt->sys.fonts || info.Length() < 12) return;
  const std::string text = v8_str(iso, info[1]);
  if (text.empty()) return;
  const float x = static_cast<float>(arg_num(ctx, info, 2));
  const float y = static_cast<float>(arg_num(ctx, info, 3));
  const float max_width = static_cast<float>(arg_num(ctx, info, 4, 0.0));
  const float font_px = parse_css_font_size_px(v8_str(iso, info[5]));
  const std::string align = trim_ascii(v8_str(iso, info[6]));
  const std::string baseline = trim_ascii(v8_str(iso, info[7]));
  const std::string fill_str = v8_str(iso, info[8]);
  const std::string stroke_str = v8_str(iso, info[9]);
  const float stroke_w = static_cast<float>(arg_num(ctx, info, 10, 0.0));
  const float alpha = static_cast<float>(arg_num(ctx, info, 11, 1.0));

  const TextMetrics m = rt->sys.fonts->measure_utf8(text, font_px);
  const float scale_x = (max_width > 0.0f && m.width > max_width && m.width > 0.0f) ? (max_width / m.width) : 1.0f;
  const float drawn_w = m.width * scale_x;

  float draw_x = x;
  if (align == "center") draw_x -= drawn_w * 0.5f;
  else if (align == "right" || align == "end") draw_x -= drawn_w;

  float draw_y = y;
  if (baseline == "top" || baseline == "hanging") draw_y += m.ascent;
  else if (baseline == "middle") draw_y += (m.ascent - m.descent) * 0.5f;
  else if (baseline == "bottom" || baseline == "ideographic") draw_y -= m.descent;

  const ColorRgba fill_col = fill_str.empty() ? ColorRgba{0, 0, 0, 0} : parse_css_color(fill_str, alpha);
  const ColorRgba stroke_col = stroke_str.empty() ? ColorRgba{0, 0, 0, 0} : parse_css_color(stroke_str, alpha);

  SkCanvas* canvas = rec->surface->getCanvas();
  if (scale_x < 0.999f) {
    canvas->save();
    canvas->translate(draw_x, draw_y);
    canvas->scale(scale_x, 1.0f);
    rt->sys.fonts->draw_text_on_skia(canvas, text, 0.0f, 0.0f, font_px, fill_col, stroke_col, stroke_w);
    canvas->restore();
  } else {
    rt->sys.fonts->draw_text_on_skia(canvas, text, draw_x, draw_y, font_px, fill_col, stroke_col, stroke_w);
  }
  const float pad = stroke_w + font_px * 0.35f + 4.0f;
  const SkRect text_rect = SkRect::MakeLTRB(
      draw_x - pad,
      draw_y - m.ascent - pad,
      draw_x + drawn_w + pad,
      draw_y + m.descent + pad);
  mark_transformed_dirty(*rec, text_rect, 2.0f);
#else
  (void)rec;
#endif
}

void cb_c2d_get_image_data(const v8::FunctionCallbackInfo<v8::Value>& info) {
  v8::Isolate* iso = info.GetIsolate();
  auto ctx = iso->GetCurrentContext();
  auto* rec = find_canvas(runtime_from_isolate(iso), arg_u64(ctx, info, 0));
  const int sx = static_cast<int>(arg_num(ctx, info, 1));
  const int sy = static_cast<int>(arg_num(ctx, info, 2));
  const int sw = std::max(1, static_cast<int>(arg_num(ctx, info, 3, 1.0)));
  const int sh = std::max(1, static_cast<int>(arg_num(ctx, info, 4, 1.0)));

  const std::size_t byte_len = static_cast<std::size_t>(sw) * static_cast<std::size_t>(sh) * 4u;
  auto ab = v8::ArrayBuffer::New(iso, byte_len);
  auto* dst = static_cast<std::uint8_t*>(ab->GetBackingStore()->Data());
  std::memset(dst, 0, byte_len);

  if (rec && rec->pixels) {
#if defined(NXRPG_HAS_SKIA)
    if (rec->surface) {
      const SkImageInfo dst_info = SkImageInfo::Make(sw, sh, kRGBA_8888_SkColorType, kUnpremul_SkAlphaType);
      (void)rec->surface->readPixels(dst_info, dst, static_cast<std::size_t>(sw) * 4u, sx, sy);
    } else
#endif
    {
      for (int row = 0; row < sh; ++row) {
        const int y = sy + row;
        if (y < 0 || y >= static_cast<int>(rec->height)) continue;
        const int x0 = std::max(0, sx);
        const int x1 = std::min(static_cast<int>(rec->width), sx + sw);
        if (x1 <= x0) continue;
        const std::size_t count = static_cast<std::size_t>(x1 - x0) * 4u;
        std::memcpy(
            dst + (static_cast<std::size_t>(row) * sw + static_cast<std::size_t>(x0 - sx)) * 4u,
            rec->pixels + static_cast<std::size_t>(y) * rec->stride_bytes + static_cast<std::size_t>(x0) * 4u,
            count);
      }
    }
  }

  auto arr = v8::Uint8ClampedArray::New(ab, 0, byte_len);
  auto obj = v8::Object::New(iso);
  (void)obj->Set(ctx, to_v8_str(iso, "width"), v8::Integer::New(iso, sw));
  (void)obj->Set(ctx, to_v8_str(iso, "height"), v8::Integer::New(iso, sh));
  (void)obj->Set(ctx, to_v8_str(iso, "data"), arr);
  info.GetReturnValue().Set(obj);
}

void cb_c2d_put_image_data(const v8::FunctionCallbackInfo<v8::Value>& info) {
  v8::Isolate* iso = info.GetIsolate();
  auto ctx = iso->GetCurrentContext();
  auto* rec = find_canvas(runtime_from_isolate(iso), arg_u64(ctx, info, 0));
  if (!rec || !rec->pixels || info.Length() < 6) return;
  const std::uint8_t* src = nullptr;
  std::size_t src_len = 0;
  if (!extract_v8_bytes(info[1], src, src_len) || !src) return;
  const int w = static_cast<int>(arg_num(ctx, info, 2));
  const int h = static_cast<int>(arg_num(ctx, info, 3));
  const int dx = static_cast<int>(arg_num(ctx, info, 4));
  const int dy = static_cast<int>(arg_num(ctx, info, 5));
  if (w <= 0 || h <= 0 || src_len < static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 4u) return;

#if defined(NXRPG_HAS_SKIA)
  if (rec->surface) {
    const SkImageInfo src_info = SkImageInfo::Make(w, h, kRGBA_8888_SkColorType, kUnpremul_SkAlphaType);
    SkPixmap pm(src_info, src, static_cast<std::size_t>(w) * 4u);
    rec->surface->writePixels(pm, dx, dy);
  } else
#endif
  {
    for (int row = 0; row < h; ++row) {
      const int y = dy + row;
      if (y < 0 || y >= static_cast<int>(rec->height)) continue;
      const int x0 = std::max(0, dx);
      const int x1 = std::min(static_cast<int>(rec->width), dx + w);
      if (x1 <= x0) continue;
      const std::size_t count = static_cast<std::size_t>(x1 - x0) * 4u;
      std::memcpy(
          rec->pixels + static_cast<std::size_t>(y) * rec->stride_bytes + static_cast<std::size_t>(x0) * 4u,
          src + (static_cast<std::size_t>(row) * w + static_cast<std::size_t>(x0 - dx)) * 4u,
          count);
    }
  }
  rec->mark_dirty_rect(dx, dy, dx + w, dy + h);
}

void png_write_vec_cb(png_structp png_ptr, png_bytep data, png_size_t length) {
  auto* out = static_cast<std::vector<std::uint8_t>*>(png_get_io_ptr(png_ptr));
  if (out && data && length > 0) {
    out->insert(out->end(), data, data + length);
  }
}

std::string base64_encode_bytes(const std::uint8_t* data, std::size_t len) {
  static constexpr char kB64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  std::string out;
  out.reserve(((len + 2) / 3) * 4);
  for (std::size_t i = 0; i < len; i += 3) {
    const std::uint32_t a = data[i];
    const std::uint32_t b = (i + 1 < len) ? data[i + 1] : 0;
    const std::uint32_t c = (i + 2 < len) ? data[i + 2] : 0;
    const std::uint32_t tri = (a << 16) | (b << 8) | c;
    out.push_back(kB64[(tri >> 18) & 63]);
    out.push_back(kB64[(tri >> 12) & 63]);
    out.push_back(i + 1 < len ? kB64[(tri >> 6) & 63] : '=');
    out.push_back(i + 2 < len ? kB64[tri & 63] : '=');
  }
  return out;
}

void cb_c2d_to_data_url(const v8::FunctionCallbackInfo<v8::Value>& info) {
  v8::Isolate* iso = info.GetIsolate();
  auto ctx = iso->GetCurrentContext();
  auto* rec = find_canvas(runtime_from_isolate(iso), arg_u64(ctx, info, 0));
  if (!rec || !rec->pixels || rec->width == 0 || rec->height == 0) {
    info.GetReturnValue().Set(to_v8_str(iso, "data:,"));
    return;
  }

  std::vector<std::uint8_t> rgba(static_cast<std::size_t>(rec->width) * rec->height * 4u, 0);
#if defined(NXRPG_HAS_SKIA)
  if (rec->surface) {
    const SkImageInfo dst_info = SkImageInfo::Make(
        static_cast<int>(rec->width), static_cast<int>(rec->height),
        kRGBA_8888_SkColorType, kUnpremul_SkAlphaType);
    (void)rec->surface->readPixels(dst_info, rgba.data(), rec->width * 4u, 0, 0);
  } else
#endif
  {
    std::memcpy(rgba.data(), rec->pixels, std::min(rgba.size(), rec->byte_size));
  }

  png_structp png = png_create_write_struct(PNG_LIBPNG_VER_STRING, nullptr, nullptr, nullptr);
  if (!png) {
    info.GetReturnValue().Set(to_v8_str(iso, "data:,"));
    return;
  }
  png_infop png_info = png_create_info_struct(png);
  if (!png_info) {
    png_destroy_write_struct(&png, nullptr);
    info.GetReturnValue().Set(to_v8_str(iso, "data:,"));
    return;
  }
  std::vector<std::uint8_t> png_bytes;
  png_bytes.reserve(rgba.size() / 4 + 256);
  if (setjmp(png_jmpbuf(png)) != 0) {
    png_destroy_write_struct(&png, &png_info);
    info.GetReturnValue().Set(to_v8_str(iso, "data:,"));
    return;
  }
  png_set_write_fn(png, &png_bytes, png_write_vec_cb, nullptr);
  png_set_compression_level(png, 1);
  png_set_IHDR(png, png_info, rec->width, rec->height, 8, PNG_COLOR_TYPE_RGBA,
               PNG_INTERLACE_NONE, PNG_COMPRESSION_TYPE_DEFAULT, PNG_FILTER_TYPE_DEFAULT);
  png_write_info(png, png_info);
  std::vector<png_bytep> rows(rec->height);
  for (std::uint32_t y = 0; y < rec->height; ++y) {
    rows[y] = rgba.data() + static_cast<std::size_t>(y) * rec->width * 4u;
  }
  png_write_image(png, rows.data());
  png_write_end(png, png_info);
  png_destroy_write_struct(&png, &png_info);

  const std::string data_url = "data:image/png;base64," + base64_encode_bytes(png_bytes.data(), png_bytes.size());
  info.GetReturnValue().Set(to_v8_str(iso, data_url));
}

// --- Audio (FFmpeg memory decode on WorkerPool + miniaudio over libnx audout) ---

void cb_audio_decode_async(const v8::FunctionCallbackInfo<v8::Value>& info) {
  v8::Isolate* iso = info.GetIsolate();
  auto ctx = iso->GetCurrentContext();
  auto* rt = runtime_from_isolate(iso);

  v8::Local<v8::Promise::Resolver> resolver;
  if (!v8::Promise::Resolver::New(ctx).ToLocal(&resolver)) return;
  info.GetReturnValue().Set(resolver->GetPromise());

  if (!rt || !rt->sys.audio || info.Length() < 1) {
    (void)resolver->Reject(ctx, to_v8_str(iso, "Audio engine unavailable"));
    return;
  }
  const std::uint8_t* ptr = nullptr;
  std::size_t len = 0;
  if (!extract_v8_bytes(info[0], ptr, len) || !ptr || len == 0) {
    (void)resolver->Reject(ctx, to_v8_str(iso, "Invalid audio buffer"));
    return;
  }

  auto encoded = std::make_shared<std::vector<std::uint8_t>>(ptr, ptr + len);
  auto pcm = std::make_shared<std::vector<std::int16_t>>();
  auto rate = std::make_shared<std::uint32_t>(48000);
  auto ok_flag = std::make_shared<bool>(false);

  auto finish_on_main = [rt, pcm, rate, ok_flag](v8::Isolate* i, v8::Local<v8::Context> c, v8::Local<v8::Promise::Resolver> res) {
    if (!*ok_flag || pcm->empty()) {
      (void)res->Reject(c, to_v8_str(i, "Audio decode failed"));
      return;
    }
    const std::uint64_t id = rt->next_handle_id++;
    const std::size_t frames = pcm->size() / 2;
    NativeAudioBufferRecord rec{};
    rec.id = id;
    rec.sample_rate = *rate;
    rec.pcm = std::move(*pcm);
    rt->audio_buffers.emplace(id, std::move(rec));

    auto obj = v8::Object::New(i);
    (void)obj->Set(c, to_v8_str(i, "id"), v8::Number::New(i, static_cast<double>(id)));
    (void)obj->Set(c, to_v8_str(i, "sampleRate"), v8::Integer::NewFromUnsigned(i, *rate));
    (void)obj->Set(c, to_v8_str(i, "length"), v8::Number::New(i, static_cast<double>(frames)));
    (void)res->Resolve(c, obj);
  };

  if (!rt->sys.workers) {
    *ok_flag = rt->sys.audio->decode_memory(encoded->data(), encoded->size(), *pcm, *rate);
    finish_on_main(iso, ctx, resolver);
    return;
  }

  const std::uint64_t pid = rt->next_promise_id++;
  rt->pending_promises.emplace(pid, v8::Global<v8::Promise::Resolver>(iso, resolver));
  const bool submitted = rt->sys.workers->submit(
      [rt, encoded, pcm, rate, ok_flag]() {
        *ok_flag = rt->sys.audio->decode_memory(encoded->data(), encoded->size(), *pcm, *rate);
      },
      [rt, pid, finish_on_main]() {
        auto it = rt->pending_promises.find(pid);
        if (it == rt->pending_promises.end()) return;
        v8::Isolate* i = rt->isolate;
        if (!i) {
          rt->pending_promises.erase(it);
          return;
        }
        v8::HandleScope hs(i);
        v8::Local<v8::Context> c = rt->context.Get(i);
        v8::Context::Scope cs(c);
        v8::Local<v8::Promise::Resolver> res = it->second.Get(i);
        rt->pending_promises.erase(it);
        finish_on_main(i, c, res);
      });
  if (!submitted) {
    rt->pending_promises.erase(pid);
    *ok_flag = rt->sys.audio->decode_memory(encoded->data(), encoded->size(), *pcm, *rate);
    finish_on_main(iso, ctx, resolver);
  }
}

void cb_audio_play(const v8::FunctionCallbackInfo<v8::Value>& info) {
  v8::Isolate* iso = info.GetIsolate();
  auto ctx = iso->GetCurrentContext();
  auto* rt = runtime_from_isolate(iso);
  if (!rt || !rt->sys.audio || info.Length() < 8) {
    info.GetReturnValue().Set(v8::Number::New(iso, 0));
    return;
  }
  const std::uint64_t buf_id = arg_u64(ctx, info, 0);
  auto it = rt->audio_buffers.find(buf_id);
  if (it == rt->audio_buffers.end() || it->second.pcm.empty()) {
    info.GetReturnValue().Set(v8::Number::New(iso, 0));
    return;
  }

  AudioPlayParams params{};
  params.volume = static_cast<float>(std::max(0.0, arg_num(ctx, info, 1, 1.0)));
  params.pitch = static_cast<float>(std::clamp(arg_num(ctx, info, 2, 1.0), 0.1, 4.0));
  params.pan = static_cast<float>(std::clamp(arg_num(ctx, info, 3, 0.0), -1.0, 1.0));
  params.loop = info[4]->BooleanValue(iso);
  const double loop_start_sec = std::max(0.0, arg_num(ctx, info, 5, 0.0));
  const double loop_end_sec = std::max(0.0, arg_num(ctx, info, 6, 0.0));
  const double offset_sec = std::max(0.0, arg_num(ctx, info, 7, 0.0));

  const std::uint32_t sr = it->second.sample_rate > 0 ? it->second.sample_rate : 48000u;
  const std::size_t total_frames = it->second.pcm.size() / 2;
  const std::size_t offset_frames = std::min(total_frames, static_cast<std::size_t>(offset_sec * sr));

  std::vector<std::int16_t> pcm_copy;
  if (offset_frames > 0 && offset_frames < total_frames && !params.loop) {
    pcm_copy.assign(it->second.pcm.begin() + static_cast<std::ptrdiff_t>(offset_frames * 2), it->second.pcm.end());
  } else {
    pcm_copy = it->second.pcm;
  }
  if (params.loop && loop_end_sec > loop_start_sec) {
    params.loop_start_frames = static_cast<std::uint64_t>(loop_start_sec * sr);
    params.loop_length_frames = static_cast<std::uint64_t>((loop_end_sec - loop_start_sec) * sr);
  }
  const std::uint64_t voice_id = rt->sys.audio->play_pcm(std::move(pcm_copy), sr, params);
  info.GetReturnValue().Set(v8::Number::New(iso, static_cast<double>(voice_id)));
}

void cb_audio_update(const v8::FunctionCallbackInfo<v8::Value>& info) {
  v8::Isolate* iso = info.GetIsolate();
  auto ctx = iso->GetCurrentContext();
  auto* rt = runtime_from_isolate(iso);
  if (!rt || !rt->sys.audio || info.Length() < 4) return;
  AudioPlayParams params{};
  params.volume = static_cast<float>(std::max(0.0, arg_num(ctx, info, 1, 1.0)));
  params.pitch = static_cast<float>(std::clamp(arg_num(ctx, info, 2, 1.0), 0.1, 4.0));
  params.pan = static_cast<float>(std::clamp(arg_num(ctx, info, 3, 0.0), -1.0, 1.0));
  rt->sys.audio->update_voice(arg_u64(ctx, info, 0), params);
}

void cb_audio_stop(const v8::FunctionCallbackInfo<v8::Value>& info) {
  v8::Isolate* iso = info.GetIsolate();
  auto* rt = runtime_from_isolate(iso);
  if (!rt || !rt->sys.audio || info.Length() < 1) return;
  rt->sys.audio->stop_voice(arg_u64(iso->GetCurrentContext(), info, 0));
}

}  // namespace

bool extract_native_pixel_view(
    WebGameRuntime::Impl* rt,
    v8::Isolate* iso,
    v8::Local<v8::Context> ctx,
    v8::Local<v8::Value> val,
    NativePixelView& out) {
  out = {};
  if (!rt || val.IsEmpty() || !val->IsObject()) return false;
  auto obj = val.As<v8::Object>();

  v8::Local<v8::Value> img_id_val;
  v8::Local<v8::String> k_img = !rt->k_img_id.IsEmpty() ? rt->k_img_id.Get(iso) : to_v8_str(iso, "__imgId");
  if (obj->Get(ctx, k_img).ToLocal(&img_id_val) && img_id_val->IsNumber()) {
    const auto id = static_cast<std::uint64_t>(img_id_val->NumberValue(ctx).FromMaybe(0.0));
    auto it = rt->images.find(id);
    if (it != rt->images.end() && it->second->image.pool_pixels) {
      out.pixels = static_cast<const std::uint8_t*>(it->second->image.pool_pixels);
      out.width = it->second->image.width;
      out.height = it->second->image.height;
      out.stride_bytes = it->second->image.stride_bytes;
      out.serial = it->second->serial;
      out.is_static_image = true;
      out.is_premultiplied = false;
      out.handle_id = id;
      out.canvas_rec = nullptr;
      return true;
    }
  }

  v8::Local<v8::Value> canvas_id_val;
  v8::Local<v8::String> k_canvas = !rt->k_canvas_id.IsEmpty() ? rt->k_canvas_id.Get(iso) : to_v8_str(iso, "__canvasId");
  if (obj->Get(ctx, k_canvas).ToLocal(&canvas_id_val) && canvas_id_val->IsNumber()) {
    const auto id = static_cast<std::uint64_t>(canvas_id_val->NumberValue(ctx).FromMaybe(0.0));
    auto it = rt->canvases.find(id);
    if (it != rt->canvases.end() && it->second->pixels) {
      out.pixels = it->second->pixels;
      out.width = it->second->width;
      out.height = it->second->height;
      out.stride_bytes = it->second->stride_bytes;
      out.serial = it->second->serial;
      out.is_static_image = false;
      out.is_premultiplied = true;
      out.handle_id = id;
      out.canvas_rec = it->second.get();
      return true;
    }
  }
  return false;
}

void install_canvas_image_audio_bindings(
    WebGameRuntime::Impl*,
    v8::Isolate* iso,
    v8::Local<v8::Context> ctx,
    v8::Local<v8::Object> global) {
  // Image
  set_fn(iso, ctx, global, "__nx_img_decode_async", cb_img_decode_async);
  set_fn(iso, ctx, global, "__nx_img_bind_gc", cb_img_bind_gc);
  set_fn(iso, ctx, global, "__nx_img_release", cb_img_release);
  set_fn(iso, ctx, global, "__nx_set_screen_canvas", cb_set_screen_canvas);

  // Canvas2D
  set_fn(iso, ctx, global, "__nx_c2d_create", cb_c2d_create);
  set_fn(iso, ctx, global, "__nx_c2d_resize", cb_c2d_resize);
  set_fn(iso, ctx, global, "__nx_c2d_save", cb_c2d_save);
  set_fn(iso, ctx, global, "__nx_c2d_restore", cb_c2d_restore);
  set_fn(iso, ctx, global, "__nx_c2d_translate", cb_c2d_translate);
  set_fn(iso, ctx, global, "__nx_c2d_scale", cb_c2d_scale);
  set_fn(iso, ctx, global, "__nx_c2d_rotate", cb_c2d_rotate);
  set_fn(iso, ctx, global, "__nx_c2d_transform", cb_c2d_transform);
  set_fn(iso, ctx, global, "__nx_c2d_clear_rect", cb_c2d_clear_rect);
  set_fn(iso, ctx, global, "__nx_c2d_fill_rect", cb_c2d_fill_rect);
  set_fn(iso, ctx, global, "__nx_c2d_stroke_rect", cb_c2d_stroke_rect);
  set_fn(iso, ctx, global, "__nx_c2d_path_op", cb_c2d_path_op);
  set_fn(iso, ctx, global, "__nx_c2d_fill_path", cb_c2d_fill_path);
  set_fn(iso, ctx, global, "__nx_c2d_stroke_path", cb_c2d_stroke_path);
  set_fn(iso, ctx, global, "__nx_c2d_clip", cb_c2d_clip);
  set_fn(iso, ctx, global, "__nx_c2d_draw_image", cb_c2d_draw_image);
  set_fn(iso, ctx, global, "__nx_c2d_measure_text", cb_c2d_measure_text);
  set_fn(iso, ctx, global, "__nx_c2d_draw_text", cb_c2d_draw_text);
  set_fn(iso, ctx, global, "__nx_c2d_get_image_data", cb_c2d_get_image_data);
  set_fn(iso, ctx, global, "__nx_c2d_put_image_data", cb_c2d_put_image_data);
  set_fn(iso, ctx, global, "__nx_c2d_to_data_url", cb_c2d_to_data_url);

  // Audio
  set_fn(iso, ctx, global, "__nx_audio_decode_async", cb_audio_decode_async);
  set_fn(iso, ctx, global, "__nx_audio_play", cb_audio_play);
  set_fn(iso, ctx, global, "__nx_audio_update", cb_audio_update);
  set_fn(iso, ctx, global, "__nx_audio_stop", cb_audio_stop);
}

}  // namespace nxrpg::jsc_mvz
#endif

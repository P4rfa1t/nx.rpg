#include "jsc_mvz/canvas2d.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#if defined(NXRPG_HAS_FREETYPE_HARFBUZZ)
#include <ft2build.h>
#include FT_FREETYPE_H
#include <hb-ft.h>
#include <hb.h>
#endif

#if defined(NXRPG_HAS_SKIA)
#include "include/core/SkBlendMode.h"
#include "include/core/SkCanvas.h"
#include "include/core/SkColor.h"
#include "include/core/SkData.h"
#include "include/core/SkFont.h"
#include "include/core/SkFontMgr.h"
#include "include/core/SkImage.h"
#include "include/core/SkImageInfo.h"
#include "include/core/SkPaint.h"
#include "include/core/SkPixmap.h"
#include "include/core/SkRect.h"
#include "include/core/SkSamplingOptions.h"
#include "include/core/SkSurface.h"
#include "include/core/SkTextBlob.h"
#include "include/core/SkTypeface.h"
#include "include/ports/SkFontMgr_empty.h"
#endif

#if defined(__SWITCH__) || defined(NINTENDO_SWITCH)
#include <switch.h>
#endif

namespace nxrpg::jsc_mvz {

namespace {

DirtyRect clamp_rect(DirtyRect r, std::uint32_t max_w, std::uint32_t max_h) noexcept {
  if (r.empty() || r.x >= max_w || r.y >= max_h) return {};
  r.width = std::min(r.width, max_w - r.x);
  r.height = std::min(r.height, max_h - r.y);
  return r;
}

DirtyRect union_rect(DirtyRect a, DirtyRect b) noexcept {
  if (a.empty()) return b;
  if (b.empty()) return a;
  const std::uint32_t x0 = std::min(a.x, b.x);
  const std::uint32_t y0 = std::min(a.y, b.y);
  const std::uint32_t x1 = std::max(a.x + a.width, b.x + b.width);
  const std::uint32_t y1 = std::max(a.y + a.height, b.y + b.height);
  return DirtyRect{x0, y0, x1 - x0, y1 - y0};
}

std::uint32_t count_utf8_codepoints(std::string_view utf8) noexcept {
  std::uint32_t count = 0;
  for (unsigned char c : utf8) {
    if ((c & 0xC0u) != 0x80u) ++count;
  }
  return count;
}

#if defined(NXRPG_HAS_SKIA)
SkColor to_sk_color(ColorRgba c) noexcept {
  return SkColorSetARGB(c.a, c.r, c.g, c.b);
}
#endif

}  // namespace

struct FontRegistry::Impl {
  struct LoadedFace {
    // FT_New_Memory_Face retains the original allocation across registry growth.
    LoadedFace() = default;
    LoadedFace(const LoadedFace&) = delete;
    LoadedFace(LoadedFace&&) noexcept = default;
    std::string label;
    std::vector<std::uint8_t> owned_bytes;  // Empty for Switch shared-memory ROM fonts
    const std::uint8_t* ptr = nullptr;
    std::size_t size = 0;
#if defined(NXRPG_HAS_FREETYPE_HARFBUZZ)
    FT_Face ft_face = nullptr;
    hb_font_t* hb_font = nullptr;
#endif
#if defined(NXRPG_HAS_SKIA)
    sk_sp<SkTypeface> sk_typeface;
#endif
  };

#if defined(NXRPG_HAS_FREETYPE_HARFBUZZ)
  FT_Library ft_lib = nullptr;
#endif
#if defined(NXRPG_HAS_SKIA)
  sk_sp<SkFontMgr> sk_font_mgr;
#endif
#if defined(__SWITCH__) || defined(NINTENDO_SWITCH)
  bool pl_inited = false;
#endif
  std::vector<LoadedFace> faces;

  Impl() {
#if defined(NXRPG_HAS_FREETYPE_HARFBUZZ)
    (void)FT_Init_FreeType(&ft_lib);
#endif
  }

  ~Impl() {
    for (auto& f : faces) {
#if defined(NXRPG_HAS_FREETYPE_HARFBUZZ)
      if (f.hb_font) hb_font_destroy(f.hb_font);
      if (f.ft_face) FT_Done_Face(f.ft_face);
#endif
    }
    faces.clear();
#if defined(NXRPG_HAS_FREETYPE_HARFBUZZ)
    if (ft_lib) {
      FT_Done_FreeType(ft_lib);
      ft_lib = nullptr;
    }
#endif
#if defined(__SWITCH__) || defined(NINTENDO_SWITCH)
    if (pl_inited) {
      plExit();
      pl_inited = false;
    }
#endif
  }

  bool add_face(const std::uint8_t* data, std::size_t size, bool copy_bytes, std::string_view label) {
    if (!data || size == 0) return false;
    LoadedFace face;
    face.label = std::string(label);
    if (copy_bytes) {
      face.owned_bytes.assign(data, data + size);
      face.ptr = face.owned_bytes.data();
      face.size = face.owned_bytes.size();
    } else {
      face.ptr = data;
      face.size = size;
    }

#if defined(NXRPG_HAS_FREETYPE_HARFBUZZ)
    if (ft_lib) {
      if (FT_New_Memory_Face(ft_lib, face.ptr, static_cast<FT_Long>(face.size), 0, &face.ft_face) != 0) {
        return false;
      }
      FT_Set_Pixel_Sizes(face.ft_face, 0, 24);
      face.hb_font = hb_ft_font_create_referenced(face.ft_face);
    }
#endif

#if defined(NXRPG_HAS_SKIA)
    sk_sp<SkData> sk_data = copy_bytes
                                ? SkData::MakeWithCopy(face.ptr, face.size)
                                : SkData::MakeWithoutCopy(face.ptr, face.size);
    if (sk_data) {
      if (!sk_font_mgr) {
        sk_font_mgr = SkFontMgr_New_Custom_Empty();
      }
      if (sk_font_mgr) {
        face.sk_typeface = sk_font_mgr->makeFromData(sk_data, 0);
      }
    }
#endif

    faces.push_back(std::move(face));
    return true;
  }

  struct ShapedGlyph {
    std::uint16_t glyph_id = 0;
    float x = 0.0f;
    float y = 0.0f;
  };

  struct ShapedRun {
    std::size_t face_idx = 0;
    float origin_x = 0.0f;
    std::vector<ShapedGlyph> glyphs;
  };

  static bool decode_next_utf8(std::string_view s, std::size_t& pos, std::uint32_t& out_cp) noexcept {
    if (pos >= s.size()) return false;
    const unsigned char c0 = static_cast<unsigned char>(s[pos]);
    if (c0 < 0x80u) {
      out_cp = c0;
      pos += 1;
      return true;
    }
    if ((c0 & 0xE0u) == 0xC0u && pos + 1 < s.size()) {
      out_cp = ((c0 & 0x1Fu) << 6) | (static_cast<unsigned char>(s[pos + 1]) & 0x3Fu);
      pos += 2;
      return true;
    }
    if ((c0 & 0xF0u) == 0xE0u && pos + 2 < s.size()) {
      out_cp = ((c0 & 0x0Fu) << 12) |
               ((static_cast<unsigned char>(s[pos + 1]) & 0x3Fu) << 6) |
               (static_cast<unsigned char>(s[pos + 2]) & 0x3Fu);
      pos += 3;
      return true;
    }
    if ((c0 & 0xF8u) == 0xF0u && pos + 3 < s.size()) {
      out_cp = ((c0 & 0x07u) << 18) |
               ((static_cast<unsigned char>(s[pos + 1]) & 0x3Fu) << 12) |
               ((static_cast<unsigned char>(s[pos + 2]) & 0x3Fu) << 6) |
               (static_cast<unsigned char>(s[pos + 3]) & 0x3Fu);
      pos += 4;
      return true;
    }
    out_cp = 0xFFFDu;
    pos += 1;
    return true;
  }

  std::size_t select_face_for_codepoint(std::uint32_t cp) const noexcept {
#if defined(NXRPG_HAS_FREETYPE_HARFBUZZ)
    for (std::size_t i = 0; i < faces.size(); ++i) {
      if (faces[i].ft_face && FT_Get_Char_Index(faces[i].ft_face, cp) != 0) {
        return i;
      }
    }
#else
    (void)cp;
#endif
    return 0;
  }

  TextMetrics shape_utf8(
      std::string_view utf8,
      float font_size_px,
      std::vector<ShapedRun>* out_runs = nullptr) const {
    TextMetrics metrics{};
    if (out_runs) out_runs->clear();
    if (utf8.empty() || font_size_px <= 0.0f) return metrics;

    metrics.ascent = font_size_px * 0.8f;
    metrics.descent = font_size_px * 0.2f;

#if defined(NXRPG_HAS_FREETYPE_HARFBUZZ)
    if (!faces.empty() && faces[0].ft_face && faces[0].hb_font) {
      struct ByteRun {
        std::size_t face_idx = 0;
        std::size_t start = 0;
        std::size_t len = 0;
      };
      std::vector<ByteRun> byte_runs;
      std::size_t pos = 0;
      while (pos < utf8.size()) {
        const std::size_t cp_start = pos;
        std::uint32_t cp = 0;
        if (!decode_next_utf8(utf8, pos, cp)) break;
        const std::size_t cp_len = pos - cp_start;
        const std::size_t face_idx = select_face_for_codepoint(cp);
        if (!byte_runs.empty() && byte_runs.back().face_idx == face_idx) {
          byte_runs.back().len += cp_len;
        } else {
          byte_runs.push_back(ByteRun{face_idx, cp_start, cp_len});
        }
      }

      const FT_UInt px = static_cast<FT_UInt>(std::max(1.0f, std::round(font_size_px)));
      float total_pen_x = 0.0f;
      float max_ascent = 0.0f;
      float max_descent = 0.0f;
      std::uint32_t total_glyphs = 0;

      for (const ByteRun& br : byte_runs) {
        const auto& face = faces[br.face_idx];
        if (!face.ft_face || !face.hb_font) continue;
        FT_Set_Pixel_Sizes(face.ft_face, 0, px);
        hb_ft_font_changed(face.hb_font);

        hb_buffer_t* buf = hb_buffer_create();
        hb_buffer_add_utf8(buf, utf8.data() + br.start, static_cast<int>(br.len), 0, static_cast<int>(br.len));
        hb_buffer_guess_segment_properties(buf);
        hb_shape(face.hb_font, buf, nullptr, 0);

        unsigned int count = 0;
        const hb_glyph_info_t* infos = hb_buffer_get_glyph_infos(buf, &count);
        const hb_glyph_position_t* pos_arr = hb_buffer_get_glyph_positions(buf, &count);

        ShapedRun run;
        run.face_idx = br.face_idx;
        run.origin_x = total_pen_x;
        if (out_runs) run.glyphs.reserve(count);

        float local_x = 0.0f;
        float local_y = 0.0f;
        for (unsigned int i = 0; i < count; ++i) {
          const float gx = local_x + static_cast<float>(pos_arr[i].x_offset) / 64.0f;
          const float gy = local_y - static_cast<float>(pos_arr[i].y_offset) / 64.0f;
          if (out_runs) {
            run.glyphs.push_back(ShapedGlyph{static_cast<std::uint16_t>(infos[i].codepoint), gx, gy});
          }
          local_x += static_cast<float>(pos_arr[i].x_advance) / 64.0f;
          local_y -= static_cast<float>(pos_arr[i].y_advance) / 64.0f;
        }
        hb_buffer_destroy(buf);

        total_pen_x += local_x;
        total_glyphs += count;
        if (face.ft_face->size) {
          max_ascent = std::max(max_ascent, static_cast<float>(face.ft_face->size->metrics.ascender) / 64.0f);
          max_descent = std::max(max_descent, static_cast<float>(-face.ft_face->size->metrics.descender) / 64.0f);
        }
        if (out_runs && !run.glyphs.empty()) {
          out_runs->push_back(std::move(run));
        }
      }

      metrics.width = total_pen_x;
      metrics.shaped_glyphs = total_glyphs;
      if (max_ascent > 0.0f) metrics.ascent = max_ascent;
      if (max_descent > 0.0f) metrics.descent = max_descent;
      return metrics;
    }
#endif

    // Deterministic host fallback when FreeType/HarfBuzz are not linked.
    const std::uint32_t cps = count_utf8_codepoints(utf8);
    metrics.width = static_cast<float>(cps) * (font_size_px * 0.6f);
    metrics.shaped_glyphs = cps;
    return metrics;
  }
};

FontRegistry::FontRegistry() : impl_(std::make_unique<Impl>()) {}
FontRegistry::~FontRegistry() = default;

bool FontRegistry::load_system_fonts() {
#if defined(__SWITCH__) || defined(NINTENDO_SWITCH)
  if (!impl_->pl_inited) {
    if (R_FAILED(plInitialize(PlServiceType_User))) {
      return false;
    }
    impl_->pl_inited = true;
  }
  bool loaded_any = false;
  constexpr PlSharedFontType kOrder[] = {
      PlSharedFontType_Standard,
      PlSharedFontType_ChineseSimplified,
      PlSharedFontType_KO,
      PlSharedFontType_ChineseTraditional,
  };
  for (PlSharedFontType type : kOrder) {
    PlFontData font{};
    if (R_SUCCEEDED(plGetSharedFontByType(&font, type)) && font.address && font.size > 0) {
      if (impl_->add_face(static_cast<const std::uint8_t*>(font.address), font.size, false, "horizon-shared")) {
        loaded_any = true;
      }
    }
  }
  return loaded_any;
#else
  return false;
#endif
}

bool FontRegistry::load_font_file(const std::filesystem::path& path) {
  std::ifstream ifs(path, std::ios::binary);
  if (!ifs) return false;
  std::vector<std::uint8_t> bytes((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
  if (bytes.empty()) return false;
  return impl_->add_face(bytes.data(), bytes.size(), true, path.filename().string());
}

bool FontRegistry::load_font_memory(const std::uint8_t* data, std::size_t size, std::string_view label) {
  return impl_->add_face(data, size, true, label);
}

std::size_t FontRegistry::font_count() const noexcept {
  return impl_->faces.size();
}

TextMetrics FontRegistry::measure_utf8(std::string_view utf8, float font_size_px) const {
  return impl_->shape_utf8(utf8, font_size_px, nullptr);
}

void FontRegistry::draw_text_on_skia(
    void* sk_canvas_ptr,
    std::string_view utf8,
    float x,
    float y,
    float font_size_px,
    ColorRgba fill_color,
    ColorRgba stroke_color,
    float stroke_width) const {
#if defined(NXRPG_HAS_SKIA)
  auto* canvas = static_cast<SkCanvas*>(sk_canvas_ptr);
  if (!canvas || utf8.empty() || font_size_px <= 0.0f || impl_->faces.empty()) return;

  std::vector<Impl::ShapedRun> runs;
  (void)impl_->shape_utf8(utf8, font_size_px, &runs);

  auto draw_blob = [&](const sk_sp<SkTextBlob>& blob, float draw_x, float draw_y) {
    if (!blob) return;
    if (stroke_width > 0.0f && stroke_color.a > 0) {
      SkPaint sp;
      sp.setAntiAlias(true);
      sp.setStyle(SkPaint::kStroke_Style);
      sp.setStrokeWidth(stroke_width);
      sp.setColor(to_sk_color(stroke_color));
      canvas->drawTextBlob(blob, draw_x, draw_y, sp);
    }
    if (fill_color.a > 0) {
      SkPaint fp;
      fp.setAntiAlias(true);
      fp.setStyle(SkPaint::kFill_Style);
      fp.setColor(to_sk_color(fill_color));
      canvas->drawTextBlob(blob, draw_x, draw_y, fp);
    }
  };

  if (!runs.empty()) {
    for (const auto& run : runs) {
      if (run.face_idx >= impl_->faces.size()) continue;
      const auto& typeface = impl_->faces[run.face_idx].sk_typeface;
      if (!typeface) continue;
      SkFont sk_font(typeface, font_size_px);
      sk_font.setEdging(SkFont::Edging::kAntiAlias);
      SkTextBlobBuilder builder;
      const auto& alloc = builder.allocRunPos(sk_font, static_cast<int>(run.glyphs.size()));
      for (std::size_t i = 0; i < run.glyphs.size(); ++i) {
        alloc.glyphs[i] = run.glyphs[i].glyph_id;
        alloc.pos[i * 2] = run.glyphs[i].x;
        alloc.pos[i * 2 + 1] = run.glyphs[i].y;
      }
      draw_blob(builder.make(), x + run.origin_x, y);
    }
  } else if (impl_->faces[0].sk_typeface) {
    SkFont sk_font(impl_->faces[0].sk_typeface, font_size_px);
    sk_font.setEdging(SkFont::Edging::kAntiAlias);
    draw_blob(SkTextBlob::MakeFromText(utf8.data(), utf8.size(), sk_font, SkTextEncoding::kUTF8), x, y);
  }
#else
  (void)sk_canvas_ptr;
  (void)utf8;
  (void)x;
  (void)y;
  (void)font_size_px;
  (void)fill_color;
  (void)stroke_color;
  (void)stroke_width;
#endif
}

namespace {

class CpuCanvas2D final : public ICanvas2D {
 public:
  CpuCanvas2D(std::uint32_t width, std::uint32_t height, IsolatedPixelPool& pool, const FontRegistry* fonts)
      : width_(width),
        height_(height),
        stride_bytes_(width * 4u),
        byte_size_(static_cast<std::size_t>(width) * height * 4u),
        pool_(pool),
        fonts_(fonts) {
    if (byte_size_ > 0) {
      pixels_ = static_cast<std::uint8_t*>(pool_.allocate(byte_size_, 64));
      if (pixels_) {
        std::memset(pixels_, 0, byte_size_);
#if defined(NXRPG_HAS_SKIA)
        const SkImageInfo info = SkImageInfo::Make(
            static_cast<int>(width_),
            static_cast<int>(height_),
            kRGBA_8888_SkColorType,
            kUnpremul_SkAlphaType);
        surface_ = SkSurfaces::WrapPixels(info, pixels_, stride_bytes_, nullptr);
#endif
        mark_dirty({0, 0, width_, height_});
      }
    }
  }

  ~CpuCanvas2D() override {
#if defined(NXRPG_HAS_SKIA)
    surface_.reset();
#endif
    if (pixels_) {
      pool_.deallocate(pixels_);
      pixels_ = nullptr;
    }
  }

  [[nodiscard]] bool valid() const noexcept { return pixels_ != nullptr; }

  std::uint32_t width() const noexcept override { return width_; }
  std::uint32_t height() const noexcept override { return height_; }
  std::uint64_t revision() const noexcept override { return revision_; }

  std::string_view backend_name() const noexcept override {
#if defined(NXRPG_HAS_SKIA)
    return "cpu-skia-ft-hb";
#else
    return "cpu-sw-tlsf";
#endif
  }

  void clear_rect(std::uint32_t x, std::uint32_t y, std::uint32_t w, std::uint32_t h) override {
    const DirtyRect r = clamp_rect({x, y, w, h}, width_, height_);
    if (!pixels_ || r.empty()) return;
#if defined(NXRPG_HAS_SKIA)
    if (surface_) {
      SkPaint paint;
      paint.setBlendMode(SkBlendMode::kClear);
      surface_->getCanvas()->drawRect(
          SkRect::MakeXYWH(static_cast<float>(r.x), static_cast<float>(r.y),
                           static_cast<float>(r.width), static_cast<float>(r.height)),
          paint);
      mark_dirty(r);
      return;
    }
#endif
    for (std::uint32_t row = r.y; row < r.y + r.height; ++row) {
      std::memset(pixels_ + static_cast<std::size_t>(row) * stride_bytes_ + static_cast<std::size_t>(r.x) * 4u,
                  0,
                  static_cast<std::size_t>(r.width) * 4u);
    }
    mark_dirty(r);
  }

  void fill_rect(std::uint32_t x, std::uint32_t y, std::uint32_t w, std::uint32_t h, ColorRgba color) override {
    const DirtyRect r = clamp_rect({x, y, w, h}, width_, height_);
    if (!pixels_ || r.empty()) return;
#if defined(NXRPG_HAS_SKIA)
    if (surface_) {
      SkPaint paint;
      paint.setStyle(SkPaint::kFill_Style);
      paint.setColor(to_sk_color(color));
      paint.setBlendMode(SkBlendMode::kSrcOver);
      surface_->getCanvas()->drawRect(
          SkRect::MakeXYWH(static_cast<float>(r.x), static_cast<float>(r.y),
                           static_cast<float>(r.width), static_cast<float>(r.height)),
          paint);
      mark_dirty(r);
      return;
    }
#endif
    for (std::uint32_t row = r.y; row < r.y + r.height; ++row) {
      std::uint8_t* dst = pixels_ + static_cast<std::size_t>(row) * stride_bytes_ + static_cast<std::size_t>(r.x) * 4u;
      for (std::uint32_t col = 0; col < r.width; ++col) {
        blend_pixel(dst + col * 4u, color);
      }
    }
    mark_dirty(r);
  }

  void stroke_rect(
      std::uint32_t x, std::uint32_t y, std::uint32_t w, std::uint32_t h,
      ColorRgba color, float line_width) override {
    if (!pixels_ || w == 0 || h == 0) return;
    const std::uint32_t lw = static_cast<std::uint32_t>(std::max(1.0f, std::round(line_width)));
    fill_rect(x, y, w, std::min(lw, h), color);
    if (h > lw) fill_rect(x, y + h - std::min(lw, h), w, std::min(lw, h), color);
    if (h > lw * 2) {
      fill_rect(x, y + lw, std::min(lw, w), h - lw * 2, color);
      if (w > lw) fill_rect(x + w - std::min(lw, w), y + lw, std::min(lw, w), h - lw * 2, color);
    }
  }

  bool draw_image(
      const std::uint8_t* src_rgba,
      std::uint32_t src_width,
      std::uint32_t src_height,
      std::uint32_t src_stride_bytes,
      std::uint32_t sx, std::uint32_t sy, std::uint32_t sw, std::uint32_t sh,
      std::int32_t dx, std::int32_t dy, std::uint32_t dw, std::uint32_t dh,
      float alpha) override {
    if (!pixels_ || !src_rgba || src_width == 0 || src_height == 0 || sw == 0 || sh == 0 || dw == 0 || dh == 0) {
      return false;
    }
    if (sx >= src_width || sy >= src_height) return false;
    sw = std::min(sw, src_width - sx);
    sh = std::min(sh, src_height - sy);
    const float clamped_alpha = std::clamp(alpha, 0.0f, 1.0f);

    const std::int32_t x0 = std::max<std::int32_t>(0, dx);
    const std::int32_t y0 = std::max<std::int32_t>(0, dy);
    const std::int32_t x1 = std::min<std::int32_t>(static_cast<std::int32_t>(width_), dx + static_cast<std::int32_t>(dw));
    const std::int32_t y1 = std::min<std::int32_t>(static_cast<std::int32_t>(height_), dy + static_cast<std::int32_t>(dh));
    if (x0 >= x1 || y0 >= y1) return true;

#if defined(NXRPG_HAS_SKIA)
    if (surface_) {
      const SkImageInfo src_info = SkImageInfo::Make(
          static_cast<int>(src_width), static_cast<int>(src_height),
          kRGBA_8888_SkColorType, kUnpremul_SkAlphaType);
      SkPixmap pm(src_info, src_rgba, src_stride_bytes);
      sk_sp<SkImage> img = SkImages::RasterFromPixmapCopy(pm);
      if (img) {
        SkPaint paint;
        paint.setAlphaf(clamped_alpha);
        surface_->getCanvas()->drawImageRect(
            img.get(),
            SkRect::MakeXYWH(static_cast<float>(sx), static_cast<float>(sy),
                             static_cast<float>(sw), static_cast<float>(sh)),
            SkRect::MakeXYWH(static_cast<float>(dx), static_cast<float>(dy),
                             static_cast<float>(dw), static_cast<float>(dh)),
            SkSamplingOptions(SkFilterMode::kLinear),
            &paint,
            SkCanvas::kFast_SrcRectConstraint);
        mark_dirty({static_cast<std::uint32_t>(x0), static_cast<std::uint32_t>(y0),
                    static_cast<std::uint32_t>(x1 - x0), static_cast<std::uint32_t>(y1 - y0)});
        return true;
      }
    }
#endif

    for (std::int32_t y = y0; y < y1; ++y) {
      const std::uint32_t src_y = sy + static_cast<std::uint32_t>((static_cast<std::uint64_t>(y - dy) * sh) / dh);
      const std::uint8_t* src_row = src_rgba + static_cast<std::size_t>(src_y) * src_stride_bytes;
      std::uint8_t* dst_row = pixels_ + static_cast<std::size_t>(y) * stride_bytes_;
      for (std::int32_t x = x0; x < x1; ++x) {
        const std::uint32_t src_x = sx + static_cast<std::uint32_t>((static_cast<std::uint64_t>(x - dx) * sw) / dw);
        const std::uint8_t* sp = src_row + static_cast<std::size_t>(src_x) * 4u;
        ColorRgba c{sp[0], sp[1], sp[2], static_cast<std::uint8_t>(std::lrint(static_cast<float>(sp[3]) * clamped_alpha))};
        blend_pixel(dst_row + static_cast<std::size_t>(x) * 4u, c);
      }
    }
    mark_dirty({static_cast<std::uint32_t>(x0), static_cast<std::uint32_t>(y0),
                static_cast<std::uint32_t>(x1 - x0), static_cast<std::uint32_t>(y1 - y0)});
    return true;
  }

  TextMetrics measure_text(std::string_view utf8, float font_size_px) const override {
    if (fonts_) return fonts_->measure_utf8(utf8, font_size_px);
    TextMetrics m{};
    const std::uint32_t cps = count_utf8_codepoints(utf8);
    m.width = static_cast<float>(cps) * (font_size_px * 0.6f);
    m.ascent = font_size_px * 0.8f;
    m.descent = font_size_px * 0.2f;
    m.shaped_glyphs = cps;
    return m;
  }

  void draw_text(
      std::string_view utf8,
      float x,
      float y,
      float font_size_px,
      ColorRgba fill_color,
      ColorRgba stroke_color,
      float stroke_width) override {
    if (!pixels_ || utf8.empty() || font_size_px <= 0.0f) return;

    std::vector<FontRegistry::Impl::ShapedRun> runs;
    const TextMetrics m = fonts_ ? fonts_->impl()->shape_utf8(utf8, font_size_px, &runs)
                                 : measure_text(utf8, font_size_px);

#if defined(NXRPG_HAS_SKIA)
    if (surface_ && fonts_ && !fonts_->impl()->faces.empty()) {
      auto draw_blob = [&](const sk_sp<SkTextBlob>& blob, float draw_x, float draw_y) {
        if (!blob) return;
        if (stroke_width > 0.0f && stroke_color.a > 0) {
          SkPaint stroke_paint;
          stroke_paint.setAntiAlias(true);
          stroke_paint.setStyle(SkPaint::kStroke_Style);
          stroke_paint.setStrokeWidth(stroke_width);
          stroke_paint.setColor(to_sk_color(stroke_color));
          surface_->getCanvas()->drawTextBlob(blob, draw_x, draw_y, stroke_paint);
        }
        SkPaint fill_paint;
        fill_paint.setAntiAlias(true);
        fill_paint.setStyle(SkPaint::kFill_Style);
        fill_paint.setColor(to_sk_color(fill_color));
        surface_->getCanvas()->drawTextBlob(blob, draw_x, draw_y, fill_paint);
      };

      if (!runs.empty()) {
        for (const auto& run : runs) {
          if (run.face_idx >= fonts_->impl()->faces.size()) continue;
          const auto& typeface = fonts_->impl()->faces[run.face_idx].sk_typeface;
          if (!typeface) continue;
          SkFont sk_font(typeface, font_size_px);
          sk_font.setEdging(SkFont::Edging::kAntiAlias);
          SkTextBlobBuilder builder;
          const auto& alloc = builder.allocRunPos(sk_font, static_cast<int>(run.glyphs.size()));
          for (std::size_t i = 0; i < run.glyphs.size(); ++i) {
            alloc.glyphs[i] = run.glyphs[i].glyph_id;
            alloc.pos[i * 2] = run.glyphs[i].x;
            alloc.pos[i * 2 + 1] = run.glyphs[i].y;
          }
          draw_blob(builder.make(), x + run.origin_x, y);
        }
      } else if (fonts_->impl()->faces[0].sk_typeface) {
        SkFont sk_font(fonts_->impl()->faces[0].sk_typeface, font_size_px);
        sk_font.setEdging(SkFont::Edging::kAntiAlias);
        draw_blob(SkTextBlob::MakeFromText(utf8.data(), utf8.size(), sk_font, SkTextEncoding::kUTF8), x, y);
      }
    }
#else
    (void)stroke_color;
    (void)stroke_width;
    // Software fallback marks and tints the glyph run baseline box for deterministic host testing.
    const std::int32_t bx = std::max<std::int32_t>(0, static_cast<std::int32_t>(std::floor(x)));
    const std::int32_t by = std::max<std::int32_t>(0, static_cast<std::int32_t>(std::floor(y - m.ascent)));
    const std::uint32_t bw = static_cast<std::uint32_t>(std::ceil(std::max(1.0f, m.width)));
    const std::uint32_t bh = static_cast<std::uint32_t>(std::ceil(std::max(1.0f, m.ascent + m.descent)));
    fill_rect(static_cast<std::uint32_t>(bx), static_cast<std::uint32_t>(by), bw, bh, fill_color);
    return;
#endif

    const float pad = std::ceil(stroke_width) + 2.0f;
    const std::int32_t rx0 = std::max<std::int32_t>(0, static_cast<std::int32_t>(std::floor(x - pad)));
    const std::int32_t ry0 = std::max<std::int32_t>(0, static_cast<std::int32_t>(std::floor(y - m.ascent - pad)));
    const std::uint32_t rw = static_cast<std::uint32_t>(std::ceil(m.width + pad * 2.0f));
    const std::uint32_t rh = static_cast<std::uint32_t>(std::ceil(m.ascent + m.descent + pad * 2.0f));
    mark_dirty({static_cast<std::uint32_t>(rx0), static_cast<std::uint32_t>(ry0), rw, rh});
  }

  void mark_dirty(DirtyRect rect) override {
    const DirtyRect clamped = clamp_rect(rect, width_, height_);
    if (clamped.empty()) return;
    dirty_ = union_rect(dirty_, clamped);
    ++revision_;
  }

  DirtyRect peek_dirty_rect() const noexcept override { return dirty_; }

  DirtyRect consume_dirty_rect() override {
    DirtyRect out = dirty_;
    dirty_ = {};
    return out;
  }

  bool sync_to_texture(IGfxBackend& gfx, std::uint64_t texture_id) override {
    if (!pixels_ || texture_id == 0) return false;
    if (dirty_.empty()) return true;  // Clean canvas: 0 bytes submitted to GPU

    TextureUploadRequest req{};
    req.texture_id = texture_id;
    req.source_serial = revision_;
    req.pixels = pixels_;
    req.byte_size = byte_size_;
    req.stride_bytes = stride_bytes_;
    req.dirty = dirty_;
    req.release_source_after_upload = false;

    if (!gfx.upload_texture(req)) return false;
    dirty_ = {};
    return true;
  }

  const std::uint8_t* pixels() const noexcept override { return pixels_; }
  std::uint32_t stride_bytes() const noexcept override { return stride_bytes_; }

 private:
  static void blend_pixel(std::uint8_t* dst, ColorRgba src) noexcept {
    if (src.a == 255) {
      dst[0] = src.r;
      dst[1] = src.g;
      dst[2] = src.b;
      dst[3] = 255;
      return;
    }
    if (src.a == 0) return;
    const std::uint32_t sa = src.a;
    const std::uint32_t inv = 255u - sa;
    dst[0] = static_cast<std::uint8_t>((src.r * sa + dst[0] * inv) / 255u);
    dst[1] = static_cast<std::uint8_t>((src.g * sa + dst[1] * inv) / 255u);
    dst[2] = static_cast<std::uint8_t>((src.b * sa + dst[2] * inv) / 255u);
    dst[3] = static_cast<std::uint8_t>(std::min<std::uint32_t>(255u, sa + (dst[3] * inv) / 255u));
  }

  std::uint32_t width_ = 0;
  std::uint32_t height_ = 0;
  std::uint32_t stride_bytes_ = 0;
  std::size_t byte_size_ = 0;
  IsolatedPixelPool& pool_;
  const FontRegistry* fonts_ = nullptr;
  std::uint8_t* pixels_ = nullptr;
#if defined(NXRPG_HAS_SKIA)
  sk_sp<SkSurface> surface_;
#endif
  DirtyRect dirty_{};
  std::uint64_t revision_ = 0;
};

}  // namespace

std::unique_ptr<ICanvas2D> create_canvas2d(
    std::uint32_t width,
    std::uint32_t height,
    IsolatedPixelPool& pixel_pool,
    const FontRegistry* fonts) {
  auto canvas = std::make_unique<CpuCanvas2D>(width, height, pixel_pool, fonts);
  return canvas->valid() ? std::move(canvas) : nullptr;
}

}  // namespace nxrpg::jsc_mvz

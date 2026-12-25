#pragma once

#include <cstdint>
#include <filesystem>
#include <memory>
#include <string_view>

#include "jsc_mvz/gfx_backend.hpp"
#include "jsc_mvz/memory_pool.hpp"

namespace nxrpg::jsc_mvz {

struct ColorRgba {
  std::uint8_t r = 0;
  std::uint8_t g = 0;
  std::uint8_t b = 0;
  std::uint8_t a = 255;
};

struct TextMetrics {
  float width = 0.0f;
  float ascent = 0.0f;
  float descent = 0.0f;
  std::uint32_t shaped_glyphs = 0;
};

/// Font registry backed by FreeType + HarfBuzz (and Skia SkTypeface when CPU Skia is enabled).
/// Loads Horizon shared system fonts on Switch and game/fallback `.ttf`/`.otf`/`.ttc` files.
class FontRegistry {
 public:
  FontRegistry();
  ~FontRegistry();

  FontRegistry(const FontRegistry&) = delete;
  FontRegistry& operator=(const FontRegistry&) = delete;

  /// Loads Switch Horizon shared fonts (`plGetSharedFontByType`) when running on Switch.
  bool load_system_fonts();

  /// Loads a TTF/OTF/TTC font file from disk.
  bool load_font_file(const std::filesystem::path& path);

  /// Loads a TTF/OTF/TTC font directly from in-memory bytes.
  bool load_font_memory(const std::uint8_t* data, std::size_t size, std::string_view label = {});

  [[nodiscard]] std::size_t font_count() const noexcept;
  [[nodiscard]] TextMetrics measure_utf8(std::string_view utf8, float font_size_px) const;

  /// Shapes and draws UTF-8 text with multi-font CJK fallback onto a Skia `SkCanvas*` (no-op without Skia).
  void draw_text_on_skia(
      void* sk_canvas,
      std::string_view utf8,
      float x,
      float y,
      float font_size_px,
      ColorRgba fill_color,
      ColorRgba stroke_color = {0, 0, 0, 0},
      float stroke_width = 0.0f) const;

  struct Impl;
  [[nodiscard]] Impl* impl() noexcept { return impl_.get(); }
  [[nodiscard]] const Impl* impl() const noexcept { return impl_.get(); }

 private:
  std::unique_ptr<Impl> impl_;
};

/// Stripped pure-CPU Skia Canvas2D surface backed directly by `IsolatedPixelPool` (TLSF),
/// with accumulated dirty-region tracking and partial sub-rect uploads to `IGfxBackend`.
class ICanvas2D {
 public:
  virtual ~ICanvas2D() = default;

  [[nodiscard]] virtual std::uint32_t width() const noexcept = 0;
  [[nodiscard]] virtual std::uint32_t height() const noexcept = 0;
  [[nodiscard]] virtual std::uint64_t revision() const noexcept = 0;
  [[nodiscard]] virtual std::string_view backend_name() const noexcept = 0;

  virtual void clear_rect(std::uint32_t x, std::uint32_t y, std::uint32_t w, std::uint32_t h) = 0;
  virtual void fill_rect(std::uint32_t x, std::uint32_t y, std::uint32_t w, std::uint32_t h, ColorRgba color) = 0;
  virtual void stroke_rect(
      std::uint32_t x, std::uint32_t y, std::uint32_t w, std::uint32_t h,
      ColorRgba color, float line_width = 1.0f) = 0;

  virtual bool draw_image(
      const std::uint8_t* src_rgba,
      std::uint32_t src_width,
      std::uint32_t src_height,
      std::uint32_t src_stride_bytes,
      std::uint32_t sx, std::uint32_t sy, std::uint32_t sw, std::uint32_t sh,
      std::int32_t dx, std::int32_t dy, std::uint32_t dw, std::uint32_t dh,
      float alpha = 1.0f) = 0;

  [[nodiscard]] virtual TextMetrics measure_text(std::string_view utf8, float font_size_px) const = 0;
  virtual void draw_text(
      std::string_view utf8,
      float x,
      float y,
      float font_size_px,
      ColorRgba fill_color,
      ColorRgba stroke_color = {0, 0, 0, 0},
      float stroke_width = 0.0f) = 0;

  virtual void mark_dirty(DirtyRect rect) = 0;
  [[nodiscard]] virtual DirtyRect peek_dirty_rect() const noexcept = 0;
  [[nodiscard]] virtual DirtyRect consume_dirty_rect() = 0;

  /// Uploads only the accumulated dirty sub-rectangle to `gfx` (no-op when clean).
  /// Returns true if an upload occurred or canvas was already clean; false only on GPU upload error.
  [[nodiscard]] virtual bool sync_to_texture(IGfxBackend& gfx, std::uint64_t texture_id) = 0;

  [[nodiscard]] virtual const std::uint8_t* pixels() const noexcept = 0;
  [[nodiscard]] virtual std::uint32_t stride_bytes() const noexcept = 0;
};

/// Creates a Canvas2D whose RGBA8 backing buffer lives in `pixel_pool` (TLSF).
/// Uses pure CPU Skia + FreeType/HarfBuzz when `NXRPG_HAS_SKIA` is enabled, or the software fallback on host.
[[nodiscard]] std::unique_ptr<ICanvas2D> create_canvas2d(
    std::uint32_t width,
    std::uint32_t height,
    IsolatedPixelPool& pixel_pool,
    const FontRegistry* fonts = nullptr);

}  // namespace nxrpg::jsc_mvz

#pragma once

#include <cstdint>
#include <vector>

#include "jsc_mvz/gfx_backend.hpp"

namespace nxrpg::jsc_mvz {

/// Stripped CPU Skia Canvas2D surface interface (Stage 1) with dirty-region accumulation.
/// Only dirty sub-rectangles are submitted to `IGfxBackend::upload_texture()`.
class ICanvas2D {
 public:
  virtual ~ICanvas2D() = default;

  [[nodiscard]] virtual std::uint32_t width() const noexcept = 0;
  [[nodiscard]] virtual std::uint32_t height() const noexcept = 0;
  [[nodiscard]] virtual std::uint64_t revision() const noexcept = 0;

  virtual void clear_rect(std::uint32_t x, std::uint32_t y, std::uint32_t w, std::uint32_t h) = 0;
  virtual void mark_dirty(DirtyRect rect) = 0;
  [[nodiscard]] virtual DirtyRect consume_dirty_rect() = 0;

  [[nodiscard]] virtual const std::uint8_t* pixels() const noexcept = 0;
  [[nodiscard]] virtual std::uint32_t stride_bytes() const noexcept = 0;
};

}  // namespace nxrpg::jsc_mvz

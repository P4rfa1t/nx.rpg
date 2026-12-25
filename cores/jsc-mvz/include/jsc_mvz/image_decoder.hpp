#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

#include "jsc_mvz/memory_pool.hpp"

namespace nxrpg::jsc_mvz {

enum class ImageFormat : std::uint8_t {
  Unknown = 0,
  Png,   // Wuffs (zero internal malloc)
  Jpeg,  // Wuffs
  Gif,   // Wuffs
  WebP,  // libwebp fallback
};

struct DecodedImage {
  std::uint32_t width = 0;
  std::uint32_t height = 0;
  std::uint32_t stride_bytes = 0;
  ImageFormat format = ImageFormat::Unknown;
  void* pool_pixels = nullptr;  // Allocated from IsolatedPixelPool; released after GPU upload
  std::size_t byte_size = 0;
};

/// Image decoder abstraction backed by Wuffs (PNG/JPEG/GIF, fixed reusable workbuf)
/// and libwebp (WebP), writing output directly into IsolatedPixelPool.
class IImageDecoder {
 public:
  virtual ~IImageDecoder() = default;

  [[nodiscard]] virtual ImageFormat sniff(std::span<const std::uint8_t> encoded) const noexcept = 0;
  [[nodiscard]] virtual bool decode_into_pool(
      std::span<const std::uint8_t> encoded,
      IsolatedPixelPool& pixel_pool,
      DecodedImage& out) = 0;
};

}  // namespace nxrpg::jsc_mvz

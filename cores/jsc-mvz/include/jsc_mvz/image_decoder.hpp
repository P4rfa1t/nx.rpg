#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>

#include "jsc_mvz/gfx_backend.hpp"
#include "jsc_mvz/memory_pool.hpp"

namespace nxrpg::jsc_mvz {

enum class ImageFormat : std::uint8_t {
  Unknown = 0,
  Png,   // Wuffs v0.4 (zero internal malloc, reusable fixed workbuf)
  Jpeg,  // Wuffs v0.4
  Gif,   // Wuffs v0.4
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

struct ImageDecoderStats {
  std::uint64_t decoded_png = 0;
  std::uint64_t decoded_jpeg = 0;
  std::uint64_t decoded_gif = 0;
  std::uint64_t decoded_webp = 0;
  std::uint64_t decode_failures = 0;
  std::size_t workbuf_capacity_bytes = 0;
};

/// Image decoder abstraction backed by Wuffs v0.4 (PNG/JPEG/GIF, fixed reusable workbuf)
/// and libwebp (WebP), writing RGBA8 output directly into IsolatedPixelPool.
class IImageDecoder {
 public:
  virtual ~IImageDecoder() = default;

  [[nodiscard]] virtual ImageFormat sniff(std::span<const std::uint8_t> encoded) const noexcept = 0;
  [[nodiscard]] virtual bool decode_into_pool(
      std::span<const std::uint8_t> encoded,
      IsolatedPixelPool& pixel_pool,
      DecodedImage& out) = 0;
  [[nodiscard]] virtual ImageDecoderStats stats() const noexcept = 0;
};

/// Creates a Wuffs v0.4 (PNG/JPEG/GIF) + libwebp (WebP) decoder with a fixed reusable workbuf.
[[nodiscard]] std::unique_ptr<IImageDecoder> create_wuffs_image_decoder(
    std::size_t workbuf_bytes = 2ULL * 1024 * 1024);

/// Releases CPU pixel memory back to `pixel_pool` and clears `image`.
void release_decoded_image(DecodedImage& image, IsolatedPixelPool& pixel_pool) noexcept;

/// Uploads a decoded static texture to `gfx` and immediately frees CPU pixels from `pixel_pool`.
[[nodiscard]] bool upload_and_release_static_image(
    IGfxBackend& gfx,
    std::uint64_t texture_id,
    std::uint64_t source_serial,
    DecodedImage& image,
    IsolatedPixelPool& pixel_pool);

}  // namespace nxrpg::jsc_mvz

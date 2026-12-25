#include "jsc_mvz/image_decoder.hpp"

#include <cstring>
#include <mutex>

#if defined(NXRPG_HAS_LIBWEBP)
#include <webp/decode.h>
#endif

extern "C" {
struct nxrpg_wuffs_ctx;
typedef void* (*nxrpg_pixel_alloc_fn)(void* user_ctx, std::size_t byte_size);
typedef void (*nxrpg_pixel_free_fn)(void* user_ctx, void* ptr);

nxrpg_wuffs_ctx* nxrpg_wuffs_create(std::size_t workbuf_bytes);
void nxrpg_wuffs_destroy(nxrpg_wuffs_ctx* ctx);
std::size_t nxrpg_wuffs_workbuf_size(const nxrpg_wuffs_ctx* ctx);
int nxrpg_wuffs_decode_rgba(
    nxrpg_wuffs_ctx* ctx,
    int format,
    const std::uint8_t* encoded,
    std::size_t encoded_size,
    std::uint32_t max_dim,
    nxrpg_pixel_alloc_fn alloc_fn,
    nxrpg_pixel_free_fn free_fn,
    void* user_ctx,
    std::uint32_t* out_width,
    std::uint32_t* out_height,
    std::uint32_t* out_stride,
    void** out_pixels,
    std::size_t* out_byte_size);
}

namespace nxrpg::jsc_mvz {

namespace {

constexpr std::uint32_t kMaxImageDim = 16384;
constexpr int kWuffsPng = 1;
constexpr int kWuffsJpeg = 2;
constexpr int kWuffsGif = 3;

void* pool_alloc_cb(void* user_ctx, std::size_t byte_size) {
  return static_cast<IsolatedPixelPool*>(user_ctx)->allocate(byte_size, 64);
}

void pool_free_cb(void* user_ctx, void* ptr) {
  static_cast<IsolatedPixelPool*>(user_ctx)->deallocate(ptr);
}

class WuffsImageDecoder final : public IImageDecoder {
 public:
  explicit WuffsImageDecoder(std::size_t workbuf_bytes)
      : ctx_(nxrpg_wuffs_create(workbuf_bytes)) {
    stats_.workbuf_capacity_bytes = nxrpg_wuffs_workbuf_size(ctx_);
  }

  ~WuffsImageDecoder() override {
    nxrpg_wuffs_destroy(ctx_);
    ctx_ = nullptr;
  }

  ImageFormat sniff(std::span<const std::uint8_t> encoded) const noexcept override {
    if (encoded.size() >= 8 &&
        std::memcmp(encoded.data(), "\x89PNG\r\n\x1A\n", 8) == 0) {
      return ImageFormat::Png;
    }
    if (encoded.size() >= 3 &&
        encoded[0] == 0xFF && encoded[1] == 0xD8 && encoded[2] == 0xFF) {
      return ImageFormat::Jpeg;
    }
    if (encoded.size() >= 6 &&
        (std::memcmp(encoded.data(), "GIF87a", 6) == 0 ||
         std::memcmp(encoded.data(), "GIF89a", 6) == 0)) {
      return ImageFormat::Gif;
    }
    if (encoded.size() >= 12 &&
        std::memcmp(encoded.data(), "RIFF", 4) == 0 &&
        std::memcmp(encoded.data() + 8, "WEBP", 4) == 0) {
      return ImageFormat::WebP;
    }
    return ImageFormat::Unknown;
  }

  bool decode_into_pool(
      std::span<const std::uint8_t> encoded,
      IsolatedPixelPool& pixel_pool,
      DecodedImage& out) override {
    out = DecodedImage{};
    const ImageFormat fmt = sniff(encoded);
    if (fmt == ImageFormat::Unknown || encoded.empty()) {
      ++stats_.decode_failures;
      return false;
    }

    if (fmt == ImageFormat::WebP) {
      if (decode_webp(encoded, pixel_pool, out)) {
        std::lock_guard<std::mutex> lock(decode_mu_);
        ++stats_.decoded_webp;
        return true;
      }
      std::lock_guard<std::mutex> lock(decode_mu_);
      ++stats_.decode_failures;
      return false;
    }

    std::lock_guard<std::mutex> lock(decode_mu_);
    if (!ctx_) {
      ++stats_.decode_failures;
      return false;
    }

    const int wuffs_fmt = (fmt == ImageFormat::Png) ? kWuffsPng
                          : (fmt == ImageFormat::Jpeg) ? kWuffsJpeg
                          : kWuffsGif;
    const int ok = nxrpg_wuffs_decode_rgba(
        ctx_,
        wuffs_fmt,
        encoded.data(),
        encoded.size(),
        kMaxImageDim,
        &pool_alloc_cb,
        &pool_free_cb,
        &pixel_pool,
        &out.width,
        &out.height,
        &out.stride_bytes,
        &out.pool_pixels,
        &out.byte_size);
    if (!ok) {
      out = DecodedImage{};
      ++stats_.decode_failures;
      return false;
    }

    stats_.workbuf_capacity_bytes = nxrpg_wuffs_workbuf_size(ctx_);
    out.format = fmt;
    if (fmt == ImageFormat::Png) ++stats_.decoded_png;
    else if (fmt == ImageFormat::Jpeg) ++stats_.decoded_jpeg;
    else if (fmt == ImageFormat::Gif) ++stats_.decoded_gif;
    return true;
  }

  ImageDecoderStats stats() const noexcept override {
    std::lock_guard<std::mutex> lock(decode_mu_);
    return stats_;
  }

 private:
  bool decode_webp(
      std::span<const std::uint8_t> encoded,
      IsolatedPixelPool& pixel_pool,
      DecodedImage& out) {
#if defined(NXRPG_HAS_LIBWEBP)
    int w = 0;
    int h = 0;
    if (!WebPGetInfo(encoded.data(), encoded.size(), &w, &h)) return false;
    if (w <= 0 || h <= 0 || w > static_cast<int>(kMaxImageDim) || h > static_cast<int>(kMaxImageDim)) {
      return false;
    }
    const std::uint32_t stride = static_cast<std::uint32_t>(w) * 4u;
    const std::size_t byte_size = static_cast<std::size_t>(stride) * static_cast<std::size_t>(h);
    void* pixels = pixel_pool.allocate(byte_size, 64);
    if (!pixels) return false;

    std::uint8_t* decoded = WebPDecodeRGBAInto(
        encoded.data(), encoded.size(),
        static_cast<std::uint8_t*>(pixels), byte_size, static_cast<int>(stride));
    if (!decoded) {
      pixel_pool.deallocate(pixels);
      return false;
    }

    out.width = static_cast<std::uint32_t>(w);
    out.height = static_cast<std::uint32_t>(h);
    out.stride_bytes = stride;
    out.format = ImageFormat::WebP;
    out.pool_pixels = pixels;
    out.byte_size = byte_size;
    return true;
#else
    (void)encoded;
    (void)pixel_pool;
    (void)out;
    return false;
#endif
  }

  mutable std::mutex decode_mu_;
  nxrpg_wuffs_ctx* ctx_ = nullptr;
  ImageDecoderStats stats_{};
};

}  // namespace

std::unique_ptr<IImageDecoder> create_wuffs_image_decoder(std::size_t workbuf_bytes) {
  return std::make_unique<WuffsImageDecoder>(workbuf_bytes);
}

void release_decoded_image(DecodedImage& image, IsolatedPixelPool& pixel_pool) noexcept {
  if (image.pool_pixels) {
    pixel_pool.deallocate(image.pool_pixels);
    image.pool_pixels = nullptr;
  }
  image.byte_size = 0;
}

bool upload_and_release_static_image(
    IGfxBackend& gfx,
    std::uint64_t texture_id,
    std::uint64_t source_serial,
    DecodedImage& image,
    IsolatedPixelPool& pixel_pool) {
  if (!image.pool_pixels || image.byte_size == 0) return false;
  TextureUploadRequest req{};
  req.texture_id = texture_id;
  req.source_serial = source_serial;
  req.pixels = static_cast<const std::uint8_t*>(image.pool_pixels);
  req.byte_size = image.byte_size;
  req.stride_bytes = image.stride_bytes;
  req.release_source_after_upload = true;

  const bool ok = gfx.upload_texture(req);
  if (ok) {
    release_decoded_image(image, pixel_pool);
  }
  return ok;
}

}  // namespace nxrpg::jsc_mvz

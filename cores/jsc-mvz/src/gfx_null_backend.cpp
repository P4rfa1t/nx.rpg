#include "jsc_mvz/gfx_backend.hpp"

#include <unordered_map>

namespace nxrpg::jsc_mvz {

namespace {

std::size_t bytes_per_pixel(PixelFormat fmt) noexcept {
  switch (fmt) {
    case PixelFormat::R8Unorm:
      return 1;
    case PixelFormat::Rgba8Unorm:
    case PixelFormat::Bgra8Unorm:
    default:
      return 4;
  }
}

class NullHostGfxBackend final : public IGfxBackend {
 public:
  GfxBackendKind kind() const noexcept override { return GfxBackendKind::NullHost; }
  std::string_view name() const noexcept override { return "null-host"; }

  bool initialize(std::uint32_t width, std::uint32_t height, bool vsync) override {
    width_ = width;
    height_ = height;
    vsync_ = vsync;
    initialized_ = (width > 0 && height > 0);
    return initialized_;
  }

  void shutdown() override {
    textures_.clear();
    stats_.active_textures = 0;
    stats_.estimated_gpu_bytes = 0;
    initialized_ = false;
  }

  std::uint64_t create_texture(const TextureDesc& desc) override {
    if (!initialized_ || desc.width == 0 || desc.height == 0) return 0;
    const std::uint64_t id = next_texture_id_++;
    const std::size_t bytes =
        static_cast<std::size_t>(desc.width) * desc.height * bytes_per_pixel(desc.format);
    textures_.emplace(id, TextureEntry{desc, bytes, 0});
    stats_.active_textures = textures_.size();
    stats_.estimated_gpu_bytes += bytes;
    return id;
  }

  bool upload_texture(const TextureUploadRequest& req) override {
    auto it = textures_.find(req.texture_id);
    if (it == textures_.end() || !req.pixels || req.byte_size == 0) return false;
    auto& entry = it->second;

    // Skip duplicate uploads when a static/unchanged source serial matches the live texture.
    if (req.source_serial != 0 && entry.last_serial == req.source_serial) {
      ++stats_.skipped_static_uploads;
      stats_.skipped_bytes += req.byte_size;
      return true;
    }

    const bool is_sub_rect =
        !req.dirty.empty() &&
        (req.dirty.x != 0 || req.dirty.y != 0 ||
         req.dirty.width < entry.desc.width || req.dirty.height < entry.desc.height);

    std::size_t submitted_bytes = req.byte_size;
    if (is_sub_rect) {
      const std::size_t bpp = bytes_per_pixel(entry.desc.format);
      submitted_bytes = static_cast<std::size_t>(req.dirty.width) * req.dirty.height * bpp;
      ++stats_.dirty_sub_uploads;
    }

    entry.last_serial = req.source_serial;
    ++stats_.uploads;
    stats_.uploaded_bytes += submitted_bytes;
    return true;
  }

  bool blit_texture_to_screen(std::uint64_t texture_id) override {
    return initialized_ && textures_.find(texture_id) != textures_.end();
  }

  void destroy_texture(std::uint64_t texture_id) override {
    auto it = textures_.find(texture_id);
    if (it == textures_.end()) return;
    stats_.estimated_gpu_bytes -= it->second.gpu_bytes;
    textures_.erase(it);
    stats_.active_textures = textures_.size();
  }

  void begin_frame() override {}

  bool present() override {
    if (!initialized_) return false;
    ++stats_.presents;
    return true;
  }

  GfxFrameStats stats() const noexcept override { return stats_; }

 private:
  struct TextureEntry {
    TextureDesc desc;
    std::size_t gpu_bytes = 0;
    std::uint64_t last_serial = 0;
  };

  bool initialized_ = false;
  std::uint32_t width_ = 0;
  std::uint32_t height_ = 0;
  bool vsync_ = true;
  std::uint64_t next_texture_id_ = 1;
  std::unordered_map<std::uint64_t, TextureEntry> textures_;
  GfxFrameStats stats_{};
};

}  // namespace

std::unique_ptr<IGfxBackend> create_null_gfx_backend() {
  return std::make_unique<NullHostGfxBackend>();
}

GfxBackendKind parse_gfx_backend(std::string_view text) noexcept {
  if (text == "gles3") return GfxBackendKind::Gles3;
  if (text == "deko3d") return GfxBackendKind::Deko3d;
  if (text == "null-host") return GfxBackendKind::NullHost;
  return GfxBackendKind::Auto;
}

std::string_view to_string(GfxBackendKind kind) noexcept {
  switch (kind) {
    case GfxBackendKind::Gles3:
      return "gles3";
    case GfxBackendKind::Deko3d:
      return "deko3d";
    case GfxBackendKind::NullHost:
      return "null-host";
    case GfxBackendKind::Auto:
    default:
      return "auto";
  }
}

}  // namespace nxrpg::jsc_mvz

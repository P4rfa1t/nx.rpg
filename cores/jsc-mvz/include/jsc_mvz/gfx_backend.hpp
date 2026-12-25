#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string_view>

namespace nxrpg::jsc_mvz {

enum class GfxBackendKind : std::uint8_t {
  Auto = 0,
  Gles3,
  Deko3d,
  NullHost,
};

enum class PixelFormat : std::uint8_t {
  Rgba8Unorm = 0,
  Bgra8Unorm,
  R8Unorm,
};

struct DirtyRect {
  std::uint32_t x = 0;
  std::uint32_t y = 0;
  std::uint32_t width = 0;
  std::uint32_t height = 0;

  [[nodiscard]] constexpr bool empty() const noexcept {
    return width == 0 || height == 0;
  }
};

struct TextureDesc {
  std::uint32_t width = 0;
  std::uint32_t height = 0;
  PixelFormat format = PixelFormat::Rgba8Unorm;
  bool static_immutable = false;  // Eligible for upload-and-release CPU pixel drop
};

struct TextureUploadRequest {
  std::uint64_t texture_id = 0;
  std::uint64_t source_serial = 0;
  const std::uint8_t* pixels = nullptr;
  std::size_t byte_size = 0;
  std::uint32_t stride_bytes = 0;
  DirtyRect dirty{};
  bool release_source_after_upload = false;
};

struct GfxFrameStats {
  std::uint64_t presents = 0;
  std::uint64_t uploads = 0;
  std::uint64_t dirty_sub_uploads = 0;
  std::uint64_t skipped_static_uploads = 0;
  std::uint64_t uploaded_bytes = 0;
  std::uint64_t skipped_bytes = 0;
  std::uint64_t active_textures = 0;
  std::uint64_t estimated_gpu_bytes = 0;
};

/// Dual-backend graphics abstraction (Stage 1: Mesa EGL/GLES3; Stage 3: deko3d + uam).
class IGfxBackend {
 public:
  virtual ~IGfxBackend() = default;

  [[nodiscard]] virtual GfxBackendKind kind() const noexcept = 0;
  [[nodiscard]] virtual std::string_view name() const noexcept = 0;

  virtual bool initialize(std::uint32_t width, std::uint32_t height, bool vsync) = 0;
  virtual void shutdown() = 0;

  [[nodiscard]] virtual std::uint64_t create_texture(const TextureDesc& desc) = 0;
  virtual bool upload_texture(const TextureUploadRequest& req) = 0;
  virtual bool blit_texture_to_screen(std::uint64_t texture_id) = 0;
  virtual void destroy_texture(std::uint64_t texture_id) = 0;

  virtual void begin_frame() = 0;
  virtual bool present() = 0;

  [[nodiscard]] virtual GfxFrameStats stats() const noexcept = 0;
};

/// Creates a host-testable NullHost graphics backend that tracks uploads, dirty rects, and skips.
[[nodiscard]] std::unique_ptr<IGfxBackend> create_null_gfx_backend();

/// Creates the Mesa EGL/GLES3 graphics backend bound to a libnx NWindow (returns nullptr on non-Switch hosts).
[[nodiscard]] std::unique_ptr<IGfxBackend> create_gles3_gfx_backend(void* native_window);

[[nodiscard]] GfxBackendKind parse_gfx_backend(std::string_view text) noexcept;
[[nodiscard]] std::string_view to_string(GfxBackendKind kind) noexcept;

}  // namespace nxrpg::jsc_mvz

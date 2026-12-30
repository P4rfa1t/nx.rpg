#include "jsc_mvz/deko3d_backend.hpp"
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <deko3d.h>
#include <limits>
#include <map>
#include <switch.h>
#include <unordered_map>
#include <vector>

namespace nxrpg::jsc_mvz {
namespace {
constexpr uint32_t kCommandBytes = 65536;
constexpr unsigned kBuffers = 2;
uint32_t aligned(uint32_t n, uint32_t a) {
  if (!a || n > UINT32_MAX - (a - 1))
    return 0;
  return (n + a - 1) & ~(a - 1);
}
class Backend final : public IGfxBackend {
public:
  explicit Backend(void *w) : window_(w) {}
  ~Backend() override { shutdown(); }
  GfxBackendKind kind() const noexcept override {
    return GfxBackendKind::Deko3d;
  }
  std::string_view name() const noexcept override {
    return "deko3d-experimental";
  }
  bool initialize(uint32_t w, uint32_t h, bool vsync) override {
    if (device_ || !window_ || !w || !h || w > 4096 || h > 4096)
      return false;
    width_ = w;
    height_ = h;
    DkDeviceMaker dm;
    dkDeviceMakerDefaults(&dm);
    device_ = dkDeviceCreate(&dm);
    if (!device_)
      return false;
    DkQueueMaker qm;
    dkQueueMakerDefaults(&qm, device_);
    qm.flags = DkQueueFlags_Graphics;
    queue_ = dkQueueCreate(&qm);
    if (!queue_) {
      shutdown();
      return false;
    }
    DkImageLayoutMaker lm;
    dkImageLayoutMakerDefaults(&lm, device_);
    lm.flags = DkImageFlags_UsageRender | DkImageFlags_UsagePresent |
               DkImageFlags_Usage2DEngine;
    lm.format = DkImageFormat_RGBA8_Unorm;
    lm.dimensions[0] = w;
    lm.dimensions[1] = h;
    DkImageLayout layout;
    dkImageLayoutInitialize(&layout, &lm);
    uint32_t bytes = aligned(dkImageLayoutGetSize(&layout),
                             dkImageLayoutGetAlignment(&layout));
    if (!bytes || bytes > UINT32_MAX / kBuffers) {
      shutdown();
      return false;
    }
    frame_mem_ = block(bytes * kBuffers,
                       DkMemBlockFlags_GpuCached | DkMemBlockFlags_Image);
    if (!frame_mem_) {
      shutdown();
      return false;
    }
    const DkImage *images[kBuffers];
    for (unsigned i = 0; i < kBuffers; i++) {
      dkImageInitialize(&frames_[i], &layout, frame_mem_, i * bytes);
      images[i] = &frames_[i];
    }
    DkSwapchainMaker sm;
    dkSwapchainMakerDefaults(&sm, device_, window_, images, kBuffers);
    swap_ = dkSwapchainCreate(&sm);
    if (!swap_) {
      shutdown();
      return false;
    }
    dkSwapchainSetSwapInterval(swap_, vsync ? 1 : 0);
    command_mem_ = block(kCommandBytes, DkMemBlockFlags_CpuUncached |
                                            DkMemBlockFlags_GpuCached);
    DkCmdBufMaker cm;
    dkCmdBufMakerDefaults(&cm, device_);
    cmd_ = dkCmdBufCreate(&cm);
    if (!command_mem_ || !cmd_) {
      shutdown();
      return false;
    }
    texture_mem_ = block(kTexturePoolBytes,
                         DkMemBlockFlags_GpuCached | DkMemBlockFlags_Image);
    descriptor_mem_ =
        block(DK_MEMBLOCK_ALIGNMENT,
              DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached);
    code_mem_ =
        block(65536, DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached |
                         DkMemBlockFlags_Code);
    if (!texture_mem_ || !descriptor_mem_ || !code_mem_ ||
        !load_shader("romfs:/shaders/deko_fullscreen_vsh.dksh", 0, vertex_) ||
        !load_shader("romfs:/shaders/deko_fullscreen_fsh.dksh", 32768,
                     fragment_)) {
      shutdown();
      return false;
    }
    free_ranges_.emplace(0, kTexturePoolBytes);
    return true;
  }
  void shutdown() override {
    if (queue_)
      dkQueueWaitIdle(queue_);
    textures_.clear();
    free_ranges_.clear();
    stats_.active_textures = 0;
    stats_.estimated_gpu_bytes = 0;
    if (swap_) {
      dkSwapchainDestroy(swap_);
      swap_ = nullptr;
    }
    if (cmd_) {
      dkCmdBufDestroy(cmd_);
      cmd_ = nullptr;
    }
    if (command_mem_) {
      dkMemBlockDestroy(command_mem_);
      command_mem_ = nullptr;
    }
    if (descriptor_mem_) {
      dkMemBlockDestroy(descriptor_mem_);
      descriptor_mem_ = nullptr;
    }
    if (code_mem_) {
      dkMemBlockDestroy(code_mem_);
      code_mem_ = nullptr;
    }
    if (texture_mem_) {
      dkMemBlockDestroy(texture_mem_);
      texture_mem_ = nullptr;
    }
    if (frame_mem_) {
      dkMemBlockDestroy(frame_mem_);
      frame_mem_ = nullptr;
    }
    if (queue_) {
      dkQueueDestroy(queue_);
      queue_ = nullptr;
    }
    if (device_) {
      dkDeviceDestroy(device_);
      device_ = nullptr;
    }
    slot_ = -1;
  }
  uint64_t create_texture(const TextureDesc &d) override {
    if (!device_ || !d.width || !d.height || d.width > 4096 ||
        d.height > 4096 || d.format != PixelFormat::Rgba8Unorm)
      return 0;
    DkImageLayoutMaker lm;
    dkImageLayoutMakerDefaults(&lm, device_);
    lm.flags = DkImageFlags_Usage2DEngine;
    lm.format = DkImageFormat_RGBA8_Unorm;
    lm.dimensions[0] = d.width;
    lm.dimensions[1] = d.height;
    DkImageLayout layout;
    dkImageLayoutInitialize(&layout, &lm);
    uint32_t size =
        aligned(dkImageLayoutGetSize(&layout), DK_MEMBLOCK_ALIGNMENT);
    if (!size)
      return 0;
    uint32_t offset = 0;
    if (!allocate_range(size, dkImageLayoutGetAlignment(&layout), offset))
      return 0;
    uint64_t id = next_++;
    auto [it, ok] = textures_.try_emplace(id);
    if (!ok) {
      free_range(offset, size);
      return 0;
    }
    auto &t = it->second;
    t.desc = d;
    t.offset = offset;
    t.bytes = size;
    dkImageInitialize(&t.image, &layout, texture_mem_, offset);
    stats_.active_textures = textures_.size();
    stats_.estimated_gpu_bytes += size;
    return id;
  }
  bool upload_texture(const TextureUploadRequest &r) override {
    auto it = textures_.find(r.texture_id);
    if (it == textures_.end() || it->second.pending_destroy || !r.pixels ||
        !queue_ || slot_ >= 0)
      return false;
    auto &t = it->second;
    DirtyRect d = r.dirty.empty() ? DirtyRect{0, 0, t.desc.width, t.desc.height}
                                  : r.dirty;
    if (d.x > t.desc.width || d.y > t.desc.height ||
        d.width > t.desc.width - d.x || d.height > t.desc.height - d.y ||
        d.empty())
      return false;
    uint64_t stride =
        r.stride_bytes ? r.stride_bytes : uint64_t(t.desc.width) * 4;
    uint64_t end =
        uint64_t(d.y + d.height - 1) * stride + uint64_t(d.x + d.width) * 4;
    if (stride < uint64_t(t.desc.width) * 4 || end > r.byte_size)
      return false;
    if (r.source_serial && r.source_serial == t.serial) {
      ++stats_.skipped_static_uploads;
      stats_.skipped_bytes += r.byte_size;
      return true;
    }
    uint32_t row = aligned(d.width * 4, 32);
    uint64_t total = uint64_t(row) * d.height;
    if (!row || total > UINT32_MAX - DK_MEMBLOCK_ALIGNMENT)
      return false;
    uint32_t size =
        aligned(static_cast<uint32_t>(total), DK_MEMBLOCK_ALIGNMENT);
    DkMemBlock staging =
        block(size, DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached);
    if (!staging)
      return false;
    auto *dst = static_cast<uint8_t *>(dkMemBlockGetCpuAddr(staging));
    for (uint32_t y = 0; y < d.height; y++)
      std::memcpy(dst + size_t(y) * row,
                  r.pixels + size_t(d.y + y) * stride + size_t(d.x) * 4,
                  size_t(d.width) * 4);
    reset_commands();
    DkCopyBuf src{dkMemBlockGetGpuAddr(staging), row / 4, d.height};
    DkImageView view;
    dkImageViewDefaults(&view, &t.image);
    DkImageRect rect{d.x, d.y, 0, d.width, d.height, 1};
    dkCmdBufCopyBufferToImage(cmd_, &src, &view, &rect, 0);
    dkQueueSubmitCommands(queue_, dkCmdBufFinishList(cmd_));
    dkQueueWaitIdle(queue_);
    bool ok = !dkQueueIsInErrorState(queue_);
    dkMemBlockDestroy(staging);
    if (!ok)
      return false;
    t.serial = r.source_serial;
    ++stats_.uploads;
    stats_.uploaded_bytes += uint64_t(d.width) * d.height * 4;
    if (d.x || d.y || d.width != t.desc.width || d.height != t.desc.height)
      ++stats_.dirty_sub_uploads;
    return true;
  }
  void begin_frame() override {
    if (!swap_ || slot_ >= 0)
      return;
    dkQueueWaitIdle(queue_);
    reset_commands();
    slot_ = dkQueueAcquireImage(queue_, swap_);
    drew_ = false;
  }
  bool blit_texture_to_screen(uint64_t id) override {
    auto it = textures_.find(id);
    if (it == textures_.end() || it->second.pending_destroy || slot_ < 0 ||
        slot_ >= int(kBuffers))
      return false;
    if (drew_)
      return false;
    DkImageView src, dst;
    dkImageViewDefaults(&src, &it->second.image);
    dkImageViewDefaults(&dst, &frames_[slot_]);
    auto *base = static_cast<uint8_t *>(dkMemBlockGetCpuAddr(descriptor_mem_));
    auto *image = reinterpret_cast<DkImageDescriptor *>(base);
    auto *sampler_desc = reinterpret_cast<DkSamplerDescriptor *>(
        base + DK_IMAGE_DESCRIPTOR_ALIGNMENT);
    DkSampler sampler;
    dkSamplerDefaults(&sampler);
    dkImageDescriptorInitialize(image, &src, false, false);
    dkSamplerDescriptorInitialize(sampler_desc, &sampler);
    auto addr = dkMemBlockGetGpuAddr(descriptor_mem_);
    dkCmdBufBindImageDescriptorSet(cmd_, addr, 1);
    dkCmdBufBindSamplerDescriptorSet(cmd_, addr + DK_IMAGE_DESCRIPTOR_ALIGNMENT,
                                     1);
    DkResHandle handle = dkMakeTextureHandle(0, 0);
    dkCmdBufBindTextures(cmd_, DkStage_Fragment, 0, &handle, 1);
    dkCmdBufBindRenderTarget(cmd_, &dst, nullptr);
    DkViewport viewport{0, 0, float(width_), float(height_), 0, 1};
    DkScissor scissor{0, 0, width_, height_};
    dkCmdBufSetViewports(cmd_, 0, &viewport, 1);
    dkCmdBufSetScissors(cmd_, 0, &scissor, 1);
    DkRasterizerState raster;
    DkColorState color;
    DkColorWriteState write;
    dkRasterizerStateDefaults(&raster);
    dkColorStateDefaults(&color);
    dkColorWriteStateDefaults(&write);
    dkCmdBufBindRasterizerState(cmd_, &raster);
    dkCmdBufBindColorState(cmd_, &color);
    dkCmdBufBindColorWriteState(cmd_, &write);
    const DkShader *shaders[] = {&vertex_, &fragment_};
    dkCmdBufBindShaders(cmd_, DkStageFlag_GraphicsMask, shaders, 2);
    dkCmdBufDraw(cmd_, DkPrimitive_Triangles, 3, 1, 0, 0);
    drew_ = true;
    return true;
  }
  bool present() override {
    if (slot_ < 0 || slot_ >= int(kBuffers))
      return false;
    dkQueueSubmitCommands(queue_, dkCmdBufFinishList(cmd_));
    dkQueuePresentImage(queue_, swap_, slot_);
    slot_ = -1;
    bool ok = !dkQueueIsInErrorState(queue_);
    bool pending = false;
    for (auto &[id, t] : textures_) {
      (void)id;
      pending |= t.pending_destroy;
    }
    if (pending) {
      dkQueueWaitIdle(queue_);
      for (auto it = textures_.begin(); it != textures_.end();) {
        if (!it->second.pending_destroy) {
          ++it;
          continue;
        }
        stats_.estimated_gpu_bytes -= it->second.bytes;
        free_range(it->second.offset, it->second.bytes);
        it = textures_.erase(it);
      }
      stats_.active_textures = textures_.size();
    }
    ++stats_.presents;
    return ok;
  }
  void destroy_texture(uint64_t id) override {
    auto it = textures_.find(id);
    if (it == textures_.end())
      return;
    // Defer release until the currently recorded frame has completed.
    if (slot_ >= 0) {
      it->second.pending_destroy = true;
      return;
    }
    dkQueueWaitIdle(queue_);
    stats_.estimated_gpu_bytes -= it->second.bytes;
    free_range(it->second.offset, it->second.bytes);
    textures_.erase(it);
    stats_.active_textures = textures_.size();
  }
  GfxFrameStats stats() const noexcept override { return stats_; }

private:
  static constexpr uint32_t kTexturePoolBytes = 64 * 1024 * 1024;
  struct Texture {
    TextureDesc desc{};
    DkImage image{};
    uint32_t offset = 0;
    uint32_t bytes = 0;
    uint64_t serial = 0;
    bool pending_destroy = false;
  };
  bool allocate_range(uint32_t size, uint32_t alignment, uint32_t &out) {
    for (auto it = free_ranges_.begin(); it != free_ranges_.end(); ++it) {
      uint32_t start = it->first, length = it->second,
               pos = aligned(start, alignment);
      if ((!pos && start) || pos < start ||
          uint64_t(pos) + size > uint64_t(start) + length)
        continue;
      free_ranges_.erase(it);
      if (pos > start)
        free_ranges_.emplace(start, pos - start);
      uint32_t end = pos + size, old_end = start + length;
      if (end < old_end)
        free_ranges_.emplace(end, old_end - end);
      out = pos;
      return true;
    }
    return false;
  }
  void free_range(uint32_t offset, uint32_t size) {
    auto next = free_ranges_.lower_bound(offset);
    if (next != free_ranges_.begin()) {
      auto prev = std::prev(next);
      if (prev->first + prev->second == offset) {
        offset = prev->first;
        size += prev->second;
        free_ranges_.erase(prev);
      }
    }
    next = free_ranges_.lower_bound(offset);
    if (next != free_ranges_.end() && offset + size == next->first) {
      size += next->second;
      free_ranges_.erase(next);
    }
    free_ranges_.emplace(offset, size);
  }
  bool load_shader(const char *path, uint32_t offset, DkShader &shader) {
    FILE *f = std::fopen(path, "rb");
    if (!f)
      return false;
    bool ok = std::fseek(f, 0, SEEK_END) == 0;
    long n = ok ? std::ftell(f) : -1;
    if (n <= 0 || n > 32768 || std::fseek(f, 0, SEEK_SET) != 0) {
      std::fclose(f);
      return false;
    }
    ok = std::fread(static_cast<uint8_t *>(dkMemBlockGetCpuAddr(code_mem_)) +
                        offset,
                    1, size_t(n), f) == size_t(n);
    ok = std::fclose(f) == 0 && ok;
    if (!ok)
      return false;
    DkShaderMaker maker;
    dkShaderMakerDefaults(&maker, code_mem_, offset);
    dkShaderInitialize(&shader, &maker);
    return true;
  }
  DkMemBlock block(uint32_t n, uint32_t flags) {
    n = aligned(n, DK_MEMBLOCK_ALIGNMENT);
    if (!n)
      return nullptr;
    DkMemBlockMaker m;
    dkMemBlockMakerDefaults(&m, device_, n);
    m.flags = flags;
    return dkMemBlockCreate(&m);
  }
  void reset_commands() {
    dkCmdBufClear(cmd_);
    dkCmdBufAddMemory(cmd_, command_mem_, 0, kCommandBytes);
  }
  void *window_;
  DkDevice device_ = nullptr;
  DkQueue queue_ = nullptr;
  DkSwapchain swap_ = nullptr;
  DkMemBlock frame_mem_ = nullptr, command_mem_ = nullptr,
             texture_mem_ = nullptr, descriptor_mem_ = nullptr,
             code_mem_ = nullptr;
  DkCmdBuf cmd_ = nullptr;
  DkImage frames_[kBuffers]{};
  DkShader vertex_{}, fragment_{};
  bool drew_ = false;
  std::map<uint32_t, uint32_t> free_ranges_;
  uint32_t width_ = 0, height_ = 0;
  int slot_ = -1;
  uint64_t next_ = 1;
  std::unordered_map<uint64_t, Texture> textures_;
  GfxFrameStats stats_{};
};
} // namespace
std::unique_ptr<IGfxBackend> create_deko3d_gfx_backend(void *window) {
  return std::make_unique<Backend>(window);
}
} // namespace nxrpg::jsc_mvz

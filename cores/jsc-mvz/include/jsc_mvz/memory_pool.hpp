#pragma once

#include <cstddef>
#include <cstdint>
#include <mutex>
#include <vector>

namespace nxrpg::jsc_mvz {

/// Three-region physical memory policy replacing `fixed 3110 MiB`:
/// 1) OS / GPU / JIT+WASM code pages (reserved on demand)
/// 2) rpmalloc general heap (JS objects, C++ services, FFmpeg)
/// 3) TLSF isolated pixel/VRAM pool (decoded image rasters, Canvas2D buffers, future DkMemBlock)
struct MemoryBudget {
  std::size_t general_heap_soft_limit_bytes = 512ULL * 1024 * 1024;
  std::size_t pixel_pool_bytes = 192ULL * 1024 * 1024;
  std::size_t jit_code_reserve_bytes = 64ULL * 1024 * 1024;
};

struct PoolStats {
  std::size_t capacity_bytes = 0;
  std::size_t used_bytes = 0;
  std::size_t peak_used_bytes = 0;
  std::size_t live_allocations = 0;
  std::uint64_t total_allocations = 0;
  std::uint64_t failed_allocations = 0;
};

/// Isolated pixel / raster / VRAM arena with deterministic coalescing free-list
/// (TLSF-compatible boundary interface; ready to swap in upstream tlsf.c on Switch).
class IsolatedPixelPool {
 public:
  explicit IsolatedPixelPool(std::size_t capacity_bytes);
  ~IsolatedPixelPool();

  IsolatedPixelPool(const IsolatedPixelPool&) = delete;
  IsolatedPixelPool& operator=(const IsolatedPixelPool&) = delete;

  [[nodiscard]] void* allocate(std::size_t size, std::size_t alignment = 64);
  void deallocate(void* ptr) noexcept;

  [[nodiscard]] bool owns(const void* ptr) const noexcept;
  [[nodiscard]] PoolStats stats() const noexcept;

 private:
  struct Block {
    std::size_t offset = 0;
    std::size_t size = 0;
    bool free = true;
  };

  void coalesce_locked();

  mutable std::mutex mu_;
  std::vector<std::uint8_t> backing_;
  std::vector<Block> blocks_;
  PoolStats stats_{};
};

}  // namespace nxrpg::jsc_mvz

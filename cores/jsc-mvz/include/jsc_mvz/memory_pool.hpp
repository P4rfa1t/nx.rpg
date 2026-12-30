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

struct GeneralHeapStats {
  std::size_t mapped_bytes = 0;
  std::size_t mapped_peak_bytes = 0;
  std::size_t cached_bytes = 0;
  std::size_t huge_alloc_bytes = 0;
};

/// Process-wide rpmalloc general heap with Horizon-safe custom span mapping callbacks.
class GeneralHeap {
 public:
  static bool initialize();
  static void finalize();

  static void thread_initialize();
  static void thread_finalize();

  [[nodiscard]] static void* allocate(std::size_t size);
  [[nodiscard]] static void* aligned_allocate(std::size_t alignment, std::size_t size);
  [[nodiscard]] static void* reallocate(void* ptr, std::size_t size);
  static void deallocate(void* ptr) noexcept;

  [[nodiscard]] static GeneralHeapStats stats() noexcept;
  [[nodiscard]] static bool initialized() noexcept;
};

struct PoolFreeBlocks {
  std::size_t free_bytes = 0, largest_bytes = 0, blocks = 0;
};

struct PoolStats {
  std::size_t capacity_bytes = 0;
  std::size_t used_bytes = 0;
  std::size_t peak_used_bytes = 0;
  std::size_t live_allocations = 0;
  std::uint64_t total_allocations = 0;
  std::uint64_t failed_allocations = 0;
};

/// O(1) Two-Level Segregated Fit (TLSF) isolated pixel / raster / VRAM arena.
/// Decoded image rasters and Canvas2D buffers allocate here to avoid fragmenting the general heap.
class IsolatedPixelPool {
 public:
  explicit IsolatedPixelPool(std::size_t capacity_bytes);
  ~IsolatedPixelPool();

  IsolatedPixelPool(const IsolatedPixelPool&) = delete;
  IsolatedPixelPool& operator=(const IsolatedPixelPool&) = delete;

  [[nodiscard]] void* allocate(std::size_t size, std::size_t alignment = 64);
  void deallocate(void* ptr) noexcept;

  [[nodiscard]] bool owns(const void* ptr) const noexcept;
  // Linear TLSF walk, for diagnostics only. Block sizes precede alignment.
  [[nodiscard]] PoolFreeBlocks free_blocks() const noexcept;
  [[nodiscard]] PoolStats stats() const noexcept;

 private:
  mutable std::mutex mu_;
  std::vector<std::uint8_t> backing_;
  void* tlsf_handle_ = nullptr;
  PoolStats stats_{};
};

}  // namespace nxrpg::jsc_mvz

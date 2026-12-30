#include "jsc_mvz/memory_pool.hpp"

#include <atomic>
#include <cstdlib>
#include <cstring>

#include <rpmalloc.h>
#include <tlsf.h>

#if defined(__SWITCH__) || defined(NINTENDO_SWITCH)
#include <malloc.h>
#elif !defined(_WIN32)
#include <sys/mman.h>
#endif

namespace nxrpg::jsc_mvz {

namespace {

std::atomic<bool> g_rpmalloc_initialized{false};
std::mutex g_rpmalloc_init_mu;

void* nxrpg_rpmalloc_map(std::size_t size, std::size_t* offset) {
  constexpr std::size_t kSpanAlignment = 64 * 1024;  // 64 KiB rpmalloc default span size
  *offset = 0;
#if defined(__SWITCH__) || defined(NINTENDO_SWITCH)
  void* ptr = ::memalign(kSpanAlignment, size);
  if (ptr) {
    std::memset(ptr, 0, size);
  }
  return ptr;
#elif defined(_WIN32)
  void* ptr = _aligned_malloc(size, kSpanAlignment);
  if (ptr) {
    std::memset(ptr, 0, size);
  }
  return ptr;
#else
  // Allocate an extra alignment window via mmap so we can return a 64 KiB-aligned span.
  std::size_t padding = kSpanAlignment;
  void* raw = ::mmap(nullptr, size + padding, PROT_READ | PROT_WRITE,
                     MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
  if (raw == MAP_FAILED) return nullptr;
  const std::uintptr_t addr = reinterpret_cast<std::uintptr_t>(raw);
  const std::uintptr_t aligned = (addr + (kSpanAlignment - 1)) & ~(kSpanAlignment - 1);
  const std::size_t lead = static_cast<std::size_t>(aligned - addr);
  if (lead > 0) {
    ::munmap(raw, lead);
  }
  const std::size_t tail = padding - lead;
  if (tail > 0) {
    ::munmap(reinterpret_cast<void*>(aligned + size), tail);
  }
  return reinterpret_cast<void*>(aligned);
#endif
}

void nxrpg_rpmalloc_unmap(void* address, std::size_t size, std::size_t offset, std::size_t release) {
  if (!address) return;
  void* base = static_cast<std::uint8_t*>(address) - offset;
#if defined(__SWITCH__) || defined(NINTENDO_SWITCH)
  (void)size;
  if (release) {
    std::free(base);
  }
#elif defined(_WIN32)
  (void)size;
  if (release) {
    _aligned_free(base);
  }
#else
  if (release) {
    ::munmap(base, release);
  } else if (size > 0) {
    ::madvise(address, size, MADV_DONTNEED);
  }
#endif
}

}  // namespace

bool GeneralHeap::initialize() {
  std::lock_guard<std::mutex> lock(g_rpmalloc_init_mu);
  if (g_rpmalloc_initialized.load(std::memory_order_acquire)) {
    return true;
  }
  rpmalloc_config_t cfg{};
  cfg.memory_map = &nxrpg_rpmalloc_map;
  cfg.memory_unmap = &nxrpg_rpmalloc_unmap;
  cfg.page_size = 4096;
  cfg.span_size = 64 * 1024;
  cfg.span_map_count = 32;
  if (rpmalloc_initialize_config(&cfg) != 0) {
    return false;
  }
  g_rpmalloc_initialized.store(true, std::memory_order_release);
  return true;
}

void GeneralHeap::finalize() {
  std::lock_guard<std::mutex> lock(g_rpmalloc_init_mu);
  if (!g_rpmalloc_initialized.exchange(false, std::memory_order_acq_rel)) {
    return;
  }
  rpmalloc_finalize();
}

void GeneralHeap::thread_initialize() {
  if (g_rpmalloc_initialized.load(std::memory_order_acquire)) {
    rpmalloc_thread_initialize();
  }
}

void GeneralHeap::thread_finalize() {
  if (g_rpmalloc_initialized.load(std::memory_order_acquire)) {
    rpmalloc_thread_finalize(1);
  }
}

void* GeneralHeap::allocate(std::size_t size) {
  if (!g_rpmalloc_initialized.load(std::memory_order_acquire)) {
    if (!initialize()) return nullptr;
  }
  return rpmalloc(size);
}

void* GeneralHeap::aligned_allocate(std::size_t alignment, std::size_t size) {
  if (!g_rpmalloc_initialized.load(std::memory_order_acquire)) {
    if (!initialize()) return nullptr;
  }
  return rpaligned_alloc(alignment, size);
}

void* GeneralHeap::reallocate(void* ptr, std::size_t size) {
  if (!g_rpmalloc_initialized.load(std::memory_order_acquire)) {
    if (!initialize()) return nullptr;
  }
  return rprealloc(ptr, size);
}

void GeneralHeap::deallocate(void* ptr) noexcept {
  if (!ptr) return;
  rpfree(ptr);
}

GeneralHeapStats GeneralHeap::stats() noexcept {
  GeneralHeapStats out{};
  if (!g_rpmalloc_initialized.load(std::memory_order_acquire)) {
    return out;
  }
  rpmalloc_global_statistics_t st{};
  rpmalloc_global_statistics(&st);
  out.mapped_bytes = st.mapped;
  out.mapped_peak_bytes = st.mapped_peak;
  out.cached_bytes = st.cached;
  out.huge_alloc_bytes = st.huge_alloc;
  return out;
}

bool GeneralHeap::initialized() noexcept {
  return g_rpmalloc_initialized.load(std::memory_order_acquire);
}

// ============================================================================
// TLSF IsolatedPixelPool
// ============================================================================

IsolatedPixelPool::IsolatedPixelPool(std::size_t capacity_bytes) {
  // Reserve enough backing for TLSF control metadata (~6-8 KiB) plus requested usable capacity.
  const std::size_t min_control = tlsf_size() + tlsf_pool_overhead() + 4096;
  const std::size_t usable = capacity_bytes > 0 ? capacity_bytes : 4096;
  backing_.resize(min_control + usable);
  stats_.capacity_bytes = usable;
  tlsf_handle_ = tlsf_create_with_pool(backing_.data(), backing_.size());
}

IsolatedPixelPool::~IsolatedPixelPool() {
  if (tlsf_handle_) {
    tlsf_destroy(static_cast<tlsf_t>(tlsf_handle_));
    tlsf_handle_ = nullptr;
  }
}

void* IsolatedPixelPool::allocate(std::size_t size, std::size_t alignment) {
  if (size == 0 || !tlsf_handle_) return nullptr;
  if (alignment == 0 || (alignment & (alignment - 1)) != 0) {
    alignment = 64;
  }

  std::lock_guard<std::mutex> lock(mu_);
  if (stats_.used_bytes + size > stats_.capacity_bytes) {
    ++stats_.failed_allocations;
    return nullptr;
  }

  void* ptr = (alignment <= tlsf_align_size())
                  ? tlsf_malloc(static_cast<tlsf_t>(tlsf_handle_), size)
                  : tlsf_memalign(static_cast<tlsf_t>(tlsf_handle_), alignment, size);
  if (!ptr) {
    ++stats_.failed_allocations;
    return nullptr;
  }

  const std::size_t block_bytes = tlsf_block_size(ptr);
  stats_.used_bytes += block_bytes;
  if (stats_.used_bytes > stats_.peak_used_bytes) {
    stats_.peak_used_bytes = stats_.used_bytes;
  }
  ++stats_.live_allocations;
  ++stats_.total_allocations;
  return ptr;
}

void IsolatedPixelPool::deallocate(void* ptr) noexcept {
  if (!ptr || !tlsf_handle_) return;
  std::lock_guard<std::mutex> lock(mu_);
  if (!owns(ptr)) return;

  const std::size_t block_bytes = tlsf_block_size(ptr);
  tlsf_free(static_cast<tlsf_t>(tlsf_handle_), ptr);
  if (stats_.used_bytes >= block_bytes) {
    stats_.used_bytes -= block_bytes;
  } else {
    stats_.used_bytes = 0;
  }
  if (stats_.live_allocations > 0) {
    --stats_.live_allocations;
  }
}

bool IsolatedPixelPool::owns(const void* ptr) const noexcept {
  if (!ptr || backing_.empty()) return false;
  const auto* byte_ptr = static_cast<const std::uint8_t*>(ptr);
  const auto* base = backing_.data();
  return byte_ptr >= base && byte_ptr < base + backing_.size();
}

PoolFreeBlocks IsolatedPixelPool::free_blocks() const noexcept {
  std::lock_guard<std::mutex> lock(mu_);
  PoolFreeBlocks out;
  if (tlsf_handle_) {
    tlsf_walk_pool(tlsf_get_pool(static_cast<tlsf_t>(tlsf_handle_)),
      [](void*, size_t bytes, int used, void* user) {
        if (used) return;
        auto& info = *static_cast<PoolFreeBlocks*>(user);
        ++info.blocks;
        info.free_bytes += bytes;
        if (bytes > info.largest_bytes) info.largest_bytes = bytes;
      }, &out);
  }
  return out;
}

PoolStats IsolatedPixelPool::stats() const noexcept {
  std::lock_guard<std::mutex> lock(mu_);
  return stats_;
}

}  // namespace nxrpg::jsc_mvz

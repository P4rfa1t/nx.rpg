#include "jsc_mvz/memory_pool.hpp"

#include <algorithm>
#include <cstdint>

namespace nxrpg::jsc_mvz {

namespace {

std::size_t align_up(std::size_t value, std::size_t alignment) noexcept {
  if (alignment <= 1) return value;
  const std::size_t mask = alignment - 1;
  return (value + mask) & ~mask;
}

}  // namespace

IsolatedPixelPool::IsolatedPixelPool(std::size_t capacity_bytes)
    : backing_(capacity_bytes > 0 ? capacity_bytes : 4096) {
  stats_.capacity_bytes = backing_.size();
  blocks_.push_back(Block{0, backing_.size(), true});
}

IsolatedPixelPool::~IsolatedPixelPool() = default;

void* IsolatedPixelPool::allocate(std::size_t size, std::size_t alignment) {
  if (size == 0) return nullptr;
  if (alignment == 0 || (alignment & (alignment - 1)) != 0) {
    alignment = 64;
  }

  std::lock_guard<std::mutex> lock(mu_);
  const std::uintptr_t base_addr = reinterpret_cast<std::uintptr_t>(backing_.data());

  for (std::size_t i = 0; i < blocks_.size(); ++i) {
    if (!blocks_[i].free) continue;
    const std::size_t block_offset = blocks_[i].offset;
    const std::size_t block_size = blocks_[i].size;
    const std::uintptr_t raw_addr = base_addr + block_offset;
    const std::uintptr_t aligned_addr = align_up(raw_addr, alignment);
    const std::size_t pad = static_cast<std::size_t>(aligned_addr - raw_addr);
    if (pad > block_size || size > block_size - pad) continue;

    const std::size_t alloc_offset = block_offset + pad;
    const std::size_t tail_size = block_size - pad - size;

    std::vector<Block> replacement;
    if (pad > 0) {
      replacement.push_back(Block{block_offset, pad, true});
    }
    replacement.push_back(Block{alloc_offset, size, false});
    if (tail_size > 0) {
      replacement.push_back(Block{alloc_offset + size, tail_size, true});
    }

    blocks_.erase(blocks_.begin() + static_cast<std::ptrdiff_t>(i));
    blocks_.insert(blocks_.begin() + static_cast<std::ptrdiff_t>(i),
                   replacement.begin(), replacement.end());

    stats_.used_bytes += size;
    if (stats_.used_bytes > stats_.peak_used_bytes) {
      stats_.peak_used_bytes = stats_.used_bytes;
    }
    ++stats_.live_allocations;
    ++stats_.total_allocations;
    return backing_.data() + alloc_offset;
  }

  ++stats_.failed_allocations;
  return nullptr;
}

void IsolatedPixelPool::deallocate(void* ptr) noexcept {
  if (!ptr) return;
  std::lock_guard<std::mutex> lock(mu_);
  const auto* byte_ptr = static_cast<const std::uint8_t*>(ptr);
  const auto* base = backing_.data();
  if (byte_ptr < base || byte_ptr >= base + backing_.size()) return;
  const std::size_t target_offset = static_cast<std::size_t>(byte_ptr - base);

  for (auto& block : blocks_) {
    if (!block.free && block.offset == target_offset) {
      block.free = true;
      stats_.used_bytes -= block.size;
      --stats_.live_allocations;
      coalesce_locked();
      return;
    }
  }
}

bool IsolatedPixelPool::owns(const void* ptr) const noexcept {
  if (!ptr) return false;
  const auto* byte_ptr = static_cast<const std::uint8_t*>(ptr);
  const auto* base = backing_.data();
  return byte_ptr >= base && byte_ptr < base + backing_.size();
}

PoolStats IsolatedPixelPool::stats() const noexcept {
  std::lock_guard<std::mutex> lock(mu_);
  return stats_;
}

void IsolatedPixelPool::coalesce_locked() {
  std::size_t i = 0;
  while (i + 1 < blocks_.size()) {
    if (blocks_[i].free && blocks_[i + 1].free) {
      blocks_[i].size += blocks_[i + 1].size;
      blocks_.erase(blocks_.begin() + static_cast<std::ptrdiff_t>(i + 1));
    } else {
      ++i;
    }
  }
}

}  // namespace nxrpg::jsc_mvz

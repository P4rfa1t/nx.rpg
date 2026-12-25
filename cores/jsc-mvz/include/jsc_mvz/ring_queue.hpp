#pragma once

#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <mutex>
#include <optional>
#include <thread>
#include <vector>

namespace nxrpg::jsc_mvz {

/// Fixed-capacity bounded ring buffer for Core 0 <-> Core 1/2 job and completion passing.
template <typename T>
class BoundedRingQueue {
 public:
  explicit BoundedRingQueue(std::size_t capacity)
      : slots_(capacity > 0 ? capacity : 1) {}

  bool try_push(T item) {
    std::lock_guard<std::mutex> lock(mu_);
    if (count_ >= slots_.size()) return false;
    slots_[tail_] = std::move(item);
    tail_ = (tail_ + 1) % slots_.size();
    ++count_;
    return true;
  }

  std::optional<T> try_pop() {
    std::lock_guard<std::mutex> lock(mu_);
    if (count_ == 0) return std::nullopt;
    T item = std::move(*slots_[head_]);
    slots_[head_].reset();
    head_ = (head_ + 1) % slots_.size();
    --count_;
    return item;
  }

  [[nodiscard]] std::size_t size() const {
    std::lock_guard<std::mutex> lock(mu_);
    return count_;
  }

  [[nodiscard]] std::size_t capacity() const noexcept { return slots_.size(); }

 private:
  mutable std::mutex mu_;
  std::vector<std::optional<T>> slots_;
  std::size_t head_ = 0;
  std::size_t tail_ = 0;
  std::size_t count_ = 0;
};

struct WorkerPoolConfig {
  std::uint32_t worker_count = 2;       // Core 1 & Core 2 on Switch
  std::size_t job_queue_capacity = 256;
  std::size_t completion_queue_capacity = 256;
};

/// Replaces libuv: Core 0 submits IO/decode jobs, workers execute off-thread and push
/// completions back to a bounded ring queue pumped by Core 0.
/// Shutdown stops accepting new submissions and drains in-flight jobs before exit.
class WorkerPool {
 public:
  explicit WorkerPool(WorkerPoolConfig config = {});
  ~WorkerPool();

  WorkerPool(const WorkerPool&) = delete;
  WorkerPool& operator=(const WorkerPool&) = delete;

  bool start();

  /// Submits a background job and a main-thread completion callback.
  /// Returns false if stopping/stopped or if the job ring queue is full.
  bool submit(std::function<void()> background_work, std::function<void()> on_complete = {});

  /// Runs up to `max_callbacks` pending completions on the main thread (Core 0).
  std::size_t pump_completions(std::size_t max_callbacks = 64);

  /// Rejects new submissions, waits for all queued/in-flight jobs to finish, and pumps remaining completions.
  void stop_and_drain();

  [[nodiscard]] bool accepting() const noexcept { return accepting_.load(std::memory_order_acquire); }
  [[nodiscard]] std::uint64_t completed_jobs() const noexcept {
    return completed_jobs_.load(std::memory_order_acquire);
  }

 private:
  struct Job {
    std::function<void()> work;
    std::function<void()> on_complete;
  };

  void worker_loop();

  WorkerPoolConfig config_;
  std::mutex queue_mu_;
  std::condition_variable queue_cv_;
  std::vector<std::optional<Job>> job_ring_;
  std::size_t job_head_ = 0;
  std::size_t job_tail_ = 0;
  std::size_t job_count_ = 0;

  BoundedRingQueue<std::function<void()>> completions_;
  std::vector<std::thread> workers_;
  std::atomic<bool> started_{false};
  std::atomic<bool> accepting_{false};
  bool stop_workers_ = false;
  std::atomic<std::uint64_t> completed_jobs_{0};
};

}  // namespace nxrpg::jsc_mvz

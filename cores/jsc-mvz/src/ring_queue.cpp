#include "jsc_mvz/ring_queue.hpp"

#include <utility>

#include "jsc_mvz/memory_pool.hpp"

namespace nxrpg::jsc_mvz {

WorkerPool::WorkerPool(WorkerPoolConfig config)
    : config_(config),
      job_ring_(config.job_queue_capacity > 0 ? config.job_queue_capacity : 1),
      completions_(config.completion_queue_capacity > 0 ? config.completion_queue_capacity : 1) {
  if (config_.worker_count == 0) {
    config_.worker_count = 1;
  }
}

WorkerPool::~WorkerPool() {
  stop_and_drain();
}

bool WorkerPool::start() {
  bool expected = false;
  if (!started_.compare_exchange_strong(expected, true, std::memory_order_acq_rel)) {
    return false;
  }

  {
    std::lock_guard<std::mutex> lock(queue_mu_);
    stop_workers_ = false;
  }
  accepting_.store(true, std::memory_order_release);

  workers_.reserve(config_.worker_count);
  for (std::uint32_t i = 0; i < config_.worker_count; ++i) {
    workers_.emplace_back([this] { worker_loop(); });
  }
  return true;
}

bool WorkerPool::submit(std::function<void()> background_work, std::function<void()> on_complete) {
  if (!background_work || !accepting_.load(std::memory_order_acquire)) {
    return false;
  }

  {
    std::lock_guard<std::mutex> lock(queue_mu_);
    if (!accepting_.load(std::memory_order_acquire) || job_count_ >= job_ring_.size()) {
      return false;
    }
    job_ring_[job_tail_] = Job{std::move(background_work), std::move(on_complete)};
    job_tail_ = (job_tail_ + 1) % job_ring_.size();
    ++job_count_;
  }
  queue_cv_.notify_one();
  return true;
}

std::size_t WorkerPool::pump_completions(std::size_t max_callbacks) {
  std::size_t ran = 0;
  while (ran < max_callbacks) {
    auto cb = completions_.try_pop();
    if (!cb) break;
    if (*cb) (*cb)();
    ++ran;
  }
  return ran;
}

void WorkerPool::stop_and_drain() {
  accepting_.store(false, std::memory_order_release);
  if (!started_.exchange(false, std::memory_order_acq_rel)) {
    return;
  }

  {
    std::lock_guard<std::mutex> lock(queue_mu_);
    stop_workers_ = true;
  }
  queue_cv_.notify_all();

  for (auto& worker : workers_) {
    if (worker.joinable()) {
      worker.join();
    }
  }
  workers_.clear();

  // Pump any remaining completions deterministically on the caller (Core 0) thread.
  while (pump_completions(64) > 0) {
  }
}

void WorkerPool::worker_loop() {
  GeneralHeap::thread_initialize();
  for (;;) {
    std::optional<Job> job;
    {
      std::unique_lock<std::mutex> lock(queue_mu_);
      queue_cv_.wait(lock, [this] { return job_count_ > 0 || stop_workers_; });
      if (job_count_ == 0 && stop_workers_) {
        break;
      }
      job = std::move(job_ring_[job_head_]);
      job_ring_[job_head_].reset();
      job_head_ = (job_head_ + 1) % job_ring_.size();
      --job_count_;
    }

    if (job && job->work) {
      job->work();
      completed_jobs_.fetch_add(1, std::memory_order_relaxed);
      if (job->on_complete) {
        // Bounded completion ring: spin-yield briefly if saturated, never drop on shutdown.
        while (!completions_.try_push(std::move(job->on_complete))) {
          std::this_thread::yield();
        }
      }
    }
  }
  GeneralHeap::thread_finalize();
}

}  // namespace nxrpg::jsc_mvz

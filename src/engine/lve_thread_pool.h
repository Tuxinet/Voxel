#pragma once

#include <condition_variable>
#include <functional>
#include <mutex>
#include <deque>
#include <thread>
#include <vector>

// Simple fixed-size thread pool. Tasks run in FIFO order, except enqueueFront() jumps the queue.
class LveThreadPool {
public:
  explicit LveThreadPool(size_t numThreads = std::thread::hardware_concurrency()) {
    for (size_t i = 0; i < numThreads; ++i) {
      threads_.emplace_back([this] {
        while (true) {
          std::function<void()> task;
          {
            std::unique_lock<std::mutex> lock(queueMutex_);
            cv_.wait(lock, [this] { return stop_ || !tasks_.empty(); });
            if (stop_)
              return;
            task = std::move(tasks_.front());
            tasks_.pop_front();
          }
          task();
        }
      });
    }
  }

  ~LveThreadPool() { shutdown(); }

  LveThreadPool(const LveThreadPool &) = delete;
  LveThreadPool &operator=(const LveThreadPool &) = delete;

  void enqueue(std::function<void()> task) {
    {
      std::unique_lock<std::mutex> lock(queueMutex_);
      if (stop_)
        return;
      tasks_.push_back(std::move(task));
    }
    cv_.notify_one();
  }

  // Runs `task` before everything already queued (e.g. remeshing after a block edit).
  void enqueueFront(std::function<void()> task) {
    {
      std::unique_lock<std::mutex> lock(queueMutex_);
      if (stop_)
        return;
      tasks_.push_front(std::move(task));
    }
    cv_.notify_one();
  }

  // Discards tasks that haven't started and waits for running ones to finish.
  // Idempotent; enqueue() is a no-op afterwards.
  void shutdown() {
    {
      std::unique_lock<std::mutex> lock(queueMutex_);
      stop_ = true;
      tasks_.clear();
    }
    cv_.notify_all();
    for (auto &thread : threads_) {
      if (thread.joinable())
        thread.join();
    }
  }

  size_t pendingTasks() const {
    std::lock_guard<std::mutex> lock(queueMutex_);
    return tasks_.size();
  }

  size_t threadCount() const { return threads_.size(); }

private:
  std::vector<std::thread> threads_;
  std::deque<std::function<void()>> tasks_;
  mutable std::mutex queueMutex_;
  std::condition_variable cv_;
  bool stop_ = false;
};

#pragma once

#include "lve_swap_chain.hpp"

// std
#include <condition_variable>
#include <cstdint>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

namespace lve {

// Keeps GPU resources alive until no in-flight frame can still use them, then destroys them on
// a background thread.
//
// A resource retired while frame f is current may already be recorded into frame f's
// command buffer. Frame f is known complete once beginFrame() for frame
// f + MAX_FRAMES_IN_FLIGHT has waited on its fence, so that's when it's released.
//
// Destruction (vkDestroyBuffer + vkFreeMemory, up to ~1 ms each for big chunk meshes) runs on the
// reaper thread: Vulkan only requires external sync per object, and doing it on the main thread
// stalled frames by up to 100 ms while flying (chunk unloading).
//
// retire() is thread-safe (meshing workers call it); nextFrame()/flush() are main-thread only.
class LveDeletionQueue {
public:
  LveDeletionQueue() : reaper([this] { reaperLoop(); }) {}
  ~LveDeletionQueue() {
    flush();
    {
      std::lock_guard<std::mutex> lock(reaperMutex);
      stopping = true;
    }
    reaperWake.notify_all();
    reaper.join();
  }
  LveDeletionQueue(const LveDeletionQueue &) = delete;
  LveDeletionQueue &operator=(const LveDeletionQueue &) = delete;

  void retire(std::shared_ptr<void> resource) {
    if (!resource)
      return;
    std::lock_guard<std::mutex> lock(mutex);
    pending.push_back({frame, std::move(resource)});
    retiredTotal++;
  }

  // Call once per frame, right after LveRenderer::beginFrame() succeeded (its fence wait is
  // what makes older frames safe to release).
  void nextFrame() {
    std::vector<std::shared_ptr<void>> released;
    {
      std::lock_guard<std::mutex> lock(mutex);
      frame++;
      auto keep = pending.begin();
      for (auto &entry : pending) {
        if (entry.frame + LveSwapChain::MAX_FRAMES_IN_FLIGHT <= frame)
          released.push_back(std::move(entry.resource));
        else
          *keep++ = std::move(entry);
      }
      pending.erase(keep, pending.end());
    }
    handToReaper(std::move(released));
  }

  // Releases everything and waits until it has been destroyed. Only after vkDeviceWaitIdle.
  void flush() {
    std::vector<std::shared_ptr<void>> all;
    {
      std::lock_guard<std::mutex> lock(mutex);
      for (auto &entry : pending)
        all.push_back(std::move(entry.resource));
      pending.clear();
    }
    handToReaper(std::move(all));
    std::unique_lock<std::mutex> lock(reaperMutex);
    reaperIdle.wait(lock, [this] { return toDestroy.empty() && !destroying; });
  }

  size_t pendingCount() {
    std::lock_guard<std::mutex> lock(mutex);
    return pending.size();
  }

  uint64_t retiredCount() {
    std::lock_guard<std::mutex> lock(mutex);
    return retiredTotal;
  }

private:
  struct Entry {
    uint64_t frame;
    std::shared_ptr<void> resource;
  };

  void handToReaper(std::vector<std::shared_ptr<void>> resources) {
    if (resources.empty())
      return;
    {
      std::lock_guard<std::mutex> lock(reaperMutex);
      for (auto &r : resources)
        toDestroy.push_back(std::move(r));
    }
    reaperWake.notify_one();
  }

  void reaperLoop() {
    std::unique_lock<std::mutex> lock(reaperMutex);
    while (true) {
      reaperWake.wait(lock, [this] { return stopping || !toDestroy.empty(); });
      if (toDestroy.empty() && stopping)
        return;
      std::vector<std::shared_ptr<void>> batch;
      batch.swap(toDestroy);
      destroying = true;
      lock.unlock();
      batch.clear(); // the actual Vulkan destruction, outside the lock
      lock.lock();
      destroying = false;
      if (toDestroy.empty())
        reaperIdle.notify_all();
    }
  }

  std::mutex mutex;
  uint64_t frame = 0;
  uint64_t retiredTotal = 0;
  std::vector<Entry> pending;

  std::mutex reaperMutex;
  std::condition_variable reaperWake;
  std::condition_variable reaperIdle;
  std::vector<std::shared_ptr<void>> toDestroy;
  bool destroying = false;
  bool stopping = false;
  std::thread reaper; // declared last: starts once the members above exist
};

} // namespace lve

#pragma once

#include "lve_swap_chain.hpp"

// std
#include <cstdint>
#include <memory>
#include <mutex>
#include <vector>

namespace lve {

// Keeps GPU resources alive until no in-flight frame can still use them.
//
// A resource retired while frame f is current may already be recorded into frame f's
// command buffer. Frame f is known complete once beginFrame() for frame
// f + MAX_FRAMES_IN_FLIGHT has waited on its fence, so that's when it gets released.
//
// retire() is thread-safe (meshing workers call it); nextFrame()/flush() are main-thread only.
class LveDeletionQueue {
public:
  LveDeletionQueue() = default;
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
    // `released` is destroyed here, outside the lock.
  }

  // Releases everything. Only after vkDeviceWaitIdle.
  void flush() {
    std::lock_guard<std::mutex> lock(mutex);
    pending.clear();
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

  std::mutex mutex;
  uint64_t frame = 0;
  uint64_t retiredTotal = 0;
  std::vector<Entry> pending;
};

} // namespace lve

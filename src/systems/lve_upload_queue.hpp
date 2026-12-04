#pragma once

#include "lve_buffer.hpp"
#include "lve_deletion_queue.hpp"

// std
#include <functional>
#include <memory>
#include <mutex>
#include <vector>

namespace lve {

// A set of buffer uploads that become usable together. Built on any thread: create the
// device-local buffers and filled staging buffers there (no queue access needed), add the
// copies, and set onReady to publish the results.
struct UploadBatch {
  struct Copy {
    std::shared_ptr<LveBuffer> staging;
    VkBuffer destination;
    VkDeviceSize size;
  };

  std::vector<Copy> copies;
  // Runs on the main thread right after the copies were recorded into the current frame's
  // command buffer, so anything published here can be drawn in this same frame. Whatever
  // the callback drops must go through the deletion queue: the copy is still pending.
  std::function<void()> onReady;
};

// Moves GPU uploads off the worker threads and into the frame's own command buffer, so
// workers never touch the queue or command pool and nothing waits for the GPU to go idle.
//
// submit() is thread-safe. record()/clear() are main-thread only.
class LveUploadQueue {
public:
  explicit LveUploadQueue(LveDeletionQueue &deletionQueue) : deletionQueue{deletionQueue} {}
  LveUploadQueue(const LveUploadQueue &) = delete;
  LveUploadQueue &operator=(const LveUploadQueue &) = delete;

  void submit(UploadBatch batch) {
    std::lock_guard<std::mutex> lock(mutex);
    pending.push_back(std::move(batch));
  }

  // Call after beginFrame() and before the render pass begins.
  void record(VkCommandBuffer commandBuffer) {
    std::vector<UploadBatch> batches;
    {
      std::lock_guard<std::mutex> lock(mutex);
      batches.swap(pending);
    }
    if (batches.empty())
      return;

    bool anyCopies = false;
    for (auto &batch : batches) {
      for (auto &copy : batch.copies) {
        VkBufferCopy region{0, 0, copy.size};
        vkCmdCopyBuffer(commandBuffer, copy.staging->getBuffer(), copy.destination, 1, &region);
        anyCopies = true;
      }
    }

    if (anyCopies) {
      // Copies must land before this frame's vertex/index fetches read them.
      VkMemoryBarrier barrier{};
      barrier.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
      barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
      barrier.dstAccessMask = VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT | VK_ACCESS_INDEX_READ_BIT;
      vkCmdPipelineBarrier(commandBuffer, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_VERTEX_INPUT_BIT, 0, 1,
                           &barrier, 0, nullptr, 0, nullptr);
    }

    for (auto &batch : batches) {
      // Staging buffers are read by this frame's copies: release once it's done.
      for (auto &copy : batch.copies)
        deletionQueue.retire(std::move(copy.staging));
      if (batch.onReady)
        batch.onReady();
    }
  }

  // Drops unrecorded uploads. Only after vkDeviceWaitIdle (or before any frame).
  void clear() {
    std::lock_guard<std::mutex> lock(mutex);
    pending.clear();
  }

  size_t pendingCount() {
    std::lock_guard<std::mutex> lock(mutex);
    return pending.size();
  }

private:
  LveDeletionQueue &deletionQueue;
  std::mutex mutex;
  std::vector<UploadBatch> pending;
};

} // namespace lve

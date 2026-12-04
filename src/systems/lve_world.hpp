#pragma once

#include "lve_block.hpp"
#include "lve_chunk.hpp"
#include "lve_deletion_queue.hpp"
#include "lve_device.hpp"

// std
#include <map>

namespace lve {
class LveWorld {

public:
  LveWorld(LveDevice &device, LveDeletionQueue &deletionQueue, LveUploadQueue &uploadQueue)
      : lveDevice{device}, deletionQueue{deletionQueue}, uploadQueue{uploadQueue} {};

  // Main thread only (may create chunks). x/z world, y chunk-local (0 = top of world).
  BlockState getBlock(int32_t x, int32_t y, int32_t z);
  BlockState blockAtPosition(glm::vec3 position);
  std::vector<std::shared_ptr<LveChunk>> getChunksAroundPosition(int32_t x, int32_t z, int32_t radius);

  // Drops chunks farther than `radius` chunks (Chebyshev) from chunk (x, z). Their GPU
  // resources go through the deletion queue; jobs still holding them finish as no-ops.
  // Returns the number unloaded.
  size_t unloadOutside(int32_t x, int32_t z, int32_t radius);
  size_t loadedChunkCount() const { return m_world.size(); }

private:
  void initializeChunk(int32_t x, int32_t z);

  std::map<std::pair<int, int>, std::shared_ptr<LveChunk>> m_world{};

  LveDevice &lveDevice;
  LveDeletionQueue &deletionQueue;
  LveUploadQueue &uploadQueue;
};
} // namespace lve
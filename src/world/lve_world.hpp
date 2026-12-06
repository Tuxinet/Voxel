#pragma once

#include "lve_block.hpp"
#include "lve_chunk.hpp"
#include "engine/lve_deletion_queue.hpp"
#include "engine/lve_device.hpp"

// std
#include <unordered_map>
#include <utility>

namespace lve {
class LveWorld {

public:
  LveWorld(LveDevice &device, LveDeletionQueue &deletionQueue, LveUploadQueue &uploadQueue)
      : lveDevice{device}, deletionQueue{deletionQueue}, uploadQueue{uploadQueue} {};

  // Main thread only (may create chunks). x/z world, y chunk-local (0 = top of world).
  BlockState getBlock(int32_t x, int32_t y, int32_t z);
  BlockState blockAtPosition(glm::vec3 position);
  // Cached circular chunk list around (x, z) within `radius` chunks, sorted closest-first
  // (chunk (x, z) is always at index 0). Rebuilt only when centre, radius, or world seed changes.
  // The result is a reference to ONE shared cache that the frame keeps using (FrameInfo::chunks):
  // calling this with another centre/radius mid-frame replaces the frame's chunk list. For small
  // lookups use findChunk.
  const std::vector<std::shared_ptr<LveChunk>> &getChunksAroundPosition(int32_t x, int32_t z, int32_t radius);
  // The loaded chunk (cx, cz), or nullptr. Doesn't create chunks or touch the cached list.
  std::shared_ptr<LveChunk> findChunk(int32_t cx, int32_t cz) const {
    auto it = m_world.find(std::make_pair(cx, cz));
    return it == m_world.end() ? nullptr : it->second;
  }

  // Drops chunks farther than `radius` chunks (Chebyshev) from chunk (x, z). Their GPU
  // resources go through the deletion queue; jobs still holding them finish as no-ops.
  // Returns the number unloaded.
  size_t unloadOutside(int32_t x, int32_t z, int32_t radius);
  size_t loadedChunkCount() const { return m_world.size(); }

  // Player edits. Breaking replaces the block with air, or with water if water is next to it
  // (above or beside), so the sea doesn't get air pockets; a plant on top breaks too. Returns
  // false if the block can't be broken (air, fluids, lava, the bottom layer). Affected chunks
  // remesh urgently.
  bool breakBlock(glm::ivec3 pos);
  void setBlock(glm::ivec3 pos, BlockState state);
  const LveWorldEdits &getEdits() const { return edits; }

  // Throws away all chunks and edits and starts over with a new seed / dimension.
  void reset(int seed, Dimension dimension = Dimension::Overworld);
  Dimension getDimension() const { return generator->getDimension(); }
  const WorldGenerator &getGenerator() const { return *generator; }
  std::shared_ptr<const WorldGenerator> getGeneratorShared() const { return generator; }
  // A dry land column near the origin to spawn on (spiral search over the climate map).
  glm::ivec2 findSpawnColumn() const;

private:
  struct PairHash {
    size_t operator()(const std::pair<int, int> &p) const noexcept {
      return (static_cast<size_t>(static_cast<uint32_t>(p.first)) * 73856093u) ^
             (static_cast<size_t>(static_cast<uint32_t>(p.second)) * 19349663u);
    }
  };

  void initializeChunk(int32_t x, int32_t z);
  void markAllUnloaded();

  std::unordered_map<std::pair<int, int>, std::shared_ptr<LveChunk>, PairHash> m_world{};
  std::vector<std::shared_ptr<LveChunk>> cachedChunks{};
  int32_t cachedCenterX = 0, cachedCenterZ = 0, cachedRadius = -1;
  uint64_t worldVersion = 1, cachedVersion = 0;

  LveDevice &lveDevice;
  LveDeletionQueue &deletionQueue;
  LveUploadQueue &uploadQueue;
  LveWorldEdits edits;
  std::shared_ptr<const WorldGenerator> generator = std::make_shared<WorldGenerator>(1);
};
} // namespace lve
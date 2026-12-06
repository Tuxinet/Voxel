#pragma once

#include "block_types.hpp"
#include "chunk_data.hpp"
#include "lve_chunk_size.hpp"
#include "lve_world_edits.hpp"
#include "world_generator.hpp"

// libs
#include <glm/glm.hpp>

// std
#include <cstdint>
#include <list>
#include <memory>
#include <unordered_map>
#include <utility>
#include <vector>

namespace lve {

struct BrokenBlock {
  glm::ivec3 pos{0};
  BlockState state = BlockState::AIR;
};

// Vulkan-free authoritative voxel world used by GameServer (both embedded singleplayer/listen
// server and standalone VoxelServer). Holds a bounded LRU cache of generated ChunkData columns
// layered with LveWorldEdits.
class ServerWorld {
public:
  explicit ServerWorld(int seed = 1337, size_t maxCachedChunks = 512, Dimension dimension = Dimension::Overworld);

  // World-space x/z, chunk-local y (0 = top of world, CHUNK_SIZE_Y - 1 = bottom).
  BlockState getBlock(int32_t x, int32_t y, int32_t z);
  BlockState blockAtPosition(glm::vec3 position);

  void setBlock(glm::ivec3 pos, BlockState state);
  // Replaces block with air (or adjacent water) and pops any plant resting on top.
  // Appends every broken block to `brokenOut` if non-null, and every resulting world edit
  // to `editsOut` if non-null (so the server can broadcast exact block updates).
  bool breakBlock(glm::ivec3 pos, std::vector<BrokenBlock> *brokenOut = nullptr,
                  std::vector<std::pair<glm::ivec3, BlockState>> *editsOut = nullptr);

  void reset(int seed, Dimension dimension = Dimension::Overworld);
  int getSeed() const { return generator->getSeed(); }
  Dimension getDimension() const { return generator->getDimension(); }
  const WorldGenerator &getGenerator() const { return *generator; }
  std::shared_ptr<const WorldGenerator> getGeneratorShared() const { return generator; }

  const LveWorldEdits &getEdits() const { return edits; }
  LveWorldEdits &editsMut() { return edits; }

  glm::ivec2 findSpawnColumn() const;
  // First non-air surface Y (in chunk-local y, -Y up) for column (x, z).
  int32_t surfaceY(int32_t x, int32_t z);

  size_t cachedChunkCount() const { return cacheMap.size(); }

  static int32_t chunkCoordX(int32_t x);
  static int32_t chunkCoordZ(int32_t z);

private:
  using ChunkKey = std::pair<int32_t, int32_t>;
  struct KeyHash {
    size_t operator()(const ChunkKey &p) const noexcept {
      return (static_cast<size_t>(static_cast<uint32_t>(p.first)) * 73856093u) ^
             (static_cast<size_t>(static_cast<uint32_t>(p.second)) * 19349663u);
    }
  };

  const ChunkData &getOrGenerateChunk(int32_t cx, int32_t cz);

  size_t maxChunks;
  std::shared_ptr<const WorldGenerator> generator;
  LveWorldEdits edits;

  struct CacheEntry {
    ChunkKey key;
    std::shared_ptr<const ChunkData> data;
  };
  std::list<CacheEntry> lruList;
  std::unordered_map<ChunkKey, std::list<CacheEntry>::iterator, KeyHash> cacheMap;
};

} // namespace lve

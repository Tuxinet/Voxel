#include "lve_world.hpp"
#include "voxel_light.hpp"

// std
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <tuple>

namespace lve {
BlockState LveWorld::getBlock(int32_t x, int32_t y, int32_t z) {
  if (BlockState edited; edits.get({x, y, z}, edited))
    return edited;
  const auto idx = std::make_pair(LveChunk::getChunkPositionX(static_cast<float>(x)),
                                  LveChunk::getChunkPositionZ(static_cast<float>(z)));
  if (m_world.count(idx) == 0) {
    initializeChunk(idx.first, idx.second);
  }
  return m_world[idx]->data()->get(x, y, z);
}

BlockState LveWorld::blockAtPosition(glm::vec3 position) {
  // Block centres sit on integer coordinates (cube spans +-0.5).
  return getBlock(static_cast<int32_t>(std::round(position.x)), static_cast<int32_t>(std::round(position.y)),
                  static_cast<int32_t>(std::round(position.z)));
}

void LveWorld::initializeChunk(int32_t x, int32_t z) {
  auto idx = std::make_pair(x, z);

  auto chunk = LveChunk::createChunk(x, z, lveDevice, deletionQueue, uploadQueue, edits, generator);
  for (int dx = -1; dx <= 1; dx++)
    for (int dz = -1; dz <= 1; dz++) {
      if (auto it = m_world.find({x + dx, z + dz}); it != m_world.end() && (dx || dz)) {
        chunk->setNeighbour(dx, dz, it->second);
        it->second->setNeighbour(-dx, -dz, chunk);
      }
    }
  m_world[idx] = std::move(chunk);
}

// Cached circular chunk list within `radius` chunks of (x, z). Rebuilt only when the camera
// crosses a chunk boundary, render distance changes, or the world resets.
const std::vector<std::shared_ptr<LveChunk>> &LveWorld::getChunksAroundPosition(int32_t x, int32_t z, int32_t radius) {
  if (cachedVersion == worldVersion && cachedRadius == radius && cachedCenterX == x && cachedCenterZ == z)
    return cachedChunks;

  cachedChunks.clear();
  const int outer = radius + 1;
  const float rSq = (static_cast<float>(radius) + 0.5f) * (static_cast<float>(radius) + 0.5f);
  const float outerSq = (static_cast<float>(outer) + 0.5f) * (static_cast<float>(outer) + 0.5f);
  cachedChunks.reserve(static_cast<size_t>(3.2f * rSq) + 16);

  int genCounter = 0;
  // One extra ring is created (not returned): mesh jobs read their neighbours' blocks for light.
  for (int32_t chunk_x = x - outer; chunk_x <= x + outer; chunk_x++) {
    const float dx = static_cast<float>(chunk_x - x);
    for (int32_t chunk_z = z - outer; chunk_z <= z + outer; chunk_z++) {
      const float dz = static_cast<float>(chunk_z - z);
      const float d2 = dx * dx + dz * dz;
      if (d2 > outerSq)
        continue;
      const auto idx = std::make_pair(chunk_x, chunk_z);
      auto it = m_world.find(idx);
      if (it == m_world.end()) {
        initializeChunk(chunk_x, chunk_z);
        it = m_world.find(idx);
        genCounter++;
      }
      if (d2 <= rSq)
        cachedChunks.push_back(it->second);
    }
  }

  // Closest-first order so chunk (x, z) is always cachedChunks[0] and nearby chunks load/mesh first.
  std::sort(cachedChunks.begin(), cachedChunks.end(), [x, z](const auto &a, const auto &b) {
    const int64_t adx = static_cast<int64_t>(a->m_pos_x) - x;
    const int64_t adz = static_cast<int64_t>(a->m_pos_z) - z;
    const int64_t bdx = static_cast<int64_t>(b->m_pos_x) - x;
    const int64_t bdz = static_cast<int64_t>(b->m_pos_z) - z;
    const int64_t ad2 = adx * adx + adz * adz;
    const int64_t bd2 = bdx * bdx + bdz * bdz;
    if (ad2 != bd2)
      return ad2 < bd2;
    return std::tie(a->m_pos_x, a->m_pos_z) < std::tie(b->m_pos_x, b->m_pos_z);
  });

  cachedCenterX = x;
  cachedCenterZ = z;
  cachedRadius = radius;
  cachedVersion = worldVersion;

  if (genCounter)
    std::cout << "Generated " << genCounter << " chunks" << std::endl;

  return cachedChunks;
}
size_t LveWorld::unloadOutside(int32_t x, int32_t z, int32_t radius) {
  size_t unloaded = 0;
  const float rSq = (static_cast<float>(radius) + 0.5f) * (static_cast<float>(radius) + 0.5f);
  for (auto it = m_world.begin(); it != m_world.end();) {
    const float dx = static_cast<float>(it->first.first - x);
    const float dz = static_cast<float>(it->first.second - z);
    if (dx * dx + dz * dz > rSq) {
      it->second->unloaded = true;
      it = m_world.erase(it);
      unloaded++;
    } else {
      ++it;
    }
  }
  return unloaded;
}
void LveWorld::setBlock(glm::ivec3 pos, BlockState state) {
  edits.set(pos, state);

  // Remesh every loaded chunk that can see this block: anything within light range (the edit
  // changes light up to LightVolume::RADIUS blocks away), which also covers faces across the
  // border and water depth averaging. Sampling the corners of that square finds every chunk
  // it touches, since it is narrower than a chunk.
  constexpr int LIGHT_REACH = LightVolume::RADIUS + 1;
  for (int dx = -LIGHT_REACH; dx <= LIGHT_REACH; dx += LIGHT_REACH) {
    for (int dz = -LIGHT_REACH; dz <= LIGHT_REACH; dz += LIGHT_REACH) {
      const auto idx = std::make_pair(LveChunk::getChunkPositionX(static_cast<float>(pos.x + dx)),
                                      LveChunk::getChunkPositionZ(static_cast<float>(pos.z + dz)));
      if (auto it = m_world.find(idx); it != m_world.end()) {
        it->second->urgentMesh = true;
        it->second->dirtyMesh = true;
      }
    }
  }
}

bool LveWorld::breakBlock(glm::ivec3 pos) {
  if (pos.y < 0 || pos.y >= CHUNK_SIZE_Y - 1)
    return false; // nothing above the world; the bottom layer is unbreakable
  const BlockState current = getBlock(pos.x, pos.y, pos.z);
  if (!blockProperties(current).breakable)
    return false; // air, fluids, lava

  // -Y is up: (0, -1, 0) is the block above.
  static constexpr glm::ivec3 WATER_SOURCES[] = {{0, -1, 0}, {1, 0, 0}, {-1, 0, 0}, {0, 0, 1}, {0, 0, -1}};
  BlockState replacement = BlockState::AIR;
  for (const glm::ivec3 &offset : WATER_SOURCES) {
    const glm::ivec3 n = pos + offset;
    if (getBlock(n.x, n.y, n.z) == BlockState::WATER) {
      replacement = BlockState::WATER;
      break;
    }
  }
  setBlock(pos, replacement);

  // A plant standing on the broken block goes with it (-Y is up).
  const glm::ivec3 above = pos + glm::ivec3{0, -1, 0};
  if (isPlant(getBlock(above.x, above.y, above.z)))
    setBlock(above, BlockState::AIR);
  return true;
}
void LveWorld::markAllUnloaded() {
  for (auto &[idx, chunk] : m_world)
    chunk->unloaded = true;
}

void LveWorld::reset(int seed, Dimension dimension) {
  markAllUnloaded(); // queued jobs for the old world become no-ops
  m_world.clear();   // destructors retire GPU buffers to the deletion queue
  cachedChunks.clear();
  cachedRadius = -1;
  worldVersion++;
  edits.clear();
  generator = std::make_shared<WorldGenerator>(seed, dimension);
}

glm::ivec2 LveWorld::findSpawnColumn() const {
  if (generator->getDimension() == Dimension::BallefarGarage)
    return {10, 10};
  // Walk outward in rings of 16 blocks; take the first dry, not-too-steep land column that
  // isn't under a floating island.
  for (int radius = 0; radius < 4096; radius += 16) {
    for (int i = 0; i < std::max(1, radius / 2); i++) {
      const float angle = static_cast<float>(i) / std::max(1, radius / 2) * 6.2831853f;
      const int x = static_cast<int>(std::round(std::cos(angle) * radius));
      const int z = static_cast<int>(std::round(std::sin(angle) * radius));
      const ColumnInfo info = generator->describeColumn(x, z);
      const bool land = info.biome != Biome::Ocean && info.biome != Biome::DeepOcean && info.biome != Biome::River &&
                        info.biome != Biome::Beach;
      if (land && info.shape.baseHeight > SEA_LEVEL + 3 && info.shape.baseHeight < 150.f &&
          info.shape.amplitude < 12.f && info.shape.islandMask <= 0.f)
        return {x, z};
    }
  }
  return {0, 0};
}
} // namespace lve
#include "lve_world.hpp"

// std
#include <cmath>
#include <cstdlib>
#include <iostream>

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

  m_world[idx] = LveChunk::createChunk(x, z, lveDevice, deletionQueue, uploadQueue, edits, generator);
}

// gets all chunks in the span {position-radius, position+radius}
std::vector<std::shared_ptr<LveChunk>> LveWorld::getChunksAroundPosition(int32_t x, int32_t z, int32_t radius) {
  std::vector<std::shared_ptr<LveChunk>> chunks{};

  auto genCounter = 0;
  for (auto chunk_x = x - radius; chunk_x <= x + radius; chunk_x++) {
    for (auto chunk_z = z - radius; chunk_z <= z + radius; chunk_z++) {
      auto idx = std::make_pair(chunk_x, chunk_z);
      if (m_world.count(idx) == 0) {
        initializeChunk(chunk_x, chunk_z);
        genCounter++;
      }

      chunks.push_back(m_world[idx]);
    }
  }

  if (genCounter)
    std::cout << "Generated " << genCounter << " chunks" << std::endl;

  return chunks;
}
size_t LveWorld::unloadOutside(int32_t x, int32_t z, int32_t radius) {
  size_t unloaded = 0;
  for (auto it = m_world.begin(); it != m_world.end();) {
    const auto [cx, cz] = it->first;
    if (std::abs(cx - x) > radius || std::abs(cz - z) > radius) {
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

  // Remesh every loaded chunk that can see this block: its own, plus neighbours within one
  // block (faces across the border, and water depth averaging at corners).
  for (int dx = -1; dx <= 1; dx++) {
    for (int dz = -1; dz <= 1; dz++) {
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
} // namespace lve
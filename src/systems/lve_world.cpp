#include "lve_world.hpp"

// std
#include <cmath>
#include <cstdlib>
#include <iostream>

namespace lve {
BlockState LveWorld::getBlock(int32_t x, int32_t y, int32_t z) {
  const auto idx = std::make_pair(LveChunk::getChunkPositionX(static_cast<float>(x)),
                                  LveChunk::getChunkPositionZ(static_cast<float>(z)));
  if (m_world.count(idx) == 0) {
    initializeChunk(idx.first, idx.second);
  }
  return m_world[idx]->sampleBlock(x, y, z);
}

BlockState LveWorld::blockAtPosition(glm::vec3 position) {
  // Block centres sit on integer coordinates (cube spans +-0.5).
  return getBlock(static_cast<int32_t>(std::round(position.x)), static_cast<int32_t>(std::round(position.y)),
                  static_cast<int32_t>(std::round(position.z)));
}

void LveWorld::initializeChunk(int32_t x, int32_t z) {
  auto idx = std::make_pair(x, z);

  m_world[idx] = LveChunk::createChunk(x, z, lveDevice, deletionQueue, uploadQueue);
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
} // namespace lve
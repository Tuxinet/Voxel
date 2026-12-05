#pragma once

#include "block_types.hpp"
#include "lve_chunk_size.hpp"

// libs
#include <glm/glm.hpp>

// std
#include <cstdint>
#include <vector>

namespace lve {

// The generated blocks of one chunk, plus a one-block border of its neighbours so the mesher
// can cull faces at chunk edges without touching other chunks. Immutable once generated
// (shared between threads via shared_ptr<const ChunkData>); edits are layered on top.
//
// Coordinates: world x/z and chunk-local y (0 = top of the world, -Y is up).
struct ChunkData {
  static constexpr int PAD = 1;
  static constexpr int SIZE_X = CHUNK_SIZE_X + 2 * PAD;
  static constexpr int SIZE_Z = CHUNK_SIZE_Z + 2 * PAD;
  static constexpr int SIZE_Y = CHUNK_SIZE_Y;

  int chunkX = 0;
  int chunkZ = 0;
  // y is the fastest-varying index, so a column is contiguous.
  std::vector<BlockState> blocks = std::vector<BlockState>(SIZE_X * SIZE_Z * SIZE_Y, BlockState::AIR);
  // Per column (padded): biome id (world_generator.hpp's Biome) and the foliage/grass colour
  // multiplier for biome-tinted blocks.
  std::vector<uint8_t> biomes = std::vector<uint8_t>(SIZE_X * SIZE_Z, 0);
  std::vector<glm::vec3> tints = std::vector<glm::vec3>(SIZE_X * SIZE_Z, glm::vec3{1.f});

  int originX() const { return chunkX * CHUNK_SIZE_X - PAD; } // world x of padded index 0
  int originZ() const { return chunkZ * CHUNK_SIZE_Z - PAD; }

  bool contains(int x, int z) const {
    const int lx = x - originX(), lz = z - originZ();
    return lx >= 0 && lx < SIZE_X && lz >= 0 && lz < SIZE_Z;
  }

  static size_t index(int lx, int y, int lz) { return (static_cast<size_t>(lx) * SIZE_Z + lz) * SIZE_Y + y; }

  // World x/z inside the padded area. Above the world is air, below it is solid stone.
  BlockState get(int x, int y, int z) const {
    if (y < 0)
      return BlockState::AIR;
    if (y >= SIZE_Y)
      return BlockState::STONE;
    return blocks[index(x - originX(), y, z - originZ())];
  }

  glm::vec3 tintAt(int x, int z) const { return tints[(x - originX()) * SIZE_Z + (z - originZ())]; }
  uint8_t biomeAt(int x, int z) const { return biomes[(x - originX()) * SIZE_Z + (z - originZ())]; }

  void set(int x, int y, int z, BlockState state) {
    if (y >= 0 && y < SIZE_Y && contains(x, z))
      blocks[index(x - originX(), y, z - originZ())] = state;
  }
};

} // namespace lve

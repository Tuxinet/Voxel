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
  // Per column (padded): biome id (world_generator.hpp's Biome) and the foliage/grass colour
  // multiplier for biome-tinted blocks.
  std::vector<uint8_t> biomes = std::vector<uint8_t>(SIZE_X * SIZE_Z, 0);
  std::vector<glm::vec3> tints = std::vector<glm::vec3>(SIZE_X * SIZE_Z, glm::vec3{1.f});

  static constexpr size_t BLOCK_COUNT = static_cast<size_t>(SIZE_X) * SIZE_Z * SIZE_Y;

  // Blocks are palette-compressed: BlockState is 16 bits, but a chunk practically never holds
  // more than 256 different states, so it stores one byte per block plus its palette (same
  // memory as before block ids grew). Chunks with more states keep the full array.
  // Index order: y is the fastest-varying index, so a column is contiguous (see index()).
  void assign(const std::vector<BlockState> &blocks) {
    palette.clear();
    wide.clear();
    indices.assign(BLOCK_COUNT, 0);
    std::vector<int16_t> slot(MAX_BLOCK_STATES, -1);
    for (size_t i = 0; i < BLOCK_COUNT; i++) {
      const size_t s = static_cast<size_t>(blocks[i]);
      if (s >= MAX_BLOCK_STATES || slot[s] < 0) {
        if (s >= MAX_BLOCK_STATES || palette.size() == 256) { // too many kinds: keep the full array
          wide = blocks;
          indices.clear();
          indices.shrink_to_fit();
          palette.clear();
          return;
        }
        slot[s] = static_cast<int16_t>(palette.size());
        palette.push_back(blocks[i]);
      }
      indices[i] = static_cast<uint8_t>(slot[s]);
    }
  }
  BlockState at(size_t i) const { return wide.empty() ? palette[indices[i]] : wide[i]; }
  // All blocks decoded (tests, tools).
  std::vector<BlockState> decoded() const {
    std::vector<BlockState> out(BLOCK_COUNT);
    for (size_t i = 0; i < BLOCK_COUNT; i++)
      out[i] = at(i);
    return out;
  }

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
    return at(index(x - originX(), y, z - originZ()));
  }

  glm::vec3 tintAt(int x, int z) const { return tints[(x - originX()) * SIZE_Z + (z - originZ())]; }
  uint8_t biomeAt(int x, int z) const { return biomes[(x - originX()) * SIZE_Z + (z - originZ())]; }

private:
  std::vector<uint8_t> indices = std::vector<uint8_t>(BLOCK_COUNT, 0);
  std::vector<BlockState> palette{BlockState::AIR};
  std::vector<BlockState> wide;
};

} // namespace lve

#pragma once

#include "block_types.hpp"
#include "lve_chunk_size.hpp"

// std
#include <cstdint>
#include <vector>

namespace lve {

// Minecraft-style voxel light for one chunk: sky light (15 where the sky is visible, spreading
// sideways/down losing 1 per block) and RGB block light from emitters (each channel 0..15),
// computed over the chunk plus RADIUS blocks around it, so everything that can reach the chunk
// (and its 1-block border) is included. Pure and deterministic: neighbouring chunks agree on
// shared cells. Coordinates: world x/z, chunk-local y (0 = top, -Y up).
struct LightVolume {
  static constexpr int RADIUS = 15;
  static constexpr int SIZE = CHUNK_SIZE_X + 2 * RADIUS; // x and z
  static constexpr int HEIGHT = CHUNK_SIZE_Y;

  int originX = 0; // world x/z of index 0
  int originZ = 0;
  std::vector<BlockState> blocks = std::vector<BlockState>(static_cast<size_t>(SIZE) * SIZE * HEIGHT, BlockState::AIR);
  std::vector<uint8_t> sky = std::vector<uint8_t>(static_cast<size_t>(SIZE) * SIZE * HEIGHT, 0);
  // Block light packed per cell as r | g << 4 | b << 8.
  std::vector<uint16_t> block = std::vector<uint16_t>(static_cast<size_t>(SIZE) * SIZE * HEIGHT, 0);

  static size_t index(int lx, int y, int lz) { return (static_cast<size_t>(lx) * SIZE + lz) * HEIGHT + y; }
  bool inside(int x, int y, int z) const {
    const int lx = x - originX, lz = z - originZ;
    return lx >= 0 && lz >= 0 && lx < SIZE && lz < SIZE && y >= 0 && y < HEIGHT;
  }

  // World x/z (inside the volume); above the world is air, below is stone.
  BlockState get(int x, int y, int z) const {
    if (y < 0)
      return BlockState::AIR;
    if (y >= HEIGHT || !inside(x, y, z))
      return BlockState::STONE;
    return blocks[index(x - originX, y, z - originZ)];
  }
  void set(int x, int y, int z, BlockState s) {
    if (inside(x, y, z))
      blocks[index(x - originX, y, z - originZ)] = s;
  }

  // Light at a cell: sky 0..15 and block r, g, b 0..15. Outside the volume: open sky above the
  // world, darkness elsewhere.
  struct Level {
    uint8_t sky, r, g, b;
  };
  Level lightAt(int x, int y, int z) const {
    if (y < 0)
      return {15, 0, 0, 0};
    if (y >= HEIGHT || !inside(x, y, z))
      return {0, 0, 0, 0};
    const size_t i = index(x - originX, y, z - originZ);
    const uint16_t b = block[i];
    return {sky[i], static_cast<uint8_t>(b & 15), static_cast<uint8_t>((b >> 4) & 15), static_cast<uint8_t>(b >> 8)};
  }

  // Propagates sky and block light through `blocks`.
  void compute();
};

} // namespace lve

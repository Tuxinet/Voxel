#include "world_generator.hpp"

// std
#include <chrono>
#include <cstdlib>

namespace lve {

std::atomic<uint64_t> WorldGenerator::generateMicros{0};
std::atomic<uint64_t> WorldGenerator::generateCount{0};

namespace {
constexpr int SEA_LEVEL = 100; // height (measured upward) below which air becomes water

BlockState blockFromHeight(int y, int height) {
  if (y > height)
    return y < SEA_LEVEL ? BlockState::WATER : BlockState::AIR;

  const int depth = height - y; // 0 = surface block
  if (height <= SEA_LEVEL + 1) {
    if (depth < 3)
      return BlockState::SAND; // beaches and seabed
  } else if (depth == 0) {
    return BlockState::GRASS;
  }
  if (depth < 4)
    return BlockState::DIRT;
  return BlockState::STONE;
}

// Dev aid: VOXEL_TEST_STRUCTURES=1 floats test structures near spawn (local y 126..141):
// - x 8..23, z 40..55: 3D checkerboard of separate ice and water cubes (translucent sorting)
// - x 26..33, z 40: a glass wall; x 28..31, z 44..47: a block of leaves (cutout)
// - z 60..62, from x 0: a grass platform (y 140) showing every block type (y 139), 2 apart
bool testStructureBlock(int32_t x, int32_t y, int32_t z, BlockState &out) {
  static const bool enabled = std::getenv("VOXEL_TEST_STRUCTURES") != nullptr;
  if (!enabled || y < 126 || y >= 142)
    return false;
  if (z >= 60 && z <= 62 && x >= -1 && x < 2 * BLOCK_STATE_COUNT) {
    if (y == 140) {
      out = BlockState::GRASS;
      return true;
    }
    if (y == 139 && z == 61 && x >= 0 && x % 2 == 0) {
      out = static_cast<BlockState>(x / 2);
      return true;
    }
    if (y < 140) {
      out = BlockState::AIR;
      return true;
    }
    return false;
  }
  if (x >= 8 && x < 24 && z >= 40 && z < 56) {
    if (x % 2 != 0 || y % 2 != 0 || z % 2 != 0)
      out = BlockState::AIR; // gaps between cubes
    else
      out = ((x + y + z) / 2) % 2 == 0 ? BlockState::ICE : BlockState::WATER;
    return true;
  }
  if (x >= 26 && x < 34 && z == 40 && y >= 130) {
    out = BlockState::GLASS;
    return true;
  }
  if (x >= 28 && x < 32 && z >= 44 && z < 48 && y >= 134) {
    out = BlockState::LEAVES;
    return true;
  }
  return false;
}
} // namespace

WorldGenerator::WorldGenerator(int seed) : seed{seed} {
  terrainNoise.SetNoiseType(FastNoiseLite::NoiseType_OpenSimplex2);
  terrainNoise.SetFractalType(FastNoiseLite::FractalType_FBm);
  terrainNoise.SetFractalOctaves(5);
  terrainNoise.SetFractalLacunarity(2.06f);
  terrainNoise.SetFractalGain(0.320f);
  terrainNoise.SetSeed(seed);
}

int WorldGenerator::heightAt(int x, int z) const {
  const float noise = terrainNoise.GetNoise(static_cast<float>(x) * 0.2f, static_cast<float>(z) * 0.2f);
  return static_cast<int>(100 + noise * 50);
}

std::shared_ptr<ChunkData> WorldGenerator::generate(int chunkX, int chunkZ) const {
  const auto start = std::chrono::steady_clock::now();

  auto data = std::make_shared<ChunkData>();
  data->chunkX = chunkX;
  data->chunkZ = chunkZ;
  for (int lx = 0; lx < ChunkData::SIZE_X; lx++) {
    for (int lz = 0; lz < ChunkData::SIZE_Z; lz++) {
      const int x = data->originX() + lx;
      const int z = data->originZ() + lz;
      const int height = heightAt(x, z);
      BlockState *column = &data->blocks[ChunkData::index(lx, 0, lz)];
      for (int y = 0; y < ChunkData::SIZE_Y; y++) {
        BlockState test;
        column[y] = testStructureBlock(x, y, z, test) ? test : blockFromHeight(CHUNK_SIZE_Y - y, height);
      }
    }
  }

  generateMicros += static_cast<uint64_t>(
      std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - start).count());
  generateCount++;
  return data;
}

double WorldGenerator::averageGenerateMs() {
  const uint64_t count = generateCount.load();
  return count ? static_cast<double>(generateMicros.load()) / count / 1000.0 : 0.0;
}

} // namespace lve

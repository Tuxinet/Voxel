#pragma once

#include "chunk_data.hpp"

// libs
#include "FastNoiseLite/FastNoiseLite.h"

// std
#include <atomic>
#include <cstdint>
#include <memory>

namespace lve {

// Generates chunks from a seed. Shared by all meshing workers: generate() is const and
// thread-safe (FastNoiseLite sampling is const). Vulkan-free, so tools can use it too.
class WorldGenerator {
public:
  explicit WorldGenerator(int seed = 1);

  int getSeed() const { return seed; }

  // The chunk's blocks including its one-block border (see ChunkData).
  std::shared_ptr<ChunkData> generate(int chunkX, int chunkZ) const;

  // Timing stats (all threads): average milliseconds per generate().
  static double averageGenerateMs();

private:
  int heightAt(int x, int z) const;

  int seed;
  FastNoiseLite terrainNoise;

  static std::atomic<uint64_t> generateMicros;
  static std::atomic<uint64_t> generateCount;
};

} // namespace lve

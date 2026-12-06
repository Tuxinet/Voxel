#pragma once

#include "chunk_data.hpp"

// libs
#include "FastNoiseLite/FastNoiseLite.h"
#include <glm/glm.hpp>

// std
#include <atomic>
#include <cstdint>
#include <memory>

namespace lve {

// Heights here are measured upward (0 = bottom of the world, 256 = top), unlike chunk-local
// y (0 = top). height = CHUNK_SIZE_Y - y.
constexpr int SEA_LEVEL = 100; // air below this height becomes water
constexpr int GARAGE_MAIN_FLOOR_HEIGHT = 100;
constexpr int GARAGE_MAIN_FLOOR_Y = CHUNK_SIZE_Y - GARAGE_MAIN_FLOOR_HEIGHT; // 156 (-Y up)

enum class Dimension : uint8_t {
  Overworld = 0,
  BallefarGarage = 1,
  Count
};
const char *dimensionName(Dimension dim);

enum class Biome : uint8_t {
  Ocean,
  DeepOcean,
  Beach,
  Plains,
  Forest,
  BirchForest,
  AutumnForest,
  Desert,
  Badlands,
  SnowyTundra,
  Mountains,
  MushroomFields,
  River,
  BallefarGarage,
  Count
};
const char *biomeName(Biome biome);
glm::vec3 biomeMapColor(Biome biome); // 0..1 sRGB, for maps

// Large-scale noise values at a column, all roughly -1..1.
struct Climate {
  float continentalness; // ocean < -0.2 < coast < 0 < inland
  float erosion;         // low = mountainous, high = flat
  float peaks;           // ridges: 1 on ridge lines
  float hills;           // rolling hills
  float temperature;
  float humidity;
  float weirdness; // drives floating islands and mushroom fields
  float river;     // |noise|: rivers run where this is near 0
};

// Terrain shape derived from climate. Continuous in climate, so biome borders blend.
struct TerrainShape {
  float baseHeight;  // where density crosses 0 without 3D noise
  float amplitude;   // strength of 3D noise in blocks (overhangs, arches, pillars)
  float riverness;   // 1 in a river channel, 0 away from rivers
  float islandMask;  // > 0 where floating islands may exist
  float islandTop;   // floating island top/bottom heights (valid if islandMask > 0)
  float islandBottom;
};

struct ColumnInfo {
  Climate climate;
  TerrainShape shape;
  Biome biome;
};

// Generates chunks from a seed. Shared by all meshing workers: everything is const and
// thread-safe (FastNoiseLite sampling is const). Vulkan-free, so tools can use it too.
class WorldGenerator {
public:
  explicit WorldGenerator(int seed = 1, Dimension dimension = Dimension::Overworld);

  int getSeed() const { return seed; }
  Dimension getDimension() const { return dimension; }

  // The chunk's blocks including its one-block border (see ChunkData).
  std::shared_ptr<ChunkData> generate(int chunkX, int chunkZ) const;

  // Cheap 2D description of a column (no 3D noise): for maps, spawn search, the overlay.
  ColumnInfo describeColumn(int x, int z) const;

  // Timing stats (all threads): average milliseconds per generate().
  static double averageGenerateMs();

private:
  std::shared_ptr<ChunkData> generateGarage(int chunkX, int chunkZ) const;
  Climate climateAt(int x, int z) const;
  TerrainShape shapeAt(const Climate &climate, int x, int z) const;
  Biome biomeAt(const Climate &climate, const TerrainShape &shape) const;
  glm::vec3 foliageTint(const Climate &climate, Biome biome) const;
  float density(const TerrainShape &shape, int x, int height, int z) const;

  int seed;
  Dimension dimension = Dimension::Overworld;
  FastNoiseLite warpNoise, continentNoise, erosionNoise, peaksNoise, hillsNoise, temperatureNoise, humidityNoise,
      weirdnessNoise, riverNoise, terrain3D, islandNoise, islandHeightNoise, surfaceNoise, cheeseNoise,
      spaghettiNoiseA, spaghettiNoiseB, caveEntranceNoise, bigCaveNoise, ravineNoise, ravineMaskNoise,
      ravineDepthNoise, riverWidthNoise;

  static std::atomic<uint64_t> generateMicros;
  static std::atomic<uint64_t> generateCount;
};

} // namespace lve

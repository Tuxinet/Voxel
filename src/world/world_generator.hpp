#pragma once

#include "chunk_data.hpp"
#include "settlement.hpp"
#include "troll_cave.hpp"

// libs
#include "FastNoiseLite/FastNoiseLite.h"
#include <glm/glm.hpp>

// std
#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <unordered_map>
#include <vector>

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
  Taiga,
  Swamp,
  Jungle,
  Savanna,
  IceSpikes,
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
  float weirdness;  // mushroom fields, ice spikes, desert vs badlands
  float river;      // |noise|: rivers run where this is near 0
  float mountains;  // mountain range mask: ranges where > ~0.4
  float vegetation; // local plant density: clearings (< 0) vs thickets/groves (> 0)
};

// Terrain shape derived from climate. Continuous in climate, so biome borders blend.
struct TerrainShape {
  float baseHeight;  // where density crosses 0 without 3D noise
  float amplitude;   // strength of 3D noise in blocks (overhangs, arches, pillars)
  float riverness;   // 1 in a river channel, 0 away from rivers
  float islandMask;  // > 0 where floating islands may exist
  float islandTop;   // floating island top/bottom heights (valid if islandMask > 0)
  float islandBottom;
  float valley;      // 1 in a river valley, 0 away from rivers
  float lakeEdge;    // distance (blocks) beyond the nearest lake's shore; < 0 inside, large if none
  int lakeLevel;     // water surface height of that lake (valid if lakeEdge < LAKE_WATER_EDGE), else -1
  uint8_t settled;   // 1 village / 2 city plots & streets (+ margin): no trees, plants, ravines, shallow caves
};

// Lakes: columns with lakeEdge below this get water up to lakeLevel.
constexpr float LAKE_WATER_EDGE = 2.f;

struct ColumnInfo {
  Climate climate;
  TerrainShape shape;
  Biome biome;
};

// Simplified world for far-away terrain (render/distant_terrain.*): the top of one column...
struct DistantColumn {
  int height = 0;     // topmost ground block, before caves, plants and structures
  int water = -1;     // water surface block, -1 if the ground is dry
  bool frozen = false;
  BlockState surface = BlockState::STONE; // on gentle ground
  BlockState cliff = BlockState::STONE;   // where it's steep
  glm::vec3 tint{1.f};                    // foliage colour multiplier
  Biome biome = Biome::Plains;
  float vegetation = 0.f;
  bool settled = false;
};
// ...and trees and buildings as boxes: world block edges in x/z, block heights h0..h1 inclusive.
struct DistantBox {
  float x0, z0, x1, z1;
  int h0, h1;
  BlockState block;
  glm::vec3 tint{1.f};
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
  // The same without settlements' terrain grading (what settlements are planned on).
  ColumnInfo describeNaturalColumn(int x, int z) const;

  const SettlementIndex &settlements() const { return *settlementIndex; }

  // Trollgeir's caves (troll_cave.hpp): the cave of region (rx, rz) if there is one (cached), and
  // every cave reaching into the world box [x0, x1] x [z0, z1].
  std::optional<TrollCave> trollCaveInRegion(int regionX, int regionZ) const;
  void trollCavesNear(int x0, int z0, int x1, int z1, std::vector<TrollCave> &out) const;
  // Height (upward) of the topmost terrain block of a column before caves and structures,
  // computed exactly like generate() does (density lattice + interpolation).
  int solidTopAt(int x, int z) const;

  // Distant terrain. x and z must be multiples of DISTANT_GRID (the density lattice), where the height is
  // exactly generate()'s without interpolating.
  static constexpr int DISTANT_GRID = 4;
  DistantColumn distantColumn(int x, int z) const;
  // The tree of feature cell (cellX, cellZ), if generate() would grow one there, as up to two boxes; the
  // ground at its position comes from `columnAt(x, z)`. Landmark structures and boulders are left out.
  static constexpr int DISTANT_TREE_CELL = 5;
  template <typename ColumnAt>
  void distantTree(int cellX, int cellZ, ColumnAt &&columnAt, std::vector<DistantBox> &out) const {
    const glm::ivec2 at = featurePosition(cellX, cellZ);
    distantTreeAt(at.x, at.y, columnAt(at.x, at.y), out);
  }
  // Buildings centred in [x0, x1) x [z0, z1).
  void distantBuildings(int x0, int z0, int x1, int z1, std::vector<DistantBox> &out) const;

  // Timing stats (all threads): average milliseconds per generate().
  static double averageGenerateMs();

private:
  glm::ivec2 featurePosition(int cellX, int cellZ) const;
  void distantTreeAt(int x, int z, const DistantColumn &column, std::vector<DistantBox> &out) const;
  std::shared_ptr<ChunkData> generateGarage(int chunkX, int chunkZ) const;
  Climate climateAt(int x, int z) const;
  // Terrain shape including settlement grading (naturalShapeAt + SettlementIndex::gradeAt).
  TerrainShape shapeAt(const Climate &climate, int x, int z) const;
  // Natural terrain: baseShapeAt + lakes.
  TerrainShape naturalShapeAt(const Climate &climate, int x, int z) const;
  Biome biomeAt(const Climate &climate, const TerrainShape &shape) const;
  // Terrain without lakes (lakes sample it around their centre to pick a level).
  TerrainShape baseShapeAt(const Climate &climate, int x, int z) const;
  struct Lake {
    bool exists = false;
    float cx = 0.f, cz = 0.f, radius = 0.f;
    int level = -1;
  };
  Lake lakeInCell(int cellX, int cellZ) const;
  glm::vec3 foliageTint(const Climate &climate, Biome biome) const;
  float density(const TerrainShape &shape, int x, int height, int z) const;

  int seed;
  Dimension dimension = Dimension::Overworld;
  FastNoiseLite warpNoise, continentNoise, erosionNoise, peaksNoise, hillsNoise, temperatureNoise, humidityNoise,
      weirdnessNoise, riverNoise, terrain3D, islandNoise, islandHeightNoise, surfaceNoise, cheeseNoise,
      spaghettiNoiseA, spaghettiNoiseB, caveEntranceNoise, bigCaveNoise, ravineNoise, ravineMaskNoise,
      ravineDepthNoise, riverWidthNoise, climateWarpNoise, mountainNoise, vegetationNoise, duneNoise, mesaNoise,
      plateauNoise, swampNoise, detailNoise, lakeEdgeNoise;

  std::unique_ptr<SettlementIndex> settlementIndex;

  std::optional<TrollCave> planTrollCave(int regionX, int regionZ) const;
  mutable std::mutex trollCaveMutex;
  mutable std::unordered_map<uint64_t, std::optional<TrollCave>> trollCaveCache;

  static std::atomic<uint64_t> generateMicros;
  static std::atomic<uint64_t> generateCount;
};

} // namespace lve

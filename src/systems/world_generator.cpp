#include "world_generator.hpp"

// std
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <initializer_list>
#include <vector>

namespace lve {

std::atomic<uint64_t> WorldGenerator::generateMicros{0};
std::atomic<uint64_t> WorldGenerator::generateCount{0};

namespace {
// Work volume margin around the chunk: features (trees etc.) rooted this far outside a chunk can
// still reach into it, so every chunk sees the same features along its borders.
constexpr int MARGIN = 5;
constexpr int WORK = CHUNK_SIZE_X + 2 * MARGIN;
// Density lattice spacing (world-aligned, so neighbouring chunks sample identical nodes).
constexpr int CELL_XZ = 4;
constexpr int CELL_Y = 8;
constexpr int NODES_Y = CHUNK_SIZE_Y / CELL_Y + 1;
constexpr float WORLD_CEILING = 250.f;

float clamp01(float x) { return std::clamp(x, 0.f, 1.f); }
// Hermite step from e0 to e1 (e0 > e1 gives a falling step).
float smoothstep(float e0, float e1, float x) {
  const float t = clamp01((x - e0) / (e1 - e0));
  return t * t * (3.f - 2.f * t);
}
float mix(float a, float b, float t) { return a + (b - a) * t; }
int floorDiv(int a, int b) { return static_cast<int>(std::floor(static_cast<double>(a) / b)); }

// Piecewise-linear curve through (x, y) points sorted by x.
float spline(float x, std::initializer_list<glm::vec2> points) {
  const glm::vec2 *p = points.begin();
  if (x <= p[0].x)
    return p[0].y;
  for (size_t i = 1; i < points.size(); i++) {
    if (x <= p[i].x)
      return mix(p[i - 1].y, p[i].y, (x - p[i - 1].x) / (p[i].x - p[i - 1].x));
  }
  return p[points.size() - 1].y;
}

uint32_t hash(int x, int y, int z, int seed) {
  uint32_t h = static_cast<uint32_t>(x) * 374761393u + static_cast<uint32_t>(y) * 668265263u +
               static_cast<uint32_t>(z) * 2246822519u + static_cast<uint32_t>(seed) * 3266489917u;
  h = (h ^ (h >> 13)) * 1274126177u;
  return h ^ (h >> 16);
}

void configure(FastNoiseLite &noise, int seed, float frequency, int octaves, float gain = 0.5f) {
  noise.SetSeed(seed);
  noise.SetNoiseType(FastNoiseLite::NoiseType_OpenSimplex2);
  noise.SetFrequency(frequency);
  if (octaves > 1) {
    noise.SetFractalType(FastNoiseLite::FractalType_FBm);
    noise.SetFractalOctaves(octaves);
    noise.SetFractalGain(gain);
  }
}

// Badlands rock bands by height (dramatic stripes on cliffs and pillars).
BlockState badlandsBand(int height, int seed) {
  const uint32_t h = hash(0, height / 2, 0, seed + 77) % 10;
  if (h < 2)
    return BlockState::RED_SAND;
  if (h < 3)
    return BlockState::SAND;
  return BlockState::RED_ROCK;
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

const char *biomeName(Biome biome) {
  static constexpr const char *NAMES[] = {"Ocean",       "Deep ocean", "Beach",     "Plains",       "Forest",
                                          "Birch forest", "Autumn forest", "Desert", "Badlands", "Snowy tundra",
                                          "Mountains",   "Mushroom fields", "River"};
  return NAMES[static_cast<int>(biome)];
}

glm::vec3 biomeMapColor(Biome biome) {
  static const glm::vec3 COLORS[] = {
      {0.16f, 0.30f, 0.80f}, {0.08f, 0.16f, 0.55f}, {0.90f, 0.85f, 0.60f}, {0.52f, 0.78f, 0.36f},
      {0.16f, 0.52f, 0.20f}, {0.45f, 0.68f, 0.40f}, {0.86f, 0.48f, 0.16f}, {0.94f, 0.86f, 0.52f},
      {0.78f, 0.36f, 0.20f}, {0.92f, 0.95f, 0.98f}, {0.52f, 0.52f, 0.54f}, {0.66f, 0.36f, 0.74f},
      {0.24f, 0.44f, 0.92f}};
  return COLORS[static_cast<int>(biome)];
}

WorldGenerator::WorldGenerator(int seed) : seed{seed} {
  configure(warpNoise, seed + 1, 0.004f, 2);
  configure(continentNoise, seed + 2, 0.0007f, 4);
  configure(erosionNoise, seed + 3, 0.0022f, 3);
  configure(peaksNoise, seed + 4, 0.0035f, 3);
  configure(hillsNoise, seed + 5, 0.012f, 3);
  // Climate noises: low frequency and few, weak octaves so biomes form large coherent regions.
  configure(temperatureNoise, seed + 6, 0.0009f, 2, 0.3f);
  configure(humidityNoise, seed + 7, 0.0009f, 2, 0.3f);
  configure(weirdnessNoise, seed + 8, 0.0015f, 2, 0.3f);
  configure(riverNoise, seed + 9, 0.0016f, 2, 0.3f);
  configure(terrain3D, seed + 10, 0.018f, 3);
  configure(islandNoise, seed + 11, 0.016f, 2);
  configure(islandHeightNoise, seed + 12, 0.01f, 1);
  configure(surfaceNoise, seed + 13, 0.05f, 2);
}

Climate WorldGenerator::climateAt(int x, int z) const {
  const float fx = static_cast<float>(x), fz = static_cast<float>(z);
  // Domain warp: bends continents and rivers so they don't look like plain noise blobs.
  const float wx = fx + warpNoise.GetNoise(fx, fz) * 60.f;
  const float wz = fz + warpNoise.GetNoise(fx + 1000.f, fz - 1000.f) * 60.f;

  Climate c{};
  c.continentalness = continentNoise.GetNoise(wx, wz);
  c.erosion = erosionNoise.GetNoise(wx, wz);
  const float ridge = 1.f - std::abs(peaksNoise.GetNoise(wx, wz));
  c.peaks = ridge * ridge;
  c.hills = hillsNoise.GetNoise(fx, fz);
  c.temperature = temperatureNoise.GetNoise(wx, wz);
  c.humidity = humidityNoise.GetNoise(wx, wz);
  c.weirdness = weirdnessNoise.GetNoise(fx, fz);
  c.river = std::abs(riverNoise.GetNoise(wx, wz));
  return c;
}

TerrainShape WorldGenerator::shapeAt(const Climate &c, int x, int z) const {
  TerrainShape s{};
  const float C = c.continentalness;

  // Continents: deep ocean -> shelf -> coast -> inland plateaus.
  float base = spline(C, {{-1.f, 40.f}, {-0.6f, 55.f}, {-0.35f, 84.f}, {-0.2f, 97.f}, {-0.1f, 102.f},
                          {0.2f, 110.f}, {0.6f, 120.f}, {1.f, 128.f}});

  // Mountains inland where erosion is low; ridges reach towards the world ceiling.
  const float mountain = smoothstep(-0.1f, 0.2f, C) * smoothstep(0.15f, -0.3f, c.erosion);
  const float flat = smoothstep(0.2f, 0.6f, c.erosion);
  base += mountain * (35.f + 115.f * c.peaks);
  base += (1.f - mountain) * (1.f - flat) * 10.f * c.hills * smoothstep(-0.2f, 0.1f, C);

  // 3D noise strength: overhangs and cliffs in mountains, arches and pillars in badlands.
  float amplitude = 3.f + (1.f - flat) * 5.f + mountain * (14.f + 22.f * c.peaks);
  const float badlands = smoothstep(0.2f, 0.45f, c.temperature) * smoothstep(0.f, -0.3f, c.humidity) *
                         smoothstep(-0.15f, 0.f, C);
  amplitude += badlands * 26.f;
  base += badlands * 12.f;

  // Rivers: a wide valley around a narrow channel carved below sea level (so it fills with
  // water and runs into the sea). In mountains this cuts canyons.
  const float land = smoothstep(-0.25f, -0.12f, C);
  const float valley = (1.f - smoothstep(0.f, 0.1f, c.river)) * land;
  const float channel = (1.f - smoothstep(0.f, 0.03f, c.river)) * land;
  const float riverBed = static_cast<float>(SEA_LEVEL) - 5.f;
  base = mix(base, std::min(base, riverBed + 6.f), valley);
  base = mix(base, riverBed, channel);
  amplitude *= 1.f - valley * 0.85f;
  s.riverness = channel;

  s.baseHeight = std::min(base, WORLD_CEILING - 8.f);
  s.amplitude = amplitude;

  // Floating islands in "weird" regions: flat tops, rocky bottoms hanging down.
  const float islandRegion = smoothstep(0.45f, 0.62f, c.weirdness);
  if (islandRegion > 0.f) {
    const float footprint = islandRegion * (islandNoise.GetNoise(static_cast<float>(x), static_cast<float>(z)) * 0.5f + 0.5f) - 0.55f;
    if (footprint > 0.f) {
      s.islandMask = footprint;
      s.islandTop = 192.f + 14.f * islandHeightNoise.GetNoise(static_cast<float>(x), static_cast<float>(z));
      s.islandBottom = std::max(s.islandTop - 14.f - footprint * 140.f, 135.f);
    }
  }
  return s;
}

Biome WorldGenerator::biomeAt(const Climate &c, const TerrainShape &s) const {
  if (s.riverness > 0.5f)
    return Biome::River;
  if (s.baseHeight < SEA_LEVEL - 25)
    return Biome::DeepOcean;
  if (s.baseHeight < SEA_LEVEL - 1)
    return Biome::Ocean;
  if (s.baseHeight < SEA_LEVEL + 3 && c.continentalness < -0.05f)
    return Biome::Beach;
  if (s.baseHeight > 150.f)
    return Biome::Mountains;

  const float T = c.temperature, H = c.humidity;
  if (c.weirdness > 0.3f && T > -0.2f && H > 0.1f)
    return Biome::MushroomFields;
  if (T < -0.4f)
    return Biome::SnowyTundra;
  if (T > 0.2f && H < -0.15f)
    return c.weirdness < 0.f ? Biome::Badlands : Biome::Desert;
  if (H > 0.15f) {
    if (T > 0.1f)
      return Biome::Forest;
    if (T < -0.1f)
      return Biome::AutumnForest;
    return Biome::BirchForest;
  }
  if (H > 0.f && T > 0.f)
    return Biome::Forest;
  return Biome::Plains;
}

glm::vec3 WorldGenerator::foliageTint(const Climate &c, Biome biome) const {
  // Multiplier on grass/leaf colours: cold = bluish, hot/dry = yellowish, wet = lush.
  const float warm = clamp01(c.temperature * 0.5f + 0.5f);
  const float wet = clamp01(c.humidity * 0.5f + 0.5f);
  glm::vec3 tint = glm::mix(glm::vec3{0.78f, 0.95f, 1.05f}, glm::vec3{1.12f, 1.05f, 0.65f}, warm);
  tint = glm::mix(tint, glm::vec3{0.85f, 1.05f, 0.8f}, wet * 0.6f);
  switch (biome) {
  case Biome::MushroomFields:
    return {0.55f, 0.8f, 1.3f};
  case Biome::Desert:
  case Biome::Badlands:
    return {1.2f, 1.0f, 0.55f};
  case Biome::SnowyTundra:
    return {0.82f, 0.95f, 1.05f};
  default:
    return tint;
  }
}

ColumnInfo WorldGenerator::describeColumn(int x, int z) const {
  ColumnInfo info{};
  info.climate = climateAt(x, z);
  info.shape = shapeAt(info.climate, x, z);
  info.biome = biomeAt(info.climate, info.shape);
  return info;
}

float WorldGenerator::density(const TerrainShape &s, int x, int height, int z) const {
  const float h = static_cast<float>(height);
  if (h <= 3.f)
    return 1.f; // solid floor
  if (h >= WORLD_CEILING)
    return -1.f;
  // Vertically stretched 3D noise: taller cliffs and pillars than round blobs.
  const float n = terrain3D.GetNoise(static_cast<float>(x), h * 0.7f, static_cast<float>(z));
  float d = s.baseHeight - h + s.amplitude * n;
  if (s.islandMask > 0.f) {
    const float island = std::min(s.islandTop - h, h - s.islandBottom) + 5.f * n;
    d = std::max(d, island);
  }
  return d;
}

std::shared_ptr<ChunkData> WorldGenerator::generate(int chunkX, int chunkZ) const {
  const auto start = std::chrono::steady_clock::now();
  const int x0 = chunkX * CHUNK_SIZE_X - MARGIN;
  const int z0 = chunkZ * CHUNK_SIZE_Z - MARGIN;

  // --- 1. Density lattice (world-aligned nodes), then trilinear interpolation per block.
  const int nodeX0 = floorDiv(x0, CELL_XZ) * CELL_XZ;
  const int nodeZ0 = floorDiv(z0, CELL_XZ) * CELL_XZ;
  const int nodesX = floorDiv(x0 + WORK - 1 - nodeX0, CELL_XZ) + 2;
  const int nodesZ = floorDiv(z0 + WORK - 1 - nodeZ0, CELL_XZ) + 2;
  std::vector<float> nodeDensity(static_cast<size_t>(nodesX) * nodesZ * NODES_Y);
  for (int ix = 0; ix < nodesX; ix++) {
    for (int iz = 0; iz < nodesZ; iz++) {
      const int nx = nodeX0 + ix * CELL_XZ, nz = nodeZ0 + iz * CELL_XZ;
      const TerrainShape shape = shapeAt(climateAt(nx, nz), nx, nz);
      for (int k = 0; k < NODES_Y; k++)
        nodeDensity[(static_cast<size_t>(ix) * nodesZ + iz) * NODES_Y + k] = density(shape, nx, k * CELL_Y, nz);
    }
  }

  std::vector<BlockState> work(static_cast<size_t>(WORK) * WORK * CHUNK_SIZE_Y);
  auto column = [&](int lx, int lz) { return &work[(static_cast<size_t>(lx) * WORK + lz) * CHUNK_SIZE_Y]; };
  std::array<float, NODES_Y> columnDensity{};
  for (int lx = 0; lx < WORK; lx++) {
    for (int lz = 0; lz < WORK; lz++) {
      const int x = x0 + lx, z = z0 + lz;
      const int ix = floorDiv(x - nodeX0, CELL_XZ), iz = floorDiv(z - nodeZ0, CELL_XZ);
      const float tx = static_cast<float>(x - nodeX0 - ix * CELL_XZ) / CELL_XZ;
      const float tz = static_cast<float>(z - nodeZ0 - iz * CELL_XZ) / CELL_XZ;
      for (int k = 0; k < NODES_Y; k++) {
        auto node = [&](int dx, int dz) {
          return nodeDensity[(static_cast<size_t>(ix + dx) * nodesZ + (iz + dz)) * NODES_Y + k];
        };
        columnDensity[k] = mix(mix(node(0, 0), node(1, 0), tx), mix(node(0, 1), node(1, 1), tx), tz);
      }
      BlockState *blocks = column(lx, lz);
      for (int y = 0; y < CHUNK_SIZE_Y; y++) {
        const int height = CHUNK_SIZE_Y - y;
        const int k = height / CELL_Y;
        const float t = static_cast<float>(height - k * CELL_Y) / CELL_Y;
        const float d = k + 1 < NODES_Y ? mix(columnDensity[k], columnDensity[k + 1], t) : columnDensity[k];
        blocks[y] = d > 0.f ? BlockState::STONE : (height < SEA_LEVEL ? BlockState::WATER : BlockState::AIR);
      }
    }
  }

  // --- 2. Per-column info (exact climate), top heights for slopes.
  std::vector<ColumnInfo> columns(static_cast<size_t>(WORK) * WORK);
  std::vector<int> topHeight(static_cast<size_t>(WORK) * WORK, 0);
  for (int lx = 0; lx < WORK; lx++) {
    for (int lz = 0; lz < WORK; lz++) {
      columns[lx * WORK + lz] = describeColumn(x0 + lx, z0 + lz);
      const BlockState *blocks = column(lx, lz);
      for (int y = 0; y < CHUNK_SIZE_Y; y++) {
        if (blocks[y] == BlockState::STONE) {
          topHeight[lx * WORK + lz] = CHUNK_SIZE_Y - y;
          break;
        }
      }
    }
  }

  // --- 3. Surface rules, top-down per column.
  for (int lx = 0; lx < WORK; lx++) {
    for (int lz = 0; lz < WORK; lz++) {
      const int x = x0 + lx, z = z0 + lz;
      const ColumnInfo &info = columns[lx * WORK + lz];
      const Biome biome = info.biome;
      const float sn = surfaceNoise.GetNoise(static_cast<float>(x), static_cast<float>(z));
      int slope = 0;
      const int top = topHeight[lx * WORK + lz];
      for (const auto [dx, dz] : {std::pair{1, 0}, std::pair{-1, 0}, std::pair{0, 1}, std::pair{0, -1}}) {
        const int nx = std::clamp(lx + dx, 0, WORK - 1), nz = std::clamp(lz + dz, 0, WORK - 1);
        slope = std::max(slope, std::abs(topHeight[nx * WORK + nz] - top));
      }
      const bool steep = slope >= 4;
      const int snowLine = 168 + static_cast<int>(10.f * sn);
      const int deepLine = 30 + static_cast<int>(6.f * sn);

      BlockState *blocks = column(lx, lz);
      int depth = -1;
      bool underWater = false;
      for (int y = 0; y < CHUNK_SIZE_Y; y++) {
        const BlockState state = blocks[y];
        if (state != BlockState::STONE) {
          depth = -1;
          underWater = state == BlockState::WATER;
          continue;
        }
        depth++;
        const int height = CHUNK_SIZE_Y - y;
        BlockState out = height < deepLine ? BlockState::GREYSTONE : BlockState::STONE;

        if (underWater) {
          if (depth < 3) {
            if (biome == Biome::Badlands)
              out = BlockState::RED_SAND;
            else
              out = (biome == Biome::DeepOcean || sn > 0.4f) ? BlockState::GRAVEL : BlockState::SAND;
          }
        } else if (biome == Biome::Badlands && height > SEA_LEVEL - 8) {
          out = depth == 0 && !steep ? BlockState::RED_SAND : badlandsBand(height, seed);
        } else if (biome == Biome::Desert || biome == Biome::Beach || biome == Biome::River) {
          if (depth < 4)
            out = BlockState::SAND;
        } else if (height >= snowLine && (biome == Biome::Mountains || biome == Biome::SnowyTundra)) {
          if (depth == 0)
            out = steep ? BlockState::SNOWY_STONE : BlockState::SNOW;
        } else if (biome == Biome::Mountains && (steep || height > 150)) {
          if (depth == 0 && sn > 0.45f)
            out = BlockState::GRAVEL;
        } else if (steep && biome != Biome::MushroomFields) {
          // exposed cliff faces stay rocky
        } else if (depth < 3 && height <= SEA_LEVEL + 1) {
          out = BlockState::SAND; // shores of lakes and rivers
        } else if (depth == 0) {
          out = biome == Biome::SnowyTundra ? BlockState::SNOWY_GRASS : BlockState::GRASS;
        } else if (depth < 3) {
          out = BlockState::DIRT;
        }
        blocks[y] = out;
      }

      // Frozen seas and rivers in the cold.
      if (info.climate.temperature < -0.3f) {
        const int surfaceY = CHUNK_SIZE_Y - (SEA_LEVEL - 1);
        if (blocks[surfaceY] == BlockState::WATER && blocks[surfaceY - 1] == BlockState::AIR)
          blocks[surfaceY] = BlockState::ICE;
      }
    }
  }

  // --- 4. Copy the chunk plus its one-block border into ChunkData.
  auto data = std::make_shared<ChunkData>();
  data->chunkX = chunkX;
  data->chunkZ = chunkZ;
  constexpr int OFFSET = MARGIN - ChunkData::PAD;
  for (int px = 0; px < ChunkData::SIZE_X; px++) {
    for (int pz = 0; pz < ChunkData::SIZE_Z; pz++) {
      const BlockState *src = column(px + OFFSET, pz + OFFSET);
      std::copy(src, src + CHUNK_SIZE_Y, &data->blocks[ChunkData::index(px, 0, pz)]);
      const ColumnInfo &info = columns[(px + OFFSET) * WORK + (pz + OFFSET)];
      data->biomes[px * ChunkData::SIZE_Z + pz] = static_cast<uint8_t>(info.biome);
      data->tints[px * ChunkData::SIZE_Z + pz] = foliageTint(info.climate, info.biome);

      const int x = data->originX() + px, z = data->originZ() + pz;
      for (int y = 126; y < 142; y++) {
        BlockState test;
        if (testStructureBlock(x, y, z, test))
          data->blocks[ChunkData::index(px, y, pz)] = test;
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

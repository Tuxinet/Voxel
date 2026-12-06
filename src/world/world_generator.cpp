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
// Work volume margin around the chunk. Features (trees etc.) have a radius of at most
// FEATURE_RADIUS and are rooted at most FEATURE_MARGIN outside the chunk, so any feature that
// reaches a chunk's 1-block border is rooted inside its work volume, and every chunk stamps the
// same features along shared borders. The outermost ring only feeds slope calculations.
constexpr int FEATURE_RADIUS = 4;
constexpr int FEATURE_MARGIN = FEATURE_RADIUS + 1;
constexpr int MARGIN = FEATURE_MARGIN + 1;
constexpr int FEATURE_CELL = 5; // one feature candidate per 5x5 cell of a world-aligned grid
constexpr int CAVE_CELL = 4;    // cave lattice spacing (all axes), finer than terrain for round tunnels
constexpr int CAVE_NODES_Y = CHUNK_SIZE_Y / CAVE_CELL + 1;
constexpr int LAVA_LEVEL = 12;  // cave air at or below this height is lava
constexpr int ORE_CELL = 8;     // one ore vein candidate per 8x8x8 world-aligned cell
// Temporary marker for carved cave air during generation (so cave floors don't get grass).
constexpr BlockState CAVE_AIR = static_cast<BlockState>(BLOCK_STATE_COUNT);
constexpr int WORK = CHUNK_SIZE_X + 2 * MARGIN;
// Density lattice spacing (world-aligned, so neighbouring chunks sample identical nodes).
constexpr int CELL_XZ = 4;
constexpr int CELL_Y = 8;
constexpr int NODES_Y = CHUNK_SIZE_Y / CELL_Y + 1;
constexpr float WORLD_CEILING = 248.f;

float clamp01(float x) { return std::clamp(x, 0.f, 1.f); }
float smoothstep01(float t) { return t * t * (3.f - 2.f * t); }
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

// Deterministic random in [0, 1) for a position and purpose (`salt`).
float random01(int x, int z, int salt, int seed) {
  return static_cast<float>(hash(x, salt, z, seed) >> 8) / static_cast<float>(1u << 24);
}

// --- Mineshafts: at most one per MINE_REGION^2 region, laid out from the region's seed alone (so
// every chunk agrees): a hub room and 3-wide, 3-tall corridors branching at right angles, all
// within MINE_REACH of the hub.
constexpr int MINE_REGION = 160;
constexpr int MINE_REACH = 80;

struct MineSegment {
  int axis; // 0: along x, 2: along z, -1: the hub room (a0 = x centre, c = z centre)
  int a0, a1; // along-axis extent (inclusive)
  int c;      // across-axis centre line
  int h;      // floor height (lowest air level)
};

std::vector<MineSegment> mineshaftLayout(int regionX, int regionZ, int seed) {
  std::vector<MineSegment> segments;
  uint32_t rng = hash(regionX, 7717, regionZ, seed);
  auto next = [&rng]() {
    rng = rng * 1664525u + 1013904223u;
    return rng >> 8;
  };
  if (next() % 100 >= 45)
    return segments; // no mineshaft here
  const int cx = regionX * MINE_REGION + 40 + static_cast<int>(next() % 80);
  const int cz = regionZ * MINE_REGION + 40 + static_cast<int>(next() % 80);
  const int h = 22 + static_cast<int>(next() % 30);
  segments.push_back({-1, cx, cx, cz, h});

  struct Branch {
    int x, z, dx, dz, depth;
  };
  std::vector<Branch> open = {{cx + 4, cz, 1, 0, 0}, {cx - 4, cz, -1, 0, 0}, {cx, cz + 4, 0, 1, 0}, {cx, cz - 4, 0, -1, 0}};
  for (size_t i = 0; i < open.size() && segments.size() < 40; i++) {
    const Branch b = open[i];
    int length = 12 + static_cast<int>(next() % 8) * 4;
    // Stay within reach of the hub.
    while (length > 4 && (std::abs(b.x + b.dx * length - cx) > MINE_REACH || std::abs(b.z + b.dz * length - cz) > MINE_REACH))
      length -= 4;
    if (length <= 4)
      continue;
    const int ex = b.x + b.dx * length, ez = b.z + b.dz * length;
    if (b.dx != 0)
      segments.push_back({0, std::min(b.x, ex), std::max(b.x, ex), b.z, h});
    else
      segments.push_back({2, std::min(b.z, ez), std::max(b.z, ez), b.x, h});
    if (b.depth >= 3)
      continue;
    // At the end: carry on, and/or turn left/right.
    if (next() % 2)
      open.push_back({ex + b.dx, ez + b.dz, b.dx, b.dz, b.depth + 1});
    if (next() % 2)
      open.push_back({ex - b.dz * 2, ez + b.dx * 2, -b.dz, b.dx, b.depth + 1});
    if (next() % 2)
      open.push_back({ex + b.dz * 2, ez - b.dx * 2, b.dz, -b.dx, b.depth + 1});
  }
  return segments;
}

bool isLeaves(BlockState s) { return s == BlockState::LEAVES || s == BlockState::AUTUMN_LEAVES; }
bool isReplaceable(BlockState s) { return s == BlockState::AIR || isPlant(s); }

// Writes into the generator's work volume (heights measured upward). Priority rules make the
// result independent of stamping order between different features' blocks of different kinds:
// wood/caps overwrite air, plants and leaves; leaves only fill air or plants.
struct FeatureCanvas {
  BlockState *volume;
  int size;
  void place(int lx, int height, int lz, BlockState state, bool solidPart) {
    if (lx < 0 || lz < 0 || lx >= size || lz >= size || height < 1 || height > CHUNK_SIZE_Y)
      return;
    BlockState &target = volume[(static_cast<size_t>(lx) * size + lz) * CHUNK_SIZE_Y + (CHUNK_SIZE_Y - height)];
    if (isReplaceable(target) || (solidPart && isLeaves(target)))
      target = state;
  }
  void wood(int lx, int h, int lz, BlockState s) { place(lx, h, lz, s, true); }
  void leaves(int lx, int h, int lz, BlockState s) { place(lx, h, lz, s, false); }
};

enum class Feature { None, Oak, BigOak, Birch, Autumn, Spruce, Cactus, GiantMushroom, Boulder };

// Stamps a feature whose ground block is at height `ground` (it grows from ground + 1).
void stampFeature(FeatureCanvas &c, Feature feature, int lx, int ground, int lz, uint32_t rng) {
  auto roll = [&rng](int range) { // small deterministic dice for shape variation
    rng = rng * 1664525u + 1013904223u;
    return static_cast<int>((rng >> 16) % static_cast<uint32_t>(range));
  };
  switch (feature) {
  case Feature::Oak:
  case Feature::Autumn:
  case Feature::Birch: {
    const BlockState log = feature == Feature::Birch ? BlockState::BIRCH_LOG : BlockState::LOG;
    const BlockState leaf = feature == Feature::Autumn ? BlockState::AUTUMN_LEAVES : BlockState::LEAVES;
    const int trunk = (feature == Feature::Birch ? 5 : 4) + roll(3);
    const int top = ground + trunk;
    for (int dy = -2; dy <= 1; dy++) {
      const int radius = dy <= -1 ? 2 : 1;
      for (int dx = -radius; dx <= radius; dx++)
        for (int dz = -radius; dz <= radius; dz++) {
          const bool corner = std::abs(dx) == radius && std::abs(dz) == radius;
          if (corner && (radius == 1 ? dy == 1 : roll(2) == 0))
            continue; // rounded canopy
          c.leaves(lx + dx, top + dy, lz + dz, leaf);
        }
    }
    for (int h = ground + 1; h <= top; h++)
      c.wood(lx, h, lz, log);
    break;
  }
  case Feature::BigOak: {
    const int trunk = 8 + roll(4);
    const int top = ground + trunk;
    for (int dy = -3; dy <= 2; dy++) {
      const int radius = dy <= 0 ? 4 - (dy == -3) : 3 - dy; // 3,4,4,4,2,1
      for (int dx = -radius; dx <= radius; dx++)
        for (int dz = -radius; dz <= radius; dz++)
          if (dx * dx + dz * dz <= radius * radius + 1)
            c.leaves(lx + dx, top + dy, lz + dz, BlockState::LEAVES);
    }
    for (int h = ground + 1; h <= top; h++)
      c.wood(lx, h, lz, BlockState::LOG);
    break;
  }
  case Feature::Spruce: {
    const int trunk = 6 + roll(4);
    const int top = ground + trunk;
    for (int h = ground + 3; h <= top + 1; h++) {
      const int fromTop = top + 1 - h;
      const int radius = std::min(3, (fromTop + 1) / 2 - (fromTop % 2 == 0 && fromTop > 0 ? 1 : 0));
      for (int dx = -radius; dx <= radius; dx++)
        for (int dz = -radius; dz <= radius; dz++)
          if (std::abs(dx) + std::abs(dz) <= radius + 1)
            c.leaves(lx + dx, h, lz + dz, BlockState::SPRUCE_LEAVES);
    }
    for (int h = ground + 1; h <= top; h++)
      c.wood(lx, h, lz, BlockState::SPRUCE_LOG);
    break;
  }
  case Feature::Cactus: {
    const int height = 2 + roll(3);
    for (int h = ground + 1; h <= ground + height; h++)
      c.wood(lx, h, lz, BlockState::CACTUS);
    break;
  }
  case Feature::GiantMushroom: {
    const int stem = 5 + roll(4);
    const int radius = 3 + roll(2);
    const BlockState cap = roll(2) ? BlockState::MUSHROOM_CAP_RED : BlockState::MUSHROOM_CAP_TAN;
    const int top = ground + stem + 1;
    for (int dx = -radius; dx <= radius; dx++)
      for (int dz = -radius; dz <= radius; dz++) {
        const int d2 = dx * dx + dz * dz;
        if (d2 <= radius * radius)
          c.wood(lx + dx, top, lz + dz, cap); // cap disc
        if (d2 <= radius * radius && d2 >= (radius - 1) * (radius - 1))
          c.wood(lx + dx, top - 1, lz + dz, cap); // hanging rim
      }
    for (int h = ground + 1; h < top; h++)
      c.wood(lx, h, lz, BlockState::MUSHROOM_STEM);
    break;
  }
  case Feature::Boulder: {
    const BlockState rock = roll(2) ? BlockState::STONE : BlockState::GREYSTONE;
    for (int dx = -1; dx <= 1; dx++)
      for (int dz = -1; dz <= 1; dz++)
        for (int dy = 0; dy <= 1; dy++)
          if (std::abs(dx) + std::abs(dz) + dy <= 2)
            c.wood(lx + dx, ground + dy, lz + dz, rock);
    break;
  }
  case Feature::None:
    break;
  }
}

// What may grow at a candidate spot, by biome and ground block (nullopt-like: Feature::None).
Feature chooseFeature(Biome biome, BlockState ground, int height, float chance, float variant) {
  const bool grassy = ground == BlockState::GRASS || ground == BlockState::SNOWY_GRASS;
  switch (biome) {
  case Biome::Forest:
    if (grassy && chance < 0.8f)
      return variant < 0.06f ? Feature::BigOak : (variant < 0.25f ? Feature::Birch : Feature::Oak);
    break;
  case Biome::BirchForest:
    if (grassy && chance < 0.7f)
      return variant < 0.85f ? Feature::Birch : Feature::Oak;
    break;
  case Biome::AutumnForest:
    if (grassy && chance < 0.75f)
      return variant < 0.7f ? Feature::Autumn : (variant < 0.85f ? Feature::Birch : Feature::Oak);
    break;
  case Biome::Plains:
    if (grassy && chance < 0.05f)
      return variant < 0.15f ? Feature::BigOak : Feature::Oak;
    if (grassy && chance < 0.07f)
      return Feature::Boulder;
    break;
  case Biome::SnowyTundra:
    if (grassy && chance < 0.3f)
      return Feature::Spruce;
    break;
  case Biome::Mountains:
    if (grassy && height < 165 && chance < 0.25f)
      return Feature::Spruce;
    if (!grassy && ground == BlockState::STONE && chance < 0.03f)
      return Feature::Boulder;
    break;
  case Biome::Desert:
    if (ground == BlockState::SAND && chance < 0.1f)
      return Feature::Cactus;
    break;
  case Biome::MushroomFields:
    if (grassy && chance < 0.14f)
      return Feature::GiantMushroom;
    break;
  default:
    break;
  }
  return Feature::None;
}

// Ground cover for one column (grass, flowers, dead bushes...), or AIR.
BlockState choosePlant(Biome biome, BlockState ground, float r, float patch, float flowerPick) {
  const bool grassy = ground == BlockState::GRASS;
  auto flower = [&]() {
    // Flowers grow in single-colour patches (patch noise), a few mixed in.
    const float pick = flowerPick < 0.8f ? patch : flowerPick;
    if (pick < 0.25f)
      return BlockState::FLOWER_RED;
    if (pick < 0.5f)
      return BlockState::FLOWER_YELLOW;
    if (pick < 0.7f)
      return BlockState::FLOWER_BLUE;
    if (pick < 0.85f)
      return BlockState::FLOWER_WHITE;
    return BlockState::LAVENDER;
  };
  switch (biome) {
  case Biome::Plains:
    if (!grassy)
      break;
    if (r < 0.06f)
      return flower();
    if (r < 0.07f && patch > 0.85f)
      return BlockState::WHEAT;
    if (r < 0.3f)
      return BlockState::TALL_GRASS;
    if (r < 0.42f)
      return BlockState::SHORT_GRASS;
    break;
  case Biome::Forest:
  case Biome::BirchForest:
  case Biome::AutumnForest:
    if (!grassy)
      break;
    if (r < 0.02f)
      return flower();
    if (r < 0.04f)
      return biome == Biome::AutumnForest ? BlockState::MUSHROOM_BROWN : BlockState::MUSHROOM_RED;
    if (r < 0.14f)
      return BlockState::FERN;
    if (r < 0.32f)
      return BlockState::TALL_GRASS;
    break;
  case Biome::MushroomFields:
    if (!grassy)
      break;
    if (r < 0.025f)
      return BlockState::GLOW_MUSHROOM;
    if (r < 0.08f)
      return BlockState::MUSHROOM_RED;
    if (r < 0.16f)
      return BlockState::MUSHROOM_BROWN;
    if (r < 0.3f)
      return BlockState::TALL_GRASS;
    break;
  case Biome::Mountains:
    if (grassy && r < 0.15f)
      return BlockState::SHORT_GRASS;
    if (grassy && r < 0.18f)
      return BlockState::FLOWER_BLUE;
    if (ground == BlockState::STONE && r < 0.02f)
      return BlockState::PEBBLES;
    break;
  case Biome::SnowyTundra:
    if (r < 0.02f)
      return BlockState::PEBBLES;
    break;
  case Biome::Desert:
    if (ground == BlockState::SAND && r < 0.015f)
      return BlockState::DEAD_BUSH;
    if (ground == BlockState::SAND && r < 0.035f)
      return BlockState::DRY_GRASS;
    break;
  case Biome::Badlands:
    if (ground == BlockState::RED_SAND && r < 0.03f)
      return BlockState::DEAD_BUSH;
    break;
  case Biome::Beach:
    if (ground == BlockState::SAND && r < 0.01f)
      return BlockState::MOSSY_PEBBLES;
    break;
  default:
    break;
  }
  return BlockState::AIR;
}

// Which ore (if any) a vein in a cell at `height` would be, given the stone it replaces.
BlockState chooseOre(float r, int height, Biome biome) {
  if (biome == Biome::Badlands && height > SEA_LEVEL && r < 0.25f)
    return BlockState::EMERALD_ORE;
  if (biome == Biome::Mountains && height > 130 && r < 0.12f)
    return BlockState::RUBY_ORE;
  // Cumulative bands: rare deep ores first, then coal, copper, iron.
  if (height <= 20 && r < 0.12f)
    return BlockState::DIAMOND_ORE;
  if (height <= 50 && r < 0.22f)
    return BlockState::GOLD_ORE;
  if (height >= 30 && r < 0.55f)
    return BlockState::COAL_ORE;
  if (height >= 25 && height <= 115 && r < 0.72f)
    return BlockState::COPPER_ORE;
  if (height <= 140 && r < 0.90f)
    return BlockState::IRON_ORE;
  return BlockState::AIR;
}

bool oreHost(BlockState s, BlockState ore) {
  if (ore == BlockState::EMERALD_ORE)
    return s == BlockState::RED_ROCK;
  return s == BlockState::STONE || s == BlockState::GREYSTONE;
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
  // Sealed stone block with an L-shaped tunnel and a torch around the corner (light must not
  // reach around corners except by bouncing). Pose 55,138.3,43,0,1.5708 looks down the tunnel.
  if (x >= 52 && x <= 70 && z >= 40 && z <= 52 && y >= 130) {
    const bool corridorA = x >= 54 && x <= 68 && z >= 42 && z <= 44 && y >= 137 && y <= 139;
    const bool corridorB = x >= 66 && x <= 68 && z >= 44 && z <= 50 && y >= 137 && y <= 139;
    if (x == 67 && z == 49 && y == 139)
      out = BlockState::TORCH;
    else
      out = (corridorA || corridorB) ? BlockState::AIR : BlockState::STONE;
    return true;
  }
  // Pavilion with a stained glass roof (stripes of the 5 colours), log posts, planks floor and
  // a torch: coloured light/shadows in the RT paths. Pose 41,138.6,41,-0.3,0.8.
  if (x >= 40 && x <= 49 && z >= 40 && z <= 49) {
    const bool corner = (x == 40 || x == 49) && (z == 40 || z == 49);
    if (y == 141)
      out = BlockState::PLANKS;
    else if (y == 135) {
      constexpr BlockState GLASS[5] = {BlockState::STAINED_GLASS_RED, BlockState::STAINED_GLASS_YELLOW,
                                       BlockState::STAINED_GLASS_GREEN, BlockState::STAINED_GLASS_BLUE,
                                       BlockState::STAINED_GLASS_PURPLE};
      out = GLASS[((x - 40) / 2) % 5];
    } else if (y > 135 && corner)
      out = BlockState::LOG;
    else if (y == 140 && x == 47 && z == 47)
      out = BlockState::TORCH;
    else if (y == 134 && x == 41 && z == 44)
      out = BlockState::TORCH; // on the red glass: red light inside at night
    else
      out = BlockState::AIR;
    return true;
  }
  return false;
}
} // namespace

const char *dimensionName(Dimension dim) {
  switch (dim) {
  case Dimension::BallefarGarage:
    return "Ballefars Garasje";
  default:
    return "Overworld";
  }
}

const char *biomeName(Biome biome) {
  static constexpr const char *NAMES[] = {"Ocean",       "Deep ocean", "Beach",     "Plains",       "Forest",
                                          "Birch forest", "Autumn forest", "Desert", "Badlands", "Snowy tundra",
                                          "Mountains",   "Mushroom fields", "River", "Ballefars Garasje"};
  return NAMES[static_cast<int>(biome)];
}

glm::vec3 biomeMapColor(Biome biome) {
  static const glm::vec3 COLORS[] = {
      {0.16f, 0.30f, 0.80f}, {0.08f, 0.16f, 0.55f}, {0.90f, 0.85f, 0.60f}, {0.52f, 0.78f, 0.36f},
      {0.16f, 0.52f, 0.20f}, {0.45f, 0.68f, 0.40f}, {0.86f, 0.48f, 0.16f}, {0.94f, 0.86f, 0.52f},
      {0.78f, 0.36f, 0.20f}, {0.92f, 0.95f, 0.98f}, {0.52f, 0.52f, 0.54f}, {0.66f, 0.36f, 0.74f},
      {0.24f, 0.44f, 0.92f}, {0.36f, 0.38f, 0.37f}};
  return COLORS[static_cast<int>(biome)];
}

WorldGenerator::WorldGenerator(int seed, Dimension dimension) : seed{seed}, dimension{dimension} {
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
  configure(cheeseNoise, seed + 14, 0.018f, 2);
  configure(spaghettiNoiseA, seed + 15, 0.022f, 1);
  configure(spaghettiNoiseB, seed + 16, 0.022f, 1);
  configure(caveEntranceNoise, seed + 17, 0.012f, 1);
  configure(bigCaveNoise, seed + 18, 0.0075f, 2);
  configure(ravineNoise, seed + 19, 0.0035f, 1);
  configure(ravineMaskNoise, seed + 20, 0.0022f, 1);
  configure(ravineDepthNoise, seed + 21, 0.02f, 1);
  configure(riverWidthNoise, seed + 22, 0.003f, 1);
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

  // Mountains inland where erosion is low; ridges climb high without flat-topping at the ceiling.
  const float mountain = smoothstep(-0.1f, 0.2f, C) * smoothstep(0.15f, -0.3f, c.erosion);
  const float flat = smoothstep(0.2f, 0.6f, c.erosion);
  base += mountain * (30.f + 95.f * c.peaks);
  base += (1.f - mountain) * (1.f - flat) * 10.f * c.hills * smoothstep(-0.2f, 0.1f, C);

  // 3D noise strength: overhangs and cliffs in mountains, arches and pillars in badlands.
  float amplitude = 3.f + (1.f - flat) * 5.f + mountain * (14.f + 22.f * c.peaks);
  const float badlands = smoothstep(0.2f, 0.45f, c.temperature) * smoothstep(0.f, -0.3f, c.humidity) *
                         smoothstep(-0.15f, 0.f, C);
  amplitude += badlands * 26.f;
  base += badlands * 12.f;

  // Rivers: a wide valley around a channel carved below sea level (so it fills with water and
  // runs into the sea). In mountains this cuts canyons. The width varies slowly along the river
  // (x0.7..1.3): roughly 20-40 blocks of water in a 50-110 block valley.
  const float land = smoothstep(-0.25f, -0.12f, C);
  const float widthScale = 1.f + 0.3f * riverWidthNoise.GetNoise(static_cast<float>(x), static_cast<float>(z));
  const float valley = (1.f - smoothstep(0.f, 0.24f * widthScale, c.river)) * land;
  const float channel = (1.f - smoothstep(0.f, 0.095f * widthScale, c.river)) * land;
  const float riverBed = static_cast<float>(SEA_LEVEL) - 7.f;
  base = mix(base, std::min(base, riverBed + 6.f), valley);
  base = mix(base, riverBed, channel);
  amplitude *= 1.f - valley * 0.85f;
  s.riverness = channel;

  // Smooth asymptotic ceiling so tall peaks taper naturally instead of getting sliced flat.
  constexpr float SOFT_CEILING = 205.f;
  constexpr float CEILING_ROOM = 29.f; // asymptote at 234, leaving room for 3D spires below 248
  if (base > SOFT_CEILING)
    base = SOFT_CEILING + CEILING_ROOM * std::tanh((base - SOFT_CEILING) / CEILING_ROOM);
  s.baseHeight = base;
  s.amplitude = amplitude;

  // Floating islands in "weird" regions: flat tops, rocky bottoms hanging down.
  const float islandRegion = smoothstep(0.45f, 0.62f, c.weirdness);
  if (islandRegion > 0.f && false) {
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
  if (dimension == Dimension::BallefarGarage) {
    info.biome = Biome::BallefarGarage;
    info.shape.baseHeight = static_cast<float>(GARAGE_MAIN_FLOOR_HEIGHT);
    return info;
  }
  info.climate = climateAt(x, z);
  info.shape = shapeAt(info.climate, x, z);
  info.biome = biomeAt(info.climate, info.shape);
  return info;
}

float WorldGenerator::density(const TerrainShape &s, int x, int height, int z) const {
  const float h = static_cast<float>(height);
  if (h <= 3.f)
    return 1.f; // solid floor
  // Vertically stretched 3D noise: taller cliffs and pillars than round blobs.
  // Taper noise amplitude towards the ceiling so peaks finish cleanly instead of hitting y = 0.
  const float ceilingFade = smoothstep(WORLD_CEILING, WORLD_CEILING - 40.f, h);
  const float n = terrain3D.GetNoise(static_cast<float>(x), h * 0.7f, static_cast<float>(z));
  float d = s.baseHeight - h + s.amplitude * ceilingFade * n;
  if (s.islandMask > 0.f) {
    const float island = std::min(s.islandTop - h, h - s.islandBottom) + 5.f * n;
    d = std::max(d, island);
  }
  return d;
}

std::shared_ptr<ChunkData> WorldGenerator::generateGarage(int chunkX, int chunkZ) const {
  const auto start = std::chrono::steady_clock::now();
  auto data = std::make_shared<ChunkData>();
  data->chunkX = chunkX;
  data->chunkZ = chunkZ;

  constexpr int CELL = 20;
  const int gSeed = seed ^ 0x5B414C4C; // "BALL" salt so garage layout differs from overworld hashes

  for (int px = 0; px < ChunkData::SIZE_X; px++) {
    const int x = data->originX() + px;
    const int gx = floorDiv(x, CELL);
    const int lx = x - gx * CELL; // 0..19

    for (int pz = 0; pz < ChunkData::SIZE_Z; pz++) {
      const int z = data->originZ() + pz;
      const int gz = floorDiv(z, CELL);
      const int lz = z - gz * CELL; // 0..19

      const uint32_t cellH = hash(gx, 303, gz, gSeed);
      const uint32_t wallXH = hash(gx, 111, gz, gSeed) % 100u;
      const uint32_t wallZH = hash(gx, 222, gz, gSeed) % 100u;
      const uint32_t boilerH = hash(gx, 101, gz, gSeed);
      const uint32_t mezzH = hash(gx, 404, gz, gSeed);

      const bool hasBoilerStairs = (hash(gx, 505, gz, gSeed) % 4u) == 0u;
      const bool hasMezzStairs = !hasBoilerStairs && (hash(gx, 606, gz, gSeed) % 4u) == 1u;

      const bool boilerOpenRoom = (boilerH % 100u) < 55u;
      const bool boilerLavaVat = boilerOpenRoom && ((boilerH >> 8) % 100u) < 42u;
      const bool boilerLit = ((boilerH >> 16) % 100u) < 48u;

      const bool lightAOn = (cellH & 3u) != 0u;
      const bool lightBOn = ((cellH >> 2) & 3u) != 0u;
      const bool pipeX = ((cellH >> 4) % 3u) == 0u;
      const bool pipeZ = ((cellH >> 6) % 3u) == 0u;
      const bool hasWashers = ((cellH >> 8) % 100u) < 42u;
      const bool hasDrums = ((cellH >> 14) % 100u) < 48u;
      const bool hasWorkbench = ((cellH >> 20) % 100u) < 30u;
      const bool mezzLit = (mezzH % 100u) < 42u;

      // Keep spawn bay (0,0) clean of hazards & brightly lit for first arrival.
      const bool originBay = (gx == 0 && gz == 0);

      BlockState *col = &data->blocks[ChunkData::index(px, 0, pz)];
      data->biomes[px * ChunkData::SIZE_Z + pz] = static_cast<uint8_t>(Biome::BallefarGarage);
      data->tints[px * ChunkData::SIZE_Z + pz] = {0.75f, 0.80f, 0.76f};

      for (int y = 0; y < CHUNK_SIZE_Y; y++) {
        const int h = CHUNK_SIZE_Y - y;
        BlockState b = BlockState::AIR;

        if (h <= 2) {
          b = BlockState::BEDROCK;
        } else if (h < 84) {
          // Deep foundation below boiler basement with occasional ores if mined.
          const uint32_t oh = hash(x / 2, h / 2, z / 2, gSeed + 99) % 100u;
          if (h < 78 && oh < 4u)
            b = BlockState::IRON_ORE;
          else if (h < 78 && oh < 8u)
            b = BlockState::COPPER_ORE;
          else if (h < 80 && oh < 12u)
            b = BlockState::COAL_ORE;
          else if (h < 60 && oh == 13u)
            b = BlockState::GOLD_ORE;
          else
            b = (h < 70) ? BlockState::GREYSTONE : BlockState::GARAGE_CONCRETE;
        } else if (h == 84) {
          // Boiler floor (with recessed lava boiler pit in center of some boiler rooms).
          if (!originBay && boilerLavaVat && lx >= 8 && lx <= 11 && lz >= 8 && lz <= 11)
            b = BlockState::LAVA;
          else
            b = BlockState::GARAGE_FLOOR;
        } else if (h >= 85 && h <= 94) {
          // Lower Boiler Basement interior.
          const bool inCorridor = (lx >= 7 && lx <= 12) || (lz >= 7 && lz <= 12);
          const bool inRoom = boilerOpenRoom && lx >= 2 && lx <= 18 && lz >= 2 && lz <= 18;
          if (!inCorridor && !inRoom) {
            // Cracked boiler walls with exposed coal/copper/iron ore veins!
            const uint32_t wh = hash(x, h, z, gSeed + 17) % 100u;
            if (wh < 4u)
              b = BlockState::COPPER_ORE;
            else if (wh < 7u)
              b = BlockState::IRON_ORE;
            else if (wh < 11u)
              b = BlockState::COAL_ORE;
            else
              b = ((x + h + z) & 3) == 0 ? BlockState::GREYSTONE : BlockState::GARAGE_CONCRETE;
          } else {
            b = BlockState::AIR;
            // Safety curb around boiler lava vat.
            if (!originBay && boilerLavaVat && h == 85 &&
                ((lx == 7 || lx == 12) && lz >= 7 && lz <= 12 || (lz == 7 || lz == 12) && lx >= 7 && lx <= 12)) {
              b = BlockState::CORRUGATED_METAL;
            }
            // Overhead copper heating pipes at h == 94.
            if (h == 94 && (lx == 7 || lz == 7))
              b = BlockState::COPPER_BLOCK;
          }
        } else if (h >= 95 && h <= 99) {
          // Slab between Boiler and Main Garage.
          if (h == 95 && (boilerLit || originBay) && lx >= 9 && lx <= 10 && lz >= 9 && lz <= 10)
            b = BlockState::FLUORESCENT_LIGHT;
          else
            b = BlockState::GARAGE_CONCRETE;
        } else if (h == 100) {
          // Main Garage floor.
          b = (lx == 0 || lz == 0) ? BlockState::GARAGE_CONCRETE : BlockState::GARAGE_FLOOR;
        } else if (h >= 101 && h <= 111) {
          // Main Garage level (11 blocks tall!).
          b = BlockState::AIR;

          // Corner support pillar.
          if (lx == 0 && lz == 0) {
            b = BlockState::GARAGE_CONCRETE;
          } else if (lx == 0) {
            // Wall along X border.
            if (wallXH < 45u) {
              if (h >= 110 || lz == 1 || lz == 19)
                b = BlockState::GARAGE_CONCRETE;
            } else if (wallXH < 75u) {
              // Corrugated roller-door bay divider (wide open roller door lz 6..13, h 101..107).
              const bool doorOpen = (lz >= 6 && lz <= 13 && h <= 107);
              if (!doorOpen)
                b = (h == 111) ? BlockState::GARAGE_CONCRETE : BlockState::CORRUGATED_METAL;
            } else {
              // Concrete wall with 4-wide doorway.
              const bool doorOpen = (lz >= 8 && lz <= 11 && h <= 104);
              if (!doorOpen)
                b = BlockState::GARAGE_CONCRETE;
            }
          } else if (lz == 0) {
            // Wall along Z border.
            if (wallZH < 45u) {
              if (h >= 110 || lx == 1 || lx == 19)
                b = BlockState::GARAGE_CONCRETE;
            } else if (wallZH < 75u) {
              const bool doorOpen = (lx >= 6 && lx <= 13 && h <= 107);
              if (!doorOpen)
                b = (h == 111) ? BlockState::GARAGE_CONCRETE : BlockState::CORRUGATED_METAL;
            } else {
              const bool doorOpen = (lx >= 8 && lx <= 11 && h <= 104);
              if (!doorOpen)
                b = BlockState::GARAGE_CONCRETE;
            }
          } else {
            // Overhead beams & pipes at h == 111.
            if (h == 111) {
              if (pipeX && lx == 3)
                b = BlockState::COPPER_BLOCK;
              else if (pipeZ && lz == 3)
                b = BlockState::CORRUGATED_METAL;
            }

            // Interior props (keep central 6..13 walkway clear for easy navigation & portal placement).
            const bool nearStair = (hasBoilerStairs && lx >= 14 && lx <= 18 && lz >= 2 && lz <= 19) ||
                                   (hasMezzStairs && lx >= 2 && lx <= 6 && lz >= 3 && lz <= 18);
            if (!nearStair && !originBay) {
              // Cardboard box pile in corner (2..4, 2..4)
              if (lx >= 2 && lx <= 4 && lz >= 2 && lz <= 4) {
                const int maxStack = static_cast<int>(hash(x, 701, z, gSeed) % 4u); // 0..3
                if (h <= 100 + maxStack)
                  b = BlockState::CARDBOARD_BOX;
              }
              // Second cardboard stack in opposite corner (15..17, 15..17)
              if (b == BlockState::AIR && lx >= 15 && lx <= 17 && lz >= 15 && lz <= 17) {
                const int maxStack = static_cast<int>(hash(x, 702, z, gSeed) % 3u); // 0..2
                if (h <= 100 + maxStack)
                  b = BlockState::CARDBOARD_BOX;
              }
              // Iconic Washing Machine row (where Ballefar contemplates life)
              if (b == BlockState::AIR && hasWashers && lx == 2 && lz >= 8 && lz <= 10) {
                if (h == 101)
                  b = BlockState::WASHING_MACHINE;
                else if (h == 103)
                  b = BlockState::PLANKS; // laundry shelf overhead
              }
              // Oil drum cluster
              if (b == BlockState::AIR && hasDrums && lx >= 16 && lx <= 17 && lz >= 3 && lz <= 4) {
                const int stackH = ((lx + lz + static_cast<int>(cellH)) & 1) ? 2 : 1;
                if (h <= 100 + stackH)
                  b = BlockState::OIL_DRUM;
              }
              // Dad workbench alcove (real usable Crafting Table + Furnace!)
              if (b == BlockState::AIR && hasWorkbench && lx == 17 && lz >= 9 && lz <= 11) {
                if (h == 101) {
                  if (lz == 9)
                    b = BlockState::CRAFTING_TABLE;
                  else if (lz == 10)
                    b = BlockState::FURNACE;
                  else
                    b = BlockState::PLANKS;
                } else if (h == 102 && lz == 11) {
                  b = BlockState::TORCH;
                }
              }
            }
            // In origin bay (0,0), place one welcoming washing machine + cardboard box + workbench off to the side!
            if (originBay) {
              if (h == 101 && lx == 3 && lz == 10)
                b = BlockState::WASHING_MACHINE;
              else if (h == 101 && lx == 3 && lz == 11)
                b = BlockState::WASHING_MACHINE;
              else if (h <= 102 && lx == 16 && lz == 16)
                b = BlockState::CARDBOARD_BOX;
              else if (h == 101 && lx == 16 && lz == 15)
                b = BlockState::CARDBOARD_BOX;
              else if (h == 101 && lx == 16 && lz == 4)
                b = BlockState::OIL_DRUM;
              else if (h == 101 && lx == 17 && lz == 9)
                b = BlockState::CRAFTING_TABLE;
              else if (h == 101 && lx == 17 && lz == 10)
                b = BlockState::FURNACE;
            }
          }
        } else if (h == 112 || h == 113) {
          // Ceiling of Main Garage (flush-mounted Fluorescent Lights!).
          const bool inFixtureA = (lx >= 5 && lx <= 6 && lz >= 9 && lz <= 10);
          const bool inFixtureB = (lx >= 13 && lx <= 14 && lz >= 9 && lz <= 10);
          if (h == 112 && ((inFixtureA && (lightAOn || originBay)) || (inFixtureB && (lightBOn || originBay))))
            b = BlockState::FLUORESCENT_LIGHT;
          else
            b = BlockState::GARAGE_CONCRETE;
        } else if (h == 114) {
          // Upper Storage Mezzanine floor.
          b = (lx >= 5 && lx <= 15 && lz >= 5 && lz <= 15) ? BlockState::PLANKS : BlockState::GARAGE_CONCRETE;
        } else if (h >= 115 && h <= 122) {
          // Upper Storage Mezzanine loft (cramped attic storage with cardboard stacks & railings).
          const bool inAisle = (lx >= 6 && lx <= 14) || (lz >= 6 && lz <= 14);
          if (!inAisle) {
            if (lx == 0 || lz == 0)
              b = BlockState::GARAGE_CONCRETE;
            else if (h <= 115 + static_cast<int>(hash(x, 808, z, gSeed) % 4u)) {
              const uint32_t pick = hash(x, 809, z, gSeed) % 10u;
              b = (pick < 6u) ? BlockState::CARDBOARD_BOX
                              : (pick == 6u ? BlockState::HAY_BALE
                                            : (pick == 7u ? BlockState::WOOL_WHITE : BlockState::OIL_DRUM));
            }
          } else {
            b = BlockState::AIR;
            if (h == 115 && lx == 6 && lz == 6 && ((cellH >> 10) & 1u))
              b = BlockState::TORCH;
          }
        } else if (h == 123) {
          if ((mezzLit || originBay) && lx >= 9 && lx <= 10 && lz >= 9 && lz <= 10)
            b = BlockState::FLUORESCENT_LIGHT;
          else
            b = BlockState::GARAGE_CONCRETE;
        } else if (h >= 124 && h <= 148) {
          // Thick concrete + deepslate ceiling roof blocking all sky light.
          b = (h < 134) ? BlockState::GARAGE_CONCRETE : BlockState::GREYSTONE;
        } else if (h >= 149 && h <= 151) {
          b = BlockState::BEDROCK;
        } else {
          b = BlockState::AIR;
        }

        // --- Carve & stamp clean stairwells between levels ---
        if (hasBoilerStairs && lx >= 15 && lx <= 16 && lz >= 3 && lz <= 18) {
          const int stepH = 85 + (lz - 3); // 85..100
          if (h == stepH)
            b = BlockState::GARAGE_CONCRETE;
          else if (h > stepH && h <= std::min(109, stepH + 4))
            b = BlockState::AIR;
        }
        if (hasMezzStairs && lx >= 3 && lx <= 4 && lz >= 4 && lz <= 17) {
          const int stepH = 101 + (lz - 4); // 101..114
          if (h == stepH)
            b = BlockState::GARAGE_CONCRETE;
          else if (h > stepH && h <= std::min(121, stepH + 4))
            b = BlockState::AIR;
        }

        col[y] = b;
      }
    }
  }

  generateMicros += static_cast<uint64_t>(
      std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - start).count());
  generateCount++;
  return data;
}

std::shared_ptr<ChunkData> WorldGenerator::generate(int chunkX, int chunkZ) const {
  if (dimension == Dimension::BallefarGarage)
    return generateGarage(chunkX, chunkZ);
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

  // --- 2b. Caves: cheese caverns + spaghetti tunnels from a finer world-aligned lattice. Raw noise
  // values are interpolated; abs/thresholds are applied per block so tunnels stay round.
  {
    const int cnx0 = floorDiv(x0, CAVE_CELL) * CAVE_CELL, cnz0 = floorDiv(z0, CAVE_CELL) * CAVE_CELL;
    const int cnx = floorDiv(x0 + WORK - 1 - cnx0, CAVE_CELL) + 2, cnz = floorDiv(z0 + WORK - 1 - cnz0, CAVE_CELL) + 2;
    std::vector<glm::vec4> caveNodes(static_cast<size_t>(cnx) * cnz * CAVE_NODES_Y);
    for (int ix = 0; ix < cnx; ix++)
      for (int iz = 0; iz < cnz; iz++)
        for (int k = 0; k < CAVE_NODES_Y; k++) {
          const float fx = static_cast<float>(cnx0 + ix * CAVE_CELL), fz = static_cast<float>(cnz0 + iz * CAVE_CELL);
          const float fy = static_cast<float>(k * CAVE_CELL);
          caveNodes[(static_cast<size_t>(ix) * cnz + iz) * CAVE_NODES_Y + k] = {
              cheeseNoise.GetNoise(fx, fy * 1.6f, fz), spaghettiNoiseA.GetNoise(fx, fy * 1.3f, fz),
              spaghettiNoiseB.GetNoise(fx, fy * 1.3f, fz), bigCaveNoise.GetNoise(fx, fy * 2.4f, fz)};
        }

    std::array<glm::vec4, CAVE_NODES_Y> col{};
    for (int lx = 0; lx < WORK; lx++) {
      for (int lz = 0; lz < WORK; lz++) {
        const int x = x0 + lx, z = z0 + lz;
        const int top = topHeight[lx * WORK + lz];
        const bool dry = top > SEA_LEVEL + 1;
        // Most caves stay well below the surface; rare entrances open them to the sky.
        const bool entrance =
            dry && caveEntranceNoise.GetNoise(static_cast<float>(x), static_cast<float>(z)) > 0.55f;
        const int ceiling = entrance ? top + 1 : top - (dry ? 8 : 12);

        const int ix = floorDiv(x - cnx0, CAVE_CELL), iz = floorDiv(z - cnz0, CAVE_CELL);
        const float tx = static_cast<float>(x - cnx0 - ix * CAVE_CELL) / CAVE_CELL;
        const float tz = static_cast<float>(z - cnz0 - iz * CAVE_CELL) / CAVE_CELL;
        for (int k = 0; k < CAVE_NODES_Y; k++) {
          auto node = [&](int dx, int dz) {
            return caveNodes[(static_cast<size_t>(ix + dx) * cnz + (iz + dz)) * CAVE_NODES_Y + k];
          };
          col[k] = glm::mix(glm::mix(node(0, 0), node(1, 0), tx), glm::mix(node(0, 1), node(1, 1), tx), tz);
        }
        BlockState *blocks = column(lx, lz);
        for (int y = 0; y < CHUNK_SIZE_Y; y++) {
          const int height = CHUNK_SIZE_Y - y;
          if (height <= 4 || height >= ceiling || blocks[y] != BlockState::STONE)
            continue;
          const int k = height / CAVE_CELL;
          const float t = static_cast<float>(height - k * CAVE_CELL) / CAVE_CELL;
          const glm::vec4 v = k + 1 < CAVE_NODES_Y ? glm::mix(col[k], col[k + 1], t) : col[k];
          // Caverns get rarer towards the surface; tunnels are everywhere below it.
          const float cheeseThreshold = 0.62f + 0.12f * clamp01(static_cast<float>(height - 40) / 80.f);
          const bool cheese = v.x > cheeseThreshold;
          const bool spaghetti = std::max(std::abs(v.y), std::abs(v.z)) < 0.07f;
          // Big caverns: wide, flattened (vertically squashed noise), between heights 12 and 70,
          // fading out towards both ends.
          const float bigFade = std::min(clamp01(static_cast<float>(height - 12) / 10.f),
                                         clamp01(static_cast<float>(70 - height) / 18.f));
          const bool big = v.w > 0.62f - 0.22f * bigFade && bigFade > 0.f;
          if (cheese || spaghetti || big)
            blocks[y] = CAVE_AIR;
        }
      }
    }
  }

  // --- 2c. Ravines: canyons along the zero line of a 2D noise (where a mask allows them), ~15-18
  // blocks wide at the top, 35-55 deep below the surface, V-shaped near the bottom, slightly
  // wobbly walls. Only in lowlands and hills: they narrow away between surface heights 135 and
  // 155, so they end at mountain slopes instead of slicing through peaks.
  for (int lx = 0; lx < WORK; lx++) {
    for (int lz = 0; lz < WORK; lz++) {
      const int x = x0 + lx, z = z0 + lz;
      const float fx = static_cast<float>(x), fz = static_cast<float>(z);
      const float mask = ravineMaskNoise.GetNoise(fx, fz);
      if (mask < 0.3f)
        continue;
      const int top = topHeight[lx * WORK + lz];
      if (top <= SEA_LEVEL + 2)
        continue; // not under water (it would leave walls of water)
      const float n = std::abs(ravineNoise.GetNoise(fx, fz));
      const float width = 0.08f * clamp01((mask - 0.3f) / 0.15f) // fades in at the mask edge
                          * (1.f - smoothstep(135.f, 155.f, static_cast<float>(top))); // not in mountains
      if (n >= width)
        continue;
      const int depth = 45 + static_cast<int>(ravineDepthNoise.GetNoise(fx, fz) * 10.f);
      const int bottom = std::max(top - depth, LAVA_LEVEL + 2);
      BlockState *blocks = column(lx, lz);
      for (int height = bottom; height <= top; height++) {
        const float t = static_cast<float>(height - bottom) / static_cast<float>(std::max(top - bottom, 1));
        const float wobble = 0.004f * ravineDepthNoise.GetNoise(fx * 3.f, static_cast<float>(height) * 3.f, fz * 3.f);
        const float halfWidth = width * (0.3f + 0.7f * smoothstep01(clamp01(t / 0.25f))) + wobble;
        BlockState &b = blocks[CHUNK_SIZE_Y - height];
        if (n < halfWidth && b != BlockState::WATER && b != BlockState::AIR)
          b = CAVE_AIR;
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
        if (state == CAVE_AIR)
          continue; // cave floors aren't surfaces (no grass underground)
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
            else if ((biome == Biome::River || height >= SEA_LEVEL - 8) && sn < -0.25f)
              out = BlockState::CLAY;
            else
              out = (biome == Biome::DeepOcean || sn > 0.4f) ? BlockState::GRAVEL : BlockState::SAND;
          }
        } else if (biome == Biome::Badlands && height > SEA_LEVEL - 8) {
          out = depth == 0 && !steep ? BlockState::RED_SAND : badlandsBand(height, seed);
        } else if (biome == Biome::Desert || biome == Biome::Beach || biome == Biome::River) {
          if (depth < 4)
            out = BlockState::SAND;
          else if (biome == Biome::Desert && depth < 8)
            out = BlockState::SANDSTONE;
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

  // Cave air becomes real air, or lava deep down.
  for (BlockState &state : work) {
    if (state == CAVE_AIR)
      state = BlockState::AIR;
  }
  for (int lx = 0; lx < WORK; lx++)
    for (int lz = 0; lz < WORK; lz++) {
      BlockState *blocks = column(lx, lz);
      const int x = x0 + lx, z = z0 + lz;
      for (int height = 5; height <= LAVA_LEVEL; height++)
        if (blocks[CHUNK_SIZE_Y - height] == BlockState::AIR)
          blocks[CHUNK_SIZE_Y - height] = BlockState::LAVA;
      // Unbreakable bedrock floor (solid at bottom layer, jagged heights 2..4).
      blocks[CHUNK_SIZE_Y - 1] = BlockState::BEDROCK;
      for (int height = 2; height <= 4; height++) {
        if ((hash(x, height, z, seed + 555) % 4u) < static_cast<uint32_t>(5 - height))
          blocks[CHUNK_SIZE_Y - height] = BlockState::BEDROCK;
      }
    }

  // --- 3b. Ore veins: one candidate per world-aligned 8x8x8 cell, radius <= 2 (within the margin,
  // so border-consistent), replacing only host rock, in global cell order.
  {
    const int ocx0 = floorDiv(x0, ORE_CELL), ocx1 = floorDiv(x0 + WORK - 1, ORE_CELL);
    const int ocz0 = floorDiv(z0, ORE_CELL), ocz1 = floorDiv(z0 + WORK - 1, ORE_CELL);
    for (int ocx = ocx0; ocx <= ocx1; ocx++)
      for (int ocz = ocz0; ocz <= ocz1; ocz++)
        for (int ocy = 0; ocy < CHUNK_SIZE_Y / ORE_CELL; ocy++) {
          uint32_t h = hash(ocx * 31 + ocy, 1777, ocz, seed);
          const int vx = ocx * ORE_CELL + static_cast<int>(h % ORE_CELL);
          const int vz = ocz * ORE_CELL + static_cast<int>((h >> 4) % ORE_CELL);
          const int vh = ocy * ORE_CELL + static_cast<int>((h >> 8) % ORE_CELL);
          const int lx = vx - x0, lz = vz - z0;
          if (lx < 1 || lz < 1 || lx >= WORK - 1 || lz >= WORK - 1 || vh < 5)
            continue;
          const BlockState ore = chooseOre(static_cast<float>((h >> 12) & 1023) / 1024.f, vh,
                                           columns[lx * WORK + lz].biome);
          if (ore == BlockState::AIR)
            continue;
          const int size = 3 + static_cast<int>((h >> 22) % 6); // blocks in the vein
          int px = lx, ph = vh, pz = lz;
          for (int i = 0; i < size; i++) {
            if (px >= 0 && pz >= 0 && px < WORK && pz < WORK && ph > 4 && ph < CHUNK_SIZE_Y) {
              BlockState &target = column(px, pz)[CHUNK_SIZE_Y - ph];
              if (oreHost(target, ore))
                target = ore;
            }
            h = h * 1664525u + 1013904223u; // random walk, staying within 2 of the centre
            px = std::clamp(px + static_cast<int>((h >> 16) % 3) - 1, lx - 2, lx + 2);
            ph = std::clamp(ph + static_cast<int>((h >> 20) % 3) - 1, vh - 2, vh + 2);
            pz = std::clamp(pz + static_cast<int>((h >> 24) % 3) - 1, lz - 2, lz + 2);
          }
        }
  }

  // --- 3c. Mineshafts (see mineshaftLayout). Corridors replace whatever is there (except
  // fluids), keep >= 5 blocks of ground above them, bridge gaps with planks, and have log/plank
  // supports every 4 blocks with the odd torch. Applied in global region/segment order.
  {
    const int rx0 = floorDiv(x0 - MINE_REACH - 130, MINE_REGION), rx1 = floorDiv(x0 + WORK + MINE_REACH, MINE_REGION);
    const int rz0 = floorDiv(z0 - MINE_REACH - 130, MINE_REGION), rz1 = floorDiv(z0 + WORK + MINE_REACH, MINE_REGION);
    for (int rx = rx0; rx <= rx1; rx++) {
      for (int rz = rz0; rz <= rz1; rz++) {
        for (const MineSegment &s : mineshaftLayout(rx, rz, seed)) {
          // World box of the segment (x, z inclusive) and its height range.
          int bx0, bx1, bz0, bz1, hTop;
          if (s.axis == -1) {
            bx0 = s.a0 - 3, bx1 = s.a0 + 3, bz0 = s.c - 3, bz1 = s.c + 3, hTop = s.h + 3;
          } else if (s.axis == 0) {
            bx0 = s.a0, bx1 = s.a1, bz0 = s.c - 1, bz1 = s.c + 1, hTop = s.h + 2;
          } else {
            bx0 = s.c - 1, bx1 = s.c + 1, bz0 = s.a0, bz1 = s.a1, hTop = s.h + 2;
          }
          for (int x = std::max(bx0, x0); x <= std::min(bx1, x0 + WORK - 1); x++) {
            for (int z = std::max(bz0, z0); z <= std::min(bz1, z0 + WORK - 1); z++) {
              const int lx = x - x0, lz = z - z0;
              if (hTop + 5 > topHeight[lx * WORK + lz])
                continue; // too close to the surface
              BlockState *blocks = column(lx, lz);
              const int along = s.axis == 0 ? x : z;
              const int across = s.axis == 0 ? z - s.c : x - s.c;
              const bool support = s.axis != -1 && ((along % 4) + 4) % 4 == 0;
              for (int height = s.h - 1; height <= hTop; height++) {
                BlockState &b = blocks[CHUNK_SIZE_Y - height];
                if (isFluid(b) || b == BlockState::LAVA)
                  continue;
                if (height == s.h - 1) { // floor: bridge gaps (dirt in the hub)
                  if (s.axis == -1)
                    b = BlockState::DIRT;
                  else if (!blockProperties(b).solid)
                    b = BlockState::PLANKS;
                } else if (support && height == hTop) {
                  b = BlockState::PLANKS; // beam
                } else if (support && across != 0) {
                  b = BlockState::LOG; // posts
                } else if (s.axis != -1 && height == s.h && across == -1 && ((along % 4) + 4) % 4 == 2 &&
                           hash(x, height, z, seed) % 6 == 0) {
                  b = BlockState::TORCH;
                } else {
                  b = BlockState::AIR;
                }
              }
            }
          }
        }
      }
    }
  }

  // --- 4. Plants (per column) and features (trees etc., possibly crossing chunk borders).
  // Ground = topmost solid block of each column, found before anything is placed, so all
  // decisions depend only on terrain (identical in every chunk that sees the column).
  std::vector<int> groundY(static_cast<size_t>(WORK) * WORK, -1);
  for (int lx = 0; lx < WORK; lx++) {
    for (int lz = 0; lz < WORK; lz++) {
      const BlockState *blocks = column(lx, lz);
      for (int y = 1; y < CHUNK_SIZE_Y; y++) {
        if (blocks[y] != BlockState::AIR && blocks[y] != BlockState::WATER) {
          if (blocks[y - 1] == BlockState::AIR && !isFluid(blocks[y]) && blocks[y] != BlockState::ICE)
            groundY[lx * WORK + lz] = y;
          break;
        }
      }
    }
  }

  for (int lx = 0; lx < WORK; lx++) {
    for (int lz = 0; lz < WORK; lz++) {
      const int y = groundY[lx * WORK + lz];
      if (y < 1)
        continue;
      const int x = x0 + lx, z = z0 + lz;
      BlockState *blocks = column(lx, lz);
      const float patch = random01(floorDiv(x, 12), floorDiv(z, 12), 3, seed); // same per 12x12 patch
      const BlockState plant = choosePlant(columns[lx * WORK + lz].biome, blocks[y], random01(x, z, 1, seed), patch,
                                           random01(x, z, 2, seed));
      if (plant != BlockState::AIR)
        blocks[y - 1] = plant;
    }
  }

  FeatureCanvas canvas{work.data(), WORK};
  const int cellX0 = floorDiv(x0, FEATURE_CELL), cellX1 = floorDiv(x0 + WORK - 1, FEATURE_CELL);
  const int cellZ0 = floorDiv(z0, FEATURE_CELL), cellZ1 = floorDiv(z0 + WORK - 1, FEATURE_CELL);
  for (int cx = cellX0; cx <= cellX1; cx++) { // global cell order: same in every chunk
    for (int cz = cellZ0; cz <= cellZ1; cz++) {
      const uint32_t h = hash(cx, 911, cz, seed);
      const int x = cx * FEATURE_CELL + static_cast<int>(h % FEATURE_CELL);
      const int z = cz * FEATURE_CELL + static_cast<int>((h >> 8) % FEATURE_CELL);
      const int lx = x - x0, lz = z - z0;
      if (lx < MARGIN - FEATURE_MARGIN || lz < MARGIN - FEATURE_MARGIN || lx >= WORK - (MARGIN - FEATURE_MARGIN) ||
          lz >= WORK - (MARGIN - FEATURE_MARGIN))
        continue; // origins in the outermost ring are never needed (and lack slope data)
      const int y = groundY[lx * WORK + lz];
      if (y < 1)
        continue;
      const int ground = CHUNK_SIZE_Y - y;
      if (ground <= SEA_LEVEL)
        continue;
      const Feature feature = chooseFeature(columns[lx * WORK + lz].biome, column(lx, lz)[y], ground,
                                            random01(x, z, 4, seed), random01(x, z, 5, seed));
      if (feature != Feature::None)
        stampFeature(canvas, feature, lx, ground, lz, hash(x, 6, z, seed));
    }
  }

  // --- 4b. Cave lights: glowing crystal clusters on cave walls/ceilings/floors and glow mushrooms
  // on cave floors, at least 8 blocks below the ground. Decisions only look at terrain (crystals
  // count as air), so clusters overlapping each other or a chunk border come out the same in
  // every chunk; clusters have radius <= 2, within the work margin.
  {
    auto solidRock = [](BlockState s) {
      return s != BlockState::LAVA && s != BlockState::GLOW_CRYSTAL && blockProperties(s).layer == RenderLayer::Solid;
    };
    auto open = [](BlockState s) { return s == BlockState::AIR || s == BlockState::GLOW_CRYSTAL; };
    auto deepEnough = [&](int lx, int lz, int y) {
      const int ground = groundY[lx * WORK + lz];
      return ground >= 0 && y > ground + 8 && CHUNK_SIZE_Y - y > LAVA_LEVEL + 1;
    };
    // A cell where a crystal can grow: open, deep, and touching rock.
    auto attachable = [&](int lx, int y, int lz) {
      if (lx < 1 || lz < 1 || lx >= WORK - 1 || lz >= WORK - 1 || y < 1 || y >= CHUNK_SIZE_Y - 1)
        return false;
      if (!open(column(lx, lz)[y]) || !deepEnough(lx, lz, y))
        return false;
      return solidRock(column(lx, lz)[y - 1]) || solidRock(column(lx, lz)[y + 1]) ||
             solidRock(column(lx - 1, lz)[y]) || solidRock(column(lx + 1, lz)[y]) ||
             solidRock(column(lx, lz - 1)[y]) || solidRock(column(lx, lz + 1)[y]);
    };
    constexpr int CRYSTAL_CELL = 9, CRYSTAL_CELL_Y = 10;
    const int ccx0 = floorDiv(x0, CRYSTAL_CELL), ccx1 = floorDiv(x0 + WORK - 1, CRYSTAL_CELL);
    const int ccz0 = floorDiv(z0, CRYSTAL_CELL), ccz1 = floorDiv(z0 + WORK - 1, CRYSTAL_CELL);
    for (int ccx = ccx0; ccx <= ccx1; ccx++)
      for (int ccz = ccz0; ccz <= ccz1; ccz++)
        for (int ccy = 0; ccy < CHUNK_SIZE_Y / CRYSTAL_CELL_Y; ccy++) {
          uint32_t h = hash(ccx * 17 + ccy, 4243, ccz, seed);
          if ((h & 255) > 110)
            continue; // ~43% of cells try
          const int lx = ccx * CRYSTAL_CELL + static_cast<int>((h >> 8) % CRYSTAL_CELL) - x0;
          const int lz = ccz * CRYSTAL_CELL + static_cast<int>((h >> 12) % CRYSTAL_CELL) - z0;
          const int y = ccy * CRYSTAL_CELL_Y + static_cast<int>((h >> 16) % CRYSTAL_CELL_Y);
          if (!attachable(lx, y, lz))
            continue;
          column(lx, lz)[y] = BlockState::GLOW_CRYSTAL;
          const int size = 2 + static_cast<int>((h >> 24) % 6);
          int px = lx, py = y, pz = lz;
          for (int i = 0; i < size; i++) {
            h = h * 1664525u + 1013904223u;
            px = std::clamp(px + static_cast<int>((h >> 16) % 3) - 1, lx - 2, lx + 2);
            py = std::clamp(py + static_cast<int>((h >> 20) % 3) - 1, y - 2, y + 2);
            pz = std::clamp(pz + static_cast<int>((h >> 24) % 3) - 1, lz - 2, lz + 2);
            if (attachable(px, py, pz))
              column(px, pz)[py] = BlockState::GLOW_CRYSTAL;
          }
        }
    for (int lx = 0; lx < WORK; lx++)
      for (int lz = 0; lz < WORK; lz++) {
        BlockState *blocks = column(lx, lz);
        for (int y = 1; y < CHUNK_SIZE_Y - 1; y++) {
          if (blocks[y] != BlockState::AIR || !solidRock(blocks[y + 1]) || !deepEnough(lx, lz, y))
            continue;
          if (random01(x0 + lx, (z0 + lz) * 263 + y * 7919, 7, seed) < 0.015f)
            blocks[y] = BlockState::GLOW_MUSHROOM;
        }
      }
  }

  // --- 5. Copy the chunk plus its one-block border into ChunkData.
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

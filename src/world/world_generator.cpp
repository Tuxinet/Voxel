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
constexpr int FEATURE_RADIUS = 7; // giant trees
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

bool isLeaves(BlockState s) {
  return s == BlockState::LEAVES || s == BlockState::AUTUMN_LEAVES || s == BlockState::SPRUCE_LEAVES;
}
bool isReplaceable(BlockState s) { return s == BlockState::AIR || isPlant(s); }

// Writes into the generator's work volume (heights measured upward). Priority rules make the
// result independent of stamping order between different features' blocks of different kinds:
// wood/caps overwrite air, plants and leaves; leaves only fill air or plants. Structures (ruins,
// wells) `force` their blocks; they're stamped in the same global cell order in every chunk.
struct FeatureCanvas {
  BlockState *volume;
  int size;
  BlockState *at(int lx, int height, int lz) {
    if (lx < 0 || lz < 0 || lx >= size || lz >= size || height < 1 || height > CHUNK_SIZE_Y)
      return nullptr;
    return &volume[(static_cast<size_t>(lx) * size + lz) * CHUNK_SIZE_Y + (CHUNK_SIZE_Y - height)];
  }
  void place(int lx, int height, int lz, BlockState state, bool solidPart) {
    BlockState *target = at(lx, height, lz);
    if (target && (isReplaceable(*target) || (solidPart && isLeaves(*target))))
      *target = state;
  }
  void wood(int lx, int h, int lz, BlockState s) { place(lx, h, lz, s, true); }
  void leaves(int lx, int h, int lz, BlockState s) { place(lx, h, lz, s, false); }
  void force(int lx, int h, int lz, BlockState s) {
    if (BlockState *target = at(lx, h, lz))
      *target = s;
  }
};

// Small deterministic dice for shape variation.
struct Dice {
  uint32_t state;
  int operator()(int range) {
    state = state * 1664525u + 1013904223u;
    return static_cast<int>((state >> 16) % static_cast<uint32_t>(range));
  }
};

// Leaf ellipsoid around (cx, cy, cz) (centres may be half-integers for 2x2 trunks) with a
// ragged edge.
void leafBlob(FeatureCanvas &c, float cx, int cy, float cz, float rx, float ry, BlockState leaf, Dice &roll) {
  const int iy = static_cast<int>(std::ceil(ry));
  for (int x = static_cast<int>(std::floor(cx - rx)); x <= static_cast<int>(std::ceil(cx + rx)); x++)
    for (int z = static_cast<int>(std::floor(cz - rx)); z <= static_cast<int>(std::ceil(cz + rx)); z++)
      for (int dy = -iy; dy <= iy; dy++) {
        const float fx = (static_cast<float>(x) - cx) / rx, fz = (static_cast<float>(z) - cz) / rx;
        const float fy = static_cast<float>(dy) / ry;
        const float d = fx * fx + fy * fy + fz * fz;
        if (d > 1.f || (d > 0.75f && roll(3) == 0))
          continue;
        c.leaves(x, cy + dy, z, leaf);
      }
}

// A 2x2 trunk (columns lx..lx+1, lz..lz+1) from a little below the ground (so it doesn't float
// on slopes) up to `top`.
void thickTrunk(FeatureCanvas &c, int lx, int ground, int lz, int top, BlockState log) {
  for (int dx = 0; dx <= 1; dx++)
    for (int dz = 0; dz <= 1; dz++)
      for (int h = ground - 2; h <= top; h++)
        c.wood(lx + dx, h, lz + dz, log);
}

enum class Feature {
  None,
  Oak,
  BigOak,
  Birch,
  Autumn,
  Spruce,
  Cactus,
  GiantMushroom,
  Boulder,
  // Landmarks and the newer biomes' plants.
  GiantOak,
  GiantAutumn,
  GiantSpruce,
  JungleTree,
  JungleGiant,
  JungleBush,
  SwampOak,
  Acacia,
  IceSpike,
  MossyBoulder,
  Ruins,
  DesertWell,
};

// Stamps a feature whose ground block is at height `ground` (it grows from ground + 1). Nothing
// reaches further than FEATURE_RADIUS from (lx, lz).
void stampFeature(FeatureCanvas &c, Feature feature, int lx, int ground, int lz, uint32_t seed) {
  Dice roll{seed};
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
  case Feature::Boulder:
  case Feature::MossyBoulder: {
    const bool mossy = feature == Feature::MossyBoulder;
    const int size = mossy ? 1 + roll(2) : 1;
    for (int dx = -size; dx <= size; dx++)
      for (int dz = -size; dz <= size; dz++)
        for (int dy = 0; dy <= size; dy++) {
          if (std::abs(dx) + std::abs(dz) + dy > size + 1)
            continue;
          BlockState rock = roll(2) ? BlockState::STONE : BlockState::GREYSTONE;
          if (mossy)
            rock = roll(3) ? BlockState::MOSSY_COBBLESTONE : BlockState::COBBLESTONE;
          c.wood(lx + dx, ground + dy, lz + dz, rock);
        }
    break;
  }
  case Feature::GiantOak:
  case Feature::GiantAutumn: {
    // 2x2 trunk with roots, four rising branches ending in leaf clumps, a big crown.
    const BlockState leaf = feature == Feature::GiantAutumn ? BlockState::AUTUMN_LEAVES : BlockState::LEAVES;
    const int top = ground + 12 + roll(5);
    thickTrunk(c, lx, ground, lz, top, BlockState::LOG);
    const int roots[4][2] = {{-1, roll(2)}, {2, roll(2)}, {roll(2), -1}, {roll(2), 2}};
    for (const auto &r : roots)
      for (int h = ground - 1; h <= ground + 1 + roll(2); h++)
        c.wood(lx + r[0], h, lz + r[1], BlockState::LOG);
    static constexpr int DIRS[8][2] = {{1, 0}, {1, 1}, {0, 1}, {-1, 1}, {-1, 0}, {-1, -1}, {0, -1}, {1, -1}};
    for (int i = 0; i < 4; i++) {
      const auto &d = DIRS[(i * 2 + roll(2)) % 8];
      const int start = top - 6 + roll(3);
      int bx = 0, bz = 0, bh = start;
      for (int k = 1; k <= 3; k++) {
        bx = (d[0] > 0 ? 1 : 0) + d[0] * k;
        bz = (d[1] > 0 ? 1 : 0) + d[1] * k;
        bh = start + k / 2;
        c.wood(lx + bx, bh, lz + bz, BlockState::LOG);
      }
      leafBlob(c, static_cast<float>(lx + bx), bh + 1, static_cast<float>(lz + bz), 2.5f, 1.8f, leaf, roll);
    }
    leafBlob(c, lx + 0.5f, top + 1, lz + 0.5f, 3.5f, 2.5f, leaf, roll);
    break;
  }
  case Feature::GiantSpruce: {
    const int top = ground + 18 + roll(8);
    for (int h = ground + 5; h <= top + 2; h++) {
      const int fromTop = top + 2 - h;
      float radius = std::min(5.f, 0.8f + static_cast<float>(fromTop) / 3.5f);
      if (fromTop % 3 == 0 && fromTop > 2)
        radius -= 1.2f; // tiers
      for (int dx = -6; dx <= 6; dx++)
        for (int dz = -6; dz <= 6; dz++) {
          const float fx = static_cast<float>(dx) - 0.5f, fz = static_cast<float>(dz) - 0.5f;
          if (fx * fx + fz * fz <= (radius + 0.3f) * (radius + 0.3f))
            c.leaves(lx + dx, h, lz + dz, BlockState::SPRUCE_LEAVES);
        }
    }
    thickTrunk(c, lx, ground, lz, top, BlockState::SPRUCE_LOG);
    break;
  }
  case Feature::JungleTree: {
    const int top = ground + 8 + roll(6);
    for (int h = ground + 1; h <= top; h++)
      c.wood(lx, h, lz, BlockState::LOG);
    leafBlob(c, static_cast<float>(lx), top, static_cast<float>(lz), 3.f, 2.f, BlockState::LEAVES, roll);
    for (int i = 0; i < 2; i++) { // leafy tufts along the trunk
      const int h = ground + 3 + roll(std::max(1, top - ground - 5));
      const int dx = roll(3) - 1, dz = roll(3) - 1;
      leafBlob(c, static_cast<float>(lx + dx), h, static_cast<float>(lz + dz), 1.5f, 1.f, BlockState::LEAVES, roll);
    }
    break;
  }
  case Feature::JungleGiant: {
    // Very tall 2x2 trunk with buttress roots, side branches with leaf platforms, a wide flat crown.
    const int top = ground + 18 + roll(9);
    thickTrunk(c, lx, ground, lz, top, BlockState::LOG);
    for (const auto &r : {std::pair{-1, 0}, std::pair{-1, 1}, std::pair{2, 0}, std::pair{2, 1}, std::pair{0, -1},
                          std::pair{1, -1}, std::pair{0, 2}, std::pair{1, 2}})
      for (int h = ground - 1; h <= ground + roll(4); h++)
        c.wood(lx + r.first, h, lz + r.second, BlockState::LOG);
    for (int i = 0; i < 3; i++) {
      const int h = top - 5 - roll(6);
      const int dir = roll(4);
      const int dx = dir == 0 ? 1 : (dir == 1 ? -1 : 0), dz = dir == 2 ? 1 : (dir == 3 ? -1 : 0);
      const int bx = lx + (dx > 0 ? 1 : 0) + dx * 2, bz = lz + (dz > 0 ? 1 : 0) + dz * 2;
      c.wood(bx - dx, h, bz - dz, BlockState::LOG);
      c.wood(bx, h + 1, bz, BlockState::LOG);
      leafBlob(c, static_cast<float>(bx), h + 2, static_cast<float>(bz), 3.f, 1.5f, BlockState::LEAVES, roll);
    }
    leafBlob(c, lx + 0.5f, top + 1, lz + 0.5f, 6.f, 2.2f, BlockState::LEAVES, roll);
    break;
  }
  case Feature::JungleBush:
    leafBlob(c, static_cast<float>(lx), ground + 1, static_cast<float>(lz), 2.2f, 1.3f, BlockState::LEAVES, roll);
    c.wood(lx, ground + 1, lz, BlockState::LOG);
    break;
  case Feature::SwampOak: {
    // Short oak with a flat, wide canopy and leaves hanging off its edge like moss.
    const int top = ground + 5 + roll(3);
    for (int dx = -3; dx <= 3; dx++)
      for (int dz = -3; dz <= 3; dz++) {
        const int d2 = dx * dx + dz * dz;
        if (d2 <= 10)
          c.leaves(lx + dx, top - 1, lz + dz, BlockState::LEAVES);
        if (d2 <= 5)
          c.leaves(lx + dx, top, lz + dz, BlockState::LEAVES);
        if (d2 >= 5 && d2 <= 10 && roll(3) == 0)
          for (int h = top - 2; h >= top - 1 - roll(4); h--)
            c.leaves(lx + dx, h, lz + dz, BlockState::LEAVES);
      }
    for (int h = ground + 1; h < top; h++)
      c.wood(lx, h, lz, BlockState::LOG);
    break;
  }
  case Feature::Acacia: {
    // Straight trunk, then leaning up and sideways to a flat umbrella canopy.
    static constexpr int DIRS[8][2] = {{1, 0}, {1, 1}, {0, 1}, {-1, 1}, {-1, 0}, {-1, -1}, {0, -1}, {1, -1}};
    const auto &d = DIRS[roll(8)];
    int x = lx, z = lz, h = ground;
    for (int i = 0, n = 2 + roll(2); i < n; i++)
      c.wood(x, ++h, z, BlockState::LOG);
    for (int i = 0, n = 2 + roll(2); i < n; i++) {
      x += d[0], z += d[1];
      c.wood(x, ++h, z, BlockState::LOG);
    }
    for (int dx = -3; dx <= 3; dx++)
      for (int dz = -3; dz <= 3; dz++) {
        if (std::abs(dx) + std::abs(dz) <= 4)
          c.leaves(x + dx, h + 1, z + dz, BlockState::LEAVES);
        if (std::abs(dx) + std::abs(dz) <= 2)
          c.leaves(x + dx, h + 2, z + dz, BlockState::LEAVES);
      }
    break;
  }
  case Feature::IceSpike: {
    // Mostly short; now and then a tall needle.
    const bool tall = roll(6) == 0;
    const int height = tall ? 18 + roll(14) : 5 + roll(8);
    const float baseRadius = tall ? 2.2f : 1.3f;
    for (int h = -1; h <= height; h++) {
      const float t = static_cast<float>(std::max(h, 0)) / static_cast<float>(height);
      const float radius = baseRadius * (1.f - t) + 0.45f;
      const int r = static_cast<int>(std::ceil(radius));
      for (int dx = -r; dx <= r; dx++)
        for (int dz = -r; dz <= r; dz++)
          if (static_cast<float>(dx * dx + dz * dz) <= radius * radius)
            c.wood(lx + dx, ground + h, lz + dz, BlockState::ICE);
    }
    break;
  }
  case Feature::Ruins: {
    // Remains of a small stone house: a cobble floor and broken walls, footings down to the ground.
    auto stone = [&]() {
      const int r = roll(10);
      return r < 5 ? BlockState::STONE_BRICKS : (r < 8 ? BlockState::MOSSY_COBBLESTONE : BlockState::COBBLESTONE);
    };
    const int door = roll(4);
    for (int dx = -4; dx <= 4; dx++)
      for (int dz = -4; dz <= 4; dz++) {
        const bool wall = std::abs(dx) == 4 || std::abs(dz) == 4;
        const bool doorway = (door == 0 && dx == 4 && std::abs(dz) <= 1) || (door == 1 && dx == -4 && std::abs(dz) <= 1) ||
                             (door == 2 && dz == 4 && std::abs(dx) <= 1) || (door == 3 && dz == -4 && std::abs(dx) <= 1);
        const bool corner = std::abs(dx) == 4 && std::abs(dz) == 4;
        for (int h = ground - 3; h < ground; h++) // footings
          if (BlockState *b = c.at(lx + dx, h, lz + dz); b && !blockProperties(*b).solid)
            c.force(lx + dx, h, lz + dz, BlockState::COBBLESTONE);
        c.force(lx + dx, ground, lz + dz, roll(3) ? BlockState::COBBLESTONE : BlockState::MOSSY_COBBLESTONE);
        const int height = wall ? (doorway ? 0 : (corner ? 3 + roll(3) : std::max(0, 4 - roll(5)))) : 0;
        for (int h = ground + 1; h <= ground + 5; h++) {
          if (h <= ground + height)
            c.force(lx + dx, h, lz + dz, stone());
          else if (BlockState *b = c.at(lx + dx, h, lz + dz); b && (isReplaceable(*b) || isLeaves(*b)))
            c.force(lx + dx, h, lz + dz, BlockState::AIR); // clear the inside
        }
      }
    c.force(lx + 2 - roll(5), ground + 1, lz + 2 - roll(5), BlockState::CRAFTING_TABLE);
    break;
  }
  case Feature::DesertWell: {
    // Sandstone basin with a water source, four posts and a roof.
    for (int dx = -2; dx <= 2; dx++)
      for (int dz = -2; dz <= 2; dz++) {
        c.force(lx + dx, ground, lz + dz, BlockState::SANDSTONE);
        for (int h = ground + 1; h <= ground + 4; h++)
          c.force(lx + dx, h, lz + dz, BlockState::AIR);
      }
    c.force(lx, ground, lz, BlockState::WATER);
    c.force(lx, ground - 1, lz, BlockState::SANDSTONE);
    for (int dx = -1; dx <= 1; dx++)
      for (int dz = -1; dz <= 1; dz++) {
        if (dx != 0 || dz != 0)
          c.force(lx + dx, ground + 1, lz + dz, BlockState::SANDSTONE); // rim
        if (dx != 0 && dz != 0)
          for (int h = ground + 2; h <= ground + 3; h++)
            c.force(lx + dx, h, lz + dz, BlockState::SANDSTONE); // posts
        c.force(lx + dx, ground + 4, lz + dz, BlockState::SANDSTONE); // roof
      }
    break;
  }
  case Feature::None:
    break;
  }
}

// What may grow at a candidate spot, by biome and ground block (Feature::None for nothing).
// `vegetation` (-1..1) makes clearings and thickets in forests and groves in the plains.
Feature chooseFeature(Biome biome, BlockState ground, int height, float chance, float variant, float vegetation) {
  const bool grassy = ground == BlockState::GRASS || ground == BlockState::SNOWY_GRASS;
  const float thick = 0.2f + 1.3f * smoothstep(-0.4f, 0.4f, vegetation); // 0.2 in clearings .. 1.5 in thickets
  switch (biome) {
  case Biome::Forest:
    if (grassy && chance < 0.006f)
      return Feature::GiantOak;
    if (grassy && chance < 0.55f * thick)
      return variant < 0.06f ? Feature::BigOak : (variant < 0.25f ? Feature::Birch : Feature::Oak);
    break;
  case Biome::BirchForest:
    if (grassy && chance < 0.5f * thick)
      return variant < 0.88f ? Feature::Birch : Feature::Oak;
    break;
  case Biome::AutumnForest:
    if (grassy && chance < 0.005f)
      return Feature::GiantAutumn;
    if (grassy && chance < 0.55f * thick)
      return variant < 0.7f ? Feature::Autumn : (variant < 0.85f ? Feature::Birch : Feature::Oak);
    break;
  case Biome::Taiga:
    if (grassy && chance < 0.012f)
      return Feature::GiantSpruce;
    if (grassy && chance < 0.55f * thick)
      return Feature::Spruce;
    if (chance > 0.965f && (grassy || ground == BlockState::STONE))
      return Feature::MossyBoulder;
    break;
  case Biome::Plains: {
    const float grove = smoothstep(0.3f, 0.5f, vegetation);
    if (grassy && chance < 0.012f + 0.45f * grove)
      return variant < 0.12f ? Feature::BigOak : (grove > 0.5f && variant > 0.8f ? Feature::Birch : Feature::Oak);
    if (grassy && chance > 0.988f)
      return Feature::Boulder;
    break;
  }
  case Biome::SnowyTundra:
    if (grassy && chance < 0.04f * thick)
      return Feature::Spruce;
    if (chance > 0.993f)
      return Feature::Boulder;
    break;
  case Biome::IceSpikes:
    if (ground == BlockState::SNOW && chance < 0.09f)
      return Feature::IceSpike;
    break;
  case Biome::Mountains:
    if (grassy && height < 150 && chance < 0.004f)
      return Feature::GiantSpruce;
    if (grassy && height < 165 && chance < 0.25f * thick)
      return Feature::Spruce;
    if (!grassy && ground == BlockState::STONE && chance < 0.03f)
      return Feature::Boulder;
    break;
  case Biome::Swamp:
    if (grassy && chance < 0.012f)
      return Feature::GiantMushroom;
    if (grassy && chance < 0.3f * thick)
      return Feature::SwampOak;
    break;
  case Biome::Jungle:
    if (grassy && chance < 0.05f)
      return Feature::JungleGiant;
    if (grassy && chance < 0.05f + 0.5f * thick)
      return variant < 0.55f ? Feature::JungleTree : Feature::JungleBush;
    if (grassy && chance < 0.3f + 0.5f * thick)
      return Feature::JungleBush;
    break;
  case Biome::Savanna:
    if (grassy && chance < 0.08f * thick)
      return Feature::Acacia;
    if (grassy && chance > 0.992f)
      return Feature::Boulder;
    break;
  case Biome::Desert:
    if (ground == BlockState::SAND && chance < 0.06f)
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

// Rare structures (checked first, flat ground required): ruins on most dry land, wells in deserts.
Feature chooseStructure(Biome biome, float r) {
  switch (biome) {
  case Biome::Desert:
    return r < 0.003f ? Feature::DesertWell : Feature::None;
  case Biome::Plains:
  case Biome::Forest:
  case Biome::BirchForest:
  case Biome::AutumnForest:
  case Biome::Taiga:
  case Biome::SnowyTundra:
  case Biome::Savanna:
  case Biome::Jungle:
    return r < 0.0008f ? Feature::Ruins : Feature::None;
  default:
    return Feature::None;
  }
}

// Ground cover for one column (grass, flowers, dead bushes...), or AIR.
BlockState choosePlant(Biome biome, BlockState ground, float r, float patch, float flowerPick, float vegetation) {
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
  case Biome::Plains: {
    if (!grassy)
      break;
    const float meadow = smoothstep(0.1f, 0.45f, -vegetation); // flower meadows away from the groves
    if (r < 0.04f + 0.3f * meadow)
      return flower();
    if (r < 0.05f + 0.3f * meadow && patch > 0.85f)
      return BlockState::WHEAT;
    if (r < 0.32f + 0.2f * meadow)
      return BlockState::TALL_GRASS;
    if (r < 0.45f + 0.2f * meadow)
      return BlockState::SHORT_GRASS;
    break;
  }
  case Biome::Forest:
  case Biome::BirchForest:
  case Biome::AutumnForest:
    if (!grassy)
      break;
    if (r < 0.02f + 0.06f * smoothstep(0.f, -0.4f, vegetation)) // more flowers in clearings
      return flower();
    if (r < 0.1f && r >= 0.08f)
      return biome == Biome::AutumnForest ? BlockState::MUSHROOM_BROWN : BlockState::MUSHROOM_RED;
    if (r < 0.2f)
      return BlockState::FERN;
    if (r < 0.38f)
      return BlockState::TALL_GRASS;
    break;
  case Biome::Taiga:
    if (!grassy) {
      if (ground == BlockState::STONE && r < 0.03f)
        return BlockState::MOSSY_PEBBLES;
      break;
    }
    if (r < 0.01f)
      return BlockState::MUSHROOM_BROWN;
    if (r < 0.2f)
      return BlockState::FERN;
    if (r < 0.32f)
      return BlockState::SHORT_GRASS;
    if (r < 0.34f)
      return BlockState::MOSSY_PEBBLES;
    break;
  case Biome::Swamp:
    if (!grassy)
      break;
    if (r < 0.012f)
      return BlockState::FLOWER_BLUE;
    if (r < 0.04f)
      return r < 0.026f ? BlockState::MUSHROOM_BROWN : BlockState::MUSHROOM_RED;
    if (r < 0.34f)
      return BlockState::TALL_GRASS;
    if (r < 0.5f)
      return BlockState::SHORT_GRASS;
    break;
  case Biome::Jungle:
    if (!grassy)
      break;
    if (r < 0.015f)
      return r < 0.008f ? BlockState::FLOWER_RED : BlockState::FLOWER_YELLOW;
    if (r < 0.28f)
      return BlockState::FERN;
    if (r < 0.6f)
      return BlockState::TALL_GRASS;
    break;
  case Biome::Savanna:
    if (!grassy)
      break;
    if (r < 0.005f)
      return BlockState::DEAD_BUSH;
    if (r < 0.25f)
      return BlockState::DRY_GRASS;
    if (r < 0.45f)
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
    if (grassy && r < 0.4f) // oasis
      return r < 0.05f ? BlockState::FLOWER_YELLOW : BlockState::TALL_GRASS;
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
  static constexpr const char *NAMES[] = {
      "Ocean",    "Deep ocean", "Beach",           "Plains", "Forest", "Birch forest", "Autumn forest",
      "Desert",   "Badlands",   "Snowy tundra",    "Mountains", "Mushroom fields", "River", "Taiga",
      "Swamp",    "Jungle",     "Savanna",         "Ice spikes", "Ballefars Garasje"};
  static_assert(std::size(NAMES) == static_cast<size_t>(Biome::Count));
  return NAMES[static_cast<int>(biome)];
}

glm::vec3 biomeMapColor(Biome biome) {
  static const glm::vec3 COLORS[] = {
      {0.16f, 0.30f, 0.80f}, {0.08f, 0.16f, 0.55f}, {0.90f, 0.85f, 0.60f}, {0.52f, 0.78f, 0.36f},
      {0.16f, 0.52f, 0.20f}, {0.45f, 0.68f, 0.40f}, {0.86f, 0.48f, 0.16f}, {0.94f, 0.86f, 0.52f},
      {0.78f, 0.36f, 0.20f}, {0.92f, 0.95f, 0.98f}, {0.52f, 0.52f, 0.54f}, {0.66f, 0.36f, 0.74f},
      {0.24f, 0.44f, 0.92f}, {0.18f, 0.38f, 0.30f}, {0.34f, 0.40f, 0.22f}, {0.08f, 0.62f, 0.10f},
      {0.74f, 0.70f, 0.34f}, {0.60f, 0.82f, 0.96f}, {0.36f, 0.38f, 0.37f}};
  static_assert(std::size(COLORS) == static_cast<size_t>(Biome::Count));
  return COLORS[static_cast<int>(biome)];
}

namespace {
constexpr int BIOME_COUNT = static_cast<int>(Biome::Count);
using BiomeWeights = std::array<float, BIOME_COUNT>;
float &weight(BiomeWeights &w, Biome b) { return w[static_cast<int>(b)]; }
float weight(const BiomeWeights &w, Biome b) { return w[static_cast<int>(b)]; }

// Lowland biome weights from temperature x humidity (and weirdness for variants): a partition of
// unity with soft borders. The terrain blends each biome's landform by these weights and biomeAt
// picks the largest, so a biome and its landform always match and borders blend smoothly.
//
//            dry                    mid            wet
//   cold     snowy tundra/ice spikes taiga          taiga
//   cool     plains                 birch forest   autumn forest
//   warm     plains                 forest         swamp
//   hot      desert/badlands        savanna        jungle
BiomeWeights lowlandWeights(const Climate &c) {
  auto up = [](float edge, float v) { return smoothstep(edge - 0.05f, edge + 0.05f, v); };
  const float T = c.temperature, H = c.humidity;
  const float cold = 1.f - up(-0.42f, T), cool = up(-0.42f, T) * (1.f - up(0.f, T));
  const float warm = up(0.f, T) * (1.f - up(0.38f, T)), hot = up(0.38f, T);
  const float dry = 1.f - up(-0.25f, H), mid = up(-0.25f, H) * (1.f - up(0.28f, H)), wet = up(0.28f, H);
  const float spikes = smoothstep(0.25f, 0.4f, c.weirdness);
  const float badlands = smoothstep(-0.02f, -0.15f, c.weirdness);
  BiomeWeights w{};
  weight(w, Biome::SnowyTundra) = cold * dry * (1.f - spikes);
  weight(w, Biome::IceSpikes) = cold * dry * spikes;
  weight(w, Biome::Taiga) = cold * (mid + wet);
  weight(w, Biome::Plains) = (cool + warm) * dry;
  weight(w, Biome::BirchForest) = cool * mid;
  weight(w, Biome::AutumnForest) = cool * wet;
  weight(w, Biome::Forest) = warm * mid;
  weight(w, Biome::Swamp) = warm * wet;
  weight(w, Biome::Desert) = hot * dry * (1.f - badlands);
  weight(w, Biome::Badlands) = hot * dry * badlands;
  weight(w, Biome::Savanna) = hot * mid;
  weight(w, Biome::Jungle) = hot * wet;
  return w;
}

// Mountain ranges: a region mask, only inland.
float mountainWeight(const Climate &c) {
  return smoothstep(0.28f, 0.48f, c.mountains) * smoothstep(-0.08f, 0.12f, c.continentalness);
}

// Terraces: flat steps of `step` blocks joined by steep risers (badlands mesas).
float terrace(float h, float step) {
  const float t = h / step;
  const float f = t - std::floor(t);
  return step * (std::floor(t) + smoothstep(0.7f, 1.f, f));
}

constexpr int LAKE_CELL = 160;    // at most one lake per 160x160 cell, kept inside it
constexpr float LAKE_RIM = 14.f;  // blocks beyond the shore over which terrain returns to normal
} // namespace

WorldGenerator::WorldGenerator(int seed, Dimension dimension)
    : seed{seed}, dimension{dimension}, settlementIndex{std::make_unique<SettlementIndex>(*this)} {
  configure(warpNoise, seed + 1, 0.004f, 2);
  configure(continentNoise, seed + 2, 0.00035f, 4, 0.5f);
  configure(erosionNoise, seed + 3, 0.0022f, 3);
  configure(peaksNoise, seed + 4, 0.0035f, 3);
  configure(hillsNoise, seed + 5, 0.012f, 3);
  // Climate noises: very low frequency and weak octaves so biomes form large regions you travel
  // through (a few thousand blocks across), warped below so borders aren't plain blobs.
  configure(temperatureNoise, seed + 6, 0.00035f, 2, 0.3f);
  configure(humidityNoise, seed + 7, 0.00035f, 2, 0.3f);
  configure(weirdnessNoise, seed + 8, 0.0005f, 2, 0.3f);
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
  configure(climateWarpNoise, seed + 23, 0.0012f, 2);
  configure(mountainNoise, seed + 24, 0.0006f, 2, 0.35f);
  configure(vegetationNoise, seed + 25, 0.008f, 2);
  configure(duneNoise, seed + 26, 0.011f, 1);
  configure(mesaNoise, seed + 27, 0.0045f, 3);
  configure(plateauNoise, seed + 28, 0.005f, 2);
  configure(swampNoise, seed + 29, 0.04f, 2);
  configure(detailNoise, seed + 30, 0.03f, 2);
  configure(lakeEdgeNoise, seed + 31, 0.05f, 1);
}

Climate WorldGenerator::climateAt(int x, int z) const {
  const float fx = static_cast<float>(x), fz = static_cast<float>(z);
  // Domain warp: bends continents and rivers so they don't look like plain noise blobs.
  const float wx = fx + warpNoise.GetNoise(fx, fz) * 60.f;
  const float wz = fz + warpNoise.GetNoise(fx + 1000.f, fz - 1000.f) * 60.f;
  // A much larger warp for the climate regions.
  const float cx = fx + climateWarpNoise.GetNoise(fx, fz) * 220.f;
  const float cz = fz + climateWarpNoise.GetNoise(fx - 3000.f, fz + 3000.f) * 220.f;

  Climate c{};
  c.continentalness = continentNoise.GetNoise(wx, wz);
  c.erosion = erosionNoise.GetNoise(wx, wz);
  const float ridge = 1.f - std::abs(peaksNoise.GetNoise(wx, wz));
  c.peaks = ridge * ridge;
  c.hills = hillsNoise.GetNoise(fx, fz);
  c.temperature = temperatureNoise.GetNoise(cx, cz);
  c.humidity = humidityNoise.GetNoise(cx, cz);
  c.weirdness = weirdnessNoise.GetNoise(cx, cz);
  c.river = std::abs(riverNoise.GetNoise(wx, wz));
  c.mountains = mountainNoise.GetNoise(cx, cz);
  c.vegetation = vegetationNoise.GetNoise(fx, fz);
  return c;
}

TerrainShape WorldGenerator::baseShapeAt(const Climate &c, int x, int z) const {
  TerrainShape s{};
  s.lakeEdge = 1e9f;
  s.lakeLevel = -1;
  s.settled = 0;
  const float fx = static_cast<float>(x), fz = static_cast<float>(z);
  const float C = c.continentalness;

  // Continents: deep ocean -> shelf -> coast -> gently rising inland. Most relief comes from the
  // biome landforms and mountain ranges below.
  const float continent = spline(C, {{-1.f, 40.f}, {-0.6f, 55.f}, {-0.38f, 82.f}, {-0.25f, 96.f}, {-0.16f, 100.5f},
                                     {-0.08f, 103.5f}, {0.1f, 106.f}, {0.5f, 111.f}, {1.f, 116.f}});
  const float inland = smoothstep(-0.14f, 0.08f, C); // landforms fade out towards the coast

  // Each lowland biome's landform: height offset above the continent + 3D noise strength.
  const BiomeWeights w = lowlandWeights(c);
  const float hills = c.hills;
  float offset = 0.f, amplitude = 0.f;
  for (int b = 0; b < BIOME_COUNT; b++) {
    if (w[b] < 1e-3f)
      continue;
    float off = 0.f, amp = 2.f;
    switch (static_cast<Biome>(b)) {
    case Biome::Plains: // wide, nearly flat open land
      off = 2.f + 3.f * hills;
      amp = 1.2f;
      break;
    case Biome::SnowyTundra:
    case Biome::IceSpikes: // flat frozen expanse
      off = 1.5f + 2.5f * hills;
      amp = 1.2f;
      break;
    case Biome::Forest:
      off = 5.f + 10.f * hills;
      amp = 3.5f;
      break;
    case Biome::BirchForest:
      off = 4.f + 7.f * hills;
      amp = 3.f;
      break;
    case Biome::AutumnForest: // hilly
      off = 9.f + 16.f * hills;
      amp = 4.5f;
      break;
    case Biome::Taiga: // rolling and rocky
      off = 8.f + 14.f * hills + 3.f * detailNoise.GetNoise(fx, fz);
      amp = 5.f;
      break;
    case Biome::Swamp: // handled below (not scaled by `inland`)
      continue;
    case Biome::Jungle: // tall bumpy hills
      off = 13.f + 20.f * hills + 5.f * detailNoise.GetNoise(fx, fz);
      amp = 7.f;
      break;
    case Biome::Savanna: { // grassland with steep-sided, flat-topped plateaus
      const float top = smoothstep(0.12f, 0.26f, plateauNoise.GetNoise(fx, fz));
      off = 5.f + 4.f * hills + 22.f * top;
      amp = 2.5f + 8.f * top * (1.f - top) * 4.f;
      break;
    }
    case Biome::Desert: { // dunes: sharp crests stretched across the wind
      const float crest = 1.f - std::abs(duneNoise.GetNoise(fx * 0.6f, fz * 1.5f));
      off = 3.f + 11.f * crest * crest * crest * (0.6f + 0.6f * hills);
      amp = 0.8f;
      break;
    }
    case Biome::Badlands: { // terraced mesas with banded cliffs; pillars and arches on the edges
      const float m = mesaNoise.GetNoise(fx, fz);
      const float top = smoothstep(-0.05f, 0.12f, m);
      off = terrace(6.f + 40.f * top + 10.f * smoothstep(0.25f, 0.4f, m), 7.f);
      amp = 4.f + 12.f * top * (1.f - top) * 4.f;
      break;
    }
    default:
      break;
    }
    offset += w[b] * off;
    amplitude += w[b] * amp;
  }
  const float swamp = weight(w, Biome::Swamp);
  float base = continent + inland * offset;
  amplitude = 1.5f + inland * (amplitude - 1.5f * (1.f - swamp));
  // Swamps: pulled down to the water table, shallow pools between soggy islands.
  if (swamp > 0.f) {
    base += swamp * (static_cast<float>(SEA_LEVEL) + 0.3f + 2.2f * swampNoise.GetNoise(fx, fz) - continent);
    amplitude = mix(amplitude, 0.5f, swamp);
  }

  // Mountain ranges: ridged peaks where erosion is low, high rolling plateaus where it's high.
  const float mw = mountainWeight(c);
  if (mw > 0.f) {
    const float highland = smoothstep(-0.1f, 0.3f, c.erosion);
    const float mountainBase = continent + mix(38.f + 105.f * c.peaks, 44.f + 8.f * hills, highland);
    const float mountainAmp = 4.f + (1.f - highland) * (12.f + 22.f * c.peaks) + highland * 4.f;
    base = mix(base, mountainBase, mw);
    amplitude = mix(amplitude, mountainAmp, mw);
  }

  // Rivers: a wide valley around a channel carved below sea level (so it fills with water and
  // runs into the sea). In mountains this cuts canyons. The width varies slowly along the river
  // (x0.7..1.3): roughly 20-40 blocks of water in a 50-110 block valley.
  const float land = smoothstep(-0.25f, -0.12f, C);
  const float widthScale = 1.f + 0.3f * riverWidthNoise.GetNoise(fx, fz);
  const float valley = (1.f - smoothstep(0.f, 0.24f * widthScale, c.river)) * land;
  const float channel = (1.f - smoothstep(0.f, 0.095f * widthScale, c.river)) * land;
  const float riverBed = static_cast<float>(SEA_LEVEL) - 7.f;
  base = mix(base, std::min(base, riverBed + 6.f), valley);
  base = mix(base, riverBed, channel);
  amplitude *= 1.f - valley * 0.85f;
  s.riverness = channel;
  s.valley = valley;

  // Smooth asymptotic ceiling so tall peaks taper naturally instead of getting sliced flat.
  constexpr float SOFT_CEILING = 205.f;
  constexpr float CEILING_ROOM = 29.f; // asymptote at 234, leaving room for 3D spires below 248
  if (base > SOFT_CEILING)
    base = SOFT_CEILING + CEILING_ROOM * std::tanh((base - SOFT_CEILING) / CEILING_ROOM);
  s.baseHeight = base;
  s.amplitude = amplitude;
  return s;
}

WorldGenerator::Lake WorldGenerator::lakeInCell(int cellX, int cellZ) const {
  // Every column asks for its cell's lake, so remember the last few per thread.
  struct Entry {
    const WorldGenerator *generator = nullptr;
    int seed = 0, cellX = 0, cellZ = 0;
    Lake lake;
  };
  thread_local std::array<Entry, 8> cache{};
  thread_local size_t nextSlot = 0;
  for (const Entry &e : cache)
    if (e.generator == this && e.seed == seed && e.cellX == cellX && e.cellZ == cellZ)
      return e.lake;

  Lake lake{};
  [&] {
    const uint32_t h = hash(cellX, 4441, cellZ, seed);
    // Centre at least 50 blocks inside the cell: radius (<= 26 * 1.2) + rim stays in the cell.
    const int cx = cellX * LAKE_CELL + 50 + static_cast<int>(h % 61);
    const int cz = cellZ * LAKE_CELL + 50 + static_cast<int>((h >> 8) % 61);
    const float radius = 8.f + static_cast<float>((h >> 16) % 19);
    const float roll = static_cast<float>(h >> 24) / 256.f;

    const Climate climate = climateAt(cx, cz);
    const TerrainShape centre = baseShapeAt(climate, cx, cz);
    float chance = 0.f;
    switch (biomeAt(climate, centre)) {
    case Biome::Forest:
    case Biome::BirchForest:
    case Biome::AutumnForest:
    case Biome::Taiga:
      chance = 0.5f;
      break;
    case Biome::SnowyTundra:
      chance = 0.45f;
      break;
    case Biome::Plains:
    case Biome::Mountains:
    case Biome::IceSpikes:
      chance = 0.35f;
      break;
    case Biome::Savanna:
    case Biome::Jungle:
      chance = 0.25f;
      break;
    case Biome::Desert: // oases
      chance = 0.18f;
      break;
    default:
      break;
    }
    if (roll >= chance || centre.baseHeight < SEA_LEVEL + 4 || centre.valley > 0.02f || centre.amplitude > 10.f)
      return;
    // Needs fairly even ground around it; the water sits just below the lowest point of the ring.
    float lo = centre.baseHeight, hi = centre.baseHeight;
    for (int i = 0; i < 8; i++) {
      const float angle = static_cast<float>(i) * 0.785398f;
      const float d = radius * 1.2f + LAKE_RIM;
      const int px = cx + static_cast<int>(std::round(std::cos(angle) * d));
      const int pz = cz + static_cast<int>(std::round(std::sin(angle) * d));
      const TerrainShape p = baseShapeAt(climateAt(px, pz), px, pz);
      if (p.valley > 0.02f)
        return;
      lo = std::min(lo, p.baseHeight);
      hi = std::max(hi, p.baseHeight);
    }
    if (hi - lo > 22.f)
      return;
    const int level = static_cast<int>(std::floor(lo)) - 1;
    if (level <= SEA_LEVEL + 1)
      return;
    lake = {true, static_cast<float>(cx), static_cast<float>(cz), radius, level};
  }();
  cache[nextSlot] = {this, seed, cellX, cellZ, lake};
  nextSlot = (nextSlot + 1) % cache.size();
  return lake;
}

TerrainShape WorldGenerator::shapeAt(const Climate &c, int x, int z) const {
  TerrainShape s = naturalShapeAt(c, x, z);
  if (dimension != Dimension::Overworld)
    return s;
  const SettlementGrade g = settlementIndex->gradeAt(x, z, s);
  if (g.weight > 0.f) {
    s.baseHeight = mix(s.baseHeight, g.height, g.weight);
    s.amplitude *= 1.f - g.weight;
  }
  s.settled = g.settled;
  return s;
}

TerrainShape WorldGenerator::naturalShapeAt(const Climate &c, int x, int z) const {
  TerrainShape s = baseShapeAt(c, x, z);
  const Lake lake = lakeInCell(floorDiv(x, LAKE_CELL), floorDiv(z, LAKE_CELL));
  if (!lake.exists)
    return s;
  const float dx = static_cast<float>(x) - lake.cx, dz = static_cast<float>(z) - lake.cz;
  const float d = std::sqrt(dx * dx + dz * dz);
  if (d > lake.radius * 1.2f + LAKE_RIM)
    return s;
  // Wobbly shoreline; a bowl inside, a bank that rises to >= 2.5 above the water (so it holds),
  // and a blend back to the normal terrain over the rim. No 3D noise near the water.
  const float radius = lake.radius * (1.f + 0.2f * lakeEdgeNoise.GetNoise(static_cast<float>(x), static_cast<float>(z)));
  const float edge = d - radius;
  const float level = static_cast<float>(lake.level);
  const float bank = std::max(s.baseHeight, level + 2.5f);
  if (edge < 0.f) {
    const float e = d / radius;
    s.baseHeight = level - 1.f - (2.f + radius * 0.22f) * (1.f - e * e);
  } else if (edge < 4.f) {
    s.baseHeight = mix(level - 1.f, bank, smoothstep(0.f, 4.f, edge));
  } else {
    s.baseHeight = mix(bank, s.baseHeight, smoothstep(4.f, LAKE_RIM, edge));
  }
  s.amplitude *= smoothstep(2.f, LAKE_RIM, edge);
  s.lakeEdge = edge;
  s.lakeLevel = lake.level;
  return s;
}

Biome WorldGenerator::biomeAt(const Climate &c, const TerrainShape &s) const {
  if (s.riverness > 0.5f)
    return Biome::River;
  const BiomeWeights w = lowlandWeights(c);
  // Swamps sit at the water table: their pools aren't ocean.
  const bool swamp = weight(w, Biome::Swamp) > 0.5f && c.continentalness > -0.16f;
  if (!swamp) {
    if (s.baseHeight < SEA_LEVEL - 25)
      return Biome::DeepOcean;
    if (s.baseHeight < SEA_LEVEL - 1 && s.lakeEdge > 0.f)
      return Biome::Ocean;
    if (s.baseHeight < SEA_LEVEL + 2.5f && c.continentalness < -0.08f)
      return Biome::Beach;
  }
  if (mountainWeight(c) > 0.5f)
    return Biome::Mountains;
  if (c.weirdness > 0.58f && c.continentalness < 0.12f && c.temperature > -0.3f)
    return Biome::MushroomFields;
  int best = static_cast<int>(Biome::Plains);
  for (int b = 0; b < BIOME_COUNT; b++)
    if (w[b] > w[best])
      best = b;
  return static_cast<Biome>(best);
}

glm::vec3 WorldGenerator::foliageTint(const Climate &c, Biome biome) const {
  // Multiplier on grass/leaf colours. Temperate biomes follow the climate (cold = bluish,
  // hot/dry = yellowish, wet = lush); the others have their own colour. Blended by biome weight
  // so grass doesn't change colour in a hard line at borders.
  const float warm = clamp01(c.temperature * 0.5f + 0.5f);
  const float wet = clamp01(c.humidity * 0.5f + 0.5f);
  glm::vec3 temperate = glm::mix(glm::vec3{0.78f, 0.95f, 1.05f}, glm::vec3{1.12f, 1.05f, 0.65f}, warm);
  temperate = glm::mix(temperate, glm::vec3{0.85f, 1.05f, 0.8f}, wet * 0.6f);
  switch (biome) {
  case Biome::MushroomFields:
    return {0.55f, 0.8f, 1.3f};
  case Biome::Mountains:
    return temperate * glm::vec3{0.92f, 0.98f, 1.f};
  default:
    break;
  }
  const BiomeWeights w = lowlandWeights(c);
  glm::vec3 tint{0.f};
  for (int b = 0; b < BIOME_COUNT; b++) {
    if (w[b] <= 0.f)
      continue;
    glm::vec3 own = temperate;
    switch (static_cast<Biome>(b)) {
    case Biome::Desert:
    case Biome::Badlands:
      own = {1.2f, 1.0f, 0.55f};
      break;
    case Biome::SnowyTundra:
    case Biome::IceSpikes:
      own = {0.82f, 0.95f, 1.05f};
      break;
    case Biome::Taiga:
      own = {0.70f, 0.90f, 0.86f};
      break;
    case Biome::Swamp:
      own = {0.58f, 0.68f, 0.40f};
      break;
    case Biome::Jungle:
      own = {0.62f, 0.95f, 0.42f};
      break;
    case Biome::Savanna:
      own = {1.28f, 1.04f, 0.50f};
      break;
    default:
      break;
    }
    tint += w[b] * own;
  }
  return tint;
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

ColumnInfo WorldGenerator::describeNaturalColumn(int x, int z) const {
  ColumnInfo info{};
  if (dimension == Dimension::BallefarGarage) {
    info.biome = Biome::BallefarGarage;
    info.shape.baseHeight = static_cast<float>(GARAGE_MAIN_FLOOR_HEIGHT);
    return info;
  }
  info.climate = climateAt(x, z);
  info.shape = naturalShapeAt(info.climate, x, z);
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

int WorldGenerator::solidTopAt(int x, int z) const {
  const int nx0 = floorDiv(x, CELL_XZ) * CELL_XZ, nz0 = floorDiv(z, CELL_XZ) * CELL_XZ;
  const float tx = static_cast<float>(x - nx0) / CELL_XZ, tz = static_cast<float>(z - nz0) / CELL_XZ;
  TerrainShape shapes[4];
  for (int i = 0; i < 4; i++) {
    const int nx = nx0 + (i & 1) * CELL_XZ, nz = nz0 + (i >> 1) * CELL_XZ;
    shapes[i] = shapeAt(climateAt(nx, nz), nx, nz);
  }
  std::array<float, NODES_Y> cd{};
  std::array<bool, NODES_Y> have{};
  auto node = [&](int k) {
    if (!have[k]) {
      float d[4];
      for (int i = 0; i < 4; i++)
        d[i] = density(shapes[i], nx0 + (i & 1) * CELL_XZ, k * CELL_Y, nz0 + (i >> 1) * CELL_XZ);
      cd[k] = mix(mix(d[0], d[1], tx), mix(d[2], d[3], tx), tz);
      have[k] = true;
    }
    return cd[k];
  };
  for (int height = CHUNK_SIZE_Y; height >= 1; height--) {
    const int k = height / CELL_Y;
    const float t = static_cast<float>(height - k * CELL_Y) / CELL_Y;
    const float d = k + 1 < NODES_Y ? mix(node(k), node(k + 1), t) : node(k);
    if (d > 0.f)
      return height;
  }
  return 0;
}

// --- Trollgeir's cave: one roll per region (CHANCE_PERCENT); if it hits, up to 12 random spots in
// the region are tried until one lies in the mountains with enough rock above for the room and a
// slope within reach in one of the four directions, where the tunnel comes out at floor level.
std::optional<TrollCave> WorldGenerator::planTrollCave(int rx, int rz) const {
  if (dimension != Dimension::Overworld)
    return std::nullopt;
  uint32_t rng = hash(rx, 9341, rz, seed);
  auto next = [&rng]() {
    rng = rng * 1664525u + 1013904223u;
    return rng >> 8;
  };
  if (static_cast<int>(next() % 100) >= TrollCave::CHANCE_PERCENT)
    return std::nullopt;
  constexpr int R = TrollCave::REGION, EDGE = 64;
  for (int attempt = 0; attempt < 12; attempt++) {
    const int cx = rx * R + EDGE + static_cast<int>(next() % (R - 2 * EDGE));
    const int cz = rz * R + EDGE + static_cast<int>(next() % (R - 2 * EDGE));
    const ColumnInfo info = describeColumn(cx, cz);
    if (info.biome != Biome::Mountains || info.shape.settled || info.shape.valley > 0.05f || info.shape.lakeEdge < 40.f)
      continue;
    // Rock over the whole room (a little wider than it in every direction).
    int roomTop = CHUNK_SIZE_Y;
    for (const auto [du, dv] : {std::pair{0, 0}, std::pair{14, 0}, std::pair{-14, 0}, std::pair{0, 14}, std::pair{0, -14},
                                std::pair{10, 10}, std::pair{-10, 10}, std::pair{10, -10}, std::pair{-10, -10}})
      roomTop = std::min(roomTop, solidTopAt(cx + du, cz + dv));
    const int floor = roomTop - TrollCave::ROOM_HEIGHT - 6;
    if (floor < SEA_LEVEL + 12)
      continue;
    int bestMouth = 0, bestRamp = 1, bestPortal = 0;
    glm::ivec2 bestDir{0};
    for (const glm::ivec2 dir : {glm::ivec2{1, 0}, glm::ivec2{-1, 0}, glm::ivec2{0, 1}, glm::ivec2{0, -1}}) {
      int mouth = 0, covered = 0, portal = TrollCave::ROOM_RU + 2;
      for (int d = TrollCave::ROOM_RU + 2; d <= 96; d++) {
        const int top = solidTopAt(cx + dir.x * d, cz + dir.y * d);
        if (top <= SEA_LEVEL + 1)
          break; // water or a river canyon in the way
        if (top <= floor - 1) {
          mouth = d;
          break;
        }
        if (top >= floor + TrollCave::TUNNEL_HEIGHT + 1) {
          covered++;
          portal = d;
        }
      }
      if (mouth == 0 || (bestMouth != 0 && mouth >= bestMouth))
        continue;
      // A real slope, not a pit: the ground keeps falling (or stays low) outside the mouth, and most
      // of the tunnel is under rock.
      const int tunnel = mouth - TrollCave::ROOM_RU - 2;
      if (covered < tunnel * 6 / 10 ||
          solidTopAt(cx + dir.x * (mouth + 5), cz + dir.y * (mouth + 5)) > floor + 1 ||
          describeColumn(cx + dir.x * mouth, cz + dir.y * mouth).shape.settled)
        continue;
      // The ramp steps down one block per block until it meets the ground (a cliff below the mouth
      // becomes a scree slope the troll can climb).
      int ramp = TrollCave::MAX_RAMP;
      for (int d = 1; d <= TrollCave::MAX_RAMP; d++)
        if (solidTopAt(cx + dir.x * (mouth + d), cz + dir.y * (mouth + d)) >= floor - 1 - d) {
          ramp = d;
          break;
        }
      // Below it, open hunting ground: dry, and not a gorge whose far side climbs back above the mouth.
      bool open = true;
      for (int d = ramp; d <= ramp + 16 && open; d += 2)
        for (int side = -6; side <= 6 && open; side += 6) {
          const int top = solidTopAt(cx + dir.x * (mouth + d) - dir.y * side, cz + dir.y * (mouth + d) + dir.x * side);
          open = top > SEA_LEVEL + 1 && top <= floor + 1;
        }
      if (!open)
        continue;
      bestMouth = mouth;
      bestRamp = ramp;
      bestPortal = portal;
      bestDir = dir;
    }
    if (bestMouth == 0)
      continue;
    TrollCave cave;
    cave.key = (static_cast<uint64_t>(static_cast<uint32_t>(rx)) << 32) | static_cast<uint32_t>(rz);
    cave.centre = {cx, cz};
    cave.dir = bestDir;
    cave.floor = floor;
    cave.mouth = bestMouth;
    cave.ramp = bestRamp;
    cave.portal = bestPortal;
    cave.trollHeight = 1.8f * (4.f + 2.f * static_cast<float>(next() % 1000) / 999.f);
    cave.hash = hash(cx, 9342, cz, seed);
    return cave;
  }
  return std::nullopt;
}

std::optional<TrollCave> WorldGenerator::trollCaveInRegion(int rx, int rz) const {
  const uint64_t key = (static_cast<uint64_t>(static_cast<uint32_t>(rx)) << 32) | static_cast<uint32_t>(rz);
  {
    std::lock_guard<std::mutex> lock(trollCaveMutex);
    if (auto it = trollCaveCache.find(key); it != trollCaveCache.end())
      return it->second;
  }
  std::optional<TrollCave> cave = planTrollCave(rx, rz); // deterministic: racing threads agree
  std::lock_guard<std::mutex> lock(trollCaveMutex);
  if (trollCaveCache.size() > 4096)
    trollCaveCache.clear();
  trollCaveCache.emplace(key, cave);
  return cave;
}

void WorldGenerator::trollCavesNear(int x0, int z0, int x1, int z1, std::vector<TrollCave> &out) const {
  constexpr int R = TrollCave::REGION, REACH = TrollCave::MAX_REACH;
  for (int rx = floorDiv(x0 - REACH, R); rx <= floorDiv(x1 + REACH, R); rx++)
    for (int rz = floorDiv(z0 - REACH, R); rz <= floorDiv(z1 + REACH, R); rz++)
      if (auto cave = trollCaveInRegion(rx, rz)) {
        const int far = TrollCave::ROOM_RU + cave->mouth + cave->ramp + 1;
        if (cave->centre.x + far >= x0 && cave->centre.x - far <= x1 && cave->centre.y + far >= z0 &&
            cave->centre.y - far <= z1)
          out.push_back(*cave);
      }
}

namespace {
// Furniture facing (0 = -Z, 1 = +Z, 2 = -X, 3 = +X) whose front points along `d`.
int facingTowards(glm::ivec2 d) {
  if (d.x > 0)
    return 3;
  if (d.x < 0)
    return 2;
  return d.y > 0 ? 1 : 0;
}

// Carves and furnishes a troll cave into the work volume (WORK x WORK columns from x0, z0).
// Marks the columns it touched in `caveColumns` (no cave crystals there).
void stampTrollCave(const TrollCave &c, BlockState *work, int workSize, int x0, int z0, int seed,
                    std::vector<uint8_t> &caveColumns) {
  auto at = [&](glm::ivec2 w, int height) -> BlockState * {
    const int lx = w.x - x0, lz = w.y - z0;
    if (lx < 0 || lz < 0 || lx >= workSize || lz >= workSize || height < 1 || height > CHUNK_SIZE_Y)
      return nullptr;
    return &work[(static_cast<size_t>(lx) * workSize + lz) * CHUNK_SIZE_Y + (CHUNK_SIZE_Y - height)];
  };
  const int F = c.floor;
  constexpr int RU = TrollCave::ROOM_RU, RV = TrollCave::ROOM_RV, HW = TrollCave::TUNNEL_HALF_WIDTH;
  const int uEnd = c.mouth + c.ramp;

  // 1. Room (dome over an ellipse with slightly ragged walls) + tunnel (rounded top corners). The
  // last FLARE blocks of the tunnel widen into a ragged natural opening, and outside it a scree slope
  // runs down to the ground in a notch with sloping sides.
  constexpr int FLARE = 7, SIDE = RV + 7;
  // Half width and roof height of the passage at u (varying along the winding tunnel, flaring
  // towards the arch).
  auto passage = [&](int u, int &halfWidth, int &roof, float &t) {
    const glm::ivec2 w = c.cell(u, 0);
    t = std::clamp(static_cast<float>(u - (c.portal - FLARE)) / FLARE, 0.f, 1.f);
    const float n1 = random01(w.x, w.y, 37, seed), n2 = random01(w.x, w.y, 38, seed);
    halfWidth = c.tunnelHalfWidth(u) + static_cast<int>(std::round(t * (1.5f + 1.5f * n1)));
    roof = c.tunnelRoof(u) + static_cast<int>(std::round(t * (1.f + 3.f * n2))) - (n2 < 0.3f ? 1 : 0);
  };
  for (int u = -RU - 1; u <= uEnd; u++) {
    int hw = HW, roof = TrollCave::TUNNEL_HEIGHT;
    float flare = 0.f;
    passage(u, hw, roof, flare);
    const bool outside = u > c.mouth;
    const int rampTop = outside ? F - 1 - (u - c.mouth) : F - 1; // walking surface (solid block)
    const int vMax = u >= RU - 4 ? SIDE : RV + 1;
    const int cv = static_cast<int>(std::lround(c.tunnelV(static_cast<float>(u)))); // winding centre
    // How far the tunnel walls bulge out halfway up (slowly varying along it).
    const float bulge = 0.5f + 0.9f * (1.f + std::sin(static_cast<float>(u) * 0.21f + static_cast<float>(c.hash % 628u) * 0.01f));
    for (int v = -vMax; v <= vMax; v++) {
      const glm::ivec2 w = c.cell(u, v);
      const int lx = w.x - x0, lz = w.y - z0;
      if (lx < 0 || lz < 0 || lx >= workSize || lz >= workSize)
        continue;
      const float wobble = (random01(w.x, w.y, 31, seed) - 0.5f) * 0.12f;
      const float fu = static_cast<float>(u) / RU, fv = static_cast<float>(v) / RV;
      const float r = std::sqrt(fu * fu + fv * fv) + wobble;
      const int av = std::abs(v - cv); // across the (winding) passage
      const float jag = random01(w.x, w.y, 39, seed); // ragged edges
      int top = -1;
      int floorH = F - 1;
      bool room = false;
      if (r <= 1.f) {
        top = 4 + static_cast<int>(std::round((TrollCave::ROOM_HEIGHT - 4) * std::sqrt(std::max(0.f, 1.f - r * r))));
        room = true;
      }
      // Open cut and slope beyond the arch: whole columns (the notch below leans their sides back).
      if (av <= hw && u > c.portal) {
        top = std::max(top, roof);
        if (outside && !room)
          floorH = rampTop;
      }
      // Notch over the opening and the slope: side walls lean back (1 out per 2 up), never vertical.
      int notchFrom = -1; // clear everything at or above this height (absolute)
      if (u > c.portal && !room) {
        const float lean = 2.f + (jag - 0.5f) * 1.2f;
        const int over = av - hw; // > 0 beside the passage
        notchFrom = over <= 0 ? rampTop + 1 : rampTop + 1 + static_cast<int>(std::round(over * lean));
      }
      // The tunnel itself, carved block by block: a rough vault (superellipse) whose walls bulge out
      // halfway up, with every block of its surface a little in or out.
      int vaultTop = -1; // highest air block carved in this column (above the floor)
      bool vaultFloor = false;
      if (u >= RU - 4 && u <= c.portal && av <= hw + 3) {
        const float fr = static_cast<float>(roof), fav = static_cast<float>(av);
        for (int dh = 0; dh <= roof + 1; dh++) {
          const float hwEff = static_cast<float>(hw) + 0.8f + bulge * std::sin(3.14159265f * std::min(1.f, dh / fr));
          const float n = std::max(-0.15f, (random01(w.x * 7 + dh, w.y * 13 - dh, 41, seed) - 0.5f) * 0.45f);
          if (std::pow(fav / hwEff, 2.4f) + std::pow(static_cast<float>(dh) / fr, 2.4f) > 1.f + n)
            continue;
          if (BlockState *b = at(w, F + dh); b && F + dh > SEA_LEVEL)
            *b = BlockState::AIR;
          vaultTop = dh;
          vaultFloor = vaultFloor || dh == 0;
        }
      }
      if (top < 0 && notchFrom < 0 && vaultTop < 0)
        continue;
      caveColumns[static_cast<size_t>(lx) * workSize + lz] = 1;
      if (top >= 0)
        for (int h = floorH + 1; h <= F + top - 1; h++)
          if (BlockState *b = at(w, h); b && h > SEA_LEVEL)
            *b = BlockState::AIR;
      if (notchFrom >= 0)
        for (int h = std::max(notchFrom, SEA_LEVEL + 1); h <= std::min(CHUNK_SIZE_Y, notchFrom + 24); h++)
          if (BlockState *b = at(w, h); b && blockProperties(*b).solid)
            *b = BlockState::AIR;
      const uint32_t dice = hash(w.x, 9343, w.y, seed);
      if (room) {
        // Packed dirt with gravel and stones.
        const uint32_t m = dice % 8;
        *at(w, F - 1) = m < 2 ? BlockState::GRAVEL : m == 2 ? BlockState::COBBLESTONE : BlockState::DIRT;
        if (BlockState *below = at(w, F - 2); below && !blockProperties(*below).solid)
          *below = BlockState::STONE;
      } else if (!outside && (top >= 0 || vaultFloor)) {
        const uint32_t m = dice % 10;
        *at(w, F - 1) = m < 4 ? BlockState::GRAVEL : m < 6 ? BlockState::COBBLESTONE : m < 8 ? BlockState::STONE : BlockState::DIRT;
        if (BlockState *below = at(w, F - 2); below && !blockProperties(*below).solid)
          *below = BlockState::STONE;
        if (u >= RU && u < c.portal && av >= hw) {
          // Rubble along the walls, and now and then a rock hanging from the vault by the wall.
          const uint32_t r = (dice >> 8) % 20;
          if (r < 7)
            if (BlockState *b = at(w, F); b && *b == BlockState::AIR)
              *b = r < 3 ? BlockState::GRAVEL : r < 5 ? BlockState::COBBLESTONE : BlockState::MOSSY_COBBLESTONE;
          if (r >= 18 && vaultTop > 4)
            if (BlockState *b = at(w, F + vaultTop); b)
              *b = BlockState::STONE;
        }
      }
    }
    if (!outside)
      continue;
    // Scree below the opening: a mixed gravel/stone surface on the walking line, falling off to the
    // sides one block per block (a cone, not a wall), down to whatever is below.
    for (int v = -SIDE; v <= SIDE; v++) {
      const glm::ivec2 w = c.cell(u, v);
      if (w.x - x0 < 0 || w.y - z0 < 0 || w.x - x0 >= workSize || w.y - z0 >= workSize)
        continue;
      const int av = std::abs(v - cv);
      const float jag = random01(w.x, w.y, 40, seed);
      const int over = av - hw;
      const int surface = over <= 0 ? rampTop : rampTop - over - (jag < 0.4f ? 1 : 0);
      if (over > 0 && surface < rampTop - 8)
        continue;
      bool filled = false;
      for (int h = surface; h > surface - TrollCave::MAX_RAMP - 12 && h > 1; h--) {
        BlockState *b = at(w, h);
        if (!b || (blockProperties(*b).solid && h < surface))
          break;
        const uint32_t m = hash(w.x, h * 7 + 9344, w.y, seed) % 20;
        if (h == surface)
          *b = over > 0 && m < 6  ? BlockState::DIRT
               : m < 9            ? BlockState::GRAVEL
               : m < 14           ? BlockState::STONE
               : m < 17           ? BlockState::COBBLESTONE
                                  : BlockState::MOSSY_COBBLESTONE;
        else
          *b = m < 13 ? BlockState::STONE : m < 17 ? BlockState::COBBLESTONE : BlockState::GRAVEL;
        filled = true;
      }
      if (filled)
        caveColumns[static_cast<size_t>(w.x - x0) * workSize + (w.y - z0)] = 1;
    }
  }

  // 2. Furnishing. Heights relative to the floor: dh 0 stands on it.
  auto put = [&](int u, int v, int dh, BlockState s) {
    if (BlockState *b = at(c.cell(u, v), F + dh))
      *b = s;
  };
  auto furn = [&](int u, int v, int dh, Furniture kind, glm::ivec2 front) {
    put(u, v, dh, furnitureState(kind, facingTowards(front)));
  };
  const glm::ivec2 toMouth = c.dir, toBack = -c.dir, side = c.perp();
  auto torchPost = [&](int u, int v, int height) {
    for (int dh = 0; dh < height; dh++)
      put(u, v, dh, BlockState::LOG);
    put(u, v, height, BlockState::TORCH);
  };

  // Fire pit with a stone ring and two posts for the spit.
  put(0, 0, 0, BlockState::CAMPFIRE);
  for (int du = -1; du <= 1; du++)
    for (int dv = -1; dv <= 1; dv++)
      if (du || dv)
        put(du, dv, -1, BlockState::COBBLESTONE);
  for (const int v : {-2, 2}) {
    put(0, v, 0, BlockState::LOG);
    put(0, v, 1, BlockState::LOG);
  }
  // Bed of hay with fur rugs, a thicker heap under the head (v = -5).
  for (int u = -11; u <= -8; u++)
    for (int v = -5; v <= 5; v++) {
      put(u, v, 0, BlockState::HAY_BALE);
      if (v <= -4)
        put(u, v, 1, BlockState::HAY_BALE);
      else if (u >= -10 && u <= -9 && v <= 4)
        furn(u, v, 1, Furniture::PELT, side);
    }
  // A rough stone table (troll height) with bones, a chest and a torch on it.
  for (const int u : {-1, 2})
    for (int dh = 0; dh <= 2; dh++)
      put(u, 7, dh, BlockState::COBBLESTONE);
  for (int u = -2; u <= 3; u++)
    for (int v = 6; v <= 8; v++)
      put(u, v, 3, BlockState::COBBLESTONE);
  furn(0, 7, 4, Furniture::BONE_PILE, toMouth);
  put(-2, 8, 4, BlockState::CHEST);
  put(3, 6, 4, BlockState::TORCH);
  // Stool by the table and a mossy boulder to sit on by the fire.
  for (const int u : {0, 1})
    for (const int dh : {0, 1})
      put(u, 10, dh, BlockState::LOG);
  for (const int u : {-6, -5})
    for (const int v : {4, 5})
      for (const int dh : {0, 1})
        put(u, v, dh, BlockState::MOSSY_COBBLESTONE);
  // Firewood stacked by the wall.
  for (const int u : {5, 6})
    for (const int v : {7, 8}) {
      put(u, v, 0, BlockState::LOG);
      put(u, v, 1, BlockState::LOG);
    }
  put(5, 7, 2, BlockState::LOG);
  // Fur rugs by the fire.
  for (const int u : {-3, -2})
    for (const int v : {3, 4})
      furn(u, v, 0, Furniture::PELT, toMouth);
  // Chests along the wall.
  put(-3, -9, 0, BlockState::CHEST);
  put(-2, -9, 0, BlockState::CHEST);
  put(6, -8, 0, BlockState::CHEST);
  // Bones everywhere.
  furn(4, -9, 0, Furniture::BONE_PILE, side);
  furn(-6, -8, 0, Furniture::BONE_PILE, toMouth);
  furn(9, 5, 0, Furniture::BONE_PILE, toBack);
  furn(-7, 8, 0, Furniture::BONE_PILE, -side);
  furn(3, 9, 0, Furniture::BONE_PILE, toBack);
  // Light: torches on log posts in the room, along the tunnel and at the mouth.
  torchPost(8, 6, 3);
  torchPost(-5, -9, 3);
  torchPost(9, -6, 3);
  torchPost(-12, 0, 2);
  // Along the tunnel: torches stuck on heaps of rock by the wall.
  int alternate = 0;
  for (int u = RU + 4; u < c.portal - 2; u += 9) {
    const int sign = (alternate++ & 1) ? 1 : -1;
    const int v = static_cast<int>(std::lround(c.tunnelV(static_cast<float>(u)))) + sign * c.tunnelHalfWidth(u);
    put(u, v, 0, (u & 1) ? BlockState::MOSSY_COBBLESTONE : BlockState::COBBLESTONE);
    put(u, v + sign, 0, BlockState::COBBLESTONE);
    put(u, v, 1, BlockState::TORCH);
  }
  // Just outside the arch: torches stuck on top of two rough boulders (2 x 2, a step up at the back).
  const int boulderU = std::min(c.portal + 1, c.mouth - 1);
  for (const int sign : {-1, 1}) {
    for (int du = 0; du <= 1; du++)
      for (int dv = HW + 1; dv <= HW + 2; dv++) {
        put(boulderU + du, sign * dv, 0, (du + dv) & 1 ? BlockState::MOSSY_COBBLESTONE : BlockState::COBBLESTONE);
        if (du == 0)
          put(boulderU + du, sign * dv, 1, BlockState::COBBLESTONE);
      }
    put(boulderU, sign * (HW + 1), 2, BlockState::TORCH);
  }
  furn(c.mouth - 2, 2, 0, Furniture::BONE_PILE, toMouth);
  furn(c.mouth - 5, -2, 0, Furniture::BONE_PILE, side);
}
} // namespace

std::shared_ptr<ChunkData> WorldGenerator::generateGarage(int chunkX, int chunkZ) const {
  const auto start = std::chrono::steady_clock::now();
  auto data = std::make_shared<ChunkData>();
  data->chunkX = chunkX;
  data->chunkZ = chunkZ;
  std::vector<BlockState> out(ChunkData::BLOCK_COUNT, BlockState::AIR);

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

      BlockState *col = &out[ChunkData::index(px, 0, pz)];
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

  data->assign(out);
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

  // Per-column info (exact climate, biome, lakes).
  std::vector<ColumnInfo> columns(static_cast<size_t>(WORK) * WORK);
  for (int lx = 0; lx < WORK; lx++)
    for (int lz = 0; lz < WORK; lz++)
      columns[lx * WORK + lz] = describeColumn(x0 + lx, z0 + lz);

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
      const TerrainShape &shape = columns[lx * WORK + lz].shape;
      const int waterTop = std::max(SEA_LEVEL - 1, shape.lakeEdge < LAKE_WATER_EDGE ? shape.lakeLevel : -1);
      for (int y = 0; y < CHUNK_SIZE_Y; y++) {
        const int height = CHUNK_SIZE_Y - y;
        const int k = height / CELL_Y;
        const float t = static_cast<float>(height - k * CELL_Y) / CELL_Y;
        const float d = k + 1 < NODES_Y ? mix(columnDensity[k], columnDensity[k + 1], t) : columnDensity[k];
        blocks[y] = d > 0.f ? BlockState::STONE : (height <= waterTop ? BlockState::WATER : BlockState::AIR);
      }
    }
  }

  // --- 2. Top heights for slopes.
  std::vector<int> topHeight(static_cast<size_t>(WORK) * WORK, 0);
  for (int lx = 0; lx < WORK; lx++) {
    for (int lz = 0; lz < WORK; lz++) {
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
        const uint8_t settled = columns[lx * WORK + lz].shape.settled;
        const bool entrance = dry && !settled && columns[lx * WORK + lz].shape.lakeEdge > 8.f &&
                              caveEntranceNoise.GetNoise(static_cast<float>(x), static_cast<float>(z)) > 0.55f;
        // Under settlements caves stay deeper (no collapsing floors under houses).
        const int ceiling = entrance ? top + 1 : top - (settled >= 2 ? 40 : settled ? 16 : (dry ? 8 : 12));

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
      if (top <= SEA_LEVEL + 2 || columns[lx * WORK + lz].shape.lakeEdge < LAKE_RIM + 6.f ||
          columns[lx * WORK + lz].shape.settled)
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
      // Snow line follows the climate: low in the cold, high in hot ranges.
      const int snowLine = 170 + static_cast<int>(10.f * sn + 30.f * info.climate.temperature);
      const TerrainShape &shape = info.shape;
      const bool lakeShore = shape.lakeLevel >= 0 && shape.lakeEdge < 6.f;
      const bool coldClimate = info.climate.temperature < -0.42f;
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
            else if (biome == Biome::Swamp)
              out = sn < 0.f ? BlockState::CLAY : BlockState::DIRT; // muddy pools
            else if (shape.lakeLevel >= 0 && shape.lakeEdge < LAKE_WATER_EDGE)
              out = sn > 0.35f ? BlockState::GRAVEL : (sn < -0.3f ? BlockState::CLAY : BlockState::SAND);
            else if ((biome == Biome::River || height >= SEA_LEVEL - 8) && sn < -0.25f)
              out = BlockState::CLAY;
            else
              out = (biome == Biome::DeepOcean || sn > 0.4f) ? BlockState::GRAVEL : BlockState::SAND;
          }
        } else if (biome == Biome::Badlands && height > SEA_LEVEL - 8) {
          out = depth == 0 && !steep ? BlockState::RED_SAND : badlandsBand(height, seed);
        } else if (lakeShore && height <= shape.lakeLevel + 1 && depth < 3 && biome != Biome::Swamp) {
          out = coldClimate ? BlockState::GRAVEL : BlockState::SAND;
        } else if (biome == Biome::Desert && lakeShore && depth == 0 && !steep) {
          out = BlockState::GRASS; // oasis
        } else if (biome == Biome::Desert && lakeShore && depth < 3) {
          out = BlockState::DIRT;
        } else if (biome == Biome::Desert || biome == Biome::Beach || biome == Biome::River) {
          if (depth < 4)
            out = BlockState::SAND;
          else if (biome == Biome::Desert && depth < 8)
            out = BlockState::SANDSTONE;
        } else if (height >= snowLine && (biome == Biome::Mountains || biome == Biome::SnowyTundra ||
                                          biome == Biome::IceSpikes || biome == Biome::Taiga)) {
          if (depth == 0)
            out = steep ? BlockState::SNOWY_STONE : BlockState::SNOW;
        } else if (biome == Biome::IceSpikes && !steep && depth < 3) {
          out = depth == 0 ? BlockState::SNOW : BlockState::DIRT;
        } else if (biome == Biome::Mountains && (steep || height > 150)) {
          if (depth == 0 && sn > 0.45f)
            out = BlockState::GRAVEL;
        } else if (steep && biome != Biome::MushroomFields) {
          // exposed cliff faces stay rocky
        } else if (depth < 3 && height <= SEA_LEVEL + 1 && biome != Biome::Swamp) {
          out = BlockState::SAND; // shores of the sea and rivers
        } else if (depth == 0) {
          const bool snowy = biome == Biome::SnowyTundra || (biome == Biome::Taiga && info.climate.temperature < -0.6f);
          out = snowy ? BlockState::SNOWY_GRASS : BlockState::GRASS;
        } else if (depth < 3) {
          out = BlockState::DIRT;
        }
        blocks[y] = out;
      }

      // Frozen seas, rivers and lakes in the cold.
      if (info.climate.temperature < -0.3f) {
        for (const int level : {SEA_LEVEL - 1, shape.lakeEdge < LAKE_WATER_EDGE ? shape.lakeLevel : -1}) {
          if (level < 0)
            continue;
          const int surfaceY = CHUNK_SIZE_Y - level;
          if (blocks[surfaceY] == BlockState::WATER && blocks[surfaceY - 1] == BlockState::AIR)
            blocks[surfaceY] = BlockState::ICE;
        }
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

  // --- 3d. Settlements: streets, buildings and their interiors (settlement_stamp.cpp), planned
  // globally so every chunk writes the same blocks. Before plants/features, which skip settled
  // columns.
  if (dimension == Dimension::Overworld) {
    std::vector<std::shared_ptr<const Settlement>> near;
    settlementIndex->overlapping({x0, z0, x0 + WORK - 1, z0 + WORK - 1}, near);
    if (!near.empty())
      stampSettlements(near, work.data(), WORK, x0, z0);
    // Intercity rail between cities (viaducts, cuttings, tunnels, track on ballast).
    std::vector<std::shared_ptr<const RailLine>> rails;
    settlementIndex->railLines({x0, z0, x0 + WORK - 1, z0 + WORK - 1}, rails);
    if (!rails.empty())
      stampRailLines(rails, work.data(), WORK, x0, z0);
  }

  // --- 3e. Trollgeir's caves (troll_cave.hpp): carved into mountains, furnished, with a ramp down
  // from the mouth. Before plants/features so trees grow on the new ground.
  std::vector<uint8_t> trollColumns(static_cast<size_t>(WORK) * WORK, 0);
  if (dimension == Dimension::Overworld) {
    std::vector<TrollCave> caves;
    trollCavesNear(x0, z0, x0 + WORK - 1, z0 + WORK - 1, caves);
    for (const TrollCave &cave : caves) // region order: the same in every chunk
      stampTrollCave(cave, work.data(), WORK, x0, z0, seed, trollColumns);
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
      const ColumnInfo &info = columns[lx * WORK + lz];
      if (info.shape.settled)
        continue;
      const BlockState plant = choosePlant(info.biome, blocks[y], random01(x, z, 1, seed), patch,
                                           random01(x, z, 2, seed), info.climate.vegetation);
      if (plant != BlockState::AIR)
        blocks[y - 1] = plant;
    }
  }

  // --- 4a. Waterfalls: now and then, where a column stands at the foot of a cliff at least 12
  // blocks high, a spring in the cliff face pours down into a one-block pool. Worldgen water is
  // static until something disturbs it, so the column stays a waterfall. Decided per column from
  // it and its four neighbours' ground (all in every chunk that holds the column).
  for (int lx = 1; lx < WORK - 1; lx++) {
    for (int lz = 1; lz < WORK - 1; lz++) {
      const Biome biome = columns[lx * WORK + lz].biome;
      if (columns[lx * WORK + lz].shape.settled || trollColumns[lx * WORK + lz])
        continue;
      if (biome != Biome::Mountains && biome != Biome::Jungle && biome != Biome::Taiga && biome != Biome::Savanna &&
          biome != Biome::AutumnForest)
        continue;
      const int x = x0 + lx, z = z0 + lz;
      if (random01(x, z, 9, seed) >= 0.012f)
        continue;
      const int y = groundY[lx * WORK + lz];
      if (y < 1)
        continue;
      const int ground = CHUNK_SIZE_Y - y;
      BlockState *blocks = column(lx, lz);
      for (const auto [dx, dz] : {std::pair{1, 0}, std::pair{-1, 0}, std::pair{0, 1}, std::pair{0, -1}}) {
        const int ny = groundY[(lx + dx) * WORK + (lz + dz)];
        if (ny < 1 || CHUNK_SIZE_Y - ny < ground + 12)
          continue;
        const int spring = CHUNK_SIZE_Y - ny - 2 - static_cast<int>(hash(x, 10, z, seed) % 3);
        BlockState *cliff = column(lx + dx, lz + dz);
        auto solid = [](BlockState s) { return blockProperties(s).solid && blockProperties(s).layer == RenderLayer::Solid; };
        if (!solid(cliff[CHUNK_SIZE_Y - spring]) || !solid(cliff[CHUNK_SIZE_Y - spring - 1]))
          continue;
        bool open = true;
        for (int h = ground + 1; h <= spring + 1 && open; h++)
          open = isReplaceable(blocks[CHUNK_SIZE_Y - h]);
        if (!open)
          continue;
        cliff[CHUNK_SIZE_Y - spring] = BlockState::WATER;
        for (int h = ground + 1; h <= spring; h++)
          blocks[CHUNK_SIZE_Y - h] = BlockState::WATER_FALL;
        blocks[y] = BlockState::WATER; // pool
        break;
      }
    }
  }

  FeatureCanvas canvas{work.data(), WORK};
  const int cellX0 = floorDiv(x0, FEATURE_CELL), cellX1 = floorDiv(x0 + WORK - 1, FEATURE_CELL);
  const int cellZ0 = floorDiv(z0, FEATURE_CELL), cellZ1 = floorDiv(z0 + WORK - 1, FEATURE_CELL);
  for (int cx = cellX0; cx <= cellX1; cx++) { // global cell order: same in every chunk
    for (int cz = cellZ0; cz <= cellZ1; cz++) {
      const glm::ivec2 at = featurePosition(cx, cz);
      const int x = at.x, z = at.y;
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
      const ColumnInfo &info = columns[lx * WORK + lz];
      if (info.shape.settled)
        continue;
      Feature feature = chooseStructure(info.biome, random01(x, z, 8, seed));
      if (feature != Feature::None) {
        // Structures need even ground: compare the smooth terrain at the corners (from the
        // generator, not the work volume, which may not reach that far in every chunk).
        const float centre = describeColumn(x, z).shape.baseHeight;
        for (const auto [dx, dz] : {std::pair{-4, -4}, std::pair{4, -4}, std::pair{-4, 4}, std::pair{4, 4}})
          if (std::abs(describeColumn(x + dx, z + dz).shape.baseHeight - centre) > 2.f)
            feature = Feature::None;
        if (info.shape.lakeEdge < 12.f || info.shape.valley > 0.1f)
          feature = Feature::None;
      } else {
        feature = chooseFeature(info.biome, column(lx, lz)[y], ground, random01(x, z, 4, seed),
                                random01(x, z, 5, seed), info.climate.vegetation);
      }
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
      // Natural rock only: nothing grows on track ballast, tunnel linings, floors or mineshaft wood.
      switch (s) {
      case BlockState::LAVA:
      case BlockState::GLOW_CRYSTAL:
      case BlockState::GRAVEL:
      case BlockState::STONE_BRICKS:
      case BlockState::METRO_TILE:
      case BlockState::CONCRETE:
      case BlockState::CONCRETE_YELLOW:
      case BlockState::TILE_FLOOR:
      case BlockState::PLANKS:
      case BlockState::LOG:
        return false;
      default:
        return blockProperties(s).layer == RenderLayer::Solid && !isFurniture(s);
      }
    };
    auto open = [](BlockState s) { return s == BlockState::AIR || s == BlockState::GLOW_CRYSTAL; };
    auto deepEnough = [&](int lx, int lz, int y) {
      const int ground = groundY[lx * WORK + lz];
      // Also measured from the terrain's own top (before buildings were stamped), so floors of
      // houses and towers never count as caves.
      const int height = CHUNK_SIZE_Y - y;
      // Under settlements, nothing above their cave clearance (subway tunnels aren't caves).
      const uint8_t settled = columns[lx * WORK + lz].shape.settled;
      const int clearance = settled >= 2 ? 40 : settled ? 16 : 8;
      if (trollColumns[lx * WORK + lz])
        return false; // keep Trollgeir's cave free of crystals in his way
      return ground >= 0 && y > ground + 8 && height < topHeight[lx * WORK + lz] - clearance && height > LAVA_LEVEL + 1;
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
  std::vector<BlockState> out(ChunkData::BLOCK_COUNT, BlockState::AIR);
  constexpr int OFFSET = MARGIN - ChunkData::PAD;
  for (int px = 0; px < ChunkData::SIZE_X; px++) {
    for (int pz = 0; pz < ChunkData::SIZE_Z; pz++) {
      const BlockState *src = column(px + OFFSET, pz + OFFSET);
      std::copy(src, src + CHUNK_SIZE_Y, &out[ChunkData::index(px, 0, pz)]);
      const ColumnInfo &info = columns[(px + OFFSET) * WORK + (pz + OFFSET)];
      data->biomes[px * ChunkData::SIZE_Z + pz] = static_cast<uint8_t>(info.biome);
      data->tints[px * ChunkData::SIZE_Z + pz] = foliageTint(info.climate, info.biome);

      const int x = data->originX() + px, z = data->originZ() + pz;
      for (int y = 126; y < 142; y++) {
        BlockState test;
        if (testStructureBlock(x, y, z, test))
          out[ChunkData::index(px, y, pz)] = test;
      }
    }
  }

  data->assign(out);

  generateMicros += static_cast<uint64_t>(
      std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - start).count());
  generateCount++;
  return data;
}

glm::ivec2 WorldGenerator::featurePosition(int cellX, int cellZ) const {
  const uint32_t h = hash(cellX, 911, cellZ, seed);
  return {cellX * FEATURE_CELL + static_cast<int>(h % FEATURE_CELL),
          cellZ * FEATURE_CELL + static_cast<int>((h >> 8) % FEATURE_CELL)};
}

// --- Distant terrain: a cheap 2D version of generate(). Keep it roughly in step with the surface
// rules and features above; small differences only show as a slight change when real chunks load.
static_assert(WorldGenerator::DISTANT_GRID == CELL_XZ && WorldGenerator::DISTANT_TREE_CELL == FEATURE_CELL);

DistantColumn WorldGenerator::distantColumn(int x, int z) const {
  DistantColumn out;
  const ColumnInfo info = describeColumn(x, z);
  const TerrainShape &shape = info.shape;
  const Biome biome = info.biome;

  // The highest point where the density turns solid, going down the lattice nodes from above anything
  // the 3D noise can reach.
  const float reach = shape.baseHeight + shape.amplitude + 1.f;
  int k = std::clamp(static_cast<int>(std::ceil(reach / CELL_Y)), 1, NODES_Y - 1);
  float above = -1.f;
  float here = density(shape, x, k * CELL_Y, z);
  while (k > 0 && here <= 0.f) {
    above = here;
    here = density(shape, x, --k * CELL_Y, z);
  }
  const float t = here > 0.f && above < 0.f ? here / (here - above) : 0.f;
  out.height = std::clamp(static_cast<int>(std::ceil((static_cast<float>(k) + t) * CELL_Y)) - 1, 1, CHUNK_SIZE_Y - 1);

  const int waterTop = std::max(SEA_LEVEL - 1, shape.lakeEdge < LAKE_WATER_EDGE ? shape.lakeLevel : -1);
  const float temperature = info.climate.temperature;
  if (out.height < waterTop) {
    out.water = waterTop;
    out.frozen = temperature < -0.3f;
  }

  const float sn = surfaceNoise.GetNoise(static_cast<float>(x), static_cast<float>(z));
  const int height = out.height;
  const int snowLine = 170 + static_cast<int>(10.f * sn + 30.f * temperature);
  const bool lakeShore = shape.lakeLevel >= 0 && shape.lakeEdge < 6.f && height <= shape.lakeLevel + 1;
  if (out.water >= 0) {
    out.surface = biome == Biome::Badlands ? BlockState::RED_SAND
                  : biome == Biome::Swamp  ? BlockState::DIRT
                  : biome == Biome::DeepOcean ? BlockState::GRAVEL
                                              : BlockState::SAND;
    out.cliff = out.surface;
  } else if (biome == Biome::Badlands) {
    out.surface = BlockState::RED_SAND;
    out.cliff = badlandsBand(height, seed);
  } else if (lakeShore && biome != Biome::Swamp) {
    out.surface = temperature < -0.42f ? BlockState::GRAVEL : BlockState::SAND;
  } else if (biome == Biome::Desert || biome == Biome::Beach || biome == Biome::River) {
    out.surface = BlockState::SAND;
    out.cliff = biome == Biome::Desert ? BlockState::SANDSTONE : BlockState::SAND;
  } else if (height >= snowLine && (biome == Biome::Mountains || biome == Biome::SnowyTundra ||
                                    biome == Biome::IceSpikes || biome == Biome::Taiga)) {
    out.surface = BlockState::SNOW;
    out.cliff = BlockState::SNOWY_STONE;
  } else if (biome == Biome::IceSpikes) {
    out.surface = BlockState::SNOW;
  } else if (biome == Biome::Mountains && height > 150) {
    out.surface = sn > 0.45f ? BlockState::GRAVEL : BlockState::STONE;
  } else if (height <= SEA_LEVEL + 1 && biome != Biome::Swamp) {
    out.surface = BlockState::SAND;
  } else {
    const bool snowy = biome == Biome::SnowyTundra || (biome == Biome::Taiga && temperature < -0.6f);
    out.surface = snowy ? BlockState::SNOWY_GRASS : BlockState::GRASS;
  }
  if (shape.settled >= 2 && out.water < 0)
    out.surface = BlockState::SIDEWALK; // city ground between the buildings
  out.tint = foliageTint(info.climate, biome);
  out.biome = biome;
  out.vegetation = info.climate.vegetation;
  out.settled = shape.settled != 0;
  return out;
}

void WorldGenerator::distantTreeAt(int x, int z, const DistantColumn &column, std::vector<DistantBox> &out) const {
  const int ground = column.height;
  if (column.water >= 0 || ground <= SEA_LEVEL || column.settled)
    return;
  const Feature feature = chooseFeature(column.biome, column.surface, ground, random01(x, z, 4, seed),
                                        random01(x, z, 5, seed), column.vegetation);
  if (feature == Feature::None)
    return;
  Dice roll{hash(x, 6, z, seed)};
  // A box of blocks within `radius` of the column, h0..h1 above the ground.
  auto box = [&](float radius, int h0, int h1, BlockState block) {
    const float cx = static_cast<float>(x), cz = static_cast<float>(z);
    out.push_back({cx - radius - 0.5f, cz - radius - 0.5f, cx + radius + 0.5f, cz + radius + 0.5f, ground + h0,
                   std::min(ground + h1, CHUNK_SIZE_Y - 1), block, column.tint});
  };
  switch (feature) {
  case Feature::Oak:
  case Feature::Autumn:
  case Feature::Birch: {
    const int trunk = (feature == Feature::Birch ? 5 : 4) + roll(3);
    const BlockState leaf = feature == Feature::Autumn ? BlockState::AUTUMN_LEAVES : BlockState::LEAVES;
    box(1.8f, trunk - 2, trunk - 1, leaf);
    box(0.8f, trunk, trunk + 1, leaf);
    break;
  }
  case Feature::BigOak: {
    const int trunk = 8 + roll(4);
    box(3.4f, trunk - 3, trunk, BlockState::LEAVES);
    box(1.6f, trunk + 1, trunk + 2, BlockState::LEAVES);
    break;
  }
  case Feature::Spruce: {
    const int trunk = 6 + roll(4);
    box(2.f, 3, trunk - 2, BlockState::SPRUCE_LEAVES);
    box(0.8f, trunk - 1, trunk + 1, BlockState::SPRUCE_LEAVES);
    break;
  }
  case Feature::GiantOak:
  case Feature::GiantAutumn: {
    const int trunk = 12 + roll(5);
    const BlockState leaf = feature == Feature::GiantAutumn ? BlockState::AUTUMN_LEAVES : BlockState::LEAVES;
    box(4.5f, trunk - 5, trunk, leaf);
    box(2.8f, trunk + 1, trunk + 3, leaf);
    break;
  }
  case Feature::GiantSpruce: {
    const int trunk = 18 + roll(8);
    box(3.8f, 5, trunk / 2, BlockState::SPRUCE_LEAVES);
    box(2.f, trunk / 2 + 1, trunk + 1, BlockState::SPRUCE_LEAVES);
    break;
  }
  case Feature::JungleTree: {
    const int trunk = 8 + roll(6);
    box(2.6f, trunk - 2, trunk + 2, BlockState::LEAVES);
    break;
  }
  case Feature::JungleGiant: {
    const int trunk = 18 + roll(9);
    box(1.f, 1, trunk - 2, BlockState::LOG);
    box(5.f, trunk - 1, trunk + 3, BlockState::LEAVES);
    break;
  }
  case Feature::JungleBush:
    box(1.7f, 1, 2, BlockState::LEAVES);
    break;
  case Feature::SwampOak: {
    const int trunk = 5 + roll(3);
    box(2.7f, trunk - 2, trunk, BlockState::LEAVES);
    break;
  }
  case Feature::Acacia:
    box(2.5f, 6, 7, BlockState::LEAVES);
    break;
  case Feature::GiantMushroom: {
    const int stem = 5 + roll(4);
    const int radius = 3 + roll(2);
    box(static_cast<float>(radius) - 0.4f, stem, stem + 1,
        roll(2) ? BlockState::MUSHROOM_CAP_RED : BlockState::MUSHROOM_CAP_TAN);
    break;
  }
  case Feature::Cactus:
    box(0.f, 1, 2 + roll(3), BlockState::CACTUS);
    break;
  case Feature::IceSpike: {
    const bool tall = roll(6) == 0;
    const int spike = tall ? 18 + roll(14) : 5 + roll(8);
    box(tall ? 1.4f : 0.7f, 1, spike * 2 / 3, BlockState::SNOW);
    break;
  }
  default:
    break; // boulders and landmarks are too small to matter
  }
}

void WorldGenerator::distantBuildings(int x0, int z0, int x1, int z1, std::vector<DistantBox> &out) const {
  if (dimension != Dimension::Overworld)
    return;
  std::vector<std::shared_ptr<const Settlement>> near;
  settlementIndex->overlapping({x0, z0, x1 - 1, z1 - 1}, near);
  for (const auto &s : near) {
    for (const Building &b : s->buildings) {
      const int cx = (b.plot.x0 + b.plot.x1) / 2, cz = (b.plot.z0 + b.plot.z1) / 2;
      if (cx < x0 || cx >= x1 || cz < z0 || cz >= z1)
        continue;
      BlockState wall = BlockState::PLASTER, roof = BlockState::ROOF_TILES_GREY;
      bool pitched = false;
      switch (b.type) {
      case BuildingType::Farm:
      case BuildingType::Park:
      case BuildingType::Plaza:
      case BuildingType::Well:
        continue; // flat
      case BuildingType::House:
      case BuildingType::Smithy:
      case BuildingType::Bakery:
      case BuildingType::GeneralStore:
      case BuildingType::Chapel:
      case BuildingType::TownHall:
        wall = s->style == SettlementStyle::Sandstone ? BlockState::SANDSTONE
               : s->style == SettlementStyle::Spruce || s->style == SettlementStyle::Snowy ? BlockState::SPRUCE_PLANKS
               : s->style == SettlementStyle::Savanna ? BlockState::PLASTER
                                                      : BlockState::PLANKS;
        roof = s->style == SettlementStyle::Sandstone ? BlockState::SANDSTONE
               : s->style == SettlementStyle::Snowy   ? BlockState::SNOW
                                                      : BlockState::ROOF_TILES_RED;
        pitched = s->style != SettlementStyle::Sandstone;
        break;
      case BuildingType::Tower:
        wall = BlockState::OFFICE_WINDOW, roof = BlockState::CONCRETE;
        break;
      case BuildingType::Townhouse:
        wall = BlockState::BRICKS, pitched = true;
        break;
      case BuildingType::Warehouse:
      case BuildingType::Factory:
      case BuildingType::Hangar:
        wall = BlockState::CORRUGATED_METAL, roof = BlockState::STEEL;
        break;
      default:
        wall = (b.seed & 1u) ? BlockState::BRICKS : BlockState::CONCRETE_PANEL, roof = BlockState::CONCRETE;
        break;
      }
      const float bx0 = static_cast<float>(b.plot.x0) - 0.5f, bx1 = static_cast<float>(b.plot.x1) + 0.5f;
      const float bz0 = static_cast<float>(b.plot.z0) - 0.5f, bz1 = static_cast<float>(b.plot.z1) + 0.5f;
      const int top = std::min(b.height > b.floor ? b.height : b.floor + 4 * b.storeys, CHUNK_SIZE_Y - 6);
      out.push_back({bx0, bz0, bx1, bz1, b.floor - 3, top - 1, wall});
      out.push_back({bx0, bz0, bx1, bz1, top, top, roof});
      if (pitched) { // a gable along the longer side, in two steps
        const bool alongX = b.plot.width() >= b.plot.depth();
        const float inset = static_cast<float>(std::min(b.plot.width(), b.plot.depth())) / 4.f;
        out.push_back({bx0 + (alongX ? 0.f : inset), bz0 + (alongX ? inset : 0.f), bx1 - (alongX ? 0.f : inset),
                       bz1 - (alongX ? inset : 0.f), top + 1, top + 2, roof});
      }
    }
  }
}

double WorldGenerator::averageGenerateMs() {
  const uint64_t count = generateCount.load();
  return count ? static_cast<double>(generateMicros.load()) / count / 1000.0 : 0.0;
}

} // namespace lve

#include "distant_terrain.hpp"

#include "world/lve_block.hpp"

// libs
#include <glm/gtc/packing.hpp>

// std
#include <algorithm>
#include <array>
#include <cmath>
#include <iostream>

namespace lve {

namespace {
int floorDivide(int a, int b) { return a >= 0 ? a / b : -((-a + b - 1) / b); }

// Corners 0-3 of each face in ChunkMesh's quad order (triangles 0,1,2 and 0,3,1), wound outwards like the
// chunk mesher's. Indexed like ChunkVertex::NORMALS.
struct FaceCorners {
  std::array<glm::vec3, 4> position; // -0.5 .. 0.5
  std::array<glm::vec2, 4> uv;
};
const std::array<FaceCorners, 6> &faceCorners() {
  static const std::array<FaceCorners, 6> corners = [] {
    constexpr Face FACES[6] = {Face::Top, Face::Bottom, Face::Left, Face::Right, Face::Nose, Face::Tail};
    std::array<FaceCorners, 6> result{};
    for (int f = 0; f < 6; f++) {
      const auto v = Block::faceVertices(FACES[f]);
      const bool flip = f == 1 || f == 3 || f == 5;
      const int order[4] = {flip ? 1 : 0, flip ? 0 : 1, 2, 4};
      for (int i = 0; i < 4; i++) {
        result[f].position[i] = v[order[i]].position;
        result[f].uv[i] = v[order[i]].uv;
      }
    }
    return result;
  }();
  return corners;
}

uint8_t unorm(float v) { return static_cast<uint8_t>(std::clamp(v * 255.f + 0.5f, 0.f, 255.f)); }

// One face of the box lo..hi (tile-local, -Y up).
void addFace(std::vector<ChunkVertex> &out, int face, glm::vec3 lo, glm::vec3 hi, BlockState block, bool topTexture,
             glm::vec3 tint, float skyLight) {
  const BlockProperties &p = blockProperties(block);
  const uint32_t tile = (topTexture ? p.top : p.side).tile;
  glm::vec4 colour = p.tint;
  if (p.biomeTint && (topTexture || !p.biomeTintTopOnly))
    colour *= glm::vec4{tint, 1.f};
  const FaceCorners &corners = faceCorners()[face];
  for (int i = 0; i < 4; i++) {
    const glm::vec3 at = glm::mix(lo, hi, corners.position[i] + 0.5f);
    ChunkVertex v{};
    for (int axis = 0; axis < 3; axis++)
      v.position[axis] = glm::packHalf1x16(at[axis]);
    v.position[3] = glm::packHalf1x16(static_cast<float>(tile));
    v.setNormalUvBlock(static_cast<uint32_t>(face), corners.uv[i], static_cast<uint32_t>(block));
    v.ao = 3;
    v.light[0] = unorm(skyLight);
    for (int c = 0; c < 4; c++)
      v.tint[c] = unorm(colour[c] * 0.5f);
    out.push_back(v);
  }
}
} // namespace

DistantTerrain::DistantTerrain(LveDevice &device, LveDeletionQueue &deletionQueue, LveUploadQueue &uploadQueue)
    : device{device}, deletionQueue{deletionQueue}, uploadQueue{uploadQueue} {}

DistantTerrain::~DistantTerrain() {
  stop();
  clear();
}

void DistantTerrain::retire(Tile &tile) {
  tile.dropped = true;
  if (!tile.ready)
    return; // still being built: its onReady comes back here
  deletionQueue.retire(std::move(tile.opaque));
  deletionQueue.retire(std::move(tile.water));
}

void DistantTerrain::clear() {
  for (auto &[key, tile] : tiles)
    retire(*tile);
  tiles.clear();
  selected.clear();
  opaqueDraws.clear();
  waterDraws.clear();
  generator.reset();
}

float DistantTerrain::distanceTo(Key key) const {
  const float size = static_cast<float>(tileSize(key.level));
  const glm::vec2 lo{static_cast<float>(key.x) * size, static_cast<float>(key.z) * size};
  return glm::length(glm::max(glm::max(lo - centre, centre - (lo + size)), glm::vec2{0.f}));
}

DistantTerrain::Tile *DistantTerrain::request(Key key) {
  auto it = tiles.find(key);
  if (it == tiles.end()) {
    missing.push_back(key);
    return nullptr;
  }
  it->second->lastUsed = frame;
  return it->second.get();
}

// Selects the best available tiles for this part of the quadtree; returns whether they cover all of it.
bool DistantTerrain::collect(Key key) {
  if (distanceTo(key) > reach)
    return true;
  // A column always covers about the same angle: tiles split once closer than SPLIT x their size.
  constexpr float SPLIT = 4.5f;
  const bool split = key.level > 0 && distanceTo(key) < SPLIT * static_cast<float>(tileSize(key.level - 1));
  const size_t before = selected.size();
  auto children = [&](auto &&visit) {
    bool all = true;
    for (int i = 0; i < 4; i++)
      all &= visit(Key{key.level - 1, key.x * 2 + (i & 1), key.z * 2 + (i >> 1)});
    return all;
  };
  Tile *own = request(key); // also kept as a stand-in while the finer tiles load
  if (split) {
    if (children([&](Key child) { return collect(child); }))
      return true;
    if (!own || !own->ready)
      return false; // show the parts that exist
    selected.resize(before);
  } else if (!own || !own->ready) {
    // Moving away: keep showing the finer tiles until this one is there.
    return key.level > 0 && children([&](Key child) {
             auto it = tiles.find(child);
             if (it == tiles.end() || !it->second->ready)
               return false;
             it->second->lastUsed = frame;
             selected.push_back(it->second.get());
             return true;
           });
  }
  selected.push_back(own);
  return true;
}

void DistantTerrain::select(glm::vec3 camera, float distance, const std::shared_ptr<const WorldGenerator> &world) {
  if (generator != world) {
    clear();
    generator = world;
  }
  frame++;
  centre = {camera.x, camera.z};
  reach = distance;
  selected.clear();
  missing.clear();
  opaqueDraws.clear();
  waterDraws.clear();

  const int root = tileSize(LEVELS - 1);
  const int x0 = floorDivide(static_cast<int>(std::floor(centre.x - reach)), root);
  const int x1 = floorDivide(static_cast<int>(std::floor(centre.x + reach)), root);
  const int z0 = floorDivide(static_cast<int>(std::floor(centre.y - reach)), root);
  const int z1 = floorDivide(static_cast<int>(std::floor(centre.y + reach)), root);
  for (int x = x0; x <= x1; x++)
    for (int z = z0; z <= z1; z++)
      collect({LEVELS - 1, x, z});

  // Coarse tiles first (they cover the most and stand in for the rest), then the nearest. The queue stays
  // short, so priorities follow the camera.
  const size_t slots = pool.threadCount() * 2;
  if (running < slots && !missing.empty()) {
    const size_t count = std::min(slots - running, missing.size());
    std::partial_sort(missing.begin(), missing.begin() + static_cast<ptrdiff_t>(count), missing.end(),
                      [&](const Key &a, const Key &b) {
                        return a.level != b.level ? a.level > b.level : distanceTo(a) < distanceTo(b);
                      });
    for (size_t i = 0; i < count; i++) {
      auto tile = std::make_shared<Tile>();
      tile->key = missing[i];
      tile->lastUsed = frame;
      tiles.emplace(missing[i], tile);
      running++;
      pool.enqueue([this, tile, world] { build(tile, *world); });
    }
  }

  // Tiles nothing asked for in a while.
  constexpr uint64_t KEEP_FRAMES = 300;
  if (frame % 60 == 0) {
    for (auto it = tiles.begin(); it != tiles.end();) {
      if (it->second->ready && it->second->lastUsed + KEEP_FRAMES < frame) {
        retire(*it->second);
        it = tiles.erase(it);
      } else {
        ++it;
      }
    }
  }
}

void DistantTerrain::sortDraws() {
  std::sort(opaqueDraws.begin(), opaqueDraws.end(),
            [](const auto &a, const auto &b) { return a.distanceSquared < b.distanceSquared; });
  std::sort(waterDraws.begin(), waterDraws.end(),
            [](const auto &a, const auto &b) { return a.distanceSquared > b.distanceSquared; });
}

void DistantTerrain::build(const std::shared_ptr<Tile> &tile, const WorldGenerator &world) {
  UploadBatch batch;
  if (!tile->dropped) {
    const int level = tile->key.level;
    const int cell = BASE_CELL << level;
    const int size = tileSize(level);
    const int x0 = tile->key.x * size, z0 = tile->key.z * size;
    const int chunks = size / CHUNK_SIZE_X;
    const int cellsPerChunk = CHUNK_SIZE_X / cell;

    // Columns, sampled near the middle of each cell, with one cell of the neighbours around the tile.
    constexpr int GRID = CELLS + 2;
    std::vector<DistantColumn> columns(static_cast<size_t>(GRID) * GRID);
    const int middle = cell / 2 / BASE_CELL * BASE_CELL;
    for (int i = 0; i < GRID; i++)
      for (int k = 0; k < GRID; k++)
        columns[i * GRID + k] = world.distantColumn(x0 + (i - 1) * cell + middle, z0 + (k - 1) * cell + middle);
    auto column = [&](int i, int k) -> DistantColumn & { return columns[(i + 1) * GRID + (k + 1)]; };

    const size_t chunkCount = static_cast<size_t>(chunks) * chunks;
    std::vector<std::vector<ChunkVertex>> opaque(DIRECTIONS * chunkCount), water(chunkCount);
    int minHeight = CHUNK_SIZE_Y, maxHeight = 0;
    // Block tops and bottoms in tile-local y (-Y is up; blocks are centred on integers).
    auto topY = [](int height) { return static_cast<float>(CHUNK_SIZE_Y - height) - 0.5f; };
    auto bottomY = [](int height) { return static_cast<float>(CHUNK_SIZE_Y - height) + 0.5f; };

    // Trees: boxes up close; further out, whole wooded columns are raised and covered in leaves.
    std::vector<DistantBox> boxes;
    if (level <= 1) {
      const int first = floorDivide(x0, WorldGenerator::DISTANT_TREE_CELL);
      const int firstZ = floorDivide(z0, WorldGenerator::DISTANT_TREE_CELL);
      const int count = size / WorldGenerator::DISTANT_TREE_CELL + 1;
      std::vector<DistantBox> tree;
      for (int i = 0; i <= count; i++)
        for (int k = 0; k <= count; k++) {
          tree.clear();
          bool inside = true;
          world.distantTree(first + i, firstZ + k,
                            [&](int x, int z) {
                              inside = x >= x0 && z >= z0 && x < x0 + size && z < z0 + size;
                              return inside ? column((x - x0) / cell, (z - z0) / cell) : DistantColumn{};
                            },
                            tree);
          if (inside && level == 0)
            boxes.insert(boxes.end(), tree.begin(), tree.end());
          else if (inside && !tree.empty()) { // one box for the whole tree
            DistantBox box = tree.front();
            box.h1 = tree.back().h1;
            boxes.push_back(box);
          }
        }
    } else {
      std::vector<DistantColumn> ground = columns;
      std::vector<DistantBox> tree;
      for (int i = -1; i <= CELLS; i++)
        for (int k = -1; k <= CELLS; k++) {
          const DistantColumn &c = ground[(i + 1) * GRID + (k + 1)];
          if (c.water >= 0 || c.settled)
            continue;
          // Sample a few of the column's tree spots.
          const int step = cell / 3;
          int trees = 0, top = 0;
          BlockState leaf = BlockState::LEAVES;
          for (int s = 0; s < 9; s++) {
            tree.clear();
            world.distantTree(floorDivide(x0 + i * cell + (s % 3) * step, WorldGenerator::DISTANT_TREE_CELL),
                              floorDivide(z0 + k * cell + (s / 3) * step, WorldGenerator::DISTANT_TREE_CELL),
                              [&](int, int) { return c; }, tree);
            if (tree.empty() || tree.back().block == BlockState::CACTUS)
              continue;
            trees++;
            top += tree.back().h1 - c.height;
            leaf = tree.back().block;
          }
          if (trees >= 4) {
            DistantColumn &wooded = column(i, k);
            wooded.height = std::min(c.height + top / trees - 1, CHUNK_SIZE_Y - 1);
            wooded.surface = wooded.cliff = leaf;
          }
        }
    }
    world.distantBuildings(x0, z0, x0 + size, z0 + size, boxes);

    // How steep the ground looks: a shore drops to the water, not to the bed under it.
    auto visibleHeight = [](const DistantColumn &c) { return std::max(c.height, c.water); };
    constexpr int DX[4] = {-1, 1, 0, 0}, DZ[4] = {0, 0, 1, -1}; // faces 2..5 of ChunkVertex::NORMALS
    for (int i = 0; i < CELLS; i++) {
      for (int k = 0; k < CELLS; k++) {
        const DistantColumn &c = column(i, k);
        const size_t chunk = static_cast<size_t>(i / cellsPerChunk) * chunks + k / cellsPerChunk;
        const glm::vec3 lo{static_cast<float>(i * cell) - 0.5f, topY(c.height), static_cast<float>(k * cell) - 0.5f};
        const glm::vec3 hi = lo + glm::vec3{cell, 0.f, cell};
        minHeight = std::min(minHeight, c.height);
        maxHeight = std::max(maxHeight, std::max(c.height, c.water));

        int drop = 0;
        for (int side = 0; side < 4; side++)
          drop = std::max(drop, c.height - visibleHeight(column(i + DX[side], k + DZ[side])));
        const float light = c.water >= 0 ? std::max(0.f, 1.f - static_cast<float>(c.water - c.height) * 2.f / 15.f) : 1.f;
        const bool steep = drop > cell; // steeper than 45 degrees
        addFace(opaque[chunk], 0, lo, hi, steep ? c.cliff : c.surface, true, c.tint, light);

        for (int side = 0; side < 4; side++) {
          const int ni = i + DX[side], nk = k + DZ[side];
          int bottom = column(ni, nk).height + 1; // lowest visible block of this side
          // Skirts where another level of detail or a real chunk may meet this column, against gaps.
          const bool tileEdge = ni < 0 || nk < 0 || ni >= CELLS || nk >= CELLS;
          // (Only the two finest levels come close enough to meet real chunks.)
          if (tileEdge || (level <= 1 && (ni / cellsPerChunk != i / cellsPerChunk || nk / cellsPerChunk != k / cellsPerChunk)))
            bottom = std::min(bottom, c.height + 1) - 2 * cell;
          bottom = std::max(bottom, 1);
          // Gentle steps show the surface block's side like real ones, cliffs show rock; tall ones in pieces so the texture isn't
          // stretched too far.
          const bool cliff = c.height - visibleHeight(column(ni, nk)) > cell;
          const BlockState block = cliff ? c.cliff : c.surface;
          const int piece = std::max(cell, (c.height - bottom + 1 + 5) / 6);
          for (int h = c.height; h >= bottom; h -= piece) {
            const int low = std::max(bottom, h - piece + 1);
            addFace(opaque[(1 + side) * chunkCount + chunk], 2 + side, {lo.x, topY(h), lo.z}, {hi.x, bottomY(low), hi.z}, block, false, c.tint,
                    light);
          }
        }

        if (c.water >= 0) {
          const BlockState block = c.frozen ? BlockState::ICE : BlockState::WATER;
          const float surface = topY(c.water) + blockProperties(block).surfaceDrop;
          auto &sheet = water[chunk];
          const size_t firstVertex = sheet.size();
          addFace(sheet, 0, {lo.x, surface, lo.z}, {hi.x, surface, hi.z}, block, true, c.tint, 1.f);
          // Depth at each corner: the average of the four columns around it, so shores fade out.
          for (int corner = 0; corner < 4 && !c.frozen; corner++) {
            const glm::vec3 at = faceCorners()[0].position[corner];
            const int si = at.x > 0.f ? 1 : -1, sk = at.z > 0.f ? 1 : -1;
            float depth = 0.f;
            for (const auto &n : {glm::ivec2{0, 0}, glm::ivec2{si, 0}, glm::ivec2{0, sk}, glm::ivec2{si, sk}}) {
              const DistantColumn &other = column(i + n.x, k + n.y);
              if (other.water >= 0)
                depth += static_cast<float>(std::min(other.water - other.height, 63));
            }
            sheet[firstVertex + corner].fluidDepth = static_cast<uint8_t>(std::clamp(depth, 0.f, 255.f)); // average x 4
          }
        }
      }
    }

    for (const DistantBox &box : boxes) {
      const int cx = std::clamp((static_cast<int>(std::floor((box.x0 + box.x1) * 0.5f)) - x0) / CHUNK_SIZE_X, 0, chunks - 1);
      const int cz = std::clamp((static_cast<int>(std::floor((box.z0 + box.z1) * 0.5f)) - z0) / CHUNK_SIZE_Z, 0, chunks - 1);
      const size_t chunk = static_cast<size_t>(cx) * chunks + cz;
      maxHeight = std::max(maxHeight, box.h1);
      const int piece = std::max(8, (box.h1 - box.h0 + 1 + 7) / 8); // buildings: repeat the windows
      for (int face = 0; face < 6; face++) {
        if (face == 1)
          continue;
        for (int h = box.h1; h >= box.h0; h -= piece) {
          const int low = face == 0 ? box.h0 : std::max(box.h0, h - piece + 1);
          addFace(opaque[(face == 0 ? 0 : face - 1) * chunkCount + chunk], face, {box.x0 - x0, topY(h), box.z0 - z0}, {box.x1 - x0, bottomY(low), box.z1 - z0}, box.block,
                  face == 0, box.tint, 1.f);
          if (face == 0)
            break;
        }
      }
    }

    // Join the chunks' faces into one buffer per kind.
    auto finish = [&](std::vector<std::vector<ChunkVertex>> &parts, std::vector<uint32_t> &start) {
      std::vector<ChunkVertex> all;
      for (auto &part : parts) {
        start.push_back(static_cast<uint32_t>(all.size() / 4 * 6));
        if ((all.size() + part.size()) / 4 <= ChunkMesh::MAX_INDEXED_QUADS)
          all.insert(all.end(), part.begin(), part.end());
      }
      start.push_back(static_cast<uint32_t>(all.size() / 4 * 6));
      return all.empty() ? nullptr : ChunkMesh::createFromQuads(device, all, batch);
    };
    try {
      tile->opaque = finish(opaque, tile->opaqueStart);
      tile->water = finish(water, tile->waterStart);
    } catch (const std::exception &e) { // out of memory: this tile stays empty
      std::cerr << "Distant terrain upload failed: " << e.what() << std::endl;
      batch = UploadBatch{};
      tile->opaque.reset();
      tile->water.reset();
    }
    tile->minHeight = minHeight - 2 * cell;
    tile->maxHeight = maxHeight;
  }
  batch.onReady = [this, tile] {
    running--;
    tile->ready = true;
    if (tile->dropped)
      retire(*tile); // dropped while it was being built
  };
  uploadQueue.submit(std::move(batch));
}

} // namespace lve

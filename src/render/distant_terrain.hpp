#pragma once

#include "engine/lve_deletion_queue.hpp"
#include "engine/lve_device.hpp"
#include "engine/lve_thread_pool.h"
#include "engine/lve_upload_queue.hpp"
#include "world/chunk_mesh.hpp"
#include "world/world_generator.hpp"

// libs
#include <glm/glm.hpp>

// std
#include <atomic>
#include <cstdint>
#include <memory>
#include <unordered_map>
#include <vector>

namespace lve {

// One mesh of simplified terrain to draw, with the parts that aren't hidden by real chunks.
struct DistantDraw {
  const ChunkMesh *mesh;
  glm::vec3 origin;
  glm::vec3 lo, hi; // world bounds
  float distanceSquared;
  std::vector<std::pair<uint32_t, uint32_t>> ranges; // first vertex, vertex count
};

// Terrain beyond the real chunks, in the spirit of Minecraft's Distant Horizons: a quadtree of tiles, each
// CELLS x CELLS columns whose size doubles with distance, built on worker threads straight from the
// generator's column description (no chunks, no light, no caves). It also stands in for real chunks that
// haven't been meshed yet. Player edits don't show up in it.
//
// Main thread only, except the jobs it runs itself.
class DistantTerrain {
public:
  static constexpr int CELLS = 32;         // columns per tile side
  static constexpr int DIRECTIONS = 5;     // face groups: up and four sides
  static constexpr int LEVELS = 4;         // column size 4, 8, 16, 32 blocks
  static constexpr int BASE_CELL = WorldGenerator::DISTANT_GRID;
  static constexpr int MAX_CHUNKS = 128;   // largest distance (chunks)

  DistantTerrain(LveDevice &device, LveDeletionQueue &deletionQueue, LveUploadQueue &uploadQueue);
  ~DistantTerrain();
  DistantTerrain(const DistantTerrain &) = delete;
  DistantTerrain &operator=(const DistantTerrain &) = delete;

  // Picks this frame's tiles out to `distance` blocks and queues missing ones, nearest first.
  // `covered(cx, cz)`: whether the real chunk is there to be drawn (its part of the tile is skipped).
  template <typename Covered>
  void update(glm::vec3 camera, float distance, const std::shared_ptr<const WorldGenerator> &generator,
              Covered &&covered) {
    select(camera, distance, generator);
    for (const Tile *tile : selected)
      addDraws(*tile, camera, [&](int cx, int cz) { return covered(cx, cz); });
    sortDraws();
  }
  void clear(); // drops every tile (world reset, or switched off)

  const std::vector<DistantDraw> &opaque() const { return opaqueDraws; } // near to far
  const std::vector<DistantDraw> &water() const { return waterDraws; }   // far to near
  size_t tileCount() const { return tiles.size(); }

  // Waits for running jobs; call before the device goes idle at shutdown.
  void stop() { pool.shutdown(); }

private:
  struct Key {
    int level, x, z; // x/z in units of the tile's size
    bool operator==(const Key &o) const { return level == o.level && x == o.x && z == o.z; }
  };
  struct KeyHash {
    size_t operator()(const Key &k) const noexcept {
      return static_cast<uint32_t>(k.x) * 73856093u ^ static_cast<uint32_t>(k.z) * 19349663u ^
             static_cast<uint32_t>(k.level) * 83492791u;
    }
  };
  struct Tile {
    Key key;
    bool ready = false; // main thread
    std::atomic<bool> dropped{false};
    uint64_t lastUsed = 0;
    std::shared_ptr<ChunkMesh> opaque, water; // null if there's nothing of the kind
    // Faces are grouped by direction (up, then the four sides; water only has the first), then by chunk
    // (row-major, x first): those of direction d in chunk i start at start[d * chunks^2 + i].
    std::vector<uint32_t> opaqueStart, waterStart;
    int minHeight = 0, maxHeight = 0;
  };

  static int tileSize(int level) { return (BASE_CELL * CELLS) << level; }

  void select(glm::vec3 camera, float distance, const std::shared_ptr<const WorldGenerator> &generator);
  bool collect(Key key);
  Tile *request(Key key);
  float distanceTo(Key key) const;
  void build(const std::shared_ptr<Tile> &tile, const WorldGenerator &generator);
  void retire(Tile &tile);
  void sortDraws();

  template <typename Covered> void addDraws(const Tile &tile, glm::vec3 camera, Covered &&covered) {
    const int size = tileSize(tile.key.level);
    const int chunks = size / CHUNK_SIZE_X;
    const int cx0 = tile.key.x * chunks, cz0 = tile.key.z * chunks;
    hidden.assign(static_cast<size_t>(chunks) * chunks, 0);
    for (int i = 0; i < chunks * chunks; i++)
      hidden[i] = covered(cx0 + i / chunks, cz0 + i % chunks);
    for (const bool water : {false, true}) {
      const auto &mesh = water ? tile.water : tile.opaque;
      if (!mesh)
        continue;
      const auto &start = water ? tile.waterStart : tile.opaqueStart;
      DistantDraw draw;
      draw.mesh = mesh.get();
      draw.origin = {cx0 * CHUNK_SIZE_X, 0.f, cz0 * CHUNK_SIZE_Z};
      // Sides are only visible from the side they face (order: -x, +x, +z, -z); up always is, unless the
      // camera is below everything.
      constexpr float MARGIN = 24.f; // trees and buildings may stick out over the edge
      const glm::vec3 far = draw.origin + glm::vec3{size, 0.f, size};
      const bool facing[DIRECTIONS] = {true, camera.x < far.x + MARGIN, camera.x > draw.origin.x - MARGIN,
                                       camera.z > draw.origin.z - MARGIN, camera.z < far.z + MARGIN};
      for (int i = 0; i + 1 < static_cast<int>(start.size()); i++) {
        const uint32_t count = start[i + 1] - start[i];
        if (count == 0 || hidden[i % (chunks * chunks)] || !facing[i / (chunks * chunks)])
          continue;
        if (!draw.ranges.empty() && draw.ranges.back().first + draw.ranges.back().second == start[i])
          draw.ranges.back().second += count;
        else
          draw.ranges.emplace_back(start[i], count);
      }
      if (draw.ranges.empty())
        continue;
      constexpr float OVERHANG = 24.f; // trees and buildings may stick out over the edge
      draw.lo = draw.origin + glm::vec3{-OVERHANG, CHUNK_SIZE_Y - tile.maxHeight - 1.f, -OVERHANG};
      draw.hi = draw.origin + glm::vec3{size + OVERHANG, CHUNK_SIZE_Y - tile.minHeight + 1.f, size + OVERHANG};
      const glm::vec2 centre{draw.origin.x + size * 0.5f - camera.x, draw.origin.z + size * 0.5f - camera.z};
      draw.distanceSquared = glm::dot(centre, centre);
      (water ? waterDraws : opaqueDraws).push_back(std::move(draw));
    }
  }

  LveDevice &device;
  LveDeletionQueue &deletionQueue;
  LveUploadQueue &uploadQueue;

  std::unordered_map<Key, std::shared_ptr<Tile>, KeyHash> tiles;
  std::shared_ptr<const WorldGenerator> generator; // the one the tiles were built from
  uint64_t frame = 0;
  glm::vec2 centre{0.f};
  float reach = 0.f;
  size_t running = 0; // jobs queued or running
  std::vector<const Tile *> selected;
  std::vector<Key> missing;
  std::vector<uint8_t> hidden;
  std::vector<DistantDraw> opaqueDraws, waterDraws;

  LveThreadPool pool{2};
};

} // namespace lve

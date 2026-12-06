#pragma once

#include "block_types.hpp"
#include "lve_chunk_size.hpp"

// libs
#include <glm/glm.hpp>

// std
#include <cmath>
#include <cstddef>
#include <functional>
#include <map>
#include <mutex>
#include <shared_mutex>
#include <unordered_map>
#include <utility>
#include <vector>

namespace lve {

struct BlockPosHash {
  size_t operator()(const glm::ivec3 &p) const {
    size_t h = std::hash<int>{}(p.x);
    h ^= std::hash<int>{}(p.y) + 0x9e3779b9 + (h << 6) + (h >> 2);
    h ^= std::hash<int>{}(p.z) + 0x9e3779b9 + (h << 6) + (h >> 2);
    return h;
  }
};
using BlockEdits = std::unordered_map<glm::ivec3, BlockState, BlockPosHash>;

// Player changes on top of the procedural terrain (which is a pure function of position).
// Positions are world x/z and chunk-local y, like LveWorld::getBlock. Kept per chunk column so
// a mesh job can copy just the part it can see, and kept when chunks unload.
//
// Thread-safe: the main thread writes and queries; meshing jobs take snapshots.
class LveWorldEdits {
public:
  void set(glm::ivec3 pos, BlockState state) {
    std::unique_lock lock(mutex);
    buckets[bucketOf(pos.x, pos.z)][pos] = state;
  }

  bool get(glm::ivec3 pos, BlockState &out) const {
    std::shared_lock lock(mutex);
    const auto bucket = buckets.find(bucketOf(pos.x, pos.z));
    if (bucket == buckets.end())
      return false;
    const auto it = bucket->second.find(pos);
    if (it == bucket->second.end())
      return false;
    out = it->second;
    return true;
  }

  // Edits in chunk (cx, cz) and its 8 neighbours: everything that chunk's mesher can see
  // (faces and water depth look at most one block across the border).
  BlockEdits snapshotAround(int cx, int cz) const {
    BlockEdits snapshot;
    std::shared_lock lock(mutex);
    for (int dx = -1; dx <= 1; dx++) {
      for (int dz = -1; dz <= 1; dz++) {
        const auto bucket = buckets.find({cx + dx, cz + dz});
        if (bucket != buckets.end())
          snapshot.insert(bucket->second.begin(), bucket->second.end());
      }
    }
    return snapshot;
  }

  void clear() {
    std::unique_lock lock(mutex);
    buckets.clear();
  }

  size_t count() const {
    std::shared_lock lock(mutex);
    size_t total = 0;
    for (const auto &[key, bucket] : buckets)
      total += bucket.size();
    return total;
  }

  std::vector<std::pair<glm::ivec3, BlockState>> snapshotAll() const {
    std::shared_lock lock(mutex);
    std::vector<std::pair<glm::ivec3, BlockState>> out;
    size_t total = 0;
    for (const auto &[key, bucket] : buckets)
      total += bucket.size();
    out.reserve(total);
    for (const auto &[key, bucket] : buckets) {
      for (const auto &[pos, state] : bucket)
        out.emplace_back(pos, state);
    }
    return out;
  }

  void applyBatch(const std::vector<std::pair<glm::ivec3, BlockState>> &batch) {
    std::unique_lock lock(mutex);
    for (const auto &[pos, state] : batch)
      buckets[bucketOf(pos.x, pos.z)][pos] = state;
  }

private:
  static std::pair<int, int> bucketOf(int x, int z) {
    return {static_cast<int>(std::floor(static_cast<double>(x) / CHUNK_SIZE_X)),
            static_cast<int>(std::floor(static_cast<double>(z) / CHUNK_SIZE_Z))};
  }

  mutable std::shared_mutex mutex;
  std::map<std::pair<int, int>, BlockEdits> buckets;
};

} // namespace lve

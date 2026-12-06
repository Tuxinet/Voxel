#pragma once

#include "block_entity.hpp"
#include "boat_sim.hpp"
#include "dropped_items.hpp"
#include "inventory.hpp"
#include "player_vitals.hpp"
#include "trade_registry.hpp"
#include "world/server_world.hpp"

// libs
#include <glm/glm.hpp>

// std
#include <cstdint>
#include <string>
#include <unordered_map>

namespace lve {

struct SavedPlayerRecord {
  glm::vec3 feet{0.f};
  glm::vec3 rotation{0.f};
  bool creative = false;
  PlayerVitals vitals{};
  Inventory inventory{};
  Dimension dimension = Dimension::Overworld;
};

struct DimensionSaveData {
  std::vector<std::pair<glm::ivec3, BlockState>> edits;
  BlockEntityMap blockEntities;
  std::vector<DroppedItem> droppedItems;
  std::vector<BoatSnapshot> boats;
};

struct WorldSaveData {
  int32_t seed = 1337;
  float timeOfDay = 10.f;
  uint64_t tickCount = 0;
  int64_t dayCount = 0;
  std::vector<std::pair<glm::ivec3, BlockState>> edits;
  BlockEntityMap blockEntities;
  std::vector<DroppedItem> droppedItems;
  std::vector<BoatSnapshot> boats;
  std::unordered_map<std::string, SavedPlayerRecord> players;
  DimensionSaveData garage{};
  std::unordered_map<uint32_t, int64_t> deadResidents;
  std::unordered_map<uint64_t, ShopStockRecord> shopStock;
};

// Default world save directory: $VOXEL_WORLD_DIR, else $XDG_DATA_HOME/voxel/worlds/default,
// else ~/.local/share/voxel/worlds/default.
std::string defaultWorldDirectory();

// Atomically writes `<worldDir>/world.vxw` (temp file + rename).
bool saveWorldToDirectory(const std::string &worldDir, const WorldSaveData &data);

// Loads `<worldDir>/world.vxw` if present. Returns false if file doesn't exist or is corrupt.
bool loadWorldFromDirectory(const std::string &worldDir, WorldSaveData &out);

} // namespace lve

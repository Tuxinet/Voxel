#pragma once

#include "inventory.hpp"
#include "item_types.hpp"
#include "world/server_world.hpp"

// libs
#include <glm/glm.hpp>

// std
#include <cstdint>
#include <vector>

namespace lve {

struct DroppedItem {
  uint32_t id = 0;
  ItemStack stack{};
  glm::vec3 pos{0.f}; // world centre (-Y up)
  glm::vec3 vel{0.f};
  float age = 0.f;         // seconds alive (despawns at 300s)
  float pickupDelay = 0.f; // seconds before any player can collect it
};

// Headless simulation of 3D dropped item entities: gravity, voxel collision, stack merging,
// magnet pull toward nearby players, and despawn.
class DroppedItemSim {
public:
  static constexpr float DESPAWN_SECONDS = 300.f;
  static constexpr float MERGE_RADIUS = 1.5f;
  static constexpr float MAGNET_RADIUS = 1.85f;
  static constexpr float PICKUP_RADIUS = 0.75f;

  uint32_t spawn(ItemStack stack, glm::vec3 pos, glm::vec3 vel = {0.f, -2.5f, 0.f}, float pickupDelay = 0.35f);
  void update(float dt, ServerWorld &world);

  // Pulls nearby eligible drops toward `playerCentre` and adds collected stacks to `inventory`.
  // Returns true if any item was collected.
  bool collectForPlayer(float dt, glm::vec3 playerCentre, Inventory &inventory);

  void clear() { items.clear(); }
  const std::vector<DroppedItem> &all() const { return items; }
  std::vector<DroppedItem> &allMut() { return items; }
  void setNextId(uint32_t id) { nextId = id; }

private:
  std::vector<DroppedItem> items;
  uint32_t nextId = 1;
};

} // namespace lve

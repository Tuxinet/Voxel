#pragma once

#include "item_types.hpp"
#include "world/lve_world_edits.hpp"

// libs
#include <glm/glm.hpp>

// std
#include <array>
#include <cstdint>
#include <functional>
#include <unordered_map>
#include <vector>

namespace lve {

struct FurnaceState {
  ItemStack input{};
  ItemStack fuel{};
  ItemStack output{};
  float burnTime = 0.f;     // seconds remaining of current fuel item
  float burnDuration = 0.f; // total burn duration of current fuel item (for UI flame bar)
  float cookTime = 0.f;     // progress on current input item
  float cookDuration = 8.f; // required cook time (for UI arrow bar)

  bool isLit() const { return burnTime > 0.f; }
  float burnFraction() const { return burnDuration > 0.f ? (burnTime / burnDuration) : 0.f; }
  float cookFraction() const { return cookDuration > 0.f ? (cookTime / cookDuration) : 0.f; }

  // Advances furnace by `dt` seconds. Sets `litChanged` if isLit() toggled, returns true if any
  // slot or timer meaningfully updated (for syncing viewers).
  bool tick(float dt, bool &litChanged);
};

struct ChestState {
  static constexpr size_t SLOT_COUNT = 27;
  std::array<ItemStack, SLOT_COUNT> slots{};
};

struct BlockEntity {
  enum class Kind : uint8_t { Furnace = 0, Chest = 1 };

  Kind kind = Kind::Furnace;
  FurnaceState furnace{};
  ChestState chest{};

  std::vector<ItemStack> takeAllItems();
};

// Stores stateful block entities (Furnaces, Chests) keyed by world block coordinate.
class BlockEntityMap {
public:
  BlockEntity *find(glm::ivec3 pos);
  const BlockEntity *find(glm::ivec3 pos) const;

  BlockEntity &getOrCreate(glm::ivec3 pos, BlockEntity::Kind kind);
  // Removes the block entity at `pos` and returns any items stored inside it (to spawn as drops).
  std::vector<ItemStack> remove(glm::ivec3 pos);

  void clear() { entities.clear(); }
  size_t size() const { return entities.size(); }

  const std::unordered_map<glm::ivec3, BlockEntity, BlockPosHash> &all() const { return entities; }
  std::unordered_map<glm::ivec3, BlockEntity, BlockPosHash> &allMut() { return entities; }

  // Ticks all furnaces. Calls `onLitChanged(pos, nowLit)` when a furnace lights up or goes out,
  // and `onDirty(pos)` whenever a furnace's state changes.
  void tickAll(float dt, const std::function<void(glm::ivec3, bool)> &onLitChanged,
               const std::function<void(glm::ivec3)> &onDirty = nullptr);

private:
  std::unordered_map<glm::ivec3, BlockEntity, BlockPosHash> entities;
};

} // namespace lve

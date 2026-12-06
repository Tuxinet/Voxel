#include "block_entity.hpp"
#include "recipe_registry.hpp"

// std
#include <algorithm>

namespace lve {

bool FurnaceState::tick(float dt, bool &litChanged) {
  litChanged = false;
  const bool wasLit = isLit();
  bool dirty = false;

  if (burnTime > 0.f) {
    burnTime = std::max(0.f, burnTime - dt);
    dirty = true;
  }

  const auto recipe = input.empty() ? std::nullopt : RecipeRegistry::instance().matchSmelt(input.id);
  bool canSmelt = false;
  if (recipe) {
    if (output.empty()) {
      canSmelt = true;
    } else if (output.canStackWith(recipe->output) && output.count + recipe->output.count <= output.maxStack()) {
      canSmelt = true;
    }
  }

  // Ignite a new fuel item if we have something smelt-able and aren't burning.
  if (burnTime <= 0.f && canSmelt && !fuel.empty()) {
    const float fSec = RecipeRegistry::instance().fuelSeconds(fuel.id);
    if (fSec > 0.f) {
      const bool wasLavaBucket = (fuel.id == ItemId::LAVA_BUCKET);
      burnTime = fSec;
      burnDuration = fSec;
      if (wasLavaBucket) {
        fuel = ItemStack::make(ItemId::BUCKET, 1);
      } else {
        fuel.count -= 1;
        if (fuel.count == 0)
          fuel.clear();
      }
      dirty = true;
    }
  }

  if (burnTime > 0.f && canSmelt) {
    cookDuration = recipe->cookSeconds;
    cookTime += dt;
    dirty = true;
    if (cookTime >= cookDuration) {
      cookTime = 0.f;
      if (output.empty())
        output = recipe->output;
      else
        output.count += recipe->output.count;
      input.count -= 1;
      if (input.count == 0)
        input.clear();
    }
  } else if (cookTime > 0.f) {
    cookTime = std::max(0.f, cookTime - dt * 2.f);
    dirty = true;
  }

  litChanged = (wasLit != isLit());
  return dirty || litChanged;
}

std::vector<ItemStack> BlockEntity::takeAllItems() {
  std::vector<ItemStack> out;
  if (kind == Kind::Furnace) {
    if (!furnace.input.empty()) {
      out.push_back(furnace.input);
      furnace.input.clear();
    }
    if (!furnace.fuel.empty()) {
      out.push_back(furnace.fuel);
      furnace.fuel.clear();
    }
    if (!furnace.output.empty()) {
      out.push_back(furnace.output);
      furnace.output.clear();
    }
  } else {
    for (auto &s : chest.slots) {
      if (!s.empty()) {
        out.push_back(s);
        s.clear();
      }
    }
  }
  return out;
}

BlockEntity *BlockEntityMap::find(glm::ivec3 pos) {
  auto it = entities.find(pos);
  return it == entities.end() ? nullptr : &it->second;
}

const BlockEntity *BlockEntityMap::find(glm::ivec3 pos) const {
  auto it = entities.find(pos);
  return it == entities.end() ? nullptr : &it->second;
}

BlockEntity &BlockEntityMap::getOrCreate(glm::ivec3 pos, BlockEntity::Kind kind) {
  auto it = entities.find(pos);
  if (it != entities.end() && it->second.kind == kind)
    return it->second;
  BlockEntity e{};
  e.kind = kind;
  return entities.insert_or_assign(pos, e).first->second;
}

std::vector<ItemStack> BlockEntityMap::remove(glm::ivec3 pos) {
  auto it = entities.find(pos);
  if (it == entities.end())
    return {};
  auto dropped = it->second.takeAllItems();
  entities.erase(it);
  return dropped;
}

void BlockEntityMap::tickAll(float dt, const std::function<void(glm::ivec3, bool)> &onLitChanged,
                             const std::function<void(glm::ivec3)> &onDirty) {
  for (auto &[pos, entity] : entities) {
    if (entity.kind != BlockEntity::Kind::Furnace)
      continue;
    bool litChanged = false;
    const bool dirty = entity.furnace.tick(dt, litChanged);
    if (litChanged && onLitChanged)
      onLitChanged(pos, entity.furnace.isLit());
    if (dirty && onDirty)
      onDirty(pos);
  }
}

} // namespace lve

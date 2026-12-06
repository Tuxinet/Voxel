#include "dropped_items.hpp"

// std
#include <algorithm>
#include <cmath>

namespace lve {

namespace {
constexpr float GRAVITY = 22.f;
constexpr float HALF_SIZE = 0.14f;
constexpr float SKIN = 1e-3f;

int blockIdx(float c) { return static_cast<int>(std::floor(c + 0.5f)); }
} // namespace

uint32_t DroppedItemSim::spawn(ItemStack stack, glm::vec3 pos, glm::vec3 vel, float pickupDelay) {
  if (stack.empty())
    return 0;
  DroppedItem d{};
  d.id = nextId++;
  d.stack = stack;
  d.pos = pos;
  d.vel = vel;
  d.age = 0.f;
  d.pickupDelay = pickupDelay;
  items.push_back(d);
  return d.id;
}

void DroppedItemSim::update(float dt, ServerWorld &world) {
  dt = std::min(dt, 0.1f);
  for (auto &d : items) {
    d.age += dt;
    d.pickupDelay = std::max(0.f, d.pickupDelay - dt);

    const BlockState inBlock = world.blockAtPosition(d.pos);
    if (inBlock == BlockState::WATER) {
      d.vel.y = std::max(d.vel.y - 6.f * dt, -1.5f); // gently floats in water
      d.vel *= std::exp(-3.f * dt);
    } else {
      d.vel.y = std::min(d.vel.y + GRAVITY * dt, 30.f);
    }

    // Horizontal motion + wall stop.
    auto blockedAt = [&](glm::vec3 p) {
      return blockProperties(world.getBlock(blockIdx(p.x), blockIdx(p.y), blockIdx(p.z))).solid;
    };
    const glm::vec3 tryX = d.pos + glm::vec3{d.vel.x * dt, 0.f, 0.f};
    if (!blockedAt(tryX))
      d.pos.x = tryX.x;
    else
      d.vel.x = 0.f;

    const glm::vec3 tryZ = d.pos + glm::vec3{0.f, 0.f, d.vel.z * dt};
    if (!blockedAt(tryZ))
      d.pos.z = tryZ.z;
    else
      d.vel.z = 0.f;

    // Vertical motion (+Y is down).
    const float nextY = d.pos.y + d.vel.y * dt;
    if (d.vel.y >= 0.f) {
      const int floorCellY = blockIdx(nextY + HALF_SIZE);
      if (blockProperties(world.getBlock(blockIdx(d.pos.x), floorCellY, blockIdx(d.pos.z))).solid) {
        d.pos.y = floorCellY - 0.5f - HALF_SIZE - SKIN;
        d.vel.y = 0.f;
        d.vel.x *= std::exp(-10.f * dt);
        d.vel.z *= std::exp(-10.f * dt);
      } else {
        d.pos.y = nextY;
      }
    } else {
      const int ceilCellY = blockIdx(nextY - HALF_SIZE);
      if (blockProperties(world.getBlock(blockIdx(d.pos.x), ceilCellY, blockIdx(d.pos.z))).solid) {
        d.vel.y = 0.f;
      } else {
        d.pos.y = nextY;
      }
    }
  }

  // Merge nearby identical stacks.
  const float mergeSq = MERGE_RADIUS * MERGE_RADIUS;
  for (size_t i = 0; i < items.size(); i++) {
    if (items[i].stack.empty())
      continue;
    for (size_t j = i + 1; j < items.size(); j++) {
      if (items[j].stack.empty() || !items[i].stack.canStackWith(items[j].stack))
        continue;
      const glm::vec3 diff = items[i].pos - items[j].pos;
      if (glm::dot(diff, diff) <= mergeSq) {
        const uint16_t space = static_cast<uint16_t>(items[i].stack.maxStack() - items[i].stack.count);
        const uint16_t move = std::min(space, items[j].stack.count);
        if (move > 0) {
          items[i].stack.count += move;
          items[j].stack.count -= move;
          items[i].age = std::min(items[i].age, items[j].age);
          if (items[j].stack.count == 0)
            items[j].stack.clear();
        }
      }
    }
  }

  // Erase empty or expired drops.
  items.erase(std::remove_if(items.begin(), items.end(),
                             [](const DroppedItem &d) { return d.stack.empty() || d.age >= DESPAWN_SECONDS; }),
              items.end());
}

bool DroppedItemSim::collectForPlayer(float dt, glm::vec3 playerCentre, Inventory &inventory) {
  bool collectedAny = false;
  const float magnetSq = MAGNET_RADIUS * MAGNET_RADIUS;
  const float pickupSq = PICKUP_RADIUS * PICKUP_RADIUS;

  for (auto &d : items) {
    if (d.stack.empty() || d.pickupDelay > 0.f)
      continue;
    const glm::vec3 toPlayer = playerCentre - d.pos;
    const float distSq = glm::dot(toPlayer, toPlayer);
    if (distSq > magnetSq)
      continue;

    if (distSq <= pickupSq) {
      const uint16_t before = d.stack.count;
      d.stack = inventory.addItem(d.stack);
      if (d.stack.empty() || d.stack.count != before)
        collectedAny = true;
    } else {
      const float dist = std::sqrt(distSq);
      d.pos += (toPlayer / dist) * std::min(dist, 9.f * dt);
    }
  }

  items.erase(std::remove_if(items.begin(), items.end(), [](const DroppedItem &d) { return d.stack.empty(); }),
              items.end());
  return collectedAny;
}

} // namespace lve

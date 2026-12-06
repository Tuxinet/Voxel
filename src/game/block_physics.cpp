#include "block_physics.hpp"

// std
#include <algorithm>

namespace lve {

namespace {
constexpr float GRAVITY_DELAY = 0.10f;
constexpr float WATER_DELAY = 0.20f;
constexpr float LAVA_DELAY = 0.55f;

constexpr glm::ivec3 HORIZ[4] = {{1, 0, 0}, {-1, 0, 0}, {0, 0, 1}, {0, 0, -1}};
constexpr glm::ivec3 NEIGHBORS6[6] = {{0, -1, 0}, {0, 1, 0}, {1, 0, 0}, {-1, 0, 0}, {0, 0, 1}, {0, 0, -1}};

bool isReplaceableByFluid(BlockState s) {
  return s == BlockState::AIR || isPlant(s) || isTorch(s);
}
} // namespace

void BlockPhysics::scheduleAt(glm::ivec3 pos, float delay) {
  if (pos.y <= 0 || pos.y >= CHUNK_SIZE_Y - 1)
    return;
  auto it = scheduled.find(pos);
  if (it == scheduled.end())
    scheduled.emplace(pos, delay);
  else
    it->second = std::min(it->second, delay);
}

void BlockPhysics::scheduleIfActive(ServerWorld &world, glm::ivec3 pos) {
  if (pos.y <= 0 || pos.y >= CHUNK_SIZE_Y - 1)
    return;
  const BlockState s = world.getBlock(pos.x, pos.y, pos.z);
  if (hasGravity(s))
    scheduleAt(pos, GRAVITY_DELAY);
  else if (isWater(s))
    scheduleAt(pos, WATER_DELAY);
  else if (isLava(s))
    scheduleAt(pos, LAVA_DELAY);
}

void BlockPhysics::notifyAround(ServerWorld &world, glm::ivec3 pos) {
  scheduleIfActive(world, pos);
  for (const glm::ivec3 &d : NEIGHBORS6)
    scheduleIfActive(world, pos + d);
}

void BlockPhysics::setAndRecord(ServerWorld &world, glm::ivec3 pos, BlockState next,
                                std::vector<std::pair<glm::ivec3, BlockState>> &editsOut) {
  if (world.getBlock(pos.x, pos.y, pos.z) == next)
    return;
  world.setBlock(pos, next);
  editsOut.emplace_back(pos, next);
  notifyAround(world, pos);
}

void BlockPhysics::popIfFragile(BlockState existing, glm::ivec3 pos,
                                std::vector<std::pair<glm::vec3, ItemStack>> &dropsOut) {
  if (isTorch(existing)) {
    dropsOut.emplace_back(glm::vec3(pos), ItemStack::make(ItemId::TORCH, 1));
  } else if (isPlant(existing)) {
    const ItemId id = itemForBlock(existing);
    if (id != ItemId::NONE)
      dropsOut.emplace_back(glm::vec3(pos), ItemStack::make(id, 1));
  }
}

bool BlockPhysics::stepGravity(glm::ivec3 pos, BlockState state, ServerWorld &world,
                               std::vector<std::pair<glm::ivec3, BlockState>> &editsOut,
                               std::vector<std::pair<glm::vec3, ItemStack>> &dropsOut) {
  if (pos.y + 1 >= CHUNK_SIZE_Y - 1)
    return false;
  const glm::ivec3 belowPos = pos + glm::ivec3{0, 1, 0}; // +Y is down
  const BlockState below = world.getBlock(belowPos.x, belowPos.y, belowPos.z);

  if (isTorch(below)) {
    // Classic Minecraft trick: sand/gravel falling onto a torch breaks into an item drop.
    setAndRecord(world, pos, BlockState::AIR, editsOut);
    const ItemId item = itemForBlock(state);
    if (item != ItemId::NONE)
      dropsOut.emplace_back(glm::vec3(pos), ItemStack::make(item, 1));
    return true;
  }

  if (below == BlockState::AIR || isLiquid(below) || isPlant(below)) {
    popIfFragile(below, belowPos, dropsOut);
    setAndRecord(world, pos, BlockState::AIR, editsOut);
    setAndRecord(world, belowPos, state, editsOut);
    return true;
  }
  return false;
}

bool BlockPhysics::stepWater(glm::ivec3 pos, BlockState state, ServerWorld &world,
                             std::vector<std::pair<glm::ivec3, BlockState>> &editsOut,
                             std::vector<std::pair<glm::vec3, ItemStack>> &dropsOut) {
  // 1. Check water-lava reactions: lava above turns this water into STONE;
  // water meeting lava horizontally or below turns the lava into OBSIDIAN/COBBLESTONE.
  const glm::ivec3 abovePos = pos + glm::ivec3{0, -1, 0};
  const glm::ivec3 belowPos = pos + glm::ivec3{0, 1, 0};
  const BlockState above = world.getBlock(abovePos.x, abovePos.y, abovePos.z);
  const BlockState below = world.getBlock(belowPos.x, belowPos.y, belowPos.z);
  if (isLava(above)) {
    setAndRecord(world, pos, BlockState::STONE, editsOut);
    return true;
  }
  for (const glm::ivec3 &d : HORIZ) {
    const glm::ivec3 np = pos + d;
    const BlockState nb = world.getBlock(np.x, np.y, np.z);
    if (nb == BlockState::LAVA) {
      setAndRecord(world, np, BlockState::OBSIDIAN, editsOut);
    } else if (isLava(nb)) {
      setAndRecord(world, np, BlockState::COBBLESTONE, editsOut);
    }
  }
  if (below == BlockState::LAVA)
    setAndRecord(world, belowPos, BlockState::OBSIDIAN, editsOut);
  else if (isLava(below))
    setAndRecord(world, belowPos, BlockState::COBBLESTONE, editsOut);

  int lvl = waterLevel(state);

  // 2. Non-source water: recalculate supply (infinite source, fall, spread, or recede/dry up).
  if (lvl > 0) {
    int sourceNeighbors = 0;
    int minHoriz = 99;
    for (const glm::ivec3 &d : HORIZ) {
      const BlockState nb = world.getBlock(pos.x + d.x, pos.y, pos.z + d.z);
      if (nb == BlockState::WATER) {
        sourceNeighbors++;
        minHoriz = 0;
      } else if (nb == BlockState::WATER_FALL) {
        minHoriz = 0;
      } else {
        const int nl = waterLevel(nb);
        if (nl >= 1 && nl <= 7)
          minHoriz = std::min(minHoriz, nl);
      }
    }

    // Infinite water spring: >= 2 horizontal sources over solid or water source.
    if (sourceNeighbors >= 2 && (blockProperties(below).solid || below == BlockState::WATER)) {
      setAndRecord(world, pos, BlockState::WATER, editsOut);
      lvl = 0;
    } else {
      int desired = 99;
      if (isWater(above))
        desired = 8; // WATER_FALL
      else if (minHoriz < 7)
        desired = minHoriz + 1;

      if (desired != lvl) {
        if (desired > 8) {
          // Unpowered: step down gradually until dry (AIR).
          const BlockState next = (lvl >= 1 && lvl < 7) ? waterStateForLevel(lvl + 1) : BlockState::AIR;
          setAndRecord(world, pos, next, editsOut);
          return true;
        }
        setAndRecord(world, pos, waterStateForLevel(desired), editsOut);
        if (lvl == 8 || desired > lvl)
          return true; // receding: do not spread outward on the same tick
        lvl = desired;
      }
    }
  }

  // 3. Flow downward first.
  bool fellDown = false;
  if (pos.y + 1 < CHUNK_SIZE_Y - 1) {
    if (isLava(below)) {
      setAndRecord(world, belowPos, below == BlockState::LAVA ? BlockState::OBSIDIAN : BlockState::COBBLESTONE, editsOut);
    } else if (isReplaceableByFluid(below) || (isWater(below) && below != BlockState::WATER && below != BlockState::WATER_FALL)) {
      popIfFragile(below, belowPos, dropsOut);
      setAndRecord(world, belowPos, BlockState::WATER_FALL, editsOut);
      fellDown = true;
    } else if (isWater(below)) {
      fellDown = true;
    }
  }

  // Flowing water drops straight down off ledges without spreading horizontally (sources always spread).
  if (fellDown && lvl != 0)
    return true;

  // 4. Spread horizontally.
  const int nextLvl = (lvl == 0 || lvl == 8) ? 1 : (lvl + 1);
  if (nextLvl <= 7) {
    for (const glm::ivec3 &d : HORIZ) {
      const glm::ivec3 np = pos + d;
      const BlockState nb = world.getBlock(np.x, np.y, np.z);
      if (nb == BlockState::LAVA) {
        setAndRecord(world, np, BlockState::OBSIDIAN, editsOut);
      } else if (isLava(nb)) {
        setAndRecord(world, np, BlockState::COBBLESTONE, editsOut);
      } else if (isReplaceableByFluid(nb)) {
        popIfFragile(nb, np, dropsOut);
        setAndRecord(world, np, waterStateForLevel(nextLvl), editsOut);
      } else {
        const int nl = waterLevel(nb);
        if (nl > nextLvl && nl <= 7)
          setAndRecord(world, np, waterStateForLevel(nextLvl), editsOut);
      }
    }
  }
  return true;
}

bool BlockPhysics::stepLava(glm::ivec3 pos, BlockState state, ServerWorld &world,
                            std::vector<std::pair<glm::ivec3, BlockState>> &editsOut,
                            std::vector<std::pair<glm::vec3, ItemStack>> &dropsOut) {
  // 1. Lava touching water horizontally/above hardens.
  for (const glm::ivec3 &d : HORIZ) {
    const glm::ivec3 np = pos + d;
    if (isWater(world.getBlock(np.x, np.y, np.z))) {
      setAndRecord(world, pos, state == BlockState::LAVA ? BlockState::OBSIDIAN : BlockState::COBBLESTONE, editsOut);
      return true;
    }
  }
  const glm::ivec3 abovePos = pos + glm::ivec3{0, -1, 0};
  if (isWater(world.getBlock(abovePos.x, abovePos.y, abovePos.z))) {
    setAndRecord(world, pos, state == BlockState::LAVA ? BlockState::OBSIDIAN : BlockState::COBBLESTONE, editsOut);
    return true;
  }

  int lvl = lavaLevel(state);
  const glm::ivec3 belowPos = pos + glm::ivec3{0, 1, 0};
  const BlockState above = world.getBlock(abovePos.x, abovePos.y, abovePos.z);
  const BlockState below = world.getBlock(belowPos.x, belowPos.y, belowPos.z);

  // 2. Non-source lava: recalculate supply or recede cleanly.
  if (lvl > 0) {
    int minHoriz = 99;
    for (const glm::ivec3 &d : HORIZ) {
      const BlockState nb = world.getBlock(pos.x + d.x, pos.y, pos.z + d.z);
      if (nb == BlockState::LAVA || nb == BlockState::LAVA_FALL) {
        minHoriz = 0;
      } else {
        const int nl = lavaLevel(nb);
        if (nl >= 1 && nl <= 3)
          minHoriz = std::min(minHoriz, nl);
      }
    }
    int desired = 99;
    if (isLava(above))
      desired = 4; // LAVA_FALL
    else if (minHoriz < 3)
      desired = minHoriz + 1;

    if (desired != lvl) {
      if (desired > 4) {
        const BlockState next = (lvl >= 1 && lvl < 3) ? lavaStateForLevel(lvl + 1) : BlockState::AIR;
        setAndRecord(world, pos, next, editsOut);
        return true;
      }
      setAndRecord(world, pos, lavaStateForLevel(desired), editsOut);
      if (lvl == 4 || desired > lvl)
        return true; // receding: do not spread outward on the same tick
      lvl = desired;
    }
  }

  // 3. Flow downward first (lava falling onto water turns the water into STONE!).
  bool fellDown = false;
  if (pos.y + 1 < CHUNK_SIZE_Y - 1) {
    if (isWater(below)) {
      setAndRecord(world, belowPos, BlockState::STONE, editsOut);
      return true;
    }
    if (isReplaceableByFluid(below) || (isLava(below) && below != BlockState::LAVA && below != BlockState::LAVA_FALL)) {
      popIfFragile(below, belowPos, dropsOut);
      setAndRecord(world, belowPos, BlockState::LAVA_FALL, editsOut);
      fellDown = true;
    } else if (isLava(below)) {
      fellDown = true;
    }
  }

  if (fellDown && lvl != 0)
    return true;

  // 4. Spread horizontally (up to 3 blocks).
  const int nextLvl = (lvl == 0 || lvl == 4) ? 1 : (lvl + 1);
  if (nextLvl <= 3) {
    for (const glm::ivec3 &d : HORIZ) {
      const glm::ivec3 np = pos + d;
      const BlockState nb = world.getBlock(np.x, np.y, np.z);
      if (isWater(nb)) {
        setAndRecord(world, pos, state == BlockState::LAVA ? BlockState::OBSIDIAN : BlockState::COBBLESTONE, editsOut);
        return true;
      }
      if (isReplaceableByFluid(nb)) {
        popIfFragile(nb, np, dropsOut);
        setAndRecord(world, np, lavaStateForLevel(nextLvl), editsOut);
      } else {
        const int nl = lavaLevel(nb);
        if (nl > nextLvl && nl <= 3)
          setAndRecord(world, np, lavaStateForLevel(nextLvl), editsOut);
      }
    }
  }
  return true;
}

void BlockPhysics::tick(float dt, ServerWorld &world, std::vector<std::pair<glm::ivec3, BlockState>> &editsOut,
                        std::vector<std::pair<glm::vec3, ItemStack>> &dropsOut) {
  if (scheduled.empty())
    return;

  std::vector<glm::ivec3> ready;
  ready.reserve(std::min(scheduled.size(), MAX_UPDATES_PER_TICK));
  for (auto &[pos, timer] : scheduled) {
    timer -= dt;
    if (timer <= 0.f && ready.size() < MAX_UPDATES_PER_TICK)
      ready.push_back(pos);
  }
  for (const glm::ivec3 &pos : ready)
    scheduled.erase(pos);

  for (const glm::ivec3 &pos : ready) {
    const BlockState s = world.getBlock(pos.x, pos.y, pos.z);
    if (hasGravity(s))
      stepGravity(pos, s, world, editsOut, dropsOut);
    else if (isWater(s))
      stepWater(pos, s, world, editsOut, dropsOut);
    else if (isLava(s))
      stepLava(pos, s, world, editsOut, dropsOut);
  }
}

} // namespace lve

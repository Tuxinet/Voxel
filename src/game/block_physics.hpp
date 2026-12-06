#pragma once

#include "item_types.hpp"
#include "world/server_world.hpp"

// libs
#include <glm/glm.hpp>

// std
#include <unordered_map>
#include <utility>
#include <vector>

namespace lve {

// Authoritative Minecraft-style block & fluid physics simulation (runs on GameServer):
// - Gravity blocks (SAND, RED_SAND, GRAVEL) fall downward, breaking into drops if they land on torches.
// - Water flows down (WATER_FALL) and spreads up to 7 blocks horizontally (WATER_FLOW_1..7),
//   forms infinite sources when >= 2 adjacent sources sit over solid/water, and recedes cleanly when unpowered.
// - Lava flows down (LAVA_FALL) and spreads up to 3 blocks horizontally (LAVA_FLOW_1..3) at a slower rate.
// - Water + Lava reactions produce OBSIDIAN (water -> lava source), COBBLESTONE (water -> flowing lava),
//   and STONE (lava flowing down onto water).
class BlockPhysics {
public:
  static constexpr size_t MAX_UPDATES_PER_TICK = 64;

  // Schedules `pos` and its 6 orthogonal neighbors for physics evaluation.
  void notifyAround(ServerWorld &world, glm::ivec3 pos);

  // Advances timers by `dt` seconds and executes ready physics updates.
  // Appends all resulting world block changes to `editsOut` and popped item drops to `dropsOut`.
  void tick(float dt, ServerWorld &world, std::vector<std::pair<glm::ivec3, BlockState>> &editsOut,
            std::vector<std::pair<glm::vec3, ItemStack>> &dropsOut);

  void clear() { scheduled.clear(); }
  size_t pendingCount() const { return scheduled.size(); }

private:
  void scheduleIfActive(ServerWorld &world, glm::ivec3 pos);
  void scheduleAt(glm::ivec3 pos, float delay);

  bool stepGravity(glm::ivec3 pos, BlockState state, ServerWorld &world,
                   std::vector<std::pair<glm::ivec3, BlockState>> &editsOut,
                   std::vector<std::pair<glm::vec3, ItemStack>> &dropsOut);
  bool stepWater(glm::ivec3 pos, BlockState state, ServerWorld &world,
                 std::vector<std::pair<glm::ivec3, BlockState>> &editsOut,
                 std::vector<std::pair<glm::vec3, ItemStack>> &dropsOut);
  bool stepLava(glm::ivec3 pos, BlockState state, ServerWorld &world,
                std::vector<std::pair<glm::ivec3, BlockState>> &editsOut,
                std::vector<std::pair<glm::vec3, ItemStack>> &dropsOut);

  void setAndRecord(ServerWorld &world, glm::ivec3 pos, BlockState next,
                    std::vector<std::pair<glm::ivec3, BlockState>> &editsOut);
  void popIfFragile(BlockState existing, glm::ivec3 pos,
                    std::vector<std::pair<glm::vec3, ItemStack>> &dropsOut);

  std::unordered_map<glm::ivec3, float, BlockPosHash> scheduled;
};

} // namespace lve

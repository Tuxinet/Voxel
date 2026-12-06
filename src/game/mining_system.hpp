#pragma once

#include "item_types.hpp"
#include "world/block_types.hpp"

namespace lve {

// Computes seconds needed to mine `block` in Survival using `heldTool`.
// Returns < 0 if unbreakable, 0 if instant (e.g. plants/torches).
inline float computeBreakTime(BlockState block, const ItemStack &heldTool) {
  const BlockProperties &bp = blockProperties(block);
  if (!bp.breakable || bp.hardness < 0.f)
    return -1.f;
  if (bp.hardness <= 0.05f)
    return 0.f;

  const ItemDef &tool = itemDef(heldTool.id);
  const bool matchesTool = (bp.preferredTool != ToolCategory::None && tool.toolType == bp.preferredTool);
  const bool canHarvest = (bp.minHarvestTier == 0) ||
                          ((bp.preferredTool == ToolCategory::None || matchesTool) && tool.toolTier >= bp.minHarvestTier);

  float speed = matchesTool ? tool.miningSpeed : 1.f;
  float time = bp.hardness / speed;
  if (!canHarvest)
    time *= 3.33f; // authentic Minecraft penalty when mining hard rock/ores without required pickaxe
  return time;
}

} // namespace lve

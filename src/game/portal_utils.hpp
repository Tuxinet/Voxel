#pragma once

#include "world/block_types.hpp"
#include "world/server_world.hpp"

// libs
#include <glm/glm.hpp>

// std
#include <algorithm>
#include <cmath>
#include <queue>
#include <set>
#include <utility>
#include <vector>

namespace lve {

// Coordinate ratio between Overworld and Ballefars Garasje (1 block in Garage = 4 blocks in Overworld).
constexpr int GARAGE_TRAVEL_SCALE = 4;

// Attempts to ignite a Garage Portal inside a hollow Deepslate/Obsidian rectangular frame containing `insideCell`.
// Interior must be 2..10 blocks wide and 3..10 blocks tall along either the X-Y or Z-Y plane.
inline bool tryIgniteGaragePortal(ServerWorld &world, glm::ivec3 insideCell,
                                  std::vector<std::pair<glm::ivec3, BlockState>> &editsOut) {
  if (insideCell.y <= 1 || insideCell.y >= CHUNK_SIZE_Y - 2)
    return false;
  const BlockState cur = world.getBlock(insideCell.x, insideCell.y, insideCell.z);
  if (cur != BlockState::AIR)
    return false;

  constexpr int MAX_W = 10;
  constexpr int MAX_H = 10;

  for (int axis : {0, 2}) {
    glm::ivec3 step{0};
    step[axis] = 1;

    // Expand horizontally to find left/right frame walls.
    int neg = 0, pos = 0;
    while (neg < MAX_W) {
      const glm::ivec3 p = insideCell - step * (neg + 1);
      const BlockState b = world.getBlock(p.x, p.y, p.z);
      if (isPortalFrame(b))
        break;
      if (b != BlockState::AIR && b != BlockState::GARAGE_PORTAL) {
        neg = MAX_W + 1;
        break;
      }
      neg++;
    }
    while (pos < MAX_W) {
      const glm::ivec3 p = insideCell + step * (pos + 1);
      const BlockState b = world.getBlock(p.x, p.y, p.z);
      if (isPortalFrame(b))
        break;
      if (b != BlockState::AIR && b != BlockState::GARAGE_PORTAL) {
        pos = MAX_W + 1;
        break;
      }
      pos++;
    }
    const int width = neg + pos + 1;
    if (neg > MAX_W || pos > MAX_W || width < 2 || width > MAX_W)
      continue;

    // Expand vertically (-Y is up, +Y is down).
    int up = 0, down = 0;
    while (up < MAX_H && insideCell.y - (up + 1) > 0) {
      const BlockState b = world.getBlock(insideCell.x, insideCell.y - (up + 1), insideCell.z);
      if (isPortalFrame(b))
        break;
      if (b != BlockState::AIR && b != BlockState::GARAGE_PORTAL) {
        up = MAX_H + 1;
        break;
      }
      up++;
    }
    while (down < MAX_H && insideCell.y + (down + 1) < CHUNK_SIZE_Y - 1) {
      const BlockState b = world.getBlock(insideCell.x, insideCell.y + (down + 1), insideCell.z);
      if (isPortalFrame(b))
        break;
      if (b != BlockState::AIR && b != BlockState::GARAGE_PORTAL) {
        down = MAX_H + 1;
        break;
      }
      down++;
    }
    const int height = up + down + 1;
    if (up > MAX_H || down > MAX_H || height < 3 || height > MAX_H)
      continue;

    const glm::ivec3 origin = insideCell - step * neg + glm::ivec3{0, -up, 0};

    // Validate full perimeter frame (corners optional) and clear interior.
    bool valid = true;
    for (int u = 0; u < width && valid; u++) {
      const glm::ivec3 topFrame = origin + step * u + glm::ivec3{0, -1, 0};
      const glm::ivec3 botFrame = origin + step * u + glm::ivec3{0, height, 0};
      if (!isPortalFrame(world.getBlock(topFrame.x, topFrame.y, topFrame.z)) ||
          !isPortalFrame(world.getBlock(botFrame.x, botFrame.y, botFrame.z)))
        valid = false;
    }
    for (int v = 0; v < height && valid; v++) {
      const glm::ivec3 leftFrame = origin - step + glm::ivec3{0, v, 0};
      const glm::ivec3 rightFrame = origin + step * width + glm::ivec3{0, v, 0};
      if (!isPortalFrame(world.getBlock(leftFrame.x, leftFrame.y, leftFrame.z)) ||
          !isPortalFrame(world.getBlock(rightFrame.x, rightFrame.y, rightFrame.z)))
        valid = false;
    }
    for (int u = 0; u < width && valid; u++) {
      for (int v = 0; v < height && valid; v++) {
        const glm::ivec3 p = origin + step * u + glm::ivec3{0, v, 0};
        const BlockState b = world.getBlock(p.x, p.y, p.z);
        if (b != BlockState::AIR && b != BlockState::GARAGE_PORTAL)
          valid = false;
      }
    }
    if (!valid)
      continue;

    for (int u = 0; u < width; u++) {
      for (int v = 0; v < height; v++) {
        const glm::ivec3 p = origin + step * u + glm::ivec3{0, v, 0};
        world.setBlock(p, BlockState::GARAGE_PORTAL);
        editsOut.emplace_back(p, BlockState::GARAGE_PORTAL);
      }
    }
    return true;
  }
  return false;
}

// Flood-fills and extinguishes all GARAGE_PORTAL blocks connected to `origin` (when frame or portal is broken).
inline void extinguishConnectedPortals(ServerWorld &world, glm::ivec3 origin,
                                       std::vector<std::pair<glm::ivec3, BlockState>> &editsOut) {
  static constexpr glm::ivec3 DIRS[6] = {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};
  auto cmp = [](glm::ivec3 a, glm::ivec3 b) {
    if (a.x != b.x)
      return a.x < b.x;
    if (a.y != b.y)
      return a.y < b.y;
    return a.z < b.z;
  };
  std::set<glm::ivec3, decltype(cmp)> visited(cmp);
  std::queue<glm::ivec3> q;
  for (const auto &d : DIRS) {
    const glm::ivec3 n = origin + d;
    if (world.getBlock(n.x, n.y, n.z) == BlockState::GARAGE_PORTAL) {
      visited.insert(n);
      q.push(n);
    }
  }
  while (!q.empty() && visited.size() < 256) {
    const glm::ivec3 cur = q.front();
    q.pop();
    world.setBlock(cur, BlockState::AIR);
    editsOut.emplace_back(cur, BlockState::AIR);
    for (const auto &d : DIRS) {
      const glm::ivec3 n = cur + d;
      if (!visited.count(n) && world.getBlock(n.x, n.y, n.z) == BlockState::GARAGE_PORTAL) {
        visited.insert(n);
        q.push(n);
      }
    }
  }
}

// Finds an existing GARAGE_PORTAL near `approxCol` in `destWorld`, or constructs a safe return portal + landing pad.
// Returns safe standing feet position right next to the portal.
inline glm::vec3 ensureReturnPortal(ServerWorld &destWorld, glm::ivec2 approxCol,
                                    std::vector<std::pair<glm::ivec3, BlockState>> &editsOut) {
  const int baseFloorY =
      (destWorld.getDimension() == Dimension::BallefarGarage)
          ? GARAGE_MAIN_FLOOR_Y
          : std::clamp(destWorld.surfaceY(approxCol.x, approxCol.y), 12, CHUNK_SIZE_Y - 12);

  // 1. Search for an already-built GARAGE_PORTAL within +-16 horizontally, +-10 vertically.
  for (int r = 0; r <= 16; r++) {
    for (int dx = -r; dx <= r; dx++) {
      for (int dz = -r; dz <= r; dz++) {
        if (std::max(std::abs(dx), std::abs(dz)) != r)
          continue;
        const int x = approxCol.x + dx;
        const int z = approxCol.y + dz;
        for (int dy = -10; dy <= 10; dy++) {
          const int y = baseFloorY + dy;
          if (y < 4 || y >= CHUNK_SIZE_Y - 3)
            continue;
          if (destWorld.getBlock(x, y, z) == BlockState::GARAGE_PORTAL &&
              destWorld.getBlock(x, y + 1, z) != BlockState::GARAGE_PORTAL) {
            // Stand 1 block out from the portal on a solid floor if clear.
            for (const glm::ivec3 off : {glm::ivec3{0, 0, 2}, glm::ivec3{0, 0, -2}, glm::ivec3{2, 0, 0},
                                         glm::ivec3{-2, 0, 0}}) {
              const glm::ivec3 s = glm::ivec3{x, y, z} + off;
              if (!blockProperties(destWorld.getBlock(s.x, s.y, s.z)).solid &&
                  !blockProperties(destWorld.getBlock(s.x, s.y - 1, s.z)).solid &&
                  blockProperties(destWorld.getBlock(s.x, s.y + 1, s.z)).solid) {
                return {static_cast<float>(s.x), static_cast<float>(s.y) + 0.5f - 1e-3f, static_cast<float>(s.z)};
              }
            }
            return {static_cast<float>(x), static_cast<float>(y) + 0.5f - 1e-3f, static_cast<float>(z)};
          }
        }
      }
    }
  }

  // 2. Construct a safe 4-wide x 5-tall Deepslate portal frame with a clear floor pad.
  int floorY = baseFloorY;
  if (destWorld.getDimension() == Dimension::Overworld) {
    // Keep portal above sea level if landing in ocean/river.
    const int seaY = CHUNK_SIZE_Y - SEA_LEVEL;
    if (floorY > seaY)
      floorY = seaY;
  }

  const int cx = approxCol.x;
  const int cz = approxCol.y;
  const BlockState padBlock =
      (destWorld.getDimension() == Dimension::BallefarGarage) ? BlockState::GARAGE_FLOOR : BlockState::GREYSTONE;

  auto put = [&](int x, int y, int z, BlockState b) {
    if (y <= 1 || y >= CHUNK_SIZE_Y - 1)
      return;
    destWorld.setBlock({x, y, z}, b);
    editsOut.emplace_back(glm::ivec3{x, y, z}, b);
  };

  // Clear interior air pocket (5x4x5) and lay solid landing floor.
  for (int dx = -2; dx <= 2; dx++) {
    for (int dz = -2; dz <= 2; dz++) {
      put(cx + dx, floorY, cz + dz, padBlock);
      for (int h = 1; h <= 4; h++)
        put(cx + dx, floorY - h, cz + dz, BlockState::AIR);
    }
  }

  // Stamp Deepslate frame at z = cz, x in [cx-1 .. cx+2], y in [floorY-4 .. floorY].
  for (int dx = -1; dx <= 2; dx++) {
    put(cx + dx, floorY, cz, BlockState::GREYSTONE);
    put(cx + dx, floorY - 4, cz, BlockState::GREYSTONE);
  }
  for (int h = 1; h <= 3; h++) {
    put(cx - 1, floorY - h, cz, BlockState::GREYSTONE);
    put(cx + 2, floorY - h, cz, BlockState::GREYSTONE);
    put(cx, floorY - h, cz, BlockState::GARAGE_PORTAL);
    put(cx + 1, floorY - h, cz, BlockState::GARAGE_PORTAL);
  }

  // Stand safely 2 blocks in front of the portal (+Z).
  return {static_cast<float>(cx) + 0.5f, static_cast<float>(floorY) - 0.5f - 1e-3f, static_cast<float>(cz + 2)};
}

} // namespace lve

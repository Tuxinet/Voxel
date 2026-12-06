#pragma once

#include "block_types.hpp"

// libs
#include <glm/glm.hpp>

// std
#include <cmath>
#include <limits>
#include <optional>

namespace lve {

struct BlockHit {
  glm::ivec3 block;  // the block that was hit
  glm::ivec3 normal; // face that was entered (points back towards the ray origin)
  float distance;
};

// Voxel ray march (Amanatides & Woo): visits every block the ray passes through, in order, and
// returns the first one `isTarget` accepts within `maxDistance`. Blocks are unit cubes centred on
// integer coordinates, so we march in a grid shifted by +0.5.
template <typename World, typename Predicate>
std::optional<BlockHit> raycastBlocks(World &world, glm::vec3 origin, glm::vec3 direction, float maxDistance,
                                      Predicate isTarget) {
  direction = glm::normalize(direction);
  const glm::vec3 p = origin + glm::vec3{0.5f};
  glm::ivec3 cell{static_cast<int>(std::floor(p.x)), static_cast<int>(std::floor(p.y)),
                  static_cast<int>(std::floor(p.z))};

  glm::ivec3 step{0};
  glm::vec3 tMax{std::numeric_limits<float>::infinity()}; // distance to the next boundary per axis
  glm::vec3 tDelta{std::numeric_limits<float>::infinity()}; // distance between boundaries per axis
  for (int axis = 0; axis < 3; axis++) {
    if (direction[axis] > 0.f) {
      step[axis] = 1;
      tMax[axis] = (cell[axis] + 1.f - p[axis]) / direction[axis];
      tDelta[axis] = 1.f / direction[axis];
    } else if (direction[axis] < 0.f) {
      step[axis] = -1;
      tMax[axis] = (p[axis] - cell[axis]) / -direction[axis];
      tDelta[axis] = 1.f / -direction[axis];
    }
  }

  glm::ivec3 normal{0};
  float distance = 0.f;
  while (distance <= maxDistance) {
    if (isTarget(world.getBlock(cell.x, cell.y, cell.z)))
      return BlockHit{cell, normal, distance};

    // Step into the neighbour across the nearest boundary.
    int axis = 0;
    if (tMax.y < tMax[axis])
      axis = 1;
    if (tMax.z < tMax[axis])
      axis = 2;
    distance = tMax[axis];
    tMax[axis] += tDelta[axis];
    cell[axis] += step[axis];
    normal = glm::ivec3{0};
    normal[axis] = -step[axis];
  }
  return std::nullopt;
}

} // namespace lve

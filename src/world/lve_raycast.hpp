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
    const BlockState state = world.getBlock(cell.x, cell.y, cell.z);
    if (isTarget(state)) {
      if (isTorch(state) || isDoor(state) || isFurniture(state)) {
        // Test against the tight sub-block AABB so rays pass cleanly through empty air around torches/doors.
        glm::vec3 localLo{}, localHi{};
        blockSelectionBounds(state, localLo, localHi);
        const glm::vec3 lo = glm::vec3(cell) + localLo;
        const glm::vec3 hi = glm::vec3(cell) + localHi;
        float tNear = 0.f, tFar = maxDistance;
        glm::ivec3 hitNormal = normal;
        bool hitBox = true;
        for (int a = 0; a < 3; a++) {
          if (std::abs(direction[a]) < 1e-6f) {
            if (origin[a] < lo[a] || origin[a] > hi[a]) {
              hitBox = false;
              break;
            }
          } else {
            float t1 = (lo[a] - origin[a]) / direction[a];
            float t2 = (hi[a] - origin[a]) / direction[a];
            int nSign = -1;
            if (t1 > t2) {
              std::swap(t1, t2);
              nSign = 1;
            }
            if (t1 > tNear) {
              tNear = t1;
              hitNormal = glm::ivec3{0};
              hitNormal[a] = nSign;
            }
            tFar = std::min(tFar, t2);
            if (tNear > tFar) {
              hitBox = false;
              break;
            }
          }
        }
        if (hitBox && tNear <= maxDistance)
          return BlockHit{cell, hitNormal, tNear};
      } else {
        return BlockHit{cell, normal, distance};
      }
    }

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

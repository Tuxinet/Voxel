#pragma once

// Furniture & fixtures: blocks made of a few textured boxes (BlockShape::Boxes). Included by
// block_types.hpp after the BlockState enum; don't include directly.
//
// Each kind is defined once facing north (its front towards -Z) in sixteenths of a block with
// y measured UPWARD from the bottom of the cell (easier to read); blockBoxes() converts to the
// cell's local space (-0.5..0.5, -Y up) and rotates for the 4 facing states.

#include <array>
#include <initializer_list>
#include <vector>

namespace lve {

enum class Furniture : uint8_t {
#define VOXEL_FURNITURE_KIND(name) name,
  VOXEL_FURNITURE(VOXEL_FURNITURE_KIND)
#undef VOXEL_FURNITURE_KIND
  Count
};
constexpr int FURNITURE_COUNT = static_cast<int>(Furniture::Count);
constexpr BlockState FURNITURE_FIRST = BlockState::RAIL_N;
static_assert(static_cast<int>(BLOCK_STATE_COUNT) - static_cast<int>(FURNITURE_FIRST) == FURNITURE_COUNT * 4,
              "furniture states must be the last 4 * FURNITURE_COUNT block states");

inline bool isFurniture(BlockState s) { return s >= FURNITURE_FIRST && s < BLOCK_STATE_COUNT; }
inline Furniture furnitureKind(BlockState s) {
  return static_cast<Furniture>((static_cast<int>(s) - static_cast<int>(FURNITURE_FIRST)) / 4);
}
// 0 = N (-Z), 1 = S (+Z), 2 = W (-X), 3 = E (+X).
inline int furnitureFacing(BlockState s) { return (static_cast<int>(s) - static_cast<int>(FURNITURE_FIRST)) & 3; }
inline BlockState furnitureState(Furniture kind, int facing) {
  return static_cast<BlockState>(static_cast<int>(FURNITURE_FIRST) + static_cast<int>(kind) * 4 + (facing & 3));
}

// One box of a Boxes block, in cell-local space (-0.5..0.5, -Y up).
struct ShapeBox {
  glm::vec3 lo, hi;
  uint32_t tile;       // texture tile (all faces)
  glm::vec3 tint;      // linear colour multiplier
  BlockState material; // material id for shading (emission etc.); the block itself by default
};

namespace furniture_detail {
// A box in sixteenths, north-facing, y upward. tileAlongX is used instead of `tile` when the
// piece is turned east/west (textures with a direction, like rails).
struct Box16 {
  float x0, y0, z0, x1, y1, z1;
  uint32_t tile;
  glm::vec3 tint{1.f};
  BlockState material = BlockState::AIR; // AIR = the block itself
  uint32_t tileAlongX = UINT32_MAX;
};
struct Kind {
  const char *name;
  std::vector<Box16> boxes;
  bool solid = true;
  glm::u8vec3 lightEmission{0};
  glm::vec3 emission{0.f};
  float hardness = 1.f;
  // Stairs and slabs: opaque to light (a stair roof keeps the room under it dark); lit by their
  // brightest open neighbour instead of their own cell.
  bool blocksLight = false;
};

// Defined in furniture_defs.cpp (built once).
const std::array<Kind, FURNITURE_COUNT> &kinds();
} // namespace furniture_detail

// Boxes of a Boxes block in cell-local space (-0.5..0.5, -Y up), rotated for its facing
// (furniture_defs.cpp).
const std::vector<ShapeBox> &blockBoxes(BlockState state);

} // namespace lve

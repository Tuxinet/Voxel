#pragma once

// Block registry: types, render layers, mining rules and per-type properties. Vulkan-free so the
// world generator, headless server and offline tools can use it; mesh geometry lives in lve_block.hpp.

#include "block_textures.hpp"

// libs
#include <glm/glm.hpp>
#include <glm/gtc/type_precision.hpp>

// std
#include <array>
#include <cstddef>
#include <cstdint>

namespace lve {

// Box-shaped blocks (BlockShape::Boxes, furniture_defs.hpp), each with 4 facing states in the
// order N (-Z), S (+Z), W (-X), E (+X) (same convention as doors): the front of the piece faces
// that way. X-macro so the enum, the kind list and the table stay in sync.
#define VOXEL_FURNITURE(X)                                                                                            \
  X(RAIL) X(CARPET) X(BED_FOOT) X(BED_HEAD) X(TABLE) X(CHAIR) X(SOFA) X(DESK) X(OFFICE_CHAIR) X(COMPUTER) X(TV)       \
  X(WARDROBE) X(KITCHEN_COUNTER) X(STOVE) X(FRIDGE) X(SINK) X(TOILET) X(BATHTUB) X(SHOP_COUNTER) X(GOODS_SHELF)      \
  X(CASH_REGISTER) X(CAFE_TABLE) X(CINEMA_SEAT) X(TRAIN_SEAT) X(PLANE_SEAT) X(TICKET_GATE) X(BENCH) X(LAMP_POST)     \
  X(STREET_LAMP) X(PLANTER) X(ROOF_STAIR_RED) X(ROOF_STAIR_GREY) X(WOOD_STAIR) X(STONE_STAIR) X(ROOF_SLAB_RED)      \
  X(ROOF_SLAB_GREY) X(WOOD_SLAB) X(STONE_SLAB) X(FENCE) X(WINDOW_BOX) X(AWNING_RED) X(AWNING_GREEN) X(AWNING_BLUE)   \
  X(TRAFFIC_LIGHT) X(BUS_SHELTER) X(TRASH_BIN) X(HYDRANT) X(HVAC) X(RAILING) X(SNOW_STAIR) X(BONE_PILE) X(PELT)
#define VOXEL_FURNITURE_STATES(name) name##_N, name##_S, name##_W, name##_E,

// Block types. The order must match the table in blockProperties(). 16 bits; at most
// MAX_BLOCK_STATES (11 bits: chunk vertices and the G-buffer carry 8 + 3 bits of block id).
enum BlockState : uint16_t {
  AIR, WATER, STONE, DIRT, GRASS, SAND, ICE, GLASS, LEAVES,
  // terrain
  LOG, BIRCH_LOG, AUTUMN_LEAVES, SNOWY_GRASS, SNOW, SNOWY_STONE, GRAVEL, RED_SAND, RED_ROCK, GREYSTONE,
  CACTUS, MUSHROOM_CAP_RED, MUSHROOM_CAP_TAN, MUSHROOM_STEM, LAVA,
  COAL_ORE, IRON_ORE, GOLD_ORE, DIAMOND_ORE, EMERALD_ORE, RUBY_ORE,
  // plants (crossed quads)
  TALL_GRASS, SHORT_GRASS, FERN, DRY_GRASS, DEAD_BUSH, FLOWER_RED, FLOWER_YELLOW, FLOWER_BLUE, FLOWER_WHITE,
  LAVENDER, MUSHROOM_RED, MUSHROOM_BROWN, PEBBLES, MOSSY_PEBBLES, WHEAT,
  // light sources
  GLOW_CRYSTAL, GLOW_MUSHROOM,
  // building blocks (player placed)
  PLANKS, TORCH, STAINED_GLASS_RED, STAINED_GLASS_YELLOW, STAINED_GLASS_GREEN, STAINED_GLASS_BLUE,
  STAINED_GLASS_PURPLE,
  // never in the world: material of mob/entity geometry
  ENTITY,
  // --- Survival expansion blocks ---
  BEDROCK, COBBLESTONE, MOSSY_COBBLESTONE, STONE_BRICKS, SANDSTONE, CLAY, BRICKS, OBSIDIAN,
  COPPER_ORE, SPRUCE_LOG, SPRUCE_LEAVES, BIRCH_PLANKS, SPRUCE_PLANKS,
  CRAFTING_TABLE, FURNACE, FURNACE_LIT, CHEST,
  COAL_BLOCK, COPPER_BLOCK, IRON_BLOCK, GOLD_BLOCK, DIAMOND_BLOCK,
  HAY_BALE, WOOL_WHITE, CAMPFIRE,
  TORCH_WALL_PX, TORCH_WALL_NX, TORCH_WALL_PZ, TORCH_WALL_NZ,
  // Flowing fluids (1..7 horizontal water spread, 8 falling; 1..3 lava spread, 4 falling)
  WATER_FLOW_1, WATER_FLOW_2, WATER_FLOW_3, WATER_FLOW_4, WATER_FLOW_5, WATER_FLOW_6, WATER_FLOW_7, WATER_FALL,
  LAVA_FLOW_1, LAVA_FLOW_2, LAVA_FLOW_3, LAVA_FALL,
  // Openable 2-block-tall Oak Doors (4 cardinal edges x open/closed x bottom/top)
  DOOR_BOT_N, DOOR_BOT_S, DOOR_BOT_W, DOOR_BOT_E,
  DOOR_BOT_N_OPEN, DOOR_BOT_S_OPEN, DOOR_BOT_W_OPEN, DOOR_BOT_E_OPEN,
  DOOR_TOP_N, DOOR_TOP_S, DOOR_TOP_W, DOOR_TOP_E,
  DOOR_TOP_N_OPEN, DOOR_TOP_S_OPEN, DOOR_TOP_W_OPEN, DOOR_TOP_E_OPEN,
  // Ballefars Garasje dimension blocks
  GARAGE_CONCRETE, GARAGE_FLOOR, CORRUGATED_METAL, CARDBOARD_BOX, FLUORESCENT_LIGHT, WASHING_MACHINE, OIL_DRUM,
  GARAGE_PORTAL,
  // Lightning fire (weather): short-lived, spreads to leaves/plants, never saved
  FIRE,
  // Settlements: streets, buildings, interiors (cubes)
  ASPHALT, ROAD_LINE_WHITE_Z, ROAD_LINE_WHITE_X, ROAD_LINE_YELLOW_Z, ROAD_LINE_YELLOW_X, CROSSWALK_Z, CROSSWALK_X,
  SIDEWALK, CONCRETE, CONCRETE_RED, CONCRETE_BLUE, CONCRETE_YELLOW, CONCRETE_GREEN, CONCRETE_BLACK, CONCRETE_PANEL,
  OFFICE_WINDOW, ROOF_TILES_RED, ROOF_TILES_GREY, PLASTER, TILE_FLOOR, PARQUET, METRO_TILE, STEEL, MARBLE, BRONZE,
  BOOKSHELF, LAMP_GLOW,
  // Furniture & fixtures (BlockShape::Boxes), 4 facings each
  VOXEL_FURNITURE(VOXEL_FURNITURE_STATES)
  BLOCK_STATE_COUNT
};
constexpr size_t MAX_BLOCK_STATES = 2048;
static_assert(BLOCK_STATE_COUNT < MAX_BLOCK_STATES, "BlockState ids must fit in 11 bits (vertex + G-buffer encoding)");

// How a block's faces are rendered. Each layer gets its own mesh per chunk and its own
// pipeline, drawn in this order:
//   Solid       - opaque, no blending
//   Cutout      - fully opaque or fully clear per pixel (alpha-test, no blending/sorting,
//                 writes depth), e.g. leaves, glass, plants
//   Translucent - alpha-blended, drawn last, back to front, without depth writes, e.g. water
enum class RenderLayer : uint8_t { None, Solid, Cutout, Translucent };
constexpr size_t RENDER_LAYER_COUNT = 4;

// Geometry: Cube (full block), Cross (two crossed quads for plants), Torch (thin upright stick),
// Door (3/16-thick openable vertical panel), Entity (not a block; mob/entity geometry uses it).
// Boxes (a few textured boxes, BlockShape::Boxes: furniture, rails, lamps; see blockBoxes()).
enum class BlockShape : uint8_t { Cube, Cross, Torch, Door, Entity, Boxes };

// Preferred mining/combat tool categories shared with ItemRegistry.
enum class ToolCategory : uint8_t { None, Pickaxe, Axe, Shovel, Hoe, Sword };

// A tile in textures/blocks.png (see block_textures.hpp). Animated textures are `frames`
// consecutive tiles, each shown for `frameMs` milliseconds.
struct BlockTexture {
  uint32_t tile;
  uint32_t frames = 1;
  uint32_t frameMs = 0;
};

struct BlockProperties {
  const char *name = "Block";
  RenderLayer layer = RenderLayer::None;
  BlockTexture top{0};
  BlockTexture side{0};
  BlockTexture bottom{0};
  BlockTexture front{0};
  bool hasFront = false; // when true, Face::Nose uses `front` instead of `side`
  glm::vec4 tint{1.f};   // multiplied with the texture; alpha controls translucency
  // How far the top face sinks when the block above is different (liquids sit below the
  // block grid, Minecraft-style). 0 for full blocks.
  float surfaceDrop = 0.f;
  // > 0 makes the block a fluid: opacity then grows with the depth of fluid you look
  // through (Beer-Lambert, per block) instead of using tint.a, and the surface reflects
  // the sky at grazing angles. tint.rgb is the fluid's colour.
  float absorption = 0.f;
  BlockShape shape = BlockShape::Cube;
  bool solid = true;       // collides with the player
  bool breakable = true;   // can be targeted and broken
  bool interactable = false; // right-click opens a workstation/container UI
  bool biomeTint = false;  // tint.rgb is multiplied by the biome's grass/foliage colour
  bool biomeTintTopOnly = false; // ...on the top face only (grass: its sides are mostly dirt)
  bool emissive = false;   // glows (see emission)
  // Light: how much light this block absorbs when it passes through (15 = opaque, 0 = clear),
  // the voxel light it emits (per channel 0..15, spread by voxel_light), and the radiance its
  // surface emits when shaded (linear RGB, can exceed 1 for bloom).
  uint8_t lightOpacity = 15;
  glm::u8vec3 lightEmission{0};
  glm::vec3 emission{0.f};
  // Stained glass: tint.a is the opacity of the pane (the texture only adds the frame), and
  // ray-traced light passing through it is filtered by the tint.
  bool stained = false;

  // Survival mining properties.
  float hardness = 1.0f; // base seconds to break by hand; < 0 = unbreakable, 0 = instant
  ToolCategory preferredTool = ToolCategory::None;
  // Minimum tool tier required to harvest drops (0 = hand, 1 = wood, 2 = stone, 3 = copper/iron, 4 = diamond).
  uint8_t minHarvestTier = 0;
};

namespace block_props {
inline BlockProperties cube(const char *name, uint32_t top, uint32_t side, uint32_t bottom,
                            RenderLayer layer = RenderLayer::Solid) {
  BlockProperties p;
  p.name = name;
  p.layer = layer;
  p.lightOpacity = layer == RenderLayer::Solid ? 15 : 1; // see-through blocks dim light a little
  p.top = {top};
  p.side = {side};
  p.bottom = {bottom};
  return p;
}
inline BlockProperties cube(const char *name, uint32_t all, RenderLayer layer = RenderLayer::Solid) {
  return cube(name, all, all, all, layer);
}
inline BlockProperties plant(const char *name, uint32_t tile, bool biomeTint = false) {
  BlockProperties p = cube(name, tile, RenderLayer::Cutout);
  p.shape = BlockShape::Cross;
  p.solid = false;
  p.lightOpacity = 0;
  p.hardness = 0.05f;
  p.biomeTint = biomeTint;
  if (biomeTint)
    p.tint = {0.06f, 0.36f, 0.09f, 1.f}; // linear colour (shading is linear; output is sRGB)
  return p;
}
inline BlockProperties with(BlockProperties p, glm::vec4 tint) {
  p.tint = tint;
  return p;
}
inline BlockProperties biomeTinted(BlockProperties p) {
  p.biomeTint = true;
  return p;
}
inline BlockProperties withFront(BlockProperties p, uint32_t frontTile) {
  p.front = {frontTile};
  p.hasFront = true;
  return p;
}
inline BlockProperties mine(BlockProperties p, float hardness, ToolCategory tool = ToolCategory::None,
                            uint8_t minTier = 0) {
  p.hardness = hardness;
  p.preferredTool = tool;
  p.minHarvestTier = minTier;
  return p;
}
} // namespace block_props

} // namespace lve
#include "furniture_defs.hpp"
namespace lve {

// The block table is built once, in block_types.cpp: building it in an inline function cost ~3 s
// of compile time in every file that looked up a block.
const BlockProperties *blockPropertiesTable();
inline const BlockProperties &blockProperties(BlockState state) {
  static const BlockProperties *const table = blockPropertiesTable();
  return table[state];
}

// Burns (turns into FIRE) next to fire. Logs and planks don't, so lightning can't take down
// whole forests or houses.
inline bool isFlammable(BlockState state) {
  switch (state) {
  case LEAVES:
  case AUTUMN_LEAVES:
  case SPRUCE_LEAVES:
  case HAY_BALE:
  case WOOL_WHITE:
    return true;
  default:
    return blockProperties(state).shape == BlockShape::Cross && state != FIRE;
  }
}

inline bool isWater(BlockState state) {
  return state == BlockState::WATER ||
         (state >= BlockState::WATER_FLOW_1 && state <= BlockState::WATER_FALL);
}
inline bool isLava(BlockState state) {
  return state == BlockState::LAVA ||
         (state >= BlockState::LAVA_FLOW_1 && state <= BlockState::LAVA_FALL);
}
inline bool sameFluid(BlockState a, BlockState b) {
  return (isWater(a) && isWater(b)) || (isLava(a) && isLava(b));
}
inline bool isFluid(BlockState state) { return blockProperties(state).absorption > 0.f; }
inline bool isLiquid(BlockState state) { return isWater(state) || isLava(state); }
inline bool hasGravity(BlockState state) {
  return state == BlockState::SAND || state == BlockState::RED_SAND || state == BlockState::GRAVEL;
}
// Water flow level: 0 = source, 1..7 = horizontal flow, 8 = falling, -1 = not water.
inline int waterLevel(BlockState state) {
  if (state == BlockState::WATER)
    return 0;
  if (state >= BlockState::WATER_FLOW_1 && state <= BlockState::WATER_FLOW_7)
    return 1 + (static_cast<int>(state) - static_cast<int>(BlockState::WATER_FLOW_1));
  if (state == BlockState::WATER_FALL)
    return 8;
  return -1;
}
inline BlockState waterStateForLevel(int level) {
  if (level <= 0)
    return BlockState::WATER;
  if (level <= 7)
    return static_cast<BlockState>(static_cast<int>(BlockState::WATER_FLOW_1) + (level - 1));
  return BlockState::WATER_FALL;
}
// Lava flow level: 0 = source, 1..3 = horizontal flow, 4 = falling, -1 = not lava.
inline int lavaLevel(BlockState state) {
  if (state == BlockState::LAVA)
    return 0;
  if (state >= BlockState::LAVA_FLOW_1 && state <= BlockState::LAVA_FLOW_3)
    return 1 + (static_cast<int>(state) - static_cast<int>(BlockState::LAVA_FLOW_1));
  if (state == BlockState::LAVA_FALL)
    return 4;
  return -1;
}
inline BlockState lavaStateForLevel(int level) {
  if (level <= 0)
    return BlockState::LAVA;
  if (level <= 3)
    return static_cast<BlockState>(static_cast<int>(BlockState::LAVA_FLOW_1) + (level - 1));
  return BlockState::LAVA_FALL;
}
inline bool isPlant(BlockState state) { return blockProperties(state).shape == BlockShape::Cross; }
inline bool isTorch(BlockState state) { return blockProperties(state).shape == BlockShape::Torch; }
inline bool isPortalFrame(BlockState state) {
  return state == BlockState::GREYSTONE || state == BlockState::OBSIDIAN;
}
inline bool isDoor(BlockState state) {
  return state >= BlockState::DOOR_BOT_N && state <= BlockState::DOOR_TOP_E_OPEN;
}
inline bool isDoorBottom(BlockState state) {
  return state >= BlockState::DOOR_BOT_N && state <= BlockState::DOOR_BOT_E_OPEN;
}
inline bool isDoorTop(BlockState state) {
  return state >= BlockState::DOOR_TOP_N && state <= BlockState::DOOR_TOP_E_OPEN;
}
inline bool isDoorOpen(BlockState state) {
  return (state >= BlockState::DOOR_BOT_N_OPEN && state <= BlockState::DOOR_BOT_E_OPEN) ||
         (state >= BlockState::DOOR_TOP_N_OPEN && state <= BlockState::DOOR_TOP_E_OPEN);
}
// Door facing: 0 = N (-Z), 1 = S (+Z), 2 = W (-X), 3 = E (+X).
inline int doorFacing(BlockState state) {
  if (!isDoor(state))
    return 0;
  return (static_cast<int>(state) - static_cast<int>(BlockState::DOOR_BOT_N)) & 3;
}
inline BlockState doorState(bool top, int facing, bool open) {
  const int f = facing & 3;
  const int base = top ? (open ? static_cast<int>(BlockState::DOOR_TOP_N_OPEN) : static_cast<int>(BlockState::DOOR_TOP_N))
                       : (open ? static_cast<int>(BlockState::DOOR_BOT_N_OPEN) : static_cast<int>(BlockState::DOOR_BOT_N));
  return static_cast<BlockState>(base + f);
}
inline BlockState doorToggle(BlockState state) {
  if (!isDoor(state))
    return state;
  return doorState(isDoorTop(state), doorFacing(state), !isDoorOpen(state));
}
// Edge of the cell where the 3/16-thick door leaf currently sits (0=-Z, 1=+Z, 2=-X, 3=+X).
inline int doorPanelEdge(BlockState state) {
  const int f = doorFacing(state);
  if (!isDoorOpen(state))
    return f;
  // Swing 90 deg around hinge when opened: N->E, E->S, S->W, W->N.
  static constexpr int OPEN_EDGE[4] = {3, 2, 0, 1};
  return OPEN_EDGE[f];
}

// Local-space selection/raycast AABB [lo, hi] within [-0.5, +0.5]^3 (-Y is up).
inline void blockSelectionBounds(BlockState state, glm::vec3 &lo, glm::vec3 &hi) {
  if (isFurniture(state)) {
    lo = glm::vec3{0.5f};
    hi = glm::vec3{-0.5f};
    for (const ShapeBox &b : blockBoxes(state)) {
      lo = glm::min(lo, b.lo);
      hi = glm::max(hi, b.hi);
    }
    return;
  }
  if (isDoor(state)) {
    constexpr float THICK = 3.f / 16.f;
    switch (doorPanelEdge(state)) {
    case 0: // -Z edge
      lo = {-0.5f, -0.5f, -0.5f};
      hi = {0.5f, 0.5f, -0.5f + THICK};
      return;
    case 1: // +Z edge
      lo = {-0.5f, -0.5f, 0.5f - THICK};
      hi = {0.5f, 0.5f, 0.5f};
      return;
    case 2: // -X edge
      lo = {-0.5f, -0.5f, -0.5f};
      hi = {-0.5f + THICK, 0.5f, 0.5f};
      return;
    default: // +X edge
      lo = {0.5f - THICK, -0.5f, -0.5f};
      hi = {0.5f, 0.5f, 0.5f};
      return;
    }
  }
  switch (state) {
  case BlockState::TORCH:
    lo = {-0.14f, -0.26f, -0.14f};
    hi = {0.14f, 0.50f, 0.14f};
    break;
  case BlockState::TORCH_WALL_PX:
    lo = {0.10f, -0.44f, -0.15f};
    hi = {0.50f, 0.34f, 0.15f};
    break;
  case BlockState::TORCH_WALL_NX:
    lo = {-0.50f, -0.44f, -0.15f};
    hi = {-0.10f, 0.34f, 0.15f};
    break;
  case BlockState::TORCH_WALL_PZ:
    lo = {-0.15f, -0.44f, 0.10f};
    hi = {0.15f, 0.34f, 0.50f};
    break;
  case BlockState::TORCH_WALL_NZ:
    lo = {-0.15f, -0.44f, -0.50f};
    hi = {0.15f, 0.34f, -0.10f};
    break;
  default:
    lo = {-0.5f, -0.5f, -0.5f};
    hi = {0.5f, 0.5f, 0.5f};
    break;
  }
}

// Should `self` emit the face it shares with `neighbor`?
inline bool shouldEmitFace(BlockState self, BlockState neighbor) {
  if (sameFluid(self, neighbor))
    return false; // no internal seams between source and flowing water/lava
  if (blockProperties(neighbor).shape != BlockShape::Cube)
    return true; // plants and torches don't cover anything
  // Lowered lava surface next to full solid block? Wait: solid neighbor with surfaceDrop > 0 (lava)
  // should NOT hide faces of adjacent solid blocks above its lowered surface.
  if (isLava(neighbor) && !isLava(self))
    return true;
  switch (blockProperties(neighbor).layer) {
  case RenderLayer::None:
    return true; // facing air
  case RenderLayer::Solid:
    return false; // hidden behind an opaque block
  default:
    // Neighbor is see-through: show our face, except between two identical blocks.
    return self != neighbor;
  }
}

struct BlockInfo {
  BlockState state;
};

} // namespace lve

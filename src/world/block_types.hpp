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
  X(STREET_LAMP) X(PLANTER) X(BONE_PILE) X(PELT)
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

inline const BlockProperties &blockProperties(BlockState state) {
  using namespace block_props;
  static const std::array<BlockProperties, BLOCK_STATE_COUNT> table = [] {
    std::array<BlockProperties, BLOCK_STATE_COUNT> t{};
    t[AIR] = BlockProperties{};
    t[AIR].name = "Air";
    t[AIR].solid = false;
    t[AIR].breakable = false;
    t[AIR].hardness = -1.f;
    t[AIR].lightOpacity = 0;

    BlockProperties water = cube("Water", tex::WATER, RenderLayer::Translucent);
    water.tint = {0.12f, 0.32f, 0.55f, 1.f};
    water.surfaceDrop = 0.125f;
    water.absorption = 0.3f;
    water.solid = false;
    water.breakable = false;
    water.hardness = -1.f;
    water.lightOpacity = 2;
    t[WATER] = water;

    t[STONE] = mine(cube("Stone", tex::STONE), 2.2f, ToolCategory::Pickaxe, 1);
    t[DIRT] = mine(cube("Dirt", tex::DIRT), 0.65f, ToolCategory::Shovel, 0);
    t[GRASS] = mine(biomeTinted(cube("Grass Block", tex::GRASS_TOP, tex::GRASS_SIDE, tex::DIRT)), 0.75f,
                    ToolCategory::Shovel, 0);
    t[GRASS].biomeTintTopOnly = true;
    t[SAND] = mine(cube("Sand", tex::SAND), 0.6f, ToolCategory::Shovel, 0);
    t[ICE] = mine(with(cube("Ice", tex::ICE, RenderLayer::Translucent), {0.9f, 0.95f, 1.f, 0.5f}), 0.7f,
                  ToolCategory::Pickaxe, 0);
    t[GLASS] = mine(cube("Glass", tex::GLASS, RenderLayer::Cutout), 0.4f, ToolCategory::None, 0);
    t[GLASS].lightOpacity = 0;

    t[PLANKS] = mine(cube("Oak Planks", tex::PLANKS), 1.8f, ToolCategory::Axe, 0);

    BlockProperties torch = cube("Torch", tex::LAVA, tex::LOG_SIDE, tex::LOG_TOP, RenderLayer::Cutout);
    torch.shape = BlockShape::Torch;
    torch.solid = false;
    torch.hardness = 0.05f;
    torch.lightOpacity = 0;
    torch.emissive = true;
    torch.lightEmission = {15, 11, 6};
    torch.emission = {1.4f, 1.0f, 0.6f};
    t[TORCH] = torch;

    // Linear tints (sRGB-ish saturated colours), alpha = pane opacity.
    auto stained = [](const char *name, glm::vec3 colour) {
      BlockProperties p = mine(with(cube(name, tex::GLASS, RenderLayer::Translucent), glm::vec4{colour, 0.55f}), 0.4f);
      p.stained = true;
      p.lightOpacity = 0;
      return p;
    };
    t[STAINED_GLASS_RED] = stained("Red Stained Glass", {0.85f, 0.04f, 0.03f});
    t[STAINED_GLASS_YELLOW] = stained("Yellow Stained Glass", {0.9f, 0.7f, 0.02f});
    t[STAINED_GLASS_GREEN] = stained("Green Stained Glass", {0.08f, 0.7f, 0.06f});
    t[STAINED_GLASS_BLUE] = stained("Blue Stained Glass", {0.04f, 0.15f, 0.9f});
    t[STAINED_GLASS_PURPLE] = stained("Purple Stained Glass", {0.5f, 0.05f, 0.8f});

    BlockProperties entity{}; // layer None: never meshed or collided with
    entity.name = "Entity";
    entity.shape = BlockShape::Entity;
    entity.solid = false;
    entity.breakable = false;
    entity.hardness = -1.f;
    entity.lightOpacity = 0;
    t[ENTITY] = entity;

    t[LEAVES] = mine(biomeTinted(cube("Oak Leaves", tex::LEAVES, RenderLayer::Cutout)), 0.3f, ToolCategory::Hoe, 0);
    t[LOG] = mine(cube("Oak Log", tex::LOG_TOP, tex::LOG_SIDE, tex::LOG_TOP), 2.0f, ToolCategory::Axe, 0);
    t[BIRCH_LOG] = mine(cube("Birch Log", tex::BIRCH_TOP, tex::BIRCH_SIDE, tex::BIRCH_TOP), 2.0f, ToolCategory::Axe, 0);
    t[AUTUMN_LEAVES] = mine(cube("Autumn Leaves", tex::AUTUMN_LEAVES, RenderLayer::Cutout), 0.3f, ToolCategory::Hoe, 0);
    t[SNOWY_GRASS] = mine(cube("Snowy Grass", tex::SNOW, tex::SNOW_DIRT_SIDE, tex::DIRT), 0.75f, ToolCategory::Shovel, 0);
    t[SNOW] = mine(cube("Snow Block", tex::SNOW), 0.5f, ToolCategory::Shovel, 0);
    t[SNOWY_STONE] = mine(cube("Snowy Stone", tex::SNOW, tex::SNOW_STONE_SIDE, tex::STONE), 2.2f, ToolCategory::Pickaxe, 1);
    t[GRAVEL] = mine(cube("Gravel", tex::GRAVEL), 0.75f, ToolCategory::Shovel, 0);
    t[RED_SAND] = mine(cube("Red Sand", tex::RED_SAND, tex::RED_SAND_SIDE, tex::RED_ROCK), 0.65f, ToolCategory::Shovel, 0);
    t[RED_ROCK] = mine(cube("Red Rock", tex::RED_ROCK), 2.4f, ToolCategory::Pickaxe, 1);
    t[GREYSTONE] = mine(cube("Deepslate", tex::GREYSTONE), 3.0f, ToolCategory::Pickaxe, 1);
    t[CACTUS] = mine(cube("Cactus", tex::CACTUS_TOP, tex::CACTUS_SIDE, tex::CACTUS_TOP), 0.5f, ToolCategory::None, 0);
    t[MUSHROOM_CAP_RED] = mine(cube("Red Mushroom Cap", tex::MUSHROOM_CAP_RED), 0.5f, ToolCategory::Axe, 0);
    t[MUSHROOM_CAP_TAN] = mine(cube("Brown Mushroom Cap", tex::MUSHROOM_CAP_TAN), 0.5f, ToolCategory::Axe, 0);
    t[MUSHROOM_STEM] = mine(cube("Mushroom Stem", tex::BIRCH_TOP, tex::BIRCH_SIDE, tex::BIRCH_TOP), 0.5f, ToolCategory::Axe, 0);

    BlockProperties lava = cube("Lava", tex::LAVA);
    lava.solid = false;
    lava.breakable = false;
    lava.hardness = -1.f;
    lava.surfaceDrop = 0.125f;
    lava.emissive = true;
    lava.lightOpacity = 0;
    lava.lightEmission = {15, 9, 3};
    lava.emission = {1.2f, 1.0f, 0.8f};
    t[LAVA] = lava;

    t[COAL_ORE] = mine(cube("Coal Ore", tex::COAL_ORE), 3.0f, ToolCategory::Pickaxe, 1);
    t[IRON_ORE] = mine(cube("Iron Ore", tex::IRON_ORE), 3.6f, ToolCategory::Pickaxe, 2);
    t[GOLD_ORE] = mine(cube("Gold Ore", tex::GOLD_ORE), 4.0f, ToolCategory::Pickaxe, 3);
    t[DIAMOND_ORE] = mine(cube("Diamond Ore", tex::DIAMOND_ORE), 4.8f, ToolCategory::Pickaxe, 3);
    t[EMERALD_ORE] = mine(cube("Emerald Ore", tex::EMERALD_ORE), 4.8f, ToolCategory::Pickaxe, 3);
    t[RUBY_ORE] = mine(cube("Ruby Ore", tex::RUBY_ORE), 4.8f, ToolCategory::Pickaxe, 3);

    t[TALL_GRASS] = plant("Tall Grass", tex::TUFT_B, true);
    t[SHORT_GRASS] = plant("Short Grass", tex::TUFT_A, true);
    t[FERN] = plant("Fern", tex::TUFT_C, true);
    t[DRY_GRASS] = plant("Dry Grass", tex::DRY_GRASS);
    t[DEAD_BUSH] = plant("Dead Bush", tex::DEAD_BUSH);
    t[FLOWER_RED] = plant("Red Poppy", tex::FLOWER_RED);
    t[FLOWER_YELLOW] = plant("Dandelion", tex::FLOWER_YELLOW);
    t[FLOWER_BLUE] = plant("Cornflower", tex::FLOWER_BLUE);
    t[FLOWER_WHITE] = plant("Oxeye Daisy", tex::FLOWER_WHITE);
    t[LAVENDER] = plant("Lavender", tex::LAVENDER);
    t[MUSHROOM_RED] = plant("Red Mushroom", tex::MUSHROOM_RED);
    t[MUSHROOM_BROWN] = plant("Brown Mushroom", tex::MUSHROOM_BROWN);
    t[PEBBLES] = plant("Pebbles", tex::PEBBLES);
    t[MOSSY_PEBBLES] = plant("Mossy Pebbles", tex::MOSSY_PEBBLES);
    t[WHEAT] = plant("Wild Wheat", tex::WHEAT);

    BlockProperties crystal = mine(with(cube("Glow Crystal", tex::ICE), {0.5f, 0.16f, 1.f, 1.f}), 1.5f, ToolCategory::Pickaxe, 1);
    crystal.emissive = true;
    crystal.lightEmission = {10, 5, 14};
    crystal.emission = {0.5f, 0.5f, 0.5f};
    t[GLOW_CRYSTAL] = crystal;

    BlockProperties glowMushroom = with(plant("Glow Mushroom", tex::MUSHROOM_BROWN), {0.08f, 0.85f, 1.f, 1.f});
    glowMushroom.emissive = true;
    glowMushroom.lightEmission = {3, 11, 12};
    glowMushroom.emission = {0.8f, 0.8f, 0.8f};
    t[GLOW_MUSHROOM] = glowMushroom;

    // --- Survival expansion blocks ---
    BlockProperties bedrock = cube("Bedrock", tex::BEDROCK);
    bedrock.breakable = false;
    bedrock.hardness = -1.f;
    t[BEDROCK] = bedrock;

    t[COBBLESTONE] = mine(cube("Cobblestone", tex::COBBLESTONE), 2.4f, ToolCategory::Pickaxe, 1);
    t[MOSSY_COBBLESTONE] = mine(cube("Mossy Cobblestone", tex::MOSSY_COBBLESTONE), 2.4f, ToolCategory::Pickaxe, 1);
    t[STONE_BRICKS] = mine(cube("Stone Bricks", tex::STONE_BRICKS), 2.4f, ToolCategory::Pickaxe, 1);
    t[SANDSTONE] = mine(cube("Sandstone", tex::SANDSTONE_TOP, tex::SANDSTONE_SIDE, tex::SANDSTONE_TOP), 1.6f,
                        ToolCategory::Pickaxe, 1);
    t[CLAY] = mine(cube("Clay", tex::CLAY), 0.75f, ToolCategory::Shovel, 0);
    t[BRICKS] = mine(cube("Bricks", tex::BRICKS), 2.6f, ToolCategory::Pickaxe, 1);
    t[OBSIDIAN] = mine(cube("Obsidian", tex::OBSIDIAN), 14.0f, ToolCategory::Pickaxe, 4);
    t[COPPER_ORE] = mine(cube("Copper Ore", tex::COPPER_ORE), 3.2f, ToolCategory::Pickaxe, 2);

    t[SPRUCE_LOG] = mine(cube("Spruce Log", tex::SPRUCE_LOG_TOP, tex::SPRUCE_LOG_SIDE, tex::SPRUCE_LOG_TOP), 2.0f,
                         ToolCategory::Axe, 0);
    t[SPRUCE_LEAVES] = mine(cube("Spruce Leaves", tex::SPRUCE_LEAVES, RenderLayer::Cutout), 0.3f, ToolCategory::Hoe, 0);
    t[BIRCH_PLANKS] = mine(cube("Birch Planks", tex::BIRCH_PLANKS), 1.8f, ToolCategory::Axe, 0);
    t[SPRUCE_PLANKS] = mine(cube("Spruce Planks", tex::SPRUCE_PLANKS), 1.8f, ToolCategory::Axe, 0);

    BlockProperties craftingTable = mine(
        withFront(cube("Crafting Table", tex::CRAFTING_TABLE_TOP, tex::CRAFTING_TABLE_SIDE, tex::PLANKS),
                  tex::CRAFTING_TABLE_FRONT),
        2.0f, ToolCategory::Axe, 0);
    craftingTable.interactable = true;
    t[CRAFTING_TABLE] = craftingTable;

    BlockProperties furnace = mine(
        withFront(cube("Furnace", tex::FURNACE_TOP, tex::FURNACE_SIDE, tex::FURNACE_TOP), tex::FURNACE_FRONT),
        3.0f, ToolCategory::Pickaxe, 1);
    furnace.interactable = true;
    t[FURNACE] = furnace;

    BlockProperties furnaceLit = mine(
        withFront(cube("Lit Furnace", tex::FURNACE_TOP, tex::FURNACE_SIDE, tex::FURNACE_TOP), tex::FURNACE_FRONT_LIT),
        3.0f, ToolCategory::Pickaxe, 1);
    furnaceLit.interactable = true;
    furnaceLit.emissive = true;
    furnaceLit.lightEmission = {15, 9, 4};
    furnaceLit.emission = {0.9f, 0.55f, 0.25f};
    t[FURNACE_LIT] = furnaceLit;

    BlockProperties chest =
        mine(withFront(cube("Chest", tex::CHEST_TOP, tex::CHEST_SIDE, tex::CHEST_TOP), tex::CHEST_FRONT), 2.2f,
             ToolCategory::Axe, 0);
    chest.interactable = true;
    t[CHEST] = chest;

    t[COAL_BLOCK] = mine(cube("Coal Block", tex::COAL_BLOCK), 3.6f, ToolCategory::Pickaxe, 1);
    t[COPPER_BLOCK] = mine(cube("Copper Block", tex::COPPER_BLOCK), 3.8f, ToolCategory::Pickaxe, 2);
    t[IRON_BLOCK] = mine(cube("Iron Block", tex::IRON_BLOCK), 4.2f, ToolCategory::Pickaxe, 2);
    t[GOLD_BLOCK] = mine(cube("Gold Block", tex::GOLD_BLOCK), 4.0f, ToolCategory::Pickaxe, 3);
    t[DIAMOND_BLOCK] = mine(cube("Diamond Block", tex::DIAMOND_BLOCK), 5.0f, ToolCategory::Pickaxe, 3);

    t[HAY_BALE] = mine(cube("Hay Bale", tex::HAY_BALE_TOP, tex::HAY_BALE_SIDE, tex::HAY_BALE_TOP), 0.7f,
                       ToolCategory::Hoe, 0);
    t[WOOL_WHITE] = mine(cube("White Wool", tex::WOOL_WHITE), 0.8f, ToolCategory::None, 0);

    BlockProperties campfire =
        mine(cube("Campfire", tex::CAMPFIRE_TOP, tex::LOG_SIDE, tex::LOG_TOP), 1.5f, ToolCategory::Axe, 0);
    campfire.emissive = true;
    campfire.lightEmission = {15, 10, 4};
    campfire.emission = {1.3f, 0.8f, 0.35f};
    t[CAMPFIRE] = campfire;

    t[TORCH_WALL_PX] = torch;
    t[TORCH_WALL_NX] = torch;
    t[TORCH_WALL_PZ] = torch;
    t[TORCH_WALL_NZ] = torch;

    // Flowing water levels (progressively lower surfaceDrop as stream spreads outward).
    static constexpr float WATER_DROPS[7] = {0.22f, 0.34f, 0.46f, 0.58f, 0.70f, 0.80f, 0.88f};
    for (int i = 0; i < 7; i++) {
      BlockProperties wf = water;
      wf.name = "Flowing Water";
      wf.surfaceDrop = WATER_DROPS[i];
      t[static_cast<size_t>(WATER_FLOW_1) + i] = wf;
    }
    {
      BlockProperties wfall = water;
      wfall.name = "Falling Water";
      wfall.surfaceDrop = 0.f;
      t[WATER_FALL] = wfall;
    }

    // Flowing lava levels (spreads 3 blocks horizontally in overworld).
    static constexpr float LAVA_DROPS[3] = {0.30f, 0.52f, 0.74f};
    for (int i = 0; i < 3; i++) {
      BlockProperties lf = lava;
      lf.name = "Flowing Lava";
      lf.surfaceDrop = LAVA_DROPS[i];
      t[static_cast<size_t>(LAVA_FLOW_1) + i] = lf;
    }
    {
      BlockProperties lfall = lava;
      lfall.name = "Falling Lava";
      lfall.surfaceDrop = 0.f;
      t[LAVA_FALL] = lfall;
    }

    // Openable 2-block-tall Oak Doors (closed = solid, open = pass-through; all interactable).
    auto makeDoor = [](bool top, bool open) {
      BlockProperties d = mine(cube("Oak Door", tex::PLANKS, top ? tex::DOOR_OAK_TOP : tex::DOOR_OAK_BOTTOM,
                                    tex::PLANKS, RenderLayer::Cutout),
                               2.0f, ToolCategory::Axe, 0);
      d.shape = BlockShape::Door;
      d.interactable = true;
      d.solid = !open;
      d.lightOpacity = open ? 0 : 1;
      return d;
    };
    const BlockProperties doorBotClosed = makeDoor(false, false);
    const BlockProperties doorBotOpen = makeDoor(false, true);
    const BlockProperties doorTopClosed = makeDoor(true, false);
    const BlockProperties doorTopOpen = makeDoor(true, true);
    for (int f = 0; f < 4; f++) {
      t[static_cast<size_t>(DOOR_BOT_N) + f] = doorBotClosed;
      t[static_cast<size_t>(DOOR_BOT_N_OPEN) + f] = doorBotOpen;
      t[static_cast<size_t>(DOOR_TOP_N) + f] = doorTopClosed;
      t[static_cast<size_t>(DOOR_TOP_N_OPEN) + f] = doorTopOpen;
    }

    // --- Ballefars Garasje dimension blocks ---
    t[GARAGE_CONCRETE] = mine(cube("Garage Concrete", tex::GARAGE_CONCRETE), 2.8f, ToolCategory::Pickaxe, 1);
    t[GARAGE_FLOOR] = mine(cube("Garage Floor", tex::GARAGE_FLOOR), 2.6f, ToolCategory::Pickaxe, 1);
    t[CORRUGATED_METAL] = mine(cube("Corrugated Metal", tex::CORRUGATED_METAL), 3.0f, ToolCategory::Pickaxe, 1);
    t[CARDBOARD_BOX] = mine(cube("Cardboard Box", tex::CARDBOARD_BOX_TOP, tex::CARDBOARD_BOX_SIDE, tex::CARDBOARD_BOX_TOP),
                            0.55f, ToolCategory::Axe, 0);

    BlockProperties fluor = mine(cube("Fluorescent Light", tex::FLUORESCENT_LIGHT), 0.7f, ToolCategory::Pickaxe, 0);
    fluor.emissive = true;
    fluor.lightEmission = {13, 15, 13};
    fluor.emission = {1.15f, 1.38f, 1.18f};
    t[FLUORESCENT_LIGHT] = fluor;

    t[WASHING_MACHINE] = mine(
        withFront(cube("Washing Machine", tex::WASHING_MACHINE_SIDE, tex::WASHING_MACHINE_SIDE, tex::WASHING_MACHINE_SIDE),
                  tex::WASHING_MACHINE_FRONT),
        3.2f, ToolCategory::Pickaxe, 2);
    t[OIL_DRUM] = mine(cube("Oil Drum", tex::OIL_DRUM_TOP, tex::OIL_DRUM_SIDE, tex::OIL_DRUM_TOP), 2.6f,
                       ToolCategory::Pickaxe, 1);

    BlockProperties portal = cube("Garage Portal", tex::GARAGE_PORTAL, RenderLayer::Translucent);
    portal.tint = {1.0f, 0.74f, 0.36f, 0.78f};
    portal.solid = false;
    portal.breakable = true;
    portal.hardness = 0.25f;
    portal.lightOpacity = 0;
    portal.emissive = true;
    portal.lightEmission = {15, 8, 2};
    portal.emission = {1.55f, 0.62f, 0.12f};
    t[GARAGE_PORTAL] = portal;

    // Fire from lightning strikes: crossed animated flames, emits light, burns out on its own.
    BlockProperties fire = plant("Fire", tex::FIRE_0);
    fire.top = fire.side = fire.bottom = {tex::FIRE_0, 4, 90};
    fire.breakable = true;
    fire.hardness = 0.f;
    fire.emissive = true;
    fire.lightEmission = {15, 10, 4};
    fire.emission = {2.2f, 1.2f, 0.45f};
    t[FIRE] = fire;
    // --- Settlements: streets, buildings, interiors ---
    t[ASPHALT] = mine(cube("Asphalt", tex::ASPHALT), 1.8f, ToolCategory::Pickaxe, 1);
    t[ROAD_LINE_WHITE_Z] = mine(cube("Road Marking", tex::ROAD_LINE_WHITE, tex::ASPHALT, tex::ASPHALT), 1.8f, ToolCategory::Pickaxe, 1);
    t[ROAD_LINE_WHITE_X] = mine(cube("Road Marking", tex::ROAD_LINE_WHITE_X, tex::ASPHALT, tex::ASPHALT), 1.8f, ToolCategory::Pickaxe, 1);
    t[ROAD_LINE_YELLOW_Z] = mine(cube("Road Marking", tex::ROAD_LINE_YELLOW, tex::ASPHALT, tex::ASPHALT), 1.8f, ToolCategory::Pickaxe, 1);
    t[ROAD_LINE_YELLOW_X] = mine(cube("Road Marking", tex::ROAD_LINE_YELLOW_X, tex::ASPHALT, tex::ASPHALT), 1.8f, ToolCategory::Pickaxe, 1);
    t[CROSSWALK_Z] = mine(cube("Crosswalk", tex::CROSSWALK, tex::ASPHALT, tex::ASPHALT), 1.8f, ToolCategory::Pickaxe, 1);
    t[CROSSWALK_X] = mine(cube("Crosswalk", tex::CROSSWALK_X, tex::ASPHALT, tex::ASPHALT), 1.8f, ToolCategory::Pickaxe, 1);
    t[SIDEWALK] = mine(cube("Sidewalk", tex::SIDEWALK, tex::CONCRETE, tex::CONCRETE), 1.8f, ToolCategory::Pickaxe, 1);
    t[CONCRETE] = mine(cube("Concrete", tex::CONCRETE), 1.8f, ToolCategory::Pickaxe, 1);
    t[CONCRETE_RED] = mine(with(cube("Red Concrete", tex::CONCRETE), {0.62f, 0.16f, 0.12f, 1.f}), 1.8f, ToolCategory::Pickaxe, 1);
    t[CONCRETE_BLUE] = mine(with(cube("Blue Concrete", tex::CONCRETE), {0.14f, 0.26f, 0.58f, 1.f}), 1.8f, ToolCategory::Pickaxe, 1);
    t[CONCRETE_YELLOW] = mine(with(cube("Yellow Concrete", tex::CONCRETE), {0.86f, 0.66f, 0.16f, 1.f}), 1.8f, ToolCategory::Pickaxe, 1);
    t[CONCRETE_GREEN] = mine(with(cube("Green Concrete", tex::CONCRETE), {0.22f, 0.46f, 0.20f, 1.f}), 1.8f, ToolCategory::Pickaxe, 1);
    t[CONCRETE_BLACK] = mine(with(cube("Black Concrete", tex::CONCRETE), {0.12f, 0.12f, 0.13f, 1.f}), 1.8f, ToolCategory::Pickaxe, 1);
    t[CONCRETE_PANEL] = mine(cube("Concrete Panel", tex::CONCRETE_PANEL), 1.8f, ToolCategory::Pickaxe, 1);
    t[OFFICE_WINDOW] = mine(cube("Office Window", tex::OFFICE_WINDOW), 0.6f);
    t[ROOF_TILES_RED] = mine(cube("Red Roof Tiles", tex::ROOF_TILES_RED), 1.5f, ToolCategory::Pickaxe, 0);
    t[ROOF_TILES_GREY] = mine(cube("Grey Roof Tiles", tex::ROOF_TILES_GREY), 1.5f, ToolCategory::Pickaxe, 0);
    t[PLASTER] = mine(cube("Plaster", tex::PLASTER), 1.2f, ToolCategory::Pickaxe, 0);
    t[TILE_FLOOR] = mine(cube("Tile Floor", tex::TILE_FLOOR), 1.5f, ToolCategory::Pickaxe, 0);
    t[PARQUET] = mine(cube("Parquet", tex::PARQUET), 1.5f, ToolCategory::Axe, 0);
    t[METRO_TILE] = mine(cube("Metro Tiles", tex::METRO_TILE), 1.5f, ToolCategory::Pickaxe, 0);
    t[STEEL] = mine(cube("Steel", tex::STEEL), 4.f, ToolCategory::Pickaxe, 2);
    t[MARBLE] = mine(cube("Marble", tex::MARBLE), 2.5f, ToolCategory::Pickaxe, 1);
    t[BRONZE] = mine(cube("Bronze", tex::BRONZE), 4.f, ToolCategory::Pickaxe, 2);
    t[BOOKSHELF] = mine(cube("Bookshelf", tex::PLANKS, tex::BOOKSHELF, tex::PLANKS), 1.5f, ToolCategory::Axe, 0);
    BlockProperties lampGlow = mine(cube("Lamp", tex::LAMP_GLOW), 0.6f);
    lampGlow.emissive = true;
    lampGlow.lightEmission = {14, 13, 10};
    lampGlow.emission = {2.2f, 1.95f, 1.45f};
    t[LAMP_GLOW] = lampGlow;

    // Furniture & fixtures: Boxes shape (furniture_defs.hpp), see-through for light and culling.
    for (int k = 0; k < FURNITURE_COUNT; k++) {
      const furniture_detail::Kind &kind = furniture_detail::kinds()[static_cast<size_t>(k)];
      const uint32_t tile = kind.boxes.empty() ? tex::PLANKS : kind.boxes.front().tile;
      BlockProperties f = mine(cube(kind.name, tile), kind.hardness, ToolCategory::Axe, 0);
      f.shape = BlockShape::Boxes;
      f.solid = kind.solid;
      f.lightOpacity = 0;
      if (kind.lightEmission != glm::u8vec3{0}) {
        f.emissive = true;
        f.lightEmission = kind.lightEmission;
        f.emission = kind.emission;
      }
      for (int facing = 0; facing < 4; facing++)
        t[furnitureState(static_cast<Furniture>(k), facing)] = f;
    }

    return t;
  }();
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

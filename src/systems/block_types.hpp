#pragma once

// Block registry: types, render layers and per-type properties. Vulkan-free so the world
// generator (and offline tools) can use it; mesh geometry lives in lve_block.hpp.

#include "block_textures.hpp"

// libs
#include <glm/glm.hpp>
#include <glm/gtc/type_precision.hpp>

// std
#include <array>
#include <cstddef>
#include <cstdint>

namespace lve {

// Block types. The order must match the table in blockProperties().
enum BlockState : uint8_t {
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
  // never in the world: material of mob geometry
  ENTITY,
  BLOCK_STATE_COUNT
};

// How a block's faces are rendered. Each layer gets its own mesh per chunk and its own
// pipeline, drawn in this order:
//   Solid       - opaque, no blending
//   Cutout      - fully opaque or fully clear per pixel (alpha-test, no blending/sorting,
//                 writes depth), e.g. leaves, glass, plants
//   Translucent - alpha-blended, drawn last, back to front, without depth writes, e.g. water
enum class RenderLayer : uint8_t { None, Solid, Cutout, Translucent };
constexpr size_t RENDER_LAYER_COUNT = 4;

// Geometry: a full cube (faces culled against neighbours), or two crossed quads (plants;
// always drawn, never hide neighbouring faces).
// Cube: full block. Cross: two crossed quads (plants). Torch: a thin upright stick. Entity: not a
// block (mob geometry uses it as its material id).
enum class BlockShape : uint8_t { Cube, Cross, Torch, Entity };

// A tile in textures/blocks.png (see block_textures.hpp). Animated textures are `frames`
// consecutive tiles, each shown for `frameMs` milliseconds.
struct BlockTexture {
  uint32_t tile;
  uint32_t frames = 1;
  uint32_t frameMs = 0;
};

struct BlockProperties {
  RenderLayer layer = RenderLayer::None;
  BlockTexture top{0};
  BlockTexture side{0};
  BlockTexture bottom{0};
  glm::vec4 tint{1.f}; // multiplied with the texture; alpha controls translucency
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
};

namespace block_props {
inline BlockProperties cube(uint32_t top, uint32_t side, uint32_t bottom, RenderLayer layer = RenderLayer::Solid) {
  BlockProperties p;
  p.layer = layer;
  p.lightOpacity = layer == RenderLayer::Solid ? 15 : 1; // see-through blocks dim light a little
  p.top = {top};
  p.side = {side};
  p.bottom = {bottom};
  return p;
}
inline BlockProperties cube(uint32_t all, RenderLayer layer = RenderLayer::Solid) { return cube(all, all, all, layer); }
inline BlockProperties plant(uint32_t tile, bool biomeTint = false) {
  BlockProperties p = cube(tile, RenderLayer::Cutout);
  p.shape = BlockShape::Cross;
  p.solid = false;
  p.lightOpacity = 0;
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
} // namespace block_props

inline const BlockProperties &blockProperties(BlockState state) {
  using namespace block_props;
  static const std::array<BlockProperties, BLOCK_STATE_COUNT> table = [] {
    std::array<BlockProperties, BLOCK_STATE_COUNT> t{};
    t[AIR] = BlockProperties{};
    t[AIR].solid = false;
    t[AIR].breakable = false;
    t[AIR].lightOpacity = 0;

    BlockProperties water = cube(tex::WATER, RenderLayer::Translucent);
    water.tint = {0.12f, 0.32f, 0.55f, 1.f};
    water.surfaceDrop = 0.125f;
    water.absorption = 0.3f;
    water.solid = false;
    water.breakable = false;
    water.lightOpacity = 2;
    t[WATER] = water;

    t[STONE] = cube(tex::STONE);
    t[DIRT] = cube(tex::DIRT);
    t[GRASS] = biomeTinted(cube(tex::GRASS_TOP, tex::GRASS_SIDE, tex::DIRT));
    t[GRASS].biomeTintTopOnly = true;
    t[SAND] = cube(tex::SAND);
    t[ICE] = with(cube(tex::ICE, RenderLayer::Translucent), {0.9f, 0.95f, 1.f, 0.5f});
    t[GLASS] = cube(tex::GLASS, RenderLayer::Cutout);
    t[GLASS].lightOpacity = 0;

    t[PLANKS] = cube(tex::PLANKS);

    BlockProperties torch = cube(tex::LAVA, tex::LOG_SIDE, tex::LOG_TOP, RenderLayer::Cutout);
    torch.shape = BlockShape::Torch;
    torch.solid = false;
    torch.lightOpacity = 0;
    torch.emissive = true;
    torch.lightEmission = {15, 11, 6};
    torch.emission = {1.4f, 1.0f, 0.6f};
    t[TORCH] = torch;

    // Linear tints (sRGB-ish saturated colours), alpha = pane opacity.
    auto stained = [](glm::vec3 colour) {
      BlockProperties p = with(cube(tex::GLASS, RenderLayer::Translucent), glm::vec4{colour, 0.55f});
      p.stained = true;
      p.lightOpacity = 0;
      return p;
    };
    t[STAINED_GLASS_RED] = stained({0.85f, 0.04f, 0.03f});
    t[STAINED_GLASS_YELLOW] = stained({0.9f, 0.7f, 0.02f});
    t[STAINED_GLASS_GREEN] = stained({0.08f, 0.7f, 0.06f});
    t[STAINED_GLASS_BLUE] = stained({0.04f, 0.15f, 0.9f});
    t[STAINED_GLASS_PURPLE] = stained({0.5f, 0.05f, 0.8f});

    BlockProperties entity{}; // layer None: never meshed or collided with
    entity.shape = BlockShape::Entity;
    entity.solid = false;
    entity.breakable = false;
    entity.lightOpacity = 0;
    t[ENTITY] = entity;
    t[LEAVES] = biomeTinted(cube(tex::LEAVES, RenderLayer::Cutout));

    t[LOG] = cube(tex::LOG_TOP, tex::LOG_SIDE, tex::LOG_TOP);
    t[BIRCH_LOG] = cube(tex::BIRCH_TOP, tex::BIRCH_SIDE, tex::BIRCH_TOP);
    t[AUTUMN_LEAVES] = cube(tex::AUTUMN_LEAVES, RenderLayer::Cutout);
    t[SNOWY_GRASS] = cube(tex::SNOW, tex::SNOW_DIRT_SIDE, tex::DIRT);
    t[SNOW] = cube(tex::SNOW);
    t[SNOWY_STONE] = cube(tex::SNOW, tex::SNOW_STONE_SIDE, tex::STONE);
    t[GRAVEL] = cube(tex::GRAVEL);
    t[RED_SAND] = cube(tex::RED_SAND, tex::RED_SAND_SIDE, tex::RED_ROCK);
    t[RED_ROCK] = cube(tex::RED_ROCK);
    t[GREYSTONE] = cube(tex::GREYSTONE);
    t[CACTUS] = cube(tex::CACTUS_TOP, tex::CACTUS_SIDE, tex::CACTUS_TOP);
    t[MUSHROOM_CAP_RED] = cube(tex::MUSHROOM_CAP_RED);
    t[MUSHROOM_CAP_TAN] = cube(tex::MUSHROOM_CAP_TAN);
    t[MUSHROOM_STEM] = cube(tex::BIRCH_TOP, tex::BIRCH_SIDE, tex::BIRCH_TOP);

    BlockProperties lava = cube(tex::LAVA);
    lava.solid = false;
    lava.breakable = false;
    lava.emissive = true;
    lava.lightOpacity = 0;
    lava.lightEmission = {15, 9, 3};
    lava.emission = {1.2f, 1.0f, 0.8f};
    t[LAVA] = lava;

    t[COAL_ORE] = cube(tex::COAL_ORE);
    t[IRON_ORE] = cube(tex::IRON_ORE);
    t[GOLD_ORE] = cube(tex::GOLD_ORE);
    t[DIAMOND_ORE] = cube(tex::DIAMOND_ORE);
    t[EMERALD_ORE] = cube(tex::EMERALD_ORE);
    t[RUBY_ORE] = cube(tex::RUBY_ORE);

    t[TALL_GRASS] = plant(tex::TUFT_B, true);
    t[SHORT_GRASS] = plant(tex::TUFT_A, true);
    t[FERN] = plant(tex::TUFT_C, true);
    t[DRY_GRASS] = plant(tex::DRY_GRASS);
    t[DEAD_BUSH] = plant(tex::DEAD_BUSH);
    t[FLOWER_RED] = plant(tex::FLOWER_RED);
    t[FLOWER_YELLOW] = plant(tex::FLOWER_YELLOW);
    t[FLOWER_BLUE] = plant(tex::FLOWER_BLUE);
    t[FLOWER_WHITE] = plant(tex::FLOWER_WHITE);
    t[LAVENDER] = plant(tex::LAVENDER);
    t[MUSHROOM_RED] = plant(tex::MUSHROOM_RED);
    t[MUSHROOM_BROWN] = plant(tex::MUSHROOM_BROWN);
    t[PEBBLES] = plant(tex::PEBBLES);
    t[MOSSY_PEBBLES] = plant(tex::MOSSY_PEBBLES);
    t[WHEAT] = plant(tex::WHEAT);

    BlockProperties crystal = with(cube(tex::ICE), {0.5f, 0.16f, 1.f, 1.f});
    crystal.emissive = true;
    crystal.lightEmission = {10, 5, 14};
    crystal.emission = {0.5f, 0.5f, 0.5f};
    t[GLOW_CRYSTAL] = crystal;

    BlockProperties glowMushroom = with(plant(tex::MUSHROOM_BROWN), {0.08f, 0.85f, 1.f, 1.f});
    glowMushroom.emissive = true;
    glowMushroom.lightEmission = {3, 11, 12};
    glowMushroom.emission = {0.8f, 0.8f, 0.8f};
    t[GLOW_MUSHROOM] = glowMushroom;
    return t;
  }();
  return table[state];
}

inline bool isFluid(BlockState state) { return blockProperties(state).absorption > 0.f; }
inline bool isPlant(BlockState state) { return blockProperties(state).shape == BlockShape::Cross; }

// Should `self` emit the face it shares with `neighbor`?
inline bool shouldEmitFace(BlockState self, BlockState neighbor) {
  if (blockProperties(neighbor).shape != BlockShape::Cube)
    return true; // plants and torches don't cover anything
  switch (blockProperties(neighbor).layer) {
  case RenderLayer::None:
    return true; // facing air
  case RenderLayer::Solid:
    return false; // hidden behind an opaque block
  default:
    // Neighbor is see-through: show our face, except between two identical blocks
    // (no internal water-water faces).
    return self != neighbor;
  }
}

struct BlockInfo {
  BlockState state;
};

} // namespace lve

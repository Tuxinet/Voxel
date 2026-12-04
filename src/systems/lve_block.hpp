#pragma once

#include "block_textures.hpp"
#include "lve_model.hpp"

// std
#include <array>
#include <cstdint>

namespace lve {

// Block types. The order must match the table in blockProperties().
enum BlockState : uint8_t { AIR, WATER, STONE, DIRT, GRASS, SAND, ICE, GLASS, LEAVES, BLOCK_STATE_COUNT };

// How a block's faces are rendered. Each layer gets its own mesh per chunk and its own
// pipeline, drawn in this order:
//   Solid       - opaque, no blending
//   Cutout      - fully opaque or fully clear per pixel (alpha-test, no blending/sorting,
//                 writes depth), e.g. leaves, glass
//   Translucent - alpha-blended, drawn last, back to front, without depth writes, e.g. water
enum class RenderLayer : uint8_t { None, Solid, Cutout, Translucent };
constexpr size_t RENDER_LAYER_COUNT = 4;

// A tile in textures/blocks.png (see block_textures.hpp). Animated textures are `frames`
// consecutive tiles, each shown for `frameMs` milliseconds.
struct BlockTexture {
  uint32_t tile;
  uint32_t frames = 1;
  uint32_t frameMs = 0;
};

struct BlockProperties {
  RenderLayer layer;
  BlockTexture top;
  BlockTexture side;
  BlockTexture bottom;
  glm::vec4 tint{1.f}; // multiplied with the texture; alpha controls translucency
  // How far the top face sinks when the block above is different (liquids sit below the
  // block grid, Minecraft-style). 0 for full blocks.
  float surfaceDrop = 0.f;
  // > 0 makes the block a fluid: opacity then grows with the depth of fluid you look
  // through (Beer-Lambert, per block) instead of using tint.a, and the surface reflects
  // the sky at grazing angles. tint.rgb is the fluid's colour.
  float absorption = 0.f;
};

inline const BlockProperties &blockProperties(BlockState state) {
  static const std::array<BlockProperties, BLOCK_STATE_COUNT> table{{
      /* AIR   */ {RenderLayer::None, {0}, {0}, {0}},
      /* WATER */ {RenderLayer::Translucent, {tex::WATER}, {tex::WATER}, {tex::WATER}, {0.12f, 0.32f, 0.55f, 1.f}, 0.125f, 0.3f},
      /* STONE */ {RenderLayer::Solid, {tex::STONE}, {tex::STONE}, {tex::STONE}},
      /* DIRT  */ {RenderLayer::Solid, {tex::DIRT}, {tex::DIRT}, {tex::DIRT}},
      /* GRASS */ {RenderLayer::Solid, {tex::GRASS_TOP}, {tex::GRASS_SIDE}, {tex::DIRT}},
      /* SAND  */ {RenderLayer::Solid, {tex::SAND}, {tex::SAND}, {tex::SAND}},
      /* ICE   */ {RenderLayer::Translucent, {tex::ICE}, {tex::ICE}, {tex::ICE}, {0.9f, 0.95f, 1.f, 0.5f}},
      /* GLASS */ {RenderLayer::Cutout, {tex::GLASS}, {tex::GLASS}, {tex::GLASS}},
      /* LEAVES*/ {RenderLayer::Cutout, {tex::LEAVES}, {tex::LEAVES}, {tex::LEAVES}},
  }};
  return table[state];
}

// Should `self` emit the face it shares with `neighbor`?
inline bool shouldEmitFace(BlockState self, BlockState neighbor) {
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

// Cube faces. Local cube spans [-0.5, 0.5]; the engine is -Y up, so Top is the y = -0.5 face.
enum class Face : uint8_t { Top, Bottom, Left, Right, Nose, Tail };

class Block {
public:
  // The 6 vertices (2 triangles) of a unit-cube face, with normals and UVs. Side faces have
  // v = 0 at the top edge, so textures are upright; top/bottom map u,v to x,z.
  static std::array<LveModel::Vertex, 6> faceVertices(Face face) {
    // Corners as (a, b) in the face plane; each corner becomes one vertex.
    static constexpr float C[6][2] = {{-.5f, -.5f}, {.5f, .5f}, {-.5f, .5f}, {-.5f, -.5f}, {.5f, -.5f}, {.5f, .5f}};

    std::array<LveModel::Vertex, 6> vertices{};
    for (int i = 0; i < 6; i++) {
      const float a = C[i][0];
      const float b = C[i][1];
      auto &v = vertices[i];
      v.color = glm::vec4{1.f};
      switch (face) {
      case Face::Top:
        v.position = {a, -.5f, b};
        v.normal = {0.f, -1.f, 0.f};
        v.uv = {a + .5f, b + .5f};
        break;
      case Face::Bottom:
        v.position = {a, .5f, b};
        v.normal = {0.f, 1.f, 0.f};
        v.uv = {a + .5f, b + .5f};
        break;
      case Face::Left:
        v.position = {-.5f, b, a};
        v.normal = {-1.f, 0.f, 0.f};
        v.uv = {a + .5f, b + .5f};
        break;
      case Face::Right:
        v.position = {.5f, b, a};
        v.normal = {1.f, 0.f, 0.f};
        v.uv = {.5f - a, b + .5f};
        break;
      case Face::Nose:
        v.position = {a, b, .5f};
        v.normal = {0.f, 0.f, 1.f};
        v.uv = {a + .5f, b + .5f};
        break;
      case Face::Tail:
        v.position = {a, b, -.5f};
        v.normal = {0.f, 0.f, -1.f};
        v.uv = {.5f - a, b + .5f};
        break;
      }
    }
    return vertices;
  }
};
} // namespace lve

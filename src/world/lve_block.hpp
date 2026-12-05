#pragma once

#include "block_types.hpp"
#include "engine/lve_model.hpp"

// std
#include <array>
#include <cstdint>

namespace lve {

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

  // Two crossed vertical quads through the block centre (plants): 12 vertices. Normals
  // point up so plants are lit like the ground they stand on; drawn double-sided.
  static std::array<LveModel::Vertex, 12> crossVertices() {
    static constexpr float D[2][4] = {{-.5f, -.5f, .5f, .5f}, {-.5f, .5f, .5f, -.5f}}; // x0,z0,x1,z1
    static constexpr int C[6][2] = {{0, 0}, {1, 1}, {0, 1}, {0, 0}, {1, 0}, {1, 1}}; // (end, top/bottom)
    std::array<LveModel::Vertex, 12> vertices{};
    for (int quad = 0; quad < 2; quad++) {
      for (int i = 0; i < 6; i++) {
        const int end = C[i][0];
        const int bottom = C[i][1]; // 0 = top (y = -0.5), 1 = bottom
        auto &v = vertices[quad * 6 + i];
        v.position = {end ? D[quad][2] : D[quad][0], bottom ? .5f : -.5f, end ? D[quad][3] : D[quad][1]};
        v.normal = {0.f, -1.f, 0.f};
        v.uv = {static_cast<float>(end), static_cast<float>(bottom)};
        v.color = glm::vec4{1.f};
      }
    }
    return vertices;
  }
};
} // namespace lve

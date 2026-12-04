#pragma once

#include "block_types.hpp"
#include "lve_model.hpp"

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
};
} // namespace lve

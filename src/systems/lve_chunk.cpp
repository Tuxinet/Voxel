#include "lve_chunk.hpp"
#include "lve_model.hpp"
#include "systems/lve_block.hpp"

// std
#include <array>
#include <chrono>
#include <cmath>
#include <iostream>
#include <thread>
#include <vector>

namespace lve {

namespace {
// Deterministic per-block value in [0, 1] used for color variation. Unlike std::rand()
// it is safe to call from meshing threads and gives the same result on every remesh.
float blockNoise(int32_t x, int32_t y, int32_t z) {
  uint32_t h = static_cast<uint32_t>(x) * 73856093u ^ static_cast<uint32_t>(y) * 19349663u ^
               static_cast<uint32_t>(z) * 83492791u;
  h ^= h >> 13;
  h *= 0x5bd1e995u;
  h ^= h >> 15;
  return static_cast<float>(h & 0xFFFFu) / 65535.f;
}
} // namespace

void LveChunk::addBlock(LveGameObject &block) {
  blocks.emplace(block.getId(), std::move(block));
  dirtyMesh = true;
}

BlockInfo LveChunk::getBlock(int32_t x, int32_t y, int32_t z) {

  int chunk_x = static_cast<int>(std::floor(static_cast<double>(x) / CHUNK_SIZE_X));
  int chunk_z = static_cast<int>(std::floor(static_cast<double>(z) / CHUNK_SIZE_Z));
  y = CHUNK_SIZE_Y - y;

//  if (chunk_x != m_pos_x || chunk_z != m_pos_z || y < 0 || y >= CHUNK_SIZE_Y)
//    return BlockInfo{BlockState::AIR, true};

  auto idx = std::make_pair(x, z);
  auto value = 0;
  if (noiseValues.count(idx) > 0) {
    value = noiseValues[idx];
  }

  else {
    auto val1 = noise2D.GetNoise(static_cast<float>(x) * 2.f, static_cast<float>(z) * 2.f);
    auto val2 = noise2D.GetNoise(static_cast<float>(x) * 0.2f, static_cast<float>(z) * 0.2f);
    auto val3 = noise2D.GetNoise(static_cast<float>(x) * 10.0f, static_cast<float>(z) * 10.0f);

    value = 100 + (val2 * 50);

    auto local_x = x % CHUNK_SIZE_X;
    auto local_z = z % CHUNK_SIZE_Z;
    auto local_y = y;

    noiseValues[idx] = value;
  }

  // y is now height above the bottom of the world.
  constexpr int SEA_LEVEL = 100; // water fills air below this height
  if (y > value)
    return BlockInfo{y < SEA_LEVEL ? BlockState::WATER : BlockState::AIR};

  const int depth = value - y; // 0 = surface block
  if (value <= SEA_LEVEL + 1) {
    if (depth < 3)
      return BlockInfo{BlockState::SAND}; // beaches and seabed
  } else if (depth == 0) {
    return BlockInfo{BlockState::GRASS};
  }
  if (depth < 4)
    return BlockInfo{BlockState::DIRT};
  return BlockInfo{BlockState::STONE};
}

namespace {
struct FaceInfo {
  Face face;
  int dx, dy, dz; // neighbor direction
};
constexpr std::array<FaceInfo, 6> FACES{{
    {Face::Top, 0, -1, 0}, // -Y is up
    {Face::Bottom, 0, 1, 0},
    {Face::Left, -1, 0, 0},
    {Face::Right, 1, 0, 0},
    {Face::Nose, 0, 0, 1},
    {Face::Tail, 0, 0, -1},
}};

const BlockTexture &textureForFace(const BlockProperties &props, Face face) {
  if (face == Face::Top)
    return props.top;
  if (face == Face::Bottom)
    return props.bottom;
  return props.side;
}

void appendFace(std::vector<LveModel::Vertex> &out, const std::array<LveModel::Vertex, 6> &face, glm::vec3 offset,
                const BlockTexture &texture, glm::vec4 tint, float drop = 0.f) {
  const glm::vec3 tex{static_cast<float>(texture.tile), static_cast<float>(texture.frames),
                      static_cast<float>(texture.frameMs)};
  for (auto vert : face) {
    vert.position += offset;
    vert.position.y += drop; // +y is down
    vert.color = tint;
    vert.tex = tex;
    out.push_back(vert);
  }
}
} // namespace

void LveChunk::generateMeshes() {
  hasStartedThread = true;

  static const auto faceVertices = [] {
    std::array<std::array<LveModel::Vertex, 6>, 6> result{};
    for (size_t i = 0; i < FACES.size(); i++)
      result[i] = Block::faceVertices(FACES[i].face);
    return result;
  }();

  std::array<std::vector<LveModel::Vertex>, RENDER_LAYER_COUNT> layerVertices{};

  const int global_x = m_pos_x * CHUNK_SIZE_X;
  const int global_z = m_pos_z * CHUNK_SIZE_Z;

  for (auto x = global_x; x < global_x + CHUNK_SIZE_X; x++) {
    for (auto z = global_z; z < global_z + CHUNK_SIZE_Z; z++) {
      for (auto y = 0; y < CHUNK_SIZE_Y; y++) {
        const BlockState state = getBlock(x, y, z).state;
        const BlockProperties &props = blockProperties(state);
        if (props.layer == RenderLayer::None)
          continue;

        // Slight per-block brightness variation; alpha comes from the block's tint.
        const float jitter = 0.92f + 0.08f * blockNoise(x, y, z);
        const glm::vec4 tint{glm::vec3(props.tint) * jitter, props.tint.a};
        const glm::vec3 offset{x - global_x, y, z - global_z};
        auto &vertices = layerVertices[static_cast<size_t>(props.layer)];

        for (size_t i = 0; i < FACES.size(); i++) {
          const FaceInfo &f = FACES[i];
          const BlockState neighbor = getBlock(x + f.dx, y + f.dy, z + f.dz).state;
          if (!shouldEmitFace(state, neighbor))
            continue;
          // Only the exposed top face sinks; side faces against air at the surface would need
          // shortening too, but a flat sea never has those.
          const float drop = (f.face == Face::Top && neighbor != state) ? props.surfaceDrop : 0.f;
          appendFace(vertices, faceVertices[i], offset, textureForFace(props, f.face), tint, drop);
        }
      }
    }
  }

  // Publish the models before clearing the flags, so the main thread never sees a
  // finished job without its meshes. Empty layers get no model.
  LayerModels models{};
  for (size_t layer = 0; layer < RENDER_LAYER_COUNT; layer++) {
    if (!layerVertices[layer].empty())
      models[layer] = LveModel::createModelFromBuffers(lveDevice, layerVertices[layer], {});
  }
  setModels(std::move(models));
  dirtyMesh = false;
  hasStartedThread = false;
}
} // namespace lve

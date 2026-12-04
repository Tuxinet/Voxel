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

int LveChunk::heightAt(int32_t x, int32_t z) const {
  const float noise = noise2D.GetNoise(static_cast<float>(x) * 0.2f, static_cast<float>(z) * 0.2f);
  return static_cast<int>(100 + noise * 50);
}

BlockState LveChunk::blockFromHeight(int y, int height) {
  constexpr int SEA_LEVEL = 100; // water fills air below this height
  if (y > height)
    return y < SEA_LEVEL ? BlockState::WATER : BlockState::AIR;

  const int depth = height - y; // 0 = surface block
  if (height <= SEA_LEVEL + 1) {
    if (depth < 3)
      return BlockState::SAND; // beaches and seabed
  } else if (depth == 0) {
    return BlockState::GRASS;
  }
  if (depth < 4)
    return BlockState::DIRT;
  return BlockState::STONE;
}

BlockInfo LveChunk::getBlock(int32_t x, int32_t y, int32_t z) {
  // Neighbor lookups outside this chunk just evaluate the global terrain function, so
  // chunk borders mesh correctly without neighbor chunks.
  auto idx = std::make_pair(x, z);
  auto cached = noiseValues.find(idx);
  int height;
  if (cached != noiseValues.end()) {
    height = static_cast<int>(cached->second);
  } else {
    height = heightAt(x, z);
    noiseValues.emplace(idx, static_cast<float>(height));
  }
  return BlockInfo{blockFromHeight(CHUNK_SIZE_Y - y, height)};
}

BlockState LveChunk::sampleBlock(int32_t x, int32_t y, int32_t z) const {
  return blockFromHeight(CHUNK_SIZE_Y - y, heightAt(x, z));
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

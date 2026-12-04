#include "lve_chunk.hpp"
#include "lve_model.hpp"
#include "systems/lve_block.hpp"

// std
#include <algorithm>
#include <array>
#include <atomic>
#include <cstdlib>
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

namespace {
// Dev aid: VOXEL_TEST_STRUCTURES=1 floats test structures near spawn (local y 126..141):
// - x 8..23, z 40..55: 3D checkerboard of separate ice and water cubes (translucent sorting)
// - x 26..33, z 40: a glass wall; x 28..31, z 44..47: a block of leaves (cutout)
bool testStructureBlock(int32_t x, int32_t y, int32_t z, BlockState &out) {
  static const bool enabled = std::getenv("VOXEL_TEST_STRUCTURES") != nullptr;
  if (!enabled || y < 126 || y >= 142)
    return false;
  if (x >= 8 && x < 24 && z >= 40 && z < 56) {
    if (x % 2 != 0 || y % 2 != 0 || z % 2 != 0)
      out = BlockState::AIR; // gaps between cubes
    else
      out = ((x + y + z) / 2) % 2 == 0 ? BlockState::ICE : BlockState::WATER;
    return true;
  }
  if (x >= 26 && x < 34 && z == 40 && y >= 130) {
    out = BlockState::GLASS;
    return true;
  }
  if (x >= 28 && x < 32 && z >= 44 && z < 48 && y >= 134) {
    out = BlockState::LEAVES;
    return true;
  }
  return false;
}
} // namespace

BlockInfo LveChunk::getBlock(int32_t x, int32_t y, int32_t z) {
  if (!m_editSnapshot.empty()) {
    if (auto it = m_editSnapshot.find({x, y, z}); it != m_editSnapshot.end())
      return BlockInfo{it->second};
  }
  if (BlockState test; testStructureBlock(x, y, z, test))
    return BlockInfo{test};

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
  if (BlockState test; testStructureBlock(x, y, z, test))
    return test;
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
// Translucent faces become indexed quads so their draw order can be re-sorted cheaply.
// Face vertices 0..5 are two triangles over corners A,B,C / A,D,B; keep A,B,C,D.
void appendQuad(std::vector<LveModel::Vertex> &out, std::vector<glm::vec3> &centres,
                const std::array<LveModel::Vertex, 6> &face, glm::vec3 offset, const BlockTexture &texture,
                glm::vec4 tint, float drop) {
  std::vector<LveModel::Vertex> six;
  appendFace(six, face, offset, texture, tint, drop);
  glm::vec3 centre{0.f};
  for (int corner : {0, 1, 2, 4}) {
    out.push_back(six[corner]);
    centre += six[corner].position;
  }
  centres.push_back(centre / 4.f);
}

void appendQuadIndices(std::vector<uint32_t> &indices, uint32_t quad) {
  const uint32_t base = quad * 4;
  for (uint32_t i : {0u, 1u, 2u, 0u, 3u, 1u})
    indices.push_back(base + i);
}

// Indices drawing the quads far to near as seen from `camera` (chunk-local).
std::vector<uint32_t> sortedQuadIndices(const std::vector<glm::vec3> &centres, glm::vec3 camera) {
  std::vector<float> distance(centres.size());
  std::vector<uint32_t> order(centres.size());
  for (uint32_t quad = 0; quad < centres.size(); quad++) {
    const glm::vec3 d = centres[quad] - camera;
    distance[quad] = glm::dot(d, d);
    order[quad] = quad;
  }
  std::sort(order.begin(), order.end(), [&](uint32_t a, uint32_t b) { return distance[a] > distance[b]; });

  std::vector<uint32_t> indices;
  indices.reserve(order.size() * 6);
  for (uint32_t quad : order)
    appendQuadIndices(indices, quad);
  return indices;
}

std::atomic<uint64_t> nextGeometryGeneration{1};
} // namespace

void LveChunk::generateMeshes(glm::vec3 cameraWorld) {
  if (unloaded)
    return;
  hasStartedThread = true;
  dirtyMesh = false; // a remesh request arriving from now on schedules another run
  m_editSnapshot = edits.snapshotAround(m_pos_x, m_pos_z);

  static const auto faceVertices = [] {
    std::array<std::array<LveModel::Vertex, 6>, 6> result{};
    for (size_t i = 0; i < FACES.size(); i++)
      result[i] = Block::faceVertices(FACES[i].face);
    return result;
  }();

  std::array<std::vector<LveModel::Vertex>, RENDER_LAYER_COUNT> layerVertices{};
  // How many blocks of `fluid` there are from (x, y, z) downward (+y is down).
  auto fluidColumnDepth = [this](int32_t cx, int32_t cy, int32_t cz, BlockState fluid) {
    constexpr int MAX_DEPTH = 64; // beyond this the fluid is opaque anyway
    int depth = 0;
    while (depth < MAX_DEPTH && cy + depth < CHUNK_SIZE_Y && getBlock(cx, cy + depth, cz).state == fluid)
      depth++;
    return static_cast<float>(depth);
  };

  std::vector<LveModel::Vertex> translucentVertices;
  std::vector<glm::vec3> translucentCentres;

  const int global_x = m_pos_x * CHUNK_SIZE_X;
  const int global_z = m_pos_z * CHUNK_SIZE_Z;

  for (auto x = global_x; x < global_x + CHUNK_SIZE_X; x++) {
    for (auto z = global_z; z < global_z + CHUNK_SIZE_Z; z++) {
      for (auto y = 0; y < CHUNK_SIZE_Y; y++) {
        const BlockState state = getBlock(x, y, z).state;
        const BlockProperties &props = blockProperties(state);
        if (props.layer == RenderLayer::None)
          continue;

        // Slight per-block brightness variation; alpha comes from the block's tint, or is the
        // absorption coefficient for fluids (see BlockProperties::absorption).
        const bool fluid = props.absorption > 0.f;
        const float jitter = fluid ? 1.f : 0.92f + 0.08f * blockNoise(x, y, z);
        const glm::vec4 tint{glm::vec3(props.tint) * jitter, fluid ? props.absorption : props.tint.a};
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
          if (props.layer == RenderLayer::Translucent) {
            appendQuad(translucentVertices, translucentCentres, faceVertices[i], offset,
                       textureForFace(props, f.face), tint, drop);
            if (fluid) {
              // Fluid depth behind each corner. Exposed top faces average the 4 columns around
              // the corner (land counts as 0, so shores fade out smoothly); other faces are
              // treated as one block thick.
              for (size_t v = translucentVertices.size() - 4; v < translucentVertices.size(); v++) {
                auto &vert = translucentVertices[v];
                if (f.face != Face::Top) {
                  vert.fluidDepth = 1.f;
                  continue;
                }
                const int sx = vert.position.x > offset.x ? 1 : -1;
                const int sz = vert.position.z > offset.z ? 1 : -1;
                const float total = fluidColumnDepth(x, y, z, state) + fluidColumnDepth(x + sx, y, z, state) +
                                    fluidColumnDepth(x, y, z + sz, state) +
                                    fluidColumnDepth(x + sx, y, z + sz, state);
                vert.fluidDepth = std::max(total / 4.f - drop, 0.f);
              }
            }
          } else {
            appendFace(vertices, faceVertices[i], offset, textureForFace(props, f.face), tint, drop);
          }
        }
      }
    }
  }

  // Empty layers get no model. Old models keep being drawn until the swap in onReady.
  UploadBatch batch;
  LayerModels models{};
  for (size_t layer = 0; layer < RENDER_LAYER_COUNT; layer++) {
    if (!layerVertices[layer].empty())
      models[layer] = LveModel::createModelFromBuffers(lveDevice, layerVertices[layer], {}, &batch);
  }

  // Translucent: sorted for the camera position at enqueue time, so a fresh mesh never shows
  // an unsorted frame. The render system re-sorts as the camera moves.
  TranslucentDraw translucent{};
  if (!translucentVertices.empty()) {
    auto geometry = std::make_shared<TranslucentGeometry>();
    geometry->vertices = LveModel::createModelFromBuffers(lveDevice, translucentVertices, {}, &batch);
    geometry->quadCentres = std::move(translucentCentres);
    geometry->generation = nextGeometryGeneration++;

    const std::vector<uint32_t> indices =
        sortedQuadIndices(geometry->quadCentres, cameraWorld - transform.translation);
    translucent.indices = LveModel::createIndexBuffer(lveDevice, indices, &batch);
    translucent.indexCount = static_cast<uint32_t>(indices.size());
    translucent.geometry = std::move(geometry);
  }

  batch.onReady = [self = shared_from_this(), models = std::move(models),
                   translucent = std::move(translucent)]() mutable {
    self->setModels(std::move(models), std::move(translucent));
    self->hasStartedThread = false;
  };
  uploadQueue.submit(std::move(batch));
}

void LveChunk::sortTranslucent(glm::vec3 cameraWorld) {
  const TranslucentDraw current = getTranslucent();
  if (unloaded || !current.geometry) {
    sortPending = false;
    return;
  }
  {
    const std::vector<uint32_t> indices =
        sortedQuadIndices(current.geometry->quadCentres, cameraWorld - transform.translation);
    UploadBatch batch;
    std::shared_ptr<LveBuffer> buffer = LveModel::createIndexBuffer(lveDevice, indices, &batch);
    batch.onReady = [self = shared_from_this(), geometry = current.geometry, buffer]() {
      {
        std::lock_guard<std::mutex> lock(self->m_modelMutex);
        if (self->m_translucent.geometry == geometry) {
          self->deletionQueue.retire(std::move(self->m_translucent.indices));
          self->m_translucent.indices = buffer;
        } else {
          self->deletionQueue.retire(buffer); // remeshed meanwhile; this order is stale
        }
      }
      self->sortPending = false;
    };
    uploadQueue.submit(std::move(batch));
  }
}
} // namespace lve

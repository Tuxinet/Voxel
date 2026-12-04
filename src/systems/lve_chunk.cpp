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

std::atomic<uint64_t> LveChunk::meshMicros{0};
std::atomic<uint64_t> LveChunk::meshCount{0};

std::shared_ptr<const ChunkData> LveChunk::data() {
  std::lock_guard<std::mutex> lock(m_dataMutex);
  if (!m_data)
    m_data = generator->generate(m_pos_x, m_pos_z);
  return m_data;
}

double LveChunk::averageMeshMs() {
  const uint64_t count = meshCount.load();
  return count ? static_cast<double>(meshMicros.load()) / count / 1000.0 : 0.0;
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

  // Blocks to mesh: the generated chunk, plus player edits on a private copy if there are any.
  std::shared_ptr<const ChunkData> generated = data();
  const auto meshStart = std::chrono::steady_clock::now();
  const BlockEdits editSnapshot = edits.snapshotAround(m_pos_x, m_pos_z);
  std::shared_ptr<const ChunkData> blocks = generated;
  if (!editSnapshot.empty()) {
    auto edited = std::make_shared<ChunkData>(*generated);
    for (const auto &[pos, state] : editSnapshot)
      edited->set(pos.x, pos.y, pos.z, state);
    blocks = std::move(edited);
  }
  auto getBlock = [&blocks](int32_t x, int32_t y, int32_t z) { return blocks->get(x, y, z); };

  // Sky light approximation (no light propagation yet): per column, the highest block that
  // blocks light (opaque or leaves). A face whose open side is below it is dimmed by depth, so
  // caves get dark and overhangs, floating islands and canopies cast shade.
  std::vector<int> skyTop(ChunkData::SIZE_X * ChunkData::SIZE_Z, CHUNK_SIZE_Y);
  for (int px = 0; px < ChunkData::SIZE_X; px++)
    for (int pz = 0; pz < ChunkData::SIZE_Z; pz++) {
      const int x = blocks->originX() + px, z = blocks->originZ() + pz;
      for (int y = 0; y < CHUNK_SIZE_Y; y++) {
        const BlockProperties &p = blockProperties(blocks->get(x, y, z));
        if (p.layer == RenderLayer::Solid || (p.layer == RenderLayer::Cutout && p.shape == BlockShape::Cube)) {
          skyTop[px * ChunkData::SIZE_Z + pz] = y;
          break;
        }
      }
    }
  // Light at an open block position (x, y, z), 0.22..1: dark enough to read as a cave, light
  // enough to see without light sources.
  auto skyLight = [&](int32_t x, int32_t y, int32_t z) {
    const int top = skyTop[(x - blocks->originX()) * ChunkData::SIZE_Z + (z - blocks->originZ())];
    if (y < top)
      return 1.f;
    return std::clamp(1.f - static_cast<float>(y - top + 1) / 18.f, 0.22f, 1.f);
  };

  static const auto faceVertices = [] {
    std::array<std::array<LveModel::Vertex, 6>, 6> result{};
    for (size_t i = 0; i < FACES.size(); i++)
      result[i] = Block::faceVertices(FACES[i].face);
    return result;
  }();

  std::array<std::vector<LveModel::Vertex>, RENDER_LAYER_COUNT> layerVertices{};
  // How many blocks of `fluid` there are from (x, y, z) downward (+y is down).
  auto fluidColumnDepth = [&getBlock](int32_t cx, int32_t cy, int32_t cz, BlockState fluid) {
    constexpr int MAX_DEPTH = 64; // beyond this the fluid is opaque anyway
    int depth = 0;
    while (depth < MAX_DEPTH && cy + depth < CHUNK_SIZE_Y && getBlock(cx, cy + depth, cz) == fluid)
      depth++;
    return static_cast<float>(depth);
  };

  std::vector<LveModel::Vertex> translucentVertices;
  std::vector<glm::vec3> translucentCentres;

  int minY = CHUNK_SIZE_Y, maxY = -1; // rows that produced geometry
  const int global_x = m_pos_x * CHUNK_SIZE_X;
  const int global_z = m_pos_z * CHUNK_SIZE_Z;

  for (auto x = global_x; x < global_x + CHUNK_SIZE_X; x++) {
    for (auto z = global_z; z < global_z + CHUNK_SIZE_Z; z++) {
      for (auto y = 0; y < CHUNK_SIZE_Y; y++) {
        const BlockState state = getBlock(x, y, z);
        const BlockProperties &props = blockProperties(state);
        if (props.layer == RenderLayer::None)
          continue;
        minY = std::min(minY, y);
        maxY = std::max(maxY, y);

        if (props.shape == BlockShape::Cross) {
          // Plants: always drawn (nothing hides them), slight brightness variation.
          static const auto cross = Block::crossVertices();
          const float jitter = 0.9f + 0.1f * blockNoise(x, y, z);
          glm::vec3 color = glm::vec3(props.tint) * jitter;
          if (props.biomeTint)
            color *= blocks->tintAt(x, z);
          const glm::vec4 tint{color * skyLight(x, y, z), 1.f};
          const glm::vec3 tex{static_cast<float>(props.side.tile), 1.f, 0.f};
          const glm::vec3 offset{x - global_x, y, z - global_z};
          auto &out = layerVertices[static_cast<size_t>(props.layer)];
          for (auto vert : cross) {
            vert.position += offset;
            vert.color = tint;
            vert.tex = tex;
            out.push_back(vert);
          }
          continue;
        }

        // Slight per-block brightness variation; alpha comes from the block's tint, or is the
        // absorption coefficient for fluids (see BlockProperties::absorption).
        const bool fluid = props.absorption > 0.f;
        const float jitter = fluid ? 1.f : 0.92f + 0.08f * blockNoise(x, y, z);
        const glm::vec4 tint{glm::vec3(props.tint) * jitter, fluid ? props.absorption : props.tint.a};
        const glm::vec3 offset{x - global_x, y, z - global_z};
        auto &vertices = layerVertices[static_cast<size_t>(props.layer)];

        for (size_t i = 0; i < FACES.size(); i++) {
          const FaceInfo &f = FACES[i];
          const BlockState neighbor = getBlock(x + f.dx, y + f.dy, z + f.dz);
          if (!shouldEmitFace(state, neighbor))
            continue;
          // Only the exposed top face sinks; side faces against air at the surface would need
          // shortening too, but a flat sea never has those.
          const float drop = (f.face == Face::Top && neighbor != state) ? props.surfaceDrop : 0.f;
          glm::vec4 faceTint = tint;
          if (!props.emissive)
            faceTint = glm::vec4(glm::vec3(faceTint) * skyLight(x + f.dx, y + f.dy, z + f.dz), faceTint.a);
          if (props.biomeTint && (!props.biomeTintTopOnly || f.face == Face::Top))
            faceTint = glm::vec4(glm::vec3(tint) * blocks->tintAt(x, z), tint.a);
          if (props.layer == RenderLayer::Translucent) {
            appendQuad(translucentVertices, translucentCentres, faceVertices[i], offset,
                       textureForFace(props, f.face), faceTint, drop);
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
            appendFace(vertices, faceVertices[i], offset, textureForFace(props, f.face), faceTint, drop);
          }
        }
      }
    }
  }

  meshMicros += static_cast<uint64_t>(
      std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - meshStart).count());
  meshCount++;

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

  batch.onReady = [self = shared_from_this(), models = std::move(models), translucent = std::move(translucent),
                   minY, maxY]() mutable {
    self->meshMinY = minY;
    self->meshMaxY = maxY;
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

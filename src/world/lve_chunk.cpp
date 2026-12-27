#include "lve_chunk.hpp"
#include "engine/lve_model.hpp"
#include "lve_block.hpp"
#include "voxel_light.hpp"

// libs
#include <glm/gtc/packing.hpp>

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
  if (face == Face::Nose && props.hasFront)
    return props.front;
  return props.side;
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

std::shared_ptr<const ChunkData> LveChunk::neighbourData(int dx, int dz) {
  if (dx == 0 && dz == 0)
    return data();
  std::shared_ptr<LveChunk> neighbour;
  {
    std::lock_guard<std::mutex> lock(m_neighbourMutex);
    neighbour = m_neighbours[(dx + 1) * 3 + (dz + 1)].lock();
  }
  if (neighbour && !neighbour->unloaded)
    return neighbour->data();
  return generator->generate(m_pos_x + dx, m_pos_z + dz); // not loaded: same result, just slower
}

void LveChunk::generateMeshes(glm::vec3 cameraWorld) {
  if (unloaded)
    return;
  hasStartedThread = true;
  dirtyMesh = false; // a remesh request arriving from now on schedules another run

  std::shared_ptr<const ChunkData> generated = data();
  std::array<std::shared_ptr<const ChunkData>, 9> around;
  for (int dx = -1; dx <= 1; dx++)
    for (int dz = -1; dz <= 1; dz++)
      around[(dx + 1) * 3 + (dz + 1)] = neighbourData(dx, dz);
  if (unloaded)
    return;
  const auto meshStart = std::chrono::steady_clock::now();

  // Blocks within light range (this chunk +- RADIUS), with player edits applied, then light.
  const int global_x = m_pos_x * CHUNK_SIZE_X;
  const int global_z = m_pos_z * CHUNK_SIZE_Z;
  auto volume = std::make_unique<LightVolume>();
  volume->originX = global_x - LightVolume::RADIUS;
  volume->originZ = global_z - LightVolume::RADIUS;
  for (int lx = 0; lx < LightVolume::SIZE; lx++) {
    const int x = volume->originX + lx;
    const int dx = x < global_x ? -1 : (x >= global_x + CHUNK_SIZE_X ? 1 : 0);
    for (int lz = 0; lz < LightVolume::SIZE; lz++) {
      const int z = volume->originZ + lz;
      const int dz = z < global_z ? -1 : (z >= global_z + CHUNK_SIZE_Z ? 1 : 0);
      const ChunkData &source = *around[(dx + 1) * 3 + (dz + 1)];
      BlockState *column = &volume->blocks[LightVolume::index(lx, 0, lz)];
      for (int y = 0; y < CHUNK_SIZE_Y; y++)
        column[y] = source.get(x, y, z);
    }
  }
  for (const auto &[pos, state] : edits.snapshotAround(m_pos_x, m_pos_z))
    volume->set(pos.x, pos.y, pos.z, state);
  volume->compute();
  const LightVolume &light = *volume;
  auto getBlock = [&light](int32_t x, int32_t y, int32_t z) { return light.get(x, y, z); };

  // Indoor furniture only for chunks near the camera (see INTERIOR_DETAIL_RADIUS).
  constexpr uint8_t INDOOR_SKY_LIGHT = 12;
  const glm::vec2 chunkCentre{static_cast<float>(global_x + CHUNK_SIZE_X / 2), static_cast<float>(global_z + CHUNK_SIZE_Z / 2)};
  const bool withInteriors = glm::length(chunkCentre - glm::vec2{cameraWorld.x, cameraWorld.z}) <= INTERIOR_DETAIL_RADIUS;
  bool indoorBoxes = false;

  // Blocks that darken corners next to them (voxel ambient occlusion).
  auto occludes = [&](int32_t x, int32_t y, int32_t z) {
    const BlockProperties &p = blockProperties(getBlock(x, y, z));
    return p.shape == BlockShape::Cube && p.lightOpacity > 0 &&
           (p.layer == RenderLayer::Solid || p.layer == RenderLayer::Cutout);
  };

  static const auto faceVertices = [] {
    std::array<std::array<LveModel::Vertex, 6>, 6> result{};
    for (size_t i = 0; i < FACES.size(); i++)
      result[i] = Block::faceVertices(FACES[i].face);
    return result;
  }();

  std::array<std::vector<ChunkVertex>, RENDER_LAYER_COUNT> layerVertices{};
  std::vector<ChunkVertex> plantVertices; // end of the cutout layer (ChunkMesh::plantStart)
  // How many blocks of `fluid` there are from (x, y, z) downward (+y is down).
  auto fluidColumnDepth = [&getBlock](int32_t cx, int32_t cy, int32_t cz, BlockState fluid) {
    constexpr int MAX_DEPTH = 63; // beyond this the fluid is opaque anyway (and it fits the vertex)
    int depth = 0;
    while (depth < MAX_DEPTH && cy + depth < CHUNK_SIZE_Y && sameFluid(getBlock(cx, cy + depth, cz), fluid))
      depth++;
    return static_cast<float>(depth);
  };

  // Smooth light + AO at one corner of a face: the open cell in front of the face and the three
  // cells around the corner on that side (the corner one only counts if it isn't sealed off).
  struct Corner {
    glm::vec4 light; // sky, r, g, b in 0..1
    int ao;          // 0..3
  };
  auto cornerLight = [&](glm::ivec3 open, glm::ivec3 side1, glm::ivec3 side2) {
    const bool s1 = occludes(open.x + side1.x, open.y + side1.y, open.z + side1.z);
    const bool s2 = occludes(open.x + side2.x, open.y + side2.y, open.z + side2.z);
    const glm::ivec3 diagonal = open + side1 + side2;
    const bool c = (s1 && s2) || occludes(diagonal.x, diagonal.y, diagonal.z);
    Corner result{};
    result.ao = (s1 && s2) ? 0 : 3 - (static_cast<int>(s1) + static_cast<int>(s2) + static_cast<int>(c));
    glm::vec4 sum{0.f};
    int count = 0;
    auto add = [&](glm::ivec3 p, bool blocked) {
      if (blocked)
        return;
      const LightVolume::Level l = light.lightAt(p.x, p.y, p.z);
      sum += glm::vec4{l.sky, l.r, l.g, l.b};
      count++;
    };
    add(open, false);
    add(open + side1, s1);
    add(open + side2, s2);
    add(diagonal, c);
    result.light = sum / (15.f * static_cast<float>(count));
    return result;
  };

  auto makeVertex = [](glm::vec3 position, uint32_t normal, glm::vec2 uv, uint32_t tile, BlockState id,
                       glm::vec4 tint, glm::vec4 lightLevel, int ao, float fluidDepth) {
    ChunkVertex v{};
    v.position[0] = glm::packHalf1x16(position.x);
    v.position[1] = glm::packHalf1x16(position.y);
    v.position[2] = glm::packHalf1x16(position.z);
    v.position[3] = glm::packHalf1x16(static_cast<float>(tile));
    v.setNormalUvBlock(normal, uv, static_cast<uint32_t>(id));
    v.fluidDepth = static_cast<uint8_t>(std::clamp(fluidDepth * 4.f + 0.5f, 0.f, 255.f));
    v.ao = static_cast<uint8_t>(ao);
    for (int i = 0; i < 4; i++) {
      v.light[i] = static_cast<uint8_t>(std::clamp(lightLevel[i] * 255.f + 0.5f, 0.f, 255.f));
      v.tint[i] = static_cast<uint8_t>(std::clamp(tint[i] * 0.5f * 255.f + 0.5f, 0.f, 255.f));
    }
    return v;
  };

  // Solid faces are bucketed into 8 vertical 32-block sections so the renderer can frustum-cull
  // and skip buried underground cave sections without extra vertex buffers.
  // [1]: faces in the dark (no sky light, not under water), see ChunkMesh::Section::directionStart.
  std::array<std::array<std::vector<ChunkVertex>, 2>, ChunkMesh::SECTION_COUNT> solidSections;
  std::array<ChunkMesh::Section, ChunkMesh::SECTION_COUNT> sectionMeta{};
  // Translucent non-fluid quads (glass, ice) are stored before fluid quads (water) so RT BLAS
  // builds only index [0..blasQuadCount) and completely skip ocean/river water triangles.
  std::vector<ChunkVertex> glassVertices, fluidVertices;
  std::vector<glm::vec3> glassCentres, fluidCentres;

  int minY = CHUNK_SIZE_Y, maxY = -1; // rows that produced geometry
  auto emitters = std::make_shared<Emitters>();

  for (auto x = global_x; x < global_x + CHUNK_SIZE_X; x++) {
    for (auto z = global_z; z < global_z + CHUNK_SIZE_Z; z++) {
      for (auto y = 0; y < CHUNK_SIZE_Y; y++) {
        const BlockState state = getBlock(x, y, z);
        const BlockProperties &props = blockProperties(state);
        if (props.layer == RenderLayer::None)
          continue;
        if (props.lightEmission != glm::u8vec3{0}) {
          // Only emitters that can shine out (a see-through neighbour of another kind): a buried
          // lava lake is just its surface.
          bool exposed = false;
          uint8_t sky = light.lightAt(x, y, z).sky;
          for (const FaceInfo &f : FACES) {
            const BlockState n = getBlock(x + f.dx, y + f.dy, z + f.dz);
            if (blockProperties(n).lightOpacity < 15) {
              exposed |= n != state;
              sky = std::max(sky, light.lightAt(x + f.dx, y + f.dy, z + f.dz).sky);
            }
          }
          if (exposed)
            emitters->push_back(glm::i16vec4{x - global_x, y, z - global_z,
                                             static_cast<int16_t>(static_cast<int16_t>(state) |
                                                                  (sky > 0 ? EMITTER_SEES_SKY : 0))});
        }
        minY = std::min(minY, y);
        maxY = std::max(maxY, y);
        const glm::vec3 offset{x - global_x, y, z - global_z};

        if (props.shape == BlockShape::Cross) {
          // Plants: always drawn (nothing hides them), lit like an upward face at their cell.
          static const auto cross = Block::crossVertices();
          const float jitter = 0.9f + 0.1f * blockNoise(x, y, z);
          glm::vec3 color = glm::vec3(props.tint) * jitter;
          if (props.biomeTint)
            color *= generated->tintAt(x, z);
          const LightVolume::Level l = light.lightAt(x, y, z);
          const glm::vec4 level = glm::vec4{l.sky, l.r, l.g, l.b} / 15.f;
          auto &out = props.layer == RenderLayer::Cutout ? plantVertices : layerVertices[static_cast<size_t>(props.layer)];
          for (const auto &vert : cross)
            out.push_back(makeVertex(vert.position + offset, 0, vert.uv, props.side.tile, state,
                                     glm::vec4{color, 1.f}, level, 3, 0.f));
          continue;
        }

        if (props.shape == BlockShape::Torch) {
          // 3-part torch: non-emissive wooden stick + glowing orange ember + blazing flame tip.
          // Standing on the floor (TORCH) or tilted 22 deg off the attached wall (TORCH_WALL_*).
          const LightVolume::Level l = light.lightAt(x, y, z);
          const glm::vec4 level = glm::vec4{l.sky, l.r, l.g, l.b} / 15.f;
          auto &out = layerVertices[static_cast<size_t>(props.layer)];

          // Local transform: base of stick is at local (0, 0, 0), stick grows upward (-Y).
          glm::vec3 basePos{0.f, 0.5f, 0.f};
          glm::vec3 tiltAxis{0.f, 0.f, 1.f};
          float tiltAngle = 0.f;
          constexpr float WALL_TILT = 0.38f; // ~22 deg away from wall
          if (state == BlockState::TORCH_WALL_PX) {
            basePos = {0.48f, 0.28f, 0.f};
            tiltAxis = {0.f, 0.f, 1.f};
            tiltAngle = -WALL_TILT; // base on +X wall, top leans toward -X
          } else if (state == BlockState::TORCH_WALL_NX) {
            basePos = {-0.48f, 0.28f, 0.f};
            tiltAxis = {0.f, 0.f, 1.f};
            tiltAngle = WALL_TILT; // base on -X wall, top leans toward +X
          } else if (state == BlockState::TORCH_WALL_PZ) {
            basePos = {0.f, 0.28f, 0.48f};
            tiltAxis = {1.f, 0.f, 0.f};
            tiltAngle = WALL_TILT; // base on +Z wall, top leans toward -Z
          } else if (state == BlockState::TORCH_WALL_NZ) {
            basePos = {0.f, 0.28f, -0.48f};
            tiltAxis = {1.f, 0.f, 0.f};
            tiltAngle = -WALL_TILT; // base on -Z wall, top leans toward +Z
          }

          auto rotateTilt = [&](glm::vec3 p) -> glm::vec3 {
            if (tiltAngle == 0.f)
              return p;
            const float c = std::cos(tiltAngle), s = std::sin(tiltAngle);
            if (tiltAxis.z != 0.f)
              return {p.x * c - p.y * s, p.x * s + p.y * c, p.z};
            return {p.x, p.y * c - p.z * s, p.y * s + p.z * c};
          };

          auto emitTorchBox = [&](float halfW, float hBottom, float hTop, uint32_t sideTile, uint32_t topTile,
                                  BlockState matId, glm::vec4 tint) {
            const float h = hTop - hBottom;
            for (size_t i = 0; i < FACES.size(); i++) {
              const uint32_t tile = (FACES[i].face == Face::Top || FACES[i].face == Face::Bottom) ? topTile : sideTile;
              for (const auto &vert : faceVertices[i]) {
                glm::vec3 p = vert.position;
                p.x *= halfW * 2.f;
                p.z *= halfW * 2.f;
                // vert.position.y is -0.5 (top) .. +0.5 (bottom); -Y is up so height h maps to -h.
                p.y = -hBottom - (0.5f - p.y) * h;
                p = rotateTilt(p) + basePos + offset;
                out.push_back(makeVertex(p, static_cast<uint32_t>(i), vert.uv, tile, matId, tint, level, 3, 0.f));
              }
            }
          };

          // 1. Wooden handle (non-emissive PLANKS material so the shaft shades like wood).
          emitTorchBox(1.f / 16.f, 0.f, 8.f / 16.f, tex::LOG_SIDE, tex::LOG_TOP, BlockState::PLANKS,
                       {1.f, 0.95f, 0.88f, 1.f});
          // 2. Charred/glowing orange ember head (emissive TORCH material).
          emitTorchBox(1.15f / 16.f, 7.8f / 16.f, 10.0f / 16.f, tex::LAVA, tex::LAVA, state,
                       {1.6f, 0.85f, 0.25f, 1.f});
          // 3. Blazing golden-white inner flame tip (HDR bright, triggers bloom cleanly).
          emitTorchBox(0.75f / 16.f, 9.8f / 16.f, 11.8f / 16.f, tex::SNOW, tex::SNOW, state,
                       {1.95f, 1.70f, 0.75f, 1.f});
          continue;
        }

        if (props.shape == BlockShape::Door) {
          // 3/16-thick openable vertical door leaf flush against one edge of the cell.
          glm::vec3 lo{}, hi{};
          blockSelectionBounds(state, lo, hi);
          const int edge = doorPanelEdge(state);
          const bool broadOnZ = (edge == 0 || edge == 1);
          const LightVolume::Level l = light.lightAt(x, y, z);
          const glm::vec4 level = glm::vec4{l.sky, l.r, l.g, l.b} / 15.f;
          const float jitter = 0.94f + 0.06f * blockNoise(x, y, z);
          const glm::vec4 tint{glm::vec3(props.tint) * jitter, 1.f};
          auto &out = layerVertices[static_cast<size_t>(props.layer)];
          for (size_t i = 0; i < FACES.size(); i++) {
            const FaceInfo &f = FACES[i];
            const bool isBroad = broadOnZ ? (f.dz != 0) : (f.dx != 0);
            const uint32_t tile = isBroad ? props.side.tile : tex::PLANKS;
            const bool flipWinding = (f.face == Face::Bottom || f.face == Face::Right || f.face == Face::Tail);
            const int order[6] = {0, 1, 2, 0, 4, 1};
            const int orderFlip[6] = {0, 2, 1, 0, 1, 4};
            const int *idx = flipWinding ? orderFlip : order;
            for (int k = 0; k < 6; k++) {
              const auto &vert = faceVertices[i][idx[k]];
              const glm::vec3 p = glm::mix(lo, hi, vert.position + glm::vec3{0.5f}) + offset;
              out.push_back(makeVertex(p, static_cast<uint32_t>(i), vert.uv, tile, state, tint, level, 3, 0.f));
            }
          }
          continue;
        }

        if (props.shape == BlockShape::Boxes) {
          // Furniture & fixtures: the faces of each box, lit by the block's own cell. Each box has
          // its own tile, tint and material (lamp arms use steel's so only the lamp head glows).
          LightVolume::Level l = light.lightAt(x, y, z);
          if (props.lightOpacity >= 15) {
            // Light-blocking stairs/slabs are dark inside: use the brightest open neighbour.
            for (const FaceInfo &f : FACES) {
              const LightVolume::Level n = light.lightAt(x + f.dx, y + f.dy, z + f.dz);
              l.sky = std::max(l.sky, n.sky);
              l.r = std::max(l.r, n.r);
              l.g = std::max(l.g, n.g);
              l.b = std::max(l.b, n.b);
            }
          }
          // Interior level of detail: indoor furniture (little sky light) of chunks far from the
          // camera isn't meshed. A city has thousands of desks, beds and chairs per chunk (~3 MB
          // of vertices downtown) that nobody can see from outside.
          if (l.sky < INDOOR_SKY_LIGHT) {
            indoorBoxes = true;
            if (!withInteriors)
              continue;
          }
          const glm::vec4 level = glm::vec4{l.sky, l.r, l.g, l.b} / 15.f;
          const float jitter = 0.96f + 0.04f * blockNoise(x, y, z);
          // Solid geometry lives in the per-section buckets (section culling), like cube faces.
          std::vector<ChunkVertex> *outPtr = &layerVertices[static_cast<size_t>(props.layer)];
          if (props.layer == RenderLayer::Solid) {
            const int sec = std::clamp(y / ChunkMesh::SECTION_HEIGHT, 0, ChunkMesh::SECTION_COUNT - 1);
            auto &meta = sectionMeta[sec];
            meta.minY = std::min(meta.minY, y);
            meta.maxY = std::max(meta.maxY, y);
            meta.hasSkyLight |= l.sky > 0;
            outPtr = &solidSections[sec][l.sky > 0 ? 0 : 1];
          }
          auto &out = *outPtr;
          const int order[6] = {0, 1, 2, 0, 4, 1};
          const int orderFlip[6] = {0, 2, 1, 0, 1, 4};
          // Faces on the cell boundary against an opaque full block (backs against walls,
          // bottoms on floors) are hidden.
          bool covered[6];
          for (size_t i = 0; i < FACES.size(); i++) {
            const BlockProperties &n = blockProperties(getBlock(x + FACES[i].dx, y + FACES[i].dy, z + FACES[i].dz));
            covered[i] = n.shape == BlockShape::Cube && n.layer == RenderLayer::Solid && n.lightOpacity >= 15;
          }
          for (const ShapeBox &box : blockBoxes(state)) {
            const glm::vec4 tint{glm::vec3(props.tint) * box.tint * jitter, 1.f};
            for (size_t i = 0; i < FACES.size(); i++) {
              const FaceInfo &f = FACES[i];
              if (covered[i]) {
                const float edge = f.dx > 0 ? box.hi.x : f.dx < 0 ? -box.lo.x : f.dy > 0 ? box.hi.y : f.dy < 0 ? -box.lo.y
                                   : f.dz > 0 ? box.hi.z : -box.lo.z;
                if (edge >= 0.5f - 1e-4f)
                  continue;
              }
              const bool flipWinding = (f.face == Face::Bottom || f.face == Face::Right || f.face == Face::Tail);
              const int *idx = flipWinding ? orderFlip : order;
              for (int k = 0; k < 6; k++) {
                const auto &vert = faceVertices[i][idx[k]];
                const glm::vec3 p = glm::mix(box.lo, box.hi, vert.position + glm::vec3{0.5f}) + offset;
                out.push_back(makeVertex(p, static_cast<uint32_t>(i), vert.uv, box.tile, box.material, tint, level, 3, 0.f));
              }
            }
          }
          continue;
        }

        // Slight per-block brightness variation (not for fluids: it would show as stripes).
        const bool fluid = props.absorption > 0.f;
        const bool liquidSurface = props.surfaceDrop > 0.f && !sameFluid(state, getBlock(x, y - 1, z));
        const float jitter = (fluid || isLava(state)) ? 1.f : 0.92f + 0.08f * blockNoise(x, y, z);
        const glm::vec4 tint{glm::vec3(props.tint) * jitter, props.tint.a};

        for (size_t i = 0; i < FACES.size(); i++) {
          const FaceInfo &f = FACES[i];
          const BlockState neighbor = getBlock(x + f.dx, y + f.dy, z + f.dz);
          if (!shouldEmitFace(state, neighbor))
            continue;
          // Sink exposed fluid top faces and the top edge of exposed side faces so stepped
          // flowing water and lava streams stay watertight.
          const float topDrop = (liquidSurface && f.face == Face::Top) ? props.surfaceDrop : 0.f;
          const bool dropSideTopEdge = liquidSurface && f.face != Face::Top && f.face != Face::Bottom;
          glm::vec4 faceTint = tint;
          if (props.biomeTint && (!props.biomeTintTopOnly || f.face == Face::Top))
            faceTint = glm::vec4(glm::vec3(tint) * generated->tintAt(x, z), tint.a);
          const uint32_t tile = textureForFace(props, f.face).tile;

          // Tangent axes of the face: the two axes its normal doesn't use.
          const glm::ivec3 normal{f.dx, f.dy, f.dz};
          const glm::ivec3 open = glm::ivec3{x, y, z} + normal;
          const glm::ivec3 axisA = f.dx != 0 ? glm::ivec3{0, 1, 0} : glm::ivec3{1, 0, 0};
          const glm::ivec3 axisB = f.dz != 0 ? glm::ivec3{0, 1, 0} : glm::ivec3{0, 0, 1};
          auto cornerOf = [&](glm::vec3 local) {
            const int sa = glm::dot(glm::vec3(axisA), local) > 0.f ? 1 : -1;
            const int sb = glm::dot(glm::vec3(axisB), local) > 0.f ? 1 : -1;
            return cornerLight(open, axisA * sa, axisB * sb);
          };

          // The face's 6 vertices are triangles A,B,C / A,D,B (A..D = vertices 0, 1, 2, 4).
          std::array<ChunkVertex, 4> quad;
          std::array<int, 4> aos;
          bool faceHasSkyLight = false;
          const int corners[4] = {0, 1, 2, 4};
          glm::vec3 centre{0.f};
          for (int k = 0; k < 4; k++) {
            const LveModel::Vertex &src = faceVertices[i][corners[k]];
            const Corner c = cornerOf(src.position);
            faceHasSkyLight |= (c.light.x > 0.f);
            glm::vec3 position = src.position + offset;
            const float vDrop = (f.face == Face::Top)
                                    ? topDrop
                                    : ((dropSideTopEdge && src.position.y < 0.f) ? props.surfaceDrop : 0.f);
            position.y += vDrop; // +y is down
            centre += position;
            quad[k] = makeVertex(position, static_cast<uint32_t>(i), src.uv, tile, state, faceTint, c.light, c.ao,
                                 fluid ? 1.f : 0.f);
            aos[k] = c.ao;
          }

          if (props.layer == RenderLayer::Translucent) {
            if (fluid && f.face == Face::Top) {
              // Fluid depth behind each corner: average of the 4 columns around it (land counts
              // as 0, so shores fade out smoothly). Other faces count as one block thick.
              for (int k = 0; k < 4; k++) {
                const glm::vec3 local = faceVertices[i][corners[k]].position;
                const int sx = local.x > 0.f ? 1 : -1;
                const int sz = local.z > 0.f ? 1 : -1;
                const float total = fluidColumnDepth(x, y, z, state) + fluidColumnDepth(x + sx, y, z, state) +
                                    fluidColumnDepth(x, y, z + sz, state) +
                                    fluidColumnDepth(x + sx, y, z + sz, state);
                quad[k].fluidDepth = static_cast<uint8_t>(
                    std::clamp(std::max(total / 4.f - topDrop, 0.f) * 4.f + 0.5f, 0.f, 255.f));
              }
            }
            auto &dstVerts = fluid ? fluidVertices : glassVertices;
            auto &dstCentres = fluid ? fluidCentres : glassCentres;
            for (int k = 0; k < 4; k++)
              dstVerts.push_back(quad[k]);
            dstCentres.push_back(centre / 4.f);
          } else {
            // Split the quad along the diagonal with the brighter AO so occlusion gradients
            // don't show the triangle seam ("anisotropy" fix).
            // Flip winding on Bottom/Right/Tail so all 6 cube faces are consistently outward CCW
            // (enabling hardware VK_CULL_MODE_BACK_BIT on solid terrain).
            const bool flipWinding =
                (f.face == Face::Bottom || f.face == Face::Right || f.face == Face::Tail);
            std::vector<ChunkVertex> *outPtr = nullptr;
            if (props.layer == RenderLayer::Solid) {
              const int sec = std::clamp(y / ChunkMesh::SECTION_HEIGHT, 0, ChunkMesh::SECTION_COUNT - 1);
              auto &meta = sectionMeta[sec];
              meta.minY = std::min(meta.minY, y);
              meta.maxY = std::max(meta.maxY, y);
              meta.hasSkyLight |= faceHasSkyLight;
              outPtr = &solidSections[sec][faceHasSkyLight || isFluid(neighbor) ? 0 : 1];
            } else {
              outPtr = &layerVertices[static_cast<size_t>(props.layer)];
            }
            auto &out = *outPtr;
            if (aos[0] + aos[1] >= aos[2] + aos[3]) {
              if (!flipWinding) {
                for (int k : {0, 1, 2, 0, 3, 1})
                  out.push_back(quad[k]);
              } else {
                for (int k : {0, 2, 1, 0, 1, 3})
                  out.push_back(quad[k]);
              }
            } else {
              // Note: {2,0,3}/{2,3,1} has the same +1 winding as {0,1,2}/{0,3,1}.
              if (!flipWinding) {
                for (int k : {2, 0, 3, 2, 3, 1})
                  out.push_back(quad[k]);
              } else {
                for (int k : {2, 3, 0, 2, 1, 3})
                  out.push_back(quad[k]);
              }
            }
          }
        }
      }
    }
  }
  volume.reset();

  meshMicros += static_cast<uint64_t>(
      std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - meshStart).count());
  meshCount++;

  // Concatenate vertical Solid sections into one contiguous vertex buffer and record ranges.
  auto &solidVerts = layerVertices[static_cast<size_t>(RenderLayer::Solid)];
  size_t totalSolid = 0;
  for (const auto &sv : solidSections)
    totalSolid += sv[0].size() + sv[1].size();
  solidVerts.reserve(totalSolid);
  for (int sec = 0; sec < ChunkMesh::SECTION_COUNT; sec++) {
    sectionMeta[sec].firstVertex = static_cast<uint32_t>(solidVerts.size());
    sectionMeta[sec].vertexCount = static_cast<uint32_t>(solidSections[sec][0].size() + solidSections[sec][1].size());
    // Group the section's faces (6 vertices each) by direction.
    auto &starts = sectionMeta[sec].directionStart;
    for (uint32_t group = 0; group < ChunkMesh::Section::GROUPS; group++) {
      const std::vector<ChunkVertex> &faces = solidSections[sec][group / 6];
      const uint32_t direction = group % 6;
      starts[group] = static_cast<uint32_t>(solidVerts.size()) - sectionMeta[sec].firstVertex;
      for (size_t i = 0; i < faces.size(); i += 6)
        if ((faces[i].normalUv & 7u) == direction)
          solidVerts.insert(solidVerts.end(), faces.begin() + static_cast<ptrdiff_t>(i),
                            faces.begin() + static_cast<ptrdiff_t>(i) + 6);
    }
    starts[ChunkMesh::Section::GROUPS] = static_cast<uint32_t>(solidVerts.size()) - sectionMeta[sec].firstVertex;
  }

  auto &cutoutVerts = layerVertices[static_cast<size_t>(RenderLayer::Cutout)];
  const uint32_t plantStart = static_cast<uint32_t>(cutoutVerts.size());
  cutoutVerts.insert(cutoutVerts.end(), plantVertices.begin(), plantVertices.end());

  hasInteriors = indoorBoxes;
  meshedInteriors = withInteriors;

  // Empty layers get no model. Old models keep being drawn until the swap in onReady.
  UploadBatch batch;
  LayerModels models{};
  TranslucentDraw translucent{};
  try {
  for (size_t layer = 0; layer < RENDER_LAYER_COUNT; layer++) {
    if (!layerVertices[layer].empty())
      models[layer] = ChunkMesh::createQuads(lveDevice, layerVertices[layer], batch);
  }
  if (models[static_cast<size_t>(RenderLayer::Cutout)])
    models[static_cast<size_t>(RenderLayer::Cutout)]->setPlantStart(plantStart);
  if (models[static_cast<size_t>(RenderLayer::Solid)])
    models[static_cast<size_t>(RenderLayer::Solid)]->setSections(sectionMeta);

  // Translucent: non-fluid quads (glass/ice) first, then fluid quads (water).
  const uint32_t blasQuadCount = static_cast<uint32_t>(glassVertices.size() / 4);
  std::vector<ChunkVertex> translucentVertices;
  translucentVertices.reserve(glassVertices.size() + fluidVertices.size());
  translucentVertices.insert(translucentVertices.end(), glassVertices.begin(), glassVertices.end());
  translucentVertices.insert(translucentVertices.end(), fluidVertices.begin(), fluidVertices.end());
  std::vector<glm::vec3> translucentCentres;
  translucentCentres.reserve(glassCentres.size() + fluidCentres.size());
  translucentCentres.insert(translucentCentres.end(), glassCentres.begin(), glassCentres.end());
  translucentCentres.insert(translucentCentres.end(), fluidCentres.begin(), fluidCentres.end());

  // Sorted for the camera position at enqueue time, so a fresh mesh never shows
  // an unsorted frame. The render system re-sorts as the camera moves.
  if (!translucentVertices.empty()) {
    auto geometry = std::make_shared<TranslucentGeometry>();
    geometry->vertices = ChunkMesh::create(lveDevice, translucentVertices, batch);
    geometry->blasQuadCount = blasQuadCount;
    if (lveDevice.rayTracingSupported() && blasQuadCount > 0) {
      std::vector<uint32_t> staticIndices;
      staticIndices.reserve(static_cast<size_t>(blasQuadCount) * 6);
      for (uint32_t quad = 0; quad < blasQuadCount; quad++)
        appendQuadIndices(staticIndices, quad);
      geometry->blasIndices = LveModel::createDeviceBuffer(
          lveDevice, staticIndices.data(), sizeof(uint32_t), static_cast<uint32_t>(staticIndices.size()),
          VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT | VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR,
          &batch);
    }
    geometry->quadCentres = std::move(translucentCentres);
    geometry->generation = nextGeometryGeneration++;

    const std::vector<uint32_t> indices =
        sortedQuadIndices(geometry->quadCentres, cameraWorld - transform.translation);
    translucent.indices = LveModel::createIndexBuffer(lveDevice, indices, &batch);
    translucent.indexCount = static_cast<uint32_t>(indices.size());
    translucent.geometry = std::move(geometry);
  }
  } catch (const std::exception &e) {
    // Out of GPU memory (or similar): keep the current mesh and try again later, instead of
    // taking the whole game down from a worker thread.
    static std::atomic<int> reported{0};
    if (reported++ < 3)
      std::cerr << "Chunk mesh upload failed, retrying later: " << e.what() << std::endl;
    dirtyMesh = true;
    hasStartedThread = false;
    return;
  }

  batch.onReady = [self = shared_from_this(), models = std::move(models), translucent = std::move(translucent),
                   emitters = std::shared_ptr<const Emitters>(std::move(emitters)),
                   minY, maxY]() mutable {
    self->meshMinY = minY;
    self->meshMaxY = maxY;
    self->setModels(std::move(models), std::move(translucent), std::move(emitters));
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

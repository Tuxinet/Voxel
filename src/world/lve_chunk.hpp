#pragma once

#include "lve_block.hpp"
#include "lve_chunk_size.hpp"
#include "lve_world_edits.hpp"
#include "world_generator.hpp"
#include "engine/lve_deletion_queue.hpp"
#include "engine/lve_upload_queue.hpp"
#include "engine/lve_game_object.hpp"
#include "engine/lve_model.hpp"
#include "chunk_mesh.hpp"
#include "engine/lve_descriptors.hpp"
#include "engine/lve_device.hpp"

// std
#include <memory>
#include <unordered_map>
#include <vector>
#include <thread>
#include <atomic>
#include <array>
#include <map>
#include <mutex>

// libs
#include <glm/gtc/type_precision.hpp>


namespace lve {

struct ChunkBlas; // rt_scene.hpp

// Translucent layer geometry: indexed quads (4 vertices each) whose draw order is re-sorted
// back to front as the camera moves. Immutable once published; a remesh replaces it.
struct TranslucentGeometry {
  std::shared_ptr<ChunkMesh> vertices; // non-fluid quads (glass/ice) first, then fluid quads (water)
  // Ray tracing only: non-fluid quads [0..blasQuadCount) in mesh order, a BLAS build input
  // (water is excluded so rays over oceans/rivers never invoke software candidate loops).
  std::shared_ptr<LveBuffer> blasIndices;
  uint32_t blasQuadCount = 0;
  std::vector<glm::vec3> quadCentres; // chunk-local, one per quad
  uint64_t generation = 0;            // unique per geometry (re-sort when it changes)
};

struct TranslucentDraw {
  std::shared_ptr<const TranslucentGeometry> geometry;
  std::shared_ptr<LveBuffer> indices; // 6 per quad, in draw order
  uint32_t indexCount = 0;
};

class LveChunk : public std::enable_shared_from_this<LveChunk> {
public:
  using id_t = unsigned int;
  using Map = std::unordered_map<id_t, LveChunk>;

  // Chunks hold atomics and a mutex, so they are neither copyable nor movable and are
  // always shared (render system + meshing jobs keep them alive).
  static std::shared_ptr<LveChunk> createChunk(int32_t chunk_x, int32_t chunk_z, LveDevice &device,
                                               LveDeletionQueue &deletionQueue, LveUploadQueue &uploadQueue,
                                               const LveWorldEdits &edits,
                                               std::shared_ptr<const WorldGenerator> generator) {
    static id_t currentId = 0;
    return std::shared_ptr<LveChunk>(
        new LveChunk{chunk_x, chunk_z, currentId++, device, deletionQueue, uploadQueue, edits, std::move(generator)});
  }

  LveChunk(const LveChunk &) = delete;
  LveChunk &operator=(const LveChunk &) = delete;

  // In-flight frames may still draw this chunk's buffers, so they outlive it via the
  // deletion queue. (Runs on whichever thread drops the last reference.)
  ~LveChunk() {
    std::lock_guard<std::mutex> lock(m_modelMutex);
    for (auto &model : m_models)
      deletionQueue.retire(std::move(model));
    deletionQueue.retire(std::const_pointer_cast<TranslucentGeometry>(std::move(m_translucent.geometry)));
    deletionQueue.retire(std::move(m_translucent.indices));
    deletionQueue.retire(std::static_pointer_cast<void>(std::move(rtBlas)));
  }

  // Ray tracing (RtScene, main thread only): this chunk's BLAS and the model generation it was
  // built from. modelGeneration changes whenever new models are published.
  std::shared_ptr<ChunkBlas> rtBlas;
  uint64_t rtBlasGeneration = 0;
  uint64_t modelGeneration = 1;

  // Set by LveWorld when the chunk is unloaded; queued jobs for it become no-ops.
  std::atomic<bool> unloaded{false};

  using LayerModels = std::array<std::shared_ptr<ChunkMesh>, RENDER_LAYER_COUNT>;

  // Neighbouring chunks (dx, dz in -1..1), linked by LveWorld on the main thread. Mesh jobs read
  // their generated data for light propagation; a missing/unloaded neighbour is generated on the
  // spot (deterministic, so the result is the same).
  void setNeighbour(int dx, int dz, const std::shared_ptr<LveChunk> &chunk) {
    std::lock_guard<std::mutex> lock(m_neighbourMutex);
    m_neighbours[(dx + 1) * 3 + (dz + 1)] = chunk;
  }

  // Builds one mesh per render layer and submits the upload. Runs on meshing worker threads;
  // the new models are published on the main thread once their upload is recorded.
  // Translucent quads are pre-sorted far to near for `cameraWorld`.
  void generateMeshes(glm::vec3 cameraWorld);
  // The generated blocks (no edits; LveWorld::getBlock layers those on). Generated on first
  // use by whichever thread needs it first (a mesh job, or the main thread for collision);
  // others wait for and share the same immutable result. Thread-safe.
  std::shared_ptr<const ChunkData> data();

  // Timing stats (all threads): average milliseconds to build meshes, excluding generation.
  static double averageMeshMs();

  static std::pair<uint32_t, uint32_t> getChunkPosition(float x, float z) {
    int chunk_x = static_cast<int>(std::floor(static_cast<double>(x) / CHUNK_SIZE_X));
    int chunk_z = static_cast<int>(std::floor(static_cast<double>(z) / CHUNK_SIZE_Z));

    return std::make_pair(chunk_x, chunk_z);
  }

  static int32_t getChunkPositionX(float x) { return static_cast<int32_t>(std::floor(static_cast<double>(x) / CHUNK_SIZE_X)); }

  static int32_t getChunkPositionZ(float z) { return static_cast<int32_t>(std::floor(static_cast<double>(z) / CHUNK_SIZE_Z)); }

  id_t getId() { return id; }

  TransformComponent transform{};
  const int32_t m_pos_x;
  const int32_t m_pos_z;

  // Mesh access is shared between the main thread (drawing) and meshing worker threads.
  // May return nullptr (not meshed yet, or no faces in that layer).
  std::shared_ptr<ChunkMesh> getModel(RenderLayer layer) {
    std::lock_guard<std::mutex> lock(m_modelMutex);
    return m_models[static_cast<size_t>(layer)];
  }

  // Light-emitting blocks of the current mesh (chunk-local x, y, z, block id | EMITTER_SEES_SKY):
  // point lights for ray-traced block light. Same locking as getModel(); may be null.
  using Emitters = std::vector<glm::i16vec4>;
  // Set in `w` when the emitter (or an open neighbour) gets any voxel sky light, i.e. it's on the
  // surface rather than in a cave; distant lights are only used for RT when this is set.
  // Above the 11 block-id bits (MAX_BLOCK_STATES = 2048).
  static constexpr int16_t EMITTER_SEES_SKY = 0x4000;
  static BlockState emitterBlock(const glm::i16vec4 &e) { return static_cast<BlockState>(e.w & 0x7FF); }
  static bool emitterSeesSky(const glm::i16vec4 &e) { return (e.w & EMITTER_SEES_SKY) != 0; }
  std::shared_ptr<const Emitters> getEmitters() {
    std::lock_guard<std::mutex> lock(m_modelMutex);
    return m_emitters;
  }

  // Translucent layer (empty geometry = none). Same locking as getModel().
  TranslucentDraw getTranslucent() {
    std::lock_guard<std::mutex> lock(m_modelMutex);
    return m_translucent;
  }

  // Re-sorts translucent quads far to near as seen from `cameraWorld` and swaps in a new
  // index buffer. Runs on a worker; dropped if the geometry was remeshed meanwhile.
  void sortTranslucent(glm::vec3 cameraWorld);

  // Translucent sort scheduling. sortPending is set by the main thread when it enqueues a
  // sort and cleared by the job. The other two are main-thread only.
  std::atomic<bool> sortPending{false};
  glm::vec3 lastSortCamera{0.f};
  uint64_t lastSortGeneration = 0;

  // Set by the main thread before enqueueing a meshing job, cleared once the job's models
  // are uploaded and published.
  std::atomic<bool> hasStartedThread{false};
  // "Needs (re)meshing". Set by anyone; cleared by the job when it *starts*, so a request
  // made while a job is running isn't lost and triggers another run.
  std::atomic<bool> dirtyMesh{true};
  // Remesh ahead of queued work (set with dirtyMesh after a block edit, so it feels instant).
  std::atomic<bool> urgentMesh{false};
  // Interior level of detail: indoor furniture (Boxes blocks with little sky light) is only meshed
  // for chunks within this many blocks of the camera. The render system remeshes chunks that
  // cross it (with some hysteresis) when they have any interiors.
  static constexpr float INTERIOR_DETAIL_RADIUS = 160.f;
  std::atomic<bool> meshedInteriors{false}; // the current mesh includes indoor furniture
  std::atomic<bool> hasInteriors{false};    // the chunk has indoor furniture at all

  // Vertical extent (chunk-local y, inclusive) of the current meshes, for frustum culling.
  // Published together with the models; the full height until the first mesh lands.
  std::atomic<int> meshMinY{0};
  std::atomic<int> meshMaxY{CHUNK_SIZE_Y - 1};

private:
  LveChunk(int32_t chunk_x, int32_t chunk_z, id_t objId, LveDevice &device, LveDeletionQueue &deletionQueue,
           LveUploadQueue &uploadQueue, const LveWorldEdits &edits,
           std::shared_ptr<const WorldGenerator> generator)
      : m_pos_x{chunk_x}, m_pos_z{chunk_z}, id{objId}, lveDevice(device), deletionQueue(deletionQueue),
        uploadQueue(uploadQueue), edits(edits), generator(std::move(generator)) {
    transform.translation.x = chunk_x * CHUNK_SIZE_X;
    transform.translation.z = chunk_z * CHUNK_SIZE_Z;
  };

  // Replaced models may still be in use by in-flight frames, so they go to the deletion
  // queue instead of being destroyed here. The translucent layer lives in `translucent`;
  // its slot in `models` is unused.
  void setModels(LayerModels models, TranslucentDraw translucent, std::shared_ptr<const Emitters> emitters) {
    std::lock_guard<std::mutex> lock(m_modelMutex);
    m_emitters = std::move(emitters);
    for (size_t layer = 0; layer < RENDER_LAYER_COUNT; layer++) {
      deletionQueue.retire(std::move(m_models[layer]));
      m_models[layer] = std::move(models[layer]);
    }
    deletionQueue.retire(std::const_pointer_cast<TranslucentGeometry>(std::move(m_translucent.geometry)));
    deletionQueue.retire(std::move(m_translucent.indices));
    m_translucent = std::move(translucent);
    modelGeneration++; // main thread (onReady)
  }

  id_t id;
  LveDevice &lveDevice;
  LveDeletionQueue &deletionQueue;
  LveUploadQueue &uploadQueue;
  const LveWorldEdits &edits;
  // Shared, so a world reset (new seed) can't pull it out from under a running mesh job.
  std::shared_ptr<const WorldGenerator> generator;

  std::mutex m_dataMutex;
  std::shared_ptr<const ChunkData> m_data{};

  std::shared_ptr<const ChunkData> neighbourData(int dx, int dz);

  std::mutex m_neighbourMutex;
  std::array<std::weak_ptr<LveChunk>, 9> m_neighbours{};

  std::mutex m_modelMutex;
  LayerModels m_models{};
  TranslucentDraw m_translucent{};
  std::shared_ptr<const Emitters> m_emitters;

  static std::atomic<uint64_t> meshMicros;
  static std::atomic<uint64_t> meshCount;
};
} // namespace lve
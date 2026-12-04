#pragma once

#include "FastNoiseLite/FastNoiseLite.h"
#include "lve_block.hpp"
#include "lve_chunk_size.hpp"
#include "lve_world_edits.hpp"
#include "lve_deletion_queue.hpp"
#include "lve_upload_queue.hpp"
#include "lve_game_object.hpp"
#include "lve_model.hpp"
#include "systems/lve_descriptors.hpp"
#include "systems/lve_device.hpp"

// std
#include <memory>
#include <unordered_map>
#include <vector>
#include <thread>
#include <atomic>
#include <array>
#include <map>
#include <mutex>


namespace lve {

// Translucent layer geometry: indexed quads (4 vertices each) whose draw order is re-sorted
// back to front as the camera moves. Immutable once published; a remesh replaces it.
struct TranslucentGeometry {
  std::shared_ptr<LveModel> vertices;  // no index buffer; indices come from TranslucentDraw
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
                                               const LveWorldEdits &edits) {
    static id_t currentId = 0;
    return std::shared_ptr<LveChunk>(
        new LveChunk{chunk_x, chunk_z, currentId++, device, deletionQueue, uploadQueue, edits});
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
  }

  // Set by LveWorld when the chunk is unloaded; queued jobs for it become no-ops.
  std::atomic<bool> unloaded{false};

  void addBlock(LveGameObject &block);
  using LayerModels = std::array<std::shared_ptr<LveModel>, RENDER_LAYER_COUNT>;

  // Builds one mesh per render layer and submits the upload. Runs on meshing worker threads;
  // the new models are published on the main thread once their upload is recorded.
  // Translucent quads are pre-sorted far to near for `cameraWorld`.
  void generateMeshes(glm::vec3 cameraWorld);
  // World x/z, chunk-local y (0 = top of world). Includes player edits (from the snapshot the
  // current mesh job took). Caches column heights in noiseValues, so only the chunk's own
  // meshing job may call it.
  BlockInfo getBlock(int32_t x, int32_t y, int32_t z);
  // Procedural terrain only (no edits; LveWorld::getBlock adds those), without touching the
  // cache: safe from any thread (e.g. main-thread queries).
  BlockState sampleBlock(int32_t x, int32_t y, int32_t z) const;

  static std::pair<uint32_t, uint32_t> getChunkPosition(float x, float z) {
    int chunk_x = static_cast<int>(std::floor(static_cast<double>(x) / CHUNK_SIZE_X));
    int chunk_z = static_cast<int>(std::floor(static_cast<double>(z) / CHUNK_SIZE_Z));

    return std::make_pair(chunk_x, chunk_z);
  }

  static int32_t getChunkPositionX(float x) { return static_cast<int32_t>(std::floor(static_cast<double>(x) / CHUNK_SIZE_X)); }

  static int32_t getChunkPositionZ(float z) { return static_cast<int32_t>(std::floor(static_cast<double>(z) / CHUNK_SIZE_Z)); }

  id_t getId() { return id; }

  LveGameObject::Map blocks;
  TransformComponent transform{};
  const int32_t m_pos_x;
  const int32_t m_pos_z;

  // Mesh access is shared between the main thread (drawing) and meshing worker threads.
  // May return nullptr (not meshed yet, or no faces in that layer).
  std::shared_ptr<LveModel> getModel(RenderLayer layer) {
    std::lock_guard<std::mutex> lock(m_modelMutex);
    return m_models[static_cast<size_t>(layer)];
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

private:
  LveChunk(int32_t chunk_x, int32_t chunk_z, id_t objId, LveDevice &device, LveDeletionQueue &deletionQueue,
           LveUploadQueue &uploadQueue, const LveWorldEdits &edits)
      : m_pos_x{chunk_x}, m_pos_z{chunk_z}, id{objId}, lveDevice(device), deletionQueue(deletionQueue),
        uploadQueue(uploadQueue), edits(edits) {
    transform.translation.x = chunk_x * CHUNK_SIZE_X;
    transform.translation.z = chunk_z * CHUNK_SIZE_Z;

    noise2D.SetNoiseType(FastNoiseLite::NoiseType_OpenSimplex2);
    noise2D.SetFractalType(FastNoiseLite::FractalType_FBm);
    noise2D.SetFractalOctaves(5);
    noise2D.SetFractalLacunarity(2.06f);
    noise2D.SetFractalGain(0.320f);
    noise2D.SetSeed(1);

    //noise3D.SetNoiseType(FastNoiseLite::)
  };

  int heightAt(int32_t x, int32_t z) const; // terrain height (pure; noise is const)
  static BlockState blockFromHeight(int y, int height); // y measured upward

  // Replaced models may still be in use by in-flight frames, so they go to the deletion
  // queue instead of being destroyed here. The translucent layer lives in `translucent`;
  // its slot in `models` is unused.
  void setModels(LayerModels models, TranslucentDraw translucent) {
    std::lock_guard<std::mutex> lock(m_modelMutex);
    for (size_t layer = 0; layer < RENDER_LAYER_COUNT; layer++) {
      deletionQueue.retire(std::move(m_models[layer]));
      m_models[layer] = std::move(models[layer]);
    }
    deletionQueue.retire(std::const_pointer_cast<TranslucentGeometry>(std::move(m_translucent.geometry)));
    deletionQueue.retire(std::move(m_translucent.indices));
    m_translucent = std::move(translucent);
  }

  id_t id;
  LveDevice &lveDevice;
  LveDeletionQueue &deletionQueue;
  LveUploadQueue &uploadQueue;
  const LveWorldEdits &edits;
  // Edits visible to the running mesh job (taken at its start; only that job touches it).
  BlockEdits m_editSnapshot{};

  std::mutex m_modelMutex;
  LayerModels m_models{};
  TranslucentDraw m_translucent{};

  FastNoiseLite noise2D{};
  FastNoiseLite noise3D{};
  std::map<std::pair<int, int>, float> noiseValues{};
};
} // namespace lve
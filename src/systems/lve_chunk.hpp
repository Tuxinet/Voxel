#pragma once

#include "FastNoiseLite/FastNoiseLite.h"
#include "lve_block.hpp"
#include "lve_deletion_queue.hpp"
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

#define CHUNK_SIZE_X 32
#define CHUNK_SIZE_Z 32
#define CHUNK_SIZE_Y 256

namespace lve {

class LveChunk {
public:
  using id_t = unsigned int;
  using Map = std::unordered_map<id_t, LveChunk>;

  // Chunks hold atomics and a mutex, so they are neither copyable nor movable and are
  // always shared (render system + meshing jobs keep them alive).
  static std::shared_ptr<LveChunk> createChunk(int32_t chunk_x, int32_t chunk_z, LveDevice &device,
                                               LveDeletionQueue &deletionQueue) {
    static id_t currentId = 0;
    return std::shared_ptr<LveChunk>(new LveChunk{chunk_x, chunk_z, currentId++, device, deletionQueue});
  }

  LveChunk(const LveChunk &) = delete;
  LveChunk &operator=(const LveChunk &) = delete;

  void addBlock(LveGameObject &block);
  using LayerModels = std::array<std::shared_ptr<LveModel>, RENDER_LAYER_COUNT>;

  // Builds one mesh per render layer. Runs on meshing worker threads.
  void generateMeshes();
  // World x/z, chunk-local y (0 = top of world). Caches column heights in noiseValues, so
  // only the chunk's own meshing job may call it.
  BlockInfo getBlock(int32_t x, int32_t y, int32_t z);
  // Same result without touching the cache: safe from any thread (e.g. main-thread queries).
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

  // Set by the main thread before enqueueing a meshing job, cleared by the job after it
  // has published its models.
  std::atomic<bool> hasStartedThread{false};
  // "Needs (re)meshing". Set by anyone; cleared by the job when it *starts*, so a request
  // made while a job is running isn't lost and triggers another run.
  std::atomic<bool> dirtyMesh{true};

private:
  LveChunk(int32_t chunk_x, int32_t chunk_z, id_t objId, LveDevice &device, LveDeletionQueue &deletionQueue)
      : m_pos_x{chunk_x}, m_pos_z{chunk_z}, id{objId}, lveDevice(device), deletionQueue(deletionQueue) {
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
  // queue instead of being destroyed here.
  void setModels(LayerModels models) {
    std::lock_guard<std::mutex> lock(m_modelMutex);
    for (size_t layer = 0; layer < RENDER_LAYER_COUNT; layer++) {
      deletionQueue.retire(std::move(m_models[layer]));
      m_models[layer] = std::move(models[layer]);
    }
  }

  id_t id;
  LveDevice &lveDevice;
  LveDeletionQueue &deletionQueue;

  std::mutex m_modelMutex;
  LayerModels m_models{};

  FastNoiseLite noise2D{};
  FastNoiseLite noise3D{};
  std::map<std::pair<int, int>, float> noiseValues{};
};
} // namespace lve
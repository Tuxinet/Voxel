#pragma once

#include "FastNoiseLite/FastNoiseLite.h"
#include "lve_block.hpp"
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
  static std::shared_ptr<LveChunk> createChunk(int32_t chunk_x, int32_t chunk_z, LveDevice &device) {
    static id_t currentId = 0;
    return std::shared_ptr<LveChunk>(new LveChunk{chunk_x, chunk_z, currentId++, device});
  }

  LveChunk(const LveChunk &) = delete;
  LveChunk &operator=(const LveChunk &) = delete;

  void addBlock(LveGameObject &block);
  void generateSolidMesh();
  void generateTransparentMesh();
  BlockInfo getBlock(int32_t x, int32_t y, int32_t z);

  static std::pair<uint32_t, uint32_t> getChunkPosition(float x, float z) {
    int chunk_x = static_cast<int>(std::floor(static_cast<double>(x) / CHUNK_SIZE_X));
    int chunk_z = static_cast<int>(std::floor(static_cast<double>(z) / CHUNK_SIZE_Z));

    return std::make_pair(chunk_x, chunk_z);
  }

  static uint32_t getChunkPositionX(float x) { return static_cast<int>(std::floor(static_cast<double>(x) / CHUNK_SIZE_X)); }

  static uint32_t getChunkPositionZ(float z) { return static_cast<int>(std::floor(static_cast<double>(z) / CHUNK_SIZE_Z)); }

  id_t getId() { return id; }

  LveGameObject::Map blocks;
  TransformComponent transform{};
  const int32_t m_pos_x;
  const int32_t m_pos_z;

  // Mesh access is shared between the main thread (drawing) and meshing worker threads.
  // May return nullptr (not meshed yet, or the chunk has no visible faces).
  std::shared_ptr<LveModel> getSolidModel() {
    std::lock_guard<std::mutex> lock(m_modelMutex);
    return m_solidModel;
  }

  // Set by the main thread before enqueueing a meshing job, cleared by the job when done.
  std::atomic<bool> hasStartedThread{false};
  // Cleared by the meshing job *after* the new model is published.
  std::atomic<bool> dirtyMesh{true};

private:
  LveChunk(int32_t chunk_x, int32_t chunk_z, id_t objId, LveDevice &device)
      : m_pos_x{chunk_x}, m_pos_z{chunk_z}, id{objId}, lveDevice(device) {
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

  void setSolidModel(std::shared_ptr<LveModel> model) {
    std::lock_guard<std::mutex> lock(m_modelMutex);
    m_solidModel = std::move(model);
  }

  id_t id;
  LveDevice &lveDevice;

  std::mutex m_modelMutex;
  std::shared_ptr<LveModel> m_solidModel{};

  FastNoiseLite noise2D{};
  FastNoiseLite noise3D{};
  std::map<std::pair<int, int>, float> noiseValues{};
};
} // namespace lve